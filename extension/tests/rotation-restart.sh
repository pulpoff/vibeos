#!/bin/sh
# rotation-restart.sh SOURCE_DIR: iio-sensor-proxy gone and started again (the Xiaomi Pad 5's crashed as Compass
# opened, 12-19: mutter, its accelerometer gone, turned the tablet lying in landscape back to portrait, and it stayed
# there), driven by rotation-restart.js on a copy of rotation.js for a tablet whose GNOME Shell imports are
# rotation-tag.sh's stand-ins. The Rotation is made by its own constructor, on a stand-in of mutter's orientation
# manager (a GObject with its signals and has-accelerometer) whose own handlers are mutter's monitor manager's: the
# panel's way no longer managed, and turned back to its natural one, when the accelerometer goes. The panel is a
# stand-in org.gnome.Mutter.DisplayConfig and the rotation suggestion's accelerometer a stand-in iio-sensor-proxy (a
# connection of its own, closed and made again as a new process would be), on a bus of the test's own
# (dbus-run-session, as the system bus too). GLib, Gio and GSettings (in memory) are real.
set -eu
src=$1
here=$(cd "$(dirname "$0")" && pwd)
t=$(mktemp -d)
trap 'rm -rf "${t:?}"' EXIT
cp "$here/rotation-restart.js" "$here/rotation-tag-stand-ins.js" "$src/turns.js" "$t/"
sed -E -e "s#'gi://Meta'#'./gi-Meta.js'#" -e "s#'gi://Shell'#'./gi-Shell.js'#" \
    -e "s#'gi://GIRepository\?version=3.0'#'./gi-GIRepository.js'#" \
    -e "s#'resource:///org/gnome/shell/ui/main.js'#'./main.js'#" "$src/rotation.js" > "$t/rotation.js"
printf "import {meta} from './rotation-tag-stand-ins.js';\nexport default meta('old');\n" > "$t/gi-Meta.js"
printf "import {Shell as m} from './rotation-tag-stand-ins.js';\nexport default m;\n" > "$t/gi-Shell.js"
printf "import {Main} from './rotation-tag-stand-ins.js';\nexport const {layoutManager} = Main;\n" > "$t/main.js"
printf "export const TABLET = true;\n" > "$t/units.js"
printf "export const coveredTurn = apply => apply();\nexport function dropCover() {}\n" > "$t/turn.js"
printf "export const onPhone = () => true;\n" > "$t/screens.js"
# a mutter whose typelib has no tracking inhibit: the holds are the test's own
printf "export default {Repository: {dup_default: () => ({find_by_name: () => null})}};\n" > "$t/gi-GIRepository.js"
cat > "$t/rotatebutton.js" <<'EOF'
export const buttons = [];
export class RotateButton {
    constructor(onTap) {
        Object.assign(this, {onTap, shown: false, calls: []});
        buttons.push(this);
    }

    show(corner, angle) {
        this.shown = true;
        this.calls.push(`show ${corner} ${angle}`);
    }

    hide(fade) {
        if (!this.shown)
            return;
        this.shown = false;
        this.calls.push(fade ? 'fade' : 'gone');
    }

    destroy() {}
}
EOF
mkdir -m 700 "$t/run" "$t/home"
mkdir "$t/schemas"
cat > "$t/schemas/test.gschema.xml" <<'EOF'
<schemalist>
  <schema id="org.gnome.settings-daemon.peripherals.touchscreen"
          path="/org/gnome/settings-daemon/peripherals/touchscreen/">
    <key name="orientation-lock" type="b"><default>false</default></key>
  </schema>
</schemalist>
EOF
glib-compile-schemas "$t/schemas"
GIO_USE_VFS=local GSETTINGS_BACKEND=memory GSETTINGS_SCHEMA_DIR="$t/schemas" XDG_RUNTIME_DIR="$t/run" \
	HOME="$t/home" XDG_CONFIG_HOME="$t/home/.config" XDG_STATE_HOME="$t/home/.local/state" \
	XDG_CACHE_HOME="$t/home/.cache" XDG_DATA_HOME="$t/home/.local/share" \
	dbus-run-session -- sh -c 'DBUS_SYSTEM_BUS_ADDRESS=$DBUS_SESSION_BUS_ADDRESS exec gjs -m "$1"' sh \
	"$t/rotation-restart.js"
