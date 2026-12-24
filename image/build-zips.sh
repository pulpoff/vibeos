#!/bin/sh
# build-zips.sh system|s10e|poco|s5e|s20|full DEVICE: the LineageOS recovery zips of VibeOS, from the built pieces:
#   system  OUT/system/vibeos-system-VERSION-arm64.zip: rootfs.img (OUT/system/rootfs.img) + the generic installer;
#           VERSION is the one the image says (/etc/vibeos/system-image)
#   DEVICE  OUT/DEVICE/vibeos-device-DEVICE-VERSION.zip: payload.tar, debs/, the boot pieces + the device installer;
#           VERSION is the device package's (build-device.sh: the system image's), less a "+N" rebuild suffix
#   full DEVICE (s10e, s20, poco, s5e, nabu)  OUT/full/vibeos-VERSION-DEVICE.zip (FULL_DIR: another folder): both in one zip, the
#           one-zip install for a new user (owner, 2026-12-06): no question, VibeOS on the whole phone (the system
#           part's auto), then the device's files and boot pieces, then a restart. VERSION is the system image's,
#           and the device package's must be the same release
# Every file the installers write is listed with its size and sha256 in the zip's sums; the installers read each
# one back against it. Deflated: the root's parts are streamed from the package by recovery's unzip.
set -eu
umask 022	# the modes stored in the zip, whoever builds it (the 0.1.3 zips were built as root)
WHAT=${1:?system|s10e|poco|s5e|s20|full DEVICE}
FDEV=
if [ "$WHAT" = full ]; then
	FDEV=${2:?full DEVICE: s10e, s20, poco, s5e or nabu}
	case $FDEV in s10e|s20|poco|s5e|nabu) ;; *) echo "full: s10e, s20, poco, s5e or nabu, not $FDEV" >&2; exit 1 ;; esac
fi
T=$(cd "$(dirname "$0")" && pwd)
[ ! -f "$T/local.conf" ] || . "$T/local.conf"	# this machine's settings (local.conf.example)
O=${VIBEOS_OUT:?set VIBEOS_OUT (image/local.conf): the directory builds, work files and logs go to}
FORBID="gsm2sip waydroid ${FORBID_EXTRA:-}"	# never in an image: these package and file names
Z=$T/zip
# STRICT=1: only the exact binaries the release's zips have (LineageOS 22.2's update-binary 3748b295, vibeos-part
# 4732c599: make -C src with Debian's aarch64-linux-gnu-gcc 14.2.0-19, the source that reads the table back from the
# storage after apply, whole and nest (the Tab S5e's eMMC kept its old primary, 2026-12-08); the source before it gives
# 0809e754 (whole also takes a partition of that name directly in front of a last userdata: an S20 FE where VibeOS
# came first, 2026-12-06), before that a97b9da3 (--name: the S20 FE's partition named vibeos, 2026-11-24), before
# that d108d33d, the 0.1.3 zips', before that ead00bed, the 11-22 and 11-23 system zips', and 1370fac's fe0cd129, the
# first 0.1.3 one's)
same() {	# FILE SUM16 WHAT
	[ "$(sha256sum < "$1" | cut -c1-16)" = "$2" ] && return 0
	[ -z "${STRICT:-}" ] || { echo "$3 is not the release's ($2)" >&2; exit 1; }
	echo "build-zips: note: $3 differs from the release's ($2)" >&2
}
# check_files IMAGE PARTS BYTES: "file SHA256 PATH" lines for the files install.sh finish reads back from the root it
# wrote, its pages dropped: a few an S20 FE lost (all zeros on the phone, at 4 GiB, 2026-12-06), and the regular file
# (64 MiB at most) nearest each end of every part, found with debugfs (icheck, ncheck) in the image
CHECK_FILES="/usr/share/glib-2.0/schemas/gschemas.compiled /usr/lib/systemd/user/vibeos-unifiedpush.service
	/usr/lib/systemd/system/vibeos-system-update-complete.service /etc/systemd/user/org.gnome.Shell@vibeos.service.d/50-mobile.conf
	/etc/vibeos/system-image"
