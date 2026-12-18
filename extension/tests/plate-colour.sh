#!/bin/sh
# plate-colour.sh SOURCE_DIR: task.js's plate colour (the colour behind the icon a window flies home into) is read off
# the shell's main loop (tests/plate-colour.js). On 2026-12-18 an S10e's shell froze for about 60 s: plateColour()
# decoded the launcher's icon with GdkPixbuf.Pixbuf.new_from_file on the main loop, and gdk-pixbuf's glycin loader was
# stuck on an icon the launcher was still writing. A FIFO stands in for a file that is slow to come: reading it on
# the main loop blocks until a writer comes, which the old code did (this script's time-out then fails the test).
# GNOME Shell's and the extension's other modules are stand-ins; GLib, Gio, GdkPixbuf and cairo are real. No shell, no
# bus, no device.
set -eu
src=$1
here=$(cd "$(dirname "$0")" && pwd)
t=$(mktemp -d)
trap 'rm -rf "${t:?}"' EXIT
cp "$here/plate-colour.js" "$t/test.js"
for m in Clutter Cogl St; do
	printf "export default {};\n" > "$t/gi-$m.js"
done
printf "export const layoutManager = {};\n" > "$t/main.js"
printf "export const capture = () => null;\nexport const capturing = () => false;\n" > "$t/capture.js"
printf "export class CropEffect {}\nexport class PathInterpolator {\n    get(t) {\n        return t;\n    }\n}\nexport const cubic = () => new PathInterpolator();\n" > "$t/launch.js"
printf "export class Animator {}\n" > "$t/motion.js"
printf "export const overWindows = () => {};\n" > "$t/scanout.js"
printf "export const geometry = {connect: () => 0};\nexport const TABLET = false, WIDTH = 1080, HEIGHT = 2280, SCREEN_W = 1080, SCREEN_H = 2280;\n" > "$t/units.js"
# the old task.js kept plateColour to itself: it is exported here so that the test reaches it either way
sed -E -e "s#'gi://(Clutter|Cogl|St)'#'./gi-\1.js'#" \
    -e "s#'resource:///org/gnome/shell/ui/main\.js'#'./main.js'#" \
    -e "s#^function plateColour\(#export function plateColour(#" \
    "$src/task.js" > "$t/task.js"
grep -q "'./main.js'" "$t/task.js" && ! grep -q "gi://\(Clutter\|Cogl\|St\)'" "$t/task.js" &&
	grep -q "^export function plateColour(" "$t/task.js" ||
	{ echo "plate-colour.sh: task.js's imports were not all replaced" >&2; exit 1; }
mkfifo "$t/slow.png"
cd "$t"
rc=0
GIO_USE_VFS=local timeout 40 gjs -m "$t/test.js" "$t" || rc=$?
if [ $rc = 124 ]; then
	echo "FAIL  plateColour held the main loop (killed after 40 s: it read a file that was slow to come on the main loop)"
	exit 1
fi
exit $rc
