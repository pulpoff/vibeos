#!/usr/bin/python3
# vibeos-sandbox-status against mock NetworkManager, BlueZ and ModemManager: what an app with the wifi, wifi-scan,
# bluetooth or modem permission sees, and that it sees nothing more. Two buses of its own: the "system" one, where this script
# (run again with --mock) plays the three services, and a session bus that starts vibeos-sandbox-status the way the
# phone's does, from service files.
#
# usage: test-status.py VIBEOS-SANDBOX-STATUS BUILD_DIR
import os
import shutil
import subprocess
import sys
import tempfile
import time

from gi.repository import Gio, GLib

BUS_CONFIG = '''<busconfig><type>%s</type><listen>unix:path=%s</listen><auth>EXTERNAL</auth>%s
<policy context="default"><allow send_destination="*" eavesdrop="true"/><allow eavesdrop="true"/>
<allow own="*"/></policy></busconfig>'''

PROPS = 'org.freedesktop.DBus.Properties'
CONTROL, CONTROL_PATH = 'vibeos.Test.Radios', '/vibeos/Test/Radios'
NM_ROOT = '/org/freedesktop/NetworkManager'
WIFI_DEV, WIRED_DEV = NM_ROOT + '/Devices/3', NM_ROOT + '/Devices/1'
AP = NM_ROOT + '/AccessPoint/9'
MODEM = '/org/freedesktop/ModemManager1/Modem/0'
SIM = '/org/freedesktop/ModemManager1/SIM/0'

# ---- the mock system services (--mock ADDRESS) ----

SERVICES = {
    'nm': ('org.freedesktop.NetworkManager', '/org/freedesktop'),
    'bluez': ('org.bluez', '/'),
    'mm': ('org.freedesktop.ModemManager1', '/org/freedesktop/ModemManager1'),
}

MANAGER_XML = '''<node><interface name="org.freedesktop.DBus.ObjectManager">
<method name="GetManagedObjects"><arg type="a{oa{sa{sv}}}" direction="out"/></method>
<signal name="InterfacesAdded"><arg type="o"/><arg type="a{sa{sv}}"/></signal>
<signal name="InterfacesRemoved"><arg type="o"/><arg type="as"/></signal>
</interface></node>'''

CONTROL_XML = '''<node><interface name="vibeos.Test.Radios">
<method name="Up"><arg type="s" direction="in"/></method>
<method name="Down"><arg type="s" direction="in"/></method>
<method name="Add"><arg type="s" direction="in"/><arg type="o" direction="in"/>
<arg type="a{sa{sv}}" direction="in"/></method>
<method name="Remove"><arg type="s" direction="in"/><arg type="o" direction="in"/></method>
<method name="Set"><arg type="s" direction="in"/><arg type="o" direction="in"/><arg type="s" direction="in"/>
<arg type="a{sv}" direction="in"/></method>
</interface></node>'''

# NetworkManager's Wi-Fi device answers RequestScan: each one "finds" a network, Found 1, Found 2, …
WIRELESS = 'org.freedesktop.NetworkManager.Device.Wireless'
WIRELESS_XML = '''<node><interface name="org.freedesktop.NetworkManager.Device.Wireless">
<method name="RequestScan"><arg type="a{sv}" direction="in"/></method>
</interface></node>'''


def props_of(variant):
    # an a{sv}, its values kept as they are (with their types)
    return {variant.get_child_value(i).get_child_value(0).get_string():
            variant.get_child_value(i).get_child_value(1).get_variant() for i in range(variant.n_children())}


def ifaces_of(variant):
    # an a{sa{sv}}
    return {variant.get_child_value(i).get_child_value(0).get_string():
            props_of(variant.get_child_value(i).get_child_value(1)) for i in range(variant.n_children())}


