// brightness-start.js: run by brightness-auto.sh (its second argument), beside GNOME Shell's misc/brightnessManager.js
// and misc/signalTracker.js and brightness.js (ext/), with a stand-in backlight and a stand-in iio-sensor-proxy.
//
// The Xiaomi Pad 5 (12-19), auto brightness on in a 10 lux room: a shell start moved the backlight from 145 to 826 of
// 2047, the level the shell had saved, and auto kept it there. The owner's rule: only the user and auto brightness
// change the brightness. Its panel: 2047 steps, mutter's minimum 20.
//
//   start     auto on: the backlight kept as it is at the start, not the level saved (none is saved any more); after
//             the light has held, nothing beyond auto's eased level, and with no distance of the user's known yet,
//             the level as it is taken as theirs
//   distance  the user's own distance from auto's level, kept from the last start: the start keeps the backlight,
//             and only once the light has held does auto ease it to the light's level plus that distance
//   wake      the screen off (gsd-power lets the light go) and on again: nothing written while off, nothing before a
//             reading has held, the light as before moves nothing, a brighter morning eases it up from the user's
//             distance
//   on        the user turns auto on: nothing before the light has held, then auto's curve
//   off       auto off: the start keeps the backlight, readings to everyone and a stale target of gsd-power's move
//             nothing
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import GObject from 'gi://GObject';
import System from 'system';

Math.clamp ??= (x, lower, upper) => Math.min(Math.max(x, lower), upper);
globalThis._ = s => s;
// the shell's code uses iterator helpers (SpiderMonkey 131 on): an older gjs (a desk's, with SHELL_LIB) gets them
const IteratorPrototype = Object.getPrototypeOf(Object.getPrototypeOf([][Symbol.iterator]()));
IteratorPrototype.forEach ??= function (fn) {
    let i = 0;
    for (const v of this)
        fn(v, i++);
};
IteratorPrototype.map ??= function* (fn) {
    let i = 0;
    for (const v of this)
        yield fn(v, i++);
};
IteratorPrototype.filter ??= function* (fn) {
    let i = 0;
    for (const v of this) {
        if (fn(v, i++))
            yield v;
    }
};
GLib.timeout_add_once ??= (priority, ms, fn) => GLib.timeout_add(priority, ms, () => {
    fn();
    return GLib.SOURCE_REMOVE;
});

const DIR = GLib.path_get_dirname(GLib.filename_from_uri(import.meta.url)[0]);
const SignalTracker = await import(`file://${DIR}/misc/signalTracker.js`);
GObject.Object.prototype.connectObject = function (...args) {
    SignalTracker.connectObject(this, ...args);
};
GObject.Object.prototype.disconnectObject = function (...args) {
    SignalTracker.disconnectObject(this, ...args);
};

const SETTLE = Number(GLib.getenv('LIGHT_SETTLE_MS') ?? 500);
const SLOW = SETTLE > 500 ? 4 : 1;      // an emulated (qemu) build

let failures = 0;
function check(name, ok, detail = '') {
    print(`${ok ? 'PASS' : 'FAIL'} ${name}${detail ? ` (${detail})` : ''}`);
    if (!ok)
        failures++;
}

// waits on the main loop with the JS stack unwound, so that brightness.js's promises run meanwhile
function spin(ms) {
    return new Promise(resolve => GLib.timeout_add(GLib.PRIORITY_DEFAULT, ms * SLOW, () => {
        resolve();
        return GLib.SOURCE_REMOVE;
    }));
}

// MS of real time: brightness.js's own timers (LIGHT_SETTLE_MS) are not slowed when emulated, so a window that must
// end before one of its readings has held is not either
function spinReal(ms) {
    return new Promise(resolve => GLib.timeout_add(GLib.PRIORITY_DEFAULT, ms, () => {
        resolve();
        return GLib.SOURCE_REMOVE;
    }));
}

// COND() once it holds, or false after MS
async function until(cond, ms) {
    const end = GLib.get_monotonic_time() + ms * SLOW * 1000;
    while (!cond()) {
        if (GLib.get_monotonic_time() > end)
            return false;
        await spin(20);
    }
    return true;
}

