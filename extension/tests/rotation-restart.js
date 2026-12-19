// iio-sensor-proxy gone and started again, on a copy of rotation.js for a tablet with stand-ins for GNOME Shell
// (rotation-restart.sh): the Xiaomi Pad 5 lying in landscape on a table (12-19), its panel natural portrait.
//
//   gone      mutter's orientation manager loses the accelerometer: its monitor manager does not hear of it, the
//             panel stays in landscape (mutter turned it back to portrait), still managed
//   back      the accelerometer back: mutter hears of it once; a stray first reading (normal) and then the real one
//             turn nothing; a turn of the tablet after the real one has held turns the panel as before
//   flat      gone and back lying flat: nothing turned; picked up turned: the panel turns only once that reading has
//             held RESTART_SETTLE_MS, not TURN_SETTLE_MS
//   suggest   the rotation suggestion's own claim (orientation lock on): the button goes as the service goes; the
//             accelerometer claimed again on its new start, and the button offered from its readings
//   destroy   mutter's handlers of the accelerometer's going back, told once how it is
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import GObject from 'gi://GObject';
import System from 'system';

import {Emitter, Main, Win, app} from './rotation-tag-stand-ins.js';
import {buttons} from './rotatebutton.js';

let failures = 0;
function check(name, ok, detail = '') {
    print(ok ? 'PASS' : 'FAIL', name, detail);
    if (!ok)
        failures++;
}

const FOLLOW = -1;
const SLOW = GLib.getenv('VIBEOS_TEST_EMULATED') ? 4 : 1;
const settle = () => {
    while (GLib.MainContext.default().iteration(false))
        ;
};
function spin(ms) {
    return new Promise(resolve => GLib.timeout_add(GLib.PRIORITY_DEFAULT, ms * SLOW, () => {
        resolve();
        return GLib.SOURCE_REMOVE;
    }));
}
async function until(cond, ms) {
    const end = GLib.get_monotonic_time() + ms * SLOW * 1000;
    for (;;) {
        settle();
        if (cond())
            return true;
        if (GLib.get_monotonic_time() > end)
            return false;
        await spin(20);
    }
}

// GNOME Shell's connectObject on GObjects (its environment.js; signalTracker.js's, reduced): real handlers, kept per
// owner
const tracked = new WeakMap();
GObject.Object.prototype.connectObject = function (...args) {
    const owner = args.pop();
    const byOwner = tracked.get(this) ?? new Map();
    tracked.set(this, byOwner);
    const ids = byOwner.get(owner) ?? [];
    for (let i = 0; i < args.length; i += 2)
        ids.push(this.connect(args[i], args[i + 1]));
    byOwner.set(owner, ids);
};
GObject.Object.prototype.disconnectObject = function (owner) {
    for (const id of tracked.get(this)?.get(owner) ?? [])
        this.disconnect(id);
    tracked.get(this)?.delete(owner);
};

// ---- the tablet: one panel, natural portrait (1600x2560), in landscape (t3) ------------------------------------
const windows = [];
const display = new Emitter();
display.list_all_windows = () => [...windows];
display.sort_windows_by_stacking = list => [...list];
const monitorManager = new Emitter();
monitorManager.panel_orientation_managed = true;
monitorManager.get_monitors = () => [{is_builtin: () => true, get_connector: () => 'DSI-1'}];
monitorManager.get_monitor_for_connector = () => 0;
const panel = {transform: 3, serial: 1, applied: []};
function layout() {
    Main.layoutManager.monitors = [panel.transform % 2 ? {x: 0, y: 0, width: 2560, height: 1600}
        : {x: 0, y: 0, width: 1600, height: 2560}];
    Main.layoutManager.emit('monitors-changed');
}
Main.layoutManager.monitors = [{x: 0, y: 0, width: 2560, height: 1600}];

// mutter's orientation manager: its signals and has-accelerometer
const ORIENTATION = {UNDEFINED: 0, NORMAL: 1, BOTTOM_UP: 2, LEFT_UP: 3, RIGHT_UP: 4};
const Sensor = GObject.registerClass({
    GTypeName: 'RestartTestOrientationManager',
    Properties: {
        'has-accelerometer': GObject.ParamSpec.boolean('has-accelerometer', null, null, GObject.ParamFlags.READABLE,
            false),
    },
    Signals: {'orientation-changed': {}, 'sensor-active': {}},
}, class Sensor extends GObject.Object {
    constructor() {
        super();
        this._has = true;
        this.orientation = ORIENTATION.RIGHT_UP;
    }

    get has_accelerometer() {
        return this._has;
    }

    setHas(has) {
        this._has = has;
        this.notify('has-accelerometer');
    }

    get_orientation() {
        return this.orientation;
    }
});
const sensor = new Sensor();

