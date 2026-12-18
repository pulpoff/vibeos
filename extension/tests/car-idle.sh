#!/bin/sh
# car-idle.sh SOURCE_DIR: car.js with no car (tests/car-idle.js). Every phone's shell has Car's part, and most phones
# never run Car: till Car's service is on the session bus, nothing of it runs. GNOME Shell's and mutter's parts are
# stand-ins (car-idle-stand-ins.js); GLib and Gio are real, on a bus of the test's own (dbus-run-session).
set -eu
src=$1
here=$(cd "$(dirname "$0")" && pwd)
t=$(mktemp -d)
trap 'rm -rf "${t:?}"' EXIT
cp "$here/car-idle.js" "$t/test.js"
cp "$here/car-idle-stand-ins.js" "$t/stand-ins.js"
for m in Meta Shell St; do
	printf "import {%s as m} from './stand-ins.js';\nexport default m;\n" "$m" > "$t/gi-$m.js"
done
printf "export {layoutManager} from './stand-ins.js';\n" > "$t/main.js"
for f in car screens; do
	sed -E -e "s#'gi://(Meta|Shell|St)'#'./gi-\1.js'#" \
	    -e "s#'resource:///org/gnome/shell/ui/main\.js'#'./main.js'#" \
	    "$src/$f.js" > "$t/$f.js"
	grep -q "'./main.js'" "$t/$f.js" && ! grep -q "gi://\(Meta\|Shell\|St\)\|resource://" "$t/$f.js" ||
		{ echo "car-idle.sh: $f.js's imports were not all replaced" >&2; exit 1; }
done
cd "$t"
GIO_USE_VFS=local dbus-run-session -- gjs -m "$t/test.js"
