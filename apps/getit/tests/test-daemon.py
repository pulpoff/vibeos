#!/usr/bin/python3 -I
# test-daemon.py BUILDDIR: Getit's daemon (vibeos-getit-daemon) over D-Bus, the way the app and the system use it.
#
# Two daemons on one host, each on a private session bus of its own: "seeder" makes a torrent of generated data and
# seeds it (Create), "getter" downloads it from 127.0.0.1 only (GETIT_LISTEN_HOST: no DHT, local peer discovery,
# UPnP or NAT-PMP, no tracker, no network beyond the host). The getter's bus starts it by D-Bus activation, as the
# app's first call does, and a stand-in system bus carries stand-ins for logind, NetworkManager and UPower; a stand-in
# notification server takes its notifications. Checked: activation, Create and seeding, Inspect, Add with a file left
# out, the download, Finished and its notification, the resident notification with Pause all, Wi-Fi only, Only while
# charging, the battery limit, the sleep inhibitor (Keep awake), a magnet's metadata from the seeder and Confirm,
# a bad torrent, the watched folder, a restart (paused stays paused), --login, and Remove with the data.
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time

import gi
gi.require_version('Gio', '2.0')
from gi.repository import Gio, GLib  # noqa: E402

BUILD = os.path.abspath(sys.argv[1])
DAEMON = os.path.join(BUILD, 'vibeos-getit-daemon')
SCHEMAS = BUILD                                        # gschemas.compiled, made by meson
ROOT = tempfile.mkdtemp(prefix='getit-daemon-', dir=os.environ.get('MESON_BUILD_ROOT', BUILD))
# the buses' sockets in a short directory of their own: dbus-daemon takes a socket path of 99 characters at most, and
# one under a deep build directory is longer ("Failed to start message bus: Socket name too long")
SOCKS = tempfile.mkdtemp(prefix='gd-', dir=os.environ.get('XDG_RUNTIME_DIR') or '/tmp')


def bus_path(name):
    return os.path.join(SOCKS, name)
IFACE = 'vibeos.Getit.Daemon1'
NAME = 'vibeos.Getit.Daemon'
PATH = '/vibeos/Getit/Daemon'
failures = []
count = [0]


def ok(cond, what):
    count[0] += 1
    print(('ok %d %s' if cond else 'not ok %d %s') % (count[0], what), flush=True)
    if not cond:
        failures.append(what)
    return cond


def spin(until, seconds, step=0.05):
    """runs the main context (the stand-ins answer) until `until` () or the time is up"""
    end = time.monotonic() + seconds
    ctx = GLib.MainContext.default()
    while time.monotonic() < end:
        while ctx.pending():
            ctx.iteration(False)
        if until():
            return True
        time.sleep(step)
    while ctx.pending():
        ctx.iteration(False)
    return until()


# ---- buses ----------------------------------------------------------------------------------------------------------

BUS_CONF = '''<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN"
 "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig>
  <type>session</type>
  <listen>unix:path=%s</listen>
  <servicedir>%s</servicedir>
  <policy context="default"><allow send_destination="*" eavesdrop="true"/><allow eavesdrop="true"/><allow own="*"/></policy>
</busconfig>
'''
procs = []


def start_bus(name):
    d = os.path.join(ROOT, name)
    os.makedirs(os.path.join(d, 'services'), exist_ok=True)
    sock = bus_path(name)
    with open(os.path.join(d, 'bus.conf'), 'w') as f:
        f.write(BUS_CONF % (sock, os.path.join(d, 'services')))
    log = open(os.path.join(d, 'bus.log'), 'w')   # what the bus says, and the daemon it starts (debug on stdout)
    p = subprocess.Popen(['dbus-daemon', '--nofork', '--nopidfile', '--config-file=' + os.path.join(d, 'bus.conf')],
                         stdout=log, stderr=log, env=dict(os.environ, **daemon_env(name)))
    procs.append(p)
    for _ in range(100):
        if os.path.exists(sock):
            break
        time.sleep(0.05)
    addr = 'unix:path=' + sock
    conn = Gio.DBusConnection.new_for_address_sync(
        addr, Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION, None,
        None)
    return addr, conn


def home(name):
    return os.path.join(ROOT, name, 'home')