check_files() {
	DF=$(command -v debugfs || echo /sbin/debugfs)
	nb=$(($(stat -L -c %s "$1") / 4096)) pb=$(($3 / 4096))
	cf=$CHECK_FILES
	i=0; while [ $i -lt $2 ]; do
		s0=$((i * pb)) e0=$(((i + 1) * pb - 1)); [ $e0 -lt $nb ] || e0=$((nb - 1))
		for side in start end; do
			for d in 256 1024 4096 16384 65536; do
				if [ $side = start ]; then b=$((s0 + d)); else b=$((e0 - d)); fi
				[ $b -gt $s0 ] && [ $b -lt $e0 ] || continue
				ino=$("$DF" -R "icheck $b" "$1" 2>/dev/null | awk 'NR == 2 && $2 ~ /^[0-9]+$/ { print $2 }')
				[ -n "$ino" ] || continue
				st=$("$DF" -R "stat <$ino>" "$1" 2>/dev/null)
				echo "$st" | grep -q 'Type: regular' || continue
				sz=$(echo "$st" | sed -n 's/.*[^A-Za-z]Size: \([0-9]*\).*/\1/p' | head -n 1)
				[ -n "$sz" ] && [ "$sz" -le 67108864 ] || continue
				f=$("$DF" -R "ncheck -c $ino" "$1" 2>/dev/null | awk 'NR == 2 { print $2 }')
				echo "$f" | grep -Eq '^/[A-Za-z0-9_./+@:-]+$' || continue
				cf="$cf $f"; break
			done
		done
		i=$((i + 1))
	done
	n=0
	for f in $(echo $cf | tr ' ' '\n' | awk '!seen[$0]++'); do
		"$DF" -R "stat $f" "$1" 2>/dev/null | grep -q 'Type: regular' || { echo "build-zips: check_files: no $f in the image" >&2; continue; }
		echo "file $("$DF" -R "cat $f" "$1" 2>/dev/null | sha256sum | cut -d' ' -f1) $f"; n=$((n + 1))
	done
	[ $n -ge 3 ] || { echo "build-zips: check_files: only $n files" >&2; exit 1; }
}
UB=${UPDATE_BINARY:-$T/zip/update-binary}
[ -s "$UB" ] || { echo "no $UB: image/get-update-binary.sh LINEAGEOS.zip makes it" >&2; exit 1; }
same "$UB" 3748b295ec2a0340 update-binary
W=$(mktemp -d "$O/tmp/zip-$WHAT$FDEV.XXXXXX")
mkdir -p "$W/META-INF/com/google/android"
cp "$UB" "$W/META-INF/com/google/android/update-binary"
cp "$Z/vibeos-lib.sh" "$W/vibeos-lib.sh"
sum() { set -- "$1" "$2" "$(stat -L -c %s "$2")" "$(sha256sum < "$2" | cut -d' ' -f1)"; echo "$1 $3 $4"; }
# pkg_guard ROOTFS: the packages every zip carries (owner, 2026-12-06: the sounds, every icon pack, every parallax
# wallpaper set and VibeOS's fonts; 2026-12-23: Business's pack too, and Space's with it; 2026-12-24: Dark Glass),
# each "install ok installed" in the root's dpkg status, or no zip is built. OnePlus's icon pack stays out (owner,
# 2026-11-12)
MUST_PKGS="vibeos-sounds vibeos-iconpack-gnome-free vibeos-iconpack-h2o vibeos-iconpack-oneui vibeos-iconpack-vibeos
	vibeos-iconpack-business vibeos-iconpack-space vibeos-iconpack-dark-glass vibeos-parallax-sets
	vibeos-parallax-solar-system fonts-vibeos-roboto fonts-vibeos-sansflex"
