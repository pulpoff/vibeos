#!/bin/sh
# shade-material.sh SOURCE_DIR: the Material top shade's maths (shadematerial.js) and its layout (shadelayout.js), driven
# by shade-material.js with a stand-in of units.js for the screen's size. No shell, no device, no bus.
set -eu
src=$1
here=$(cd "$(dirname "$0")" && pwd)
t=$(mktemp -d)
trap 'rm -rf "${t:?}"' EXIT
cp "$here/shade-material.js" "$src/shadelayout.js" "$src/shadematerial.js" "$t/"
cp "$here/shade-pages-units.js" "$t/units.js"
gjs -m "$t/shade-material.js"