// mutter's monitor manager's handlers of it, connected as mutter starts: its own turns (orientation_changed, held by
// the rule) and update_panel_orientation_managed, which turns the panel back to its natural way (t0, a temporary
// config) when the accelerometer goes
const mutter = {turns: 0, heard: []};
sensor.connect('orientation-changed', () => mutter.turns++);
sensor.connect('sensor-active', () => mutter.turns++);
sensor.connect('notify::has-accelerometer', () => {
    mutter.heard.push(sensor.has_accelerometer);
    const managed = sensor.has_accelerometer;
    if (monitorManager.panel_orientation_managed === managed)
        return;
    monitorManager.panel_orientation_managed = managed;
    monitorManager.emit('notify::panel-orientation-managed');
    if (!managed) {
        panel.applied.push({by: 'mutter', transform: 0});
        panel.transform = 0;
        panel.serial++;
        layout();
    }
});

globalThis.global = {
    display,
    window_manager: new Emitter(),
    backend: {get_monitor_manager: () => monitorManager, get_orientation_manager: () => sensor},
    workspace_manager: {get_active_workspace: () => ({list_windows: () => windows.filter(w => !w.minimized)})},
    get_window_actors: () => [],
};

// ---- mutter's DisplayConfig ------------------------------------------------------------------------------------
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
            [[SPEC, [['1600x2560@60', 1600, 2560, 60, 2, [2], {'is-current': new GLib.Variant('b', true)}]], {}]],
            [[0, 0, 2, panel.transform, true, [SPEC], {}]], {}]));
    },
    ApplyMonitorsConfigAsync(params, invocation) {
        const [, method, logical] = params;
        panel.applied.push({by: 'shell', method, transform: logical[0][3]});
        panel.transform = logical[0][3];
        panel.serial++;
        invocation.return_value(null);
        GLib.idle_add(GLib.PRIORITY_DEFAULT, () => {
            layout();
            return GLib.SOURCE_REMOVE;
        });
    },
});
displayIface.export(Gio.DBus.session, '/org/gnome/Mutter/DisplayConfig');
await new Promise(resolve => Gio.bus_own_name_on_connection(Gio.DBus.session, 'org.gnome.Mutter.DisplayConfig',
    Gio.BusNameOwnerFlags.NONE, () => resolve(), null));

// ---- iio-sensor-proxy for the rule's own claims: a process of its own, started again as a new one --------------
const SENSOR_BUS = 'net.hadess.SensorProxy';
const SENSOR_PATH = '/net/hadess/SensorProxy';
const SENSOR_XML = `<node><interface name="net.hadess.SensorProxy">
  <method name="ClaimAccelerometer"/><method name="ReleaseAccelerometer"/>
  <property name="HasAccelerometer" type="b" access="read"/>
  <property name="AccelerometerOrientation" type="s" access="read"/>
  <property name="AccelerometerTilt" type="s" access="read"/>
</interface></node>`;
const address = GLib.getenv('DBUS_SYSTEM_BUS_ADDRESS');
const claims = [];
let proxy = null, starts = 0;
async function startProxy(reading) {
    const conn = Gio.DBusConnection.new_for_address_sync(address,
        Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION, null, null);
    const p = {conn, start: ++starts, reading, clients: new Set()};
    p.iface = Gio.DBusExportedObject.wrapJSObject(SENSOR_XML, {
        ClaimAccelerometerAsync(_params, invocation) {
            claims.push(p.start);
            p.clients.add(invocation.get_sender());
            invocation.return_value(null);
        },
        ReleaseAccelerometerAsync(_params, invocation) {
            p.clients.delete(invocation.get_sender());
            invocation.return_value(null);
        },
        get HasAccelerometer() {
            return true;
        },
        get AccelerometerOrientation() {
            return p.reading;
        },
        get AccelerometerTilt() {
            return 'vertical';
        },
    });
    p.iface.export(conn, SENSOR_PATH);
    let owned = false;
    Gio.bus_own_name_on_connection(conn, SENSOR_BUS, Gio.BusNameOwnerFlags.NONE, () => (owned = true), null);
    await until(() => owned, 2000);
    proxy = p;
}
// a reading, to the clients that claimed the accelerometer only (as iio-sensor-proxy sends them)
function proxyReads(reading) {
    proxy.reading = reading;
    for (const client of proxy.clients) {
        proxy.conn.emit_signal(client, SENSOR_PATH, 'org.freedesktop.DBus.Properties', 'PropertiesChanged',
            new GLib.Variant('(sa{sv}as)', [SENSOR_BUS, {AccelerometerOrientation: new GLib.Variant('s', reading)},
                []]));
    }
    proxy.conn.flush_sync(null);
}
function proxyCrashes() {
    proxy.conn.close_sync(null);
    proxy = null;
}
const claimsOf = start => claims.filter(s => s === start).length;

