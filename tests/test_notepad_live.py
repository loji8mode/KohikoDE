"""Live Xvfb regression test for KohikoDE's improved Notepad."""
import json
import os
from pathlib import Path
import subprocess as sp
import sys
import tempfile
import time

from PIL import Image
from Xlib import X, XK, display, error
from Xlib.ext import xtest

WM, CTL = (str(Path(a).resolve()) for a in sys.argv[1:3])
SHOTS = Path(os.environ['KOHIKO_NOTEPAD_SHOTS']) if os.environ.get('KOHIKO_NOTEPAD_SHOTS') else None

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
            v = fn()
            if v:
                return v
        except (error.BadWindow, sp.SubprocessError, ValueError) as exc:
            last = exc
        time.sleep(0.02)
    raise AssertionError(f"timeout waiting for {label} (last={last})")


def ctl(*args):
    return sp.check_output([CTL, *args], text=True, timeout=4, stderr=sp.DEVNULL).strip()


def np_state():
    return json.loads(ctl('notepad'))


def send_key(d, sym, mods=()):
    held = []
    for m in mods:
        kc = d.keysym_to_keycode(XK.string_to_keysym(m))
        held.append(kc)
        xtest.fake_input(d, X.KeyPress, kc)
    kc = d.keysym_to_keycode(XK.string_to_keysym(sym))
    xtest.fake_input(d, X.KeyPress, kc)
    d.sync()
    xtest.fake_input(d, X.KeyRelease, kc)
    for m in reversed(held):
        xtest.fake_input(d, X.KeyRelease, m)
    d.sync()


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
    time.sleep(0.05)


