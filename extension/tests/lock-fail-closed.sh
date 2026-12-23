#!/bin/sh
# lock-fail-closed.sh SOURCE_DIR CASE [SHELL [SHOTS [WxH [DENSITY]]]]: the phone's session fails closed
# (startcover.js). A headless GNOME Shell of the test's own, in the vibeos session mode (session/gdm/vibeos.json), starts
# the whole extension from a copy changed for CASE; lock-fail-closed.js, its automation script, checks every frame it
# paints (what is checked is there), as lock-fail-closed-frames.js, which the copy loads first, records them:
#   normal        as it ships
#   slow          the phone's UI built 30 s late (VIBEOS_TEST_SLOW_S): after the startup's 15 s hold has run out
#                 (with the session mode's lockedStartup, patches/gnome-shell/0006, the stage stays hidden till then)
#   never         the phone's UI never built
#   throw-build   _build() throws after the status bar, the shade and the heads-ups, before the lock screen
#   throw-lock    the keyguard's lock() throws once it says it is showing, before its view, session mode and grab
#   throw-enable  enable() throws after the screen's geometry, the colours and the frame log
#   docked        a stand-in systemd says gnome-desktop.service is active (dock.js)
#   broken        the extension does not load (its module throws): it is never enabled
#   after-prompt  as it ships, then an admin prompt's PIN wrong twice and cancelled, asleep, awake and swiped up
#                 (the S20's lockout, 12-05: lock-fail-closed.js)
#   recovery      as it ships, then the keyguard brought back from each bad state (lock-fail-closed.js)
#   tv            as it ships with a TV beside the phone, a second virtual monitor of 1920x1080: the owner's rule for a
#                 display plugged in, locked and unlocked (tvhold.js, lock-fail-closed.js); up to an hour (the TV's
#                 launcher starts three times)
# LOCK_DEADLINE_S is 60 for never and 900 for the others (a whole start takes minutes in an emulated shell), and
# EXIT_AFTER_S 900 (the test ends first). A stand-in gnome-session takes Logout; vibeos-auth is a stand-in that knows
# the PIN 1234. SHELL as in auth-prompt.sh (/opt/gnome-mobile/bin/gnome-shell with
# GSETTINGS_SCHEMA_DIR=/opt/gnome-mobile/share/glib-2.0/schemas on a VibeOS phone); pictures go to SHOTS when given.
# WxH is the phone's 1080x2280 by default, at DENSITY 3 (VIBEOS_DENSITY). VIBEOS_TEST_SLOW=N stretches the test's own
# waits N times (an emulated shell), the keyguard's check that a bouncer came on the screen and its screen timeout.
#
# Not run by meson: it starts a whole shell. Everything it runs is its own (a session bus and a stand-in system bus,
# the runtime directory, HOME and XDG directories in a temporary directory, settings in memory): it never touches a
# session that is running.
set -eu
src=$(cd "$1" && pwd)
case=${2:?case}
shell=${3:-gnome-shell}
shots=${4:-}
size=${5:-1080x2280}
density=${6:-3}
slow_s=${VIBEOS_TEST_SLOW_S:-30}
here=$(cd "$(dirname "$0")" && pwd)
case $case in
normal | slow | never | throw-build | throw-lock | throw-enable | docked | broken | after-prompt | recovery | tv) ;;
*) echo "lock-fail-closed: no case $case" >&2; exit 2 ;;
esac
t=$(mktemp -d)
bus=
trap 'set +e; [ -z "$bus" ] || kill "$bus" 2>/dev/null; rm -rf "${t:?}"' EXIT
mkdir "$t/schemas" "$t/home" "$t/data" "$t/config" "$t/cache" "$t/shots" "$t/share" "$t/share/gnome-shell" \
	"$t/share/gnome-shell/modes" "$t/share/gnome-shell/extensions"
mkdir -m 700 "$t/run"
ext=$t/share/gnome-shell/extensions/shell@vibeos
cp -a "$src" "$ext"
cp "$src/../session/gdm/vibeos.json" "$t/share/gnome-shell/modes/"
cp "$here/lock-fail-closed.js" "$here/lock-fail-closed-frames.js" "$here/lock-fail-closed-standins.js" "$t/"
cp "$here/lock-fail-closed-frames.js" "$ext/"
cp "$src/../vibeos-launcher/data/vibeos.Shell.gschema.xml" "$t/schemas/"
glib-compile-schemas "$t/schemas"
printf '#!/bin/sh\nread -r secret\n[ "$secret" = 1234 ]\n' > "$t/vibeos-auth"
chmod 755 "$t/vibeos-auth"

