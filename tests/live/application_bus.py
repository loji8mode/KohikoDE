"""A real org.freedesktop.Application on the fixture's private session bus."""
import os
import subprocess
import sys

import dbus.service
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib

DBusGMainLoop(set_as_default=True)
bus = dbus.SessionBus()
name = dbus.service.BusName('org.test.Service', bus=bus)
calls = []


class Service(dbus.service.Object):
    @dbus.service.method('org.freedesktop.Application', in_signature='a{sv}', out_signature='')
    def Activate(self, platform):
        calls.append('activate')

    @dbus.service.method('org.freedesktop.Application', in_signature='asa{sv}', out_signature='')
    def Open(self, uris, platform):
        calls.extend(map(str, uris))

    @dbus.service.method('org.freedesktop.Application', in_signature='sava{sv}', out_signature='')
    def ActivateAction(self, action, params, platform):
        calls.append(str(action))


service = Service(name, '/org/test/Service')
loop = GLib.MainLoop()
errors = []


def exercise():
    try:
        for args in [('--launch', 'org.test.Service.desktop'), ('demo:one', 'demo:two'),
                     ('--action', 'org.test.Service.desktop', 'New')]:
            subprocess.run([sys.argv[1], *args], timeout=5, check=True)
    except Exception as exc:
        errors.append(exc)
    finally:
        GLib.idle_add(loop.quit)


import threading
worker = threading.Thread(target=exercise)
worker.start()
loop.run()
worker.join()
assert not errors and calls == ['activate', 'demo:one', 'demo:two', 'New'], (calls, errors)