def run_suite():
    prepare_display()
    with tempfile.TemporaryDirectory(prefix='kohiko-notepad-live-') as td:
        root = Path(td)
        cfg_dir = root / ('profile' if MODE == 'Adaptive' else '.config') / 'kohiko'
        note_file = root / '.config' / 'kohiko' / 'notepad.txt'
        data_dir = root / '.local' / 'share' / 'kohiko'
        cfg_dir.mkdir(parents=True)
        note_file.parent.mkdir(parents=True, exist_ok=True)
        note_file.write_text('Existing note 📝\n', encoding='utf-8')
        data_dir.mkdir(parents=True)
        (root / 'runtime').mkdir(mode=0o700)
        (root / 'xdg-config-dirs').mkdir(parents=True)
        cfg = cfg_dir / 'kohiko.conf'
        cfg.write_text(
            'workspace.count=4\n'
            'auto_start_programs=\n'
            f'general.window_management_mode={MODE}\n'
            'mouse.swap=SUPER+BTN1\n'
            'mouse.resize=SUPER+BTN3\n'
            'bind=SUPER+N notepad_toggle\n'
            'bind=SUPER+H emoji_toggle\n'
        )
        env = dict(
            os.environ,
            HOME=str(root),
            XDG_CONFIG_HOME=str(cfg_dir.parent),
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

        wm, log = start_wm()
        try:
            d = display.Display()

            # 1. Super+N opens and closes Notepad.
            send_key(d, 'n', ('Super_L',))
            st = wait('notepad open', lambda: np_state() if np_state()['open'] else None)
            assert not st['has_saved_geometry']
            assert st['text'] == 'Existing note 📝\n'
            assert d.get_input_focus().focus.get_geometry().border_width == 0
            send_key(d, 'n', ('Super_L',))
            wait('notepad closed with Super+N', lambda: not np_state()['open'])

            # 2. Reopen, move with Super+LMB, resize with Super+RMB.
            send_key(d, 'n', ('Super_L',))
            st = wait('notepad reopened', lambda: np_state() if np_state()['open'] else None)
            drag(d, 'Super_L', 1, st['x'] + 60, st['y'] + 40, st['x'] + 200, st['y'] + 120)
            moved = wait('notepad moved', lambda: np_state() if np_state()['x'] > st['x'] + 80 else None)
            assert moved['has_saved_geometry']

            drag(d, 'Super_L', 3, moved['x'] + moved['width'] - 15, moved['y'] + moved['height'] - 15,
                 moved['x'] + moved['width'] + 60, moved['y'] + moved['height'] + 40)
            resized = wait('notepad resized bigger', lambda: np_state() if np_state()['width'] > moved['width'] + 30 else None)
            assert resized['height'] > moved['height'] + 20

            # Shrink below minimum to confirm min clamp (220x140).
            drag(d, 'Super_L', 3, resized['x'] + resized['width'] - 15, resized['y'] + resized['height'] - 15,
                 resized['x'] + 20, resized['y'] + 20)
            minned = wait('notepad min clamped', lambda: np_state() if np_state()['width'] == 220 and np_state()['height'] == 140 else None)
            # Resize back to a comfortable wrapped size.
            drag(d, 'Super_L', 3, minned['x'] + minned['width'] - 15, minned['y'] + minned['height'] - 15,
                 minned['x'] + 380, minned['y'] + 240)
            final_g = wait('notepad resized for text', lambda: np_state() if np_state()['width'] >= 340 else None)
            print(f"PASS: Super+LMB move & Super+RMB resize + min clamp ({final_g['width']}x{final_g['height']})", flush=True)

            # 3. Type wrapped UTF-8 text & save on Escape close.
            sp.run(['xdotool', 'type', '--clearmodifiers', '--delay', '35', '--',
                    'Привіт KohikoDE 1.1.0! Long wrapped line check for automatic Pango reflow.'], env=env, check=True)
            wait('typed text present', lambda: 'KohikoDE 1.1.0!' in np_state()['text'])
            # Open Emoji Picker beside Notepad, select an emoji (copy-and-close), then paste with Ctrl+V.
            send_key(d, 'h', ('Super_L',))
            est = wait('emoji open over notepad', lambda: json.loads(ctl('emoji')) if json.loads(ctl('emoji'))['open'] else None)
            if SHOTS:
                SHOTS.mkdir(parents=True, exist_ok=True)
                time.sleep(0.06)
                g = d.screen().root.get_geometry()
                raw = d.screen().root.get_image(0, 0, g.width, g.height, X.ZPixmap, 0xffffff)
                Image.frombytes('RGB', (g.width, g.height), raw.data, 'raw', 'BGRX').save(SHOTS / 'notepad-and-emoji.png')
            send_key(d, 'Return')
            emoji_closed = wait('emoji closed on Enter', lambda: json.loads(ctl('emoji')) if not json.loads(ctl('emoji'))['open'] else None)
            copied = emoji_closed['last_copied']
            assert copied, emoji_closed
            send_key(d, 'v', ('Control_L',))
            wait('pasted emoji into notepad', lambda: copied in np_state()['text'])
            # Verify Escape priority when both are open (first Escape closes emoji, second closes notepad).
            send_key(d, 'h', ('Super_L',))
            wait('emoji reopened over notepad', lambda: json.loads(ctl('emoji'))['open'])
            send_key(d, 'Escape')
            wait('emoji closed', lambda: not json.loads(ctl('emoji'))['open'])
            assert np_state()['open']
            send_key(d, 'Escape')
            wait('notepad closed', lambda: not np_state()['open'])
            assert note_file.exists() and 'KohikoDE 1.1.0!' in note_file.read_text(encoding='utf-8')
            assert copied in note_file.read_text(encoding='utf-8')
            saved_text = note_file.read_text(encoding='utf-8')
            print('PASS: UTF-8 note + copied emoji pasted and saved on close', flush=True)

            # 4. Restart WM and verify geometry & text persistence!
            wm.terminate()
            wm.wait(timeout=5)
            log.close()
            wm, log = start_wm()
            send_key(d, 'n', ('Super_L',))
            reopened = wait('notepad restored after restart', lambda: np_state() if np_state()['open'] else None)
            assert reopened['has_saved_geometry']
            assert abs(reopened['x'] - final_g['x']) <= 2 and abs(reopened['y'] - final_g['y']) <= 2, (reopened, final_g)
            assert abs(reopened['width'] - final_g['width']) <= 2 and abs(reopened['height'] - final_g['height']) <= 2
            assert reopened['text'] == saved_text
            print('PASS: geometry and note content persisted across WM restart', flush=True)

            # 5. Out-of-bounds saved geometry (disconnected monitor) clamps safely into visible screen!
            send_key(d, 'Escape')
            wait('notepad closed', lambda: not np_state()['open'])
            wm.terminate()
            wm.wait(timeout=5)
            log.close()
            (data_dir / 'notepad_geometry').write_text('3800 2400 400 300 DISCONNECTED-DP-9\n')
            wm, log = start_wm()
            send_key(d, 'n', ('Super_L',))
            clamped = wait('notepad clamped on disconnected monitor', lambda: np_state() if np_state()['open'] else None)
            assert 0 <= clamped['x'] and clamped['x'] + clamped['width'] <= 1280, clamped
            assert 26 <= clamped['y'] and clamped['y'] + clamped['height'] <= 800, clamped
            print(f"PASS: disconnected monitor recovery clamped to ({clamped['x']},{clamped['y']} {clamped['width']}x{clamped['height']})", flush=True)

            # 6. Custom mouse bindings (ALT+BTN1 / ALT+BTN3) move/resize Notepad!
            cfg.write_text(cfg.read_text().replace('mouse.swap=SUPER+BTN1', 'mouse.swap=ALT+BTN1')
                           .replace('mouse.resize=SUPER+BTN3', 'mouse.resize=ALT+BTN3'))
            ctl('reload')
            time.sleep(0.08)
            drag(d, 'Alt_L', 1, clamped['x'] + 40, clamped['y'] + 40, max(20, clamped['x'] - 100), max(40, clamped['y'] - 60))
            alt_moved = wait('ALT+BTN1 moved notepad', lambda: np_state() if np_state()['x'] < clamped['x'] - 40 else None)
            print(f"PASS: custom ALT+BTN1 binding moved notepad to ({alt_moved['x']},{alt_moved['y']})", flush=True)

            if DUAL:
                output(['--mode', '1280x800', '--right-of', 'screen'])
                wait('second output', lambda: len(json.loads(ctl('monitors'))) == 2)
                drag(d, 'Alt_L', 1, alt_moved['x'] + 40, alt_moved['y'] + 40, 1720, 450)
                wait('notepad moved to second output', lambda: np_state()['x'] >= 1280)
                output(['--off'])
                wait('open notepad clamped when output disappeared',
                     lambda: np_state()['open'] and np_state()['x'] + np_state()['width'] <= 1280)
                print('PASS: live output removal keeps the open note visible', flush=True)
            print('ALL NOTEPAD LIVE TESTS PASSED', flush=True)
        finally:
            if wm.poll() is None:
                wm.terminate()
                wm.wait(timeout=5)
            log.close()


if __name__ == '__main__':
    run_suite()
