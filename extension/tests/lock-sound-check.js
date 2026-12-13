// lock-sound-check.js (run by lock-sound.sh): locksound.js and units.js's deviceIsTablet() without a sound card, a
// shell or a device.
//
//   files     the lock and unlock sounds found in vibeos-sounds' ui/ of made-up data dirs (the first that has one),
//             none where it is not installed; the stream they play as: an event sound, named for each, at -6 dB.
//   silence   a phone, the switch off, Vibrate, Mute, Do Not Disturb, a call, a muted output, one at zero and no output
//             each keep it silent; a tablet with none of them plays.
//   tablet    deviceIsTablet(): the built-in panel's smallest width by units.js's rule (VIBEOS_DENSITY too), whichever
//             monitor is primary: a tablet, a phone, a phone docked to a TV (a phone), a desktop with no built-in
//             panel and a panel that is off (the primary monitor's rule).
//   keyguard  LockSounds on a stand-in keyguard and power (power.js's sleep: the lock at once or pending till the
//             screen is dark), stand-in ready sounds (readysound.js), the real vibeos.Shell schema (memory backend) and
//             stand-ins for feedbackd's and GNOME's notification schemas:
//               when: nothing for the lock the session starts in, for waking to the lock screen or going dark over it;
//               the unlock sound as the unlock starts (keyguard 'unlocking'), the lock sound as the sleep starts (its
//               lock at once, or still to come: then not again as it comes, and none for the unlock when a double
//               press took it back), a lock with the screen on (Lockdown) as it shows; each sent before the call that
//               decided it returns, once; an unlock right after a lock stops the lock's sound; the unlock with the
//               screen off is silent.
//               held: the unlock sound held ready while the screen is on over the lock screen, the lock sound while it
//               is on and unlocked, made from an idle and never during the unlock's animation; let go as the screen
//               goes off (the connection to the server kept) and made again as it comes on; a sound not ready yet plays
//               once it is; a held sound that failed is made again; a sound's error, or one failing as it is made,
//               lets go of the connection, and the next sound connects again.
//               rules: a phone, the switch (read live: off lets go of everything), Do Not Disturb, feedbackd's modes, a
//               call and a muted output keep it silent; no GStreamer and no vibeos-sounds are silent and say so;
//               destroy lets go of the keyguard, the power, the sounds and the connection.
import GLib from 'gi://GLib';
import Gio from 'gi://Gio';
import System from 'system';

import {LOCK, LOCK_SOUND_DB, LOCK_SOUND_VOLUME, LOCK_SOUNDS_KEY, LockSounds, UNLOCK, lockSilence, lockSoundFile, lockSoundsOn,
    lockSoundProps} from './locksound.js';

// units.js reads the primary monitor as it loads: here there is none (its fallback, a phone's size: TABLET false)
globalThis.global = {display: {get_primary_monitor: () => -1}};
const {TABLET, deviceIsTablet, smallestWidthDp} = await import('./units.js');

let failures = 0;
function check(name, ok, detail = '') {
    print(ok ? 'PASS' : 'FAIL', name, ok ? '' : detail);
    if (!ok)
        failures++;
}

const sleep = ms => new Promise(resolve => GLib.timeout_add(GLib.PRIORITY_DEFAULT, ms, () => {
    resolve();
    return GLib.SOURCE_REMOVE;
}));

// ---- files ----------------------------------------------------------------------------------------------------------

const root = GLib.dir_make_tmp('lock-sound-XXXXXX');
function put(path) {
    const full = `${root}/${path}`;
    GLib.mkdir_with_parents(GLib.path_get_dirname(full), 0o755);
    GLib.file_set_contents(full, 'not really a sound');
    return full;
}
const lockFile = put('second/sounds/vibeos/ui/Lock.ogg');
const unlockFile = put('second/sounds/vibeos/ui/Unlock.ogg');
const firstUnlock = put('first/sounds/vibeos/ui/Unlock.ogg');
const dirs = [`${root}/first`, `${root}/second`];
const empty = `${root}/empty`;
GLib.mkdir_with_parents(empty, 0o755);

