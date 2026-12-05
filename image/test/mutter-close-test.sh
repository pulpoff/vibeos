#!/bin/sh
# mutter-close-test.sh: patches/mutter applies to mutter-mobile 51.1.mobile.22 and to Debian's mutter 51.0-3, and
# with 0009 the size-changed handler 0005 adds does nothing once the window actor is destroyed. Without 0009 it asked
# the window for its display while the window actor was torn down, after meta_window_actor_dispose() had dropped the
# window, and GNOME Shell crashed when an app closed its window. The checks first run with 0001-0008 and must fail
# there, so they see the bug. mutter-mobile comes from GNOME's GitLab at the tag's commit, Debian's source from
# snapshot.debian.org checked against the .dsc's sha256, both into $MUTTER_SRC_CACHE (default
# ~/.cache/vibeos-test/mutter-51).
# Needs sh, git, curl, tar (xz), patch, awk, grep and sha256sum; writes only the cache and a temporary directory.
set -u
T=$(cd "$(dirname "$0")/../.." && pwd)
P=$T/patches/mutter
C=${MUTTER_SRC_CACHE:-${XDG_CACHE_HOME:-$HOME/.cache}/vibeos-test/mutter-51}
TAG=51.1.mobile.22 COMMIT=7e7b25f68c7719ebf3b651808824e0c8bd33020d
DSC=mutter_51.0-3.dsc DSC_SHA256=c8277b85d7cd80f11c9c47fe804573a248fb5e60e7dd888f37a31d5b9ad22759
FIX=0009-window-actor-wayland-don-t-sync-a-window-actor-that-is-torn-down.patch
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
FAILS=0
mkdir -p "$C"

# the sources: mutter-mobile at the tag, and Debian's 51.0-3
M=$C/mutter-mobile-$TAG
if [ ! -d "$M/.git" ]; then
	rm -rf "$M" && git init -q "$M" &&
		git -C "$M" fetch -q --depth 1 https://gitlab.gnome.org/World/MobileShell/mutter-mobile.git "refs/tags/$TAG" &&
		git -C "$M" -c advice.detachedHead=false checkout -q FETCH_HEAD || { rm -rf "$M"; echo "FAIL: cannot fetch mutter-mobile $TAG"; exit 1; }
fi
[ "$(git -C "$M" rev-parse HEAD)" = "$COMMIT" ] || { echo "FAIL: $M is not mutter-mobile $TAG ($COMMIT)"; exit 1; }
# get NAME SHA1: the file as snapshot.debian.org stores it, by its sha1
get() {
	[ -s "$C/$1" ] && return
	curl -fsSL -o "$C/$1.part" "https://snapshot.debian.org/file/$2" && mv "$C/$1.part" "$C/$1" ||
		{ echo "FAIL: cannot download $1"; exit 1; }
}
get $DSC 230f91e75db4b514ccca261b72be40f57b127db7
get mutter_51.0.orig.tar.xz 0c7ebe54ff46c32d996552aebf910d1dca2ed9a3
get mutter_51.0-3.debian.tar.xz 0794eb4c3f763fe0de8a436c0bff89f3748a928d
echo "$DSC_SHA256  $C/$DSC" | sha256sum -c --quiet - || { echo "FAIL: $DSC is not the pinned one"; exit 1; }
awk '/^Checksums-Sha256:/ { s = 1; next } /^[^ ]/ { s = 0 } s { print $1 "  " C "/" $3 }' C="$C" "$C/$DSC" |
	sha256sum -c --quiet - || { echo "FAIL: the source tarballs do not match $DSC"; exit 1; }

[ "$(LC_ALL=C ls "$P" | grep '\.patch$')" = "$(cat "$P/series")" ] && echo "ok: series lists the patch files in order" ||
	{ echo "FAIL: series and the patch files differ"; FAILS=$((FAILS + 1)); }
[ "$(tail -1 "$P/series")" = "$FIX" ] || { echo "FAIL: $FIX is not the last patch"; exit 1; }

