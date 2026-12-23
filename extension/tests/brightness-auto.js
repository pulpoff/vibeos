// brightness-auto.js: run by brightness-auto.sh, beside GNOME Shell's misc/brightnessManager.js and
// misc/signalTracker.js and brightness.js (ext/), with a stand-in backlight and a stand-in iio-sensor-proxy.
//
// The Xiaomi Pad 5 (12-19), auto brightness on: iio-sensor-proxy crashed as Compass opened, and the brightness rose by
// itself. The owner's rule: only the user and auto brightness change it.
//
//   follow    auto on: the shell claims the light (iio-sensor-proxy sends its readings only to the clients that
//             claimed it), the first reading moves nothing (the user's distance kept from before puts the level
//             there), a brighter room eases the brightness up
//   gone      the service gone: the brightness stays (no hand-over of gsd-power's last target to the shell's own auto
//             brightness), nothing written
//   back      started again: the light claimed again; the light appearing (0, "vendor") and a stray first reading
//             (1 lux) move nothing; the light as it was moves nothing; a darker room after that eases it down
//   off       auto turned off while the service is gone (gsd-power's target stays: it has no sensor to let go of),
//             then the service back: nothing claimed, nothing written; readings to everyone move nothing
//   destroy   the extension off: nothing written, gsd-power's last target not handed over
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

