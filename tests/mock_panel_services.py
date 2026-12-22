"""Private D-Bus fixtures for event-driven Network and Bluetooth tray updates."""
import dbus
import dbus.mainloop.glib
import dbus.service
from gi.repository import GLib
import mock_networkmanager as nm

CTRL = 'org.kohiko.PanelFixture'
BLUE = 'org.bluez.Device1'
ADAPTER = 'org.bluez.Adapter1'
MANAGER = 'org.freedesktop.DBus.ObjectManager'
PROPS = 'org.freedesktop.DBus.Properties'
OBJECTS = 'a{oa{sa{sv}}}'


class SignalObject(nm.PropertyObject):
    @dbus.service.signal(PROPS, signature='sa{sv}as')
    def PropertiesChanged(self, interface, changed, invalidated):
        pass

    def edit(self, interface, name, value):
        self.set_prop(interface, name, value)
        self.PropertiesChanged(interface, {name: value}, [])


class Access(nm.AccessPoint, SignalObject):
    pass


class Bluez(dbus.service.Object):
    @dbus.service.method(MANAGER, out_signature=OBJECTS)
    def GetManagedObjects(self):
        return {x.object_path: dbus.Dictionary(x.props, signature='sa{sv}') for x in self.devices}


class Fixture(dbus.service.Object):
    @dbus.service.method(CTRL, in_signature='s')
    def Change(self, kind):
        self.phase[kind] = not self.phase.get(kind, False)
        if kind == 'network':
            self.ap.edit(nm.AP_IFACE, 'Strength', dbus.Byte(31 if self.phase[kind] else 83))
        elif kind == 'bluetooth':
            self.device.edit('org.bluez.Battery1', 'Percentage', dbus.Byte(47 if self.phase[kind] else 91))
        elif kind == 'disconnect':
            self.device.edit(BLUE, 'Connected', dbus.Boolean(False))
        elif kind == 'off':
            self.adapter.edit(ADAPTER, 'Powered', dbus.Boolean(False))


dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
bus = dbus.SystemBus()
names = [dbus.service.BusName(n, bus) for n in (CTRL, 'org.bluez', 'org.freedesktop.NetworkManager')]
settings = nm.Settings(bus)
network = nm.NetworkManager(bus, settings)
network.set_prop(nm.NM_IFACE, 'WirelessEnabled', dbus.Boolean(True))
network.set_prop(nm.NM_IFACE, 'NetworkingEnabled', dbus.Boolean(True))
ap = Access(bus, '/org/freedesktop/NetworkManager/AccessPoint/0', 'Studio Wi-Fi', 83, True)
wifi = nm.Device(bus, '/org/freedesktop/NetworkManager/Devices/0', 'wlan0', [ap])
wifi.set_prop(nm.WIRELESS_IFACE, 'ActiveAccessPoint', dbus.ObjectPath(ap.path))
network.set_devices([wifi.path])
adapter = SignalObject(bus, '/org/bluez/hci0')
adapter.object_path = '/org/bluez/hci0'
adapter.props[ADAPTER] = {'Powered': dbus.Boolean(True), 'Alias': dbus.String('Test adapter')}
device = SignalObject(bus, '/org/bluez/hci0/dev_AA_00_11_22_33_44')
device.object_path = '/org/bluez/hci0/dev_AA_00_11_22_33_44'
device.props[BLUE] = {'Alias': dbus.String('Studio headset'), 'Address': dbus.String('AA:00:11:22:33:44'),
                      'Connected': dbus.Boolean(True), 'Paired': dbus.Boolean(True), 'Icon': dbus.String('audio-headset')}
device.props['org.bluez.Battery1'] = {'Percentage': dbus.Byte(91)}
bluez = Bluez(bus, '/')
bluez.devices = [adapter, device]
fixture = Fixture(bus, '/org/kohiko/PanelFixture')
fixture.phase = {}
fixture.ap, fixture.adapter, fixture.device = ap, adapter, device
print('ready', flush=True)
GLib.MainLoop().run()
