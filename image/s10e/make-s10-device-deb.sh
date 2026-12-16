#!/bin/sh
# make-s10-device-deb.sh BASE.deb MODS OUT.deb [VERSION]: the S10e's device package for the Galaxy S10 and S10+ too.
#
# BASE.deb  the archive's vibeos-device-s10e (0.1.8: kernels 7.2.15-s10e-3 in /boot/s10e and 7.2.15-s10e-2 as Image.prev)
# MODS      a folder with, for each kernel KVER the package carries, KVER/exynos9820-decon-kms.ko (DECON with the panel
#           size read from S-Boot's registers) and KVER/panel-samsung-s6e3ha9-beyond1.ko (the S10's and S10+'s panel),
#           built against that kernel (module vermagic and symbol CRCs must be its own: README.md, "The S10 and S10+")
# VERSION   default: the base's version plus "+s10x1" (a new revision of 0.1.8 for apt, higher than 0.1.8 and lower than
#           the next release's, which carries the same modules)
#
# What changes in the package: the S10e's DECON module (the one thing of the S10e's kernel that insisted on its panel's
# 1080x2280) and the S10/S10+ panel module, in place as modules_install put the others (kernel/..., compressed with
# zstd as the kernel's modules are) or, where the package has the S10e's display modules in updates/, there; modules.dep
# and the other depmod files again; the version; the file sums. Nothing else: the Images, the initramfs and the
# scripts are the base's byte for byte (the script checks).
set -eu
PATH=$PATH:/usr/sbin:/sbin
BASE=${1:?BASE.deb} MODS=${2:?MODS} OUT=${3:?OUT.deb}
[ ! -e "$OUT" ] || { echo "$OUT exists" >&2; exit 1; }
W=$(mktemp -d "${TMPDIR:-/tmp}/s10-device-deb.XXXXXX")
trap 'rm -rf "${W:?}"' EXIT
dpkg-deb -R "$BASE" "$W/pkg"
P=$W/pkg
[ "$(sed -n 's/^Package: //p' "$P/DEBIAN/control")" = vibeos-device-s10e ] || { echo "$BASE is not vibeos-device-s10e" >&2; exit 1; }
BV=$(sed -n 's/^Version: //p' "$P/DEBIAN/control")
VERSION=${4:-$BV+s10x1}
(cd "$P" && find . -path ./DEBIAN -prune -o -type f -print0 | sort -z | xargs -0 sha256sum) > "$W/before.sums"
n=0
for K in "$P"/usr/lib/modules/*/; do
	KVER=$(basename "$K")
	[ -f "$MODS/$KVER/exynos9820-decon-kms.ko" ] || continue
	for m in exynos9820-decon-kms panel-samsung-s6e3ha9-beyond1; do
		f=$MODS/$KVER/$m.ko
		[ "$(/usr/sbin/modinfo -F vermagic "$f" | cut -d' ' -f1)" = "$KVER" ] || { echo "$f: not for $KVER" >&2; exit 1; }
	done
	D=$K/kernel/drivers/gpu/drm
	if [ -f "$K/updates/exynos9820-decon-kms.ko" ]; then
		# this kernel's display modules are in updates/ (the display-stall fix v4 of 2026-11-28)
		install -m 644 "$MODS/$KVER/exynos9820-decon-kms.ko" "$K/updates/exynos9820-decon-kms.ko"
		install -m 644 "$MODS/$KVER/panel-samsung-s6e3ha9-beyond1.ko" "$K/updates/panel-samsung-s6e3ha9-beyond1.ko"
	else
		[ -f "$D/tiny/exynos9820-decon-kms.ko.zst" ] || { echo "no DECON module in $KVER" >&2; exit 1; }
		zstd -q -3 -f "$MODS/$KVER/exynos9820-decon-kms.ko" -o "$D/tiny/exynos9820-decon-kms.ko.zst"
		zstd -q -3 -f "$MODS/$KVER/panel-samsung-s6e3ha9-beyond1.ko" -o "$D/panel/panel-samsung-s6e3ha9-beyond1.ko.zst"
		chmod 644 "$D/tiny/exynos9820-decon-kms.ko.zst" "$D/panel/panel-samsung-s6e3ha9-beyond1.ko.zst"
	fi
	depmod -b "$P/usr" "$KVER"
	n=$((n + 1))
done
[ $n -gt 0 ] || { echo "no kernel of the package has modules in $MODS" >&2; exit 1; }
sed -i "s/^Version: .*/Version: $VERSION/" "$P/DEBIAN/control"
{ echo " The Galaxy S10 (beyond1lte) and S10+ (beyond2lte) run this package's kernel with its DECON module and the S6E3HA9"
  echo " panel module (test build: not booted on either phone when it was made)."; } >> "$P/DEBIAN/control"
# what changed is only what was meant to: modules, their depmod files and nothing else
(cd "$P" && find . -path ./DEBIAN -prune -o -type f -print0 | sort -z | xargs -0 sha256sum) > "$W/after.sums"
diff "$W/before.sums" "$W/after.sums" | sed -n 's/^[<>] [0-9a-f]*  //p' | sort -u | grep -v -e '/usr/lib/modules/' > "$W/other.txt" || :
[ ! -s "$W/other.txt" ] || { echo "files besides the modules changed:" >&2; cat "$W/other.txt" >&2; exit 1; }
(cd "$P" && find . -path ./DEBIAN -prune -o -type f -print0 | sort -z | xargs -0 md5sum | sed 's|  \./|  |') > "$P/DEBIAN/md5sums"
dpkg-deb --root-owner-group -Zxz -b "$P" "$OUT" > /dev/null
echo "$OUT: $(dpkg-deb -f "$OUT" Version), $(sha256sum < "$OUT" | cut -c1-16), $n kernels"