def mock(address):
    objects = {key: {} for key in SERVICES}   # path → interface → property → GLib.Variant
    up = {}                                   # the services running: key → their connection
    manager_info = Gio.DBusNodeInfo.new_for_xml(MANAGER_XML).interfaces[0]

    def managed(key):
        return GLib.Variant('(a{oa{sa{sv}}})', (objects[key],))

    def emit(key, path, iface, member, value):
        if key in up:
            up[key].emit_signal(None, path, iface, member, value)

    def start(key):
        name, root = SERVICES[key]
        c = Gio.DBusConnection.new_for_address_sync(
            address, Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT |
            Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION, None, None)
        c.register_object(root, manager_info,
                          lambda conn, sender, path, iface, method, params, inv:
                          inv.return_value(managed(key)), None, None)
        if key == 'nm':
            c.register_object(WIFI_DEV, Gio.DBusNodeInfo.new_for_xml(WIRELESS_XML).interfaces[0], scan, None, None)
        c.call_sync('org.freedesktop.DBus', '/org/freedesktop/DBus', 'org.freedesktop.DBus', 'RequestName',
                    GLib.Variant('(su)', (name, 4)), None, Gio.DBusCallFlags.NONE, 5000, None)
        up[key] = c

    scans = [0]

    def scan(conn, sender, path, iface, method, params, inv):
        scans[0] += 1
        ap = NM_ROOT + '/AccessPoint/%d' % (100 + scans[0])
        found = {'org.freedesktop.NetworkManager.AccessPoint': {
            'Ssid': GLib.Variant('ay', b'Found %d' % scans[0]), 'HwAddress': GLib.Variant('s', '0A:00:00:00:00:%02X' % scans[0]),
            'Frequency': GLib.Variant('u', 2412), 'Strength': GLib.Variant('y', 10), 'Flags': GLib.Variant('u', 0),
            'WpaFlags': GLib.Variant('u', 0), 'RsnFlags': GLib.Variant('u', 0)}}
        objects['nm'][ap] = found
        emit('nm', SERVICES['nm'][1], 'org.freedesktop.DBus.ObjectManager', 'InterfacesAdded',
             GLib.Variant('(oa{sa{sv}})', (ap, found)))
        wireless = objects['nm'][WIFI_DEV][WIRELESS]
        wireless['AccessPoints'] = GLib.Variant('ao', wireless['AccessPoints'].unpack() + [ap])
        emit('nm', WIFI_DEV, PROPS, 'PropertiesChanged',
             GLib.Variant('(sa{sv}as)', (WIRELESS, {'AccessPoints': wireless['AccessPoints']}, [])))
        inv.return_value(None)

    def call(conn, sender, path, iface, method, params, inv):
        key = params.get_child_value(0).get_string()
        if method == 'Up':
            start(key)
        elif method == 'Down':
            up.pop(key).close_sync(None)
        elif method == 'Add':
            target = params.get_child_value(1).get_string()
            ifaces = ifaces_of(params.get_child_value(2))
            objects[key].setdefault(target, {}).update(ifaces)
            emit(key, SERVICES[key][1], 'org.freedesktop.DBus.ObjectManager', 'InterfacesAdded',
                 GLib.Variant('(oa{sa{sv}})', (target, ifaces)))
        elif method == 'Remove':
            target = params.get_child_value(1).get_string()
            gone = objects[key].pop(target)
            emit(key, SERVICES[key][1], 'org.freedesktop.DBus.ObjectManager', 'InterfacesRemoved',
                 GLib.Variant('(oas)', (target, list(gone))))
        elif method == 'Set':
            target = params.get_child_value(1).get_string()
            i = params.get_child_value(2).get_string()
            props = props_of(params.get_child_value(3))
            objects[key][target][i].update(props)
            emit(key, target, PROPS, 'PropertiesChanged', GLib.Variant('(sa{sv}as)', (i, props, [])))
        inv.return_value(None)

    control = Gio.DBusConnection.new_for_address_sync(
        address, Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION,
        None, None)
    control.register_object(CONTROL_PATH, Gio.DBusNodeInfo.new_for_xml(CONTROL_XML).interfaces[0], call, None, None)
    control.call_sync('org.freedesktop.DBus', '/org/freedesktop/DBus', 'org.freedesktop.DBus', 'RequestName',
                      GLib.Variant('(su)', (CONTROL, 4)), None, Gio.DBusCallFlags.NONE, 5000, None)
    GLib.MainLoop().run()


# ---- the test ----

failures = []


