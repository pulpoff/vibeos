#!/bin/sh
# test-stage.sh TEST: runs test-stage (the field to type to Vibe in) on a headless weston of its own, of a phone's size,
# with the settings in memory, on a session bus of its own and with GTK's accessibility on its test backend (no
# AT-SPI: g_test makes GTK's warnings fatal, and without a session bus GTK warns; the test backend keeps what the
# widgets tell screen readers, for the test to read), GIO local. Nothing of the machine's own session is used.
# Skipped (77) without weston or dbus-run-session. Its files are kept where it says with DICTATE_TEST_KEEP=1.
set -u
TEST=$1
command -v weston > /dev/null || { echo "test-stage: skipped: no weston"; exit 77; }
command -v dbus-run-session > /dev/null || { echo "test-stage: skipped: no dbus-run-session"; exit 77; }
T=$(mktemp -d "${TMPDIR:-/tmp}/vibe-stage.XXXXXX")
mkdir -p "$T/run" "$T/home"
chmod 700 "$T/run"
WESTON=
finish () {
	[ -n "$WESTON" ] && kill "$WESTON" 2> /dev/null
	if [ -n "${DICTATE_TEST_KEEP:-}" ]; then
		echo "test-stage: its files are kept in $T"
	else
		rm -rf "${T:?}"
	fi
}
trap finish EXIT
env XDG_RUNTIME_DIR="$T/run" HOME="$T/home" weston --no-config --backend=headless --renderer=pixman --shell=kiosk \
	--width=360 --height=761 --scale=1 --socket=vibe-stage --idle-time=0 > "$T/weston.log" 2>&1 &
WESTON=$!
i=0
while [ ! -S "$T/run/vibe-stage" ] && [ $i -lt 100 ]; do
	sleep 0.1
	i=$((i + 1))
done
if [ ! -S "$T/run/vibe-stage" ]; then
	echo "test-stage: weston did not start:"
	cat "$T/weston.log"
	exit 1
fi
env -u DBUS_SESSION_BUS_ADDRESS -u AT_SPI_BUS_ADDRESS -u DISPLAY XDG_RUNTIME_DIR="$T/run" HOME="$T/home" \
	WAYLAND_DISPLAY=vibe-stage GDK_BACKEND=wayland GSK_RENDERER=cairo GTK_A11Y=test NO_AT_BRIDGE=1 GIO_USE_VFS=local \
	GSETTINGS_BACKEND=memory dbus-run-session -- "$TEST"
