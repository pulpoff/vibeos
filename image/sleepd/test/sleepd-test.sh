#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 pulpoff <pashkovsky@gmail.com>
#
# image/sleepd/test/sleepd-test.sh [WORKDIR]: s10e-sleepd with deep sleep, and s10e-deep, on a desk, against a
# fake root. Nothing here needs root or touches the desk's own /sys.
#
# sleepd.c is built for this machine with its desk-test switches (ROOT, AOD_CLOCK, WRITE_FLAGS, FAKE_SUSPEND), and
# runs on two private buses, with mock-bus.py as logind, systemd and the session's screen saver. FAKE_SUSPEND
# (fake-suspend, written below) stands in for the kernel's suspend: it takes the next line of fake/queue ("ERRNO
# SECONDS IRQ"; none: "0 1 129"), notes what the hook had armed at that moment in fake/log, and sleeps. The real
# s10e-deep is the deep_hook, with S10E_DEEP_ROOT on the fake root, and stand-ins for iw, nmcli, rmmod and modprobe.
# Each case prints "ok" or "FAIL" with what it saw; the exit status is the number of failures.
set -u
S=$(cd "$(dirname "$0")/.." && pwd)
T=${1:-$(mktemp -d "${TMPDIR:-/tmp}/sleepd-test.XXXXXX")}
mkdir -p "$T"
T=$(cd "$T" && pwd)
R=$T/root
U=$(id -u)
FAILS=0
PIDS=
rm -rf "${R:?}" "$T/bin" "$T/sleepd.log"
mkdir -p "$R" "$T/bin"
cleanup() { for p in $PIDS; do kill "$p" 2>/dev/null; done; }
trap cleanup EXIT INT TERM
say() { echo "$*"; }
ok() { say "ok   $*"; }
fail() { say "FAIL $*"; FAILS=$((FAILS + 1)); }
check() { # check WHAT COMMAND...: ok when COMMAND succeeds
	w=$1; shift
	if "$@"; then ok "$w"; else fail "$w"; fi
}
# wait_log PATTERN [SECONDS]: PATTERN (grep -E) in the daemon's log after the case's start mark
wait_log() {
	n=0
	while [ $n -lt $((${2:-20} * 10)) ]; do
		tail -n +"$MARK" "$T/sleepd.log" | grep -Eq "$1" && return 0
		sleep 0.1; n=$((n + 1))
	done
	return 1
}
mark() { MARK=$(($(wc -l < "$T/sleepd.log") + 1)); FMARK=$(($(wc -l < "$R/fake/log") + 1)); say "-- $*"; }
since_log() { tail -n +"$MARK" "$T/sleepd.log"; }
since_fake() { tail -n +"$FMARK" "$R/fake/log"; }
v() { cat "$R/$1" 2>/dev/null; }

# ---- the fake root ----
P=sys/module/exynos9820_sleep/parameters
mkdir -p "$R/$P" "$R/sys/module/s10e_mif_sleep/parameters" "$R/sys/module/s3c2410_wdt/parameters" \
	"$R/sys/bus/platform/devices/13d60000.ufs" "$R/sys/bus/spi/drivers/bcm4775-shub" "$R/sys/power" \
	"$R/sys/class/power_supply/max170xx_battery" "$R/sys/class/power_supply/max77705-charger" "$R/sys/class/bluetooth" \
	"$R/sys/class/drm/card0-DSI-1" "$R/sys/kernel/debug/exynos9820-sleep" "$R/proc" "$R/run" "$R/etc" "$R/fake" \
	"$R/run/user/$U" "$R/home/user/.config/systemd/user" "$R/var/lib"
echo 0 > "$R/$P/mode"; echo 1048578 > "$R/$P/eint_wake"; echo 4096 > "$R/$P/wakeup_int_en"; echo N > "$R/$P/pstore_console"
echo 421 > "$R/sys/module/s10e_mif_sleep/parameters/sleep_mhz"
echo N > "$R/sys/module/s3c2410_wdt/parameters/keep_in_suspend"
echo 3 > "$R/sys/bus/platform/devices/13d60000.ufs/spm_lvl"
: > "$R/sys/bus/spi/drivers/bcm4775-shub/bind"; : > "$R/sys/bus/spi/drivers/bcm4775-shub/unbind"
echo '[s2idle] deep' > "$R/sys/power/mem_sleep"; echo 5 > "$R/sys/power/wakeup_count"; echo 0 > "$R/sys/power/pm_wakeup_irq"
echo Battery > "$R/sys/class/power_supply/max170xx_battery/type"; echo 80 > "$R/sys/class/power_supply/max170xx_battery/capacity"
echo USB > "$R/sys/class/power_supply/max77705-charger/type"; echo 0 > "$R/sys/class/power_supply/max77705-charger/online"
echo Off > "$R/sys/class/drm/card0-DSI-1/dpms"
printf 'wakeup stat 00001000, wakeup2 stat 00000000\nAPSOC down 13 -> 14\nMIF down 13 -> 14\nearly wake-ups 0 -> 0\n' \
	> "$R/sys/kernel/debug/exynos9820-sleep/last"
