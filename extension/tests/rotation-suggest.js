// Android's rotation suggestion, on copies of rotation.js with stand-ins for GNOME Shell (rotation-suggest.sh), the
// accelerometer a stand-in iio-sensor-proxy and the panel a stand-in mutter DisplayConfig:
//
//   corner   the corner that is bottom-right as the phone is held, and the turn of the phone in the button, for every
//            way the panel is and every other way the phone is held (suggestion())
//   claim    the accelerometer claimed only while the button may show: the user's orientation lock on, an app that
//            follows the phone in front, the panel let go, the screen on, unlocked, the phone's own panel alone, touch
//            mode; let go with any of those gone (the screen off, the AOD, locked, home, an app with an orientation of
//            its own, the panel still turned back from one, a TV plugged in, a TV alone, a mouse, the lock turned off)
//            and claimed again as they come back
//   show     the phone turned the other way: the button, in its corner; turned back: gone at once; lying flat: none,
//            and one there goes at once; a phone upside down: none
//   timeout  gone after SUGGEST_MS (600 ms here), faded; not again while the phone is held the same way, again once it
//            is held another way and back
//   tap      the panel turned the way the phone is held, at once; the orientation lock stays on; the button gone, and
//            not offered again for the way the panel now is; held as before again: offered from the new way (the shot
//            of a landscape screen turned back upright: top right)
//   lock     the lock screen: the button gone at once, the accelerometer let go
//   tablet   a tablet upside down: offered (a tablet turns four ways), top left, a half turn; at home too
//   off      destroyed: nothing claimed, the button gone
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import System from 'system';

import {Emitter, Main, Sensor, Touchscreen, Win, app} from './rotation-tag-stand-ins.js';
import {buttons} from './rotatebutton.js';

let failures = 0;
function check(name, ok, detail = '') {
    print(ok ? 'PASS' : 'FAIL', name, detail);
    if (!ok)
        failures++;
}

const FOLLOW = -1;              // rotation.js's: the panel follows the phone (nothing holds it)
const NORMAL = 0, LANDSCAPE = 3;

// ---- the phone's screen: one workspace, a monitor manager, the layout's monitors -------------------------------
const windows = [];
const display = new Emitter();
display.list_all_windows = () => [...windows];
display.sort_windows_by_stacking = list => [...list];
const monitorManager = new Emitter();
monitorManager.panel_orientation_managed = true;   // touch mode
const screen = {panelOn: true, tv: false};         // the phone's panel on; a TV plugged in
monitorManager.get_monitors = () => [
    {is_builtin: () => true, get_connector: () => 'DSI-1'},
    ...screen.tv ? [{is_builtin: () => false, get_connector: () => 'HDMI-A-1'}] : [],
];
monitorManager.get_monitor_for_connector = c => c === 'DSI-1' ? screen.panelOn ? 0 : -1 : screen.panelOn ? 1 : 0;
globalThis.global = {
    display,
    window_manager: new Emitter(),
    backend: {get_monitor_manager: () => monitorManager},
    workspace_manager: {get_active_workspace: () => ({list_windows: () => windows.filter(w => !w.minimized)})},
    // the windows a turn covers (home's; turn.js is a stand-in that covers nothing)
    get_window_actors: () => [],
};
const PHONE = {x: 0, y: 0, width: 1080, height: 2280};
const TV = {x: 1080, y: 0, width: 1920, height: 1080};
// mutter's panel (DisplayConfig, below): its transform and the turns applied to it
const panel = {transform: 0, serial: 1, applied: []};
// the phone's screen as the shell lays it out: landscape when the panel is turned a quarter (panel, below)
function layout() {
    const phone = panel.transform % 2 ? {...PHONE, width: PHONE.height, height: PHONE.width} : PHONE;
    Main.layoutManager.monitors = [...screen.panelOn ? [phone] : [], ...screen.tv ? [TV] : []];
    Main.layoutManager.emit('monitors-changed');
}
Main.layoutManager.monitors = [PHONE];