def check(what, ok, detail=''):
    print('%s %s%s' % ('ok  ' if ok else 'FAIL', what, (': %r' % (detail,)) if not ok and detail != '' else ''),
          flush=True)
    if not ok:
        failures.append(what)


def connect(address):
    return Gio.DBusConnection.new_for_address_sync(
        address, Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION,
        None, None)


def v(sig, value):
    return GLib.Variant(sig, value)


class Test:
    def __init__(self, session, system):
        self.session, self.system = connect(session), connect(system)
        self.signals = []
        self.session.signal_subscribe(None, PROPS, 'PropertiesChanged', None, None, Gio.DBusSignalFlags.NONE,
                                      lambda c, sender, path, i, m, params: self.signals.append(
                                          (path, params.unpack()[1])))

    def settle(self, seconds=0.3):
        ctx = GLib.MainContext.default()
        end = time.time() + seconds
        while time.time() < end:
            while ctx.pending():
                ctx.iteration(False)
            time.sleep(0.01)

    def wait(self, what, predicate, timeout=5.0):
        end = time.time() + timeout
        last = None
        while time.time() < end:
            self.settle(0.02)
            try:
                last = predicate()
                if last is True:
                    check(what, True)
                    return
            except GLib.Error as e:
                last = e
        check(what, False, last)

    def radio(self, name, path=None, prop=None):
        # what the app gets: one property, or all of them
        path = path or '/vibeos/Device/' + name
        iface = 'vibeos.Device.' + name
        if prop:
            return self.session.call_sync('vibeos.Device.' + name, path, PROPS, 'Get', v('(ss)', (iface, prop)),
                                          None, Gio.DBusCallFlags.NONE, 10000, None).unpack()[0]
        return self.session.call_sync('vibeos.Device.' + name, path, PROPS, 'GetAll', v('(s)', (iface,)),
                                      None, Gio.DBusCallFlags.NONE, 10000, None).unpack()[0]

    def control(self, method, *args):
        sig = {'Up': '(s)', 'Down': '(s)', 'Add': '(soa{sa{sv}})', 'Remove': '(so)', 'Set': '(sosa{sv})'}[method]
        self.system.call_sync(CONTROL, CONTROL_PATH, CONTROL, method, v(sig, args), None, Gio.DBusCallFlags.NONE,
                              5000, None)

    def is_(self, name, expected):
        return lambda: self.radio(name) == expected or self.radio(name)

    def owner(self, name, bus=None):
        return (bus or self.session).call_sync('org.freedesktop.DBus', '/org/freedesktop/DBus', 'org.freedesktop.DBus',
                                      'GetNameOwner', v('(s)', (name,)), None, Gio.DBusCallFlags.NONE, 5000,
                                      None).unpack()[0]

    def refused(self, call):
        try:
            call()
        except GLib.Error:
            return True
        return False