// ---- the Xiaomi Pad 5's panel: 2047 steps, mutter's minimum 20, every value written ---------------------------------
const panel = {max: 2047, min: 20, raw: 145, writes: []};
const Backlight = GObject.registerClass({
    GTypeName: 'TestBacklight',
    Properties: {
        'brightness': GObject.ParamSpec.int('brightness', null, null, GObject.ParamFlags.READWRITE, -1, 100000, 0),
    },
}, class Backlight extends GObject.Object {
    get brightnessMin() {
        return panel.min;
    }

    get brightnessMax() {
        return panel.max;
    }

    get brightness() {
        return panel.raw;
    }

    set brightness(v) {
        v = Math.clamp(v, panel.min, panel.max);
        if (v === panel.raw)
            return;
        panel.raw = v;
        panel.writes.push(v);
        this.notify('brightness');
    }
});

const backlight = new Backlight();
const monitor = {
    get_backlight: () => backlight, is_active: () => true, get_vendor: () => null, get_product: () => null,
    get_serial: () => null, get_color_mode_string: () => 'default', get_connector: () => 'DSI-1',
    get_display_name: () => 'Built-in display',
};
const logical = {get_monitors: () => [monitor], get_number: () => 0};
const MonitorManager = GObject.registerClass({
    GTypeName: 'TestMonitorManager',
    Signals: {'monitors-changed': {}},
}, class MonitorManager extends GObject.Object {
    get_logical_monitors() {
        return [logical];
    }
});
const monitorManager = new MonitorManager();
const persistent = new Map();
globalThis.global = {
    backend: {
        get_monitor_manager: () => monitorManager,
        get_current_logical_monitor: () => logical,
    },
    get_persistent_state: (type, name) => persistent.get(name) ?? null,
    set_persistent_state: (name, value) => persistent.set(name, value),
    connect_after: () => 0,
};
// the level the shell had saved on the Xiaomi Pad 5 (0.2.5's brightness.js saved it so, '' for the EDID's nulls):
// 826 of 2047 on the slider's curve
const SAVED = ((826 - 20) / 2027) ** (1 / 1.9);
const saveLevel = () => persistent.set('brightnesses',
    new GLib.Variant('a(sssssd)', [['', '', '', 'default', 'DSI-1', SAVED]]));
const OFFSET_KEY = 'vibeos-auto-brightness-offset';
const savedOffset = () => persistent.get(OFFSET_KEY)?.unpack();

// ---- iio-sensor-proxy, as in brightness-auto.js: readings only to the clients that claimed the light --------------
const SENSOR_BUS = 'net.hadess.SensorProxy';
const SENSOR_PATH = '/net/hadess/SensorProxy';
const SENSOR_XML = `<node><interface name="net.hadess.SensorProxy">
  <method name="ClaimLight"/><method name="ReleaseLight"/>
  <property name="HasAmbientLight" type="b" access="read"/>
  <property name="LightLevelUnit" type="s" access="read"/>
  <property name="LightLevel" type="d" access="read"/>
</interface></node>`;
const address = GLib.getenv('DBUS_SYSTEM_BUS_ADDRESS');
const conn = Gio.DBusConnection.new_for_address_sync(address,
    Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION, null, null);
const sensor = {level: 0, clients: new Set(), claims: 0};
const iface = Gio.DBusExportedObject.wrapJSObject(SENSOR_XML, {
    ClaimLightAsync(_params, invocation) {
        sensor.claims++;
        sensor.clients.add(invocation.get_sender());
        invocation.return_value(null);
    },
    ReleaseLightAsync(_params, invocation) {
        sensor.clients.delete(invocation.get_sender());
        invocation.return_value(null);
    },
    get HasAmbientLight() {
        return true;
    },
    get LightLevelUnit() {
        return 'lux';
    },
    get LightLevel() {
        return sensor.level;
    },
});
iface.export(conn, SENSOR_PATH);
let owned = false;
Gio.bus_own_name_on_connection(conn, SENSOR_BUS, Gio.BusNameOwnerFlags.NONE, () => (owned = true), null);
await until(() => owned, 2000);

function sendTo(clients, lux) {
    for (const client of clients) {
        conn.emit_signal(client, SENSOR_PATH, 'org.freedesktop.DBus.Properties', 'PropertiesChanged',
            new GLib.Variant('(sa{sv}as)', [SENSOR_BUS, {LightLevelUnit: new GLib.Variant('s', 'lux'),
                LightLevel: new GLib.Variant('d', lux)}, []]));
    }
    conn.flush_sync(null);
}