const settle = () => {
    while (GLib.MainContext.default().iteration(false))
        ;
};
// waits are 4 times as long in an emulated (qemu) build
const SLOW = GLib.getenv('VIBEOS_TEST_EMULATED') ? 4 : 1;
function spin(ms) {
    return new Promise(resolve => GLib.timeout_add(GLib.PRIORITY_DEFAULT, ms * SLOW, () => {
        resolve();
        return GLib.SOURCE_REMOVE;
    }));
}
// COND() once it holds, or false after MS
async function until(cond, ms = 2000) {
    const end = GLib.get_monotonic_time() + ms * SLOW * 1000;
    for (;;) {
        settle();
        if (cond())
            return true;
        if (GLib.get_monotonic_time() > end)
            return false;
        await new Promise(resolve => GLib.timeout_add(GLib.PRIORITY_DEFAULT, 20, () => {
            resolve();
            return GLib.SOURCE_REMOVE;
        }));
    }
}

// ---- iio-sensor-proxy: who claims, the reading ----------------------------------------------------------------
const bus = Gio.DBus.system;             // the test's own (dbus-run-session's)
const SENSOR_XML = `<node><interface name="net.hadess.SensorProxy">
  <method name="ClaimAccelerometer"/><method name="ReleaseAccelerometer"/>
  <property name="HasAccelerometer" type="b" access="read"/>
  <property name="AccelerometerOrientation" type="s" access="read"/>
  <property name="AccelerometerTilt" type="s" access="read"/>
</interface></node>`;
const sensor = {reading: 'normal', tilt: 'vertical', claims: [], releases: [], vanished: []};
const sensorIface = Gio.DBusExportedObject.wrapJSObject(SENSOR_XML, {
    ClaimAccelerometerAsync(_params, invocation) {
        const sender = invocation.get_sender();
        sensor.claims.push(sender);
        Gio.bus_watch_name_on_connection(bus, sender, Gio.BusNameWatcherFlags.NONE, null,
            () => sensor.vanished.push(sender));
        invocation.return_value(null);
    },
    ReleaseAccelerometerAsync(_params, invocation) {
        sensor.releases.push(invocation.get_sender());
        invocation.return_value(null);
    },
    get HasAccelerometer() {
        return true;
    },
    get AccelerometerOrientation() {
        return sensor.reading;
    },
    get AccelerometerTilt() {
        return sensor.tilt;
    },
});
sensorIface.export(bus, '/net/hadess/SensorProxy');
await new Promise(resolve => Gio.bus_own_name_on_connection(bus, 'net.hadess.SensorProxy', Gio.BusNameOwnerFlags.NONE,
    () => resolve(), null));
const claimed = () => sensor.claims.filter(c => !sensor.vanished.includes(c) && !sensor.releases.includes(c)).length;

// ---- mutter's DisplayConfig: the panel's transform, and the turns applied ---------------------------------------
const STATE_TYPE = '(ua((ssss)a(siiddada{sv})a{sv})a(iiduba(ssss)a{sv})a{sv})';
const DISPLAY_XML = `<node><interface name="org.gnome.Mutter.DisplayConfig">
  <method name="GetCurrentState"><arg name="serial" type="u" direction="out"/>
    <arg name="monitors" type="a((ssss)a(siiddada{sv})a{sv})" direction="out"/>
    <arg name="logical_monitors" type="a(iiduba(ssss)a{sv})" direction="out"/>
    <arg name="properties" type="a{sv}" direction="out"/></method>
  <method name="ApplyMonitorsConfig"><arg name="serial" type="u" direction="in"/>
    <arg name="method" type="u" direction="in"/><arg name="logical_monitors" type="a(iiduba(ssa{sv}))" direction="in"/>
    <arg name="properties" type="a{sv}" direction="in"/></method>
</interface></node>`;
const SPEC = ['DSI-1', 'vendor', 'product', 'serial'];
const displayIface = Gio.DBusExportedObject.wrapJSObject(DISPLAY_XML, {
    GetCurrentStateAsync(_params, invocation) {
        invocation.return_value(new GLib.Variant(STATE_TYPE, [panel.serial,
            [[SPEC, [['1080x2280@60', 1080, 2280, 60, 3, [3], {'is-current': new GLib.Variant('b', true)}]], {}]],
            [[0, 0, 3, panel.transform, true, [SPEC], {}]], {}]));
    },
    ApplyMonitorsConfigAsync(params, invocation) {
        const [, method, logical] = params;
        const transform = logical[0][3];
        panel.applied.push({method, transform});
        panel.transform = transform;
        panel.serial++;
        invocation.return_value(null);
        // the shell's layout follows the new configuration
        GLib.idle_add(GLib.PRIORITY_DEFAULT, () => {
            layout();
            return GLib.SOURCE_REMOVE;
        });
    },
});
const session = Gio.DBus.session;
displayIface.export(session, '/org/gnome/Mutter/DisplayConfig');
await new Promise(resolve => Gio.bus_own_name_on_connection(session, 'org.gnome.Mutter.DisplayConfig',
    Gio.BusNameOwnerFlags.NONE, () => resolve(), null));

