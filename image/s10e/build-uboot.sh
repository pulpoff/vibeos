#!/bin/sh
# build-uboot.sh TREE OUT [BUILD_EPOCH FIT_EPOCH]: U-Boot for the Galaxy S10e, S10 and S10+ (patches/u-boot-s10e) from
# TREE, chiffathefox/u-boot at dec4927b4ad5 with the patches applied (git am), into OUT/build; OUT/u-boot.bin is the
# result. TREE is not written to: the build is out of tree (O=), and the version suffix goes into a copy's place by
# KBUILD's .scmversion only when TREE has none (then it is created there, the one file written).
#
# The bytes depend on three things besides the sources, pinned here as the release builds had them:
#   - the version suffix: "-gdec4927b4ad5-dirty" (the release trees were a checkout of dec4927b4ad5 with changes);
#   - the build time in the banner ("U-Boot 2026.01-gdec4927b4ad5-dirty (Dec 10 2026 - 15:16:57 +0100)"):
#     BUILD_EPOCH, written in local time (TZ=Europe/Berlin) by a date in PATH that answers every +FORMAT call
#     with it;
#   - the time stamp of the FIT holding the three devicetrees (fit-dtb.blob): FIT_EPOCH, through mkimage's
#     SOURCE_DATE_EPOCH.
# The defaults are the 2026-12-10 build's (the S10e's uboot.img 6fc361a5, U-Boot f7465ab4): with patches 0001-0007,
# 0009 and 0010 this gives that U-Boot byte for byte (patches/u-boot-s10e/README.md). The 0.1.8 build's were
# 1794191327 and 1794191329.
set -eu
T=${1:?TREE} OUT=${2:?OUT}
BUILD_EPOCH=${3:-1796912217} FIT_EPOCH=${4:-1796912242}
[ -f "$T/configs/exynos9820_defconfig" ] && [ -f "$T/dts/upstream/src/arm64/exynos/exynos9820-beyond0lte.dts" ] ||
	{ echo "$T: not U-Boot with patches/u-boot-s10e applied" >&2; exit 1; }
[ ! -e "$OUT/build" ] || { echo "$OUT/build exists" >&2; exit 1; }
if [ -e "$T/.scmversion" ]; then
	[ "$(cat "$T/.scmversion")" = -gdec4927b4ad5-dirty ] || { echo "$T/.scmversion is not -gdec4927b4ad5-dirty" >&2; exit 1; }
else
	echo -gdec4927b4ad5-dirty > "$T/.scmversion"
fi
mkdir -p "$OUT/bin" "$OUT/build"
cat > "$OUT/bin/date" <<EOF
#!/bin/sh
# any call with a +FORMAT: the pinned build time, in local time
for a; do case \$a in +*) exec /usr/bin/date -d @$BUILD_EPOCH "\$a" ;; esac; done
exec /usr/bin/date "\$@"
EOF
chmod 755 "$OUT/bin/date"
M="make -C $T O=$OUT/build CC=aarch64-linux-gnu-gcc CROSS_COMPILE=aarch64-linux-gnu-"
(export PATH="$OUT/bin:$PATH" TZ=Europe/Berlin SOURCE_DATE_EPOCH=$FIT_EPOCH
 $M exynos9820_defconfig && $M -j"${JOBS:-6}") > "$OUT/build.log" 2>&1 || { tail -20 "$OUT/build.log" >&2; exit 1; }
cp "$OUT/build/u-boot.bin" "$OUT/u-boot.bin"
echo "$OUT/u-boot.bin: $(stat -c %s "$OUT/u-boot.bin") bytes, sha256 $(sha256sum < "$OUT/u-boot.bin" | cut -c1-16)," \
	"$(strings "$OUT/u-boot.bin" | grep -m1 '^U-Boot 20')"
