#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 pulpoff <pashkovsky@gmail.com>
#
# wifi/tests/wifi-idle-test.sh [WORKDIR]: vibeos-wifi-idle on a desk, against a fake root (VIBEOS_WIFI_IDLE_ROOT) and
# stand-ins for iw, ip, mmcli, loginctl, getent, setpriv and gdbus. The iw stand-in decodes each vendor command it is
# given (the dcmd header, the iovar's name and value bytes) into a log, which the cases read, keeps the int iovars set
# (fw/NAME) and answers gets from them as brcmfmac does; gdbus's and ip's monitors print what the cases append to
# ss-events and ip-events. No root, no Wi-Fi, nothing of the desk's own /sys. Each case prints "ok" or "FAIL"; the
# exit status is the number of failures. Each case waits for the sets it expects, up to a limit, then for the sets to
# stop; with VIBEOS_TEST_EMULATED=1 (an arm64 build under qemu-user, where each program started costs ~0.1 s) the
# daemon's tick is 3 s and every wait 12 times as long.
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
rm -rf "${R:?}" "${B:?}" "${T:?}/fw" "$LOG" "$OUT" "$T/monitor-up" "$T/ip-up"
mkdir -p "$R" "$B" "$T/fw"
: > "$LOG"
cleanup() { [ -z "$PID" ] || kill -- -"$PID" 2> /dev/null; }
trap cleanup EXIT INT TERM
ok() { echo "ok   $*"; }
fail() { echo "FAIL $*"; FAILS=$((FAILS + 1)); }
# has PATTERN WHAT: the iw log has a line matching PATTERN (grep -E)
has() { if grep -q -E "$1" "$LOG"; then ok "$2"; else fail "$2 (no /$1/ in $LOG)"; fi; }
hasnt() { if grep -q -E "$1" "$LOG"; then fail "$2 (/$1/ in $LOG)"; else ok "$2"; fi; }
said() { if grep -q -F "$1" "$OUT"; then ok "$2"; else fail "$2 (no \"$1\" in $OUT)"; fi; }
lines() { wc -l < "$LOG"; }
# sets N: the log's sets after its line N
sets() { tail -n +$(($1 + 1)) "$LOG" | grep ' set=1 '; }
if [ "${VIBEOS_TEST_EMULATED:-0}" = 1 ]; then
	TICK=3 WAITS=600 QUIET=2 WIN=8 GONE=3
else
	TICK=0.5 WAITS=50 QUIET=0.3 WIN=1.3 GONE=0.6
fi
# wait_sets N K: up to WAITS tenths of a second for K sets after line N, then (quiet) until no more come
wait_sets() {
	i=0; while [ $i -lt $WAITS ] && [ "$(sets "$1" | wc -l)" -lt "$2" ]; do sleep 0.1; i=$((i + 1)); done
	quiet
}
# quiet: until QUIET s pass with no new set (the ticks' gets do not count)
quiet() {
	a=$(sets 0 | wc -l)
	while sleep $QUIET; b=$(sets 0 | wc -l); [ "$b" != "$a" ]; do a=$b; done
}
# up FILE: up to WAITS tenths of a second for a stand-in's monitor to have started (it touches FILE)
up() { i=0; while [ $i -lt $WAITS ] && [ ! -e "$1" ]; do sleep 0.1; i=$((i + 1)); done; [ -e "$1" ]; }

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
echo 2000 > "$T/fw/pm2_sleep_ret"
: > "$T/ss-events"; : > "$T/ip-events"
echo "No calls were found" > "$T/calls"

