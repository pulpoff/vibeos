// sounds-check.js (run by sounds.sh): sounds.js without a sound card.
//
//   motor      hasMotor on made-up /sys/class/input, /sys/class/leds and udev trees: force feedback, none, a game
//              controller's rumble, a vibrator LED, feedbackd's tag, nothing at all.
//   default    enabled(): a key the user never set follows the device (on without a motor), a set one is the user's, in
//              either direction, and follows the real vibeos.Shell schema (memory backend) as it changes.
//   silent     feedbackd's Vibrate and Mute profiles, a call, a muted stream, a stream at zero, the event stream's own.
//   throttle   one volume sound in 100 ms, the first at once.
//   sounds     Sounds with GStreamer's stand-in (ready sounds that record what they were made with and what played):
//              what is held and when (the clicks while the keyboard is up, the volume sounds while the screen is on,
//              nothing made or connected in the constructor), what plays, for which sink, what is left out (none
//              ready: never late), the connection made once and tried again, without GStreamer the compositor's player.
//   pool       ReadyPool by itself: filled from idles one at a time, a play takes a ready one and makes the next, none
//              ready is false, other properties let go of the old ones, one that cannot be made stops the filling.
//   theme      themeSound: the first data directory with the file, a .disabled file, none.
//   backspace  a Backspace with nothing to delete (the cursor at the start, nothing selected) does not click, so the
//              app's own bell is the one sound; one with text before the cursor, a selection, a field that does not
//              tell its text, and every other key click as before.
//   stream     the keyboard's stream of silence (ClickStream, a stand-in for pw-cat): held once while the keyboard is
//              up on a tablet, let go at once (SIGTERM) as it hides, never on a phone, let go when the switch goes
//              off, started again after it ended on its own, not tried again after it could not start, let go by
//              destroy; what it runs.
//   calls      CallWatch against a Phone service and a ModemManager on the test's bus: a call ringing, up and over.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import System from 'system';

import {
    CallWatch, callUp, CLICK_STREAM_ARGV, CLICK_STREAM_LATENCY, CLICKS_HELD, ClickStream, enabled, hasMotor,
    KEYBOARD_KEY, nothingToDelete, ReadyPool, silence, Sounds, themeSound, THROTTLE_MS, Throttle, VOLUME_HELD,
    VOLUME_KEY,
} from './sounds.js';

let failures = 0;
function check(name, ok, detail = '') {
    print(ok ? 'PASS' : 'FAIL', name, detail);
    if (!ok)
        failures++;
}

function sleep(ms) {
    return new Promise(resolve => GLib.timeout_add(GLib.PRIORITY_DEFAULT, ms, () => {
        resolve();
        return GLib.SOURCE_REMOVE;
    }));
}

async function waitFor(cond, ms = 3000) {
    const end = GLib.get_monotonic_time() + ms * 1000;
    while (!cond() && GLib.get_monotonic_time() < end)
        await sleep(10); // eslint-disable-line no-await-in-loop
    return cond();
}

// ---- motor -------------------------------------------------------------------------------------------------------------

const root = GLib.dir_make_tmp('sounds-XXXXXX');
function put(path, text) {
    const full = `${root}/${path}`;
    GLib.mkdir_with_parents(GLib.path_get_dirname(full), 0o755);
    GLib.file_set_contents(full, text);
}
function tree(name) {
    return {input: `${root}/${name}/input`, leds: `${root}/${name}/leds`, udev: `${root}/${name}/udev`};
}
function empty(name) {
    const t = tree(name);
    for (const d of Object.values(t))
        GLib.mkdir_with_parents(d, 0o755);
    return t;
}
function event(name, node, ff, abs) {
    put(`${name}/input/${node}/device/capabilities/ff`, ff);
    put(`${name}/input/${node}/device/capabilities/abs`, abs);
}

