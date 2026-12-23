#!/bin/sh
# volume-keys.sh SOURCE_DIR: the volume keys from mutter's key bindings to the sink's volume, through the real volume
# dialog (volume.js), its grabs (volumegrabs.js) and the chord with the power key (chord.js, keyrepeat.js), against
# stand-ins for mutter's bindings, the shell's D-Bus service, gnome-settings-daemon's media keys and a sink whose
# server answers each step late. No key reaches any input device. GNOME Shell's own modules and the dialog's drawing are
# stand-ins (written here), GLib and Gio are real; the animations run on a frame clock of the test's own. Then, where
# dconf is installed, gnome-settings-daemon's part again with dconf as the settings' store and the stand-in told of the
# changes by another process, as dconf tells it (volume-keys-listen.js).
set -eu
src=$1
here=$(cd "$(dirname "$0")" && pwd)
t=$(mktemp -d)
trap 'rm -rf "${t:?}"' EXIT
mkdir "$t/schemas" "$t/run"
chmod 700 "$t/run"
cp "$here/volume-keys.js" "$here/volume-keys-listen.js" "$t/"
for f in volume.js volumegrabs.js chord.js keyrepeat.js motion.js; do
	sed -E -e "s#'gi://(Clutter|GObject|Gvc|Meta|Shell|St)'#'./gi-\1.js'#" \
	    -e "s#'resource:///org/gnome/shell/ui/status/volume.js'#'./shell-volume.js'#" \
	    -e "s#'resource:///org/gnome/shell/(ui|misc)/([a-z]+\.js)'#'./\2'#" "$src/$f" > "$t/$f"
done
# under emulation (VIBEOS_TEST_EMULATED: the arm64 package build under qemu-user) every time is stretched four times:
# the copies' own (their *_MS constants) and the test's waits
if [ -n "${VIBEOS_TEST_EMULATED:-}" ]; then
	sed -i -E 's/^(const [A-Z_]+_MS = )(.+);$/\1(\2) * 4;/' "$t/volume.js" "$t/chord.js" "$t/keyrepeat.js"
	grep -q '^const ECHO_MS = (1000) \* 4;$' "$t/volume.js" && grep -q '^const COMBINE_MS = (150) \* 4;$' "$t/chord.js" ||
		{ echo "volume-keys.sh: the handlers' times were not stretched" >&2; exit 1; }
fi

# the stand-ins: GNOME Shell's modules as far as volume.js, chord.js and motion.js use them, from env.js's state
cat > "$t/env.js" <<'EOF2'
// what the stand-ins share with the test
export const state = {event: null, control: null, buzzes: 0, frames: new Set(), modalCount: 0, dbus: null};
export class Emitter {
    connect(signal, fn) {
        (this._handlers ??= []).push({id: (this._nextId = (this._nextId ?? 0) + 1), signal, fn});
        return this._nextId;
    }

    disconnect(id) {
        this._handlers = (this._handlers ?? []).filter(h => h.id !== id);
    }

    emit(signal, ...args) {
        for (const h of [...(this._handlers ?? [])].filter(x => x.signal === signal))
            h.fn(this, ...args);
    }
}
EOF2
cat > "$t/gi-GObject.js" <<'EOF2'
export default {registerClass: klass => klass};
EOF2
cat > "$t/gi-Gvc.js" <<'EOF2'
export default {MixerStreamState: {RUNNING: 2}, MixerControlState: {READY: 1}};
EOF2
cat > "$t/gi-Meta.js" <<'EOF2'
export default {
    KeyBindingFlags: {NONE: 0, TRIGGER_RELEASE: 1 << 7},
    KeyBindingAction: {NONE: 0},
    external_binding_name_for_action: action => `external-grab-${action}`,
};
EOF2
cat > "$t/gi-Shell.js" <<'EOF2'
export default {ActionMode: {NONE: 0, NORMAL: 1, POPUP: 1 << 4, ALL: ~0}, Screenshot: class {}};
EOF2
# the frame clock: every timeline gets a frame each 16 ms of GLib's own clock
cat > "$t/gi-Clutter.js" <<'EOF2'
import GLib from 'gi://GLib';
import {Emitter, state} from './env.js';

