#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 pulpoff <pashkovsky@gmail.com>
#
# wifi/tests/wifi-idle-test.sh [WORKDIR]: vibeos-wifi-idle on a desk, against a fake root (VIBEOS_WIFI_IDLE_ROOT) and
# stand-ins for iw, loginctl, getent, setpriv and gdbus. The iw stand-in decodes each vendor command it is given (the
# dcmd header, the iovar's name and value bytes) into a log, which the cases read. No root, no Wi-Fi, nothing of the
# desk's own /sys. Each case prints "ok" or "FAIL"; the exit status is the number of failures.
set -u
S=$(cd "$(dirname "$0")/.." && pwd)
T=${1:-$(mktemp -d "${TMPDIR:-/tmp}/wifi-idle-test.XXXXXX")}
mkdir -p "$T"
T=$(cd "$T" && pwd)
R=$T/root
B=$T/bin
LOG=$T/iw.log
OUT=$T/daemon.out
FAILS=0
PID=
rm -rf "${R:?}" "${B:?}" "$LOG" "$OUT"
mkdir -p "$R" "$B"
: > "$LOG"
cleanup() { [ -z "$PID" ] || kill "$PID" 2> /dev/null; }
trap cleanup EXIT INT TERM
ok() { echo "ok   $*"; }
fail() { echo "FAIL $*"; FAILS=$((FAILS + 1)); }
# has PATTERN WHAT: the iw log has a line matching PATTERN (grep -E)
has() { if grep -q -E "$1" "$LOG"; then ok "$2"; else fail "$2 (no /$1/ in $LOG)"; fi; }
hasnt() { if grep -q -E "$1" "$LOG"; then fail "$2 (/$1/ in $LOG)"; else ok "$2"; fi; }
said() { if grep -q -F "$1" "$OUT"; then ok "$2"; else fail "$2 (no \"$1\" in $OUT)"; fi; }
# wait_log N: up to 5 s for the log to have more than N lines
wait_log() { i=0; while [ $i -lt 50 ] && [ "$(wc -l < "$LOG")" -le "$1" ]; do sleep 0.1; i=$((i + 1)); done; }
lines() { wc -l < "$LOG"; }

# the fake machine: wlp1s0 is brcmfmac's, up; seat0's session is uid 1000's
N=$R/sys/class/net/wlp1s0
mkdir -p "$N/wireless" "$R/sys/bus/pci/drivers/brcmfmac" "$R/sys/devices/wlan" "$R/run/user/1000" \
	"$R/proc/asound/card0/pcm0c/sub0" "$R/proc/asound/card0/pcm1p/sub0"
ln -s "$R/sys/devices/wlan" "$N/device"
ln -s "$R/sys/bus/pci/drivers/brcmfmac" "$R/sys/devices/wlan/driver"
echo 7 > "$N/ifindex"; echo 2 > "$N/carrier_changes"; echo up > "$N/operstate"
echo closed > "$R/proc/asound/card0/pcm0c/sub0/status"
printf 'state: RUNNING\n' > "$R/proc/asound/card0/pcm1p/sub0/status"	# playback: music does not count
python3 -c 'import socket,sys; s=socket.socket(socket.AF_UNIX); s.bind(sys.argv[1])' "$R/run/user/1000/bus"
echo false > "$T/screensaver"
printf '\tdtim period:\t1\n\tbeacon int:\t100\n' > "$T/link"