def wifi(t):
    off = {'Enabled': False, 'Connected': False, 'Strength': 0}
    # NetworkManager not running: the bus starts the service, which says so and does not wait for it
    start = time.time()
    t.wait('Wi-Fi without NetworkManager: off', t.is_('Wifi', off), timeout=30)
    check('and the first answer came at once (no NetworkManager to wait for)', time.time() - start < 10,
          time.time() - start)
    t.control('Add', 'nm', NM_ROOT, {'org.freedesktop.NetworkManager': {
        'WirelessEnabled': v('b', True), 'WirelessHardwareEnabled': v('b', True), 'Version': v('s', '1.52')}})
    t.control('Add', 'nm', WIRED_DEV, {'org.freedesktop.NetworkManager.Device': {
        'DeviceType': v('u', 1), 'State': v('u', 100), 'HwAddress': v('s', '02:5E:10:E0:08:01')}})
    t.control('Up', 'nm')
    t.wait('NetworkManager comes: Wi-Fi on, not connected (a wired device is not Wi-Fi)',
           t.is_('Wifi', {'Enabled': True, 'Connected': False, 'Strength': 0}))
    t.control('Add', 'nm', AP, {'org.freedesktop.NetworkManager.AccessPoint': {
        'Strength': v('y', 70), 'Ssid': v('ay', b'HomeNet'), 'HwAddress': v('s', 'AA:BB:CC:DD:EE:01')}})
    t.control('Add', 'nm', WIFI_DEV, {
        'org.freedesktop.NetworkManager.Device': {'DeviceType': v('u', 2), 'State': v('u', 30),
                                                  'HwAddress': v('s', '64:03:7F:E2:DA:E0')},
        'org.freedesktop.NetworkManager.Device.Wireless': {'ActiveAccessPoint': v('o', '/'),
                                                           'AccessPoints': v('ao', [AP])}})
    t.settle()
    check('a Wi-Fi device that is not activated: not connected', t.radio('Wifi')['Connected'] is False)
    t.control('Set', 'nm', WIFI_DEV, 'org.freedesktop.NetworkManager.Device.Wireless',
              {'ActiveAccessPoint': v('o', AP)})
    t.control('Set', 'nm', WIFI_DEV, 'org.freedesktop.NetworkManager.Device', {'State': v('u', 100)})
    t.wait('activated: connected, at its access point\'s strength',
           t.is_('Wifi', {'Enabled': True, 'Connected': True, 'Strength': 70}))
    t.signals.clear()
    t.control('Set', 'nm', AP, 'org.freedesktop.NetworkManager.AccessPoint', {'Strength': v('y', 55)})
    t.wait('the strength follows', lambda: t.radio('Wifi', prop='Strength') == 55)
    t.wait('with PropertiesChanged, the strength alone',
           lambda: ('/vibeos/Device/Wifi', {'Strength': 55}) in t.signals or t.signals)
    t.signals.clear()
    t.control('Set', 'nm', AP, 'org.freedesktop.NetworkManager.AccessPoint', {'Strength': v('y', 55)})
    t.control('Set', 'nm', WIFI_DEV, 'org.freedesktop.NetworkManager.Device', {'HwAddress': v('s', 'x')})
    t.settle(0.6)
    check('nothing the app sees changed: no PropertiesChanged',
          not [s for s in t.signals if s[0] == '/vibeos/Device/Wifi'], t.signals)
    t.control('Set', 'nm', AP, 'org.freedesktop.NetworkManager.AccessPoint', {'Strength': v('y', 140)})
    t.wait('a strength past 100 is 100', lambda: t.radio('Wifi', prop='Strength') == 100)
    shown = repr(t.radio('Wifi'))
    check('no network name, no hardware address',
          not any(x in shown for x in ('HomeNet', 'AA:BB', '64:03', '02:5E')), shown)
    check('only its three properties', sorted(t.radio('Wifi')) == ['Connected', 'Enabled', 'Strength'])
    t.control('Set', 'nm', NM_ROOT, 'org.freedesktop.NetworkManager', {'WirelessHardwareEnabled': v('b', False)})
    t.wait('the radio switched off in hardware: not enabled', lambda: t.radio('Wifi', prop='Enabled') is False)
    t.control('Set', 'nm', NM_ROOT, 'org.freedesktop.NetworkManager', {'WirelessHardwareEnabled': v('b', True)})
    t.wait('and on again', lambda: t.radio('Wifi', prop='Enabled') is True)
    t.control('Down', 'nm')
    t.wait('NetworkManager gone: off', t.is_('Wifi', off))
    t.control('Up', 'nm')
    t.wait('NetworkManager back (restarted): as it says again',
           t.is_('Wifi', {'Enabled': True, 'Connected': True, 'Strength': 100}))
    check('read-only: Set is refused', t.refused(lambda: t.session.call_sync(
        'vibeos.Device.Wifi', '/vibeos/Device/Wifi', PROPS, 'Set',
        v('(ssv)', ('vibeos.Device.Wifi', 'Enabled', v('b', False))), None, Gio.DBusCallFlags.NONE, 5000, None)))
    check('no methods', t.refused(lambda: t.session.call_sync(
        'vibeos.Device.Wifi', '/vibeos/Device/Wifi', 'vibeos.Device.Wifi', 'Scan', None, None,
        Gio.DBusCallFlags.NONE, 5000, None)))