{
    const none = empty('none');
    check('motor: empty trees have none', !hasMotor(none));
    event('none', 'event0', '0\n', '0\n');
    event('none', 'event1', '0\n', '3\n');
    check('motor: a keyboard and a touchscreen are not one', !hasMotor(none));
    check('motor: trees that are not there are none',
        !hasMotor({input: `${root}/x/a`, leds: `${root}/x/b`, udev: `${root}/x/c`}));

    const ff = empty('ff');
    event('ff', 'event0', '0\n', '0\n');
    event('ff', 'event4', '0 0 0 10000\n', '0\n');
    check('motor: an event node that plays force feedback is one', hasMotor(ff));

    const pad = empty('pad');
    event('pad', 'event7', '10000\n', '3003f\n');
    check('motor: a game controller that rumbles is not', !hasMotor(pad));

    const led = empty('led');
    put('led/leds/input3::capslock/brightness', '0\n');
    check('motor: a caps lock LED is not one', !hasMotor(led));
    put('led/leds/vibrator/brightness', '0\n');
    check('motor: an LED named vibrator is one', hasMotor(led));

    const fbd = empty('fbd');
    put('fbd/udev/c13:64', 'I:1\nE:ID_INPUT=1\nG:uaccess\n');
    check('motor: an input node feedbackd did not tag is not one', !hasMotor(fbd));
    put('fbd/udev/c13:65', 'I:1\nE:ID_INPUT=1\nE:FEEDBACKD_TYPE=vibra\nG:uaccess\n');
    check('motor: an input node feedbackd tagged vibra is one', hasMotor(fbd));
    put('fbd/udev/c13:65', 'E:FEEDBACKD_TYPE=led\n');
    check('motor: one feedbackd tagged as an LED is not', !hasMotor(fbd));
    put('fbd/udev/c13:65', 'E:FEEDBACKD_TYPE=vibra\n');
    check('motor: the tag on the first line counts', hasMotor(fbd));
}

// ---- default -----------------------------------------------------------------------------------------------------------

const shell = new Gio.Settings({schema_id: 'vibeos.Shell'});
const feedbackd = new Gio.Settings({schema_id: 'org.sigxcpu.feedbackd'});

check('default: the keys are in the schema', shell.settings_schema.has_key(KEYBOARD_KEY) &&
    shell.settings_schema.has_key(VOLUME_KEY));
check('default: never set, no motor: on', enabled(shell, KEYBOARD_KEY, false) && enabled(shell, VOLUME_KEY, false));
check('default: never set, a motor: off', !enabled(shell, KEYBOARD_KEY, true) && !enabled(shell, VOLUME_KEY, true));
check('default: the schema default alone says off, which is why the user value is what is read',
    shell.get_boolean(KEYBOARD_KEY) === false);
shell.set_boolean(KEYBOARD_KEY, false);
check('default: set off on a device with no motor: off', !enabled(shell, KEYBOARD_KEY, false));
check('default: set off does not touch the other key', enabled(shell, VOLUME_KEY, false));
shell.set_boolean(KEYBOARD_KEY, true);
check('default: set on with a motor: on', enabled(shell, KEYBOARD_KEY, true));
shell.reset(KEYBOARD_KEY);
check('default: reset follows the device again', enabled(shell, KEYBOARD_KEY, false) &&
    !enabled(shell, KEYBOARD_KEY, true));
check('default: no settings at all follow the device', enabled(null, KEYBOARD_KEY, false) &&
    !enabled(null, KEYBOARD_KEY, true));

// ---- silent ------------------------------------------------------------------------------------------------------------

const live = {is_muted: false, volume: 30000, name: 'sink-a'};
check('silent: nothing in the way plays', silence({profile: 'full', inCall: false, streams: [live]}) === null);
check('silent: Vibrate mode (quiet)', silence({profile: 'quiet', inCall: false, streams: [live]}) !== null);
check('silent: Mute mode (silent)', silence({profile: 'silent', inCall: false, streams: [live]}) !== null);
check('silent: a call', silence({profile: 'full', inCall: true, streams: [live]}) !== null);
check('silent: a muted sink', silence({profile: 'full', inCall: false, streams: [{...live, is_muted: true}]}) !== null);
check('silent: a sink at zero', silence({profile: 'full', inCall: false, streams: [{...live, volume: 0}]}) !== null);
check('silent: an event stream at zero', silence({profile: 'full', inCall: false, streams: [live, {...live, volume: 0}]})
    !== null);
check('silent: an event stream muted', silence({profile: 'full', inCall: false,
    streams: [live, {...live, is_muted: true}]}) !== null);
check('silent: no sink at all', silence({profile: 'full', inCall: false, streams: [null]}) !== null);
check('calls: ModemManager states', !callUp.modemManager([0, 7]) &&
    [1, 2, 3, 4, 5, 6].every(s => callUp.modemManager([7, s])) && !callUp.modemManager([]));
check('calls: the Phone service states', callUp.dialer([0]) && callUp.dialer([2]) && callUp.dialer([5]) &&
    !callUp.dialer([6, 7]) && !callUp.dialer([]));

// ---- throttle ----------------------------------------------------------------------------------------------------------

{
    let now = 1000;
    const throttle = new Throttle(THROTTLE_MS, () => now);
    const seen = [];
    for (const at of [0, 20, 40, 60, 99, 100, 130, 199, 200, 201, 450, 460])
        seen.push([at, (now = 1000 + at, throttle.allow())]);
    check('throttle: the first is at once, then one per 100 ms',
        seen.filter(([, ok]) => ok).map(([at]) => at).join() === '0,100,200,450', seen.filter(([, ok]) => ok)
            .map(([at]) => at).join());
}

