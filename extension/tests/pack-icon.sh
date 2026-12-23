#!/bin/sh
# pack-icon.sh SRC: packicon.js (a sculpted look's app icons from the launcher's icon packs, as the launcher finds
# them) against packs of the test's own in a user and a system data directory (pack-icon.js beside it)
set -eu
src=$1
here=$(cd "$(dirname "$0")" && pwd)
t=$(mktemp -d)
trap 'rm -rf "${t:?}"' EXIT
cp "$src/packicon.js" "$t/packicon.js"
cp "$here/pack-icon.js" "$t/test.js"
mkdir -p "$t/user" "$t/system"
XDG_DATA_HOME="$t/user" XDG_DATA_DIRS="$t/system" TEST_DATA="$t" gjs -m "$t/test.js"
