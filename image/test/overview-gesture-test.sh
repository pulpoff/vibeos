#!/bin/sh
# overview-gesture-test.sh [SHELL]: patches/gnome-shell/0009. A startup held with holdStartup() (0004) has no startup
# animation, so the overview is first shown by a gesture, and its controls have never been allocated: the boxes the
# gesture's distance is taken from are missing. Without 0009 every swipe from the bottom edge then logged "Invalid
# position" from swipeTracker.js and threw in vfunc_allocate(), and a swipe up and back down left the overview over the
# app.
#
# A headless GNOME Shell Mobile of the test's own, in a session mode whose only extension holds the startup and lets it
# go, with an app's window (overview-gesture-app.js); overview-gesture.js, its automation script, swipes with a virtual
# touchscreen. The shell's own ui/overviewControls.js (from its libshell-51.so) is replaced through
# G_RESOURCE_OVERLAYS, once without 0009 and once with it: the first run must see the bug, the second must not.
#
# SHELL is /opt/gnome-mobile/bin/gnome-shell by default (run it with
# GSETTINGS_SCHEMA_DIR=/opt/gnome-mobile/share/glib-2.0/schemas); stock GNOME Shell has none of these gestures and no
# holdStartup(), and the test is skipped (77). Needs gjs with GTK 4, dbus-daemon, dbus-run-session, gresource and
# patch. Everything it runs is its own (a session bus and a stand-in system bus, the runtime directory, HOME and XDG
# directories in a temporary directory, settings in memory): it never touches a session that is running. In an
# emulated (qemu-user) shell each run takes a few minutes.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
fix=$here/../../patches/gnome-shell/0009-overviewControls-lay-out-the-controls-before-a-gesture-reads-their-boxes.patch
shell=${1:-/opt/gnome-mobile/bin/gnome-shell}
bin=$(readlink -f "$(command -v "$shell")")
case $bin in
*/gnome-mobile/*) ;;
*) echo "$shell is not GNOME Shell Mobile: skipped"; exit 77 ;;
esac
lib=$(ls "$(dirname "$bin")"/../lib/gnome-shell/libshell-*.so | head -1)
t=$(mktemp -d)
bus=
trap 'set +e; [ -z "$bus" ] || kill "$bus" 2>/dev/null; rm -rf "${t:?}"' EXIT
failed=0

# the tag's file without 0009 and with it, whichever the library has
mkdir -p "$t/without/js/ui" "$t/with/js/ui"
gresource extract "$lib" /org/gnome/shell/ui/overviewControls.js > "$t/with/js/ui/overviewControls.js"
cp "$t/with/js/ui/overviewControls.js" "$t/without/js/ui/"
if patch -s -d "$t/without" -p1 -R --dry-run < "$fix" > /dev/null 2>&1; then
	patch -s -d "$t/without" -p1 -R < "$fix"
	echo "$lib has 0009"
else
	patch -s -d "$t/with" -p1 < "$fix"
fi

mkdir -p "$t/home" "$t/data" "$t/config" "$t/cache" "$t/share/gnome-shell/modes" \
	"$t/share/gnome-shell/extensions/hold@vibeos.test"
mkdir -m 700 "$t/run"
printf '{"parentMode": "user", "enabledExtensions": ["hold@vibeos.test"]}\n' \
	> "$t/share/gnome-shell/modes/overview-gesture.json"
printf '{"uuid": "hold@vibeos.test", "name": "hold", "description": "holds the startup", "shell-version": ["51"]}\n' \
	> "$t/share/gnome-shell/extensions/hold@vibeos.test/metadata.json"
# held as VibeOS's extension holds it while it builds its first screen, and let go a second later
cat > "$t/share/gnome-shell/extensions/hold@vibeos.test/extension.js" <<'EOF'
import GLib from 'gi://GLib';
import * as Main from 'resource:///org/gnome/shell/ui/main.js';
import {Extension} from 'resource:///org/gnome/shell/extensions/extension.js';

export default class Hold extends Extension {
    enable() {
        const release = Main.layoutManager.holdStartup();
        console.log(`TEST LOG startup held: ${Main.layoutManager._startupHeld}`);
        GLib.timeout_add(GLib.PRIORITY_DEFAULT, 1000, () => {
            release();
            return GLib.SOURCE_REMOVE;
        });
    }

    disable() {}
}
EOF
cp "$here/overview-gesture.js" "$here/overview-gesture-app.js" "$t/"

dbus-daemon --session --address="unix:path=$t/run/system_bus" --nofork --nopidfile > /dev/null 2>&1 &
bus=$!
i=0
until [ -S "$t/run/system_bus" ]; do
	i=$((i + 1))
	[ $i -lt 300 ] || { echo "no system bus"; exit 1; }
	sleep 0.1
done

# run NAME: the shell with NAME's overviewControls.js; its TEST lines and the "Invalid position" lines it logged
run() {
	env -i PATH=/usr/bin:/bin HOME="$t/home" XDG_RUNTIME_DIR="$t/run" XDG_DATA_HOME="$t/data" \
		XDG_CONFIG_HOME="$t/config" XDG_CACHE_HOME="$t/cache" XDG_DATA_DIRS="$t/share:/usr/local/share:/usr/share" \
		GSETTINGS_BACKEND=memory ${GSETTINGS_SCHEMA_DIR:+GSETTINGS_SCHEMA_DIR=$GSETTINGS_SCHEMA_DIR} \
		G_RESOURCE_OVERLAYS="/org/gnome/shell/ui/overviewControls.js=$t/$1/js/ui/overviewControls.js" \
		LANG=C.UTF-8 NO_AT_BRIDGE=1 GTK_A11Y=none GIO_USE_VFS=local \
		DBUS_SYSTEM_BUS_ADDRESS="unix:path=$t/run/system_bus" \
		dbus-run-session -- timeout -k 10 "${SHELL_TIMEOUT:-600}" "$shell" --headless --wayland --no-x11 \
		--mode=overview-gesture --virtual-monitor 360x780 --automation-script "$t/overview-gesture.js" \
		> "$t/$1.log" 2>&1 || true
	echo "-- $1 0009"
	sed -n 's/.*: TEST /  /p' "$t/$1.log"
	invalid=$(grep -c 'Invalid position' "$t/$1.log" || true)
	echo "  LOG 'Invalid position' lines: $invalid"
}

echo "$("$shell" --version), the overview's gestures after a held startup:"
run without
if grep -q ': TEST FAIL C' "$t/without.log" && [ "$invalid" -gt 0 ]; then
	echo "ok   without 0009 the test sees the bug"
else
	echo "FAIL without 0009 the test does not see the bug"
	failed=$((failed + 1))
fi
run with
if grep -q ': TEST ALL PASSED$' "$t/with.log" && [ "$invalid" -eq 0 ]; then
	echo "ok   with 0009 both swipes do what they should, and nothing is logged"
else
	echo "FAIL with 0009"
	grep -A8 'JS ERROR\|Script failed' "$t/with.log" | head -40
	failed=$((failed + 1))
fi
[ $failed -eq 0 ] && echo "all ok" || echo "$failed failed"
exit $failed
