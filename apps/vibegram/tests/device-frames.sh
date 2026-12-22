#!/bin/sh
# VibeGram's chat speed test on a phone or tablet, under GTK's default renderer, Vulkan and GL: the vibegram-frames
# lines (frame gaps, the renderer, each part of a frame's work, the GPU's time as the kernel counts it, the late frames
# one by one), the GPU's time for the frame as drawn again without each part (vibegram-gpu), GDK's and GSK's lines on
# the renderer, and the GPU's and CPUs' frequencies and the GPU's temperature every 100 ms; in a run of their own, as
# printing them costs time, GSK's offscreens and clip masks (GSK_DEBUG=fallback), the programs (GL) or pipelines
# (Vulkan) it made before the scroll and in it (GSK_DEBUG=shaders), and the warm-up's steps (vg-warm); and a run of
# each renderer in WARM_OFF without the warm-up, to compare.
#
#   sh device-frames.sh        as root (it runs VibeGram as the session's user) or as that user, in a session
#
# On the fake backend, with its own folders and the settings in memory, on a session bus of its own that starts no
# service (run, below): the account and VibeGram's own settings are not touched, and VibeGram may be running. If the
# session's accessibility bus changed all the same, summary.txt begins with a warning and how to repair it.
# Everything goes to /var/tmp/vibegram-frames (OUT=), a summary is printed and kept there as summary.txt, and the lot
# is packed into /var/tmp/vibegram-frames.tar.gz.
#   RENDERERS="default vulkan gl"   ROUNDS=2 (measured runs of each)   SECONDS_=10 (of scrolling)   SPEED=3000 (px/s)
#   LIST=1 scrolls the chat list first too.   WARM_OFF="gl" (renderers also run once without the warm-up)
set -u
OUT=${OUT:-/var/tmp/vibegram-frames}
RENDERERS=${RENDERERS:-default vulkan gl}
ROUNDS=${ROUNDS:-2}
SECONDS_=${SECONDS_:-10}
SPEED=${SPEED:-3000}
LIST=${LIST:-0}
WARM_OFF=${WARM_OFF-gl}
SELF=$(readlink -f "$0")
cd /var/tmp || exit 1   # the session's user may not enter root's folder

if [ "$(id -u)" = 0 ] && [ -z "${VG_AS_USER:-}" ]; then
	VG_UID=
	for d in /run/user/*; do
		[ -S "$d/${WAYLAND_DISPLAY:-wayland-0}" ] && { VG_UID=${d##*/}; break; }
	done
	[ -n "$VG_UID" ] || { echo "no Wayland session found in /run/user" >&2; exit 1; }
	VG_USER=$(id -nu "$VG_UID")
	mkdir -p "$OUT" && chown "$VG_USER" "$OUT"
	# panfrost counts a process's GPU time only while its profiling is on: on for the runs, then as it was
	PROF=
	for p in /sys/bus/platform/drivers/panfrost/*/profiling; do
		[ -w "$p" ] || continue
		PROF=$p; PROF_WAS=$(cat "$p"); echo 1 > "$p"
	done
	runuser -u "$VG_USER" -- env VG_AS_USER=1 OUT="$OUT" RENDERERS="$RENDERERS" ROUNDS="$ROUNDS" \
		SECONDS_="$SECONDS_" SPEED="$SPEED" LIST="$LIST" WARM_OFF="$WARM_OFF" XDG_RUNTIME_DIR="/run/user/$VG_UID" \
		WAYLAND_DISPLAY="${WAYLAND_DISPLAY:-wayland-0}" sh "$SELF"
	status=$?
	[ -n "$PROF" ] && echo "$PROF_WAS" > "$PROF"
	exit $status
fi

export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/$(id -u)}
export WAYLAND_DISPLAY=${WAYLAND_DISPLAY:-wayland-0}
mkdir -p "$OUT" || exit 1
rm -f "$OUT"/* "$OUT.tar.gz"
command -v vibeos-vibegram > /dev/null || { echo "vibeos-vibegram is not installed" >&2; exit 1; }

# ---- the device ----
GPUS=
for d in /sys/class/devfreq/*; do
	case "${d##*/}" in *gpu*|*kgsl*|*mali*|*GPU*) GPUS="$GPUS $d" ;; esac
