// brightness-keep.js: run by brightness-keep.sh, beside GNOME Shell's misc/brightnessManager.js and
// misc/signalTracker.js and brightness.js (ext/), with stand-ins for mutter's monitors and backlight.
//
// The Tab S5e (owner, 12-05): "if I change screen scale, brightness drops to zero". Its panel has no EDID, its
// backlight 255 steps (mutter's minimum 2), and the shell had saved 0.105, adaptive brightness's level at 0 lux.
// A level set by Settings' slider goes through mutter (SetBacklight): the shell follows it and, before brightness.js
// kept levels, never saved it; a scale change made the scales again from the saved 0.105.
//
// Only the user and auto brightness change the brightness (owner, 12-19): a start keeps the backlight as it is, not a
// level saved (none is saved any more, nor auto's distance from its curve), and gsd-power's idle dim lowers it through
// the shell and puts it back exactly, a monitor change while dimmed writing nothing.
import GLib from 'gi://GLib';
import GObject from 'gi://GObject';
import System from 'system';

Math.clamp ??= (x, lower, upper) => Math.min(Math.max(x, lower), upper);
globalThis._ = s => s;
// the shell's code uses iterator helpers (SpiderMonkey 131 on): an older gjs (a desk's, with SHELL_LIB) gets the ones
// it uses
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
// as the shell's environment.js has them
const SignalTracker = await import(`file://${DIR}/misc/signalTracker.js`);
GObject.Object.prototype.connectObject = function (...args) {
    SignalTracker.connectObject(this, ...args);
};
GObject.Object.prototype.disconnectObject = function (...args) {
    SignalTracker.disconnectObject(this, ...args);
};

let failures = 0;
function check(name, ok, detail = '') {
    print(`${ok ? 'PASS' : 'FAIL'} ${name}${detail ? ` (${detail})` : ''}`);
    if (!ok)
        failures++;
}

function spin(ms) {
    const loop = GLib.MainLoop.new(null, false);
    GLib.timeout_add(GLib.PRIORITY_DEFAULT, ms, () => {
        loop.quit();
        return GLib.SOURCE_REMOVE;
    });
    loop.run();
}

// the panel: the kernel's backlight (raw steps up to max), mutter's minimum for it (max/100, at least 1; 0 for a
// raw backlight of fewer than 100 steps), and every value written to it
function panel(max, raw) {
    return {
        max, raw, min: max < 99 ? 0 : Math.max(1, Math.trunc(max / 100)), writes: [],
        write(v) {
            this.raw = v;
            this.writes.push(v);
        },
    };
}

// mutter's MetaBacklightSysfs: read once as it is made (clamped to its range), set through
// meta_backlight_set_brightness
const Backlight = GObject.registerClass({
    GTypeName: 'TestBacklight',
    Properties: {
        'brightness': GObject.ParamSpec.int('brightness', null, null, GObject.ParamFlags.READWRITE, -1, 100000, 0),
    },
}, class Backlight extends GObject.Object {
    constructor(p, firstRead) {
        super();
        this._panel = p;
        this._value = Math.clamp(firstRead ?? p.raw, p.min, p.max);
    }

    get brightnessMin() {
        return this._panel.min;
    }

    get brightnessMax() {
        return this._panel.max;
    }

    get brightness() {
        return this._value;
    }

    set brightness(v) {
        v = Math.clamp(v, this._panel.min, this._panel.max);
        if (v === this._value)
            return;
        this._value = v;
        this._panel.write(v);
        this.notify('brightness');
    }

    // the kernel's value changed by itself (udev), read again
    reread(raw) {
        this._panel.raw = raw;
        const v = Math.clamp(raw, this._panel.min, this._panel.max);
        if (v === this._value)
            return;
        this._value = v;
        this.notify('brightness');
    }
});

// a DSI panel: no EDID
class Monitor {
    constructor(backlight) {
        this._backlight = backlight;
    }

    get_backlight() {
        return this._backlight;
    }

    is_active() {
        return true;
    }

    get_vendor() {
        return null;
    }

    get_product() {
        return null;
    }

    get_serial() {
        return null;
    }

    get_color_mode_string() {
        return 'default';
    }

