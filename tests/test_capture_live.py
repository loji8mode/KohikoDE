"""Exercise the installed-style X11 sharing UI on two actual RandR outputs."""
from ctypes import (CDLL, POINTER, Structure, c_char_p, c_int, c_uint, c_ulong, c_void_p,
                    c_uint32)
from pathlib import Path
import json
import statistics
import os
import subprocess as sp
import sys
import tempfile
import time

from PIL import Image
from Xlib import X, Xatom, XK, display, error, protocol
from Xlib.ext import xtest

WM, CTL, SHARE = sys.argv[1:]
SHOTS = Path(os.environ['KOHIKO_CAPTURE_SHOTS']) if os.environ.get('KOHIKO_CAPTURE_SHOTS') else None
ORANGE = 0xF06B36
GREEN = 0x298450
PURPLE = 0x8D38B9
BLUE = 0x2656DF


def wait(fn, message, seconds=7, step=.02):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        try:
            value = fn()
            if value:
                return value
        except (error.BadWindow, error.BadDrawable, error.BadMatch):
            pass
        time.sleep(step)
    raise AssertionError(message)


class CursorImage(Structure):
    _fields_ = [(key, c_uint) for key in ('version', 'size', 'width', 'height', 'xhot', 'yhot', 'delay')]
    _fields_.append(('pixels', POINTER(c_uint32)))


def native_connection():
    lib = CDLL('libX11.so.6')
    lib.XOpenDisplay.argtypes = [c_char_p]
    lib.XOpenDisplay.restype = c_void_p
    lib.XDefineCursor.argtypes = [c_void_p, c_ulong, c_ulong]
    lib.XSync.argtypes = [c_void_p, c_int]
    lib.XCloseDisplay.argtypes = [c_void_p]
    return lib, lib.XOpenDisplay(None)


def set_cursor(lib, native, window, rgba):
    cursor = CDLL('libXcursor.so.1')
    cursor.XcursorImageCreate.argtypes = [c_int, c_int]
    cursor.XcursorImageCreate.restype = POINTER(CursorImage)
    cursor.XcursorImageLoadCursor.argtypes = [c_void_p, POINTER(CursorImage)]
    cursor.XcursorImageLoadCursor.restype = c_ulong
    cursor.XcursorImageDestroy.argtypes = [POINTER(CursorImage)]
    image = cursor.XcursorImageCreate(30, 28)
    image.contents.xhot = 7
    image.contents.yhot = 9
    for y in range(28):
        for x in range(30):
            image.contents.pixels[y * 30 + x] = rgba if 4 <= x < 26 and 3 <= y < 24 else 0
    cid = cursor.XcursorImageLoadCursor(native, image)
    cursor.XcursorImageDestroy(image)
    assert cid
    assert lib.XDefineCursor(native, window.id, cid)
    lib.XSync(native, 0)


