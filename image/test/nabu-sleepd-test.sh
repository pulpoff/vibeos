#!/bin/sh
# nabu-sleepd-test.sh: the Xiaomi Pad 5's suspend at screen-off (nabu/nabu-sleepd), without a tablet. nabu-sleepd runs
# in a root of the test's own (NABU_SLEEPD_ROOT: /proc/uptime, the suspend stats, the panel's DPMS, the user's bus and
# PipeWire sockets), with stand-ins for loginctl, getent, setpriv, gdbus, busctl, systemd-inhibit, systemctl and
# pw-dump, and a sleep that only moves the test's clock (/proc/uptime) on, running the scenario's events as it passes
# their times (the screen off or on, an inhibitor gone, music stopped). The stand-in systemctl's suspend sleeps, fails,
# comes back at once or is refused, as the scenario says. Each scenario checks the times nabu-sleepd asked for a
# suspend at: DELAY (120) s after the screen went off (from its last screen-off: the screen on in between starts it
# again), again WAKE_HOLD (10) s after a wake with the screen still off, none while
# the screen is on, the boot is young, a block or session inhibitor or a running audio node holds it, or a shutdown has
# begun, and the backoff after failed tries (10, 10, 60, 120, 240, 480, 600 s), which the screen coming on ends;
# sleep.target's units at work for good hold it 2 minutes, no more.
# NABU_SLEEPD_SH=dash (or another sh) runs it with that shell; NABU_SLEEPD_TEST_WALL=600, on a slow machine (qemu-user),
# gives each scenario that many seconds of wall clock in place of 60.
set -eu
here=$(cd "$(dirname "$0")/.." && pwd)
SH=${NABU_SLEEPD_SH:-sh}
t=$(mktemp -d)
trap 'rm -rf "${t:?}"' EXIT
failed=0
check() {
	if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: $2, not $3"; failed=$((failed + 1)); fi
}
# within NAME GOT LOW HIGH: LOW <= GOT <= HIGH
within() {
	if [ -n "$2" ] && [ "$2" -ge "$3" ] && [ "$2" -le "$4" ]; then echo "ok   $1 ($2)"; else
		echo "FAIL $1: ${2:-none}, not $3-$4"; failed=$((failed + 1)); fi
}

R=$t/root S=$t/state B=$t/bin
mkdir -p "$B"
# a socket file at PATH (the user's bus, its PipeWire)
sock() { python3 -c 'import socket, sys; socket.socket(socket.AF_UNIX).bind(sys.argv[1])' "$1"; }

# ---- the stand-ins; the state is in $S, the scenario's clock in $R/proc/uptime
cat > "$B/sleep" << 'FAKE'
#!/bin/sh
# the clock on by $1 s, the events due by then run; at END the daemon is stopped
read -r up _ < "$R/proc/uptime"; up=${up%.*}
n=${1%.*}; [ "$n" -ge 1 ] 2> /dev/null || n=1
up=$((up + n)); echo "$up.00 0.00" > "$R/proc/uptime"
"$T/run-events" "$up"
[ "$up" -lt "$(cat "$S/end")" ] || kill -TERM "$(cat "$S/pid")"
exit 0
FAKE
cat > "$B/systemctl" << 'FAKE'
#!/bin/sh
read -r up _ < "$R/proc/uptime"; up=${up%.*}
case $1 in
suspend)
	echo "$up" >> "$S/calls"
	P=$R/sys/power/suspend_stats
	case $(cat "$S/mode") in
	ok)	# asleep for sleeplen s, then back with the outputs on for 2 s (gnome-settings-daemon), as at a resume
		len=$(cat "$S/sleeplen")
		up=$((up + len)); echo "$up.00 0.00" > "$R/proc/uptime"
		echo $(($(cat "$P/success") + 1)) > "$P/success"
		echo 87 > "$R/sys/power/pm_wakeup_irq"
		"$T/run-events" "$up"
		if [ "$(cat "$S/screen")" = off ]; then
			echo On > "$R/sys/class/drm/card0-DSI-1/dpms"
			echo "$((up + 2)) dpms Off" >> "$S/events"
		fi ;;
	fail)	echo $(($(cat "$P/fail") + 1)) > "$P/fail"; echo -16 > "$P/last_failed_errno"
		echo alarmtimer > "$P/last_failed_dev"
		up=$((up + 2)); echo "$up.00 0.00" > "$R/proc/uptime" ;;
	inhibit) echo "Operation inhibited by \"Podcasts\" (PID 1234 \"podcasts\", user user), reason is \"Downloading\"." >&2
		exit 1 ;;
	refuse)	echo "Call to Suspend failed: Access denied" >&2; exit 1 ;;
	none)	;;
	esac ;;