check('files: the lock sound, from the dir that has it', lockSoundFile(LOCK, dirs) === lockFile,
    lockSoundFile(LOCK, dirs));
check('files: the unlock sound, from the first dir that has it', lockSoundFile(UNLOCK, dirs) === firstUnlock,
    lockSoundFile(UNLOCK, dirs));
check('files: none where vibeos-sounds is not installed', lockSoundFile(LOCK, [empty]) === null);
const props = lockSoundProps(LOCK);
check('files: the stream is an event sound, named for each, 6 dB down (its own volume, 0.501)',
    props['media.role'] === 'event' && props['media.name'] === 'Screen lock' &&
    lockSoundProps(UNLOCK)['media.name'] === 'Screen unlock' && props['event.id'] !== lockSoundProps(UNLOCK)['event.id'] &&
    LOCK_SOUND_DB === -6 && Math.abs(LOCK_SOUND_VOLUME - 0.501) < 0.001, `${JSON.stringify(props)} ${LOCK_SOUND_VOLUME}`);

// ---- silence --------------------------------------------------------------------------------------------------------

const out = {is_muted: false, volume: 40000};
const loud = {enabled: true, profile: 'full', dnd: false, inCall: false, streams: [out]};
check('silence: with nothing against it a sound plays', lockSilence(loud) === null, lockSilence(loud));
for (const [name, change, want] of [
    ['the switch off', {enabled: false}, 'switched off'],
    ['Vibrate', {profile: 'quiet'}, 'profile quiet'],
    ['Mute', {profile: 'silent'}, 'profile silent'],
    ['Do Not Disturb', {dnd: true}, null],
    ['a call', {inCall: true}, null],
    ['a muted output', {streams: [{is_muted: true, volume: 40000}]}, 'muted'],
    ['an output at zero', {streams: [out, {is_muted: false, volume: 0}]}, 'volume 0'],
    ['no output', {streams: [null]}, 'no stream'],
]) {
    const why = lockSilence({...loud, ...change});
    check(`silence: ${name}`, why !== null && (want === null || why === want), `${why}`);
}

// ---- tablet ---------------------------------------------------------------------------------------------------------

// mutter's monitors as deviceIsTablet() reads them: the monitor manager's MetaMonitors and the display's geometry
function screens(list, primary = 0) {
    const monitors = list.map(([connector, builtin]) => ({
        is_builtin: () => builtin,
        get_connector: () => connector,
    }));
    return {
        monitors: {
            get_monitors: () => monitors,
            get_monitor_for_connector: c => list.findIndex(([connector, , , on]) => connector === c && on !== false),
        },
        display: {
            get_primary_monitor: () => primary,
            get_monitor_geometry: i => ({x: 0, y: 0, width: list[i][2].w, height: list[i][2].h}),
            get_monitor_scale: i => list[i][2].scale,
        },
    };
}
const tabletPanel = ['DSI-1', true, {w: 1280, h: 800, scale: 2}];      // 1600 x 2560 px at 2: 800 dp
const phonePanel = ['DSI-1', true, {w: 360, h: 760, scale: 3}];        // 1080 x 2280 px at 3: 360 dp
const tv = ['HDMI-A-1', false, {w: 1920, h: 1080, scale: 1}];          // 1080 dp: a tablet's size
check('tablet: with no monitor read, units.js\'s own fallback is not a tablet', TABLET === false);
let s = screens([tabletPanel]);
check('tablet: a tablet\'s panel', deviceIsTablet(s.display, s.monitors) === true);
s = screens([phonePanel]);
check('tablet: a phone\'s panel', deviceIsTablet(s.display, s.monitors) === false);
s = screens([phonePanel, tv], 1);
check('tablet: a phone docked to a TV, the TV primary, is a phone', deviceIsTablet(s.display, s.monitors) === false);
s = screens([tv, ['DSI-1', true, {w: 360, h: 760, scale: 3}, false]], 0);
check('tablet: a panel that is off: the primary monitor\'s rule (TABLET, false here as nothing was read)',
    deviceIsTablet(s.display, s.monitors) === false);
