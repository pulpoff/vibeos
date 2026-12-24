// The power key's presses, repeats and releases handed straight to power.js's handler (power-keys.sh runs it on copies
// whose GNOME Shell imports are stand-ins), the keys repeating as mutter repeats them: a short press, a hold for Agent
// (unlocked, locked, the screen off), the power menu instead (the default), Agent missing, power and volume up for the
// power menu (together, or one held and the other pressed later, with Agent listening already), power and volume down
// for a screenshot (only together), a volume key on its own, the double press, and another assistant set in
// power-hold-app. A release that never comes: a volume key's (the shell was never told of one before 11-28, and a
// short press of the power key opened the power menu) and the power key's (the volume keys' grabs: volume-keys.js).
// Agent is this test, on the test's own bus: the "hold" and "hold-cancel" actions it is sent are checked. Then a
// tablet's cover, as UPower's LidIsClosed: UPower is this test too, on the test's bus as the system bus.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import System from 'system';

import {state} from './shell.js';
import {Power} from './power.js';
import {ScreenshotChord} from './chord.js';
import {KeyLaunch} from './keylaunch.js';

const AGENT_IFACE = `<node>
  <interface name="org.freedesktop.Application">
    <method name="Activate"><arg type="a{sv}" direction="in"/></method>
    <method name="Open"><arg type="as" direction="in"/><arg type="a{sv}" direction="in"/></method>
    <method name="ActivateAction">
      <arg type="s" direction="in"/><arg type="av" direction="in"/><arg type="a{sv}" direction="in"/>
    </method>
  </interface>
</node>`;

const FEEDBACK_IFACE = `<node>
  <interface name="org.sigxcpu.Feedback">
    <method name="TriggerFeedback">
      <arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="a{sv}" direction="in"/>
      <arg type="i" direction="in"/><arg type="u" direction="out"/>
    </method>
  </interface>
</node>`;

// the Phone's call service (apps/dialer calls-service.c), as far as keylaunch.js uses it in Vision help
const DIALER_IFACE = `<node>
  <interface name="vibeos.Dialer.Calls">
    <property name="Calls" type="aa{sv}" access="read"/>
    <method name="Hangup"><arg name="id" type="u" direction="in"/></method>
  </interface>
</node>`;
const UPOWER_IFACE = `<node>
  <interface name="org.freedesktop.UPower">
    <property name="LidIsPresent" type="b" access="read"/>
    <property name="LidIsClosed" type="b" access="read"/>
    <property name="OnBattery" type="b" access="read"/>
  </interface>
</node>`;

