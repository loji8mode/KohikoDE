"""Use actual X11 pointer, focus and keyboard state while mapping clients."""
from contextlib import closing
import json
import os
import signal
from pathlib import Path
import subprocess
import sys
import tempfile
import time

from Xlib import X, Xatom, XK, display, protocol
from Xlib.ext import xtest

WM, CTL, MODE, TOPOLOGY = sys.argv[1:]
assert os.environ.get('KOHIKO_TEST_WORKSPACE_FOCUS') == '1'
ACTIVE_PIXEL = 0x2468ac
INACTIVE_PIXEL = 0xba9753


def wait(check, description):
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        if (result := check()):
            return result
        time.sleep(.012)
    raise AssertionError(description)


def run(folder):
    env = os.environ.copy()
    for key in ('HOME', 'XDG_CONFIG_HOME', 'XDG_CONFIG_DIRS', 'XDG_CACHE_HOME',
                'XDG_DATA_HOME', 'XDG_STATE_HOME', 'XDG_RUNTIME_DIR'):
        path = folder / key
        path.mkdir(mode=0o700)
        env[key] = str(path)
    probe = Path(__file__).resolve().parent / 'fixtures/x11_launch_probe.py'
    apps = folder / 'XDG_DATA_HOME/applications'
    apps.mkdir()
    (apps / 'launchprobe.desktop').write_text(
        f'[Desktop Entry]\nType=Application\nName=Launchprobe\nExec={sys.executable} {probe} LauncherProbe\n')
    (apps / 'mouseprobe.desktop').write_text(
        f'[Desktop Entry]\nType=Application\nName=Mouseprobe\nExec={sys.executable} {probe} MouseProbe\n')
    env['XDG_DATA_DIRS'] = str(folder / 'XDG_CONFIG_DIRS')
    env['PATH'] = f'{Path(WM).parent}:{env["PATH"]}'
    config = folder / 'kohiko.conf'
    config.write_text(f'general.window_management_mode={MODE}\n'
                      'general.focus_follows_mouse=true\n'
                      'workspace.count=5\nauto_start_programs=\n'
                      'launcher.file_search=false\nkeyboard.layouts=\n'
                      'general.smart_borders=true\ngeneral.border_size=3\n'
                      f'general.border_color_active=0x{ACTIVE_PIXEL:x}\n'
                      f'general.border_color_inactive=0x{INACTIVE_PIXEL:x}\n'
                      f'exec.terminal={sys.executable} {probe} ShortcutProbe\n'
                      'bind=SUPER+RETURN exec terminal\nbind=SUPER+D launcher_toggle\n'
                      'windowrule=app:FloatProbe mode:floating\n'
                      'windowrule=app:MouseProbe mode:floating horizontal:right vertical:top\n'
                      'windowrule=app:RemoteProbe mode:floating workspace:2\n')
    env.update(KOHIKO_CONFIG_PATH=str(config), KOHIKO_STATE_DIR=str(folder),
               KOHIKO_NO_AUTO_VOLUMES='1', DBUS_SESSION_BUS_ADDRESS=f'unix:path={folder}/none',
               DBUS_SYSTEM_BUS_ADDRESS=f'unix:path={folder}/none')
    if TOPOLOGY == 'dual':
        subprocess.run(['xrandr', '--addmode', 'screen_1', '1280x720'], check=True)
        subprocess.run(['xrandr', '--output', 'screen_1', '--mode', '1280x720',
                        '--right-of', 'screen'], check=True)

    with closing(display.Display()) as d:
        root = d.screen().root
        active, managed = map(d.intern_atom, ('_NET_ACTIVE_WINDOW', '_NET_CLIENT_LIST'))
        wm = subprocess.Popen([WM], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

        def ctl(*args):
            return subprocess.run([CTL, *args], env=env, capture_output=True, text=True,
                                  timeout=4).stdout.strip()

        def move(x, y):
            xtest.fake_input(d, X.MotionNotify, x=x, y=y)
            d.sync()
            wait(lambda: pointer() == (x, y), 'test pointer did not reach its destination')

        def pointer():
            pos = root.query_pointer()
            return pos.root_x, pos.root_y

        def focus():
            actual = d.get_input_focus().focus
            prop = root.get_full_property(active, Xatom.WINDOW)
            return getattr(actual, 'id', actual), prop.value[0] if prop is not None else None

        def client(name, parent=None, fullscreen=False):
            win = root.create_window(50, 50, 270, 150, 0, X.CopyFromParent, X.InputOutput,
                                     event_mask=X.KeyPressMask | X.FocusChangeMask)
            win.set_wm_name(name)
            win.set_wm_class(name, name)
            if parent is not None:
                win.set_wm_transient_for(parent)
                win.change_property(d.intern_atom('_NET_WM_STATE'), Xatom.ATOM, 32,
                                    [d.intern_atom('_NET_WM_STATE_MODAL')])
            if fullscreen:
                win.change_property(d.intern_atom('_NET_WM_STATE'), Xatom.ATOM, 32,
                                    [d.intern_atom('_NET_WM_STATE_FULLSCREEN')])
            win.map()
            d.sync()
            return win

        def mapped(win):
            ids = root.get_full_property(managed, Xatom.WINDOW)
            return ids is not None and win.id in ids.value and win.get_attributes().map_state == X.IsViewable

        def events():
            d.sync()
            result = []
            while d.pending_events():
                result.append(d.next_event())
            return result

        def activate(win):
            root.send_event(protocol.event.ClientMessage(window=win, client_type=active,
                            data=(32, [2, X.CurrentTime, 0, 0, 0])), event_mask=X.SubstructureRedirectMask)
            d.sync()
            wait(lambda: focus() == (win.id, win.id), 'explicit activation lost')

        def focused(win, reason):
            wait(lambda: focus() == (win.id, win.id), reason)

        def keys(win):
            events()
            key = d.keysym_to_keycode(XK.string_to_keysym('z'))
            xtest.fake_input(d, X.KeyPress, key)
            xtest.fake_input(d, X.KeyRelease, key)
            assert [event.window for event in events() if event.type == X.KeyPress] == [win]

        def shortcut(symbol, super_key=False):
            key = d.keysym_to_keycode(XK.string_to_keysym(symbol))
            mod = d.keysym_to_keycode(XK.string_to_keysym('Super_L'))
            if super_key:
                xtest.fake_input(d, X.KeyPress, mod)
            xtest.fake_input(d, X.KeyPress, key)
            xtest.fake_input(d, X.KeyRelease, key)
            if super_key:
                xtest.fake_input(d, X.KeyRelease, mod)
            d.sync()

        def border(win, expected):
            bounds = win.get_geometry()
            assert bounds.border_width == 3, f'expected a visible border for {win.id:#x}'
            xy = root.translate_coords(win, 0, 0)
            pixel = root.get_image(xy.x + bounds.width // 4, xy.y - 1, 1, 1, X.ZPixmap, 0xffffff)
            assert int.from_bytes(pixel.data[:3], sys.byteorder) == expected, (
                f'{win.id:#x} border has X11 pixel {pixel.data[:3].hex()}, expected {expected:06x}')

        def launcher(name, mouse=False):
            shortcut('d', super_key=True)
            wait(lambda: focus()[0] != first.id, 'launcher did not take keyboard focus')
            for symbol in name:
                shortcut(symbol)
            def selection():
                state = json.loads(ctl('launcher'))
                return state if state['selected_label'].lower() == name else None
            state = wait(selection, f'{name} did not appear in launcher search')
            if mouse:
                move(state['x'] + 90, state['y'] + 94)
                xtest.fake_input(d, X.ButtonPress, 1)
                xtest.fake_input(d, X.ButtonRelease, 1)
                d.sync()
            point = pointer()
            shortcut('Return')
            return point

        def verify_launch(name, point=(115, 130), tiled=True):
            marker = folder / 'XDG_RUNTIME_DIR' / name
            launched = wait(lambda: marker.exists() and marker.read_text(), f'{name} did not start')
            pid, xid = map(int, launched.split())
            win = d.create_resource_object('window', xid)
            try:
                wait(lambda: mapped(win), f'{name} not managed')
                for _ in range(10):
                    time.sleep(.015)
                    assert pointer() == point and root.query_pointer().child == first
                    assert focus() == (first.id, first.id), f'{name} stole X11/EWMH focus'
                assert [row['id'] for row in json.loads(ctl('clients')) if row['focused']] == [first.id]
                if tiled:
                    border(first, ACTIVE_PIXEL)
                border(win, INACTIVE_PIXEL)
                keys(first)
            finally:
                os.kill(pid, signal.SIGTERM)
                wait(lambda: xid not in root.get_full_property(managed, Xatom.WINDOW).value,
                     f'{name} did not close')

        try:
            wait(lambda: ctl('mode'), 'WM did not start')
            move(115, 130)
            first = client('FirstTile')
            wait(lambda: mapped(first), 'initial tile did not map')
            focused(first, 'initial client has no focus')
            assert first.get_geometry().border_width == 0, 'smart borders fixture requires a single tile'
            shortcut('Return', super_key=True)
            verify_launch('ShortcutProbe')
            verify_launch('LauncherProbe', launcher('launchprobe'))
            verify_launch('MouseProbe', launcher('mouseprobe', mouse=True), tiled=False)
            move(115, 130)
            events()
            floats = [client('FloatProbe') for _ in range(3)]
            wait(lambda: all(mapped(win) for win in floats), 'float burst did not map')
            assert focus() == (first.id, first.id), 'off-pointer float stole X11/EWMH focus'
            assert not any(event.type == X.FocusOut and event.window == first for event in events())
            assert pointer() == (115, 130)
            keys(first)

            move(640, 360)
            focused(floats[-1], 'mouse crossing did not focus the visible floater')
            hovered = client('FloatProbe')
            wait(lambda: mapped(hovered), 'float under the pointer did not map')
            assert root.query_pointer().child == hovered
            focused(hovered, 'new ordinary float under a stationary pointer did not receive focus')
            keys(hovered)
            move(115, 130)
            focused(first, 'pointer return did not focus the underlying tile')

            second = client('SecondTile')
            wait(lambda: mapped(second), 'second tile did not map')
            assert root.query_pointer().child == first, 'fixture must leave the pointer over the first tile'
            assert focus() == (first.id, first.id), 'off-pointer tile stole focus'
            activate(second)
            border(first, INACTIVE_PIXEL)
            border(second, ACTIVE_PIXEL)
            keys(second)
            xtest.fake_input(d, X.ButtonPress, 1)
            xtest.fake_input(d, X.ButtonRelease, 1)
            d.sync()
            focused(first, 'click did not explicitly focus the old tile under the stationary pointer')
            border(first, ACTIVE_PIXEL)
            keys(first)
            activate(second)
            assert ctl('dispatch', 'workspace', '3') == 'ok'
            wait(lambda: focus() == (root.id, 0), 'empty workspace fallback')
            assert ctl('dispatch', 'workspace', '1') == 'ok'
            focused(second, 'return did not restore explicit focus')
            if TOPOLOGY == 'dual':
                remote = client('RemoteProbe')
                wait(lambda: mapped(remote), 'client on the other monitor did not map')
                focused(first, 'map must honor pointer on the other monitor')
                keys(first)
            fullscreen = client('FullscreenProbe', fullscreen=True)
            wait(lambda: mapped(fullscreen), 'fullscreen did not map')
            focused(fullscreen, 'mapped fullscreen under pointer did not receive focus')
            modal = client('DialogProbe', parent=fullscreen)
            wait(lambda: mapped(modal), 'modal did not map')
            focused(modal, 'off-pointer modal did not receive focus')
            keys(modal)
            assert pointer() == (115, 130), 'WM warped the pointer'
            print(f'PASS {MODE} {TOPOLOGY}: shortcut, keyboard and mouse launcher selection, live borders, focus, click, pager and real keys')
        finally:
            wm.terminate()
            wm.wait(8)


with tempfile.TemporaryDirectory(prefix='kohiko-map-focus-') as tmp:
    run(Path(tmp))