// the reading changes as iio-sensor-proxy says it does; the rule has a moment to read it, claim, read the panel
async function hold(reading) {
    sensor.reading = reading;
    sensorIface.emit_property_changed('AccelerometerOrientation', new GLib.Variant('s', reading));
    sensorIface.flush();
    await spin(250);
}
// the phone laid on the table or lifted: iio-sensor-proxy keeps the orientation it had and says face-up in the tilt
async function lay(tilt) {
    sensor.tilt = tilt;
    sensorIface.emit_property_changed('AccelerometerTilt', new GLib.Variant('s', tilt));
    sensorIface.flush();
    await spin(250);
}
async function settled() {
    settle();
    await spin(350);
}

// ---- a rule following the phone; the holds set what is wanted, as rotation.js's do, and turn nothing -----------
function rotation(Rotation) {
    const r = Object.create(Rotation.prototype);
    Object.assign(r, {
        _sensor: new Sensor(), _touchscreen: new Touchscreen(false), _tracker: null, _keyguard: null, _home: null,
        _prompts: null, _held: false, _wanted: FOLLOW, _forced: false, _busy: false, _again: false, _resyncId: 0,
        _syncId: 0, _starting: null, _startingId: 0, _destroyedAt: 0, _settleId: 0, _waits: new Map(), _nextWait: 0,
        _canInhibit: false, _lastNote: null, _spent: new WeakMap(), _turns: null, _power: null, _followTo: null,
        _turnSettleId: 0, _turnQueue: Promise.resolve(), _naturalLandscape: false, _suggestWatch: null,
        _reading: null, _panelNow: null, _panelReads: 0, _offered: null, _button: null, _suggestId: 0,
    });
    r._tracker = {get_window_app: win => win?.app ?? null};
    // mutter's last reading: none (its tracking is held by the lock: it reads nothing meanwhile)
    r._sensor.get_orientation = () => 0;
    // the layout's monitors, as the constructor connects them
    Main.layoutManager.connectObject('monitors-changed', () => r._monitorsChanged(), r);
    for (const [method, wanted] of [['hold', NORMAL], ['holdPortrait', NORMAL], ['holdSideways', LANDSCAPE],
        ['release', FOLLOW]]) {
        r[method] = () => {
            r._wanted = wanted;
        };
    }
    // a phone's home is upright, a tablet's follows the phone (rotation.js holdHome)
    r.holdHome = () => {
        r._wanted = r.tablet ? FOLLOW : NORMAL;
    };
    const keyguard = new Emitter();
    keyguard.showing = false;
    r.keyguard = keyguard;
    r.follow(keyguard, {isHome: () => false});
    const power = new Emitter();
    power.interactive = true;
    r.power = power;
    r.setPower(power);
    settle();
    return r;
}
const button = () => buttons.at(-1) ?? null;
const shown = () => !!button()?.shown;
const where = () => button() ? `${button().calls.join(', ')}; claimed ${claimed()}` : `no button; claimed ${claimed()}`;
function lockScreen(r, showing) {
    r.keyguard.showing = showing;
    r.keyguard.emit('changed');
}
function screenOn(r, on) {
    r.power.interactive = on;
    r.power.emit('state-changed');
}