class Actor extends Emitter {
    constructor(props = {}) {
        super();
        this.mapped = false;
        Object.assign(this, props);
    }

    show() {}

    hide() {}

    destroy() {
        this.emit('destroy');
    }
}

class Timeline extends Emitter {
    start() {
        this._last = GLib.get_monotonic_time();
        this._id = GLib.timeout_add(GLib.PRIORITY_DEFAULT, 16, () => {
            const now = GLib.get_monotonic_time();
            this._delta = (now - this._last) / 1000;
            this._last = now;
            this.emit('new-frame');
            return GLib.SOURCE_CONTINUE;
        });
        state.frames.add(this);
    }

    get_delta() {
        return this._delta;
    }

    stop() {
        if (this._id)
            GLib.source_remove(this._id);
        this._id = 0;
        state.frames.delete(this);
    }

    run_dispose() {}
}

export default {
    Actor, Timeline,
    PanGesture: class extends Emitter {},
    PanAxis: {Y: 1},
    PickMode: {REACTIVE: 1},
    EventType: {KEY_PRESS: 1, KEY_RELEASE: 2, BUTTON_PRESS: 3, TOUCH_BEGIN: 4},
    EventFlags: {FLAG_REPEATED: 1},
    EVENT_STOP: true,
    EVENT_PROPAGATE: false,
    KEY_AudioLowerVolume: 0x1008ff11,
    KEY_AudioRaiseVolume: 0x1008ff13,
    KEY_Escape: 0xff1b,
    get_current_event: () => state.event,
};
EOF2
cat > "$t/gi-St.js" <<'EOF2'
import {Emitter} from './env.js';

class Widget extends Emitter {
    constructor(props = {}) {
        super();
        this.mapped = false;
        this.visible = true;
        Object.assign(this, props);
    }

    add_child(child) {
        child._parent = this;
    }

    add_action() {}

    set_child(child) {
        this.child = child;
    }

    set_position(x, y) {
        this.x = x;
        this.y = y;
    }

    set_size(w, h) {
        this.width = w;
        this.height = h;
    }

    contains() {
        return false;
    }

    queue_repaint() {}

    destroy() {
        this.emit('destroy');
    }
}

export default {Widget, Button: class extends Widget {}, ButtonMask: {PRIMARY: 1}};
EOF2
cat > "$t/main.js" <<'EOF2'
import {state} from './env.js';

export const layoutManager = {
    primaryMonitor: {x: 0, y: 0, width: 1080, height: 2280},
    uiGroup: {add_child() {}, set_child_above_sibling() {}},
};
export const wm = {
    _allowedKeybindings: {},
    allowKeybinding(name, modes) {
        this._allowedKeybindings[name] = modes;
    },
};
export let shellDBusService = null;
export function setShellDBusService(dbus) {
    shellDBusService = dbus;
}
export let modalCount = 0;
export function pushModal() {
    return null;
}
export function popModal() {}
state.main = {wm};
EOF2
cat > "$t/shell-volume.js" <<'EOF2'
import {state} from './env.js';

export const getMixerControl = () => state.control;
EOF2
cat > "$t/icons.js" <<'EOF2'
import St from './gi-St.js';

export class Canvas extends St.Widget {}
export class VectorIcon extends St.Widget {
    setColor() {}
}
export function paintIcon() {}
EOF2
cat > "$t/palette.js" <<'EOF2'
export const Color = new Proxy({}, {get: () => [0, 0, 0]});
export const rgba = () => 'rgba(0, 0, 0, 1)';
export const cogl = () => null;
export function setSource() {}
export function themed(actor, fn, now = true) {
    if (now)
        fn();
}
EOF2
cat > "$t/haptics.js" <<'EOF2'
import {state} from './env.js';

