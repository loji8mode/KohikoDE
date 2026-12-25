"""Live Xvfb regression test for KohikoDE's native Emoji Picker (Super+H)."""
import json
import os
from pathlib import Path
import subprocess as sp
import sys
import tempfile
import time

from PIL import Image
from Xlib import X, XK, Xatom, display, error
from Xlib.ext import xtest

WM, CTL, CLIP = (str(Path(a).resolve()) for a in sys.argv[1:4])
SHOTS = Path(os.environ['KOHIKO_EMOJI_SHOTS']) if os.environ.get('KOHIKO_EMOJI_SHOTS') else None

MODE = os.environ.get('KOHIKO_NATIVE_TEST_MODE', 'Rules')
DUAL = os.environ.get('KOHIKO_NATIVE_TEST_DUAL') == '1'


def output(args):
    sp.run(['xrandr', '--output', 'screen_1', *args], check=True)


def prepare_display():
    if not DUAL:
        return
    sp.run(['xrandr', '--addmode', 'screen_1', '1280x800'], check=True)
    output(['--off'])
    sp.run(['xdotool', 'mousemove', '100', '100'], check=True)


def wait(label, fn, timeout=6.0):
    deadline = time.monotonic() + timeout
    last = None
    while time.monotonic() < deadline:
        try:
            val = fn()
            if val:
                return val
        except (error.BadWindow, sp.SubprocessError, ValueError) as exc:
            last = exc
        time.sleep(0.015)
    raise AssertionError(f"timeout waiting for {label} (last={last})")


def ctl(*args):
    return sp.check_output([CTL, *args], text=True, timeout=4, stderr=sp.DEVNULL).strip()


def emoji_state():
    return json.loads(ctl('emoji'))


def notepad_state():
    return json.loads(ctl('notepad'))


def send_key(d, sym, state_mods=()):
    mod_codes = []
    for m in state_mods:
        c = d.keysym_to_keycode(XK.string_to_keysym(m))
        mod_codes.append(c)
        xtest.fake_input(d, X.KeyPress, c)
    kc = d.keysym_to_keycode(XK.string_to_keysym(sym))
    assert kc, f"no keycode for {sym}"
    xtest.fake_input(d, X.KeyPress, kc)
    d.sync()
    xtest.fake_input(d, X.KeyRelease, kc)
    for c in reversed(mod_codes):
        xtest.fake_input(d, X.KeyRelease, c)
    d.sync()


def click(d, x, y, button=1):
    d.screen().root.warp_pointer(int(x), int(y))
    d.sync()
    xtest.fake_input(d, X.ButtonPress, button)
    d.sync()
    time.sleep(0.02)
    xtest.fake_input(d, X.ButtonRelease, button)
    d.sync()
    time.sleep(0.025)


def drag(d, mod_sym, button, x1, y1, x2, y2):
    mod = d.keysym_to_keycode(XK.string_to_keysym(mod_sym))
    d.screen().root.warp_pointer(int(x1), int(y1))
    d.sync()
    xtest.fake_input(d, X.KeyPress, mod)
    xtest.fake_input(d, X.ButtonPress, button)
    d.sync()
    for step in range(1, 5):
        nx = x1 + (x2 - x1) * step / 4
        ny = y1 + (y2 - y1) * step / 4
        d.screen().root.warp_pointer(int(nx), int(ny))
        d.sync()
        time.sleep(0.015)
    xtest.fake_input(d, X.ButtonRelease, button)
    xtest.fake_input(d, X.KeyRelease, mod)
    d.sync()
    time.sleep(0.04)


def pixels(d, win):
    g = win.get_geometry()
    raw = win.get_image(0, 0, g.width, g.height, X.ZPixmap, 0xffffff)
    return Image.frombytes('RGB', (g.width, g.height), raw.data, 'raw', 'BGRX')


def non_bg_fraction(img, box, bg=(0x1e, 0x1e, 0x2e), tol=18):
    crop = img.crop(box)
    it = crop.get_flattened_data() if hasattr(crop, 'get_flattened_data') else crop.getdata()
    total = crop.width * crop.height
    if total == 0:
        return 0.0
    changed = sum(1 for r, g, b in it if abs(r - bg[0]) + abs(g - bg[1]) + abs(b - bg[2]) > tol)
    return changed / total


