#!/bin/sh
# machine-info-upgrade-test.sh: a device package's /etc/machine-info over an upgrade (machine-info/keep.preinst and
# keep.postinst, in the maintainer scripts as build-device.sh puts them), run by the real dpkg in a made-up root (in a
# user namespace: no root needed). The Galaxy Tab S5e's packages up to 0.1.8 shipped /etc/machine-info as a package
# file, which their first setup then overwrote with the handset one; the upgrade to one without it must keep the file
# (a device name the user gave in it too) and give it the package's CHASSIS, tablet; a package that never shipped it
# (the Xiaomi Pad 5's) only has its CHASSIS changed; a missing file is the package's; a reinstall changes nothing.
# Needs dpkg, dpkg-deb and unshare.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
mi=$here/../machine-info
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
export PATH="$PATH:/usr/sbin:/sbin"
PKG=vibeos-device-test
fail=0
HANDSET=$(printf 'PRETTY_HOSTNAME="Galaxy Tab S5e"\nCHASSIS=handset\nHARDWARE_VENDOR=Samsung\nHARDWARE_MODEL="Galaxy Tab S5e"')
TABLET=$(printf 'PRETTY_HOSTNAME="Galaxy Tab S5e"\nCHASSIS=tablet\nHARDWARE_VENDOR=Samsung\nHARDWARE_MODEL="Galaxy Tab S5e"')
STAGE=$(printf 'PRETTY_HOSTNAME="Galaxy Tab S5e"\nCHASSIS=tablet\nHARDWARE_VENDOR=Samsung\nHARDWARE_MODEL="Galaxy Tab S5e (SM-T720)"')

# pkg NAME VERSION KIND: old-s5e (0.1.8's: /etc/machine-info a package file, the stage's, and the handset one in
# /usr/share), old-plain (the handset one in /usr/share only, as the Pad 5's 0.1.8+1), new (the tablet one in /usr/share
# only, and the maintainer scripts with machine-info's parts). The old ones' scripts do nothing: the first setup's copy
# (the postinst's hostname block, which reads the real /etc) is done by the test where it matters.
pkg() {
	d=$t/build-$1; mkdir -p "$d/DEBIAN" "$d/usr/share/vibeos-device"
	case $3 in
	old-s5e) printf '%s\n' "$STAGE" | install -D -m 644 /dev/stdin "$d/etc/machine-info"
	         printf '%s\n' "$HANDSET" > "$d/usr/share/vibeos-device/machine-info" ;;
	old-plain) printf '%s\n' "$HANDSET" > "$d/usr/share/vibeos-device/machine-info" ;;
	new) printf '%s\n' "$TABLET" > "$d/usr/share/vibeos-device/machine-info"
	     { printf '#!/bin/sh\nset -e\nif [ "$1" = install ] || [ "$1" = upgrade ]; then\n\t:\nfi\n'
	       sed "s/@PACKAGE@/$PKG/g" "$mi/keep.preinst"; printf 'exit 0\n'; } > "$d/DEBIAN/preinst"
	     { printf '#!/bin/sh\nset -e\nif [ "$1" = configure ]; then\n'; cat "$mi/keep.postinst"
	       printf 'fi\nexit 0\n'; } > "$d/DEBIAN/postinst"
	     chmod 755 "$d/DEBIAN/preinst" "$d/DEBIAN/postinst"
	     sh -n "$d/DEBIAN/preinst"; sh -n "$d/DEBIAN/postinst" ;;
	esac
	printf 'Package: %s\nVersion: %s\nArchitecture: all\nMaintainer: test <test@example.org>\nDescription: test\n' \
		$PKG "$2" > "$d/DEBIAN/control"
	dpkg-deb --root-owner-group -Zgzip -b "$d" "$t/$1.deb" > /dev/null
}
pkg s5e 0.1.8 old-s5e
pkg plain 0.1.8+1 old-plain
pkg new 0.1.8+2 new
R=$t/root
# (an /etc/hostname as on a phone: the old packages own /etc too, and dpkg would remove an empty one)
fresh() { rm -rf "$R"; mkdir -p "$R/var/lib/dpkg/info" "$R/var/lib/dpkg/updates" "$R/etc"; : > "$R/var/lib/dpkg/status"; echo gts4lv > "$R/etc/hostname"; }
dp() { unshare -r dpkg --root="$R" --force-script-chrootless --log=/dev/null -i "$t/$1.deb" > "$t/dpkg.log" 2>&1 ||
	{ echo "FAIL: dpkg -i $1:"; sed 's/^/    /' "$t/dpkg.log"; fail=1; }; }
setup() { cp "$R/usr/share/vibeos-device/machine-info" "$R/etc/machine-info"; }	# the first boot's copy
conf() { cat "$R/etc/machine-info" 2>/dev/null || echo "(no /etc/machine-info)"; }
ok() { if [ "$2" = yes ]; then echo "ok: $1"; else echo "FAIL: $1"; echo "    /etc/machine-info: $(conf | tr '\n' '|')"; fail=1; fi; }
is() { [ "$(conf)" = "$1" ] && echo yes || echo no; }
clean() { [ ! -e "$R/etc/machine-info.vibeos-kept" ] && ! grep -qx /etc/machine-info "$R/var/lib/dpkg/info/$PKG.list" && echo yes || echo no; }

fresh; dp new
ok "a fresh install: the package's (tablet)" "$(is "$TABLET")"

fresh; dp s5e; setup; dp new
ok "the S5e's 0.1.8 as set up, upgraded: kept, CHASSIS=tablet" "$(is "$TABLET")"
ok "  no longer the package's file, nothing left behind" "$(clean)"

OWN=$(printf 'PRETTY_HOSTNAME="Anna'"'"'s tablet"\nCHASSIS=handset\nHARDWARE_VENDOR=Samsung\nHARDWARE_MODEL="Galaxy Tab S5e"\nLOCATION=kitchen')
OWNT=$(printf 'PRETTY_HOSTNAME="Anna'"'"'s tablet"\nCHASSIS=tablet\nHARDWARE_VENDOR=Samsung\nHARDWARE_MODEL="Galaxy Tab S5e"\nLOCATION=kitchen')
fresh; dp s5e; printf '%s\n' "$OWN" > "$R/etc/machine-info"; dp new
ok "the S5e's 0.1.8 with the user's device name, upgraded: the name kept, CHASSIS=tablet" "$(is "$OWNT")"
ok "  nothing left behind" "$(clean)"

fresh; dp s5e; dp new
ok "the S5e's 0.1.8 never set up (the stage's file), upgraded: kept, CHASSIS=tablet" "$(is "$STAGE")"

fresh; dp s5e; rm "$R/etc/machine-info"; dp new
ok "the S5e's 0.1.8 with the file gone, upgraded: the package's" "$(is "$TABLET")"
ok "  nothing left behind" "$(clean)"

fresh; dp plain; setup; dp new
ok "the Pad 5's kind (no /etc/machine-info in the package), upgraded: CHASSIS=tablet" "$(is "$TABLET")"

fresh; dp plain; printf 'PRETTY_HOSTNAME=Pad\n' > "$R/etc/machine-info"; dp new
ok "a machine-info without a CHASSIS line: one added" "$(is "$(printf 'PRETTY_HOSTNAME=Pad\nCHASSIS=tablet')")"

fresh; dp new; printf '%s\n' "$OWNT" > "$R/etc/machine-info"; dp new
ok "a reinstall: the file as it was" "$(is "$OWNT")"
ok "  nothing left behind" "$(clean)"
exit $fail