s = screens([tv]);
check('tablet: no built-in panel: the primary monitor\'s rule', deviceIsTablet(s.display, s.monitors) === false);
check('tablet: no monitor manager: the primary monitor\'s rule', deviceIsTablet(s.display, null) === false);
check('tablet: smallest width as units.js reads it', smallestWidthDp(1280, 800, 2) === 800 &&
    smallestWidthDp(360, 760, 3) === 360, `${smallestWidthDp(1280, 800, 2)} ${smallestWidthDp(360, 760, 3)}`);
GLib.setenv('VIBEOS_DENSITY', '2', true);
check('tablet: VIBEOS_DENSITY counts: 1080 px at density 2 is 540 dp', smallestWidthDp(360, 760, 3) === 540,
    `${smallestWidthDp(360, 760, 3)}`);
// 600 dp exactly is a tablet, 599 is not
GLib.setenv('VIBEOS_DENSITY', '3', true);
check('tablet: 600 dp is a tablet, 599 dp is not',
    deviceIsTablet(...(x => [x.display, x.monitors])(screens([['DSI-1', true, {w: 600, h: 960, scale: 3}]])))
    === true &&
    deviceIsTablet(...(x => [x.display, x.monitors])(screens([['DSI-1', true, {w: 599, h: 960, scale: 3}]])))
    === false);
GLib.unsetenv('VIBEOS_DENSITY');

// ---- keyguard -------------------------------------------------------------------------------------------------------

// a stand-in for keyguard.js's and power.js's signals (connect, disconnect, emit)
class Emitter {
    constructor() {
        this._handlers = new Map();
        this._next = 1;
    }

    connect(signal, callback) {
        const id = this._next++;
        this._handlers.set(id, {signal, callback});
        return id;
    }

    disconnect(id) {
        this._handlers.delete(id);
    }

    get connections() {
        return this._handlers.size;
    }

    emit(signal) {
        for (const {signal: s, callback} of [...this._handlers.values()]) {
            if (s === signal)
                callback();
        }
    }
}

// keyguard.js's Keyguard as LockSounds sees it: showing, 'changed' (emitted for more than a lock or an unlock) and
// 'unlocking' (_goingAway: the unlock decided, its animation starting; showing turns false as it ends)
class StandInKeyguard extends Emitter {
    constructor() {
        super();
        this.showing = false;
    }

    set(showing) {
        this.showing = showing;
        this.emit('changed');
    }

    startUnlock() {
        this.emit('unlocking');
    }

    // the whole unlock: its start, then its end
    unlock() {
        this.startUnlock();
        this.set(false);
    }
}

// power.js's Power as LockSounds sees it: interactive, lockPending and 'state-changed'; sleep() as goToSleep (the
// state first, then the lock at once or pending, then 'state-changed'), wake() as wakeUp (a pending lock first)
class StandInPower extends Emitter {
    constructor(keyguard) {
        super();
        this.keyguard = keyguard;
        this.interactive = true;
        this.lockPending = false;
    }

    sleep({pending = false} = {}) {
        this.interactive = false;
        if (pending)
            this.lockPending = true;
        else
            this.keyguard.set(true);
        this.emit('state-changed');
    }

    lockNow() {
        this.lockPending = false;
        this.keyguard.set(true);
    }

    wake() {
        if (this.lockPending)
            this.lockNow();
        this.interactive = true;
        this.emit('state-changed');
    }
}

// readysound.js as LockSounds uses it: connect() the server's connection, make() a sound that pre-rolls (ready once
// the test says), plays (done once the test says, or stopped) and can fail
class StandInMaker {
    constructor() {
        this.sounds = [];
        this.connections = [];
    }