done
GPU_TEMPS=
for z in /sys/class/thermal/thermal_zone*; do
	t=$(cat "$z/type" 2>/dev/null)
	case "$t" in *gpu*|*GPU*|*g3d*|*G3D*) GPU_TEMPS="$GPU_TEMPS $z/temp" ;; esac
done
CPUS=$(ls -d /sys/devices/system/cpu/cpufreq/policy* 2>/dev/null)
{
	echo "== $(date -Is) $(uname -n) $(uname -r)"
	dpkg-query -W -f '${Package} ${Version}\n' vibeos-vibegram libgtk-4-1 libgl1-mesa-dri mesa-vulkan-drivers \
		2> /dev/null
	for c in /sys/class/drm/renderD*; do
		[ -e "$c/device/driver" ] && echo "${c##*/}: $(basename "$(readlink -f "$c/device/driver")")"
	done
	for d in $GPUS; do
		echo "GPU $d: governor $(cat "$d/governor" 2>/dev/null), $(cat "$d/min_freq" 2>/dev/null)-$(cat \
			"$d/max_freq" 2>/dev/null) Hz, available: $(cat "$d/available_frequencies" 2>/dev/null)"
	done
	[ -n "$GPUS" ] || echo "no GPU in /sys/class/devfreq: $(ls /sys/class/devfreq 2>/dev/null | tr '\n' ' ')"
	for c in $CPUS; do
		echo "CPU ${c##*/} ($(cat "$c/related_cpus")): $(cat "$c/scaling_governor"), up to $(cat \
			"$c/scaling_max_freq") kHz"
	done
	echo "GPU temperatures from:$GPU_TEMPS"
} > "$OUT/device.txt" 2>&1

# every 100 ms: uptime, each GPU's Hz, each CPU policy's kHz, the GPU's hottest zone (m°C)
sample () {
	while :; do
		read up idle < /proc/uptime
		line=$up
		for d in $GPUS; do read f < "$d/cur_freq"; line="$line $f"; done
		for c in $CPUS; do read f < "$c/scaling_cur_freq"; line="$line $f"; done
		hot=0
		for t in $GPU_TEMPS; do read v < "$t" && [ "$v" -gt "$hot" ] && hot=$v; done
		echo "$line $hot"
		sleep 0.1
	done
}

# Each run has a session bus of its own (dbus-run-session) that starts no service. On one that started the session's
# services, the portal GTK asks for started its GTK backend, which started an accessibility bus of its own: that took
# the session's $XDG_RUNTIME_DIR/at-spi/bus over and deleted it as the run ended, so no app started afterwards could
# register on the session's (the shell's back gesture found no Back button and fell through to Escape); the documents
# portal (its FUSE folder in $XDG_RUNTIME_DIR/doc) and gvfs's daemon were started the same way. GTK_A11Y=none and
# NO_AT_BRIDGE=1 are in the bus's own environment too, for anything started on it.
BUS_CONF=$OUT/bus.conf
cat > "$BUS_CONF" << 'END'
<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN"
 "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig>
  <type>session</type>
  <keep_umask/>
  <listen>unix:tmpdir=/tmp</listen>
  <auth>EXTERNAL</auth>
  <policy context="default">
    <allow send_destination="*" eavesdrop="true"/>
    <allow eavesdrop="true"/>
    <allow own="*"/>
  </policy>
</busconfig>
END

# the session's accessibility bus (its folder's names and inodes), to see that no run took it over or deleted it
at_spi () {
	ls -Ai "$XDG_RUNTIME_DIR/at-spi/" 2>&1 | sort
}
AT_SPI_BEFORE=$(at_spi)
AT_SPI_LOST=