// ---- sounds ------------------------------------------------------------------------------------------------------------

// GStreamer's stand-in: a connection that is there or not, and ready sounds, ready at once (or when told, slow), each
// keeping what it was made with and whether it played or was let go
class FakeSound {
    constructor(maker, file, props) {
        this.maker = maker;
        this.file = file;
        this.props = props;
        this.state = maker.slow ? 'preparing' : 'ready';
        this.stopped = false;
    }

    get ready() {
        return this.state === 'ready';
    }

    get over() {
        return this.state === 'over';
    }

    play(done) {
        if (this.state === 'over')
            return false;
        this.state = 'over';
        this.maker.played.push(this);
        done?.(null);
        return true;
    }

    stop() {
        if (this.state !== 'over')
            this.stopped = true;
        this.state = 'over';
    }
}

class FakeMaker {
    constructor({connected = true, slow = false} = {}) {
        this.made = [];
        this.played = [];
        this.connects = 0;
        this.dropped = 0;
        this.connected = connected;
        this.slow = slow;
    }

    connect() {
        this.connects++;
        const maker = this;
        return {ok: this.connected, destroy() {
            maker.dropped++;
        }};
    }

    make(file, props) {
        const sound = new FakeSound(this, file, props);
        this.made.push(sound);
        return sound;
    }

    // held now: made, not played or let go
    held(event) {
        return this.made.filter(s => !s.over && s.props['event.id'] === event);
    }

    readyAll() {
        for (const s of this.made) {
            if (s.state === 'preparing')
                s.state = 'ready';
        }
    }
}

const TAP = 'vibeos-key-tap';
const VOLUME = 'audio-volume-change';
const VOLUME_FILE = '/made/up/sounds/freedesktop/stereo/audio-volume-change.oga';

// a mixer with a default sink and its signals
function fakeMixer(sink) {
    const handlers = new Map();
    let next = 1;
    return {
        event: null, sink,
        get_default_sink() {
            return this.sink;
        },
        get_event_sink_input() {
            return this.event;
        },
        connect(signal, fn) {
            handlers.set(next, [signal, fn]);
            return next++;
        },
        disconnect(id) {
            handlers.delete(id);
        },
        emit(signal) {
            for (const [s, fn] of [...handlers.values()]) {
                if (s === signal)
                    fn();
            }
        },
        get handlers() {
            return handlers.size;
        },
    };
}

const quietStream = () => ({held: false, hold(on) {
    this.held = on;
}, destroy() {}});

async function rig({motor, profile = 'full', inCall = false, sinkVolume = 30000, muted = false, keyboard = true,
    maker = new FakeMaker(), volumeFile = VOLUME_FILE, settle = true} = {}) {
    shell.reset(KEYBOARD_KEY);
    shell.reset(VOLUME_KEY);
    feedbackd.set_string('profile', profile);
    const sink = {name: 'sink-a', volume: sinkVolume, is_muted: muted};
    const other = {name: 'sink-b', volume: 20000, is_muted: false};
    const mixer = fakeMixer(sink);
    let now = 5000;
    const logs = [];
    const fallbacks = [];
    const calls = {busy: inCall};
    const sounds = new Sounds({settings: shell, feedbackd, motor, calls, mixer, clock: () => now,
        log: line => logs.push(line), maker, fallback: what => fallbacks.push(what), volumeFile, retryMs: 20,
        stream: quietStream()});
    sounds.keyboardShown(keyboard);
    const r = {sounds, maker, sink, other, mixer, calls, logs, fallbacks, advance: ms => (now += ms)};
    // everything that is wanted held, ready: the pools full (or nothing more to come)
    r.settle = async () => {
        await sleep(30);
        await waitFor(() => !maker || maker.slow || maker === false ||
            (sounds.held.clicks === (keyboard && sounds.isEnabled(KEYBOARD_KEY) ? CLICKS_HELD : 0) &&
             sounds.held.volume === (sounds.isEnabled(VOLUME_KEY) && volumeFile ? VOLUME_HELD : 0)), 1000);
    };
    if (settle)
        await r.settle();
    return r;
}

const played = r => r.maker.played.length;