# FILE ANCHOR TEXT: TEXT's lines go in after the one line of FILE that is ANCHOR, which must be there once
after() {
	[ "$(grep -cxF -- "$2" "$1")" = 1 ] || { echo "lock-fail-closed: $2 is not in $1 once" >&2; exit 1; }
	anchor=$2 text=$3 awk '{ print } $0 == ENVIRON["anchor"] { print ENVIRON["text"] }' "$1" > "$1.new"
	mv "$1.new" "$1"
}
# FILE NAME VALUE: FILE's "export const NAME = ...;" set to VALUE
constant() {
	sed -i -E "s/^(export const $2 = ).*;\$/\\1$3;/" "$1"
	grep -qx "export const $2 = $3;" "$1" || { echo "lock-fail-closed: $2 not set in $1" >&2; exit 1; }
}
# the frames recorded before anything else the extension imports
line="import './lock-fail-closed-frames.js';" awk '!done && /^import / { print ENVIRON["line"]; done = 1 } { print }' \
	"$ext/extension.js" > "$ext/extension.js.new"
mv "$ext/extension.js.new" "$ext/extension.js"
grep -qx "import './lock-fail-closed-frames.js';" "$ext/extension.js" ||
	{ echo "lock-fail-closed: no frame recorder" >&2; exit 1; }
deadline=900
# the shell's own time limit, and its virtual monitors: the phone's, and the TV's for tv
limit=1800
tv=
[ "$case" != tv ] || { limit=3600; tv='--virtual-monitor 1920x1080'; }
case $case in
slow)
	after "$ext/extension.js" '    _build() {' "        if (!this._testSlowed) {
            this._testSlowed = true;
            log('lock-fail-closed: the phone\\'s UI built in $slow_s s');
            GLib.timeout_add_seconds(GLib.PRIORITY_DEFAULT, $slow_s, () => {
                try {
                    this._build();
                } catch (e) {
                    this._failClosed('the phone\\'s UI was not built', e);
                }
                return GLib.SOURCE_REMOVE;
            });
            return;
        }" ;;
never)
	deadline=60
	after "$ext/extension.js" '    _build() {' "        log('lock-fail-closed: the phone\\'s UI never built');
        return;" ;;
throw-build)
	after "$ext/extension.js" '        overWindows(this._headsUp.layer);' \
		"        throw new Error('lock-fail-closed: _build() throws');" ;;
throw-lock)
	after "$ext/keyguard.js" '        this._lockIcon.unlocked = !this._secure;' \
		"        if (!this._testThrew) {
            this._testThrew = true;
            throw new Error('lock-fail-closed: lock() throws');
        }" ;;
throw-enable)
	after "$ext/extension.js" '        this._frameLog = new FrameLog();' \
		"        throw new Error('lock-fail-closed: enable() throws');" ;;
broken)
	after "$ext/extension.js" 'const WALLPAPER_WAIT_MS = 2000;' \
		"throw new Error('lock-fail-closed: the extension does not load');" ;;
esac
constant "$ext/startcover.js" LOCK_DEADLINE_S $deadline
constant "$ext/startcover.js" EXIT_AFTER_S 900
# an emulated shell's frames come VIBEOS_TEST_SLOW times slower: the keyguard's check that a bouncer is on the screen
# waits as much longer (keyguard.js BOUNCER_DRAWN_MS, bouncer.js APPEAR_STALLED_US), and so does the lock screen's
# screen timeout (power.js KEYGUARD_TIMEOUT_MS: 10 s, which a check and a picture between a wake and a swipe take there)
slow=${VIBEOS_TEST_SLOW:-1}
sed -i -E "s/^const BOUNCER_DRAWN_MS = ([0-9]+);/const BOUNCER_DRAWN_MS = \1 * $slow;/" "$ext/keyguard.js"
sed -i -E "s/^const APPEAR_STALLED_US = ([0-9]+);/const APPEAR_STALLED_US = \1 * $slow;/" "$ext/bouncer.js"
sed -i -E "s/^const KEYGUARD_TIMEOUT_MS = ([0-9]+);/const KEYGUARD_TIMEOUT_MS = \1 * $slow;/" "$ext/power.js"
grep -q "^const BOUNCER_DRAWN_MS = [0-9]* \* $slow;" "$ext/keyguard.js" &&
	grep -q "^const APPEAR_STALLED_US = [0-9]* \* $slow;" "$ext/bouncer.js" &&
	grep -q "^const KEYGUARD_TIMEOUT_MS = [0-9]* \* $slow;" "$ext/power.js" ||
	{ echo "lock-fail-closed: the bouncer's checks and the lock screen's timeout not stretched" >&2; exit 1; }
sed -i -E "s#^const GP_AUTH = \[.*\];\$#const GP_AUTH = ['$t/vibeos-auth'];#" "$ext/secret.js"
grep -qF "const GP_AUTH = ['$t/vibeos-auth'];" "$ext/secret.js" || { echo "lock-fail-closed: GP_AUTH not set" >&2; exit 1; }

