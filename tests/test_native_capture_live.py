"""Test-only observer for EWMH metadata and native X11 capture semantics."""
from contextlib import closing
import json
import os
from pathlib import Path
import statistics
import subprocess as sp
import sys
import tempfile
import time

from Xlib import X, Xatom, display, error, protocol
from Xlib.ext import composite

WM, CTL, MODE = sys.argv[1:4]
assert os.environ.get('KOHIKO_TEST_NATIVE_CAPTURE') == '1'
OLD, LIVE, NEXT, OTHER = 0xFF6025, 0x24C358, 0x2255FF, 0xAC1527


def wait(check, message):
    start = time.monotonic()
    while time.monotonic() < start + 7:
        try:
            value = check()
            if value:
                return value
        except (error.BadWindow, error.BadDrawable, error.BadMatch):
            pass
        time.sleep(.014)
    raise AssertionError(message)


def run(profile):
    for key in ('HOME', 'XDG_CONFIG_HOME', 'XDG_CONFIG_DIRS', 'XDG_CACHE_HOME', 'XDG_DATA_HOME',
                'XDG_STATE_HOME', 'XDG_RUNTIME_DIR'):
        path = profile / key
        path.mkdir(mode=0o700)
        os.environ[key] = str(path)
    config = profile / 'kohiko.conf'
    config.write_text(f'general.window_management_mode={MODE}\nworkspace.count=4\n'
                      'general.focus_follows_mouse=false\nauto_start_programs=\n'
                      'launcher.file_search=false\nkeyboard.layouts=\nwallpaper.default=\n'
                      'windowrule=app:CaptureProbe mode:floating\n')
    os.environ.update(KOHIKO_CONFIG_PATH=str(config), KOHIKO_STATE_DIR=str(profile),
                      KOHIKO_NO_AUTO_VOLUMES='1', DBUS_SYSTEM_BUS_ADDRESS=f'unix:path={profile}/none',
                      DBUS_SESSION_BUS_ADDRESS=f'unix:path={profile}/none')
    with closing(display.Display()) as producer, closing(display.Display()) as observer:
        if not observer.has_extension('Composite'):
            print('SKIP: Composite unavailable')
            return
        observer.composite_query_version()
        root = producer.screen().root
        read_root = observer.screen().root
        atoms = observer.intern_atom

        def ipc(*args):
            return sp.run([CTL, *args], capture_output=True, text=True, timeout=4).stdout.strip()

        def property_value(window, key, kind):
            prop = window.get_full_property(atoms(key), kind)
            return list(prop.value) if prop is not None else []

        def clients():
            return property_value(read_root, '_NET_CLIENT_LIST', Xatom.WINDOW)

        def candidate(window):
            # The visible fixture is a titled NORMAL window. Apply the
            # ICCCM NormalState criterion used by upstream WebRTC.
            return property_value(window, 'WM_STATE', atoms('WM_STATE'))[:1] == [1]

        window_type = atoms('_NET_WM_WINDOW_TYPE')
        normal_type = atoms('_NET_WM_WINDOW_TYPE_NORMAL')
        frameless_hint = atoms('_KDE_NET_WM_WINDOW_TYPE_OVERRIDE')

        def set_types(window, types):
            window.change_property(window_type, Xatom.ATOM, 32, types)
            producer.sync()

        def create(name, color, types=None, override_redirect=False):
            window = root.create_window(140, 130, 380, 240, 0, X.CopyFromParent, X.InputOutput,
                                        background_pixel=color, override_redirect=override_redirect)
            window.set_wm_name(name)
            window.set_wm_class('capture-probe', 'CaptureProbe')
            set_types(window, [normal_type] if types is None else types)
            window.map()
            producer.sync()
            if not override_redirect:
                wait(lambda: window.id in clients(), f'{name} managed')
            return window

        def snapshot(drawable, x=30, y=30):
            p = drawable.get_image(x, y, 1, 1, X.ZPixmap, 0xffffff)
            return int.from_bytes(p.data, 'little') & 0xffffff

        def pixels(window, color):
            g = window.get_geometry()
            gc = window.create_gc(foreground=color, subwindow_mode=X.IncludeInferiors)
            window.fill_rectangle(gc, 0, 0, g.width, g.height)
            gc.free()
            producer.sync()

        def naming(window, expect_success=True):
            errors = []
            pixmap = window.composite_name_window_pixmap(onerror=lambda e, _: errors.append(e) or True)
            observer.sync()
            if expect_success:
                assert not errors, errors
                return pixmap
            assert len(errors) == 1 and isinstance(errors[0], error.BadMatch), errors

        def show_workspace(id):
            assert ipc('dispatch', 'workspace', str(id)) == 'ok'
            if not os.environ.get('KOHIKO_NATIVE_CAPTURE_BENCHMARK'):
                wait(lambda: property_value(read_root, '_NET_CURRENT_DESKTOP', Xatom.CARDINAL) == [id - 1],
                     'current workspace metadata')

        wm = sp.Popen([WM], stdout=sp.DEVNULL, stderr=sp.DEVNULL)
        try:
            wait(lambda: ipc('mode'), 'WM ready')
            source = create('Native capture source', OLD, [frameless_hint, normal_type])
            read_source = observer.create_resource_object('window', source.id)
            read_source.composite_redirect_window(composite.RedirectAutomatic)
            observer.sync()
            bench = os.environ.get('KOHIKO_NATIVE_CAPTURE_BENCHMARK')
            if bench:
                assert ipc('dispatch', 'fullscreen') == 'ok'
                width, height = producer.screen().width_in_pixels, producer.screen().height_in_pixels
                wait(lambda: (g := read_source.get_geometry()).width == width and g.height == height,
                     'fullscreen benchmark fixture')
                pixmap = naming(read_source)
                measure(observer, pixmap, source, producer, wm.pid, int(bench), width, height)
                pixmap.free()
                return
            assert property_value(read_root, '_NET_NUMBER_OF_DESKTOPS', Xatom.CARDINAL) == [4]
            assert property_value(read_source, '_NET_WM_DESKTOP', Xatom.CARDINAL) == [0]
            assert candidate(read_source)

            def get_types(window):
                return property_value(observer.create_resource_object('window', window.id),
                                      '_NET_WM_WINDOW_TYPE', Xatom.ATOM)

            # The shipped Discord Electron build only checks the leading
            # type. The normal-first pair still carries Qt's decoration hint.
            normalized = [normal_type, frameless_hint]
            assert get_types(source) == normalized, 'normalize the managed pair before publishing the client'
            dialog_types = [atoms('_NET_WM_WINDOW_TYPE_DIALOG'), frameless_hint, normal_type]
            set_types(source, dialog_types)
            assert get_types(source) == dialog_types
            set_types(source, [frameless_hint, normal_type])
            wait(lambda: get_types(source) == normalized, 'normalize a client hint rewritten after mapping')
            unmanaged = create('Override-redirect helper', OTHER, [frameless_hint, normal_type], True)
            try:
                assert unmanaged.id not in clients()
                assert get_types(unmanaged) == [frameless_hint, normal_type]
            finally:
                unmanaged.destroy()
                producer.sync()

            pixmap = naming(read_source)
            pixels(source, OLD)
            assert snapshot(pixmap) == OLD
            blocker = create('Independent foreground window', OTHER)
            geom = source.get_geometry()
            origin = read_root.translate_coords(read_source, 30, 30)
            assert snapshot(read_root, origin.x, origin.y) == OTHER, 'foreground window must actually occlude source'
            pixels(source, LIVE)
            assert snapshot(pixmap) == LIVE, 'capture must see changed pixels despite occlusion and focus loss'
            active = property_value(read_root, '_NET_ACTIVE_WINDOW', Xatom.WINDOW)
            assert active == [blocker.id]
            assert get_types(blocker) == [normal_type]
            special = [frameless_hint, atoms('_NET_WM_WINDOW_TYPE_UTILITY'), normal_type]
            set_types(blocker, special)
            assert get_types(blocker) == special
            for untouched in (
                [frameless_hint, atoms('_NET_WM_WINDOW_TYPE_DIALOG')],
                [frameless_hint, atoms('_NET_WM_WINDOW_TYPE_UTILITY')],
                [frameless_hint, atoms('_NET_WM_WINDOW_TYPE_NOTIFICATION')],
                [frameless_hint],
            ):
                set_types(blocker, untouched)
                # Ensure the WM processes the PropertyNotify round trip.
                assert ipc('mode')
                assert get_types(blocker) == untouched, f'must not rewrite {untouched}'
            set_types(blocker, [normal_type])

            # Docks (with or without the KDE hint) remain unmanaged and untouched.
            dock_type = atoms('_NET_WM_WINDOW_TYPE_DOCK')
            for dock_types in ([dock_type], [frameless_hint, dock_type]):
                dock_win = root.create_window(0, 0, 120, 24, 0, X.CopyFromParent, X.InputOutput,
                                              background_pixel=OTHER)
                try:
                    dock_win.set_wm_name('Dock probe')
                    dock_win.set_wm_class('dock-probe', 'DockProbe')
                    set_types(dock_win, dock_types)
                    dock_win.map()
                    producer.sync()
                    assert ipc('mode')
                    assert dock_win.id not in clients(), f'dock {dock_types} must stay unmanaged'
                    assert get_types(dock_win) == dock_types, f'dock {dock_types} must stay untouched'
                finally:
                    dock_win.destroy()
                    producer.sync()

            show_workspace(2)
            wait(lambda: read_source.get_attributes().map_state == X.IsUnmapped, 'source hidden on old workspace')
            assert source.id in clients(), 'workspace hide must retain managed identity'
            assert property_value(read_source, '_NET_WM_DESKTOP', Xatom.CARDINAL) == [0]
            assert get_types(source) == normalized
            naming(read_source, expect_success=False)
            pixels(source, NEXT)
            assert snapshot(pixmap) == LIVE, 'old named pixmap is a retained snapshot, not live'
            try:
                snapshot(read_source)
                raise AssertionError('direct drawable read unexpectedly accepted an unmapped window')
            except error.BadMatch:
                pass

            show_workspace(1)
            wait(lambda: read_source.get_attributes().map_state == X.IsViewable, 'source remapped')
            replacement = naming(read_source)
            pixels(source, NEXT)
            assert snapshot(replacement) == NEXT and snapshot(pixmap) == LIVE, 'remap must use new storage'
            blocker.destroy()
            producer.sync()
            wait(lambda: blocker.id not in clients(), 'closed blocker removed')

            source.configure(width=geom.width + 30, height=geom.height + 30)
            producer.sync()
            wait(lambda: read_source.get_geometry().width == geom.width + 30, 'client resize')
            resized = naming(read_source)
            pixels(source, OTHER)
            assert snapshot(resized) == OTHER and snapshot(replacement) == NEXT, 'resize must use new storage'

            def request(event, data):
                root.send_event(protocol.event.ClientMessage(window=source, client_type=producer.intern_atom(event),
                                data=(32, data)), event_mask=X.SubstructureRedirectMask)
                producer.sync()

            request('WM_CHANGE_STATE', [3, 0, 0, 0, 0])
            wait(lambda: property_value(read_source, 'WM_STATE', atoms('WM_STATE'))[:1] == [3]
                 and read_source.get_attributes().map_state == X.IsUnmapped, 'minimized source must leave the picker')
            assert source.id in clients()
            request('_NET_ACTIVE_WINDOW', [2, 0, 0, 0, 0])
            wait(lambda: candidate(read_source) and read_source.get_attributes().map_state == X.IsViewable,
                 'restored source must reappear in the picker')
            source.unmap()
            producer.sync()
            wait(lambda: source.id not in clients(), 'withdrawn client must leave EWMH list')
            assert not candidate(read_source), 'stale ICCCM state makes a withdrawn client a false source'
            assert not property_value(read_source, '_NET_WM_DESKTOP', Xatom.CARDINAL)
            source.map()
            producer.sync()
            wait(lambda: source.id in clients() and candidate(read_source), 'fresh MapRequest restores metadata')
            source.destroy()
            producer.sync()
            wait(lambda: source.id not in clients(), 'closed source removed')
            try:
                read_source.get_geometry()
                raise AssertionError('closed source still accepted capture')
            except (error.BadDrawable, error.BadWindow):
                pass
            for surface in (resized, replacement, pixmap):
                surface.free()
            observer.sync()
            print(f'PASS {MODE}: managed type fallback, real X11 occlusion and focus loss, workspace metadata, pixmap '
                  'lifetime across unmap/remap/resize, and withdrawn/closed source filtering')
        finally:
            wm.terminate()
            wm.wait(6)


