# neard-policy.py serve ADDRESS NAME | check ADDRESS [--bare]: the two sides of neard-policy.sh. serve: a stand-in for
# neard (org.neard) or seeld (org.neard.se), each its own process as on a phone (the bus matches a send_destination
# against every name the receiving connection owns), answering every method call with an empty reply: a call the bus
# lets through comes back, one it refuses comes back AccessDenied. check: the calls the shell makes are let through
# and the others refused (--bare: without vibeos-neard.conf, all refused).
import sys

import gi
gi.require_version('Gio', '2.0')
from gi.repository import Gio, GLib  # noqa: E402

mode, address = sys.argv[1], sys.argv[2]
bus = Gio.DBusConnection.new_for_address_sync(
    address, Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION,
    None, None)

if mode == 'serve':
    name = sys.argv[3]

    def answer(conn, msg, incoming):
        if incoming and msg.get_message_type() == Gio.DBusMessageType.METHOD_CALL and msg.get_destination() == name:
            conn.send_message(Gio.DBusMessage.new_method_reply(msg), Gio.DBusSendMessageFlags.NONE)
            return None
        return msg
    bus.add_filter(answer)
    bus.call_sync('org.freedesktop.DBus', '/org/freedesktop/DBus', 'org.freedesktop.DBus', 'RequestName',
                  GLib.Variant('(su)', (name, 4)), None, Gio.DBusCallFlags.NONE, -1, None)
    print('ready', flush=True)
    GLib.MainLoop().run()

ADAPTER = '/org/neard/nfc0'
TAG = '/org/neard/nfc0/tag0'
OK = [
    ('org.neard', '/', 'org.freedesktop.DBus.ObjectManager', 'GetManagedObjects', None),
    ('org.neard', ADAPTER, 'org.freedesktop.DBus.Introspectable', 'Introspect', None),
    ('org.neard', ADAPTER, 'org.freedesktop.DBus.Properties', 'GetAll', ('(s)', ('org.neard.Adapter',))),
    ('org.neard', ADAPTER, 'org.freedesktop.DBus.Properties', 'Set',
     ('(ssv)', ('org.neard.Adapter', 'Powered', GLib.Variant('b', True)))),
    ('org.neard', ADAPTER, 'org.neard.Adapter', 'StartPollLoop', ('(s)', ('Initiator',))),
    ('org.neard', ADAPTER, 'org.neard.Adapter', 'StopPollLoop', None),
]
REFUSED = [
    ('org.neard', TAG, 'org.neard.Tag', 'Write', ('(a{sv})', ({},))),
    ('org.neard', TAG, 'org.neard.Tag', 'Deactivate', None),
    ('org.neard', '/org/neard/nfc0/device0', 'org.neard.Device', 'Push', ('(a{sv})', ({},))),
    ('org.neard', '/org/neard', 'org.neard.AgentManager', 'RegisterNDEFAgent', ('(os)', ('/a', 'Text'))),
    ('org.neard', '/org/neard', 'org.neard.AgentManager', 'RegisterHandoverAgent', ('(os)', ('/a', 'bluetooth'))),
    ('org.neard', '/', 'org.freedesktop.DBus.ObjectManager', 'Other', None),
    ('org.neard', ADAPTER, 'org.neard.Adapter', 'Other', None),
    ('org.neard', ADAPTER, None, 'StartPollLoop', ('(s)', ('Initiator',))),
    ('org.neard.se', '/', 'org.freedesktop.DBus.ObjectManager', 'GetManagedObjects', None),
    ('org.neard.se', '/org/neard/se/eSE0', 'org.neard.se.SecureElement', 'OpenChannel', ('(ay)', (b'\xa0',))),
]


def call(dest, path, iface, member, args):
    msg = Gio.DBusMessage.new_method_call(dest, path, iface, member)
    if args:
        msg.set_body(GLib.Variant(*args))
    reply = bus.send_message_with_reply_sync(msg, Gio.DBusSendMessageFlags.NONE, 5000, None)[0]
    if reply.get_message_type() == Gio.DBusMessageType.ERROR:
        return reply.get_error_name()
    return 'ok'


bare = '--bare' in sys.argv
failures = 0
for case in OK + REFUSED:
    got = call(*case)
    want = 'org.freedesktop.DBus.Error.AccessDenied' if bare or case in REFUSED else 'ok'
    ok = got == want
    failures += not ok
    print('ok:' if ok else 'FAIL:', ('bare: ' if bare else '') + f'{case[0]} {case[2]}.{case[3]}', got)
sys.exit(1 if failures else 0)
