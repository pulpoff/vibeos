#!/bin/sh
# build-device.sh DEVICE: one device's half of VibeOS (s10e, poco, s5e, s20, nabu), into OUT/DEVICE/:
#   vibeos-device-DEVICE_V_arm64.deb    the device layer as a package (V below): the kernel's modules, ALL the device's
#                                         firmware, its units, udev/modprobe/UCM/sensor/GPU settings, its splash;
#                                         the kernel too where it lives in the root file system (S10e: /boot/s10e)
#   debs/                                 that package, plus the system packages the device runs in its own build
#                                         (ModemManager, libcamera...) or that a generic image lacks (Qualcomm
#                                         support: rmtfs, qrtr, pd-mapper, hexagonrpcd, firmware-qcom-*...): the
#                                         first boot installs them offline (vibeos-device-setup)
#   payload.tar                           the files of all of them, which the device zip unpacks straight into the
#                                         root file system so the first boot already finds its hardware
#   boot/                                 the boot images, byte for byte the device's verified ones (U-Boot, ESP,
#                                         recovery partition, BOOT)
# Sources: every input is a device kit, stage or backup of this build machine (never a research-dl folder), named
# below by its setting in image/local.conf (local.conf.example lists them).
# Nothing is read from a phone. Run as root (sudo): payload files keep their modes, owned by root.
set -eu
DEV=${1:?s10e|poco|s5e|s20|nabu}
[ "$(id -u)" = 0 ] || { echo "run as root (sudo)" >&2; exit 1; }
T=$(cd "$(dirname "$0")" && pwd)
[ ! -f "$T/local.conf" ] || . "$T/local.conf"	# this machine's settings (local.conf.example)
O=${VIBEOS_OUT:?set VIBEOS_OUT (image/local.conf): the directory builds, work files and logs go to}
FORBID="gsm2sip waydroid ${FORBID_EXTRA:-}"	# never in an image: these package and file names
OUT=${TEST_OUT:-$O/$DEV}	# TEST_OUT, TEST_W: a test build elsewhere, without the downloaded packages
W=${TEST_W:-$O/work/device-$DEV}
L=$O/logs/device-$DEV-$(date +%Y%m%d-%H%M%S); mkdir -p "$L"
# V: the release of the system image this goes with (SYSIMG's /etc/vibeos/system-image, VERSION=1:X.Y.Z, read with
# debugfs: the system the zips' lanes run it with, whose packaged files SYSFILES lists), or DEVICE_VERSION
SYSIMG=${SYSIMG:-$O/system/rootfs.img}
SV=$("$(command -v debugfs || echo /sbin/debugfs)" -R "cat /etc/vibeos/system-image" "$SYSIMG" 2>/dev/null | sed -n 's/^VERSION=1:\([0-9][0-9.]*\)$/\1/p')
V=${DEVICE_VERSION:-$SV}
echo "$V" | grep -Eq '^[0-9]+(\.[0-9]+)+(\+[0-9]+)?$' ||
	{ echo "no version: $SYSIMG has no VERSION=1:X.Y.Z in /etc/vibeos/system-image (or set DEVICE_VERSION)" >&2; exit 1; }
# 0.1.3+1 (2026-11-23): the S10e's and the S5e's initramfs always start Mobian, the oneshots ahead of gdm get start
# timeouts, and the POCO's package lost the restart into recovery and Android and checks its root with fsck -y.
# Above the archive's 0.1.3, whose POCO package would bring that restart back (every restart into recovery)
[ "$V" != 0.1.3 ] || case $DEV in s10e|s5e|poco) V=0.1.3+1 ;; esac
P=$W/pkg
log() { echo "build-device $DEV: $*" | tee -a "$L/build.txt"; }
[ ! -e "$OUT" ] || { echo "$OUT exists: move it aside first" >&2; exit 1; }
[ ! -e "$W" ] || { echo "$W exists: move it aside first" >&2; exit 1; }
mkdir -p "$P/DEBIAN" "$W/debs" "$W/boot"
case "$(readlink -f "$W")" in */research-dl/*) exit 1 ;; esac

# enable UNIT...: the links "systemctl enable" makes, made in the package's own tree (the zip has no systemctl)
enable() { systemctl --root="$P" enable "$@" > "$L/enable.txt" 2>&1 || { cat "$L/enable.txt" >&2; exit 1; }; }
mask() { for u; do mkdir -p "$P/etc/systemd/system"; ln -sfn /dev/null "$P/etc/systemd/system/$u"; done; }
# sleepd NAME (the S10e: s10e-sleepd, the S20: r8s-sleepd): the phones' sleep daemon from this repository, built for
# arm64 in the build chroot (sleepd/build.sh, BUILD_CHROOT) once per build, as /usr/local/sbin/NAME, with its settings
# sleepd/NAME.conf as /etc/NAME.conf (in place of the stage's: from 0.1.8 the AOD's clock alarm, every aod_interval
# minutes, is in the source and on in both files). gnss below checks that file's hooks. The S10e's before_sleep and
# after_sleep, s10e-minimal, comes from sleepd/ too, in place of the stage's (from 0.1.8 a second "off" with no "on"
# between, as after a restart of s10e-sleepd with the screen off, keeps what the first turned off), and so does its
# deep_hook, s10e-deep (deep sleep with state=deep, the hook deciding when it is safe; the stage's, of 2026-11-09,
# reloaded Wi-Fi and bound the sensor hub after every deep sleep, also when s10e-minimal had them off), and
# s10e-sensors, which after_sleep runs to log that the sensors are back at each screen-on (and repairs them once)
sleepd() {
	[ -s "$W/sleepd/sleepd.txt" ] || "$T/sleepd/build.sh" "$W/sleepd" > "$L/sleepd.txt" 2>&1 || { cat "$L/sleepd.txt" >&2; exit 1; }
	# one copy of each, from sleepd/: what the stage has at the same paths is replaced (said in the log), and a copy
	# anywhere else in the package fails the build
	m=${1%-sleepd}-minimal h=${1%-sleepd}-deep s=${1%-sleepd}-sensors
	for f in usr/local/sbin/$1 etc/$1.conf usr/local/sbin/$m usr/local/sbin/$h usr/local/sbin/$s; do
		[ "$f" != "usr/local/sbin/$m" ] || [ -f "$T/sleepd/$m" ] || continue
		[ "$f" != "usr/local/sbin/$h" ] || [ -f "$T/sleepd/$h" ] || continue
		[ "$f" != "usr/local/sbin/$s" ] || [ -f "$T/sleepd/$s" ] || continue
		[ ! -f "$P/$f" ] || log "sleep: the stage's /$f ($(sha256sum < "$P/$f" | cut -c1-16)) replaced"
	done
	o=$(cd "$P" && find . \( -name "$1" -o -name "$1.conf" -o -name "$m" -o -name "$h" -o -name "$s" \) \
		! -path "./usr/local/sbin/$1" ! -path "./etc/$1.conf" ! -path "./usr/local/sbin/$m" ! -path "./usr/local/sbin/$h" \
		! -path "./usr/local/sbin/$s" ! -path "./etc/systemd/*")
	[ -z "$o" ] || { echo "sleepd: other copies in the package: $o" >&2; exit 1; }
	install -D -m 755 "$W/sleepd/$1" "$P/usr/local/sbin/$1"
	install -D -m 644 "$T/sleepd/$1.conf" "$P/etc/$1.conf"
	for x in $m $h $s; do
		[ -f "$T/sleepd/$x" ] || continue
		install -D -m 755 "$T/sleepd/$x" "$P/usr/local/sbin/$x"
		log "sleep: /usr/local/sbin/$x <- sleepd/ ($(sha256sum < "$P/usr/local/sbin/$x" | cut -c1-16))"
	done
	log "sleep: /usr/local/sbin/$1 ($(sha256sum < "$P/usr/local/sbin/$1" | cut -c1-16), sleepd/sleepd.c $(sha256sum < "$T/sleepd/sleepd.c" | cut -c1-16)) and /etc/$1.conf <- sleepd/ ($(sha256sum < "$P/etc/$1.conf" | cut -c1-16))"
}
# gnss BOX SLEEPCONF (the S10e and the S20, 0.1.6): GNSS_DEBS, the folder of the tested GNSS set (DEBS.SHA256SUMS,
# vibeos-gnss and this phone's vibeos-gnss-box-BOX, at a release version): both go into debs/, which the first boot
# installs in one dpkg -i (vibeos-device-setup; the box depends on vibeos-gnss). With them the sleep daemon's file
# SLEEPCONF (from the stage) must run gnss-sleep before and after a sleep (the stage's GNSS copy), and without them it
# must not (gnss-sleep would not be there). GNSS_DEBS unset: no GNSS, as before 0.1.6
gnss() {
	if [ -z "${GNSS_DEBS:-}" ]; then
		! grep -q gnss-sleep "$2" || { echo "$2 runs gnss-sleep, but there is no GNSS_DEBS" >&2; exit 1; }
		log "GNSS: none (no GNSS_DEBS)"
		return 0
	fi
	grep -q '^before_sleep=.*/usr/lib/vibeos-gnss/gnss-sleep before' "$2" && grep -q '^after_sleep=.*/usr/lib/vibeos-gnss/gnss-sleep after' "$2" ||
		{ echo "$2: no gnss-sleep hooks (with GNSS_DEBS the stage's GNSS copy)" >&2; exit 1; }
	(cd "$GNSS_DEBS" && sha256sum -c --quiet DEBS.SHA256SUMS) || { echo "$GNSS_DEBS: DEBS.SHA256SUMS fails" >&2; exit 1; }
	for g in vibeos-gnss vibeos-gnss-box-$1; do
		f=$(ls "$GNSS_DEBS"/${g}_*_arm64.deb 2> /dev/null || true)
		[ -n "$f" ] && [ "$(echo "$f" | wc -l)" = 1 ] || { echo "$GNSS_DEBS: not one $g package" >&2; exit 1; }
		grep -q "  ${f##*/}\$" "$GNSS_DEBS/DEBS.SHA256SUMS" || { echo "$f: not in DEBS.SHA256SUMS" >&2; exit 1; }
		[ "$(dpkg-deb -f "$f" Package)" = "$g" ] || { echo "$f: not $g" >&2; exit 1; }
		v=$(dpkg-deb -f "$f" Version)
		case $v in *~*) echo "$f: $v is not a release version" >&2; exit 1 ;; esac
		cp "$f" "$W/debs/"
		log "GNSS: $g $v ($(sha256sum < "$f" | cut -c1-16)) in debs/; $2 runs gnss-sleep"
	done
}

# ssc_iio [STAGE-VERSION] (the devices whose sensors are behind Qualcomm's sensor core, SSC: the S5e, the POCO, the Mi
# Pad): iio-sensor-proxy as VibeOS builds it, 3.9-1+vibeos2 (SSC_IIO: the VibeOS archive's file, refused unless it is
# byte for byte SSC_IIO_SHA256), in debs/, in place of the system's Debian 3.9-1: the SSC drivers (libssc) wait for the
# sensor core, and with it a sensor is found and opened while D-Bus calls come in (a claim waits, Has goes to every
# client), the SSC light level is smoothed, and each SSC sensor is opened and closed one call at a time (from vibeos2:
# a release or claim during an open crashed vibeos1, the Xiaomi Pad 5 on 2026-12-19). STAGE-VERSION: the stage's own
# iio-sensor-proxy of that version, which it replaces; without it debs/ must have none. vibeos-device-setup leaves a
# +vibeosN build unheld, so the archive updates it. A Nura conversion for an SSC phone (the OnePlus 6T) gives
# nura-to-vibeos the same file in --device-debs, checked against this sum first. The Exynos phones (the S10e, the S20:
# sensors on the shub, not SSC) keep Debian's 3.9-1.
SSC_IIO_SHA256=d22bbcbd19fad279828d59c66e2713b7555eceb194bd8e9942c865a7395d2730
ssc_iio() {
	f=${SSC_IIO:?set SSC_IIO (image/local.conf): iio-sensor-proxy_3.9-1+vibeos2_arm64.deb}
	[ "$(sha256sum < "$f" | cut -d' ' -f1)" = $SSC_IIO_SHA256 ] || { echo "$f: not iio-sensor-proxy 3.9-1+vibeos2 ($SSC_IIO_SHA256)" >&2; exit 1; }
	[ "$(dpkg-deb -f "$f" Package) $(dpkg-deb -f "$f" Version)" = "iio-sensor-proxy 3.9-1+vibeos2" ] ||
		{ echo "$f: not iio-sensor-proxy 3.9-1+vibeos2" >&2; exit 1; }
	if [ -n "${1:-}" ]; then
		[ -f "$W/debs/iio-sensor-proxy_${1}_arm64.deb" ] || { echo "the stage has no iio-sensor-proxy $1" >&2; exit 1; }
		rm "$W/debs/iio-sensor-proxy_${1}_arm64.deb"
	fi
	! ls "$W"/debs/iio-sensor-proxy_*.deb > /dev/null 2>&1 || { echo "debs/ has another iio-sensor-proxy: $(ls "$W"/debs/iio-sensor-proxy_*.deb)" >&2; exit 1; }
	cp "$f" "$W/debs/iio-sensor-proxy_3.9-1+vibeos2_arm64.deb"
	log "debs: iio-sensor-proxy 3.9-1+vibeos2 ($(echo $SSC_IIO_SHA256 | cut -c1-16)), in place of ${1:+the stage's $1 and }the system's Debian 3.9-1"
}

# boost LINE...: input-boost (vibeos-daemons: the GPU's and CPUs' clock floors while the screen is touched) with this
# device's floors, LINE... as its drop-in; the postinst enables it (the unit is the system's, not in this tree) and
# takes over from a touchboost.py still running (boost_handover). The package depends on VIBEOS_DAEMONS_MIN, the first
# vibeos-daemons whose input-boost reads these settings
boost() {
	: "${VIBEOS_DAEMONS_MIN:?set VIBEOS_DAEMONS_MIN (image/local.conf): the first vibeos-daemons that reads the device floors of input-boost}"
	dpkg --validate-version "$VIBEOS_DAEMONS_MIN" 2>/dev/null || { echo "VIBEOS_DAEMONS_MIN=$VIBEOS_DAEMONS_MIN: not a version" >&2; exit 1; }
	install -d "$P/etc/systemd/system/input-boost.service.d"
	printf '%s\n' "# $DEV's floors for input-boost (man input-boost)" "$@" > "$P/etc/systemd/system/input-boost.service.d/device.conf"
	chmod 644 "$P/etc/systemd/system/input-boost.service.d/device.conf"
	POSTINST_EXTRA="$POSTINST_EXTRA input-boost.service"
	# the drop-in's environment as shell words, for the postinst's input-boost --rest: Environment=A=b or
	# Environment="A=b c" (one assignment a line, no quote or specifier inside)
	BOOST_ENV=
	for l; do
		case $l in Environment=*) ;; *) continue ;; esac
		w=${l#Environment=}; w=${w#\"}; w=${w%\"}
		case $w in *[\"\'%\\]*) echo "boost: $l: a quote, % or \\ in it" >&2; exit 1 ;; esac
		BOOST_ENV="$BOOST_ENV '$w'"
	done
	POSTINST_BOOST=$(boost_handover)
	log "input-boost: its drop-in device.conf ($(sha256sum < "$P/etc/systemd/system/input-boost.service.d/device.conf" | cut -c1-16)), enabled by the postinst; Depends: vibeos-daemons (>= $VIBEOS_DAEMONS_MIN)"
}
# wifi_idle [LINE...]: vibeos-wifi-idle (vibeos-daemons: a Broadcom Wi-Fi chip's power save while the phone is not in
# use), enabled by the postinst from the next boot, with LINE... as its drop-in if any. Only for brcmfmac: on other
# drivers it ends at once. The package depends on VIBEOS_DAEMONS_WIFI_MIN, the first vibeos-daemons that has it
wifi_idle() {
	: "${VIBEOS_DAEMONS_WIFI_MIN:?set VIBEOS_DAEMONS_WIFI_MIN (image/local.conf): the first vibeos-daemons with vibeos-wifi-idle}"
	dpkg --validate-version "$VIBEOS_DAEMONS_WIFI_MIN" 2>/dev/null ||
		{ echo "VIBEOS_DAEMONS_WIFI_MIN=$VIBEOS_DAEMONS_WIFI_MIN: not a version" >&2; exit 1; }
	if [ $# -gt 0 ]; then
		install -d "$P/etc/systemd/system/vibeos-wifi-idle.service.d"
		printf '%s\n' "# $DEV's settings for vibeos-wifi-idle (see /usr/sbin/vibeos-wifi-idle)" "$@" \
			> "$P/etc/systemd/system/vibeos-wifi-idle.service.d/device.conf"
		chmod 644 "$P/etc/systemd/system/vibeos-wifi-idle.service.d/device.conf"
	fi
	POSTINST_EXTRA="$POSTINST_EXTRA vibeos-wifi-idle.service"
	WIFI_IDLE_DEP="vibeos-daemons (>= $VIBEOS_DAEMONS_WIFI_MIN)"
	log "vibeos-wifi-idle: enabled by the postinst${1:+, with a drop-in}; Depends: $WIFI_IDLE_DEP"
}
# boost_handover: the postinst's part, at configure. A touchboost.py running (0.1.5's POCO and Tab S5e: the upgrade
# has removed its files, not stopped it) gives way to input-boost now, not at the next boot; never are both
# writing min_freq. The POCO's touchboost.py leaves its floors where they are on a stop (no SIGTERM handler):
# input-boost --rest puts them at rest, with this device's settings, also when input-boost then fails to start. An
# input-boost running already (a developer install) is restarted with the drop-in
boost_handover() {
	cat <<EOT
if systemctl is-active -q touchboost.service 2>/dev/null; then
		systemctl stop touchboost.service || true
		if systemctl is-active -q touchboost.service 2>/dev/null; then
			echo "touchboost.service did not stop: input-boost starts at the next boot" >&2
		else
			env -i$BOOST_ENV /usr/sbin/input-boost --rest || true
			systemctl daemon-reload || true
			systemctl restart input-boost.service || true
		fi
	elif systemctl is-active -q input-boost.service 2>/dev/null; then
		systemctl daemon-reload || true
		systemctl restart input-boost.service || true
	fi
EOT
}
# no_touchboost: the stage's own touch boost (touchboost.py and its unit, the POCO's and the Tab S5e's) left out:
# input-boost does what it did. Not conffiles, so an upgrade from a package that had them removes them
no_touchboost() {
	for f in usr/local/sbin/touchboost.py etc/systemd/system/touchboost.service etc/systemd/system/touchboost.service.d \
		etc/systemd/system/multi-user.target.wants/touchboost.service; do
		[ -e "$P/$f" ] || [ -L "$P/$f" ] || continue
		rm -rf "${P:?}/$f"; log "/$f: left out (input-boost)"
	done
}
# not_held UNIT TIME WHY: a start timeout for a oneshot the GUI waits for (they wait for ever by default; a hang
# would keep gdm from ever starting). Past TIME it is stopped and the boot goes on
not_held() {
	install -d "$P/etc/systemd/system/$1.d"
	printf '%s\n' "# $3" "# A oneshot waits for ever by default, so a hang here would keep the GUI from ever starting; past this" \
		"# it is stopped and the boot goes on (nothing stops the boot to the GUI)." \
		"[Service]" "TimeoutStartSec=$2" "TimeoutStopSec=15s" > "$P/etc/systemd/system/$1.d/boot-not-held.conf"
}
# fw SRC DST...: firmware files, mode 644
fw() { s=$1; shift; for f; do install -D -m 644 "$s/$f" "$P/usr/lib/firmware/$f"; echo "$f $(sha256sum < "$s/$f" | cut -c1-16) $s" >> "$L/firmware.txt"; done; }
# modules KVER SRCDIR: SRCDIR/lib/modules/KVER (a modules_install tree) into the package, depmod'ed
modules() {
	mkdir -p "$P/usr/lib/modules"
	cp -a "$2/$1" "$P/usr/lib/modules/$1"
	rm -f "$P/usr/lib/modules/$1/build" "$P/usr/lib/modules/$1/source"
	depmod -b "$P/usr" "$1" 2>> "$L/depmod.txt" || depmod -b "$P" "$1"
	echo "modules $1: $(find "$P/usr/lib/modules/$1" -name '*.ko*' | wc -l) from $2" >> "$L/firmware.txt"
}
identity() {	# NAME PRETTY VENDOR MODEL [CHASSIS]: CHASSIS handset unless given (the tablets: tablet; until 0.2.4 every
	# device said handset, the Tab S5e's package shipping a tablet /etc/machine-info that its postinst then overwrote)
	install -D -m 644 /dev/stdin "$P/usr/share/vibeos-device/hostname" <<EOF
$1
EOF
	printf 'PRETTY_HOSTNAME="%s"\nCHASSIS=%s\nHARDWARE_VENDOR=%s\nHARDWARE_MODEL="%s"\n' "$2" "${5:-handset}" "$3" "$4" |
		install -D -m 644 /dev/stdin "$P/usr/share/vibeos-device/machine-info"
	# the postinst writes /etc/machine-info from that: a stage's own copy in the package would be overwritten, and then
	# fail dpkg --verify (the Tab S5e's, until 0.2.4)
	if [ -e "$P/etc/machine-info" ]; then rm -f "$P/etc/machine-info"; log "/etc/machine-info: left out (the postinst writes it)"; fi
}
# video CODECS: the codecs Video Player decodes on the device's V4L2 decoder ([Video] hwdec-codecs, mpv's names);
# the others are decoded in software. Only codecs seen to play cleanly there, a second film opening fine after
# the first: a decoder that takes a codec and then fails leaves the film broken, or the decoder stuck until a reboot
# video CODECS [WEB-CODECS]: WEB-CODECS, the codecs the Browser decodes there ([Video] web-codecs, the same names), only
# where GStreamer's V4L2 decoder plays them cleanly too; without it the Browser decodes every codec in software
video() {
	{ printf '%s\n' "# Video Player: the codecs this device's hardware decoder plays cleanly (mpv's names); the others are" \
		"# decoded in software" "[Video]" "hwdec-codecs=$1"
	[ -z "${2:-}" ] || printf '%s\n' "# the Browser: the codecs it decodes there (the same names)" "web-codecs=$2"
	} | install -D -m 644 /dev/stdin "$P/usr/share/vibeos-device/video.conf"
}
# repack PKG: a .deb of PKG as the mounted k22 root ($KR) has it installed: its status stanza as the control file,
# its files from its .list, each checked against its .md5sums (for a Debian version the archive no longer has)
repack() {
	R=$W/repack-$1; rm -rf "$R"; mkdir -p "$R/DEBIAN"
	I=$KR/var/lib/dpkg/info
	[ ! -e "$I/$1.postinst" ] && [ ! -e "$I/$1.preinst" ] && [ ! -e "$I/$1.conffiles" ] || { echo "repack $1: it has scripts or conffiles" >&2; exit 1; }
	dpkg-query --admindir="$KR/var/lib/dpkg" -s "$1" | grep -v -E '^(Status|Config-Version):' > "$R/DEBIAN/control"
	(cd "$KR" && while IFS= read -r f; do [ -d ".$f" ] && [ ! -L ".$f" ] || printf '.%s\n' "$f"; done < "$I/$1.list") > "$R.files"
	tar -C "$KR" --no-recursion -cf - -T "$R.files" | tar -C "$R" -xpf - --no-same-owner
	(cd "$R" && md5sum -c --quiet "$I/$1.md5sums") || { echo "repack $1: files differ from dpkg's md5sums" >&2; exit 1; }
	[ "$(grep -c . "$I/$1.md5sums")" = "$(cd "$R" && find . -path ./DEBIAN -prune -o -type f -print | wc -l)" ] || { echo "repack $1: file count" >&2; exit 1; }
	cp "$I/$1.md5sums" "$R/DEBIAN/md5sums"
	dpkg-deb --root-owner-group -Zxz -b "$R" "$W/debs/${1}_$(sed -n 's/^Version: //p' "$R/DEBIAN/control" | sed 's/^[0-9]*://')_all.deb" > /dev/null
	rm -rf "${R:?}" "$R.files"
}
# Wi-Fi's regulatory database. cfg80211 checks regulatory.db against the signers built into the kernel. These
# kernels have the upstream signers only (sforshee, wens), and Debian's wireless-regdb defaults to its own re-signed
# copy (regulatory.db-debian, see its README.Debian), so the postinst selects regulatory.db-upstream. A cfg80211
# built into the kernel asks for the database once, at late_initcall, before any root is mounted, and never again by
# itself (dmesg "failed to load regulatory.db", then the world domain, whatever cfg80211.ieee80211_regdom says):
# that kernel's initramfs must carry it. regdb_cpio makes $W/regdb.cpio, a newc archive of lib/firmware/regulatory.db
# and .p7s (the system image's upstream-signed pair, checked against wireless-regdb's md5sums); regdb_append FILE
# adds it to an initramfs after zeros to a 4-byte boundary, where the kernel looks for the next archive (it
# unpacks concatenated archives, compressed or not, one after another).
SYSIMG=${SYSIMG:-$O/system/rootfs.img}
signers() {	# FILE: the wireless-regdb signers a cfg80211.ko[.zst|.xz] or a kernel Image (raw or .gz) trusts
	case $1 in *.zst) zstd -dcq "$1" ;; *.xz) xz -dc "$1" ;; *.gz) gzip -dc "$1" ;; *) cat "$1" ;; esac > "$W/signers.bin"
	if grep -aq 'benh@debian.org' "$W/signers.bin"; then echo debian
	elif grep -aq -e sforshee -e wens "$W/signers.bin"; then echo upstream
	else echo none; fi
	rm -f "$W/signers.bin"
}
regdb_cpio() {
	RG=$W/regdb; rm -rf "$RG"; mkdir -p "$RG/lib/firmware"
	[ -s "$SYSIMG" ] || { echo "no $SYSIMG (the system image, for its wireless-regdb)" >&2; exit 1; }
	debugfs -R "cat /var/lib/dpkg/info/wireless-regdb.md5sums" "$SYSIMG" 2> /dev/null > "$RG.md5"
	RV=$(debugfs -R "cat /var/lib/dpkg/status" "$SYSIMG" 2> /dev/null | awk '/^Package: wireless-regdb$/ {f = 1} f && /^Version:/ {print $2; exit}')
	for f in regulatory.db regulatory.db.p7s; do
		debugfs -R "dump /usr/lib/firmware/$f-upstream $RG/lib/firmware/$f" "$SYSIMG" 2> /dev/null
		m=$(awk -v p="usr/lib/firmware/$f-upstream" '$2 == p {print $1}' "$RG.md5")
		[ -n "$m" ] && [ "$(md5sum < "$RG/lib/firmware/$f" | cut -d' ' -f1)" = "$m" ] || { echo "$f-upstream: not wireless-regdb's" >&2; exit 1; }
		echo "initramfs: lib/firmware/$f = /usr/lib/firmware/$f-upstream of wireless-regdb $RV $(sha256sum < "$RG/lib/firmware/$f" | cut -c1-16) $SYSIMG" >> "$L/firmware.txt"
	done
	chmod 755 "$RG/lib/firmware"; chmod 644 "$RG/lib/firmware/regulatory.db" "$RG/lib/firmware/regulatory.db.p7s"
	touch -d @0 "$RG/lib/firmware/regulatory.db" "$RG/lib/firmware/regulatory.db.p7s" "$RG/lib/firmware"
	(cd "$RG" && printf '%s\n' lib/firmware lib/firmware/regulatory.db lib/firmware/regulatory.db.p7s |
		cpio -o -H newc -R 0:0 --reproducible --quiet) > "$W/regdb.cpio"
	rm -rf "${RG:?}" "$RG.md5"
}
regdb_append() {
	[ -s "$W/regdb.cpio" ] || regdb_cpio
	n=$(stat -c %s "$1")
	head -c $(((4 - n % 4) % 4)) /dev/zero >> "$1"
	cat "$W/regdb.cpio" >> "$1"
	log "initramfs $(basename "$1"): regulatory.db and .p7s appended (at byte $n, padded to $(((n + 3) / 4 * 4)))"
	REGDB_RD=done
}
DEPS= DESC= KVER= POSTINST_EXTRA= POSTINST_SH= REGDB_KERNEL= REGDB_RD= POSTINST_BOOST= WIFI_IDLE_DEP=
POSTINST_LATE= POSTINST_TRIGGERED= TRIGGERS=

