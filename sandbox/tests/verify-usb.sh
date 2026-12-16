#!/bin/bash
# Checks that an app in the sandbox has the USB devices it declares once it is allowed to, and no other USB device,
# with a virtual one on this computer: a virtual host controller with a virtual device on it (dummy_hcd and g_zero,
# "Gadget Zero", 0525:a4a0), a bus of its own, so that no real device is touched. Without the permission it has none;
# with it, the device there at the start is there (its usbfs node, the device's own descriptor read through it), one
# unplugged goes, one plugged in while it runs appears, one it did not declare never does (a vendor's every product
# with "VVVV:*"), not even the virtual bus's root hub; and taking the permission away stops it.
#
#   verify-usb.sh VIBEOS-SANDBOX PROBE
#
# It loads kernel modules, so it runs only when asked to: VIBEOS_TEST_VIRTUAL_USB=1, as root or with
# MODPROBE_AS="sudo -n". It skips (77) without bubblewrap working for this user, udev running, the two modules, or when
# either is loaded already (something else uses them), and unloads them at the end. It runs with a home, runtime
# directory and session bus of its own (the bus has only the permission store).
set -u

VS=${1:?vibeos-sandbox}
PROBE=${2:?probe}
APP=vibeos.test.Usb
MODPROBE_AS=${MODPROBE_AS:-}
VENDOR=0525
PASS=0
FAIL=0

skip () { echo "SKIP  $*"; exit 77; }
[ "${VIBEOS_TEST_VIRTUAL_USB:-}" = 1 ] || skip "loads kernel modules for a virtual USB device: VIBEOS_TEST_VIRTUAL_USB=1 to run it"
command -v bwrap > /dev/null || skip "no bubblewrap"
command -v udevadm > /dev/null && [ -e /run/udev/control ] || skip "no udev running"
command -v dbus-daemon > /dev/null || skip "no dbus-daemon"
[ "$(id -u)" = 0 ] || [ -n "$MODPROBE_AS" ] || skip "loading the modules needs root (MODPROBE_AS=\"sudo -n\")"
MODPROBE=$(command -v modprobe || echo /sbin/modprobe)
for m in dummy_hcd g_zero; do
  [ -d "/sys/module/$m" ] && skip "$m is loaded already"
  $MODPROBE_AS "$MODPROBE" -n "$m" 2> /dev/null || skip "no $m module"