echo '1000.00 900.00' > "$R/proc/uptime"; : > "$R/proc/cmdline"; : > "$R/fake/log"; : > "$R/fake/queue"
mkdir -p "$R/proc/sys/kernel"; echo 7.2.15-s10e-4 > "$R/proc/sys/kernel/osrelease"
cat > "$R/proc/interrupts" << 'EOF'
           CPU0       CPU1
112:         10          0          gpa1   6 Level     max77705
129:         40          0          gpa0   1 Level     s2mps19
131:          5          0  s2mps19-pmic  10 Edge      rtc-alarm0
140:        114          0          gpa2   4 Edge      Power Key
141:       4930          0     GIC-0  73 Level     15920000.modem
162:          0          0          gpa0   7 Level     brcmf_host_wake
EOF

# ---- stand-ins ----
cat > "$T/fake-suspend" << EOF
#!/bin/sh
# fake-suspend STATE: the kernel's suspend, as the queue says
line=\$(head -n 1 "$R/fake/queue")
[ -z "\$line" ] || sed -i 1d "$R/fake/queue"
set -- "\$1" \${line:-0 1 129}
echo "\$1 errno=\$2 mode=\$(cat $R/$P/mode) pstore=\$(cat $R/$P/pstore_console) eint=\$(cat $R/$P/eint_wake) int_en=\$(cat $R/$P/wakeup_int_en) mif=\$(cat $R/sys/module/s10e_mif_sleep/parameters/sleep_mhz) ufs=\$(cat $R/sys/bus/platform/devices/13d60000.ufs/spm_lvl) mem_sleep=\$(cat $R/sys/power/mem_sleep) mark=\$([ -s $R/var/lib/s10e-sleepd/deep-asleep ] && echo yes || echo no)" >> "$R/fake/log"
echo "\$4" > "$R/sys/power/pm_wakeup_irq"
sleep "\$3"
exit "\$2"
EOF
cat > "$T/hook" << EOF
#!/bin/sh
# s10e-deep on the fake root; with $T/slow, prepare takes 2 s. mem_sleep is a plain file here, which the daemon's
# write of "s2idle" leaves as just that: the kernel's file would still list deep
[ "\$1" != prepare ] || [ "\$(cat $R/sys/power/mem_sleep)" != s2idle ] || echo '[s2idle] deep' > $R/sys/power/mem_sleep
if [ "\$1" = prepare ] && [ -e "$T/slow" ]; then touch "$T/in-prepare"; sleep 2; fi
S10E_DEEP_ROOT="$R" S10E_DEEP_WIFI_SETTLE=4 exec "$S/s10e-deep" "\$@"
EOF
cat > "$T/bin/iw" << EOF
#!/bin/sh
[ -e "$R/fake/wifi-ok" ] || exit 1
case "\$*" in *" link") echo "Connected to 00:11:22:33:44:55 (on wlp1s0)" ;; *"station dump") echo "Station 00:11:22:33:44:55" ;; *info) echo "	txpower 20.00 dBm" ;; esac
EOF
cat > "$T/bin/nmcli" << 'EOF'
#!/bin/sh
echo wlp1s0:connected
EOF
cat > "$T/bin/rmmod" << EOF
#!/bin/sh
echo "rmmod \$*" >> "$R/fake/modlog"
EOF
cat > "$T/bin/modprobe" << EOF
#!/bin/sh
echo "modprobe \$*" >> "$R/fake/modlog"
echo \$((\$(cat $R/sys/class/net/wlp1s0/ifindex) + 1)) > $R/sys/class/net/wlp1s0/ifindex
EOF
chmod 755 "$T/fake-suspend" "$T/hook" "$T/bin/"*

conf() { # conf STATE [EXTRA...]
	cat > "$R/etc/s10e-sleepd.conf" << EOF
[sleep]
enabled=true
delay=1
wake_hold=1
wifi_hold=1
aod_clock=true
aod_hold=1
boot_grace=0
poll=1
state=$1
deep_hook=$T/hook
deep_tries=3
deep_backoff=10
EOF
}