    get_connector() {
        return 'DSI-1';
    }

    get_display_name() {
        return 'Built-in display';
    }
}

class LogicalMonitor {
    constructor(monitor) {
        this._monitor = monitor;
    }

    get_monitors() {
        return [this._monitor];
    }

    get_number() {
        return 0;
    }
}

// mutter's monitor manager: at every monitor change (a scale, a turn) the logical monitors and every monitor's
// backlight made again (meta_monitor_create_backlight), then monitors-changed
const MonitorManager = GObject.registerClass({
    GTypeName: 'TestMonitorManager',
    Signals: {'monitors-changed': {}},
}, class MonitorManager extends GObject.Object {
    constructor(p) {
        super();
        this._panel = p;
        this._make();
    }

    _make(firstRead) {
        this._monitor = new Monitor(new Backlight(this._panel, firstRead));
        this._logical = [new LogicalMonitor(this._monitor)];
    }

    get_logical_monitors() {
        return this._logical;
    }

    get backlight() {
        return this._monitor.get_backlight();
    }

    reconfigure(firstRead) {
        this._make(firstRead);
        this.emit('monitors-changed');
    }
});

const persistent = new Map();
let monitorManager = null;
globalThis.global = {
    backend: {
        get_monitor_manager: () => monitorManager,
        get_current_logical_monitor: () => monitorManager.get_logical_monitors()[0],
    },
    get_persistent_state: (type, name) => persistent.get(name) ?? null,
    set_persistent_state: (name, value) => persistent.set(name, value),
    connect_after: () => 0,     // the signal tracker's 'shutdown'
};
const saved = () => persistent.get('brightnesses')?.deepUnpack().find(t => t[4] === 'DSI-1')?.[5];

const Main = await import(`file://${DIR}/ui/main.js`);
const {BrightnessManager} = await import(`file://${DIR}/misc/brightnessManager.js`);
const {Brightness} = await import(`file://${DIR}/ext/brightness.js`);

// the shell starting: its manager, then the extension's brightness.js
function start(p) {
    monitorManager = new MonitorManager(p);
    const manager = new BrightnessManager();
    Main.setBrightnessManager(manager);
    const brightness = new Brightness();
    spin(400);
    return {manager, brightness};
}

const level = (p, raw) => ((raw - p.min) / (p.max - p.min)) ** (1 / 1.9);
const near = (a, b) => Math.abs(a - b) < 0.002;

// --- the S5e
const s5e = panel(255, 71);
persistent.set('brightnesses', new GLib.Variant('a(sssssd)', [['', '', '', 'default', 'DSI-1', 0.105]]));
let {manager, brightness} = start(s5e);
check('started: the backlight kept as it is, not the level saved', s5e.raw === 71 && s5e.writes.length === 0,
    `backlight ${s5e.raw}, written ${s5e.writes.join(',') || 'nothing'}; ` +
    `${Math.round(2 + 253 * 0.105 ** 1.9)} is the level saved`);
check('... the shell\'s store of levels emptied', saved() === undefined, `saved ${saved()}`);

// Settings' slider: SetBacklight, through mutter
monitorManager.backlight.brightness = 140;
spin(400);
check('Settings\' slider to 140: the shell follows', near([...manager.scales][0].value, level(s5e, 140)),
    `${[...manager.scales][0].value}`);
check('... the shade\'s slider too', near(manager.globalScale.value, level(s5e, 140)), `${manager.globalScale.value}`);
check('... and saves nothing', saved() === undefined, `saved ${saved()}`);

// the owner's scale change
let writes = s5e.writes.length;
monitorManager.reconfigure();
spin(400);
check('scale changed: the backlight stays at 140', s5e.raw === 140 && s5e.writes.length === writes,
    `backlight ${s5e.raw}, written ${s5e.writes.slice(writes).join(',') || 'nothing'}; 71 is the old level`);

// a change whose new backlight reads the panel at 0 (coming back up)
monitorManager.reconfigure(0);
spin(400);
check('changed, the panel read at 0 as it comes up: the backlight back at 140', s5e.raw === 140,
    `backlight ${s5e.raw}`);

