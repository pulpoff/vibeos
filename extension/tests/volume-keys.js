// The volume keys from mutter's key bindings to the sink's volume, through the real volume dialog (volume.js), its
// grabs (volumegrabs.js) and the chord with the power key (chord.js), as volume-keys.sh sets them up:
//
// - gnome-settings-daemon grabbing its volume keys before the extension came (as on the S10e, where it grabs them a
//   second before), then the extension disabled and enabled again (a theme or font chosen in Settings), twice: up and
//   down each step the volume once, at once and after gnome-settings-daemon grabbed its keys again; with <Ctrl> too.
//   Before 12-18 the keys did nothing until gnome-settings-daemon grabbed them again, and through dconf it was told of
//   volume-down alone: volume up did nothing from then on (S10e, 12-17 23:30 to 12-18 16:35);
// - the extension disabled: every one of gnome-settings-daemon's volume keys its own again, known to it, its presses
//   its own; with no settings to tell it by, a grab of its made once more for it, as it made it;
// - quick presses (100 ms apart, the slider moving) against a server that answers each step 240 ms late: each press one
//   step its way, never one lost or the wrong way (before 12-18 the dialog took the server's late word for an earlier
//   step as the level to step from); a press while the panel slides out steps too, one with the panel gone only shows
//   it (nothing playing);
// - a press whose release never comes, and the shell stalled between a press and its release: the next presses step.
//
// Run with "dconf" (GSETTINGS_BACKEND=dconf), only gnome-settings-daemon's part, its stand-in told of its settings'
// changes by another process (volume-keys-listen.js), as dconf tells gnome-settings-daemon.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import GObject from 'gi://GObject';
import System from 'system';

import {Emitter, state} from './env.js';
import * as Main from './main.js';
import {ScreenshotChord} from './chord.js';
import {VolumeDialog} from './volume.js';
import {VolumeGrabs} from './volumegrabs.js';

const DCONF = System.programArgs.includes('dconf');
const SLOW = GLib.getenv('VIBEOS_TEST_EMULATED') ? 4 : 1;
const wait = ms => new Promise(resolve => GLib.timeout_add(GLib.PRIORITY_DEFAULT, ms * SLOW, () => {
    resolve();
    return GLib.SOURCE_REMOVE;
}));
const idle = () => new Promise(resolve => GLib.idle_add(GLib.PRIORITY_DEFAULT_IDLE, () => {
    resolve();
    return GLib.SOURCE_REMOVE;
}));

let failed = 0;
function check(what, got, want) {
    const ok = JSON.stringify(got) === JSON.stringify(want);
    if (!ok)
        failed++;
    print(`${ok ? 'ok  ' : 'FAIL'} ${what}${ok ? '' : `: ${JSON.stringify(got)}, not ${JSON.stringify(want)}`}`);
}

// GNOME Shell's connectObject and disconnectObject (misc/signalTracker.js) on the GObjects the dialog connects to
GObject.Object.prototype.connectObject = function (...args) {
    const owner = args.pop();
    for (let i = 0; i + 1 < args.length; i += 2)
        ((this._testIds ??= new Map()).get(owner) ?? this._testIds.set(owner, []).get(owner)).push(
            this.connect(args[i], args[i + 1]));
};
GObject.Object.prototype.disconnectObject = function (owner) {
    for (const id of this._testIds?.get(owner) ?? [])
        this.disconnect(id);
    this._testIds?.delete(owner);
};

// --- the sink: 15 steps up to PulseAudio's 100 %

const NORM = 65536;
const LEVELS = 15;
const volumeOf = level => Math.round(NORM * level / LEVELS);
const levelOf = volume => Math.round(volume / NORM * LEVELS);

// The server: it takes each volume pushed in turn, `apply` ms after the push, and tells the stream of each it took
// `report` ms after that, with that one's value, as Gvc's update_sink sets the stream's volume from the sink's info.
// With presses quicker than that, what the stream hears is an earlier step's
class Server {
    constructor(level, {apply = 5, report = 5} = {}) {
        this.volume = volumeOf(level);
        this.taken = [];            // the levels it took, in turn
        this.apply = apply;
        this.report = report;
        this.stream = null;
    }

