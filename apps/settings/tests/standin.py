#!/usr/bin/python3 -I
# standin.py ADDRESS SERVICE...: stand-ins for the system services Settings' tests talk to, on the D-Bus at
# ADDRESS (a test's own bus, never the system's): SERVICE is
#   nm                 NetworkManager (org.freedesktop.NetworkManager): the object manager libnm reads, the settings
#                      and their connections (GetSettings, Update2, AddConnection*, Delete), their secrets kept apart
#                      as NetworkManager keeps them (GetSecrets, ClearSecrets), devices with their IPv4 and IPv6
#                      settings, and activation (ActivateConnection, AddAndActivateConnection*,
#                      DeactivateConnection), each with the signals NetworkManager sends
#   systemd[:OPTION]   systemd's manager (org.freedesktop.systemd1): LoadUnit, StartUnit and StopUnit with their jobs
#                      (JobNew, JobRemoved after the answer), Enable/DisableUnitFiles, Reload, Subscribe, and the units'
#                      LoadState and ActiveState. OPTION: on (SSH running and enabled), no-ssh (no OpenSSH server),
#                      fail (ssh.service fails to start), no-keygen (no vibeos-ssh-keygen.service)
#   accounts:OPTIONS   AccountsService (org.freedesktop.Accounts): the user whose uid the caller gives (FindUserById,
#                      ListCachedUsers) with its properties, SetRealName, and SetIconFile as AccountsService 23 to 26
#                      does it: a picture over 1 MiB refused, a copy of it kept as ICONS/USER and given as IconFile, ""
#                      taking the copy away (IconFile "" then); a user who never chose one has ~/.face (HOME/.face).
#                      OPTIONS, comma-separated: icons=DIR (required), home=DIR (else $HOME), user=NAME ("user"),
#                      name=REAL ("Alex Doe"), chosen=FILE (a picture chosen already: IconFile FILE)
# The test reads what was asked of them at /org/vibeos/Test (org.vibeos.Test: Calls, ClearCalls, Units, SetDevice).
#
# The network: documentation addresses (RFC 5737, RFC 3849) and made-up MAC addresses (02:00:00:..., locally
# administered) only, as every test of this repository uses:
#   wlan0            Wi-Fi, connected ("Home", 198.51.100.20/24, 2001:db8:1::20/64)
#   enx020000000001  an Ethernet adapter (r8152, 1000 Mbps), connected with "Wired connection 1" (DHCP: 192.0.2.10/24,
#                    router 192.0.2.1, DNS 192.0.2.53; IPv6 automatic: 2001:db8::10/64, its profile's own DNS
#                    2001:db8::53), bound to it by its name, as NetworkManager makes them
#   enx020000000002  a second adapter, a cable in but disconnected; "Office" (static, bound to nothing, used before)
#                    fits it
#   enx020000000003  a third adapter without a cable
#   usb0             the USB port to a computer (g_ether), "USB" (shared, 203.0.113.1/24, IPv6 link-local only)
#   cdc-wdm0         a modem (GSM/UMTS and LTE), connected with "Carrier" (APN internet.example, a username, a
#                    password and a SIM PIN stored as secrets, pinned to a SIM of the test network 001 01, at home
#                    only, PAP, IPv4 only: 203.0.113.70/32)
# The secrets: GetSettings leaves them out and GetSecrets gives them; an update without any keeps the stored ones,
# one with some replaces them all; a secret that is agent-owned or not saved (its flags) is not stored. Test secrets
# only, and nothing of them is ever printed or put in the calls the test reads.
import os
import shutil
import socket
import struct
import sys

from gi.repository import Gio, GLib

V = GLib.Variant
NM = 'org.freedesktop.NetworkManager'
NMP = '/org/freedesktop/NetworkManager'
SD = 'org.freedesktop.systemd1'
AC = 'org.freedesktop.Accounts'
ACP = '/org/freedesktop/Accounts'
ACU = AC + '.User'
SDP = '/org/freedesktop/systemd1'
PROPS = 'org.freedesktop.DBus.Properties'
OM = 'org.freedesktop.DBus.ObjectManager'
TEST = 'org.vibeos.Test'

