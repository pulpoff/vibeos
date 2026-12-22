#!/bin/sh
# build.sh: TDLib's JSON library (libtdjson.so) for VibeGram, at the version pinned in VERSION, for this desk
# (x86_64) and for the phones (arm64, cross-compiled here with clang and an arm64 Debian system as the sysroot).
#
#   build.sh [x86_64] [arm64]        both when none is named
#
# What it makes, in $WORK/out/ARCH/: libtdjson.so.VERSION, stripped, with its SONAME (libtdjson.so.VERSION);
# LICENSE_1_0.txt, TDLib's licence (Boost), which is installed beside it; and build-info.txt (the commit, the
# compiler, the libraries it links, its size). VibeGram installs it as
# /usr/lib/vibeos-vibegram/libtdjson.so.VERSION and loads it by that path (dlopen), so no other program sees it.
#
# The steps:
#   1. TDLib's source at TD_COMMIT (VERSION), cloned or fetched into $WORK/src; its CMakeLists.txt must say TD_VERSION.
#   2. x86_64: a Release build of the tdjson target with the desk's clang, against the desk's OpenSSL and zlib.
#   3. arm64: TDLib's generated sources made natively first (its prepare_cross_compiling target: the TL schema's C++,
#      the MIME tables), then the tdjson target cross-compiled (aarch64-linux-gnu.cmake), against the sysroot's
#      OpenSSL and zlib. Nothing is built under qemu.
#
# Heavy steps take the desk's build slot (flock $LOCK) for at most $CHUNK seconds at a time: ninja is stopped (SIGINT)
# when the time is up, the slot is let go for a moment and taken again, and ninja goes on where it stopped. At nice 19,
# ionice idle, $JOBS jobs (TDLib's largest files take 2-3 GB of memory each to compile).
#
# Environment: VIBEGRAM_TDLIB_WORK (the work tree, default /media/pulp/VibeDev/work/vibegram/tdlib),
# VIBEGRAM_SYSROOT (the arm64 system, only read: default the desk's arm64 sid chroot), VIBEGRAM_BUILD_LOCK,
# VIBEGRAM_BUILD_CHUNK (seconds, default 1140), VIBEGRAM_BUILD_JOBS (default 4).
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
. "$HERE/VERSION"
WORK=${VIBEGRAM_TDLIB_WORK:-/media/pulp/VibeDev/work/vibegram/tdlib}
SYSROOT=${VIBEGRAM_SYSROOT:-/media/pulp/VibeDev/chroots/arm64-gp-sid-20261124}
export VIBEGRAM_SYSROOT="$SYSROOT"   # for the toolchain file in CMake's test projects and its reruns
LOCK=${VIBEGRAM_BUILD_LOCK:-/media/pulp/VibeDev/tmp/desk-build-slot.lock}
CHUNK=${VIBEGRAM_BUILD_CHUNK:-1140}
JOBS=${VIBEGRAM_BUILD_JOBS:-4}
ARCHES=${*:-x86_64 arm64}
SRC=$WORK/src
mkdir -p "$WORK/out"

say () { echo "== $(date +%T) $*"; }

# 1. the source, at the pinned commit
if [ ! -d "$SRC/.git" ]; then
	say "cloning $TD_URL"
	git clone --quiet "$TD_URL" "$SRC"
fi
if [ "$(git -C "$SRC" rev-parse HEAD 2> /dev/null)" != "$TD_COMMIT" ]; then
	git -C "$SRC" cat-file -e "$TD_COMMIT^{commit}" 2> /dev/null || git -C "$SRC" fetch --quiet origin
	git -C "$SRC" checkout --quiet --detach "$TD_COMMIT"
fi
grep -q "^project(TDLib VERSION $TD_VERSION " "$SRC/CMakeLists.txt" ||
	{ echo "build.sh: $TD_COMMIT is not TDLib $TD_VERSION" >&2; exit 1; }
say "TDLib $TD_VERSION at $TD_COMMIT"

# ninja in the build slot, a chunk at a time: ninja DIR TARGET
slot_ninja () {
	while :; do
		rc=0
		flock "$LOCK" timeout -s INT -k 60 "$CHUNK" nice -n 19 ionice -c3 ninja -C "$1" -j "$JOBS" "$2" || rc=$?
		case $rc in
		0) return 0 ;;
		124) say "chunk over: the slot is let go for a moment"; sleep 20 ;;
		*) echo "build.sh: ninja failed in $1 ($rc)" >&2; return 1 ;;
		esac
	done
}