// a reading of the light, to the claimants
function read(lux) {
    sensor.level = lux;
    sendTo(sensor.clients, lux);
}

// a reading to every client on the bus, claimed or not
function readToAll(lux) {
    sensor.level = lux;
    sendTo([null], lux);
}

// ---- the shell ------------------------------------------------------------------------------------------------
const Main = await import(`file://${DIR}/ui/main.js`);
const {BrightnessManager} = await import(`file://${DIR}/misc/brightnessManager.js`);
const {Brightness} = await import(`file://${DIR}/ext/brightness.js`);
const power = new Gio.Settings({schema_id: 'org.gnome.settings-daemon.plugins.power'});

const curve = lux => 0.105 + 0.2 * Math.log10(1 + lux);
const rawOf = level => Math.max(Math.round(panel.min + (panel.max - panel.min) * Math.clamp(level, 0, 1) ** 1.9),
    panel.min);
const levelOf = raw => ((raw - panel.min) / (panel.max - panel.min)) ** (1 / 1.9);
const written = from => panel.writes.slice(from).join(',') || 'nothing';

// the shell starting: its manager, then the extension's brightness.js, then gsd-power's first target if auto is on
let manager = null, brightness = null;
async function start() {
    manager = new BrightnessManager();
    Main.setBrightnessManager(manager);
    brightness = new Brightness();
    await spin(300);
}

// the extension off and the shell gone: its scales follow the backlight no more
async function stop() {
    brightness.destroy();
    // (the manager's own saves from now on are an unpatched shell's: they throw on the panel's null EDID strings)
    manager._setState = () => {};
    manager._saveBrightnesses = () => {};
    for (const scale of manager._monitorScales.values())
        scale.destroy();
    await spin(300);
}

sensor.level = 10;                       // gsd-power's claim had the light read: a dim room
power.set_boolean('ambient-enabled', true);

// ---- start: the Xiaomi Pad 5 at 10:47 ------------------------------------------------------------------------------
saveLevel();
let from = panel.writes.length;
await start();
check('start: auto on, the backlight at 145, 826 saved: the start keeps 145', panel.raw === 145 &&
    panel.writes.length === from, `backlight ${panel.raw}, written ${written(from)}`);
check('start: ... the shell\'s store of levels emptied', persistent.get('brightnesses') === null,
    `${persistent.get('brightnesses')?.print(true)}`);
manager.autoBrightnessTarget = 0.667;    // gsd-power's first target: auto on, the screen on
await spin(SETTLE + 600);
const autoLevel = Math.clamp(curve(10) + (levelOf(145) - curve(10)), 0, 1);
check('start: the light held: the backlight never beyond auto\'s eased level',
    panel.writes.slice(from).every(v => v <= Math.max(145, rawOf(autoLevel))) && panel.raw <= rawOf(autoLevel) + 1,
    `backlight ${panel.raw}, written ${written(from)}, auto's level ${rawOf(autoLevel)}`);
check('start: ... no distance of the user\'s known: the level as it was taken as theirs, nothing written',
    panel.writes.length === from, `written ${written(from)}`);
await spin(1200);
check('start: ... that distance kept for the next start', Math.abs((savedOffset() ?? 1) - (levelOf(145) -
    curve(10))) < 0.002, `${savedOffset()}`);
await stop();

// ---- distance: the user's own, from the last start ---------------------------------------------------------------
persistent.set(OFFSET_KEY, new GLib.Variant('d', 0.1));
saveLevel();
from = panel.writes.length;
await start();
check('distance: the start keeps the backlight', panel.raw === 145 && panel.writes.length === from,
    `backlight ${panel.raw}, written ${written(from)}`);
manager.autoBrightnessTarget = 0.667;
await spinReal(SETTLE - 200);
check('distance: nothing before the light has held', panel.writes.length === from, `written ${written(from)}`);
const target = Math.clamp(curve(10) + 0.1, 0, 1);
check('distance: the light held: eased to the light\'s level plus the user\'s distance', await until(() =>
    Math.abs(manager.globalScale.value - target) < 0.005, 10000),
`${manager.globalScale.value.toFixed(3)}, wanted ${target.toFixed(3)}`);
check('distance: ... eased, not a jump, and never beyond it', panel.writes.length - from > 3 &&
    panel.writes.slice(from).every(v => v >= 145 && v <= rawOf(target)), `written ${written(from)}`);