    push(volume) {
        GLib.timeout_add(GLib.PRIORITY_DEFAULT, this.apply * SLOW, () => {
            this.volume = volume;
            this.taken.push(levelOf(volume));
            GLib.timeout_add(GLib.PRIORITY_DEFAULT, this.report * SLOW, () => {
                this.stream.serverSays(volume);
                return GLib.SOURCE_REMOVE;
            });
            return GLib.SOURCE_REMOVE;
        });
    }

    get level() {
        return levelOf(this.volume);
    }
}

// a Gvc.MixerStream as far as the dialog uses it: setting the volume notifies at once, as gvc_mixer_stream_set_volume
// does; push_volume sends it
class Stream {
    constructor(server) {
        this._server = server;
        server.stream = this;
        this._volume = server.volume;
        this._handlers = [];
        this.is_muted = false;
        this.is_event_stream = false;
        this.name = 'test-sink';
    }

    get volume() {
        return this._volume;
    }

    set volume(v) {
        if (v === this._volume)
            return;
        this._volume = v;
        this._notify('notify::volume');
    }

    change_is_muted(muted) {
        this.is_muted = muted;
        this._notify('notify::is-muted');
    }

    push_volume() {
        this._server.push(this._volume);
    }

    serverSays(volume) {
        this.volume = volume;
    }

    connectObject(...args) {
        const owner = args.pop();
        for (let i = 0; i + 1 < args.length; i += 2)
            this._handlers.push({signal: args[i], fn: args[i + 1], owner});
    }

    disconnectObject(owner) {
        this._handlers = this._handlers.filter(h => h.owner !== owner);
    }

    _notify(signal) {
        for (const h of [...this._handlers].filter(x => x.signal === signal))
            h.fn(this);
    }
}

function mixer(server) {
    const stream = new Stream(server);
    return {
        playing: false,
        get_state: () => 1,
        get_default_sink: () => stream,
        get_vol_max_norm: () => NORM,
        get_vol_max_amplified: () => Math.round(NORM * 1.53),
        get_sink_inputs() {
            return this.playing ? [{is_event_stream: false, state: 2}] : [];
        },
        connectObject() {},
        disconnectObject() {},
    };
}

// --- mutter's key bindings (core/keybindings.c), as far as the dialog's grabs and a press use them

const KEYCODES = {XF86AudioLowerVolume: 122, XF86AudioRaiseVolume: 123, XF86AudioMute: 121, XF86AudioPlay: 172};
const KEYSYMS = {122: 0x1008ff11, 123: 0x1008ff13};
const MODIFIERS = {Shift: 1, Ctrl: 4, Control: 4, Primary: 4, Alt: 8};
const DOWN = 122, UP = 123, CTRL = 4;
const TRIGGER_RELEASE = 1 << 7;
const DEVICE = {get_device_node: () => '/dev/input/event3'};

function parse(accelerator) {
    const [, mods, key] = /^((?:<[^>]+>)*)(.+)$/.exec(accelerator);
    const mask = [...mods.matchAll(/<([^>]+)>/g)].reduce((m, [, name]) => m | MODIFIERS[name], 0);
    return {keycode: KEYCODES[key] ?? 0, mask};
}

class Display extends Emitter {
    constructor() {
        super();
        this.bindings = new Map();      // action -> {accelerator, keycode, mask, flags, releasePending}
        this.toApp = [];                // the key events no binding took: the app in front gets them
    }

    // one binding per key and modifiers; an action never used before (next_dynamic_keybinding_action)
    grab_accelerator(accelerator, flags) {
        const {keycode, mask} = parse(accelerator);
        if (!keycode || this.get_keybinding_action(keycode, mask))
            return 0;
        const action = Display._next = (Display._next ?? 1000) + 1;
        this.bindings.set(action, {accelerator, keycode, mask, flags, releasePending: false});
        return action;
    }

