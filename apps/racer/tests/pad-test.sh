#!/bin/sh
# pad-test.sh RACER VIRTUAL_PAD: Racer played with virtual game pads (virtual-pad.c) on a headless weston of its own:
#
#   ds4   a DualShock 4, there from the start, Racer on a television (RACER_TV=1, 1920x1080): the menu's rows of
#         cards worked with the d-pad, Cross and Circle (the Atlas, a region and back, the options' rivals, the demo
#         and Cross out of it), a quick race driven with the stick, R2 and Square, Share held for the whole map, Options to pause and Circle to go
#         on, then the pad switched off mid-race: "Controller disconnected"
#   xbox  an Xbox Series pad plugged in while the menu shows: it takes over from the keys; the stick moves the focus,
#         A starts the demo and B leaves it, A starts the map of the day, RT and the stick drive
#   snes  an SNES-style pad with no triggers: R1 is the gas
#
# Each step waits for the line it expects in Racer's log. Needs weston, bubblewrap-free access to /dev/uinput
# through $UINPUT_AS ("sudo -n" by default) and VIBEOS_TEST_VIRTUAL_INPUT=1; skipped (77) otherwise. SHOTS=DIR keeps
# a screenshot of each card there (weston-screenshooter). GSETTINGS_SCHEMA_DIR is passed on, for libvibeos's schemas.
set -u
RACER=$1 PAD=$2
[ "${VIBEOS_TEST_VIRTUAL_INPUT:-}" = 1 ] || { echo "skipped: VIBEOS_TEST_VIRTUAL_INPUT is not 1"; exit 77; }
command -v weston > /dev/null || { echo "skipped: no weston"; exit 77; }
AS=${UINPUT_AS-sudo -n}
$AS test -w /dev/uinput || { echo "skipped: no write access to /dev/uinput as '$AS'"; exit 77; }

T=$(mktemp -d "${TMPDIR:-/tmp}/racer-pad.XXXXXX")
mkdir -p "$T/run" "$T/home"
chmod 700 "$T/run"
WESTON= APP= PADPID=
# the virtual pad runs as root: it goes when its input closes (fd 7, which nothing else may hold: each process
# started here has it closed)
finish () {
    exec 7>&- 2> /dev/null
    [ -n "$APP" ] && kill "$APP" 2> /dev/null
    [ -n "$WESTON" ] && kill "$WESTON" 2> /dev/null
    sleep 0.3
    rm -rf "${T:?}"
}
trap finish EXIT
trap 'exit 1' INT TERM
FAILED=0

fail () {
    echo "FAIL: $*"
    echo "---- Racer's log ----"
    cat "$T/app.log"
    exit 1
}

# expect SECONDS REGEX: waits for a line in the log after the last one matched
MARK=0
expect () {
    i=0
    while [ $i -lt $(($1 * 10)) ]; do
        n=$(tail -n +$((MARK + 1)) "$T/app.log" | grep -n -m1 -E "$2" | cut -d: -f1)
        if [ -n "$n" ]; then
            MARK=$((MARK + n))
            echo "ok: $2"
            return 0
        fi
        sleep 0.1
        i=$((i + 1))
    done
    fail "no '$2' within $1 s"
}

shot () {
    [ -n "${SHOTS:-}" ] || return 0
    (cd "$T" && XDG_RUNTIME_DIR="$T/run" WAYLAND_DISPLAY=racer-pad weston-screenshooter > /dev/null 2>&1 7>&-)
    f=$(ls -t "$T"/wayland-screenshot-*.png 2> /dev/null | head -1)
    [ -n "$f" ] && mv "$f" "$SHOTS/pad-$1.png"
}

# pad KIND: the virtual pad, its commands from fd 7
pad () {
    rm -f "$T/pad.in"
    mkfifo "$T/pad.in"
    $AS "$PAD" "$1" < "$T/pad.in" > "$T/pad.out" 2>&1 &
    PADPID=$!
    exec 7> "$T/pad.in"
    i=0
    while ! grep -q /sys/ "$T/pad.out" 2> /dev/null && [ $i -lt 50 ]; do sleep 0.1; i=$((i + 1)); done
    grep -q /sys/ "$T/pad.out" || fail "the virtual $1 pad: $(cat "$T/pad.out")"
}
send () {
    echo "$*" >&7
}
pad_off () {
    exec 7>&-
    wait "$PADPID" 2> /dev/null
    PADPID=
}

