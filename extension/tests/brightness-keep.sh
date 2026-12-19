#!/bin/sh
# brightness-keep.sh SOURCE_DIR: brightness.js over GNOME Shell's own BrightnessManager (misc/brightnessManager.js and
# misc/signalTracker.js, taken out of the shell library installed here: /opt/gnome-mobile's as on a VibeOS phone, else
# the system's), on a panel without EDID whose backlight is a stand-in for mutter's (made again at every monitor
# change, as meta_monitor_create_backlight does, and read once as it is made): a start keeping the backlight as it
# is, never a level saved, the level set by Settings' slider (through mutter) kept through a scale change, a panel
# read at its bottom as it comes back up, gsd-power's idle dim and its end through the shell with nothing written at a
# monitor change while dimmed, the darkest step never 0 (brightness-keep.js). Skipped (77) without a GNOME Shell of 49
# or later (no brightnessManager.js); SHELL_LIB=LIBSHELL takes them from that library instead (a phone's, on a desk
# with an older shell). GLib, Gio and GObject are real; no device, no shell, no bus.
set -eu
src=$1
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
	echo "brightness-keep: no GNOME Shell with misc/brightnessManager.js here: skipped"
	exit 77
fi
t=$(mktemp -d)
trap 'rm -rf "${t:?}"' EXIT
mkdir "$t/misc" "$t/ui" "$t/x" "$t/ext" "$t/schemas"
echo "brightness-keep: GNOME Shell's from $lib"
for f in brightnessManager signalTracker; do
	gresource extract "$lib" "/org/gnome/shell/misc/$f.js" > "$t/misc/$f.js"
done
# the shell's imports the test stands in for: Meta, Shell and ui/main.js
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
sed -E "s#'resource:///org/gnome/shell/ui/main.js'#'../ui/main.js'#" "$src/brightness.js" > "$t/ext/brightness.js"
grep -qF "from '../ui/main.js'" "$t/ext/brightness.js" || { echo "brightness-keep: main.js not stood in" >&2; exit 1; }
cp "$here/brightness-keep.js" "$t/"
# the settings the two read: gnome-settings-daemon's power plugin, the shell's keybindings (none needed)
cat > "$t/schemas/test.gschema.xml" <<'EOF'
<schemalist>
  <schema id="org.gnome.settings-daemon.plugins.power" path="/org/gnome/settings-daemon/plugins/power/">
    <key name="idle-brightness" type="i"><default>30</default></key>
    <key name="ambient-enabled" type="b"><default>false</default></key>
  </schema>
  <schema id="org.gnome.shell.keybindings" path="/org/gnome/shell/keybindings/">
  </schema>
</schemalist>
EOF
glib-compile-schemas "$t/schemas"
env GSETTINGS_BACKEND=memory GSETTINGS_SCHEMA_DIR="$t/schemas" DBUS_SYSTEM_BUS_ADDRESS="unix:path=$t/no-bus" \
	gjs -m "$t/brightness-keep.js"
