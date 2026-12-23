#!/bin/sh
# shade-skins-shell.sh SOURCE_DIR [SHELL [SHOTS]]: the Top shade's sculpted looks, VibeOS Business and VibeOS Space, in a
# whole VibeOS shell (shade-skins-shell.js): the extension started in the vibeos session mode, as on a phone, in a
# headless shell of the test's own on a virtual 1080x2400 monitor (the POCO X3 NFC's) at 3 px to a dp. SHELL: the VibeOS
# shell's gnome-shell (default gnome-shell on the PATH; on a VibeOS phone or in an arm64 chroot
# /opt/gnome-mobile/bin/gnome-shell with GSETTINGS_SCHEMA_DIR=/opt/gnome-mobile/share/glib-2.0/schemas). SHOTS: a
# directory the screenshots and the shell's log are kept in. SKINS_FAST=1: stand-in pictures for the bakes (the wiring
# alone, quick under emulation). SKINS_MONITOR and SKINS_DENSITY: another screen, e.g.
# 1280x800 and 1 for the Mi Pad 5's (1600x2560 at scale 2, turned: 1280x800 logical px, 3 reference px to one).
#
# Not run by meson: it starts a whole shell (minutes in an emulated one), and needs dbus-daemon. Everything it runs is
# its own: a session bus and a stand-in system bus, the runtime directory, HOME and XDG directories in a temporary
# directory, settings in memory, the repository's fonts. It never touches a session that is running.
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
# the vibeos mode without its locked startup: a shell of the test's own has no session to lock
sed -e '/"lockedStartup"/d' -e 's/\("enabledExtensions": \[[^]]*\]\),$/\1/' "$src/../session/gdm/vibeos.json" \
	> "$t/share/gnome-shell/modes/vibeos.json"
cp "$here/shade-skins-shell.js" "$t/"
cp "$src/../vibeos-launcher/data/vibeos.Shell.gschema.xml" "$t/schemas/"
glib-compile-schemas "$t/schemas"
# the start cover's deadline and exit past the test's end (a whole start takes minutes in an emulated shell)
sed -i -E 's/^(export const (LOCK_DEADLINE_S|EXIT_AFTER_S) = ).*;$/\1900;/' "$ext/startcover.js"
[ "$(grep -cE '^export const (LOCK_DEADLINE_S|EXIT_AFTER_S) = 900;$' "$ext/startcover.js")" = 2 ] ||
	{ echo "shade-skins-shell: the start cover's times not set" >&2; exit 1; }
# the stage not held for the lock screen (patches/gnome-shell/0004, 0006): a shell of the test's own has no session to
# lock, and the startup would wait for it, the test's script with it
sed -i 's/this._startupHold = Main.layoutManager.holdStartup?.() ?? null;/this._startupHold = null;/' "$ext/extension.js"
grep -q 'this._startupHold = null;$' "$ext/extension.js" ||
	{ echo "shade-skins-shell: the startup hold not taken out" >&2; exit 1; }
# the repository's Google Sans Flex and Roboto, as a phone has them
sansflex=$(cd "$src/../fonts/sansflex" 2>/dev/null && pwd || true)
roboto=$(cd "$src/../libvibeos/fonts" 2>/dev/null && pwd || true)
cat > "$t/fonts.conf" <<EOF
<?xml version="1.0"?>
<!DOCTYPE fontconfig SYSTEM "urn:fontconfig:fonts.dtd">
<fontconfig>
  ${sansflex:+<dir>$sansflex</dir>}
  ${roboto:+<dir>$roboto</dir>}
  <dir>/usr/share/fonts</dir>
  <cachedir>$t/fc-cache</cachedir>
</fontconfig>
EOF

dbus-daemon --session --address="unix:path=$t/run/system_bus" --nofork --nopidfile >/dev/null 2>&1 &
bus=$!
sleep 0.5
env -i PATH=/usr/bin:/bin HOME="$t/home" XDG_RUNTIME_DIR="$t/run" XDG_DATA_HOME="$t/data" \
	XDG_CONFIG_HOME="$t/config" XDG_CACHE_HOME="$t/cache" XDG_STATE_HOME="$t/home/.local/state" \
	XDG_DATA_DIRS="$t/share:/usr/local/share:/usr/share" FONTCONFIG_FILE="$t/fonts.conf" \
	GSETTINGS_BACKEND=memory GSETTINGS_SCHEMA_DIR="$t/schemas${GSETTINGS_SCHEMA_DIR:+:$GSETTINGS_SCHEMA_DIR}" \
	${GI_TYPELIB_PATH:+GI_TYPELIB_PATH="$GI_TYPELIB_PATH"} ${LD_LIBRARY_PATH:+LD_LIBRARY_PATH="$LD_LIBRARY_PATH"} \
	LANG=C.UTF-8 NO_AT_BRIDGE=1 GIO_USE_VFS=local GDK_DEBUG=no-portals VIBEOS_DENSITY="${SKINS_DENSITY:-3}" \
	SKINS_FAST="${SKINS_FAST:-}" SHADE_EXT="$ext" \
	DBUS_SYSTEM_BUS_ADDRESS="unix:path=$t/run/system_bus" \
	dbus-run-session -- timeout -k 10 2400 "$shell" --headless --wayland --no-x11 --mode=vibeos \
	--virtual-monitor "${SKINS_MONITOR:-1080x2400}" --automation-script "$t/shade-skins-shell.js" > "$t/shell.log" 2>&1 ||
	echo "shell exit $?" >> "$t/shell.log"
[ -z "$shots" ] || { mkdir -p "$shots" && cp "$t"/shots/*.png "$t/shell.log" "$shots/" 2>/dev/null || true; }
grep '^TEST\|shell exit' "$t/shell.log" || true
# every JavaScript error the shell logged fails it, the look's or not
errors=$(grep -c 'JS ERROR\|Script failed\|compilation failed' "$t/shell.log" || true)
if [ "$errors" -gt 0 ]; then
	echo "shade-skins-shell: $errors JavaScript or shader errors in the shell's log"
	grep -B2 -A8 'JS ERROR\|Script failed\|compilation failed' "$t/shell.log" | head -80
	exit 1
fi
grep -q '^TEST ALL PASSED' "$t/shell.log" && exit 0
tail -30 "$t/shell.log"
exit 1