def wifi_scan(t):
    # NetworkManager as wifi() left it: the Wi-Fi device connected to HomeNet
    ap = 'org.freedesktop.NetworkManager.AccessPoint'
    t.control('Set', 'nm', AP, ap, {'Frequency': v('u', 2437), 'Flags': v('u', 1), 'WpaFlags': v('u', 0),
                                    'RsnFlags': v('u', 0x188)})
    others = {
        NM_ROOT + '/AccessPoint/10': {'Ssid': v('ay', b'Cafe \xff'), 'HwAddress': v('s', '11:22:33:44:55:66'),
                                      'Frequency': v('u', 5180), 'Strength': v('y', 40), 'Flags': v('u', 0),
                                      'WpaFlags': v('u', 0), 'RsnFlags': v('u', 0)},
        NM_ROOT + '/AccessPoint/11': {'Ssid': v('ay', b''), 'HwAddress': v('s', '22:33:44:55:66:77'),
                                      'Frequency': v('u', 5955), 'Strength': v('y', 40), 'Flags': v('u', 1),
                                      'WpaFlags': v('u', 0), 'RsnFlags': v('u', 0x400)},
        NM_ROOT + '/AccessPoint/12': {'Ssid': v('ay', b'OldNet'), 'HwAddress': v('s', '33:44:55:66:77:88'),
                                      'Frequency': v('u', 2484), 'Strength': v('y', 20), 'Flags': v('u', 1),
                                      'WpaFlags': v('u', 0), 'RsnFlags': v('u', 0)},
        NM_ROOT + '/AccessPoint/13': {'Ssid': v('ay', b'Office'), 'HwAddress': v('s', '44:55:66:77:88:99'),
                                      'Frequency': v('u', 5500), 'Strength': v('y', 15), 'Flags': v('u', 1),
                                      'WpaFlags': v('u', 0x204), 'RsnFlags': v('u', 0x208)},
    }
    for path, props in others.items():
        t.control('Add', 'nm', path, {ap: props})
    t.control('Set', 'nm', WIFI_DEV, WIRELESS, {'AccessPoints': v('ao', [AP] + list(others))})
    expected = [('HomeNet', 'AA:BB:CC:DD:EE:01', 2437, 6, 100, 'WPA2', True),
                ('', '22:33:44:55:66:77', 5955, 1, 40, 'WPA3', False),
                ('Cafe \ufffd', '11:22:33:44:55:66', 5180, 36, 40, '', False),
                ('OldNet', '33:44:55:66:77:88', 2484, 14, 20, 'WEP', False),
                ('Office', '44:55:66:77:88:99', 5500, 100, 15, 'WPA1 WPA2 802.1X', False)]
    t.wait('the networks around, the strongest first: name (a hidden one\'s empty, one not UTF-8 made so), access '
           'point, frequency, channel, strength, security, the connected one',
           lambda: t.radio('WifiScan', prop='Networks') == expected or t.radio('WifiScan', prop='Networks'))
    check('only its one property', sorted(t.radio('WifiScan')) == ['Networks'])
    t.signals.clear()
    t.control('Set', 'nm', NM_ROOT + '/AccessPoint/13', ap, {'Strength': v('y', 95)})
    t.wait('a network\'s strength follows, and the order with it',
           lambda: [n[0] for n in t.radio('WifiScan', prop='Networks')][:2] == ['HomeNet', 'Office'])
    t.wait('with PropertiesChanged', lambda: any(s[0] == '/vibeos/Device/WifiScan' for s in t.signals) or t.signals)
    names = lambda: [n[0] for n in t.radio('WifiScan', prop='Networks')]
    scan = lambda: t.session.call_sync('vibeos.Device.WifiScan', '/vibeos/Device/WifiScan', 'vibeos.Device.WifiScan',
                                       'Scan', None, None, Gio.DBusCallFlags.NONE, 5000, None)
    scan()
    t.wait('Scan(): NetworkManager asked to look again, and what it finds comes in', lambda: 'Found 1' in names()
           or names())
    scan()
    t.settle(1.0)
    check('asked again at once: NetworkManager is not (no more than every 10 s)', 'Found 2' not in names(), names())
    check('read-only: Set is refused', t.refused(lambda: t.session.call_sync(
        'vibeos.Device.WifiScan', '/vibeos/Device/WifiScan', PROPS, 'Set',
        v('(ssv)', ('vibeos.Device.WifiScan', 'Networks', v('a(ssuuusb)', []))), None, Gio.DBusCallFlags.NONE, 5000,
        None)))
    check('no method but Scan', t.refused(lambda: t.session.call_sync(
        'vibeos.Device.WifiScan', '/vibeos/Device/WifiScan', 'vibeos.Device.WifiScan', 'Connect', v('(s)', ('x',)),
        None, Gio.DBusCallFlags.NONE, 5000, None)))
    shown = repr(t.radio('Wifi'))
    check('the Wi-Fi status still has no network names', 'HomeNet' not in shown and 'Office' not in shown, shown)


