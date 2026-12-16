#!/bin/sh
# full-device.sh DEVICE OUT: the device folder of a one-zip install (build-zips.sh full DEVICE with DEV_DIR=OUT), made
# from a device package as the archive published it (not built again), the way build-device.sh lays one out:
# debs/, payload.tar, boot/, SHA256SUMS.
#   FULL_DEB      the archive's vibeos-device-DEVICE .deb (its version is the release's)
#   GNSS_DEBS     optional: a folder with vibeos-gnss_*.deb and vibeos-gnss-box-DEVICE_*.deb (the 0.1.6 zips'), into debs/
#   FULL_DEBS     (the Tab S5e, the Xiaomi Pad 5) the release device folder's debs/: FULL_DEB and the device's own
#                 builds and picks beside it (libcamera, hexagonrpcd, ...), every one into debs/
#   FULL_BOOT     a folder with the boot pieces: uboot.img (S10e) or boot.img (S20 FE), s10e-logo, boot-logo/*.jpg (the
#                 S10e's zip is the Galaxy S10's and S10+'s too with uboot-beyond1lte.img and uboot-beyond2lte.img);
#                 the Tab S5e's: recovery.img and uboot.img (s5e/recovery-whole.sh) and keepmisc, no logos (its
#                 U-Boot logo and the initramfs's first frame become VibeOS's here: s5e/boot-logo.py); the
#                 Xiaomi Pad 5's: boot_b.img (the release's, slot b's boot image), no logos
#   FULL_DCONF    optional: dconf databases (space-separated names, such as "local gdm") compiled from their keyfile
#                 folders in the payload (/etc/dconf/db/NAME.d: the package's and the overlay's) to /etc/dconf/db/NAME,
#                 as dconf update would on the device (the Tab S5e: the package ships keyfiles but runs no dconf
#                 update, so without its database a keyfile the overlay adds would not take effect)
#   FULL_OVERLAY  optional: a root tree the zip adds over the package's files (newer copies, firmware, unit masks:
#                 what the release's phones run and the package lacks). A path the package ships too goes into
#                 /etc/vibeos/zip-divert.list, and vibeos-zip-divert (zip/full/, ordered before the first boot's
#                 vibeos-device-setup) gives it a local dpkg diversion: the overlay's copy stays, the package's goes
#                 beside it as PATH.vibeos-deb (see that script)
#   FULL_SYSDIVERT optional: overlay paths that replace a file a package of the system image owns (space-separated),
#                 such as Vibe's login autostart entry in the 0.1.8 zips. FULL_ROOTFS, the release's rootfs.img, has
#                 the package's own copy (checked against dpkg's md5 for it): it goes to /etc/vibeos/zip-divert/PATH
#                 (out of PATH's directory: systemd's xdg-autostart generator starts every file in
#                 /etc/xdg/autostart, a PATH.vibeos-deb too), and "PATH /etc/vibeos/zip-divert/PATH" into
#                 /etc/vibeos/zip-divert.list, so vibeos-zip-divert gives PATH a local diversion there (no rename) at
#                 the first boot: the package's upgrades write that copy, the overlay's stays, and dpkg --verify finds
#                 the package's copy where the diversion says
#   FULL_REMOVE   optional: paths of the package the zip leaves out (space-separated), such as /etc/vibeos/android
#                 where Android is gone: not in payload.tar, and listed in /etc/vibeos/zip-remove.list, which
#                 vibeos-zip-divert diverts with a rename, so the setup's dpkg -i puts the package's copy at
#                 PATH.vibeos-deb and PATH stays absent
# FULL_OVERLAY may name several trees (space-separated; no path in two of them), merged, none of it writable but by
# its owner.
# payload.tar: the package's files, then the overlay's, owned by root. Every file of debs/, the overlay and boot/ is
# checked for the names no image may have (FORBID) and for this machine's home paths.
# The POCO X3 NFC (DEVICE poco) instead starts from the release's own POCO device folder as published:
#   FULL_SRC      that folder (payload.tar: the package's files, modules, firmware, sensor registry; debs/: the
#                 package and the device's own builds of what Debian lacks; boot/: esp.img, boot.img (U-Boot),
#                 dtbo.img, vbmeta.img, oldrecovery.sum), checked against its SHA256SUMS and copied as it is, but
#                 for boot.img's U-Boot logo: VibeOS's instead of Debian's swirl (poco/uboot-logo.py, with POCO_AVB:
#                 the folder with avbtool.py)
#   FULL_ADD_DEBS optional: a folder of .debs for debs/ beside the release's, which the first boot's dpkg -i takes
#                 with them (the fingerprint stack and the Debian packages it needs that the system image lacks):
#                 checked against its SHA256SUMS, which lists every one; no package the release's debs/ has, none
#                 twice, no path in two debs, no forbidden name in their files. Its file nohold (optional, in its
#                 SHA256SUMS) names those of them that are Debian's own, added because the system image lacks them:
#                 they go to /etc/vibeos/zip-nohold.list in payload.tar, and vibeos-device-setup holds none of them
#   FULL_OVERLAY  optional: appended to payload.tar. No path in it may be in payload.tar or in the device package
#                 (no diversions of the device package here), so the first boot's dpkg -i replaces nothing of it
#   FULL_SYSDIVERT, FULL_ROOTFS as above (vibeos-zip-divert and its list appended to payload.tar too)
# With FULL_ROOTFS (set it whenever there is an overlay) no overlay path may be a file of the system image's packages
# unless FULL_SYSDIVERT names it.
# FULL_ROOTFS is needed in any case, for the payload's directories: the installer's toybox tar gives a directory that
# is there already the archive's mode, where dpkg leaves it as it is. Each directory of the payload the system image
# has gets the image's mode (from the device package as published: the Xiaomi Pad 5's made /etc/systemd, /etc/udev,
# /usr/local and 26 more 775), and then no directory of payload.tar may be writable by group or others where the
# image's is not (dirs_ok). The POCO's payload.tar is the release's as it is: it is only checked.
set -eu
umask 022
DEV=${1:?s10e|s20|s5e|poco|nabu} OUT=${2:?OUT}
RI=${FULL_ROOTFS:?FULL_ROOTFS: the release's rootfs.img (the payload's directories take its modes)}
[ -s "$RI" ] || { echo "no $RI" >&2; exit 1; }
T=$(cd "$(dirname "$0")" && pwd)
[ ! -f "$T/local.conf" ] || . "$T/local.conf"
FORBID="gsm2sip waydroid ${FORBID_EXTRA:-}"
case $DEV in s10e) BP=uboot.img ;; s20) BP=boot.img ;; nabu) BP=boot_b.img ;; s5e|poco) BP= ;; *) echo "DEVICE: s10e, s20, s5e, poco or nabu" >&2; exit 1 ;; esac
# merge_ov: the FULL_OVERLAY trees into one, $W/ov (OV then names it)
merge_ov() {
	[ -n "$OV" ] || return 0
	mkdir "$W/ov"; : > "$W/ov-all.txt"
	for o in $OV; do
		[ -d "$o" ] || { echo "no $o" >&2; exit 1; }
		(cd "$o" && find . ! -type d) >> "$W/ov-all.txt"
		(cd "$o" && tar -cf - .) | (cd "$W/ov" && tar -xpf -)
	done
	if LC_ALL=C sort "$W/ov-all.txt" | uniq -d | grep .; then echo "overlay paths in more than one FULL_OVERLAY tree (above)" >&2; exit 1; fi
	chmod -R go-w "$W/ov"
	OV=$W/ov
}
# sysdivert DIR: each FULL_SYSDIVERT path's original from FULL_ROOTFS as DIR/etc/vibeos/zip-divert/PATH (its mode as
# there), "PATH /etc/vibeos/zip-divert/PATH" added to $W/divert.txt
sysdivert() {
	[ -n "${FULL_SYSDIVERT:-}${FULL_ROOTFS:-}" ] || return 0
	RI=${FULL_ROOTFS:?FULL_ROOTFS: rootfs.img of the release, for FULL_SYSDIVERT}
	DFS=$(command -v debugfs || echo /sbin/debugfs)
	"$DFS" -R "cat /var/lib/dpkg/status" "$RI" 2> /dev/null > "$W/status"
	mkdir "$W/info"; "$DFS" -R "rdump /var/lib/dpkg/info $W/info" "$RI" 2> /dev/null
	[ -s "$W/status" ] && [ -d "$W/info/info" ] || { echo "$RI: no dpkg status or info" >&2; exit 1; }
	# no overlay path a package of the system image owns but through FULL_SYSDIVERT: the payload's copy would be
	# taken for a changed file of that package (dpkg --verify), and the package's next upgrade would put its own back
	if [ -n "$OV" ]; then
		(cd "$OV" && find . ! -type d | sed 's|^\.||') > "$W/ovp.txt"
		(cd "$W/info/info" && awk 'NR == FNR { o[$0]; next } ($0 in o) { f = FILENAME; sub(/\.list$/, "", f); print $0, f }' "$W/ovp.txt" *.list) |
			while read -r p pk; do case " ${FULL_SYSDIVERT:-} " in *" $p "*) ;; *) echo "$p ($pk)" ;; esac; done > "$W/owned.txt"
		[ ! -s "$W/owned.txt" ] || { cat "$W/owned.txt" >&2; echo "overlay paths of the system image's packages, not in FULL_SYSDIVERT (above)" >&2; exit 1; }
		rm -f "$W/ovp.txt" "$W/owned.txt"
	fi
	for p in ${FULL_SYSDIVERT:-}; do
		[ -n "$OV" ] && [ -f "$OV$p" ] && [ ! -L "$OV$p" ] || { echo "FULL_SYSDIVERT: $p is not a plain file of the overlay" >&2; exit 1; }
		to=/etc/vibeos/zip-divert$p
		[ ! -e "$OV$to" ] && [ ! -e "$1$to" ] || { echo "FULL_SYSDIVERT: $to is there already" >&2; exit 1; }
		set -- "$1" $(cd "$W/info/info" && grep -lxF "$p" *.list)
		[ $# = 2 ] || { echo "FULL_SYSDIVERT: $p is not one package's in $RI" >&2; exit 1; }
		pk=${2%.list}; pk=${pk%%:*}
		# dpkg's md5 of it: a conffile's in the status, any other file's in the package's md5sums
		m=$(awk -v k="$pk" -v p="$p" '/^Package: / { q = ($2 == k) } q && $1 == p && NF == 2 { print $2 }' "$W/status")
		[ -n "$m" ] || m=$(awk -v p="${p#/}" '$2 == p { print $1 }' "$W/info/info/$pk.md5sums" 2> /dev/null)
		[ -n "$m" ] || { echo "FULL_SYSDIVERT: no md5 of $p for $pk" >&2; exit 1; }
		"$DFS" -R "cat $p" "$RI" 2> /dev/null > "$W/orig"
		[ "$(md5sum < "$W/orig" | cut -d' ' -f1)" = "$m" ] || { echo "FULL_SYSDIVERT: $p in $RI is not $pk's own copy" >&2; exit 1; }
		! cmp -s "$W/orig" "$OV$p" || { echo "FULL_SYSDIVERT: the overlay's $p is $pk's own" >&2; exit 1; }
		md=$("$DFS" -R "stat $p" "$RI" 2> /dev/null | sed -n 's/.*Mode: *0*\([0-7]\{3,4\}\) .*/\1/p')
		[ -n "$md" ] || { echo "FULL_SYSDIVERT: no mode of $p" >&2; exit 1; }
		install -D -m "$md" "$W/orig" "$1$to"
		echo "$p $to" >> "$W/divert.txt"
		echo "diverted from the system image's $pk (its copy kept as $to): $p"
	done
	LC_ALL=C sort -u -o "$W/divert.txt" "$W/divert.txt"
	rm -rf "${W:?}/info" "${W:?}/status" "${W:?}/orig"
}
# writable: the entries of the tar listing on stdin that group or others may write, as "MODE PATH"
writable() { awk '$1 !~ /^l/ && (substr($1, 6, 1) == "w" || substr($1, 9, 1) == "w") { print $1, $6 }' | LC_ALL=C sort; }
# modes_ok TAR ALLOWED: nothing in TAR writable by group or others but what ALLOWED (from writable) lists: the
# published package's own entries, as dpkg installs them anyway. The installer's toybox tar gives a directory that
# is there already the archive's mode: an overlay tree checked out 775 made the S10e's and S20's /, /etc and /usr
# 775 (the 0.1.8 zips of 2026-12-06)
modes_ok() {
	if tar -tvf "$1" | writable | LC_ALL=C comm -23 - "$2" | grep .; then
		echo "$1: entries writable by group or others (above)" >&2; exit 1
	fi
	[ ! -s "$2" ] || echo "writable by group or others, as the published package has them: $(wc -l < "$2") entries"
}
# image_dirs LIST: of the paths in LIST (one per line, from /), those the system image (RI) has as directories, as
# "MODE PATH", MODE in 4 octal digits (0755, 1777, 2755)
image_dirs() {
	sed 's/.*/stat "&"/' "$1" > "$W/idirs.cmd"
	"$(command -v debugfs || echo /sbin/debugfs)" -f "$W/idirs.cmd" "$RI" 2> /dev/null | awk '
		/^debugfs: stat "/ { p = substr($0, 16); sub(/"$/, "", p); next }
		p != "" && / Type: directory / && match($0, /Mode: +[0-7]+/) {
			m = substr($0, RSTART, RLENGTH); sub(/^Mode: +0*/, "", m); while (length(m) < 4) m = "0" m
			print m, p; p = "" }'
}
# image_modes DIR: each directory of the tree DIR the system image has gets the image's mode (setgid and sticky bits
# as there too: chmod with a leading 0 clears them on a directory)
image_modes() {
	(cd "$1" && find . -type d | sed -e 's|^\.||' -e 's|^$|/|') | LC_ALL=C sort > "$W/tdirs.txt"
	image_dirs "$W/tdirs.txt" > "$W/tdirs-image.txt"
	_n=0
	while read -r _m _p; do
		[ "$(stat -c %04a "$1$_p")" = "$_m" ] || { chmod "0$_m" "$1$_p"; _n=$((_n + 1)); }
	done < "$W/tdirs-image.txt"
	echo "directories the system image has: $(wc -l < "$W/tdirs-image.txt"), $_n of them given its mode"
}
# dirs_ok TAR: no directory of TAR writable by group or others where the system image's is not
dirs_ok() {
	tar -tvf "$1" | awk '$1 ~ /^d/ && (substr($1, 6, 1) == "w" || substr($1, 9, 1) == "w") {
		p = $6; sub(/^\./, "", p); sub(/\/$/, "", p); if (p == "") p = "/"; print p, $1 }' | LC_ALL=C sort > "$W/wdirs.txt"
	[ -s "$W/wdirs.txt" ] || return 0
	cut -d' ' -f1 "$W/wdirs.txt" > "$W/wdirs-p.txt"
	if image_dirs "$W/wdirs-p.txt" | awk 'NR == FNR { t[$1] = $2; next }
		{ g = substr($1, 3, 1); o = substr($1, 4, 1); pm = t[$2]
		  if ((substr(pm, 6, 1) == "w" && g !~ /[2367]/) || (substr(pm, 9, 1) == "w" && o !~ /[2367]/)) print pm, "(the image: " $1 ")", $2 }' \
		"$W/wdirs.txt" - | grep .; then
		echo "$1: directories writable by group or others where the system image's are not (above)" >&2; exit 1
	fi
}
# zip_divert DIR: vibeos-zip-divert, its unit and lists into DIR
zip_divert() {
	[ ! -s "$W/divert.txt" ] || install -D -m 644 "$W/divert.txt" "$1/etc/vibeos/zip-divert.list"
	[ ! -s "$W/remove.txt" ] || install -D -m 644 "$W/remove.txt" "$1/etc/vibeos/zip-remove.list"
	install -D -m 755 "$T/zip/full/vibeos-zip-divert" "$1/usr/local/sbin/vibeos-zip-divert"
	install -D -m 644 "$T/zip/full/vibeos-zip-divert.service" "$1/etc/systemd/system/vibeos-zip-divert.service"
	mkdir -p "$1/etc/systemd/system/vibeos-device-setup.service.wants"
	ln -s /etc/systemd/system/vibeos-zip-divert.service "$1/etc/systemd/system/vibeos-device-setup.service.wants/vibeos-zip-divert.service"
}
if [ $DEV = poco ]; then
	SRC=${FULL_SRC:?FULL_SRC: the POCO device folder of the release}
	OV=${FULL_OVERLAY:-}
	[ ! -e "$OUT" ] || { echo "$OUT exists" >&2; exit 1; }
	[ -s "$SRC/payload.tar" ] && [ -d "$SRC/debs" ] && [ -s "$SRC/SHA256SUMS" ] || { echo "$SRC: no payload.tar, debs/ or SHA256SUMS" >&2; exit 1; }
	for f in esp.img boot.img dtbo.img vbmeta.img oldrecovery.sum; do [ -s "$SRC/boot/$f" ] || { echo "no $SRC/boot/$f" >&2; exit 1; }; done
	set -- "$SRC"/debs/vibeos-device-poco_*_arm64.deb
	[ $# = 1 ] && [ -f "$1" ] || { echo "not one vibeos-device-poco in $SRC/debs" >&2; exit 1; }
	DEB=$1
	(cd "$SRC" && sha256sum --quiet -c SHA256SUMS) || { echo "$SRC does not match its SHA256SUMS" >&2; exit 1; }
	W=$(mktemp -d "${TMPDIR:-/tmp}/full-device.XXXXXX")
	trap 'st=$?; if [ $st = 0 ]; then rm -rf "${W:?}"; else echo "full-device.sh stopped: its work folder stays, $W" >&2; fi' EXIT	# (removed only after success)
	mkdir "$W/o"
	cp -r "$SRC/debs" "$SRC/boot" "$W/o/"; cp "$SRC/payload.tar" "$W/o/payload.tar"
	if [ -n "${FULL_ADD_DEBS:-}" ]; then
		AD=$FULL_ADD_DEBS
		(cd "$AD" && sha256sum --quiet -c SHA256SUMS) || { echo "$AD does not match its SHA256SUMS" >&2; exit 1; }
		set -- "$AD"/*.deb
		[ -f "$1" ] && [ $# = "$(grep -c '\.deb$' "$AD/SHA256SUMS")" ] || { echo "$AD: its .debs are not the ones its SHA256SUMS lists" >&2; exit 1; }
		for f in "$W"/o/debs/*.deb; do dpkg-deb -f "$f" Package; done | LC_ALL=C sort > "$W/relpk.txt"
		for f; do dpkg-deb -f "$f" Package; done | LC_ALL=C sort > "$W/addpk.txt"
		if LC_ALL=C comm -12 "$W/relpk.txt" "$W/addpk.txt" | grep . || uniq -d "$W/addpk.txt" | grep .; then
			echo "FULL_ADD_DEBS: packages the release's debs/ has already, or two of one (above)" >&2; exit 1
		fi
		for f; do dpkg-deb -c "$f"; done > "$W/addfiles.txt"
		if for w in $FORBID; do grep -i "$w" "$W/addfiles.txt"; done | grep .; then echo "forbidden names in FULL_ADD_DEBS (above)" >&2; exit 1; fi
		cp -n "$@" "$W/o/debs/"
		echo "debs/: $# added from FULL_ADD_DEBS: $(for f; do basename "$f"; done | tr '\n' ' ')"
		for f in "$W"/o/debs/*.deb; do dpkg-deb -c "$f" | awk '$1 !~ /^d/ { n = $6; sub(/^\./, "", n); print n }'; done | LC_ALL=C sort | uniq -d > "$W/shared.txt"
		[ ! -s "$W/shared.txt" ] || { echo "paths in more than one deb: $(head -n 3 "$W/shared.txt" | tr '\n' ' ')" >&2; exit 1; }
		if [ -e "$AD/nohold" ]; then
			grep -qx "[0-9a-f]\{64\}  nohold" "$AD/SHA256SUMS" || { echo "$AD/nohold is not in its SHA256SUMS" >&2; exit 1; }
			grep -v '^#' "$AD/nohold" | grep . | LC_ALL=C sort -u > "$W/nohold.txt"
			[ -s "$W/nohold.txt" ] || { echo "$AD/nohold names nothing" >&2; exit 1; }
			if LC_ALL=C comm -23 "$W/nohold.txt" "$W/addpk.txt" | grep .; then echo "$AD/nohold: not packages of FULL_ADD_DEBS (above)" >&2; exit 1; fi
			! tar -tf "$W/o/payload.tar" | grep -qx '\./etc/vibeos/zip-nohold\.list\|etc/vibeos/zip-nohold\.list' || { echo "payload.tar has a zip-nohold.list already" >&2; exit 1; }
			mkdir -p "$W/nh/etc/vibeos"
			{ echo "# vibeos-device-setup holds none of these: Debian's packages this one-zip added because the system image lacks them"
			  cat "$W/nohold.txt"; } > "$W/nh/etc/vibeos/zip-nohold.list"
			chmod 644 "$W/nh/etc/vibeos/zip-nohold.list"
			(cd "$W/nh" && tar --owner=0 --group=0 --numeric-owner -rf "$W/o/payload.tar" ./etc/vibeos/zip-nohold.list)
			echo "/etc/vibeos/zip-nohold.list appended to payload.tar (never held): $(tr '\n' ' ' < "$W/nohold.txt")"
		fi
	fi
	# the logo U-Boot shows at power-on: VibeOS's (Plymouth's own picture where it draws), not Debian's red swirl;
	# nothing else of u-boot.bin changes, packed again as mkrecovery.py made the release's boot.img
	mkdir "$W/logo"
	python3 -I "$T/poco/uboot-logo.py" "$W/o/boot/boot.img" "$T/splash/vibeos/poco/boot.png" "$W/logo/boot.img" \
		"${POCO_AVB:?POCO_AVB: the folder with avbtool.py}/avbtool.py"
	cp "$W/logo/boot.img" "$W/o/boot/boot.img"
	merge_ov
	tar -tf "$W/o/payload.tar" | sed -e 's|/$||' | LC_ALL=C sort -u > "$W/pl.txt"
	dpkg-deb --fsys-tarfile "$DEB" | tar -tf - | sed -e 's|/$||' | LC_ALL=C sort -u > "$W/deb.txt"
	if [ -n "$OV" ]; then
		(cd "$OV" && find . ! -type d | LC_ALL=C sort) > "$W/ov.txt"
		[ -s "$W/ov.txt" ] || { echo "$OV is empty" >&2; exit 1; }
		! grep -q "[^A-Za-z0-9_./+@:= -]" "$W/ov.txt" || { echo "an overlay path has odd characters" >&2; exit 1; }
		for t in $(cd "$OV" && ls -A); do
			case $t in etc|usr|var|opt|root) [ -d "$OV/$t" ] && [ ! -L "$OV/$t" ] || { echo "overlay: /$t is not a directory" >&2; exit 1; } ;;
			*) echo "overlay: /$t at the top (only etc usr var opt root)" >&2; exit 1 ;; esac
		done
		if LC_ALL=C comm -12 "$W/ov.txt" "$W/pl.txt" | grep . || LC_ALL=C comm -12 "$W/ov.txt" "$W/deb.txt" | grep .; then
			echo "overlay paths the payload or the package has already (above)" >&2; exit 1
		fi
		if for w in $FORBID; do grep -i "$w" "$W/ov.txt"; done | grep .; then echo "forbidden names in the overlay" >&2; exit 1; fi
		for u in $(ls /home); do
			! grep -rIlF -e "/home/$u/" -e "/media/$u/" "$OV" | grep . || { echo "this machine's /home/$u or /media/$u in the overlay" >&2; exit 1; }
		done
		(cd "$OV" && tar --owner=0 --group=0 --numeric-owner -rf "$W/o/payload.tar" $(cat "$W/ov.txt"))
		echo "overlay: $(wc -l < "$W/ov.txt") paths appended to payload.tar: $(tr '\n' ' ' < "$W/ov.txt")"
	fi
	: > "$W/divert.txt"; : > "$W/remove.txt"
	mkdir "$W/sd"
	sysdivert "$W/sd"
	if [ -s "$W/divert.txt" ]; then
		zip_divert "$W/sd"
		(cd "$W/sd" && find . ! -type d | LC_ALL=C sort) > "$W/sd.txt"
		if LC_ALL=C comm -12 "$W/sd.txt" "$W/pl.txt" | grep . || LC_ALL=C comm -12 "$W/sd.txt" "$W/deb.txt" | grep .; then
			echo "vibeos-zip-divert's paths the payload or the package has already (above)" >&2; exit 1
		fi
		(cd "$W/sd" && tar --owner=0 --group=0 --numeric-owner -rf "$W/o/payload.tar" $(cat "$W/sd.txt"))
		echo "appended to payload.tar: $(tr '\n' ' ' < "$W/sd.txt")"
	fi
	tar -tvf "$SRC/payload.tar" | writable > "$W/allowed.txt"
	modes_ok "$W/o/payload.tar" "$W/allowed.txt"
	dirs_ok "$W/o/payload.tar"
	mkdir -p "$OUT"
	mv "$W/o/debs" "$W/o/boot" "$W/o/payload.tar" "$OUT/"
	chmod -R a+rX "$OUT"
	(cd "$OUT" && find . -type f ! -name SHA256SUMS | sort | xargs sha256sum) > "$OUT/SHA256SUMS"
	echo "done: $OUT ($(du -sh "$OUT" | cut -f1)), payload $(tar -tf "$OUT/payload.tar" | grep -vc '/$') files"
	exit 0
fi
DEB=${FULL_DEB:?FULL_DEB: vibeos-device-$DEV .deb as the archive has it}
BOOTD=${FULL_BOOT:?FULL_BOOT: the boot pieces}
OV=${FULL_OVERLAY:-} RM=${FULL_REMOVE:-}
[ "$(dpkg-deb -f "$DEB" Package)" = vibeos-device-$DEV ] || { echo "$DEB is not vibeos-device-$DEV" >&2; exit 1; }
[ ! -e "$OUT" ] || { echo "$OUT exists" >&2; exit 1; }
if [ $DEV = s5e ]; then
	# the whole tablet's boot pieces: BOOT gets recovery.img's first 4 MiB (U-Boot), which must leave the recovery
	# partition's (72744960 bytes) last 512 KiB free, for the copy of the partition table
	BF="recovery.img uboot.img keepmisc"
	for f in $BF; do [ -s "$BOOTD/$f" ] || { echo "no $BOOTD/$f" >&2; exit 1; }; done
	[ "$(head -c 4194304 "$BOOTD/recovery.img" | sha256sum)" = "$(sha256sum < "$BOOTD/uboot.img")" ] ||
		{ echo "$BOOTD/uboot.img is not recovery.img's first 4 MiB" >&2; exit 1; }
	[ $(stat -c %s "$BOOTD/recovery.img") -le $((72744960 - 524288)) ] && [ $(($(stat -c %s "$BOOTD/recovery.img") % 4096)) = 0 ] ||
		{ echo "$BOOTD/recovery.img: not 4 KiB blocks that leave the recovery partition's last 512 KiB" >&2; exit 1; }
	DD=${FULL_DEBS:?FULL_DEBS: debs/ of the release device folder}
	cmp -s "$DEB" "$DD/$(basename "$DEB")" || { echo "FULL_DEBS: no copy of $(basename "$DEB") there" >&2; exit 1; }
elif [ $DEV = nabu ]; then
	# slot b's boot image, which must leave boot_b's (128 MiB) last 512 KiB free, for the copy of the partition table
	BF=$BP
	[ -s "$BOOTD/$BP" ] || { echo "no $BOOTD/$BP" >&2; exit 1; }
	[ $(stat -c %s "$BOOTD/$BP") -le $((134217728 - 524288)) ] && [ $(($(stat -c %s "$BOOTD/$BP") % 4096)) = 0 ] ||
		{ echo "$BOOTD/$BP: not 4 KiB blocks that leave boot_b's last 512 KiB" >&2; exit 1; }
	[ "$(head -c 8 "$BOOTD/$BP")" = ANDROID! ] || { echo "$BOOTD/$BP is no Android boot image" >&2; exit 1; }
	DD=${FULL_DEBS:?FULL_DEBS: debs/ of the release device folder}
	cmp -s "$DEB" "$DD/$(basename "$DEB")" || { echo "FULL_DEBS: no copy of $(basename "$DEB") there" >&2; exit 1; }
else
	BF="$BP s10e-logo"
	for f in "$BOOTD/$BP" "$BOOTD/s10e-logo" "$BOOTD/boot-logo/logo.jpg" "$BOOTD/boot-logo/svb_orange.jpg" "$BOOTD/boot-logo/booting_warning.jpg"; do
		[ -s "$f" ] || { echo "no $f" >&2; exit 1; }
	done
	if [ $DEV = s10e ]; then
		# the Galaxy S10 and S10+: the same zip, U-Boot in their own boot image headers (s10e/make-uboot-img.py),
		# both or neither
		n=0; for X in beyond1lte beyond2lte; do [ ! -e "$BOOTD/uboot-$X.img" ] || n=$((n + 1)); done
		[ $n = 0 ] || [ $n = 2 ] || { echo "$BOOTD: uboot-beyond1lte.img and uboot-beyond2lte.img, both or neither" >&2; exit 1; }
		if [ $n = 2 ]; then
			for X in beyond1lte beyond2lte; do
				[ "$(head -c 8 "$BOOTD/uboot-$X.img")" = ANDROID! ] && [ $(stat -c %s "$BOOTD/uboot-$X.img") = 4194304 ] ||
					{ echo "$BOOTD/uboot-$X.img: not a 4 MiB Android boot image" >&2; exit 1; }
			done
			BF="$BF uboot-beyond1lte.img uboot-beyond2lte.img"
		fi
	fi
fi
W=$(mktemp -d "${TMPDIR:-/tmp}/full-device.XXXXXX")
trap 'st=$?; if [ $st = 0 ]; then rm -rf "${W:?}"; else echo "full-device.sh stopped: its work folder stays, $W" >&2; fi' EXIT	# (removed only after success)
mkdir -p "$W/debs" "$W/boot" "$W/x"
cp "$DEB" "$W/debs/"
[ -z "${FULL_DEBS:-}" ] || cp "$FULL_DEBS"/*.deb "$W/debs/"
if [ -n "${GNSS_DEBS:-}" ]; then
	set -- "$GNSS_DEBS"/vibeos-gnss_*.deb; [ $# = 1 ] && [ -f "$1" ] || { echo "$GNSS_DEBS: not one vibeos-gnss" >&2; exit 1; }
	cp "$1" "$W/debs/"
	set -- "$GNSS_DEBS"/vibeos-gnss-box-${DEV}_*.deb; [ $# = 1 ] && [ -f "$1" ] || { echo "$GNSS_DEBS: not one vibeos-gnss-box-$DEV" >&2; exit 1; }
	cp "$1" "$W/debs/"
fi
for f in $BF; do cp "$BOOTD/$f" "$W/boot/"; done
if [ $DEV = s5e ]; then
	# the picture from power-on until Plymouth: VibeOS's logo (Plymouth's own picture of the panel) in U-Boot and in
	# the initramfs's first frame, not Debian's red swirl; nothing else of recovery.img changes
	python3 -I "$T/s5e/boot-logo.py" "$W/boot/recovery.img" "$T/splash/vibeos/s5e/boot.png" "$W/logo"
	cp "$W/logo/recovery.img" "$W/logo/uboot.img" "$W/boot/"
fi
if [ $DEV != s5e ] && [ $DEV != nabu ]; then
	mkdir "$W/boot/boot-logo"
	cp "$BOOTD"/boot-logo/logo.jpg "$BOOTD"/boot-logo/svb_orange.jpg "$BOOTD"/boot-logo/booting_warning.jpg "$W/boot/boot-logo/"
fi
# no path in two of the debs (dpkg -i of them all at once would stop)
for f in "$W"/debs/*.deb; do dpkg-deb -c "$f" | awk '$1 !~ /^d/ { n = $6; sub(/^\./, "", n); print n }'; done | LC_ALL=C sort | uniq -d > "$W/shared.txt"
[ ! -s "$W/shared.txt" ] || { echo "paths in more than one deb: $(head -n 3 "$W/shared.txt" | tr '\n' ' ')" >&2; exit 1; }
X=$W/x
dpkg-deb -x "$DEB" "$X"
dpkg-deb --fsys-tarfile "$DEB" | tar -tf - | sed -n -e '/\/$/d' -e 's|^\./|/|p' | LC_ALL=C sort > "$W/deb-files.txt"
: > "$W/divert.txt"; : > "$W/remove.txt"
for r in $RM; do
	grep -qxF "$r" "$W/deb-files.txt" || { echo "FULL_REMOVE: $r is not a file of $DEB" >&2; exit 1; }
	[ -f "$X$r" ] && [ ! -L "$X$r" ] || { echo "FULL_REMOVE: $r is not a plain file" >&2; exit 1; }
	rm -f "${X:?}$r"; echo "$r" >> "$W/remove.txt"
done
LC_ALL=C sort -u -o "$W/remove.txt" "$W/remove.txt"
merge_ov
if [ -n "$OV" ]; then
	(cd "$OV" && find . ! -type d | sed 's|^\.||' | LC_ALL=C sort) > "$W/ov-files.txt"
	! grep -q "[^A-Za-z0-9_./+@:= -]" "$W/ov-files.txt" || { echo "an overlay path has odd characters" >&2; exit 1; }
	for t in $(cd "$OV" && ls -A); do
		case $t in etc|usr|var|opt|root) [ -d "$OV/$t" ] && [ ! -L "$OV/$t" ] || { echo "overlay: /$t is not a directory" >&2; exit 1; } ;;
		*) echo "overlay: /$t at the top (only etc usr var opt root)" >&2; exit 1 ;; esac
	done
	LC_ALL=C comm -12 "$W/deb-files.txt" "$W/ov-files.txt" > "$W/divert.txt"
	(cd "$OV" && tar -cf - .) | (cd "$X" && tar -xpf -)
	LC_ALL=C comm -12 "$W/remove.txt" "$W/ov-files.txt" | grep . && { echo "FULL_REMOVE paths in the overlay" >&2; exit 1; }
	[ -s "$W/divert.txt" ] && echo "diverted (the overlay's copy kept over the package's): $(tr '\n' ' ' < "$W/divert.txt")"
	echo "overlay: $(wc -l < "$W/ov-files.txt") paths, $(($(wc -l < "$W/ov-files.txt") - $(wc -l < "$W/divert.txt"))) the package does not have"
fi
[ ! -s "$W/remove.txt" ] || echo "left out (diverted with a rename): $(tr '\n' ' ' < "$W/remove.txt")"
for d in ${FULL_DCONF:-}; do
	[ -d "$X/etc/dconf/db/$d.d" ] && [ ! -e "$X/etc/dconf/db/$d" ] || { echo "FULL_DCONF: no $d.d, or a database $d there already" >&2; exit 1; }
	! grep -qxF "/etc/dconf/db/$d" "$W/deb-files.txt" || { echo "FULL_DCONF: $DEB ships /etc/dconf/db/$d" >&2; exit 1; }
	dconf compile "$X/etc/dconf/db/$d" "$X/etc/dconf/db/$d.d" || { echo "FULL_DCONF: dconf compile $d failed" >&2; exit 1; }
	chmod 644 "$X/etc/dconf/db/$d"
	echo "dconf database $d compiled from $(ls "$X/etc/dconf/db/$d.d" | tr '\n' ' ')($(sha256sum < "$X/etc/dconf/db/$d" | cut -c1-16))"
done
sysdivert "$X"
if [ -s "$W/divert.txt" ] || [ -s "$W/remove.txt" ]; then
	zip_divert "$X"
fi
for t in $(cd "$X" && ls -A); do
	case $t in boot|etc|usr|var|opt|root) [ -d "$X/$t" ] && [ ! -L "$X/$t" ] || { echo "payload: /$t is not a directory" >&2; exit 1; } ;;
	*) echo "payload: /$t at the top" >&2; exit 1 ;; esac
done
# no forbidden names and no home paths of this machine, in the payload, the debs' contents or the boot pieces
if for w in $FORBID; do find "$X" "$W/boot" -iname "*$w*"; done | grep .; then echo "forbidden file names" >&2; exit 1; fi
for u in $(ls /home); do
	! grep -rIlF -e "/home/$u/" -e "/media/$u/" "$X" | grep . || { echo "this machine's /home/$u or /media/$u in these files" >&2; exit 1; }
done
image_modes "$X"
(cd "$X" && tar --owner=0 --group=0 --numeric-owner --sort=name -cf "$W/payload.tar" .)
dpkg-deb --fsys-tarfile "$DEB" | tar -tvf - | writable > "$W/allowed.txt"
modes_ok "$W/payload.tar" "$W/allowed.txt"
dirs_ok "$W/payload.tar"
mkdir -p "$OUT"
mv "$W/debs" "$W/payload.tar" "$W/boot" "$OUT/"
chmod -R a+rX "$OUT"
(cd "$OUT" && find . -type f ! -name SHA256SUMS | sort | xargs sha256sum) > "$OUT/SHA256SUMS"
echo "done: $OUT ($(du -sh "$OUT" | cut -f1)), payload $(tar -tf "$OUT/payload.tar" | grep -vc '/$') files"