// ---- the corner and the turn (suggestion) ----------------------------------------------------------------------
const phone = await import('./rotation-phone.js');
const CORNERS = ['top left', 'top right', 'bottom right', 'bottom left'];
// [current, target, corner, angle]: the panel at t0 (portrait) with the phone turned left (right side up, t3): bottom
// left, clockwise; turned right (t1): top right, anticlockwise; a landscape panel (t3) and the phone turned back
// upright (t0): top right (the owner's shots); t1 and upright: bottom left; a tablet upside down: top left, a half turn
for (const [current, target, corner, angle] of [[0, 3, 3, 90], [0, 1, 1, -90], [3, 0, 1, -90], [1, 0, 3, 90],
    [0, 2, 0, 180], [2, 0, 0, 180], [1, 2, 1, -90], [2, 1, 3, 90], [3, 2, 3, 90], [1, 3, 0, 180], [3, 1, 0, 180],
    [2, 3, 1, -90]]) {
    const s = phone.suggestion(current, target);
    check(`corner: t${current} held for t${target}: ${CORNERS[corner]}, ${angle} degrees`,
        s.corner === corner && s.angle === angle, `${CORNERS[s.corner]}, ${s.angle}`);
}

// ---- a phone -----------------------------------------------------------------------------------------------------
// COND() comes to hold (within 2 s, 8 s emulated); a state that is to stay is checked after a wait instead
async function expect(name, cond) {
    check(name, await until(cond), where());
}
async function stays(name, cond) {
    await settled();
    check(name, cond(), where());
}
const at = (corner, angle) => () => shown() && button().corner === corner && button().angle === angle;
const last = call => () => button()?.calls.at(-1) === call;

windows.push(new Win('a browser', app()));
const r = rotation(phone.Rotation);
await stays('claim: the orientation lock off: nothing claimed, no button', () => claimed() === 0 && !shown());
r._touchscreen.set_boolean('orientation-lock', true);
await expect('claim: the lock on, an app that follows the phone in front: claimed', () => claimed() === 1);
await stays('show: held as the panel is: no button', () => !shown());

await hold('right-up');                          // turned left
await expect('show: turned left (right side up) on a portrait panel: the button, bottom left, turning clockwise',
    at(3, 90));
await hold('normal');
await expect('show: turned back: gone at once', () => !shown() && last('gone')());
await hold('left-up');                           // turned right
await expect('show: turned right (left side up): top right, anticlockwise', at(1, -90));
await hold('undefined');                         // laid on the table
await expect('show: lying flat: gone at once', () => !shown() && last('gone')());
await hold('bottom-up');
await stays('show: a phone upside down: none', () => !shown());
await hold('normal');
// flat on a table with the orientation it was laid down in (the S10e: right-up, face-up)
await hold('right-up');
await expect('flat: held turned: the button', at(3, 90));
await lay('face-up');
await expect('flat: laid on the table with that orientation: gone at once', () => !shown() && last('gone')());
await hold('left-up');
await stays('flat: a stale reading while it lies flat: none', () => !shown());
await lay('vertical');
await expect('flat: picked up the way it was: the button again', at(1, -90));
await lay('face-down');
await expect('flat: face down: gone', () => !shown());
await lay('vertical');
await hold('normal');

// the timeout (SUGGEST_MS, rotation-suggest.sh)
await hold('right-up');
await expect('timeout: shown', at(3, 90));
await expect('timeout: gone after SUGGEST_MS, faded', () => !shown() && last('fade')());
const calls = button().calls.length;
display.emit('restacked');
await stays('timeout: not again while held the same way (a restack)', () => !shown() &&
    button().calls.length === calls);
await hold('normal');
await hold('right-up');
await expect('timeout: held another way and back: again', at(3, 90));