{
    // nothing in the constructor: GStreamer, the connection and the sounds come from an idle after it
    const maker = new FakeMaker();
    const r = await rig({motor: false, maker, settle: false});
    check('sounds: nothing connected or made in the constructor (the extension\'s enable())',
        maker.connects === 0 && maker.made.length === 0);
    await r.settle();
    check('sounds: then, from an idle, one connection and the sounds held ready: clicks while the keyboard is up, ' +
        'the volume sound for the default sink', maker.connects === 1 && maker.held(TAP).length === CLICKS_HELD &&
        maker.held(VOLUME).length === VOLUME_HELD &&
        maker.held(VOLUME).every(s => s.props['target.object'] === 'sink-a' && s.file === VOLUME_FILE),
    `connects ${maker.connects}, held ${maker.held(TAP).length} clicks, ${maker.held(VOLUME).length} volume`);
    r.sounds.destroy();
    check('sounds: destroy lets go of all of them and of the connection',
        maker.made.every(s => s.over) && maker.dropped === 1);
}
{
    const r = await rig({motor: false});
    r.sounds.keyTap();
    const tap = r.maker.played[0];
    check('sounds: a tablet taps its keys by default, from a click held ready', played(r) === 1 &&
        tap.file.endsWith('/sounds/key-tap.oga') && tap.props['event.id'] === TAP && !('target.object' in tap.props),
    JSON.stringify(tap?.props));
    check('sounds: and the next one is made as that one plays', await waitFor(() =>
        r.maker.held(TAP).length === CLICKS_HELD, 1000));
    r.sounds.volumeChanged(r.sink);
    check('sounds: and plays the volume sound, held ready for the sink', played(r) === 2 &&
        r.maker.played[1].props['event.id'] === VOLUME && r.maker.played[1].props['target.object'] === 'sink-a');
    check('sounds: the click is not throttled (two thumbs)', (r.sounds.keyTap(), r.sounds.keyTap(), played(r) === 4));
    check('sounds: and no play waited for anything: every one started', r.logs.filter(l => l.includes(' started ')).length
        === 4, r.logs.join(' | '));
    r.advance(1000);
    shell.set_boolean(KEYBOARD_KEY, false);
    r.sounds.keyTap();
    check('sounds: Keyboard sounds switched off stops the click at once', played(r) === 4);
    check('sounds: and lets go of the clicks held', await waitFor(() => r.maker.held(TAP).length === 0, 500));
    shell.set_boolean(VOLUME_KEY, false);
    r.sounds.volumeChanged(r.sink);
    check('sounds: Volume change sound switched off stops it', played(r) === 4);
    check('sounds: and with both off, nothing is held, the connection too',
        r.maker.held(VOLUME).length === 0 && r.maker.dropped === 1);
    shell.set_boolean(VOLUME_KEY, true);
    check('sounds: switched on again, a new connection and the volume sound held again',
        await waitFor(() => r.maker.connects === 2 && r.maker.held(VOLUME).length === VOLUME_HELD, 1000));
    r.sounds.destroy();
}
{
    const maker = new FakeMaker();
    const r = await rig({motor: true, maker});
    r.sounds.keyTap();
    r.sounds.volumeChanged(r.sink);
    check('sounds: a phone plays none by default, and loads, connects and makes nothing',
        played(r) === 0 && maker.connects === 0 && maker.made.length === 0);
    shell.set_boolean(KEYBOARD_KEY, true);
    shell.set_boolean(VOLUME_KEY, true);
    await r.settle();
    r.sounds.keyTap();
    r.sounds.volumeChanged(r.sink);
    check('sounds: and both when the user switches them on (the haptics stay: not touched here)', played(r) === 2);
    r.sounds.destroy();
}
for (const [what, setup] of [
    ['Vibrate mode', {profile: 'quiet'}], ['Mute mode', {profile: 'silent'}], ['a call', {inCall: true}],
    ['a muted sink', {muted: true}], ['a sink at zero', {sinkVolume: 0}],
]) {
    const r = await rig({motor: false, ...setup}); // eslint-disable-line no-await-in-loop
    r.sounds.keyTap();
    r.sounds.volumeChanged(r.sink);
    check(`sounds: silent in ${what}`, played(r) === 0, r.logs.join(' | '));
    r.sounds.destroy();
}
{
    const r = await rig({motor: false});
    r.mixer.event = {name: 'event', volume: 0, is_muted: false};
    r.sounds.keyTap();
    check('sounds: silent while the event stream is at zero', played(r) === 0);
    r.mixer.event = {name: 'event', volume: 65536, is_muted: false};
    r.sounds.keyTap();
    check('sounds: and heard again when it is not', played(r) === 1);
    r.calls.busy = true;
    r.sounds.keyTap();
    check('sounds: a call that starts silences the next tap', played(r) === 1);
    r.calls.busy = false;
    feedbackd.set_string('profile', 'quiet');
    r.sounds.keyTap();
    check('sounds: and a profile changed to Vibrate does', played(r) === 1);
    feedbackd.set_string('profile', 'full');
    r.sounds.keyTap();
    check('sounds: all back in Sound mode', played(r) === 2);
    r.sounds.destroy();
}
{
    // a drag over twenty steps in 400 ms (one per 20 ms) and a key's single step
    const r = await rig({motor: false});
    for (let i = 0; i < 20; i++) {
        r.sounds.volumeChanged(r.sink);
        r.advance(20);
        await sleep(5); // eslint-disable-line no-await-in-loop
    }
    check('sounds: a drag of 20 steps in 400 ms plays 4', played(r) === 4, `${played(r)}`);
    r.advance(500);
    r.sounds.volumeChanged(r.sink);
    check('sounds: a step after a pause is heard at once', played(r) === 5);
    r.advance(500);
    const count = played(r);
    r.sounds.volumeChanged(r.sink);
    check('sounds: the volume sound is the sound theme\'s, for the sink whose volume changed',
        played(r) === count + 1 && r.maker.played.at(-1).file === VOLUME_FILE &&
        r.maker.played.at(-1).props['target.object'] === 'sink-a');
    r.advance(500);
    r.sounds.volumeChanged(r.other);
    check('sounds: a sink that is not the default one: that step left out, never played on the wrong sink',
        played(r) === count + 1 && r.logs.at(-1).includes('left out') && r.logs.at(-1).includes('sink=sink-b'),
    r.logs.at(-1));
    check('sounds: and its own held from then on, named as the target', await waitFor(() =>
        r.maker.held(VOLUME).length === VOLUME_HELD &&
        r.maker.held(VOLUME).every(s => s.props['target.object'] === 'sink-b'), 1000));
    r.advance(500);
    r.sounds.volumeChanged(r.other);
    check('sounds: so that its next step is heard there', played(r) === count + 2 &&
        r.maker.played.at(-1).props['target.object'] === 'sink-b');
    check('sounds: a throttled step says so in the log', r.logs.some(l => l.includes('throttled')));
    // the default moving: held for the new default
    r.mixer.sink = r.other;
    r.mixer.emit('default-sink-changed');
    r.mixer.sink = {name: 'sink-c', volume: 20000, is_muted: false};
    r.mixer.emit('default-sink-changed');
    check('sounds: the default output moving holds the volume sound for the new one', await waitFor(() =>
        r.maker.held(VOLUME).length === VOLUME_HELD &&
        r.maker.held(VOLUME).every(s => s.props['target.object'] === 'sink-c'), 1000));
    r.sounds.destroy();
    check('sounds: destroy lets go of the mixer\'s signals', r.mixer.handlers === 0);
}
{
    // the screen: the volume sounds let go while it is off, the connection kept
    const r = await rig({motor: false});
    r.sounds.screenOn(false);
    r.sounds.keyboardShown(false);
    check('screen: off, the volume sounds and the clicks are let go, the connection kept',
        r.maker.held(VOLUME).length === 0 && r.maker.held(TAP).length === 0 && r.maker.dropped === 0);
    r.advance(500);
    r.sounds.volumeChanged(r.sink);
    check('screen: a step with it off is left out', played(r) === 0 && r.logs.at(-1).includes('left out (none held)'),
        r.logs.at(-1));
    r.sounds.screenOn(true);
    check('screen: on again, the volume sounds are made again without a new connection', await waitFor(() =>
        r.maker.held(VOLUME).length === VOLUME_HELD, 1000) && r.maker.connects === 1);
    r.sounds.destroy();
}
{
    // none ready yet (a sound server slow to make the streams): left out, never late
    const maker = new FakeMaker({slow: true});
    const r = await rig({motor: false, maker});
    await waitFor(() => maker.held(TAP).length === CLICKS_HELD, 1000);
    r.sounds.keyTap();
    check('ready: a tap with no click ready yet is left out, and says so', played(r) === 0 &&
        r.logs.at(-1).includes('left out (none ready yet)'), r.logs.at(-1));
    check('ready: and nothing is played late when they become ready', (maker.readyAll(), played(r) === 0));
    r.sounds.keyTap();
    check('ready: the next tap plays one', played(r) === 1);
    r.sounds.destroy();
}
{
    // no GStreamer: the compositor's player, which never waits on the main loop
    const r = await rig({motor: false, maker: false});
    r.sounds.keyTap();
    r.sounds.volumeChanged(r.sink);
    check('no GStreamer: the click and the volume sound go to the compositor\'s player', r.fallbacks.length === 2 &&
        r.fallbacks[0].file.endsWith('/sounds/key-tap.oga') && r.fallbacks[1].name === VOLUME,
    JSON.stringify(r.fallbacks));
    r.sounds.destroy();
    // no theme file for the volume sound: that one there, the click still held ready
    const s = await rig({motor: false, volumeFile: null});
    s.sounds.volumeChanged(s.sink);
    s.sounds.keyTap();
    check('no volume file: the volume sound goes to the compositor\'s player, the click is held ready',
        s.fallbacks.length === 1 && s.fallbacks[0].name === VOLUME && played(s) === 1 &&
        s.maker.held(VOLUME).length === 0);
    s.sounds.destroy();
}
{
    // the connection: not there at the start (pipewire-pulse not up yet), tried again, then held
    const maker = new FakeMaker({connected: false});
    const r = await rig({motor: false, maker, settle: false});
    await sleep(200);
    check('connection: tried again while it is not there, a few times, no sound made',
        maker.connects === 6 && maker.made.length === 0, `${maker.connects} tries`);
    maker.connected = true;
    r.sounds.keyboardShown(false);
    r.sounds.keyboardShown(true);
    check('connection: there now, it is made at the next change, and the sounds with it', await waitFor(() =>
        maker.connects === 7 && maker.held(TAP).length === CLICKS_HELD, 1000), `${maker.connects}`);
    r.sounds.destroy();
}

