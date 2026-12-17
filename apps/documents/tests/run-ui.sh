#!/bin/sh
# run-ui.sh TEST NAME WIDTH HEIGHT: runs test-ui on a headless weston of its own, WIDTH x HEIGHT screen pixels at
# scale 2 (a 720x1520 phone is 360x760 dp, a 2560x1600 tablet 1280x800: weston's headless size is the logical one), with the settings in memory, on a session
# bus of its own, GTK's accessibility on its test backend (what the widgets tell screen readers is kept for the test
# to read), GIO local, a home of its own (the recent files, the covers). Nothing of the machine's own session is used.
# Skipped (77) without weston or dbus-run-session. PDF_TEST_KEEP=1 keeps its files; PDF_TEST_SHOTS=DIR its pictures.
set -u
TEST=$1 NAME=$2 WIDTH=$3 HEIGHT=$4
command -v weston > /dev/null || { echo "run-ui: skipped: no weston"; exit 77; }
command -v dbus-run-session > /dev/null || { echo "run-ui: skipped: no dbus-run-session"; exit 77; }
T=$(mktemp -d "${TMPDIR:-/tmp}/pdf-ui.XXXXXX")
mkdir -p "$T/run" "$T/home/Documents" "$T/home/Downloads"
chmod 700 "$T/run"
WESTON=
finish () {
	[ -n "$WESTON" ] && kill "$WESTON" 2> /dev/null
	if [ -n "${PDF_TEST_KEEP:-}" ]; then
		echo "run-ui: its files are kept in $T"
	else
		rm -rf "${T:?}"
	fi
}
trap finish EXIT
# a PDF in Download, for the library's "On this phone"
cp "$PDF_TEST_DIR/sample.pdf" "$T/home/Downloads/Star guide.pdf"
env XDG_RUNTIME_DIR="$T/run" HOME="$T/home" weston --no-config --backend=headless --renderer=pixman --shell=kiosk \
	--width=$((WIDTH / 2)) --height=$((HEIGHT / 2)) --scale=2 --socket=pdf-ui --idle-time=0 > "$T/weston.log" 2>&1 &
WESTON=$!
i=0
while [ ! -S "$T/run/pdf-ui" ] && [ $i -lt 100 ]; do
	sleep 0.1
	i=$((i + 1))
done
if [ ! -S "$T/run/pdf-ui" ]; then
	echo "run-ui: weston did not start:"
	cat "$T/weston.log"
	exit 1
fi
env -u DBUS_SESSION_BUS_ADDRESS -u AT_SPI_BUS_ADDRESS -u DISPLAY XDG_RUNTIME_DIR="$T/run" HOME="$T/home" \
	XDG_CONFIG_HOME="$T/home/.config" XDG_STATE_HOME="$T/home/.local/state" XDG_CACHE_HOME="$T/home/.cache" \
	XDG_DATA_HOME="$T/home/.local/share" \
	WAYLAND_DISPLAY=pdf-ui GDK_BACKEND=wayland GSK_RENDERER=cairo GTK_A11Y=test NO_AT_BRIDGE=1 GIO_USE_VFS=local \
	GSETTINGS_BACKEND=memory LANGUAGE=en LC_ALL=C.UTF-8 PDF_TEST_NAME="$NAME" \
	dbus-run-session -- "$TEST"