case $DEV in
s10e)
	# The S10e's device stage (device.sh, read from the running phone 11-12..16). From 0.1.4.3: clean/device-20261124,
	# whose sleep keeps Bluetooth on (s10e-minimal) and stays awake while Bluetooth audio runs (s10e-sleepd); its
	# README-stage.txt has the rest. Its kernel and modules (7.2.15-s10e) are replaced below.
	ST=${S10E_STAGE:?set S10E_STAGE}
	K=${S10E_KIT:?set S10E_KIT}
	(cd "$ST/root" && tar -cf - .) | tar -C "$P" -xpf - --no-same-owner
	(cd "$P/usr/lib/firmware" 2>/dev/null && find . -type f | sed 's|^\./||' | LC_ALL=C sort) > "$L/stage-firmware.txt"
	echo "stage firmware: $(wc -l < "$L/stage-firmware.txt") files from $ST/root: $(tr '\n' ' ' < "$L/stage-firmware.txt")" >> "$L/firmware.txt"
	# The panel's analog AOD hands are off from 0.1.7: the S10e's screen-off clock is the shell's digital one, and
	# the hands' upload into the panel's side RAM is what jammed DSI and once inverted the panel (11-27, 11-28).
	# Without their image the driver's clock start (a write of "analog ..." to self_clock, which only root may do)
	# fails at request_firmware, before any panel write. vibeos-device-s10e 0.1.4.3 to 0.1.6 owned the image, so an
	# upgrade removes it; a copy that no package owns and that is that image, the postinst renames (never deletes).
	HANDS=usr/lib/firmware/samsung/s6e3fa7-beyond0-aod-hands.bin
	[ ! -e "$P/$HANDS" ] || { echo "$ST/root/$HANDS: the AOD hands image does not ship from 0.1.7: leave it out of the stage" >&2; exit 1; }
	POSTINST_SH='# the AOD hands image of 0.1.6 and before, off: renamed if no package owns it and it is that image
	f=/usr/lib/firmware/samsung/s6e3fa7-beyond0-aod-hands.bin
	if [ -f $f ] && ! dpkg-query -S $f > /dev/null 2>&1 &&
		[ "$(sha256sum < $f | cut -d " " -f 1)" = aa542e5bbe35702d6c136be0e02605e02493ea4be04c824195e870ab9509f95d ]; then
		mv $f $f.off-0.1.7
	fi'
	log "S10e: no AOD hands image ($HANDS) from 0.1.7; the postinst renames an unowned copy to .off-0.1.7"
	# The kernel (from 0.1.5) is 7.2.15-s10e-2 #58, the one the S10e has run since 11-23: S10E_IMAGE, its Image byte
	# for byte (source: linux-beyond0lte's main at e4852ec, config mobian/kernel.config), and S10E_MODULES, its
	# modules_install tree, in place of the stage's 7.2.15-s10e modules. updates/hci_uart.ko is hci_uart with
	# linux-beyond0lte's hci_bcm commit, so the BCM4375 keeps its links through a system sleep
	# (HCI_UART_NO_SUSPEND_NOTIFIER): S10E_HCI_UART, the module tested on the S10e on 11-25 (the S10e kit's
	# bt/no-suspend-notifier, built against that kernel), rebuilt with KCFLAGS=-fmacro-prefix-map=<kernel source>/=
	# so that no build-host path is in its strings (the same code; tested on the S10e again, 11-25 22:42).
	KVER=7.2.15-s10e-2
	[ "$(sha256sum < "${S10E_IMAGE:?set S10E_IMAGE}" | cut -c1-16)" = 46a3099969c5f67a ] ||
		{ echo "$S10E_IMAGE: not the Image of kernel #58" >&2; exit 1; }
	[ "$(sha256sum < "${S10E_HCI_UART:?set S10E_HCI_UART}" | cut -c1-16)" = 24a6b8fb68e644c2 ] ||
		{ echo "$S10E_HCI_UART: not the hci_uart.ko of 11-25" >&2; exit 1; }
	[ "$(/usr/sbin/modinfo -F vermagic "$S10E_HCI_UART" | cut -d' ' -f1)" = $KVER ] || { echo "$S10E_HCI_UART: not for $KVER" >&2; exit 1; }
	rm -rf "${P:?}/usr/lib/modules"
	modules $KVER "${S10E_MODULES:?set S10E_MODULES}"
	# the sensor hub's module with the GNSS engine as /dev/bcm4775-gnss (linux-beyond0lte's bcm4775_shub commit),
	# which the S10e has run since 11-25: S10E_SHUB, compressed as modules_install compresses the others, in place
	# of that build's own
	SH=$P/usr/lib/modules/$KVER/kernel/drivers/iio/common/bcm4775_shub/bcm4775-shub.ko.zst
	[ -f "$SH" ] || { echo "no bcm4775-shub.ko.zst in S10E_MODULES" >&2; exit 1; }
	[ "$(sha256sum < "${S10E_SHUB:?set S10E_SHUB}" | cut -c1-16)" = af89843586657515 ] ||
		{ echo "$S10E_SHUB: not the GNSS hub module of 11-25" >&2; exit 1; }
	zstd -q -19 -f "$S10E_SHUB" -o "$SH" && chmod 644 "$SH"
	[ "$(sha256sum < "$SH" | cut -c1-16)" = 65f247c2e0e20566 ] || { echo "$SH: not the S10e's compressed copy" >&2; exit 1; }
	# 7.2.15-s10e-3, the kernel of the archive's packages from 0.1.7+1, is not built here: those packages were made
	# from the archive's previous one. Its hub module with the GNSS device (435ddda1, compressed 4c508556) goes in
	# with s10e/make-s10e-gnss-deb.sh (0.1.8+2; image/README.md, "The Galaxy S10e's GNSS on 7.2.15-s10e-3")
	install -D -m 644 "$S10E_HCI_UART" "$P/usr/lib/modules/$KVER/updates/hci_uart.ko"
	# the display-stall fix v4 (11-28, passed on the S10e): DECON resets its FIFOs after a stuck packet and waits for a
	# late DSI answer, and the panel takes the AOD's hands upload off the AOD's entry and has INVOFF and SWRESET in its
	# init sequence again (linux-9820 s10e-7.2.15 at 169e80acf874, built against this kernel: its vermagic, the
	# kernel's symbol CRCs; the panel module takes four new exports of the DECON one). S10E_DISPLAY: the directory with
	# the two modules, in updates/ as on the phone
	DS=${S10E_DISPLAY:?set S10E_DISPLAY}
	for e in exynos9820-decon-kms:a009b8e126e26ea6 panel-samsung-s6e3fa7-beyond0:f9b9d8877ed257c1; do
		m=${e%%:*}
		[ "$(sha256sum < "$DS/$m.ko" | cut -c1-16)" = "${e#*:}" ] || { echo "$DS/$m.ko: not the v4 module (${e#*:})" >&2; exit 1; }
		[ "$(/usr/sbin/modinfo -F vermagic "$DS/$m.ko" | cut -d' ' -f1)" = $KVER ] || { echo "$DS/$m.ko: not for $KVER" >&2; exit 1; }
		install -D -m 644 "$DS/$m.ko" "$P/usr/lib/modules/$KVER/updates/$m.ko"
	done
	depmod -b "$P/usr" $KVER 2>> "$L/depmod.txt"
	install -m 755 "$S10E_IMAGE" "$P/boot/s10e/Image"
	log "/boot/s10e/Image <- $S10E_IMAGE ($(sha256sum < "$S10E_IMAGE" | cut -c1-16)); updates/hci_uart.ko <- $S10E_HCI_UART; bcm4775-shub <- $S10E_SHUB; updates/ display v4 <- $S10E_DISPLAY"
	cp "$P/boot/s10e/Image" "$P/boot/s10e/Image.prev"		# U-Boot's second menu entry
	REGDB_KERNEL=$P/boot/s10e/Image
	# the initramfs's /init <- s10e/init (11-23, owner: nothing stops the boot to the GUI): Mobian always boots,
	# a boot-attempt marker left by a boot that died (a brown-out) is only logged, a root that does not mount gets
	# e2fsck -fy and then a read-only mount; only U-Boot's Rescue entry (s10e.stay) or a root that cannot be started
	# at all keeps the phone in it. The same initramfs as the 11-23 phone's (cfd2a954); every other member byte for byte.
	python3 -I "$T/replace-init.py" "$P/boot/s10e/initramfs.cpio.gz" \
		8587b5dece736170db39596a131f0584d71836e3188f606ceae941cefdaf384f "$T/s10e/init" "$W/initramfs-s10e.cpio.gz"
	install -m 644 "$W/initramfs-s10e.cpio.gz" "$P/boot/s10e/initramfs.cpio.gz"; rm -f "$W/initramfs-s10e.cpio.gz"
	log "initramfs: /init <- s10e/init ($(sha256sum < "$T/s10e/init" | cut -c1-16))"
	regdb_append "$P/boot/s10e/initramfs.cpio.gz"	# both entries' initramfs (U-Boot passes its file size)
	# the oneshots ordered before gdm wait for ever by default: a hang in one kept the GUI from ever starting
	for u in s10e-firstboot:5min s10e-gpu-load:2min s10e-touch-bind:1min; do
		install -d "$P/etc/systemd/system/${u%%:*}.service.d"
		printf '%s\n' "# Ordered before gdm. A oneshot waits for ever by default, so a hang here would keep the GUI from ever" \
			"# starting; past this it is stopped and the boot goes on (owner 11-23: nothing stops the boot to the GUI)." \
			"[Service]" "TimeoutStartSec=${u#*:}" "TimeoutStopSec=15s" > "$P/etc/systemd/system/${u%%:*}.service.d/boot-not-held.conf"
	done
	printf '%s\n' "# Wanted by sysinit.target, and a oneshot goes inactive when it ends: every later start job that pulls in" \
		'# sysinit.target (nearly every service at boot) started it again, until "start-limit-hit" marked it failed and' \
		"# the system degraded. Run once; a failed run is still retried that way." \
		"[Service]" "RemainAfterExit=yes" > "$P/etc/systemd/system/s10e-touch-bind.service.d/run-once.conf"
	# s10e-arm-reset (the kit's, from when U-Boot was in RECOVERY) wrote S-Boot's recovery (INFORM3 0x12345674, SYSIP_DAT0
	# 0xff) at every boot, which now sends a crash to LineageOS recovery, whose kernel overwrites the ramoops record. It
	# also raced s10e-inform below (3.72 s and 3.75 s, 2026-12-21), so INFORM3 at ABOX's probe was either. Left out from
	# vibeos-device-s10e 0.1.8+6 on: s10e-inform alone writes the reset reason (U-Boot's normal boot)
	rm -f "$P/usr/local/sbin/s10e-arm-reset" "$P/etc/systemd/system/s10e-arm-reset.service"
	sed -i 's| dyndbg="[^"]*"||' "$P/boot/s10e/bootargs.env"
	# softlockup_panic=1 on the command line (owner 11-23: nothing stops the boot): a soft lockup before
	# 60-hang-panic.conf's sysctl sets it hung the phone for ever; with it, panic=10 restarts it
	grep -q 'softlockup_panic' "$P/boot/s10e/bootargs.env" || sed -i 's|\( panic=10\) |\1 softlockup_panic=1 |' "$P/boot/s10e/bootargs.env"
	[ "$(grep -o ' panic=10 softlockup_panic=1 ' "$P/boot/s10e/bootargs.env" | wc -l)" = 1 ] ||
		{ echo "bootargs.env: not one softlockup_panic=1 after panic=10" >&2; exit 1; }
	# UCM: S10e.conf with the Voice Call verb (VoiceCall.conf), which the card has only with the call's own PCMs
	# (hw:,4 "Call Record" first: a kernel whose ABOX driver makes them, linux-beyond0lte's "the call's own PCMs"
	# commit on); kernel #58 of 7.2.15-s10e-2 has HiFi alone, as with the stage's S10e.conf. exynos-callaudio-pw (the
	# stage's) and the Phone app's call recording use them.
	[ "$(sha256sum < "$P/usr/share/alsa/ucm2/conf.d/S10e/S10e.conf" | cut -c1-16)" = bb5d0855c9c4c7ff ] ||
		{ echo "the stage's S10e.conf is not bb5d0855 (its HiFi-only one): look at it before replacing it" >&2; exit 1; }
	install -m 644 "$T/s10e/ucm/S10e.conf" "$T/s10e/ucm/VoiceCall.conf" "$P/usr/share/alsa/ucm2/conf.d/S10e/"
	log "UCM S10e: S10e.conf and VoiceCall.conf <- s10e/ucm ($(sha256sum < "$T/s10e/ucm/S10e.conf" | cut -c1-16), $(sha256sum < "$T/s10e/ucm/VoiceCall.conf" | cut -c1-16))"
	# HiFi.conf: the amps at stock's levels (digital 817) without the speaker-protection firmware (owner 12-15: full
	# volume, no protection); the stage's had them a few dB under (769, 761)
	[ "$(sha256sum < "$P/usr/share/alsa/ucm2/conf.d/S10e/HiFi.conf" | cut -c1-16)" = 9d92d61f161c2e6e ] ||
		{ echo "the stage's HiFi.conf is not 9d92d61f (amps at 769/761): look at it before replacing it" >&2; exit 1; }
	install -m 644 "$T/s10e/ucm/HiFi.conf" "$P/usr/share/alsa/ucm2/conf.d/S10e/"
	log "UCM S10e: HiFi.conf <- s10e/ucm ($(sha256sum < "$T/s10e/ucm/HiFi.conf" | cut -c1-16))"
	# The stage's call audio has the same levels written in: exynos-callaudio puts the amps back to them as a call
	# ends, exynos-callaudiod plays a call at them and puts them back after. 817 there too, or every call would take
	# the full volume away again.
	CA=$P/usr/local/sbin/exynos-callaudio CAD=$P/usr/local/bin/exynos-callaudiod
	sed -i "s/\(cset name='SPK Digital PCM Volume'\) 769\b/\1 817/; s/\(cset name='RCV Digital PCM Volume'\) 761\b/\1 817/" "$CA"
	sed -i "s/'RCV Digital PCM Volume': 761, 'SPK Digital PCM Volume': 769,/'RCV Digital PCM Volume': 817, 'SPK Digital PCM Volume': 817,/; s/{'RCV': 761, 'SPK': 769}/{'RCV': 817, 'SPK': 817}/" "$CAD"
	[ "$(grep -c "cset name='\(SPK\|RCV\) Digital PCM Volume' 817" "$CA")" = 2 ] &&
		[ "$(grep -c "817, 'SPK Digital PCM Volume': 817,\|{'RCV': 817, 'SPK': 817}" "$CAD")" = 3 ] &&
		! grep -q "\b\(769\|761\)\b" "$CA" "$CAD" ||
		{ echo "exynos-callaudio(d): the amps' levels not where they were (769/761): look before patching" >&2; exit 1; }
	log "call audio S10e: the amps back to 817 after a call, and 817 in it (exynos-callaudio, exynos-callaudiod)"
	# WirePlumber: each of the card's PCMs in the one sample format it takes. The stage's rule gave every node of the
	# card S32LE, which the call's own PCMs refuse (Call Record is S16_LE, Call Voice and Call Local S24_LE in 32):
	# PipeWire then offers them no format, and nothing records the call or plays into it.
	WR=$P/etc/wireplumber/wireplumber.conf.d/60-s10e-audio.conf
	[ "$(sha256sum < "$WR" | cut -c1-16)" = ccd163c1d38a3ef9 ] ||
		{ echo "the stage's 60-s10e-audio.conf is not ccd163c1 (S32LE for every node): look at it before replacing it" >&2; exit 1; }
	install -m 644 "$T/s10e/60-s10e-audio.conf" "$WR"
	log "WirePlumber S10e: 60-s10e-audio.conf <- s10e/60-s10e-audio.conf ($(sha256sum < "$T/s10e/60-s10e-audio.conf" | cut -c1-16))"
	# WirePlumber: the card's profile around a call is exynos-callaudio's alone, not also WirePlumber's own Voice
	# Call switch on ModemManager's calls (it took the card to Voice Call before the call's firmware booted, and to
	# HiFi before the call let go of the card's PCMs)
	install -m 644 "$T/s10e/61-exynos-callaudio-profile.conf" "$P/etc/wireplumber/wireplumber.conf.d/"
	# Samsung's firmware from the vendor partition (audio DSP, Wi-Fi, Bluetooth, the video codec): what
	# s10e-firstboot copies on a first boot, bundled here (11-21). Source: a root copy of our S10e (s10e-firstboot's
	# copies from that phone's vendor partition, 2026-10-29).
	YF=${S10E_VENDOR_FW:?set S10E_VENDOR_FW}
	fw "$YF" $(cd "$YF" && ls *_AUDIO_SLSI.bin calliope*.bin calliope*.dt rxse.bin txse*.bin SoundBoosterParam.bin) s5p-mfc-v13.fw \
		brcm/bcm4375B1_murata.hcd brcm/bcm4375B1_semco.hcd brcm/bcm4375B1_semco_sem.hcd brcm/nvram.txt_CS01_semco_b1 \
		brcm/nvram.txt_1rh_es43_b1 brcm/brcmfmac4375b1-pcie.bin brcm/brcmfmac4375b1-pcie.clm_blob
	ln -s bcm4375B1_semco.hcd "$P/usr/lib/firmware/brcm/BCM4362A2.hcd"
	ln -s nvram.txt_CS01_semco_b1 "$P/usr/lib/firmware/brcm/brcmfmac4375b1-pcie.txt"
	[ -z "${S10E_CALLAUDIO_FW:-}" ] || cmp -s "$YF/AP_AUDIO_SLSI.bin" "$S10E_CALLAUDIO_FW/AP_AUDIO_SLSI.bin" || log "NOTE: AP_AUDIO_SLSI.bin differs from kit/callaudio/fw"
	install -D -m 644 "$K/clean/60-s10e-gpu.conf" "$P/etc/environment.d/60-s10e-gpu.conf"
	# Wi-Fi back when its chip drops off PCIe (a brown-out at low battery froze the phone, 11-23): reloads the RC and
	# brcmfmac as s10e-minimal does, under its lock (s10e-minimal comes from sleepd/, see sleepd below)
	install -D -m 755 "$T/s10e/s10e-wifi-revive" "$P/usr/local/sbin/s10e-wifi-revive"
	install -D -m 644 "$T/s10e/s10e-wifi-revive.service" "$P/etc/systemd/system/s10e-wifi-revive.service"
	# No speed caps (the owner, 2026-12-24: every core up to its full speed, with schedutil taking them down at idle):
	# s10e-speed-caps.service (2026-12-19: big cores 1976 MHz, middle 2002) is gone; the postinst below lifts the caps
	# an upgrade from a package with it leaves set
	# The cameras' tuning files (2026-12-20, the owner: Samsung's colour matrices): image/s10e/libcamera's in place of
	# the stage's (10-30: the black level and a set borrowed from postmarketOS's s5kjn1/imx800). Their CCMs come from
	# the stock camera HAL's calibration; each file says from where. The stage's copies must be the ones replaced
	for e in s5k2l4:9af417c00e649a26 s5k3j1:c98161a4806e5530 s5k3p9:232792a46afa2b13; do
		f=usr/share/libcamera/ipa/simple/${e%%:*}.yaml
		[ "$(sha256sum < "$P/$f" | cut -c1-16)" = "${e#*:}" ] || { echo "the stage's /$f is not ${e#*:}: look at it before replacing it" >&2; exit 1; }
		install -m 644 "$T/s10e/libcamera/${e%%:*}.yaml" "$P/$f"
	done
	log "camera tuning S10e: s5k2l4, s5k3j1, s5k3p9 <- s10e/libcamera (the stock HAL's colour matrices)"
	# The Galaxy S10 and S10+ run this package too (2026-12-19; their U-Boot devicetrees, patches/u-boot-s10e 0008, and
	# their DECON and panel modules, s10e/make-s10-device-deb.sh). s10e-model says which of the three phones this is,
	# from the devicetree's compatible: the accelerometer's matrix (61-s10e-sensors.rules), the host name and the name
	# Settings shows (the postinst below), the model exynos-cpd gives ModemManager. s10e-firstboot mounts the vendor
	# partition as EROFS where it is not ext4 (the S10's LineageOS 23), and no longer says "no audio, Wi-Fi, Bluetooth
	# or video" when it cannot while the package's firmware is all there. The stage's copies are replaced: each must be
	# the one these were made from
	install -m 755 "$T/s10e/s10e-model" "$P/usr/local/sbin/s10e-model"
	for e in usr/local/sbin/s10e-firstboot:0729f8f5b6a4aab0:s10e-firstboot etc/udev/rules.d/61-s10e-sensors.rules:9d1cc5e035efba61:61-s10e-sensors.rules; do
		f=${e%%:*} h=${e#*:}; h=${h%%:*}
		[ "$(sha256sum < "$P/$f" | cut -c1-16)" = "$h" ] || { echo "the stage's /$f is not $h: look at it before replacing it" >&2; exit 1; }
		install -m "$(stat -c %a "$P/$f")" "$T/s10e/${e##*:}" "$P/$f"
	done
	# exynos-cpd's log keeps the phone's identity and place out (in the packages since 0.1.7+1, in the repository from
	# 2026-12-23): without -v no AT text and no IPC payload, only their names and lengths; with -v those, masked, and a
	# PRIVATE frame's payload (the IMSI, the serving cell, its IP configuration) never. The first of exynos-cpd's
	# diffs: the others were made on it (-cusd.diff does not apply without it)
	patch --no-backup-if-mismatch -s -p1 -d "$P" < "$T/s10e/exynos-cpd-private.diff" ||
		{ echo "s10e/exynos-cpd-private.diff does not apply to the stage's exynos-cpd" >&2; exit 1; }
	log "exynos-cpd's log without the phone's numbers, cells and payloads <- s10e/exynos-cpd-private.diff"
	patch --no-backup-if-mismatch -s -p1 -d "$P" < "$T/s10e/exynos-cpd-model.diff" ||
		{ echo "s10e/exynos-cpd-model.diff does not apply to the stage's exynos-cpd" >&2; exit 1; }
	log "S10 and S10+: s10e-model, s10e-firstboot, 61-s10e-sensors.rules <- s10e/, exynos-cpd's model <- s10e/exynos-cpd-model.diff"
	# Network mode (2026-12-21): Settings' Mobile network > Network mode on the S10 family. exynos-cpd answers +WS46
	# (test, read, set) with the CP's own mode, Samsung IPC NET 08:0a as Samsung's RIL sends it, and the AT port is
	# tagged ID_MM_WS46_MODES, so ModemManager (+surya14, 0012-generic-ws46-network-modes.patch) offers and switches
	# Automatic, 2G only, 2G/3G and 4G only (not 3G only or 3G/4G: Germany has no 3G, and calls fall back from LTE to
	# GSM; the owner, 2026-12-21). Either half alone switches nothing: an older ModemManager ignores the tag, and
	# without the tag ModemManager never asks for +WS46? or sets it (it only adds LTE to the modem's capabilities, from
	# +WS46=?, and so follows the EPS registration with +CEREG). The stage's rule must be the one this was made from
	patch --no-backup-if-mismatch -s -p1 -d "$P" < "$T/s10e/exynos-cpd-ws46.diff" ||
		{ echo "s10e/exynos-cpd-ws46.diff does not apply to the stage's exynos-cpd" >&2; exit 1; }
	f=etc/udev/rules.d/78-exynos-cp-net.rules
	[ "$(sha256sum < "$P/$f" | cut -c1-16)" = 3bc17a28d9d2c208 ] || { echo "the stage's /$f is not 3bc17a28d9d2c208: look at it before replacing it" >&2; exit 1; }
	install -m 644 "$T/s10e/78-exynos-cp-net.rules" "$P/$f"
	log "network mode: exynos-cpd's +WS46 <- s10e/exynos-cpd-ws46.diff, /$f <- s10e/78-exynos-cp-net.rules ($(sha256sum < "$P/$f" | cut -c1-16))"
	# USSD (2026-12-22): the Phone's codes (*100#, *131#) and the network's menus. exynos-cpd answers +CUSD (test,
	# read, set) with SS 0c:08 as Samsung's RIL sends and reads it (IpcProtocol41Ss: a code as state 1, the answer
	# to a menu as state 2, the end as state 3, the text in packed GSM 7-bit with DCS 0f; the network's text back as
	# +CUSD: <m>,"<hex>",<dcs> by its DCS), and offers UTF-8 as well as IRA in +CSCS so that ModemManager takes the
	# texts' accents and euro signs whole. ModemManager's generic plugin finds it by AT+CUSD=? (it had Ussd before
	# from cpd's bare "+CUSD: 0", but a code then never got an answer); no tag and no patch of ModemManager's
	patch --no-backup-if-mismatch -s -p1 -d "$P" < "$T/s10e/exynos-cpd-cusd.diff" ||
		{ echo "s10e/exynos-cpd-cusd.diff does not apply to the stage's exynos-cpd" >&2; exit 1; }
	log "USSD: exynos-cpd's +CUSD and +CSCS UTF-8 <- s10e/exynos-cpd-cusd.diff"
	# Airplane mode (2026-12-22): exynos-cpd took ModemManager's +CFUN=4 with an OK and left the radio on, so with
	# airplane mode on the CP stayed registered on LTE and kept transmitting. +CFUN=0/4 now send the CP PWR 01:07's
	# low power and +CFUN=1 its normal, as Samsung's RIL does for Android's airplane mode, and +CFUN? says the CP's
	# own state; no attach APN is tried while the radio is off (test/cpd-cfun-test.sh)
	patch --no-backup-if-mismatch -s -p1 -d "$P" < "$T/s10e/exynos-cpd-cfun.diff" ||
		{ echo "s10e/exynos-cpd-cfun.diff does not apply to the stage's exynos-cpd" >&2; exit 1; }
	log "airplane mode: exynos-cpd's +CFUN switches the CP's radio <- s10e/exynos-cpd-cfun.diff"
	# ...but ModemManager's generic plugin has no power-down and never sends +CFUN=4 (the S10e, 12-22 23:13), so
	# s10e-airplane (2026-12-23) follows NetworkManager's WwanEnabled, which airplane mode switches, and says "radio
	# off" / "radio on" on exynos-cpd's command FIFO, with /run/exynos-cpd.radio-off there while it is off: a CP booted
	# again in airplane mode powers on in low power too (exynos-cpd-airplane.diff, test/cpd-cfun-test.sh)
	patch --no-backup-if-mismatch -s -p1 -d "$P" < "$T/s10e/exynos-cpd-airplane.diff" ||
		{ echo "s10e/exynos-cpd-airplane.diff does not apply to the stage's exynos-cpd" >&2; exit 1; }
	install -m 755 "$T/s10e/s10e-airplane" "$P/usr/local/sbin/s10e-airplane"
	install -m 644 "$T/s10e/s10e-airplane.service" "$P/etc/systemd/system/s10e-airplane.service"
	log "airplane mode: s10e-airplane ($(sha256sum < "$T/s10e/s10e-airplane" | cut -c1-16)) switches the CP's radio with WwanEnabled <- s10e/exynos-cpd-airplane.diff"
	# A crash comes back to VibeOS (2026-12-19): a running VibeOS found S-Boot's recovery in the PMU's INFORM3 with
	# nothing in Linux writing it, so a panic or a watchdog bite went to LineageOS recovery, whose kernel overwrote the
	# ramoops record. s10e-inform puts U-Boot's normal-boot values back early at each boot and every five minutes,
	# logging any rewrite; an orderly restart still names its own mode. sysrq-c on the S10e, 12-19 23:53: back in
	# VibeOS in 36 s with the panic's record in pstore. The S10 and S10+ too: the same SoC devicetree (the PMU at
	# 0x15860000, INFORM2/3 at 0x808/0x80c), the same reset-reason code in Samsung's kernels for all three, and
	# U-Boot's s10e_normal already writes these values at their every boot (a crash on them not tried yet). In
	# /etc/systemd/system as the other units, the paths of the copies installed by hand on the S10e on 12-19
	install -m 755 "$T/s10e/s10e-inform" "$P/usr/local/sbin/s10e-inform"
	for u in s10e-inform.service s10e-inform-check.service s10e-inform-check.timer; do
		install -m 644 "$T/s10e/$u" "$P/etc/systemd/system/$u"
	done
	# HDMI sound: the stage's s10e-dp-audio, plus PipeWire's probe of the TV's card again when a session was left with
	# no sink on it (probed before the link's stream ran: 12-15)
	[ "$(sha256sum < "$P/usr/local/sbin/s10e-dp-audio" | cut -c1-16)" = d1ce791d40427fa5 ] ||
		{ echo "the stage's s10e-dp-audio is not the one image/s10e/s10e-dp-audio was made from: look before replacing" >&2; exit 1; }
	install -m 755 "$T/s10e/s10e-dp-audio" "$P/usr/local/sbin/s10e-dp-audio"
	# Voice masking (the Phone app's Settings > Voice masking, 12-16): exynos-callaudio-mask, run by the stage's
	# exynos-callaudio (with the levels above) for each call and stopped before the call's firmware goes
	# (exynos-callaudio-mask.diff, made against 0.2.1's, the stage's, those levels at 817), lowers the voice the far end
	# hears in hardware: s10e-call-pitch clocks the call's microphone interface faster, through sudo for the audio group.
	install -m 755 "$T/s10e/exynos-callaudio-mask" "$P/usr/local/sbin/exynos-callaudio-mask"
	install -m 755 "$T/s10e/s10e-call-pitch" "$P/usr/local/sbin/s10e-call-pitch"
	install -d -m 755 "$P/etc/sudoers.d"
	install -m 440 "$T/s10e/s10e-call-pitch.sudoers" "$P/etc/sudoers.d/s10e-call-pitch"
	patch --no-backup-if-mismatch -s -p1 -d "$P" < "$T/s10e/exynos-callaudio-mask.diff" ||
		{ echo "exynos-callaudio: exynos-callaudio-mask.diff does not apply to the stage's: look at it" >&2; exit 1; }
	log "call audio S10e: voice masking, exynos-callaudio-mask ($(sha256sum < "$T/s10e/exynos-callaudio-mask" | cut -c1-16)) and s10e-call-pitch, started by exynos-callaudio"
	# the shutdown's two bounds (U48, as the POCO's U46): reboot.target's job gives up after 60 s, not 30 min, and
	# the SoC watchdog gets 30 s once systemd-shutdown runs, not the stage's "off" (90-s10e-watchdog.conf; 95 sorts
	# after it and wins). Its driver refuses more than 82 s, and systemd then shuts down with no watchdog at all.
	install -D -m 644 "$T/s10e/reboot-job-timeout.conf" "$P/usr/lib/systemd/system/reboot.target.d/60-job-timeout.conf"
	install -D -m 644 "$T/s10e/95-s10e-shutdown-bound.conf" "$P/usr/lib/systemd/system.conf.d/95-s10e-shutdown-bound.conf"
	[ "$(ls "$P/etc/systemd/system.conf.d" "$P/usr/lib/systemd/system.conf.d" 2> /dev/null | grep '\.conf$' | LC_ALL=C sort | tail -n 1)" = 95-s10e-shutdown-bound.conf ] ||
		{ echo "a system.conf.d file sorts after 95-s10e-shutdown-bound.conf" >&2; exit 1; }
	# the shutdown's watchdog is the one WatchdogDevice names: without it systemd takes /dev/watchdog0, which softdog
	# can win at boot, and a softdog cannot reset a stalled kernel
	grep -qx 'WatchdogDevice=/dev/watchdog-s10e' "$P/etc/systemd/system.conf.d/90-s10e-watchdog.conf" ||
		{ echo "the stage's 90-s10e-watchdog.conf does not name /dev/watchdog-s10e" >&2; exit 1; }
	install -d -m 700 "$P/var/lib/exynos-cp"; install -d "$P/var/lib/s10e"
	identity s10e "Galaxy S10e" Samsung "Galaxy S10e"
	sleepd s10e-sleepd
	gnss s10e "$P/etc/s10e-sleepd.conf"
	# logind's suspend stays off (the masks below), and says so: "Sleep verb 'suspend' is disabled by config"
	install -D -m 644 "$T/s10e/60-s10e-sleepd.conf" "$P/etc/systemd/sleep.conf.d/60-s10e-sleepd.conf"
	# the new daemon and its settings at once, not at the next boot; never during a call
	POSTINST_SH=$POSTINST_SH'
	if [ -d /run/systemd/system ] &&
		! mmcli -m any --voice-list-calls 2>/dev/null | grep -q -E "\((active|ringing-in|ringing-out|dialing|held|waiting)\)"; then
		systemctl try-restart s10e-sleepd.service || true
	fi'
	# the 12-19 speed caps lifted at once: the upgrade has removed s10e-speed-caps.service and its link, and a policy
	# keeps its scaling_max_freq until a write or a reboot. The unit's own stop first (it gives cpuinfo_max_freq back),
	# then each limit that still has the cap's value set to the policy's full speed, never one someone else chose (two
	# sysfs writes: harmless during a call)
	POSTINST_SH=$POSTINST_SH'
	systemctl stop s10e-speed-caps.service 2>/dev/null || true
	for c in policy6:1976000 policy4:2002000; do
		d=/sys/devices/system/cpu/cpufreq/${c%%:*}
		if [ "$(cat "$d/scaling_max_freq" 2>/dev/null)" = "${c#*:}" ]; then
			cat "$d/cpuinfo_max_freq" > "$d/scaling_max_freq" 2>/dev/null || true
		fi
	done'
	# s10e-inform and its timer at once (three register writes, U-Boot's own values; a no-op where they run already,
	# as on the S10e that had them by hand)
	POSTINST_SH=$POSTINST_SH'
	if [ -d /run/systemd/system ]; then
		systemctl daemon-reload || true
		systemctl start s10e-inform.service s10e-inform-check.timer || true
		systemctl restart s10e-airplane.service || true
	fi'
	# the S10's and S10+'s own names (s10, "Galaxy S10"; s10plus, "Galaxy S10+") in place of the S10e's, which the
	# postinst's first lines set on a new install (and an S10 test zip's package set before this): only while the host
	# name and machine-info are the S10e's as this package has them, never over a name the user gave
	POSTINST_SH=$POSTINST_SH'
	m=$(/usr/local/sbin/s10e-model 2>/dev/null || echo s10e)
	if [ "$m" != s10e ] && [ "$(cat /etc/hostname 2>/dev/null)" = "$(cat /usr/share/vibeos-device/hostname)" ] &&
		cmp -s /etc/machine-info /usr/share/vibeos-device/machine-info; then
		n=$(/usr/local/sbin/s10e-model name)
		echo "$m" > /etc/hostname
		sed -i "s/^127\.0\.1\.1[[:space:]].*/127.0.1.1\t$m/" /etc/hosts
		sed "s/\"Galaxy S10e\"/\"$n\"/" /usr/share/vibeos-device/machine-info > /etc/machine-info
	fi'
	video h264,hevc		# MFC; VP9 not tried yet
	enable exynos-modem.service s10e-sleepd.service s10e-gpu-load.service s10e-touch-bind.service \
		s10e-bt-addr.service s10e-boot-ok.service s10e-usb-net.service s10e-usb-watch.service \
		s10e-firstboot.service s10e-dp-audio.service s10e-cec-recheck.timer s10e-wifi-revive.service \
		s10e-inform.service s10e-inform-check.timer s10e-airplane.service
	mask sleep.target suspend.target hibernate.target hybrid-sleep.target suspend-then-hibernate.target
	# the Mali-G76 floored while touched (156 MHz at rest): 572 MHz from 2026-11-04 (the first frames of a gesture had
	# a quarter of the clock they needed), 433 MHz from 2026-12-19 (the owner: the phone got hot while scrolling; tried
	# on it, "feels fine"). input-boost.c's 5.7 ms of GPU per launcher frame at 572 MHz is about 8 ms at 433 on the same
	# 156-572 MHz curve, inside the 16.7 ms of a 60 Hz frame (an estimate: the GPU's voltages are not exposed). The
	# hold stays 1000 ms; panfrost is loaded by s10e-gpu-load
	boost "[Unit]" "After=s10e-gpu-load.service" "[Service]" "Environment=INPUT_BOOST_GPU_HZ=433000000"
	# the BCM4375's radio back to sleep 200 ms after the last frame (brcmfmac asks for 2 s), and while the screen is off
	# with Wi-Fi still up (music or a download keeping the phone awake, gateway mode: s10e-minimal unloads Wi-Fi only
	# before a sleep) every third beacon and the LAN's broadcast and multicast kept in the chip (2026-12-24)
	wifi_idle
	# boot: U-Boot (recovery, and boot for a whole-phone install): the first 4 MiB of v51-pinsleep (the S10e
	# kit's default since 11-1x, r7's zip); the kernel, initramfs and arguments are in /boot/s10e above
	head -c 4194304 "${S10E_UBOOT:?set S10E_UBOOT}" > "$W/boot/uboot.img"
	# the power-on logo, which the device zip puts into up_param: logo.jpg is splash/vibeos's (the VibeOS logo where
	# Plymouth's boot.png has it), the two unlocked-bootloader warnings are the kit's (black)
	cp "$K/tools/s10e-logo" "$W/boot/s10e-logo"; mkdir -p "$W/boot/boot-logo"
	cp "$T/splash/vibeos/s10e/logo.jpg" "$K/boot-logo/svb_orange.jpg" "$K/boot-logo/booting_warning.jpg" "$W/boot/boot-logo/"
	DESC="Galaxy S10e (beyond0lte), also the Galaxy S10 and S10+ (beyond1lte, beyond2lte): kernel 7.2.15-s10e-2 in /boot/s10e (U-Boot in recovery boots it), its modules, the vendor firmware, modem, sleep, GPU, audio, camera and sensor settings"
	# 61-s10e-sensors.rules' proximity level of 0.5 (the screen off at the ear in a call, 2026-12-24): an
	# iio-sensor-proxy before 3.9-1+vibeos3 reads it as 0 and leaves the sensor out, and s10e-sensors would then take
	# the hub for broken and rebind it at each screen-on. Its PROXIMITY_POLL_MS of 50 needs 3.9-1+vibeos4
	DEPS="iio-sensor-proxy (>= 3.9-1+vibeos4)"
	;;
poco)
	# The POCO X3 NFC as its k22 ROM ran on the phone (11-17 hardware check: cameras, speaker/mic, keyboard,
	# modem, BT, Wi-Fi): stage poco-stage-20261117 (device.sh: the payload's firmware, hexagonrpcd, sensors,
	# UCM, sleep, tuning...), kernel 7.2.15-22surya, the ROM's ESP. Its modules and the units build.sh enabled
	# come from that ROM's own root (vibeos-0.1.1-k22, read-only).
	ST=${POCO_STAGE:?set POCO_STAGE}
	KR=$O/work/poco-k22-root			# mounted read-only by the caller
	KIMG=${POCO_K22_IMG:?set POCO_K22_IMG}
	[ -d "$KR/usr/lib/modules/7.2.15-surya" ] || { echo "mount the k22 root at $KR first" >&2; exit 1; }
	(cd "$ST/root" && tar -cf - .) | tar -C "$P" -xpf - --no-same-owner
	# touchboost.py's floors (0.1.5: a540e67a), in input-boost: the CPUs at the Zix/Android input-boost values and
	# the Adreno 618 at 565 MHz while touched, the GPU's rest the 267 MHz its udev rule sets (61-gpu-devfreq.rules);
	# the GPU held while a camera streams (it debayers every frame: the 20 MP front camera made 23 fps instead of 28
	# at 267 MHz, 2026-10-14), every floor while a video records (camss and venus up: the soft ISP and the
	# conversion for the encoder are 2.5 cores at 1080p60)
	no_touchboost
	boost "[Service]" "Environment=INPUT_BOOST_GPU=/sys/class/devfreq/5000000.gpu" \
		"Environment=INPUT_BOOST_GPU_HZ=565000000" "Environment=INPUT_BOOST_GPU_REST=267000000" \
		"Environment=\"INPUT_BOOST_CPU=policy0=1324800 policy6=1209600\"" \
		"Environment=INPUT_BOOST_GPU_WHILE=/sys/devices/platform/soc@0/ace0000.camss/power/runtime_status" \
		"Environment=\"INPUT_BOOST_ALL_WHILE=/sys/devices/platform/soc@0/ace0000.camss/power/runtime_status /sys/devices/platform/soc@0/aa00000.video-codec/power/runtime_status\""
	# The stage's /var/lib/hexagonrpc/surya/persist is our POCO's own sensor registry (copied from its persist
	# partition on 10-05, then written by its ADSP: calibration among it): never shipped. The directory goes in
	# empty. On the first boot the postinst seeds it from the registry the payload ships anyway (sensors/registry:
	# Nura's qcom-sm7150 set, byte for byte, as are the 46 sensors/config files) and gives it to fastrpc (made by
	# hexagonrpcd's sysusers.d), the user hexagonrpcd-adsp-sensorspd runs as. Its hexagonrpcd (the PR#27 build)
	# serves sensors/persist, a link to it, read-write; the ADSP crash-loops (audio too) when its registry cannot be
	# written.
	SR=usr/share/qcom/sm7150/Xiaomi/surya/sensors
	rm -rf "${P:?}/var/lib/hexagonrpc/surya/persist" && install -d -m 755 "$P/var/lib/hexagonrpc/surya/persist" || exit 1
	[ "$(readlink "$P/$SR/persist")" = /var/lib/hexagonrpc/surya/persist ] || { echo "$SR/persist: not the link to the state" >&2; exit 1; }
	[ "$(ls "$P/$SR/registry" | wc -l)" -gt 100 ] && [ "$(ls "$P/$SR/config" | wc -l)" -gt 10 ] || { echo "no sensor registry or config in $SR" >&2; exit 1; }
	# both are postmarketOS's qcom-sm7150 set (Nura's), unchanged: their file trees hash (the sha256 of the sorted
	# sha256sum list) as in postmarketOS's qcom-sm7150 image. 173 of the registry's 193 files are model defaults, the
	# same on every unit; the other 20 are the calibration of the unit postmarketOS's set was made on, public in its
	# image. None comes from our POCO (2026-11-27)
	for d in registry:d18cfa1a869e9f9e config:8e413928e6bfefe9; do
		h=$(cd "$P/$SR/${d%%:*}" && find . -type f -print0 | LC_ALL=C sort -z | xargs -0 sha256sum | sha256sum | cut -c1-16)
		[ "$h" = "${d#*:}" ] || { echo "$SR/${d%%:*}: not postmarketOS's qcom-sm7150 set ($h)" >&2; exit 1; }
	done
	echo "sensor registry: postmarketOS qcom-sm7150, unchanged ($SR/registry: 193 files, $SR/config: 46)" >> "$L/firmware.txt"
	[ -z "$(find "$P/var" -mindepth 1 ! -type d | head -n 1)" ] || { echo "state left in the stage's /var: $(find "$P/var" -mindepth 1 ! -type d | head -n 3 | tr '\n' ' ')" >&2; exit 1; }
	# the UCM file's header named the build machine's kernel tree; it names the kernel instead
	sed -i 's|^# /home/[^ ]*/surya-kernel:$|# the POCO kernel (7.2.15-surya):|' "$P/usr/share/alsa/ucm2/Xiaomi/surya/HiFi.conf"
	grep -q '^# the POCO kernel (7.2.15-surya):$' "$P/usr/share/alsa/ucm2/Xiaomi/surya/HiFi.conf" || { echo "HiFi.conf: header not changed" >&2; exit 1; }
	# Calls in apps on the earpiece, as on Android: HiFi gets an Earpiece device (the top amp alone), which PipeWire
	# offers as profiles of their own on the Speaker's PCM ("HiFi (Earpiece, Mic1)", below the Speaker's), and
	# WirePlumber picks one while an app plays a call (communication-profile.lua, opted in for this card only)
	! grep -q 'SectionDevice."Earpiece"' "$P/usr/share/alsa/ucm2/Xiaomi/surya/HiFi.conf" || { echo "HiFi.conf: the stage has an Earpiece already" >&2; exit 1; }
	cat "$T/poco/ucm-hifi-earpiece.conf" >> "$P/usr/share/alsa/ucm2/Xiaomi/surya/HiFi.conf"
	# Call recording: the Voice Call verb gets "Capture Voice" (hw:0,8, both sides of the call) and "Play Voice"
	# (hw:0,9, into the call's uplink), and the card's fixed boot sequence their routes, in a kernel and device tree
	# with the q6voice in-call record and music ports and their PCMs (23surya, 0.1.7's device tree); with the 0.1.6
	# kernel, or 23surya on 0.1.6's device tree (a POCO updated from 0.1.6), both files read as before
	# (test/ucm-record-poco-test.sh). The Phone app records the call with them
	U=$P/usr/share/alsa/ucm2
	[ "$(sha256sum < "$U/Xiaomi/surya/VoiceCall.conf" | cut -c1-16)" = 44658f28200b5fc1 ] &&
		[ "$(sha256sum < "$U/conf.d/sm8250/POCO X3.conf" | cut -c1-16)" = 0102098267c9f2b4 ] ||
		{ echo "the stage's VoiceCall.conf or POCO X3.conf is not 0.1.6's: look at them before adding call recording" >&2; exit 1; }
	cat "$T/poco/ucm-voicecall-record.conf" >> "$U/Xiaomi/surya/VoiceCall.conf"
	cat "$T/poco/ucm-card-record.conf" >> "$U/conf.d/sm8250/POCO X3.conf"
	log "UCM POCO: call recording in VoiceCall.conf and POCO X3.conf ($(sha256sum < "$U/Xiaomi/surya/VoiceCall.conf" | cut -c1-16), $(sha256sum < "$U/conf.d/sm8250/POCO X3.conf" | cut -c1-16))"
	install -D -m 644 "$T/poco/communication-profile.lua" "$P/usr/share/wireplumber/scripts/vibeos/communication-profile.lua"
	install -D -m 644 "$T/poco/61-vibeos-communication-profile.conf" "$P/usr/share/wireplumber/wireplumber.conf.d/61-vibeos-communication-profile.conf"
	# The Wi-Fi stays connected through a sleep: NetworkManager arms WoWLAN with the "disconnect" trigger only (no
	# packet wakes the phone, owner 2026-11-27). Without it mac80211 deauthenticated at every suspend and the link
	# came back ~4 s after each wake (C1, 2026-11-30)
	install -D -m 644 "$T/poco/61-surya-wowlan.conf" "$P/usr/lib/NetworkManager/conf.d/61-surya-wowlan.conf"
	# Its own Wi-Fi, Bluetooth and USB addresses (2026-12-22). The Wi-Fi's was NetworkManager's "stable" one, made from
	# the machine-id and so new with every install, Bluetooth's bootmac's (from the machine-id too), and the USB
	# gadget's random at every boot (the computer named its side anew each time). The modem keeps the factory Wi-Fi and
	# Bluetooth addresses (QMI DMS): poco/surya-mac caches them (surya-mac.service) and sets them, the Wi-Fi's as the
	# interface appears (79-surya-mac.rules) with NetworkManager keeping it ("preserve": poco/60-surya-stable-mac.conf,
	# in place of the stage's "stable"), Bluetooth's before bluetoothd (surya-bt-address.service, in place of
	# bootmac's, masked); the USB gadget's two come from the SoC's serial number (60-surya-usb-mac.conf). bootmac's
	# Wi-Fi rule, which never found its wlan0 (wld0 by then), is masked with an empty rule of the same name in /etc
	M=etc/NetworkManager/conf.d/60-surya-stable-mac.conf
	[ "$(sed -n 's/^wifi.cloned-mac-address=//p' "$P/$M")" = stable ] || { echo "the stage's /$M is not \"stable\": look at it" >&2; exit 1; }
	install -m 644 "$T/poco/60-surya-stable-mac.conf" "$P/$M"
	install -D -m 755 "$T/poco/surya-mac" "$P/usr/libexec/vibeos-device/surya-mac"
	install -D -m 644 "$T/poco/79-surya-mac.rules" "$P/usr/lib/udev/rules.d/79-surya-mac.rules"
	install -D -m 644 "$T/poco/surya-mac.service" "$P/usr/lib/systemd/system/surya-mac.service"
	install -D -m 644 "$T/poco/surya-bt-address.service" "$P/usr/lib/systemd/system/surya-bt-address.service"
	install -D -m 644 "$T/poco/60-surya-usb-mac.conf" "$P/usr/lib/systemd/system/mobile-usb-gadget.service.d/60-surya-usb-mac.conf"
	install -D -m 644 /dev/null "$P/etc/udev/rules.d/90-bootmac-wifi.rules"
	mask bootmac-bluetooth.service
	POSTINST_EXTRA="$POSTINST_EXTRA surya-mac.service surya-bt-address.service"
	# iio-sensor-proxy is started once more when it found no accelerometer 20 s after its start (2026-12-22: a day's
	# boot without one rotation, while the launcher's parallax, its own libssc client, moved): poco/surya-iio-sensor-proxy,
	# run by poco/50-surya-wait-accel.conf, as on the Xiaomi Pad 5
	A=usr/lib/systemd/system/iio-sensor-proxy.service.d/50-surya-wait-accel.conf
	[ ! -e "$P/$A" ] && [ ! -e "$P/etc/systemd/system/iio-sensor-proxy.service.d/50-surya-wait-accel.conf" ] ||
		{ echo "the stage has a 50-surya-wait-accel.conf" >&2; exit 1; }
	install -D -m 644 "$T/poco/50-surya-wait-accel.conf" "$P/$A"
	install -D -m 755 "$T/poco/surya-iio-sensor-proxy" "$P/usr/libexec/vibeos-device/surya-iio-sensor-proxy"
	# Voice masking (Phone's Settings > Voice masking, 2026-12-22): poco/surya-call-uplink, in place of the stage's, runs
	# poco/surya-call-mask (built in the build chroot: poco/build-call-mask.sh) as the call's uplink capture; with the
	# switch on it lowers the voice into the call's music port, with q6voice's "Voice Playback Mode" at "Replace Mic"
	# (the modules' q6voice: 25surya's, or 24surya's with the voice-mask commit). Should it fail, the stage's plain
	# capture takes over for the rest of the call
	CU=usr/local/sbin/surya-call-uplink
	[ "$(sha256sum < "$P/$CU" | cut -c1-16)" = b17c0802034415b4 ] ||
		{ echo "the stage's /$CU is not the one of 0.1.8+2's package: look at it before voice masking" >&2; exit 1; }
	install -m 755 "$T/poco/surya-call-uplink" "$P/$CU"
	[ -s "$W/call-mask/surya-call-mask.txt" ] || "$T/poco/build-call-mask.sh" "$W/call-mask" > "$L/call-mask.txt" 2>&1 ||
		{ cat "$L/call-mask.txt" >&2; exit 1; }
	install -m 755 "$W/call-mask/surya-call-mask" "$P/usr/local/sbin/surya-call-mask"
	log "POCO: voice masking, /$CU <- poco/ ($(sha256sum < "$P/$CU" | cut -c1-16)), /usr/local/sbin/surya-call-mask ($(sha256sum < "$P/usr/local/sbin/surya-call-mask" | cut -c1-16), poco/surya-call-mask.c $(sha256sum < "$T/poco/surya-call-mask.c" | cut -c1-16))"
	# qrtr_smd before the remote processors start, or the ADSP's QRTR HELLO can be lost at boot: no sound until
	# neo-audio-heal restarts it (U40, 2026-11-30; the file says how)
	install -D -m 644 "$T/poco/vibeos-qrtr-smd.conf" "$P/usr/lib/modprobe.d/vibeos-qrtr-smd.conf"
	# neo-audio-heal checks ~5 s after the ADSP is up, not 40 s after multi-user.target (sound at ~13 s instead of
	# ~76 s on a boot that lost the ADSP's QRTR link); same restart conditions (U40)
	for f in usr/local/sbin/neo-audio-heal etc/systemd/system/neo-audio-heal.service; do
		[ -f "$P/$f" ] || { echo "the POCO stage has no /$f" >&2; exit 1; }
	done
	install -m 755 "$T/poco/neo-audio-heal" "$P/usr/local/sbin/neo-audio-heal"
	install -m 644 "$T/poco/neo-audio-heal.service" "$P/etc/systemd/system/neo-audio-heal.service"
	# The ADSP's FastRPC servers (the stage's hexagonrpcd-adsp-* units, Restart=always every 3 s) give up after five
	# starts in five minutes, 10 s apart, and surya-sleep-resume clears that count before its own start and says in
	# the journal when an attach failed, ENOSPC above all: the sensors stay off until a reboot then (README.md, "Known
	# issues"; test/hexagonrpcd-limit-test.sh)
	[ "$(sha256sum < "$P/usr/local/sbin/surya-sleep-resume" | cut -c1-16)" = a4c03560438d5ae6 ] &&
		[ "$(sha256sum < "$P/etc/systemd/system/hexagonrpcd-adsp-rootpd.service" | cut -c1-16)" = b87682b47a17ad3e ] &&
		[ "$(sha256sum < "$P/etc/systemd/system/hexagonrpcd-adsp-sensorspd.service" | cut -c1-16)" = d3700a17921d0df4 ] ||
		{ echo "the stage's surya-sleep-resume or hexagonrpcd-adsp-* units are not 0.1.7's: look at them before the start limit" >&2; exit 1; }
	for u in hexagonrpcd-adsp-rootpd hexagonrpcd-adsp-sensorspd; do
		[ ! -e "$P/etc/systemd/system/$u.service.d" ] && [ ! -e "$P/usr/lib/systemd/system/$u.service.d" ] ||
			{ echo "the stage has drop-ins for $u.service" >&2; exit 1; }
		install -D -m 644 "$T/poco/hexagonrpcd-start-limit.conf" "$P/usr/lib/systemd/system/$u.service.d/60-start-limit.conf"
	done
	install -m 755 "$T/poco/surya-sleep-resume" "$P/usr/local/sbin/surya-sleep-resume"
	log "POCO: hexagonrpcd-adsp-* 60-start-limit.conf, /usr/local/sbin/surya-sleep-resume <- poco/ ($(sha256sum < "$P/usr/local/sbin/surya-sleep-resume" | cut -c1-16))"
	# a modem stop that hangs in the kernel (rmtfs -s, ~1 shutdown in 42) holds the shutdown for ~30 s at most, and
	# / still goes read-only before the reset: the file says how (U46)
	install -D -m 644 "$T/poco/rmtfs-stop-bound.conf" "$P/usr/lib/systemd/system/rmtfs.service.d/60-stop-bound.conf"
	# the shutdown's two bounds (U46): reboot.target's job gives up after 60 s, not 30 min, and the hardware watchdog
	# gets 30 s once systemd-shutdown runs, not the stage's 2 min (60-watchdog.conf; 65 sorts after it and wins)
	install -D -m 644 "$T/poco/reboot-job-timeout.conf" "$P/usr/lib/systemd/system/reboot.target.d/60-job-timeout.conf"
	install -D -m 644 "$T/poco/65-shutdown-bound.conf" "$P/usr/lib/systemd/system.conf.d/65-shutdown-bound.conf"
	[ "$(ls "$P/etc/systemd/system.conf.d" "$P/usr/lib/systemd/system.conf.d" 2> /dev/null | grep '\.conf$' | LC_ALL=C sort | tail -n 1)" = 65-shutdown-bound.conf ] ||
		{ echo "a system.conf.d file sorts after 65-shutdown-bound.conf" >&2; exit 1; }
	POSTINST_SH='# the sensor registry: a copy the ADSP may write, seeded once from the shipped one, never replaced
	S=/var/lib/hexagonrpc/surya/persist
	if getent passwd fastrpc > /dev/null; then
		[ -n "$(ls -A $S 2> /dev/null)" ] || { mkdir -p $S/registry && cp -a /usr/share/qcom/sm7150/Xiaomi/surya/sensors/registry/. $S/registry/; }
		chown -R fastrpc:fastrpc $S
	fi'
	KVER=7.2.15-surya
	# The modules: 7.2.15-23surya's (POCO_MODULES, the build's lib/modules), not the k22 root's 22surya. Case A: the
	# same Image, .config and vermagic as 22surya (the ESP's kernel and initrd stay), so they must be the k22 root's
	# modules by name and vermagic, with the same built-in list, and exactly the K1 build's files
	# (poco/kernel-23surya.sha256)
	KM=${POCO_MODULES:?set POCO_MODULES: the lib/modules folder of the 23surya build, holding $KVER}
	[ -d "$KM/$KVER/kernel" ] || { echo "POCO_MODULES: no $KVER/kernel in $KM" >&2; exit 1; }
	(cd "$KM/$KVER" && find . -name '*.ko*' -type f | LC_ALL=C sort) > "$W/modules-23surya.txt"
	(cd "$KR/usr/lib/modules/$KVER" && find . -name '*.ko*' -type f | LC_ALL=C sort) > "$W/modules-22surya.txt"
	cmp -s "$W/modules-23surya.txt" "$W/modules-22surya.txt" ||
		{ echo "POCO_MODULES: not the k22 root's module names ($(wc -l < "$W/modules-23surya.txt") vs $(wc -l < "$W/modules-22surya.txt"))" >&2; exit 1; }
	cmp -s "$KM/$KVER/modules.builtin" "$KR/usr/lib/modules/$KVER/modules.builtin" ||
		{ echo "POCO_MODULES: modules.builtin is not the k22 root's (a different built-in set)" >&2; exit 1; }
	[ "$(cd "$KM/$KVER" && xargs sha256sum < "$W/modules-23surya.txt" | sha256sum | cut -d' ' -f1)" = \
		"$(sed -n 's/^\([0-9a-f]\{64\}\)  modules$/\1/p' "$T/poco/kernel-23surya.sha256")" ] ||
		{ echo "POCO_MODULES: not the K1 build's modules (poco/kernel-23surya.sha256)" >&2; exit 1; }
	vm() { case $1 in *.zst) zstd -qdc "$1" ;; *.xz) xz -dc "$1" ;; *) cat "$1" ;; esac | tr '\0' '\n' | sed -n 's/^vermagic=//p' | head -n 1; }
	VM=$(vm "$KR/usr/lib/modules/$KVER/$(head -n 1 "$W/modules-22surya.txt")")
	[ -n "$VM" ] || { echo "no vermagic in the k22 root's modules" >&2; exit 1; }
	while IFS= read -r m; do
		[ "$(vm "$KM/$KVER/$m")" = "$VM" ] || { echo "POCO_MODULES: $m's vermagic is not '$VM'" >&2; exit 1; }
	done < "$W/modules-23surya.txt"
	rm -rf "$P/usr/lib/modules"; modules $KVER "$KM"
	log "modules $KVER: 23surya's, $(wc -l < "$W/modules-23surya.txt") (the k22 root's names, built-in list and vermagic '$VM'; K1's files)"
	# the files the k22 root's packages do not own under the stage's firmware are the stage's own (PAYLOAD);
	# Debian's firmware-atheros/-qcom-soc/-qcom-dsp come as their packages (debs/), at the k22 versions
	(cd "$P/usr/lib/firmware" && find . -type f | sed 's|^\./||') > "$L/stage-firmware.txt"
	echo "stage firmware: $(wc -l < "$L/stage-firmware.txt") files from $ST/root (device.sh PAYLOAD)" >> "$L/firmware.txt"
	# what build.sh did in the chroot, as files: the units it enabled (and masked), the kernel hooks diverted
	for u in surya-grow-root.service neo-charge-guard.service neo-gps-unlock.service neo-audio-heal.service \
		hexagonrpcd-resume.service hexagonrpcd-adsp-rootpd.service hexagonrpcd-adsp-sensorspd.service surya-sleepd.service \
		surya-cameras.service surya-call-uplink.service; do
		[ -e "$P/etc/systemd/system/$u" ] || [ -e "$P/usr/lib/systemd/system/$u" ] || [ -e "$P/lib/systemd/system/$u" ] ||
			{ echo "  $u: not in the stage, postinst enables it" >> "$L/build.txt"; POSTINST_EXTRA="$POSTINST_EXTRA $u"; continue; }
		enable "$u"
	done
	mkdir -p "$P/etc/systemd/user/default.target.wants"
	for u in surya-call-controls.service surya-mic-boot.service; do
		[ -e "$P/etc/systemd/user/$u" ] || [ -e "$P/usr/lib/systemd/user/$u" ] || { POSTINST_EXTRA="$POSTINST_EXTRA --global:$u"; continue; }
		systemctl --root="$P" --global enable "$u" >> "$L/enable.txt" 2>&1
	done
	POSTINST_EXTRA="$POSTINST_EXTRA upower.service"
	mask hexagonrpcd.service hexagonrpcd-suspend.service pd-mapper.service systemd-validatefs@.service qbootctl.service \
		droid-juicer.service sleep.target suspend.target hibernate.target hybrid-sleep.target suspend-then-hibernate.target
	install -d "$P/var/lib/hexagonrpc"
	# No kernel or initrd in /boot: the ESP inside "linux" holds them (boot/esp.img, the k22 ROM's). With an
	# initrd.img-7.2.15-surya in /boot, the first boot's firmware packages would have update-initramfs rebuild it
	# ON the phone, where its hooks pull in qcom_q6v5_pas without modem.mbn and the modem stays off; with none,
	# update-initramfs finds nothing to update. surya-esp-update (the kernel hooks) still names the k22 root's
	# UUID: it names the root by its label, as the ESP's entry does, should it ever run (with fsck.repair=yes: below).
	sed -i 's/root=UUID=b2b58066-08bc-40ed-95e7-8da4eac5d02f rw /root=LABEL=vibeos fsck.repair=yes fsck.mode=skip ro /' "$P/usr/local/sbin/surya-esp-update"
	grep -q 'options root=LABEL=vibeos fsck.repair=yes fsck.mode=skip ro ' "$P/usr/local/sbin/surya-esp-update" && ! grep -q b2b58066 "$P/usr/local/sbin/surya-esp-update" ||
		{ echo "surya-esp-update: root= not changed" >&2; exit 1; }
	# The root is checked by systemd-fsck-root, not by the initramfs (the ESP's entry: ro fsck.mode=skip, below);
	# this unit's own credential overrides the command line's skip, and nothing it finds stops the boot
	install -D -m 644 "$T/poco/vibeos-fsck-in-root.conf" "$P/etc/systemd/system/systemd-fsck-root.service.d/vibeos-fsck-in-root.conf"
	[ ! -e "$P/boot" ] || { echo "the POCO stage has a /boot: $(ls "$P/boot")" >&2; exit 1; }
	# U-Boot is in BOOT (since 2026-11-23: VibeOS on the whole phone): every power-on starts VibeOS, and the
	# recovery partition is LineageOS's recovery again. So no restart names recovery any more: the stage's
	# tmpfiles.d line did that at every boot, for U-Boot in recovery (and no "Restart into Android", below)
	[ -f "$P/etc/tmpfiles.d/surya-reboot-linux.conf" ] || { echo "no surya-reboot-linux.conf in the POCO stage" >&2; exit 1; }
	rm -f "${P:?}/etc/tmpfiles.d/surya-reboot-linux.conf"
	! grep -rl -E 'reboot-param|surya-boot-android' "$P/etc" "$P/usr/local" "$P/usr/lib/systemd" 2>/dev/null ||
		{ echo "the POCO stage still names a reboot parameter or the Android restart" >&2; exit 1; }
	identity poco "POCO X3 NFC" Xiaomi "POCO X3 NFC"
	video h264,hevc		# venus; VP9 fails with decode errors and half the frames
	DEPS="gdisk, cloud-guest-utils, hexagonrpcd, rmtfs, qrtr-tools, tqftpserv, qcom-phone-utils, python3, zstd"	# the last two: vibeos-initrd-theme
	# the extra Debian/Mobian packages (k22 versions, fetched by build-system.sh) and the POCO's own builds
	[ -n "${TEST_OUT:-}" ] || cp $O/work/downloads/poco/*.deb "$W/debs/"
	# Debian's firmware packages at the k22 versions: what the archive no longer has (firmware-atheros and
	# firmware-qcom-soc 20260916-1, superseded in sid) is packed again from the k22 root's installed files, every
	# one checked against dpkg's md5sums there (they have no maintainer scripts); a downloaded one must be the
	# k22 version
	for fp in firmware-atheros firmware-qcom-soc firmware-qcom-dsp; do
		kv=$(dpkg-query --admindir="$KR/var/lib/dpkg" -W -f '${Version}' $fp)
		set -- "$W"/debs/${fp}_*.deb
		if [ -f "$1" ]; then
			[ "$(dpkg-deb -f "$1" Version)" = "$kv" ] || { echo "$1: not the k22 version $kv" >&2; exit 1; }
			echo "$fp $kv: Debian's .deb (downloaded, apt-verified)" >> "$L/firmware.txt"
			continue
		fi
		[ -n "${TEST_OUT:-}" ] && continue
		repack $fp
		echo "$fp $kv: packed from the k22 root's installed files ($(wc -l < "$KR/var/lib/dpkg/info/$fp.md5sums") files, md5sums checked)" >> "$L/firmware.txt"
	done
	for f in "$ST"/debs/*.deb; do
		case ${f##*/} in linux-image-*) continue ;; gstreamer1.0-libcamera_*) continue ;; esac	# kernel: files only; gst: system's +surya21
		cp "$f" "$W/debs/"
	done
	ssc_iio		# iio-sensor-proxy 3.9-1+vibeos2 (the system's libssc2)
	# boot: U-Boot for BOOT, made here by poco/mkrecovery.py from LineageOS 22.2 surya 20261102's boot.img (its
	# header and DTB byte for byte, gzip(u-boot.bin) as the kernel) and POCO_UBOOT, the U-Boot build whose recovery
	# image the k22 zip carried (POCOs ran it from recovery since 11-09): checked first, by making that
	# image again, byte for byte, from LineageOS's recovery.img. With it that build's dtbo.img and vbmeta.img (flags
	# 3), which ABL reads beside BOOT. The k22 zip's recovery image is not shipped, only its sum (oldrecovery: the
	# device zip says so when a POCO's recovery partition still holds it). And the k22 ESP, with one change: the
	# kernel finds the root by its label (root=LABEL=vibeos), not the k22 root's UUID
	LZ=${POCO_LINEAGE_ZIP:?set POCO_LINEAGE_ZIP}
	UBB=${POCO_UBOOT:?set POCO_UBOOT}
	AVB=${POCO_AVB:?set POCO_AVB}
	ZK=$(mktemp -d "$O/tmp/k22zip.XXXXXX")
	unzip -q -d "$ZK" "${POCO_K22_ZIP:?set POCO_K22_ZIP}" recovery-uboot.img
	mkdir "$ZK/lin" && unzip -q -d "$ZK/lin" "$LZ" boot.img dtbo.img vbmeta.img recovery.img
	python3 -I "$T/poco/mkrecovery.py" "$ZK/lin/recovery.img" "$UBB" "$ZK/recovery-again.img" "$AVB/avbtool.py" \
		"$AVB/testkey_rsa4096.pem" > "$L/mkrecovery.txt"
	cmp -s "$ZK/recovery-again.img" "$ZK/recovery-uboot.img" ||
		{ echo "$UBB and LineageOS's recovery.img do not make the k22 zip's recovery-uboot.img again" >&2; exit 1; }
	python3 -I "$T/poco/mkrecovery.py" "$ZK/lin/boot.img" "$UBB" "$W/boot/boot.img" "$AVB/avbtool.py" >> "$L/mkrecovery.txt"
	[ "$(od -An -tx1 -j 120 -N 4 "$ZK/lin/vbmeta.img" | tr -d ' \n')" = 00000003 ] ||
		{ echo "LineageOS's vbmeta.img does not have flags 3" >&2; exit 1; }
	cp "$ZK/lin/dtbo.img" "$ZK/lin/vbmeta.img" "$W/boot/"
	echo "oldrecovery $(stat -c %s "$ZK/recovery-uboot.img") $(sha256sum < "$ZK/recovery-uboot.img" | cut -d' ' -f1)" > "$W/boot/oldrecovery.sum"
	log "BOOT U-Boot $(sha256sum < "$W/boot/boot.img" | cut -c1-16) from $(basename "$LZ")'s boot.img and $(sha256sum < "$UBB" | cut -c1-16)"
	rm -rf "${ZK:?}"
	dd if="$KIMG" of="$W/boot/esp.img" bs=4096 skip=2048 count=122880 status=none
	ME=$(mktemp -d "$O/tmp/esp.XXXXXX")
	mcopy -i "$W/boot/esp.img" ::/loader/entries/mobian.conf "$ME/mobian.conf"
	# fsck.repair=yes (2026-11-23: nothing but an unmountable root stops the boot): the initramfs (initramfs-tools'
	# init, the k22 ROM's) checked the root with fsck -a, and where that could not fix it (a journal a brown-out
	# left) it stopped in its shell, "requires a manual fsck". And no check runs there any more (fsck.mode=skip, the
	# root mounted ro): U-Boot leaves the APSS watchdog running and nothing pets it until qcom_wdt loads from the
	# root, so a long fsck in the initramfs would reset the phone mid-run, at every boot. The kernel still replays
	# the journal at the ro mount; systemd-fsck-root then checks the root with fsck -y while PID 1 pets the watchdog
	# (vibeos-fsck-in-root.conf, above) and systemd-remount-fs makes it read-write. The initrd itself stays the k22
	# ROM's, byte for byte (rebuilt on the phone it loses the modem). The entry's title, what systemd-boot's menu
	# shows, says VibeOS (the k22 ROM's said Mobian); its file name, sort key and loader.conf's default stay as they are
	sed -e 's/root=UUID=[0-9a-f-]* rw /root=LABEL=vibeos fsck.repair=yes fsck.mode=skip ro /' -e 's/^title Mobian$/title VibeOS/' \
		"$ME/mobian.conf" > "$ME/new.conf"
	grep -q 'root=LABEL=vibeos fsck.repair=yes fsck.mode=skip ro ' "$ME/new.conf" || { echo "ESP: no root= to change" >&2; exit 1; }
	grep -qx 'title VibeOS' "$ME/new.conf" || { echo "ESP: no title to change" >&2; exit 1; }
	mcopy -o -i "$W/boot/esp.img" "$ME/new.conf" ::/loader/entries/mobian.conf
	mcopy -i "$W/boot/esp.img" ::/loader/entries/mobian.conf - | diff "$ME/mobian.conf" - > "$L/esp-entry.diff" || true
	rm -rf "${ME:?}"
	# The ESP's two dtbs: 7.2.15-23surya's (POCO_ESP_DTBS, a folder with both), over the k22 ROM's 22surya pair, each
	# checked against poco/kernel-23surya.sha256 and read back; U-Boot loads the panel's one. The kernel and the
	# initrd stay the k22 ROM's (case A: 23surya's Image is 22surya's, and none of the changed modules is in the
	# initrd). An upgraded POCO gets them from the package (below: vibeos-esp-dtb), as 0.1.7 itself did not
	ED=${POCO_ESP_DTBS:?set POCO_ESP_DTBS: a folder with the 23surya sm7150-xiaomi-surya-huaxing.dtb and -tianma.dtb}
	for d in sm7150-xiaomi-surya-huaxing.dtb sm7150-xiaomi-surya-tianma.dtb; do
		[ "$(sha256sum < "$ED/$d" | cut -d' ' -f1)" = "$(sed -n "s/^\([0-9a-f]\{64\}\)  $d\$/\1/p" "$T/poco/kernel-23surya.sha256")" ] ||
			{ echo "POCO_ESP_DTBS: $d is not the K1 build's (poco/kernel-23surya.sha256)" >&2; exit 1; }
		was=$(mcopy -i "$W/boot/esp.img" "::/dtb/qcom/$d" - | sha256sum | cut -c1-16)
		mcopy -o -i "$W/boot/esp.img" "$ED/$d" "::/dtb/qcom/$d"
		mcopy -i "$W/boot/esp.img" "::/dtb/qcom/$d" - | cmp -s - "$ED/$d" || { echo "ESP: $d not written" >&2; exit 1; }
		log "ESP dtb/qcom/$d <- 23surya's ($(sha256sum < "$ED/$d" | cut -c1-16); was $was)"
	done
	# The same two in the package, for a POCO that is upgraded (its ESP keeps the device trees its zip wrote: 0.1.3
	# to 0.1.6 had 22surya's, without the call's record and music links): vibeos-esp-dtb puts them on the ESP where
	# it has one of poco/esp-dtb-replaces, keeping the old ones beside them; vibeos-esp-dtb-check.service, on the
	# first start with them, puts the old ones back if no sound card comes up
	DD=$P/usr/lib/vibeos-device/dtb
	install -d -m 755 "$DD/qcom"
	: > "$DD/SHA256SUMS"
	for d in sm7150-xiaomi-surya-huaxing.dtb sm7150-xiaomi-surya-tianma.dtb; do
		install -m 644 "$ED/$d" "$DD/qcom/$d"
		echo "$(sha256sum < "$DD/qcom/$d" | cut -d' ' -f1)  $d" >> "$DD/SHA256SUMS"
		mcopy -i "$W/boot/esp.img" "::/dtb/qcom/$d" - | cmp -s - "$DD/qcom/$d" || { echo "$DD/qcom/$d: not the ESP's" >&2; exit 1; }
	done
	echo "$KVER" > "$DD/kernel"		# the kernel they go with: the tool leaves a phone running another alone
	grep -v '^#' "$T/poco/esp-dtb-replaces" | grep . > "$DD/replaces"
	[ "$(cut -c1-64 "$DD/replaces" | sort -u | wc -l)" = "$(wc -l < "$DD/replaces")" ] &&
		[ -z "$(cut -c1-64 "$DD/replaces" "$DD/SHA256SUMS" | sort | uniq -d)" ] ||
		{ echo "poco/esp-dtb-replaces: a sum twice, or one of the new device trees" >&2; exit 1; }
	chmod 644 "$DD/SHA256SUMS" "$DD/replaces" "$DD/kernel"
	install -D -m 755 "$T/poco/vibeos-esp-dtb" "$P/usr/libexec/vibeos-device/vibeos-esp-dtb"
	install -D -m 644 "$T/poco/vibeos-esp-dtb-check.service" "$P/usr/lib/systemd/system/vibeos-esp-dtb-check.service"
	POSTINST_EXTRA="$POSTINST_EXTRA vibeos-esp-dtb-check.service"
	log "/usr/lib/vibeos-device/dtb: the ESP's two device trees and what they replace ($(wc -l < "$DD/replaces") sums), for vibeos-esp-dtb"
	# POCO_ESP_KERNEL: the same kernel built again (7.2.15-surya, its EFI zboot vmlinuz.efi), e.g. with a neutral
	# banner, on the ESP instead of the k22 ROM's. Written over the old file's own clusters, so the FAT, the
	# directory entry and FSInfo stay as they were: it must be the same size, in one run of clusters
	if [ -n "${POCO_ESP_KERNEL:-}" ]; then
		[ "$(mcopy -i "$W/boot/esp.img" ::/vmlinuz-mobian - | wc -c)" = "$(stat -c %s "$POCO_ESP_KERNEL")" ] ||
			{ echo "ESP: $POCO_ESP_KERNEL is not vmlinuz-mobian's size" >&2; exit 1; }
		python3 -I - "$W/boot/esp.img" "$POCO_ESP_KERNEL" "$(mshowfat -i "$W/boot/esp.img" ::/vmlinuz-mobian)" <<-'PYEOF'
		import re, struct, sys
		img, new, chain = sys.argv[1:4]
		m = re.fullmatch(r"\S+ <(\d+)-(\d+)>", chain.strip())
		assert m, "vmlinuz-mobian is not one run of clusters: " + chain
		first, last = int(m[1]), int(m[2])
		with open(img, "r+b") as f:
		    bs = f.read(512)
		    sec, spc, res, nfat = struct.unpack_from("<HBHB", bs, 11)
		    fatsz = struct.unpack_from("<I", bs, 36)[0]
		    clus = sec * spc
		    data = open(new, "rb").read()
		    assert len(data) <= (last - first + 1) * clus
		    f.seek((res + nfat * fatsz) * sec + (first - 2) * clus)
		    f.write(data)
		PYEOF
		mcopy -i "$W/boot/esp.img" ::/vmlinuz-mobian - | cmp -s - "$POCO_ESP_KERNEL" || { echo "ESP: vmlinuz-mobian not replaced" >&2; exit 1; }
		log "ESP vmlinuz-mobian <- $POCO_ESP_KERNEL ($(sha256sum < "$POCO_ESP_KERNEL" | cut -c1-16)), in its own clusters"
	fi
	# the boot splash in the ESP's initrd: given this package's theme below (after the splash), and kept as
	# plymouthd.conf chooses on the phone by vibeos-esp-splash: the postinst (after the splash's own part), a theme
	# package's files (the trigger), plymouth-set-default-theme (vibeos-esp-splash.path)
	install -D -m 755 "$T/poco/vibeos-initrd-theme" "$P/usr/libexec/vibeos-device/vibeos-initrd-theme"
	install -m 755 "$T/poco/vibeos-esp-splash" "$P/usr/libexec/vibeos-device/vibeos-esp-splash"
	install -D -m 644 "$T/poco/vibeos-esp-splash.service" "$P/usr/lib/systemd/system/vibeos-esp-splash.service"
	install -m 644 "$T/poco/vibeos-esp-splash.path" "$P/usr/lib/systemd/system/vibeos-esp-splash.path"
	POSTINST_EXTRA="$POSTINST_EXTRA vibeos-esp-splash.path"
	POSTINST_LATE='# the boot splash in the ESP'"'"'s initrd: the theme plymouthd.conf chooses (vibeos-esp-splash)
	if [ -z "${DPKG_ROOT:-}" ] && [ -d /run/systemd/system ]; then
		systemctl start vibeos-esp-splash.path 2> /dev/null || true
		/usr/libexec/vibeos-device/vibeos-esp-splash || echo "vibeos-device-poco: the boot splash in the ESP'"'"'s initrd is unchanged" >&2
	fi'
	POSTINST_TRIGGERED=$POSTINST_LATE
	POSTINST_LATE=$POSTINST_LATE'
	# the device trees on the ESP: this package'"'"'s, where it has older ones (vibeos-esp-dtb), from the next start
	if [ -z "${DPKG_ROOT:-}" ] && [ -d /run/systemd/system ]; then
		/usr/libexec/vibeos-device/vibeos-esp-dtb || echo "vibeos-device-poco: the device trees on the ESP are unchanged" >&2
	fi'
	TRIGGERS='interest-noawait /usr/share/plymouth/themes'
	DESC="POCO X3 NFC (surya): kernel 7.2.15-23surya modules (the kernel, initramfs and device trees are on the ESP; an upgrade puts these device trees there), the POCO's firmware, hexagonrpcd, sensors, UCM, sleep, cameras and tuning"
	;;
