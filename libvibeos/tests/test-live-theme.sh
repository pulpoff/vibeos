#!/bin/sh
# test-live-theme.sh TEST: runs test-live-theme on a headless weston of its own (no seat, no input: the test only
# draws), with the settings in memory (the environment meson gives it), on a session bus of its own and with GTK's
# accessibility off: g_test makes GTK's warnings fatal, and GTK warns, so the test aborted, without a session bus
# ("Unable to acquire session bus") and, with the desktop's, on its accessibility bus. Nothing of the machine's own
# session is used, and GIO stays local (GIO_USE_VFS): on that bus it started gvfs, whose FUSE mount in the temporary
# folder outlived the run and was still there when the folder was removed. Skipped (77) without weston or
# dbus-run-session. The display is 360 x 761, or VIBEOS_TEST_WIDTH x VIBEOS_TEST_HEIGHT (a tablet's).
set -u
TEST=$1
command -v weston > /dev/null || { echo "test-live-theme: skipped: no weston"; exit 77; }
command -v dbus-run-session > /dev/null || { echo "test-live-theme: skipped: no dbus-run-session"; exit 77; }
T=$(mktemp -d "${TMPDIR:-/tmp}/live-theme.XXXXXX")
mkdir -p "$T/run" "$T/home"
chmod 700 "$T/run"
WESTON=
trap '[ -n "$WESTON" ] && kill "$WESTON" 2> /dev/null; rm -rf "${T:?}"' EXIT
env XDG_RUNTIME_DIR="$T/run" HOME="$T/home" weston --no-config --backend=headless --renderer=pixman --shell=kiosk \
	--width="${VIBEOS_TEST_WIDTH:-360}" --height="${VIBEOS_TEST_HEIGHT:-761}" --scale=1 --socket=live-theme --idle-time=0 \
	> "$T/weston.log" 2>&1 &
WESTON=$!
i=0
while [ ! -S "$T/run/live-theme" ] && [ $i -lt 100 ]; do
	sleep 0.1
	i=$((i + 1))
done
if [ ! -S "$T/run/live-theme" ]; then
	echo "test-live-theme: weston did not start:"
	cat "$T/weston.log"
	exit 1
fi
env -u DBUS_SESSION_BUS_ADDRESS -u AT_SPI_BUS_ADDRESS -u DISPLAY XDG_RUNTIME_DIR="$T/run" HOME="$T/home" \
	WAYLAND_DISPLAY=live-theme GDK_BACKEND=wayland GSK_RENDERER=cairo GTK_A11Y=none NO_AT_BRIDGE=1 GIO_USE_VFS=local \
	dbus-run-session -- "$TEST"