// the lock screen, the screen off, home, an app with an orientation of its own, a TV, a mouse, the lock off
lockScreen(r, true);
await expect('lock: the lock screen: gone at once, the accelerometer let go', () => !shown() && claimed() === 0 &&
    last('gone')());
lockScreen(r, false);
await expect('lock: unlocked, still turned: claimed, the button again', () => claimed() === 1 && shown());
screenOn(r, false);                              // the screen off, or the AOD
await expect('claim: the screen off (or the AOD): let go, no button', () => claimed() === 0 && !shown());
screenOn(r, true);
await expect('claim: the screen on: claimed again', () => claimed() === 1);
windows[0].minimized = true;                     // home: upright on a phone
display.emit('restacked');
await expect('claim: home on a phone (held upright): let go', () => claimed() === 0 && !shown());
windows[0].minimized = false;
const game = new Win('a game', app('landscape'));
windows.push(game);
display.emit('restacked');
await expect('claim: an app with an orientation of its own: let go', () => claimed() === 0 && !shown());
windows.pop();
display.emit('restacked');
await expect('claim: back to the app that follows the phone: claimed', () => claimed() === 1);
r._held = true;                                  // the panel still being turned back from the game's hold
display.emit('restacked');
await expect('claim: the panel still held (turned back from a game): let go', () => claimed() === 0);
r._letGo();                                      // turned back, let go
await expect('claim: let go: claimed again', () => claimed() === 1);
screen.tv = true;
layout();
await expect('claim: a TV plugged in: let go, no button', () => claimed() === 0 && !shown());
screen.panelOn = false;
layout();
await stays('claim: a TV alone (the phone\'s panel off): none', () => claimed() === 0 && !shown());
screen.panelOn = true;
screen.tv = false;
layout();
await expect('claim: the phone\'s panel alone again: claimed', () => claimed() === 1);
monitorManager.panel_orientation_managed = false;    // a mouse: no touch mode
monitorManager.emit('notify::panel-orientation-managed');
await expect('claim: a mouse (no touch mode): let go', () => claimed() === 0);
monitorManager.panel_orientation_managed = true;
monitorManager.emit('notify::panel-orientation-managed');
await expect('claim: touch mode again: claimed', () => claimed() === 1);

// the tap
await hold('normal');
await hold('right-up');
await expect('tap: shown', at(3, 90));
const locks = r._touchscreen.sets.length;
button().onTap();
await expect('tap: the panel turned to t3 at once, as a temporary config', () =>
    panel.applied.at(-1)?.transform === 3 && panel.applied.at(-1)?.method === 1);
check('tap: the orientation lock stays on, untouched', r._touchscreen.lock === true &&
    r._touchscreen.sets.length === locks, JSON.stringify(r._touchscreen.sets.slice(locks)));
await stays('tap: the button gone, still claimed, not offered for the way the panel is now', () => !shown() &&
    claimed() === 1 && r._panelNow === 3);
await hold('normal');                            // a landscape screen, the phone upright again
await expect('tap: upright again under the landscape screen: offered, top right (the owner\'s shot)', at(1, -90));
const applied = panel.applied.length;
await hold('right-up');
await expect('tap: held as the panel now is: gone', () => !shown());
await stays('tap: ... and nothing turned', () => panel.applied.length === applied);

// the tapped way kept, as Android's user rotation: home and the lock screen upright on a phone, every app that follows
// the phone back in it, until a tap turns it upright or the lock is turned off. The holds really turn the panel here.
const holds = {};
for (const m of ['hold', 'holdPortrait', 'holdSideways', 'release', 'holdHome']) {
    holds[m] = r[m];
    delete r[m];
}
Object.assign(r, {_canInhibit: true});
Object.assign(r._sensor, {inhibit_tracking() {}, uninhibit_tracking() {}});
const lastTurn = () => panel.applied.at(-1)?.transform;
check('locked: the tap left the panel landscape (t3), held for apps', panel.transform === 3 && r._lockedTo === 3,
    `t${panel.transform}, ${r._lockedTo}`);