# ---- the build ----
cc -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-missing-field-initializers \
	-DGLIB_VERSION_MIN_REQUIRED=GLIB_VERSION_2_74 -DGLIB_VERSION_MAX_ALLOWED=GLIB_VERSION_2_74 \
	-DCONF="\"$R/etc/s10e-sleepd.conf\"" -DNOSLEEP_ARG='"s10e.nosleep"' -DWIFI_WAKE_IRQ='"brcmf_host_wake"' \
	-DROOT="\"$R\"" -DAOD_CLOCK=CLOCK_REALTIME -DWRITE_FLAGS='(O_WRONLY | O_CLOEXEC | O_TRUNC)' \
	-DFAKE_SUSPEND="\"$T/fake-suspend\"" \
	$(pkg-config --cflags gio-2.0 gio-unix-2.0) "$S/sleepd.c" -o "$T/sleepd" $(pkg-config --libs gio-2.0 gio-unix-2.0) ||
	{ echo "build failed"; exit 1; }
# the phones' own builds, with this compiler: no warnings either
for d in 's10e:/etc/s10e-sleepd.conf:s10e.nosleep:brcmf_host_wake' 'r8s:/etc/r8s-sleepd.conf:r8s.nosleep:none'; do
	IFS=: read -r name cf arg irq << X
$d
X
	cc -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-missing-field-initializers \
		-DGLIB_VERSION_MIN_REQUIRED=GLIB_VERSION_2_74 -DGLIB_VERSION_MAX_ALLOWED=GLIB_VERSION_2_74 \
		-DCONF="\"$cf\"" -DNOSLEEP_ARG="\"$arg\"" -DWIFI_WAKE_IRQ="\"$irq\"" \
		$(pkg-config --cflags gio-2.0 gio-unix-2.0) "$S/sleepd.c" -o "$T/$name-sleepd" $(pkg-config --libs gio-2.0 gio-unix-2.0) &&
		ok "builds as $name-sleepd without a warning" || fail "builds as $name-sleepd"
done
sh -n "$S/s10e-deep" && ok "s10e-deep parses" || fail "s10e-deep parses"

# ---- the buses ----
for b in system session; do
	cat > "$T/$b.conf" << EOF
<busconfig>
  <type>session</type>
  <listen>unix:path=$([ $b = system ] && echo "$T/system_bus" || echo "$R/run/user/$U/bus")</listen>
  <auth>EXTERNAL</auth>
  <policy context="default"><allow send_destination="*" eavesdrop="true"/><allow eavesdrop="true"/><allow own="*"/></policy>
</busconfig>
EOF
	dbus-daemon --config-file="$T/$b.conf" --nofork --nopidfile > /dev/null 2>&1 &
	PIDS="$PIDS $!"
done
sleep 0.5
export DBUS_SYSTEM_BUS_ADDRESS="unix:path=$T/system_bus" DBUS_SESSION_BUS_ADDRESS="unix:path=$R/run/user/$U/bus"
python3 -I "$S/test/mock-bus.py" system > "$T/mock-system.log" 2>&1 & PIDS="$PIDS $!"
MOCK_AOD_SHOWING="$R/fake/aod-showing" python3 -I "$S/test/mock-bus.py" session > "$T/mock-session.log" 2>&1 & PIDS="$PIDS $!"
sleep 1.5
screen() { # screen off|on
	[ "$1" = off ] && a=true || a=false
	gdbus call --address "$DBUS_SESSION_BUS_ADDRESS" --dest org.gnome.ScreenSaver --object-path /org/gnome/ScreenSaver \
		--method org.gnome.ScreenSaver.SetActive $a > /dev/null
}
SPID=
start() { # start [ARGS...]: the daemon, with the screen on
	stop
	screen on
	PATH="$T/bin:$PATH" "$T/sleepd" -v "$@" >> "$T/sleepd.log" 2>&1 &
	SPID=$!
	wait_log "following the screen of uid $U" 10 || fail "the daemon did not find the screen"
}
stop() { [ -z "$SPID" ] || { kill "$SPID" 2>/dev/null; wait "$SPID" 2>/dev/null; SPID=; }; }
: > "$T/sleepd.log"; MARK=1; FMARK=1
armed_back() { [ "$(v $P/mode)" = 0 ] && [ "$(v $P/pstore_console)" = N ] && [ "$(v sys/module/s10e_mif_sleep/parameters/sleep_mhz)" = 421 ] &&
	[ "$(v sys/bus/platform/devices/13d60000.ufs/spm_lvl)" = 3 ] && [ "$(v $P/eint_wake)" = 1048578 ] &&
	[ "$(v $P/wakeup_int_en)" = 4096 ] && [ ! -e "$R/run/s10e-deep.state" ]; }

