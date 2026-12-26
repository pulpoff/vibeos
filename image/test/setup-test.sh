#!/bin/sh
# setup-test.sh DEVICE [DEVDIR]: the first boot's vibeos-device-setup, run for real on a copy of the system image
# with DEVICE's payload.tar unpacked into it and its debs in /var/lib/vibeos/device/debs, as the device zip leaves
# them: in a chroot (qemu-user), offline, NOREBOOT=1. Checks that every deb installs, that nothing was removed or
# downloaded, the holds (none on the device package, VibeOS's builds (+vibeosN) and own packages (1:0.1.*), the
# fingerprint stack, or what /etc/vibeos/zip-nohold.list names; both lists shown), the device's name, and that no
# initramfs was made (the POCO's modem dies with one built here). Works on a copy in work/test; the system image
# itself is only read.
# RELDEBS=DIR: the release device folder's debs/ (for a one-zip that adds debs to them, full-device.sh's
# FULL_ADD_DEBS): each of its packages must be held or not as the 0.1.8 setup held it (all but the device package
# and +vibeosN builds held).
# OLD=DIR: an upgrade, as when a device zip is sideloaded alone onto a phone already on VibeOS: DIR's device folder
# (an earlier build) is set up first, as its own first boot did it, then DEVDIR's payload and debs go in as its zip
# puts them, and the setup runs for real but for the restart (a systemctl wrapper records it): the new versions
# installed, dpkg's state clean (dpkg --audit), one restart, and the files only the old device package had gone.
# APT=DIR (with OLD): the upgrade from the archive instead, after OLD's first boot: DIR's packages (build-apt-device.sh:
# vibeos-device-DEVICE, vibeos-kernel-KVER, vibeos-kernel-DEVICE) installed by apt-get in one run, offline (apt
# orders them; the modules' new package must be unpacked before the device package that gives them up). Their
# versions installed, dpkg --audit clean, the modules and depmod's files byte for byte as before and now
# vibeos-kernel-KVER's, modinfo finding KEYMODS for KVER, every file of the old package still there but those that
# go (the S10e's /boot/s10e files stay byte for byte, unowned, no diversion left; the POCO's ESP hooks go,
# update_initramfs=no), no initramfs made, nothing removed. DEVDIR is not read.
# HANDKV=KVER (with APT, S10e): a second kernel installed by hand before the upgrade, as one is tried on a phone
# before its package exists: KVER's modules (a copy of the packaged ones) beside the packaged kernel's, and
# /boot/s10e rotated (Image to Image.prev, a stand-in new Image). The upgrade must leave them byte for byte, unowned,
# modinfo still finding KEYMODS for KVER: a later vibeos-kernel-KVER takes them over from there.
# INTERRUPT=1 (with APT): the upgrade killed where a phone could lose power, the kernel package set up and the
# device package not yet unpacked (apt-get's dpkg is a wrapper that kills apt-get there): the modules must all be
# there as before, the old device package still installed; then apt-get runs again and everything above holds.
set -eu
DEV=${1:?s10e|poco|s5e|s20}
T=$(cd "$(dirname "$0")/.." && pwd)
[ ! -f "$T/local.conf" ] || . "$T/local.conf"
O=${VIBEOS_OUT:?set VIBEOS_OUT (image/local.conf): the directory builds, work files and logs go to}
D=${2:-$O/$DEV}
SYS=${SYS:-$O/system/rootfs.img}	# SYS: another image to try it on (an earlier stage of the system build)
W=$O/work/test/setup-$DEV${TAG:+-$TAG}
[ "$(id -u)" = 0 ] || { echo "run as root" >&2; exit 1; }
[ -s "$SYS" ] && [ -s "$D/payload.tar" ] || { echo "no $SYS or $D/payload.tar" >&2; exit 1; }
[ ! -e "$W" ] || { echo "$W exists: move it aside" >&2; exit 1; }
mkdir -p "$W/m"
M=$W/m
cp --sparse=always "$SYS" "$W/root.img"
truncate -s +3G "$W/root.img"
e2fsck -fy "$W/root.img" > /dev/null 2>&1 || [ $? -lt 4 ]
resize2fs "$W/root.img" > /dev/null 2>&1
mount -o loop "$W/root.img" "$M"
# the binds into the chroot are slaves (they see the host's mounts; nothing in or on them reaches the host, see
# zip-test.sh), and an unmount waits up to 10 s for a process that is still exiting, then detaches lazily
umnt() { for i in 1 2 3 4 5 6 7 8 9 10; do mountpoint -q "$1" || return 0; umount "$1" 2>/dev/null && return 0; sleep 1; done; umount -l "$1"; }
cleanup() { for m in dev/pts dev sys proc; do umnt "$M/$m"; done; mountpoint -q "$M" && umount "$M"; }
trap cleanup EXIT
ls "$M/boot" > "$W/boot-before.txt" 2>/dev/null || true
F=0
bad() { echo "  FAIL: $*"; F=$((F + 1)); }
ok() { echo "  ok: $*"; }
# debfiles DEB...: the files and symlinks the packages ship (no directories), one absolute path a line, sorted. From
# the data archive's names, not dpkg-deb -c's columns, which split a name with spaces (UCM's "HiFi 1.conf" kind)
debfiles() { for f in "$@"; do dpkg-deb --fsys-tarfile "$f" | tar -tf - | sed -n -e '/\/$/d' -e 's|^\./|/|p'; done | LC_ALL=C sort; }
# ---- APT: the archive's packages over OLD's first boot
apt_upgrade() {
	set -- "$APT"/*.deb
	[ -f "$1" ] || { bad "no packages in $APT"; return 1; }
	KV=$(ls "$M/usr/lib/modules")
	[ "$(echo "$KV" | wc -l)" = 1 ] || { bad "not one kernel in /usr/lib/modules: $KV"; return 1; }
	case $DEV in
	s10e) KM=${KEYMODS:-brcmfmac exynos9820-decon-kms panel-samsung-s6e3fa7-beyond0 btbcm} ;;
	s5e)  KM=${KEYMODS:-msm btqca qcom_q6v5_pas q6asm} ;;
	poco) KM=${KEYMODS:-ath10k_snoc btqca qcom_q6v5_pas} ;;	# msm is built in
	*)    KM=${KEYMODS:-} ;;
	esac
	OP=$(ls "$OLD"/debs/vibeos-device-*.deb)
	debfiles "$OP" > "$W/old-files.txt"
	debfiles "$@" > "$W/new-files.txt"
	LC_ALL=C comm -23 "$W/old-files.txt" "$W/new-files.txt" > "$W/old-only.txt"
	sums() { (cd "$M" && find "$@" -type f -print0 2>/dev/null | LC_ALL=C sort -z | xargs -0 -r sha256sum); }
	if [ -n "${HANDKV:-}" ]; then
		[ "$DEV" = s10e ] && [ "$HANDKV" != "$KV" ] && [ ! -e "$M/usr/lib/modules/$HANDKV" ] || { bad "HANDKV=$HANDKV: S10e only, a new name"; return 1; }
		cp -a "$M/usr/lib/modules/$KV" "$M/usr/lib/modules/$HANDKV"
		cp -p "$M/boot/s10e/Image" "$M/boot/s10e/Image.prev"
		{ cat "$M/boot/s10e/Image"; echo "a stand-in for $HANDKV, installed by hand"; } > "$M/boot/s10e/Image.hand"
		mv "$M/boot/s10e/Image.hand" "$M/boot/s10e/Image"
		echo "== $DEV: $HANDKV installed by hand: its modules beside $KV's, /boot/s10e/Image rotated to Image.prev"
		sums "usr/lib/modules/$HANDKV" > "$W/handkv-before.txt"
	fi
	sums "usr/lib/modules/$KV" > "$W/modules-before.txt"
	sums boot > "$W/boot-before-apt.txt"
	(cd "$M" && while IFS= read -r x; do [ -e ".$x" ] || [ -L ".$x" ] || echo "$x"; done < "$W/old-files.txt") > "$W/missing-before.txt"
	dpkg-query --admindir="$M/var/lib/dpkg" -W -f '${db:Status-Abbrev} ${Package} ${Version}\n' > "$W/pkgs-before.txt"
	mkdir -p "$M/run/setup-test-apt"; cp "$@" "$M/run/setup-test-apt/"
	echo "== $DEV: the archive's packages over it: $(for f in "$@"; do echo "$(dpkg-deb -f "$f" Package) $(dpkg-deb -f "$f" Version)"; done | tr '\n' ' ')"
	for m in proc sys dev dev/pts; do mount --bind /$m "$M/$m"; mount --make-rslave "$M/$m"; done
	if [ -n "${INTERRUPT:-}" ]; then
		mkdir -p "$M/run/setup-test-bin"; rm -f "$M/run/setup-test-stopped"
		cat > "$M/run/setup-test-bin/dpkg-stop" <<EOF
#!/bin/sh
# setup-test INTERRUPT: apt-get killed where a phone could lose power, the device package's unpack next
case " \$* " in *" --unpack "*)
	for a; do case \$a in *vibeos-device-${DEV}_*.deb)
		case "\$(dpkg-query -W -f '\${db:Status-Abbrev}' vibeos-kernel-$KV 2>/dev/null)" in ii*)
			echo "\$(basename \$a)" > /run/setup-test-stopped; kill -9 \$PPID; exit 137 ;;
		esac ;;
	esac; done ;;
esac
exec /usr/bin/dpkg "\$@"
EOF
		chmod 755 "$M/run/setup-test-bin/dpkg-stop"
		chroot "$M" /usr/bin/env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin DEBIAN_FRONTEND=noninteractive sh -c \
			'apt-get install -y --no-install-recommends -o Acquire::Languages=none -o Dir::Bin::dpkg=/run/setup-test-bin/dpkg-stop /run/setup-test-apt/*.deb' > "$W/apt-1.out" 2>&1 && RC1=0 || RC1=$?
		sed 's/^/  | /' "$W/apt-1.out" | tail -n 6
		[ -s "$M/run/setup-test-stopped" ] && [ $RC1 != 0 ] && ok "apt-get killed before unpacking $(cat "$M/run/setup-test-stopped") (exit $RC1)" ||
			bad "apt-get not stopped where meant (exit $RC1, $(cat "$M/run/setup-test-stopped" 2>/dev/null))"
		sums "usr/lib/modules/$KV" > "$W/modules-stopped.txt"
		cmp -s "$W/modules-before.txt" "$W/modules-stopped.txt" && ok "stopped there: all of $KV's modules there as before ($(wc -l < "$W/modules-stopped.txt") files)" ||
			bad "stopped there: $KV's modules changed: $(diff "$W/modules-before.txt" "$W/modules-stopped.txt" | grep -c '^[<>]') lines differ"
		n=0; for x in $KM; do chroot "$M" modinfo -k "$KV" -F filename "$x" > /dev/null 2>&1 || { bad "stopped there: modinfo -k $KV $x fails"; n=1; }; done
		[ $n = 0 ] && ok "stopped there: modinfo finds $KM"
		dpkg-query --admindir="$M/var/lib/dpkg" -W -f '${db:Status-Abbrev} ${Package} ${Version}\n' > "$W/pkgs-stopped.txt"
		awk -v p="vibeos-kernel-$KV" '$1 == "ii" && $2 == p {f = 1} END {exit !f}' "$W/pkgs-stopped.txt" &&
			ok "stopped there: vibeos-kernel-$KV set up" || bad "stopped there: vibeos-kernel-$KV $(grep " vibeos-kernel-$KV " "$W/pkgs-stopped.txt")"
		d0=$(grep " vibeos-device-$DEV " "$W/pkgs-before.txt" || true) d1=$(grep " vibeos-device-$DEV " "$W/pkgs-stopped.txt" || true)
		[ -n "$d0" ] && [ "$d0" = "$d1" ] && ok "stopped there: the old device package as it was ($d1)" || bad "stopped there: the device package '$d1', before '$d0'"
		echo "== $DEV: apt-get again, as after the restart"
		rm -f "$M/run/setup-test-stopped"
	fi
	chroot "$M" /usr/bin/env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin DEBIAN_FRONTEND=noninteractive sh -c \
		'apt-get install -y --no-install-recommends -o Acquire::Languages=none /run/setup-test-apt/*.deb' > "$W/apt.out" 2>&1 && RC=0 || RC=$?
	[ -z "${INTERRUPT:-}" ] || { cat "$W/apt-1.out" "$W/apt.out" > "$W/apt-both.out"; }
	chroot "$M" dpkg --audit > "$W/audit.txt" 2>&1 || true
	for x in $KM; do chroot "$M" modinfo -k "$KV" -F filename "$x" 2>&1 | head -n 1; done > "$W/modinfo.txt"
	[ -z "${HANDKV:-}" ] || for x in $KM; do chroot "$M" modinfo -k "$HANDKV" -F filename "$x" 2>&1 | head -n 1; done > "$W/modinfo-hand.txt"
	chroot "$M" dpkg-divert --list > "$W/diversions.txt" 2>&1 || true
	for m in dev/pts dev sys proc; do umnt "$M/$m"; done
	sed 's/^/  | /' "$W/apt.out" | tail -n 12
	[ $RC = 0 ] && ok "apt-get install of them all: exit 0" || bad "apt-get install: exit $RC"
	AO=$W/apt.out; [ -z "${INTERRUPT:-}" ] || AO=$W/apt-both.out
	UO=$(sed -n 's/^Unpacking \([^ ]*\) .*/\1/p' "$AO" | tr '\n' ' ')
	echo "  unpacked in this order: $UO"
	case " $UO" in *" vibeos-kernel-$KV "*" vibeos-device-$DEV "*) ok "the modules' package unpacked before the device package" ;;
	*) bad "the device package unpacked before vibeos-kernel-$KV: its modules were deleted and put back" ;; esac
	dpkg-query --admindir="$M/var/lib/dpkg" -W -f '${db:Status-Abbrev} ${Package} ${Version}\n' > "$W/pkgs-after.txt"
	for f in "$@"; do
		p=$(dpkg-deb -f "$f" Package) v=$(dpkg-deb -f "$f" Version)
		awk -v p="$p" -v v="$v" '$1 == "ii" && ($2 == p || $2 == p ":arm64") && $3 == v {f = 1} END {exit !f}' "$W/pkgs-after.txt" &&
			ok "$p $v installed" || bad "$p $v not installed: $(grep " $p " "$W/pkgs-after.txt")"
	done
	[ ! -s "$W/audit.txt" ] && ok "dpkg --audit: nothing half-installed or unconfigured" || bad "dpkg --audit: $(head -n 5 "$W/audit.txt" | tr '\n' ' ')"
	GONE=$(awk '{print $2}' "$W/pkgs-before.txt" | while read -r p; do grep -q " $p " "$W/pkgs-after.txt" || echo "$p"; done)
	[ -z "$GONE" ] && ok "no package removed" || bad "removed: $GONE"
	sums "usr/lib/modules/$KV" > "$W/modules-after.txt"
	# the modules as the kernel package has them, and depmod's files as it ran them (the package carries them too)
	rm -rf "$W/kx"; mkdir "$W/kx"; dpkg-deb -x "$APT/vibeos-kernel-${KV}_"*.deb "$W/kx"
	(cd "$W/kx" && find "usr/lib/modules/$KV" -type f -print0 | LC_ALL=C sort -z | xargs -0 -r sha256sum) > "$W/modules-deb.txt"
	rm -rf "$W/kx"
	cmp -s "$W/modules-deb.txt" "$W/modules-after.txt" &&
		ok "/usr/lib/modules/$KV = vibeos-kernel-$KV's files, depmod's output the same ($(wc -l < "$W/modules-after.txt") files)" ||
		bad "/usr/lib/modules/$KV is not the package's: $(diff "$W/modules-deb.txt" "$W/modules-after.txt" | grep '^[<>]' | head -n 4 | tr '\n' ' ')"
	cmp -s "$W/modules-before.txt" "$W/modules-after.txt" && echo "  (and byte for byte as before the upgrade)" ||
		echo "  (changed from before the upgrade: $(diff "$W/modules-before.txt" "$W/modules-after.txt" | grep -c '^>') files: an older build)"
	OW=$(chroot "$M" dpkg -S "/usr/lib/modules/$KV/modules.dep" 2>/dev/null | cut -d: -f1)
	[ "$OW" = "vibeos-kernel-$KV" ] && ok "its modules are vibeos-kernel-$KV's now" || bad "modules.dep belongs to '$OW'"
	n=0; for x in $KM; do
		fn=$(sed -n "$((n + 1))p" "$W/modinfo.txt"); n=$((n + 1))
		case $fn in /usr/lib/modules/$KV/*|/lib/modules/$KV/*) [ -f "$M$fn" ] && ok "modinfo -k $KV $x: $fn" || bad "modinfo $x: $fn is not there" ;;
		*) bad "modinfo -k $KV $x: $fn" ;; esac
	done
	[ -n "$KM" ] || bad "no key modules for $DEV"
	(cd "$M" && while IFS= read -r x; do [ -e ".$x" ] || [ -L ".$x" ] || echo "$x"; done < "$W/new-files.txt") > "$W/new-missing.txt"
	[ ! -s "$W/new-missing.txt" ] && ok "every file of the new packages is there ($(wc -l < "$W/new-files.txt"))" ||
		bad "files of the new packages missing: $(head -n 4 "$W/new-missing.txt" | tr '\n' ' ')"
	[ ! -s "$W/missing-before.txt" ] || echo "  (missing before the upgrade already: $(head -n 4 "$W/missing-before.txt" | tr '\n' ' '))"
	sums boot > "$W/boot-after-apt.txt"
	case $DEV in
	s10e)
		[ "$(sed -n 's|.*  boot/s10e/||p' "$W/boot-before-apt.txt" | LC_ALL=C sort | tr '\n' ' ')" = "Image Image.prev bootargs.env initramfs.cpio.gz " ] ||
			bad "before: /boot/s10e has $(sed -n 's|.*  boot/s10e/||p' "$W/boot-before-apt.txt" | tr '\n' ' ')"
		cmp -s "$W/boot-before-apt.txt" "$W/boot-after-apt.txt" && ok "/boot byte for byte as before: $(cut -c1-12 "$W/boot-after-apt.txt" | tr '\n' ' ')" ||
			bad "/boot changed: $(diff "$W/boot-before-apt.txt" "$W/boot-after-apt.txt" | grep '^[<>]' | tr '\n' ' ')"
		n=0; for f in Image Image.prev initramfs.cpio.gz bootargs.env; do
			o=$(chroot "$M" dpkg -S "/boot/s10e/$f" 2>/dev/null) && { bad "/boot/s10e/$f still belongs to $o"; n=1; }
		done
		[ $n = 0 ] && ok "no package owns /boot/s10e's four files (U-Boot's; no dpkg upgrade rewrites them)"
		grep -q "/boot/s10e" "$W/diversions.txt" && bad "a diversion left: $(grep /boot/s10e "$W/diversions.txt" | head -n 2 | tr '\n' ' ')" ||
			ok "no diversion of /boot/s10e left"
		ls "$M"/boot/s10e/*.vibeos-keep > /dev/null 2>&1 && bad "a .vibeos-keep file in /boot/s10e" || true
		EXP="/boot/s10e/Image /boot/s10e/Image.prev /boot/s10e/bootargs.env /boot/s10e/initramfs.cpio.gz" ;;
	poco)
		cmp -s "$W/boot-before-apt.txt" "$W/boot-after-apt.txt" && [ ! -s "$W/boot-after-apt.txt" ] && ok "/boot: nothing in it, as before" ||
			bad "/boot: $(cat "$W/boot-after-apt.txt" | tr '\n' ' ')"
		grep -q '^update_initramfs=no$' "$M/etc/initramfs-tools/update-initramfs.conf" && ! grep -q '^update_initramfs=yes' "$M/etc/initramfs-tools/update-initramfs.conf" &&
			ok "update-initramfs.conf: update_initramfs=no" || bad "update-initramfs.conf: $(grep '^update_initramfs' "$M/etc/initramfs-tools/update-initramfs.conf")"
		[ ! -e "$M/etc/kernel/postinst.d/zz-surya-esp" ] && [ ! -e "$M/etc/initramfs/post-update.d/zz-surya-esp" ] &&
			ok "the ESP hooks (zz-surya-esp) gone" || bad "an ESP hook is still there"
		grep -q "zz-qcom-bootimg" "$W/diversions.txt" && ok "qcom-phone-utils' boot image hook still diverted" || bad "zz-qcom-bootimg not diverted any more"
		EXP="/etc/initramfs/post-update.d/zz-surya-esp /etc/kernel/postinst.d/zz-surya-esp" ;;
	*)	cmp -s "$W/boot-before-apt.txt" "$W/boot-after-apt.txt" && ok "/boot as before" || bad "/boot changed"
		EXP= ;;
	esac
	if [ -n "${HANDKV:-}" ]; then
		sums "usr/lib/modules/$HANDKV" > "$W/handkv-after.txt"
		cmp -s "$W/handkv-before.txt" "$W/handkv-after.txt" && ok "$HANDKV (by hand): its modules byte for byte as before ($(wc -l < "$W/handkv-after.txt") files)" ||
			bad "$HANDKV's modules changed: $(diff "$W/handkv-before.txt" "$W/handkv-after.txt" | grep '^[<>]' | head -n 4 | tr '\n' ' ')"
		o=$(chroot "$M" dpkg -S "/usr/lib/modules/$HANDKV/modules.dep" 2>/dev/null) && bad "$HANDKV's modules.dep belongs to $o" ||
			ok "$HANDKV's modules: no package's (a later vibeos-kernel-$HANDKV takes them over)"
		n=0; for x in $KM; do
			fn=$(sed -n "$((n + 1))p" "$W/modinfo-hand.txt"); n=$((n + 1))
			case $fn in /usr/lib/modules/$HANDKV/*|/lib/modules/$HANDKV/*) [ -f "$M$fn" ] && ok "modinfo -k $HANDKV $x: there" || bad "modinfo $HANDKV $x: $fn is not there" ;;
			*) bad "modinfo -k $HANDKV $x: $fn" ;; esac
		done
		[ "$(awk '$2 == "boot/s10e/Image" {print $1}' "$W/boot-after-apt.txt")" != "$(awk '$2 == "boot/s10e/Image.prev" {print $1}' "$W/boot-after-apt.txt")" ] &&
			ok "/boot/s10e: the hand-installed Image and the packaged kernel as Image.prev, both kept" || bad "/boot/s10e: Image = Image.prev"
	fi
	[ "$(tr '\n' ' ' < "$W/old-only.txt" | sed 's/ $//')" = "$EXP" ] && ok "the old package's files: all carried over but ${EXP:-none}" ||
		bad "files of the old package in no new package: $(tr '\n' ' ' < "$W/old-only.txt")"
	ls "$M/var/lib/initramfs-tools" > /dev/null 2>&1 && bad "an initramfs-tools state appeared" || ok "no initramfs made"
	grep -q "update-initramfs: Generating" "$W/apt.out" && bad "update-initramfs generated an initramfs" || true
	[ -x "$M/usr/sbin/vibeos-kernel-install" ] && ok "vibeos-kernel-install there" || bad "no vibeos-kernel-install"
	grep -E -i "error|warning" "$W/apt.out" | head -n 10 | sed 's/^/  (apt.out) /'
	rm -rf "$M/run/setup-test-apt"
	echo "== $DEV: $F failures"
	[ $F = 0 ]
}
if [ -n "${OLD:-}" ]; then
	[ -s "$OLD/payload.tar" ] || { echo "no $OLD/payload.tar" >&2; exit 1; }
	echo "== $DEV: the earlier device folder first (vibeos-device-$DEV $(dpkg-deb -f "$(ls "$OLD"/debs/vibeos-device-*.deb)" Version))"
	tar -C "$M" -xf "$OLD/payload.tar"
	mkdir -p "$M/var/lib/vibeos/device/debs"
	cp "$OLD"/debs/*.deb "$M/var/lib/vibeos/device/debs/"
	for m in proc sys dev dev/pts; do mount --bind /$m "$M/$m"; mount --make-rslave "$M/$m"; done
	chroot "$M" /usr/bin/env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin NOREBOOT=1 /usr/local/sbin/vibeos-device-setup > "$W/setup-old.out" 2>&1 || true
	for m in dev/pts dev sys proc; do umnt "$M/$m"; done
	[ "$(cat "$M/var/lib/vibeos/device/result" 2>/dev/null)" = ok ] && ok "the earlier device package set up: $(dpkg-query --admindir="$M/var/lib/dpkg" -W -f '${Version}' vibeos-device-$DEV)" ||
		bad "the earlier setup: $(cat "$M/var/lib/vibeos/device/result" 2>/dev/null)"
	if [ -n "${APT:-}" ]; then apt_upgrade; exit $?; fi
	# the files only the old device package had (not directories, not conffiles: dpkg keeps those)
	debfiles "$(ls "$OLD"/debs/vibeos-device-*.deb)" > "$W/old-files.txt"
	debfiles "$(ls "$D"/debs/vibeos-device-*.deb)" > "$W/new-files.txt"
	dpkg-deb -I "$(ls "$OLD"/debs/vibeos-device-*.deb)" conffiles 2>/dev/null | LC_ALL=C sort > "$W/old-conffiles.txt"
	LC_ALL=C comm -23 "$W/old-files.txt" "$W/new-files.txt" | LC_ALL=C comm -23 - "$W/old-conffiles.txt" > "$W/old-only.txt"
	# as the device zip does it: its payload over the root, the debs replaced, no result
	rm -rf "$M/var/lib/vibeos/device/debs"; rm -f "$M/var/lib/vibeos/device/result"
fi
tar -C "$M" -xf "$D/payload.tar"
mkdir -p "$M/var/lib/vibeos/device/debs"
cp "$D"/debs/*.deb "$M/var/lib/vibeos/device/debs/"
dpkg-query --admindir="$M/var/lib/dpkg" -W -f '${db:Status-Abbrev} ${Package} ${Version}\n' > "$W/pkgs-before.txt"
ls "$M/boot" > "$W/boot-after-payload.txt"
for m in proc sys dev dev/pts; do mount --bind /$m "$M/$m"; mount --make-rslave "$M/$m"; done
# a one-zip install's diversions (full-device.sh: vibeos-zip-divert.service, ordered before vibeos-device-setup): run
# first, as the boot does. The zip's copies of the listed paths must stay, the package's go beside them (PATH.vibeos-deb)
# or, where a line names a second path (a file of a package the system image has installed already), there
ZD=
if { [ -s "$M/etc/vibeos/zip-divert.list" ] || [ -s "$M/etc/vibeos/zip-remove.list" ]; } && [ -x "$M/usr/local/sbin/vibeos-zip-divert" ]; then
	ZD=1
	: > "$W/zipdivert-before.txt"; : > "$W/zipremove.txt"
	[ ! -s "$M/etc/vibeos/zip-divert.list" ] ||
		while read -r x to; do case $x in /*) echo "$(sha256sum < "$M$x" | cut -d' ' -f1) $x${to:+ $to}" ;; esac; done < "$M/etc/vibeos/zip-divert.list" > "$W/zipdivert-before.txt"
	[ ! -s "$M/etc/vibeos/zip-remove.list" ] || cp "$M/etc/vibeos/zip-remove.list" "$W/zipremove.txt"
	# the payload's own list, not the root: with OLD, the earlier device package's setup may have put the path there
	tar -tf "$D/payload.tar" | sed -n 's|^\./|/|p' | sed 's|/$||' | LC_ALL=C sort -u > "$W/payload-files.txt"
	n=0; while IFS= read -r x; do ! grep -qxF -- "$x" "$W/payload-files.txt" || { bad "$x (left out) is in the payload"; n=1; }; done < "$W/zipremove.txt"
	[ $n = 0 ] && [ -s "$W/zipremove.txt" ] && ok "left out of the payload: $(tr '\n' ' ' < "$W/zipremove.txt")"
	chroot "$M" /usr/bin/env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin /usr/local/sbin/vibeos-zip-divert > "$W/zipdivert.out" 2>&1 ||
		bad "vibeos-zip-divert failed: $(cat "$W/zipdivert.out")"
	[ -L "$M/etc/systemd/system/vibeos-device-setup.service.wants/vibeos-zip-divert.service" ] &&
		grep -qx 'Before=vibeos-device-setup.service' "$M/etc/systemd/system/vibeos-zip-divert.service" &&
		ok "vibeos-zip-divert.service: wanted by and ordered before vibeos-device-setup" || bad "vibeos-zip-divert.service not wired before the setup"
fi
if [ -n "${OLD:-}" ]; then
	# the restart, recorded instead of done; every other systemctl call goes through
	mkdir -p "$M/run/setup-test-bin"
	printf '#!/bin/sh\nif [ "$*" = "--no-block reboot" ]; then echo "$*" >> /run/setup-test-reboots; exit 0; fi\nexec /usr/bin/systemctl "$@"\n' > "$M/run/setup-test-bin/systemctl"
	chmod 755 "$M/run/setup-test-bin/systemctl"; rm -f "$M/run/setup-test-reboots"
	chroot "$M" /usr/bin/env -i PATH=/run/setup-test-bin:/usr/sbin:/usr/bin:/sbin:/bin /usr/local/sbin/vibeos-device-setup > "$W/setup.out" 2>&1 || true
	chroot "$M" dpkg --audit > "$W/audit.txt" 2>&1
else
	chroot "$M" /usr/bin/env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin NOREBOOT=1 /usr/local/sbin/vibeos-device-setup > "$W/setup.out" 2>&1 || true
fi
for m in dev/pts dev sys proc; do umnt "$M/$m"; done
echo "== $DEV: vibeos-device-setup$( [ -z "${OLD:-}" ] || echo ', the upgrade')"
sed 's/^/  | /' "$M/var/log/vibeos-device-setup.log" | tail -n 25
[ "$(cat "$M/var/lib/vibeos/device/result" 2>/dev/null)" = ok ] && ok "result: ok" || bad "result: $(cat "$M/var/lib/vibeos/device/result" 2>/dev/null)"
dpkg-query --admindir="$M/var/lib/dpkg" -W -f '${db:Status-Abbrev} ${Package} ${Version}\n' > "$W/pkgs-after.txt"
for f in "$D"/debs/*.deb; do
	p=$(dpkg-deb -f "$f" Package) v=$(dpkg-deb -f "$f" Version)
	# exact strings (a version's "+" is no regex)
	awk -v p="$p" -v v="$v" '($1 == "ii" || $1 == "hi") && ($2 == p || $2 == p ":arm64") && $3 == v {f = 1} END {exit !f}' "$W/pkgs-after.txt" || bad "$p $v not installed: $(grep " $p " "$W/pkgs-after.txt")"
done
ok "$(ls "$D"/debs/*.deb | wc -l) packages checked"
GONE=$(awk '{print $2}' "$W/pkgs-before.txt" | while read -r p; do grep -q " $p " "$W/pkgs-after.txt" || echo "$p"; done)
[ -z "$GONE" ] && ok "nothing removed" || bad "removed: $GONE"
grep -q "^hi" "$W/pkgs-after.txt" && ok "held: $(grep '^hi' "$W/pkgs-after.txt" | cut -d' ' -f3 | tr '\n' ' ')"
# the holds: every package of debs/ held but the device package, VibeOS's builds of system packages (+vibeosN) and
# its own packages (1:0.1.*), which the VibeOS archive updates, the fingerprint stack, and the Debian packages a
# one-zip added (/etc/vibeos/zip-nohold.list); with OLD, a hold its setup left on such a package is gone
NH=$M/etc/vibeos/zip-nohold.list
want() {	# P V: hi (held) or ii
	case $1=$2 in
	vibeos-device-*|*+vibeos[0-9]*|*=1:0.1.*) echo ii ;;
	libfprint-2-2=*+surya[0-9]*|qsee-supplicant=*|vibeos-fingerprint-qsee=*|fprintd=*|libpam-fprintd=*) echo ii ;;
	*) if [ -f "$NH" ] && grep -qxF "$1" "$NH"; then echo ii; else echo hi; fi ;;
	esac
}
n=0 HL= UL=
for f in "$D"/debs/*.deb; do
	p=$(dpkg-deb -f "$f" Package) v=$(dpkg-deb -f "$f" Version)
	w=$(want "$p" "$v")
	awk -v p="$p" -v w="$w" '$1 == w && ($2 == p || $2 == p ":arm64") {f = 1} END {exit !f}' "$W/pkgs-after.txt" ||
		{ bad "$p $v: $(awk -v p="$p" '$2 == p || $2 == p ":arm64" {print $1}' "$W/pkgs-after.txt"), not $w"; n=1; }
	if [ $w = hi ]; then HL="$HL $p"; else UL="$UL $p"; fi
done
[ $n = 0 ] && ok "holds: held ($(echo $HL | wc -w)):$HL"
[ $n = 0 ] && ok "holds: not held ($(echo $UL | wc -w)):$UL"
[ ! -f "$NH" ] || echo "  (zip-nohold.list: $(grep -v '^#' "$NH" | tr '\n' ' '))"
if [ -n "${RELDEBS:-}" ]; then
	n=0
	for f in "$RELDEBS"/*.deb; do
		p=$(dpkg-deb -f "$f" Package) v=$(dpkg-deb -f "$f" Version)
		case $p=$v in vibeos-device-*|*+vibeos[0-9]*) w=ii ;; *) w=hi ;; esac	# the 0.1.8 setup's rule
		awk -v p="$p" -v w="$w" '$1 == w && ($2 == p || $2 == p ":arm64") {f = 1} END {exit !f}' "$W/pkgs-after.txt" ||
			{ bad "$p $v (the release's): $(awk -v p="$p" '$2 == p || $2 == p ":arm64" {print $1}' "$W/pkgs-after.txt"), not $w as the 0.1.8 setup had it"; n=1; }
	done
	[ $n = 0 ] && ok "the release's $(ls "$RELDEBS"/*.deb | wc -l) debs: held or not as the 0.1.8 setup had them"
fi
[ "$(cat "$M/etc/hostname")" != vibeos ] && ok "hostname $(cat "$M/etc/hostname")" || bad "hostname still vibeos"
# the system users and groups of the device's debs (their sysusers.d files), there after the setup: a postinst made by
# dh_installsysusers makes its own, vibeos-gnss's none, and at the setup's restart systemd-sysusers.service runs only
# when /usr changed (ConditionNeedsUpdate), so the setup runs systemd-sysusers. On the GNSS devices vibeos-gnss's
# gnss-host and gnss-vendor by name: without them vibeos-gnss.socket fails on every boot ("Failed to resolve user
# 'gnss-host'") and there is no GPS (the 0.1.8 and first 0.2.4 images)
SUF=$(for f in "$D"/debs/*.deb; do { dpkg-deb --fsys-tarfile "$f" | tar -xOf - --wildcards './usr/lib/sysusers.d/*.conf' 2> /dev/null; } || true; done)
SU=$(echo "$SUF" | awk '$1 == "u" || $1 == "u!" {print $2}' | LC_ALL=C sort -u | tr '\n' ' ')
SG=$(echo "$SUF" | awk '$1 == "g" {print $2}' | LC_ALL=C sort -u | tr '\n' ' ')
n=0
for u in $SU; do chroot "$M" getent passwd "$u" > /dev/null || { bad "user $u (sysusers.d of the device's debs) missing: getent passwd finds nothing"; n=1; }; done
for g in $SG; do chroot "$M" getent group "$g" > /dev/null || { bad "group $g (sysusers.d of the device's debs) missing: getent group finds nothing"; n=1; }; done
[ $n = 0 ] && ok "the device's debs' sysusers.d: users (${SU:-none }) and groups (${SG:-none }) there (getent)"
case $DEV in
s10e|s20)
	g=$(chroot "$M" getent passwd gnss-host gnss-vendor | cut -d: -f1 | tr '\n' ' ')
	[ "$g" = "gnss-host gnss-vendor " ] && ok "GNSS: getent passwd gnss-host gnss-vendor finds both (vibeos-gnss.socket can start)" ||
		bad "GNSS: getent passwd gnss-host gnss-vendor finds '${g% }', not both (vibeos-gnss.socket fails: no GPS)" ;;
esac
ls "$M/var/lib/initramfs-tools" > /dev/null 2>&1 && bad "an initramfs-tools state appeared: $(ls "$M/var/lib/initramfs-tools")" || ok "no initramfs state"
ls "$M"/boot/initrd.img-* > /dev/null 2>&1 && bad "an initrd in /boot: update-initramfs would rebuild it on the device" || ok "no initrd in /boot (update-initramfs has nothing to rebuild)"
grep -q "update-initramfs: Generating" "$W/setup.out" && bad "update-initramfs generated an initramfs" || true
ls "$M/boot" > "$W/boot-after.txt"
cmp -s "$W/boot-after-payload.txt" "$W/boot-after.txt" && ok "/boot as the payload left it" || bad "/boot changed: $(diff "$W/boot-after-payload.txt" "$W/boot-after.txt" | tr '\n' ' ')"
[ -z "$(ls -A "$M/var/lib/vibeos/device/debs")" ] && ok "debs moved to installed/" || bad "debs left in debs/"
if [ -n "$ZD" ]; then
	n=0 PD=$(ls "$D"/debs/vibeos-device-*.deb); PK=$(dpkg-deb -f "$PD" Package)
	VP=
	while read -r h x to; do
		[ "$(sha256sum < "$M$x" | cut -d' ' -f1)" = "$h" ] || { bad "$x: not the zip's copy after the setup"; n=1; }
		if [ -n "$to" ]; then
			# a file of a package of the system image: that package's own copy in TO (dpkg's md5), the package verifies
			chroot "$M" dpkg-divert --list "$x" | grep -qF "local diversion of $x to $to" || { bad "$x: no local diversion to $to"; n=1; }
			# (its package from dpkg's lists: dpkg -S names the diversion too)
			pk=$(cd "$M/var/lib/dpkg/info" && grep -lxF "$x" *.list 2>/dev/null | head -n 1); pk=${pk%.list}
			m=$(dpkg-query --admindir="$M/var/lib/dpkg" -W -f '${Conffiles}\n' "$pk" 2>/dev/null | awk -v p="$x" '$1 == p && NF == 2 { print $2 }')
			[ -n "$m" ] || m=$(awk -v p="${x#/}" '$2 == p { print $1; exit }' "$M/var/lib/dpkg/info/$pk.md5sums" 2>/dev/null)
			[ -n "$pk" ] && [ -n "$m" ] && [ "$(md5sum < "$M$to" 2>/dev/null | cut -d' ' -f1)" = "$m" ] || { bad "$to: not ${pk:-its package}'s own $x"; n=1; }
			[ -z "$pk" ] || VP="$VP $pk"
		else
			[ "$(sha256sum < "$M$x.vibeos-deb" 2>/dev/null | cut -d' ' -f1)" = "$(dpkg-deb --fsys-tarfile "$PD" | tar -xOf - ".$x" | sha256sum | cut -d' ' -f1)" ] ||
				{ bad "$x.vibeos-deb: not the package's copy"; n=1; }
			chroot "$M" dpkg-divert --list "$x" | grep -qF "local diversion of $x to $x.vibeos-deb" || { bad "$x: no local diversion"; n=1; }
		fi
	done < "$W/zipdivert-before.txt"
	while IFS= read -r x; do
		[ ! -e "$M$x" ] && [ ! -L "$M$x" ] || { bad "$x: there after the setup (should be left out)"; n=1; }
		[ "$(sha256sum < "$M$x.vibeos-deb" 2>/dev/null | cut -d' ' -f1)" = "$(dpkg-deb --fsys-tarfile "$PD" | tar -xOf - ".$x" | sha256sum | cut -d' ' -f1)" ] ||
			{ bad "$x.vibeos-deb: not the package's copy"; n=1; }
		chroot "$M" dpkg-divert --list "$x" | grep -qF "local diversion of $x to $x.vibeos-deb" || { bad "$x: no local diversion"; n=1; }
	done < "$W/zipremove.txt"
	for k in $PK $VP; do
		# (not the files the image's path filters leave out, /etc/dpkg/dpkg.cfg.d: dpkg lists them as missing)
		chroot "$M" dpkg --verify "$k" > "$W/verify-all.txt" 2>&1 &&
			python3 -I "$T/dpkg-slim.py" verify "$M" < "$W/verify-all.txt" > "$W/verify.txt" && [ ! -s "$W/verify.txt" ] ||
			{ bad "dpkg --verify $k: $(head -n 3 "$W/verify.txt" "$W/verify-all.txt" 2>/dev/null | tr '\n' ' ')"; n=1; }
	done
	[ $n = 0 ] && ok "the zip's copies kept ($(cut -d' ' -f2 "$W/zipdivert-before.txt" | tr '\n' ' ')), left out ($(tr '\n' ' ' < "$W/zipremove.txt")); the packages' copies where the lists say, dpkg --verify$(for k in $PK $VP; do printf ' %s' $k; done) clean"
fi
# the regulatory database these kernels accept: wireless-regdb's upstream-signed copy, chosen by hand
RL=$(readlink "$M/etc/alternatives/regulatory.db" || true)
[ "$RL" = /lib/firmware/regulatory.db-upstream ] && [ "$(head -n 1 "$M/var/lib/dpkg/alternatives/regulatory.db")" = manual ] &&
	ok "regulatory.db -> $RL (manual)" || bad "regulatory.db -> $RL ($(head -n 1 "$M/var/lib/dpkg/alternatives/regulatory.db"))"
if [ -n "${OLD:-}" ]; then
	[ ! -s "$W/audit.txt" ] && ok "dpkg --audit: nothing half-installed or unconfigured" || bad "dpkg --audit: $(head -n 5 "$W/audit.txt" | tr '\n' ' ')"
	[ "$(cat "$M/run/setup-test-reboots" 2>/dev/null | wc -l)" = 1 ] && ok "restarts once" || bad "restarts: $(cat "$M/run/setup-test-reboots" 2>/dev/null | wc -l)"
	# the tablets' /etc/machine-info: their device packages keep it over an upgrade (their maintainer scripts write it,
	# the CHASSIS theirs): there after it, saying CHASSIS=tablet, though the old package had it as a file of its own
	MI=; case $DEV in s5e|nabu) MI=/etc/machine-info ;; esac
	if [ -n "$MI" ] && grep -qxF "$MI" "$W/old-only.txt"; then
		grep -qx 'CHASSIS=tablet' "$M$MI" 2>/dev/null && ok "$MI kept over the upgrade, CHASSIS=tablet" || bad "$MI: no CHASSIS=tablet after the upgrade ($(tr '\n' ' ' < "$M$MI" 2>/dev/null))"
		grep -vxF "$MI" "$W/old-only.txt" > "$W/old-only.txt.new" || true; mv "$W/old-only.txt.new" "$W/old-only.txt"
	fi
	n=0; while IFS= read -r x; do [ -e "$M$x" ] || [ -L "$M$x" ] && { bad "$x (only the old package had it) is still there"; n=$((n + 1)); }; done < "$W/old-only.txt"
	[ $n = 0 ] && ok "the old package's own files gone ($(wc -l < "$W/old-only.txt"): $(head -n 4 "$W/old-only.txt" | tr '\n' ' '))"
	rm -rf "$M/run/setup-test-bin" "$M/run/setup-test-reboots"
fi
grep -E -i "error|warning" "$W/setup.out" | grep -v -E "^$" | head -n 10 | sed 's/^/  (setup.out) /'
echo "== $DEV: $F failures"
[ $F = 0 ]
