// The AOD's panel and whether the AOD shows (aod-showing.sh runs it on copies whose GNOME Shell imports are stand-ins).
//
//   panels    the panel a device's udev rule leaves the shell: lpm and self_clock writable (the panel's own clock),
//             lpm alone (the S10e from 0.1.6+1: the shell's time), neither (the S20)
//   time      the shell's time goes into the panel's low power mode once the AOD has faded in, once; a panel without
//             one is left alone; with the panel's clock the start waits for its frame, as before
//   showing   power.js's state as vibeos.Shell AodShowing on the test's bus: false awake and black, true with the
//             AOD, each change announced once, and nothing after the service is gone
//   plugged   power.js: a panel with a low power mode (the S10e's) shows the AOD on its battery as before, whatever the
//             charger does; one without (the S20's) only on a charger: black after a start on the battery, the AOD
//             at a plug while asleep, black at an unplug, a plug during the sleep's fade, a tablet's wake floor
//   motion    a slide of the keys (keyboard/motion.js) goes out as vibeos.Shell's KeyboardMotion, its values kept
//   claim     HandleKeyboard: an app's claim of the keys (keyboard/claims.js) is told to the keyboard, made and ended
//             once each, given back with false, and ends when its caller leaves the bus
//   volume    TakeVolumeKeys (Vibe's for its card, the Camera's, the Clock's): a key reaches the app that took them only
//             while that app is in front, as its "volume-key" action, at its path on the connection that took them;
//             given back with false, when that caller leaves the bus (the app gone, or killed), and with the service
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import System from 'system';

import {Aod, Panel} from './a/aod.js';
import {Power, State} from './p/power.js';
import {Power as TabletPower} from './q/power.js';
import {Service} from './p/service.js';
import {KeyboardMotion} from './p/keyboard/motion.js';
import {keyboardClaimed} from './p/keyboard/claims.js';
import {claimsChanged} from './p/keyboard/keyboard.js';
import {state as shellState} from './p/shell.js';

Gio._promisify(Gio.DBusConnection.prototype, 'call');

let failed = 0;
function check(name, ok, detail = '') {
    print(ok ? 'PASS' : 'FAIL', name, detail);
    if (!ok)
        failed++;
}

const wait = ms => new Promise(resolve => GLib.timeout_add(GLib.PRIORITY_DEFAULT, ms, () => {
    resolve();
    return GLib.SOURCE_REMOVE;
}));

// --- the panels

const devices = `${GLib.getenv('AOD_TEST_SYS')}/bus/mipi-dsi/devices`;

function rmTree(path) {
    const file = Gio.File.new_for_path(path);
    const info = file.query_info('standard::type', Gio.FileQueryInfoFlags.NOFOLLOW_SYMLINKS, null);
    if (info.get_file_type() === Gio.FileType.DIRECTORY) {
        const en = file.enumerate_children('standard::name', Gio.FileQueryInfoFlags.NOFOLLOW_SYMLINKS, null);
        for (let i; (i = en.next_file(null));)
            rmTree(`${path}/${i.get_name()}`);
    }
    file.delete(null);
}

function setMode(path, mode) {
    Gio.File.new_for_path(path).set_attribute_uint32('unix::mode', mode, Gio.FileQueryInfoFlags.NONE, null);
}

// one DSI device with these attribute files ({name: mode}, empty), the only one under the test's /sys
let serial = 0;
function device(attrs) {
    rmTree(devices);
    const dir = `${devices}/4-000${serial++}`;
    GLib.mkdir_with_parents(dir, 0o755);
    for (const [name, mode] of Object.entries(attrs)) {
        GLib.file_set_contents(`${dir}/${name}`, '');
        setMode(`${dir}/${name}`, mode);
    }
    return dir;
}

const read = path => new TextDecoder().decode(GLib.file_get_contents(path)[1]);

function canWrite(path) {
    return Gio.File.new_for_path(path).query_info('access::can-write', Gio.FileQueryInfoFlags.NONE, null)
        .get_attribute_boolean('access::can-write');
}

