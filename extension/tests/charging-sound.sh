#!/bin/sh
# charging-sound.sh SOURCE_DIR: chargesound.js (the charger's plug and unplug sounds off with libcanberra's .disabled files)
# driven by charging-sound-check.js against the real vibeos.Shell schema on a memory GSettings backend, in a temporary
# data directory. No shell, no bus, no device.
set -eu
src=$1
here=$(cd "$(dirname "$0")" && pwd)
t=$(mktemp -d)
trap 'rm -rf "${t:?}"' EXIT
cp "$src/chargesound.js" "$t/"
cp "$here/charging-sound-check.js" "$t/test.js"
mkdir -p "$t/schemas"
cp "$src/../vibeos-launcher/data/vibeos.Shell.gschema.xml" "$t/schemas/"
cat > "$t/schemas/org.gnome.desktop.sound.gschema.xml" <<'XML'
<schemalist><schema id="org.gnome.desktop.sound" path="/org/gnome/desktop/sound/">
  <key name="theme-name" type="s"><default>'freedesktop'</default></key>
</schema></schemalist>
XML
glib-compile-schemas --strict "$t/schemas"
cd "$t"
GSETTINGS_SCHEMA_DIR="$t/schemas" GSETTINGS_BACKEND=memory GIO_USE_VFS=local \
	VIBEOS_SHELL_SCHEMA_XML="$t/schemas/vibeos.Shell.gschema.xml" gjs -m "$t/test.js"
