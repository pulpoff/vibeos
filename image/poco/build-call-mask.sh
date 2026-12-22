#!/bin/sh
# image/poco/build-call-mask.sh OUTDIR: the POCO's call uplink capture with voice masking (surya-call-mask.c) built
# for arm64 in the build chroot (BUILD_CHROOT, made by build-chroot.sh: Debian sid; qemu-user on an amd64 machine;
# ALSA's headers come with mutter's build dependencies), as OUTDIR/surya-call-mask, and OUTDIR/surya-call-mask.txt
# with its sha256. Run as root (the chroot's mounts go in a private mount namespace).
set -eu
OUTD=${1:?OUTDIR}
T=$(cd "$(dirname "$0")" && pwd)
[ ! -f "$T/../local.conf" ] || . "$T/../local.conf"
O=${VIBEOS_OUT:-}
CHROOT=${BUILD_CHROOT:-$O/work/build-chroot}
[ "$(id -u)" = 0 ] || { echo "run as root (sudo)" >&2; exit 1; }
[ -x "$CHROOT/usr/bin/cc" ] && [ -f "$CHROOT/usr/include/alsa/asoundlib.h" ] ||
	{ echo "$CHROOT: no cc or ALSA headers (BUILD_CHROOT, build-chroot.sh; libasound2-dev)" >&2; exit 1; }
[ -n "${VIBEOS_BUILD_NS:-}" ] || exec env VIBEOS_BUILD_NS=1 unshare -m --propagation private sh "$0" "$@"
mkdir -p "$OUTD"
B=$(mktemp -d "$CHROOT/tmp/call-mask.XXXXXX") || exit 1
trap 'rm -rf "${B:?}"' EXIT
cp "$T/surya-call-mask.c" "$B/"
mount -t proc proc "$CHROOT/proc"; mount --bind /dev "$CHROOT/dev"
chroot "$CHROOT" /usr/bin/env -i PATH=/usr/bin:/bin LC_ALL=C.UTF-8 sh -c "cd /tmp/${B##*/} &&
	cc -std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter surya-call-mask.c -o surya-call-mask -lasound -lm -lpthread &&
	strip surya-call-mask"
[ "$(od -An -tx1 -j18 -N2 "$B/surya-call-mask" | tr -d ' ')" = b700 ] || { echo "surya-call-mask: not an arm64 binary" >&2; exit 1; }
install -m 755 "$B/surya-call-mask" "$OUTD/surya-call-mask"
(cd "$OUTD" && sha256sum surya-call-mask) > "$OUTD/surya-call-mask.txt"
cat "$OUTD/surya-call-mask.txt"
