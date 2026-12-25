"""Observe lock stacking and notifications on the test-only WM in private Xvfb."""
from contextlib import closing
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
from threading import Event, Thread
import time

import dbus
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib
from Xlib import X, Xatom, XK, display, error, protocol
from Xlib.ext import xtest

FIXTURE, CTL, MODE, TOPOLOGY = sys.argv[1:]
assert os.environ.get('KOHIKO_TEST_LOCK_FIXTURE') == '1'
INTERFACE = 'org.freedesktop.Notifications'
OBJECT = '/org/freedesktop/Notifications'
PRIVATE_PIXEL = 0xf1369a
WALLPAPER_PIXEL = 0x00cc44
BAR_PIXEL = 0xdd4400
COVER_PIXEL = 0x162839
DBusGMainLoop(set_as_default=True)
loop = GLib.MainContext.default()


def pump():
    while loop.pending():
        loop.iteration(False)


def wait(check, description):
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        pump()
        if result := check():
            return result
        time.sleep(.008)
    raise AssertionError(description)


def check_for(seconds, check):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        pump()
        check()
        time.sleep(.008)


def pixels(root, x):
    return int.from_bytes(root.get_image(x, 350, 1, 1, X.ZPixmap, 0xffffff).data[:3],
                          sys.byteorder)


def observe_cover(stop, result, width):
    with closing(display.Display()) as observer:
        root = observer.screen().root
        while not stop.is_set():
            # Sample both the bar strip (y=12) and main desktop/client row (y=350)
            # from t=0 before the WM even starts, catching any premature exposure.
            for row_y in (12, 350):
                row = root.get_image(0, row_y, width, 1, X.ZPixmap, 0xffffff).data
                samples = [int.from_bytes(row[x * 4:x * 4 + 3], sys.byteorder)
                           for x in range(180, width, 320)]
                if row_y == 350:
                    result['samples'] += 1
                    if COVER_PIXEL in samples:
                        result['locked'] += 1
                if any(px in (WALLPAPER_PIXEL, BAR_PIXEL, PRIVATE_PIXEL) for px in samples):
                    result['exposed'].append((row_y, samples))
                if result['locked'] and any(pixel != COVER_PIXEL for pixel in samples):
                    result['unexpected'].append((row_y, samples))
            stop.wait(.001)