def bluetooth(t):
    t.wait('Bluetooth without BlueZ: off, nothing paired', t.is_('Bluetooth', {'Powered': False, 'Devices': []}),
           timeout=30)
    t.control('Add', 'bluez', '/org/bluez/hci0', {'org.bluez.Adapter1': {
        'Powered': v('b', False), 'Address': v('s', 'C0:FF:EE:00:00:01')}})
    t.control('Up', 'bluez')
    t.settle()
    check('BlueZ comes, its adapter off: not powered', t.radio('Bluetooth', prop='Powered') is False)
    t.control('Set', 'bluez', '/org/bluez/hci0', 'org.bluez.Adapter1', {'Powered': v('b', True)})
    t.wait('the adapter on: powered', lambda: t.radio('Bluetooth', prop='Powered') is True)
    dev = '/org/bluez/hci0/dev_'
    t.control('Add', 'bluez', dev + '11_22_33_44_55_66', {'org.bluez.Device1': {
        'Paired': v('b', True), 'Connected': v('b', True), 'Alias': v('s', 'Zed Buds'), 'Name': v('s', 'Zed Buds'),
        'Address': v('s', '11:22:33:44:55:66')}})
    t.control('Add', 'bluez', dev + '22_33_44_55_66_77', {'org.bluez.Device1': {
        'Paired': v('b', True), 'Connected': v('b', False), 'Alias': v('s', 'Alpha Watch'),
        'Address': v('s', '22:33:44:55:66:77')}})
    t.control('Add', 'bluez', dev + '33_44_55_66_77_88', {'org.bluez.Device1': {
        'Paired': v('b', False), 'Connected': v('b', False), 'Alias': v('s', 'Neighbour TV'),
        'Address': v('s', '33:44:55:66:77:88')}})
    t.control('Add', 'bluez', dev + '77_88_99_AA_BB_CC', {'org.bluez.Device1': {
        'Paired': v('b', True), 'Connected': v('b', False), 'Alias': v('s', '77-88-99-AA-BB-CC'),
        'Address': v('s', '77:88:99:AA:BB:CC')}})
    t.wait('the paired devices, by name: one with no name has none (not its address); not the unpaired one',
           lambda: t.radio('Bluetooth', prop='Devices') == [('', False), ('Alpha Watch', False), ('Zed Buds', True)]
           or t.radio('Bluetooth', prop='Devices'))
    shown = repr(t.radio('Bluetooth'))
    check('no addresses', not any(a in shown for a in ('11:22', '77-88', '77:88', 'C0:FF')), shown)
    t.control('Set', 'bluez', dev + '22_33_44_55_66_77', 'org.bluez.Device1', {'Connected': v('b', True)})
    t.wait('one connects', lambda: ('Alpha Watch', True) in t.radio('Bluetooth', prop='Devices'))
    t.control('Remove', 'bluez', dev + '11_22_33_44_55_66')
    t.wait('one removed goes', lambda: [n for n, c in t.radio('Bluetooth', prop='Devices')] == ['', 'Alpha Watch'])
    t.control('Down', 'bluez')
    t.wait('BlueZ gone: off, nothing', t.is_('Bluetooth', {'Powered': False, 'Devices': []}))