# ---- 1: deep on battery ----
conf deep
mark "1: on battery, nothing connected: deep"
start
check "the start line names deep sleep" wait_log "on: deep sleep when deep_hook says so" 5
screen off
check "a deep sleep, woken by the RTC" wait_log "deep 1\.[0-9] s, woken by IRQ 129 \(s2mps19\)" 15
screen on; sleep 1.5
check "armed during it: mode 3, pstore console on, 0x100002, 0x1500, MIF step off, UFS 5, mem_sleep deep, the mark on disk" \
	sh -c "tail -n +$FMARK '$R/fake/log' | grep -q '^mem errno=0 mode=3 pstore=Y eint=1048578 int_en=5376 mif=0 ufs=5 mem_sleep=deep mark=yes'"
check "all put back after it, mem_sleep s2idle, no mark" sh -c "[ \"\$(cat $R/sys/power/mem_sleep)\" = s2idle ] && [ ! -e $R/var/lib/s10e-sleepd/deep-asleep ]"
check "settings back as they were" armed_back
check "the hub left alone" sh -c "[ ! -s $R/sys/bus/spi/drivers/bcm4775-shub/unbind ] && [ ! -s $R/sys/bus/spi/drivers/bcm4775-shub/bind ]"
check "the hook's line on the PMU's word" wait_log "s10e-deep: slept: PMU wakeup stat 00001000 APSOC down 13->14 MIF down 13->14" 2
echo '[s2idle] deep' > "$R/sys/power/mem_sleep"
mark "1b: the hub still bound (s10e-minimal has not run): s2idle, the hub left alone"
mkdir "$R/sys/bus/spi/drivers/bcm4775-shub/spi1.0"
screen off
check "s2idle, with the reason" wait_log "s2idle \(deep not now: the sensor hub is bound \(s10e-minimal has not taken it down\)\) 1\.[0-9] s" 15
screen on; sleep 1.5
check "not unbound by the hook" sh -c "[ ! -s $R/sys/bus/spi/drivers/bcm4775-shub/unbind ] && [ -d $R/sys/bus/spi/drivers/bcm4775-shub/spi1.0 ]"
rmdir "$R/sys/bus/spi/drivers/bcm4775-shub/spi1.0"
echo '[s2idle] deep' > "$R/sys/power/mem_sleep"

# ---- 2: the charger ----
mark "2: the charger in: s2idle"
echo 1 > "$R/sys/class/power_supply/max77705-charger/online"
screen off
check "s2idle, with the reason" wait_log "s2idle \(deep not now: the charger or a USB cable is in\) 1\.[0-9] s, woken by IRQ 129" 15
screen on; sleep 1.5
check "freeze, nothing armed" sh -c "tail -n +$FMARK '$R/fake/log' | grep -q '^freeze errno=0 mode=0 pstore=N eint=1048578 int_en=4096 mif=421 ufs=3'"
check "nothing changed" armed_back
echo 0 > "$R/sys/class/power_supply/max77705-charger/online"

# ---- 2b: a kernel before 7.2.15-s10e-4 (no EARLY_WAKEUP_DPU: its deep sleeps die at the wake) ----
mark "2b: 7.2.15-s10e-3, the boot menu's previous kernel: s2idle"
echo 7.2.15-s10e-3 > "$R/proc/sys/kernel/osrelease"
screen off
check "s2idle, with the reason" wait_log "s2idle \(deep not now: this kernel \(7\.2\.15-s10e-3\) does not set EARLY_WAKEUP_DPU \(deep sleep from 7\.2\.15-s10e-4 on\)\) 1\.[0-9] s, woken by IRQ 129" 15
screen on; sleep 1.5
check "freeze, nothing armed" sh -c "tail -n +$FMARK '$R/fake/log' | grep -q '^freeze errno=0 mode=0 pstore=N eint=1048578 int_en=4096 mif=421 ufs=3'"
check "no mem at all" sh -c "! tail -n +$FMARK '$R/fake/log' | grep -q '^mem '"
check "nothing changed" armed_back
echo 7.2.15-s10e-4 > "$R/proc/sys/kernel/osrelease"

# ---- 3: Bluetooth ----
mark "3: a Bluetooth device connected: s2idle; Bluetooth on with none: deep"
mkdir -p "$R/sys/class/bluetooth/hci0" "$R/sys/class/bluetooth/hci0:11"
screen off
check "s2idle while connected" wait_log "deep not now: a Bluetooth device is connected" 15
rmdir "$R/sys/class/bluetooth/hci0:11"
check "deep once it is gone" wait_log "deep 1\.[0-9] s, woken by" 15
screen on; sleep 1.5
echo '[s2idle] deep' > "$R/sys/power/mem_sleep"