s5e)
	# The Tab S5e: device stage device-20261111-dual (device.sh, read from the tablet 11-11; its firmware from
	# the tablet's vendor/modem partitions), with the tablet's kernel since 11-19 (7.2.15-gts4lv-uc: slot image
	# linux-k11-uc.img e57e0831, modules from that build's modules_install) and the two device files the tablet
	# changed since, from work-20261119/tabk: gts4lv-powerkey as the tablet runs it on 11-24 (5ef44a11: radios
	# left as they are for a sleep since 11-20, the power key passed on to the shell, and only the upside-down
	# portrait swaps the volume keys, as the volume slider is vertical). Its touchboost.py (0.1.5: tabk's, c083032f)
	# is input-boost since 0.1.6
	ST=${S5E_STAGE:?set S5E_STAGE}
	TK=${S5E_TABK:?set S5E_TABK}
	[ "$(sha256sum < "$TK/gts4lv-powerkey.20261124" | cut -c1-16)" = 5ef44a117b8b5dda ] ||
		{ echo "$TK/gts4lv-powerkey.20261124: not the tablet's of 11-24 (5ef44a11)" >&2; exit 1; }
	(cd "$ST/root" && tar -cf - .) | tar -C "$P" -xpf - --no-same-owner
	# the stage's "Android" app (restart into LineageOS) gets its AppStream entry, which the stage has none of: the
	# store's developer line, age rating and description for it (s5e/de.gts4lv.BootAndroid.metainfo.xml)
	[ -f "$P/usr/share/applications/de.gts4lv.BootAndroid.desktop" ] ||
		{ echo "no de.gts4lv.BootAndroid.desktop in the S5e stage" >&2; exit 1; }
	install -D -m 644 "$T/s5e/de.gts4lv.BootAndroid.metainfo.xml" "$P/usr/share/metainfo/de.gts4lv.BootAndroid.metainfo.xml"
	log "/usr/share/metainfo/de.gts4lv.BootAndroid.metainfo.xml <- s5e/ (the Android app's AppStream entry)"
	KVER=7.2.15-gts4lv-uc
	rm -rf "$P/usr/lib/modules"; modules $KVER "${S5E_MODULES:?set S5E_MODULES}"
	# touchboost.py's floors, in input-boost: the CPUs at 1.32 and 1.36 GHz, the Adreno 615 at 355 MHz while touched (its
	# drop-in gpu.conf), at rest at its lowest; the GPU yielded while a game holds it (gts4lv-gpu-boost's
	# /run/gts4lv-gpu-boost: a touch's release used to put it back to 180 MHz in the middle of a match), held while
	# a camera streams, every floor while a video records
	no_touchboost
	boost "[Service]" "Environment=INPUT_BOOST_GPU=/sys/class/devfreq/5000000.gpu" "Environment=INPUT_BOOST_GPU_HZ=355000000" \
		"Environment=\"INPUT_BOOST_CPU=policy0=1324800 policy6=1363200\"" \
		"Environment=INPUT_BOOST_GPU_YIELD=/run/gts4lv-gpu-boost" \
		"Environment=INPUT_BOOST_GPU_WHILE=/sys/devices/platform/soc@0/acb3000.isp/power/runtime_status" \
		"Environment=\"INPUT_BOOST_ALL_WHILE=/sys/devices/platform/soc@0/acb3000.isp/power/runtime_status /sys/devices/platform/soc@0/aa00000.video-codec/power/runtime_status\""
	for f in $(cd "$P" && find . -name gts4lv-powerkey -type f | sed 's|^\./||'); do install -m 755 "$TK/gts4lv-powerkey.20261124" "$P/$f"; log "/$f <- tabk/gts4lv-powerkey.20261124"; done
	# gts4lv-modem's RAM copies of the modem's own storage (modemst1/2, fsg, fsc in /run/gts4lv/efs: this tablet's NV
	# data, which rmtfs serves the modem) and its rmtfs and tqftpserv logs were world-readable (0644 in a 0755 folder):
	# root's alone now, UMask=0077 for the unit (rmtfs and tqftpserv are its own children, root's; nothing else reads
	# them). /run/gts4lv itself stays 0755 when this unit is the first to make it (the init's dualboot marker in it is
	# the Boot Android launcher's TryExec, read in the user's session)
	U=$P/etc/systemd/system/gts4lv-modem.service
	grep -qx 'ExecStart=/usr/local/sbin/gts4lv-modem' "$U" && grep -q 'mkdir -p /run/gts4lv/efs' "$P/usr/local/sbin/gts4lv-modem" &&
		grep -q 'rmtfs -r -o /run/gts4lv/efs' "$P/usr/local/sbin/gts4lv-modem" || { echo "$U: not the gts4lv-modem that copies the modem storage" >&2; exit 1; }
	! grep -q '^User=\|^UMask=' "$U" || { echo "$U: a User= or UMask= of its own" >&2; exit 1; }
	mkdir -p "$U.d"
	printf '%s\n' '[Service]' '# the modem storage copies (/run/gts4lv/efs) and the logs of rmtfs and tqftpserv: root'"'"'s alone' 'UMask=0077' \
		'ExecStartPre=/usr/bin/mkdir -p -m 0755 /run/gts4lv' > "$U.d/50-vibeos-private.conf"
	chmod 644 "$U.d/50-vibeos-private.conf"
	log "gts4lv-modem: UMask=0077 (the modem storage copies and their logs root's alone; /run/gts4lv 0755)"
	(cd "$P/usr/lib/firmware" && find . -type f | sed 's|^\./||') > "$L/stage-firmware.txt"
	echo "stage firmware: $(wc -l < "$L/stage-firmware.txt") files from $ST/root (the tablet's vendor/modem partitions, 11-11)" >> "$L/firmware.txt"
	# the SSC's sensor configs (sensors/config, 18 files): Samsung's per-model values, as the tablet's persist keeps
	# them next to its registry; only the fallback when persist cannot be read (gts4lv-sensors-setup copies each
	# tablet's own registry at the first start). Ruling 2026-11-27: shipped as they are
	echo "sensor config: Samsung per-model (from the vendor persist layout); each tablet uses its own persist calibration at first boot" >> "$L/firmware.txt"
	for u in $(sed -e 's/#.*//' "$ST/enable"); do
		[ "$u" != touchboost.service ] || continue	# input-boost (above)
		[ -e "$P/etc/systemd/system/$u" ] || [ -e "$P/usr/lib/systemd/system/$u" ] || [ -e "$P/lib/systemd/system/$u" ] ||
			{ POSTINST_EXTRA="$POSTINST_EXTRA $u"; continue; }
		enable "$u"
	done
	identity gts4lv "Galaxy Tab S5e" Samsung "Galaxy Tab S5e" tablet
	video h264,hevc		# venus; VP9 is not offered (software), 10-bit HEVC neither
	DEPS="hexagonrpcd, rmtfs, qrtr-tools, tqftpserv"
	[ -n "${TEST_OUT:-}" ] || cp $O/work/downloads/s5e/*.deb "$W/debs/"
	cp "$ST"/debs/*.deb "$W/debs/"
	# iio-sensor-proxy: VibeOS's 3.9-1+vibeos2 (ssc_iio) in place of the stage's 3.9-1+gts4lv3, whose early claim and
	# light smoothing it has. It runs on this package's libssc.so.2, as +gts4lv3 did.
	ssc_iio 3.9-1+gts4lv3
	# boot: the recovery partition as the tablet has it since 11-19 (U-Boot dual + LineageOS recovery in its
	# first 34 MiB, from the 11-19 backup), with linux-k11-uc.img (kernel + initramfs + DT) at 34 MiB; the
	# installer writes the extent list at its end. The kit's extents and keepmisc tools.
	B=$TK/recovery-partition-before-k11-20261119.img
	[ "$(sha256sum < "$B" | cut -c1-16)" = 0ae284819ec38554 ] || { echo "$B: not the 11-19 recovery backup" >&2; exit 1; }
	[ "$(sha256sum < "$TK/linux-k11-uc.img" | cut -c1-16)" = e57e083136ad5cb8 ] || { echo "linux-k11-uc.img: not e57e0831" >&2; exit 1; }
	# the slot image with regulatory.db in its ramdisk (cfg80211 is built in): its kernel must be tabk/Image-uc.gz,
	# and the kit's repack-v2.py must give the image back byte for byte before it changes the ramdisk
	SL=$W/slot; mkdir -p "$SL"
	python3 -I - "$TK/linux-k11-uc.img" "$SL" <<'EOF'
import struct, sys
b = open(sys.argv[1], 'rb').read()
assert b[:8] == b'ANDROID!'
ks, ka, rs = struct.unpack_from('<III', b, 8)
ps, = struct.unpack_from('<I', b, 36)
o = ps + -(-ks // ps) * ps
open(sys.argv[2] + '/kernel', 'wb').write(b[ps:ps + ks])
open(sys.argv[2] + '/ramdisk', 'wb').write(b[o:o + rs])
EOF
	cmp -s "$SL/kernel" "$TK/Image-uc.gz" || { echo "linux-k11-uc.img: its kernel is not tabk/Image-uc.gz" >&2; exit 1; }
	python3 -I "$TK/repack-v2.py" "$TK/linux-k11-uc.img" "$SL/same.img" && cmp -s "$SL/same.img" "$TK/linux-k11-uc.img" ||
		{ echo "repack-v2.py does not give linux-k11-uc.img back" >&2; exit 1; }
	# S5E_KERNEL: the same kernel built again (7.2.15-gts4lv-uc, gzip -9n of its Image), e.g. with a neutral
	# banner, in the slot image instead of tabk/Image-uc.gz
	KG=${S5E_KERNEL:-$TK/Image-uc.gz}
	REGDB_KERNEL=$KG
	# the ramdisk's /init <- s5e/init (11-23): the root shells over USB (telnet, SSH, the ACM serial console) only
	# with gts4lv.debug on the command line, which only U-Boot's rescue entry passes (S5E_UBOOT below). Every other
	# member of the cpio stays byte for byte; rewritten unchanged, the ramdisk must come back byte for byte first.
	python3 -I - "$SL/ramdisk" "$T/s5e/init" <<'EOF'
import subprocess, sys, hashlib, zlib
rd, new = sys.argv[1:3]
raw = open(rd, 'rb').read()
z = zlib.decompressobj(31)
c = z.decompress(raw)
assert z.eof and not z.unused_data, "the ramdisk is not one gzip member"
def members(c):
    i, out = 0, []
    while True:
        h = c[i:i + 110]
        assert h[:6] == b'070701', "not a newc cpio at %d" % i
        f = [int(h[6 + 8 * k:14 + 8 * k], 16) for k in range(13)]
        ns, fs = f[11], f[6]
        name = c[i + 110:i + 110 + ns - 1]
        d0 = (i + 110 + ns + 3) & ~3
        out.append([f, name, c[d0:d0 + fs]])
        i = (d0 + fs + 3) & ~3
        if name == b'TRAILER!!!':
            return out, c[i:]
def cpio(ms):
    b = bytearray()
    for f, name, data in ms:
        f = f[:6] + [len(data)] + f[7:]
        b += b'070701' + b''.join(b'%08X' % x for x in f) + name + b'\0'
        b += b'\0' * (-len(b) % 4) + data
        b += b'\0' * (-len(b) % 4)
    return bytes(b + b'\0' * (-len(b) % 512))
def gz(b):
    return subprocess.run(['gzip', '-9n'], input=b, stdout=subprocess.PIPE, check=True).stdout
ms, rest = members(c)
assert not rest.strip(b'\0') and cpio(ms) == c, "the cpio does not come back byte for byte"
assert gz(c) == raw, "gzip -9n does not give the ramdisk back byte for byte"
init = [m for m in ms if m[1] == b'init']
assert len(init) == 1 and hashlib.sha256(init[0][2]).hexdigest() == \
    '37febcd00efbb64ec2f66df7cdf83b24eb3b0762475b6c412bfd62ec16d05e48', "the ramdisk's /init is not the 11-11 one"
init[0][2] = open(new, 'rb').read()
assert b'gts4lv.debug' in init[0][2]
open(rd, 'wb').write(gz(cpio(ms)))
EOF
	log "initramfs: /init <- s5e/init ($(sha256sum < "$T/s5e/init" | cut -c1-16)): the root shells over USB only with gts4lv.debug"
	regdb_append "$SL/ramdisk"
	python3 -I "$TK/repack-v2.py" "$TK/linux-k11-uc.img" "$SL/linux-k11-uc-regdb.img" --ramdisk "$SL/ramdisk" --kernel "$KG"
	[ -z "${S5E_KERNEL:-}" ] || log "slot image kernel <- $S5E_KERNEL ($(sha256sum < "$S5E_KERNEL" | cut -c1-16))"
	head -c $((34 * 1048576)) "$B" > "$W/boot/recovery.img"
	# S5E_UBOOT: the dual-boot U-Boot built by s5e/build-uboot.sh, whose default environment must be s5e/uboot.env
	# (its rescue entry passes gts4lv.debug), in place of the backup's in the first 4 MiB: the DTB appended to it,
	# the recovery_dtbo and the header stay (as the kit's swap-uboot.py does it); put back in unchanged, the old
	# U-Boot must give the backup's 4 MiB back byte for byte first
	python3 -I - "$W/boot/recovery.img" "${S5E_UBOOT:?set S5E_UBOOT: U-Boot from s5e/build-uboot.sh}" "$T/s5e/uboot.env" <<'EOF'
import gzip, struct, sys, zlib
rec, new, envf = sys.argv[1:4]
PAGE, LIN = 4096, 4 << 20
d = open(rec, 'rb').read()
assert d[:8] == b'ANDROID!'
ks, kaddr, rs, raddr, ss, saddr, taddr, ps, hv = struct.unpack_from('<9I', d, 8)
assert ps == PAGE and hv == 1 and rs == 0 and ss == 0
dtbo_size, dtbo_off = struct.unpack_from('<IQ', d, 1632)
pad = lambda n: n + (-n) % PAGE
z = zlib.decompressobj(31)
old = z.decompress(d[PAGE:PAGE + ks])
dtb = z.unused_data
assert dtb[:4] == b'\xd0\x0d\xfe\xed' and struct.unpack('>I', dtb[4:8])[0] == len(dtb), "no single DTB after U-Boot"
assert dtbo_off == PAGE + pad(ks)
dtbo = d[dtbo_off:dtbo_off + dtbo_size]
def head(u):
    k = gzip.compress(u, 9, mtime=0) + dtb
    h = bytearray(d[:PAGE])
    struct.pack_into('<I', h, 8, len(k))
    struct.pack_into('<Q', h, 1636, PAGE + pad(len(k)))
    img = bytes(h) + k + b'\0' * ((-len(k)) % PAGE) + dtbo + b'\0' * ((-len(dtbo)) % PAGE)
    assert len(img) <= LIN
    return img + b'\0' * (LIN - len(img))
assert head(old) == d[:LIN], "the old U-Boot does not give the first 4 MiB back"
u = open(new, 'rb').read()
env = [l for l in open(envf).read().split('\n') if l and not l.startswith('#')]
assert u.count(b'\0'.join(e.encode() for e in env) + b'\0\0') == 1, "U-Boot's default environment is not s5e/uboot.env"
assert any(e.startswith('linux_rescue=') and 'gts4lv.debug' in e for e in env)
open(rec, 'r+b').write(head(u))
EOF
	log "recovery.img: U-Boot <- $S5E_UBOOT ($(sha256sum < "$S5E_UBOOT" | cut -c1-16)), environment s5e/uboot.env ($(sha256sum < "$T/s5e/uboot.env" | cut -c1-16))"
	cat "$SL/linux-k11-uc-regdb.img" >> "$W/boot/recovery.img"
	log "recovery.img: linux-k11-uc.img with regulatory.db in its ramdisk ($(sha256sum < "$SL/linux-k11-uc-regdb.img" | cut -c1-16))"
	rm -rf "${SL:?}"
	[ $(stat -c %s "$W/boot/recovery.img") -le $((72744960 - 524288)) ] || { echo "recovery.img does not leave 512 KiB for the extents" >&2; exit 1; }
	cp "${S5E_KIT_TOOLS:?set S5E_KIT_TOOLS}/extents" "$S5E_KIT_TOOLS/keepmisc" "$S5E_KIT_TOOLS/dmlinear" "$W/boot/"
	# gdm starts after systemd-user-sessions, which waits for network.target, which waits for NetworkManager: these
	# two oneshots, ordered ahead of them, hold the GUI too
	for u in gts4lv-usbnet gts4lv-wifi-mac; do [ -f "$P/etc/systemd/system/$u.service" ] || { echo "no $u.service in the S5e stage" >&2; exit 1; }; done
	not_held gts4lv-usbnet.service 1min "Ordered before network.target, which gdm waits for (systemd-user-sessions)."
	not_held gts4lv-wifi-mac.service 1min "Ordered before NetworkManager, which gdm waits for (network.target, systemd-user-sessions)."
	DESC="Galaxy Tab S5e (gts4lv): kernel 7.2.15-gts4lv-uc modules (the kernel is in the recovery partition behind U-Boot), the tablet's firmware, modem, audio, touch, power key, USB/OTG, sensors and boot settings"
	;;
s20)
	# The Galaxy S20 FE on the whole phone (owner, 2026-11-24): the system zip makes all of userdata the partition
	# named vibeos; LineageOS Recovery stays in RECOVERY, the way back. BOOT = S20_BOOT: the stock BOOT's header and
	# DT table, the shim with U-Boot (branch r8s-ub13: ub13 with r8s.debug on "Rescue shell (USB)") as its kernel, and
	# a FIT of the release kernel, its initramfs (s20/build-initramfs.sh) built in, as its ramdisk. s20/check-boot.py
	# holds it to that: the U-Boot entries, the FIT's kernel = S20_KBUILD's Image byte for byte (the build whose
	# modules this package carries), its initramfs's /init = s20/init, no key in it. TEST_OUT with S20_TEST_BOOT=1:
	# a harness build that ships a boot image failing those checks (never one to publish)
	G=${S20_DIR:?set S20_DIR}
	KB=${S20_KBUILD:?set S20_KBUILD: the build directory of the release kernel}
	SB=${S20_BOOT:?set S20_BOOT: the boot image}
	KVER=$(cat "$KB/include/config/kernel.release")
	if ! python3 -I "$T/s20/check-boot.py" "$SB" "$KB/arch/arm64/boot/Image" "$T/s20/init" > "$L/check-boot.txt"; then
		if [ -n "${TEST_OUT:-}" ] && [ "${S20_TEST_BOOT:-}" = 1 ]; then
			log "S20_TEST_BOOT: a boot image that fails s20/check-boot.py, for the harness only: $(grep FAIL "$L/check-boot.txt" | tr '\n' ' ')"
		else
			cat "$L/check-boot.txt" >&2; echo "$SB is not a boot image to publish (s20/check-boot.py)" >&2; exit 1
		fi
	fi
	REGDB_KERNEL=$KB/arch/arm64/boot/Image
	! grep -q '^ok: the regulatory database' "$L/check-boot.txt" || REGDB_RD=done
	MS=$W/modstage/lib/modules/$KVER
	mkdir -p "$MS"
	while read -r o; do
		k=${o%.o}.ko
		install -D -m 644 "$KB/$k" "$MS/kernel/$k"
		aarch64-linux-gnu-strip --strip-debug "$MS/kernel/$k"
	done < "$KB/modules.order"
	cp "$KB/modules.order" "$KB/modules.builtin" "$KB/modules.builtin.modinfo" "$MS/"
	sed -i 's/\.o$/.ko/; s|^|kernel/|' "$MS/modules.order"
	# the sensor hub's driver is built in that tree (the phone's updates/bcm4775-shub.ko is the same module, 11-24)
	[ -f "$MS/kernel/drivers/iio/common/bcm4775_shub/bcm4775-shub.ko" ] || { echo "$KB builds no bcm4775-shub.ko" >&2; exit 1; }
	# S20_SHUB_KO: the sensor hub's driver the phone runs, byte for byte, in the tree's module's place (0.1.4.3:
	# linux-r8s-gnss 45d57acf, the GNSS engine as /dev/bcm4775-gnss; the S20's loaded module had its build ID and
	# its sensors worked, 2026-11-25). Built against this kernel: its vermagic, and every symbol CRC it asks for is
	# KB's Module.symvers's
	if [ -n "${S20_SHUB_KO:-}" ]; then
		MI=$(command -v modinfo || echo /sbin/modinfo)
		[ "$("$MI" -F vermagic "$S20_SHUB_KO" | cut -d' ' -f1)" = "$KVER" ] || { echo "$S20_SHUB_KO: not built for $KVER" >&2; exit 1; }
		/sbin/modprobe --dump-modversions "$S20_SHUB_KO" | awk '{print $2, $1}' | LC_ALL=C sort > "$W/shub-crcs.txt"
		awk '{print $2, $1}' "$KB/Module.symvers" | LC_ALL=C sort > "$W/kb-crcs.txt"
		[ -z "$(LC_ALL=C join -a1 "$W/shub-crcs.txt" "$W/kb-crcs.txt" | awk 'NF != 3 || $2 != $3')" ] ||
			{ echo "$S20_SHUB_KO: a symbol CRC that $KB/Module.symvers does not have" >&2; exit 1; }
		install -m 644 "$S20_SHUB_KO" "$MS/kernel/drivers/iio/common/bcm4775_shub/bcm4775-shub.ko"
		log "bcm4775-shub.ko <- $S20_SHUB_KO ($(sha256sum < "$S20_SHUB_KO" | cut -c1-16), build ID $(readelf -n "$S20_SHUB_KO" | sed -n 's/.*Build ID: //p'); $(wc -l < "$W/shub-crcs.txt") symbol CRCs = KB's)"
		rm -f "$W/shub-crcs.txt" "$W/kb-crcs.txt"
	else
		log "bcm4775-shub.ko: S20_KBUILD's own (no S20_SHUB_KO: $(strings "$MS/kernel/drivers/iio/common/bcm4775_shub/bcm4775-shub.ko" | grep -q bcm4775-gnss && echo with || echo without) /dev/bcm4775-gnss)"
	fi
	modules "$KVER" "$W/modstage/lib/modules"
	# Wi-Fi (QCA6390, ath11k): linux-firmware's amss.bin and m3.bin, and Samsung's board file (the stock vendor
	# image's /firmware/qca6390/bdwlan.elf) as board.bin; no board-2.bin, which ath11k would read first. The phone's
	# set since 2026-11-18, file for file (amss.bin 8ab2a064, m3.bin 1921d25e, board.bin 9fe8b78f)
	A11=usr/lib/firmware/ath11k/QCA6390/hw2.0
	for f in amss.bin:8ab2a06422e39890 m3.bin:1921d25edb52f90a Notice.txt:; do
		[ -z "${f#*:}" ] || [ "$(sha256sum < "$G/kit/wifi-fw/linux-firmware/${f%%:*}" | cut -c1-16)" = "${f#*:}" ] ||
			{ echo "kit/wifi-fw/linux-firmware/${f%%:*} is not the phone's (${f#*:})" >&2; exit 1; }
		f=${f%%:*}
		install -D -m 644 "$G/kit/wifi-fw/linux-firmware/$f" "$P/$A11/$f"
		echo "$A11/$f $(sha256sum < "$P/$A11/$f" | cut -c1-16) $G/kit/wifi-fw/linux-firmware (linux-firmware)" >> "$L/firmware.txt"
	done
	[ "$(sha256sum < "$G/kit/wifi-fw/vendor/bdwlan.elf" | cut -c1-16)" = 9fe8b78f8d831693 ] || { echo "kit/wifi-fw/vendor/bdwlan.elf is not the stock one" >&2; exit 1; }
	install -D -m 644 "$G/kit/wifi-fw/vendor/bdwlan.elf" "$P/$A11/board.bin"
	echo "$A11/board.bin 9fe8b78f8d831693 the stock vendor image's /firmware/qca6390/bdwlan.elf" >> "$L/firmware.txt"
	# the sensor hub's patch (HUBB23030400, BCM4775 A1): LineageOS's kernel source, lineage-24.0 97369af7,
	# drivers/sensorhub/brcm/bbdpl/r_os/bbd_patch_file_r8.h, its C strings as the text they hold (bcm4775-shub.ko
	# asks for brcm/bcm4775b1-shub-r8s.patch); the same bytes as the phone's
	[ "$(sha256sum < "${S20_SHUB:?set S20_SHUB}" | cut -c1-16)" = 3b2a01e5dffdeabd ] || { echo "$S20_SHUB is not HUBB23030400 (3b2a01e5)" >&2; exit 1; }
	install -D -m 644 "$S20_SHUB" "$P/usr/lib/firmware/brcm/bcm4775b1-shub-r8s.patch"
	echo "usr/lib/firmware/brcm/bcm4775b1-shub-r8s.patch 3b2a01e5dffdeabd github.com/LineageOS/android_kernel_samsung_universal9830 97369af7bbd66581d3e993fea083f3eed02d3c20 drivers/sensorhub/brcm/bbdpl/r_os/bbd_patch_file_r8.h" >> "$L/firmware.txt"
	# A call's audio (owner 11-30: calls on every phone, and recorded). The ABOX firmware carries the call between the
	# modem, the mics and the amps: calliope (both cores, SRAM and DRAM: the kernel boots it for a call) and the speech
	# enhancement it loads when there (rxse, txse1, txse2), from the stock vendor image's /firmware as LineageOS bundles
	# its vendor files. S20_VENDOR_IMG: that image, the vendor partition of the phone's stock super (the same on every
	# S20 FE of that firmware: no per-unit data in it)
	VI=${S20_VENDOR_IMG:-$G/stock-super/vendor.img}
	rm -rf "${W:?}/abox-fw"; mkdir -p "$W/abox-fw"
	for f in calliope_sram.bin:fe0e100dfbb95015 calliope_dram.bin:b505c14b6d252681 calliope_sram_2.bin:5b60d9bccd02c40a \
		calliope_dram_2.bin:e3122d57e0b79bf1 rxse.bin:226688bc8016bc2e txse1.bin:5b9fbc7afb30abef txse2.bin:a5a95223e7d3bd5b; do
		n=${f%%:*}
		debugfs -R "dump /firmware/$n $W/abox-fw/$n" "$VI" 2> /dev/null
		[ -s "$W/abox-fw/$n" ] && [ "$(sha256sum < "$W/abox-fw/$n" | cut -c1-16)" = "${f#*:}" ] ||
			{ echo "$VI: no /firmware/$n, or not the stock one (${f#*:})" >&2; exit 1; }
		install -D -m 644 "$W/abox-fw/$n" "$P/usr/lib/firmware/$n"
		echo "usr/lib/firmware/$n ${f#*:} the stock vendor image's /firmware/$n" >> "$L/firmware.txt"
	done
	rm -rf "${W:?}/abox-fw"
	# cpd (s5123-cp) runs exynos-callaudio as a call's audio starts and once the last call is gone; exynos-callaudiod
	# is the session's org.mobian_project.CallAudio in place of callaudiod (the speaker, the mics' mute, the volume
	# keys in a call). cpd runs nothing when exynos-callaudio is not there, as in 0.1.6. exynos-callaudio-pw: the card's
	# PipeWire profile, Voice Call for a call when the kernel has hw:,2 "Call Record" (the UCM below)
	install -D -m 755 "$T/s20/exynos-callaudio" "$P/usr/local/sbin/exynos-callaudio"
	install -D -m 755 "$T/s20/exynos-callaudio-pw" "$P/usr/local/sbin/exynos-callaudio-pw"
	install -D -m 755 "$T/s20/exynos-callaudiod" "$P/usr/local/bin/exynos-callaudiod"
	install -D -m 644 "$T/s20/org.mobian_project.CallAudio.service" \
		"$P/usr/local/share/dbus-1/services/org.mobian_project.CallAudio.service"
	# Bluetooth's files (the stock vendor image's htbtfw20.tlv, htnv20.bin) wait until Bluetooth works (owner)
	S10E_STAGE=${S10E_STAGE:?set S10E_STAGE} S20_DIR=$G S20_SLEEP=${S20_SLEEP:?set S20_SLEEP} sh "$T/s20-files.sh" "$P"
	# UCM: r8s.conf with the Voice Call verb (VoiceCall.conf), which the card has only with hw:,2 "Call Record" (a
	# kernel whose ABOX driver makes it: linux-r8s's "Call Record, both sides of a call" on); the 0.1.6 kernel has
	# HiFi alone, as with the kit's r8s.conf. exynos-callaudio and the Phone app's call recording use it
	U=$P/usr/share/alsa/ucm2/Samsung/r8s
	[ "$(sha256sum < "$U/r8s.conf" | cut -c1-16)" = 1e34dddafe373434 ] ||
		{ echo "the kit's r8s.conf is not 1e34ddda (its HiFi-only one): look at it before replacing it" >&2; exit 1; }
	install -m 644 "$T/s20/ucm/r8s.conf" "$T/s20/ucm/VoiceCall.conf" "$U/"
	log "UCM S20 FE: r8s.conf and VoiceCall.conf <- s20/ucm ($(sha256sum < "$U/r8s.conf" | cut -c1-16), $(sha256sum < "$U/VoiceCall.conf" | cut -c1-16))"
	# HiFi.conf: the amps at stock's levels (digital 817) without the speaker-protection firmware (owner 12-15: full
	# volume, no protection); the kit's had them ~15 and ~21 dB under (speaker 700, earpiece 650). exynos-callaudiod
	# reads its in-call top levels from it.
	[ "$(sha256sum < "$U/HiFi.conf" | cut -c1-16)" = 1d6c3f2f772d8060 ] ||
		{ echo "the kit's HiFi.conf is not 1d6c3f2f (amps at 700/650): look at it before replacing it" >&2; exit 1; }
	install -m 644 "$T/s20/ucm/HiFi.conf" "$U/"
	log "UCM S20 FE: HiFi.conf <- s20/ucm ($(sha256sum < "$U/HiFi.conf" | cut -c1-16))"
	# WirePlumber: the card's profile around a call is exynos-callaudio's alone, as on the S10e, not also
	# WirePlumber's own Voice Call switch on ModemManager's calls (HiFi back before the call let go of the card)
	install -D -m 644 "$T/s20/61-exynos-callaudio-profile.conf" \
		"$P/etc/wireplumber/wireplumber.conf.d/61-exynos-callaudio-profile.conf"
	enable r8s-usb-net.service r8s-boot-ok.service r8s-sleepd.service s5123-modem.service r8s-efs-import.service
	not_held r8s-efs-import.service 1min "Ordered before NetworkManager, which gdm waits for (network.target, systemd-user-sessions)."
	# no swap line: since 11-20 the S20's old super is Lineage's again, and its fstab has the root only. No ssh:
	# the system image's stays off, as on every other device. neard: the image has none, but NFC does not work here
	# (the release kernel's s3fwrn5 leaves the RF calibration off), so one installed later stays off too
	mask console-setup.service keyboard-setup.service exim4.service lm-sensors.service systemd-binfmt.service \
		proc-sys-fs-binfmt_misc.automount proc-sys-fs-binfmt_misc.mount neard.service
	identity r8s "Galaxy S20 FE" Samsung "Galaxy S20 FE"
	sleepd r8s-sleepd
	gnss s20 "$P/etc/r8s-sleepd.conf"
	video h264,hevc		# MFC; VP9 not tried yet
	cp "$SB" "$W/boot/boot.img"
	# the power-on logo, which the device zip puts into up_param as the S10e's does: src/s10e-logo (the same tar
	# rewrite; up_param is the S10e's format), logo.jpg from splash/vibeos (the VibeOS logo where Plymouth's boot.png
	# has it, 1080x2400) and the S20's two unlocked-bootloader warnings (black, on the S20 since 11-17)
	[ "$(od -An -tx1 -j 16 -N 4 "$T/src/s10e-logo" 2>/dev/null | tr -d ' \n')" = 0200b700 ] ||
		{ echo "no static aarch64 $T/src/s10e-logo: make -C $T/src" >&2; exit 1; }
	cp "$T/src/s10e-logo" "$W/boot/s10e-logo"; mkdir -p "$W/boot/boot-logo"
	cp "$T/splash/vibeos/s20/logo.jpg" "$G/boot-logo/svb_orange.jpg" "$G/boot-logo/booting_warning.jpg" "$W/boot/boot-logo/"
	[ "$(cd "$W/boot/boot-logo" && cat svb_orange.jpg booting_warning.jpg | sha256sum | cut -c1-16)" = bfda3d08a8e0c914 ] ||
		{ echo "$G/boot-logo: not the S20's warnings of 11-17" >&2; exit 1; }
	DESC="Galaxy S20 FE (r8s, G780F): the modules of kernel $KVER (in BOOT with U-Boot), Wi-Fi and sensor-hub firmware, the modem stack with the phone's own NV and Wi-Fi MAC read from its EFS, call audio (the ABOX firmware) and its recording, sleep, the quiet boot, the r8s settings (USB network, watchdog, sensors, UCM, panel cutout, GPU)"
	;;
nabu)
	# The Xiaomi Pad 5 (nabu, SM8150) with VibeOS in slot b: boot_b holds the boot image (header v0: kernel
	# 7.3.8-nabu with its DTB, and VibeOS's initramfs), the root is the "linux" partition, and slot a keeps
	# LineageOS, the way back (/etc/vibeos/android, below). NABU_STAGE (stage-20261125) is the tablet's device
	# half as it ran on 2026-11-25: firmware from the tablet's own modem_a/bluetooth_a and postmarketOS's
	# firmware-xiaomi-nabu (its firmware.txt names each file's source), hexagonrpcd (the PR#27 build) for the
	# SLPI's sensors, the UCM, the speakers' PipeWire protection, udev, sleep, clock and boot settings, the
	# restart into LineageOS, and debs/ (the Qualcomm packages and qbootctl). NABU_MODULES is kernel
	# 7.3.8-nabu's modules_install tree, the kernel of NABU_BOOT.
	ST=${NABU_STAGE:?set NABU_STAGE}
	(cd "$ST/root" && tar -cf - .) | tar -C "$P" -xpf - --no-same-owner
	# The SLPI's sensor registry: none ships. A tablet's own registry (its persist one, the factory and runtime
	# calibration among it) is that unit's data, so sensors/registry goes in empty, next to sensors/config; on the
	# first boot the SLPI builds the registry from sensors/config by itself (tested 2026-11-26: accelerometer, light
	# and compass work). The state directory goes in empty too: the postinst makes its registry/ and gives it to
	# fastrpc, the user hexagonrpcd-sdsp-sensorspd runs as. hexagonrpcd serves sensors/persist, a link to it, read-write
	SR=usr/share/qcom/sm8150/Xiaomi/nabu/sensors
	rm -rf "${P:?}/var/lib/hexagonrpc/nabu/persist" && install -d -m 755 "$P/var/lib/hexagonrpc/nabu/persist" || exit 1
	[ "$(readlink "$P/$SR/persist")" = /var/lib/hexagonrpc/nabu/persist ] || { echo "$SR/persist: not the link to the state" >&2; exit 1; }
	[ -d "$P/$SR/registry" ] && [ -z "$(ls -A "$P/$SR/registry")" ] || { echo "$SR/registry: missing or not empty (no unit's registry ships)" >&2; exit 1; }
	[ "$(ls "$P/$SR/config" | wc -l)" -gt 10 ] || { echo "no sensor config in $SR" >&2; exit 1; }
	[ -z "$(find "$P/var" -mindepth 1 ! -type d | head -n 1)" ] || { echo "state left in the stage's /var: $(find "$P/var" -mindepth 1 ! -type d | head -n 3 | tr '\n' ' ')" >&2; exit 1; }
	# nothing of the bring-up: no ssh keys or ssh settings, no USB network
	[ ! -e "$P/root" ] && [ ! -e "$P/etc/ssh" ] && [ -z "$(find "$P" -name '*usb-net*' -o -name '*bringup*' | head -n 1)" ] ||
		{ echo "bring-up files in the nabu stage" >&2; exit 1; }
	POSTINST_SH='# the sensor registry: the SLPI writes it (from sensors/config on the first boot), never replaced
	S=/var/lib/hexagonrpc/nabu/persist
	if getent passwd fastrpc > /dev/null; then
		[ -n "$(ls -A $S 2> /dev/null)" ] || { mkdir -p $S/registry && cp -a /usr/share/qcom/sm8150/Xiaomi/nabu/sensors/registry/. $S/registry/; }
		chown -R fastrpc:fastrpc $S
	fi
	# hexagonrpcd'"'"'s library in /usr/local/lib
	ldconfig
	# the suspend at screen-off: this package'"'"'s nabu-sleepd now, not at the next boot
	if [ -z "${DPKG_ROOT:-}" ] && [ -d /run/systemd/system ]; then
		systemctl daemon-reload || true
		systemctl --no-block restart nabu-sleepd.service || true
	fi'
	KVER=7.3.8-nabu
	rm -rf "$P/usr/lib/modules"; modules $KVER "${NABU_MODULES:?set NABU_MODULES}"
	# The cameras: 7.3.8-nabu's own qcom-camss has the camera fix (kjy-linux's vibeos-nabu-7.3.8 at 859db278d5fc, on
	# Kumar-Jy's nabu/7.3.y, which carries its four camss commits), so no module is swapped in any more. The stage's
	# /etc/modprobe.d/nabu-camss.conf, which keeps qcom_camss from loading (the 7.3.6 camss oops that fix cures), goes
	[ -f "$P/etc/modprobe.d/nabu-camss.conf" ] || { echo "$ST/root: no etc/modprobe.d/nabu-camss.conf" >&2; exit 1; }
	rm "$P/etc/modprobe.d/nabu-camss.conf"
	(cd "$P/usr/lib/firmware" && find . -type f | sed 's|^\./||') > "$L/stage-firmware.txt"
	echo "stage firmware: $(wc -l < "$L/stage-firmware.txt") files from $ST/root (sources: $ST/firmware.txt)" >> "$L/firmware.txt"
	# The SLPI's hexagonrpcd units (hexagonrpcd-sdsp*, started by 82-nabu-hexagonrpcd.rules) replace the generic
	# ADSP ones, and the kernel has the QRTR name service and the PD mapper built in
	mask hexagonrpcd.service hexagonrpcd-suspend.service pd-mapper.service qrtr-ns.service
	# qbootctl.service marks slot b's boot good, so the bootloader does not go back to slot a after its retries;
	# only once a GNOME Shell runs on seat0 (nabu/qbootctl-wait-for-shell.conf, nabu/wait-for-shell), not right
	# after sysinit as shipped. A /etc mask, as the bring-up tablet has until its way back is tested, keeps it off
	install -D -m 644 "$T/nabu/qbootctl-wait-for-shell.conf" "$P/etc/systemd/system/qbootctl.service.d/vibeos-wait-for-shell.conf"
	install -D -m 755 "$T/nabu/wait-for-shell" "$P/usr/libexec/vibeos-device/wait-for-shell"
	POSTINST_EXTRA="$POSTINST_EXTRA qbootctl.service"
	# Around a suspend (2026-12-08). The power key that wakes the tablet reaches the shell once it thaws, so the shell
	# goes to sleep ahead of every suspend, and the outputs gnome-settings-daemon turns on at each resume go off again
	# while it sleeps on (nabu/nabu-sleep-screen). The SLPI's FastRPC servers, which stop for every suspend, start again
	# after it, and iio-sensor-proxy restarts when the SLPI did (nabu/nabu-sensors-resume). PipeWire's ALSA nodes are
	# suspended before it, so that no open PCM keeps the ADSP streaming to the amps all through the sleep (2026-12-21,
	# nabu/nabu-sleep-audio). The sleep settings are this repository's (nabu/50-nabu-sleep.conf), in place of the
	# stage's: suspend allowed (2026-12-21), s2idle, as the SoC's deep sleep comes straight back
	for f in nabu-sleep-screen nabu-sensors-resume nabu-sleep-audio; do
		install -D -m 755 "$T/nabu/$f" "$P/usr/libexec/vibeos-device/$f"
		install -D -m 644 "$T/nabu/$f.service" "$P/usr/lib/systemd/system/$f.service"
	done
	POSTINST_EXTRA="$POSTINST_EXTRA nabu-sleep-screen.service nabu-sensors-resume.service nabu-sleep-audio.service"
	# The suspend when the screen goes off (2026-12-22): nothing suspended the tablet but gnome-settings-daemon's
	# automatic suspend after 15 idle minutes, and with the screen off it stayed awake (about 180 mA) all that time.
	# nabu/nabu-sleepd asks logind for a suspend 2 minutes after the screen goes off, again after a wake with the screen
	# still off, none while an inhibitor or audio holds it, so the units above run around each one (the phones'
	# sleepd suspends the kernel itself, with logind's suspend targets masked). On a running tablet (an upgrade) it
	# starts, or restarts with this package's, at once, without waiting for it (the first boot's setup runs before gdm)
	install -D -m 755 "$T/nabu/nabu-sleepd" "$P/usr/libexec/vibeos-device/nabu-sleepd"
	install -D -m 644 "$T/nabu/nabu-sleepd.service" "$P/usr/lib/systemd/system/nabu-sleepd.service"
	POSTINST_EXTRA="$POSTINST_EXTRA nabu-sleepd.service"
	[ -f "$P/etc/systemd/sleep.conf.d/50-nabu-sleep.conf" ] || { echo "$ST/root: no etc/systemd/sleep.conf.d/50-nabu-sleep.conf" >&2; exit 1; }
	install -m 644 "$T/nabu/50-nabu-sleep.conf" "$P/etc/systemd/sleep.conf.d/50-nabu-sleep.conf"
	# iio-sensor-proxy waits for the accelerometer, and is started once more when it found none (2026-12-21, in place of
	# the stage's drop-in, which only waited): nabu/50-nabu-wait-accel.conf, nabu/nabu-iio-sensor-proxy
	A=etc/systemd/system/iio-sensor-proxy.service.d/50-nabu-wait-accel.conf
	[ -f "$P/$A" ] || { echo "$ST/root: no $A" >&2; exit 1; }
	install -m 644 "$T/nabu/50-nabu-wait-accel.conf" "$P/$A"
	install -D -m 755 "$T/nabu/nabu-iio-sensor-proxy" "$P/usr/libexec/vibeos-device/nabu-iio-sensor-proxy"
	# Its own Wi-Fi and Bluetooth addresses, the factory ones from the persist partition (2026-12-21: the Wi-Fi's was a
	# new random one at each boot, and so was the IP address the router gave it; Bluetooth's the DT's, the same on
	# every Xiaomi Pad 5): nabu/nabu-mac, run by nabu/79-nabu-mac.rules and nabu/nabu-bt-address.service
	install -D -m 755 "$T/nabu/nabu-mac" "$P/usr/libexec/vibeos-device/nabu-mac"
	install -D -m 644 "$T/nabu/79-nabu-mac.rules" "$P/usr/lib/udev/rules.d/79-nabu-mac.rules"
	install -D -m 644 "$T/nabu/nabu-bt-address.service" "$P/usr/lib/systemd/system/nabu-bt-address.service"
	POSTINST_EXTRA="$POSTINST_EXTRA nabu-bt-address.service"
	identity nabu "Xiaomi Pad 5" Xiaomi "Xiaomi Pad 5" tablet
	video h264		# iris; HEVC stopped the firmware (sys error, 7.3.6-nabu, 2026-11-25), VP9 decodes in software (60-nabu-gst-iris.conf ranks the V4L2 VP9 and HEVC decoders down)
	DEPS="hexagonrpcd, rmtfs, qrtr-tools, tqftpserv, qbootctl"
	(cd "$ST/debs" && sha256sum -c --quiet ../debs.sha256) || { echo "$ST/debs: not the stage's packages" >&2; exit 1; }
	cp "$ST"/debs/*.deb "$W/debs/"
	ssc_iio		# iio-sensor-proxy 3.9-1+vibeos2 (the system's libssc2)
	# boot: boot_b's image, byte for byte the one the tablet boots (7.3.8-1, 2026-12-08: this kernel, NABU_MODULES's
	# nt36523_ts in its initramfs, no bring-up masks on its command line)
	BI=${NABU_BOOT:?set NABU_BOOT}
	[ "$(sha256sum < "$BI" | cut -c1-16)" = e6440222516aaf58 ] || { echo "$BI: not the boot_b image 7.3.8-1" >&2; exit 1; }
	install -m 644 "$BI" "$W/boot/boot_b.img"	# readable: the input is root's 0600 (test/device-audit.sh)
	log "boot_b $(sha256sum < "$W/boot/boot_b.img" | cut -c1-16)"
	DESC="Xiaomi Pad 5 (nabu): kernel 7.3.8-nabu modules (the kernel and initramfs are in boot_b), the tablet's firmware, hexagonrpcd and the SLPI's sensors, the suspend when the screen goes off, the screen, the sensors and the sound card around a suspend, UCM, speaker protection, video, clock, sleep and boot settings, the restart into LineageOS (slot a)"
	;;
*) echo "unknown device $DEV" >&2; exit 1 ;;
esac

# The boot splash, every device's: Plymouth's vibeos theme (splash/vibeos: the VibeOS logo on black, its pictures made by
# make-boot.py) with this device's panel picture, and the plymouthd.conf that chooses it (the system image's names
# debian-swirl: this one is diverted, below). A stage's debian-swirl does not go into the package. On the POCO,
# Plymouth starts in the ESP's initrd, which carries its own theme: that initrd gets this one below (up to 0.1.6 it
# kept the k22 ROM's debian-swirl, so the POCO's boot never showed the logo). The S5e's and the Mi Pad's initramfs
# have no Plymouth (checked 11-30): their splash is the root's.
SPL=$T/splash/vibeos
case $DEV in s10e) PANEL='1080x2280' ;; s20|poco) PANEL='1080x2400' ;; s5e) PANEL='2560x1600' ;; nabu) PANEL='1600x2560' ;; esac
[ "$(python3 -I -c 'import struct, sys; b = open(sys.argv[1], "rb").read(24)
print("%dx%d" % struct.unpack(">II", b[16:24]) if b[:8] == b"\x89PNG\r\n\x1a\n" else "")' "$SPL/$DEV/boot.png")" = $PANEL ] &&
	[ -s "$SPL/$DEV/logo.png" ] || { echo "splash/vibeos/$DEV: no boot.png of the panel's $PANEL, or no logo.png" >&2; exit 1; }
rm -rf "${P:?}/usr/share/plymouth/themes/debian-swirl"
install -D -m 644 "$SPL/vibeos.plymouth" "$P/usr/share/plymouth/themes/vibeos/vibeos.plymouth"
install -m 644 "$SPL/vibeos.script" "$SPL/$DEV/boot.png" "$SPL/$DEV/logo.png" "$P/usr/share/plymouth/themes/vibeos/"
install -D -m 644 "$SPL/plymouthd.conf" "$P/etc/plymouth/plymouthd.conf"
# not a conffile, so an upgrade writes it: the preinst keeps a theme the user chose, and the postinst puts it back
# (splash/vibeos/keep-theme.*, test/splash-upgrade-test.sh); one choosing an earlier release's name of this theme
# takes this one
SPLASH_POSTINST=$(cat "$SPL/keep-theme.postinst")
# /etc/machine-info over an upgrade: kept where an earlier package shipped it (the Tab S5e's, up to 0.1.8), its CHASSIS
# the package's (machine-info/keep.*, test/machine-info-upgrade-test.sh)
MI_POSTINST=$(cat "$T/machine-info/keep.postinst")
log "splash: vibeos, boot.png $PANEL ($(sha256sum < "$SPL/$DEV/boot.png" | cut -c1-16))"
# the POCO's ESP initrd (the k22 ROM's) with this package's theme and plymouthd.conf: vibeos-initrd-theme changes
# only those, every other entry stays byte for byte, and checks the result before writing it; read back from the ESP
if [ $DEV = poco ]; then
	ME=$(mktemp -d "$O/tmp/espi.XXXXXX")
	mcopy -n -i "$W/boot/esp.img" ::/initrd-mobian "$ME/old"
	python3 -I "$T/poco/vibeos-initrd-theme" --root "$P" "$ME/old" "$ME/new" > "$ME/out" ||
		{ echo "ESP: vibeos-initrd-theme failed" >&2; exit 1; }
	[ ! -f "$ME/new" ] || mcopy -o -i "$W/boot/esp.img" "$ME/new" ::/initrd-mobian
	mcopy -n -i "$W/boot/esp.img" ::/initrd-mobian "$ME/back"
	python3 -I "$T/poco/vibeos-initrd-theme" --root "$P" --check "$ME/back" > /dev/null ||
		{ echo "ESP: initrd-mobian does not have the vibeos theme" >&2; exit 1; }
	log "ESP initrd-mobian: $(cat "$ME/out") ($(sha256sum < "$ME/old" | cut -c1-16) -> $(sha256sum < "$ME/back" | cut -c1-16))"
	rm -rf "${ME:?}"
fi

# the regulatory database (see regdb_cpio): the signers this kernel's cfg80211 trusts, and a built-in cfg80211 must
# have its initramfs carry the database. The S20's initramfs is built into its kernel (in S20_BOOT, not built
# here): s20/build-initramfs.sh puts the database in with REGDB_FROM, and s20/check-boot.py says whether it is there
CF=$(find "$P/usr/lib/modules/$KVER" -name 'cfg80211.ko*' | head -n 1)
if grep -Eq '(^|/)net/wireless/cfg80211\.ko$' "$P/usr/lib/modules/$KVER/modules.builtin"; then
	RB=built-in; RK=$REGDB_KERNEL
	[ -n "$RK" ] || { echo "cfg80211 is built in: no REGDB_KERNEL for $DEV" >&2; exit 1; }
else
	RB=module; RK=$CF
	[ -n "$RK" ] || { echo "no cfg80211.ko for $KVER" >&2; exit 1; }
fi
RS=$(signers "$RK")
[ "$RS" = upstream ] || { echo "cfg80211 ($RB) trusts the $RS signers: the postinst assumes the upstream ones only" >&2; exit 1; }
log "cfg80211: $RB, trusts the upstream wireless-regdb signers: the postinst selects regulatory.db-upstream"
if [ $RB = built-in ] && [ "$REGDB_RD" != done ]; then
	[ $DEV = s20 ] || { echo "cfg80211 is built in, and no initramfs got regulatory.db" >&2; exit 1; }
	log "NOTE: cfg80211 is built in, and the S20's initramfs (in its kernel) has no regulatory.db: the world domain (s20/build-initramfs.sh REGDB_FROM)"
fi
REGDB_SH='# Wi-Fi: this kernel trusts the upstream wireless-regdb signers only, not Debian'"'"'s re-signed copy
	if [ -e /lib/firmware/regulatory.db-upstream ]; then
		update-alternatives --set regulatory.db /lib/firmware/regulatory.db-upstream || true
	fi'
# a file both this package and a firmware package of debs/ ship would stop dpkg on the first boot ("trying to
# overwrite"): the firmware package keeps it, when the two are the same bytes (a stage copy of a packaged file)
for f in "$W"/debs/firmware-*.deb; do
	[ -f "$f" ] || continue
	FX=$(mktemp -d "$W/fx.XXXXXX"); dpkg-deb -x "$f" "$FX"
	(cd "$FX" && find . ! -type d | sed 's|^\./||') | while IFS= read -r x; do
		[ -e "$P/$x" ] || [ -L "$P/$x" ] || continue
		if cmp -s "$FX/$x" "$P/$x" || { [ -L "$FX/$x" ] && [ "$(readlink "$FX/$x")" = "$(readlink "$P/$x")" ]; }; then
			rm -f "$P/$x"; echo "/$x: left to $(basename "$f")" >> "$L/build.txt"
		else
			echo "/$x: the device's differs from $(basename "$f")" >&2; exit 1
		fi
	done || exit 1
	rm -rf "${FX:?}"
done
# the package; input-boost's device floors need the vibeos-daemons that reads them (boost), vibeos-wifi-idle the one
# that has it (wifi_idle)
[ -z "$POSTINST_BOOST" ] || DEPS="${DEPS:+$DEPS, }vibeos-daemons (>= $VIBEOS_DAEMONS_MIN)"
[ -z "$WIFI_IDLE_DEP" ] || DEPS="${DEPS:+$DEPS, }$WIFI_IDLE_DEP"
cat > "$P/DEBIAN/control" <<EOF
Package: vibeos-device-$DEV
Version: $V
Architecture: arm64
Maintainer: pulpoff <pashkovsky@gmail.com>
Section: kernel
Priority: optional
${DEPS:+Depends: $DEPS
}Description: VibeOS device layer: ${DESC%%:*}
 $DESC.
 The device zip unpacks these files into the system zip's root file system;
 the first boot registers them (vibeos-device-setup).
EOF
cat > "$P/DEBIAN/postinst" <<EOF
#!/bin/sh
set -e
if [ "\$1" = configure ]; then
	# the device's name, while the system image's generic one is set
	if [ "\$(cat /etc/hostname 2>/dev/null)" = vibeos ]; then
		cp /usr/share/vibeos-device/hostname /etc/hostname
		sed -i "s/^127\.0\.1\.1[[:space:]].*/127.0.1.1\t\$(cat /etc/hostname)/" /etc/hosts
		cp /usr/share/vibeos-device/machine-info /etc/machine-info
	fi