# interface: (properties {name: type}, methods {name: ([in types], [out types])}, signals {name: [types]})
IFACES = {
    OM: ({}, {'GetManagedObjects': ([], ['a{oa{sa{sv}}}'])},
         {'InterfacesAdded': ['o', 'a{sa{sv}}'], 'InterfacesRemoved': ['o', 'as']}),
    NM: ({'Devices': 'ao', 'AllDevices': 'ao', 'Checkpoints': 'ao', 'NetworkingEnabled': 'b', 'WirelessEnabled': 'b',
          'WirelessHardwareEnabled': 'b', 'WwanEnabled': 'b', 'WwanHardwareEnabled': 'b', 'ActiveConnections': 'ao',
          'PrimaryConnection': 'o', 'PrimaryConnectionType': 's', 'Metered': 'u', 'ActivatingConnection': 'o',
          'Startup': 'b', 'Version': 's', 'Capabilities': 'au', 'State': 'u', 'Connectivity': 'u',
          'ConnectivityCheckAvailable': 'b', 'ConnectivityCheckEnabled': 'b', 'ConnectivityCheckUri': 's',
          'GlobalDnsConfiguration': 'a{sv}', 'RadioFlags': 'u'},
         {'ActivateConnection': (['o', 'o', 'o'], ['o']),
          'AddAndActivateConnection': (['a{sa{sv}}', 'o', 'o'], ['o', 'o']),
          'AddAndActivateConnection2': (['a{sa{sv}}', 'o', 'o', 'a{sv}'], ['o', 'o', 'a{sv}']),
          'DeactivateConnection': (['o'], []), 'GetPermissions': ([], ['a{ss}']), 'GetDevices': ([], ['ao']),
          'GetAllDevices': ([], ['ao']), 'state': ([], ['u'])},
         {'StateChanged': ['u'], 'DeviceAdded': ['o'], 'DeviceRemoved': ['o'], 'CheckPermissions': []}),
    NM + '.Settings': ({'Connections': 'ao', 'Hostname': 's', 'CanModify': 'b'},
                       {'ListConnections': ([], ['ao']), 'AddConnection': (['a{sa{sv}}'], ['o']),
                        'AddConnectionUnsaved': (['a{sa{sv}}'], ['o']),
                        'AddConnection2': (['a{sa{sv}}', 'u', 'a{sv}'], ['o', 'a{sv}']),
                        'GetConnectionByUuid': (['s'], ['o'])},
                       {'NewConnection': ['o'], 'ConnectionRemoved': ['o']}),
    NM + '.Settings.Connection': ({'Unsaved': 'b', 'Flags': 'u', 'Filename': 's'},
                                  {'GetSettings': ([], ['a{sa{sv}}']), 'Update': (['a{sa{sv}}'], []),
                                   'UpdateUnsaved': (['a{sa{sv}}'], []),
                                   'Update2': (['a{sa{sv}}', 'u', 'a{sv}'], ['a{sv}']), 'Delete': ([], []),
                                   'GetSecrets': (['s'], ['a{sa{sv}}']), 'ClearSecrets': ([], []),
                                   'Save': ([], [])},
                                  {'Updated': [], 'Removed': []}),
    NM + '.Device': ({'Udi': 's', 'Path': 's', 'Interface': 's', 'IpInterface': 's', 'Driver': 's',
                      'DriverVersion': 's', 'FirmwareVersion': 's', 'Capabilities': 'u', 'State': 'u',
                      'StateReason': '(uu)', 'ActiveConnection': 'o', 'Ip4Config': 'o', 'Dhcp4Config': 'o',
                      'Ip6Config': 'o', 'Dhcp6Config': 'o', 'Managed': 'b', 'Autoconnect': 'b',
                      'FirmwareMissing': 'b', 'NmPluginMissing': 'b', 'DeviceType': 'u', 'AvailableConnections': 'ao',
                      'PhysicalPortId': 's', 'Mtu': 'u', 'Metered': 'u', 'Real': 'b', 'Ip4Connectivity': 'u',
                      'Ip6Connectivity': 'u', 'InterfaceFlags': 'u', 'HwAddress': 's', 'Ports': 'ao'},
                     {'Disconnect': ([], [])}, {'StateChanged': ['u', 'u', 'u']}),
    NM + '.Device.Wired': ({'HwAddress': 's', 'PermHwAddress': 's', 'Speed': 'u', 'S390Subchannels': 'as',
                            'Carrier': 'b'}, {}, {}),
    NM + '.Device.Modem': ({'ModemCapabilities': 'u', 'CurrentCapabilities': 'u', 'DeviceId': 's',
                            'OperatorCode': 's', 'Apn': 's'}, {}, {}),
    NM + '.Device.Wireless': ({'HwAddress': 's', 'PermHwAddress': 's', 'Mode': 'u', 'Bitrate': 'u',
                               'AccessPoints': 'ao', 'ActiveAccessPoint': 'o', 'WirelessCapabilities': 'u',
                               'LastScan': 'x'}, {'GetAccessPoints': ([], ['ao']), 'GetAllAccessPoints': ([], ['ao']),
                                                  'RequestScan': (['a{sv}'], [])}, {}),
    NM + '.IP4Config': ({'Addresses': 'aau', 'AddressData': 'aa{sv}', 'Gateway': 's', 'Routes': 'aau',
                         'RouteData': 'aa{sv}', 'NameserverData': 'aa{sv}', 'Nameservers': 'au', 'Domains': 'as',
                         'Searches': 'as', 'DnsOptions': 'as', 'DnsPriority': 'i', 'WinsServerData': 'as',
                         'WinsServers': 'au'}, {}, {}),
    NM + '.IP6Config': ({'Addresses': 'a(ayuay)', 'AddressData': 'aa{sv}', 'Gateway': 's', 'Routes': 'a(ayuayu)',
                         'RouteData': 'aa{sv}', 'Nameservers': 'aay', 'Domains': 'as', 'Searches': 'as',
                         'DnsOptions': 'as', 'DnsPriority': 'i'}, {}, {}),
    NM + '.Connection.Active': ({'Connection': 'o', 'SpecificObject': 'o', 'Id': 's', 'Uuid': 's', 'Type': 's',
                                 'Devices': 'ao', 'State': 'u', 'StateFlags': 'u', 'Default': 'b', 'Ip4Config': 'o',
                                 'Dhcp4Config': 'o', 'Default6': 'b', 'Ip6Config': 'o', 'Dhcp6Config': 'o',
                                 'Vpn': 'b', 'Controller': 'o', 'Master': 'o'}, {}, {'StateChanged': ['u', 'u']}),
    SD + '.Manager': ({'Version': 's'},
                      {'LoadUnit': (['s'], ['o']), 'GetUnit': (['s'], ['o']), 'StartUnit': (['s', 's'], ['o']),
                       'StopUnit': (['s', 's'], ['o']), 'EnableUnitFiles': (['as', 'b', 'b'], ['b', 'a(sss)']),
                       'DisableUnitFiles': (['as', 'b'], ['a(sss)']), 'Reload': ([], []), 'Subscribe': ([], []),
                       'Unsubscribe': ([], [])},
                      {'JobNew': ['u', 'o', 's'], 'JobRemoved': ['u', 'o', 's', 's'], 'UnitFilesChanged': []}),
    SD + '.Unit': ({'Id': 's', 'LoadState': 's', 'ActiveState': 's', 'SubState': 's', 'UnitFileState': 's'}, {}, {}),
    AC: ({'DaemonVersion': 's', 'HasNoUsers': 'b', 'HasMultipleUsers': 'b'},
         {'FindUserById': (['x'], ['o']), 'FindUserByName': (['s'], ['o']), 'ListCachedUsers': ([], ['ao'])},
         {'UserAdded': ['o'], 'UserDeleted': ['o']}),
    ACU: ({'Uid': 't', 'UserName': 's', 'RealName': 's', 'AccountType': 'i', 'HomeDirectory': 's', 'IconFile': 's',
           'Language': 's', 'Locked': 'b'},
          {'SetIconFile': (['s'], []), 'SetRealName': (['s'], [])}, {'Changed': []}),
    TEST: ({}, {'Calls': ([], ['as']), 'ClearCalls': ([], []), 'Units': ([], ['a{s(ss)}']),
                'SetDevice': (['s', 'u', 'b'], [])}, {}),
}