# ---- 4: Wi-Fi ----
mark "4: Wi-Fi loaded: deep only when it has been up and connected for the settle time"
mkdir -p "$R/sys/module/pcie_exynos9820" "$R/sys/class/net/wlp1s0"
echo 7 > "$R/sys/class/net/wlp1s0/ifindex"; echo up > "$R/sys/class/net/wlp1s0/operstate"; touch "$R/fake/wifi-ok"
echo '1000.00 900.00' > "$R/proc/uptime"
screen off
check "just come up: s2idle" wait_log "deep not now: Wi-Fi came up 0 s ago \(deep after 4 s\)" 15
echo '1005.00 900.00' > "$R/proc/uptime"
check "settled: deep" wait_log "deep 1\.[0-9] s, woken by" 15
check "the chip answered after it" wait_log "s10e-deep: Wi-Fi kept through the sleep, answering \(connected\)" 5
rm "$R/fake/wifi-ok"
echo '1010.00 900.00' > "$R/proc/uptime"
check "a chip that does not answer is reloaded, the time said" wait_log "s10e-deep: Wi-Fi did not answer after the sleep: reloaded, connected [0-9.]+ s after the wake" 25
check "rmmod and modprobe ran" sh -c "grep -q 'modprobe pcie_exynos9820' $R/fake/modlog"
mark "4b: the reloaded Wi-Fi"
check "the reloaded one counts as new: s2idle" wait_log "deep not now: Wi-Fi came up 0 s ago" 15
touch "$R/fake/wifi-ok"
echo down > "$R/sys/class/net/wlp1s0/operstate"; echo '1020.00 900.00' > "$R/proc/uptime"
mark "4c: settled but not connected"
check "loaded, not connected: s2idle" wait_log "deep not now: Wi-Fi is loaded but not connected" 15
echo up > "$R/sys/class/net/wlp1s0/operstate"
touch "$R/run/s10e-minimal.lock"
flock "$R/run/s10e-minimal.lock" sleep 4 & LP=$!
check "s10e-minimal's lock held: s2idle" wait_log "deep not now: Wi-Fi is being loaded or reloaded" 15
wait $LP
ln -s /dev/null "$R/home/user/.config/systemd/user/calls-daemon.service"
check "gateway mode: s2idle" wait_log "deep not now: gateway mode" 15
rm "$R/home/user/.config/systemd/user/calls-daemon.service"
screen on; sleep 1.5
rm -rf "$R/sys/module/pcie_exynos9820" "$R/sys/class/net/wlp1s0"
echo '[s2idle] deep' > "$R/sys/power/mem_sleep"

# ---- 5: the backoff ----
mark "5: three deep sleeps that do not happen: s2idle for deep_backoff, then deep again"
printf '16 0 129\n16 0 129\n16 0 129\n' > "$R/fake/queue"
screen off
check "counted" wait_log "deep: no sleep, errno 16 \(Device or resource busy\), a wakeup event came first \(2 of 3 in a row\)" 15
check "the third: a backoff" wait_log "3 in a row, s2idle for 1 min" 15
check "s2idle in the backoff" wait_log "s2idle 1\.[0-9] s, woken" 10
check "deep again after it (10 s)" wait_log "deep 1\.[0-9] s, woken" 20
printf '95 0 129\n95 0 129\n95 0 129\n' > "$R/fake/queue"
check "an early wake-up counts too, and the next backoff is twice as long" wait_log "the firmware did not take the SoC down: 3 in a row, s2idle for 1 min" 20
screen on; sleep 1.5
kill -USR1 "$SPID"
check "SIGUSR1 tells the backoff" wait_log "deep: s2idle for [0-9]+ s more \(backoff\)" 3
check "settings back after the failures" armed_back
echo '[s2idle] deep' > "$R/sys/power/mem_sleep"

# ---- 6: the screen on while prepare runs ----
start
mark "6: the screen on during prepare: put back, no sleep"
touch "$T/slow"; rm -f "$T/in-prepare"
screen off
n=0; while [ ! -e "$T/in-prepare" ] && [ $n -lt 100 ]; do sleep 0.1; n=$((n + 1)); done
screen on
sleep 4
check "no sleep" sh -c "[ -z \"\$(tail -n +$FMARK '$R/fake/log')\" ]"
check "settings back" armed_back
rm -f "$T/slow"
echo '[s2idle] deep' > "$R/sys/power/mem_sleep"