const AGENT = 'vibeos.Agent.desktop';
// another assistant, a dash in its id: GApplication's object path has an underscore there
const OTHER = 'vibeos.test.Other-Agent.desktop';
// an installed app as Shell.AppSystem has it, its desktop file saying DBusActivatable=true or not
const installed = (id, activatable = true) => ({
    get_id: () => id,
    get_app_info: () => ({get_boolean: key => key === 'DBusActivatable' && activatable}),
});
let holds = [];
let oldAgent = false;            // an Agent from before "hold-cancel": it refuses that action
// feedbackd on the test's bus too, so that none is started: the long press's ticks
let ticks = 0;
const feedback = Gio.DBusExportedObject.wrapJSObject(FEEDBACK_IFACE, {
    TriggerFeedback() {
        ticks++;
        return 0;
    },
});
// UPower: a cover's switch, and a property beside it that is not the cover's
const lid = {LidIsPresent: true, LidIsClosed: false, OnBattery: true};
const upower = Gio.DBusExportedObject.wrapJSObject(UPOWER_IFACE, {
    get LidIsPresent() {
        return lid.LidIsPresent;
    },
    get LidIsClosed() {
        return lid.LidIsClosed;
    },
    get OnBattery() {
        return lid.OnBattery;
    },
});
function setUPower(name, value) {
    lid[name] = value;
    upower.emit_property_changed(name, GLib.Variant.new_boolean(value));
}
// the calls the Phone's service has ({id, state}: call-types.h, 2 ringing, 4 active), and those hung up
let dialerCalls = [];
let hungUp = [];
const dialer = Gio.DBusExportedObject.wrapJSObject(DIALER_IFACE, {
    get Calls() {
        return new GLib.Variant('aa{sv}', dialerCalls.map(c => ({
            id: new GLib.Variant('u', c.id), state: new GLib.Variant('u', c.state),
        })));
    },
    Hangup(id) {
        hungUp.push(id);
    },
});
// GNOME Shell's connectObject and disconnectObject (misc/signalTracker.js), on a proxy as far as power.js uses them
Gio.DBusProxy.prototype.connectObject = function (signal, handler) {
    (this._testIds ??= []).push(this.connect(signal, handler));
};
Gio.DBusProxy.prototype.disconnectObject = function () {
    (this._testIds ?? []).splice(0).forEach(id => this.disconnect(id));
};
const unpack = v => (v instanceof GLib.Variant ? v.deepUnpack() : v);
const agent = Gio.DBusExportedObject.wrapJSObject(AGENT_IFACE, {
    Activate() {},
    Open() {},
    ActivateAction(name, params) {
        if (oldAgent && name === 'hold-cancel')
            throw new Error('Unknown action');
        holds.push(params.length ? `${name} ${JSON.stringify(params.map(unpack)[0])}` : name);
    },
});
const other = Gio.DBusExportedObject.wrapJSObject(AGENT_IFACE, {
    Activate() {},
    Open() {},
    ActivateAction(name, params) {
        holds.push(`other ${name}${params.length ? ` ${JSON.stringify(params.map(unpack)[0])}` : ''}`);
    },
});

// under emulation every time is stretched four times: these waits, and the handlers' own (power-keys.sh)
const SLOW = GLib.getenv('VIBEOS_TEST_EMULATED') ? 4 : 1;
const wait = ms => new Promise(resolve => GLib.timeout_add(GLib.PRIORITY_DEFAULT, ms * SLOW, () => {
    resolve();
    return GLib.SOURCE_REMOVE;
}));
// the keys' autorepeat (keyrepeat.js reads it): mutter's defaults, stretched as the rest
const keyboard = new Gio.Settings({schema_id: 'org.gnome.desktop.peripherals.keyboard'});
keyboard.set_uint('delay', 500 * SLOW);
keyboard.set_uint('repeat-interval', 30 * SLOW);
// ... as mutter makes it: only the key pressed last repeats, from the delay on, until that key is let go
let repeating = null;
function repeatKey(key, fn) {
    stopRepeat();
    const r = {key, id: 0};
    const next = ms => {
        r.id = GLib.timeout_add(GLib.PRIORITY_DEFAULT, ms, () => {
            next(keyboard.get_uint('repeat-interval'));
            fn();
            return GLib.SOURCE_REMOVE;
        });
    };
    next(keyboard.get_uint('delay'));
    repeating = r;
}
function stopRepeat(key) {
    if (!repeating || (key && repeating.key !== key))
        return;
    GLib.source_remove(repeating.id);
    repeating = null;
}
// and under emulation each check waits until what the handlers sent so far has arrived: a round trip to the bus daemon
// comes back after every message sent before it, on the session's connection (Agent, the feedback) and the system's
// (UPower). Only before a check, never between a press and its release, where it would lengthen the press
const busRoundTrip = bus => new Promise(resolve => bus.call('org.freedesktop.DBus', '/org/freedesktop/DBus',
    'org.freedesktop.DBus', 'GetId', null, null, Gio.DBusCallFlags.NONE, -1, null, () => resolve()));
async function delivered() {
    if (SLOW === 1)
        return;
    await busRoundTrip(Gio.DBus.session);
    await busRoundTrip(Gio.DBus.system);
    await busRoundTrip(Gio.DBus.session);
}

let failed = 0;
function check(what, got, want) {
    const ok = JSON.stringify(got) === JSON.stringify(want);
    if (!ok)
        failed++;
    print(`${ok ? 'ok  ' : 'FAIL'} ${what}${ok ? '' : `: ${JSON.stringify(got)}, not ${JSON.stringify(want)}`}`);
}