def xml():
    out = ['<node>']
    for name, (props, methods, signals) in IFACES.items():
        out.append(f'<interface name="{name}">')
        for m, (ins, outs) in methods.items():
            out.append(f'<method name="{m}">' + ''.join(f'<arg type="{t}" direction="in"/>' for t in ins) +
                       ''.join(f'<arg type="{t}" direction="out"/>' for t in outs) + '</method>')
        for p, t in props.items():
            out.append(f'<property name="{p}" type="{t}" access="read"/>')
        for s, ts in signals.items():
            out.append(f'<signal name="{s}">' + ''.join(f'<arg type="{t}"/>' for t in ts) + '</signal>')
        out.append('</interface>')
    out.append('</node>')
    return Gio.DBusNodeInfo.new_for_xml(''.join(out))


NODE = xml()
bus = None
objects = {}     # path -> {interface: {property: Variant}}
regs = {}        # path -> [registration ids]
calls = []       # what the test reads back: "Method argument..."
counter = {}


def new_path(kind):
    counter[kind] = counter.get(kind, 0) + 1
    return f'{kind}/{counter[kind]}'


def typed(iface, values):
    types = IFACES[iface][0]
    return {k: v if isinstance(v, GLib.Variant) else V(types[k], v) for k, v in values.items()}


def emit(path, iface, name, sig, args):
    bus.emit_signal(None, path, iface, name, V(sig, args) if sig else None)


def add(path, ifaces, announce=True):
    objects[path] = {i: typed(i, p) for i, p in ifaces.items()}
    regs[path] = [bus.register_object(path, NODE.lookup_interface(i), on_call, on_get, None) for i in ifaces]
    if announce:
        emit('/org/freedesktop', OM, 'InterfacesAdded', '(oa{sa{sv}})', (path, objects[path]))


def remove(path):
    for r in regs.pop(path, []):
        bus.unregister_object(r)
    ifaces = list(objects.pop(path, {}))
    emit('/org/freedesktop', OM, 'InterfacesRemoved', '(oas)', (path, ifaces))


def get(path, iface, name):
    return objects[path][iface][name].unpack()


def put(path, iface, **values):
    v = typed(iface, values)
    objects[path][iface].update(v)
    emit(path, PROPS, 'PropertiesChanged', '(sa{sv}as)', (iface, v, []))


def on_get(conn, sender, path, iface, name):
    return objects[path][iface][name]


def on_call(conn, sender, path, iface, method, params, inv):
    handler = HANDLERS.get((iface, method))
    if not handler:
        inv.return_dbus_error('org.freedesktop.DBus.Error.UnknownMethod', f'{iface}.{method}: not in the stand-in')
        return
    try:
        handler(path, params.unpack() if params else (), inv, params)
    except Failure as f:
        inv.return_dbus_error(f.args[0], f.args[1])


class Failure(Exception):
    pass


def reply(inv, sig=None, *values):
    inv.return_value(V(sig, values) if sig else None)


# ---- NetworkManager ----

def v4(text):
    return struct.unpack('=I', socket.inet_aton(text))[0]


def v6(text):
    return list(socket.inet_pton(socket.AF_INET6, text))


def setting_dict(conn_id, uuid, ifname=None, ipv4=None, ipv6=None, timestamp=0):
    c = {'id': V('s', conn_id), 'uuid': V('s', uuid), 'type': V('s', '802-3-ethernet'), 'timestamp': V('t', timestamp)}
    if ifname:
        c['interface-name'] = V('s', ifname)
    return {'connection': c, '802-3-ethernet': {}, 'ipv4': ipv4 or {'method': V('s', 'auto')},
            'ipv6': ipv6 or {'method': V('s', 'auto')}}


def address_data(addr, prefix):
    return V('aa{sv}', [{'address': V('s', addr), 'prefix': V('u', prefix)}])


settings = {}    # connection path -> Variant a{sa{sv}}, without its secrets
secrets = {}     # connection path -> {setting: {property: Variant}}
leases = {}      # device path -> (v4 (address, prefix, gateway, [dns]), v6 (...)) what DHCP and RA would give


def conn_props(conn):
    s = settings[conn].unpack()['connection']
    return s['id'], s['uuid'], s['type']


# NetworkManager's secret properties, of the settings the tests' profiles have
SECRET_KEYS = {'gsm': ('password', 'pin', 'initial-eps-bearer-password'),
               '802-11-wireless-security': ('psk', 'wep-key0', 'wep-key1', 'wep-key2', 'wep-key3', 'leap-password'),
               '802-1x': ('password', 'pin', 'private-key-password', 'phase2-private-key-password')}
AGENT_OWNED, NOT_SAVED = 1, 2


