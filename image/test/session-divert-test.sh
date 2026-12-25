#!/bin/sh
# session-divert-test.sh CHROOT DEB [SHA256]: vibeos-session DEB installed over the state a 0.1.8 zip left, with dpkg,
# in an overlay over CHROOT (an arm64 Debian tree, qemu-user; its own files never change), as root. The 0.1.8 zips
# (image/full-device.sh with vibeos-zip-divert, the 0.1.8 system zip's image) put their own copy of the internal
# storage rule in place of vibeos-session's: a local diversion, no rename, to /etc/vibeos/zip-divert/PATH (where the
# package's rule stays) and, for the one-zips, the line "PATH TARGET" in /etc/vibeos/zip-divert.list. Here the old
# package is a vibeos-session 1:0.1.8 holding the rule alone, with 0.1.8's text; the zip's copy is the rule as the
# zips carried it (git: 0adbb397 and 6547c8da). Three phones:
#   one-zip   the diversion, the list (with another path's line too) and the zip's copy at PATH;
#   system    the diversion and the zip's copy, no list;
#   clean     neither (a phone installed from a 0.2.4 zip, or by hand).
# After DEB's install, on each: the active rule is DEB's own (and SHA256 when given: 9bfc3a4b... for 1:0.2.5's), no
# diversion of it, nothing at the divert target, the list without the rule's line but with the other, and dpkg --verify
# quiet about the rule; then DEB installed once more (a reinstall) changes none of that. Prints PASS or FAIL lines;
# exits 1 on any FAIL. vibeos-session's dependencies are not installed (--force-depends): only its files and its
# maintainer scripts are under test.
set -eu
[ "$(id -u)" = 0 ] || { echo "run as root" >&2; exit 2; }
# its mounts in a namespace of its own
[ -n "${SESSION_DIVERT_NS:-}" ] || SESSION_DIVERT_NS=1 exec unshare --mount --propagation private sh "$0" "$@"
CHROOT=$(realpath "${1:?CHROOT}"); DEB=$(realpath "${2:?DEB}"); WANT=${3:-}
here=$(cd "$(dirname "$0")" && pwd)
F=/usr/lib/udev/rules.d/90-vibeos-internal-storage.rules
KEPT=/etc/vibeos/zip-divert$F
OTHER=/etc/xdg/autostart/vibeos.Agent-login.desktop
t=$(mktemp -d "${TMPDIR:-/tmp}/session-divert-XXXXXX")
# (nothing removed through a mount left: the chroot's own files never)
trap 'if mountpoint -q "$t/m"; then umount -R "$t/m" || exit 1; fi; rm -rf --one-file-system "${t:?}"' EXIT

# the rule as 1:0.1.8 shipped it and as the zips carried it
git -C "$here" show 0adbb397:session/90-vibeos-internal-storage.rules > "$t/rule-018"
git -C "$here" show 6547c8da:session/90-vibeos-internal-storage.rules > "$t/rule-zip"
cp "$DEB" "$t/new.deb"
dpkg-deb --fsys-tarfile "$DEB" | tar -xO ".$F" > "$t/rule-deb"
[ -s "$t/rule-018" ] && [ -s "$t/rule-zip" ] && [ -s "$t/rule-deb" ]
! cmp -s "$t/rule-018" "$t/rule-deb" && ! cmp -s "$t/rule-zip" "$t/rule-deb"
# the old package: vibeos-session 1:0.1.8, the rule alone
mkdir -p "$t/old/DEBIAN" "$t/old${F%/*}"
cp "$t/rule-018" "$t/old$F"
printf 'Package: vibeos-session\nVersion: 1:0.1.8\nArchitecture: all\nMaintainer: test <test@localhost>\nDescription: the 0.1.8 session, its storage rule alone\n' > "$t/old/DEBIAN/control"
dpkg-deb --root-owner-group -b "$t/old" "$t/old.deb" > /dev/null

fails=0
check() {
	if [ "$2" = "$3" ]; then echo "PASS $1"; else echo "FAIL $1: \"$2\", wanted \"$3\""; fails=$((fails + 1)); fi
}

phone() {
	kind=$1
	rm -rf "$t/u" "$t/w"; mkdir -p "$t/u" "$t/w" "$t/m"
	mount -t overlay overlay -o lowerdir="$CHROOT",upperdir="$t/u",workdir="$t/w" "$t/m"
	mkdir -p "$t/m/t"; mount --bind "$t" "$t/m/t"
	mount -t proc proc "$t/m/proc"
	ch() { chroot "$t/m" env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin LC_ALL=C.UTF-8 "$@"; }
	ch dpkg -i /t/old.deb > "$t/$kind.log" 2>&1
	if [ "$kind" != clean ]; then
		# as vibeos-zip-divert and build-system.sh's SYSDIVERT do it
		ch dpkg-divert --local --no-rename --divert "$KEPT" --add "$F" >> "$t/$kind.log"
		mkdir -p "$t/m${KEPT%/*}"
		mv "$t/m$F" "$t/m$KEPT"
		cp "$t/rule-zip" "$t/m$F"
	fi
	if [ "$kind" = one-zip ]; then
		printf '%s %s\n%s %s\n' "$OTHER" "/etc/vibeos/zip-divert$OTHER" "$F" "$KEPT" > "$t/m/etc/vibeos/zip-divert.list"
	fi
	for round in install reinstall; do
		ch dpkg -i --force-depends /t/new.deb >> "$t/$kind.log" 2>&1 ||
			{ echo "FAIL $kind $round: dpkg -i failed:"; tail -n 5 "$t/$kind.log"; fails=$((fails + 1)); }
		active=$(sha256sum < "$t/m$F" | cut -d' ' -f1)
		check "$kind $round: the active rule is the package's" "$active" "$(sha256sum < "$t/rule-deb" | cut -d' ' -f1)"
		[ -z "$WANT" ] || check "$kind $round: the active rule's sha256" "$active" "$WANT"
		check "$kind $round: no diversion of the rule" "$(ch dpkg-divert --list "$F")" ""
		check "$kind $round: nothing at the divert target" "$([ -e "$t/m$KEPT" ] && echo there || true)" ""
		check "$kind $round: dpkg --verify quiet about the rule" \
			"$(ch dpkg --verify vibeos-session 2>&1 | python3 -I "$here/../dpkg-slim.py" verify "$t/m" | grep -F "$F" || true)" ""
		if [ "$kind" = one-zip ]; then
			check "$kind $round: the list without the rule's line, with the other" \
				"$(cat "$t/m/etc/vibeos/zip-divert.list")" "$OTHER /etc/vibeos/zip-divert$OTHER"
		else
			check "$kind $round: no list made" "$([ -e "$t/m/etc/vibeos/zip-divert.list" ] && echo made || true)" ""
		fi
	done
	umount -R "$t/m"
}

for kind in one-zip system clean; do
	phone "$kind"
done
[ "$fails" = 0 ] && echo "session-divert-test: all passed" || { echo "session-divert-test: $fails failed"; exit 1; }