// ---- pool --------------------------------------------------------------------------------------------------------------

{
    const made = [];
    let fail = false;
    const make = props => {
        if (fail)
            return null;
        const sound = new FakeSound({slow: false, played: []}, 'f', props);
        made.push(sound);
        return sound;
    };
    const pool = new ReadyPool({make, size: 3});
    pool.hold({a: 1});
    check('pool: nothing made at hold() itself', made.length === 0);
    await sleep(5);
    check('pool: then up to its size from idles', await waitFor(() => pool.ready === 3, 500) && made.length === 3);
    check('pool: a play takes a ready one', pool.play(null) && pool.ready === 2);
    check('pool: and the next is made', await waitFor(() => pool.ready === 3, 500) && made.length === 4);
    pool.hold({a: 2});
    check('pool: other properties let go of the old ones at once', made.slice(0, 4).every(s => s.over) &&
        pool.ready === 0);
    check('pool: and make new ones', await waitFor(() => pool.ready === 3, 500) &&
        made.slice(4).every(s => s.props.a === 2));
    fail = true;
    pool.play(null);
    pool.play(null);
    pool.play(null);
    const before = made.length;
    check('pool: none ready is false', pool.play(null) === false);
    await sleep(50);
    check('pool: one that cannot be made stops the filling (no loop)', made.length === before && pool.ready === 0);
    pool.hold(null);
    check('pool: none held', pool.props === null);
    pool.destroy();
}

