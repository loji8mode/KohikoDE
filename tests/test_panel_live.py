"""Exercise the real panel, XKB and rendered lock-screen pixels on Xvfb."""
from collections import Counter
from ctypes import CDLL, c_char_p, c_int, c_uint, c_void_p
from pathlib import Path
import os
import subprocess as sp
import sys
import tempfile
import time

from PIL import Image, ImageDraw
from Xlib import X, display, error
from Xlib.ext import xtest

WM, CTL = sys.argv[1:3]
SHOTS = Path(os.environ['KOHIKO_PANEL_SHOTS']) if os.environ.get('KOHIKO_PANEL_SHOTS') else None


def wait(check, label):
    deadline = time.monotonic() + 7
    while time.monotonic() < deadline:
        try:
            result = check()
            if result:
                return result
        except error.BadWindow:
            pass
        time.sleep(.02)
    raise AssertionError(label)


def main(profile):
    for env, name in [('HOME', 'home'), ('XDG_CONFIG_HOME', 'conf'), ('XDG_CONFIG_DIRS', 'empty'),
                      ('XDG_CACHE_HOME', 'cache'), ('XDG_DATA_HOME', 'data'), ('XDG_STATE_HOME', 'state'),
                      ('XDG_RUNTIME_DIR', 'runtime')]:
        path = profile / name
        path.mkdir(mode=0o700)
        os.environ[env] = str(path)
    config = profile / 'kohiko.conf'
    marker = profile / 'mock-power-ran'
    mock_power = profile / 'power-fixture'
    mock_power.write_text(f"#!/bin/sh\nprintf 'ran\\n' > '{marker}'\n")
    mock_power.chmod(0o700)
    os.environ.update(KOHIKO_CONFIG_PATH=str(config), KOHIKO_STATE_DIR=str(profile), KOHIKO_NO_AUTO_VOLUMES='1',
        DBUS_SESSION_BUS_ADDRESS=f'unix:path={profile}/none', DBUS_SYSTEM_BUS_ADDRESS=f'unix:path={profile}/none')
    dc = display.Display()
    root = dc.screen().root
    width = dc.screen().width_in_pixels
    height = dc.screen().height_in_pixels
    narrow = width < 1000
    base = ('keyboard.layouts=\nauto_start_programs=\nlauncher.file_search=false\n'
            'bar.clock_format=12:34:56\nbar.date_format=Test date\n'
            f'workspace.count={64 if narrow else 10}\n'
            'lockscreen.clock_format=12:34\nlockscreen.date_format=Test date\n'
            'lockscreen.font=monospace:pixelsize=22\nlockscreen.show_username=false\n'
            f'power.shutdown_command={mock_power}\npower.restart_command={mock_power}\n'
            f'power.suspend_command={mock_power}\n')
    path = profile / 'background.png'
    config.write_text(base + f'lockscreen.background_image={path}\n')
    sp.run(['setxkbmap', '-layout', 'us,ua,de'], check=True)

    def start():
        log = (profile / 'wm.log').open('w')
        proc = sp.Popen([WM], stdout=log, stderr=log)
        log.close()
        return proc

    def stop(proc):
        proc.terminate()
        proc.wait(timeout=6)

    def ipc(*args):
        result = sp.run([CTL, *args], capture_output=True, text=True, timeout=3)
        return result.stdout.strip()

    def grab(window, x=0, y=0, w=None, h=None):
        g = window.get_geometry()
        w, h = w or g.width, h or g.height
        pixels = window.get_image(x, y, w, h, X.ZPixmap, 0xffffff)
        return Image.frombytes('RGB', (w, h), pixels.data, 'raw', 'BGRX')

    def shot(name, window):
        if SHOTS:
            grab(window).save(SHOTS / (name + '.png'))

    def find_bar():
        for w in root.query_tree().children:
            geom = w.get_geometry()
            attrs = w.get_attributes()
            if geom.width == width and geom.height == 26 and attrs.override_redirect and attrs.map_state == X.IsViewable:
                return w
        return None

    def click(x, y):
        dc.xtest_fake_input(X.MotionNotify, x=x, y=y)
        dc.xtest_fake_input(X.ButtonPress, 1)
        dc.xtest_fake_input(X.ButtonRelease, 1)
        dc.sync()

    lib = CDLL('libX11.so.6')
    lib.XOpenDisplay.argtypes = [c_char_p]
    lib.XOpenDisplay.restype = c_void_p
    lib.XkbLockGroup.argtypes = [c_void_p, c_uint, c_uint]
    lib.XkbLockGroup.restype = c_int
    lib.XFlush.argtypes = [c_void_p]
    lib.XCloseDisplay.argtypes = [c_void_p]

    def layout(n):
        connection = lib.XOpenDisplay(None)
        assert connection and lib.XkbLockGroup(connection, 0x100, n)
        lib.XFlush(connection)
        lib.XCloseDisplay(connection)

    proc = start()
    try:
        bar = wait(find_bar, 'no mapped panel')
        mid = width // 2
        time.sleep(2.25)
        clock = grab(bar, mid - 32, 2, 64, 21).tobytes()
        assert len(set(clock)) > 10
        shot('panel-narrow' if narrow else 'panel-both-metrics', bar)
        original = config.read_text()
        for option, name, offset in [('bar.show_cpu', 'panel-no-cpu', -98),
                                     ('bar.show_cpu_temperature', 'panel-no-temperature', 43)]:
            span = (mid + offset, 2, 52, 21)
            before = grab(bar, *span).tobytes()
            config.write_text(original + f'{option}=false\n')
            assert ipc('reloadpanel') == 'ok'
            wait(lambda: grab(bar,*span).tobytes() != before, option)
            assert grab(bar,mid-32,2,64,21).tobytes() == clock
            if not narrow:
                shot(name, bar)
            config.write_text(original)
            ipc('reloadpanel')
            wait(lambda: grab(bar,*span).tobytes() != bytes(52*21*3), 'indicator restore')

        layout(0)
        time.sleep(.15)
        zone = (width - 76, 0, 42, 26)
        english = grab(bar,*zone).tobytes()
        if not narrow: shot('panel-layout-en', bar)
        start_time = time.monotonic()
        layout(1)
        wait(lambda: grab(bar,*zone).tobytes() != english, 'external XKB group switch had no visible effect')
        print(f'XKB external group-to-pixel {1000 * (time.monotonic() - start_time):.2f} ms')
        ukrainian = grab(bar,*zone).tobytes()
        if not narrow: shot('panel-layout-ua', bar)
        click(width-50, 12)
        wait(lambda: grab(bar,*zone).tobytes() not in (english, ukrainian), 'panel click did not cycle layout')
        if not narrow: shot('panel-layout-de', bar)
        for group in (1, 2, 0, 2, 1, 0):
            layout(group)
        wait(lambda: grab(bar,*zone).tobytes() == english, 'XKB burst ended on the wrong group')

        config.write_text(original + 'bar.show_keyboard_layout=false\n')
        assert ipc('reloadpanel') == 'ok'
        wait(lambda: grab(bar,*zone).tobytes() != english, 'keyboard visibility toggle')
        assert grab(bar,mid-32,2,64,21).tobytes() == clock
        if not narrow:
            for index in (2, 3):
                assert ipc('dispatch', 'workspace', str(index)) == 'ok'
                window = root.create_window(40, 50, 180, 100, 0, dc.screen().root_depth, X.InputOutput)
                window.set_wm_name('Workspace fixture')
                if index == 2: window.set_wm_hints(flags=256)
                window.map()
                dc.sync()
                wait(lambda: window.get_attributes().map_state == X.IsViewable, 'workspace fixture map')
            assert ipc('dispatch', 'workspace', '1') == 'ok'
            shot('panel-workspaces', bar)
        if not narrow:
            config.write_text(original + 'bar.background=0x29202f\nbar.active=0xffc18c\n')
            assert ipc('reloadpanel') == 'ok'
            shot('panel-alternate-theme', bar)
        click(width - 11, 13)
        power = wait(lambda: next((w for w in root.query_tree().children
                     if w.get_wm_name() == 'Kohiko Power' and w.get_attributes().map_state == X.IsViewable), None), 'power menu')
        if not narrow: shot('power-menu', power)
        click(300, 13)
        wait(lambda: power.get_attributes().map_state != X.IsViewable, 'outside click failed to close power')
        assert not marker.exists()
        click(width - 11, 13)
        wait(lambda: power.get_attributes().map_state == X.IsViewable, 'power menu did not reopen')
        pg = power.get_geometry()
        click(pg.x + 52, pg.y + 21)
        wait(marker.exists, 'configured mock power action was not invoked')
    finally:
        stop(proc)

    if narrow:
        return
    for state, background, ink in [('bright', (233,232,230), (0,0,0)),
                                    ('dark', (18,26,43), (255,255,255)),
                                    ('mixed', (228,223,216), (0,0,0))]:
        # Deliberately use a background whose whole-image value disagrees with
        # the clock area. This also exercises the fill crop of an overwide image.
        frame = Image.new('RGB', (width + 160, height), (9,12,20) if state != 'dark' else (240,240,240))
        draw = ImageDraw.Draw(frame)
        cy, cx = height // 2 - 200, (width + 160) // 2
        draw.rectangle((cx - 175, cy - 30, cx + 175, cy + 69), fill=background)
        if state == 'mixed':
            for x in range(cx - 61, cx + 71, 21):
                draw.rectangle((x, cy - 26, x + 5, cy + 55), fill=(18, 26, 43))
        frame.save(path)
        config.write_text(original)
        proc = start()
        try:
            wait(find_bar, 'WM restart')
            wait(lambda: bool(ipc('mode')), 'WM IPC ready after restart')
            started = time.monotonic()
            assert ipc('dispatch','lock') == 'ok'
            box = (width // 2 - 70, cy - 23, 140, 62)
            pixels = wait(lambda: grab(root,*box) if Counter(grab(root,*box).get_flattened_data())[ink] > 12 else None,
                          f'{state} lock clock failed relative contrast')
            assert Counter(pixels.get_flattened_data())[ink] > 12
            print(f'Lock {state} request-to-contrast pixels {1000 * (time.monotonic() - started):.2f} ms')
            shot(f'lock-{state}', root)
        finally:
            stop(proc)
    print('PASS: exact clock reservation, indicator visibility, live XKB groups, power dismissal and rendered wallpaper contrast')


with tempfile.TemporaryDirectory(prefix='kohiko-panel-') as tmp:
    main(Path(tmp))