def parts(value):
    """a{sa{sv}} as {setting: {property: Variant}}, the values' types kept"""
    out = {}
    for i in range(value.n_children()):
        entry = value.get_child_value(i)
        props = entry.get_child_value(1)
        out[entry.get_child_value(0).get_string()] = {
            props.get_child_value(j).get_child_value(0).get_string():
                props.get_child_value(j).get_child_value(1).get_variant() for j in range(props.n_children())}
    return out


def store(path, value, update=False):
    """the profile `value` at `path`, its secrets apart; an update without secrets keeps the stored ones"""
    plain, kept, given = {}, {}, False
    for name, props in parts(value).items():
        keys = SECRET_KEYS.get(name, ())
        plain[name] = {k: v for k, v in props.items() if k not in keys}
        for k, v in props.items():
            if k not in keys:
                continue
            given = True
            flags = props.get(k + '-flags')
            if not (flags.unpack() if flags else 0) & (AGENT_OWNED | NOT_SAVED):
                kept.setdefault(name, {})[k] = v
    settings[path] = V('a{sa{sv}}', plain)
    if given or not update:
        secrets[path] = kept


def add_connection(value, announce=True):
    # numbered on, never again the number of one deleted
    path = f'{NMP}/{new_path("Settings")}'
    store(path, value)
    add(path, {NM + '.Settings.Connection': {'Unsaved': False, 'Flags': 0, 'Filename': ''}}, announce)
    if announce:
        put(f'{NMP}/Settings', NM + '.Settings', Connections=list(settings))
        emit(f'{NMP}/Settings', NM + '.Settings', 'NewConnection', '(o)', (path,))
    return path


def ip_config(kind, addrs, gateway, dns):
    path = f'{NMP}/{new_path(kind)}'
    if kind == 'IP4Config':
        add(path, {NM + '.IP4Config': {
            'Addresses': [], 'AddressData': [{'address': V('s', a), 'prefix': V('u', p)} for a, p in addrs],
            'Gateway': gateway or '', 'Routes': [], 'RouteData': [],
            'NameserverData': [{'address': V('s', d)} for d in dns], 'Nameservers': [v4(d) for d in dns],
            'Domains': [], 'Searches': [], 'DnsOptions': [], 'DnsPriority': 0, 'WinsServerData': [],
            'WinsServers': []}})
    else:
        add(path, {NM + '.IP6Config': {
            'Addresses': [], 'AddressData': [{'address': V('s', a), 'prefix': V('u', p)} for a, p in addrs],
            'Gateway': gateway or '', 'Routes': [], 'RouteData': [], 'Nameservers': [v6(d) for d in dns],
            'Domains': [], 'Searches': [], 'DnsOptions': [], 'DnsPriority': 0}})
    return path


def family_config(dev, s, six):
    """the IP settings `dev` gets from the profile's settings `s` (one family's): DHCP's or RA's lease for automatic"""
    method = s.get('method', 'auto')
    kind = 'IP6Config' if six else 'IP4Config'
    local = [('fe80::2:ff:fe00:1', 64)] if six else []
    if method == 'manual':
        addrs = [(a['address'], a['prefix']) for a in s.get('address-data', [])]
        dns = list(s.get('dns-data', []))
        if not dns and s.get('dns'):
            dns = [socket.inet_ntop(socket.AF_INET6, bytes(d)) if six else socket.inet_ntoa(struct.pack('=I', d))
                   for d in s['dns']]
        return ip_config(kind, addrs + local, s.get('gateway'), dns)
    if method in ('auto', 'dhcp'):
        addr, prefix, gateway, dns = leases[dev][1 if six else 0]
        return ip_config(kind, [(addr, prefix)] + local, gateway, dns)
    if method == 'shared':
        addrs = [(a['address'], a['prefix']) for a in s.get('address-data', [])] or [('10.42.0.1', 24)]
        return ip_config(kind, addrs, None, [])
    if method == 'link-local':
        return ip_config(kind, [('fe80::2:ff:fe00:a0', 64)] if six else [('169.254.7.7', 16)], None, [])
    return '/'


def set_device_state(dev, state):
    old = get(dev, NM + '.Device', 'State')
    put(dev, NM + '.Device', State=state, StateReason=(state, 0))
    emit(dev, NM + '.Device', 'StateChanged', '(uuu)', (state, old, 0))


def deactivate(ac):
    if ac not in objects:
        return
    for dev in get(ac, NM + '.Connection.Active', 'Devices'):
        for key in ('Ip4Config', 'Ip6Config'):
            cfg = get(dev, NM + '.Device', key)
            put(dev, NM + '.Device', **{key: '/'})
            if cfg != '/':
                remove(cfg)
        put(dev, NM + '.Device', ActiveConnection='/')
        wired = NM + '.Device.Wired' in objects[dev]
        set_device_state(dev, 20 if wired and not get(dev, NM + '.Device.Wired', 'Carrier') else 30)
    put(ac, NM + '.Connection.Active', State=4)
    emit(ac, NM + '.Connection.Active', 'StateChanged', '(uu)', (4, 0))
    put(NMP, NM, ActiveConnections=[a for a in get(NMP, NM, 'ActiveConnections') if a != ac])
    remove(ac)


def activate(conn, dev):
    old = get(dev, NM + '.Device', 'ActiveConnection')
    if old != '/':
        deactivate(old)
    s = settings[conn].unpack()
    ac = f'{NMP}/{new_path("ActiveConnection")}'
    conn_id, uuid, ctype = conn_props(conn)
    ip4 = family_config(dev, s.get('ipv4', {}), False)
    ip6 = family_config(dev, s.get('ipv6', {}), True)
    add(ac, {NM + '.Connection.Active': {
        'Connection': conn, 'SpecificObject': '/', 'Id': conn_id, 'Uuid': uuid, 'Type': ctype, 'Devices': [dev],
        'State': 2, 'StateFlags': 0, 'Default': False, 'Ip4Config': ip4, 'Dhcp4Config': '/', 'Default6': False,
        'Ip6Config': ip6, 'Dhcp6Config': '/', 'Vpn': False, 'Controller': '/', 'Master': '/'}})
    put(NMP, NM, ActiveConnections=get(NMP, NM, 'ActiveConnections') + [ac])
    put(dev, NM + '.Device', ActiveConnection=ac, Ip4Config=ip4, Ip6Config=ip6)
    set_device_state(dev, 100)
    return ac