# NAME RENDERER GSK_DEBUG STEPS [VAR=VALUE...]
run () {
	name=$1 renderer=$2 gsk=$3 steps=$4
	shift 4
	sample > "$OUT/$name.freq" 2> /dev/null &
	sampler=$!
	if [ "$renderer" = default ]; then set -- env -u GSK_RENDERER "$@"; else set -- env GSK_RENDERER="$renderer" "$@"; fi
	"$@" GSETTINGS_BACKEND=memory GTK_A11Y=none NO_AT_BRIDGE=1 VIBEGRAM_FAKE=1 VIBEGRAM_FAKE_LOGGED_IN=1 \
		VIBEGRAM_FAKE_LIVE=3 GSK_DEBUG="$gsk" GDK_DEBUG=misc,opengl,vulkan VIBEGRAM_START="$steps" \
		timeout 180 dbus-run-session --config-file="$BUS_CONF" -- vibeos-vibegram > "$OUT/$name.log" 2>&1
	kill "$sampler" 2> /dev/null
	wait "$sampler" 2> /dev/null
	if [ -z "$AT_SPI_LOST" ] && [ "$(at_spi)" != "$AT_SPI_BEFORE" ]; then
		AT_SPI_LOST=$name
		echo "WARNING: the session's accessibility bus changed in the run $name (see summary.txt)" >&2
	fi
}

scroll="ready;wait:1500"
[ "$LIST" = 1 ] && scroll="$scroll;scroll:list:$SECONDS_:$SPEED"
scroll="$scroll;chat:0;wait:1500;scroll:chat:$SECONDS_:$SPEED"
for r in $RENDERERS; do
	i=1
	while [ "$i" -le "$ROUNDS" ]; do
		echo "$r, run $i..."
		nodes=
		[ "$i" = 1 ] && nodes=";nodes:$OUT/$r.node"
		run "$r-$i" "$r" renderer "$scroll;wait:500;bench:15$nodes;quit"
		i=$((i + 1))
	done
	case " $WARM_OFF " in
	*" $r "*)
		echo "$r, without the warm-up..."
		run "$r-nowarm" "$r" renderer "$scroll;quit" VIBEGRAM_WARM=0 ;;
	esac
	echo "$r, GSK's offscreens and shaders..."
	run "$r-debug" "$r" fallback,shaders "ready;wait:1500;chat:0;wait:1500;scroll:chat:3:$SPEED;quit" \
		VIBEGRAM_WARM_TRACE=1
done
if command -v gtk4-rendernode-tool > /dev/null; then
	for r in $RENDERERS; do
		[ -s "$OUT/$r.node" ] || continue
		set -- --renderer=vulkan
		[ "$r" = default ] && set --
		[ "$r" = gl ] && set -- --renderer=gl
		gtk4-rendernode-tool benchmark "$@" --runs=30 "$OUT/$r.node" > "$OUT/$r-rendernode.txt" 2>&1
	done
fi