def usage(pid):
    path = Path(f'/proc/{pid}')
    stat = (path / 'stat').read_text().rsplit(')', 1)[1].split()
    rss = int((path / 'status').read_text().split('VmRSS:')[1].split()[0])
    return (int(stat[11]) + int(stat[12])) / os.sysconf('SC_CLK_TCK'), rss


def measure(observer, pixmap, source, producer, wm, fps, width, height):
    # This observer reads the selected named pixmap in full. It runs
    # no compositor, encoding, Discord transport or frame preview.
    assert fps in (30, 60)
    xvfb = next(int(row.split()[0]) for row in
                sp.check_output(['ps', '-C', 'Xvfb', '-o', 'pid=,args='], text=True).splitlines()
                if row.split()[2] == os.environ['DISPLAY'])
    pids = (os.getpid(), wm, xvfb)
    initial = [usage(pid) for pid in pids]
    gc = source.create_gc()
    start = clock = time.perf_counter()
    frames = []
    values = set()
    while time.perf_counter() < start + 4:
        clock += 1 / fps
        gc.change(foreground=(OLD, LIVE, NEXT)[len(frames) % 3])
        source.fill_rectangle(gc, 0, 0, width, height)
        producer.sync()
        image = pixmap.get_image(0, 0, width, height, X.ZPixmap, 0xffffff)
        values.add(int.from_bytes(image.data[:4], 'little') & 0xffffff)
        frames.append(time.perf_counter())
        time.sleep(max(0, clock - time.perf_counter()))
    elapsed = time.perf_counter() - start
    gc.free()
    observer.sync()
    assert values == {OLD, LIVE, NEXT}
    final = [usage(pid) for pid in pids]
    intervals = [(b - a) * 1000 for a, b in zip(frames, frames[1:])]
    print(json.dumps({'size': f'{width}x{height}', 'target_fps': fps, 'observed_fps': len(frames) / elapsed,
                      'frame_p95_ms': statistics.quantiles(intervals, n=20)[18],
                      'fixture_cpu_pct': (final[0][0] - initial[0][0]) * 100 / elapsed,
                      'fixture_rss_kib': final[0][1],
                      'wm_cpu_pct': (final[1][0] - initial[1][0]) * 100 / elapsed,
                      'wm_rss_kib': final[1][1],
                      'xvfb_cpu_pct': (final[2][0] - initial[2][0]) * 100 / elapsed,
                      'xvfb_rss_kib': final[2][1]}), flush=True)


with tempfile.TemporaryDirectory(prefix='kohiko-native-capture-') as tmp:
    run(Path(tmp))
