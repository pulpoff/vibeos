#!/bin/sh
# wired.sh TEST STANDIN: a test against NetworkManager (test-wired: ns-wired; test-apn-nm: ns-apn) with the stand-in
# NetworkManager (standin.py nm) on a D-Bus of the test's own, named to the test as its system bus. Nothing of the
# machine's NetworkManager or system bus is touched. Without dbus-daemon, gdbus or python3-gi the test is skipped (77).
set -u
TEST=$1
STANDIN=$2
NAME=$(basename "$TEST")
skip () {
	echo "$NAME: skipped: $*"
	exit 77
}
command -v dbus-daemon > /dev/null || skip "no dbus-daemon"
command -v gdbus > /dev/null || skip "no gdbus"
python3 -I -c 'from gi.repository import Gio' 2> /dev/null || skip "no python3-gi"

T=$(mktemp -d "${TMPDIR:-/tmp}/ns-$NAME.XXXXXX") && [ -d "$T" ] || { echo "$NAME: no directory of its own"; exit 1; }
PIDS=
trap 'for p in $PIDS; do kill "$p" 2> /dev/null || true; done; rm -rf -- "${T:?}"' EXIT
cat > "$T/bus.conf" << EOF
<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN"
 "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig>
  <type>session</type>
  <listen>unix:path=$T/bus</listen>
  <policy context="default">
    <allow send_destination="*" eavesdrop="true"/>
    <allow eavesdrop="true"/>
    <allow own="*"/>
  </policy>
</busconfig>
EOF
dbus-daemon --config-file="$T/bus.conf" --nofork --nopidfile > "$T/bus.log" 2>&1 &
PIDS="$PIDS $!"
for _ in $(seq 100); do [ -S "$T/bus" ] && break; sleep 0.1; done
ADDRESS=unix:path=$T/bus
python3 -I "$STANDIN" "$ADDRESS" nm > "$T/standin.log" 2>&1 &
PIDS="$PIDS $!"
gdbus wait --address "$ADDRESS" --timeout 120 org.freedesktop.NetworkManager ||
	{ echo "$NAME: the stand-in did not start"; cat "$T/standin.log"; exit 1; }
DBUS_SYSTEM_BUS_ADDRESS=$ADDRESS DBUS_SESSION_BUS_ADDRESS=$ADDRESS "$TEST"
STATUS=$?
[ $STATUS = 0 ] || { echo "the stand-in's log:"; cat "$T/standin.log"; }
exit $STATUS