def daemon_env(name):
    h = home(name)
    return {
        'HOME': h, 'XDG_CONFIG_HOME': os.path.join(h, '.config'), 'XDG_DATA_HOME': os.path.join(h, '.local/share'),
        'XDG_CACHE_HOME': os.path.join(h, '.cache'), 'GETIT_STATE_DIR': os.path.join(ROOT, name, 'state'),
        'GETIT_LISTEN_HOST': '127.0.0.1', 'GSETTINGS_BACKEND': 'keyfile', 'GSETTINGS_SCHEMA_DIR': SCHEMAS,
        'DBUS_SESSION_BUS_ADDRESS': 'unix:path=' + bus_path(name),
        'DBUS_SYSTEM_BUS_ADDRESS': 'unix:path=' + bus_path('system'),
        'G_MESSAGES_DEBUG': 'vibeos-getit', 'LANG': 'C.UTF-8', 'LANGUAGE': '',
    }


def service_file(name):
    """the getter's daemon, started by its bus on the first call (the installed file has the same Name and Exec)"""
    env = daemon_env(name)
    os.makedirs(os.path.join(ROOT, name, 'services'), exist_ok=True)
    with open(os.path.join(ROOT, name, 'services', NAME + '.service'), 'w') as f:
        f.write('[D-BUS Service]\nName=%s\nExec=/usr/bin/env %s %s\n'
                % (NAME, ' '.join('%s=%s' % kv for kv in env.items() if kv[1] != ''), DAEMON))


def settings_for(name):
    path = os.path.join(home(name), '.config', 'glib-2.0', 'settings', 'keyfile')
    os.makedirs(os.path.dirname(path), exist_ok=True)
    backend = Gio.keyfile_settings_backend_new(path, '/', None)
    source = Gio.SettingsSchemaSource.new_from_directory(SCHEMAS, Gio.SettingsSchemaSource.get_default(), False)
    return Gio.Settings.new_full(source.lookup('vibeos.Getit', False), backend, None)


def call(conn, method, params=None, reply=None, timeout=30000):
    r = conn.call_sync(NAME, PATH, IFACE, method, params, GLib.VariantType(reply) if reply else None,
                       Gio.DBusCallFlags.NONE, timeout, None)
    return r.unpack()[0] if r is not None and r.n_children() == 1 else None


def call_error(conn, method, params):
    try:
        call(conn, method, params)
    except GLib.Error as e:
        return e
    return None


# ---- stand-ins: logind, NetworkManager and UPower on the system bus; notifications on the getter's bus ------------

SYSTEM_XML = '''<node>
<interface name="org.freedesktop.login1.Manager">
 <method name="Inhibit"><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="s" direction="in"/>
  <arg type="s" direction="in"/><arg type="h" direction="out"/></method>
</interface>
<interface name="org.freedesktop.NetworkManager">
 <property name="PrimaryConnectionType" type="s" access="read"/><property name="Metered" type="u" access="read"/>
</interface>
<interface name="org.freedesktop.UPower"><property name="OnBattery" type="b" access="read"/></interface>
<interface name="org.freedesktop.UPower.Device">
 <property name="IsPresent" type="b" access="read"/><property name="Percentage" type="d" access="read"/>
</interface>
</node>'''

NOTIFY_XML = '''<node><interface name="org.freedesktop.Notifications">
<method name="Notify"><arg type="s" direction="in"/><arg type="u" direction="in"/><arg type="s" direction="in"/>
<arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="as" direction="in"/><arg type="a{sv}" direction="in"/>
<arg type="i" direction="in"/><arg type="u" direction="out"/></method>
<method name="CloseNotification"><arg type="u" direction="in"/></method>
<method name="GetCapabilities"><arg type="as" direction="out"/></method>
<method name="GetServerInformation"><arg type="s" direction="out"/><arg type="s" direction="out"/>
<arg type="s" direction="out"/><arg type="s" direction="out"/></method>
<signal name="ActionInvoked"><arg type="u"/><arg type="s"/></signal>
<signal name="NotificationClosed"><arg type="u"/><arg type="u"/></signal>
</interface></node>'''


