#!/bin/sh
# The UI test (test-ui.c) on a headless weston of one size, at scale 2, in a home of its own, on the fake backend:
#   run-ui.sh TEST NAME WIDTH HEIGHT
# WIDTH and HEIGHT are pixels (a phone 720x1520 is 360x760 dp). Skipped (77) without weston or dbus-run-session.
# VIBEGRAM_TEST_SHOTS=DIR keeps a picture of each screen in DIR; VIBEGRAM_TEST_KEEP=1 keeps the home;
# VIBEGRAM_TEST_SAMPLES=DIR has the media made there (make-samples.sh) and the media chat walked through;
# VIBEGRAM_TEST_WRAP="gdb -batch -ex run -ex bt --args" runs it under a debugger.
set -u
TEST=$1 NAME=$2 WIDTH=$3 HEIGHT=$4
command -v weston > /dev/null || { echo "run-ui: skipped: no weston"; exit 77; }
command -v dbus-run-session > /dev/null || { echo "run-ui: skipped: no dbus-run-session"; exit 77; }
T=$(mktemp -d "${TMPDIR:-/tmp}/vg-ui.XXXXXX")
mkdir -p "$T/run" "$T/home"
chmod 700 "$T/run"
WESTON=
finish () {
	[ -n "$WESTON" ] && kill "$WESTON" 2> /dev/null
	if [ -n "${VIBEGRAM_TEST_KEEP:-}" ]; then
		echo "run-ui: its files are kept in $T"
	else
		rm -rf "${T:?}"
	fi
}
trap finish EXIT
# a session bus of its own that starts nothing: no service of the desk (a notification daemon) comes up on it
cat > "$T/bus.conf" << EOF
<busconfig>
  <type>session</type>
  <listen>unix:dir=$T/run</listen>
  <auth>EXTERNAL</auth>
  <policy context="default">
    <allow send_destination="*" eavesdrop="true"/>
    <allow eavesdrop="true"/>
    <allow own="*"/>
  </policy>
</busconfig>
EOF
# the fake backend's media chat, of photos, videos and sounds made here (make-samples.sh), downloaded slowly enough
# that a video streams: when GStreamer's gst-launch-1.0 is there
MEDIA=
if [ -n "${VIBEGRAM_TEST_SAMPLES:-}" ] && sh "$(dirname "$0")/make-samples.sh" "$VIBEGRAM_TEST_SAMPLES" > /dev/null; then
	MEDIA=$VIBEGRAM_TEST_SAMPLES
fi
SHELL_NAME=kiosk LIBS=${LD_LIBRARY_PATH:-}
env XDG_RUNTIME_DIR="$T/run" HOME="$T/home" weston --no-config --backend=headless --renderer=pixman --shell=$SHELL_NAME \
	--width=$((WIDTH / 2)) --height=$((HEIGHT / 2)) --scale=2 --socket=vg-ui --idle-time=0 > "$T/weston.log" 2>&1 &
WESTON=$!
i=0
while [ ! -S "$T/run/vg-ui" ] && [ $i -lt 100 ]; do
	sleep 0.1
	i=$((i + 1))
done
if [ ! -S "$T/run/vg-ui" ]; then
	echo "run-ui: weston did not start:"
	cat "$T/weston.log"
	exit 1
fi
# Drawn on the CPU alone (GSK_RENDERER=cairo, GDK without GL, Vulkan or dmabufs) and the videos decoded in software:
# the window's pictures read a video's frames back, which GL textures and a hardware decoder's dmabufs do not always
# let them (VIBEGRAM_VIDEO_SOFTWARE=0 and GDK_DISABLE= for the desk's own; the devices measure theirs)
env -u DBUS_SESSION_BUS_ADDRESS -u AT_SPI_BUS_ADDRESS -u DISPLAY XDG_RUNTIME_DIR="$T/run" HOME="$T/home" \
	XDG_CONFIG_HOME="$T/home/.config" XDG_STATE_HOME="$T/home/.local/state" XDG_CACHE_HOME="$T/home/.cache" \
	XDG_DATA_HOME="$T/home/.local/share" VIBEGRAM_DATA_DIR="$T/home/data" VIBEGRAM_CACHE_DIR="$T/home/cache" \
	WAYLAND_DISPLAY=vg-ui GDK_BACKEND=wayland GSK_RENDERER=cairo GDK_DISABLE="${GDK_DISABLE-gl,vulkan,dmabuf}" \
	GTK_A11Y=test NO_AT_BRIDGE=1 GIO_USE_VFS=local \
	GSETTINGS_BACKEND=memory LANGUAGE=en LC_ALL=C.UTF-8 VIBEGRAM_TEST_NAME="$NAME" VIBEGRAM_AUDIO_SINK=fakesink \
	VIBEGRAM_FAKE=1 VIBEGRAM_FAKE_CHATS=200 VIBEGRAM_FAKE_MESSAGES=600 ${LIBS:+LD_LIBRARY_PATH=$LIBS} \
	${MEDIA:+VIBEGRAM_FAKE_MEDIA_DIR=$MEDIA VIBEGRAM_FAKE_RATE=150000} \
	VIBEGRAM_VIDEO_SOFTWARE="${VIBEGRAM_VIDEO_SOFTWARE:-1}" \
	dbus-run-session --config-file="$T/bus.conf" -- ${VIBEGRAM_TEST_WRAP:-} "$TEST"
