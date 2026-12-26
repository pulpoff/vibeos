#!/bin/sh
# nfc-records.sh SOURCE_DIR: what an NFC tag is for (nfcrecords.js), driven by nfc-records.js: the links a tag may open
# in an app and the ones it may not, texts, contacts, empty and unsupported tags. No shell, no bus, no reader.
set -eu
src=$1
here=$(cd "$(dirname "$0")" && pwd)
t=$(mktemp -d)
trap 'rm -rf "${t:?}"' EXIT
cp "$src/nfcrecords.js" "$t/"
cp "$here/nfc-records.js" "$t/test.js"
cd "$t"
GIO_USE_VFS=local gjs -m "$t/test.js"