// ---- mutter's orientation manager as iio-sensor-proxy goes and comes back ------------------------------------------
// iio_sensor_vanished_cb: no orientation, then no accelerometer
function vanish() {
    sensor.orientation = ORIENTATION.UNDEFINED;
    sensor.emit('orientation-changed');
    sensor.setHas(false);
}
// iio_proxy_ready, then its claim's first reading (on_get_properties): orientation-changed and sensor-active
function appear(orientation) {
    sensor.setHas(true);
    if (orientation !== ORIENTATION.UNDEFINED) {
        sensor.orientation = orientation;
        sensor.emit('orientation-changed');
    }
    sensor.emit('sensor-active');
}
function turn(orientation) {
    sensor.orientation = orientation;
    sensor.emit('orientation-changed');
}
const shellTurns = () => panel.applied.filter(a => a.by === 'shell');

// ---- the rule, made by its constructor; the holds set what is wanted and turn nothing (as rotation-suggest.js) ----
await startProxy('right-up');
windows.push(new Win('a browser', app()));
const {Rotation} = await import('./rotation.js');
const r = new Rotation();
for (const [method, wanted] of [['hold', 0], ['holdPortrait', 0], ['holdSideways', 3], ['release', FOLLOW],
    ['holdHome', FOLLOW]]) {
    r[method] = () => {
        r._wanted = wanted;
    };
}
const keyguard = new Emitter();
keyguard.showing = false;
r.follow(keyguard, {isHome: () => false});
const power = new Emitter();
power.interactive = true;
r.setPower(power);
await spin(300);
check('start: landscape, nothing turned', panel.transform === 3 && panel.applied.length === 0,
    JSON.stringify(panel.applied));

// ---- gone
vanish();
await spin(1200);
check('gone: the panel stays in landscape (not turned back to portrait)', panel.transform === 3 &&
    panel.applied.length === 0, JSON.stringify(panel.applied));
check('gone: ... still managed', monitorManager.panel_orientation_managed === true);
check('gone: ... mutter not told', !mutter.heard.includes(false), JSON.stringify(mutter.heard));

// ---- back: mutter claims again; its first reading a stray one (normal, portrait), then the real one
const heard = mutter.heard.length;
appear(ORIENTATION.NORMAL);
await spin(300);
turn(ORIENTATION.RIGHT_UP);
check('back: mutter told the accelerometer is back, once', mutter.heard.length === heard + 1 &&
    mutter.heard.at(-1) === true, JSON.stringify(mutter.heard));
await spin(2000);
check('back: a stray first reading and the real one: nothing turned', shellTurns().length === 0 &&
    panel.transform === 3, JSON.stringify(panel.applied));
turn(ORIENTATION.LEFT_UP);
check('back: the tablet turned after that: the panel follows (t1)', await until(() => panel.transform === 1, 1200),
    JSON.stringify(panel.applied));
check('back: mutter\'s own turns still held', mutter.turns === 0, `${mutter.turns}`);

// ---- flat: gone and back lying flat, then picked up turned
vanish();
await spin(300);
appear(ORIENTATION.UNDEFINED);
await spin(2000);
check('flat: back lying flat: nothing turned', panel.transform === 1 && shellTurns().length === 1,
    JSON.stringify(panel.applied));
turn(ORIENTATION.RIGHT_UP);
// rotation.js's own timers are not slowed when emulated: between its TURN_SETTLE_MS (450) and RESTART_SETTLE_MS
// (1500) in real time, not 900 ms times SLOW, which is past both under qemu
await spin(900 / SLOW);
check('flat: picked up turned: not yet after TURN_SETTLE_MS', panel.transform === 1, JSON.stringify(panel.applied));
check('flat: ... turned once it has held RESTART_SETTLE_MS (t3)', await until(() => panel.transform === 3, 1500),
    JSON.stringify(panel.applied));

// ---- suggest: the orientation lock on, the rule's own claim on iio-sensor-proxy
const button = () => buttons.at(-1) ?? null;
r._touchscreen.set_boolean('orientation-lock', true);
check('suggest: the lock on: the accelerometer claimed', await until(() => claimsOf(1) === 1, 2000),
    `${claimsOf(1)} claims`);
await spin(300);
proxyReads('left-up');
check('suggest: turned the other way: the button', await until(() => !!button()?.shown, 2000),
    button()?.calls.join(', ') ?? 'no button');
proxyCrashes();
check('suggest: the service gone: the button gone at once', await until(() => !button().shown, 600),
    button().calls.join(', '));
await startProxy('left-up');
check('suggest: started again: the accelerometer claimed again', await until(() => claimsOf(2) === 1, 3000),
    `${claimsOf(2)} claims`);
check('suggest: ... the button from its reading', await until(() => !!button()?.shown, 2000),
    button()?.calls.join(', ') ?? 'no button');
r._touchscreen.set_boolean('orientation-lock', false);
await spin(300);

// ---- destroy
const heardBefore = mutter.heard.length;
r.destroy();
sensor.setHas(false);
check('destroy: mutter hears of the accelerometer again', mutter.heard.length > heardBefore &&
    mutter.heard.at(-1) === false, JSON.stringify(mutter.heard.slice(heardBefore)));

print(failures ? `${failures} FAILED` : 'all passed');
System.exit(failures ? 1 : 0);