# ---- 7: a daemon killed in a deep sleep ----
mark "7: the daemon killed in a deep sleep, the same boot: its mark gone and the settings back at the next start"
echo '0 6 129' > "$R/fake/queue"
screen off
n=0; while ! tail -n +"$FMARK" "$R/fake/log" | grep -q '^mem' && [ $n -lt 150 ]; do sleep 0.1; n=$((n + 1)); done
kill -9 "$SPID"; wait "$SPID" 2>/dev/null; SPID=
check "the mark and the hook's state left behind" sh -c "[ -s $R/var/lib/s10e-sleepd/deep-asleep ] && [ -s $R/run/s10e-deep.state ]"
sleep 6
start
check "mark gone" sh -c "[ ! -e $R/var/lib/s10e-sleepd/deep-asleep ]"
check "settings back" armed_back
check "deep not switched off" sh -c "[ ! -e $R/var/lib/s10e-sleepd/deep-off ]"
echo '[s2idle] deep' > "$R/sys/power/mem_sleep"

# ---- 8: a boot that ended in a deep sleep ----
mark "8: the mark of another boot: deep off for good; with an empty battery: not"
stop
printf 'another-boot\n2026-12-19 03:00:00\n80\n' > "$R/var/lib/s10e-sleepd/deep-asleep"
start
check "deep-off written, said" wait_log "deep sleep OFF: the deep sleep begun 2026-12-19 03:00:00 \(battery 80 %\) never came back" 3
check "the start line says s2idle" wait_log "on: s2idle 1 s after" 3
screen off
check "it sleeps s2idle" wait_log "^.*s2idle 1\.[0-9] s, woken" 15
screen on; sleep 1.5
check "freeze, nothing armed" sh -c "! tail -n +$FMARK '$R/fake/log' | grep -q '^mem'"
rm "$R/var/lib/s10e-sleepd/deep-off"
printf 'another-boot\n2026-12-19 03:00:00\n12\n' > "$R/var/lib/s10e-sleepd/deep-asleep"
mark "8b: at 12 % then"
start
check "taken for an empty battery" wait_log "taken for an empty battery" 3
check "no deep-off" sh -c "[ ! -e $R/var/lib/s10e-sleepd/deep-off ]"
check "deep stays on" wait_log "on: deep sleep when" 3

# ---- 9: the AOD's clock ----
mark "9: the AOD up: its clock alarm wakes a deep sleep and is said so"
echo On > "$R/sys/class/drm/card0-DSI-1/dpms"
start --aod-every 10
echo '0 12 131' > "$R/fake/queue"
screen off
check "woken by the AOD's clock" wait_log "deep [0-9.]+ s, woken by IRQ 131 \(rtc-alarm0\): the AOD's clock" 30
screen on; sleep 1.5
echo Off > "$R/sys/class/drm/card0-DSI-1/dpms"
echo '[s2idle] deep' > "$R/sys/power/mem_sleep"
mark "9b: the AOD off, the panel lit for black (its low power mode): the shell's AodShowing false, no clock alarm"
echo On > "$R/sys/class/drm/card0-DSI-1/dpms"
echo false > "$R/fake/aod-showing"
start --aod-every 10
echo '0 12 131' > "$R/fake/queue"
screen off
check "the sleep has no clock alarm" wait_log "sleeping, deep \(wakeup_count [0-9]+\)$" 15
check "woken, not by the AOD's clock" wait_log "deep [0-9.]+ s, woken by IRQ 131 \(rtc-alarm0\)$" 30
screen on; sleep 1.5
echo '[s2idle] deep' > "$R/sys/power/mem_sleep"
mark "9c: the AOD up, the panel's DPMS read Off: the shell's AodShowing true wins"
echo Off > "$R/sys/class/drm/card0-DSI-1/dpms"
echo true > "$R/fake/aod-showing"
start --aod-every 10
echo '0 12 131' > "$R/fake/queue"
screen off
check "woken by the AOD's clock" wait_log "deep [0-9.]+ s, woken by IRQ 131 \(rtc-alarm0\): the AOD's clock" 30
screen on; sleep 1.5
rm -f "$R/fake/aod-showing"
echo '[s2idle] deep' > "$R/sys/power/mem_sleep"

# ---- 10: state=freeze, as the S20 FE and the S10e before ----
mark "10: state=freeze: s2idle as before, the hook never asked"
conf freeze
start
screen off
check "s2idle" wait_log "s2idle 1\.[0-9] s, woken by IRQ 140 \(Power Key\)|s2idle 1\.[0-9] s, woken by IRQ 129" 15
screen on; sleep 1.5
check "no prepare (no s10e-deep line, no mem)" sh -c "! tail -n +$FMARK '$R/fake/log' | grep -q '^mem' && ! tail -n +$MARK '$T/sleepd.log' | grep -q 'not now'"
stop

