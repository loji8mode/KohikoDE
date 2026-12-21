"""Observe X11 focus, EWMH publication and key delivery across workspace switches."""
import os
from pathlib import Path
import subprocess as sp
import sys
import tempfile
import time

from Xlib import X, Xatom, XK, display, protocol
from Xlib.ext import xtest

WM, CTL = sys.argv[1:3]
assert os.environ.get('KOHIKO_TEST_WORKSPACE_FOCUS') == '1'
audit = os.environ.get('KOHIKO_FOCUS_AUDIT')
dual = 'screen_1' in sp.check_output(['xrandr', '--query'], text=True)
if dual:
    sp.run(['xrandr', '--addmode', 'screen_1', '1280x720'], check=True)
    sp.run(['xrandr', '--output', 'screen_1', '--mode', '1280x720', '--right-of', 'screen'], check=True)


def wait(fn, reason):
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        value = fn()
        if value:
            return value
        time.sleep(.015)
    raise AssertionError(reason)


with tempfile.TemporaryDirectory(prefix='kohiko-focus-') as tmp:
    profile = Path(tmp)
    for key in ('HOME', 'XDG_CONFIG_HOME', 'XDG_CONFIG_DIRS', 'XDG_CACHE_HOME', 'XDG_DATA_HOME',
                'XDG_STATE_HOME', 'XDG_RUNTIME_DIR'):
        directory = profile / key
        directory.mkdir(mode=0o700)
        os.environ[key] = str(directory)
    config = profile / 'kohiko.conf'
    config.write_text(f'general.window_management_mode={sys.argv[3]}\n'
                      'general.focus_follows_mouse=false\n'
                      'general.smart_borders=true\ngeneral.border_size=3\n'
                      'general.border_color_active=0x2468ac\ngeneral.border_color_inactive=0xba9753\n'
                      'auto_start_programs=\nlauncher.file_search=false\nworkspace.count=5\n')
    os.environ.update(KOHIKO_CONFIG_PATH=str(config), KOHIKO_STATE_DIR=tmp, KOHIKO_NO_AUTO_VOLUMES='1',
                      DBUS_SESSION_BUS_ADDRESS=f'unix:path={tmp}/none',
                      DBUS_SYSTEM_BUS_ADDRESS=f'unix:path={tmp}/none')
    d = display.Display()
    root = d.screen().root
    root.change_attributes(event_mask=X.SubstructureNotifyMask | X.PropertyChangeMask | X.KeyPressMask)
    active = d.intern_atom('_NET_ACTIVE_WINDOW')
    failures = []

    def correctness(ok, message):
        if not ok and audit:
            failures.append(message)
        elif not ok:
            raise AssertionError(message)

    def ctl(*args):
        return sp.run([CTL, *args], capture_output=True, text=True, timeout=3).stdout.strip()

    def move(x, y):
        d.xtest_fake_input(X.MotionNotify, x=x, y=y)
        d.sync()

    def events():
        d.sync()
        result = []
        while d.pending_events():
            result.append(d.next_event())
        return result

    def focused():
        focus = d.get_input_focus().focus
        active_window = root.get_full_property(active, Xatom.WINDOW)
        return getattr(focus, 'id', focus), int(active_window.value[0])

    def create(name):
        window = root.create_window(0, 70, 450, 330, 0, X.CopyFromParent, X.InputOutput,
                                    event_mask=X.FocusChangeMask | X.KeyPressMask | X.StructureNotifyMask)
        window.set_wm_name(name)
        window.set_wm_class(name.lower(), name)
        window.map()
        d.sync()
        wait(lambda: focused() == (window.id, window.id), f'{name} focus')
        return window

    def select(window):
        root.send_event(protocol.event.ClientMessage(window=window, client_type=active,
                        data=(32, [2, X.CurrentTime, 0, 0, 0])), event_mask=X.SubstructureRedirectMask)
        d.sync()
        wait(lambda: focused() == (window.id, window.id), 'explicit activation')

    def switch(number):
        assert ctl('dispatch', 'workspace', str(number)) == 'ok'

    def press():
        key = d.keysym_to_keycode(XK.string_to_keysym('z'))
        xtest.fake_input(d, X.KeyPress, key)
        xtest.fake_input(d, X.KeyRelease, key)
        return [event.window for event in events() if event.type == X.KeyPress and event.detail == key]

    wm = sp.Popen([WM], stdout=sp.DEVNULL, stderr=sp.DEVNULL)
    try:
        wait(lambda: ctl('mode'), 'WM did not start')
        move(100, 100)
        left = create('FixtureLeft')
        right = create('FixtureRight')
        geom = left.get_geometry()
        move(geom.x + 24, geom.y + 52)
        select(right)
        events()
        switch(3)
        if not audit:
            wait(lambda: focused() == (root.id, 0), 'empty workspace focus requests did not reach X11')
        empty = events()
        correctness(focused() == (root.id, 0), 'empty workspace root focus and EWMH None')
        focus_out = [i for i, event in enumerate(empty) if event.type == X.FocusOut and event.window == right]
        hidden = [i for i, event in enumerate(empty) if event.type == X.UnmapNotify and event.window == right]
        updates = [i for i, event in enumerate(empty) if event.type == X.PropertyNotify and event.atom == active]
        print(f'empty workspace: focus={focused()}, FocusOut={focus_out}, Unmap={hidden}, EWMH={updates}')
        correctness(bool(focus_out and hidden and updates and focus_out[0] < hidden[0] and updates[0] < hidden[0]),
                    'focus departure and _NET_ACTIVE_WINDOW must precede unmap')
        correctness(not any(window in (left, right) for window in press()), 'key reached a hidden window')
        occupied = create('Destination')
        select(occupied)
        events()
        switch(1)
        if not audit:
            # The IPC reply can arrive before the observer's X connection
            # sees the final focus and active-window requests.
            wait(lambda: focused() == (right.id, right.id), 'return focus requests did not reach X11')
        returned = events()
        correctness(focused() == (right.id, right.id), 'return restored the last focused window under a stationary pointer')
        correctness(any(e.type == X.FocusIn and e.window == right for e in returned), 'destination missed FocusIn')
        def border_color(window):
            g = window.get_geometry()
            xy = root.translate_coords(window, 0, 0)
            px = root.get_image(xy.x + g.width // 4, xy.y - 1, 1, 1, X.ZPixmap, 0xffffff)
            return int.from_bytes(px.data[:3], sys.byteorder)
        correctness(border_color(right) == 0x2468ac and border_color(left) == 0xba9753,
                    'click-to-focus return border pixels out of sync')
        # Moving the pointer on another workspace must NOT override history in click-to-focus mode.
        switch(3)
        wait(lambda: focused() == (occupied.id, occupied.id), f'ws3 focus before move: {focused()}')
        move(geom.x + 24, geom.y + 52)
        switch(1)
        wait(lambda: focused() == (right.id, right.id), 'click-to-focus return ignored history after pointer move')
        correctness(border_color(right) == 0x2468ac and border_color(left) == 0xba9753,
                    'click-to-focus border pixels out of sync after pointer move on ws3')
        if audit:
            select(right)
        correctness(press() == [right], 'active window alone receives keys')
        for _ in range(5):
            switch(3)
            wait(lambda: focused() == (occupied.id, occupied.id), f"rapid destination focus: {focused()}")
            switch(1)
            if not audit:
                # The IPC reply and observer queries use independent
                # connections. Wait for the final X11 requests to land.
                wait(lambda: focused() == (right.id, right.id), 'rapid workspace switch lost focus history')
            else:
                correctness(focused() == (right.id, right.id), 'rapid workspace switch lost focus history')
        if dual:
            select(right)
            bar = next(w for w in root.query_tree().children
                       if (rect := w.get_geometry()).x == 1280 and rect.width == 1280 and rect.height == 26)
            events()
            # Select workspace four on the other output without changing pointer focus.
            bar.send_event(protocol.event.ButtonPress(time=X.CurrentTime, root=root, window=bar, child=X.NONE,
                           root_x=1280 + 82, root_y=13, event_x=82, event_y=13,
                           state=0, detail=1, same_screen=1), event_mask=X.ButtonPressMask)
            d.sync()
            wait(lambda: '"workspace":4' in ctl('monitors').replace(' ', ''), 'right output did not change workspace')
            remote = events()
            correctness(focused() == (right.id, right.id), 'background output switch stole active focus')
            correctness(not any(e.type == X.FocusOut and e.window == right for e in remote),
                        'active window on another output received a spurious FocusOut')
        if failures:
            print('BASELINE DEFECTS:', '; '.join(dict.fromkeys(failures)))
            sys.exit(1)
        print('PASS: synchronized X11/EWMH focus, focus events, workspace history, hidden keys and output isolation')
    finally:
        wm.terminate()
        wm.wait(5)
        d.close()