    ungrab_accelerator(action) {
        return this.bindings.delete(action);
    }

    get_keybinding_action(keycode, mask) {
        return [...this.bindings].find(([, b]) => b.keycode === keycode && b.mask === mask)?.[0] ?? 0;
    }

    grabbed(keycode, mask = 0) {
        return this.bindings.get(this.get_keybinding_action(keycode, mask)) ?? null;
    }

    // a key pressed or let go, as process_event takes it: the binding of the key, unless the shell filters it out in
    // the action mode (windowManager.js _filterKeybinding: its name allowed in NORMAL), gets the press, and its
    // release if it asked for that (TRIGGER_RELEASE); else the app in front gets the event
    key(keycode, pressed, {mask = 0, repeat = false} = {}) {
        const action = this.get_keybinding_action(keycode, mask);
        const b = this.bindings.get(action);
        const allowed = b && (Main.wm._allowedKeybindings[`external-grab-${action}`] ?? 0) & 1;
        if (!allowed || (!pressed && !b.releasePending)) {
            this.toApp.push(`${pressed ? 'press' : 'release'} ${keycode}`);
            return;
        }
        state.event = {
            type: () => pressed ? 1 : 2,
            get_flags: () => repeat ? 1 : 0,
            get_key_symbol: () => KEYSYMS[keycode] ?? 0,
        };
        try {
            if (!pressed) {
                b.releasePending = false;
                this.emit('accelerator-deactivated', action, DEVICE, 0);
                return;
            }
            this.emit('accelerator-activated', action, DEVICE, 0);
            if (b.flags & TRIGGER_RELEASE)
                b.releasePending = true;
        } finally {
            state.event = null;
        }
    }
}

// --- the shell's D-Bus service (ui/shellDBus.js) as far as the dialog and gnome-settings-daemon use it; a client's
// calls are answered on a later turn of the main loop, its signals delivered on one

class Service {
    constructor(display) {
        this._grabbedAccelerators = new Map();
        this._grabbers = new Map();
        this.clients = new Map();       // sender -> its stand-in
        display.connect('accelerator-activated', (d, action, device, timestamp) =>
            this._emitAcceleratorActivated(action, device, timestamp));
        display.connect('accelerator-deactivated', (d, action, device, timestamp) =>
            this._emitAcceleratorDeactivated(action, device, timestamp));
    }

    _emitAcceleratorSignal(signal, action) {
        const client = this.clients.get(this._grabbedAccelerators.get(action));
        if (client)
            idle().then(() => client.signal(signal, action));
    }

    _emitAcceleratorActivated(action, device, timestamp) {
        this._emitAcceleratorSignal('AcceleratorActivated', action, device, timestamp);
    }

    _emitAcceleratorDeactivated(action, device, timestamp) {
        this._emitAcceleratorSignal('AcceleratorDeactivated', action, device, timestamp);
    }

    _grabAcceleratorForSender(accelerator, modeFlags, grabFlags, sender) {
        const action = global.display.grab_accelerator(accelerator, grabFlags);
        if (!action)
            return 0;
        Main.wm.allowKeybinding(`external-grab-${action}`, modeFlags);
        this._grabbedAccelerators.set(action, sender);
        this._grabbers.set(sender, 1);
        return action;
    }

    _ungrabAccelerator(action) {
        const ungrabbed = global.display.ungrab_accelerator(action);
        if (ungrabbed)
            this._grabbedAccelerators.delete(action);
        return ungrabbed;
    }

    _ungrabAcceleratorForSender(action, sender) {
        return this._grabbedAccelerators.get(action) === sender && this._ungrabAccelerator(action);
    }

    // a client gone from the bus: its grabs let go
    _onGrabberBusNameVanished(connection, name) {
        for (const [action, sender] of [...this._grabbedAccelerators]) {
            if (sender === name)
                this._ungrabAccelerator(action);
        }
        this._grabbers.delete(name);
    }

