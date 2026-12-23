#!/bin/sh
# free-geometry.sh SOURCE_DIR: freegeometry.js, where a tablet's app window of its own goes (tests/free-geometry.js).
# No shell, no bus, no device.
set -eu
src=$1
here=$(cd "$(dirname "$0")" && pwd)
t=$(mktemp -d)
trap 'rm -rf "${t:?}"' EXIT
cp "$src/freegeometry.js" "$t/"
cp "$here/free-geometry.js" "$t/test.js"
cd "$t"
gjs -m "$t/test.js"