def device(name, kind, driver, mac, perm, state, carrier=True, speed=0):
    path = f'{NMP}/{new_path("Devices")}'
    udi = '/org/freedesktop/ModemManager1/Modem/0' if kind == 'modem' else f'/sys/devices/virtual/net/{name}'
    ifaces = {NM + '.Device': {
        'Udi': udi, 'Path': '', 'Interface': name, 'IpInterface': name,
        'Driver': driver, 'DriverVersion': '', 'FirmwareVersion': '', 'Capabilities': 3, 'State': state,
        'StateReason': (state, 0), 'ActiveConnection': '/', 'Ip4Config': '/', 'Dhcp4Config': '/', 'Ip6Config': '/',
        'Dhcp6Config': '/', 'Managed': True, 'Autoconnect': True, 'FirmwareMissing': False, 'NmPluginMissing': False,
        'DeviceType': {'wifi': 2, 'modem': 8}.get(kind, 1), 'AvailableConnections': [], 'PhysicalPortId': '', 'Mtu': 1500,
        'Metered': 0, 'Real': True, 'Ip4Connectivity': 4, 'Ip6Connectivity': 4, 'InterfaceFlags': 0x10003,
        'HwAddress': mac, 'Ports': []}}
    if kind == 'modem':
        # GSM/UMTS and LTE (NMDeviceModemCapabilities)
        ifaces[NM + '.Device.Modem'] = {'ModemCapabilities': 12, 'CurrentCapabilities': 12, 'DeviceId': '',
                                        'OperatorCode': '00101', 'Apn': ''}
    elif kind == 'wifi':
        ifaces[NM + '.Device.Wireless'] = {'HwAddress': mac, 'PermHwAddress': perm, 'Mode': 2, 'Bitrate': 300000,
                                           'AccessPoints': [], 'ActiveAccessPoint': '/', 'WirelessCapabilities': 0,
                                           'LastScan': -1}
    else:
        ifaces[NM + '.Device.Wired'] = {'HwAddress': mac, 'PermHwAddress': perm, 'Speed': speed,
                                        'S390Subchannels': [], 'Carrier': carrier}
    add(path, ifaces, announce=False)
    return path


def start_nm():
    add(NMP + '/Settings', {NM + '.Settings': {'Connections': [], 'Hostname': 'vibeos', 'CanModify': True}},
        announce=False)
    add(NMP, {NM: {
        'Devices': [], 'AllDevices': [], 'Checkpoints': [], 'NetworkingEnabled': True, 'WirelessEnabled': True,
        'WirelessHardwareEnabled': True, 'WwanEnabled': False, 'WwanHardwareEnabled': False, 'ActiveConnections': [],
        'PrimaryConnection': '/', 'PrimaryConnectionType': '', 'Metered': 0, 'ActivatingConnection': '/',
        'Startup': False, 'Version': '1.58.1', 'Capabilities': [], 'State': 70, 'Connectivity': 4,
        'ConnectivityCheckAvailable': False, 'ConnectivityCheckEnabled': False, 'ConnectivityCheckUri': '',
        'GlobalDnsConfiguration': {}, 'RadioFlags': 0}}, announce=False)
    wlan = device('wlan0', 'wifi', 'brcmfmac', '02:00:00:00:00:10', '02:00:00:00:00:10', 30)
    enx1 = device('enx020000000001', 'wired', 'r8152', '02:00:00:00:00:01', '02:00:00:00:00:01', 30, speed=1000)
    enx2 = device('enx020000000002', 'wired', 'ax88179_178a', '02:00:00:00:00:02', '02:00:00:00:00:02', 30,
                  speed=100)
    enx3 = device('enx020000000003', 'wired', 'cdc_ncm', '02:00:00:00:00:03', '02:00:00:00:00:03', 20,
                  carrier=False)
    usb = device('usb0', 'wired', 'g_ether', '02:00:00:00:00:a0', '', 30)
    modem = device('cdc-wdm0', 'modem', 'qmi_wwan', '', '', 30)
    devs = [wlan, enx1, enx2, enx3, usb, modem]
    put(NMP, NM, Devices=devs, AllDevices=devs)
    leases[wlan] = (('198.51.100.20', 24, '198.51.100.1', ['198.51.100.53']), ('2001:db8:1::20', 64, 'fe80::1', []))
    leases[enx1] = (('192.0.2.10', 24, '192.0.2.1', ['192.0.2.53']), ('2001:db8::10', 64, 'fe80::1', []))
    leases[enx2] = (('192.0.2.11', 24, '192.0.2.1', ['192.0.2.53']), ('2001:db8::11', 64, 'fe80::1', []))
    leases[enx3] = leases[enx2]
    leases[modem] = (('203.0.113.70', 32, '203.0.113.69', ['203.0.113.53']), ('2001:db8:2::70', 64, 'fe80::1', []))
    home = add_connection(V('a{sa{sv}}', {
        'connection': {'id': V('s', 'Home'), 'uuid': V('s', '00000000-0000-4000-8000-000000000010'),
                       'type': V('s', '802-11-wireless')},
        '802-11-wireless': {'ssid': V('ay', b'Home'), 'mode': V('s', 'infrastructure')},
        'ipv4': {'method': V('s', 'auto')}, 'ipv6': {'method': V('s', 'auto')}}), announce=False)
    wired1 = add_connection(V('a{sa{sv}}', setting_dict(
        'Wired connection 1', '00000000-0000-4000-8000-000000000001', ifname='enx020000000001',
        ipv6={'method': V('s', 'auto'), 'dns': V('aay', [v6('2001:db8::53')])}, timestamp=1700000300)),
        announce=False)
    add_connection(V('a{sa{sv}}', setting_dict(
        'Office', '00000000-0000-4000-8000-000000000002',
        ipv4={'method': V('s', 'manual'), 'address-data': address_data('192.0.2.30', 24),
              'gateway': V('s', '192.0.2.1'), 'dns': V('au', [v4('192.0.2.53')])},
        timestamp=1700000200)), announce=False)
    usb_conn = add_connection(V('a{sa{sv}}', setting_dict(
        'USB', '00000000-0000-4000-8000-0000000000a0', ifname='usb0',
        ipv4={'method': V('s', 'shared'), 'address-data': address_data('203.0.113.1', 24)},
        ipv6={'method': V('s', 'link-local')})), announce=False)
    carrier = add_connection(V('a{sa{sv}}', {
        'connection': {'id': V('s', 'Carrier'), 'uuid': V('s', '00000000-0000-4000-8000-000000000020'),
                       'type': V('s', 'gsm'), 'autoconnect-priority': V('i', 5)},
        'gsm': {'apn': V('s', 'internet.example'), 'username': V('s', 'carrier'),
                'password': V('s', 'carrier-test-password'), 'pin': V('s', '0000'),
                'sim-id': V('s', '8900100000000000017'), 'sim-operator-id': V('s', '00101'),
                'home-only': V('b', True)},
        'ppp': {'refuse-chap': V('b', True), 'refuse-mschap': V('b', True), 'refuse-mschapv2': V('b', True),
                'refuse-eap': V('b', True), 'mru': V('u', 1500)},
        'ipv4': {'method': V('s', 'auto'), 'route-metric': V('x', 50)}, 'ipv6': {'method': V('s', 'ignore')}}),
        announce=False)
    put(NMP + '/Settings', NM + '.Settings', Connections=list(settings))
    activate(home, wlan)
    activate(wired1, enx1)
    activate(usb_conn, usb)
    activate(carrier, modem)


