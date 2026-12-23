#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 pulpoff <pashkovsky@gmail.com>
#
# s10e-airplane-test.sh: on the desk, s10e/s10e-airplane against a stand-in NetworkManager on a private bus (as the
# system bus: DBUS_SYSTEM_BUS_ADDRESS) and a FIFO standing in for exynos-cpd's:
#   - WwanEnabled false at the start: RADIO_OFF made and "radio off" on the FIFO; true: neither
#   - each change after: "radio off" / "radio on" once, RADIO_OFF made / removed
#   - NetworkManager gone and back with WwanEnabled false: read again, nothing sent twice; a change after is followed
#   - no reader on the FIFO (exynos-cpd not there): RADIO_OFF still made, the line says so
# Prints one line per check and "all passed" or the failures; exit 0 when all passed. Needs dbus-daemon, busctl,
# gdbus and python3 with gi (Gio).
set -u
H=$(cd "$(dirname "$0")/.." && pwd)
for c in dbus-daemon busctl gdbus python3; do
	command -v $c > /dev/null || { echo "skip: no $c"; exit 77; }
done
python3 -c 'import gi; gi.require_version("Gio", "2.0")' 2> /dev/null || { echo "skip: no python3-gi"; exit 77; }
T=$(mktemp -d)
PIDS=
cleanup() { for p in $PIDS; do pkill -P "$p" 2> /dev/null; kill "$p" 2> /dev/null; done; wait 2> /dev/null; rm -rf "$T"; }
trap cleanup EXIT
fails=0
check() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; fails=$((fails + 1)); fi; }
# wait_for SECONDS CMD: CMD true within SECONDS
wait_for() { n=$(($1 * 10)); while [ $n -gt 0 ]; do eval "$2" && return 0; sleep 0.1; n=$((n - 1)); done; return 1; }

printf '%s\n' '<busconfig><type>system</type>' "<listen>unix:path=$T/bus</listen><auth>EXTERNAL</auth>" \
	'<policy context="default"><allow send_destination="*" eavesdrop="true"/><allow eavesdrop="true"/><allow own="*"/></policy>' \
	'</busconfig>' > "$T/bus.conf"
dbus-daemon --config-file="$T/bus.conf" --nofork --nopidfile > "$T/bus.log" 2>&1 &
PIDS="$PIDS $!"
export DBUS_SYSTEM_BUS_ADDRESS="unix:path=$T/bus"
wait_for 5 '[ -S "$T/bus" ]' || { echo "FAIL the private bus"; cat "$T/bus.log"; exit 1; }

# a NetworkManager with WwanEnabled only: its value from argv[1], changed by writing true/false to argv[2] (polled),
# PropertiesChanged on each change, as NetworkManager sends it
printf '%s\n' \
	'import sys' \
	'from gi.repository import Gio, GLib' \
	'XML = """<node><interface name="org.freedesktop.NetworkManager">' \
	'<property name="WwanEnabled" type="b" access="read"/></interface></node>"""' \
	'state = {"on": sys.argv[1] == "true", "seen": None}' \
	'bus = Gio.bus_get_sync(Gio.BusType.SYSTEM)' \
	'node = Gio.DBusNodeInfo.new_for_xml(XML)' \
	'bus.register_object("/org/freedesktop/NetworkManager", node.interfaces[0], None,' \
	'                    lambda *a: GLib.Variant("b", state["on"]), None)' \
	'def poll():' \
	'    try:' \
	'        v = open(sys.argv[2]).read().strip()' \
	'    except OSError:' \
	'        return True' \
	'    if v != state["seen"]:' \
	'        state["seen"] = v' \
	'        on = v == "true"' \
	'        if on != state["on"]:' \
	'            state["on"] = on' \
	'            bus.emit_signal(None, "/org/freedesktop/NetworkManager", "org.freedesktop.DBus.Properties",' \
	'                            "PropertiesChanged", GLib.Variant("(sa{sv}as)", ("org.freedesktop.NetworkManager",' \
	'                            {"WwanEnabled": GLib.Variant("b", on)}, [])))' \
	'    return True' \
	'GLib.timeout_add(50, poll)' \
	'Gio.bus_own_name_on_connection(bus, "org.freedesktop.NetworkManager", 0, None, None)' \
	'GLib.MainLoop().run()' > "$T/nm.py"