show)	shift 3; for u; do cat "$S/units"; echo; done ;;
is-system-running) cat "$S/system" ;;
*)	exit 1 ;;
esac
FAKE
cat > "$B/busctl" << 'FAKE'
#!/bin/sh
case $* in
*BlockInhibited) echo "s \"$(cat "$S/inhibit")\"" ;;
*PreparingForShutdown) echo "b $(cat "$S/preparing")" ;;
*) exit 1 ;;
esac
FAKE
cat > "$B/systemd-inhibit" << 'FAKE'
#!/bin/sh
echo "GNOME Shell     1000 user 900  gnome-shell handle-power-key:handle-suspend-key GNOME handles these  block"
case $(cat "$S/inhibit") in *sleep*)
	echo "Podcasts        1000 user 1234 podcasts    sleep                       Downloading         block" ;; esac
FAKE
cat > "$B/loginctl" << 'FAKE'
#!/bin/sh
case "$1 $2" in
"show-seat seat0") cat "$S/session" ;;
"show-session c1") echo 1000 ;;
*) exit 1 ;;
esac
FAKE
cat > "$B/getent" << 'FAKE'
#!/bin/sh
[ "$1 $2" = "passwd 1000" ] && echo "user:x:1000:1000:User:/home/user:/bin/sh"
FAKE
cat > "$B/setpriv" << 'FAKE'
#!/bin/sh
# the user's uid and gid are the test's: the options are only checked
case "$1 $2 $3" in "--reuid=1000 --regid=1000 --clear-groups") ;; *) echo "setpriv $*" >> "$S/bad"; exit 1 ;; esac
shift 3; [ "$1" = -- ] && shift
exec "$@"
FAKE
# (gdbus and pw-dump run with nabu-sleepd's env -i: the state is found from where they are)
cat > "$B/gdbus" << 'FAKE'
#!/bin/sh
S=${0%/bin/*}/state
echo "$*" >> "$S/dbus"
[ "$DBUS_SESSION_BUS_ADDRESS" = "unix:path=/run/user/1000/bus" ] || { echo "bus $DBUS_SESSION_BUS_ADDRESS" >> "$S/bad"; exit 1; }
case $* in
*ScreenSaver.GetActive*) [ "$(cat "$S/screen")" = off ] && echo "(true,)" || echo "(false,)" ;;
*IsInhibited\ 4*) echo "($(cat "$S/sessinh")\,)" ;;
*) exit 1 ;;
esac
FAKE
# pw-dump: the Mi Pad's nodes (2026-12-21), idle as with nothing playing, or running as with music from Podcasts
cat > "$B/pw-dump" << 'FAKE'
#!/bin/sh
S=${0%/bin/*}/state
[ "$XDG_RUNTIME_DIR" = /run/user/1000 ] || { echo "runtime $XDG_RUNTIME_DIR" >> "$S/bad"; exit 1; }
a=$(cat "$S/audio")
node() {	# ID STATE CLASS NAME
	cat << EOF
  {
    "id": $1,
    "type": "PipeWire:Interface:Node",
    "version": 3,
    "permissions": [ "r", "w", "x", "m" ],
    "info": {
      "max-input-ports": 0,
      "max-output-ports": 0,
      "change-mask": [ "input-ports", "output-ports", "state", "props", "params" ],
      "n-input-ports": 0,
      "n-output-ports": 0,
      "state": "$2",
      "error": null,
      "props": {
        "factory.id": 19,
        "media.class": "$3",
        "node.name": "$4",
        "object.id": $1
      },
      "params": {
        "Props": [
          {
            "volume": 1.000000,
            "mute": false
          }
        ]
      }
    }
  },
EOF
}
echo "["
cat << EOF
  {
    "id": 0,
    "type": "PipeWire:Interface:Core",
    "info": { "name": "pipewire-0", "props": { "node.name": "not-a-node", "media.class": "Audio/Sink" } }
  },
  {
    "id": 77,
    "type": "PipeWire:Interface:Link",
    "info": {
      "state": "running",
      "props": { "media.class": "Audio/Sink" }
    }
  },
EOF
node 31 suspended "" Dummy-Driver
case $a in
running)
	node 37 running Audio/Sink effect_input.nabu_spk_protect
	node 38 running Stream/Output/Audio effect_output.nabu_spk_protect
	node 63 running Audio/Sink alsa_output.platform-sound.HiFi__Speaker__sink
	node 90 running Stream/Output/Audio vibeos-podcasts ;;
recording)
	node 37 idle Audio/Sink effect_input.nabu_spk_protect
	node 64 running Audio/Source alsa_input.platform-sound.HiFi__Mic__source
	node 91 running Stream/Input/Audio vibeos-recorder ;;
*)
	node 37 idle Audio/Sink effect_input.nabu_spk_protect
	node 38 idle Stream/Output/Audio effect_output.nabu_spk_protect
	node 63 idle Audio/Sink alsa_output.platform-sound.HiFi__Speaker__sink
	node 64 suspended Audio/Source alsa_input.platform-sound.HiFi__Mic__source
	node 65 idle Stream/Output/Audio gnome-shell ;;
esac
node 80 running Video/Source libcamera_input.back
echo "  {"; echo '    "id": 99,'; echo '    "type": "PipeWire:Interface:Client"'; echo "  }"
echo "]"
FAKE
# run-events UP: the events due by UP ("TIME WHAT ARG": screen off|on, dpms On|Off, set FILE VALUE, stat NAME), run
cat > "$t/run-events" << 'FAKE'
#!/bin/sh
[ -s "$S/events" ] || exit 0
: > "$S/events.left"
while read -r at what a b; do
	if [ "$at" -gt "$1" ]; then echo "$at $what $a $b" >> "$S/events.left"; continue; fi
	case $what in
	screen) echo "$a" > "$S/screen"; [ "$a" = off ] && v=Off || v=On; echo $v > "$R/sys/class/drm/card0-DSI-1/dpms" ;;
	dpms) [ "$(cat "$S/screen")" = off ] && echo "$a" > "$R/sys/class/drm/card0-DSI-1/dpms" ;;
	set) echo "$b" > "$S/$a" ;;
	clear) : > "$S/$a" ;;
	stat) f=$R/sys/power/suspend_stats/$a; echo $(($(cat "$f") + 1)) > "$f" ;;
	esac
done < "$S/events"
mv "$S/events.left" "$S/events"
FAKE
chmod 755 "$B"/* "$t/run-events"

# scenario START END: a fresh root and state, the clock at START (boottime s), the screen on, nothing holding it,
# suspends that sleep 600 s; the scenario's events then come on stdin
scenario() {
	rm -rf "$R" "$S"
	mkdir -p "$R/proc" "$R/sys/power/suspend_stats" "$R/sys/class/drm/card0-DSI-1" "$R/run/user/1000" "$S"
	echo "$1.00 0.00" > "$R/proc/uptime"
	echo "$2" > "$S/end"
	echo "root=PARTLABEL=linux quiet splash" > "$R/proc/cmdline"
	echo " 87:          5          0          0          0          0          0          0          0     pdc   6 Edge      pm8xxx_rtc_alarm" > "$R/proc/interrupts"
	echo 0 > "$R/sys/power/suspend_stats/success"
	echo 0 > "$R/sys/power/suspend_stats/fail"
	echo On > "$R/sys/class/drm/card0-DSI-1/dpms"
	sock "$R/run/user/1000/bus"
	sock "$R/run/user/1000/pipewire-0"
	echo on > "$S/screen"
	echo "handle-power-key:handle-suspend-key:handle-hibernate-key" > "$S/inhibit"
	echo false > "$S/sessinh"
	echo idle > "$S/audio"
	echo ok > "$S/mode"
	echo 600 > "$S/sleeplen"
	echo running > "$S/system"
	echo false > "$S/preparing"
	echo inactive > "$S/units"
	echo c1 > "$S/session"
	: > "$S/calls"; : > "$S/dbus"; : > "$S/bad"
	cat > "$S/events"
}
# go: nabu-sleepd until the clock reaches END (a wall-clock limit of NABU_SLEEPD_TEST_WALL s, 60 by default: more
# under qemu-user, where every fork is slow), its log in $S/log
go() {
	env R="$R" S="$S" T="$t" PATH="$B:$PATH" NABU_SLEEPD_ROOT="$R" timeout "${NABU_SLEEPD_TEST_WALL:-60}" sh -c 'echo $$ > "$S/pid"; exec '"$SH"' "$0"' \
		"$here/nabu/nabu-sleepd" > "$S/log" 2>&1 || true
}
# call N: the clock at nabu-sleepd's Nth suspend
call() { sed -n "${1}p" "$S/calls"; }
calls() { wc -l < "$S/calls" | tr -d ' '; }
gaps() { awk 'NR > 1 { printf "%s%d", sep, $1 - p; sep = " " } { p = $1 }' "$S/calls"; }

# ---- the screen on: no suspend, and no D-Bus call while the panel is lit
scenario 200 900 < /dev/null
go
check "screen on 700 s: no suspend" "$(calls)" 0
check "screen on: no D-Bus call (the panel's DPMS only)" "$(wc -l < "$S/dbus" | tr -d ' ')" 0

# ---- the screen off at 300: a suspend DELAY (120) s later; back 600 s on with the screen off: again WAKE_HOLD (10) s on
scenario 200 2400 << EOF
300 screen off
EOF
go
within "the first suspend 120-123 s after the screen went off" $(($(call 1) - 300)) 120 123
w=$(($(call 1) + 600))
within "after a wake with the screen off (its outputs lit for 2 s): again 10-13 s later" $(($(call 2) - w)) 10 13
check "it says how it slept" "$(grep -m 1 '^slept' "$S/log" | sed 's/back 60[0-9] s/back 60x s/')" \
	"slept, back 60x s after the try, woken by IRQ 87 (pm8xxx_rtc_alarm)"
check "no stand-in called wrongly" "$(cat "$S/bad")" ""

# ---- the screen comes on during the wake hold: no second suspend, until it goes off again
scenario 200 2000 << EOF
300 screen off
1026 screen on
1500 screen off
EOF
go
check "the screen on after a wake: one suspend until it goes off again" "$(awk '$1 < 1500' "$S/calls" | wc -l | tr -d ' ')" 1
within "and one 120-123 s after it went off again" $(($(awk '$1 >= 1500 { print; exit }' "$S/calls") - 1500)) 120 123

# ---- the screen on within the 2 minutes: they start again at its next screen-off
scenario 200 800 << EOF
300 screen off
360 screen on
400 screen off
EOF
go
within "the screen on 60 s after it went off and off again 40 s later: the first suspend 120-123 s after that" \
	$(($(call 1) - 400)) 120 123

# ---- the boot: none in its first 150 s
scenario 5 400 << EOF
10 screen off
EOF
go
within "screen off 10 s into the boot (its 2 minutes over at 130-133 s): the first suspend at 150-153 s" "$(call 1)" 150 153

# ---- a block inhibitor on sleep (Podcasts' downloads) until 500, a session inhibitor until 700, music until 900
scenario 200 1000 << EOF
300 screen off
500 set inhibit handle-power-key:handle-suspend-key
EOF
echo "handle-power-key:sleep:handle-suspend-key" > "$S/inhibit"
go
within "a block inhibitor on sleep: the first suspend once it is gone (500-514)" "$(call 1)" 500 514
check "it says who holds it" "$(grep -c 'held awake by a block inhibitor: Podcasts 1000 user 1234 podcasts sleep Downloading block' "$S/log")" 1
scenario 200 1000 << EOF
300 screen off
700 set sessinh false
EOF
echo true > "$S/sessinh"
go
within "a session inhibitor: the first suspend once it is gone (700-714)" "$(call 1)" 700 714
scenario 200 1200 << EOF
300 screen off
900 set audio idle
EOF
echo running > "$S/audio"
go
within "music with the screen off: the first suspend once it stopped (900-914)" "$(call 1)" 900 914
check "it says what plays" "$(grep -c 'held awake by audio playing (effect_input.nabu_spk_protect, effect_output.nabu_spk_protect, alsa_output.platform-sound.HiFi__Speaker__sink, vibeos-podcasts)' "$S/log")" 1
scenario 200 600 << EOF
300 screen off
EOF
echo recording > "$S/audio"
go
check "a recording with the screen off: no suspend" "$(calls)" 0
scenario 200 600 << EOF
300 screen off
EOF
go
within "idle audio nodes (the speaker's PCM open, nothing playing) do not hold it" $(($(call 1) - 300)) 120 123

# ---- no session on seat0 (no shell to say the screen is off): no suspend
scenario 200 600 << EOF
300 screen off
EOF
: > "$S/session"
go
check "no session on seat0: no suspend" "$(calls)" 0

# ---- failed tries: 10, 10, 60, 120, 240, 480, 600, 600 s apart (each failed try takes 2 s), the screen on ends it
scenario 200 3700 << EOF
300 screen off
EOF
echo fail > "$S/mode"
go
check "the backoff, as it is: 10 10 60 120 240 480 600" "$(gaps | awk 'BEGIN { split("10 10 60 120 240 480 600 600 600", e, " ") } { for (i = 1; i <= NF; i++) { d = $i - 2; printf "%s%s", (i > 1 ? " " : ""), (d >= e[i] && d <= e[i] + 3 ? e[i] : "!" $i) } }' | cut -d' ' -f1-7)" "10 10 60 120 240 480 600"
check "it says why: the kernel's errno and device" "$(grep -c 'the kernel.s suspend failed (-16, alarmtimer): the next try in 60 s (3 failed in a row)' "$S/log")" 1
scenario 200 1200 << EOF
300 screen off
600 screen on
620 screen off
EOF
echo fail > "$S/mode"
go
f=$(awk '$1 >= 620 { print; exit }' "$S/calls")
within "the screen on and off again: a try 120-123 s after it" $((f - 620)) 120 123
within "and the next one 10 s after that, the backoff over" $(($(awk -v f="$f" '$1 > f { print; exit }' "$S/calls") - f - 2)) 10 13
scenario 200 1200 << EOF
300 screen off
EOF
echo 3 > "$S/sleeplen"
go
check "sleeps over within 20 s with the screen off count as failed: 10 10 60 120 240" "$(gaps | awk 'BEGIN { split("10 10 60 120 240", e, " ") } { for (i = 1; i <= 5 && i <= NF; i++) { d = $i - 3; printf "%s%s", (i > 1 ? " " : ""), (d >= e[i] && d <= e[i] + 3 ? e[i] : "!" $i) } }')" "10 10 60 120 240"
scenario 200 1200 << EOF
300 screen off
EOF
echo refuse > "$S/mode"
go
within "logind refuses (access denied): a failed try, the next 10-13 s later" $(($(call 2) - $(call 1))) 10 13
scenario 200 600 << EOF
300 screen off
EOF
echo inhibit > "$S/mode"
go
within "logind refuses for an inhibitor taken just before: held, looked at again 10-13 s later" $(($(call 2) - $(call 1))) 10 13
check "and no backoff for it" "$(grep -c 'failed in a row' "$S/log")" 0
scenario 200 600 << EOF
300 screen off
EOF
echo none > "$S/mode"
go
check "logind takes it but no suspend comes: one try in 2 minutes, then a failed one" \
	"$(grep -c 'no suspend within 2 minutes of the try: the next try in 10 s (1 failed in a row)' "$S/log")" 1

# ---- someone else's suspend (gnome-settings-daemon's) at 400, while an inhibitor held this one: WAKE_HOLD s after it
scenario 200 600 << EOF
300 screen off
400 stat success
400 set inhibit handle-power-key
EOF
echo "sleep" > "$S/inhibit"
go
within "another's suspend: this one's try 10-13 s after its wake" $(($(call 1) - 400)) 10 13

# ---- sleep.target's units at work and no suspend counted (a hook that never ends): a try 2 minutes on all the same
scenario 200 600 << EOF
300 screen off
EOF
echo active > "$S/units"
go
within "units at work for good: the first try 2 minutes after it found them so (540-546)" "$(call 1)" 540 546
check "it says so, once" "$(grep -c "sleep.target's units at work for 2 minutes with no suspend: a try all the same" "$S/log")" 1

# ---- a shutdown begun; nabu.nosleep
scenario 200 600 << EOF
300 screen off
EOF
echo stopping > "$S/system"
go
check "a shutdown begun: no suspend" "$(calls)" 0
check "and it says so and ends" "$(grep -c 'a shutdown or reboot has begun: no more suspends' "$S/log")" 1
scenario 200 600 << EOF
300 screen off
EOF
echo true > "$S/preparing"
go
check "logind preparing a shutdown: no suspend" "$(calls)" 0
scenario 200 600 << EOF
300 screen off
EOF
echo "root=PARTLABEL=linux nabu.nosleep quiet" > "$R/proc/cmdline"
go
check "nabu.nosleep: no suspend" "$(calls)" 0
check "and it says so" "$(grep -c 'nabu.nosleep on the kernel command line' "$S/log")" 1

# ---- --check
scenario 200 600 < /dev/null
echo off > "$S/screen"; echo Off > "$R/sys/class/drm/card0-DSI-1/dpms"; echo running > "$S/audio"
out=$(env R="$R" S="$S" PATH="$B:$PATH" NABU_SLEEPD_ROOT="$R" $SH "$here/nabu/nabu-sleepd" --check)
check "--check: the screen" "$(echo "$out" | sed -n 1p)" "screen: off (the screen saver active)"
check "--check: what holds it" "$(echo "$out" | sed -n 2p)" "held by: audio playing (effect_input.nabu_spk_protect, effect_output.nabu_spk_protect, alsa_output.platform-sound.HiFi__Speaker__sink, vibeos-podcasts)"
check "--check: the delay" "$(echo "$out" | tail -n 1)" "a suspend 120 s after the screen goes off, again 10 s after a wake with it still off"
check "--check: no suspend" "$(calls)" 0

# ---- the unit, in a root of its own (the host's units beside it), enabled, with its program in place
U=$t/unit
mkdir -p "$U/usr/lib/systemd" "$U/usr/libexec/vibeos-device"
cp -a /usr/lib/systemd/system "$U/usr/lib/systemd/"
install -m 644 "$here/nabu/nabu-sleepd.service" "$U/usr/lib/systemd/system/nabu-sleepd.service"
install -m 755 "$here/nabu/nabu-sleepd" "$U/usr/libexec/vibeos-device/nabu-sleepd"
check "it enables (multi-user.target wants it)" "$(systemctl --root="$U" enable nabu-sleepd.service > /dev/null 2>&1 &&
	readlink "$U/etc/systemd/system/multi-user.target.wants/nabu-sleepd.service")" /usr/lib/systemd/system/nabu-sleepd.service
systemd-analyze verify --root="$U" nabu-sleepd.service > "$t/verify.txt" 2>&1 || true
check "systemd-analyze verify: no warning about nabu-sleepd" "$(grep -i 'nabu-sleepd' "$t/verify.txt" | head -n 3 | tr '\n' ' ')" ""

[ $failed = 0 ] && echo "all passed" || { echo "$failed failed"; exit 1; }