# ---- 10b: sleeps cancelled on a charger: a wait ----
mark "10b: sleeps cancelled by wakeup events on a charger: cancel_tries tries, then a wait, twice that, no more"
conf freeze
printf 'cancel_tries=3\ncancel_backoff=2\n' >> "$R/etc/s10e-sleepd.conf"
echo 1 > "$R/sys/class/power_supply/max77705-charger/online"
printf '16 0 129\n16 0 129\n16 0 129\n16 0 129\n16 0 129\n16 0 129\n16 0 129\n16 0 129\n16 0 129\n' > "$R/fake/queue"
start
screen off
check "3 cancelled: a wait of 2 s" wait_log "3 sleeps in a row cancelled by wakeup events with the charger in: the next try in 2 s" 15
n1=$(since_fake | grep -c '^freeze errno=16'); sleep 1.5; n2=$(since_fake | grep -c '^freeze errno=16')
check "no try during the wait ($n1 then $n2)" sh -c "[ $n1 = 3 ] && [ $n2 = 3 ]"
check "3 more: twice that" wait_log "the charger in: the next try in 4 s" 15
check "3 more: no longer than that" sh -c "sleep 9; tail -n +$MARK '$T/sleepd.log' | grep -c 'the charger in: the next try in 4 s' | grep -qx 2"
check "then a sleep" wait_log "s2idle 1\.[0-9] s, woken by IRQ 129" 15
check "9 tries in all" sh -c "[ \$(tail -n +$FMARK '$R/fake/log' | grep -c '^freeze errno=16') = 9 ]"
mark "10b: the charger out during a wait: a sleep at once (within poll)"
screen on; sleep 1.5
printf 'cancel_tries=3\ncancel_backoff=20\n' >> "$R/etc/s10e-sleepd.conf"
stop; start
printf '16 0 129\n16 0 129\n16 0 129\n' > "$R/fake/queue"
screen off
check "3 cancelled: a wait of 20 s" wait_log "the charger in: the next try in 20 s" 15
echo 0 > "$R/sys/class/power_supply/max77705-charger/online"
check "the charger out: a sleep within a few seconds" wait_log "s2idle 1\.[0-9] s, woken by IRQ 129" 5
echo 1 > "$R/sys/class/power_supply/max77705-charger/online"
printf '16 0 129\n16 0 129\n16 0 129\n' > "$R/fake/queue"
screen on; sleep 1.5
mark "10b: the screen on during a wait ends it"
screen off
check "3 cancelled: a wait of 20 s again (a sleep in between started it afresh)" wait_log "the charger in: the next try in 20 s" 15
screen on; sleep 1; screen off
check "screen on and off: a sleep at once" wait_log "s2idle 1\.[0-9] s, woken by IRQ 129" 6
mark "10b: on battery, cancelled sleeps are tried again a second later, as before"
screen on; sleep 1.5
echo 0 > "$R/sys/class/power_supply/max77705-charger/online"
printf '16 0 129\n16 0 129\n16 0 129\n16 0 129\n' > "$R/fake/queue"
screen off
check "a sleep after 4 cancelled" wait_log "s2idle 1\.[0-9] s, woken by IRQ 129" 15
check "no wait on battery" sh -c "! tail -n +$MARK '$T/sleepd.log' | grep -q 'the next try in'"
screen on; sleep 1.5
stop

