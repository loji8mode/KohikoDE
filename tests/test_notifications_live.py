"""Freedesktop Notifications contract over a fresh D-Bus and X server."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

import dbus
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib
from Xlib import X, Xatom, display, error
from Xlib.ext import xtest

INTERFACE = 'org.freedesktop.Notifications'
OBJECT = '/org/freedesktop/Notifications'
WM, CTL = (str(Path(arg).resolve()) for arg in sys.argv[1:])
DBusGMainLoop(set_as_default=True)
loop = GLib.MainContext.default()


def wait_for(description, condition):
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        while loop.pending():
            loop.iteration(False)
        result = condition()
        if result:
            return result
        time.sleep(.015)
    raise AssertionError(description)


def run():
    competing = dbus.SessionBus(private=True)
    assert competing.request_name(INTERFACE, dbus.bus.NAME_FLAG_DO_NOT_QUEUE) == 1
    client = dbus.SessionBus(private=True)
    second = dbus.SessionBus(private=True)
    conn = display.Display()
    root = conn.screen().root
    atom = conn.intern_atom('_NET_WM_WINDOW_TYPE')
    notification = conn.intern_atom('_NET_WM_WINDOW_TYPE_NOTIFICATION')

    def cards():
        found = []
        for window in root.query_tree().children:
            try:
                props = window.get_full_property(atom, Xatom.ATOM)
                if props and notification in props.value:
                    attrs = window.get_attributes()
                    if attrs.map_state == X.IsViewable:
                        assert attrs.override_redirect
                        found.append(window)
            except error.BadWindow:
                continue
        return found

    def only(count):
        return wait_for(f'expected {count} visible cards', lambda: [current] if len(current := cards()) == count else None)[0]

    def ctl(*args):
        return subprocess.check_output([CTL, *args], text=True, timeout=3).strip()

    proc = subprocess.Popen([WM], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        socket = Path('/tmp/kohiko' + os.environ['DISPLAY'].replace(':', '_').replace('.', '_') + '.sock')
        wait_for('WM did not start', socket.is_socket)
        assert 'Another notification provider' in ctl('notificationstatus')
        assert client.get_name_owner(INTERFACE) == competing.get_unique_name()
        competing.release_name(INTERFACE)

        def owns():
            try:
                return client.get_name_owner(INTERFACE) != competing.get_unique_name()
            except dbus.DBusException:
                return False

        wait_for('Kohiko did not acquire the released name', owns)
        api = dbus.Interface(client.get_object(INTERFACE, OBJECT), INTERFACE)
        other = dbus.Interface(second.get_object(INTERFACE, OBJECT), INTERFACE)
        assert api.GetServerInformation()[0] == 'KohikoDE'
        assert set(api.GetCapabilities()) == {'actions', 'body', 'icon-static'}

        closed, invoked = [], []
        client.add_signal_receiver(lambda i, why: closed.append((int(i), int(why))),
                                   signal_name='NotificationClosed', dbus_interface=INTERFACE, path=OBJECT)
        client.add_signal_receiver(lambda i, action: invoked.append((int(i), str(action))),
                                   signal_name='ActionInvoked', dbus_interface=INTERFACE, path=OBJECT)

        def notify(app, key, *, requested=0, replacement=0, iface=api, actions=(),
                   title='Title ‹λ›', body='Body <b>literal</b>\n' + ('very long words ' * 100), icon='', **hints):
            hints['desktop-entry'] = dbus.String(key)
            return int(iface.Notify(app, dbus.UInt32(replacement), icon, title, body,
                                    dbus.Array(actions, signature='s'),
                                    dbus.Dictionary(hints, signature='sv'), dbus.Int32(requested)))

        def click(window, x, y):
            geom = window.get_geometry()
            conn.xtest_fake_input(X.MotionNotify, x=geom.x + x, y=geom.y + y)
            conn.xtest_fake_input(X.ButtonPress, 1)
            conn.xtest_fake_input(X.ButtonRelease, 1)
            conn.sync()

        malformed = dbus.Struct((dbus.Int32(99999), dbus.Int32(4), dbus.Int32(-4), dbus.Boolean(True),
                                 dbus.Int32(8), dbus.Int32(4), dbus.ByteArray(b'\0' * 4)))
        valid = dbus.Struct((dbus.Int32(8), dbus.Int32(8), dbus.Int32(32), dbus.Boolean(True),
                             dbus.Int32(8), dbus.Int32(4), dbus.ByteArray(bytes([216, 42, 91, 200]) * 64)))
        from PIL import Image, ImageDraw

        output = os.environ.get('KOHIKO_NOTIFICATION_SHOTS')
        reference = os.getenv('KOHIKO_NOTIFICATION_LAYOUT_BASELINE') == '1'
        app = 'Chat fixture'
        icon_path = Path(os.environ['XDG_DATA_HOME']) / 'icons/kohiko-fixture-chat.png'
        icon_path.parent.mkdir(exist_ok=True)
        icon_name = 'kohiko-fixture-chat'
        icon_art = Image.new('RGBA', (32, 32), (87, 102, 225, 255))
        ImageDraw.Draw(icon_art).rounded_rectangle((6, 9, 26, 22), 4, fill='white')
        icon_art.save(icon_path)
        avatar_art = Image.new('RGBA', (32, 32), (233, 186, 145, 255))
        portrait = ImageDraw.Draw(avatar_art)
        portrait.ellipse((10, 5, 22, 17), fill='#784bad')
        portrait.ellipse((5, 18, 27, 38), fill='#784bad')
        avatar = dbus.Struct((dbus.Int32(32), dbus.Int32(32), dbus.Int32(128), dbus.Boolean(True),
                              dbus.Int32(8), dbus.Int32(4), dbus.ByteArray(avatar_art.tobytes())))

        def capture(name, window=None):
            if not output:
                return
            window = window or root
            geom = window.get_geometry()
            pixels = window.get_image(0, 0, geom.width, geom.height, X.ZPixmap, 0xffffff)
            Image.frombytes('RGB', (geom.width, geom.height), pixels.data, 'raw', 'BGRX').save(
                Path(output) / f'notification-{name}.png')

        layouts = {}
        for name, body, title, hints, icon in (
            ('single', '!', 'Mira', {}, ''),
            ('short', 'Meet at 18:30?', 'Mira', {}, icon_name),
            ('avatar', 'Yes!', 'Mira', {'image-data': avatar}, icon_name),
            ('multiline', 'First line\nSecond line\nThird line', 'Mira', {}, icon_name),
            ('long', 'A long message about the demo. ' * 18, 'Mira', {'image-data': avatar}, icon_name),
        ):
            nid = notify(app, 'org.kohiko.Chat', body=body, title=title, icon=icon, **hints)
            visible = only(1)[0]
            geom = visible.get_geometry()
            layouts[name] = (geom.width, geom.height)
            wait_for('card pixels did not render', lambda: len(set(visible.get_image(
                4, 2, geom.width-8, geom.height-4, X.ZPixmap, 0xffffff).data)) > 20)
            capture(name, visible)
            api.CloseNotification(dbus.UInt32(nid))
            only(0)
        open_ids = [notify(app, 'org.kohiko.Chat', body=body, title='Mira', icon=icon_name,
                           **({'image-data': avatar} if i == 1 else {}))
                    for i, body in enumerate(('!', 'Ready when you are.', 'First line\nSecond line'))]
        stack = sorted((window.get_geometry() for window in only(3)), key=lambda geom: geom.y)
        assert all(a.y + a.height < b.y for a, b in zip(stack, stack[1:]))
        capture('stack')
        for nid in open_ids:
            api.CloseNotification(dbus.UInt32(nid))
        only(0)
        print(f'Notification dimensions: {layouts}')
        if not reference:
            assert layouts['single'][0] <= 165 and layouts['single'][1] <= 56
            assert layouts['short'][0] > layouts['single'][0]
            assert layouts['avatar'][0] > layouts['short'][0]
            assert layouts['multiline'][1] > layouts['short'][1]
            assert layouts['long'][1] >= layouts['multiline'][1] and layouts['long'][0] <= 392
        else:
            return

        focus = conn.get_input_focus().focus
        first = notify('First app', 'org.kohiko.First.desktop', **{'image-data': malformed})
        second_id = notify('Second app', 'org.kohiko.Second', actions=('action', 'Open'),
                           **{'image-data': valid})
        a, b = only(2)
        one, two = (w.get_geometry() for w in (a, b))
        assert one.y != two.y and min(one.y + one.height, two.y + two.height) <= max(one.y, two.y)
        assert conn.get_input_focus().focus == focus
        assert notify('First app', 'org.kohiko.First', replacement=first) == first
        only(2)
        foreign = notify('Third app', 'org.kohiko.Third', replacement=first, iface=other)
        assert foreign != first
        try:
            other.CloseNotification(dbus.UInt32(first))
        except dbus.DBusException:
            pass
        else:
            raise AssertionError('cross-client close succeeded')
        other.CloseNotification(dbus.UInt32(foreign))
        only(2)
        api.CloseNotification(dbus.UInt32(first))
        wait_for('client close signal', lambda: (first, 3) in closed)

        visible = only(1)[0]
        geom = visible.get_geometry()
        click(visible, 30, geom.height - 18)
        only(0)
        wait_for('action or dismissal signal missing', lambda: (second_id, 'action') in invoked and
                 (second_id, 2) in closed)
        manual = notify('First app', 'org.kohiko.First')
        visible = only(1)[0]
        click(visible, visible.get_geometry().width - 18, 18)
        only(0)
        wait_for('close button signal missing', lambda: (manual, 2) in closed)

        config = Path(os.environ['KOHIKO_CONFIG_PATH'])
        first = notify('First app', 'org.kohiko.First')
        second_id = notify('Second app', 'org.kohiko.Second')
        only(2)
        with config.open('a') as file:
            file.write('\nnotifications.disabled_apps=desktop:org.kohiko.First\n')
        assert ctl('reloadnotifications') == 'ok'
        only(1)
        wait_for('existing blocked popup was not closed', lambda: (first, 4) in closed)
        blocked = notify('First app', 'org.kohiko.First.desktop')
        wait_for('blocked notification receipt', lambda: (blocked, 4) in closed)
        only(1)
        with config.open('a') as file:
            file.write('\nnotifications.enabled=false\n')
        assert ctl('reloadnotifications') == 'ok'
        only(0)
        blocked = notify('Second app', 'org.kohiko.Second')
        wait_for('global preference not applied', lambda: (blocked, 4) in closed)
        assert ctl('notificationpreview') == 'ok'
        only(1)
        assert ctl('reloadnotifications') == 'ok'
        only(0)
        with config.open('a') as file:
            file.write('\nnotifications.enabled=true\nnotifications.timeout_ms=95\n')
        assert ctl('reloadnotifications') == 'ok'
        expires = notify('Second app', 'org.kohiko.Second', requested=0)
        only(1)
        wait_for('application timeout override did not expire', lambda: (expires, 1) in closed)
        only(0)

        with config.open('a') as file:
            file.write('\nnotifications.timeout_ms=0\n')
        assert ctl('reloadnotifications') == 'ok'
        only(0)

        # Discord inactive-workspace notification + urgency + unsolicited activation check.
        from Xlib import XK, protocol
        active_atom = conn.intern_atom('_NET_ACTIVE_WINDOW')
        current_desktop_atom = conn.intern_atom('_NET_CURRENT_DESKTOP')
        clients_atom = conn.intern_atom('_NET_CLIENT_LIST')
        discord = root.create_window(40, 40, 400, 300, 0, X.CopyFromParent, X.InputOutput,
                                     event_mask=X.FocusChangeMask | X.KeyPressMask | X.StructureNotifyMask)
        discord.set_wm_name('Discord')
        discord.set_wm_class('discord', 'discord')
        discord.map()
        conn.sync()
        wait_for('discord not managed', lambda: (p := root.get_full_property(clients_atom, Xatom.WINDOW)) is not None and discord.id in p.value)
        wait_for('discord initial focus', lambda: conn.get_input_focus().focus == discord)
        assert ctl('dispatch', 'workspace', '2') == 'ok'
        wait_for('discord unmapped on ws2', lambda: discord.get_attributes().map_state == X.IsUnmapped)
        zen = root.create_window(40, 40, 400, 300, 0, X.CopyFromParent, X.InputOutput,
                                 event_mask=X.FocusChangeMask | X.KeyPressMask | X.StructureNotifyMask)
        zen.set_wm_name('Zen')
        zen.set_wm_class('zen', 'zen')
        zen.map()
        conn.sync()
        wait_for('zen focus on ws2', lambda: conn.get_input_focus().focus == zen)
        # Put pointer over zen BEFORE bg_new maps so bg_new stays unfocused (FocusSerial == 0).
        zg = zen.get_geometry()
        conn.xtest_fake_input(X.MotionNotify, x=zg.x + 20, y=zg.y + 20)
        conn.sync()
        bg_new = root.create_window(40, 40, 300, 200, 0, X.CopyFromParent, X.InputOutput,
                                    event_mask=X.FocusChangeMask | X.KeyPressMask)
        bg_new.set_wm_name('BgUnfocused')
        bg_new.set_wm_class('bgunfocused', 'BgUnfocused')
        bg_new.map()
        conn.sync()
        wait_for('bg_new managed', lambda: (p := root.get_full_property(clients_atom, Xatom.WINDOW)) is not None and bg_new.id in p.value)
        wait_for('zen kept focus under pointer', lambda: conn.get_input_focus().focus == zen)
        # Send Discord notification with default action + urgency hint while on inactive workspace 1.
        discord.set_wm_hints(flags=256)  # XUrgencyHint
        conn.sync()
        d_notif = notify('Discord', 'discord', requested=0, actions=('default', 'View'), title='Ping', body='Message')
        d_card, = only(1)
        assert conn.get_input_focus().focus == zen
        assert root.get_full_property(active_atom, Xatom.WINDOW).value[0] == zen.id
        assert root.get_full_property(current_desktop_atom, Xatom.CARDINAL).value[0] == 1
        # Unsolicited source-1 activation from unfocused bg_new must not steal focus from zen.
        root.send_event(protocol.event.ClientMessage(window=bg_new, client_type=active_atom,
                        data=(32, [1, 0, 0, 0, 0])), event_mask=X.SubstructureRedirectMask)
        conn.sync()
        time.sleep(0.08)
        assert conn.get_input_focus().focus == zen
        # Actual key delivery still goes to zen on workspace 2.
        while conn.pending_events():
            conn.next_event()
        kc = conn.keysym_to_keycode(XK.string_to_keysym('z'))
        xtest.fake_input(conn, X.KeyPress, kc)
        xtest.fake_input(conn, X.KeyRelease, kc)
        conn.sync()
        got_keys = []
        deadline = time.monotonic() + 0.3
        while time.monotonic() < deadline:
            while conn.pending_events():
                ev = conn.next_event()
                if ev.type == X.KeyPress and ev.detail == kc:
                    got_keys.append(ev.window.id)
            if got_keys:
                break
            time.sleep(0.01)
        assert got_keys == [zen.id], f'key went to {got_keys}'
        # Clicking the Discord notification card invokes its default action.
        click(d_card, 16, 16)
        wait_for('discord notification action invoked', lambda: (d_notif, 'default') in invoked)
        only(0)
        # Explicit activation of Discord switches to workspace 1 and focuses it.
        root.send_event(protocol.event.ClientMessage(window=discord, client_type=active_atom,
                        data=(32, [2, 0, 0, 0, 0])), event_mask=X.SubstructureRedirectMask)
        conn.sync()
        wait_for('discord explicit activation switched ws and focused', lambda:
                 root.get_full_property(current_desktop_atom, Xatom.CARDINAL).value[0] == 0 and
                 conn.get_input_focus().focus == discord)
        for w in (bg_new, zen, discord):
            w.destroy()
        conn.sync()

        visible = notify('Second app', 'org.kohiko.Second')
        only(1)
        assert ctl('dispatch', 'lock') == 'ok'
        only(0)
        hidden = notify('Second app', 'org.kohiko.Second')
        api.CloseNotification(dbus.UInt32(hidden))
        wait_for('sender could not close the queued notification', lambda: (hidden, 3) in closed)
        assert all(i != visible for i, _ in closed)
        assert ctl('notificationpreview').startswith('error:')
        only(0)

        discovered = (Path(os.environ['XDG_STATE_HOME']) / 'kohiko/notification-apps.tsv').read_text()
        assert discovered.count('desktop:org.kohiko.First\t') == 1
        assert 'Second app' in discovered and 'Third app' in discovered
        print('PASS: provider handoff, signatures, valid/malformed avatars, stacking, focus, replacement, '
              'action and close signals, timeouts, preferences, persistent identities and lock privacy')
    finally:
        proc.terminate()
        proc.wait(timeout=5)


with tempfile.TemporaryDirectory(prefix='kohiko-notifications-') as td:
    for key, component in (('HOME', 'home'), ('XDG_CONFIG_HOME', 'config'), ('XDG_CONFIG_DIRS', 'empty'),
                           ('XDG_CACHE_HOME', 'cache'), ('XDG_DATA_HOME', 'data'), ('XDG_STATE_HOME', 'state'),
                           ('XDG_RUNTIME_DIR', 'runtime')):
        path = Path(td) / component
        path.mkdir(mode=0o700)
        os.environ[key] = str(path)
    config = Path(td) / 'config/kohiko.conf'
    config.write_text('general.window_management_mode=rules\nlauncher.file_search=false\nauto_start_programs=\n')
    os.environ.update(KOHIKO_CONFIG_PATH=str(config), KOHIKO_STATE_DIR=td, KOHIKO_NO_AUTO_VOLUMES='1',
                      DBUS_SYSTEM_BUS_ADDRESS=f'unix:path={td}/no-system-bus')
    run()