// ---- theme -------------------------------------------------------------------------------------------------------------

{
    const dirs = [`${root}/theme/one`, `${root}/theme/two`, `${root}/theme/three`];
    put('theme/two/sounds/freedesktop/stereo/audio-volume-change.oga', 'x');
    put('theme/three/sounds/freedesktop/stereo/audio-volume-change.wav', 'x');
    check('theme: the first data directory with it', themeSound('audio-volume-change', dirs) ===
        `${root}/theme/two/sounds/freedesktop/stereo/audio-volume-change.oga`);
    put('theme/one/sounds/freedesktop/stereo/audio-volume-change.disabled', '');
    check('theme: a .disabled one before it means none', themeSound('audio-volume-change', dirs) === null);
    check('theme: none anywhere is none', themeSound('no-such-sound', dirs.slice(1)) === null);
}

// ---- backspace ---------------------------------------------------------------------------------------------------------

{
    const r = await rig({motor: false});
    const plays = async deleting => {
        await r.settle();
        const n = played(r);
        r.sounds.keyTap(deleting);
        return played(r) - n;
    };
    check('backspace: an empty field, the cursor at the start: no click', await plays(['', 0, 0]) === 0 &&
        r.logs.at(-1).includes('silent (nothing to delete)'), r.logs.at(-1));
    check('backspace: text after the cursor, none before: no click', await plays(['abc', 0, 0]) === 0);
    check('backspace: no anchor given, the cursor at the start: no click', await plays(['', 0, undefined]) === 0);
    check('backspace: text before the cursor: a click', await plays(['abc', 3, 3]) === 1);
    check('backspace: a selection from the start: a click (it deletes the selection)', await plays(['abc', 0, 3]) === 1);
    check('backspace: a field that tells no text: a click, as before', await plays([null, null, null]) === 1);
    check('backspace: a text but no cursor: a click', await plays(['abc', null, null]) === 1);
    check('backspace: no surrounding text at all: a click', await plays([]) === 1);
    check('every other key: a click, as before', await plays(null) === 1 && await plays(undefined) === 1);
    check('nothingToDelete: by itself', nothingToDelete(['', 0, 0]) && !nothingToDelete(['x', 1, 1]) &&
        !nothingToDelete() && !nothingToDelete(['x', 0, 1]));
    feedbackd.set_string('profile', 'silent');
    check('backspace: with text before the cursor and feedbackd silent: still the silence rules',
        await plays(['ab', 2, 2]) === 0);
    feedbackd.set_string('profile', 'full');
    r.sounds.destroy();
}