export function vibrate() {
    state.buzzes++;
}
EOF2
printf "export function raiseToTop() {}\n" > "$t/endmark.js"
# the Top shade's sculpted looks (qsskin.js, shellthemes.js, volumeskin.js): none chosen here, as the theme's dialog
printf "export const prebake = () => () => {};\nexport const skinOf = () => null;\n" > "$t/qsskin.js"
printf "export const shadeLook = () => 'vibeos';\nexport const watchShadeLook = () => () => {};\n" > "$t/shellthemes.js"
printf "export class VolumeSkin {}\n" > "$t/volumeskin.js"
printf "export const _ = s => s;\nexport const pgettext = (c, s) => s;\n" > "$t/l10n.js"
printf "export function openSettings() {}\n" > "$t/settings.js"
printf "export function sounds() {\n    return {setMixer() {}, volumeChanged() {}};\n}\n" > "$t/sounds.js"
printf "export const HEIGHT = 2280;\nexport const SCALE = 3;\nexport const TABLET = false;\nexport const px = v => v;\nexport function screenPixels() {}\n" > "$t/units.js"
printf "export const captureScreenshot = async () => {};\n" > "$t/screenshot.js"
printf "export const overWindows = () => {};\n" > "$t/scanout.js"

# the settings the copies read: the sound's, the keys' autorepeat (keyrepeat.js) and gnome-settings-daemon's volume keys
# (volumegrabs.js changes them to have it grab the keys again), the test's own, whatever the machine has installed
cat > "$t/schemas/test.gschema.xml" <<'EOF2'
<schemalist>
  <schema id="org.gnome.desktop.sound" path="/org/gnome/desktop/sound/">
    <key name="allow-volume-above-100-percent" type="b"><default>false</default></key>
  </schema>
  <schema id="org.gnome.desktop.peripherals.keyboard" path="/org/gnome/desktop/peripherals/keyboard/">
    <key name="repeat" type="b"><default>true</default></key>
    <key name="delay" type="u"><default>500</default></key>
    <key name="repeat-interval" type="u"><default>30</default></key>
  </schema>
  <schema id="org.gnome.settings-daemon.plugins.media-keys" path="/org/gnome/settings-daemon/plugins/media-keys/">
    <key name="volume-down" type="as"><default>[]</default></key>
    <key name="volume-up" type="as"><default>[]</default></key>
    <key name="volume-down-quiet" type="as"><default>[]</default></key>
    <key name="volume-up-quiet" type="as"><default>[]</default></key>
    <key name="volume-down-precise" type="as"><default>[]</default></key>
    <key name="volume-up-precise" type="as"><default>[]</default></key>
  </schema>
</schemalist>
EOF2
glib-compile-schemas "$t/schemas"
# nothing of the session's: no GVFS daemon, the runtime directory and the settings the test's own
export GSETTINGS_SCHEMA_DIR="$t/schemas" GIO_USE_VFS=local XDG_RUNTIME_DIR="$t/run" XDG_CONFIG_HOME="$t/config"
GSETTINGS_BACKEND=memory dbus-run-session -- gjs -m "$t/volume-keys.js"
# dconf, as on a phone: its service started on the test's own bus, its database in the test's directory
dconf_module=$(ls /usr/lib/*/gio/modules/libdconfsettings.so /usr/lib/gio/modules/libdconfsettings.so 2>/dev/null |
	head -n 1 || true)
dconf_service=$(ls /usr/libexec/dconf-service /usr/lib/dconf/dconf-service 2>/dev/null | head -n 1 || true)
if [ -n "$dconf_module" ] && [ -n "$dconf_service" ]; then
	GSETTINGS_BACKEND=dconf dbus-run-session -- gjs -m "$t/volume-keys.js" dconf
else
	echo "skip gnome-settings-daemon told through dconf: dconf is not installed"
fi
