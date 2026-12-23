#!/bin/sh
# launch-handover.sh SOURCE_DIR [SHELL] [WxH] [LOGDIR]: a cold start from the launcher (launch.js) whose first window
# closes under the splash, as LibreOffice's splash screen does, in a headless GNOME Shell of the test's own
# (launch-handover.js, its automation script, says what is checked), with real windows of a GTK 4 app of the test's
# (launch-handover-app.js), D-Bus activatable through a desktop file and a service file of the test's. Fails on any
# "already disposed" or JS ERROR in the shell's log as well. SHELL as in auth-prompt.sh; WxH the tablet's 2560x1600 by
# default; the shell's log is copied to LOGDIR when given.
#
# Not run by meson: it starts a whole shell. Everything it runs is its own (a session bus and a stand-in system bus,
# the runtime directory, HOME and XDG directories in a temporary directory, settings in memory): it never touches a
# session that is running.
set -eu
src=$(cd "$1" && pwd)
shell=${2:-gnome-shell}
size=${3:-2560x1600}
logdir=${4:-}
here=$(cd "$(dirname "$0")" && pwd)
t=$(mktemp -d) || exit 1
bus=
trap 'set +e; [ -z "$bus" ] || kill "$bus" 2>/dev/null; rm -rf "${t:?}"' EXIT
mkdir "$t/home" "$t/data" "$t/config" "$t/cache" "$t/share" "$t/share/applications" "$t/share/dbus-1" \
	"$t/share/dbus-1/services"
mkdir -m 700 "$t/run"
cp -a "$src" "$t/ext"
# nothing here is looked at, so before GNOME 51 (the phones') the launch's crop goes without its shader: GNOME 48's
# Clutter (a PC's) has neither get_static_snippet nor set_uniform_float
major=$("$shell" --version | sed -n 's/^GNOME Shell \([0-9]*\).*/\1/p')
if [ "${major:-0}" -lt 51 ]; then
	sed -i -e 's/vfunc_get_static_snippet()/staticSnippet()/' \
		-e 's/^class CropEffect extends Clutter.ShaderEffect {$/&\n    set_uniform_float() {}\n/' "$t/ext/launch.js"
fi
cp "$here/launch-handover.js" "$here/launch-handover-app.js" "$t/"
cat > "$t/share/applications/vibeos.RigHandover.desktop" << EOF
[Desktop Entry]
Type=Application
Name=Handover
Exec=gjs -m $t/launch-handover-app.js
DBusActivatable=true
EOF
cat > "$t/share/dbus-1/services/vibeos.RigHandover.service" << EOF
[D-BUS Service]
Name=vibeos.RigHandover
Exec=/usr/bin/gjs -m $t/launch-handover-app.js --gapplication-service
EOF
# a system bus of the test's own, empty (the shell asks it for logind, the accounts and more, and goes on without them)
dbus-daemon --session --address="unix:path=$t/run/system_bus" --nofork --nopidfile > /dev/null 2>&1 &
bus=$!
i=0
until [ -S "$t/run/system_bus" ]; do
	i=$((i + 1))
	[ $i -lt 300 ] || { echo "launch-handover: no system bus" >&2; exit 1; }
	sleep 0.1
done
# GDK_DEBUG=no-portals: GTK asks no portal (xdg-desktop-portal, which the private bus would start)
env -i PATH=/usr/bin:/bin HOME="$t/home" XDG_RUNTIME_DIR="$t/run" XDG_DATA_HOME="$t/data" \
	XDG_CONFIG_HOME="$t/config" XDG_CACHE_HOME="$t/cache" XDG_DATA_DIRS="$t/share:/usr/local/share:/usr/share" \
	GSETTINGS_BACKEND=memory ${GSETTINGS_SCHEMA_DIR:+GSETTINGS_SCHEMA_DIR="$GSETTINGS_SCHEMA_DIR"} \
	${GI_TYPELIB_PATH:+GI_TYPELIB_PATH="$GI_TYPELIB_PATH"} ${LD_LIBRARY_PATH:+LD_LIBRARY_PATH="$LD_LIBRARY_PATH"} \
	${VIBEOS_TEST_EMULATED:+VIBEOS_TEST_EMULATED=1} ${LP_NUM_THREADS:+LP_NUM_THREADS="$LP_NUM_THREADS"} \
	LANG=C.UTF-8 NO_AT_BRIDGE=1 GTK_A11Y=none GIO_USE_VFS=local GDK_DEBUG=no-portals GDK_BACKEND=wayland \
	DBUS_SYSTEM_BUS_ADDRESS="unix:path=$t/run/system_bus" \
	dbus-run-session -- timeout -k 10 300 "$shell" --headless --wayland --no-x11 --virtual-monitor "$size" \
	--automation-script "$t/launch-handover.js" > "$t/shell.log" 2>&1 || true
# what the private bus started can outlive it for a moment: xdg-document-portal's mount on the runtime directory's
# doc goes with it (removing the directory before that fails)
i=0
while mountpoint -q "$t/run/doc" && [ $i -lt 50 ]; do
	sleep 0.2
	i=$((i + 1))
done
[ -z "$logdir" ] || cp "$t/shell.log" "$logdir/"
grep '^TEST' "$t/shell.log" || true
grep -E '^app: |vibeos: (attention|.* cannot start)' "$t/shell.log" | sed 's/^/LOG /' | head -40 || true
# nothing done to a window or an actor that is gone: GJS only logs it, out of the script's sight
if grep -q 'already disposed\|JS ERROR' "$t/shell.log"; then
	echo "TEST FAIL the shell's log: a window or an actor used after it was gone"
	grep -A6 'already disposed\|JS ERROR' "$t/shell.log" | head -40
	exit 1
fi
if grep -q '^TEST ALL PASSED' "$t/shell.log"; then
	exit 0
fi
grep -A8 'Script failed' "$t/shell.log" || tail -30 "$t/shell.log"
exit 1