dbus-daemon --session --address="unix:path=$t/run/system_bus" --nofork --nopidfile >/dev/null 2>&1 &
bus=$!
sleep 0.5
# the stand-ins on the shell's own session bus (dbus-run-session's), started before it and answering (the docked one's
# questions asked once too: the extension gives systemd 2 s for each, which an emulated stand-in's first answer took)
ready='gjs -m "$1/lock-fail-closed-standins.js" "$1/logout.log" "$2" &
	i=0
	until gdbus call --session --dest org.gnome.SessionManager --object-path /org/gnome/SessionManager \
		--method org.gnome.SessionManager.IsInhibited 0 > /dev/null 2>&1 &&
		{ [ "$2" != docked ] || gdbus call --system --dest org.freedesktop.systemd1 \
		--object-path /org/freedesktop/systemd1/unit/gnome_2ddesktop_2eservice \
		--method org.freedesktop.DBus.Properties.Get org.freedesktop.systemd1.Unit ActiveState > /dev/null 2>&1; }; do
		i=$((i + 1))
		[ $i -lt 300 ] || { echo "lock-fail-closed: no stand-ins" >&2; exit 1; }
		sleep 0.2
	done
	shift 2
	exec "$@"'
env -i PATH=/usr/bin:/bin HOME="$t/home" XDG_RUNTIME_DIR="$t/run" XDG_DATA_HOME="$t/data" \
	XDG_CONFIG_HOME="$t/config" XDG_CACHE_HOME="$t/cache" XDG_STATE_HOME="$t/home/.local/state" \
	XDG_DATA_DIRS="$t/share:/usr/local/share:/usr/share" \
	GSETTINGS_BACKEND=memory GSETTINGS_SCHEMA_DIR="$t/schemas${GSETTINGS_SCHEMA_DIR:+:$GSETTINGS_SCHEMA_DIR}" \
	${GI_TYPELIB_PATH:+GI_TYPELIB_PATH="$GI_TYPELIB_PATH"} ${LD_LIBRARY_PATH:+LD_LIBRARY_PATH="$LD_LIBRARY_PATH"} \
	${VIBEOS_TEST_SLOW:+VIBEOS_TEST_SLOW="$VIBEOS_TEST_SLOW"} \
	LANG=C.UTF-8 NO_AT_BRIDGE=1 GIO_USE_VFS=local GDK_DEBUG=no-portals VIBEOS_DENSITY="$density" LOCK_CASE="$case" \
	LOCK_SHOTS_DIR="$t/shots" DBUS_SYSTEM_BUS_ADDRESS="unix:path=$t/run/system_bus" \
	dbus-run-session -- sh -c "$ready" sh "$t" "$case" \
	timeout -k 10 $limit "$shell" --headless --wayland --no-x11 --mode=vibeos --virtual-monitor "$size" $tv \
	--automation-script "$t/lock-fail-closed.js" > "$t/shell.log" 2>&1 || echo "shell exit $?" >> "$t/shell.log"
[ -z "$shots" ] || { mkdir -p "$shots" && cp "$t"/shots/*.png "$t/shell.log" "$shots/" 2>/dev/null || true; }
grep '^TEST\|lock-fail-closed:\|vibeos: no lock\|vibeos: .*screen stays covered\|the session ends\|shell exit' \
	"$t/shell.log" || true
# displays coming and going (tv): no libmutter critical. Two are known and fixed by this tree's patches, and allowed
# only from a mobile shell built before them (the list of mutter patches beside it, PREFIX/share/vibeos/mutter-patches
# from build-mobile.sh, without mutter's 0008; the shell's 0007 came with it):
# - meta_display_get_monitor_geometry's, for a display gone: the overview builds its views before it connects its own
#   'monitors-changed', so at the first change the backgrounds of a display just gone (the TV held off as the shell
#   starts) are made again for it before their view goes (patches/gnome-shell/0007)
# - meta_window_set_stack_position_no_sync's, as the TV's launcher starts: mutter raises a window going fullscreen
#   before it is shown, in no stack yet, beside the phone's launcher (patches/mutter/0008)
if [ "$case" = tv ]; then
	list=$(dirname "$(dirname "$(command -v "$shell" || echo "$shell")")")/share/vibeos/mutter-patches
	grep 'libmutter-CRITICAL' "$t/shell.log" > "$t/criticals" || true
	if ! grep -qxF 0008-window-a-window-not-shown-yet-is-not-raised-as-it-goes-fullscreen.patch "$list" 2>/dev/null; then
		grep -vF -e "meta_display_get_monitor_geometry: assertion 'monitor >= 0 && monitor < n_logical_monitors' failed" \
			-e "meta_window_set_stack_position_no_sync: assertion 'window->stack_position >= 0' failed" \
			"$t/criticals" > "$t/criticals-left" || true
		echo "TEST INFO tv: $(($(wc -l < "$t/criticals") - $(wc -l < "$t/criticals-left"))) known libmutter criticals" \
			"allowed: $list has not got mutter's 0008"
		mv "$t/criticals-left" "$t/criticals"
	fi
	if [ -s "$t/criticals" ]; then
		cat "$t/criticals"
		echo "TEST FAIL tv: libmutter's criticals"
		exit 1
	fi
fi
if grep -q '^TEST ALL PASSED' "$t/shell.log"; then
	exit 0
fi
grep -A8 'JS ERROR\|Script failed' "$t/shell.log" || tail -30 "$t/shell.log"
exit 1