# racer W H [VAR=VALUE ...]: weston and Racer
racer () {
    W=$1 H=$2
    shift 2
    printf '[core]\nidle-time=0\n[shell]\npanel-position=none\n' > "$T/weston.ini"
    env XDG_RUNTIME_DIR="$T/run" HOME="$T/home" weston --config="$T/weston.ini" --backend=headless \
        --renderer=gl --debug --shell=desktop --width=$W --height=$H --socket=racer-pad --idle-time=0 \
        > "$T/weston.log" 2>&1 7>&- &
    WESTON=$!
    i=0
    while [ ! -S "$T/run/racer-pad" ] && [ $i -lt 100 ]; do sleep 0.1; i=$((i + 1)); done
    [ -S "$T/run/racer-pad" ] || fail "weston did not start: $(cat "$T/weston.log")"
    : > "$T/app.log"
    MARK=0
    env -u DBUS_SESSION_BUS_ADDRESS -u DISPLAY XDG_RUNTIME_DIR="$T/run" HOME="$T/home" WAYLAND_DISPLAY=racer-pad \
        GDK_BACKEND=wayland GSETTINGS_BACKEND=memory LANGUAGE=en LC_ALL=C.UTF-8 GTK_USE_PORTAL=0 \
        GDK_DEBUG=no-portals VIBEOS_WINDOW_MODE=0 PIPEWIRE_REMOTE=none-here RACER_LOG_INPUT=1 "$@" \
        dbus-run-session -- "$RACER" > "$T/app.log" 2>&1 7>&- &
    APP=$!
}
racer_off () {
    kill "$APP" 2> /dev/null
    wait "$APP" 2> /dev/null
    APP=
    kill "$WESTON" 2> /dev/null
    wait "$WESTON" 2> /dev/null
    WESTON=
}

echo "== a DualShock 4 on a television"
pad ds4
racer 1920 1080 RACER_TV=1
expect 10 'pad: Wireless Controller .*playstation, triggers'
expect 10 'card: menu'
expect 10 'on a television'
expect 10 'card: menu'
sleep 1
shot ds4-menu
send tap dright
expect 3 'focus: Map of the day'
send tap dleft
expect 3 'focus: Atlas'
send tap south
expect 3 'chose: Atlas'
expect 3 'card: atlas'
send tap south
expect 3 'chose: Meadow Hills'
expect 3 'card: region'
send tap dright
expect 3 'focus: Meadow Hills 2'
shot ds4-region
send tap east
expect 3 'card: atlas'
send tap east
expect 3 'card: menu'
send tap ddown
expect 3 'focus: Garage'
send tap dright
expect 3 'focus: Map code'
send tap dright
expect 3 'focus: Options'
send tap south
expect 3 'card: options'
send tap dright
expect 3 'focus: rivals 2'
send tap south
expect 3 'chose: rivals 2'
send tap east
expect 3 'card: menu'
send tap dright
send sleep 200
send tap dright
expect 3 'focus: Quick race'
send tap dup
expect 3 'focus: Demo'
send tap south
expect 3 'chose: Demo'
expect 20 'demo: Map'
sleep 3
shot ds4-demo
send tap south
expect 3 'demo: left'
expect 3 'card: menu'
send tap dright
send sleep 200
send tap dright
expect 3 'focus: Quick race'
send tap south
expect 3 'chose: Quick race'
expect 20 'card: none, the race'
sleep 4
send press select
expect 3 'peek: pad'
sleep 1
shot ds4-peek
send release select
send axis r2 1
send axis x -0.7
send sleep 1200
send axis x 0.7
send sleep 1200
send axis x 0
send tap west
expect 8 'race: .* pad, steer -?[0-9.]+ gas 1.00 .* speed ([5-9]|[1-9][0-9])\.'
shot ds4-race
send tap start
expect 3 'card: pause'
shot ds4-pause
send tap east
expect 3 'card: none, the race'
send axis r2 0
sleep 1
pad_off
expect 5 'pad gone'
expect 3 'card: pause'
shot ds4-disconnected
racer_off

echo "== an Xbox pad plugged in at the menu"
racer 1280 720
expect 10 'card: menu'
pad xbox
expect 10 'pad: Microsoft Xbox Series S\|X Controller .*xbox, triggers'
expect 3 'input: pad'
send axis y 0.9
send sleep 150
send axis y 0
expect 3 'focus: Map of the day'
shot xbox-menu
send axis y 0.9
send sleep 150
send axis y 0
expect 3 'focus: Demo'
send tap south
expect 3 'chose: Demo'
expect 20 'demo: Map'
sleep 2
shot xbox-demo
send tap east
expect 3 'demo: left'
expect 3 'card: menu'
send axis y 0.9
send sleep 150
send axis y 0
expect 3 'focus: Map of the day'
send tap south
expect 3 'chose: Map of the day'
expect 20 'card: none, the race'
sleep 4
send axis r2 1
send axis x 0.5
expect 8 'race: .* pad, steer 0\.[3-9][0-9]? gas 1.00 .* speed ([5-9]|[1-9][0-9])\.'
send axis r2 0
pad_off
racer_off

echo "== an SNES-style pad: no triggers, R1 is the gas"
pad snes
racer 1280 720 RACER_START=quick
expect 10 'pad: Generic USB SNES-style Gamepad .*no triggers'
expect 20 'card: none, the race'
sleep 4
send press r1
send tap dright
expect 8 'race: .* pad, .* gas 1.00 .* speed ([5-9]|[1-9][0-9])\.'
send release r1
pad_off
racer_off
echo "all pads drove Racer"