class System:
    def __init__(self, conn):
        self.conn = conn
        self.props = {
            '/org/freedesktop/NetworkManager': {'PrimaryConnectionType': GLib.Variant('s', '802-11-wireless'),
                                                'Metered': GLib.Variant('u', 4)},
            '/org/freedesktop/UPower': {'OnBattery': GLib.Variant('b', False)},
            '/org/freedesktop/UPower/devices/DisplayDevice': {'IsPresent': GLib.Variant('b', True),
                                                              'Percentage': GLib.Variant('d', 80.0)},
        }
        self.ifaces = {'/org/freedesktop/NetworkManager': 'org.freedesktop.NetworkManager',
                       '/org/freedesktop/UPower': 'org.freedesktop.UPower',
                       '/org/freedesktop/UPower/devices/DisplayDevice': 'org.freedesktop.UPower.Device'}
        self.inhibits = []       # [what, who, why, mode, read end]
        node = Gio.DBusNodeInfo.new_for_xml(SYSTEM_XML)
        conn.register_object('/org/freedesktop/login1', node.lookup_interface('org.freedesktop.login1.Manager'),
                             self.on_call, None, None)
        for path, iface in self.ifaces.items():
            conn.register_object(path, node.lookup_interface(iface), self.on_call, self.on_get, None)
        for name in ('org.freedesktop.login1', 'org.freedesktop.NetworkManager', 'org.freedesktop.UPower'):
            conn.call_sync('org.freedesktop.DBus', '/org/freedesktop/DBus', 'org.freedesktop.DBus', 'RequestName',
                           GLib.Variant('(su)', (name, 4)), None, Gio.DBusCallFlags.NONE, -1, None)

    def on_call(self, conn, sender, path, iface, method, params, inv):
        if method == 'Inhibit':
            r, w = os.pipe()
            fds = Gio.UnixFDList.new()
            fds.append(w)
            os.close(w)
            self.inhibits.append(list(params.unpack()) + [r])
            inv.return_value_with_unix_fd_list(GLib.Variant('(h)', (0,)), fds)

    def on_get(self, conn, sender, path, iface, prop):
        return self.props[path][prop]

    def set(self, path, prop, value):
        self.props[path][prop] = value
        self.conn.emit_signal(None, path, 'org.freedesktop.DBus.Properties', 'PropertiesChanged',
                              GLib.Variant('(sa{sv}as)', (self.ifaces[path], {prop: value}, [])))

    def held(self):
        """whether the last inhibitor's fd is still open at the other end"""
        if not self.inhibits:
            return False
        import select
        r = self.inhibits[-1][4]
        readable, _, _ = select.select([r], [], [], 0)
        return not readable    # EOF makes it readable


class Notifications:
    def __init__(self, conn):
        self.conn = conn
        self.shown = {}          # id -> (summary, body, actions, hints)
        self.log = []
        self.next = 0
        node = Gio.DBusNodeInfo.new_for_xml(NOTIFY_XML)
        conn.register_object('/org/freedesktop/Notifications', node.interfaces[0], self.on_call, None, None)
        conn.call_sync('org.freedesktop.DBus', '/org/freedesktop/DBus', 'org.freedesktop.DBus', 'RequestName',
                       GLib.Variant('(su)', ('org.freedesktop.Notifications', 4)), None, Gio.DBusCallFlags.NONE, -1,
                       None)

    def on_call(self, conn, sender, path, iface, method, params, inv):
        if method == 'Notify':
            app, replaces, icon, summary, body, actions, hints, timeout = params.unpack()
            if not replaces:
                self.next += 1
            i = replaces or self.next
            self.shown[i] = (summary, body, actions, hints)
            self.log.append((i, summary, body, actions, hints))
            inv.return_value(GLib.Variant('(u)', (i,)))
        elif method == 'CloseNotification':
            self.shown.pop(params[0], None)
            inv.return_value(None)
        elif method == 'GetCapabilities':
            inv.return_value(GLib.Variant('(as)', (['actions', 'body', 'body-markup'],)))
        else:
            inv.return_value(GLib.Variant('(ssss)', ('stand-in', 'getit-test', '1', '1.2')))

    def find(self, prefix):
        for i, (summary, body, actions, hints) in self.shown.items():
            if summary.startswith(prefix):
                return i, summary, body, actions, hints
        return None

    def invoke(self, nid, action):
        self.conn.emit_signal(None, '/org/freedesktop/Notifications', 'org.freedesktop.Notifications',
                              'ActionInvoked', GLib.Variant('(us)', (nid, action)))


