#!/bin/sh
# shade-material-shell.sh SOURCE_DIR [SHELL [SHOTS]]: the Material top shade in a whole VibeOS shell
# (shade-material-shell.js): the extension started in the vibeos session mode, as on a phone, in a headless shell of the
# test's own on a virtual 1080x2280 monitor at 3 px to a dp. SHELL: the VibeOS shell's gnome-shell (default gnome-shell
# on the PATH; on a VibeOS phone or in an arm64 chroot /opt/gnome-mobile/bin/gnome-shell with
# GSETTINGS_SCHEMA_DIR=/opt/gnome-mobile/share/glib-2.0/schemas). SHOTS: a directory the screenshots are kept in.
#
# Not run by meson: it starts a whole shell (minutes in an emulated one), and needs dbus-daemon. Everything it runs is
# its own: a session bus and a stand-in system bus, the runtime directory, HOME and XDG directories in a temporary
# directory, settings in memory. It never touches a session that is running.
set -eu
src=$(cd "$1" && pwd)
shell=${2:-gnome-shell}
shots=${3:-}
here=$(cd "$(dirname "$0")" && pwd)
t=$(mktemp -d)
bus=
trap 'set +e; [ -z "$bus" ] || kill "$bus" 2>/dev/null; rm -rf "${t:?}"' EXIT
mkdir "$t/schemas" "$t/home" "$t/data" "$t/config" "$t/cache" "$t/shots" "$t/share" "$t/share/gnome-shell" \
	"$t/share/gnome-shell/modes" "$t/share/gnome-shell/extensions"
mkdir -m 700 "$t/run"
ext=$t/share/gnome-shell/extensions/shell@vibeos
cp -a "$src" "$ext"
cp "$src/../session/gdm/vibeos.json" "$t/share/gnome-shell/modes/"
cp "$here/shade-material-shell.js" "$t/"
cp "$src/../vibeos-launcher/data/vibeos.Shell.gschema.xml" "$t/schemas/"
glib-compile-schemas "$t/schemas"
# the start cover's deadline and exit past the test's end (a whole start takes minutes in an emulated shell)
sed -i -E 's/^(export const (LOCK_DEADLINE_S|EXIT_AFTER_S) = ).*;$/\1900;/' "$ext/startcover.js"
[ "$(grep -cE '^export const (LOCK_DEADLINE_S|EXIT_AFTER_S) = 900;$' "$ext/startcover.js")" = 2 ] ||
	{ echo "shade-material-shell: the start cover's times not set" >&2; exit 1; }

dbus-daemon --session --address="unix:path=$t/run/system_bus" --nofork --nopidfile >/dev/null 2>&1 &
bus=$!
sleep 0.5
env -i PATH=/usr/bin:/bin HOME="$t/home" XDG_RUNTIME_DIR="$t/run" XDG_DATA_HOME="$t/data" \
	XDG_CONFIG_HOME="$t/config" XDG_CACHE_HOME="$t/cache" XDG_STATE_HOME="$t/home/.local/state" \
	XDG_DATA_DIRS="$t/share:/usr/local/share:/usr/share" \
	GSETTINGS_BACKEND=memory GSETTINGS_SCHEMA_DIR="$t/schemas${GSETTINGS_SCHEMA_DIR:+:$GSETTINGS_SCHEMA_DIR}" \
	${GI_TYPELIB_PATH:+GI_TYPELIB_PATH="$GI_TYPELIB_PATH"} ${LD_LIBRARY_PATH:+LD_LIBRARY_PATH="$LD_LIBRARY_PATH"} \
	LANG=C.UTF-8 NO_AT_BRIDGE=1 GIO_USE_VFS=local GDK_DEBUG=no-portals VIBEOS_DENSITY=3 SHADE_EXT="$ext" \
	DBUS_SYSTEM_BUS_ADDRESS="unix:path=$t/run/system_bus" \
	dbus-run-session -- timeout -k 10 2400 "$shell" --headless --wayland --no-x11 --mode=vibeos \
	--virtual-monitor 1080x2280 --automation-script "$t/shade-material-shell.js" > "$t/shell.log" 2>&1 ||
	echo "shell exit $?" >> "$t/shell.log"
[ -z "$shots" ] || { mkdir -p "$shots" && cp "$t"/shots/*.png "$t/shell.log" "$shots/" 2>/dev/null || true; }
grep '^TEST\|shell exit' "$t/shell.log" || true
if grep -q '^TEST ALL PASSED' "$t/shell.log"; then
	exit 0
fi
grep -A8 'JS ERROR\|Script failed' "$t/shell.log" || tail -30 "$t/shell.log"
exit 1