done
grep -qx "$VENDOR" /sys/bus/usb/devices/*/idVendor 2> /dev/null && skip "a device of vendor $VENDOR is plugged in already"
bwrap --unshare-user --ro-bind /usr /usr --symlink usr/lib /lib --symlink usr/lib64 /lib64 --symlink usr/bin /bin \
  true 2> /dev/null || skip "bubblewrap does not run here"
# what the host side binds to Gadget Zero, if it was not there before
USBTEST_BEFORE=$([ -d /sys/module/usbtest ] && echo yes)

T=$(mktemp -d "${TMPDIR:-/tmp}/verify-usb.XXXXXX") || exit 1
: "${T:?}"
mkdir -p "$T/home" "$T/run" "$T/services"
chmod 700 "$T/run"
export HOME="$T/home" XDG_RUNTIME_DIR="$T/run" XDG_DATA_HOME="$T/home/.local/share" XDG_CONFIG_HOME="$T/home/.config" \
  XDG_CACHE_HOME="$T/home/.cache" GSETTINGS_BACKEND=memory NO_AT_BRIDGE=1 GTK_A11Y=none LANG=C.UTF-8
unset WAYLAND_DISPLAY DISPLAY DBUS_SESSION_BUS_ADDRESS

# the session bus: only the permission store
store=$(sed -n 's/^Exec=//p' /usr/share/dbus-1/services/org.freedesktop.impl.portal.PermissionStore.service 2> /dev/null)
[ -n "$store" ] || { rm -rf "${T:?}"; skip "no permission store"; }
printf '[D-BUS Service]\nName=org.freedesktop.impl.portal.PermissionStore\nExec=%s\n' "$store" \
  > "$T/services/org.freedesktop.impl.portal.PermissionStore.service"
cat > "$T/bus.conf" << EOF
<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN"
 "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig>
  <type>session</type>
  <listen>unix:dir=$T/run</listen>
  <servicedir>$T/services</servicedir>
  <policy context="default">
    <allow send_destination="*" eavesdrop="true"/>
    <allow eavesdrop="true"/>
    <allow own="*"/>
  </policy>
</busconfig>
EOF
exec 5< <(dbus-daemon --config-file="$T/bus.conf" --nofork --print-address=1 --print-pid=1 2> "$T/bus.log")
if ! read -r -t 10 DBUS_SESSION_BUS_ADDRESS <&5 || ! read -r -t 10 BUS_PID <&5; then
  echo "FAIL  the session bus did not start: $(cat "$T/bus.log")"
  rm -rf "${T:?}"
  exit 1
fi
export DBUS_SESSION_BUS_ADDRESS

APP_HOME="$XDG_DATA_HOME/vibeos-sandbox/data/$APP"
mkdir -p "$APP_HOME"
chmod 700 "$APP_HOME"
cp "$PROBE" "$APP_HOME/probe"

unload () {
  $MODPROBE_AS "$MODPROBE" -r g_zero 2> /dev/null
  udevadm settle -t 10
}
cleanup () {
  exec 7>&- 8<&- 2> /dev/null
  [ -n "${GAME:-}" ] && kill "$GAME" 2> /dev/null && wait "$GAME" 2> /dev/null
  unload
  $MODPROBE_AS "$MODPROBE" -r dummy_hcd 2> /dev/null
  [ -z "$USBTEST_BEFORE" ] && [ -d /sys/module/usbtest ] && $MODPROBE_AS "$MODPROBE" -r usbtest 2> /dev/null
  kill "$BUS_PID" 2> /dev/null
  rm -rf "${T:?}"
}
trap cleanup EXIT

check () {   # name, what was expected, what came out
  if [ "$2" = "$3" ]; then
    PASS=$((PASS + 1)); printf 'PASS  %-58s %s\n' "$1" "$3"
  else
    FAIL=$((FAIL + 1)); printf 'FAIL  %-58s expected %s, got %s\n' "$1" "$2" "$3"
  fi
}

close_inherited () {
  local f
  for f in /proc/$BASHPID/fd/*; do
    f=${f##*/}
    [ "$f" -gt 2 ] 2> /dev/null && eval "exec $f>&-" 2> /dev/null
  done
}

# the virtual device, as PRODUCT (hex): its node in NODE, its number in RDEV ("189:N")
plug () {
  NODE= RDEV=
  $MODPROBE_AS "$MODPROBE" g_zero "idVendor=0x$VENDOR" "idProduct=0x$1" || return 1
  udevadm settle -t 10
  local d
  for _ in $(seq 50); do
    for d in /sys/devices/platform/dummy_hcd.*/usb*/*-*; do
      [ -e "$d/idProduct" ] && [ "$(cat "$d/idVendor")" = "$VENDOR" ] && [ "$(cat "$d/idProduct")" = "$1" ] || continue
      NODE=/dev/$(udevadm info -q name -p "$d")
      RDEV=$(cat "$d/dev")
      [ -c "$NODE" ] && return 0
    done
    sleep 0.1
  done
  return 1
}
root_hub_rdev () { cat /sys/devices/platform/dummy_hcd.*/usb*/dev 2> /dev/null | head -n 1; }

start_app () {   # vibeos-sandbox run's options…
  rm -f "$APP_HOME/commands" "$T/app.out"
  mkfifo "$APP_HOME/commands" "$T/app.out"
  exec 7<> "$APP_HOME/commands"
  (close_inherited; exec "$VS" run "$@" "$APP" -- "$HOME/probe" "$HOME/commands") > "$T/app.out" 2> "$T/app.err" &
  GAME=$!
  exec 8< "$T/app.out"
}
ask () {
  echo "$1" >&7
  REPLY="(no answer)"
  IFS= read -r -t 20 REPLY <&8
  [ -n "${VERBOSE:-}" ] && echo "      $1 -> $REPLY"
}
stop_app () {
  echo quit >&7
  local status=0
  wait "$GAME" || status=$?
  exec 7>&- 8<&-
  GAME=
  [ "$status" = 0 ] || sed 's/^/      /' "$T/app.err"
  return $status
}