def make_client_script():
    return r"""
import sys
from Xlib import X, XK, display
d = display.Display()
s = d.screen()
w = s.root.create_window(50, 50, 420, 280, 1, s.root_depth, X.InputOutput, X.CopyFromParent,
                         background_pixel=0x222233,
                         event_mask=X.KeyPressMask | X.FocusChangeMask | X.ExposureMask)
w.set_wm_name('EmojiTargetClient')
w.set_wm_class('emojitarget', 'EmojiTarget')
w.map()
d.sync()
log = open(sys.argv[1], 'w', buffering=1)
log.write(f"WIN {w.id}\n")
while True:
    e = d.next_event()
    if e.type == X.KeyPress:
        ks = d.keycode_to_keysym(e.detail, 0)
        if ks == XK.XK_Escape:
            log.write("ESC\n")
        elif (e.state & X.ControlMask) and ks == XK.XK_v:
            log.write("CTRLV\n")
        elif ks in (XK.XK_Left, XK.XK_Right, XK.XK_Up, XK.XK_Down, XK.XK_Return):
            log.write(f"KEY {ks}\n")
"""


def read_clipboard(d, verify_win, name='UTF8_STRING'):
    clipboard_atom = d.intern_atom('CLIPBOARD')
    check_prop = d.intern_atom('VERIFY_CLIP')
    atom = d.intern_atom(name)
    verify_win.delete_property(check_prop)
    verify_win.convert_selection(clipboard_atom, atom, check_prop, X.CurrentTime)
    d.sync()

    def received():
        while d.pending_events():
            ev = d.next_event()
            if ev.type == X.SelectionNotify and ev.property == check_prop:
                pr = verify_win.get_full_property(check_prop, atom)
                return bytes(pr.value) if pr else None
        return None

    return wait(name + ' transferred', received)