# the stripped library and what it is: finish ARCH BUILD_DIR STRIP READELF
finish () {
	out=$WORK/out/$1
	mkdir -p "$out"
	lib=$2/libtdjson.so.$TD_VERSION
	[ -f "$lib" ] || { echo "build.sh: no $lib" >&2; exit 1; }
	"$3" --strip-unneeded --remove-section=.comment --remove-section=.note -o "$out/libtdjson.so.$TD_VERSION" "$lib"
	# TDLib's licence (Boost 1.0) goes with the library
	cp "$SRC/LICENSE_1_0.txt" "$out/LICENSE_1_0.txt"
	{
		echo "TDLib $TD_VERSION, commit $TD_COMMIT, built $(date -u +%Y-%m-%dT%H:%MZ) for $1"
		echo "compiler: $(clang --version | head -1)"
		[ "$1" = arm64 ] && echo "sysroot: $SYSROOT"
		echo "soname: $("$4" -d "$out/libtdjson.so.$TD_VERSION" | sed -n 's/.*(SONAME).*\[\(.*\)\]/\1/p')"
		echo "needs: $("$4" -d "$out/libtdjson.so.$TD_VERSION" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p' | paste -sd' ' -)"
		echo "exports: $("$4" --dyn-syms -W "$out/libtdjson.so.$TD_VERSION" | awk '$7 != "UND" && $5 == "GLOBAL" && $4 == "FUNC" {print $8}' | sed 's/@.*//' | sort | paste -sd' ' -)"
		echo "size: $(stat -c %s "$out/libtdjson.so.$TD_VERSION") bytes stripped ($(stat -c %s "$lib") unstripped)"
		echo "sha256: $(sha256sum "$out/libtdjson.so.$TD_VERSION" | cut -d' ' -f1)"
	} > "$out/build-info.txt"
	cat "$out/build-info.txt"
}

COMMON="-G Ninja -DCMAKE_BUILD_TYPE=Release -DTD_ENABLE_LTO=OFF -DTD_INSTALL_STATIC_LIBRARIES=OFF
	-DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++"
# the work tree's path left out of what is built (TDLib's log lines name their source files: src/td/telegram/...,
# not this desk's folders); CMake takes them into its flags when a build folder is first configured, with the
# toolchain file's own
export CFLAGS="-ffile-prefix-map=$WORK/=" CXXFLAGS="-ffile-prefix-map=$WORK/="

for arch in $ARCHES; do
	case $arch in
	x86_64)
		B=$WORK/build-x86_64
		if [ ! -f "$B/build.ninja" ]; then
			say "x86_64: configuring"
			# shellcheck disable=SC2086
			cmake -S "$SRC" -B "$B" $COMMON > "$WORK/configure-x86_64.log" 2>&1 ||
				{ tail -30 "$WORK/configure-x86_64.log"; exit 1; }
		fi
		say "x86_64: building tdjson"
		slot_ninja "$B" tdjson
		finish x86_64 "$B" strip readelf
		;;
	arm64)
		[ -f "$SYSROOT/usr/include/openssl/ssl.h" ] || { echo "build.sh: no OpenSSL headers in $SYSROOT" >&2; exit 1; }
		G=$WORK/build-generate
		if [ ! -f "$G/build.ninja" ]; then
			say "arm64: configuring the native generators"
			# shellcheck disable=SC2086
			cmake -S "$SRC" -B "$G" $COMMON > "$WORK/configure-generate.log" 2>&1 ||
				{ tail -30 "$WORK/configure-generate.log"; exit 1; }
		fi
		say "arm64: generating TDLib's sources (natively)"
		slot_ninja "$G" prepare_cross_compiling
		B=$WORK/build-arm64
		if [ ! -f "$B/build.ninja" ]; then
			say "arm64: configuring the cross build"
			# shellcheck disable=SC2086
			cmake -S "$SRC" -B "$B" $COMMON -DCMAKE_TOOLCHAIN_FILE="$HERE/aarch64-linux-gnu.cmake" \
				-DVIBEGRAM_SYSROOT="$SYSROOT" > "$WORK/configure-arm64.log" 2>&1 ||
				{ tail -30 "$WORK/configure-arm64.log"; exit 1; }
		fi
		say "arm64: cross-compiling tdjson"
		slot_ninja "$B" tdjson
		finish arm64 "$B" llvm-strip-19 readelf
		;;
	*) echo "build.sh: no such architecture: $arch (x86_64, arm64)" >&2; exit 2 ;;
	esac
done
say "done"
