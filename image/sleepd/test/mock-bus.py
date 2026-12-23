#!/usr/bin/python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 pulpoff <pashkovsky@gmail.com>
"""mock-bus.py system|session: the D-Bus services sleepd talks to, for sleepd-test.sh (on that test's private buses).

system:  org.freedesktop.login1 (seat0's active session c1 of this uid, no inhibitors, PrepareForShutdown) and
         org.freedesktop.systemd1 (SystemState "running").
session: org.gnome.ScreenSaver (GetActive; SetActive b, which the test calls, says ActiveChanged),
         org.gnome.SessionManager (IsInhibited: false) and vibeos.Shell's AodShowing: "true" or "false" as the file
         MOCK_AOD_SHOWING holds, and with no such file not a boolean, which sleepd takes as no answer."""
import os
import sys

from gi.repository import Gio, GLib

LOGIN = """<node>
<interface name='org.freedesktop.login1.Manager'>
  <method name='ListInhibitors'><arg type='a(ssssuu)' direction='out'/></method>
  <signal name='PrepareForShutdown'><arg type='b'/></signal>
</interface></node>"""
SEAT = """<node><interface name='org.freedesktop.login1.Seat'>
  <property name='ActiveSession' type='(so)' access='read'/></interface></node>"""
SESSION = """<node><interface name='org.freedesktop.login1.Session'>
  <property name='User' type='(uo)' access='read'/></interface></node>"""
SYSTEMD = """<node><interface name='org.freedesktop.systemd1.Manager'>
  <property name='SystemState' type='s' access='read'/></interface></node>"""
SCREENSAVER = """<node><interface name='org.gnome.ScreenSaver'>
  <method name='GetActive'><arg type='b' direction='out'/></method>
  <method name='SetActive'><arg type='b' direction='in'/></method>
  <signal name='ActiveChanged'><arg type='b'/></signal></interface></node>"""
SHELL = """<node><interface name='vibeos.Shell'>
  <property name='AodShowing' type='b' access='read'/></interface></node>"""
SM = """<node><interface name='org.gnome.SessionManager'>
  <method name='IsInhibited'><arg type='u' direction='in'/><arg type='b' direction='out'/></method>
  </interface></node>"""

active = False


def export(conn, path, xml, method=None, prop=None):
    info = Gio.DBusNodeInfo.new_for_xml(xml).interfaces[0]

    def call(c, sender, p, iface, name, params, inv):
        method(c, name, params, inv)

    def get(c, sender, p, iface, name):
        return prop(name)
    conn.register_object(path, info, call if method else None, get if prop else None, None)


def system(conn):
    uid = os.getuid()

    def login(c, name, params, inv):
        inv.return_value(GLib.Variant('(a(ssssuu))', ([],)))
    export(conn, '/org/freedesktop/login1', LOGIN, method=login)
    export(conn, '/org/freedesktop/login1/seat/seat0', SEAT,
           prop=lambda n: GLib.Variant('(so)', ('c1', '/org/freedesktop/login1/session/c1')))
    export(conn, '/org/freedesktop/login1/session/c1', SESSION,
           prop=lambda n: GLib.Variant('(uo)', (uid, '/org/freedesktop/login1/user/_%d' % uid)))
    export(conn, '/org/freedesktop/systemd1', SYSTEMD, prop=lambda n: GLib.Variant('s', 'running'))
    return ['org.freedesktop.login1', 'org.freedesktop.systemd1']


def session(conn):
    def ss(c, name, params, inv):
        global active
        if name == 'GetActive':
            inv.return_value(GLib.Variant('(b)', (active,)))
            return
        active = params.unpack()[0]
        inv.return_value(None)
        c.emit_signal(None, '/org/gnome/ScreenSaver', 'org.gnome.ScreenSaver', 'ActiveChanged',
                      GLib.Variant('(b)', (active,)))

    def sm(c, name, params, inv):
        inv.return_value(GLib.Variant('(b)', (False,)))
    def aod(name):
        try:
            with open(os.environ.get('MOCK_AOD_SHOWING', '')) as f:
                return GLib.Variant('b', f.read().strip() == 'true')
        except OSError:
            return GLib.Variant('s', 'no answer')
    export(conn, '/org/gnome/ScreenSaver', SCREENSAVER, method=ss)
    export(conn, '/org/gnome/SessionManager', SM, method=sm)
    export(conn, '/vibeos/Shell', SHELL, prop=aod)
    return ['org.gnome.ScreenSaver', 'org.gnome.SessionManager', 'vibeos.Shell']


def main():
    which = sys.argv[1]
    conn = Gio.bus_get_sync(Gio.BusType.SYSTEM if which == 'system' else Gio.BusType.SESSION, None)
    names = (system if which == 'system' else session)(conn)
    for n in names:
        conn.call_sync('org.freedesktop.DBus', '/org/freedesktop/DBus', 'org.freedesktop.DBus', 'RequestName',
                       GLib.Variant('(su)', (n, 4)), None, Gio.DBusCallFlags.NONE, -1, None)
    print('mock %s bus up' % which, flush=True)
    GLib.MainLoop().run()


main()