# unpack NAME DIR: mutter-mobile or Debian's 51.0-3 with Debian's own patches, into DIR
unpack() {
	mkdir "$2"
	case $1 in
	mobile) git -C "$M" archive HEAD | tar -C "$2" -x ;;
	debian) tar -C "$2" --strip-components=1 -xJf "$C/mutter_51.0.orig.tar.xz" &&
		tar -C "$2" -xJf "$C/mutter_51.0-3.debian.tar.xz" &&
		grep -v '^[[:space:]]*\(#\|$\)' "$2/debian/patches/series" | while read -r p; do
			patch -d "$2" -s -N -p1 --no-backup-if-mismatch < "$2/debian/patches/$p" || exit 1
		done ;;
	esac || { echo "FAIL: cannot unpack $1"; exit 1; }
}
# apply DIR PATCH...: the patches from patches/mutter, in this order
apply() {
	d=$1; shift
	for p; do patch -d "$d" -s -N -p1 --no-backup-if-mismatch < "$P/$p" || { echo "  FAIL: $p does not apply"; return 1; }; done
}
# body FILE FUNCTION: the lines of FUNCTION's definition in FILE
body() { awk -v f="$2" '$0 ~ "^" f " \\(" { s = 1 } s { print } s && /^}/ { exit }' "$1"; }
# order TEXT A B...: TEXT has a line with A, after it one with B, and so on (fixed strings)
order() {
	t=$1; shift; n=0
	for s; do
		k=$(printf '%s\n' "$t" | awk -v n="$n" -v s="$s" 'NR > n && index($0, s) { print NR; exit }')
		[ -n "$k" ] || return 1; n=$k
	done
}
# the window actor's dispose marks it destroyed before it drops the window and before its children (the surface
# actors) are disposed; that is what makes is_destroyed() the right guard
premise() {
	d=$(body "$S/src/compositor/meta-window-actor.c" meta_window_actor_dispose)
	order "$d" 'priv->disposed = TRUE;' 'g_clear_object (&priv->window);' '->dispose (object);' &&
		body "$S/src/compositor/meta-window-actor.c" meta_window_actor_is_destroyed | grep -q 'return priv->disposed ||'
}
# the handler reaches the window: it adds a later through get_laters(), which asks the window for its display
reaches() {
	body "$W_" surface_size_changed | grep -q 'get_laters (self)' &&
		body "$W_" get_laters | grep -q 'meta_window_get_display (window)'
}
# the handler returns before get_laters() once the window actor is destroyed
guarded() {
	h=$(body "$W_" surface_size_changed)
	order "$h" 'if (meta_window_actor_is_destroyed (META_WINDOW_ACTOR (self)))' 'return;' 'get_laters (self)'
}
check() { l=$1; shift; if "$@"; then echo "  ok: $l"; else echo "  FAIL: $l"; FAILS=$((FAILS + 1)); fi; }

for src in mobile debian; do
	case $src in mobile) name="mutter-mobile $TAG" ;; debian) name="Debian's mutter 51.0-3" ;; esac
	echo "$name:"
	S=$W/$src; W_=$S/src/compositor/meta-window-actor-wayland.c
	unpack $src "$S"
	check "meta_window_actor_dispose() marks the actor destroyed, then drops the window, then disposes the children" premise
	apply "$S" $(grep -v -x -F "$FIX" "$P/series") || { FAILS=$((FAILS + 1)); continue; }
	echo "  ok: 0001-0008 apply"
	check "0005's size-changed handler asks the window for its display" reaches
	! guarded && echo "  ok: without 0009 it does so after the window is gone too" ||
		{ echo "  FAIL: 0001-0008 already guard the handler"; FAILS=$((FAILS + 1)); }
	apply "$S" "$FIX" || { FAILS=$((FAILS + 1)); continue; }
	echo "  ok: 0009 applies on top"
	check "with 0009 the handler returns before that once the window actor is destroyed" guarded
done
[ $FAILS = 0 ] && echo "all ok" || { echo "$FAILS failed"; exit 1; }
