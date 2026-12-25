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
        time.sleep(0.02)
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
    time.sleep(0.025)
    xtest.fake_input(d, X.ButtonRelease, button)
    d.sync()
    time.sleep(0.03)


def pixels(d, win):
    g = win.get_geometry()
    raw = win.get_image(0, 0, g.width, g.height, X.ZPixmap, 0xffffff)
    return Image.frombytes('RGB', (g.width, g.height), raw.data, 'raw', 'BGRX')


def make_client_script():
    return r"""
import sys, time
from Xlib import X, XK, Xatom, display
d = display.Display()
s = d.screen()
w = s.root.create_window(50, 50, 420, 280, 1, s.root_depth, X.InputOutput, X.CopyFromParent,
                         background_pixel=0x222233,
                         event_mask=X.KeyPressMask | X.FocusChangeMask | X.ExposureMask)
w.set_wm_name('EmojiTargetClient')
w.set_wm_class('emojitarget', 'EmojiTarget')
w.map()
clip_atom = d.intern_atom('CLIPBOARD')
utf8_atom = d.intern_atom('UTF8_STRING')
prop_atom = d.intern_atom('TARGET_PASTE')
ctrl_v = []
escapes = []
pastes = []
d.sync()
log = open(sys.argv[1], 'w', buffering=1)
log.write(f"WIN {w.id}\n")
while True:
    e = d.next_event()
    if e.type == X.KeyPress:
        ks = d.keycode_to_keysym(e.detail, 0)
        if ks == XK.XK_Escape:
            escapes.append(time.monotonic())
            log.write("ESC\n")
        elif (e.state & X.ControlMask) and ks == XK.XK_v:
            w.convert_selection(clip_atom, utf8_atom, prop_atom, X.CurrentTime)
            d.sync()
    elif e.type == X.SelectionNotify and e.property == prop_atom:
        prop = w.get_full_property(prop_atom, utf8_atom)
        if prop and prop.value:
            val = bytes(prop.value).decode('utf-8', errors='replace')
            log.write(f"PASTE {val}\n")
"""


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
        wm_log = (root / 'wm.log').open('w')
        wm = sp.Popen([WM], env=env, stdout=wm_log, stderr=sp.STDOUT)
        client_log = root / 'client.log'
        client_script = root / 'client.py'
        client_script.write_text(make_client_script())
        client = None
        clip_proc = None
        seed_proc = None
        try:
            wait('wm ready', lambda: '[INFO] ready' in (root / 'wm.log').read_text())
            d = display.Display()

            # Start clipboard keeper to verify transient paste doesn't pollute history.
            if Path(CLIP).is_file():
                clip_proc = sp.Popen([CLIP, '--daemon'], env=env, stdout=sp.DEVNULL, stderr=sp.DEVNULL)
                wait('clipboard daemon', lambda: sp.run([CLIP, '--status'], env=env, stdout=sp.DEVNULL, stderr=sp.DEVNULL).returncode == 0)
                assert clip_proc.poll() is None, "test clipboard daemon exited (external manager took over?)"

            # Seed clipboard with user's existing text so we verify preservation!
            owner_win = d.screen().root.create_window(-10, -10, 1, 1, 0, d.screen().root_depth)
            seed_text = 'USER_CLIPBOARD_KEEP_ME'
            seed_script = root / 'seed_clip.py'
            seed_script.write_text(f"""
from Xlib import X, Xatom, display
from Xlib.protocol import event as xevent
d = display.Display()
w = d.screen().root.create_window(-10, -10, 1, 1, 0, d.screen().root_depth)
clip = d.intern_atom('CLIPBOARD')
utf8 = d.intern_atom('UTF8_STRING')
targets = d.intern_atom('TARGETS')
png = d.intern_atom('image/png')
w.set_selection_owner(clip, X.CurrentTime)
d.sync()
data = {seed_text!r}.encode('utf-8')
while True:
    e = d.next_event()
    if e.type == X.SelectionRequest:
        prop = e.property or e.target
        if e.target == targets:
            e.requestor.change_property(prop, Xatom.ATOM, 32, [targets, utf8, png])
        elif e.target == utf8:
            e.requestor.change_property(prop, utf8, 8, data)
        elif e.target == png:
            e.requestor.change_property(prop, png, 8, bytes(range(256)) * 40)
        else:
            prop = X.NONE
        ev = xevent.SelectionNotify(time=e.time, requestor=e.requestor, selection=e.selection, target=e.target, property=prop)
        e.requestor.send_event(ev)
        d.sync()
    elif e.type == X.SelectionClear:
        break
""")
            seed_proc = sp.Popen([sys.executable, str(seed_script)], env=env)
            time.sleep(0.15)

            # Launch external target client window.
            client = sp.Popen([sys.executable, str(client_script), str(client_log)], env=env)
            wait('target client mapped', lambda: client_log.exists() and 'WIN ' in client_log.read_text())
            target_id = int(client_log.read_text().splitlines()[0].split()[1])
            target_win = d.create_resource_object('window', target_id)
            wait('target client focused', lambda: d.get_input_focus().focus == target_win)

            # 1. Open with Super+H near bottom-right corner -> verify edge clamping & no focus steal!
            d.screen().root.warp_pointer(1260, 780)
            d.sync()
            send_key(d, 'h', ('Super_L',))
            st = wait('emoji open via Super+H', lambda: emoji_state() if emoji_state()['open'] else None)
            assert st['total_count'] >= 4000, st
            assert st['x'] + st['width'] <= 1280 and st['y'] + st['height'] <= 800, st
            assert st['y'] >= 26, st
            assert st['search_focused'] is False, st
            assert d.get_input_focus().focus == target_win, "Opening Emoji Picker stole focus!"
            assert st['cols'] == 8, f"Expected 8 emoji cols, got {st}"
            print('PASS: Super+H open, edge clamp, 8-col emoji grid, no focus steal', flush=True)

            # 2. Repeated Super+H must keep picker open (not toggle closed or duplicate).
            send_key(d, 'h', ('Super_L',))
            time.sleep(0.12)
            assert emoji_state()['open'] is True
            assert emoji_state()['window'] == st['window']

            # 3. Hovering picker/search must NOT steal focus!
            click_x = st['x'] + 40
            click_y = st['y'] + 24
            d.screen().root.warp_pointer(click_x, click_y)
            d.sync()
            time.sleep(0.08)
            assert emoji_state()['search_focused'] is False
            assert d.get_input_focus().focus == target_win
            print('PASS: hover over search never steals focus & repeat Super+H keeps open', flush=True)

            # Screenshot dark emoji grid.
            picker_win = d.create_resource_object('window', st['window'])
            if SHOTS:
                SHOTS.mkdir(parents=True, exist_ok=True)
                time.sleep(0.08)
                pixels(d, picker_win).save(SHOTS / 'emoji-dark-smileys.png')

            # 4. Click first emoji -> injects into external client, keeps picker OPEN, updates recent!
            click(d, st['x'] + 32, st['y'] + 102)
            wait('external client received paste', lambda: 'PASTE ' in client_log.read_text())
            assert emoji_state()['open'] is True, "Selecting item closed picker!"
            assert emoji_state()['recent_count'] >= 1
            first_paste = next(l[6:] for l in client_log.read_text().splitlines() if l.startswith('PASTE '))
            assert first_paste, first_paste
            print(f'PASS: external async X11 insertion ({first_paste!r}) kept picker open', flush=True)

            click(d, st['x'] + 80, st['y'] + 102)
            wait('second paste queued', lambda: client_log.read_text().count('PASTE ') == 2)
            manager = d.get_selection_owner(d.intern_atom('CLIPBOARD_MANAGER'))
            clipboard_atom = d.intern_atom('CLIPBOARD')
            wait('clipboard keeper restored its formats', lambda: d.get_selection_owner(clipboard_atom) == manager)
            check_prop = d.intern_atom('VERIFY_CLIP')
            verify_win = d.screen().root.create_window(-20, -20, 1, 1, 0, d.screen().root_depth)

            def read_clipboard(name):
                atom = d.intern_atom(name)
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

            assert read_clipboard('UTF8_STRING').decode() == seed_text
            assert read_clipboard('image/png') == bytes(range(256)) * 40
            if clip_proc:
                hist = sp.check_output([CLIP, '--history'], env=env, text=True)
                assert first_paste not in hist, f"Transient emoji polluted clipboard history: {hist!r}"
            print('PASS: clipboard preserved & transient emoji excluded from clipboard history', flush=True)

            # 5. Category switching: Kaomoji (cat 9) and Symbols (cat 10).
            cat_w = (396 - 20) // 11
            click(d, st['x'] + 10 + 9 * cat_w + cat_w // 2, st['y'] + 63)
            kao = wait('kaomoji category', lambda: emoji_state() if emoji_state()['category'] == 9 else None)
            assert kao['cols'] >= 3, f"Kaomoji must not be 1-column list: {kao}"
            if SHOTS:
                time.sleep(0.08)
                pixels(d, picker_win).save(SHOTS / 'emoji-dark-kaomoji.png')

            click(d, st['x'] + 10 + 10 * cat_w + cat_w // 2, st['y'] + 63)
            sym = wait('symbols category', lambda: emoji_state() if emoji_state()['category'] == 10 else None)
            assert sym['cols'] >= 10, f"Symbols expected 10-12 cols: {sym}"
            if SHOTS:
                time.sleep(0.08)
                pixels(d, picker_win).save(SHOTS / 'emoji-dark-symbols.png')
            print(f"PASS: category grid densities (kaomoji={kao['cols']} cols, symbols={sym['cols']} cols)", flush=True)

            # 6. Click search field -> gains focus, EN & UK search work, FFM doesn't steal search focus!
            click(d, st['x'] + 60, st['y'] + 24)
            wait('search focused', lambda: emoji_state()['search_focused'] is True)
            assert d.get_input_focus().focus == picker_win
            # Move mouse away over target client -> FFM must NOT steal search focus!
            d.screen().root.warp_pointer(120, 120)
            d.sync()
            time.sleep(0.1)
            assert emoji_state()['search_focused'] is True
            assert d.get_input_focus().focus == picker_win
            # Type English query "ukraine"
            sp.run(['xdotool', 'type', '--clearmodifiers', '--delay', '0', '--', 'ukraine'], env=env, check=True)
            en_res = wait('EN search results', lambda: emoji_state() if emoji_state()['query'] == 'ukraine' and emoji_state()['visible_count'] > 0 else None)
            # Clear search & test Ukrainian query "кіт"
            send_key(d, 'a', ('Control_L',))
            send_key(d, 'BackSpace')
            sp.run(['xdotool', 'type', '--clearmodifiers', '--delay', '35', '--', 'кіт'], env=env, check=True)
            uk_res = wait('UK search results', lambda: emoji_state() if emoji_state()['query'] == 'кіт' and emoji_state()['visible_count'] > 0 else None)
            if SHOTS:
                time.sleep(0.08)
                pixels(d, picker_win).save(SHOTS / 'emoji-dark-uk-search.png')
            print(f"PASS: EN ('ukraine'={en_res['visible_count']}) and UK ('кіт'={uk_res['visible_count']}) search + FFM protection", flush=True)

            # 7. Clicking outside keeps picker OPEN and drops search focus.
            click(d, 100, 100)
            wait('click outside clears search focus', lambda: emoji_state()['open'] is True and emoji_state()['search_focused'] is False)
            # Clicking search again reliably restores focus.
            click(d, st['x'] + 60, st['y'] + 24)
            wait('search re-focused', lambda: emoji_state()['search_focused'] is True)
            print('PASS: click outside keeps picker open & search re-focus works', flush=True)

            # 8. Global Escape interception: closes picker, does NOT reach target client!
            esc_before = client_log.read_text().count('ESC')
            send_key(d, 'Escape')
            wait('picker closed on Escape', lambda: not emoji_state()['open'])
            time.sleep(0.1)
            assert client_log.read_text().count('ESC') == esc_before, "Escape leaked to underlying client!"
            print('PASS: global Escape closes picker without leaking to client', flush=True)

            # 9. Destroyed target must leave the clipboard and other windows alone.
            send_key(d, 'h', ('Super_L',))
            st2 = wait('picker reopened', lambda: emoji_state() if emoji_state()['open'] else None)
            client.terminate()
            client.wait(timeout=4)
            client = None
            time.sleep(0.1)
            click(d, st2['x'] + 32, st2['y'] + 102)
            wait('destroyed target rejected', lambda: emoji_state()['last_action'] == 'blocked')
            assert read_clipboard('UTF8_STRING').decode() == seed_text
            assert read_clipboard('image/png') == bytes(range(256)) * 40
            print('PASS: destroyed target leaves clipboard and other windows alone', flush=True)
            send_key(d, 'Escape')
            wait('picker closed', lambda: not emoji_state()['open'])

            # 10. Notepad + Emoji Picker Escape priority & direct insertion.
            send_key(d, 'n', ('Super_L',))
            wait('notepad open', lambda: notepad_state()['open'] is True)
            send_key(d, 'h', ('Super_L',))
            st3 = wait('emoji open over notepad', lambda: emoji_state() if emoji_state()['open'] and emoji_state()['target_notepad'] else None)
            click(d, st3['x'] + 32, st3['y'] + 102)
            click(d, st3['x'] + 80, st3['y'] + 102)
            wait('notepad received 2 direct insertions', lambda: len(notepad_state()['text']) == 2)
            assert emoji_state()['open'] is True and notepad_state()['open'] is True
            # Keep Escape pressed beyond the keyboard's repeat delay.
            escape = d.keysym_to_keycode(XK.string_to_keysym('Escape'))
            xtest.fake_input(d, X.KeyPress, escape)
            d.sync()
            wait('only emoji closed on first Escape', lambda: not emoji_state()['open'] and notepad_state()['open'])
            time.sleep(.85)
            assert notepad_state()['open'], 'held Escape also closed Notepad'
            xtest.fake_input(d, X.KeyRelease, escape)
            d.sync()
            # Second Escape closes Notepad!
            send_key(d, 'Escape')
            wait('notepad closed on second Escape', lambda: not notepad_state()['open'])
            print('PASS: Notepad direct insertion + Escape priority', flush=True)

            # 11. Light theme visual verification.
            if SHOTS:
                cfg.write_text(cfg.read_text().replace('bar.background=0x1e1e2e', 'bar.background=0xf5f5f8')
                               .replace('bar.foreground=0xcdd6f4', 'bar.foreground=0x1e1e2e')
                               .replace('bar.active=0x89b4fa', 'bar.active=0x6d4aff'))
                ctl('reload')
                time.sleep(0.1)
                send_key(d, 'h', ('Super_L',))
                st_l = wait('light theme emoji open', lambda: emoji_state() if emoji_state()['open'] else None)
                # Clear prior search query so the light-theme shot shows the smileys grid.
                click(d, st_l['x'] + 60, st_l['y'] + 24)
                send_key(d, 'a', ('Control_L',))
                send_key(d, 'BackSpace')
                cat_w = (396 - 20) // 11
                click(d, st_l['x'] + 10 + 1 * cat_w + cat_w // 2, st_l['y'] + 63)
                wait('light theme smileys ready', lambda: emoji_state()['category'] == 1 and emoji_state()['query'] == '')
                click(d, 40, 40)
                time.sleep(0.1)
                pixels(d, d.create_resource_object('window', st_l['window'])).save(SHOTS / 'emoji-light-smileys.png')
                send_key(d, 'Escape')
                wait('light theme closed', lambda: not emoji_state()['open'])

            # 12. Repeated open/close leak check (50 cycles).
            fd_dir = Path(f'/proc/{wm.pid}/fd')
            fd_before = len(list(fd_dir.iterdir()))
            for _ in range(50):
                ctl('dispatch', 'emoji_toggle')
                wait('open', lambda: emoji_state()['open'])
                send_key(d, 'Escape')
                wait('close', lambda: not emoji_state()['open'])
            fd_after = len(list(fd_dir.iterdir()))
            assert fd_after <= fd_before + 2, f"FD leak detected: {fd_before} -> {fd_after}"
            print(f'PASS: 50 open/close cycles FD stable ({fd_before} -> {fd_after})', flush=True)

            # 13. Recently used persisted to disk.
            recent_file = data_dir / 'emoji_recent'
            assert recent_file.exists() and len(recent_file.read_text(encoding='utf-8').splitlines()) >= 1
            print('PASS: recently used persisted locally', flush=True)

            if DUAL:
                output(['--mode', '1280x800', '--right-of', 'screen'])
                wait('second output', lambda: len(json.loads(ctl('monitors'))) == 2)
                d.screen().root.warp_pointer(2510, 775)
                d.sync()
                send_key(d, 'h', ('Super_L',))
                second = wait('picker on second output', lambda: emoji_state() if emoji_state()['open'] else None)
                assert 1280 <= second['x'] and second['x'] + second['width'] + 2 <= 2560, second
                output(['--off'])
                wait('open picker relocated after output removal',
                     lambda: emoji_state()['open'] and emoji_state()['x'] + emoji_state()['width'] + 2 <= 1280)
                send_key(d, 'Escape')
                wait('picker closed after hotplug', lambda: not emoji_state()['open'])
                print('PASS: live second-output placement and removal', flush=True)

            # 14. Session lock safely dismisses Emoji Picker.
            ctl('dispatch', 'emoji_toggle')
            wait('picker open before lock', lambda: emoji_state()['open'])
            ctl('dispatch', 'lock')
            wait('lock screen dismisses emoji picker', lambda: not emoji_state()['open'])
            print('PASS: session lock dismisses emoji picker', flush=True)

            seed_proc.terminate()
            seed_proc.wait(timeout=3)
            print('ALL EMOJI PICKER LIVE TESTS PASSED', flush=True)
        finally:
            if seed_proc and seed_proc.poll() is None:
                seed_proc.terminate()
                seed_proc.wait(timeout=3)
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