def stand_ins(system_addr, getter_addr):
    """the stand-ins answer from a thread of their own, with connections of their own: the daemon asks them
    (NetworkManager's and UPower's properties as it starts, Notify) while this thread waits in a call to it"""
    made = {}

    def run():
        ctx = GLib.MainContext()
        ctx.push_thread_default()
        flags = Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION
        made['system'] = System(Gio.DBusConnection.new_for_address_sync(system_addr, flags, None, None))
        made['notes'] = Notifications(Gio.DBusConnection.new_for_address_sync(getter_addr, flags, None, None))
        loop = GLib.MainLoop(ctx)
        made['loop'] = loop
        loop.run()

    threading.Thread(target=run, daemon=True).start()
    for _ in range(200):
        if 'loop' in made:
            break
        time.sleep(0.02)
    return made['system'], made['notes']


# ---- data ----------------------------------------------------------------------------------------------------------

def make_data(top):
    """a folder of generated files: random bytes and text, nothing taken from anywhere"""
    rnd = __import__('random').Random(77)
    files = {'01 first.bin': 700 << 10, '02 second.bin': 900 << 10, 'notes/readme.txt': 3000,
             'notes/more.bin': 300 << 10}
    for name, size in files.items():
        p = os.path.join(top, name)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, 'wb') as f:
            f.write(rnd.randbytes(size) if name.endswith('.bin') else (b'Generated for a local test.\n' * 200)[:size])
    return files


def same(a, b):
    try:
        with open(a, 'rb') as fa, open(b, 'rb') as fb:
            return fa.read() == fb.read()
    except OSError:
        return False


def listed(conn, tid):
    for t in call(conn, 'List', None, '(aa{sv})'):
        if t['id'] == tid:
            return t
    return None


def state(conn, tid):
    t = listed(conn, tid)
    return t['state'] if t else None