let turns = panel.applied.length;
const turnedTo = (to, held) => () => panel.applied.length === turns + 1 && lastTurn() === to && r._held === held;
windows[0].minimized = true;                     // home
display.emit('restacked');
await expect('locked: home on a phone: upright', turnedTo(0, true));
turns = panel.applied.length;
windows[0].minimized = false;                    // back to the app
display.emit('restacked');
await expect('locked: the app again: back in the tapped way, landscape (t3), let go', turnedTo(3, false));
turns = panel.applied.length;
lockScreen(r, true);
await expect('locked: the lock screen: upright', turnedTo(0, true));
turns = panel.applied.length;
lockScreen(r, false);
await expect('locked: unlocked: landscape again', turnedTo(3, false));
const before = panel.applied.length;
windows.push(new Win('a mail app', app()));
display.emit('restacked');
await stays('locked: another app that follows the phone: opens landscape, nothing turned', () =>
    panel.transform === 3 && panel.applied.length === before);
windows.pop();
display.emit('restacked');
const game2 = new Win('a game', app('portrait'));
windows.push(game2);
display.emit('restacked');
turns = panel.applied.length;
await expect('locked: an app that wants portrait: upright', turnedTo(0, true));
turns = panel.applied.length;
windows.pop();
display.emit('restacked');
await expect('locked: closed: back to landscape for the app behind it', turnedTo(3, false));
await hold('normal');                            // the phone upright: offered, tapped: upright, nothing held for apps
await expect('locked: held upright: offered', at(1, -90));
button().onTap();
await expect('locked: tapped: upright, the tapped way forgotten', () => panel.transform === 0 &&
    r._lockedTo === null);
const upright = panel.applied.length;
windows[0].minimized = true;
display.emit('restacked');
await stays('locked: home after that: nothing turned', () => panel.applied.length === upright);
windows[0].minimized = false;
display.emit('restacked');
await stays('locked: the app after that: upright, nothing turned', () => panel.applied.length === upright &&
    panel.transform === 0);
await hold('right-up');                          // tapped landscape again, then auto-rotate on
await expect('locked: turned left again: offered', at(3, 90));
button().onTap();
await expect('locked: tapped: landscape, held for apps', () => panel.transform === 3 && r._lockedTo === 3);

r._touchscreen.set_boolean('orientation-lock', false);  // auto-rotate on: mutter follows the phone
await expect('claim: the lock turned off: let go, no button', () => claimed() === 0 && !shown());
check('locked: the lock turned off: the tapped way forgotten', r._lockedTo === null, `${r._lockedTo}`);
r._touchscreen.set_boolean('orientation-lock', true);
await expect('claim: on again', () => claimed() === 1);
turns = panel.applied.length;
windows[0].minimized = true;
display.emit('restacked');
await expect('locked: lock on again, home: upright', turnedTo(0, true));
const home = panel.applied.length;
windows[0].minimized = false;
display.emit('restacked');
await stays('locked: ... and the app upright: nothing turned back', () => panel.applied.length === home &&
    panel.transform === 0);
Object.assign(r, holds);
r.destroy();
await expect('off: destroyed: nothing claimed, the button destroyed', () => claimed() === 0 && button().destroyed);

// ---- a tablet: four ways, its home follows the phone ------------------------------------------------------------
panel.transform = 0;
await hold('normal');
const tablet = await import('./rotation-tablet.js');
windows.length = 0;
const t = Object.assign(rotation(tablet.Rotation), {tablet: true});
t._sync();
t._touchscreen.set_boolean('orientation-lock', true);
await expect('tablet: home (nothing in front) follows the phone: claimed', () => claimed() === 1);
await hold('bottom-up');
await expect('tablet: upside down: offered, top left, a half turn', at(0, 180));
t.destroy();
await expect('tablet: destroyed: nothing claimed', () => claimed() === 0);

print(failures ? `FAILED ${failures}` : 'ALL PASSED');
System.exit(failures ? 1 : 0);