def main(profile):
    assert os.environ.get('KOHIKO_TEST_CAPTURE_DISPLAY') == '1'
    server_pid = next(int(row.split()[0]) for row in
                      sp.check_output(['ps', '-C', 'Xvfb', '-o', 'pid=,args='], text=True).splitlines()
                      if row.split()[2] == os.environ['DISPLAY'])
    d = display.Display()
    root = d.screen().root
    move = lambda x, y: (d.xtest_fake_input(X.MotionNotify, x=x, y=y), d.sync())
    atom = d.intern_atom
    width, height = d.screen().width_in_pixels // 2, d.screen().height_in_pixels
    resolution = f'{width}x{height}'
    sp.run(['xrandr', '--addmode', 'screen_1', resolution], check=True)
    sp.run(['xrandr', '--output', 'screen_1', '--mode', resolution, '--right-of', 'screen'], check=True)
    for key, subdir in [('HOME', 'home'), ('XDG_CONFIG_HOME', 'conf'), ('XDG_DATA_HOME', 'data'),
                        ('XDG_CACHE_HOME', 'cache'), ('XDG_STATE_HOME', 'state'), ('XDG_RUNTIME_DIR', 'runtime'),
                        ('XDG_CONFIG_DIRS', 'empty')]:
        path = profile / subdir
        path.mkdir(mode=0o700)
        os.environ[key] = str(path)
    config = profile / 'conf/kohiko.conf'
    config.write_text('auto_start_programs=\nkeyboard.layouts=\nworkspace.count=4\n'
                      'launcher.file_search=false\nwallpaper.default=\n'
                      'wallpaper.background_color=0x18243c\nlockscreen.background_color=0x74185e\n'
                      'bar.clock_format=12:34\nbar.date_format=Test date\n'
                      'windowrule=app:CaptureFixture mode:floating\n'
                      'windowrule=app:kohiko-share mode:floating\n'
                      'windowrule=app:kohiko-settings-picker mode:floating\n')
    os.environ.update(KOHIKO_CONFIG_PATH=str(config), KOHIKO_STATE_DIR=str(profile),
                      KOHIKO_NO_AUTO_VOLUMES='1', DBUS_SESSION_BUS_ADDRESS=f'unix:path={profile}/none',
                      DBUS_SYSTEM_BUS_ADDRESS=f'unix:path={profile}/none')
    assert sp.run([SHARE, '--list'], capture_output=True).returncode == 1

    def ipc(*args):
        return sp.run([CTL, *args], capture_output=True, text=True, timeout=3).stdout.strip()

    def box(w):
        g = w.get_geometry()
        absolute = root.translate_coords(w, 0, 0)
        return absolute.x, absolute.y, g.width, g.height

    def grab(w, x=0, y=0, width=None, height=None):
        g = w.get_geometry()
        width, height = width or g.width, height or g.height
        p = w.get_image(x, y, width, height, X.ZPixmap, 0xffffff)
        return Image.frombytes('RGB', (width, height), p.data, 'raw', 'BGRX')

    def save(name):
        if SHOTS:
            grab(root).save(SHOTS / (name + '.png'))

    def named(name):
        return next((w for w in root.query_tree().children if w.get_wm_name() == name and
                     w.get_attributes().map_state == X.IsViewable), None)

    def create(name, x, y, width, height, color, transient=False):
        w = root.create_window(x, y, width, height, 0, X.CopyFromParent, X.InputOutput,
                               background_pixel=color, override_redirect=transient)
        w.set_wm_name(name)
        w.set_wm_class('capture-fixture', 'CaptureFixture')
        w.map()
        d.sync()
        wait(lambda: w.get_attributes().map_state == X.IsViewable, name)
        return w

    def paint(w, color):
        w.change_attributes(background_pixel=color)
        w.clear_area()
        d.sync()

    def preview(*args):
        move(width * 2 - 140, 220)
        proc = sp.Popen([SHARE, *args])
        processes.append(proc)
        w = wait(lambda: named('Kohiko Share'), 'native capture preview did not open')
        assert box(w)[0] >= width, box(w)
        return proc, w

    def stop(proc):
        if proc.poll() is None:
            proc.terminate()
            proc.wait(5)

    def colors(w):
        return set(grab(w).get_flattened_data())

    def rgb(p):
        return (p >> 16, (p >> 8) & 255, p & 255)

    def visible_color(w, color):
        return rgb(color) in colors(w)

    def sample(w, source_rect, x, y):
        _, _, sw, sh = source_rect
        _, _, ww, wh = box(w)
        scale = min((ww - 26) / sw, (wh - 64) / sh)
        px = 13 + (ww - 26 - sw * scale) / 2 + (x + .5) * scale
        py = 51 + (wh - 64 - sh * scale) / 2 + (y + .5) * scale
        return grab(w, int(px), int(py), 1, 1).getpixel((0, 0))

    def key(name):
        code = d.keysym_to_keycode(XK.string_to_keysym(name))
        d.xtest_fake_input(X.KeyPress, code)
        d.xtest_fake_input(X.KeyRelease, code)
        d.sync()

    def benchmark(fps):
        # Observe updates of a changing marker in the rendered preview
        # to include X11 readback, cursor composition and the UI repaint.
        assert fps in (30, 60)
        hz = os.sysconf('SC_CLK_TCK')

        def metrics(pid):
            base = Path(f'/proc/{pid}')
            fields = (base / 'stat').read_text().rsplit(')', 1)[1].split()
            return ((int(fields[11]) + int(fields[12])) / hz,
                    int((base / 'status').read_text().split('VmRSS:')[1].split()[0]))

        def ipc_trials():
            durations = []
            for _ in range(18):
                start = time.perf_counter()
                assert ipc('mode')
                durations.append((time.perf_counter() - start) * 1000)
            return statistics.median(durations)

        source = create('Animated capture workload', 200, 130, 620, 430, ORANGE)
        assert ipc('dispatch', 'fullscreen') == 'ok'
        wait(lambda: box(source)[2:] == (width, height), 'full-sized animated capture fixture')
        source_gc = source.create_gc(foreground=GREEN)
        move(330, 300)
        idle_ipc = ipc_trials()
        baseline = metrics(server_pid)
        baseline_wm = metrics(wm.pid)
        idle_t = time.perf_counter()
        time.sleep(3)
        idle_elapsed = time.perf_counter() - idle_t
        idle_server_pct = 100 * (metrics(server_pid)[0] - baseline[0]) / idle_elapsed
        idle_wm_pct = 100 * (metrics(wm.pid)[0] - baseline_wm[0]) / idle_elapsed

        started = time.perf_counter()
        proc, window = preview('--fps', str(fps), '--monitor', 'screen')
        wait(lambda: visible_color(window, ORANGE), 'benchmark first frame')
        startup = (time.perf_counter() - started) * 1000
        active_ipc = ipc_trials()
        set_cursor(lib, native, source, 0xFF00FFFF)
        cursor_ms = []
        for offset in range(9):
            cursor_x = 300 + offset * 45
            cursor_y = 230 + (offset % 2) * 60
            t = time.perf_counter()
            move(cursor_x, cursor_y)
            wait(lambda: sample(window, (0, 0, width, height), cursor_x, cursor_y) == rgb(0x00FFFF),
                 'benchmark cursor position', step=.001)
            cursor_ms.append((time.perf_counter() - t) * 1000)
        _, _, ww, wh = box(window)
        sx, sy = ww // 2, wh // 2 + 16
        previous_color = None
        stamps = []
        start = time.perf_counter()
        initial = [metrics(pid)[0] for pid in (proc.pid, server_pid, wm.pid)]
        animation = start
        frame = 0
        while time.perf_counter() - start < 5:
            now = time.perf_counter()
            if now >= animation:
                paint(source, (ORANGE, BLUE, PURPLE, 0xE8D22A)[frame % 4])
                source.fill_rectangle(source_gc, (frame * 12) % (width - 175), height // 4, 175, 90)
                d.flush()
                frame += 1
                animation += 1 / 60
            color = window.get_image(sx, sy, 1, 1, X.ZPixmap, 0xffffff).data
            if color != previous_color:
                previous_color = color
                stamps.append(time.perf_counter())
            time.sleep(.0015)
        elapsed = time.perf_counter() - start
        measured = [metrics(pid) for pid in (proc.pid, server_pid, wm.pid)]
        cpu = [100 * (now[0] - before) / elapsed for now, before in zip(measured, initial)]
        deltas = [(b - a) * 1000 for a, b in zip(stamps, stamps[1:])]
        before_stop = time.perf_counter()
        wx, wy, ww, _ = box(window)
        move(wx + ww - 65, wy + 25)
        d.xtest_fake_input(X.ButtonPress, 1)
        d.xtest_fake_input(X.ButtonRelease, 1)
        d.sync()
        proc.wait(5)
        cleanup = (time.perf_counter() - before_stop) * 1000
        assert not named('Kohiko Share')
        print(json.dumps(dict(resolution=resolution, target_fps=fps, observed_fps=len(stamps) / elapsed,
            frame_median_ms=statistics.median(deltas), frame_p95_ms=statistics.quantiles(deltas, n=20)[18],
            startup_ms=startup, cursor_median_ms=statistics.median(cursor_ms),
            idle_wm_pct=idle_wm_pct, idle_xvfb_pct=idle_server_pct, share_cpu_pct=cpu[0],
            xvfb_cpu_pct=cpu[1], wm_cpu_pct=cpu[2], share_rss_kib=measured[0][1],
            xvfb_delta_rss_kib=measured[1][1] - baseline[1], idle_ipc_ms=idle_ipc,
            active_ipc_ms=active_ipc, cleanup_ms=cleanup)), flush=True)

    wm = sp.Popen([WM], stdout=sp.DEVNULL, stderr=sp.DEVNULL)
    processes = []
    lib, native = native_connection()
    assert native
    try:
        wait(lambda: ipc('mode'), 'WM IPC')
        move(400, 180)
        if os.environ.get('KOHIKO_CAPTURE_BENCHMARK'):
            benchmark(int(os.environ['KOHIKO_CAPTURE_BENCHMARK']))
            return
        window = create('Capture fixture', 90, 115, 560, 360, ORANGE)
        wx, wy, ww, wh = box(window)
        assert wx < 1280 and ww == 560 and wh == 360
        other = create('Unrelated popup', wx + 235, wy + 135, 98, 87, PURPLE, transient=True)
        listing = sp.check_output([SHARE, '--list'], text=True)
        assert 'Monitor\tscreen\t' in listing and 'Monitor\tscreen_1\t' in listing
        assert f'Window\t{window.id}\tCapture fixture' in listing
        assert 'Unrelated popup' not in listing and 'Workspace\t4\tWorkspace 4' in listing

        move(2400, 220)
        picker = sp.Popen([SHARE])
        processes.append(picker)
        picker_win = wait(lambda: named('Choose a screen-sharing source'), 'picker')
        wait(lambda: len(colors(picker_win)) > 12, 'painted picker')
        save('source-picker')
        key('Escape')
        assert picker.wait(5) == 0

        proc, w = preview('--window', str(window.id))
        wait(lambda: visible_color(w, ORANGE), 'XComposite window did not produce pixels')
        assert not visible_color(w, PURPLE), 'unrelated overlay appeared in window preview'
        paint(window, GREEN)
        wait(lambda: visible_color(w, GREEN), 'dynamic window content')
        paint(window, ORANGE)
        wait(lambda: visible_color(w, ORANGE), 'dynamic content did not restore')
        set_cursor(lib, native, window, 0xFF00FFFF)
        move(wx + 155, wy + 100)
        wait(lambda: visible_color(w, 0x00FFFF), 'themed cursor was not composited')
        wait(lambda: sample(w, (wx, wy, ww, wh), 155 - 7 + 5, 100 - 9 + 5) == rgb(0x00FFFF),
             'cursor hotspot')
        assert sample(w, (wx, wy, ww, wh), 155 - 7 + 1, 100 - 9 + 1) == rgb(ORANGE), 'transparent cursor edge'
        set_cursor(lib, native, window, 0x80800000)
        wait(lambda: sample(w, (wx, wy, ww, wh), 155, 100) not in (rgb(ORANGE), rgb(0x00FFFF)),
             'cursor shape and alpha did not update')
        blended = sample(w, (wx, wy, ww, wh), 155, 100)
        assert all(abs(a - b) < 4 for a, b in zip(blended, (248, 53, 27))), blended
        set_cursor(lib, native, window, 0xFF00FFFF)
        save('window-capture')
        move(1240, 240)
        wait(lambda: not visible_color(w, 0x00FFFF), 'cursor leaked beyond window')
        window.configure(x=105, y=160, width=490, height=310)
        d.sync()
        wait(lambda: box(window)[2:] == (490, 310), 'floating resize')
        wait(lambda: visible_color(w, ORANGE), 'resized selected drawable')
        assert not visible_color(w, PURPLE)
        def set_state(action, first, second=0):
            root.send_event(protocol.event.ClientMessage(window=window, client_type=atom('_NET_WM_STATE'),
                            data=(32, [action, first, second, 1, 0])), event_mask=X.SubstructureRedirectMask)
            d.sync()

        full = atom('_NET_WM_STATE_FULLSCREEN')
        max_h = atom('_NET_WM_STATE_MAXIMIZED_HORZ')
        max_v = atom('_NET_WM_STATE_MAXIMIZED_VERT')
        set_state(1, max_h, max_v)
        wait(lambda: box(window)[2] > 1100 and box(window)[3] > 600, 'maximized geometry')
        wait(lambda: visible_color(w, ORANGE), 'maximized selected drawable')
        set_state(1, full)
        wait(lambda: box(window)[2:] == (1280, 720), 'fullscreen geometry')
        wait(lambda: visible_color(w, ORANGE), 'fullscreen selected drawable')
        set_state(0, full)
        wait(lambda: box(window)[2:] != (1280, 720) and box(window)[2] > 1100, 'restored maximized geometry')
        set_state(0, max_h, max_v)
        wait(lambda: box(window)[2:] == (490, 310), 'restored floating geometry')
        move(box(window)[0] + 36, box(window)[1] + 36)
        wait(lambda: d.get_input_focus().focus == window, 'selected window did not receive mouse focus')
        assert ipc('dispatch', 'togglefloating') == 'ok'
        wait(lambda: box(window)[2] > 1100, 'tiled geometry')
        wait(lambda: visible_color(w, ORANGE) and not visible_color(w, PURPLE), 'tiled window isolation')
        assert ipc('dispatch', 'togglefloating') == 'ok'
        wait(lambda: box(window)[2] < 1100, 'window returned to floating')
        stop(proc)
        wait(lambda: not named('Kohiko Share'), 'preview resources after stop')
        if Path('/proc/sysvipc/shm').exists():
            assert not any(line.split()[4] == str(proc.pid)
                           for line in Path('/proc/sysvipc/shm').read_text().splitlines()[1:])
        assert 'Kohiko Share' not in sp.check_output([SHARE, '--list'], text=True)
        move(80, 460)
        closed = create('Closing source', 735, 490, 245, 175, BLUE)
        closing, closed_preview = preview('--window', str(closed.id))
        wait(lambda: visible_color(closed_preview, BLUE), 'second window capture')
        closed.destroy()
        d.sync()
        wait(lambda: not visible_color(closed_preview, BLUE), 'destroyed source retained a frame')
        assert not visible_color(closed_preview, ORANGE), 'destroyed source silently switched windows'
        stop(closing)
        wait(lambda: not named('Kohiko Share'), 'closing source preview survived process exit')

        proc, w = preview('--monitor', 'screen')
        wait(lambda: visible_color(w, ORANGE) and visible_color(w, PURPLE), 'visible output and popup')
        move(box(window)[0] + 120, box(window)[1] + 100)
        wait(lambda: visible_color(w, 0x00FFFF), 'monitor cursor')
        save('monitor-capture')
        move(70, 400)
        overlap = sp.Popen([SHARE, '--monitor', 'screen'])
        processes.append(overlap)
        wait(lambda: any(box(p)[0] < 1280 for p in root.query_tree().children if p.get_wm_name() == 'Kohiko Share'
                         and p.get_attributes().map_state == X.IsViewable), 'overlapping preview fixture')
        overlapping = next(p for p in root.query_tree().children
                           if p.get_wm_name() == 'Kohiko Share' and p.get_attributes().map_state == X.IsViewable and box(p)[0] < 1280)
        wait(lambda: len(colors(overlapping)) > 10, 'pause status rendering')
        assert not visible_color(overlapping, ORANGE), 'recursive preview published output pixels'
        stop(overlap)
        stop(proc)
        wait(lambda: not named('Kohiko Share'), 'closed previews')

        other.destroy()
        d.sync()
        proc, w = preview('--workspace', '1')
        wait(lambda: visible_color(w, ORANGE), 'visible workspace capture')
        save('workspace-capture')
        popup = create('Unscoped menu', 680, 510, 100, 80, PURPLE, transient=True)
        wait(lambda: not visible_color(w, ORANGE), 'unscoped popup did not pause workspace')
        assert not visible_color(w, PURPLE)
        popup.destroy()
        d.sync()
        wait(lambda: visible_color(w, ORANGE), 'workspace did not resume after unscoped popup')
        move(180, 440)
        assert ipc('dispatch', 'workspace', '3') == 'ok'
        new = create('Workspace three only', 95, 115, 560, 360, BLUE)
        wait(lambda: not visible_color(w, ORANGE), 'hidden workspace retained an old frame')
        assert not visible_color(w, BLUE), 'unrelated workspace leaked into the preview'
        save('workspace-paused')
        assert ipc('dispatch', 'workspace', '1') == 'ok'
        wait(lambda: visible_color(w, ORANGE), 'workspace capture did not resume')
        assert new.get_attributes().map_state != X.IsViewable

        # A receiver can read an occluded XComposite preview. Inspect that
        # same server-owned pixmap when the real lock window covers it.
        comp = CDLL('libXcomposite.so.1')
        comp.XCompositeRedirectWindow.argtypes = [c_void_p, c_ulong, c_int]
        comp.XCompositeNameWindowPixmap.argtypes = [c_void_p, c_ulong]
        comp.XCompositeNameWindowPixmap.restype = c_ulong
        comp.XCompositeRedirectWindow(native, w.id, 0)
        lib.XSync(native, 0)
        pixmap = d.create_resource_object('pixmap', comp.XCompositeNameWindowPixmap(native, w.id))
        lib.XSync(native, 0)
        assert wait(lambda: visible_color(pixmap, ORANGE), 'occluded preview probe')
        assert ipc('dispatch', 'lock') == 'ok'
        wait(lambda: not visible_color(pixmap, ORANGE), 'lock left captured desktop in preview')
        assert not visible_color(pixmap, 0x74185E), 'lock-screen pixels reached preview'
        assert sp.run([SHARE, '--list'], capture_output=True).returncode == 1
        stop(proc)
        print('PASS: isolated dual-output discovery, cursor hotspot and alpha, live window isolation and geometry, '
              'monitor recursion guard, workspace pause/resume, lock privacy and resource cleanup')
    finally:
        for proc in reversed(processes):
            stop(proc)
        stop(wm)
        lib.XCloseDisplay(native)
        d.close()


with tempfile.TemporaryDirectory(prefix='kohiko-capture-') as tmp:
    main(Path(tmp))