// ---- the panel: 255 steps, mutter's minimum 2, every value written ----------------------------------------------
const panel = {max: 255, min: 2, raw: 71, writes: []};
const Backlight = GObject.registerClass({
    GTypeName: 'TestBacklight',
    Properties: {
        'brightness': GObject.ParamSpec.int('brightness', null, null, GObject.ParamFlags.READWRITE, -1, 100000, 0),
    },
}, class Backlight extends GObject.Object {
    constructor() {
        super();
        this._value = panel.raw;
    }

    get brightnessMin() {
        return panel.min;
    }

    get brightnessMax() {
        return panel.max;
    }

    get brightness() {
        return this._value;
    }

    set brightness(v) {
        v = Math.clamp(v, panel.min, panel.max);
        if (v === this._value)
            return;
        this._value = v;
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
const persistent = new Map([['brightnesses', new GLib.Variant('a(sssssd)', [['', '', '', 'default', 'DSI-1', 0.5]])]]);
globalThis.global = {
    backend: {
        get_monitor_manager: () => monitorManager,
        get_current_logical_monitor: () => logical,
    },
    get_persistent_state: (type, name) => persistent.get(name) ?? null,
    set_persistent_state: (name, value) => persistent.set(name, value),
    connect_after: () => 0,
};

// ---- iio-sensor-proxy: a process of its own (a bus connection), started again as a new one -------------------------
const SENSOR_BUS = 'net.hadess.SensorProxy';
const SENSOR_PATH = '/net/hadess/SensorProxy';
const SENSOR_XML = `<node><interface name="net.hadess.SensorProxy">
  <method name="ClaimLight"/><method name="ReleaseLight"/>
  <property name="HasAmbientLight" type="b" access="read"/>
  <property name="LightLevelUnit" type="s" access="read"/>
  <property name="LightLevel" type="d" access="read"/>
</interface></node>`;
const address = GLib.getenv('DBUS_SYSTEM_BUS_ADDRESS');
let sensor = null;
// all the claims and releases of every start, as [unique name of the claimant, start]
const claims = [], releases = [];
let starts = 0;

async function startSensor() {
    const conn = Gio.DBusConnection.new_for_address_sync(address,
        Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION, null, null);
    // a new process: no claims, no reading yet (LightLevel 0 in "vendor" units, as iio-sensor-proxy's are then)
    const s = {conn, start: ++starts, level: 0, unit: 'vendor', read: false, clients: new Set(), waiting: []};
    s.iface = Gio.DBusExportedObject.wrapJSObject(SENSOR_XML, {
        ClaimLightAsync(_params, invocation) {
            const sender = invocation.get_sender();
            claims.push([sender, s.start]);
            s.clients.add(sender);
            // the claim returns with the sensor's first reading
            if (s.read)
                invocation.return_value(null);
            else
                s.waiting.push(invocation);
        },
        ReleaseLightAsync(_params, invocation) {
            releases.push([invocation.get_sender(), s.start]);
            s.clients.delete(invocation.get_sender());
            invocation.return_value(null);
        },
        get HasAmbientLight() {
            return true;
        },
        get LightLevelUnit() {
            return s.unit;
        },
        get LightLevel() {
            return s.level;
        },
    });
    s.iface.export(conn, SENSOR_PATH);
    let owned = false;
    Gio.bus_own_name_on_connection(conn, SENSOR_BUS, Gio.BusNameOwnerFlags.NONE, () => (owned = true), null);
    await until(() => owned, 2000);
    sensor = s;
}

// properties changed, to the clients that claimed the light only (iio-sensor-proxy's send_dbus_event_for_client)
function sendToClaimants(props) {
    for (const client of sensor.clients) {
        sensor.conn.emit_signal(client, SENSOR_PATH, 'org.freedesktop.DBus.Properties', 'PropertiesChanged',
            new GLib.Variant('(sa{sv}as)', [SENSOR_BUS, props, []]));
    }
    sensor.conn.flush_sync(null);
}

// a reading of the light: to the claimants, and the claims waiting for it returned
function read(lux) {
    sensor.level = lux;
    sensor.unit = 'lux';
    sensor.read = true;
    sendToClaimants({LightLevelUnit: new GLib.Variant('s', 'lux'), LightLevel: new GLib.Variant('d', lux)});
    for (const invocation of sensor.waiting.splice(0))
        invocation.return_value(null);
}

// the light found as the claims came in (the vibeos1 patch's send_driver_changed_dbus_event): its Has property and
// LightLevel as it is, 0 in "vendor" units before a reading
function appears() {
    sendToClaimants({HasAmbientLight: new GLib.Variant('b', true), LightLevelUnit: new GLib.Variant('s', 'vendor'),
        LightLevel: new GLib.Variant('d', 0)});
}

// a reading sent to every client on the bus, claimed or not
function readToAll(lux) {
    sensor.level = lux;
    sensor.conn.emit_signal(null, SENSOR_PATH, 'org.freedesktop.DBus.Properties', 'PropertiesChanged',
        new GLib.Variant('(sa{sv}as)', [SENSOR_BUS, {LightLevelUnit: new GLib.Variant('s', 'lux'),
            LightLevel: new GLib.Variant('d', lux)}, []]));
    sensor.conn.flush_sync(null);
}

function crash() {
    sensor.conn.close_sync(null);
    sensor = null;
}

const shell = Gio.DBus.system.get_unique_name();
const shellClaims = start => claims.filter(([c, s]) => c === shell && s === start).length;
const shellReleases = start => releases.filter(([c, s]) => c === shell && s === start).length;

// ---- the shell ------------------------------------------------------------------------------------------------
const Main = await import(`file://${DIR}/ui/main.js`);
const {BrightnessManager} = await import(`file://${DIR}/misc/brightnessManager.js`);
const {Brightness} = await import(`file://${DIR}/ext/brightness.js`);
const power = new Gio.Settings({schema_id: 'org.gnome.settings-daemon.plugins.power'});

const curve = lux => 0.105 + 0.2 * Math.log10(1 + lux);
const written = from => panel.writes.slice(from).join(',') || 'nothing';

await startSensor();
read(100);                              // gsd-power's claim had it reading
power.set_boolean('ambient-enabled', true);
// the user's distance from auto's curve, kept from the session before: where the start finds the level at 100 lux
persistent.set('vibeos-auto-brightness-distance',
    new GLib.Variant('d', ((panel.raw - panel.min) / (panel.max - panel.min)) ** (1 / 1.9) - curve(100)));
const manager = new BrightnessManager();
Main.setBrightnessManager(manager);
const brightness = new Brightness();
await spin(300);
const level = () => manager.globalScale.value;
const start = level();
check('started: the backlight kept as it is, not the level saved', panel.raw === 71 && panel.writes.length === 0,
    `backlight ${panel.raw}, written ${written(0)}`);
// gsd-power's target (ShellDBus.SetAutoBrightnessTarget): auto on, the screen on
manager.autoBrightnessTarget = 0.6;
await spin(200);

// ---- follow
check('follow: auto on: the shell claims the light', await until(() => shellClaims(1) === 1, 2000),
    `${shellClaims(1)} claims`);
let from = panel.writes.length;
await spin(SETTLE + 400);
check('follow: the first reading moves nothing', panel.writes.length === from && level() === start,
    `written ${written(from)}`);
read(3000);
const brighter = Math.clamp(start + curve(3000) - curve(100), 0, 1);
check('follow: a brighter room: the brightness eased up to the curve', await until(() =>
    Math.abs(level() - brighter) < 0.01, 8000), `${level().toFixed(3)}, wanted ${brighter.toFixed(3)}`);
check('follow: ... eased, not a jump', panel.writes.length - from > 3, `${panel.writes.length - from} writes`);
check('follow: the shell\'s own auto brightness unused', manager._abTarget === -1, `${manager._abTarget}`);
await spin(300);

// ---- gone
const raw = panel.raw;
from = panel.writes.length;
crash();
await spin(1500);
check('gone: the service crashed: nothing written', panel.writes.length === from && panel.raw === raw,
    `written ${written(from)}`);
check('gone: ... the shell\'s own auto brightness not handed gsd-power\'s target', manager._abTarget === -1,
    `${manager._abTarget}`);

// ---- back
await startSensor();
check('back: started again: the light claimed again', await until(() => shellClaims(2) === 1, 3000),
    `${shellClaims(2)} claims`);
appears();
await spin(100);
read(1);                                // a stray first reading
await spin(100);
read(3000);                             // the light as it was
await spin(SETTLE + 600);
check('back: the light appearing, a stray first reading and the light as before: nothing written',
    panel.writes.length === from && panel.raw === raw, `written ${written(from)}`);
read(300);
// the owner's distance from the curve as it was (the ease up stopped as the service went)
const darker = Math.clamp(start + curve(300) - curve(100), 0, 1);
check('back: a darker room after that: eased down to the curve', await until(() =>
    Math.abs(level() - darker) < 0.01, 12000), `${level().toFixed(3)}, wanted ${darker.toFixed(3)}`);
check('back: ... the brightness never under it on the way', panel.writes.slice(from).every(v =>
    v >= Math.round(2 + 253 * (darker - 0.01) ** 1.9)), `written ${written(from)}`);

// ---- off
crash();
await spin(300);
from = panel.writes.length;
const rawOff = panel.raw;
power.set_boolean('ambient-enabled', false);  // gsd-power, with no sensor to let go of, sends no -1
await spin(300);
await startSensor();
await spin(800);
read(20000);
await spin(SETTLE + 600);
readToAll(5);
await spin(SETTLE + 600);
check('off: auto off, the service back: the light not claimed', shellClaims(3) === 0, `${shellClaims(3)} claims`);
check('off: ... nothing written, by readings to everyone either', panel.writes.length === from &&
    panel.raw === rawOff, `written ${written(from)}`);
check('off: ... the shell\'s own auto brightness not on', manager._abTarget === -1, `${manager._abTarget}`);

// ---- the user's slider still moves it, auto off
manager.globalScale.value = 0.3;
await spin(300);
check('off: the user\'s slider still sets it', panel.writes.length > from, `written ${written(from)}`);

// ---- destroy, auto on again
power.set_boolean('ambient-enabled', true);
manager.autoBrightnessTarget = 0.7;
await until(() => shellClaims(3) === 1, 2000);
read(20000);
await spin(SETTLE + 300);
await spin(4000);                             // whatever auto did from the curve (auto turned on), done
from = panel.writes.length;
const rawEnd = panel.raw;
brightness.destroy();
// (the manager's own saves from now on are an unpatched shell's: they throw on the panel's null EDID strings, as in
// brightness-keep.js)
manager._setState = () => {};
await spin(500);
check('destroy: nothing written', panel.writes.length === from && panel.raw === rawEnd, `written ${written(from)}`);
check('destroy: ... gsd-power\'s last target not handed over', manager._abTarget === -1, `${manager._abTarget}`);
check('destroy: ... the light let go', await until(() => shellReleases(3) === 1, 2000),
    `${shellReleases(3)} releases`);

print(failures ? `${failures} FAILED` : 'all passed');
System.exit(failures ? 1 : 0);