// a Power with only what the key's handler uses (its constructor builds the screen-off layer and talks to mutter),
// wired as extension.js wires it: the chord, the power menu, KeyLaunch
// @hold: vibeos.Shell power-key-hold, null for its default; @holdApp: vibeos.Shell power-hold-app, null for its default
// (the other assistant, OTHER, installed whenever it is set); @otherActivatable: OTHER's desktop file says
// DBusActivatable=true; @covered: the screen off at the ear in a call (power.js cover), its cover() and the proximity
// sensor's coveredPress counted
function phone({locked = false, hold = 'vibe', agentInstalled = true, asleep = false, oldAgent: old = false,
    holdApp = null, otherActivatable = true, covered = false} = {}) {
    stopRepeat();
    ticks = 0;
    oldAgent = old;
    const keyguard = {showing: locked, dismissThen: then => then()};
    // shown: still open after the key's handlers ran (a press closes an open menu)
    const menu = {opened: 0, shown: false, open() {
        this.opened++;
        this.shown = true;
    }, closeNow() {
        this.shown = false;
    }};
    const chord = new ScreenshotChord();
    chord.shots = 0;
    chord._shoot = () => chord.shots++;
    const power = Object.create(Power.prototype);
    Object.assign(power, {
        _keyguard: keyguard, _menu: menu, _chord: chord, _longPressId: 0, _agentHeld: false, doublePress: null,
        _tapAt: 0, _doublePressed: false, _lockId: 0, _state: asleep ? 'asleep' : 'awake', _wokeAt: 0,
        slept: 0, woke: 0, _covered: covered, covers: [], keyUncovered: 0,
    });
    power.cover = (on, reason) => {
        power.covers.push(`${on ? 'cover' : 'uncover'} ${reason}`);
        power._covered = on;
    };
    power.coveredPress = () => power.keyUncovered++;
    chord.onPowerMenu = () => power._chordMenu();
    power.goToSleep = () => {
        power.slept++;
        power._state = 'asleep';
    };
    power.wakeUp = () => {
        power.woke++;
        power._state = 'awake';
    };
    const service = {launched: [], recents: 0, navigation: {recentsShown: false}, launchApp(app) {
        this.launched.push(app.get_id());
    }, toggleRecents() {
        this.recents++;
    }};
    const launch = new KeyLaunch({service, keyguard, power, shade: null});
    if (hold)
        launch._settings.set_string('power-key-hold', hold);
    else
        launch._settings.reset('power-key-hold');
    launch._settings.reset('power-double-press-app');
    if (holdApp === null)
        launch._settings.reset('power-hold-app');
    else
        launch._settings.set_string('power-hold-app', holdApp);
    power.doublePress = launch;
    state.apps.clear();
    if (agentInstalled)
        state.apps.set(AGENT, installed(AGENT));
    if (holdApp)
        state.apps.set(OTHER, installed(OTHER, otherActivatable));
    holds = [];
    return {power, menu, chord, service, launch};
}

// a Power watching the cover as its constructor starts it, its sleeps and wakes listed with their reasons
async function covered() {
    const t = phone();
    const acted = [];
    t.power.goToSleep = reason => acted.push(`sleep ${reason}`);
    t.power.wakeUp = reason => acted.push(`wake ${reason}`);
    t.power._watchCover();
    await wait(300);
    return {power: t.power, acted, stop() {
        t.power._coverCancellable.cancel();
        t.power._upower?.disconnectObject(t.power);
    }};
}

// the power key down, repeating while it is held, and up
function press(p) {
    p._powerKey(true, 0);
    repeatKey('power', () => p._powerKey(true, 0, true));
}
function release(p) {
    stopRepeat('power');
    p._powerKey(false, 0);
}
// a volume key down, repeating: what it did of its own, so far; and up
function volume(chord, direction) {
    const key = {acted: 0};
    const act = () => key.acted++;
    chord.volumeKey(direction, act, false);
    repeatKey('volume', () => chord.volumeKey(direction, act, true));
    return key;
}
function volumeUp(chord) {
    stopRepeat('volume');
    chord.volumeRelease();
}