def ok_settings(value):
    s = value.unpack()
    c = s.get('connection', {})
    if not c.get('id') or not c.get('uuid') or not c.get('type'):
        raise Failure(NM + '.Settings.Connection.InvalidProperty', 'connection: id, uuid and type are required')
    for fam in ('ipv4', 'ipv6'):
        if s.get(fam, {}).get('method') == 'manual' and not s[fam].get('address-data') and not s[fam].get('addresses'):
            raise Failure(NM + '.Settings.Connection.InvalidProperty', f'{fam}.addresses: manual needs one')


def by_uuid(uuid):
    for path in settings:
        if conn_props(path)[1] == uuid:
            return path
    return None


def h_update(path, args, inv, params):
    ok_settings(params.get_child_value(0))
    store(path, params.get_child_value(0), update=True)
    calls.append(f'Update2 {conn_props(path)[0]}')
    emit(path, NM + '.Settings.Connection', 'Updated', None, None)
    reply(inv, '(a{sv})', {})


def h_add(path, args, inv, params, method='AddConnection'):
    value = params.get_child_value(0)
    ok_settings(value)
    if by_uuid(value.unpack()['connection']['uuid']):
        raise Failure(NM + '.Settings.Error.UuidExists', 'a connection with this UUID exists')
    conn = add_connection(value)
    calls.append(f'{method} {conn_props(conn)[0]}')
    return conn


def iface_of(dev):
    return get(dev, NM + '.Device', 'Interface')


def h_activate(path, args, inv, params):
    conn, dev = args[0], args[1]
    if conn not in settings or dev not in objects:
        raise Failure(NM + '.Manager.UnknownConnection', 'no such connection or device')
    calls.append(f'ActivateConnection {conn_props(conn)[0]} {iface_of(dev)}')
    reply(inv, '(o)', activate(conn, dev))


def h_add_activate(path, args, inv, params):
    conn = h_add(path, args, inv, params, 'AddAndActivateConnection')
    dev = args[1]
    calls.append(f'ActivateConnection {conn_props(conn)[0]} {iface_of(dev)}')
    ac = activate(conn, dev)
    if len(args) == 4:
        reply(inv, '(ooa{sv})', conn, ac, {})
    else:
        reply(inv, '(oo)', conn, ac)


def h_get_secrets(path, args, inv, params):
    calls.append(f'GetSecrets {conn_props(path)[0]} {args[0]}')
    reply(inv, '(a{sa{sv}})', {args[0]: secrets.get(path, {}).get(args[0], {})})


def h_clear_secrets(path, args, inv, params):
    calls.append(f'ClearSecrets {conn_props(path)[0]}')
    secrets[path] = {}
    emit(path, NM + '.Settings.Connection', 'Updated', None, None)
    reply(inv)


def h_delete(path, args, inv, params):
    calls.append(f'Delete {conn_props(path)[0]}')
    for ac in get(NMP, NM, 'ActiveConnections'):
        if get(ac, NM + '.Connection.Active', 'Connection') == path:
            deactivate(ac)
    del settings[path]
    secrets.pop(path, None)
    put(NMP + '/Settings', NM + '.Settings', Connections=list(settings))
    emit(path, NM + '.Settings.Connection', 'Removed', None, None)
    emit(NMP + '/Settings', NM + '.Settings', 'ConnectionRemoved', '(o)', (path,))
    remove(path)
    reply(inv)


def h_deactivate(path, args, inv, params):
    calls.append('DeactivateConnection')
    deactivate(args[0])
    reply(inv)


def h_managed(path, args, inv, params):
    reply(inv, '(a{oa{sa{sv}}})', {p: i for p, i in objects.items() if p.startswith(NMP)})