$MODPROBE_AS "$MODPROBE" dummy_hcd || { echo "FAIL  dummy_hcd did not load"; exit 1; }
udevadm settle -t 10
plug a4a0 || { echo "FAIL  no virtual USB device: $(dmesg 2> /dev/null | tail -n 3)"; exit 1; }
NODE1=$NODE RDEV1=$RDEV
HUB=$(root_hub_rdev)
echo "note  the virtual device is $NODE ($RDEV), its bus's root hub $HUB"

echo "== declared, the permission not given"
start_app --usb "$VENDOR:a4a0"
ask "devices 189"
check "no USB device anywhere in /dev" "devices" "$REPLY"
ask "wait $NODE1 absent"
check "the declared device is not there" "wait $NODE1 ok" "$REPLY"
stop_app; check "the app ends as it was told to" 0 $?

"$VS" set "$APP" usb allow || echo "FAIL  vibeos-sandbox set $APP usb allow"
echo "== the permission given, nothing declared"
start_app
ask "devices 189"
check "no USB device anywhere in /dev" "devices" "$REPLY"
stop_app; check "the app ends as it was told to" 0 $?

echo "== the permission given, the device declared and plugged in"
start_app --usb "1D50:6089,$VENDOR:a4a0"
ask "devices 189"
check "of the USB devices, only the declared one (no root hub)" "devices $RDEV1" "$REPLY"
ask "descriptor $NODE1"
check "its node is that device" "descriptor $NODE1 $VENDOR:a4a0" "$REPLY"
echo "== unplugged and plugged in again while it runs"
unload
ask "wait $NODE1 absent"
check "its node goes" "wait $NODE1 ok" "$REPLY"
ask "devices 189"
check "no USB device is left anywhere in /dev" "devices" "$REPLY"
plug a4a0 || echo "FAIL  the virtual device did not come back"
NODE2=$NODE RDEV2=$RDEV
ask "wait $NODE2 present"
check "the device plugged in again appears ($NODE2)" "wait $NODE2 ok" "$REPLY"
ask "descriptor $NODE2"
check "its node is that device" "descriptor $NODE2 $VENDOR:a4a0" "$REPLY"
ask "devices 189"
check "of the USB devices, only it" "devices $RDEV2" "$REPLY"
echo "== another product of the same vendor, not declared, plugged in while it runs"
unload
ask "wait $NODE2 absent"
check "the declared one goes" "wait $NODE2 ok" "$REPLY"
plug a4a1 || echo "FAIL  the other virtual device was not plugged in"
NODE3=$NODE RDEV3=$RDEV
sleep 1
ask "devices 189"
check "the other one does not appear" "devices" "$REPLY"
ask "wait $NODE3 absent"
check "nothing at its name" "wait $NODE3 ok" "$REPLY"
stop_app; check "the app ends as it was told to" 0 $?

echo "== the vendor's every product declared (\"$VENDOR:*\")"
start_app --usb "$VENDOR:*"
ask "devices 189"
check "the other product is there" "devices $RDEV3" "$REPLY"
ask "descriptor $NODE3"
check "its node is that device" "descriptor $NODE3 $VENDOR:a4a1" "$REPLY"
echo "== the permission taken away while it runs"
"$VS" set "$APP" usb deny > /dev/null
for _ in $(seq 100); do kill -0 "$GAME" 2> /dev/null || break; sleep 0.1; done
if kill -0 "$GAME" 2> /dev/null; then
  check "the app is stopped" stopped running
  kill "$GAME"
else
  check "the app is stopped" stopped stopped
fi
wait "$GAME" 2> /dev/null
exec 7>&- 8<&-
GAME=

echo "$PASS passed, $FAIL failed"
[ "$FAIL" = 0 ]
