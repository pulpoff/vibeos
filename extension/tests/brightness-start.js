// brightness-start.js: run by brightness-auto.sh (its second argument), beside GNOME Shell's misc/brightnessManager.js
// and misc/signalTracker.js and brightness.js (ext/), with a stand-in backlight and a stand-in iio-sensor-proxy.
//
// The Xiaomi Pad 5 (12-19), auto brightness on in a 10 lux room: after a shell start the backlight stood at 826 of
// 2047, the level the shell had saved then, where it had been 145; at a later start, in the dark, 357 where it had
// been 87, which auto then kept as the user's distance from its curve. The owner's rule: only the user and auto
// brightness change the brightness; and theirs of 11-20: the first reading after the screen comes on leaves the
// brightness as it was, auto takes its distance from its curve there and follows the light from that point, by
// easing; only turning auto on starts it from the curve. The level a start finds is no one's: its first reading eases
// to the user's distance kept from before. Its panel: 2047 steps, mutter's minimum 20. Its levels that day with auto
// on: 145 at 10 lux, 118 at 7, 153 at 11, all at one distance from the curve.
//
//   start     auto on: the backlight kept as it is at the start, not the level saved (none is saved any more), and
//             once the light has held, where the user's distance puts it; 7 lux eases it down to 118
//   restart   the shell started again: the backlight kept as it is, through the held reading; 11 lux eases it up to
//             153, and nothing is kept for a next start but that distance
//   wake      the screen off (gsd-power lets the light go) and on again: nothing written while off, nothing before a
//             reading has held, nothing once it has held, in the room as it was or in a brighter morning; the light
//             changing from there eases the level by as much, and the user's slider is a new distance from the curve
//   settings  Settings' slider, through mutter, with auto on: the shade's slider follows it, and the light changing
//             eases from Settings' level, never back to the one before
//   handed    gsd-power's first target before the extension was enabled, to the shell's own auto brightness, which
//             moved the backlight: turned off first, the backlight back where the shell started
//   found     the backlight at 826 as the shell starts (written while it was down): the held reading eases it to the
//             user's distance kept from before, 145, or to the curve with none kept, also from a level read from
//             outside before it; the user's slider before the light has held is theirs
//   put back  a level an older VibeOS saved on its curve, put back by a GNOME Shell with the old patch 0007 on its
//             straight line (87 of 2047 as 357): back on the curve, 87; a reading the shell saved itself is left
//   on        the user turns auto on: nothing before the light has held, then auto's curve; the setting written again
//             as it was turns nothing on; the user's slider before the light has held is kept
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

    // mutter's is an int: the shell's own straight line is cut to it, as gjs converts it
    set brightness(v) {
        v = Math.trunc(Math.clamp(v, panel.min, panel.max));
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
// the user's distance from auto's curve, kept for a next start
const DISTANCE = 'vibeos-auto-brightness-distance';
const keepDistance = d => persistent.set(DISTANCE, new GLib.Variant('d', d));
const keptDistance = () => persistent.get(DISTANCE)?.unpack();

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
// (BEFORE: a call to the shell's own before the extension is enabled)
let manager = null, brightness = null;
async function start(before = () => {}) {
    manager = new BrightnessManager();
    Main.setBrightnessManager(manager);
    before();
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
// its levels that day: one distance from the curve, kept from the session before
const distance = levelOf(145) - curve(10);
keepDistance(distance);
saveLevel();
let from = panel.writes.length;
await start();
check('start: auto on, the backlight at 145, 826 saved: the start keeps 145', panel.raw === 145 &&
    panel.writes.length === from, `backlight ${panel.raw}, written ${written(from)}`);
check('start: ... the shell\'s store of levels emptied', persistent.get('brightnesses') === null,
    `${persistent.get('brightnesses')?.print(true)}`);
manager.autoBrightnessTarget = 0.667;    // gsd-power's first target: auto on, the screen on
await spinReal(SETTLE - 200);
check('start: nothing before the light has held', panel.writes.length === from, `written ${written(from)}`);
await spin(SETTLE + 600);
check('start: the light held: the level where the user\'s distance kept from before puts it, nothing written',
    panel.writes.length === from && panel.raw === 145, `backlight ${panel.raw}, written ${written(from)}`);
// 10:50, the light down to 7 lux: by as much as the curve
const dusk = Math.clamp(curve(7) + distance, 0, 1);
read(7);
check('start: 7 lux: eased down to the light\'s level plus that distance, 118', await until(() =>
    manager.globalScale.value === dusk, 15000) && panel.raw === 118,
`${manager.globalScale.value.toFixed(4)}, wanted ${dusk.toFixed(4)}; backlight ${panel.raw}`);
check('start: ... eased, not a jump, and never beyond it', panel.writes.length - from > 3 &&
    panel.writes.slice(from).every(v => v >= 118 && v < 145), `written ${written(from)}`);
await stop();

// ---- restart: the shell started again (a gdm restart) -----------------------------------------------------------
from = panel.writes.length;
await start();
check('restart: the start keeps the backlight', panel.raw === 118 && panel.writes.length === from,
    `backlight ${panel.raw}, written ${written(from)}`);
manager.autoBrightnessTarget = 0.667;
await spin(SETTLE + 600);
check('restart: the light held at 7 lux: nothing written', panel.writes.length === from && panel.raw === 118,
    `backlight ${panel.raw}, written ${written(from)}`);
// 11:13, 11 lux: the same distance from the curve
const noon = Math.clamp(curve(11) + distance, 0, 1);
read(11);
check('restart: 11 lux: eased up to the light\'s level plus that distance, 153', await until(() =>
    manager.globalScale.value === noon, 10000) && panel.raw === 153,
`${manager.globalScale.value.toFixed(4)}, wanted ${noon.toFixed(4)}; backlight ${panel.raw}`);
check('restart: ... eased, never beyond it', panel.writes.length - from > 3 &&
    panel.writes.slice(from).every(v => v > 118 && v <= 153), `written ${written(from)}`);
check('restart: nothing kept for a next start but the emptied store of levels and the user\'s distance',
    [...persistent.keys()].every(k => (k === 'brightnesses' && persistent.get(k) === null) || k === DISTANCE) &&
    keptDistance() === distance, `${[...persistent.keys()].join(', ')}; distance ${keptDistance()}`);

// ---- wake: the screen off and on (the S10e's AOD, the panel's low power mode, in between) -----------------------
const beforeOff = panel.raw;
const levelBefore = manager.globalScale.value;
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
read(11);                                // the room as it was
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
await spin(SETTLE + 600);
check('wake: ... nor once it has held: the level as it was (owner, 11-20)', panel.writes.length === from &&
    panel.raw === beforeOff, `backlight ${panel.raw}, written ${written(from)}`);
// later in the morning, ten times the light: up by as much as the curve goes up
const morning = Math.clamp(curve(3000) + (levelBefore - curve(300)), 0, 1);
read(3000);
check('wake: ... the light changing from there: eased by as much as the curve', await until(() =>
    manager.globalScale.value === morning, 10000),
`${manager.globalScale.value.toFixed(4)}, wanted ${morning.toFixed(4)}`);
check('wake: ... eased, never beyond it', panel.writes.length - from > 3 &&
    panel.writes.slice(from).every(v => v > beforeOff && v <= rawOf(morning)), `written ${written(from)}`);

// the user's slider: a new distance from the curve, followed from there
manager.globalScale.value = morning - 0.1;
const mine = manager.globalScale.value;
await spin(300);
from = panel.writes.length;
const daylight = Math.clamp(Math.min(curve(30000), 1) + (mine - curve(3000)), 0, 1);   // the curve's top: 1
read(30000);
check('wake: the user\'s slider, then daylight: eased from their level by as much as the curve', await until(() =>
    manager.globalScale.value === daylight, 10000),
`${manager.globalScale.value.toFixed(4)}, wanted ${daylight.toFixed(4)}`);
check('wake: ... never beyond it', panel.writes.slice(from).every(v => v > rawOf(mine) && v <= rawOf(daylight)),
    `written ${written(from)}`);
await stop();

// ---- settings: Settings' slider, through mutter (SetBacklight), with auto on ---------------------------------------
read(10);
panel.raw = 145;
keepDistance(distance);
await start();
manager.autoBrightnessTarget = 0.667;
await spin(SETTLE + 600);               // the light held at 10 lux: the level kept
const startLevel = manager.globalScale.value;
from = panel.writes.length;
backlight.brightness = 400;             // mutter setting Settings' level, not the shell
await spin(300);
check('settings: Settings\' slider with auto on: the shade\'s slider follows it, nothing written over it',
    Math.abs(manager.globalScale.value - levelOf(400)) < 1e-9 && panel.raw === 400 &&
    panel.writes.length === from + 1, `slider ${manager.globalScale.value.toFixed(4)}, wanted ` +
    `${levelOf(400).toFixed(4)} (it was ${startLevel.toFixed(4)}); written ${written(from)}`);
// from Settings' level: the user's distance from the curve at 10 lux
const lamp = Math.clamp(curve(30) + (levelOf(400) - curve(10)), 0, 1);
read(30);
check('settings: ... the light changing: eased from Settings\' level by as much as the curve', await until(() =>
    Math.abs(manager.globalScale.value - lamp) < 1e-9, 10000),
`${manager.globalScale.value.toFixed(4)}, wanted ${lamp.toFixed(4)}`);
check('settings: ... eased up from it, never back to the level before it', panel.writes.length - from > 3 &&
    panel.writes.slice(from + 1).every(v => v >= 400 && v <= rawOf(lamp)), `written ${written(from)}`);
await stop();

// ---- handed: gsd-power's first target before the extension, to the shell's own auto brightness (10:47) ------------
read(10);
panel.raw = 145;
keepDistance(distance);
from = panel.writes.length;
let handed = 0;
await start(() => {
    manager.autoBrightnessTarget = 0.667;
    handed = panel.raw;
});
check('handed: (the shell\'s own auto brightness had moved the backlight: two thirds less a half over the start\'s ' +
    'level, on its straight line)', handed === Math.trunc(20 + 2027 * (0.667 + 125 / 2027 - 0.5)), `${handed}`);
check('handed: turned off first: the backlight back at 145, where the shell started', panel.raw === 145 &&
    written(from) === `${handed},145`, `backlight ${panel.raw}, written ${written(from)}`);
check('handed: ... auto on all the same: the light claimed', await until(() => sensor.clients.size === 1, 2000),
    `${sensor.clients.size} claimants`);
await spin(SETTLE + 600);
check('handed: ... and held at 10 lux: nothing more written', panel.raw === 145 &&
    written(from) === `${handed},145`, `backlight ${panel.raw}, written ${written(from)}`);
await stop();

// ---- found: the backlight at 826 as the shell starts, written while it was down ---------------------------------
panel.raw = 826;
keepDistance(distance);
from = panel.writes.length;
await start();
check('found: the start keeps the backlight, 826', panel.raw === 826 && panel.writes.length === from,
    `backlight ${panel.raw}, written ${written(from)}`);
manager.autoBrightnessTarget = 0.667;
await spinReal(SETTLE - 200);
check('found: nothing before the light has held', panel.writes.length === from, `written ${written(from)}`);
const kept = Math.clamp(curve(10) + distance, 0, 1);
check('found: the light held: not the user\'s distance, eased to theirs kept from before, 145', await until(() =>
    manager.globalScale.value === kept, 30000) && panel.raw === 145,
`${manager.globalScale.value.toFixed(4)}, wanted ${kept.toFixed(4)}; backlight ${panel.raw}`);
check('found: ... eased, never beyond it', panel.writes.length - from > 3 &&
    panel.writes.slice(from).every(v => v >= 145 && v < 826), `written ${written(from)}`);
check('found: ... the distance kept as it was', keptDistance() === distance, `${keptDistance()}`);
await stop();

// a first start: no distance kept, the curve
panel.raw = 826;
persistent.delete(DISTANCE);
from = panel.writes.length;
await start();
manager.autoBrightnessTarget = 0.667;
check('found: none kept: eased to auto\'s curve', await until(() => manager.globalScale.value === curve(10), 30000) &&
    panel.raw === rawOf(curve(10)), `${manager.globalScale.value.toFixed(4)}, wanted ${curve(10).toFixed(4)}; ` +
    `backlight ${panel.raw}`);
await stop();

// the backlight read again from outside before the light has held (mutter's uevent of the shell's own write from
// before VibeOS): still no one's
panel.raw = 826;
keepDistance(distance);
await start();
manager.autoBrightnessTarget = 0.667;
backlight.brightness = 700;
from = panel.writes.length;
check('found: a level read from outside before the light has held: eased to the user\'s distance all the same',
    await until(() => manager.globalScale.value === kept, 30000) && panel.raw === 145,
    `${manager.globalScale.value.toFixed(4)}, wanted ${kept.toFixed(4)}; backlight ${panel.raw}`);
check('found: ... from 700, never beyond the user\'s level', panel.writes.length - from > 3 &&
    panel.writes.slice(from).every(v => v >= 145 && v < 700), `written ${written(from)}`);
await stop();

// the user's slider before the light has held: theirs
panel.raw = 826;
keepDistance(distance);
await start();
manager.autoBrightnessTarget = 0.667;
manager.globalScale.value = levelOf(600);
await spin(100);
from = panel.writes.length;
await spin(SETTLE + 600);
check('found: the user\'s slider before the light has held: their level kept', panel.raw === 600 &&
    panel.writes.length === from, `backlight ${panel.raw}, written ${written(from)}`);
await stop();
check('found: ... and their distance kept for a next start', Math.abs(keptDistance() - (levelOf(600) - curve(10))) <
    1e-9, `${keptDistance()}, wanted ${levelOf(600) - curve(10)}`);

// ---- put back: a GNOME Shell with the old patch 0007 finds a level an older VibeOS saved (the Xiaomi Pad 5, 15:07) --
// its lookup takes '' and the EDID's nulls as equal; the panel's strings '' do the same with the shell under test
const edid = [monitor.get_vendor, monitor.get_product, monitor.get_serial];
monitor.get_vendor = monitor.get_product = monitor.get_serial = () => '';
const saveAs = level => persistent.set('brightnesses',
    new GLib.Variant('a(sssssd)', [['', '', '', 'default', 'DSI-1', level]]));
read(2);
panel.raw = 87;
keepDistance(levelOf(87) - curve(2));
saveAs(0.1665);                          // 87 on the slider's curve, as fb8b5c41's brightness.js saved it
from = panel.writes.length;
await start();
check('put back: (the shell had put the level back on its straight line, 357)', panel.writes[from] === 357,
    `written ${written(from)}`);
check('put back: on the curve again, the backlight as it was saved, 87', panel.raw === 87 &&
    written(from) === '357,87', `backlight ${panel.raw}, written ${written(from)}`);
check('put back: ... the shell\'s store of levels emptied', persistent.get('brightnesses') === null,
    `${persistent.get('brightnesses')?.print(true)}`);
manager.autoBrightnessTarget = 0.667;
await spin(SETTLE + 600);
check('put back: ... and the light held at 2 lux: nothing more written', panel.raw === 87 &&
    written(from) === '357,87', `backlight ${panel.raw}, written ${written(from)}`);
await stop();

// a reading the shell saved itself (300 ms into a start, before VibeOS empties the store): on its steps, as it is
read(10);
panel.raw = 145;
keepDistance(distance);
saveAs(125 / 2027);
from = panel.writes.length;
await start();
check('put back: a reading the shell saved itself: nothing written', panel.raw === 145 && panel.writes.length === from,
    `backlight ${panel.raw}, written ${written(from)}`);
await stop();
[monitor.get_vendor, monitor.get_product, monitor.get_serial] = edid;

// ---- on: the user turns auto on --------------------------------------------------------------------------------
power.set_boolean('ambient-enabled', false);
read(300);
await start();
from = panel.writes.length;
power.set_boolean('ambient-enabled', true);
manager.autoBrightnessTarget = 0.667;
await spinReal(SETTLE - 200);
check('on: auto turned on: nothing before the light has held', panel.writes.length === from,
    `written ${written(from)}`);
check('on: ... then auto\'s curve', await until(() => Math.abs(manager.globalScale.value - curve(300)) < 0.005, 3000),
    `${manager.globalScale.value.toFixed(3)}, wanted ${curve(300).toFixed(3)}`);

// the setting written again as it was (Settings, gsettings): auto was on already, the next screen-on keeps the level
manager.globalScale.value = curve(300) - 0.1;
await spin(300);
from = panel.writes.length;
power.set_boolean('ambient-enabled', true);
await spin(200);
manager.autoBrightnessTarget = -1;
await spin(300);
manager.autoBrightnessTarget = 0.667;
await spin(SETTLE + 600);
check('on: the setting written again as it was, then the screen off and on: nothing written, not the curve',
    panel.writes.length === from, `written ${written(from)}`);

// auto off and on again, and the user's slider before the light has held: theirs, kept
power.set_boolean('ambient-enabled', false);
await spin(200);
power.set_boolean('ambient-enabled', true);
await spin(200);
manager.globalScale.value = curve(300) + 0.05;
await spin(300);
from = panel.writes.length;
await spin(SETTLE + 600);
check('on: auto turned on, the user\'s slider before the light has held: their level kept',
    panel.writes.length === from && Math.abs(manager.globalScale.value - curve(300) - 0.05) < 0.001,
    `${manager.globalScale.value.toFixed(3)}, written ${written(from)}`);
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
