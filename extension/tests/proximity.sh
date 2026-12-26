#!/bin/sh
# proximity.sh SOURCE_DIR: the screen off at the ear in a call. proximity-guard.js drives proximity.js against
# iio-sensor-proxy and the Phone's service as stand-ins on a bus of the test's own (dbus-run-session, the system bus
# the same one): when the sensor is claimed and let go, near and far, the power key's way out, the sensor or the
# service going, a tablet, no sensor. proximity-cover.js drives power.js's cover() on GNOME Shell stand-ins (mock/),
# with a modal stack of its own and fades that end at once: the layer, its grab, the panel's low power mode or its
# outputs off, no lock and no screen saver, no screen timeout, auto brightness paused, a sleep taking over, no charging
# animation and no AOD at the ear. No device, no shell.
set -eu
src=$1
here=$(cd "$(dirname "$0")" && pwd)
t=$(mktemp -d)
trap 'rm -rf "${t:?}"' EXIT
mkdir "$t/guard" "$t/cover" "$t/run"
# the guard: proximity.js as it ships, units.js a phone's (not a tablet). Under emulation (VIBEOS_TEST_EMULATED: the
# arm64 package build under qemu-user) its far debounce is stretched four times, as the test's waits are
cp "$here/proximity-guard.js" "$src/proximity.js" "$t/guard/"
if [ -n "${VIBEOS_TEST_EMULATED:-}" ]; then
	sed -i -E 's/^(export const FAR_MS = )(.+);$/\1(\2) * 4;/' "$t/guard/proximity.js"
	grep -Eq '^export const FAR_MS = \([0-9]+\) \* 4;$' "$t/guard/proximity.js" ||
		{ echo "proximity.sh: FAR_MS was not stretched" >&2; exit 1; }
fi
printf "export const TABLET = false;\n" > "$t/guard/units.js"
# the cover: power.js on the stand-ins power-keys.sh uses, with Main's modal stack and motion.js's fades as they are
# without animations (at their end at once)
cp "$here/mock/shell.js" "$here/proximity-cover.js" "$t/cover/"
sh "$here/mock/modules.sh" "$t/cover"
for f in power.js keyrepeat.js; do
	sed -E -e "s#'gi://(Clutter|Meta|Shell|St)'#'./gi-\1.js'#" \
	    -e "s#'resource:///org/gnome/shell/(ui|misc)/([a-z]+\.js)'#'./\2'#" "$src/$f" > "$t/cover/$f"
done
cat > "$t/cover/main.js" <<'EOF2'
import {Main} from './shell.js';
export const {layoutManager, wm} = Main;
export const modal = [];
export const actionMode = 1;
export function pushModal(actor, params) {
    const grab = {actor, params};
    modal.push(grab);
    return grab;
}
export function popModal(grab) {
    modal.splice(modal.indexOf(grab), 1);
}
EOF2
cat > "$t/cover/motion.js" <<'EOF2'
export function animate(actor, {to, onUpdate, onDone}) {
    onUpdate(to, 1);
    onDone?.();
    return null;
}
export const bezier = () => t => t;
export const LINEAR = t => t;
export const FAST_OUT_SLOW_IN = t => t;
EOF2
mkdir -m 700 "$t/run/guard"
GIO_USE_VFS=local XDG_RUNTIME_DIR="$t/run/guard" \
	dbus-run-session -- sh -c 'DBUS_SYSTEM_BUS_ADDRESS=$DBUS_SESSION_BUS_ADDRESS exec gjs -m "$1"' sh \
	"$t/guard/proximity-guard.js"
GIO_USE_VFS=local XDG_RUNTIME_DIR="$t/run" gjs -m "$t/cover/proximity-cover.js"
