#!/bin/sh
# power-keys.sh SOURCE_DIR: the power key's handlers (power.js, chord.js, keylaunch.js, keyrepeat.js) and the volume
# keys' grabs (volumegrabs.js) driven directly, as the shell would call them for presses, repeats and releases, with no
# key ever sent: no KEY_POWER reaches any input device, so neither logind nor a phone can take one for a real press (a
# held one can power a phone off). GNOME Shell's own modules are stand-ins (mock/), GLib and Gio are real, on a bus of
# the test's own (dbus-run-session), where the test is Agent, and UPower for a tablet's cover.
set -eu
src=$1
here=$(cd "$(dirname "$0")" && pwd)
t=$(mktemp -d)
trap 'rm -rf "${t:?}"' EXIT
mkdir "$t/schemas"
cp "$here/mock/shell.js" "$here/power-keys.js" "$t/"
sh "$here/mock/modules.sh" "$t"
for f in power.js chord.js keylaunch.js keyrepeat.js volumegrabs.js; do
	sed -E -e "s#'gi://(Clutter|Meta|Shell|St)'#'./gi-\1.js'#" \
	    -e "s#'resource:///org/gnome/shell/(ui|misc)/([a-z]+\.js)'#'./\2'#" "$src/$f" > "$t/$f"
done
# under emulation (VIBEOS_TEST_EMULATED: the arm64 package build under qemu-user) a timer can run late by more than a
# window's margin (a 450 ms press read as a 500 ms hold), so every time is stretched four times: the copies' own
# (their *_MS constants) here, and the test's waits in power-keys.js. Each stays in the same order as the others
if [ -n "${VIBEOS_TEST_EMULATED:-}" ]; then
	sed -i -E 's/^(const [A-Z_]+_MS = )(.+);$/\1(\2) * 4;/' "$t/power.js" "$t/chord.js" "$t/keyrepeat.js"
	grep -q '^const LONG_PRESS_MS = (500) \* 4;$' "$t/power.js" && grep -q '^const COMBINE_MS = (150) \* 4;$' "$t/chord.js" &&
		grep -q '^const REPEAT_SLACK_MS = (250) \* 4;$' "$t/keyrepeat.js" ||
		{ echo "power-keys.sh: the handlers' times were not stretched" >&2; exit 1; }
fi
cp "$src/../vibeos-launcher/data/vibeos.Shell.gschema.xml" "$t/schemas/"
# Vision help (keylaunch.js): its key in libvibeos's schema
cp "$src/../libvibeos/data/vibeos.Interface.gschema.xml" "$t/schemas/"
# the keys' autorepeat as mutter reads it (keyrepeat.js), the keys of it that are read: the test's own, whatever the
# machine has installed
cat > "$t/schemas/test-keyboard.gschema.xml" <<'EOF2'
<schemalist>
  <schema id="org.gnome.desktop.peripherals.keyboard" path="/org/gnome/desktop/peripherals/keyboard/">
    <key name="repeat" type="b"><default>true</default></key>
    <key name="delay" type="u"><default>500</default></key>
    <key name="repeat-interval" type="u"><default>30</default></key>
  </schema>
</schemalist>
EOF2
# gnome-settings-daemon's settings of the volume keys (volumegrabs.js changes them to have it grab the keys again)
cat > "$t/schemas/test-media-keys.gschema.xml" <<'EOF2'
<schemalist>
  <schema id="org.gnome.settings-daemon.plugins.media-keys" path="/org/gnome/settings-daemon/plugins/media-keys/">
    <key name="volume-down" type="as"><default>['']</default></key>
    <key name="volume-up" type="as"><default>['']</default></key>
    <key name="volume-down-quiet" type="as"><default>['']</default></key>
    <key name="volume-up-quiet" type="as"><default>['']</default></key>
    <key name="volume-down-precise" type="as"><default>['']</default></key>
    <key name="volume-up-precise" type="as"><default>['']</default></key>
  </schema>
</schemalist>
EOF2
glib-compile-schemas "$t/schemas"
# nothing of the session's: no GVFS daemon started on the test's bus, the runtime directory the test's own
mkdir -m 700 "$t/run"
# the system bus is the test's own as well: UPower there is the test's (the cover), and nothing reaches the machine's
GSETTINGS_SCHEMA_DIR="$t/schemas" GSETTINGS_BACKEND=memory GIO_USE_VFS=local XDG_RUNTIME_DIR="$t/run" \
	dbus-run-session -- sh -c 'DBUS_SYSTEM_BUS_ADDRESS=$DBUS_SESSION_BUS_ADDRESS exec gjs -m "$1"' sh "$t/power-keys.js"