async function main() {
    let t;

    t = phone();
    press(t.power);
    await wait(100);
    release(t.power);
    await wait(100);
    await delivered();
    check('short press: the screen goes off', t.power.slept, 1);
    await delivered();
    check('short press: no power menu, Agent not told', [t.menu.opened, holds], [0, []]);

    // Vision help: the short press still turns the screen off, and Agent is told to be quiet (no call to end here)
    t = phone();
    const quiet = new Gio.Settings({schema_id: 'vibeos.Interface'});
    quiet.set_boolean('vision-help', true);
    press(t.power);
    await wait(100);
    release(t.power);
    await wait(400);
    await delivered();
    quiet.reset('vision-help');
    check('short press in Vision help: the screen goes off, Agent quiet', [t.power.slept, t.menu.opened, holds],
        [1, 0, ['quiet']]);

    // Vision help in a call: a short press hangs up once no second press came; a double press does not (Vibe listens);
    // a press that wakes the screen hangs up too; a ringing call is neither declined nor its announcement cut
    quiet.set_boolean('vision-help', true);
    dialerCalls = [{id: 7, state: 4}];
    hungUp = [];
    t = phone();
    press(t.power);
    await wait(100);
    release(t.power);
    await wait(500);
    await delivered();
    check('Vision help, a call up, a short press: hung up, Agent quiet', [hungUp, holds], [[7], ['quiet']]);

    hungUp = [];
    t = phone();
    press(t.power);
    await wait(60);
    release(t.power);
    await wait(80);
    press(t.power);
    await wait(60);
    release(t.power);
    await wait(500);
    await delivered();
    check('Vision help, a call up, a double press: no hang-up, Vibe listens', [hungUp, holds],
        [[], ['hold [true,false]', 'hold [false,false]']]);

    hungUp = [];
    t = phone({asleep: true});
    press(t.power);
    await wait(100);
    release(t.power);
    await wait(500);
    await delivered();
    check('Vision help, a call up, a press that wakes the screen: hung up', [t.power.woke, hungUp, holds],
        [1, [7], ['quiet']]);

    // a second press too late for a double press (300 ms) but before the first's hang-up: the hang-up is taken back,
    // and the hold that follows talks to Vibe with the call still up
    hungUp = [];
    t = phone();
    press(t.power);
    await wait(60);
    release(t.power);
    await wait(270);
    press(t.power);
    await wait(700);
    await delivered();
    release(t.power);
    await wait(500);
    await delivered();
    check('Vision help, a call up, a press then a late hold: no hang-up, Vibe listens', [hungUp, holds.slice(-2)],
        [[], ['hold [true,false]', 'hold [false,false]']]);

    dialerCalls = [{id: 8, state: 2}];
    hungUp = [];
    t = phone();
    press(t.power);
    await wait(100);
    release(t.power);
    await wait(500);
    await delivered();
    check('Vision help, a call ringing, a short press: neither declined nor Agent quiet', [hungUp, holds], [[], []]);
    dialerCalls = [];
    quiet.reset('vision-help');

    t = phone();
    press(t.power);
    await wait(700);
    await delivered();
    check('held, unlocked: Agent opened and listening', [t.service.launched, holds], [[AGENT], ['hold [true,false]']]);
    await delivered();
    check('held: no power menu, one tick', [t.menu.opened, ticks], [0, 1]);
    release(t.power);
    await wait(150);
    await delivered();
    check('let go: Agent told, the screen stays on', [holds, t.power.slept], [['hold [true,false]', 'hold [false,false]'], 0]);

    t = phone({locked: true});
    press(t.power);
    await wait(700);
    release(t.power);
    await wait(150);
    await delivered();
    check('held, locked: no window, Agent told the phone is locked', [t.service.launched, holds],
        [[], ['hold [true,true]', 'hold [false,true]']]);

    t = phone({locked: true, asleep: true});
    press(t.power);
    await wait(700);
    release(t.power);
    await wait(150);
    await delivered();
    check('held from a dark screen: woken, Agent on the locked phone', [t.power.woke, t.power.slept, holds],
        [1, 0, ['hold [true,true]', 'hold [false,true]']]);

    t = phone({hold: null});
    check('Press & hold power button: the power menu by default',
        t.power.doublePress._settings.get_default_value('power-key-hold').unpack(), 'power-menu');
    press(t.power);
    await wait(700);
    release(t.power);
    await wait(150);
    await delivered();
    check('the default: held opens the power menu, Agent not told', [t.menu.opened, holds, t.power.slept],
        [1, [], 0]);

    t = phone({hold: 'power-menu'});
    press(t.power);
    await wait(700);
    release(t.power);
    await wait(150);
    await delivered();
    check('the power menu picked: held opens it', [t.menu.opened, holds, t.power.slept], [1, [], 0]);

    // Vision help: held talks to Vibe whatever power-key-hold says
    t = phone({hold: 'power-menu'});
    const vision = new Gio.Settings({schema_id: 'vibeos.Interface'});
    vision.set_boolean('vision-help', true);
    press(t.power);
    await wait(700);
    release(t.power);
    await wait(150);
    await delivered();
    vision.reset('vision-help');
    check('Vision help on, the power menu picked: held talks to Vibe', [t.menu.opened, holds, t.power.slept],
        [0, ['hold [true,false]', 'hold [false,false]'], 0]);

    t = phone({agentInstalled: false});
    press(t.power);
    await wait(700);
    release(t.power);
    await wait(150);
    await delivered();
    check('Agent not installed: held opens the power menu', [t.menu.opened, holds], [1, []]);

    t = phone({hold: 'power-menu', locked: true});
    press(t.power);
    await wait(700);
    release(t.power);
    await wait(150);
    await delivered();
    check('held on the lock screen: the power menu', [t.menu.opened, t.power.slept], [1, 0]);

    t = phone({hold: 'power-menu', asleep: true});
    press(t.power);
    await wait(700);
    release(t.power);
    await wait(150);
    await delivered();
    check('a press that woke the screen, held: only woken, no power menu', [t.power.woke, t.menu.opened, t.power.slept],
        [1, 0, 0]);

    // a release that never comes: the power key down and no repeat after it (it was let go)
    t = phone({hold: 'power-menu'});
    t.power._powerKey(true, 0);
    await wait(1200);
    await delivered();
    check('power down, its up lost: no power menu', [t.menu.opened, ticks], [0, 0]);
    press(t.power);
    await wait(100);
    release(t.power);
    await wait(150);
    await delivered();
    check('... and the next short press turns the screen off', [t.menu.opened, t.power.slept], [0, 1]);

    t = phone();
    t.power._powerKey(true, 0);
    await wait(1200);
    await delivered();
    check('the same with Agent: Agent not told', holds, []);
    t.power._powerKey(false, 0);

    // keys that do not repeat: the press's time and its up alone
    keyboard.set_boolean('repeat', false);
    t = phone({hold: 'power-menu'});
    t.power._powerKey(true, 0);
    await wait(700);
    t.power._powerKey(false, 0);
    await wait(150);
    await delivered();
    check('keys that do not repeat: held, the power menu', [t.menu.opened, t.power.slept], [1, 0]);
    keyboard.set_boolean('repeat', true);

    t = phone({holdApp: OTHER});
    press(t.power);
    await wait(700);
    await delivered();
    check('power-hold-app another assistant: it opens and listens, Agent is not told',
        [t.service.launched, holds], [[OTHER], ['other hold [true,false]']]);
    t.launch._settings.reset('power-hold-app');
    release(t.power);
    await wait(150);
    await delivered();
    check('let go after the setting changed: the hold ends where it began',
        [holds, t.menu.opened], [['other hold [true,false]', 'other hold [false,false]'], 0]);

    t = phone({holdApp: OTHER, locked: true});
    press(t.power);
    await wait(700);
    release(t.power);
    await wait(150);
    await delivered();
    check('another assistant, locked: no window, it is told the phone is locked', [t.service.launched, holds],
        [[], ['other hold [true,true]', 'other hold [false,true]']]);

    t = phone({holdApp: ''});
    press(t.power);
    await wait(700);
    release(t.power);
    await wait(150);
    await delivered();
    check('power-hold-app empty: held opens the power menu', [t.menu.opened, holds], [1, []]);

    t = phone({holdApp: 'vibeos.test.Missing.desktop'});
    press(t.power);
    await wait(700);
    release(t.power);
    await wait(150);
    await delivered();
    check('power-hold-app not installed: held opens the power menu', [t.menu.opened, holds], [1, []]);

    for (const locked of [false, true]) {
        t = phone({holdApp: OTHER, otherActivatable: false, locked});
        press(t.power);
        await wait(700);
        release(t.power);
        await wait(150);
        await delivered();
        check(`power-hold-app not D-Bus activatable${locked ? ', locked' : ''}: held opens the power menu`,
            [t.menu.opened, t.service.launched, holds], [1, [], []]);
    }

    t = phone();
    press(t.power);
    await wait(50);
    let key = volume(t.chord, +1);
    await wait(700);
    release(t.power);
    volumeUp(t.chord);
    await wait(150);
    await delivered();
    check('power, then volume up: the power menu only', [t.menu.opened, t.menu.shown, key.acted, holds, t.power.slept],
        [1, true, 0, [], 0]);

    t = phone();
    key = volume(t.chord, +1);
    await wait(60);
    press(t.power);
    await wait(700);
    release(t.power);
    volumeUp(t.chord);
    await wait(150);
    await delivered();
    check('volume up, then power: the power menu only, and it stays open',
        [t.menu.opened, t.menu.shown, key.acted, holds, t.power.slept], [1, true, 0, [], 0]);

    t = phone();
    press(t.power);
    // past the chord's 150 ms, and well before the long press's 500 (a slow machine dispatches both together)
    await wait(250);
    key = volume(t.chord, +1);
    await wait(700);
    release(t.power);
    volumeUp(t.chord);
    await wait(150);
    await delivered();
    check('power held, volume up 250 ms later: the power menu, the volume as it was, no Agent',
        [t.menu.shown, key.acted, holds, t.power.slept], [true, 0, [], 0]);

    t = phone();
    press(t.power);
    await wait(700);
    key = volume(t.chord, +1);
    await wait(150);
    release(t.power);
    volumeUp(t.chord);
    await wait(150);
    await delivered();
    check('power held, Agent listening, then volume up: the power menu, Agent stops without the key\'s up',
        [t.menu.shown, key.acted, holds, t.power.slept], [true, 0, ['hold [true,false]', 'hold-cancel'], 0]);

    t = phone({oldAgent: true});
    press(t.power);
    await wait(700);
    volume(t.chord, +1);
    await wait(150);
    release(t.power);
    await wait(150);
    await delivered();
    check('an Agent without hold-cancel is let go instead, once',
        [t.menu.shown, holds], [true, ['hold [true,false]', 'hold [false,false]']]);

    t = phone();
    key = volume(t.chord, +1);
    await wait(400);
    press(t.power);
    await wait(700);
    release(t.power);
    volumeUp(t.chord);
    await wait(150);
    await delivered();
    check('volume up held, power 400 ms later: the power menu, the volume\'s step kept, no Agent, no sleep',
        [t.menu.shown, key.acted, holds, t.power.slept], [true, 1, [], 0]);

    t = phone();
    press(t.power);
    await wait(250);
    key = volume(t.chord, -1);
    await wait(200);
    release(t.power);
    volumeUp(t.chord);
    await wait(150);
    await delivered();
    check('power held, volume down 250 ms later: no screenshot, the volume and the sleep as without a chord',
        [t.chord.shots, key.acted, t.menu.opened, t.power.slept], [0, 1, 0, 1]);

    t = phone();
    key = volume(t.chord, -1);
    await wait(300);
    press(t.power);
    await wait(100);
    release(t.power);
    volumeUp(t.chord);
    await wait(150);
    await delivered();
    check('volume down held, power 300 ms later: no screenshot, the screen goes off',
        [t.chord.shots, key.acted, t.menu.opened, t.power.slept], [0, 1, 0, 1]);

    t = phone();
    key = volume(t.chord, +1);
    await wait(250);
    volumeUp(t.chord);
    await delivered();
    check('volume up alone: the volume, after the chord\'s 150 ms', [key.acted, t.menu.opened], [1, 0]);

    // volume up let go, and the shell not told (gnome-settings-daemon's grab, before 11-28): no repeat either
    t = phone({hold: 'power-menu'});
    key = {acted: 0};
    t.chord.volumeKey(+1, () => key.acted++, false);
    await wait(1000);
    press(t.power);
    await wait(100);
    release(t.power);
    await wait(150);
    await delivered();
    check('volume up let go untold, power pressed 1 s later: the screen goes off, no power menu',
        [key.acted, t.menu.opened, t.power.slept], [1, 0, 1]);

    t = phone({hold: 'power-menu'});
    key = volume(t.chord, +1);
    await wait(1500);
    press(t.power);
    await wait(100);
    release(t.power);
    volumeUp(t.chord);
    await wait(150);
    await delivered();
    check('volume up held 1.5 s, repeating, then power: the power menu, and it stays open',
        [t.menu.opened, t.menu.shown, t.power.slept], [1, true, 0]);

    t = phone();
    press(t.power);
    await wait(50);
    key = volume(t.chord, -1);
    await wait(100);
    release(t.power);
    volumeUp(t.chord);
    await wait(150);
    await delivered();
    check('power and volume down: a screenshot', [t.chord.shots, t.menu.opened, key.acted, t.power.slept], [1, 0, 0, 0]);

    t = phone();
    press(t.power);
    await wait(60);
    release(t.power);
    await wait(80);
    press(t.power);
    await wait(700);
    release(t.power);
    await wait(150);
    await delivered();
    check('double press: Vibe opens and listens (a hold and its letting go), and its held second press starts no ' +
        'other hold',
        [t.power.slept, t.power.woke, t.service.launched, holds, t.menu.opened],
        [1, 1, [AGENT], ['hold [true,false]', 'hold [false,false]'], 0]);

    // a locked phone: no bouncer, no window; Agent listens and answers aloud, told the phone is locked
    t = phone({locked: true, asleep: true});
    press(t.power);
    await wait(60);
    release(t.power);
    await wait(80);
    press(t.power);
    await wait(60);
    release(t.power);
    await wait(150);
    await delivered();
    check('double press on a locked phone: Vibe listens with no window',
        [t.service.launched, holds, t.menu.opened], [[], ['hold [true,true]', 'hold [false,true]'], 0]);

    // another app opens as before, after the unlock
    t = phone();
    t.launch._settings.set_string('power-double-press-app', OTHER);
    state.apps.set(OTHER, installed(OTHER));
    press(t.power);
    await wait(60);
    release(t.power);
    await wait(80);
    press(t.power);
    await wait(60);
    release(t.power);
    await wait(150);
    await delivered();
    check('double press for another app: it opens, and no Agent listens', [t.service.launched, holds], [[OTHER], []]);
    t.launch._settings.reset('power-double-press-app');

    // At the ear in a call (the screen covered, the shell awake): a press is a wake, as Android 11's. The screen comes
    // back and the proximity sensor is told; the press neither sleeps nor opens the power menu when held. Vision help
    // still hangs up with it, as with a press that wakes the screen
    quiet.reset('vision-help');
    dialerCalls = [];
    t = phone({covered: true});
    press(t.power);
    await wait(100);
    release(t.power);
    await wait(400);
    await delivered();
    check('covered, a short press: the screen back, the sensor told, no sleep, no wake, no menu',
        [t.power.covers, t.power.keyUncovered, t.power.slept, t.power.woke, t.menu.opened],
        [['uncover power'], 1, 0, 0, 0]);
    t = phone({covered: true, hold: null});
    press(t.power);
    await wait(700);
    release(t.power);
    await wait(100);
    await delivered();
    check('covered, held: the screen back at the press, no power menu, no sleep',
        [t.power.covers, t.power.keyUncovered, t.menu.opened, t.power.slept], [['uncover power'], 1, 0, 0]);
    t = phone({covered: true});
    press(t.power);
    await wait(100);
    release(t.power);
    await wait(400);
    press(t.power);
    await wait(100);
    release(t.power);
    await wait(400);
    await delivered();
    check('covered, a press and then another: the first brings the screen back, the second sleeps as on a lit screen',
        [t.power.covers, t.power.slept], [['uncover power'], 1]);
    quiet.set_boolean('vision-help', true);
    dialerCalls = [{id: 9, state: 4}];
    hungUp = [];
    t = phone({covered: true});
    press(t.power);
    await wait(100);
    release(t.power);
    await wait(500);
    await delivered();
    quiet.reset('vision-help');
    dialerCalls = [];
    check('covered, Vision help, a call up, a short press: the screen back and the call hung up',
        [t.power.covers, hungUp, t.power.slept], [['uncover power'], [9], 0]);

    // the side button: recents on a lit screen, nothing at the ear (a grip on the phone's side presses it there)
    t = phone();
    t.launch._settings.reset('side-key-app');
    t.launch.sideKey();
    check('the side button on a lit screen: recents', t.service.recents, 1);
    t = phone({covered: true});
    t.launch.sideKey();
    check('the side button at the ear: nothing', [t.service.recents, t.service.launched, t.power.covers], [0, [], []]);

    let c = await covered();
    await delivered();
    check('cover open at the start: nothing', c.acted, []);
    setUPower('LidIsClosed', true);
    await wait(200);
    await delivered();
    check('cover closed: the screen goes to sleep as by the power key', c.acted, ['sleep cover']);
    setUPower('OnBattery', false);
    await wait(200);
    await delivered();
    check('another of UPower\'s properties: nothing', c.acted, ['sleep cover']);
    setUPower('LidIsClosed', false);
    await wait(200);
    await delivered();
    check('cover opened: the screen wakes', c.acted, ['sleep cover', 'wake cover']);
    c.stop();

    setUPower('LidIsClosed', true);
    c = await covered();
    await delivered();
    check('cover closed at the start: nothing', c.acted, []);
    setUPower('LidIsClosed', false);
    await wait(200);
    await delivered();
    check('then opened: the screen wakes', c.acted, ['wake cover']);
    c.stop();

    setUPower('LidIsPresent', false);
    c = await covered();
    setUPower('LidIsClosed', true);
    await wait(200);
    await delivered();
    check('no cover (LidIsPresent false): LidIsClosed does nothing', c.acted, []);
    c.stop();
}