# ---- the summary ----
{
	if [ -n "$AT_SPI_LOST" ] || [ "$(at_spi)" != "$AT_SPI_BEFORE" ]; then
		echo "!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!"
		echo "WARNING: the session's accessibility bus ($XDG_RUNTIME_DIR/at-spi/) changed during the test"
		echo "(first seen after the run ${AT_SPI_LOST:-?}). Apps started from now on cannot register on it, and the shell's"
		echo "back gesture finds no Back button in them. Repair it as the session's user:"
		echo "    systemctl --user restart at-spi-dbus-bus.service"
		echo "(as root: runuser -u $(id -nu) -- env XDG_RUNTIME_DIR=$XDG_RUNTIME_DIR systemctl --user restart \\"
		echo "    at-spi-dbus-bus.service)"
		now=$(at_spi)
		echo "before: $(echo "${AT_SPI_BEFORE:-nothing}" | tr '\n' ' ')"
		echo "after:  $(echo "${now:-nothing}" | tr '\n' ' ')"
		echo "!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!"
		echo
	fi
	cat "$OUT/device.txt"
	for r in $RENDERERS; do
		runs=
		i=1
		while [ "$i" -le "$ROUNDS" ]; do runs="$runs $r-$i"; i=$((i + 1)); done
		[ -s "$OUT/$r-nowarm.log" ] && runs="$runs $r-nowarm"
		for n in $runs; do
			echo; echo "== $n"
			grep -E "^vibegram-(frames|gpu)" "$OUT/$n.log" || tail -15 "$OUT/$n.log"
			grep -iE "renderer|vulkan|opengl|egl|gl version|using " "$OUT/$n.log" | grep -v "^vibegram-" |
				sort | uniq -c | sort -rn | head -12
			# the GPU's frequency (first column after the uptime), its hottest zone (the last)
			awk -v gpus="$(echo $GPUS | wc -w)" 'gpus > 0 && NF > 1 {
					f = $2; n++; s += f; if (n == 1 || f < lo) lo = f; if (f > hi) hi = f; seen[f]++; t = $NF
					if (n == 1) t0 = t }
				END { if (!n) { print "no GPU frequency"; exit }
					printf "GPU MHz: min %.0f mean %.0f max %.0f over %d samples (", lo / 1e6, s / n / 1e6, hi / 1e6, n
					k = 0; for (f in seen) printf "%s%.0f: %d%%", k++ ? ", " : "", f / 1e6, 100 * seen[f] / n
					printf "); GPU zone %.1f -> %.1f C\n", t0 / 1000, t / 1000 }' "$OUT/$n.freq"
		done
		echo; echo "== $r, GSK_DEBUG=fallback,shaders over 3 s of the chat"
		grep -E "^vibegram-frames: chat(:| late)" "$OUT/$r-debug.log" | sed 's/; TDLib.*//'
		awk '/vibegram-mark: .*scroll starts/ { s = 1 } /vibegram-mark: .*scroll ended/ { s = 0 }
			/vibegram-mark: warm-up step / { v = $(NF - 1) + 0; warm += v; steps++; if (v > 8.3) over++
				if (v > most) { most = v; what = $0; sub (/.*step [0-9]+, /, "", what); sub (/: [0-9.]+ ms$/, "", what) } }
			/vibegram-mark: warm-up font / { v = $(NF - 1) + 0; fms += v; fonts++
				if (v > fmost) { fmost = v; fwhat = $0; sub (/.*font /, "", fwhat); sub (/: [0-9.]+ ms$/, "", fwhat) } }
			/Offscreening node|needs clip mask|needs to draw clip mask/ {
				k = index ($0, "Offscreening") ? substr ($0, index ($0, "Offscreening")) : substr ($0, index ($0, "push_clip"))
				if (s) off[k]++; else offb++ }
			# a program (GL: the source of its fragment shader follows, with its variant: clip/colour states/variation) or a
			# pipeline (Vulkan: its variant, with the blend and the format, on the line)
			/: fragment [0-9]+, / { gl = $0; sub (/.*: fragment [0-9]+, /, "", gl); sub (/:.*/, "", gl); gl_s = s; next }
			gl != "" && /#define GSK_FLAGS / { fl = $NF; sub (/u$/, "", fl) }
			gl != "" && /#define GSK_COLOR_STATES / { cs = $NF; sub (/u$/, "", cs) }
			gl != "" && /#define GSK_VARIATION / { va = $NF; sub (/u$/, "", va)
				if (gl_s) { made++; in_[gl " " fl "/" cs "/" va]++ } else before++
				gl = "" }
			/Create Vulkan pipeline \(/ {
				k = substr ($0, index ($0, "Create Vulkan pipeline (") + 24); sub (/\).*/, "", k); sub (/, /, " ", k)
				if (s) { made++; in_[k]++ } else before++ }
			END {
				printf "the warm-up: %d steps, %.0f ms in all, %d over 8.3 ms, the longest %.1f ms (%s)\n", steps, warm, over,
					most, what
				printf "its fonts: %d laid out, %.0f ms in all, the longest %.1f ms (%s)\n", fonts, fms, fmost, fwhat
				printf "GSK programs (GL) or pipelines (Vulkan) made: %d before the scroll, %d in it", before, made
				for (k in in_) printf " %s %d", k, in_[k]
				printf "\noffscreens and clip masks: %d before the scroll; in it:", offb
				for (k in off) printf " %s %d,", k, off[k]
				printf "\n" }' "$OUT/$r-debug.log"
		# its runs' times (to the ms, with the reading back), the first one left out
		[ -s "$OUT/$r-rendernode.txt" ] && awk '$2 ~ /^[0-9.]+s$/ { if (seen++) print $2 + 0 }' \
			"$OUT/$r-rendernode.txt" | sort -n | awk '{ t[++n] = $1 } END { if (n) printf \
			"gtk4-rendernode-tool benchmark: median %.1f ms, least %.1f ms, %d runs\n", 1000 * t[int ((n + 1) / 2)],
			1000 * t[1], n }'
	done
} > "$OUT/summary.txt" 2>&1
cat "$OUT/summary.txt"
tar -czf "$OUT.tar.gz" -C "${OUT%/*}" "${OUT##*/}" && echo "packed: $OUT.tar.gz"