// ---- stream ------------------------------------------------------------------------------------------------------------

{
    let pid = 100;
    const spawned = [];
    class FakeProcess {
        constructor(argv) {
            this.argv = argv;
            this.signals = [];
            this.id = ++pid;
            this.end = null;
        }

        get_identifier() {
            return String(this.id);
        }

        send_signal(signal) {
            this.signals.push(signal);
        }

        wait_async(_cancellable, callback) {
            this.end = callback;
        }
    }
    const spawn = argv => {
        const process = new FakeProcess(argv);
        spawned.push(process);
        return process;
    };
    const make = (motor, s = spawn) => {
        shell.reset(KEYBOARD_KEY);
        const stream = new ClickStream({spawn: s});
        const sounds = new Sounds({settings: shell, feedbackd, motor, calls: {busy: false}, maker: new FakeMaker(),
            mixer: null, log: () => {}, stream});
        return {stream, sounds};
    };

    let {stream, sounds} = make(false);
    check('stream: nothing held before the keyboard shows', spawned.length === 0 && !stream.held);
    sounds.keyboardShown(true);
    check('stream: held as the keyboard shows on a tablet', spawned.length === 1 && stream.held);
    sounds.keyboardShown(true);
    check('stream: once, however often it is told', spawned.length === 1);
    const first = spawned[0];
    sounds.keyboardShown(false);
    check('stream: let go at once as the keyboard hides (SIGTERM to its own process)',
        !stream.held && first.signals.length === 1 && first.signals[0] === 15, JSON.stringify(first.signals));
    sounds.keyboardShown(false);
    check('stream: and only once', first.signals.length === 1);
    sounds.keyboardShown(true);
    check('stream: held again at the next show, by a new process', spawned.length === 2 && stream.held);
    // the switch turned off while the keyboard is up, and on again
    shell.set_boolean(KEYBOARD_KEY, false);
    check('stream: let go when the keyboard\'s sounds are turned off', await waitFor(() => !stream.held) &&
        spawned[1].signals.includes(15));
    shell.set_boolean(KEYBOARD_KEY, true);
    check('stream: held again when they are turned on', await waitFor(() => stream.held) && spawned.length === 3);
    // pw-cat ended by itself (the sound server restarted): let go, and a new one at the next show
    spawned[2].end();
    check('stream: a process that ended by itself is not held', !stream.held);
    sounds.keyboardShown(false);
    check('stream: and gets no signal', spawned[2].signals.length === 0);
    sounds.keyboardShown(true);
    check('stream: the next show starts a new one', spawned.length === 4 && stream.held);
    sounds.destroy();
    check('stream: destroy lets go of it', !stream.held && spawned[3].signals.includes(15));

    ({stream, sounds} = make(true));
    sounds.keyboardShown(true);
    check('stream: a phone (a motor, its clicks off by default) holds nothing', spawned.length === 4 && !stream.held);
    sounds.destroy();

    let tries = 0;
    ({stream, sounds} = make(false, () => {
        tries++;
        throw new Error('no pw-cat');
    }));
    sounds.keyboardShown(true);
    sounds.keyboardShown(false);
    sounds.keyboardShown(true);
    check('stream: one that cannot start is not tried again, and the keyboard goes on', tries === 1 && !stream.held);
    sounds.destroy();

    const argv = CLICK_STREAM_ARGV.join(' ');
    check('stream: pw-cat playing silence from its input, as an event stream, at 256 frames, ended with the shell',
        CLICK_STREAM_ARGV[0] === 'setpriv' && argv.includes('--pdeathsig TERM') && argv.includes('pw-cat --playback') &&
        argv.includes(`--latency ${CLICK_STREAM_LATENCY}`) && CLICK_STREAM_LATENCY === 256 &&
        argv.includes('--media-role Event') && CLICK_STREAM_ARGV.at(-1) === '-', argv);
}

// ---- calls -------------------------------------------------------------------------------------------------------------

const bus = Gio.DBusConnection.new_for_address_sync(GLib.getenv('DBUS_SESSION_BUS_ADDRESS'),
    Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION, null, null);

