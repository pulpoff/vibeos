#!/bin/sh
# tmpfiles.d/vibeos-hugepages.conf: the build installs it into the package's tmpfiles.d, the package lists it, and
# systemd-tmpfiles, run on a made-up root, turns transparent huge pages off with it. $1: the session project's source
# directory, $2: its build directory. The last part is skipped without systemd-tmpfiles on this machine.
set -u
src=$1 build=$2
conf=tmpfiles.d/vibeos-hugepages.conf
dest=/usr/lib/tmpfiles.d/vibeos-hugepages.conf
fail=0
if meson introspect --installed "$build" 2> /dev/null | grep -q "\"[^\"]*$dest\""; then
	echo "ok: the build installs $dest"
else
	echo "FAIL: the build does not install $dest"; fail=1
fi
if grep -qx "${dest#/}" "$src/../debian/vibeos-session.install" 2> /dev/null; then
	echo "ok: vibeos-session ships it"
elif [ -e "$src/../debian/vibeos-session.install" ]; then
	echo "FAIL: debian/vibeos-session.install does not list ${dest#/}"; fail=1
fi
if command -v systemd-tmpfiles > /dev/null; then
	t=$(mktemp -d)
	trap 'rm -rf "$t"' EXIT
	mkdir -p "$t/sys/kernel/mm/transparent_hugepage"
	: > "$t/sys/kernel/mm/transparent_hugepage/enabled"
	systemd-tmpfiles --root="$t" --create "$src/$conf" > "$t/out" 2>&1
	got=$(cat "$t/sys/kernel/mm/transparent_hugepage/enabled")
	if [ "$got" = never ]; then
		echo "ok: systemd-tmpfiles writes never"
	else
		echo "FAIL: systemd-tmpfiles wrote '$got', not never"; sed 's/^/    /' "$t/out"; fail=1
	fi
else
	echo "skipped part: no systemd-tmpfiles here"
fi
exit $fail