$MI_POSTINST
	for u in $POSTINST_EXTRA; do
		case \$u in --global:*) systemctl --global enable "\${u#--global:}" || true ;; *) systemctl enable "\$u" 2>/dev/null || true ;; esac
	done
	$POSTINST_BOOST
	depmod -a $KVER || true
	$POSTINST_SH
	$REGDB_SH
$SPLASH_POSTINST
	$POSTINST_LATE
	glib-compile-schemas /usr/share/glib-2.0/schemas 2>/dev/null || true
fi
if [ "\$1" = triggered ]; then
	$POSTINST_TRIGGERED
	:
fi
exit 0
EOF
chmod 755 "$P/DEBIAN/postinst"
[ -z "$TRIGGERS" ] || { echo "$TRIGGERS" > "$P/DEBIAN/triggers"; chmod 644 "$P/DEBIAN/triggers"; }
# vibeos-growroot (the system's, the first boot) is a oneshot, and vibeos-device-setup, ordered before gdm, waits for it
case $DEV in s10e|s5e|poco|s20|nabu)
	not_held vibeos-growroot.service 10min "The system's first-boot grow; vibeos-device-setup, ordered before gdm, comes after it." ;;
esac
# /etc/vibeos/android: how the shell's power menu restarts into Android (one line; no file, no menu item):
# reboot=ARG (systemctl reboot --reboot-argument=ARG) or helper=PATH (run with pkexec). The POCO has none since
# 2026-11-23 (VibeOS on the whole phone); its helper until then (surya-boot-android) is in git history. Nor the S20
# since 2026-11-24 (the whole phone; its RECOVERY holds LineageOS Recovery, no Android)
case $DEV in
s10e) A=reboot=android ;;		# S-Boot's normal boot (DT reboot-mode mode-android), LineageOS in boot
s5e)  A=helper=/usr/local/sbin/gts4lv-boot-android	# the stage's, polkit de.gts4lv.boot-android
      [ -x "$P/usr/local/sbin/gts4lv-boot-android" ] && [ -f "$P/usr/share/polkit-1/actions/de.gts4lv.boot-android.policy" ] ||
	{ echo "no gts4lv-boot-android in the S5e stage" >&2; exit 1; } ;;
