#!/bin/sh
# notify-sound.sh SOURCE_DIR: notifysound.js (what a notification plays and when it is silent) against made-up data
# dirs, a memory GSettings backend with the real vibeos.Shell schema and stand-ins for feedbackd's and
# org.gnome.desktop.notifications' schemas, and a stand-in message tray (notify-sound-check.js). No sound is played and
# no shell, device or server is reached; the session bus is the test's own (dbus-run-session).
set -eu
src=$1
here=$(cd "$(dirname "$0")" && pwd)
t=$(mktemp -d)
trap 'rm -rf "${t:?}"' EXIT
cp "$src/notifysound.js" "$src/sounds.js" "$src/readysound.js" "$src/flagfile.js" "$t/"
# appwindows.js (notifysound.js's sameApp) with its GNOME Shell imports as stand-ins: sameApp uses neither
sed -E -e "s#'gi://(Meta|Shell)'#'./gi-\1.js'#" "$src/appwindows.js" > "$t/appwindows.js"
printf "export default {};\n" > "$t/gi-Meta.js"
printf "export default {};\n" > "$t/gi-Shell.js"
cp "$here/notify-sound-check.js" "$t/"
mkdir -p "$t/schemas" "$t/run"
cp "$src/../vibeos-launcher/data/vibeos.Shell.gschema.xml" "$t/schemas/"
# feedbackd's profile and GNOME's Do Not Disturb, as their own schemas have them
cat > "$t/schemas/org.sigxcpu.feedbackd.gschema.xml" <<'XML'
<schemalist><schema id="org.sigxcpu.feedbackd" path="/org/sigxcpu/feedbackd/">
  <key name="profile" type="s"><default>'full'</default></key>
</schema></schemalist>
XML
cat > "$t/schemas/org.gnome.desktop.notifications.gschema.xml" <<'XML'
<schemalist><schema id="org.gnome.desktop.notifications" path="/org/gnome/desktop/notifications/">
  <key name="show-banners" type="b"><default>true</default></key>
</schema></schemalist>
XML
glib-compile-schemas "$t/schemas"
chmod 700 "$t/run"
cd "$t"
GSETTINGS_SCHEMA_DIR="$t/schemas" GSETTINGS_BACKEND=memory GIO_USE_VFS=local XDG_RUNTIME_DIR="$t/run" \
	dbus-run-session -- gjs -m "$t/notify-sound-check.js"
