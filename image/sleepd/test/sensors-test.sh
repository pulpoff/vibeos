#!/bin/sh
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
# Copyright (c) 2026 pulpoff <pashkovsky@gmail.com>
#
# sensors-test.sh [DIR]: s10e-sensors on the desk, against a fake /sys and /run (S10E_SENSORS_ROOT), a fake kernel
# that binds and unbinds the hub, and fake busctl and systemctl for iio-sensor-proxy. Nothing of the desk's is
# touched. Prints one line per check and "all passed" or the failures; exit 0 when all passed.
set -u
S=$(cd "$(dirname "$0")/.." && pwd)
T=${1:-$(mktemp -d)}
R=$T/root
F=$T/fake
rm -rf "$R" "$F"
mkdir -p "$R/sys/bus/spi/drivers/bcm4775-shub" "$R/sys/bus/iio/devices" "$R/run" "$F/bin" "$F/props"
: > "$R/sys/bus/spi/drivers/bcm4775-shub/bind"; : > "$R/sys/bus/spi/drivers/bcm4775-shub/unbind"
: > "$R/run/s10e-minimal"
fails=0
check() {
	what=$1; shift
	if "$@"; then echo "ok   $what"; else echo "FAIL $what"; fails=$((fails + 1)); fi
}
out() { grep -q "$1" "$T/out"; }

# iio-sensor-proxy: systemctl is-active / restart, busctl get-property from $F
cat > "$F/bin/systemctl" <<EOF
#!/bin/sh
case "\$1" in
is-active) [ -e $F/proxy-active ] ;;
restart) echo restart >> $F/restarts; [ -e $F/proxy-never ] || touch $F/proxy-active ;;
*) exit 1 ;;
esac
EOF
cat > "$F/bin/busctl" <<EOF
#!/bin/sh
# busctl --system get-property SERVICE OBJECT INTERFACE PROPERTY
[ -e $F/proxy-active ] || exit 1
v=\$(cat "$F/props/\$6" 2>/dev/null) || exit 1
echo "\$v"
EOF
chmod 755 "$F/bin/systemctl" "$F/bin/busctl"
props_all() {
	for p in HasAccelerometer HasAmbientLight HasProximity HasCompass; do echo "b true" > "$F/props/$p"; done
	echo 's "normal"' > "$F/props/AccelerometerOrientation"; echo "d 85.000000" > "$F/props/LightLevel"
	echo "b false" > "$F/props/ProximityNear"
}

# the hub's IIO devices, as the driver makes them (accel live: x moves)
mkdevs() {
	i=0
	for s in accel light prox compass; do
		if [ -e "$F/no-$s" ]; then i=$((i + 1)); continue; fi
		d=$R/sys/bus/iio/devices/iio:device$i
		mkdir -p "$d"
		echo "bcm4775-$s" > "$d/name"
		i=$((i + 1))
	done
	d=$R/sys/bus/iio/devices
	[ ! -d "$d/iio:device0" ] || { echo -12 > "$d/iio:device0/in_accel_x_raw"; echo 40 > "$d/iio:device0/in_accel_y_raw"
		echo 4101 > "$d/iio:device0/in_accel_z_raw"; }
	[ ! -d "$d/iio:device1" ] || echo 87 > "$d/iio:device1/in_illuminance_input"
	[ ! -d "$d/iio:device2" ] || { echo 0 > "$d/iio:device2/in_proximity_raw"; echo 412 > "$d/iio:device2/in_proximity1_adc_raw"; }
	[ ! -d "$d/iio:device3" ] || echo 213000 > "$d/iio:device3/in_rot_from_north_magnetic_tilt_comp_raw"
}
rmdevs() { rm -rf "$R/sys/bus/iio/devices/"iio:device*; }

# the fake kernel: a write of spi1.0 to bind/unbind binds/unbinds the hub (its devices come 0.2 s later); the
# accelerometer's x moves by 1 every 0.1 s unless $F/accel-stuck
kernel() {
	n=0
	while [ ! -e "$F/stop" ]; do
		b=$R/sys/bus/spi/drivers/bcm4775-shub
		if [ "$(cat "$b/unbind")" = spi1.0 ]; then
			: > "$b/unbind"; rm -rf "$b/spi1.0"; rmdevs; echo unbind >> "$F/hub-log"
		fi
		if [ "$(cat "$b/bind")" = spi1.0 ]; then
			: > "$b/bind"; mkdir -p "$b/spi1.0"; echo bind >> "$F/hub-log"
			(sleep 0.2; mkdevs) &
		fi
		x=$R/sys/bus/iio/devices/iio:device0/in_accel_x_raw
		if [ -e "$x" ] && [ ! -e "$F/accel-stuck" ]; then
			n=$((n + 1)); echo "-$((12 + n % 7))" > "$x" 2>/dev/null
		fi
		sleep 0.1
	done
}
kernel &
KP=$!
trap 'touch "$F/stop"; wait $KP 2>/dev/null' EXIT

run() { PATH=$F/bin:$PATH S10E_SENSORS_ROOT=$R S10E_SENSORS_WAIT=${WAIT:-3} "$S/s10e-sensors" "$@" > "$T/out" 2>&1; }
reset() {
	rm -rf "$R/sys/bus/spi/drivers/bcm4775-shub/spi1.0" "$F/proxy-active" "$F/proxy-never" "$F/accel-stuck" \
		"$F/restarts" "$F/hub-log" "$F"/no-*
	rmdevs; : > "$R/run/s10e-minimal"; props_all
}