    connect() {
        const c = {ok: true, destroyed: false, destroy() {
            this.destroyed = true;
            this.ok = false;
        }};
        this.connections.push(c);
        return c;
    }

    make(what, file) {
        const sound = {
            what, file, ready: false, over: false, playing: false, playedAt: null, done: null, stopped: false,
            play(done) {
                if (this.over || this.playing)
                    return false;
                this.playing = true;
                this.done = done;
                this.playedAt = order.length;
                order.push(`play ${what}`);
                return true;
            },
            stop() {
                if (this.over)
                    return;
                const was = this.playing;
                this.over = true;
                this.stopped = true;
                this.playing = false;
                if (was)
                    this.done?.(new Error('stopped'));
            },
            finish(error = null) {
                if (!this.playing)
                    return;
                this.over = true;
                this.playing = false;
                this.done?.(error);
            },
        };
        this.sounds.push(sound);
        return sound;
    }

    // the ones held: made, not played, not over
    held(what) {
        return this.sounds.filter(s => s.what === what && !s.playing && !s.over && s.playedAt === null);
    }

    played(what = null) {
        return this.sounds.filter(s => s.playedAt !== null && (!what || s.what === what));
    }

    prerolled() {
        for (const s of this.sounds)
            s.ready = true;
    }

    finishAll() {
        for (const s of this.sounds)
            s.finish();
    }
}

// what happened, in order: the plays and the test's own marks
const order = [];

const shell = new Gio.Settings({schema_id: 'vibeos.Shell'});
const notifications = new Gio.Settings({schema_id: 'org.gnome.desktop.notifications'});
const feedbackd = new Gio.Settings({schema_id: 'org.sigxcpu.feedbackd'});
check('keyguard: the switch is on by default', shell.get_boolean(LOCK_SOUNDS_KEY) === true);

function setup({tablet = true, maker} = {}) {
    const keyguard = new StandInKeyguard();
    const power = new StandInPower(keyguard);
    const made = maker === undefined ? new StandInMaker() : maker;
    const state = {tablet, inCall: false, streams: [{is_muted: false, volume: 40000}]};
    const log = [];
    const sounds = {
        get inCall() {
            return state.inCall;
        },
        streams: () => state.streams,
    };
    const lock = new LockSounds({keyguard, power, sounds, settings: shell, notifications, feedbackd,
        tablet: () => state.tablet, dirs, log: line => log.push(line), maker: made});
    // the extension's order: LockSounds made, the startup lock, then started()
    keyguard.set(true);
    lock.started();
    return {keyguard, power, maker: made, state, log, lock};
}
const idle = () => sleep(30);
const plays = (maker, n) => maker.played().slice(n).map(s => s.what).join(' ');