agent.export(Gio.DBus.session, '/vibeos/Agent');
other.export(Gio.DBus.session, '/vibeos/test/Other_Agent');
Gio.bus_own_name_on_connection(Gio.DBus.session, 'vibeos.test.Other-Agent', Gio.BusNameOwnerFlags.NONE, null, null);
feedback.export(Gio.DBus.session, '/org/sigxcpu/Feedback');
dialer.export(Gio.DBus.session, '/vibeos/Dialer/Calls');
Gio.bus_own_name_on_connection(Gio.DBus.session, 'vibeos.Dialer.Calls', Gio.BusNameOwnerFlags.NONE, null, null);
upower.export(Gio.DBus.session, '/org/freedesktop/UPower');
Gio.bus_own_name_on_connection(Gio.DBus.session, 'org.freedesktop.UPower', Gio.BusNameOwnerFlags.NONE, null, null);
Gio.bus_own_name_on_connection(Gio.DBus.session, 'org.sigxcpu.Feedback', Gio.BusNameOwnerFlags.NONE, null, null);
const loop = new GLib.MainLoop(null, false);
Gio.bus_own_name_on_connection(Gio.DBus.session, 'vibeos.Agent', Gio.BusNameOwnerFlags.NONE, () => {
    main().catch(e => {
        failed++;
        logError(e);
    }).finally(() => loop.quit());
}, () => {
    print('FAIL could not be Agent on the test bus');
    failed++;
    loop.quit();
});
loop.run();
print(failed ? `${failed} failed` : 'all passed');
System.exit(failed ? 1 : 0);
