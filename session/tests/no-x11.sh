#!/bin/sh
# The session's shells without X11: vibeos-shell starts GNOME Shell mobile where it is installed, else Debian's, with
# --no-x11 and the unit's arguments; both drop-ins start the shell that way and come after the image's 50-mobile.conf
# (systemd applies drop-ins in the order of their names), and the build and the package install them.
# $1: the session project's source directory, $2: its build directory.
set -u
src=$1 build=$2
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
fail=0
ok() { echo "ok: $*"; }
bad() { echo "FAIL: $*"; fail=1; }

# vibeos-shell, on stand-ins that print what they were started with
for s in mobile debian; do
	printf '#!/bin/sh\necho %s "$@"\n' "$s" > "$t/$s"
	chmod +x "$t/$s"
done
got=$(VIBEOS_SHELL_MOBILE="$t/mobile" VIBEOS_SHELL_DEBIAN="$t/debian" "$src/vibeos-shell" --mode=vibeos)
[ "$got" = "mobile --no-x11 --mode=vibeos" ] && ok "vibeos-shell: the mobile shell, without X11" ||
	bad "vibeos-shell with the mobile shell: '$got'"
got=$(VIBEOS_SHELL_MOBILE="$t/none" VIBEOS_SHELL_DEBIAN="$t/debian" "$src/vibeos-shell" --mode=vibeos)
[ "$got" = "debian --no-x11 --mode=vibeos" ] && ok "vibeos-shell: Debian's shell where there is no mobile one" ||
	bad "vibeos-shell without the mobile shell: '$got'"

# the drop-ins: ExecStart reset, then one start without X11; named after 50-mobile.conf
for unit in vibeos user; do
	d=systemd-user/org.gnome.Shell@$unit.service.d
	f=$src/$d/60-vibeos-no-x11.conf
	starts=$(grep '^ExecStart=' "$f" | tr '\n' '|')
	case $unit in
	vibeos) want='ExecStart=|ExecStart=/usr/libexec/vibeos-shell --mode=%i|' ;;
	user) want='ExecStart=|ExecStart=/usr/bin/gnome-shell --mode=%i --no-x11|' ;;
	esac
	[ "$starts" = "$want" ] && ok "$d: $(grep '^ExecStart=.' "$f")" || bad "$d: $starts"
	last=$(printf '%s\n' 50-mobile.conf 60-vibeos-no-x11.conf | LC_ALL=C sort | tail -1)
	[ "$last" = 60-vibeos-no-x11.conf ] || bad "60-vibeos-no-x11.conf does not sort after 50-mobile.conf"
	dest=/usr/lib/systemd/user/org.gnome.Shell@$unit.service.d/60-vibeos-no-x11.conf
	meson introspect --installed "$build" 2> /dev/null | grep -q "\"[^\"]*$dest\"" && ok "the build installs $dest" ||
		bad "the build does not install $dest"
	if [ -e "$src/../debian/vibeos-session.install" ]; then
		grep -qx "usr/lib/systemd/user/org.gnome.Shell@$unit.service.d" "$src/../debian/vibeos-session.install" &&
			ok "vibeos-session ships it" || bad "debian/vibeos-session.install does not list $d"
	fi
done
meson introspect --installed "$build" 2> /dev/null | grep -q '"[^"]*/usr/libexec/vibeos-shell"' &&
	ok "the build installs /usr/libexec/vibeos-shell" || bad "the build does not install /usr/libexec/vibeos-shell"
# the hand-install drop-in and the image's start the mobile shell without X11 too
for f in "$src/org.gnome.Shell@.service.d/50-mobile.conf" "$src/../image/kit/50-mobile.conf"; do
	[ -e "$f" ] || continue
	grep -qx 'ExecStart=/opt/gnome-mobile/bin/gnome-shell --mode=%i --no-x11' "$f" && ok "${f#$src/}: --no-x11" ||
		bad "${f#$src/}: not --no-x11"
done
exit $fail