    async GrabAccelerators(accelerators, sender) {
        await idle();
        return accelerators.map(([accelerator, modes, flags]) =>
            this._grabAcceleratorForSender(accelerator, modes, flags, sender));
    }

    async UngrabAccelerators(actions, sender) {
        await idle();
        return actions.map(action => this._ungrabAcceleratorForSender(action, sender)).every(ok => ok);
    }
}

// --- gnome-settings-daemon's media keys (plugins/media-keys/gsd-media-keys-manager.c, 48), its volume keys: each
// key's user bindings and its static ones, grabbed through the shell's service for all modes with no release asked
// for. A change of a key's setting it is told of (gsettings_changed_cb) has it, 50 ms later, let go of the actions
// of every key changed and grab their bindings again (keys_sync_continue), in two calls; changes told of during a
// sync join it. A press of an action it was answered with is its own: it steps the volume itself

const MEDIA_KEYS = 'org.gnome.settings-daemon.plugins.media-keys';
const GSD_STATIC = {
    'volume-down': ['XF86AudioLowerVolume', '<Ctrl>XF86AudioLowerVolume'],
    'volume-up': ['XF86AudioRaiseVolume', '<Ctrl>XF86AudioRaiseVolume'],
    'volume-down-quiet': ['<Alt>XF86AudioLowerVolume', '<Alt><Ctrl>XF86AudioLowerVolume'],
    'volume-up-quiet': ['<Alt>XF86AudioRaiseVolume', '<Alt><Ctrl>XF86AudioRaiseVolume'],
    'volume-down-precise': ['<Shift>XF86AudioLowerVolume', '<Shift><Ctrl>XF86AudioLowerVolume'],
    'volume-up-precise': ['<Shift>XF86AudioRaiseVolume', '<Shift><Ctrl>XF86AudioRaiseVolume'],
};

class Gsd {
    constructor(service, sender = ':1.8') {
        this._service = service;
        this.sender = sender;
        service.clients.set(sender, this);
        this.settings = new Gio.Settings({schema_id: MEDIA_KEYS});
        this.ids = new Map(Object.keys(GSD_STATIC).map(k => [k, []]));
        this.acted = [];                // the keys whose presses it acted on
        this.unknown = 0;               // presses of actions it does not know ("Could not find accelerator")
        this.ungrabFailed = 0;
        this.grabFailed = [];
        this._toSync = new Set();
        this._syncing = false;
        this._timer = 0;
    }

    changed(key) {
        if (!(key in GSD_STATIC))
            return;
        this._toSync.add(key);
        if (this._syncing)
            return;
        if (this._timer)
            GLib.source_remove(this._timer);
        this._timer = GLib.timeout_add(GLib.PRIORITY_DEFAULT, 50, () => {
            this._timer = 0;
            this._continue();
            return GLib.SOURCE_REMOVE;
        });
    }

    grabAll() {
        Object.keys(GSD_STATIC).forEach(k => this._toSync.add(k));
        this._continue();
    }

    get busy() {
        return this._syncing || !!this._timer;
    }

    async _continue() {
        this._syncing = true;
        while (this._toSync.size) {
            const keys = [...this._toSync];
            const ungrab = keys.flatMap(k => this.ids.get(k));
            if (ungrab.length) {
                if (!await this._service.UngrabAccelerators(ungrab, this.sender))
                    this.ungrabFailed++;
                keys.forEach(k => this.ids.set(k, []));
                continue;
            }
            this._toSync.clear();
            const grabs = keys.flatMap(k => [...this.settings.get_strv(k), ...GSD_STATIC[k]].filter(b => b)
                .map(b => [k, b]));
            const actions = await this._service.GrabAccelerators(grabs.map(([, b]) => [b, ~0, 0]), this.sender);
            actions.forEach((action, i) => {
                if (action)
                    this.ids.get(grabs[i][0]).push(action);
                else
                    this.grabFailed.push(grabs[i][1]);
            });
        }
        this._syncing = false;
    }