# the stand-ins: WT is the test's folder
cat > "$B/iw" << 'EOF'
#!/bin/sh
# iw dev IF vendor send 0x001018 0x1 FILE: a set, logged "IF cmd=N set=S NAME HEX" ("IF cmd=N set=S - HEX" for a
# dcmd that is no iovar); an int iovar is kept in fw/NAME. iw dev IF vendor recvbin 0x001018 0x1 FILE: a get, logged
# "IF get NAME" and answered from fw/NAME as brcmfmac answers (BRCMF_NLATTR_DATA with the 64-byte buffer). iw dev IF
# link. Only od is started, the shell takes the bytes apart: under qemu-user each program started costs ~0.1 s
case "$3" in
link) echo "Connected to 3c:a6:2f:13:f4:70 (on $2)"; while IFS= read -r l; do echo "$l"; done < "$WT/link" ;;
vendor)
	[ "$5 $6" = "0x001018 0x1" ] || { echo "iw: $*" >> "$WT/iw.log"; exit 1; }
	ifc=$2 op=$4
	set -- $(od -An -v -tx1 "$7")
	cmd=$((0x$4$3$2$1)) len=$((0x$8$7$6$5)) off=$((0x${12}${11}${10}$9)) set=$((0x${16}${15}${14}${13}))
	shift 20
	n=$# inname=1 name= body= val= vb=
	for b; do
		body=$body$b
		if [ -n "$inname" ]; then
			if [ "$b" = 00 ]; then inname=; else name="$name\\$((0x$b >> 6))$((0x$b >> 3 & 7))$((0x$b & 7))"; fi
		else
			val=$val$b vb="$b $vb"
		fi
	done
	name=$(printf "$name")
	case $op in
	recvbin)
		[ "$cmd $set $len $off" = "262 0 64 20" ] || { echo "$ifc BAD get $cmd $set $len $off" >> "$WT/iw.log"; exit 1; }
		echo "$ifc get $name" >> "$WT/iw.log"
		v=0; [ ! -e "$WT/fw/$name" ] || read -r v < "$WT/fw/$name"
		o= i=0
		while [ $i -lt 4 ]; do b=$((v & 255)); o="$o\\$((b >> 6))$((b >> 3 & 7))$((b & 7))"; v=$((v >> 8)) i=$((i + 1)); done
		i=0; while [ $i -lt 60 ]; do o="$o\\000"; i=$((i + 1)); done
		printf "\\104\\000\\002\\000$o" ;;
	send)
		[ "$n" = "$len" ] && [ "$off" = 20 ] || { echo "$ifc BAD len=$len off=$off n=$n" >> "$WT/iw.log"; exit 1; }
		if [ "$cmd" = 263 ]; then
			echo "$ifc cmd=263 set=$set $name $val" >> "$WT/iw.log"
			if [ ${#val} = 8 ]; then set -- $vb; echo $((0x$1$2$3$4)) > "$WT/fw/$name"; fi
		else
			echo "$ifc cmd=$cmd set=$set - $body" >> "$WT/iw.log"
		fi ;;
	*) echo "iw: $*" >> "$WT/iw.log"; exit 1 ;;
	esac ;;
*) echo "iw: $*" >> "$WT/iw.log"; exit 1 ;;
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
# the screen saver: GetActive answers from screensaver; monitor prints, as gdbus does, the name's owner once it
# listens, then what ss-events gets from then on (from its size before: nothing appended meanwhile is lost), and
# touches monitor-up for the cases
cat > "$B/gdbus" << 'EOF'
#!/bin/sh
case "$*" in
*org.gnome.ScreenSaver.GetActive*) read -r v < "$WT/screensaver"; echo "($v,)" ;;
"monitor --session -d org.gnome.ScreenSaver -o /org/gnome/ScreenSaver")
	s=$(wc -c < "$WT/ss-events")
	echo "Monitoring signals on object /org/gnome/ScreenSaver owned by org.gnome.ScreenSaver"
	echo "The name org.gnome.ScreenSaver is owned by :1.7"
	: > "$WT/monitor-up"
	exec tail -c +$((s + 1)) -f "$WT/ss-events" ;;