// an Aod as far as shown() looks at it
function fakeAod(panel, useClock) {
    return {_panel: panel, _useClock: useClock, _running: false, _startId: 0,
        _clearStart: Aod.prototype._clearStart, _startClock() {}};
}

async function panels() {
    // the S10e of 0.1.6: both attributes the video group's
    let dir = device({lpm: 0o664, self_clock: 0o664});
    let panel = new Panel();
    check('lpm and self_clock writable: the panel\'s own clock', panel.hasLowPower && panel.hasClock);

    // the S10e from 0.1.6+1: self_clock root's (0644 on the phone; here 0444, which the test's user cannot write)
    dir = device({lpm: 0o664, self_clock: 0o444});
    if (canWrite(`${dir}/self_clock`)) {
        print('SKIP a read-only self_clock: this user writes it anyway (root?)');
    } else {
        panel = new Panel();
        check('lpm alone writable: the shell\'s time, with a low power mode', panel.hasLowPower && !panel.hasClock);

        const aod = fakeAod(panel, false);
        Aod.prototype.shown.call(aod);
        await panel._queue;
        check('the time faded in: the panel into its low power mode', read(`${dir}/lpm`) === '10', read(`${dir}/lpm`));
        check('the time faded in: no clock start waits', aod._startId === 0);
        GLib.file_set_contents(`${dir}/lpm`, '');
        Aod.prototype.shown.call(aod);
        await panel._queue;
        check('shown again: written once only', read(`${dir}/lpm`) === '', read(`${dir}/lpm`));
        panel.lowPower(false);
        await panel._queue;
        check('the wake: out of the low power mode', read(`${dir}/lpm`) === '0', read(`${dir}/lpm`));
        check('self_clock never written', read(`${dir}/self_clock`) === '');
    }

    // the S20: no low power mode at all
    device({});
    panel = new Panel();
    check('no lpm: neither', !panel.hasLowPower && !panel.hasClock);
    let threw = null;
    try {
        Aod.prototype.shown.call(fakeAod(panel, false));
        await panel._queue;
    } catch (e) {
        threw = e;
    }
    check('no lpm: the time faded in, nothing written, nothing thrown', threw === null, `${threw}`);

    // the panel's own clock: its start waits for the frame with the dial, and lpm comes with that start, as before
    dir = device({lpm: 0o664, self_clock: 0o664});
    panel = new Panel();
    const aod = fakeAod(panel, true);
    Aod.prototype.shown.call(aod);
    await panel._queue;
    check('the panel\'s clock: its start waits for the dial\'s frame', aod._startId !== 0);
    check('the panel\'s clock: lpm not written by shown()', read(`${dir}/lpm`) === '', read(`${dir}/lpm`));
    aod._clearStart();
}

// --- vibeos.Shell AodShowing