def run_suite():
    prepare_display()
    with tempfile.TemporaryDirectory(prefix='kohiko-emoji-live-') as td:
        root = Path(td)
        cfg_dir = root / '.config' / 'kohiko'
        data_dir = root / '.local' / 'share' / 'kohiko'
        cfg_dir.mkdir(parents=True)
        data_dir.mkdir(parents=True)
        (root / 'runtime').mkdir(mode=0o700)
        (root / 'xdg-config-dirs').mkdir(parents=True)
        cfg = cfg_dir / 'kohiko.conf'
        cfg.write_text(
            'workspace.count=4\n'
            'auto_start_programs=\n'
            f'general.window_management_mode={MODE}\n'
            'general.focus_follows_mouse=true\n'
            'bar.background=0x1e1e2e\n'
            'bar.foreground=0xcdd6f4\n'
            'bar.active=0x89b4fa\n'
            'mouse.swap=SUPER+BTN1\n'
            'mouse.resize=SUPER+BTN3\n'
            'bind=SUPER+H emoji_toggle\n'
            'bind=SUPER+N notepad_toggle\n'
            'bind=SUPER+LEFT focus left\n'
            'bind=SUPER+RIGHT focus right\n'
            'bind=SUPER+UP focus up\n'
            'bind=SUPER+DOWN focus down\n'
            'bind=SUPER+D launcher_toggle\n'
        )
        env = dict(
            os.environ,
            HOME=str(root),
            XDG_CONFIG_HOME=str(root / '.config'),
            XDG_CONFIG_DIRS=str(root / 'xdg-config-dirs'),
            XDG_DATA_HOME=str(data_dir.parent),
            XDG_CACHE_HOME=str(root / '.cache'),
            XDG_RUNTIME_DIR=str(root / 'runtime'),
            KOHIKO_CONFIG_PATH=str(cfg),
            KOHIKO_STATE_DIR=str(data_dir),
            DBUS_SESSION_BUS_ADDRESS='unix:path=' + str(root / 'no-dbus'),
        )
        os.environ.update(env)

        def start_wm():
            log = (root / 'wm.log').open('w')
            p = sp.Popen([WM], env=env, stdout=log, stderr=sp.STDOUT)
            wait('wm ready', lambda: '[INFO] ready' in (root / 'wm.log').read_text())
            return p, log

        wm, wm_log = start_wm()
        client_log = root / 'client.log'
        client_script = root / 'client.py'
        client_script.write_text(make_client_script())
        client = None
        clip_proc = None
        try:
            d = display.Display()
            verify_win = d.screen().root.create_window(-20, -20, 1, 1, 0, d.screen().root_depth)

            if Path(CLIP).is_file():
                clip_proc = sp.Popen([CLIP, '--daemon'], env=env, stdout=sp.DEVNULL, stderr=sp.DEVNULL)
                wait('clipboard daemon', lambda: sp.run([CLIP, '--status'], env=env, stdout=sp.DEVNULL, stderr=sp.DEVNULL).returncode == 0)
                assert clip_proc.poll() is None, "test clipboard daemon exited"

            client = sp.Popen([sys.executable, str(client_script), str(client_log)], env=env)
            wait('target client mapped', lambda: client_log.exists() and 'WIN ' in client_log.read_text())
            target_id = int(client_log.read_text().splitlines()[0].split()[1])
            target_win = d.create_resource_object('window', target_id)
            wait('target client focused', lambda: d.get_input_focus().focus == target_win)

            # 1. Open with Super+H regardless of pointer position -> top-right work area!
            d.screen().root.warp_pointer(120, 700)
            d.sync()
            send_key(d, 'h', ('Super_L',))
            st = wait('emoji open via Super+H', lambda: emoji_state() if emoji_state()['open'] else None)
            assert st['total_count'] == 2293, st
            assert st['category'] == 1, f"0 recents should open Smileys (1), got {st}"
            assert st['has_saved_position'] is False, st
            assert st['x'] + st['width'] + 2 <= 1280 and st['x'] >= 1280 - st['width'] - 20, f"Expected top-right x: {st}"
            assert 26 <= st['y'] <= 48, f"Expected top-right y respecting bar: {st}"
            assert st['keyboard_focused'] is True and st['search_focused'] is False, st
            assert st['selected'] == 0, st
            assert st['cols'] == 8, st
            picker_win = d.create_resource_object('window', st['window'])
            wait('picker focused', lambda: d.get_input_focus().focus == picker_win)
            print('PASS: Super+H opens top-right (2293 skin-tone-free entries), selects item 0, 8-col grid', flush=True)

            # 2. Repeated Super+H keeps picker open (single instance).
            send_key(d, 'h', ('Super_L',))
            time.sleep(0.08)
            assert emoji_state()['open'] is True and emoji_state()['window'] == st['window']

            # 3. Temporal rendering stability check: rapid hover, scrolling, category switching, forced Expose.
            cat_w = (396 - 20) // 11
            grid_box = (12, 86, 380, 324)
            for sweep in range(18):
                hx = st['x'] + 24 + (sweep * 43) % 340
                hy = st['y'] + 100 + ((sweep // 3) * 38) % 210
                d.screen().root.warp_pointer(hx, hy)
                d.sync()
                img = pixels(d, picker_win)
                frac = non_bg_fraction(img, grid_box)
                assert frac > 0.04, f"Blank/corrupt grid during hover sweep {sweep}: frac={frac:.4f}"
            for step in range(8):
                d.screen().root.warp_pointer(st['x'] + 180, st['y'] + 180)
                d.sync()
                xtest.fake_input(d, X.ButtonPress, 5)
                xtest.fake_input(d, X.ButtonRelease, 5)
                d.sync()
                time.sleep(0.015)
                frac = non_bg_fraction(pixels(d, picker_win), grid_box)
                assert frac > 0.04, f"Blank/corrupt grid during scroll {step}: frac={frac:.4f}"
            for cat in (1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 1):
                click(d, st['x'] + 10 + cat * cat_w + cat_w // 2, st['y'] + 63)
                wait(f'cat {cat}', lambda: emoji_state()['category'] == cat)
                frac = non_bg_fraction(pixels(d, picker_win), grid_box)
                assert frac > 0.03, f"Blank/corrupt grid on category {cat}: frac={frac:.4f}"
            # Forced exposure directly on popup window.
            picker_win.clear_area(x=0, y=0, width=st['width'], height=st['height'], exposures=True)
            d.sync()
            time.sleep(0.04)
            frac = non_bg_fraction(pixels(d, picker_win), grid_box)
            assert frac > 0.04, f"Blank/corrupt grid after forced Expose: frac={frac:.4f}"
            print('PASS: double-buffered rendering stable across rapid hover, scroll, category switch & Expose', flush=True)

            if SHOTS:
                SHOTS.mkdir(parents=True, exist_ok=True)
                pixels(d, picker_win).save(SHOTS / 'emoji-dark-smileys.png')

            # 4. Mouse selection copies exact UTF-8, shows compact 1.5s toast, closes picker, restores focus, NO synthetic Ctrl+V!
            click(d, st['x'] + 32, st['y'] + 102)
            closed = wait('picker closed after mouse click', lambda: emoji_state() if not emoji_state()['open'] else None)
            copied_mouse = closed['last_copied']
            assert copied_mouse and closed['recent_count'] >= 1 and closed['last_action'] == 'copied', closed
            assert closed['active_notifications'] == 1, f"Expected 1 copy toast after click: {closed}"
            if SHOTS:
                SHOTS.mkdir(parents=True, exist_ok=True)
                time.sleep(0.05)
                g = d.screen().root.get_geometry()
                raw = d.screen().root.get_image(0, 0, g.width, g.height, X.ZPixmap, 0xffffff)
                Image.frombytes('RGB', (g.width, g.height), raw.data, 'raw', 'BGRX').save(SHOTS / 'emoji-copy-toast.png')
            wait('focus restored after click', lambda: d.get_input_focus().focus == target_win)
            got = read_clipboard(d, verify_win).decode('utf-8')
            assert got == copied_mouse, (got, copied_mouse)
            time.sleep(0.1)
            assert 'CTRLV' not in client_log.read_text(), f"Synthetic Ctrl+V was sent: {client_log.read_text()!r}"
            if clip_proc:
                wait('copied emoji retained in clipboard history',
                     lambda: copied_mouse in sp.check_output([CLIP, '--history'], env=env, text=True))
            # Toast auto-dismisses after ~1500ms without reopening picker.
            wait('copy toast auto-dismissed', lambda: emoji_state()['active_notifications'] == 0, timeout=3.0)
            assert emoji_state()['open'] is False
            print(f'PASS: mouse click copies ({copied_mouse!r}), shows 1.5s toast, records history, closes & restores focus (no Ctrl+V)', flush=True)

            # 5. Keyboard navigation (Right/Left/Down/Up, auto-scroll, Enter copy-and-close, no key leak).
            log_before = client_log.read_text()
            send_key(d, 'h', ('Super_L',))
            wait('reopened for keyboard nav', lambda: emoji_state()['open'] and emoji_state()['selected'] == 0)
            send_key(d, 'Right')
            wait('selected 1', lambda: emoji_state()['selected'] == 1)
            send_key(d, 'Right')
            wait('selected 2', lambda: emoji_state()['selected'] == 2)
            send_key(d, 'Left')
            wait('selected 1 again', lambda: emoji_state()['selected'] == 1)
            # Navigate down past visible viewport (~6 rows) to verify auto-scroll.
            for _ in range(9):
                send_key(d, 'Down')
                time.sleep(0.015)
            scrolled = wait('auto-scroll activated', lambda: emoji_state() if emoji_state()['scroll_y'] > 0 else None)
            assert scrolled['selected'] == 1 + 9 * 8, scrolled
            send_key(d, 'Return')
            closed_kb = wait('picker closed after Enter', lambda: emoji_state() if not emoji_state()['open'] else None)
            copied_kb = closed_kb['last_copied']
            assert closed_kb['active_notifications'] == 1, f"Expected 1 copy toast after Enter: {closed_kb}"
            assert copied_kb and read_clipboard(d, verify_win).decode('utf-8') == copied_kb
            assert client_log.read_text() == log_before, f"Keys leaked to client: {client_log.read_text()!r}"
            wait('focus restored after Enter', lambda: d.get_input_focus().focus == target_win)
            # Rapid second copy replaces existing toast instead of stacking!
            send_key(d, 'h', ('Super_L',))
            wait('reopened for rapid replace', lambda: emoji_state()['open'])
            send_key(d, 'Return')
            rapid_closed = wait('closed after rapid copy', lambda: emoji_state() if not emoji_state()['open'] else None)
            assert rapid_closed['active_notifications'] == 1, f"Copy toasts stacked: {rapid_closed}"
            wait('replaced copy toast auto-dismissed', lambda: emoji_state()['active_notifications'] == 0, timeout=3.0)
            print(f'PASS: keyboard nav + auto-scroll (scroll_y={scrolled["scroll_y"]}) + Enter copy toast + non-stacking replacement ({copied_kb!r})', flush=True)

            # 6. Category-specific navigation (Kaomoji variable-width & Symbols) + Up to search + Down from search + empty query.
            send_key(d, 'h', ('Super_L',))
            st_k = wait('open for kaomoji', lambda: emoji_state() if emoji_state()['open'] else None)
            click(d, st_k['x'] + 10 + 9 * cat_w + cat_w // 2, st_k['y'] + 63)
            kao = wait('kaomoji', lambda: emoji_state() if emoji_state()['category'] == 9 else None)
            assert kao['cols'] >= 3, kao
            send_key(d, 'Right')
            send_key(d, 'Down')
            send_key(d, 'Up')
            wait('kaomoji nav ok', lambda: emoji_state()['selected'] >= 0)
            if SHOTS:
                time.sleep(0.05)
                pixels(d, picker_win).save(SHOTS / 'emoji-dark-kaomoji.png')
            send_key(d, 'Return')
            kao_closed = wait('kaomoji copied & closed', lambda: emoji_state() if not emoji_state()['open'] else None)
            assert read_clipboard(d, verify_win).decode('utf-8') == kao_closed['last_copied']

            send_key(d, 'h', ('Super_L',))
            st_s = wait('open for symbols', lambda: emoji_state() if emoji_state()['open'] else None)
            click(d, st_s['x'] + 10 + 10 * cat_w + cat_w // 2, st_s['y'] + 63)
            sym = wait('symbols', lambda: emoji_state() if emoji_state()['category'] == 10 else None)
            assert sym['cols'] >= 10, sym
            if SHOTS:
                time.sleep(0.05)
                pixels(d, picker_win).save(SHOTS / 'emoji-dark-symbols.png')
            # Up from row 0 focuses search field.
            send_key(d, 'Up')
            wait('Up from row 0 enters search', lambda: emoji_state()['search_focused'] is True)
            # Empty search result safety.
            sp.run(['xdotool', 'type', '--clearmodifiers', '--delay', '0', '--', 'zzzznonexistent'], env=env, check=True)
            empty = wait('empty search', lambda: emoji_state() if emoji_state()['visible_count'] == 0 else None)
            assert empty['selected'] == -1
            for k in ('Down', 'Up', 'Left', 'Right', 'Return'):
                send_key(d, k)
            time.sleep(0.05)
            assert emoji_state()['open'] is True and emoji_state()['selected'] == -1
            # Search EN "ukraine", Down into results, Enter copies flag & closes!
            send_key(d, 'a', ('Control_L',))
            send_key(d, 'BackSpace')
            sp.run(['xdotool', 'type', '--clearmodifiers', '--delay', '0', '--', 'ukraine'], env=env, check=True)
            en_res = wait('EN ukraine results', lambda: emoji_state() if emoji_state()['query'] == 'ukraine' and emoji_state()['visible_count'] > 0 else None)
            send_key(d, 'Down')
            wait('Down from search enters grid', lambda: emoji_state()['search_focused'] is False and emoji_state()['selected'] == 0)
            send_key(d, 'Return')
            en_closed = wait('flag copied & closed', lambda: emoji_state() if not emoji_state()['open'] else None)
            assert read_clipboard(d, verify_win).decode('utf-8') == en_closed['last_copied']

            # UK search screenshot + verify Escape does NOT modify clipboard.
            saved_clip = en_closed['last_copied']
            send_key(d, 'h', ('Super_L',))
            st_u = wait('open for UK search', lambda: emoji_state() if emoji_state()['open'] else None)
            click(d, st_u['x'] + 60, st_u['y'] + 24)
            wait('search focused', lambda: emoji_state()['search_focused'] is True)
            # Click outside keeps picker open, drops focus.
            click(d, 100, 100)
            wait('outside click keeps open', lambda: emoji_state()['open'] is True and emoji_state()['keyboard_focused'] is False)
            click(d, st_u['x'] + 60, st_u['y'] + 24)
            wait('refocused search', lambda: emoji_state()['search_focused'] is True and d.get_input_focus().focus == picker_win)
            send_key(d, 'a', ('Control_L',))
            send_key(d, 'BackSpace')
            sp.run(['xdotool', 'type', '--clearmodifiers', '--delay', '50', '--', 'кіт'], env=env, check=True)
            wait('UK search кіт', lambda: emoji_state()['query'] == 'кіт' and emoji_state()['visible_count'] > 0)
            if SHOTS:
                time.sleep(0.05)
                pixels(d, picker_win).save(SHOTS / 'emoji-dark-uk-search.png')
            esc_before = client_log.read_text().count('ESC')
            wait('no toast before Escape', lambda: emoji_state()['active_notifications'] == 0, timeout=3.0)
            send_key(d, 'Escape')
            wait('closed on Escape', lambda: not emoji_state()['open'])
            time.sleep(0.1)
            assert emoji_state()['active_notifications'] == 0, "Escape must not show a copy toast!"
            assert read_clipboard(d, verify_win).decode('utf-8') == saved_clip, "Escape altered clipboard!"
            assert client_log.read_text().count('ESC') == esc_before, "Escape leaked to client!"
            print('PASS: Kaomoji/Symbols nav, search<->grid transitions, empty search, EN/UK search, Escape preserves clipboard & no toast', flush=True)

            # 7. Move with Super+LMB, Super+RMB does not resize, persists across reopen & WM restart, disconnected recovery.
            send_key(d, 'h', ('Super_L',))
            st_m = wait('open for move', lambda: emoji_state() if emoji_state()['open'] else None)
            orig_x, orig_y = st_m['x'], st_m['y']
            drag(d, 'Super_L', 1, orig_x + 40, orig_y + 20, orig_x - 220, orig_y + 140)
            moved = wait('emoji dragged', lambda: emoji_state() if emoji_state()['x'] < orig_x - 150 else None)
            assert moved['has_saved_position'] is True
            assert moved['width'] == 396 and moved['height'] == 356
            # Super+RMB must not resize.
            drag(d, 'Super_L', 3, moved['x'] + moved['width'] - 10, moved['y'] + moved['height'] - 10,
                 moved['x'] + moved['width'] + 80, moved['y'] + moved['height'] + 80)
            time.sleep(0.06)
            after_rmb = emoji_state()
            assert after_rmb['width'] == 396 and after_rmb['height'] == 356, after_rmb
            send_key(d, 'Escape')
            wait('closed after drag', lambda: not emoji_state()['open'])
            # Reopen -> same position.
            send_key(d, 'h', ('Super_L',))
            reopen = wait('restored on reopen', lambda: emoji_state() if emoji_state()['open'] else None)
            assert abs(reopen['x'] - moved['x']) <= 2 and abs(reopen['y'] - moved['y']) <= 2, (reopen, moved)
            send_key(d, 'Escape')
            wait('closed before restart', lambda: not emoji_state()['open'])
            # Restart WM -> position persisted!
            wm.terminate(); wm.wait(timeout=5); wm_log.close()
            wm, wm_log = start_wm()
            send_key(d, 'h', ('Super_L',))
            restarted = wait('restored after restart', lambda: emoji_state() if emoji_state()['open'] else None)
            assert abs(restarted['x'] - moved['x']) <= 2 and abs(restarted['y'] - moved['y']) <= 2, (restarted, moved)
            send_key(d, 'Escape')
            wait('closed before custom move binding', lambda: not emoji_state()['open'])
            # Custom mouse.swap=ALT+BTN1 works!
            cfg.write_text(cfg.read_text().replace('mouse.swap=SUPER+BTN1', 'mouse.swap=ALT+BTN1'))
            ctl('reload')
            send_key(d, 'h', ('Super_L',))
            st_c = wait('open for custom drag', lambda: emoji_state() if emoji_state()['open'] else None)
            drag(d, 'Alt_L', 1, st_c['x'] + 40, st_c['y'] + 20, st_c['x'] - 120, st_c['y'] + 30)
            wait('moved with custom ALT+BTN1', lambda: emoji_state()['x'] < st_c['x'] - 60)
            send_key(d, 'Escape')
            wait('closed after custom drag', lambda: not emoji_state()['open'])
            # Disconnected monitor geometry recovers to top-right.
            wm.terminate(); wm.wait(timeout=5); wm_log.close()
            (data_dir / 'emoji_geometry').write_text('3800 2400 DISCONNECTED-DP-9\n')
            wm, wm_log = start_wm()
            send_key(d, 'h', ('Super_L',))
            rec = wait('recovered top-right', lambda: emoji_state() if emoji_state()['open'] else None)
            assert 0 <= rec['x'] and rec['x'] + rec['width'] + 2 <= 1280, rec
            assert rec['x'] >= 1280 - rec['width'] - 20 and 26 <= rec['y'] <= 48, rec
            send_key(d, 'Escape')
            wait('closed after recovery', lambda: not emoji_state()['open'])
            print('PASS: mouse.swap move, no RMB resize, reopen/restart persistence, custom binding & disconnected recovery', flush=True)

            # 8. Notepad + Emoji Picker Escape priority (held Escape closes only Emoji Picker).
            send_key(d, 'n', ('Super_L',))
            wait('notepad open', lambda: notepad_state()['open'] is True)
            send_key(d, 'h', ('Super_L',))
            wait('emoji open over notepad', lambda: emoji_state()['open'] is True)
            escape = d.keysym_to_keycode(XK.string_to_keysym('Escape'))
            xtest.fake_input(d, X.KeyPress, escape)
            d.sync()
            wait('only emoji closed on first Escape', lambda: not emoji_state()['open'] and notepad_state()['open'])
            time.sleep(0.85)
            assert notepad_state()['open'], 'held Escape also closed Notepad'
            xtest.fake_input(d, X.KeyRelease, escape)
            d.sync()
            send_key(d, 'Escape')
            wait('notepad closed on second Escape', lambda: not notepad_state()['open'])
            print('PASS: Escape priority over Notepad with repeat suppression', flush=True)

            # 9. Light theme screenshot.
            if SHOTS:
                cfg.write_text(cfg.read_text().replace('bar.background=0x1e1e2e', 'bar.background=0xf5f5f8')
                               .replace('bar.foreground=0xcdd6f4', 'bar.foreground=0x1e1e2e')
                               .replace('bar.active=0x89b4fa', 'bar.active=0x6d4aff'))
                ctl('reload')
                time.sleep(0.1)
                send_key(d, 'h', ('Super_L',))
                st_l = wait('light theme open', lambda: emoji_state() if emoji_state()['open'] else None)
                click(d, st_l['x'] + 10 + 1 * cat_w + cat_w // 2, st_l['y'] + 63)
                wait('light smileys ready', lambda: emoji_state()['category'] == 1 and emoji_state()['query'] == '')
                time.sleep(0.08)
                pixels(d, d.create_resource_object('window', st_l['window'])).save(SHOTS / 'emoji-light-smileys.png')
                send_key(d, 'Escape')
                wait('light closed', lambda: not emoji_state()['open'])

            # 10. 50 open/select/close cycles FD stability.
            fd_dir = Path(f'/proc/{wm.pid}/fd')
            fd_before = len(list(fd_dir.iterdir()))
            for _ in range(50):
                ctl('dispatch', 'emoji_toggle')
                wait('open cycle', lambda: emoji_state()['open'])
                send_key(d, 'Return')
                wait('close cycle', lambda: not emoji_state()['open'])
            fd_after = len(list(fd_dir.iterdir()))
            assert fd_after <= fd_before + 2, f"FD leak detected: {fd_before} -> {fd_after}"
            print(f'PASS: 50 open/select/close cycles FD stable ({fd_before} -> {fd_after})', flush=True)

            # 11. Recently used persisted & default-category threshold (4 unique -> Smileys, 5+ -> Recent, repeated Super+H keeps current).
            recent_file = data_dir / 'emoji_recent'
            assert recent_file.exists() and len(recent_file.read_text(encoding='utf-8').splitlines()) >= 1
            print('PASS: recently used persisted locally', flush=True)

            # Test threshold = 4 unique entries (from 6 raw lines incl. skin-tone duplicates) -> Smileys (1)!
            wm.terminate(); wm.wait(timeout=5); wm_log.close()
            recent_file.write_text('👍🏽\n👍🏻\n😀\n😎\nΩ\n', encoding='utf-8')  # 4 unique after normalization!
            wm, wm_log = start_wm()
            send_key(d, 'h', ('Super_L',))
            t4 = wait('open with 4 unique recents', lambda: emoji_state() if emoji_state()['open'] else None)
            assert t4['recent_count'] == 4 and t4['category'] == 1, f"4 unique recents must open Smileys: {t4}"
            send_key(d, 'Escape')
            wait('closed after 4-recent check', lambda: not emoji_state()['open'])

            # Test threshold = 5 unique entries -> Recent (0) after restart!
            wm.terminate(); wm.wait(timeout=5); wm_log.close()
            recent_file.write_text('👍🏽\n😀\n😎\nΩ\n:3\n', encoding='utf-8')  # 5 unique after normalization!
            wm, wm_log = start_wm()
            send_key(d, 'h', ('Super_L',))
            t5 = wait('open with 5 unique recents', lambda: emoji_state() if emoji_state()['open'] else None)
            assert t5['recent_count'] == 5 and t5['category'] == 0 and t5['selected'] == 0, f"5 unique recents must open Recent: {t5}"
            # Switching category while open and pressing Super+H again must NOT jump back to Recent!
            click(d, t5['x'] + 10 + 10 * cat_w + cat_w // 2, t5['y'] + 63)
            wait('switched to symbols', lambda: emoji_state()['category'] == 10)
            send_key(d, 'h', ('Super_L',))
            time.sleep(0.08)
            assert emoji_state()['category'] == 10, "Repeated Super+H unexpectedly changed category while open!"
            send_key(d, 'Escape')
            wait('closed after 5-recent check', lambda: not emoji_state()['open'])

            # Test >5 unique entries + Do Not Disturb (notifications.enabled=false) suppresses copy toast.
            recent_file.write_text('👍\n😀\n😎\nΩ\n:3\n🚀\n', encoding='utf-8')
            cfg.write_text(cfg.read_text() + '\nnotifications.enabled=false\n')
            wm.terminate(); wm.wait(timeout=5); wm_log.close()
            wm, wm_log = start_wm()
            send_key(d, 'h', ('Super_L',))
            t6 = wait('open with 6 unique recents', lambda: emoji_state() if emoji_state()['open'] else None)
            assert t6['recent_count'] == 6 and t6['category'] == 0, t6
            send_key(d, 'Return')
            dnd_closed = wait('closed under DND', lambda: emoji_state() if not emoji_state()['open'] else None)
            assert dnd_closed['last_action'] == 'copied' and dnd_closed['active_notifications'] == 0, f"DND failed to suppress toast: {dnd_closed}"
            print('PASS: Recently Used threshold (0, 4, 5, 6), skin-tone normalization, restart persistence, DND suppression', flush=True)

            if DUAL:
                # Reset saved position to test fresh top-right on second monitor.
                (data_dir / 'emoji_geometry').unlink(missing_ok=True)
                wm.terminate(); wm.wait(timeout=5); wm_log.close()
                wm, wm_log = start_wm()
                output(['--mode', '1280x800', '--right-of', 'screen'])
                wait('second output', lambda: len(json.loads(ctl('monitors'))) == 2)
                d.screen().root.warp_pointer(1920, 400)
                d.sync()
                time.sleep(0.1)
                send_key(d, 'h', ('Super_L',))
                second = wait('picker on second output', lambda: emoji_state() if emoji_state()['open'] else None)
                assert 1280 <= second['x'] and second['x'] + second['width'] + 2 <= 2560, second
                output(['--off'])
                wait('open picker relocated after output removal',
                     lambda: emoji_state()['open'] and emoji_state()['x'] + emoji_state()['width'] + 2 <= 1280)
                send_key(d, 'Escape')
                wait('closed after hotplug', lambda: not emoji_state()['open'])
                print('PASS: live second-output top-right placement and removal recovery', flush=True)

            # 12. Session lock safely dismisses Emoji Picker.
            ctl('dispatch', 'emoji_toggle')
            wait('picker open before lock', lambda: emoji_state()['open'])
            ctl('dispatch', 'lock')
            wait('lock screen dismisses emoji picker', lambda: not emoji_state()['open'])
            print('PASS: session lock dismisses emoji picker', flush=True)

            print('ALL EMOJI PICKER LIVE TESTS PASSED', flush=True)
        finally:
            if client and client.poll() is None:
                client.terminate()
                client.wait(timeout=3)
            if clip_proc and clip_proc.poll() is None:
                clip_proc.terminate()
                clip_proc.wait(timeout=3)
            if wm.poll() is None:
                wm.terminate()
                wm.wait(timeout=5)
            wm_log.close()


if __name__ == '__main__':
    run_suite()