*) exit 1 ;;
esac
EOF
cat > "$B/ip" << 'EOF'
#!/bin/sh
[ "$*" = "-o monitor link" ] || exit 1
s=$(wc -c < "$WT/ip-events")
: > "$WT/ip-up"
exec tail -c +$((s + 1)) -f "$WT/ip-events"
EOF
cat > "$B/mmcli" << 'EOF'
#!/bin/sh
[ "$*" = "-m any --voice-list-calls" ] || exit 1
while IFS= read -r l; do echo "$l"; done < "$WT/calls"
EOF
sed -i "s|\$WT|$T|g" "$B"/*	# the folder spelled out: setpriv's stand-in runs gdbus with env -i, as the real one
chmod 755 "$B"/*
export PATH="$B:$PATH" VIBEOS_WIFI_IDLE_ROOT=$R VIBEOS_WIFI_IDLE_TMP=$T/tmp WIFI_IDLE_TICK=$TICK WIFI_IDLE_RETRY=0.2
# screen on|off: the screen saver's state, and its signal
screen() {
	case $1 in on) v=false ;; off) v=true ;; esac
	echo $v > "$T/screensaver"
	echo "/org/gnome/ScreenSaver: org.gnome.ScreenSaver.ActiveChanged ($v,)" >> "$T/ss-events"
}
link_event() { echo "7: wlp1s0: <BROADCAST,MULTICAST,UP,LOWER_UP> mtu 1500 state $1" >> "$T/ip-events"; }

# --- --check: what it sees, with only a get
sh "$S/vibeos-wifi-idle" --check > "$OUT" 2>&1
said "wlp1s0 (brcmfmac, link 7 2 up): the screen is on; idle would listen every 3 DTIM; pm2_sleep_ret 200 (now 2000)" \
	"--check: what it sees, the chip's pm2_sleep_ret read back"
[ -z "$(sets 0)" ] && ok "--check sets nothing" || fail "--check set: $(sets 0)"

# --- the daemon, in a session of its own: the screen on at the start
: > "$LOG"
setsid sh "$S/vibeos-wifi-idle" > "$OUT" 2>&1 &
PID=$!
wait_sets 0 8
up "$T/monitor-up" && up "$T/ip-up" && ok "the screen saver's and the link's monitors run" || fail "no monitor after $((WAITS / 10)) s"
has '^wlp1s0 cmd=263 set=1 pm2_sleep_ret c8000000$' "start: pm2_sleep_ret 200 (c8 00 00 00)"
has '^wlp1s0 cmd=263 set=1 bcn_li_dtim 00000000$' "start, screen on: full listening (bcn_li_dtim 0)"
has '^wlp1s0 cmd=263 set=1 pkt_filter_enable d200000000000000$' "start, screen on: filter 210 disabled"
has '^wlp1s0 cmd=263 set=1 pkt_filter_delete d4000000$' "start, screen on: filter 212 deleted"
hasnt 'pkt_filter_add' "screen on: no filter added"

# --- the screen off: idle, at the signal
n=$(lines); screen off; wait_sets $n 11
has '^wlp1s0 cmd=263 set=1 bcn_li_dtim 03000000$' "screen off, DTIM 1, 100 TU: every 3rd DTIM"
has '^wlp1s0 cmd=263 set=1 pkt_filter_mode 01000000$' "screen off: forward on match"
has '^wlp1s0 cmd=263 set=1 pkt_filter_add d2000000000000000000000000000000010000000100$' \
	"filter 210: id 210, pattern type, not negated, offset 0, 1 byte, mask 01, pattern 00 (unicast)"
has '^wlp1s0 cmd=263 set=1 pkt_filter_add d300000000000000000000000000000037000000ffffffffffff000000000000ffff000000000000ff0{66}ff33330000000100000000000086dd0000000000003a0{66}86$' \
	"filter 211: 55 bytes from offset 0, all-nodes IPv6 ICMPv6 type 134 (router advertisement)"
has '^wlp1s0 cmd=263 set=1 pkt_filter_add d400000000000000000000000c0000001a000000ffff0{18}ff0{24}ffff08000{18}110{24}0044$' \
	"filter 212: 26 bytes from offset 12, IPv4 UDP to port 68"
has '^wlp1s0 cmd=263 set=1 pkt_filter_enable d300000001000000$' "filter 211 enabled"
said "wlp1s0 idle (the screen is off): beacons every 3 DTIM (DTIM 1, beacon 100 TU), only unicast" "the log says idle and why"
n=$(lines); sleep $WIN
[ -z "$(sets $n)" ] && ok "idle: nothing set again while nothing changes (the ticks only read)" || fail "idle: set again: $(sets $n)"
tail -n +$((n + 1)) "$LOG" | grep -q 'get pm2_sleep_ret' && ok "each tick reads pm2_sleep_ret back" || fail "no read-back"

# --- a VoIP call (a capture PCM runs), with the screen still off: full listening at the next tick
n=$(lines); printf 'state: RUNNING\nowner_pid   : 4242\n' > "$R/proc/asound/card0/pcm0c/sub0/status"; wait_sets $n 7
sets $n > "$T/part"
grep -q 'bcn_li_dtim 00000000$' "$T/part" && grep -q 'pkt_filter_enable d200000000000000$' "$T/part" &&
	ok "a capture PCM runs: every DTIM again and the filters off" || fail "a VoIP call: $(cat "$T/part")"
said "wlp1s0 full listening (a capture PCM runs)" "the log says why"
n=$(lines); echo closed > "$R/proc/asound/card0/pcm0c/sub0/status"; wait_sets $n 11
sets $n | grep -q 'bcn_li_dtim 03000000$' && ok "the VoIP call over: idle again" || fail "the VoIP call over: not idle"

# --- a cellular call (ModemManager's; no PCM: the S10 family's call audio is the A-Box's): full listening
n=$(lines); echo "    /org/freedesktop/ModemManager1/Call/3 incoming (active)" > "$T/calls"; wait_sets $n 7
sets $n | grep -q 'bcn_li_dtim 00000000$' && ok "a ModemManager call: every DTIM again" || fail "a ModemManager call: $(sets $n)"
said "wlp1s0 full listening (a call)" "the log says a call"
n=$(lines); echo "No calls were found" > "$T/calls"; wait_sets $n 11
sets $n | grep -q 'bcn_li_dtim 03000000$' && ok "the cellular call over: idle again" || fail "the cellular call over: not idle"

# --- the chip reset behind its back (a resume, a power save set again): everything set again at the next tick
n=$(lines); echo 2000 > "$T/fw/pm2_sleep_ret"; wait_sets $n 12
sets $n > "$T/part"
grep -q 'pm2_sleep_ret c8000000$' "$T/part" && grep -q 'bcn_li_dtim 03000000$' "$T/part" && grep -q 'pkt_filter_add d3' "$T/part" &&
	ok "pm2_sleep_ret read back as 2000: it and idle set again" || fail "a reset: $(cat "$T/part")"
said "wlp1s0: pm2_sleep_ret was 2000: everything set again" "the log says so"

# --- the driver reloaded (a new ifindex, the kernel's link event): pm2_sleep_ret and idle again, at the event
n=$(lines); echo 12 > "$N/ifindex"; link_event UP; wait_sets $n 12
sets $n > "$T/part"
grep -q 'pm2_sleep_ret c8000000$' "$T/part" && grep -q 'bcn_li_dtim 03000000$' "$T/part" &&
	grep -q 'pkt_filter_add d2' "$T/part" && ok "a reload: pm2_sleep_ret and idle set again" || fail "a reload: $(cat "$T/part")"

# --- the link down: nothing set; up again on an AP with DTIM 3: idle with every DTIM
n=$(lines); echo dormant > "$N/operstate"; echo 3 > "$N/carrier_changes"; link_event DORMANT; sleep $WIN
[ -z "$(sets $n)" ] && ok "link down: nothing set" || fail "link down: set $(sets $n)"
printf '\tdtim period:\t3\n\tbeacon int:\t100\n' > "$T/link"
n=$(lines); echo up > "$N/operstate"; echo 4 > "$N/carrier_changes"; link_event UP; wait_sets $n 12
sets $n > "$T/part"
grep -q 'pm2_sleep_ret c8000000$' "$T/part" && grep -q 'bcn_li_dtim 01000000$' "$T/part" &&
	ok "a new link, DTIM 3: pm2_sleep_ret again, every DTIM (no skip)" || fail "a new link, DTIM 3: $(cat "$T/part")"

# --- the screen on: full listening at once, at the signal (well inside a tick)
n=$(lines); screen on; wait_sets $n 7
sets $n | grep -q 'bcn_li_dtim 00000000$' && ok "the screen on: every DTIM again, at the signal" || fail "the screen on: $(sets $n)"

# --- a stop while idle: full listening first, its watchers gone
n=$(lines); screen off; wait_sets $n 11
n=$(lines); kill "$PID"; i=0; while [ $i -lt $WAITS ] && kill -0 "$PID" 2> /dev/null; do sleep 0.1; i=$((i + 1)); done
kill -0 "$PID" 2> /dev/null && fail "a stop: still running after $((WAITS / 10)) s" || ok "a stop: ends"
sets $n > "$T/part"
grep -q 'bcn_li_dtim 00000000$' "$T/part" && grep -q 'pkt_filter_delete d2000000$' "$T/part" &&
	ok "a stop while idle: every DTIM and no filters" || fail "a stop: $(cat "$T/part")"
sleep $GONE
left=$(ps -o pid=,args= -s "$PID" 2> /dev/null)
[ -z "$left" ] && ok "a stop: no watcher left" || fail "a stop: left $(echo "$left" | tr '\n' ';')"
[ -z "$left" ] || kill -- -"$PID" 2> /dev/null
PID=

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
