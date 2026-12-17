#!/bin/sh
# tvpad.sh SOURCE_DIR: tvpad.js's virtual mouse (tests/tvpad.js): none at the shell's start, one while a controller
# works a TV, gone with the TV or the controller. GNOME Shell's and mutter's parts are stand-ins (tvpad-stand-ins.js),
# libmanette is left out (no controller), GLib is real. No shell, no bus, no device.
set -eu
src=$1
here=$(cd "$(dirname "$0")" && pwd)
t=$(mktemp -d)
trap 'rm -rf "${t:?}"' EXIT
cp "$here/tvpad.js" "$t/test.js"
cp "$here/tvpad-stand-ins.js" "$t/stand-ins.js"
for m in Clutter Meta Shell St; do
	printf "import {%s as m} from './stand-ins.js';\nexport default m;\n" "$m" > "$t/gi-$m.js"
done
printf "export {layoutManager} from './stand-ins.js';\n" > "$t/main.js"
printf "export const overWindows = () => {};\n" > "$t/scanout.js"
printf "import {state} from './stand-ins.js';\nexport const externalMonitor = () => state.tv;\nexport const panelIndex = () => 0;\n" \
	> "$t/screens.js"
sed -E -e "s#'gi://(Clutter|Meta|Shell|St)'#'./gi-\1.js'#" \
    -e "s#'resource:///org/gnome/shell/ui/main\.js'#'./main.js'#" \
    -e "s#import\('gi://Manette\?version=0\.2'\)#Promise.reject(new Error('no libmanette in the test'))#" \
    "$src/tvpad.js" > "$t/tvpad.js"
grep -q "'./main.js'" "$t/tvpad.js" && grep -q "no libmanette in the test" "$t/tvpad.js" &&
	! grep -q "gi://\(Clutter\|Meta\|Shell\|St\|Manette\)" "$t/tvpad.js" ||
	{ echo "tvpad.sh: tvpad.js's imports were not all replaced" >&2; exit 1; }
cd "$t"
GIO_USE_VFS=local gjs -m "$t/test.js"