pkg_guard() {
	st=$("$(command -v debugfs || echo /sbin/debugfs)" -R "cat /var/lib/dpkg/status" "$1" 2>/dev/null |
		awk -v RS= -F'\n' '{ p = s = ""; for (i = 1; i <= NF; i++) { if ($i ~ /^Package: /) p = substr($i, 10); if ($i ~ /^Status: /) s = substr($i, 9) }
			if (p != "") print p " " s }')
	[ -n "$st" ] || { echo "$1: no dpkg status in it" >&2; exit 1; }
	miss=
	for k in $MUST_PKGS; do echo "$st" | grep -qx "$k install ok installed" || miss="$miss $k"; done
	[ -z "$miss" ] || { echo "$1: not installed:$miss (every zip carries them)" >&2; exit 1; }
	op=$(echo "$st" | awk '$1 ~ /^vibeos-iconpack-oneplus/ && $NF == "installed" {print $1}')
	[ -z "$op" ] || { echo "$1: $op is installed: OnePlus's icons stay out" >&2; exit 1; }
	echo "build-zips: guard: all $(echo $MUST_PKGS | wc -w) installed ($(echo $MUST_PKGS)); no OnePlus icon pack" >&2
}
# the system's part (system, full): install.sh, vibeos-part, the root file system's parts and their sums in W; SV
# its release, WRITE the updater-script lines that write the parts (progress from 0.02 up to 0.02 + SPAN)
sys_files() {
	SPAN=$1
	S=${SYS_DIR:-$O/system}
	[ -s "$S/rootfs.img" ] || { echo "no $S/rootfs.img" >&2; exit 1; }
	cp "$Z/system-install.sh" "$W/install.sh"
	# the release the image carries, from the image itself (no mount: debugfs reads it)
	SV=$("$(command -v debugfs || echo /sbin/debugfs)" -R "cat /etc/vibeos/system-image" "$S/rootfs.img" 2>/dev/null | sed -n 's/^VERSION=1:\([0-9][0-9.]*\)$/\1/p')
	[ -n "$SV" ] || { echo "$S/rootfs.img: no VERSION=1:X.Y.Z in /etc/vibeos/system-image" >&2; exit 1; }
	pkg_guard "$S/rootfs.img"
	# the GPT tool, from src/ (make -C src)
	VP=${VIBEOS_PART:-$T/src/s10e-part}
	[ -s "$VP" ] || { echo "no $VP: make -C image/src" >&2; exit 1; }
	cp "$VP" "$W/vibeos-part"
	same "$W/vibeos-part" 4732c5996e52ad94 vibeos-part
	# rootfs.img in parts of CHUNK_MB (1 GiB): LineageOS's updater cannot extract an entry of 4 GiB or more (32-bit
	# ZipEntry), and the image is bigger than that. The updater does not extract them at all: install.sh write N
	# streams part N, deflated, from the package with recovery's unzip -p into dd, which writes it with O_DIRECT; then
	# it is read back the same way against its sum ("rootfs.img.N BYTES SHA256" in the sums), and install.sh flush N
	# drops what the root's device still holds and the clean caches (its status ignored). package_extract_file into
	# loop devices over the root ran a Galaxy S10e's recovery (no swap) out of memory into a kernel panic
	# (2026-12-06); so did a stored zip of 5.2 GB read once, O_DIRECT, by the S10e's adb sideload (its minadbd keeps
	# every byte it serves: 2026-12-07)
	CB=$((${CHUNK_MB:-1024} * 1048576))
	sum rootfs "$S/rootfs.img" > "$W/vibeos-sums.txt"
	RBYTES=$(stat -L -c %s "$S/rootfs.img")
	[ $((RBYTES % 4096)) = 0 ] || { echo "rootfs.img is not whole 4 KiB blocks" >&2; exit 1; }
	split -b $CB -d -a 1 "$S/rootfs.img" "$W/rootfs.img."
	NCH=$(ls "$W" | grep -c '^rootfs\.img\.[0-9]$')
	[ "$NCH" = $(( (RBYTES + CB - 1) / CB )) ] && [ $NCH -le 10 ] || { echo "split made $NCH parts" >&2; exit 1; }
	[ "$(cat $(i=0; while [ $i -lt $NCH ]; do echo "$W/rootfs.img.$i"; i=$((i + 1)); done) | sha256sum | cut -d' ' -f1)" = \
		"$(cut -d' ' -f3 "$W/vibeos-sums.txt")" ] || { echo "the parts do not make rootfs.img" >&2; exit 1; }
	echo "chunks $NCH $CB" >> "$W/vibeos-sums.txt"
	i=0; while [ $i -lt $NCH ]; do sum rootfs.img.$i "$W/rootfs.img.$i" >> "$W/vibeos-sums.txt"; i=$((i + 1)); done
	check_files "$S/rootfs.img" $NCH $CB >> "$W/vibeos-sums.txt"
	WRITE=$(i=0; while [ $i -lt $NCH ]; do
		printf 'ui_print("  part %d of %d");\nif run_program("/system/bin/sh", "/tmp/vibeos-install.sh", "write", "%d") != 0 then\n    abort("ERROR: " + file_getprop("/tmp/vibeos.prop", "error"));\nendif;\nrun_program("/system/bin/sh", "/tmp/vibeos-install.sh", "flush", "%d");\n' \
			$((i + 1)) $NCH $i $i
		[ $((i + 1)) = $NCH ] || printf 'set_progress(%s);\n' "$(awk -v i=$i -v n=$NCH -v s=$SPAN 'BEGIN {printf "%.6f", 0.02 + s * (i + 1) / n}')"
		i=$((i + 1)); done)
	SYSF="vibeos-lib.sh install.sh vibeos-part vibeos-sums.txt $(cd "$W" && ls rootfs.img.[0-9] | tr '\n' ' ')"
}
# write_parts: WRITE into the updater-script in place of its @WRITE@ line
write_parts() {
	U=$W/META-INF/com/google/android/updater-script
	awk -v w="$WRITE" '$0 == "@WRITE@" {print w; next} {print}' "$U" > "$U.new" && mv "$U.new" "$U"
	! grep -q '@WRITE@' "$U" || exit 1
}
# the device's part (DEVICE, full): its installer as INST, payload.tar, debs/, the boot pieces and their sums in W;
# what its updater-script needs (NAME CODES ASSERT TOOLS BOOTFILES DONE), BOOTF the boot pieces' names, V its release
dev_files() {
	WHAT=$1 INST=$2	# (full: from here on WHAT is the device)
	D=${DEV_DIR:-$O/$WHAT}
	[ -s "$D/payload.tar" ] || { echo "no $D/payload.tar: build-device.sh $WHAT first" >&2; exit 1; }
	set -- "$D"/debs/vibeos-device-${WHAT}_*_arm64.deb
	[ $# = 1 ] && [ -f "$1" ] || { echo "not one vibeos-device-$WHAT package in $D/debs" >&2; exit 1; }
	V=$(dpkg-deb -f "$1" Version); V=${V#*:}; V=${V%%+*}
	echo "$V" | grep -Eq '^[0-9]+(\.[0-9]+)+$' || { echo "vibeos-device-$WHAT's version '$V'" >&2; exit 1; }
	sed "s/@DEV@/$WHAT/" "$Z/device-install.sh" > "$W/$INST"
	cp "$D/payload.tar" "$W/payload.tar"; cp -r "$D/debs" "$W/debs"
	{ sum payload "$W/payload.tar"; for f in "$W"/debs/*.deb; do echo "deb $(basename "$f") $(sha256sum < "$f" | cut -d' ' -f1)"; done; } > "$W/device-sums.txt"
	case $WHAT in
	s10e)
		NAME="Galaxy S10e" CODES=beyond0lte
		ASSERT='getprop("ro.product.device") == "beyond0lte" || getprop("ro.build.product") == "beyond0lte"'
		cp "$D/boot/uboot.img" "$D/boot/s10e-logo" "$W/"; cp -r "$D/boot/boot-logo" "$W/boot-logo"
		sum uboot "$W/uboot.img" >> "$W/device-sums.txt"
		TOOLS=
		BOOTFILES='package_extract_file("uboot.img", "/tmp/vibeos-uboot.img") || abort("ERROR: could not unpack U-Boot");
package_extract_file("s10e-logo", "/tmp/vibeos-logo");
package_extract_dir("boot-logo", "/tmp/vibeos-boot-logo");'
		DONE='ui_print("Power on starts Android (or Linux, with no Android).");
ui_print("Restart to recovery starts Linux. Restarting into it.");
run_program("/system/bin/setprop", "sys.powerctl", "reboot,recovery");'
		BOOTF="uboot.img s10e-logo boot-logo"
		# the Galaxy S10 and S10+ (one U-Boot with the three devicetrees, in each phone's own boot image header: a
		# device folder with $D/boot/uboot-beyond1lte.img and uboot-beyond2lte.img makes the S10e's zip theirs too).
		# The power-on logo stays as it is on those two: the picture is the S10e's size
		for X in beyond1lte beyond2lte; do
			[ -s "$D/boot/uboot-$X.img" ] || continue
			cp "$D/boot/uboot-$X.img" "$W/"; sum uboot-$X "$W/uboot-$X.img" >> "$W/device-sums.txt"
			BOOTFILES="$BOOTFILES
package_extract_file(\"uboot-$X.img\", \"/tmp/vibeos-uboot-$X.img\") || abort(\"ERROR: could not unpack U-Boot ($X)\");"
			BOOTF="$BOOTF uboot-$X.img"
			CODES="$CODES, $X"
			ASSERT="$ASSERT || getprop(\"ro.product.device\") == \"$X\" || getprop(\"ro.build.product\") == \"$X\""
			NAME="Galaxy S10e, S10 and S10+"
		done ;;
	poco)
		NAME="POCO X3 NFC" CODES="surya, karna"
		ASSERT='getprop("ro.product.device") == "surya" || getprop("ro.build.product") == "surya" || getprop("ro.product.device") == "karna" || getprop("ro.build.product") == "karna"'
		# U-Boot in BOOT (boot.img), with LineageOS's dtbo and vbmeta of its build; the recovery partition stays
		# LineageOS's (oldrecovery: only the sum of the U-Boot an earlier install put there)
		cp "$D/boot/esp.img" "$D/boot/boot.img" "$D/boot/dtbo.img" "$D/boot/vbmeta.img" "$W/"
		for f in esp boot dtbo vbmeta; do sum $f "$W/$f.img" >> "$W/device-sums.txt"; done
		grep -E '^oldrecovery [0-9]+ [0-9a-f]{64}$' "$D/boot/oldrecovery.sum" >> "$W/device-sums.txt"
		TOOLS=
		BOOTFILES='package_extract_file("esp.img", "/tmp/vibeos-esp.img") || abort("ERROR: could not unpack the ESP");
package_extract_file("boot.img", "/tmp/vibeos-boot.img") || abort("ERROR: could not unpack U-Boot");
package_extract_file("dtbo.img", "/tmp/vibeos-dtbo.img") || abort("ERROR: could not unpack dtbo");
package_extract_file("vbmeta.img", "/tmp/vibeos-vbmeta.img") || abort("ERROR: could not unpack vbmeta");'
		DONE='ui_print("Power on starts VibeOS; Volume Up + Power starts LineageOS recovery. Restarting.");
run_program("/system/bin/setprop", "sys.powerctl", "reboot");'
		BOOTF="esp.img boot.img dtbo.img vbmeta.img" ;;
	s5e)
		NAME="Galaxy Tab S5e Wi-Fi" CODES=gts4lvwifi
		ASSERT='getprop("ro.product.device") == "gts4lvwifi" || getprop("ro.build.product") == "gts4lvwifi"'
		cp "$D/boot/recovery.img" "$D/boot/keepmisc" "$W/"
		[ -n "$FDEV" ] || cp "$D/boot/extents" "$D/boot/dmlinear" "$W/"	# (the whole tablet's has no image file)
		sum recovery "$W/recovery.img" >> "$W/device-sums.txt"
		TOOLS='package_extract_file("extents", "/tmp/vibeos-extents");
package_extract_file("dmlinear", "/tmp/vibeos-dmlinear");
package_extract_file("keepmisc", "/tmp/vibeos-km");'
		BOOTFILES='package_extract_file("recovery.img", "/tmp/vibeos-recovery.img") || abort("ERROR: could not unpack the recovery image");'
		DONE='ui_print("Reboot system now starts Linux; the boot menu also offers Android.");'
		BOOTF="recovery.img extents keepmisc dmlinear" ;;
	s20)
		NAME="Galaxy S20 FE" CODES=r8s
		ASSERT='getprop("ro.product.device") == "r8s" || getprop("ro.build.product") == "r8s"'
		# BOOT: the shim with U-Boot, the FIT of Linux; RECOVERY stays LineageOS Recovery's
		cp "$D/boot/boot.img" "$D/boot/s10e-logo" "$W/"; cp -r "$D/boot/boot-logo" "$W/boot-logo"
		sum boot "$W/boot.img" >> "$W/device-sums.txt"
		TOOLS=
		BOOTFILES='package_extract_file("boot.img", "/tmp/vibeos-boot.img") || abort("ERROR: could not unpack the boot image");
package_extract_file("s10e-logo", "/tmp/vibeos-logo");
package_extract_dir("boot-logo", "/tmp/vibeos-boot-logo");'
		DONE='ui_print("Power on starts VibeOS; Volume Down at the logo: the boot menu (LineageOS Recovery). Restarting.");
run_program("/system/bin/setprop", "sys.powerctl", "reboot");'
		BOOTF="boot.img s10e-logo boot-logo" ;;
	nabu)
		# (a one-zip install only) the boot image for the active slot's boot (dinstall.sh writes boot_a or boot_b, the
		# slot TWRP runs in; the file keeps the name boot_b.img): header v0, the kernel, its DTB and VibeOS's initramfs,
		# which boots the partition named linux
		NAME="Xiaomi Pad 5" CODES=nabu
		ASSERT='getprop("ro.product.device") == "nabu" || getprop("ro.build.product") == "nabu"'
		cp "$D/boot/boot_b.img" "$W/"
		sum boot_b "$W/boot_b.img" >> "$W/device-sums.txt"
		TOOLS=
		BOOTFILES='package_extract_file("boot_b.img", "/tmp/vibeos-boot_b.img") || abort("ERROR: could not unpack the boot image");'
		BOOTF="boot_b.img" ;;
	esac
}
# script TEMPLATE VERSION: the updater-script from TEMPLATE, its @NAME@ ... @VERSION@ filled in
script() {
	python3 -I - "$1" "$W/META-INF/com/google/android/updater-script" "$NAME" "$CODES" "$ASSERT" "$TOOLS" "$BOOTFILES" "$DONE" "$2" <<'EOF'
import sys
src,dst,name,codes,a,tools,bootf,done,ver=sys.argv[1:]
s=open(src).read()
for k,v in (("@NAME@",name),("@CODES@",codes),("@ASSERT@",a),("@TOOLS@",tools),("@BOOTFILES@",bootf),("@DONE@",done),("@VERSION@",ver)):
    assert k in s,k; s=s.replace(k,v)
open(dst,'w').write(s)
EOF
}
DEVF="device-sums.txt payload.tar debs"
case $WHAT in
system)
	sys_files 0.88
	sed "s/@VERSION@/$SV/" "$Z/system/updater-script" > "$W/META-INF/com/google/android/updater-script"
	write_parts
	OUTZ=$S/vibeos-system-$SV-arm64.zip
	FILES="META-INF $SYSF"
	;;
s10e|poco|s5e|s20)
	dev_files $WHAT install.sh
	script "$Z/device/updater-script.in" "$V"
	OUTZ=$D/vibeos-device-$WHAT-$V.zip
	FILES="META-INF vibeos-lib.sh install.sh $DEVF $BOOTF"
	;;
full)
	# the system's part, then the device's (its installer as dinstall.sh), one updater-script for both
	sys_files 0.76
	dev_files $FDEV dinstall.sh
	# DEVICE_RELEASE (0.2.4's one-zips, owner 2026-12-17): the device package's release when it is not the system
	# image's: the 0.2.4 system with each device's 0.1.8 package (the newest the archive has; no device built again)
	# is the intended pair. Unset, the two must be one release, as before
	[ "$V" = "${DEVICE_RELEASE:-$SV}" ] || { echo "full $FDEV: the device package is $V, the system image $SV${DEVICE_RELEASE:+ (DEVICE_RELEASE $DEVICE_RELEASE)}: not one release" >&2; exit 1; }
	# the end of a one-zip install: VibeOS starts at once. The S10e's U-Boot is in BOOT alone (RECOVERY keeps
	# LineageOS's recovery), so power-on starts VibeOS, not "restart to recovery" as its device zip's
	case $FDEV in
	s10e) DONE='ui_print("Power on starts VibeOS; LineageOS recovery: Volume Up + Bixby + Power. Restarting.");
run_program("/system/bin/setprop", "sys.powerctl", "reboot");' ;;
	# the POCO: dtbo and vbmeta stay LineageOS's (dinstall.sh check finds them that build's; boot leaves them),
	# so the zip carries only their sums, not the images
	poco) BOOTFILES=$(printf '%s\n' "$BOOTFILES" | grep -v -e '"dtbo.img"' -e '"vbmeta.img"')
		BOOTF="esp.img boot.img"
		# its restart: misc says "boot-recovery" from the recovery's start, and the POCO's ABL then starts the
		# recovery partition (LineageOS's) again. dinstall.sh bcb clears it first; where it cannot, no restart:
		# Reboot system now, recovery's own way out, clears it
		DONE='if run_program("/system/bin/sh", "/tmp/vibeos-dinstall.sh", "bcb") != 0 then
    ui_print("misc still asks for the recovery (" + file_getprop("/tmp/vibeos.prop", "error") + "): choose Reboot system now, which clears that and starts VibeOS.");
else
    ui_print("Power on starts VibeOS; Volume Up + Power starts LineageOS recovery. Restarting.");
    run_program("/system/bin/setprop", "sys.powerctl", "reboot");
endif;' ;;
	# the Tab S5e, the whole tablet (full-device.sh s5e): no image file in Android's data, so no extents or dmlinear.
	# BOOT and RECOVERY both start U-Boot (uboot.img: recovery.img's first 4 MiB), which starts Linux from RECOVERY;
	# keepmisc holds "boot-recovery" until the restart, so that the first boot takes RECOVERY's path, the dual-boot
	# install's
	# the Xiaomi Pad 5: VibeOS is in the active slot (boot and dtbo; no slot changed), so a plain restart starts it.
	# First TWRP's log and the zip's go into the system (dinstall.sh logs; TWRP's adb serves only the sideload)
	nabu) DONE='run_program("/system/bin/sh", "/tmp/vibeos-dinstall.sh", "logs");
ui_print("The tablet now restarts into VibeOS.");
run_program("/system/bin/sleep", "5");
run_program("/system/bin/setprop", "sys.powerctl", "reboot");' ;;
	s5e) [ -s "$D/boot/uboot.img" ] && [ "$(head -c 4194304 "$D/boot/recovery.img" | sha256sum)" = "$(sha256sum < "$D/boot/uboot.img")" ] ||
			{ echo "full s5e: no $D/boot/uboot.img that is recovery.img's first 4 MiB (full-device.sh s5e)" >&2; exit 1; }
		cp "$D/boot/uboot.img" "$W/"; sum uboot "$W/uboot.img" >> "$W/device-sums.txt"
		TOOLS='package_extract_file("keepmisc", "/tmp/vibeos-km");'
		BOOTFILES='package_extract_file("recovery.img", "/tmp/vibeos-recovery.img") || abort("ERROR: could not unpack the recovery image");
package_extract_file("uboot.img", "/tmp/vibeos-uboot.img") || abort("ERROR: could not unpack U-Boot");'
		DONE='ui_print("Power on starts VibeOS; Volume Down at power-on: the boot menu (LineageOS recovery). Restarting.");
run_program("/system/bin/setprop", "sys.powerctl", "reboot");'
		BOOTF="recovery.img uboot.img keepmisc" ;;
	esac
	script "$Z/full/updater-script.in" "$SV"
	# the Xiaomi Pad 5's first run stops where the kernel cannot take the new partition table (something still holds
	# Android's data; prepare leaves again=1): that message, not an error, goes to the screen without "ERROR: ". Its
	# "Done" says that VibeOS is written: the restart (DONE) follows
	[ $FDEV != nabu ] || python3 -I - "$W/META-INF/com/google/android/updater-script" <<'PYEOF'
import sys
p = sys.argv[1]; s = open(p).read()
a = """if run_program("/system/bin/sh", "/tmp/vibeos-install.sh", "prepare") != 0 then
    abort("ERROR: " + file_getprop("/tmp/vibeos.prop", "error"));
endif;
"""
b = """if run_program("/system/bin/sh", "/tmp/vibeos-install.sh", "prepare") != 0 then
    if file_getprop("/tmp/vibeos.prop", "again") == "1" then
        abort(file_getprop("/tmp/vibeos.prop", "error"));
    endif;
    abort("ERROR: " + file_getprop("/tmp/vibeos.prop", "error"));
endif;
"""
assert s.count(a) == 1
s = s.replace(a, b)
a = 'ui_print("Done. Login: user, password 147147.");\n'
assert s.count(a) == 1
open(p, 'w').write(s.replace(a, 'ui_print("VibeOS is written. Login: user, password 147147.");\n'))
PYEOF
	write_parts
	FO=${FULL_DIR:-$O/full}; mkdir -p "$FO"
	OUTZ=$FO/vibeos-$SV-$FDEV.zip
	FILES="META-INF $SYSF dinstall.sh $DEVF $BOOTF"
	;;
*) echo "unknown $WHAT" >&2; exit 1 ;;
esac
[ ! -e "$OUTZ" ] || { echo "$OUTZ exists: move it aside first" >&2; exit 1; }
# zip -r would add to a .part a failed build left (and that build's work folder stays in $O/tmp, for a look)
[ ! -e "$OUTZ.part" ] || { echo "$OUTZ.part exists (a build that stopped): move it aside first" >&2; exit 1; }
grep -rl -i -E "$(echo $FORBID | tr ' ' '|')" "$W/install.sh" ${FDEV:+"$W/dinstall.sh"} "$W/vibeos-lib.sh" "$W/META-INF/com/google/android/updater-script" && { echo "forbidden name in the installer" >&2; exit 1; }
sh -n "$W/install.sh" && sh -n "$W/vibeos-lib.sh"
[ -z "$FDEV" ] || sh -n "$W/dinstall.sh"
# deflated (zip stores what does not get smaller): a recovery whose adb sideload keeps every byte it has served in
# memory (the S10e's, 2026-12-07) holds the package as it is sent; the root's free space is zeros
(cd "$W" && find $FILES -exec touch -h -d '2026-11-21 12:00:00' {} + && zip -q -6 -r -X "$OUTZ.part" $FILES)
# the root's parts, unpacked from the zip as the installer streams them, against their sums
if echo " $FILES " | grep -q ' rootfs\.img\.0 '; then
	python3 -I "$T/zip-parts.py" "$OUTZ.part" > "$W/parts.out" || { echo "zip-parts.py failed" >&2; exit 1; }
	sed 's/^/build-zips: /' "$W/parts.out" >&2
fi
mv "$OUTZ.part" "$OUTZ"
rm -rf "${W:?}"
sha256sum "$OUTZ" | sed "s|$O/||"