# ---- 11: the hook by itself ----
mark "11: s10e-deep status, and a prepare left with no resume"
S10E_DEEP_ROOT=$R "$S/s10e-deep" status > "$T/status.txt"
check "status" grep -q '^deep sleep: possible now' "$T/status.txt"
cp "$R/sys/kernel/debug/exynos9820-sleep/last" "$T/last.keep"; echo 'No deep sleep yet' > "$R/sys/kernel/debug/exynos9820-sleep/last"
S10E_DEEP_ROOT=$R "$S/s10e-deep" status > "$T/status.txt"
check "status before any deep sleep: the driver's own words" grep -qx 'last: No deep sleep yet' "$T/status.txt"
cp "$T/last.keep" "$R/sys/kernel/debug/exynos9820-sleep/last"
S10E_DEEP_ROOT=$R "$S/s10e-deep" prepare > /dev/null
check "prepare armed" sh -c "[ \"\$(cat $R/$P/mode)\" = 3 ]"
S10E_DEEP_ROOT=$R "$S/s10e-deep" prepare > /dev/null
S10E_DEEP_ROOT=$R "$S/s10e-deep" resume 0 > /dev/null
check "a second prepare first puts the first back; one resume puts all back" armed_back
echo 1 > "$R/sys/class/power_supply/max77705-charger/online"
S10E_DEEP_ROOT=$R "$S/s10e-deep" prepare > "$T/why.txt"; st=$?
check "not now: exit 3 and the reason" sh -c "[ $st = 3 ] && grep -qx 'the charger or a USB cable is in' $T/why.txt"
check "not now changes nothing" armed_back
echo 0 > "$R/sys/class/power_supply/max77705-charger/online"
chmod 000 "$R/sys/module/s10e_mif_sleep/parameters/sleep_mhz" 2>/dev/null
S10E_DEEP_ROOT=$R "$S/s10e-deep" prepare > /dev/null 2>&1; st=$?
chmod 644 "$R/sys/module/s10e_mif_sleep/parameters/sleep_mhz"
check "an unreadable setting: a failure (not 0, not 3), nothing changed" sh -c "[ $st != 0 ] && [ $st != 3 ] && [ ! -e $R/run/s10e-deep.state.new ]"
check "and nothing armed" armed_back
S10E_DEEP_ROOT=$R "$S/s10e-deep" prepare > /dev/null
check "a prepare by hand leaves the mark, this boot's" sh -c "[ \"\$(head -n 1 $R/var/lib/s10e-sleepd/deep-asleep)\" = \"\$(cat /proc/sys/kernel/random/boot_id)\" ]"
S10E_DEEP_ROOT=$R "$S/s10e-deep" resume 0 > /dev/null
check "and its resume removes it" sh -c "[ ! -e $R/var/lib/s10e-sleepd/deep-asleep ]"
S10E_DEEP_ROOT=$R S10E_DEEP_EINT_WAKE=0x184002 "$S/s10e-deep" prepare > /dev/null
check "S10E_DEEP_EINT_WAKE: that eint_wake for a prepare by hand" sh -c "[ \"\$(cat $R/$P/eint_wake)\" = 1589250 ]"
S10E_DEEP_ROOT=$R "$S/s10e-deep" resume 0 > /dev/null
check "and resume puts the old one back" sh -c "[ \"\$(cat $R/$P/eint_wake)\" = 1048578 ]"
mkdir -p "$R/sys/bus/spi/drivers/bcm4775-shub/spi1.0"
S10E_DEEP_ROOT=$R "$S/s10e-deep" prepare > "$T/why.txt"; st=$?
rmdir "$R/sys/bus/spi/drivers/bcm4775-shub/spi1.0"
check "the hub bound: not now, nothing unbound" sh -c "[ $st = 3 ] && grep -q 'sensor hub is bound' $T/why.txt && [ ! -s $R/sys/bus/spi/drivers/bcm4775-shub/unbind ]"
mv "$R/$P/mode" "$R/$P/mode.away"
S10E_DEEP_ROOT=$R "$S/s10e-deep" status > "$T/status.txt"
check "a kernel without it: not now" grep -q '^deep sleep: not now (this kernel has no deep sleep)' "$T/status.txt"
mv "$R/$P/mode.away" "$R/$P/mode"
for k in 7.2.15-s10e-3 7.2.15-s10e-2 ''; do
	echo "$k" > "$R/proc/sys/kernel/osrelease"
	S10E_DEEP_ROOT=$R "$S/s10e-deep" prepare > "$T/why.txt"; st=$?
	check "kernel '$k': not now (exit 3), the reason, nothing armed" sh -c "[ $st = 3 ] && grep -qx 'this kernel (${k:-?}) does not set EARLY_WAKEUP_DPU (deep sleep from 7.2.15-s10e-4 on)' $T/why.txt"
	check "kernel '$k': nothing changed" armed_back
done
rm "$R/proc/sys/kernel/osrelease"
S10E_DEEP_ROOT=$R "$S/s10e-deep" prepare > "$T/why.txt"; st=$?
check "no osrelease to read: not now" sh -c "[ $st = 3 ] && grep -q 'does not set EARLY_WAKEUP_DPU' $T/why.txt"
echo 7.2.15-s10e-4 > "$R/proc/sys/kernel/osrelease"
S10E_DEEP_ROOT=$R "$S/s10e-deep" status > "$T/status.txt"
check "7.2.15-s10e-4: not refused for the kernel" sh -c "grep -q '^deep sleep: ' $T/status.txt && ! grep -q EARLY_WAKEUP_DPU $T/status.txt"

echo
if [ $FAILS = 0 ]; then echo "all passed ($T)"; else echo "$FAILS FAILED ($T: sleepd.log, root/fake/log)"; fi
exit $FAILS