def run(folder):
    if TOPOLOGY == 'dual':
        subprocess.run(['xrandr', '--addmode', 'screen_1', '1280x720'], check=True)
        subprocess.run(['xrandr', '--output', 'screen_1', '--mode', '1280x720',
                        '--right-of', 'screen'], check=True)
    env = os.environ.copy()
    for key in ('HOME', 'XDG_CONFIG_HOME', 'XDG_CONFIG_DIRS', 'XDG_CACHE_HOME',
                'XDG_DATA_HOME', 'XDG_DATA_DIRS', 'XDG_STATE_HOME', 'XDG_RUNTIME_DIR'):
        path = folder / key
        path.mkdir(mode=0o700)
        env[key] = str(path)
    config = folder / 'kohiko.conf'
    autostart = folder / 'autostart-probe'
    probe = Path(__file__).parent / 'fixtures/x11_launch_probe.py'
    autostart.write_text(f'#!/bin/sh\nexec "{sys.executable}" "{probe}" AutostartProbe\n')
    autostart.chmod(0o700)
    from PIL import Image
    wallpaper = folder / 'distinct-wallpaper.png'
    Image.new('RGB', (128, 128), ((WALLPAPER_PIXEL >> 16) & 0xff, (WALLPAPER_PIXEL >> 8) & 0xff, WALLPAPER_PIXEL & 0xff)).save(wallpaper)
    config.write_text(f'general.window_management_mode={MODE}\nkeyboard.layouts=\n'
                      'launcher.file_search=false\nlockscreen.after=always\nlockscreen.show_username=false\n'
                      f'lockscreen.background_color=0x{COVER_PIXEL:x}\n'
                      'lockscreen.use_desktop_wallpaper=false\n'
                      f'wallpaper.default={wallpaper}\n'
                      f'bar.background_color=0x{BAR_PIXEL:x}\n'
                      'bootsplash.enabled=false\n'
                      f'auto_start_programs={autostart}\n')
    auth_log = folder / 'auth.log'
    env.update(KOHIKO_CONFIG_PATH=str(config), KOHIKO_STATE_DIR=str(folder),
               KOHIKO_TEST_AUTH_LOG=str(auth_log),
               KOHIKO_NO_AUTO_VOLUMES='1', DBUS_SYSTEM_BUS_ADDRESS=f'unix:path={folder}/none')

    with closing(display.Display()) as d:
        root = d.screen().root
        width = root.get_geometry().width
        managed = d.intern_atom('_NET_CLIENT_LIST')
        active = d.intern_atom('_NET_ACTIVE_WINDOW')
        wm_type = d.intern_atom('_NET_WM_WINDOW_TYPE')
        notice = d.intern_atom('_NET_WM_WINDOW_TYPE_NOTIFICATION')
        state = d.intern_atom('_NET_WM_STATE')
        fullscreen = d.intern_atom('_NET_WM_STATE_FULLSCREEN')
        modal = d.intern_atom('_NET_WM_STATE_MODAL')
        root.change_attributes(event_mask=X.SubstructureNotifyMask)
        d.sync()

        def ctl(*args):
            return subprocess.check_output([CTL, *args], env=env, text=True, timeout=3).strip()

        def cards():
            result = []
            for window in root.query_tree().children:
                try:
                    kind = window.get_full_property(wm_type, Xatom.ATOM)
                    if kind and notice in kind.value and window.get_attributes().map_state == X.IsViewable:
                        result.append(window)
                except error.BadWindow:
                    pass
            return result

        def only(count):
            return wait(lambda: (result,) if len(result := cards()) == count else None,
                        f'expected {count} notification cards')[0]

        def key(symbol):
            code = d.keysym_to_keycode(XK.string_to_keysym(symbol))
            xtest.fake_input(d, X.KeyPress, code)
            xtest.fake_input(d, X.KeyRelease, code)

        def unlock():
            for symbol in 'fixture':
                key(symbol)
            key('Return')
            d.sync()
            wait(lambda: cover.get_attributes().map_state == X.IsUnmapped, 'fixture did not unlock')

        def mapped(win):
            client_ids = root.get_full_property(managed, Xatom.WINDOW)
            return client_ids and win.id in client_ids.value and win.get_attributes().map_state == X.IsViewable

        def under_cover(windows):
            if not all(mapped(window) for window in windows):
                return False
            order = root.query_tree().children
            assert all(order.index(window) < order.index(cover) for window in windows)
            return True

        def capture(label):
            destination = os.environ.get('KOHIKO_LOCK_SHOTS')
            if not destination:
                return
            from PIL import Image
            bounds = root.get_geometry()
            frame = root.get_image(0, 0, bounds.width, bounds.height, X.ZPixmap, 0xffffff)
            Image.frombytes('RGB', (bounds.width, bounds.height), frame.data, 'raw', 'BGRX').save(
                Path(destination) / f'{MODE}-{TOPOLOGY}-{label}.png')

        def no_cards():
            assert not cards(), 'notification mapped during lock'

        stop = Event()
        result = {'samples': 0, 'locked': 0, 'unexpected': [], 'exposed': []}
        observer = Thread(target=observe_cover, args=(stop, result, width), daemon=True)
        observer.start()
        log = (folder / 'wm.log').open('w+')
        proc = subprocess.Popen([FIXTURE], env=env, stdout=log, stderr=subprocess.STDOUT)
        pid = None
        try:
            marker = folder / 'XDG_RUNTIME_DIR/AutostartProbe'
            pid, xid = map(int, wait(lambda: marker.exists() and marker.read_text(),
                                    'startup client did not map').split())
            startup = d.create_resource_object('window', xid)
            cover = d.get_input_focus().focus
            assert cover != startup and cover.get_attributes().override_redirect
            assert (cover.get_geometry().width, cover.get_geometry().height) == (width, 720)
            cover.change_attributes(event_mask=X.VisibilityChangeMask)
            d.sync()
            wait(lambda: under_cover([startup]), 'startup client not held below lock cover')
            capture('startup-locked')
            assert all(pixels(root, x) == COVER_PIXEL for x in range(180, width, 320))

            burst = []
            for i in range(20):
                win = root.create_window(0, 0, 1200, 720, 0, X.CopyFromParent, X.InputOutput,
                                         background_pixel=PRIVATE_PIXEL, event_mask=X.KeyPressMask)
                win.set_wm_class('LockProbe', 'LockProbe')
                if i % 2:
                    win.set_wm_transient_for(startup)
                win.change_property(state, Xatom.ATOM, 32, [modal if i % 2 else fullscreen])
                win.map()
                d.flush()
                time.sleep(.005)
                burst.append(win)
            wait(lambda: under_cover(burst), 'burst clients not held below lock cover')
            for win in burst:
                win.configure(stack_mode=X.Above)
                root.send_event(protocol.event.ClientMessage(window=win, client_type=active,
                    data=(32, [2, 0, 0, 0, 0])), event_mask=X.SubstructureRedirectMask)
                d.flush()
                time.sleep(.004)
            assert under_cover(burst) and d.get_input_focus().focus == cover

            # Override-redirect popup mapped while locked must be pushed beneath cover.
            or_popup = root.create_window(120, 120, 320, 220, 0, X.CopyFromParent, X.InputOutput,
                                          background_pixel=PRIVATE_PIXEL, override_redirect=True)
            or_popup.map()
            d.sync()
            wait(lambda: root.query_tree().children.index(or_popup) < root.query_tree().children.index(cover),
                 'override-redirect popup was not pushed below lock cover')
            or_popup.destroy()
            d.sync()
            # Drain the transient VisibilityNotify caused by mapping the synthetic
            # override-redirect test window, asserting cover ended unobscured.
            or_vis = []
            while d.pending_events():
                ev = d.next_event()
                if ev.type == X.VisibilityNotify and ev.window == cover:
                    or_vis.append(ev.state)
            if or_vis:
                assert or_vis[-1] == X.VisibilityUnobscured, 'lock cover remained obscured after override-redirect popup'

            key('z')
            key('BackSpace')
            d.sync()
            while d.pending_events():
                event = d.next_event()
                assert event.type != X.KeyPress, 'locked key reached a client'
                if event.type == X.VisibilityNotify and event.window == cover:
                    assert event.state == X.VisibilityUnobscured, 'server reported an obscured lock cover'
            for win in burst:
                win.destroy()
            d.sync()
            # Empty Enter, wrong password, and Escape cancel must keep desktop locked.
            # Interactive empty Enter must hit Authenticate(), never ProbePasswordless().
            key('Return')
            d.sync()
            check_for(0.15, lambda: cover.get_attributes().map_state == X.IsViewable)
            auth_entries = auth_log.read_text().splitlines()
            assert auth_entries and auth_entries[0] == 'probe:empty', auth_entries
            assert 'interactive:empty' in auth_entries, auth_entries
            for symbol in 'wrong':
                key(symbol)
            key('Return')
            d.sync()
            check_for(0.15, lambda: cover.get_attributes().map_state == X.IsViewable)
            for symbol in 'fi':
                key(symbol)
            key('Escape')
            key('Return')
            d.sync()
            check_for(0.15, lambda: cover.get_attributes().map_state == X.IsViewable)

            stop.set()
            observer.join(3)
            assert result['locked'] >= 30 and not result['unexpected'] and not result['exposed'], result
            if TOPOLOGY == 'dual':
                for settings in (['--off'], ['--mode', '1280x720', '--right-of', 'screen']):
                    subprocess.run(['xrandr', '--output', 'screen_1', *settings], check=True)
                    wait(lambda: cover.get_geometry().width == root.get_geometry().width,
                         'lock cover did not follow a framebuffer resize')
                    assert d.get_input_focus().focus == cover
                    assert pixels(root, root.get_geometry().width - 100) == COVER_PIXEL
            unlock()
            wait(lambda: d.get_input_focus().focus == startup and
                 root.get_full_property(active, Xatom.WINDOW).value[0] == startup.id,
                 'unlock did not restore client focus and EWMH state')

            bus = dbus.SessionBus(private=True)
            wait(lambda: bus.name_has_owner(INTERFACE), 'notification provider did not start')
            api = dbus.Interface(bus.get_object(INTERFACE, OBJECT), INTERFACE)
            closed, invoked = [], []
            bus.add_signal_receiver(lambda i, reason: closed.append((int(i), int(reason))),
                                    signal_name='NotificationClosed', dbus_interface=INTERFACE, path=OBJECT)
            bus.add_signal_receiver(lambda i, action: invoked.append((int(i), str(action))),
                                    signal_name='ActionInvoked', dbus_interface=INTERFACE, path=OBJECT)

            def notify(title, ms, replace=0, actions=()):
                return int(api.Notify('Lock fixture', dbus.UInt32(replace), '', title, '',
                                      dbus.Array(actions, signature='s'), dbus.Dictionary({}, signature='sv'),
                                      dbus.Int32(ms)))

            def close(i):
                api.CloseNotification(dbus.UInt32(i))

            def not_expired(i):
                assert all(closed_id != i for closed_id, _ in closed)

            first = notify('Pause this notification', 900)
            original, = only(1)
            time.sleep(.23)
            assert ctl('dispatch', 'lock') == 'ok'
            only(0)
            queued = notify('Pending', 380)
            persistent = notify('Persistent', 0, actions=('default', 'Open'))
            assert notify('Replacement', 460, replace=queued) == queued
            canceled = notify('Close during lock', 400)
            close(canceled)
            wait(lambda: (canceled, 3) in closed, 'missed cancellation signal')
            assert ctl('notify-audio', 'Synthetic audio change') == 'ok'
            check_for(1.0, no_cards)
            assert closed == [(canceled, 3)], closed

            # Neither notifications nor their old timestamps survive as mapped
            # windows between the lock transition and a successful unlock.
            d.sync()
            while d.pending_events():
                d.next_event()
            unlock()
            cards_after = only(4)
            capture('unlock-delivery')
            unmap_seen = False
            while d.pending_events():
                event = d.next_event()
                if event.type == X.UnmapNotify and event.window == cover:
                    unmap_seen = True
                if event.type == X.MapNotify and event.window in cards_after:
                    assert unmap_seen, 'card mapped before cover was removed'
            assert unmap_seen and original in cards_after
            # Original, queued, persistent, then the native Audio card.
            newest_first = sorted(cards_after, key=lambda w: w.get_geometry().y, reverse=True)
            assert newest_first[-1] == original, 'original card lost stack order'
            unlock_time = time.monotonic()
            wait(lambda: (queued, 1) in closed, 'replacement did not expire after unlock')
            assert .19 < time.monotonic() - unlock_time < .94
            assert (first, 1) not in closed, 'paused notification expired too early'
            wait(lambda: (first, 1) in closed, 'pre-lock lifetime was not resumed')
            assert time.monotonic() - unlock_time < .87
            assert not any(i == persistent for i, _ in closed)
            persistent_card = newest_first[1]
            bounds = persistent_card.get_geometry()
            xtest.fake_input(d, X.MotionNotify, x=bounds.x + 14, y=bounds.y + bounds.height // 2)
            xtest.fake_input(d, X.ButtonPress, 1)
            xtest.fake_input(d, X.ButtonRelease, 1)
            d.sync()
            wait(lambda: (persistent, 'default') in invoked and (persistent, 2) in closed,
                 'queued action or dismissal was lost')
            after = notify('After unlocking', 150)
            wait(lambda: (after, 1) in closed, 'normal delivery after unlock failed')

            assert ctl('dispatch', 'lock') == 'ok'
            flood = [notify(f'Bounded queue {i}', 0) for i in range(24)]
            check_for(1.05, no_cards)  # Cross the provider's one-second rate limit.
            flood += [notify(f'Bounded queue {i}', 0) for i in range(24, 36)]
            wait(lambda: all((i, 4) in closed for i in flood[:5]), 'queue was not bounded')
            assert not any(i in flood[5:] for i, _ in closed)
            no_cards()
            # Keep enough persistent rows to fill the visible stack after unlock.
            for i in flood[11:]:
                close(i)
            behind_stack = notify('Wait for a visible slot', 240)
            unlock()
            only(5)
            check_for(.3, lambda: not_expired(behind_stack))
            for i in flood[5:11]:
                close(i)
            wait(lambda: (behind_stack, 1) in closed, 'waiting notification did not expire after showing')

            print(f'PASS {MODE} {TOPOLOGY}: {result["locked"]} lock frames, '
                  'zero premature bar/wallpaper/client exposure, wrong password, Escape cancel, '
                  'managed stacking, focus, notification pause, queue, delivery and overflow')
        finally:
            stop.set()
            observer.join(3)
            if pid is not None:
                os.kill(pid, signal.SIGTERM)
            proc.terminate()
            proc.wait(8)
            if sys.exc_info()[0]:
                log.seek(0)
                print(log.read(), file=sys.stderr)
            log.close()

        # Verify fail-closed startup when LockScreen initialization fails (after primary WM exits).
        fail_env = env.copy()
        fail_env['KOHIKO_TEST_LOCK_FAIL'] = '1'
        fail_rc = subprocess.call([FIXTURE], env=fail_env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        assert fail_rc != 0, 'startup lock failure did not fail closed'

        # Verify crash-recovery fallback preserves lockscreen.after=always even with bootsplash.enabled=true.
        rec_cfg = folder / 'kohiko.conf'
        rec_cfg.write_text(rec_cfg.read_text().replace('bootsplash.enabled=false', 'bootsplash.enabled=true'))
        state_dir = folder / 'XDG_DATA_HOME' / 'kohiko'
        state_dir.mkdir(parents=True, exist_ok=True)
        (state_dir / 'starting').write_text('')
        rec_log = (folder / 'recovery.log').open('w+')
        rec_proc = subprocess.Popen([FIXTURE], env=env, stdout=rec_log, stderr=subprocess.STDOUT)
        try:
            wait(lambda: '[INFO] ready' in (folder / 'recovery.log').read_text(), 'recovery WM not ready')
            rec_focus = d.get_input_focus().focus
            assert rec_focus.get_attributes().override_redirect, 'crash recovery did not stay locked'
            print(f'PASS {MODE} {TOPOLOGY}: fail-closed lock failure and crash-recovery lock preserved (bootsplash=true)')
        finally:
            rec_proc.terminate()
            rec_proc.wait(8)
            rec_log.close()


with tempfile.TemporaryDirectory(prefix='kohiko-lock-privacy-') as tmp:
    run(Path(tmp))