{
    const {keyguard, power, maker, log, lock} = setup();
    await idle();
    check('keyguard: the lock the session starts in is silent', maker.played().length === 0, log.join(' | '));
    check('keyguard: the lock screen up with the screen on: the unlock sound held, made from an idle, and the ' +
        'connection to the server', maker.held(UNLOCK).length === 1 && maker.held(LOCK).length === 0 &&
        maker.sounds[0].file === firstUnlock && maker.connections.length === 1 && maker.connections[0].ok,
    `${maker.sounds.map(s => s.what)} ${maker.connections.length}`);
    // the screen waking to the lock screen, the clock ticking on it, the screen going off over it: 'changed', still
    // showing
    keyguard.set(true);
    keyguard.set(true);
    await idle();
    check('keyguard: changes over the lock screen play nothing and make nothing more',
        maker.played().length === 0 && maker.sounds.length === 1, log.join(' | '));

    maker.prerolled();
    keyguard.startUnlock();
    check('keyguard: the unlock sound starts as the unlock starts, before the unlock call returns, the one held',
        maker.played().length === 1 && maker.played()[0] === maker.sounds[0] &&
        log.some(l => /^unlock t=\d+ play sent \(ready\)/.test(l)), log.join(' | '));
    await idle();
    check('keyguard: during the unlock\'s animation nothing is made', maker.sounds.length === 1,
        `${maker.sounds.map(s => s.what)}`);
    keyguard.set(false);
    check('keyguard: its end sounds nothing more', maker.played().length === 1);
    await idle();
    check('keyguard: unlocked with the screen on: the lock sound held (from an idle), and only it',
        maker.held(LOCK).length === 1 && maker.held(UNLOCK).length === 0, `${maker.sounds.map(s => s.what)}`);
    maker.finishAll();
    maker.prerolled();

    // the screen timeout or the power key with no double press: the lock at once, in the sleep
    order.length = 0;
    power.sleep();
    order.push('sleep returned');
    check('keyguard: a sleep that locks at once sounds the held lock sound in it, as the sleep starts',
        order.join(', ') === 'play lock, sleep returned' && log.some(l => /^lock t=\d+ play sent \(ready\)/.test(l)),
        order.join(', '));
    await idle();
    check('keyguard: the screen off: nothing held (the lock sound still playing), the connection kept',
        maker.held(LOCK).length === 0 && maker.held(UNLOCK).length === 0 && maker.played(LOCK)[0].playing &&
        maker.connections.filter(c => c.ok).length === 1, log.slice(-3).join(' | '));
    maker.finishAll();
    await idle();
    check('keyguard: and nothing made when it has played', maker.held(LOCK).length === 0 &&
        maker.held(UNLOCK).length === 0);
    power.wake();
    await idle();
    check('keyguard: woken to the lock screen: the unlock sound held again, no new connection',
        maker.held(UNLOCK).length === 1 && maker.connections.length === 1, `${maker.connections.length}`);

    // the screen off over the bouncer and on again: still locked, nothing played
    const n = maker.played().length;
    power.sleep();
    power.wake();
    await idle();
    check('keyguard: going dark over the lock screen and waking again is silent', maker.played().length === n,
        plays(maker, n));

    // unlocked, then locked right away (Lockdown): the lock's sound, then the unlock's, the first one stopped
    maker.prerolled();
    keyguard.unlock();
    await idle();
    maker.prerolled();
    keyguard.set(true);
    const lockSound = maker.played().at(-1);
    keyguard.unlock();
    check('keyguard: a lock with the screen on (Lockdown) sounds as it shows; an unlock right after it stops the ' +
        'lock\'s sound and plays its own', lockSound.what === LOCK && lockSound.stopped &&
        maker.played().at(-1).what === UNLOCK, plays(maker, n));
    check('keyguard: a stopped sound is logged as stopped', log.some(l => l.startsWith('lock') && l.includes('stopped')),
        log.join(' | '));
    maker.finishAll();
    await idle();

    lock.destroy();
    check('keyguard: destroy lets go of the keyguard, the power, the sounds and the connection',
        keyguard.connections === 0 && power.connections === 0 && maker.held(LOCK).length === 0 &&
        maker.held(UNLOCK).length === 0 && maker.connections.every(c => !c.ok),
    `${keyguard.connections} ${power.connections} ${maker.connections.map(c => c.ok)}`);
    const m = maker.played().length;
    keyguard.set(false);
    keyguard.set(true);
    await idle();
    check('keyguard: nothing after destroy', maker.played().length === m && maker.held(LOCK).length === 0);
}