def h_set_device(path, args, inv, params):
    """SetDevice(name, state, carrier): a cable pulled (20, false), plugged (30, true)"""
    name, state, carrier = args
    for dev in get(NMP, NM, 'Devices'):
        if iface_of(dev) == name:
            ac = get(dev, NM + '.Device', 'ActiveConnection')
            if ac != '/' and state < 100:
                deactivate(ac)
            if NM + '.Device.Wired' in objects[dev]:
                put(dev, NM + '.Device.Wired', Carrier=carrier)
            set_device_state(dev, state)
    reply(inv)


# ---- systemd ----

units = {}       # name -> path
SD_OPTIONS = set()


def unit(name):
    if name in units:
        return units[name]
    path = f'{SDP}/unit/' + ''.join(c if c.isalnum() else f'_{ord(c):02x}' for c in name)
    found = name in ('ssh.service', 'ssh.socket') and 'no-ssh' not in SD_OPTIONS or \
        name == 'vibeos-ssh-keygen.service' and 'no-keygen' not in SD_OPTIONS
    on = 'on' in SD_OPTIONS and name == 'ssh.service'
    add(path, {SD + '.Unit': {'Id': name, 'LoadState': 'loaded' if found else 'not-found',
                              'ActiveState': 'active' if on else 'inactive', 'SubState': 'running' if on else 'dead',
                              'UnitFileState': ('enabled' if on else 'disabled') if found else ''}}, announce=False)
    units[name] = path
    return path


def h_load(path, args, inv, params):
    calls.append(f'LoadUnit {args[0]}')
    reply(inv, '(o)', unit(args[0]))


def job(name, start):
    u = unit(name)
    if get(u, SD + '.Unit', 'LoadState') != 'loaded':
        raise Failure(SD + '.NoSuchUnit', f'Unit {name} not found.')
    jid = counter.get('job', 0) + 1
    counter['job'] = jid
    jpath = f'{SDP}/job/{jid}'
    emit(SDP, SD + '.Manager', 'JobNew', '(uos)', (jid, jpath, name))
    fail = start and name == 'ssh.service' and 'fail' in SD_OPTIONS

    def finish():
        # one-shot units (the key maker) end inactive; a failed start too
        state = 'active' if start and not fail and name != 'vibeos-ssh-keygen.service' else \
            'failed' if fail else 'inactive'
        put(u, SD + '.Unit', ActiveState=state, SubState='running' if state == 'active' else 'dead')
        emit(SDP, SD + '.Manager', 'JobRemoved', '(uoss)', (jid, jpath, name, 'failed' if fail else 'done'))
        return GLib.SOURCE_REMOVE
    GLib.timeout_add(50, finish)
    return jpath


def h_start(path, args, inv, params):
    calls.append(f'StartUnit {args[0]}')
    reply(inv, '(o)', job(args[0], True))


def h_stop(path, args, inv, params):
    calls.append(f'StopUnit {args[0]}')
    reply(inv, '(o)', job(args[0], False))


def h_unit_files(path, args, inv, params, enable):
    names = args[0]
    calls.append(('EnableUnitFiles ' if enable else 'DisableUnitFiles ') + ' '.join(names))
    for name in names:
        u = unit(name)
        if get(u, SD + '.Unit', 'LoadState') != 'loaded':
            raise Failure(SD + '.NoSuchUnit', f'Unit file {name} does not exist.')
    for name in names:
        put(unit(name), SD + '.Unit', UnitFileState='enabled' if enable else 'disabled')
    if enable:
        reply(inv, '(ba(sss))', True, [])
    else:
        reply(inv, '(a(sss))', [])


def h_units(path, args, inv, params):
    for name in ('ssh.service', 'ssh.socket'):
        unit(name)
    reply(inv, '(a{s(ss)})', {n: (get(p, SD + '.Unit', 'ActiveState'), get(p, SD + '.Unit', 'UnitFileState'))
                              for n, p in units.items()})


def simple(name, sig=None, *values):
    def h(path, args, inv, params):
        calls.append(name)
        reply(inv, sig, *values)
    return h



# ---- AccountsService ----

ACCOUNTS = {}    # the options: icons, home, user, name, chosen
USER = ACP + '/User1000'


def start_accounts(options):
    for o in options.split(','):
        k, _, v = o.partition('=')
        if k:
            ACCOUNTS[k] = v
    if not ACCOUNTS.get('icons'):
        sys.exit('standin.py: accounts needs icons=DIR')
    home = ACCOUNTS.setdefault('home', os.environ.get('HOME', '/nonexistent'))
    add(ACP, {AC: {'DaemonVersion': '26.27.3', 'HasNoUsers': False, 'HasMultipleUsers': False}}, announce=False)
    add(USER, {ACU: {'Uid': os.getuid(), 'UserName': ACCOUNTS.get('user', 'user'),
                     'RealName': ACCOUNTS.get('name', 'Alex Doe'), 'AccountType': 1, 'HomeDirectory': home,
                     'IconFile': ACCOUNTS.get('chosen') or os.path.join(home, '.face'), 'Language': '',
                     'Locked': False}}, announce=False)


def user_changed(path, **values):
    put(path, ACU, **values)
    emit(path, ACU, 'Changed', None, None)


def h_find_by_id(path, args, inv, params):
    calls.append(f'FindUserById {args[0]}')
    if args[0] != get(USER, ACU, 'Uid'):
        raise Failure('org.freedesktop.Accounts.Error.Failed', f'Failed to look up user with uid {args[0]}.')
    reply(inv, '(o)', USER)