NMQ='busctl get-property org.freedesktop.NetworkManager /org/freedesktop/NetworkManager org.freedesktop.NetworkManager WwanEnabled > /dev/null 2>&1'
nm() {
	echo "$2" > "$T/wwan"
	python3 -I "$T/nm.py" "$1" "$T/wwan" > "$T/nm.log" 2>&1 &
	NM=$!; PIDS="$PIDS $NM"
	wait_for 5 "$NMQ" || echo "FAIL the stand-in NetworkManager: $(cat "$T/nm.log")"
}
# the FIFO's reader (exynos-cpd's part): each line it gets, appended to got. One process: opened read-write, the
# FIFO never ends for it
reader() { cat 0<> "$T/cmd" >> "$T/got" & RD=$!; PIDS="$PIDS $RD"; }
watcher() {
	S10E_AIRPLANE_FIFO="$T/cmd" S10E_AIRPLANE_FLAG="$T/radio-off" sh "$H/s10e/s10e-airplane" > "$T/out" 2>&1 &
	W=$!; PIDS="$PIDS $W"
}
stop() { pkill -P "$1" 2> /dev/null; kill "$1" 2> /dev/null; wait "$1" 2> /dev/null; }
got() { tr '\n' '|' < "$T/got" 2> /dev/null; }
is() { [ "$(got)" = "$1" ]; }

mkfifo "$T/cmd"; : > "$T/got"; reader
nm false false; watcher
check 'WwanEnabled false at the start: "radio off", RADIO_OFF made' 'wait_for 5 "is \"radio off|\"" && [ -e "$T/radio-off" ]'
check '  and its journal line' 'grep -q "^airplane mode on: the CP.s radio off$" "$T/out"'
echo true > "$T/wwan"
check 'WwanEnabled true: "radio on", RADIO_OFF removed' 'wait_for 5 "is \"radio off|radio on|\"" && [ ! -e "$T/radio-off" ]'
echo false > "$T/wwan"
check 'false again: "radio off", RADIO_OFF made' 'wait_for 5 "is \"radio off|radio on|radio off|\"" && [ -e "$T/radio-off" ]'
sleep 1
check 'nothing more meanwhile' 'is "radio off|radio on|radio off|"'
stop "$NM"; sleep 0.5; nm false false
sleep 1.5
check 'NetworkManager gone and back, still false: nothing sent twice' 'is "radio off|radio on|radio off|" && [ -e "$T/radio-off" ]'
echo true > "$T/wwan"
check '  and a change after it is followed' 'wait_for 5 "is \"radio off|radio on|radio off|radio on|\""'
stop "$W"; stop "$NM"; stop "$RD"; rm -f "$T/radio-off"

: > "$T/got"; reader
nm true true; watcher
sleep 1.5
check 'WwanEnabled true at the start: nothing sent, no RADIO_OFF' 'is "" && [ ! -e "$T/radio-off" ]'
stop "$W"; stop "$RD"

# no reader on the FIFO: exynos-cpd not there
echo false > "$T/wwan"; sleep 0.3; watcher
check 'no exynos-cpd: RADIO_OFF made all the same, and said so' 'wait_for 8 "grep -q \"exynos-cpd is not there; it reads $T/radio-off when it starts\" \"$T/out\"" && [ -e "$T/radio-off" ]'
stop "$W"; stop "$NM"
[ $fails = 0 ] && echo "all passed" || echo "$fails FAILED"
exit $fails