{
    // the power key while its double press opens an app: the lock waits for the screen to be dark
    const {keyguard, power, maker, log, lock} = setup();
    keyguard.unlock();
    await idle();
    maker.prerolled();
    order.length = 0;
    power.sleep({pending: true});
    order.push('sleep returned');
    check('keyguard: a sleep whose lock is still to come sounds the lock sound as it starts',
        order.join(', ') === 'play lock, sleep returned' && !keyguard.showing &&
        log.some(l => l.includes('the sleep\'s start')), log.slice(-2).join(' | '));
    power.lockNow();
    await idle();
    check('keyguard: and not again as its lock comes', maker.played(LOCK).length === 1, plays(maker, 0));
    maker.finishAll();
    power.wake();
    await idle();
    keyguard.unlock();
    await idle();
    check('keyguard: then an unlock sounds as usual', maker.played().at(-1)?.what === UNLOCK, plays(maker, 0));
    maker.finishAll();

    // the double press opened its app before the lock: the lock is taken back
    const n = maker.played().length;
    power.sleep({pending: true});
    power.lockPending = false;
    power.wake();
    await idle();
    check('keyguard: a lock taken back by the double press sounded once, and no unlock follows',
        plays(maker, n) === 'lock' && !keyguard.showing, plays(maker, n));
    maker.finishAll();
    maker.prerolled();
    keyguard.set(true);
    check('keyguard: the next lock sounds again', plays(maker, n) === 'lock lock', plays(maker, n));
    lock.destroy();
}

{
    // the screen off as the keyguard goes (an unlock with no one looking: Android's mDeviceInteractive)
    const {keyguard, power, maker, log, lock} = setup();
    power.sleep();
    keyguard.unlock();
    await idle();
    check('keyguard: an unlock with the screen off is silent', maker.played().length === 0 &&
        log.some(l => l.includes('unlock') && l.includes('silent (screen off)')), log.join(' | '));
    lock.destroy();
}

{
    // a sound not ready yet: it plays once it is (the stand-in plays it as asked); one that failed is made again
    const {keyguard, maker, log, lock} = setup();
    await idle();
    keyguard.unlock();
    check('keyguard: an unlock before its sound has pre-rolled plays it anyway, said so',
        maker.played(UNLOCK).length === 1 && log.some(l => l.includes('play sent (held, not ready yet)')),
        log.join(' | '));
    maker.finishAll();
    await idle();
    const held = maker.held(LOCK)[0];
    held.over = true;
    keyguard.emit('changed');
    await idle();
    check('keyguard: a held sound that failed is let go and made again', maker.held(LOCK).length === 1 &&
        maker.held(LOCK)[0] !== held, `${maker.held(LOCK).length}`);
    // a sound that ends in an error (the server gone): its connection is let go, another made
    keyguard.set(true);
    maker.played(LOCK).at(-1).finish(new Error('server gone'));
    await idle();
    check('keyguard: a sound\'s error lets go of the connection, and a new one is made', maker.connections[0].ok === false &&
        maker.connections.at(-1).ok === true && maker.connections.length === 2, `${maker.connections.map(c => c.ok)}`);
    // a sound that fails as it is made (its server gone): the connection goes, and the next one connects again
    const make = maker.make.bind(maker);
    maker.make = (what, file) => Object.assign(make(what, file), {over: true});
    keyguard.unlock();
    await idle();
    check('keyguard: a sound that fails as it is made lets go of the connection', maker.connections.at(-1).ok === false,
        `${maker.connections.map(c => c.ok)}`);
    maker.make = make;
    keyguard.emit('changed');
    await idle();
    check('keyguard: and the next one connects again and is held', maker.connections.at(-1).ok === true &&
        maker.held(LOCK).length === 1, `${maker.connections.map(c => c.ok)} ${maker.held(LOCK).length}`);
    lock.destroy();
}

{
    // a phone until its owner turns the sounds on: nothing held, no connection, no sound
    shell.reset(LOCK_SOUNDS_KEY);
    const {keyguard, maker, log, lock} = setup({tablet: false});
    await idle();
    keyguard.unlock();
    keyguard.set(true);
    await idle();
    check('keyguard: a phone holds nothing, connects to nothing and plays nothing', maker.played().length === 0 &&
        maker.sounds.length === 0 && maker.connections.length === 0 &&
        log.every(l => l.includes('silent (switched off)')), log.join(' | '));
    check('default: a tablet on, a phone off, until the user says', lockSoundsOn(shell, true) === true &&
        lockSoundsOn(shell, false) === false);
    shell.set_boolean(LOCK_SOUNDS_KEY, true);
    check('default: the user\'s value on a phone', lockSoundsOn(shell, false) === true);
    shell.set_boolean(LOCK_SOUNDS_KEY, false);
    check('default: the user\'s value on a tablet', lockSoundsOn(shell, true) === false);
    shell.reset(LOCK_SOUNDS_KEY);
    lock.destroy();
}