    knows(action) {
        return [...this.ids.values()].some(ids => ids.includes(action));
    }

    signal(name, action) {
        if (name !== 'AcceleratorActivated')
            return;
        const key = [...this.ids].find(([, ids]) => ids.includes(action))?.[0];
        if (key)
            this.acted.push(key);
        else
            this.unknown++;
    }

    // its grabs of the volume keys: accelerator -> [flags, known to it]
    grabs(display) {
        return Object.fromEntries([...display.bindings].filter(([a]) => this._service._grabbedAccelerators.get(a) ===
            this.sender).map(([a, b]) => [b.accelerator, [b.flags, this.knows(a)]]).sort());
    }
}

// what gnome-settings-daemon hears of its settings: in the memory run every write, at once; in the dconf run what dconf
// tells another process
let listener = null;
async function hearChanges(gsd) {
    if (!DCONF) {
        const id = gsd.settings.connect('changed', (s, key) => gsd.changed(key));
        return () => gsd.settings.disconnect(id);
    }
    if (!listener) {
        const dir = GLib.path_get_dirname(GLib.filename_from_uri(import.meta.url)[0]);
        const proc = Gio.Subprocess.new(['gjs', '-m', `${dir}/volume-keys-listen.js`], Gio.SubprocessFlags.STDOUT_PIPE);
        const input = new Gio.DataInputStream({base_stream: proc.get_stdout_pipe()});
        listener = {proc, gsd: null};
        await new Promise(ready => {
            const next = () => input.read_line_async(GLib.PRIORITY_DEFAULT, null, (s, res) => {
                const [line] = s.read_line_finish_utf8(res);
                if (line === null)
                    return;
                if (line === 'ready')
                    ready();
                else if (line.startsWith('changed '))
                    listener.gsd?.changed(line.slice(8));
                next();
            });
            next();
        });
    }
    listener.gsd = gsd;
    return () => (listener.gsd = null);
}

// --- a phone: mutter, the service, gnome-settings-daemon grabbing its keys first, the sink at @level

async function phone({level = 6, apply, report} = {}) {
    const display = new Display();
    globalThis.global = {display, stage: new Emitter()};
    Main.wm._allowedKeybindings = {};
    const service = new Service(display);
    Main.setShellDBusService(service);
    const server = new Server(level, {apply, report});
    state.control = mixer(server);
    const gsd = new Gsd(service);
    const unhear = await hearChanges(gsd);
    gsd.grabAll();
    while (gsd.busy)
        await idle();
    return {display, service, server, gsd, unhear};
}

// the extension enabled: the dialog and the chord, wired as extension.js wires them
function enable() {
    const dialog = new VolumeDialog();
    const chord = new ScreenshotChord();
    dialog.chord = chord;
    dialog.keysTaker = () => null;
    dialog.screenOff = () => false;
    return {dialog, destroy() {
        dialog.destroy();
        chord.destroy();
    }};
}

// a press and its release, @hold ms apart, then @after ms for the server
async function tap(p, keycode, {mask = 0, hold = 40, after = 60} = {}) {
    p.display.key(keycode, true, {mask});
    await wait(hold);
    p.display.key(keycode, false, {mask});
    await wait(after);
}

// what a press of each key did to the volume: [up's step, down's step]
async function steps(p, mask = 0) {
    const from = p.server.level;
    await tap(p, UP, {mask});
    const up = p.server.level - from;
    await tap(p, DOWN, {mask});
    return [up, p.server.level - from - up];
}

// gnome-settings-daemon told of its settings' changes (dconf's word passes through another process) and done with them
async function settled(p) {
    await wait(300);
    while (p.gsd.busy)
        await idle();
    await wait(50);
}

// both plain keys grabbed, each reporting its release, before anything else runs
const bothHeld = p => [p.display.grabbed(UP)?.flags ?? null, p.display.grabbed(DOWN)?.flags ?? null];