def modem(t):
    none = {'Present': False, 'SimState': '', 'Registration': '', 'Operator': '', 'Technology': '',
            'SignalQuality': 0}
    t.control('Up', 'mm')
    t.wait('ModemManager with no modem: none', t.is_('Modem', none), timeout=30)
    t.control('Add', 'mm', SIM, {'org.freedesktop.ModemManager1.Sim': {
        'Imsi': v('s', '262019876543210'), 'SimIdentifier': v('s', '8949020000000000001')}})
    t.control('Add', 'mm', MODEM, {
        'org.freedesktop.ModemManager1.Modem': {
            'State': v('i', 11), 'StateFailedReason': v('u', 0), 'UnlockRequired': v('u', 1), 'Sim': v('o', SIM),
            'AccessTechnologies': v('u', 1 << 14), 'SignalQuality': v('(ub)', (64, True)),
            'EquipmentIdentifier': v('s', '356789012345678'), 'OwnNumbers': v('as', ['+491701234567'])},
        'org.freedesktop.ModemManager1.Modem.Modem3gpp': {
            'RegistrationState': v('u', 1), 'OperatorName': v('s', 'LYCAMOBILE'), 'Imei': v('s', '356789012345678')}})
    t.wait('a registered modem', t.is_('Modem', {
        'Present': True, 'SimState': 'ready', 'Registration': 'home', 'Operator': 'LYCAMOBILE', 'Technology': '4g',
        'SignalQuality': 64}))
    shown = repr(t.radio('Modem'))
    check('no IMEI, IMSI, SIM number or phone number',
          not any(x in shown for x in ('35678901', '2620198', '894902', '+49170')), shown)
    m, gpp = 'org.freedesktop.ModemManager1.Modem', 'org.freedesktop.ModemManager1.Modem.Modem3gpp'
    for bits, tech in (((1 << 5) | (1 << 9), '3g'), (1 << 4, '2g'), ((1 << 15) | (1 << 14), '5g'), (1 << 11, '3g'),
                       (1 << 10, '2g'), (1, ''), (0, '')):
        t.control('Set', 'mm', MODEM, m, {'AccessTechnologies': v('u', bits)})
        t.wait('access technologies 0x%x: "%s"' % (bits, tech), lambda: t.radio('Modem', prop='Technology') == tech)
    for state, reg in ((5, 'roaming'), (2, 'searching'), (3, 'denied'), (0, 'idle'), (8, 'unknown'), (6, 'home'),
                       (10, 'roaming')):
        t.control('Set', 'mm', MODEM, gpp, {'RegistrationState': v('u', state)})
        t.wait('registration %d: "%s"' % (state, reg), lambda: t.radio('Modem', prop='Registration') == reg)
    t.control('Set', 'mm', MODEM, m, {'State': v('i', 2), 'UnlockRequired': v('u', 2)})
    t.wait('a SIM that wants its PIN: locked', lambda: t.radio('Modem', prop='SimState') == 'locked')
    t.control('Set', 'mm', MODEM, m, {'State': v('i', 3), 'UnlockRequired': v('u', 4)})
    t.wait('or its PUK: locked', lambda: t.radio('Modem', prop='SimState') == 'locked')
    t.control('Set', 'mm', MODEM, m, {'State': v('i', 8), 'UnlockRequired': v('u', 3)})
    t.wait('only the PIN2 asked for: ready', lambda: t.radio('Modem', prop='SimState') == 'ready')
    t.control('Set', 'mm', MODEM, m, {'State': v('i', -1), 'StateFailedReason': v('u', 2)})
    t.wait('failed, no SIM: missing', lambda: t.radio('Modem', prop='SimState') == 'missing')
    t.control('Set', 'mm', MODEM, m, {'State': v('i', 8), 'StateFailedReason': v('u', 0), 'Sim': v('o', '/')})
    t.wait('no SIM object: missing', lambda: t.radio('Modem', prop='SimState') == 'missing')
    t.control('Set', 'mm', MODEM, m, {'SignalQuality': v('(ub)', (250, False))})
    t.wait('a signal past 100 is 100', lambda: t.radio('Modem', prop='SignalQuality') == 100)
    t.control('Remove', 'mm', MODEM)
    t.wait('the modem gone: none', t.is_('Modem', none))