async function showing() {
    const power = Object.create(Power.prototype);
    for (const [state, want] of [[State.AWAKE, false], [State.ASLEEP, false], [State.DOZING, true]]) {
        power._state = state;
        check(`power.js ${state}: aodShowing ${want}`, power.aodShowing === want);
    }

    // the service as the shell makes it, on the test's bus; the sleep daemon's side is another connection. It
    // watches the window in front (KeyboardOverlap): a display with none, whose signals go nowhere
    globalThis.global ??= {display: {focus_window: null, connectObject() {}, disconnectObject() {}}};
    const service = new Service(null);
    const client = Gio.DBusConnection.new_for_address_sync(GLib.getenv('DBUS_SESSION_BUS_ADDRESS'),
        Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION, null, null);
    const announced = [];
    const intervals = [];
    client.signal_subscribe('vibeos.Shell', 'org.freedesktop.DBus.Properties', 'PropertiesChanged', '/vibeos/Shell',
        null, Gio.DBusSignalFlags.NONE, (_c, _sender, _path, _iface, _signal, params) => {
            const [iface, changed] = params.deepUnpack();
            if (iface === 'vibeos.Shell' && 'AodShowing' in changed)
                announced.push(changed.AodShowing.deepUnpack());
            if (iface === 'vibeos.Shell' && 'AodInterval' in changed)
                intervals.push(changed.AodInterval.deepUnpack());
        });
    const get = async (prop = 'AodShowing') => {
        const reply = await client.call('vibeos.Shell', '/vibeos/Shell', 'org.freedesktop.DBus.Properties', 'Get',
            new GLib.Variant('(ss)', ['vibeos.Shell', prop]), new GLib.VariantType('(v)'),
            Gio.DBusCallFlags.NO_AUTO_START, 2000, null);
        return reply.deepUnpack()[0].deepUnpack();
    };
    for (let i = 0; i < 50; i++) {
        const [owned] = (await client.call('org.freedesktop.DBus', '/org/freedesktop/DBus', 'org.freedesktop.DBus',
            'NameHasOwner', new GLib.Variant('(s)', ['vibeos.Shell']), null, Gio.DBusCallFlags.NONE, -1, null))
            .deepUnpack();
        if (owned)
            break;
        await wait(20);
    }

    check('before the power: false', await get() === false);
    power._state = State.AWAKE;
    service.setPower(power);
    check('awake: false', await get() === false);
    power._state = State.DOZING;
    power.emit('state-changed');
    await wait(100);
    check('the AOD: true', await get() === true);
    power._state = State.AWAKE;
    power.emit('state-changed');
    power._state = State.ASLEEP;
    power.emit('state-changed');
    await wait(100);
    check('awake, then black: false', await get() === false);
    power._state = State.DOZING;
    power.emit('state-changed');
    power.emit('state-changed');
    await wait(100);
    check('each change announced once', JSON.stringify(announced) === '[true,false,true]', JSON.stringify(announced));

    // FocusedApp: the app in front with the screen on, "" with it off; each change announced once, for the data usage
    // daemon (vibeos-datausage)
    const fronts = [];
    client.signal_subscribe('vibeos.Shell', 'org.freedesktop.DBus.Properties', 'PropertiesChanged', '/vibeos/Shell',
        null, Gio.DBusSignalFlags.NONE, (_c, _sender, _path, _iface, _signal, params) => {
            const [iface, changed] = params.deepUnpack();
            if (iface === 'vibeos.Shell' && 'FocusedApp' in changed)
                fronts.push(changed.FocusedApp.deepUnpack());
        });
    check('FocusedApp: the screen off, none', await get('FocusedApp') === '', await get('FocusedApp'));
    shellState.focusApp = {get_id: () => 'vibeos.Browser.desktop'};
    power._state = State.AWAKE;
    power.emit('state-changed');
    await wait(100);
    check('FocusedApp: the screen on, the Browser in front', await get('FocusedApp') === 'vibeos.Browser',
        await get('FocusedApp'));
    power._state = State.ASLEEP;
    power.emit('state-changed');
    power.emit('state-changed');
    await wait(100);
    check('FocusedApp: the screen off again, none', await get('FocusedApp') === '');
    check('FocusedApp: each change announced once', JSON.stringify(fronts) === '["vibeos.Browser",""]',
        JSON.stringify(fronts));
    shellState.focusApp = null;

    // AodInterval: Settings' aod-interval, 15 minutes unless set; a change announced, for the sleep daemon's next sleep
    check('AodInterval: 15 by default', await get('AodInterval') === 15, `${await get('AodInterval')}`);
    const vibeos = new Gio.Settings({schema_id: 'vibeos.Shell'});
    vibeos.set_uint('aod-interval', 5);
    await wait(100);
    check('AodInterval: 5 when Settings says 5', await get('AodInterval') === 5, `${await get('AodInterval')}`);
    check('AodInterval: the change announced', JSON.stringify(intervals) === '[5]', JSON.stringify(intervals));
    vibeos.reset('aod-interval');
    await wait(100);

    // KeyboardMotion: what keyboard/motion.js announces, on the bus as it was, a negative from and a 64-bit start too
    const motions = [];
    client.signal_subscribe('vibeos.Shell', 'vibeos.Shell', 'KeyboardMotion', '/vibeos/Shell', null,
        Gio.DBusSignalFlags.NONE, (_c, _sender, _path, _iface, _signal, params) => {
            motions.push(`${params.get_type_string()} ${JSON.stringify(params.deepUnpack())}`);
        });
    KeyboardMotion.announce(-48, 812, 5_000_000_123_000, 200, 'ease-out-cubic');
    await wait(100);
    check('motion: KeyboardMotion sent', JSON.stringify(motions) ===
        JSON.stringify(['(iixus) [-48,812,5000000123000,200,"ease-out-cubic"]']), JSON.stringify(motions));

    // HandleKeyboard, from callers of their own on the bus, each a connection that can leave it
    const caller = () => Gio.DBusConnection.new_for_address_sync(
        Gio.dbus_address_get_for_bus_sync(Gio.BusType.SESSION, null),
        Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION, null, null);
    const handle = (c, on) => c.call('vibeos.Shell', '/vibeos/Shell', 'vibeos.Shell', 'HandleKeyboard',
        new GLib.Variant('(sb)', ['test.vibeos.Claim', on]), null, Gio.DBusCallFlags.NO_AUTO_START, 2000, null);
    const told = () => JSON.stringify(claimsChanged);
    const first = caller();
    await handle(first, true);
    check('claim: made, and told', keyboardClaimed('test.vibeos.Claim') && told() === '["test.vibeos.Claim"]',
        told());
    check('claim: no other app\'s', !keyboardClaimed('test.vibeos.Other'));
    await handle(first, true);
    check('claim: made again, told once', told() === '["test.vibeos.Claim"]', told());
    first.close_sync(null);
    await wait(200);
    check('claim: its caller left the bus: ended, and told', !keyboardClaimed('test.vibeos.Claim') &&
        claimsChanged.length === 2, told());
    const second = caller();
    await handle(second, true);
    await handle(second, false);
    check('claim: given back with false', !keyboardClaimed('test.vibeos.Claim') && claimsChanged.length === 4, told());
    await handle(second, true);

    // TakeVolumeKeys, as Vibe calls it (vibe-window.c sync_volume_keys) from its connection, where its GApplication
    // takes the "volume-key" action at /vibeos/Agent; the app in front is Shell.WindowTracker's focus_app
    const app = id => ({get_id: () => `${id}.desktop`});
    const vibe = caller();
    const actions = [];
    const ACTION_XML = `<node><interface name="org.freedesktop.Application">
<method name="ActivateAction"><arg type="s" direction="in"/><arg type="av" direction="in"/>
<arg type="a{sv}" direction="in"/></method></interface></node>`;
    const exported = Gio.DBusExportedObject.wrapJSObject(ACTION_XML, {
        ActivateAction: (name, parameter) => actions.push(`${name} ${parameter.map(v => v.deepUnpack())}`),
    });
    exported.export(vibe, '/vibeos/Agent');
    const take = (c, on, id = 'vibeos.Agent') => c.call('vibeos.Shell', '/vibeos/Shell', 'vibeos.Shell',
        'TakeVolumeKeys', new GLib.Variant('(sb)', [id, on]), null, Gio.DBusCallFlags.NO_AUTO_START, 2000, null);
    const press = async direction => {
        const taker = service.volumeKeysTaker();
        taker?.(direction);
        await wait(100);
        return !!taker;
    };
    shellState.focusApp = app('vibeos.Agent');
    check('volume: none taken, Vibe in front: the volume\'s', !await press(1));
    await take(vibe, true);
    shellState.focusApp = app('vibeos.Camera');
    check('volume: taken by Vibe, another app in front: the volume\'s', !await press(1));
    shellState.focusApp = null;
    check('volume: taken by Vibe, the home screen in front: the volume\'s', !await press(-1));
    shellState.focusApp = app('vibeos.Agent');
    check('volume: taken by Vibe, Vibe in front: Vibe\'s, up and down', await press(1) && await press(-1) &&
        JSON.stringify(actions) === '["volume-key 1","volume-key -1"]', JSON.stringify(actions));
    await take(vibe, false);
    check('volume: given back with false: the volume\'s', !await press(1) && actions.length === 2,
        JSON.stringify(actions));
    await take(vibe, true);
    await take(vibe, true);
    await take(vibe, false);
    check('volume: taken twice, given back once: the volume\'s', !await press(1));
    await take(vibe, true);
    exported.unexport();
    vibe.close_sync(null);
    await wait(200);
    check('volume: Vibe gone from the bus (closed, killed): the volume\'s', !await press(1));
    const again = caller();
    await take(again, true);
    service.destroy();
    check('volume: the service gone: no app has them', !service.volumeKeysTaker());
    again.close_sync(null);
    shellState.focusApp = null;
    check('the service gone: its handler too', power.handlerCount === 0, `${power.handlerCount}`);
    check('the service gone: no claim of the keys left', !keyboardClaimed('test.vibeos.Claim'));
    second.close_sync(null);
    await wait(100);
    let gone = false;
    try {
        await get();
    } catch (e) {
        gone = e instanceof GLib.Error;
    }
    check('the service gone: no answer (the sleep daemon then sets no clock alarm)', gone);
    power.emit('state-changed');
}