async function restarts() {
    const p = await phone();
    p.server.taken = [];
    state.control.playing = true;           // something playing: every press steps, the first one too
    let ext = enable();
    check('enabled after gnome-settings-daemon grabbed: up and down each step once', await steps(p), [1, -1]);
    ext.destroy();
    ext = enable();
    check('disabled and enabled again: both keys grabbed at once', bothHeld(p), [TRIGGER_RELEASE, TRIGGER_RELEASE]);
    check('... up and down each step once at once', await steps(p), [1, -1]);
    await settled(p);
    check('... and once gnome-settings-daemon grabbed its keys again', await steps(p), [1, -1]);
    check('... <Ctrl> and the keys too, through its grabs', await steps(p, CTRL), [1, -1]);
    ext.destroy();
    ext = enable();
    check('disabled and enabled a second time: both keys grabbed at once', bothHeld(p),
        [TRIGGER_RELEASE, TRIGGER_RELEASE]);
    check('... up and down each step once at once', await steps(p), [1, -1]);
    await settled(p);
    check('... and once gnome-settings-daemon grabbed its keys again', await steps(p), [1, -1]);
    check('... one grab of each plain key, reporting its release; no press went past the shell',
        [p.display.grabbed(UP)?.flags, p.display.grabbed(DOWN)?.flags, p.display.toApp, p.gsd.acted, p.gsd.unknown],
        [TRIGGER_RELEASE, TRIGGER_RELEASE, [], [], 0]);
    check('... no grab of gnome-settings-daemon\'s refused', p.gsd.grabFailed, []);
    // a key held down while gnome-settings-daemon grabs it again: its grab becomes gnome-settings-daemon's, and the
    // release still comes to it (a grab made then would never hear of it: mutter reports it to the grab that took the
    // press, and the app in front would get it)
    ext.destroy();
    ext = enable();
    const held = p.server.level;
    p.display.key(UP, true);
    await settled(p);
    const during = p.display.get_keybinding_action(UP, 0);
    p.display.key(UP, false);
    await wait(60);
    check('a key held while gnome-settings-daemon grabs the keys again: one step, its grab now its, the release heard',
        [p.server.level - held, p.service._grabbedAccelerators.get(during), p.display.grabbed(UP)?.flags,
            p.display.grabbed(UP)?.releasePending, p.display.toApp, p.gsd.acted],
        [1, p.gsd.sender, TRIGGER_RELEASE, false, [], []]);
    check('... and the next press its own grab\'s, a step', await steps(p), [1, -1]);
    // given up for good: its keys are its own again, as it grabs them, and their presses its own
    ext.destroy();
    await settled(p);
    const all = Object.fromEntries(Object.values(GSD_STATIC).flat().map(a => [a, [0, true]]).sort());
    check('disabled: every volume key gnome-settings-daemon\'s own again, as it grabs them, known to it',
        p.gsd.grabs(p.display), all);
    const level = p.server.level;
    await tap(p, UP);
    await tap(p, DOWN);
    await idle();
    check('... a press of each its own, the volume left to it', [p.gsd.acted, p.gsd.unknown, p.server.level],
        [['volume-up', 'volume-down'], 0, level]);
    check('... its settings as they were', Object.keys(GSD_STATIC).map(k => p.gsd.settings.get_user_value(k)),
        Object.keys(GSD_STATIC).map(() => null));
    p.unhear();

    // no settings to tell gnome-settings-daemon by: a grab of its taken over here is made once more as it made it
    const r = await phone();
    new VolumeGrabs(r.service, null).destroy();
    const up = r.display.get_keybinding_action(UP, 0);
    check('no settings to tell it by: volume up grabbed once more for its client and modes, no release asked',
        [r.display.grabbed(UP)?.flags, r.service._grabbedAccelerators.get(up),
            Main.wm._allowedKeybindings[`external-grab-${up}`]], [0, r.gsd.sender, ~0]);
    r.unhear();

    // a key the user bound to the volume as well: kept, and grabbed again with the rest
    const q = await phone();
    q.gsd.settings.set_strv('volume-up', ['XF86AudioPlay']);
    q.gsd.grabAll();
    await settled(q);
    state.control.playing = true;
    ext = enable();
    ext.destroy();
    await settled(q);
    check('a binding of the user\'s: still set, grabbed again by gnome-settings-daemon with the rest',
        [q.gsd.settings.get_strv('volume-up'), q.gsd.grabs(q.display)['XF86AudioPlay']], [['XF86AudioPlay'], [0, true]]);
    q.gsd.settings.reset('volume-up');
    await settled(q);
    q.unhear();
}

