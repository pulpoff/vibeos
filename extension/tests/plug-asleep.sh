#!/bin/sh
# plug-asleep.sh SOURCE_DIR: a charger plugged in or out while the screen is off (power.js), against a stand-in mutter
# (org.gnome.Mutter.DisplayConfig's PowerSaveMode as patches/mutter/0002 has it, its power-save-mode-changed, and the
# stage's frames, the first of which drawn with the outputs on lights the panel) and a stand-in gnome-settings-daemon
# power plugin (51.0's blank, its "temporary unidle" at a charger in or out, its "on" at an input and at a resume), on a
# bus of the test's own. A phone's power.js and a tablet's (units.js TABLET), each in a run and on a bus of its own: each
# holds org.gnome.ScreenSaver. GNOME Shell's modules are stand-ins, GLib and Gio are real; no device, no shell.
set -eu
src=$1
here=$(cd "$(dirname "$0")" && pwd)
t=$(mktemp -d)
trap 'rm -rf "${t:?}"' EXIT
mkdir "$t/p"
cp "$here/plug-asleep.js" "$t/"
cp "$here/mock/shell.js" "$t/p/"
sh "$here/mock/modules.sh" "$t/p"
for f in power.js keyrepeat.js; do
	sed -E -e "s#'gi://(Clutter|Meta|Shell|St)'#'./gi-\1.js'#" \
	    -e "s#'resource:///org/gnome/shell/(ui|misc)/([a-z]+\.js)'#'./\2'#" "$src/$f" > "$t/p/$f"
done
# under emulation (VIBEOS_TEST_EMULATED: the arm64 package build under qemu-user) a timer can run late by more than a
# margin here, so every time is stretched four times, as in power-keys.sh: power.js's own (its *_MS constants) here,
# the animations' and the test's in plug-asleep.js
if [ -n "${VIBEOS_TEST_EMULATED:-}" ]; then
	sed -i -E 's/^(const [A-Z_]+_MS = )(.+);$/\1(\2) * 4;/' "$t/p/power.js"
	grep -q '^const WAKE_FLOOR_MS = (1500) \* 4;$' "$t/p/power.js" ||
		{ echo "plug-asleep.sh: power.js's times were not stretched" >&2; exit 1; }
fi
# the charging theme, the test's to pick (shellthemes.js chargeLook)
printf "export const look = {charge: 'none'};\nexport const chargeLook = () => look.charge;\n" > "$t/p/shellthemes.js"
# the charging animations (chargemiui.js, chargeoneui.js) as power.js plays them: play(percent, onDone), onDone once it
# is over (CHARGE_MS here, 8 s on a device), stop() at once without it
for c in MiuiCharge OneUiCharge; do
	cat > "$t/p/charge-$c.js" <<EOF
import GLib from 'gi://GLib';
export const CHARGE_MS = 400 * (GLib.getenv('VIBEOS_TEST_EMULATED') ? 4 : 1);
export class $c {
    constructor() {
        this.actor = {connectObject() {}};
        this._id = 0;
        this.plays = 0;
    }

    get playing() {
        return this._id !== 0;
    }

    play(percent, onDone) {
        this.stop();
        this.plays++;
        this._id = GLib.timeout_add(GLib.PRIORITY_DEFAULT, CHARGE_MS, () => {
            this._id = 0;
            onDone?.();
            return GLib.SOURCE_REMOVE;
        });
    }

    stop() {
        if (this._id)
            GLib.source_remove(this._id);
        this._id = 0;
    }
}
EOF
done
# q/: the same on a tablet (units.js TABLET), for its wake floor and its screen saver told only after it
cp -R "$t/p" "$t/q"
sed -i 's/TABLET = false/TABLET = true/' "$t/q/units.js"
grep -q 'TABLET = true' "$t/q/units.js" || { echo "plug-asleep.sh: no TABLET in units.js" >&2; exit 1; }
# nothing of the session's: no GVFS daemon on the test's bus, the runtime directory the test's own
mkdir -m 700 "$t/run"
for device in phone tablet; do
	GIO_USE_VFS=local XDG_RUNTIME_DIR="$t/run" dbus-run-session -- gjs -m "$t/plug-asleep.js" "$device"
done