def h_set_icon(path, args, inv, params):
    name = args[0]
    calls.append(f'SetIconFile {name}')
    dest = os.path.join(ACCOUNTS['icons'], get(path, ACU, 'UserName'))
    if not name:
        try:
            os.unlink(dest)
        except FileNotFoundError:
            pass
        user_changed(path, IconFile='')
    else:
        try:
            size = os.stat(name).st_size
        except OSError as e:
            raise Failure('org.freedesktop.Accounts.Error.Failed', f"couldn't stat {name}: {e.strerror}")
        if size > 1048576:
            raise Failure('org.freedesktop.Accounts.Error.Failed', f"file '{name}' is too large to be used as an icon")
        shutil.copyfile(name, dest)
        user_changed(path, IconFile=dest)
    reply(inv)


def h_set_real_name(path, args, inv, params):
    calls.append(f'SetRealName {args[0]}')
    user_changed(path, RealName=args[0])
    reply(inv)


HANDLERS = {
    (OM, 'GetManagedObjects'): h_managed,
    (NM, 'ActivateConnection'): h_activate,
    (NM, 'AddAndActivateConnection'): h_add_activate,
    (NM, 'AddAndActivateConnection2'): h_add_activate,
    (NM, 'DeactivateConnection'): h_deactivate,
    (NM, 'GetPermissions'): lambda p, a, inv, x: reply(inv, '(a{ss})', {}),
    (NM, 'GetDevices'): lambda p, a, inv, x: reply(inv, '(ao)', get(NMP, NM, 'Devices')),
    (NM, 'GetAllDevices'): lambda p, a, inv, x: reply(inv, '(ao)', get(NMP, NM, 'AllDevices')),
    (NM, 'state'): lambda p, a, inv, x: reply(inv, '(u)', 70),
    (NM + '.Settings', 'ListConnections'): lambda p, a, inv, x: reply(inv, '(ao)', list(settings)),
    (NM + '.Settings', 'AddConnection'): lambda p, a, inv, x: reply(inv, '(o)', h_add(p, a, inv, x)),
    (NM + '.Settings', 'AddConnectionUnsaved'): lambda p, a, inv, x: reply(inv, '(o)', h_add(p, a, inv, x)),
    (NM + '.Settings', 'AddConnection2'): lambda p, a, inv, x: reply(inv, '(oa{sv})', h_add(p, a, inv, x), {}),
    (NM + '.Settings', 'GetConnectionByUuid'): lambda p, a, inv, x: reply(inv, '(o)', by_uuid(a[0]) or '/'),
    (NM + '.Settings.Connection', 'GetSettings'): lambda p, a, inv, x: inv.return_value(V.new_tuple(settings[p])),
    (NM + '.Settings.Connection', 'Update'): h_update,
    (NM + '.Settings.Connection', 'UpdateUnsaved'): h_update,
    (NM + '.Settings.Connection', 'Update2'): h_update,
    (NM + '.Settings.Connection', 'Delete'): h_delete,
    (NM + '.Settings.Connection', 'GetSecrets'): h_get_secrets,
    (NM + '.Settings.Connection', 'ClearSecrets'): h_clear_secrets,
    (SD + '.Manager', 'LoadUnit'): h_load,
    (SD + '.Manager', 'GetUnit'): h_load,
    (SD + '.Manager', 'StartUnit'): h_start,
    (SD + '.Manager', 'StopUnit'): h_stop,
    (SD + '.Manager', 'EnableUnitFiles'): lambda p, a, inv, x: h_unit_files(p, a, inv, x, True),
    (SD + '.Manager', 'DisableUnitFiles'): lambda p, a, inv, x: h_unit_files(p, a, inv, x, False),
    (SD + '.Manager', 'Reload'): simple('Reload'),
    (SD + '.Manager', 'Subscribe'): lambda p, a, inv, x: reply(inv),
    (SD + '.Manager', 'Unsubscribe'): lambda p, a, inv, x: reply(inv),
    (AC, 'FindUserById'): h_find_by_id,
    (AC, 'FindUserByName'): lambda p, a, inv, x: reply(inv, '(o)', USER),
    (AC, 'ListCachedUsers'): lambda p, a, inv, x: reply(inv, '(ao)', [USER]),
    (ACU, 'SetIconFile'): h_set_icon,
    (ACU, 'SetRealName'): h_set_real_name,
    (TEST, 'Calls'): lambda p, a, inv, x: reply(inv, '(as)', calls),
    (TEST, 'ClearCalls'): lambda p, a, inv, x: (calls.clear(), reply(inv)),
    (TEST, 'Units'): h_units,
    (TEST, 'SetDevice'): h_set_device,
}


def main():
    global bus
    if len(sys.argv) < 3:
        sys.exit('usage: standin.py ADDRESS nm|systemd[:OPTION,...]|accounts:OPTION,... ...')
    bus = Gio.DBusConnection.new_for_address_sync(
        sys.argv[1], Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION,
        None, None)
    add('/org/vibeos/Test', {TEST: {}}, announce=False)
    names = []
    for service in sys.argv[2:]:
        kind, _, options = service.partition(':')
        if kind == 'nm':
            add('/org/freedesktop', {OM: {}}, announce=False)
            start_nm()
            names.append(NM)
        elif kind == 'systemd':
            SD_OPTIONS.update(o for o in options.split(',') if o)
            add(SDP, {SD + '.Manager': {'Version': '258'}}, announce=False)
            names.append(SD)
        elif kind == 'accounts':
            start_accounts(options)
            names.append(AC)
        else:
            sys.exit(f'standin.py: no stand-in for {kind}')
    # the names last: whoever waits for one finds everything there
    for name in names:
        bus.call_sync('org.freedesktop.DBus', '/org/freedesktop/DBus', 'org.freedesktop.DBus', 'RequestName',
                      V('(su)', (name, 4)), None, Gio.DBusCallFlags.NONE, -1, None)
    bus.connect('closed', lambda *a: loop.quit())
    loop = GLib.MainLoop()
    loop.run()


main()
