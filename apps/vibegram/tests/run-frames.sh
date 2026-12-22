#!/bin/sh
# The speed test: VibeGram on the fake backend (1000 chats, 5000 messages in the long chat), in a headless weston
# drawing with the GPU (GL), the chat list and then the long chat scrolled for a while each; the frame times come out
# as "vibegram-frames:" lines (vg-frames.c).
#   run-frames.sh BUILDDIR [WIDTH HEIGHT [SECONDS [SPEED]]]
# WIDTH and HEIGHT are pixels at scale 2 (default a phone's 720x1520); SECONDS a scroll (default 10), SPEED px a
# second (default 3000). A message comes in every 3 s (VIBEGRAM_FAKE_LIVE=SECONDS, 0 for none).
# VIBEGRAM_FRAMES_RENDERER=pixman draws with the CPU instead; GSK_RENDERER picks GTK's.
set -eu
B=$(cd "$1" && pwd)
WIDTH=${2:-720} HEIGHT=${3:-1520} SECONDS_=${4:-10} SPEED=${5:-3000}
T=$(mktemp -d "${TMPDIR:-/tmp}/vg-frames.XXXXXX")
mkdir -p "$T/run" "$T/home"
chmod 700 "$T/run"
WESTON=
finish () {
	[ -n "$WESTON" ] && kill "$WESTON" 2> /dev/null
	rm -rf "${T:?}"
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
env XDG_RUNTIME_DIR="$T/run" HOME="$T/home" weston --no-config --backend=headless \
	--renderer="${VIBEGRAM_FRAMES_RENDERER:-gl}" --shell=kiosk --width=$((WIDTH / 2)) --height=$((HEIGHT / 2)) \
	--scale=2 --refresh-rate="${VIBEGRAM_FRAMES_REFRESH:-120000}" --socket=vg-frames --idle-time=0 > "$T/weston.log" 2>&1 &
WESTON=$!
i=0
while [ ! -S "$T/run/vg-frames" ] && [ $i -lt 100 ]; do
	sleep 0.1
	i=$((i + 1))
done
[ -S "$T/run/vg-frames" ] || { cat "$T/weston.log"; exit 1; }
STEPS="login:phone:+44 20 7946 0000;login:code:12345;ready;wait:1500;scroll:list:$SECONDS_:$SPEED"
STEPS="$STEPS;chat:0;wait:1500;scroll:chat:$SECONDS_:$SPEED;quit"
env -u DBUS_SESSION_BUS_ADDRESS -u AT_SPI_BUS_ADDRESS -u DISPLAY XDG_RUNTIME_DIR="$T/run" HOME="$T/home" \
	XDG_CONFIG_HOME="$T/home/.config" XDG_CACHE_HOME="$T/home/.cache" XDG_DATA_HOME="$T/home/.local/share" \
	WAYLAND_DISPLAY=vg-frames GDK_BACKEND=wayland GSETTINGS_BACKEND=memory GSETTINGS_SCHEMA_DIR="$B" \
	NO_AT_BRIDGE=1 VIBEGRAM_TDJSON="$B/libvibegram-fake-tdjson.so" VIBEGRAM_FAKE=1 VIBEGRAM_FAKE_LIVE="${VIBEGRAM_FAKE_LIVE-3}" GTK_A11Y=none \
	VIBEGRAM_AUDIO_SINK=fakesink VIBEGRAM_START="$STEPS" \
	dbus-run-session --config-file="$T/bus.conf" -- "$B/vibeos-vibegram" > "$T/app.log" 2>&1 || { tail -30 "$T/app.log"; exit 1; }
grep -E "^vibegram-frames|CRITICAL|WARNING" "$T/app.log" || tail -30 "$T/app.log"