cat > "$B/iw" << EOF
#!/bin/sh
# iw dev IF vendor send OUI SUB FILE: one line "IF cmd=N set=S NAME HEX" (or "IF cmd=N set=S - HEX"); iw dev IF link
case "\$3" in
link) echo "Connected to 3c:a6:2f:13:f4:70 (on \$2)"; cat "$T/link" ;;
vendor)
	[ "\$4 \$5 \$6" = "send 0x001018 0x1" ] || { echo "iw: \$*" >> "$LOG"; exit 1; }
	h=\$(od -An -v -tx1 "\$7" | tr -d ' \n')
	le() { v=\$(echo "\$1" | sed 's/\(..\)\(..\)\(..\)\(..\)/\4\3\2\1/'); echo \$((0x\$v)); }
	cmd=\$(le \$(echo "\$h" | cut -c1-8)); len=\$(le \$(echo "\$h" | cut -c9-16)); off=\$(le \$(echo "\$h" | cut -c17-24))
	set=\$(le \$(echo "\$h" | cut -c25-32)); body=\$(echo "\$h" | cut -c41-)
	[ \$((\${#body} / 2)) = "\$len" ] && [ "\$off" = 20 ] || { echo "\$2 BAD len=\$len off=\$off \$h" >> "$LOG"; exit 1; }
	if [ "\$cmd" = 263 ]; then
		name=\$(dd if="\$7" bs=1 skip=20 2> /dev/null | tr '\000' '\n' | head -n 1)
		val=\$(printf %s "\$body" | cut -c\$((\${#name} * 2 + 3))-)
		echo "\$2 cmd=263 set=\$set \$name \$val" >> "$LOG"
	else
		echo "\$2 cmd=\$cmd set=\$set - \$body" >> "$LOG"
	fi
	[ ! -e "$T/iw-fails" ] ;;
*) echo "iw: \$*" >> "$LOG"; exit 1 ;;
esac
EOF
cat > "$B/loginctl" << 'EOF'
#!/bin/sh
case "$*" in
"show-seat seat0 -p ActiveSession --value") echo 2 ;;
"show-session 2 -p User --value") echo 1000 ;;
*) exit 1 ;;
esac
EOF
cat > "$B/getent" << 'EOF'
#!/bin/sh
[ "$*" = "passwd 1000" ] && echo "user:x:1000:1000::/home/user:/bin/bash"
EOF
cat > "$B/setpriv" << 'EOF'
#!/bin/sh
while [ $# -gt 0 ]; do case $1 in --) shift; break ;; -*) shift ;; *) break ;; esac; done
exec "$@"
EOF
cat > "$B/gdbus" << EOF
#!/bin/sh
case "\$*" in
*org.gnome.ScreenSaver.GetActive*) echo "(\$(cat "$T/screensaver"),)" ;;
*) exit 1 ;;
esac
EOF
chmod 755 "$B"/*
export PATH="$B:$PATH" VIBEOS_WIFI_IDLE_ROOT=$R VIBEOS_WIFI_IDLE_TMP=$T/tmp WIFI_IDLE_POLL=0.2

# --- the bytes of one set, as the firmware takes them
sh "$S/vibeos-wifi-idle" --check > "$OUT" 2>&1
said "wlp1s0 (brcmfmac, link 7 2 up): the screen is on; idle would listen every 3 DTIM; pm2_sleep_ret 200" "--check: what it sees"
[ ! -s "$LOG" ] && ok "--check writes nothing" || fail "--check wrote: $(cat "$LOG")"

# --- the daemon: screen on at the start
sh "$S/vibeos-wifi-idle" > "$OUT" 2>&1 &
PID=$!
wait_log 7
has '^wlp1s0 cmd=263 set=1 pm2_sleep_ret c8000000$' "start: pm2_sleep_ret 200 (c8 00 00 00)"
has '^wlp1s0 cmd=263 set=1 bcn_li_dtim 00000000$' "start, screen on: full listening (bcn_li_dtim 0)"
has '^wlp1s0 cmd=263 set=1 pkt_filter_enable d200000000000000$' "start, screen on: filter 210 disabled"
has '^wlp1s0 cmd=263 set=1 pkt_filter_delete d4000000$' "start, screen on: filter 212 deleted"
hasnt 'pkt_filter_add' "screen on: no filter added"

# --- the screen off: idle
n=$(lines); echo true > "$T/screensaver"; wait_log $((n + 10)); sleep 0.5
has '^wlp1s0 cmd=263 set=1 bcn_li_dtim 03000000$' "screen off, DTIM 1, 100 TU: every 3rd DTIM"
has '^wlp1s0 cmd=263 set=1 pkt_filter_mode 01000000$' "screen off: forward on match"
has '^wlp1s0 cmd=263 set=1 pkt_filter_add d2000000000000000000000000000000010000000100$' \
	"filter 210: id 210, pattern type, not negated, offset 0, 1 byte, mask 01, pattern 00 (unicast)"
has '^wlp1s0 cmd=263 set=1 pkt_filter_add d300000000000000000000000000000037000000ffffffffffff000000000000ffff000000000000ff0{66}ff33330000000100000000000086dd0000000000003a0{66}86$' \
	"filter 211: 55 bytes from offset 0, all-nodes IPv6 ICMPv6 type 134 (router advertisement)"
has '^wlp1s0 cmd=263 set=1 pkt_filter_add d40000000000000000000000' "filter 212 added (DHCP)"
has '^wlp1s0 cmd=263 set=1 pkt_filter_add d400000000000000000000000c0000001a000000ffff0{18}ff0{24}ffff08000{18}110{24}0044$' \
	"filter 212: 26 bytes from offset 12, IPv4 UDP to port 68"
has '^wlp1s0 cmd=263 set=1 pkt_filter_enable d300000001000000$' "filter 211 enabled"
said "wlp1s0 idle (the screen is off): beacons every 3 DTIM (DTIM 1, beacon 100 TU), only unicast" "the log says idle and why"
n=$(lines); sleep 1
[ "$(lines)" = "$n" ] && ok "idle: nothing written again while nothing changes" || fail "idle: wrote again: $(tail -n +$((n + 1)) "$LOG")"

# --- a call (a capture PCM runs): full listening, with the screen still off
n=$(lines); printf 'state: RUNNING\nowner_pid   : 4242\n' > "$R/proc/asound/card0/pcm0c/sub0/status"; wait_log $((n + 6)); sleep 0.3
tail -n +$((n + 1)) "$LOG" > "$T/part"
grep -q 'bcn_li_dtim 00000000$' "$T/part" && grep -q 'pkt_filter_enable d200000000000000$' "$T/part" &&
	ok "a capture PCM runs: every DTIM again and the filters off" || fail "a call: $(cat "$T/part")"
said "wlp1s0 full listening (a capture PCM runs)" "the log says why"
n=$(lines); echo closed > "$R/proc/asound/card0/pcm0c/sub0/status"; wait_log $((n + 10)); sleep 0.3
tail -n +$((n + 1)) "$LOG" | grep -q 'bcn_li_dtim 03000000$' && ok "the call over: idle again" || fail "the call over: not idle"

# --- the driver reloaded (a new ifindex): pm2_sleep_ret again, and idle set again in the new firmware
n=$(lines); echo 12 > "$N/ifindex"; wait_log $((n + 11)); sleep 0.3
tail -n +$((n + 1)) "$LOG" > "$T/part"
grep -q 'pm2_sleep_ret c8000000$' "$T/part" && grep -q 'bcn_li_dtim 03000000$' "$T/part" &&
	grep -q 'pkt_filter_add d2' "$T/part" && ok "a reload: pm2_sleep_ret and idle set again" || fail "a reload: $(cat "$T/part")"

# --- the link down: nothing written; up again on an AP with DTIM 3: idle with every DTIM
n=$(lines); echo dormant > "$N/operstate"; echo 3 > "$N/carrier_changes"; sleep 0.8
[ "$(lines)" = "$n" ] && ok "link down: nothing written" || fail "link down: wrote $(tail -n +$((n + 1)) "$LOG")"
printf '\tdtim period:\t3\n\tbeacon int:\t100\n' > "$T/link"
n=$(lines); echo up > "$N/operstate"; echo 4 > "$N/carrier_changes"; wait_log $((n + 11)); sleep 0.3
tail -n +$((n + 1)) "$LOG" > "$T/part"
grep -q 'pm2_sleep_ret c8000000$' "$T/part" && grep -q 'bcn_li_dtim 01000000$' "$T/part" &&
	ok "a new link, DTIM 3: pm2_sleep_ret again, every DTIM (no skip)" || fail "a new link, DTIM 3: $(cat "$T/part")"

# --- the screen on: full listening
n=$(lines); echo false > "$T/screensaver"; wait_log $((n + 6)); sleep 0.3
tail -n +$((n + 1)) "$LOG" | grep -q 'bcn_li_dtim 00000000$' && ok "the screen on: every DTIM again" || fail "the screen on"

# --- a stop while idle: full listening first
echo true > "$T/screensaver"; sleep 1
n=$(lines); kill "$PID"; wait "$PID" 2> /dev/null; PID=
tail -n +$((n + 1)) "$LOG" > "$T/part"
grep -q 'bcn_li_dtim 00000000$' "$T/part" && grep -q 'pkt_filter_delete d2000000$' "$T/part" &&
	ok "a stop while idle: every DTIM and no filters" || fail "a stop: $(cat "$T/part")"

# --- --leave (ExecStopPost=), and another driver's interface
: > "$LOG"; sh "$S/vibeos-wifi-idle" --leave > "$OUT" 2>&1
grep -q 'bcn_li_dtim 00000000$' "$LOG" && ok "--leave: full listening" || fail "--leave: $(cat "$LOG")"
rm "$R/sys/devices/wlan/driver"; mkdir -p "$R/sys/bus/platform/drivers/ath10k_snoc"
ln -s "$R/sys/bus/platform/drivers/ath10k_snoc" "$R/sys/devices/wlan/driver"
: > "$LOG"; timeout 5 sh "$S/vibeos-wifi-idle" > "$OUT" 2>&1; rc=$?
[ $rc = 0 ] && [ ! -s "$LOG" ] && ok "ath10k_snoc: ends at once, nothing written" || fail "ath10k_snoc: rc $rc, $(cat "$LOG")"
said "wlp1s0 is ath10k_snoc's: nothing to set from here" "ath10k_snoc: says so"

echo "$FAILS failure(s)"
exit $FAILS