async function quickPresses() {
    // the server takes a step 120 ms after it is pushed and says so 120 ms after that
    const p = await phone({level: 6, apply: 120, report: 120});
    const ext = enable();
    p.server.taken = [];
    // nothing playing: the first press, the panel gone, only shows it
    await tap(p, UP, {hold: 30, after: 70});
    for (const key of [UP, UP, UP, DOWN])
        await tap(p, key, {hold: 30, after: 70});
    await wait(400);
    check('quick presses, the server late: shown, then up, up, up, down a step each', p.server.taken, [7, 8, 9, 8]);
    for (const key of [DOWN, DOWN, UP, DOWN, UP, UP])
        await tap(p, key, {hold: 30, after: 70});
    await wait(400);
    check('... down, down, up, down, up, up', p.server.taken.slice(4), [7, 6, 7, 6, 7, 8]);
    check('... the slider where the volume is, at rest', [ext.dialog._slider.value * LEVELS, ext.dialog._level], [8, 8]);
    // the panel sliding out after its 3 s: a press steps as when it is up
    while (ext.dialog._shown)
        await wait(10);
    let from = p.server.level;
    await tap(p, UP, {hold: 30, after: 400});
    check('a press while the panel slides out: a step', p.server.level - from, 1);
    // the panel gone: the press only shows it again
    while (ext.dialog._shown || ext.dialog._f > 0)
        await wait(10);
    from = p.server.level;
    await tap(p, UP, {hold: 30, after: 400});
    check('a press with the panel gone, nothing playing: it only shows', p.server.level - from, 0);

    // a release that never comes, and the shell stalled 1.5 s between a press and its release: the next presses step
    from = p.server.level;
    p.display.key(DOWN, true);
    await wait(900);
    await tap(p, DOWN, {after: 400});
    p.display.key(UP, true);
    const until = GLib.get_monotonic_time() + 1500 * 1000 * SLOW;
    while (GLib.get_monotonic_time() < until)
        ;
    p.display.key(UP, false);
    await wait(400);
    await tap(p, UP, {after: 400});
    check('a release missed, then a stall before a release: every press stepped',
        p.server.taken.slice(-4).map(l => l - from), [-1, -2, -1, 0]);

    // off at the ear in a call (power.js cover): each press steps, the panel stays down, no chord waits
    while (ext.dialog._shown || ext.dialog._f > 0)
        await wait(10);
    ext.dialog.screenCovered = () => true;
    from = p.server.level;
    for (const key of [UP, UP, DOWN])
        await tap(p, key, {hold: 30, after: 200});
    await wait(300);
    check('covered at the ear: up, up, down a step each, the panel never up',
        [p.server.level - from, ext.dialog._shown, ext.dialog._f], [1, false, 0]);
    ext.dialog.screenCovered = () => false;
    ext.destroy();
    p.unhear();
}

async function main() {
    await restarts();
    if (!DCONF)
        await quickPresses();
    for (const timeline of [...state.frames])
        timeline.stop();
    listener?.proc.force_exit();
}

const loop = new GLib.MainLoop(null, false);
main().catch(e => {
    failed++;
    logError(e, 'volume-keys');
}).finally(() => loop.quit());
loop.run();
print(failed ? `${failed} failed` : 'all passed');
System.exit(failed ? 1 : 0);