const DIALER_XML = `<node><interface name="vibeos.Dialer.Calls">
  <property name="Calls" type="aa{sv}" access="read"/>
</interface></node>`;
const dialer = {
    calls: [],
    get Calls() {
        return new GLib.Variant('aa{sv}', this.calls.map(state => ({state: GLib.Variant.new_uint32(state)})));
    },
    set(states) {
        this.calls = states;
        this.exported.emit_property_changed('Calls', this.Calls);
    },
};
dialer.exported = Gio.DBusExportedObject.wrapJSObject(DIALER_XML, dialer);
dialer.exported.export(bus, '/vibeos/Dialer/Calls');

const MM = 'org.freedesktop.ModemManager1';
const MANAGER_XML = `<node><interface name="org.freedesktop.DBus.ObjectManager">
  <method name="GetManagedObjects"><arg type="a{oa{sa{sv}}}" direction="out"/></method>
  <signal name="InterfacesAdded"><arg type="o"/><arg type="a{sa{sv}}"/></signal>
  <signal name="InterfacesRemoved"><arg type="o"/><arg type="as"/></signal>
</interface></node>`;
const CALL_XML = `<node><interface name="${MM}.Call">
  <property name="State" type="i" access="read"/>
</interface></node>`;
const modem = {
    calls: new Map(),
    GetManagedObjects() {
        const objects = {};
        for (const [path, call] of this.calls)
            objects[path] = {[`${MM}.Call`]: {State: GLib.Variant.new_int32(call.State)}};
        return new GLib.Variant('(a{oa{sa{sv}}})', [objects]);
    },
    add(n, state) {
        const call = {State: state};
        call.exported = Gio.DBusExportedObject.wrapJSObject(CALL_XML, call);
        const path = `/org/freedesktop/ModemManager1/Call/${n}`;
        call.exported.export(bus, path);
        this.calls.set(path, call);
        this.exported.emit_signal('InterfacesAdded', new GLib.Variant('(oa{sa{sv}})',
            [path, {[`${MM}.Call`]: {State: GLib.Variant.new_int32(state)}}]));
    },
    set(n, state) {
        const call = this.calls.get(`/org/freedesktop/ModemManager1/Call/${n}`);
        call.State = state;
        call.exported.emit_property_changed('State', GLib.Variant.new_int32(state));
    },
    remove(n) {
        const path = `/org/freedesktop/ModemManager1/Call/${n}`;
        this.calls.get(path).exported.unexport();
        this.calls.delete(path);
        this.exported.emit_signal('InterfacesRemoved', new GLib.Variant('(oas)', [path, [`${MM}.Call`]]));
    },
};
modem.exported = Gio.DBusExportedObject.wrapJSObject(MANAGER_XML, modem);
modem.exported.export(bus, '/org/freedesktop/ModemManager1');

// the names, as the services own them: the watchers do not start anything, so nothing answers until they are there
const owned = [];
for (const name of ['vibeos.Dialer.Calls', MM])
    owned.push(Gio.bus_own_name_on_connection(bus, name, Gio.BusNameOwnerFlags.NONE, null, null));

{
    const watch = new CallWatch({session: Gio.DBus.session, system: Gio.DBus.session});
    await sleep(300);
    check('calls: none to begin with', !watch.busy);
    dialer.set([4]);
    check('calls: the Phone\'s service has one up', await waitFor(() => watch.busy));
    dialer.set([7]);
    check('calls: and it is over', await waitFor(() => !watch.busy));
    dialer.set([2, 7]);
    check('calls: one incoming among ended ones', await waitFor(() => watch.busy));
    dialer.set([]);
    check('calls: none again', await waitFor(() => !watch.busy));

    modem.add(1, 3);
    check('calls: ModemManager has one ringing', await waitFor(() => watch.busy));
    modem.set(1, 4);
    await sleep(100);
    check('calls: it is answered', watch.busy);
    modem.set(1, 7);
    check('calls: it is terminated', await waitFor(() => !watch.busy));
    modem.add(2, 1);
    check('calls: another is dialling', await waitFor(() => watch.busy));
    modem.remove(2);
    check('calls: it is gone', await waitFor(() => !watch.busy));
    watch.destroy();

    // services that were never there: nothing is started, nothing is busy
    const absent = new CallWatch({session: Gio.DBus.session, system: Gio.DBus.session});
    await sleep(100);
    check('calls: a watcher that starts with a call already up knows it', (dialer.set([4]), await waitFor(() => {
        return absent.busy;
    })));
    absent.destroy();
}

print(failures ? `${failures} FAILED` : 'all passed');
System.exit(failures ? 1 : 0);
