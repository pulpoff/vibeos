#!/bin/sh
# make-s10e-gnss-deb.sh BASE.deb SHUB.ko OUT.deb [VERSION]: the S10e's device package whose 7.2.15-s10e-3 has the
# sensor hub module with the GNSS engine as /dev/bcm4775-gnss, as 7.2.15-s10e-2's has had since 0.1.5.
#
# BASE.deb  the archive's vibeos-device-s10e 0.1.8+1 (kernels 7.2.15-s10e-3 #1 of 2026-12-01 in /boot/s10e, the
#           default, and 7.2.15-s10e-2 as Image.prev)
# SHUB.ko   bcm4775-shub.ko for 7.2.15-s10e-3: that kernel's hub driver (k-s10e s10e-3-017 at ba238b7b8d1a) with
#           linux-beyond0lte's bcm4775_shub commits "the GNSS engine as /dev/bcm4775-gnss" (0415ffa814f4 in k-s10e's
#           s10e-gnss, 78ced498d public) and "remove() disables the idle work, not only cancels it" (42ab43404), built in
#           k-s10e/build-s10e-3 (the build of the package's Image f91ead53: its config, Module.symvers and paths; the
#           package's own hub module comes out of that build byte for byte) and stripped as modules_install strips
#           (llvm-strip --strip-debug): 435ddda1. The same module ran on the S10e 12-10 to 12-16 and again from 12-17.
# VERSION   default 0.1.8+2
#
# 0.1.7+1 to 0.1.8+1 carry 7.2.15-s10e-3's own hub module (98881556), built without the GNSS commit: on that kernel,
# the default since 0.1.7+1, the S10e has no /dev/bcm4775-gnss, so vibeos-gnss-relay never starts and there is no GPS.
# What changes: that module, compressed as modules_install compresses it (zstd -q: the kernel's
# CONFIG_MODULE_COMPRESS_ZSTD; the package's own copy comes out of its build byte for byte that way), 7.2.15-s10e-3's
# depmod files, the version and the file sums. Nothing else: the Images, 7.2.15-s10e-2's modules, the scripts and the
# rest are the base's byte for byte, with the same modes and owners (the script checks).
set -eu
PATH=$PATH:/usr/sbin:/sbin
BASE=${1:?BASE.deb} SHUB=${2:?SHUB.ko} OUT=${3:?OUT.deb} VERSION=${4:-0.1.8+2}
KVER=7.2.15-s10e-3
[ ! -e "$OUT" ] || { echo "$OUT exists" >&2; exit 1; }
[ "$(sha256sum < "$SHUB" | cut -c1-16)" = 435ddda17ef9f304 ] || { echo "$SHUB: not the GNSS hub module for $KVER (435ddda1)" >&2; exit 1; }
[ "$(modinfo -F vermagic "$SHUB" | cut -d' ' -f1)" = $KVER ] || { echo "$SHUB: not for $KVER" >&2; exit 1; }
W=$(mktemp -d "${TMPDIR:-/tmp}/s10e-gnss-deb.XXXXXX")
trap 'rm -rf "${W:?}"' EXIT
P=$W/pkg
# in a user namespace as root, so that the tree keeps the base's modes (dpkg-deb -R as a user applies the umask)
unshare -r sh -eu -c '
BASE=$1 SHUB=$2 OUT=$3 VERSION=$4 KVER=$5 W=$6 P=$7
dpkg-deb -R "$BASE" "$P"
[ "$(sed -n "s/^Package: //p" "$P/DEBIAN/control")" = vibeos-device-s10e ] || { echo "$BASE is not vibeos-device-s10e" >&2; exit 1; }
(cd "$P" && find . -path ./DEBIAN -prune -o -type f -print0 | sort -z | xargs -0 sha256sum) > "$W/before.sums"
SH=$P/usr/lib/modules/$KVER/kernel/drivers/iio/common/bcm4775_shub/bcm4775-shub.ko.zst
[ -f "$SH" ] || { echo "no $KVER bcm4775-shub.ko.zst in $BASE" >&2; exit 1; }
[ "$(sha256sum < "$SH" | cut -c1-16)" = 98881556aa0c4d6f ] || { echo "$BASE: $KVER hub module is not its own (98881556)" >&2; exit 1; }
zstd -q -f "$SHUB" -o "$SH"
[ "$(sha256sum < "$SH" | cut -c1-16)" = 4c5085562249a634 ] || { echo "$SH: not the compressed GNSS hub module (4c508556)" >&2; exit 1; }
chmod 664 "$SH"	# as modules_install left the others in this package
depmod -b "$P/usr" $KVER
sed -i "s/^Version: .*/Version: $VERSION/" "$P/DEBIAN/control"
# what changed is only what was meant to: the hub module and the depmod files of this kernel
(cd "$P" && find . -path ./DEBIAN -prune -o -type f -print0 | sort -z | xargs -0 sha256sum) > "$W/after.sums"
diff "$W/before.sums" "$W/after.sums" | sed -n "s/^[<>] [0-9a-f]*  //p" | sort -u |
	grep -v -x -e "./usr/lib/modules/$KVER/kernel/drivers/iio/common/bcm4775_shub/bcm4775-shub.ko.zst" \
		-e "./usr/lib/modules/$KVER/modules\.[a-z.]*" > "$W/other.txt" || :
[ ! -s "$W/other.txt" ] || { echo "files besides the hub module and its depmod files changed:" >&2; cat "$W/other.txt" >&2; exit 1; }
(cd "$P" && find . -path ./DEBIAN -prune -o -type f -print0 | sort -z | xargs -0 md5sum | sed "s|  \./|  |") > "$P/DEBIAN/md5sums"
dpkg-deb --root-owner-group -Zxz -b "$P" "$OUT" > /dev/null
' sh "$BASE" "$SHUB" "$OUT" "$VERSION" "$KVER" "$W" "$P"
# the same paths, modes and owners as the base (sizes and times aside)
dpkg-deb -c "$BASE" | awk '{print $1, $2, $6}' > "$W/base.list"
dpkg-deb -c "$OUT" | awk '{print $1, $2, $6}' > "$W/out.list"
cmp -s "$W/base.list" "$W/out.list" || { echo "$OUT: paths, modes or owners differ from $BASE:" >&2; diff "$W/base.list" "$W/out.list" >&2; rm -f "$OUT"; exit 1; }
echo "$OUT: $(dpkg-deb -f "$OUT" Version), $(sha256sum < "$OUT" | cut -c1-16); $KVER bcm4775-shub.ko.zst 98881556 -> 4c508556"