// --- the AOD on a charger only, for a panel without a low power mode (power.js)

// a Power as far as going to sleep and a charger's plug or unplug look at it; what it does to the panel, the AOD and
// the outputs goes into .did. fade: 'now' ends a fade at once, 'held' keeps it for the test to end (.endFade)
function fakePower(P, {hasLowPower, plugged, aod = true, fade = 'now'}) {
    const p = Object.create(P.prototype);
    const did = [];
    Object.assign(p, {
        _state: State.AWAKE, _system: {battery: {plugged}}, _plugged: plugged, _plugWaitId: 0, _fadeAnim: null,
        _vibeos: {get_boolean: key => key === 'aod' ? aod : true},
        _panel: {hasLowPower, lowPower: on => did.push(`lpm ${on}`), wakeGesture() {}},
        _aod: {visible: false, prepare: () => did.push('prepare'), shown: () => did.push('shown'),
            hidden: () => did.push('hidden')},
        _keyguard: {lock() {}}, _menu: null, doublePress: null,
        // the charging animations (power.js's MiuiCharge and OneUiCharge), which going to sleep stops. A charger's
        // animation (_playCharge, the charging theme's) is not the AOD's: here none plays, as with the theme "none"
        _charge: {stop() {}}, _chargeBar: {stop() {}}, _chargeNow: null, _chargeOver: false, _playCharge() {},
        _fit() {}, _showLayer() {}, _syncTimeout() {}, _setActive() {},
        _outputsOff(off) {
            did.push(`outputs ${off ? 'off' : 'on'}`);
            this._outputsAreOff = off;
            if (off)
                this._offAt = GLib.get_monotonic_time();
        },
        _fade(to, duration, interpolator, onDone) {
            if (fade === 'now') {
                onDone?.();
                return;
            }
            this._fadeAnim = {};
            this.endFade = () => {
                this._fadeAnim = null;
                onDone?.();
            };
        },
    });
    p.did = did;
    p.changes = 0;
    p.connect('state-changed', () => p.changes++);
    return p;
}

