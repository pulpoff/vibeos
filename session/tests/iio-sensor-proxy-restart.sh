#!/bin/sh
# iio-sensor-proxy-restart.sh SOURCE_DIR: the iio-sensor-proxy drop-in (systemd-system/iio-sensor-proxy.service.d/
# 40-vibeos.conf) on services of the user's own systemd that die as the Xiaomi Pad 5's iio-sensor-proxy did (SIGSEGV,
# 2026-12-19): with the drop-in's settings one that dies once is started again within a few seconds and runs; one
# that dies at every start is started StartLimitBurst times and then left stopped (start request repeated too
# quickly); without them (Debian's unit alone) the one that dies once stays dead; and the drop-in is read before the
# devices' own. Transient units (systemd-run --user), stopped and forgotten after; no core dumps (LimitCORE=0). Skipped
# (77) without a running systemd user manager (a package build), after the drop-in's order is checked.
set -u
src=$1
conf=$src/systemd-system/iio-sensor-proxy.service.d/40-vibeos.conf
[ -r "$conf" ] || { echo "FAIL: no $conf"; exit 1; }
# read before the devices' own drop-ins (systemd takes them in the C order of their names, the last setting winning),
# so theirs keep the last word: the OnePlus 6T's restarts it after a clean exit (Restart=on-success)
name=${conf##*/}
for d in 50-fajita-wait-dsp.conf 50-nabu-wait-accel.conf; do
	[ "$(printf '%s\n%s\n' "$d" "$name" | LC_ALL=C sort | head -n 1)" = "$name" ] ||
		{ echo "FAIL: $name is read after the device's $d, and would override it"; exit 1; }
done
command -v systemd-run > /dev/null || { echo "skipped: no systemd-run"; exit 77; }
state=$(systemctl --user is-system-running 2> /dev/null)
case $state in
running|degraded) ;;
*) echo "skipped: no systemd user manager here (${state:-none})"; exit 77 ;;
esac
t=$(mktemp -d)
units=
cleanup() {
	for u in $units; do
		systemctl --user stop "$u" > /dev/null 2>&1
		systemctl --user reset-failed "$u" > /dev/null 2>&1
	done
	rm -rf "$t"
}
trap cleanup EXIT
fail=0

# the drop-in's settings, as systemd-run properties (its [Unit] and [Service] lines alike)
props=$(sed -n 's/^\(Restart\|RestartSec\|StartLimitIntervalSec\|StartLimitBurst\)=\(.*\)$/-p \1=\2/p' "$conf")
for k in Restart RestartSec StartLimitIntervalSec StartLimitBurst; do
	printf '%s\n' "$props" | grep -q -- "-p $k=" || { echo "FAIL: the drop-in sets no $k"; fail=1; }
done
grep -q '^Restart=\(on-failure\|on-abnormal\|always\)$' "$conf" ||
	{ echo "FAIL: Restart= does not cover a crash"; fail=1; }
burst=$(sed -n 's/^StartLimitBurst=\([0-9][0-9]*\)$/\1/p' "$conf")
echo "the drop-in: $(printf '%s ' $props)"

# the service: dies of SIGSEGV at its first start (or at every start with "always"), else runs. A script of its own:
# systemd-run expands $ in a command line itself
cat > "$t/service.sh" <<'EOF2'
if [ "$2" = once ] && [ -e "$1" ]; then
	exec sleep 120
fi
touch "$1"
kill -SEGV $$
EOF2
n=0
run() {	# once|always [PROPERTIES...]
	n=$((n + 1))
	unit=vibeos-test-iio-restart-$$-$n
	units="$units $unit"
	mode=$1
	shift
	systemd-run --user --quiet --unit="$unit" -p LimitCORE=0 "$@" /bin/sh "$t/service.sh" "$t/$unit" "$mode"
}
show() {	# UNIT PROPERTY
	systemctl --user show -p "$2" --value "$1"
}
# COND (a shell command) once it holds, within SECONDS
wait_for() {
	i=0
	while [ "$i" -lt $(($2 * 10)) ]; do
		eval "$1" && return 0
		sleep 0.1
		i=$((i + 1))
	done
	return 1
}

# shellcheck disable=SC2086
run once $props
u=$unit
if wait_for '[ "$(show $u NRestarts)" -ge 1 ] && [ "$(show $u SubState)" = running ]' 10; then
	echo "ok: with the drop-in, a SIGSEGV: started again ($(show $u NRestarts) restart), running"
else
	echo "FAIL: with the drop-in, a SIGSEGV: $(show $u ActiveState)/$(show $u SubState), $(show $u NRestarts) restarts," \
		"result $(show $u Result)"
	fail=1
fi
journalctl --user -u "$u" -q --no-pager 2> /dev/null | grep -q 'status=11/SEGV' ||
	echo "(the user journal does not show the SIGSEGV; the restart count above is the check)"

# StartLimitBurst starts in the interval, then left stopped ("Start request repeated too quickly")
# shellcheck disable=SC2086
run always $props
u=$unit
if wait_for '[ "$(show $u ActiveState)" = failed ]' $((burst * 2 + 10)); then
	restarts=$(show $u NRestarts)
	sleep 2
	if [ "$restarts" -le "$burst" ] && [ "$(show $u ActiveState)" = failed ] &&
		[ "$(show $u NRestarts)" = "$restarts" ]; then
		echo "ok: with the drop-in, a SIGSEGV at every start: left stopped after $restarts restarts"
	else
		echo "FAIL: with the drop-in, dying at every start: $(show $u NRestarts) restarts (StartLimitBurst $burst)," \
			"$(show $u ActiveState)"
		fail=1
	fi
else
	echo "FAIL: with the drop-in, dying at every start: still $(show $u ActiveState) after $((burst * 2 + 10)) s," \
		"$(show $u NRestarts) restarts"
	fail=1
fi

# Debian's unit alone: no Restart=
run once
u=$unit
sleep 3
if [ "$(show $u NRestarts)" = 0 ] && [ "$(show $u ActiveState)" != active ]; then
	echo "ok: without it, a SIGSEGV: not started again ($(show $u ActiveState), result $(show $u Result))"
else
	echo "FAIL: without the drop-in the test's service was started again: it shows nothing of the drop-in"
	fail=1
fi
exit $fail