def main():
    for name in ('seeder', 'getter', 'system'):
        os.makedirs(os.path.join(home(name), 'Downloads'), exist_ok=True)
    system_addr, system = start_bus('system')
    seeder_addr, seeder_bus = start_bus('seeder')
    service_file('getter')
    getter_addr, bus = start_bus('getter')
    sysd, notes = stand_ins(system_addr, getter_addr)
    seeder_settings, settings = settings_for('seeder'), settings_for('getter')

    # the seeder: started by hand on its own bus
    log = open(os.path.join(ROOT, 'seeder', 'daemon.log'), 'w')
    seeder = subprocess.Popen([DAEMON], env=dict(os.environ, **daemon_env('seeder')), stdout=log, stderr=log)
    procs.append(seeder)
    ok(spin(lambda: seeder_bus.call_sync('org.freedesktop.DBus', '/org/freedesktop/DBus', 'org.freedesktop.DBus',
                                         'NameHasOwner', GLib.Variant('(s)', (NAME,)), None, Gio.DBusCallFlags.NONE,
                                         -1, None).unpack()[0], 10), 'the seeder is on its bus')

    # Create: a torrent of generated data, saved and seeded
    data = os.path.join(ROOT, 'seeder', 'home', 'Shared', 'Test set')
    files = make_data(data)
    done = {}
    seeder_bus.signal_subscribe(NAME, IFACE, 'CreateDone', PATH, None, Gio.DBusSignalFlags.NONE,
                                lambda c, s, p, i, n, params: done.__setitem__(params[0], params.unpack()))
    job = call(seeder_bus, 'Create', GLib.Variant('(sa{sv})', (data, {
        'comment': GLib.Variant('s', 'Generated for a test'), 'kind': GLib.Variant('s', 'hybrid'),
        'seed': GLib.Variant('b', True)})), '(s)')
    ok(spin(lambda: job in done, 60), 'Create: done')
    _, torrent_path, magnet, error = done.get(job, ('', '', '', 'no answer'))
    ok(not error and os.path.exists(torrent_path), 'Create: the .torrent saved (%s)' % (error or torrent_path))
    ok(magnet.startswith('magnet:?xt=urn:btih:') and 'urn:btmh:' in magnet, 'Create: a hybrid magnet link')
    seeding = [t for t in call(seeder_bus, 'List', None, '(aa{sv})') if t['state'] == 'seeding']
    ok(spin(lambda: [t for t in call(seeder_bus, 'List', None, '(aa{sv})') if t['state'] == 'seeding'], 30),
       'Create: seeding')
    port = call(seeder_bus, 'Totals', None, '(a{sv})')['port']
    ok(port > 0, 'the seeder listens (port %d)' % port)
    peer = '127.0.0.1:%d' % port

    # the getter: started by its bus on the first call
    raw = open(torrent_path, 'rb').read()
    info = call(bus, 'Inspect', GLib.Variant('(ay)', (raw,)), '(a{sv})')
    ok(info['name'] == 'Test set' and len(info['files']) == len(files), 'activation and Inspect: name and files')
    ok(info.get('comment') == 'Generated for a test', 'Inspect: the comment')
    names = [f[0] for f in info['files']]
    wanted = [not n.endswith('02 second.bin') for n in names]
    down = os.path.join(home('getter'), 'Downloads')
    tid = call(bus, 'Add', GLib.Variant('(aya{sv})', (raw, {'save-path': GLib.Variant('s', down),
                                                            'wanted': GLib.Variant('ab', wanted)})), '(s)')
    finished = []
    bus.signal_subscribe(NAME, IFACE, 'Finished', PATH, None, Gio.DBusSignalFlags.NONE,
                         lambda c, s, p, i, n, params: finished.append(params.unpack()))
    err = call_error(bus, 'Add', GLib.Variant('(aya{sv})', (raw, {})))
    ok(err is not None, 'Add again: refused (%s)' % (err.message if err else ''))
    # the resident notification, while it downloads: the seeder is told about only once a second
    call(bus, 'AddPeer', GLib.Variant('(ss)', (tid, peer)))
    ok(spin(lambda: state(bus, tid) in ('seeding', 'finished'), 60), 'Add: downloaded, %s' % state(bus, tid))
    ok(all(same(os.path.join(data, n), os.path.join(down, 'Test set', n)) for n in files if 'second' not in n),
       'the wanted files are the seeder\'s')
    ok(not same(os.path.join(data, '02 second.bin'), os.path.join(down, 'Test set', '02 second.bin')),
       'the file left out is not downloaded')
    ok(spin(lambda: finished, 5) and finished[0][0] == tid, 'Finished: emitted')
    n = spin(lambda: notes.find('Download finished'), 5) and notes.find('Download finished')
    ok(bool(n) and ('open:' + tid) in n[3], 'a finished download\'s notification, with Open')

    # the resident notification and Pause all
    m = call(bus, 'AddMagnet', GLib.Variant('(sa{sv}b)', ('magnet:?xt=urn:btih:' + 'ab' * 20 + '&dn=Nobody%20has%20it',
                                                          {'save-path': GLib.Variant('s', down)}, False)), '(s)')
    resident = lambda: notes.find('Downloading') or notes.find('Seeding')  # noqa: E731
    r = spin(resident, 10) and resident()
    ok(bool(r) and r[4].get('resident') and 'pause-all' in r[3] and 'quit' in r[3],
       'the background notification: resident, Pause all and Quit (%s)' % (r[1] if r else 'none'))
    # Keep awake: a sleep inhibitor while something downloads (the magnet without peers), let go when nothing does
    settings.set_boolean('keep-awake', True)
    ok(spin(lambda: sysd.inhibits and sysd.held(), 10), 'Keep awake: a sleep inhibitor')
    ok(bool(sysd.inhibits) and sysd.inhibits[-1][0] == 'sleep' and sysd.inhibits[-1][3] == 'block',
       'Keep awake: "sleep", "block"')
    notes.invoke(r[0] if r else 0, 'pause-all')
    # (a finished torrent stopped is "finished", one not finished "paused")
    ok(spin(lambda: all(t['state'] in ('paused', 'finished') for t in call(bus, 'List', None, '(aa{sv})'))
            and call(bus, 'Totals', None, '(a{sv})')['active'] == 0, 10), 'Pause all from the notification')
    ok(spin(lambda: not sysd.held(), 10), 'Keep awake: let go once nothing downloads')
    settings.set_boolean('keep-awake', False)
    call(bus, 'ResumeAll')
    ok(spin(lambda: state(bus, tid) in ('seeding', 'finished'), 10), 'Resume all')

    # Wi-Fi only, Only while charging, the battery limit
    nm, up, dev = ('/org/freedesktop/NetworkManager', '/org/freedesktop/UPower',
                   '/org/freedesktop/UPower/devices/DisplayDevice')
    waiting = lambda: call(bus, 'Totals', None, '(a{sv})')['waiting']  # noqa: E731
    settings.set_boolean('wifi-only', True)
    sysd.set(nm, 'PrimaryConnectionType', GLib.Variant('s', 'gsm'))
    ok(spin(lambda: waiting() == 'wifi', 10), 'Wi-Fi only: waits on mobile data')
    n = spin(lambda: notes.find('Waiting for Wi-Fi'), 5) and notes.find('Waiting for Wi-Fi')
    ok(bool(n), 'Wi-Fi only: the notification says so')
    sysd.set(nm, 'PrimaryConnectionType', GLib.Variant('s', 'vpn'))
    sysd.set(nm, 'Metered', GLib.Variant('u', 3))
    ok(spin(lambda: waiting() == 'wifi', 5), 'Wi-Fi only: a VPN over mobile data waits too')
    sysd.set(nm, 'PrimaryConnectionType', GLib.Variant('s', '802-11-wireless'))
    ok(spin(lambda: waiting() == '', 10), 'Wi-Fi only: goes on with Wi-Fi')
    settings.set_boolean('wifi-only', False)
    settings.set_boolean('only-charging', True)
    sysd.set(up, 'OnBattery', GLib.Variant('b', True))
    ok(spin(lambda: waiting() == 'charger', 10), 'Only while charging: waits on the battery')
    settings.set_boolean('only-charging', False)
    settings.set_int('battery-limit', 30)
    sysd.set(dev, 'Percentage', GLib.Variant('d', 20.0))
    ok(spin(lambda: waiting() == 'battery', 10), 'the battery limit: waits below it')
    sysd.set(dev, 'Percentage', GLib.Variant('d', 45.0))
    ok(spin(lambda: waiting() == '', 10), 'the battery limit: goes on above it')
    settings.set_int('battery-limit', 0)
    sysd.set(up, 'OnBattery', GLib.Variant('b', False))
    call(bus, 'Remove', GLib.Variant('(asb)', ([m], True)))

    # a magnet: the metadata from the seeder, then Confirm
    got = []
    bus.signal_subscribe(NAME, IFACE, 'Metadata', PATH, None, Gio.DBusSignalFlags.NONE,
                         lambda c, s, p, i, n, params: got.append(params[0]))
    down2 = os.path.join(home('getter'), 'Downloads', 'magnet')
    err = call_error(bus, 'AddMagnet', GLib.Variant('(sa{sv}b)', (magnet, {}, True)))
    ok(err is not None, 'a magnet of a torrent in the list: refused (%s)' % (err.message if err else ''))
    # Remove it, keeping its files, for the magnet to fetch it again
    call(bus, 'Remove', GLib.Variant('(asb)', ([tid], False)))
    ok(os.path.exists(os.path.join(down, 'Test set', '01 first.bin')), 'Remove without the data: the files stay')
    mid = call(bus, 'AddMagnet', GLib.Variant('(sa{sv}b)', (magnet, {'save-path': GLib.Variant('s', down2)}, True)),
               '(s)')
    ok(listed(bus, mid) is None, 'a magnet\'s preview is not in the list')
    call(bus, 'AddPeer', GLib.Variant('(ss)', (mid, peer)))
    ok(spin(lambda: mid in got, 30), 'Metadata: from the seeder')
    i = call(bus, 'Info', GLib.Variant('(s)', (mid,)), '(a{sv})')
    ok(i['name'] == 'Test set' and len(i['files']) == len(files), 'Info: name and files')
    call(bus, 'Confirm', GLib.Variant('(sa{sv})', (mid, {'save-path': GLib.Variant('s', down2)})))
    ok(spin(lambda: state(bus, mid) in ('seeding', 'finished'), 60), 'Confirm: downloaded')
    ok(all(same(os.path.join(data, n), os.path.join(down2, 'Test set', n)) for n in files), 'Confirm: every file')

    # a bad torrent
    err = call_error(bus, 'Inspect', GLib.Variant('(ay)', (b'd4:infod4:name3:abcee',)))
    ok(err is not None, 'a bad torrent: refused (%s)' % (err.message if err else ''))

    # the watched folder: a .torrent put there is added, and renamed
    watch = os.path.join(home('getter'), 'Watched')
    os.makedirs(watch)
    settings.set_string('watch-folder-path', watch)
    settings.set_boolean('watch-folder', True)
    spin(lambda: False, 1)
    other = os.path.join(ROOT, 'seeder', 'home', 'Shared', 'Other')
    os.makedirs(other)
    with open(os.path.join(other, 'one.txt'), 'w') as f:
        f.write('Generated for the watched folder test.\n' * 100)
    job2 = call(seeder_bus, 'Create', GLib.Variant('(sa{sv})', (other, {'seed': GLib.Variant('b', False)})), '(s)')
    ok(spin(lambda: job2 in done, 30) and not done[job2][3], 'Create without seeding')
    ok(not any(t['name'] == 'Other' for t in call(seeder_bus, 'List', None, '(aa{sv})')),
       'Create without seeding: not in the list')
    before = len(call(bus, 'List', None, '(aa{sv})'))
    shutil.copy(done[job2][1], os.path.join(watch, 'Other.torrent'))
    ok(spin(lambda: len(call(bus, 'List', None, '(aa{sv})')) == before + 1, 15), 'the watched folder: added')
    ok(spin(lambda: os.path.exists(os.path.join(watch, 'Other.torrent.added')), 5), 'the watched folder: renamed')
    settings.set_boolean('watch-folder', False)

    # a restart: what was paused stays paused, the rest goes on
    other_id = [t['id'] for t in call(bus, 'List', None, '(aa{sv})') if t['name'] == 'Other'][0]
    call(bus, 'Pause', GLib.Variant('(as)', ([other_id],)))
    ok(spin(lambda: state(bus, other_id) == 'paused', 5), 'Pause')
    call(bus, 'Quit')
    gone = lambda: not bus.call_sync('org.freedesktop.DBus', '/org/freedesktop/DBus', 'org.freedesktop.DBus',  # noqa
                                     'NameHasOwner', GLib.Variant('(s)', (NAME,)), None, Gio.DBusCallFlags.NONE, -1,
                                     None).unpack()[0]
    ok(spin(gone, 15), 'Quit: the daemon leaves the bus')
    ok(state(bus, other_id) == 'paused' and state(bus, mid) in ('seeding', 'finished'),
       'restarted by the bus: paused stays paused (%s), the seeding goes on (%s)'
       % (state(bus, other_id), state(bus, mid)))

    # --login: started only when something was left running and Start at login is on
    call(bus, 'Quit')
    spin(gone, 15)
    env = dict(os.environ, **daemon_env('getter'))
    settings.set_boolean('start-at-login', False)
    subprocess.run([DAEMON, '--login'], env=env, timeout=30)
    ok(spin(gone, 1), '--login with Start at login off: not started')
    settings.set_boolean('start-at-login', True)
    subprocess.run([DAEMON, '--login'], env=env, timeout=30)
    ok(spin(lambda: not gone(), 10), '--login: started, something was left seeding')

    # Remove with the data
    call(bus, 'Remove', GLib.Variant('(asb)', ([mid], True)))
    ok(spin(lambda: not os.path.exists(os.path.join(down2, 'Test set')), 15), 'Remove with the data: the files go')
    ok(listed(bus, mid) is None, 'Remove: out of the list')
    call(bus, 'Quit')
    spin(gone, 15)
    call(seeder_bus, 'Quit')


def cleanup():
    for p in reversed(procs):
        if p.poll() is None:
            p.send_signal(signal.SIGTERM)
            try:
                p.wait(10)
            except subprocess.TimeoutExpired:
                p.kill()


if __name__ == '__main__':
    print('TAP version 14', flush=True)
    try:
        main()
    except Exception as e:  # a call that failed: one failure, with what it said
        import traceback
        traceback.print_exc()
        ok(False, 'the test ran to its end (%s)' % e)
    finally:
        cleanup()
    print('1..%d' % count[0], flush=True)
    if failures:
        print('# kept for a look: %s' % ROOT, flush=True)
        shutil.rmtree(SOCKS, ignore_errors=True)
        sys.exit(1)
    shutil.rmtree(ROOT, ignore_errors=True)
    shutil.rmtree(SOCKS, ignore_errors=True)