{
    // the rules, read at each lock and unlock
    const {keyguard, maker, state, log, lock} = setup();
    await idle();
    const cycle = async () => {
        const n = maker.played().length;
        keyguard.unlock();
        await idle();
        maker.finishAll();
        keyguard.set(true);
        await idle();
        maker.finishAll();
        return maker.played().length - n;
    };
    check('keyguard: unlocked and locked again: two sounds', await cycle() === 2, log.join(' | '));
    shell.set_boolean(LOCK_SOUNDS_KEY, false);
    await idle();
    check('keyguard: the switch turned off lets go of the held sound and the connection at once',
        maker.sounds.every(s => s.over) && maker.connections.every(c => !c.ok),
        `${maker.sounds.map(s => s.over)} ${maker.connections.map(c => c.ok)}`);
    check('keyguard: the switch off: none', await cycle() === 0 && log.at(-1).includes('switched off'),
        log.slice(-2).join(' | '));
    shell.reset(LOCK_SOUNDS_KEY);
    await idle();
    check('keyguard: the switch back on: held again', maker.held(UNLOCK).length === 1 &&
        maker.connections.at(-1).ok, `${maker.held(UNLOCK).length}`);
    check('keyguard: and two sounds', await cycle() === 2);
    notifications.set_boolean('show-banners', false);
    check('keyguard: Do Not Disturb: none', await cycle() === 0, log.slice(-2).join(' | '));
    notifications.reset('show-banners');
    for (const profile of ['quiet', 'silent']) {
        feedbackd.set_string('profile', profile);
        // eslint-disable-next-line no-await-in-loop
        check(`keyguard: feedbackd's ${profile}: none`, await cycle() === 0, log.slice(-2).join(' | '));
    }
    feedbackd.reset('profile');
    state.inCall = true;
    check('keyguard: a call: none', await cycle() === 0, log.slice(-2).join(' | '));
    state.inCall = false;
    state.streams = [{is_muted: true, volume: 40000}];
    check('keyguard: a muted output: none', await cycle() === 0, log.slice(-2).join(' | '));
    state.streams = [{is_muted: false, volume: 40000}, {is_muted: false, volume: 0}];
    check('keyguard: the event stream at zero: none', await cycle() === 0, log.slice(-2).join(' | '));
    state.streams = [{is_muted: false, volume: 40000}];
    state.tablet = false;
    check('keyguard: a tablet that became a phone (a display-size change): none', await cycle() === 0);
    state.tablet = true;
    check('keyguard: and all clear again: two', await cycle() === 2);
    lock.destroy();
}

{
    // no GStreamer: silent, said why; nothing connected
    const {keyguard, log, lock} = setup({maker: false});
    keyguard.unlock();
    await idle();
    check('keyguard: no GStreamer: silent', log.some(l => l.includes('silent (no GStreamer)')), log.join(' | '));
    lock.destroy();
}

{
    // vibeos-sounds not installed: silent, said why; nothing held
    const keyguard = new StandInKeyguard();
    const maker = new StandInMaker();
    const log = [];
    const sounds = {inCall: false, streams: () => [{is_muted: false, volume: 1}]};
    const lock = new LockSounds({keyguard, sounds, settings: shell, notifications, feedbackd, tablet: () => true,
        dirs: [empty], log: line => log.push(line), maker});
    keyguard.set(true);
    lock.started();
    await idle();
    keyguard.unlock();
    await idle();
    check('keyguard: vibeos-sounds not installed: silent, nothing held', maker.sounds.length === 0 &&
        log.some(l => l.includes('silent (not installed)')), log.join(' | '));
    lock.destroy();
}

print(failures ? `${failures} failed` : 'all passed');
System.exit(failures ? 1 : 0);
