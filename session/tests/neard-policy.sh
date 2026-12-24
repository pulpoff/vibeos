#!/bin/sh
# neard-policy.sh SOURCE_DIR: vibeos-neard.conf on a bus of the test's own, as the system bus has it: the system bus's
# defaults, neard's own policy (this machine's org.neard.conf and org.neard.se.conf, else their default deny), and the
# drop-in with its netdev group as the group the test runs in. The calls the shell's NFC makes (its objects, their
# properties, Powered, the poll loop) are let through, and nothing else is: no tag written, no agent, no push, nothing
# of the secure element. Without the drop-in, none is. A stand-in neard answers (neard-policy.py). Skipped (77) as
# root, which neard's own policy lets do anything, and without dbus-daemon or python3's GObject bindings.
set -u
src=$1
here=$(cd "$(dirname "$0")" && pwd)
[ "$(id -u)" != 0 ] || { echo "skipped: as root"; exit 77; }
command -v dbus-daemon > /dev/null || { echo "skipped: no dbus-daemon"; exit 77; }
python3 -I -c 'import gi; gi.require_version("Gio", "2.0"); from gi.repository import Gio' 2> /dev/null ||
	{ echo "skipped: no python3-gi"; exit 77; }
t=$(mktemp -d)
pid=
trap '[ -z "$pid" ] || kill "$pid" 2> /dev/null; rm -rf "${t:?}"' EXIT
group=$(id -gn)
me=$(id -un)
fail=0

for f in org.neard.conf org.neard.se.conf; do
	if [ -f "/usr/share/dbus-1/system.d/$f" ]; then
		cp "/usr/share/dbus-1/system.d/$f" "$t/$f"
	else
		name=${f%.conf}
		printf '<busconfig><policy context="default"><deny send_destination="%s"/></policy></busconfig>\n' \
			"$name" > "$t/$f"
	fi
done
sed "s/group=\"netdev\"/group=\"$group\"/" "$src/vibeos-neard.conf" > "$t/vibeos-neard.conf"

# $1: with or without the drop-in
run() {
	cat > "$t/bus.conf" <<CONF
<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-BUS Bus Configuration 1.0//EN"
 "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig>
  <listen>unix:path=$t/bus</listen>
  <auth>EXTERNAL</auth>
  <policy context="default">
    <allow user="*"/>
    <deny own="*"/>
    <deny send_type="method_call"/>
    <allow send_type="signal"/>
    <allow send_requested_reply="true" send_type="method_return"/>
    <allow send_requested_reply="true" send_type="error"/>
    <allow receive_type="method_call"/>
    <allow receive_type="method_return"/>
    <allow receive_type="error"/>
    <allow receive_type="signal"/>
    <allow send_destination="org.freedesktop.DBus" send_interface="org.freedesktop.DBus"/>
  </policy>
  <!-- the stand-in's names, which on a phone only root may own -->
  <policy user="$me">
    <allow own="org.neard"/>
    <allow own="org.neard.se"/>
  </policy>
  <include>$t/org.neard.conf</include>
  <include>$t/org.neard.se.conf</include>
  $([ "$1" = with ] && echo "<include>$t/vibeos-neard.conf</include>")
</busconfig>
CONF
	rm -f "$t/bus"
	dbus-daemon --config-file="$t/bus.conf" --nofork --nopidfile > "$t/daemon.log" 2>&1 &
	pid=$!
	for _ in $(seq 50); do [ -S "$t/bus" ] && break; sleep 0.1; done
	python3 -I "$here/neard-policy.py" serve "unix:path=$t/bus" org.neard > "$t/neard.log" 2>&1 &
	neard=$!
	python3 -I "$here/neard-policy.py" serve "unix:path=$t/bus" org.neard.se > "$t/seeld.log" 2>&1 &
	seeld=$!
	for _ in $(seq 50); do
		grep -q ready "$t/neard.log" 2> /dev/null && grep -q ready "$t/seeld.log" 2> /dev/null && break
		sleep 0.1
	done
	python3 -I "$here/neard-policy.py" check "unix:path=$t/bus" $([ "$1" = with ] || echo --bare) || fail=1
	kill "$neard" "$seeld" "$pid" 2> /dev/null
	wait "$neard" "$seeld" "$pid" 2> /dev/null
	pid=
}
run with
run without
[ $fail = 0 ] && echo "all passed" || { cat "$t/neard.log" "$t/seeld.log"; echo FAILED; }
exit $fail