poco) A= ;;			# U-Boot in BOOT, Android gone or never started (since 2026-11-23): no Android entry
nabu) A=helper=/usr/local/sbin/vibeos-boot-android	# qbootctl -s a (slot a: LineageOS), polkit top.vibeos.boot-android
      [ -x "$P/usr/local/sbin/vibeos-boot-android" ] && [ -f "$P/usr/share/polkit-1/actions/top.vibeos.boot-android.policy" ] ||
	{ echo "no vibeos-boot-android in the nabu stage" >&2; exit 1; } ;;
*)    A= ;;
esac
[ -z "$A" ] || { install -d "$P/etc/vibeos"; echo "$A" > "$P/etc/vibeos/android"; chmod 644 "$P/etc/vibeos/android"; log "/etc/vibeos/android: $A"; }
# Files the system image's packages own that this package ships too (the device's plymouthd.conf, the POCO's
# UCM, the S5e's libssc): diverted in preinst, so that dpkg lets this package have them and an upgrade of the
# other package writes its own to PATH.vibeos-distrib. Not renamed: the device zip has already put this
# package's file there. (Removing this package leaves the other's file missing until it is reinstalled.)
SYSFILES=${SYSFILES:-$O/work/system-packaged-files.txt}	# from build-system.sh (packaged-final.txt)
[ -s "$SYSFILES" ] || { echo "no $SYSFILES (the files the system image's packages own)" >&2; exit 1; }
(cd "$P" && find . -path ./DEBIAN -prune -o ! -type d -print | sed 's|^\.||') | LC_ALL=C sort > "$L/package-files.txt"
LC_ALL=C comm -12 "$L/package-files.txt" "$SYSFILES" > "$L/diverted.txt"
! grep -q "[^A-Za-z0-9_./+@:= -]" "$L/diverted.txt" || { echo "a path to divert has odd characters: $L/diverted.txt" >&2; exit 1; }
[ ! -s "$L/diverted.txt" ] || log "diverted from the system's packages: $(sed 's/.*/"&"/' "$L/diverted.txt" | tr '\n' ' ')"
# each path single-quoted in the scripts (the check above leaves no quote in them; the POCO's UCM has a space)
dv() { while IFS= read -r f; do printf "\tdpkg-divert --package vibeos-device-$DEV --no-rename --$1 --divert '%s.vibeos-distrib' '%s' > /dev/null\n" "$f" "$f"; done < "$L/diverted.txt"; }
{
	printf '#!/bin/sh\nset -e\nif [ "$1" = install ] || [ "$1" = upgrade ]; then\n'
	dv add
	# qcom-phone-utils' kernel hook would repack every kernel into the "boot" partition (LineageOS's):
	# diverted, as the POCO kit's build.sh did, before anything can run it
	[ $DEV != poco ] || printf '\tdpkg-divert --package vibeos-device-poco --local --rename --divert /etc/kernel/zz-qcom-bootimg.off --add /etc/kernel/postinst.d/zz-qcom-bootimg > /dev/null\n'
	printf '\t:\nfi\n'
	# the boot splash's theme the user chose, kept over an upgrade (see SPLASH_POSTINST)
	sed "s/@PACKAGE@/vibeos-device-$DEV/g" "$SPL/keep-theme.preinst"
	# /etc/machine-info, where an earlier version of the package shipped it (see MI_POSTINST)
	sed "s/@PACKAGE@/vibeos-device-$DEV/g" "$T/machine-info/keep.preinst"
	printf 'exit 0\n'
} > "$P/DEBIAN/preinst"
chmod 755 "$P/DEBIAN/preinst"
sh -n "$P/DEBIAN/preinst"
{
	printf '#!/bin/sh\nset -e\nif [ "$1" = remove ] || [ "$1" = abort-install ]; then\n'
	dv remove
	printf '\t:\nfi\n'
	# Debian's choice of wireless-regdb again
	printf 'if [ "$1" = remove ] || [ "$1" = purge ]; then\n\tupdate-alternatives --auto regulatory.db 2> /dev/null || true\nfi\nexit 0\n'
} > "$P/DEBIAN/postrm"
chmod 755 "$P/DEBIAN/postrm"
sh -n "$P/DEBIAN/postrm" && sh -n "$P/DEBIAN/postinst"
# no build machine in a text file: its host name, or the home directory of one of its users (a vendor's own path,
# such as the /home/qca_main/ in Qualcomm's firmware notices, is not this machine's)
H=$(hostname -s)
if grep -rIlwi -e "$H" "$P" | grep .; then echo "the build host's name is in these files" >&2; exit 1; fi
for u in $(ls /home); do
	if grep -rIlF "/home/$u/" "$P" | grep .; then echo "this machine's /home/$u is in these files" >&2; exit 1; fi
