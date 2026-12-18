#!/bin/sh
# The UI test (test-ui.c) on a headless weston of one size, at scale 2, in a home of its own:
#   run-ui.sh TEST NAME WIDTH HEIGHT
# NAME "window" runs its window-mode test instead, on weston's desktop shell, where the window takes the sizes it is
# given (kiosk-shell holds it full screen), with VIBEOS_WINDOW_MODE=1; POD_TEST_WINDOW_LIB=DIR runs it with the
# libvibeos in DIR first (one with window mode, while the one built against has none).
# WIDTH and HEIGHT are pixels (a phone 720x1520 is 360x760 dp). Skipped (77) without weston or dbus-run-session.
# POD_TEST_SHOTS=DIR keeps a picture of each screen in DIR; POD_TEST_KEEP=1 keeps the home.
set -u
TEST=$1 NAME=$2 WIDTH=$3 HEIGHT=$4
command -v weston > /dev/null || { echo "run-ui: skipped: no weston"; exit 77; }
command -v dbus-run-session > /dev/null || { echo "run-ui: skipped: no dbus-run-session"; exit 77; }
T=$(mktemp -d "${TMPDIR:-/tmp}/pod-ui.XXXXXX")
mkdir -p "$T/run" "$T/home"
chmod 700 "$T/run"
WESTON=
finish () {
	[ -n "$WESTON" ] && kill "$WESTON" 2> /dev/null
	if [ -n "${POD_TEST_KEEP:-}" ]; then
		echo "run-ui: its files are kept in $T"
	else
		rm -rf "${T:?}"
	fi
}
trap finish EXIT
SHELL_NAME=kiosk WINDOW= LIBS=${LD_LIBRARY_PATH:-}
if [ "$NAME" = window ]; then
	SHELL_NAME=desktop WINDOW=1
	[ -n "${POD_TEST_WINDOW_LIB:-}" ] && LIBS=$POD_TEST_WINDOW_LIB${LIBS:+:$LIBS}
fi
env XDG_RUNTIME_DIR="$T/run" HOME="$T/home" weston --no-config --backend=headless --renderer=pixman --shell=$SHELL_NAME \
	--width=$((WIDTH / 2)) --height=$((HEIGHT / 2)) --scale=2 --socket=pod-ui --idle-time=0 > "$T/weston.log" 2>&1 &
WESTON=$!
i=0
while [ ! -S "$T/run/pod-ui" ] && [ $i -lt 100 ]; do
	sleep 0.1
	i=$((i + 1))
done
if [ ! -S "$T/run/pod-ui" ]; then
	echo "run-ui: weston did not start:"
	cat "$T/weston.log"
	exit 1
fi
env -u DBUS_SESSION_BUS_ADDRESS -u AT_SPI_BUS_ADDRESS -u DISPLAY XDG_RUNTIME_DIR="$T/run" HOME="$T/home" \
	XDG_CONFIG_HOME="$T/home/.config" XDG_STATE_HOME="$T/home/.local/state" XDG_CACHE_HOME="$T/home/.cache" \
	XDG_DATA_HOME="$T/home/.local/share" POD_DATA_DIR="$T/home/data" POD_CACHE_DIR="$T/home/cache" \
	WAYLAND_DISPLAY=pod-ui GDK_BACKEND=wayland GSK_RENDERER=cairo GTK_A11Y=test NO_AT_BRIDGE=1 GIO_USE_VFS=local \
	GSETTINGS_BACKEND=memory LANGUAGE=en LC_ALL=C.UTF-8 POD_TEST_NAME="$NAME" POD_AUDIO_SINK=fakesink \
	POD_NO_INHIBIT=1 POD_METERED=0 ${WINDOW:+POD_TEST_WINDOW=1 VIBEOS_WINDOW_MODE=1} ${LIBS:+LD_LIBRARY_PATH=$LIBS} \
	dbus-run-session -- "$TEST"
