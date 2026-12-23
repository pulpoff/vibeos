#!/bin/sh
# brightness-auto.sh SOURCE_DIR: only the user and auto brightness change the brightness (owner, 12-19), through
# iio-sensor-proxy going and coming back (the Xiaomi Pad 5's crashed as Compass opened, 12-19, and the brightness rose
# by itself). brightness.js over GNOME Shell's own BrightnessManager (misc/brightnessManager.js and
# misc/signalTracker.js, taken out of the shell library as brightness-keep.sh does; SHELL_LIB=LIBSHELL a phone's on a
# desk with an older shell), on a stand-in backlight, with a stand-in iio-sensor-proxy on a bus of the test's own
# (dbus-run-session, as the system bus too) that sends its readings only to the clients that claimed the light, as the
# real one does, and is started again as a new process would be (brightness-auto.js). LIGHT_SETTLE_MS is 500 ms here
# instead of 2 s (2 s emulated). Skipped (77) without a GNOME Shell of 49 or later.
#
# brightness-auto.sh SOURCE_DIR brightness-start.js runs the starts' test in the same setting: a shell start keeps
# the backlight as it is, auto eases only after a reading has held, the screen coming on, auto off (owner, 12-19).
set -eu
src=$1
js=${2:-brightness-auto.js}
here=$(cd "$(dirname "$0")" && pwd)
lib=
for l in ${SHELL_LIB:-} /opt/gnome-mobile/lib/gnome-shell/libshell-*.so /usr/lib/gnome-shell/libshell-*.so \
	/usr/lib/*/gnome-shell/libshell-*.so /usr/lib64/gnome-shell/libshell-*.so; do
	[ -e "$l" ] || continue
	if gresource list "$l" 2>/dev/null | grep -qx /org/gnome/shell/misc/brightnessManager.js; then
		lib=$l
		break
	fi
done
if [ -z "$lib" ]; then
	echo "brightness-auto: no GNOME Shell with misc/brightnessManager.js here: skipped"
	exit 77
fi
t=$(mktemp -d)
trap 'rm -rf "${t:?}"' EXIT
mkdir "$t/misc" "$t/ui" "$t/x" "$t/ext" "$t/schemas" "$t/run" "$t/home"
chmod 700 "$t/run"
echo "brightness-auto: GNOME Shell's from $lib"
for f in brightnessManager signalTracker; do
	gresource extract "$lib" "/org/gnome/shell/misc/$f.js" > "$t/misc/$f.js"
done
sed -i -E "s#'gi://(Meta|Shell)'#'../x/gi-\1.js'#" "$t/misc/brightnessManager.js"
printf "export default {KeyBindingFlags: {NONE: 0}};\n" > "$t/x/gi-Meta.js"
printf "export default {ActionMode: {ALL: ~0}};\n" > "$t/x/gi-Shell.js"
cat > "$t/ui/main.js" <<'EOF'
export const wm = {addKeybinding() {}};
export const osdWindowManager = {show() {}};
export let brightnessManager = null;
export function setBrightnessManager(manager) {
    brightnessManager = manager;
}
EOF
ms=500
[ -z "${VIBEOS_TEST_EMULATED:-}" ] || ms=2000
sed -E -e "s#'resource:///org/gnome/shell/ui/main.js'#'../ui/main.js'#" \
	-e "s#^const LIGHT_SETTLE_MS = 2000;\$#const LIGHT_SETTLE_MS = $ms;#" "$src/brightness.js" > "$t/ext/brightness.js"
grep -qF "from '../ui/main.js'" "$t/ext/brightness.js" || { echo "brightness-auto: main.js not stood in" >&2; exit 1; }
# the old brightness.js has no settle: the test runs on it too (and fails), its waits as they are
grep -q "^const LIGHT_SETTLE_MS = $ms;\$" "$t/ext/brightness.js" ||
	echo "brightness-auto: brightness.js has no LIGHT_SETTLE_MS to shorten"
cp "$here/$js" "$t/"
cat > "$t/schemas/test.gschema.xml" <<'EOF'
<schemalist>
  <schema id="org.gnome.settings-daemon.plugins.power" path="/org/gnome/settings-daemon/plugins/power/">
    <key name="idle-brightness" type="i"><default>30</default></key>
    <key name="ambient-enabled" type="b"><default>true</default></key>
  </schema>
  <schema id="org.gnome.shell.keybindings" path="/org/gnome/shell/keybindings/">
  </schema>
</schemalist>
EOF
glib-compile-schemas "$t/schemas"
GIO_USE_VFS=local GSETTINGS_BACKEND=memory GSETTINGS_SCHEMA_DIR="$t/schemas" XDG_RUNTIME_DIR="$t/run" \
	HOME="$t/home" LIGHT_SETTLE_MS=$ms \
	dbus-run-session -- sh -c 'DBUS_SYSTEM_BUS_ADDRESS=$DBUS_SESSION_BUS_ADDRESS exec gjs -m "$1"' sh \
	"$t/$js"