check('distance: ... never the level saved', !panel.writes.slice(from).some(v => v >= 826),
    `written ${written(from)}`);
await until(() => manager.globalScale.value === target, 5000);

// ---- wake: the screen off and on (the S10e's AOD, the panel's low power mode, in between) -----------------------
const beforeOff = panel.raw;
from = panel.writes.length;
manager.autoBrightnessTarget = -1;      // gsd-power, the screen blanked: it lets the light go
await spin(SETTLE + 300);
read(2);                                 // the dark of a pocket, to whoever still has the light claimed
await spin(SETTLE + 300);
check('wake: the screen off: nothing written', panel.writes.length === from && panel.raw === beforeOff,
    `written ${written(from)}`);
check('wake: ... the light let go', sensor.clients.size === 0, `${sensor.clients.size} claimants`);
manager.autoBrightnessTarget = 0.667;   // the screen on again: gsd-power claims the light again
await spinReal(SETTLE - 200);
check('wake: nothing before a reading has held', panel.writes.length === from, `written ${written(from)}`);
read(10);                                // the room as it was
await spin(SETTLE + 600);
check('wake: the light as before: nothing written', panel.writes.length === from && panel.raw === beforeOff,
    `written ${written(from)}`);
// off again overnight, on in the morning: a brighter room
manager.autoBrightnessTarget = -1;
await spin(300);
manager.autoBrightnessTarget = 0.667;
read(300);
await spinReal(SETTLE - 200);
check('wake: in a brighter room, nothing before the reading has held', panel.writes.length === from,
    `written ${written(from)}`);
const morning = Math.clamp(curve(300) + 0.1, 0, 1);
check('wake: ... then eased up to the light\'s level plus the user\'s distance', await until(() =>
    Math.abs(manager.globalScale.value - morning) < 0.005, 10000),
`${manager.globalScale.value.toFixed(3)}, wanted ${morning.toFixed(3)}`);
check('wake: ... eased, never beyond it', panel.writes.length - from > 3 &&
    panel.writes.slice(from).every(v => v >= beforeOff && v <= rawOf(morning)), `written ${written(from)}`);

// the user's slider: their distance, kept
manager.globalScale.value = curve(300) - 0.05;
await spin(1300);
check('wake: the user\'s slider: their distance kept', Math.abs((savedOffset() ?? 1) + 0.05) < 0.002,
    `${savedOffset()}`);
await stop();

// ---- on: the user turns auto on --------------------------------------------------------------------------------
power.set_boolean('ambient-enabled', false);
await start();
from = panel.writes.length;
power.set_boolean('ambient-enabled', true);
manager.autoBrightnessTarget = 0.667;
read(300);
await spinReal(SETTLE - 200);
check('on: auto turned on: nothing before the light has held', panel.writes.length === from,
    `written ${written(from)}`);
check('on: ... then auto\'s curve', await until(() => Math.abs(manager.globalScale.value - curve(300)) < 0.005, 3000),
    `${manager.globalScale.value.toFixed(3)}, wanted ${curve(300).toFixed(3)}`);
await stop();

// ---- off: auto off ---------------------------------------------------------------------------------------------
power.set_boolean('ambient-enabled', false);
panel.raw = 145;
saveLevel();
from = panel.writes.length;
await start();
check('off: auto off, 826 saved: the start keeps 145', panel.raw === 145 && panel.writes.length === from,
    `backlight ${panel.raw}, written ${written(from)}`);
manager.autoBrightnessTarget = 0.7;     // a target of gsd-power's from before auto went off
await spin(SETTLE + 300);
readToAll(3000);
await spin(SETTLE + 600);
readToAll(1);
await spin(SETTLE + 600);
check('off: ... a stale target and readings to everyone: nothing written', panel.writes.length === from &&
    panel.raw === 145, `written ${written(from)}`);
check('off: ... the light not claimed', sensor.clients.size === 0, `${sensor.clients.size} claimants`);
await stop();

print(failures ? `${failures} FAILED` : 'all passed');
System.exit(failures ? 1 : 0);