done
# no forbidden content (FORBID), and no identifiers baked in
if for w in $FORBID; do find "$P" -iname "*$w*"; done | grep .; then echo "forbidden files in the payload" >&2; exit 1; fi
D=$W/debs/vibeos-device-${DEV}_${V}_arm64.deb
dpkg-deb --root-owner-group -Zxz -b "$P" "$D" > /dev/null
# no path in two of the debs (dpkg -i of them all at once would stop)
for f in "$W"/debs/*.deb; do dpkg-deb -c "$f" | awk '$1 !~ /^d/ { n = $6; sub(/^\./, "", n); print n }'; done | LC_ALL=C sort | uniq -d > "$L/shared-paths.txt"
[ ! -s "$L/shared-paths.txt" ] || { echo "paths in more than one deb ($L/shared-paths.txt): $(head -n 3 "$L/shared-paths.txt" | tr '\n' ' ')" >&2; exit 1; }
# payload.tar: the device package's files, and those of every deb whose files must be there on the first boot
# (firmware): extracted the way dpkg would, owned by root
X=$W/x; rm -rf "$X"; mkdir -p "$X"
dpkg-deb -x "$D" "$X"
for f in "$W"/debs/firmware-*.deb; do [ -f "$f" ] && dpkg-deb -x "$f" "$X" && echo "payload: $(basename "$f")" >> "$L/build.txt"; done
# nothing at the top but real directories of a merged-/usr root: a "lib", "bin" or "sbin" entry would replace the
# root's symlink with a directory when the zip unpacks it
for t in $(cd "$X" && ls -A); do
	case $t in boot|etc|usr|var|opt|root) [ -d "$X/$t" ] && [ ! -L "$X/$t" ] || { echo "payload: /$t is not a directory" >&2; exit 1; } ;;
	*) echo "payload: /$t at the top (only boot etc usr var opt root)" >&2; exit 1 ;; esac
done
(cd "$X" && tar --owner=0 --group=0 --numeric-owner --sort=name -cf "$W/payload.tar" .)
rm -rf "$X"
mkdir -p "$OUT"
# every file of the device folder readable by anyone (no secret in it): an input copied from root's 0600 (the Mi Pad's
# boot_b.img) left an image test/device-audit.sh, run as the build user, could not read ("no kernel found")
chmod -R a+rX "$W/debs" "$W/payload.tar" "$W/boot"
mv "$W/debs" "$W/payload.tar" "$W/boot" "$OUT/"
cp "$L/firmware.txt" "$OUT/firmware-sources.txt"
(cd "$OUT" && find . -type f ! -name SHA256SUMS | sort | xargs sha256sum) > "$OUT/SHA256SUMS"
log "done: $OUT ($(du -sh "$OUT" | cut -f1)); deb $(du -h "$OUT/debs/vibeos-device-${DEV}_${V}_arm64.deb" | cut -f1)"