// just after a change, the kernel's value at 0 for a moment (the panel coming back up): put back
monitorManager.reconfigure();
spin(100);
monitorManager.backlight.reread(0);
spin(200);
check('read at its bottom just after a change: the level before put back', s5e.raw === 140, `backlight ${s5e.raw}`);

// gsd-power's idle dim (ShellDBus.SetDimming): through the shell, to idle-brightness (30) of the slider at most
writes = s5e.writes.length;
manager.dimming = true;
spin(200);
const dim = Math.round(2 + 253 * 0.3 ** 1.9);
check('dimmed: the backlight at idle-brightness of the slider', s5e.raw === dim && s5e.writes.length === writes + 1,
    `backlight ${s5e.raw}, wanted ${dim}`);
check('... the slider where it was', near(manager.globalScale.value, level(s5e, 140)),
    `${manager.globalScale.value}`);
writes = s5e.writes.length;
monitorManager.reconfigure();
spin(400);
check('dimmed, a monitor change: nothing written (no flash of the level undimmed)', s5e.raw === dim &&
    s5e.writes.length === writes, `written ${s5e.writes.slice(writes).join(',') || 'nothing'}`);
manager.dimming = false;
spin(200);
check('undimmed: the backlight back exactly', s5e.raw === 140, `backlight ${s5e.raw}`);

// the darkest, by the shade's slider (the shell's own): kept, saved, and a step above 0
manager.globalScale.value = 0;
spin(400);
check('the shade\'s slider at its darkest: the backlight at mutter\'s minimum', s5e.raw === s5e.min,
    `backlight ${s5e.raw}`);
monitorManager.reconfigure();
spin(400);
check('... and kept through a change', s5e.raw === s5e.min, `backlight ${s5e.raw}`);
manager.globalScale.value = 0.5;
spin(400);
const half = s5e.raw;
check('the shade\'s slider at the middle', half === Math.round(2 + 253 * 0.5 ** 1.9), `backlight ${half}`);

// the panel read at its bottom long after a change (the screen off, say): followed, never kept nor put back
spin(2100);
monitorManager.backlight.reread(0);
spin(400);
check('read at its bottom later: followed', [...manager.scales][0].value === 0 &&
    monitorManager.backlight.brightness === s5e.min, `level ${[...manager.scales][0].value}`);
monitorManager.reconfigure();
spin(400);
check('... and not what a change keeps', s5e.raw === half, `backlight ${s5e.raw}`);

// nothing kept for a next start: no level, and no distance of auto's (the next start's first reading takes it)
check('nothing kept for a next start but the emptied store of levels',
    [...persistent.entries()].every(([k, v]) => k === 'brightnesses' && v === null),
    `${[...persistent.keys()].join(', ')}`);

// a new start: the backlight as systemd-backlight restored it, kept
brightness.destroy();
check('destroyed: the scales\' sync is the shell\'s own again',
    !Object.prototype.hasOwnProperty.call(manager, '_getSavedBrightnesses') &&
    [...manager.scales].every(s => !s._vibeosTracked));
// (the old manager's own saves from now on are an unpatched shell's: they throw on the panel's null EDID strings,
// and are not this test's)
manager._setState = () => {};
s5e.raw = 200;
writes = s5e.writes.length;
({manager, brightness} = start(s5e));
check('restarted: the backlight kept as it is', s5e.raw === 200 && s5e.writes.length === writes,
    `backlight ${s5e.raw}, written ${s5e.writes.slice(writes).join(',') || 'nothing'}`);
brightness.destroy();
manager._setState = () => {};

// --- a backlight of 16 steps: mutter's range starts at 0, the darkest step is 1
const small = panel(15, 8);
persistent.clear();
({manager, brightness} = start(small));
manager.globalScale.value = 0;
spin(400);
check('16 steps, the slider at its darkest: the backlight at 1, never 0', small.raw === 1 && !small.writes.includes(0),
    `written ${small.writes.join(',')}`);
monitorManager.reconfigure();
spin(400);
check('... kept through a change', small.raw === 1 && !small.writes.includes(0), `written ${small.writes.join(',')}`);
brightness.destroy();

print(failures ? `${failures} FAILED` : 'all passed');
System.exit(failures ? 1 : 0);