function plug(p, plugged) {
    p.did.length = 0;
    p._system.battery.plugged = plugged;
    p._syncPlugged();
}

const same = (a, b) => JSON.stringify(a) === JSON.stringify(b);

async function plugged() {
    // the S10e: a low power mode, so the AOD on its battery, and a charger changes nothing
    const s10e = fakePower(Power, {hasLowPower: true, plugged: false});
    s10e.goToSleep('timeout');
    check('S10e, on its battery: the AOD, as before', s10e.state === State.DOZING && s10e.aodShowing &&
        s10e._aod.visible && s10e.did.includes('shown') && !s10e.did.includes('outputs off'), s10e.did.join(', '));
    const changes = s10e.changes;
    plug(s10e, true);
    plug(s10e, false);
    check('S10e: a charger in and out while asleep changes nothing', s10e.state === State.DOZING &&
        s10e.changes === changes && s10e.did.length === 0, s10e.did.join(', '));
    const s10eOn = fakePower(Power, {hasLowPower: true, plugged: true});
    s10eOn.goToSleep('timeout');
    check('S10e, on a charger: the AOD', s10eOn.state === State.DOZING);
    const s10eOff = fakePower(Power, {hasLowPower: true, plugged: false, aod: false});
    s10eOff.goToSleep('timeout');
    check('S10e, the AOD off: black, as before', s10eOff.state === State.ASLEEP);

    // the S20: no low power mode
    const s20 = fakePower(Power, {hasLowPower: false, plugged: false});
    s20.goToSleep('timeout');
    check('S20, started on its battery: black, no AOD', s20.state === State.ASLEEP && !s20.aodShowing &&
        !s20._aod.visible && same(s20.did, ['prepare', 'lpm true', 'outputs off']), s20.did.join(', '));
    let before = s20.changes;
    plug(s20, true);
    check('S20, plugged in asleep: the AOD, the panel on, its time and level drawn afresh',
        s20.state === State.DOZING && s20.aodShowing && s20._aod.visible &&
        same(s20.did, ['outputs on', 'lpm false', 'prepare', 'shown']) && s20.changes === before + 1,
    s20.did.join(', '));
    before = s20.changes;
    plug(s20, true);
    check('S20, plugged in again (no change): nothing', s20.did.length === 0 && s20.changes === before);
    plug(s20, false);
    check('S20, unplugged asleep: black, the outputs off', s20.state === State.ASLEEP && !s20.aodShowing &&
        !s20._aod.visible && same(s20.did, ['hidden', 'lpm true', 'outputs off']) && s20.changes === before + 1,
    s20.did.join(', '));

    // awake, a charger changes nothing now; the next sleep on the charger is the AOD
    s20._state = State.AWAKE;
    plug(s20, true);
    check('S20, plugged in awake: nothing until the screen goes off',
        s20.state === State.AWAKE && s20.did.length === 0);
    s20.did.length = 0;
    s20.goToSleep('power');
    check('S20, the screen off on a charger: the AOD', s20.state === State.DOZING && s20.did.includes('shown'),
        s20.did.join(', '));

    // the AOD off: black either way
    const s20Off = fakePower(Power, {hasLowPower: false, plugged: false, aod: false});
    s20Off.goToSleep('timeout');
    plug(s20Off, true);
    check('S20, the AOD off: plugged in asleep stays black', s20Off.state === State.ASLEEP && s20Off.did.length === 0);

    // plugged in while the sleep's fade to black is under way: the fade's end shows the AOD, no outputs off
    const mid = fakePower(Power, {hasLowPower: false, plugged: false, fade: 'held'});
    mid.goToSleep('power');
    plug(mid, true);
    const atPlug = [...mid.did];
    mid.did.length = 0;
    mid.endFade();
    check('S20, plugged in during the fade: the AOD at its end', mid.state === State.DOZING &&
        same(atPlug, ['outputs on', 'lpm false', 'prepare']) && same(mid.did, ['shown']),
    `${atPlug.join(', ')} | ${mid.did.join(', ')}`);

    // a tablet's panel off only just now: the AOD after its wake floor (1.5 s)
    const tablet = fakePower(TabletPower, {hasLowPower: false, plugged: false});
    tablet.goToSleep('power');
    plug(tablet, true);
    check('tablet, plugged in just after going dark: waits for the wake floor', tablet.state === State.ASLEEP &&
        tablet._plugWaitId !== 0 && tablet.did.length === 0, tablet.did.join(', '));
    await wait(1700);
    check('tablet, after the floor: the AOD', tablet.state === State.DOZING && tablet._plugWaitId === 0 &&
        tablet.did.includes('outputs on') && tablet.did.includes('shown'), tablet.did.join(', '));
}

const loop = new GLib.MainLoop(null, false);
(async () => {
    await panels();
    await showing();
    await plugged();
})().catch(e => {
    failed++;
    logError(e);
}).finally(() => loop.quit());
loop.run();
print(failed ? `${failed} FAILED` : 'all passed');
System.exit(failed ? 1 : 0);