def apart(t):
    owners = {n: t.owner('vibeos.Device.' + n) for n in ('Wifi', 'WifiScan', 'Bluetooth', 'Modem')}
    check('four processes, a name each', len(set(owners.values())) == 4, owners)
    check('the Wi-Fi status one has no networks', t.refused(lambda: t.session.call_sync(
        owners['Wifi'], '/vibeos/Device/WifiScan', PROPS, 'GetAll', v('(s)', ('vibeos.Device.WifiScan',)), None,
        Gio.DBusCallFlags.NONE, 5000, None)))
    check('the Wi-Fi one has no modem object', t.refused(lambda: t.session.call_sync(
        owners['Wifi'], '/vibeos/Device/Modem', PROPS, 'GetAll', v('(s)', ('vibeos.Device.Modem',)), None,
        Gio.DBusCallFlags.NONE, 5000, None)))
    check('nor the modem one Bluetooth\'s interface', t.refused(lambda: t.session.call_sync(
        owners['Modem'], '/vibeos/Device/Modem', PROPS, 'GetAll', v('(s)', ('vibeos.Device.Bluetooth',)), None,
        Gio.DBusCallFlags.NONE, 5000, None)))


def service_files(build_dir):
    for name, mode in (('Wifi', 'wifi'), ('WifiScan', 'wifi-scan'), ('Bluetooth', 'bluetooth'), ('Modem', 'modem')):
        k = GLib.KeyFile()
        k.load_from_file(os.path.join(build_dir, 'vibeos.Device.%s.service' % name), GLib.KeyFileFlags.NONE)
        exec_line = k.get_string('D-BUS Service', 'Exec')
        check('vibeos.Device.%s.service starts it as "%s"' % (name, mode),
              k.get_string('D-BUS Service', 'Name') == 'vibeos.Device.' + name
              and exec_line.endswith('/vibeos-sandbox-status ' + mode) and exec_line.startswith('/'), exec_line)


def main():
    if sys.argv[1] == '--mock':
        mock(sys.argv[2])
        return
    status, build_dir = os.path.abspath(sys.argv[1]), sys.argv[2]
    tmp = tempfile.mkdtemp(prefix='vs-status-')
    procs = []
    try:
        services = os.path.join(tmp, 'services')
        os.mkdir(services)
        for name, mode in (('Wifi', 'wifi'), ('WifiScan', 'wifi-scan'), ('Bluetooth', 'bluetooth'), ('Modem', 'modem')):
            with open(os.path.join(services, 'vibeos.Device.%s.service' % name), 'w') as f:
                f.write('[D-BUS Service]\nName=vibeos.Device.%s\nExec=%s %s\n' % (name, status, mode))
        system = 'unix:path=' + os.path.join(tmp, 'system')
        session = 'unix:path=' + os.path.join(tmp, 'session')
        env = dict(os.environ, DBUS_SYSTEM_BUS_ADDRESS=system, DBUS_SESSION_BUS_ADDRESS=session)
        for kind, extra in (('system', ''), ('session', '<servicedir>%s</servicedir>' % services)):
            config = os.path.join(tmp, kind + '.conf')
            with open(config, 'w') as f:
                f.write(BUS_CONFIG % (kind, os.path.join(tmp, kind), extra))
            p = subprocess.Popen(['dbus-daemon', '--config-file=' + config, '--print-address', '--nofork'],
                                 stdout=subprocess.PIPE, text=True, env=env)
            procs.append(p)
            p.stdout.readline()
        procs.append(subprocess.Popen([sys.executable, os.path.abspath(__file__), '--mock', system], env=env))
        t = Test(session, system)
        t.wait('the mock services are there', lambda: bool(t.owner(CONTROL, t.system)))
        service_files(build_dir)
        wifi(t)
        wifi_scan(t)
        bluetooth(t)
        modem(t)
        apart(t)
    finally:
        for p in reversed(procs):
            p.terminate()
            try:
                p.wait(5)
            except subprocess.TimeoutExpired:
                p.kill()
        shutil.rmtree(tmp, ignore_errors=True)
    if failures:
        print('%d failed: %s' % (len(failures), ', '.join(failures)))
        sys.exit(1)


main()