echo "-- 1: the screen on, the hub bound by s10e-minimal 0.5 s later, iio-sensor-proxy 0.6 s after that"
reset
echo shub > "$R/run/s10e-minimal"
(sleep 0.5; echo spi1.0 > "$R/sys/bus/spi/drivers/bcm4775-shub/bind"; : > "$R/run/s10e-minimal"; sleep 0.8; touch "$F/proxy-active") &
run screen-on; st=$?
cat "$T/out"
check "exit 0" [ $st = 0 ]
check "back in ~1.3 s, with the hub's, iio's and SensorProxy's times" out "^s10e-sensors: back in 1\.[0-9] s (hub 0\.[5-9], iio 0\.[6-9], SensorProxy 1\.[0-9])"
check "each sensor read, negative numbers and all, the accelerometer live" \
	out "accel -[0-9]*,40,4101 -> -[0-9]*,40,4101 (live), light 87 lux, prox far (adc 412), compass 213000"
check "SensorProxy's values" out "SensorProxy: orientation normal, light 85.000000, near false"
check "no repair" sh -c "[ ! -e $F/restarts ] && [ \"\$(cat $F/hub-log)\" = bind ]"

echo "-- 2: the light sensor's device never comes: FAIL, then the repair brings it"
reset
touch "$F/no-light" "$F/proxy-active"
echo "b false" > "$F/props/HasAmbientLight"
echo spi1.0 > "$R/sys/bus/spi/drivers/bcm4775-shub/bind"
(sleep 3.5; rm -f "$F/no-light"; props_all) &
run screen-on; st=$?
cat "$T/out"
check "exit 0 after the repair" [ $st = 0 ]
check "FAIL with what is missing" out "^s10e-sensors: FAIL: not all back after 3 s: no IIO device for: light, SensorProxy without: HasAmbientLight; hub at 0\.[0-9] s"
check "the hub unbound and bound again, iio-sensor-proxy restarted" \
	sh -c "[ \"\$(tr '\n' ' ' < $F/hub-log)\" = 'bind unbind bind ' ] && [ \"\$(cat $F/restarts)\" = restart ]"
check "after the repair: back" out "^s10e-sensors: after the repair: back in [0-9.]* s"

echo "-- 3: a stuck accelerometer: FAIL, repaired, still stuck: FAIL after the repair, exit 1"
reset
touch "$F/accel-stuck" "$F/proxy-active"
echo spi1.0 > "$R/sys/bus/spi/drivers/bcm4775-shub/bind"
run screen-on; st=$?
cat "$T/out"
check "exit 1" [ $st = 1 ]
check "FAIL: not all read, STUCK" out "^s10e-sensors: FAIL: all there in .*(STUCK: the same three times)"
check "FAIL after the repair too" out "^s10e-sensors: after the repair: FAIL: back, but not all read"

echo "-- 4: the screen goes off again before the hub is back: no FAIL, no repair"
reset
echo shub > "$R/run/s10e-minimal"
(sleep 0.3; : > "$R/run/s10e-minimal"; sleep 0.5; echo shub > "$R/run/s10e-minimal") &
run screen-on; st=$?
cat "$T/out"
check "exit 0, said so" sh -c "[ $st = 0 ] && grep -q '^s10e-sensors: the screen went off again after [0-9.]* s, before all were back: the hub (spi1.0 unbound)' $T/out"
check "nothing bound, nothing restarted" sh -c "[ ! -e $F/hub-log ] && [ ! -e $F/restarts ]"

echo "-- 5: iio-sensor-proxy does not come back even after the restart: FAIL after the repair, exit 1"
reset
touch "$F/proxy-never"
echo spi1.0 > "$R/sys/bus/spi/drivers/bcm4775-shub/bind"
run screen-on; st=$?
cat "$T/out"
check "exit 1, iio-sensor-proxy named" sh -c "[ $st = 1 ] && grep -q '^s10e-sensors: FAIL after the repair: still missing after 3 s: SensorProxy without: iio-sensor-proxy (not running)' $T/out"

echo "-- 6: a repair while s10e-minimal holds its lock for longer: waits for it"
reset
touch "$F/no-compass" "$F/proxy-active"
echo spi1.0 > "$R/sys/bus/spi/drivers/bcm4775-shub/bind"
(sleep 2; rm -f "$F/no-compass"; flock "$R/run/s10e-minimal.lock" sleep 3) &
run screen-on; st=$?
cat "$T/out"
check "repaired after the lock was free" sh -c "[ $st = 0 ] && grep -q '^s10e-sensors: after the repair: back' $T/out"

echo "-- 7: status"
reset
touch "$F/proxy-active"
echo spi1.0 > "$R/sys/bus/spi/drivers/bcm4775-shub/bind"; sleep 0.6
run status; st=$?
check "all there: exit 0" sh -c "[ $st = 0 ] && grep -q '^all there; accel' $T/out"
echo spi1.0 > "$R/sys/bus/spi/drivers/bcm4775-shub/unbind"; sleep 0.3
run status; st=$?
check "the hub unbound: exit 1, said" sh -c "[ $st = 1 ] && grep -q '^missing: the hub (spi1.0 unbound), no IIO device for: accel light prox compass' $T/out"

echo
if [ $fails = 0 ]; then echo "all passed ($T)"; else echo "$fails FAILED ($T)"; fi
[ $fails = 0 ]
