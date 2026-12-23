// The shell's two small sounds, as Android plays them: a click under each key of the on-screen keyboard, and the sound
// theme's volume sound at each step of the volume.
//
// On or off. Both are on where the device has no vibration motor (a tablet: its keys cannot tick, so they click) and
// off where it has one (a phone keeps its haptics: keyhaptics.js, haptics.js). A key's default in a schema cannot
// depend on the device, so vibeos.Shell's keyboard-sounds and volume-change-sound are read by their user value: until
// the user sets one (get_user_value is null) it is the device's default, and once set it is the user's. Settings reads
// them the same way and shows the effective value (apps/settings/src/ns-sound.c).
//
// Silent, always: in feedbackd's Vibrate and Mute modes, during a call (the Phone's service or ModemManager says one
// is ringing, dialling or up), and while the stream they would play on is muted or at zero. Nothing here sets a volume
// or moves a stream to be heard.
//
// Held ready, never waited for (readysound.js ReadySound: a GStreamer stream made, linked and paused on its first sample,
// all of it in GStreamer's own threads): a few clicks while the keyboard is up, two volume sounds while the screen is
// on. A key or a volume step starts one that is ready, which plays in the output's next cycle, and the next is made
// from an idle (ReadyPool); with none ready that sound is left out, never played late. Until 2026-12-22 they were
// libcanberra's (GSound), whose play does not return until the sound server has made and linked the sound's stream: on
// the Mi Pad 5 with a game running, the shell's main loop stood still 257 ms for each volume step, and the game and
// the volume panel with it (no frame, no frame callback), so that a volume key pressed again and again held the whole
// screen still for seconds; and each tap of the keyboard waited for the server too. The volume sound is the
// freedesktop sound theme's (themeSound), as before, for the sink whose volume changed (its stream's target.object);
// the click follows the default output.
//
// What the main loop still waits for: the pulse server's connection, which pulsesink makes on the calling thread, once,
// from an idle after the start, held from then on while either sound is switched on (as the lock sounds hold theirs,
// locksound.js), so that no stream made later waits for it; and as a sound that played is let go, pulsesink's cork and
// flush, which the pulse server answers at once, making nothing (ReadySound's log says how long they took). Without
// GStreamer the sounds go to the compositor's sound player (Meta.SoundPlayer: libcanberra in a thread of its own), as
// the notifications' sounds do: later, never in the shell's way.
//
// While the keyboard is shown, with its clicks on and the screen on, a stream of silence is held open to the default
// output (ClickStream: pw-cat playing silence, at 256 frames), as the Phone's keypad holds its tone stream while it is
// open. Without it the output is suspended 5 s after the last sound (WirePlumber's suspend-timeout), so the first key
// after every pause waited for the sound card to start again, and the audio graph ran at its default quantum; with it
// the output keeps running and the graph runs in 5 ms cycles while the keys are up, and a click's own stream starts in
// one of them. It goes at once when the keyboard hides or the screen goes off: nothing is held then, and the output is
// free to suspend and the device to sleep. tests/key-click-latency.js measures it.
//
// A flag file, $XDG_RUNTIME_DIR/vibeos-sound-log (or VIBEOS_SOUND_LOG=1 in the shell's environment), logs each tap and
// volume sound with the monotonic clock (see README in the sounds directory).
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';

import {FlagFile} from './flagfile.js';
import {PulseConnection, ReadySound, loadGst} from './readysound.js';

export const SCHEMA = 'vibeos.Shell';
export const KEYBOARD_KEY = 'keyboard-sounds';
export const VOLUME_KEY = 'volume-change-sound';
export const THROTTLE_MS = 100;

const FEEDBACKD_SCHEMA = 'org.sigxcpu.feedbackd';
const DIR = GLib.path_get_dirname(GLib.filename_from_uri(import.meta.url)[0]);
export const KEY_SAMPLE = GLib.build_filenamev([DIR, 'sounds', 'key-tap.oga']);
export const VOLUME_EVENT = 'audio-volume-change';

// ---- is there a vibration motor -------------------------------------------------------------------------------------

function readText(path) {
    try {
        const [ok, bytes] = GLib.file_get_contents(path);
        return ok ? new TextDecoder().decode(bytes) : null;
    } catch (e) {
        return null;
    }
}

function listDir(path) {
    const names = [];
    try {
        const enumerator = Gio.File.new_for_path(path).enumerate_children('standard::name', Gio.FileQueryInfoFlags.NONE,
            null);
        for (let info = enumerator.next_file(null); info; info = enumerator.next_file(null))
            names.push(info.get_name());
        enumerator.close(null);
    } catch (e) {
        // no such directory
    }
    return names;
}

// hexadecimal words: anything but zeros and spaces is a bit set
const anyBit = text => text !== null && /[1-9a-fA-F]/.test(text);

// The motor, by any of three signs (apps/settings/src/ns-motor.c is the same rule):
//  - an input event node that plays force feedback (its "ff" capability is not zero), which feedbackd's rules drive as a
//    vibra, and is not a game controller (rumble with absolute axes, which comes and goes);
//  - an LED named for a vibrator (some phones drive the motor as the LED "vibrator");
//  - an input node feedbackd's rules tagged FEEDBACKD_TYPE=vibra in udev's database.
export function hasMotor({input = '/sys/class/input', leds = '/sys/class/leds', udev = '/run/udev/data'} = {}) {
    for (const name of listDir(input)) {
        if (!name.startsWith('event'))
            continue;
        const caps = `${input}/${name}/device/capabilities`;
        if (anyBit(readText(`${caps}/ff`)) && !anyBit(readText(`${caps}/abs`)))
            return true;
    }
    if (listDir(leds).some(name => name.toLowerCase().includes('vibrator')))
        return true;
    for (const name of listDir(udev)) {
        if (!name.startsWith('c13:'))
            continue;
        const text = readText(`${udev}/${name}`);
        if (text !== null && `\n${text}`.includes('\nE:FEEDBACKD_TYPE=vibra\n'))
            return true;
    }
    return false;
}

// whether @key is on: the user's value when there is one, else the device's default (on without a motor)
export function enabled(settings, key, motor) {
    const user = settings?.get_user_value(key) ?? null;
    return user ? user.get_boolean() : !motor;
}

// ---- when they are silent ---------------------------------------------------------------------------------------------

// ModemManager's MMCallState: dialling, ringing out, ringing in, active, held and waiting are a call; unknown and
// terminated are not
const MM_CALL_STATES = [1, 2, 3, 4, 5, 6];

// the Phone's CallState (apps/dialer/src/call-types.h): connecting up to on hold are a call, disconnecting and
// disconnected are not
const DIALER_LAST_LIVE_STATE = 5;

export const callUp = {
    modemManager: states => states.some(state => MM_CALL_STATES.includes(state)),
    dialer: states => states.some(state => state <= DIALER_LAST_LIVE_STATE),
};

// why a sound is not played, or null. @profile feedbackd's, @inCall, @streams the streams it would play on (a sink, the
// event stream when there is one), each with is_muted and volume
export function silence({profile, inCall, streams}) {
    if (profile === 'quiet' || profile === 'silent')
        return `profile ${profile}`;
    if (inCall)
        return 'call';
    for (const stream of streams) {
        if (!stream)
            return 'no stream';
        if (stream.is_muted)
            return 'muted';
        if (stream.volume === 0)
            return 'volume 0';
    }
    return null;
}

// Whether a Backspace has nothing to delete, from the input method's surrounding text ([text, cursor, anchor], as
// Main.inputMethod.getSurroundingText() gives it, the cursor and the anchor in characters): the cursor at the start
// with nothing selected. Its click is then left out, and the app's own "nowhere to go" bell is the one sound (owner,
// 2026-11-30). False wherever the field does not tell its text (no text, no cursor): such a Backspace clicks as before.
export function nothingToDelete([text, cursor, anchor] = []) {
    return typeof text === 'string' && cursor === 0 && (anchor ?? cursor) === cursor;
}

// at most one in @ms: a call counts when none was let through in the last @ms (a leading edge, so the first step of a
// drag is heard at once and the rest at the interval)
export class Throttle {
    constructor(ms = THROTTLE_MS, clock = () => GLib.get_monotonic_time() / 1000) {
        this._ms = ms;
        this._clock = clock;
        this._last = -Infinity;
    }

    allow() {
        const now = this._clock();
        if (now - this._last < this._ms)
            return false;
        this._last = now;
        return true;
    }
}

// ---- calls ------------------------------------------------------------------------------------------------------------

const MM_NAME = 'org.freedesktop.ModemManager1';
const MM_CALL = 'org.freedesktop.ModemManager1.Call';
const DIALER_NAME = 'vibeos.Dialer.Calls';
const DIALER_PATH = '/vibeos/Dialer/Calls';

// Whether a call is on, from the Phone's service (vibeos.Dialer.Calls, on the session bus: its Calls property) and from
// ModemManager itself (every Call object's State, on the system bus: for a call the Phone's service does not handle,
// or while it is not running). Neither is started by this.
export class CallWatch {
    constructor({session = Gio.DBus.session, system = Gio.DBus.system} = {}) {
        this._cancellable = new Gio.Cancellable();
        this._dialer = false;
        this._modem = false;
        this._proxy = null;
        this._manager = null;
        this._watchDialer(session);
        this._watchModem(system);
    }

    get busy() {
        return this._dialer || this._modem;
    }

    _watchDialer(bus) {
        if (!bus)
            return;
        Gio.DBusProxy.new(bus, Gio.DBusProxyFlags.DO_NOT_AUTO_START, null, DIALER_NAME, DIALER_PATH, DIALER_NAME,
            this._cancellable, (_o, res) => {
                try {
                    this._proxy = Gio.DBusProxy.new_finish(res);
                } catch (e) {
                    return;
                }
                this._proxy.connect('g-properties-changed', () => this._readDialer());
                this._readDialer();
            });
    }

    _readDialer() {
        const calls = this._proxy?.get_cached_property('Calls');
        const states = [];
        for (let i = 0; calls && i < calls.n_children(); i++) {
            const state = calls.get_child_value(i).lookup_value('state', null);
            if (state)
                states.push(state.get_uint32());
        }
        this._dialer = callUp.dialer(states);
    }

    _watchModem(bus) {
        if (!bus)
            return;
        Gio.DBusObjectManagerClient.new(bus, Gio.DBusObjectManagerClientFlags.DO_NOT_AUTO_START, MM_NAME,
            '/org/freedesktop/ModemManager1', null, this._cancellable, (_o, res) => {
                try {
                    this._manager = Gio.DBusObjectManagerClient.new_finish(res);
                } catch (e) {
                    return;
                }
                this._manager.connect('object-added', () => this._readModem());
                this._manager.connect('object-removed', () => this._readModem());
                this._manager.connect('interface-added', () => this._readModem());
                this._manager.connect('interface-removed', () => this._readModem());
                this._manager.connect('interface-proxy-properties-changed', () => this._readModem());
                // the manager's owner coming or going: every cached value changes
                this._manager.connect('notify::name-owner', () => this._readModem());
                this._readModem();
            });
    }

    _readModem() {
        const states = [];
        for (const object of this._manager?.get_objects() ?? []) {
            const state = object.get_interface(MM_CALL)?.get_cached_property('State');
            if (state)
                states.push(state.get_int32());
        }
        this._modem = callUp.modemManager(states);
    }

    destroy() {
        this._cancellable.cancel();
        this._proxy = null;
        this._manager = null;
    }
}

// ---- playing ----------------------------------------------------------------------------------------------------------

// how many of each are held ready: a click for each of a few quick taps (one took 30-40 ms to make on the desk, more on
// a busy tablet), two volume sounds for a key's steps at the throttle's pace
export const CLICKS_HELD = 3;
export const VOLUME_HELD = 2;
// the pulse server's connection, tried again this often, this many times, while it is not there (pipewire-pulse not
// up yet at the start)
const CONNECT_RETRY_MS = 5000;
const CONNECT_TRIES = 6;

// the click's stream: its event id, as libcanberra's was
export const CLICK_PROPS = Object.freeze({'event.id': 'vibeos-key-tap', 'media.role': 'event', 'media.name': 'Key tap'});

// the volume sound's stream, for the sink @target (a node name)
export function volumeProps(target) {
    return {'event.id': VOLUME_EVENT, 'media.role': 'event', 'media.name': 'Volume changed', 'target.object': target};
}

// The freedesktop sound theme's @name, as libcanberra finds it: the first data directory with its stereo file, or with
// a <name>.disabled there (chargesound.js's way of saying none), which is null; null where none has it
export function themeSound(name, dirs = [GLib.get_user_data_dir(), ...GLib.get_system_data_dirs()]) {
    for (const dir of dirs) {
        const base = GLib.build_filenamev([dir, 'sounds', 'freedesktop', 'stereo', name]);
        if (GLib.file_test(`${base}.disabled`, GLib.FileTest.EXISTS))
            return null;
        for (const ext of ['oga', 'ogg', 'wav']) {
            if (GLib.file_test(`${base}.${ext}`, GLib.FileTest.IS_REGULAR))
                return `${base}.${ext}`;
        }
    }
    return null;
}

// the compositor's sound player, for a sound that cannot be held ready (no GStreamer, no file): libcanberra in a
// thread of its own, which never holds up the shell's main loop. @file a file, or @name the sound theme's
export function compositorPlay({file = null, name = null, description = ''}) {
    const player = globalThis.global?.display?.get_sound_player?.();
    if (!player)
        return;
    if (file)
        player.play_from_file(Gio.File.new_for_path(file), description, null);
    else
        player.play_from_theme(name, description, null);
}

// Up to @size of one sound held ready, made with the same stream properties: play() starts one that is ready and makes
// the next from an idle. With none ready it is left out (false): a sound server slow to make streams makes the shell's
// sounds fewer, never the shell slower, and never plays one late.
export class ReadyPool {
    // @make(props) => a ReadySound ({ready, over, play(done), stop()}), or null when none can be made now
    constructor({make, size}) {
        this._make = make;
        this._size = size;
        this._props = null;
        this._key = null;
        this._held = [];
        this._playing = new Set();
        this._fillId = 0;
    }

    // the stream properties of what it holds, or null: nothing
    get props() {
        return this._props;
    }

    // how many are ready to start now
    get ready() {
        return this._held.filter(sound => sound.ready).length;
    }

    // Holds sounds with @props (an object of stream properties), or none (null). Those held with other properties are
    // let go at once (one playing plays to its end); the new ones are made from an idle, one at a time.
    hold(props) {
        const key = props ? JSON.stringify(props) : null;
        if (key !== this._key) {
            this._key = key;
            this._props = props;
            this._letGo();
        }
        this._fill();
    }

    // Starts one that is ready: true; false when none is. @done(error) once it has played, as ReadySound's play()
    play(done = null) {
        const sound = this._held.find(s => s.ready);
        if (!sound) {
            this._fill();
            return false;
        }
        this._held.splice(this._held.indexOf(sound), 1);
        this._playing.add(sound);
        const started = sound.play(error => {
            this._playing.delete(sound);
            done?.(error);
        });
        if (!started)
            this._playing.delete(sound);
        this._fill();
        return started;
    }

    _fill() {
        this._held = this._held.filter(sound => !sound.over);
        if (this._fillId || !this._props || this._held.length >= this._size)
            return;
        this._fillId = GLib.idle_add(GLib.PRIORITY_DEFAULT_IDLE, () => {
            this._fillId = 0;
            this._held = this._held.filter(sound => !sound.over);
            if (!this._props || this._held.length >= this._size)
                return GLib.SOURCE_REMOVE;
            const sound = this._make(this._props);
            // none can be made now (no file, no server): tried again at the next hold() or play(), not in a loop
            if (!sound || sound.over)
                return GLib.SOURCE_REMOVE;
            this._held.push(sound);
            this._fill();
            return GLib.SOURCE_REMOVE;
        });
    }

    _letGo() {
        if (this._fillId)
            GLib.source_remove(this._fillId);
        this._fillId = 0;
        const held = this._held;
        this._held = [];
        for (const sound of held)
            sound.stop();
    }

    // lets go of all, and stops those playing
    destroy() {
        this._props = null;
        this._key = null;
        this._letGo();
        for (const sound of [...this._playing])
            sound.stop();
        this._playing.clear();
    }
}

// ---- the keyboard's stream --------------------------------------------------------------------------------------------

// frames per cycle the held stream asks the graph for (5.3 ms at 48 kHz): Android's fast mixer works in about as much
export const CLICK_STREAM_LATENCY = 256;

// pw-cat playing silence (read from /dev/zero, so it never ends) as an event stream on the default output. setpriv
// ends it with the shell (the parent's death signal), so a shell that crashes holds nothing.
export const CLICK_STREAM_ARGV = ['setpriv', '--pdeathsig', 'TERM', '--', 'pw-cat', '--playback', '--raw',
    '--format', 's16', '--rate', '48000', '--channels', '1', '--latency', String(CLICK_STREAM_LATENCY),
    '--media-role', 'Event', '--properties',
    '{ node.name = vibeos-keyboard media.name = "Keyboard" application.name = "VibeOS" node.description = "Keyboard" }',
    '-'];

function spawnSilence(argv) {
    const launcher = new Gio.SubprocessLauncher({flags: Gio.SubprocessFlags.STDOUT_SILENCE |
        Gio.SubprocessFlags.STDERR_SILENCE});
    launcher.set_stdin_file_path('/dev/zero');
    return launcher.spawnv(argv);
}

// The stream of silence held while the keyboard is up: hold(true) starts it once, hold(false) ends it at once (SIGTERM
// to the one process it started). @spawn(argv) returns a Gio.Subprocess-like object ({send_signal, wait_async,
// get_identifier}), for the tests.
export class ClickStream {
    constructor({spawn = spawnSilence, argv = CLICK_STREAM_ARGV, log = () => {}} = {}) {
        this._spawn = spawn;
        this._argv = argv;
        this._log = log;
        this._process = null;
        this._failed = false;
    }

    get held() {
        return this._process !== null;
    }

    hold(on) {
        if (on && !this._process && !this._failed) {
            try {
                const process = this._spawn(this._argv);
                this._process = process;
                this._log(`stream held pid=${process.get_identifier?.() ?? '?'}`);
                // it ended on its own (no pw-cat, no sound server): let go, and try again at the next show
                process.wait_async?.(null, () => {
                    if (this._process === process) {
                        this._process = null;
                        this._log('stream ended');
                    }
                });
            } catch (e) {
                // pw-cat or setpriv not installed: the clicks play as before, without it
                this._failed = true;
                console.warn(`vibeos: no keyboard stream: ${e.message}`);
            }
        } else if (!on && this._process) {
            const process = this._process;
            this._process = null;
            process.send_signal(15);
            this._log(`stream let go pid=${process.get_identifier?.() ?? '?'}`);
        }
    }

    destroy() {
        this.hold(false);
    }
}

// ---- the two sounds ---------------------------------------------------------------------------------------------------

export class Sounds {
    // everything but the default one can be replaced, for the tests: @settings vibeos.Shell's, @feedbackd feedbackd's,
    // @motor whether there is a vibration motor, @calls {busy}, @mixer {get_default_sink(), get_event_sink_input()},
    // @clock the throttle's milliseconds, @log a function that takes a line, @stream a ClickStream; @maker
    // {connect() => {ok, destroy()}, make(file, props, log) => a ReadySound}, else GStreamer's once it has loaded, or
    // false: none (the sounds go to @fallback); @fallback ({file, name, description}) => void, the compositor's player;
    // @volumeFile the volume sound's file (null: none, it goes to @fallback); @retryMs the connection's retry
    constructor({settings, feedbackd, motor, calls, mixer, clock, log, stream, maker, fallback, volumeFile, retryMs} = {}) {
        const source = Gio.SettingsSchemaSource.get_default();
        const lookup = id => source?.lookup(id, true) ? new Gio.Settings({schema_id: id}) : null;
        this._settings = settings === undefined ? lookup(SCHEMA) : settings;
        this._feedbackd = feedbackd === undefined ? lookup(FEEDBACKD_SCHEMA) : feedbackd;
        this._motor = motor ?? hasMotor();
        this._calls = calls ?? new CallWatch();
        this._throttle = new Throttle(THROTTLE_MS, clock);
        this._flag = log ? null : new FlagFile('vibeos-sound-log');
        this._log = log ?? (line => {
            if (this._flag.on || GLib.getenv('VIBEOS_SOUND_LOG'))
                console.log(`vibeos-sound: ${line}`);
        });
        this._now = clock ? () => Math.round(clock() * 1000) : () => GLib.get_monotonic_time();
        this._stream = stream ?? new ClickStream({log: line => this._log(line)});
        this._maker = maker || null;
        this._noMaker = maker === false;
        this._loading = false;
        this._fallback = fallback ?? compositorPlay;
        this._volumeFile = volumeFile === undefined ? themeSound(VOLUME_EVENT) : volumeFile;
        this._retryMs = retryMs ?? CONNECT_RETRY_MS;
        this._connection = null;        // the pulse server's, held while either sound is switched on
        this._connectId = 0;
        this._connectTries = 0;
        this._clicks = new ReadyPool({make: props => this._make('tap', KEY_SAMPLE, props), size: CLICKS_HELD});
        this._volumes = new ReadyPool({make: props => this._make('volume', this._volumeFile, props), size: VOLUME_HELD});
        this._shown = false;            // the keyboard, with the screen on
        this._screenOn = true;
        this._target = null;            // the sink of the last volume step, when it is not the default one
        this._mixer = null;
        this._mixerIds = [];
        this._started = false;
        this._destroyed = false;
        // either switch turned
        this._settingsIds = [KEYBOARD_KEY, VOLUME_KEY].map(key =>
            this._settings?.connect?.(`changed::${key}`, () => this._sync()) ?? 0);
        // nothing is loaded, connected or made in the extension's enable(): from an idle once the session is up
        this._startId = GLib.idle_add(GLib.PRIORITY_LOW, () => {
            this._startId = 0;
            this._started = true;
            this._sync();
            return GLib.SOURCE_REMOVE;
        });
        if (mixer)
            this.setMixer(mixer);
    }

    // @mixer: the shell's Gvc.MixerControl (the default sink, the event stream); the volume sound is held for its
    // default sink, made again when that moves
    setMixer(mixer) {
        for (const id of this._mixerIds)
            this._mixer.disconnect(id);
        this._mixerIds = [];
        this._mixer = mixer;
        if (mixer?.connect) {
            this._mixerIds = ['default-sink-changed', 'state-changed'].map(signal => mixer.connect(signal, () => {
                this._target = null;
                this._sync();
            }));
        }
        this._sync();
    }

    get motor() {
        return this._motor;
    }

    // for the lock screen's sounds (locksound.js): whether a call is on, and the streams a sound would play on (the
    // default sink, and the event stream when there is one), as the click's silence goes by them
    get inCall() {
        return this._calls.busy;
    }

    streams() {
        return this._streams(this._mixer?.get_default_sink?.() ?? null);
    }

    // how many are ready now, for the tests and the log
    get held() {
        return {clicks: this._clicks.ready, volume: this._volumes.ready};
    }

    isEnabled(key) {
        return enabled(this._settings, key, this._motor);
    }

    // The keyboard is up and the screen on (@shown), or not: the keyboard's stream and its clicks are held while it is
    // and its clicks are on (extension.js calls this on the keyboard's visibility-changed and the power's
    // state-changed)
    keyboardShown(shown) {
        this._shown = shown;
        this._sync();
    }

    // The screen is on (@on), or off: the volume sounds are held while it is on, let go while it is off (the
    // connection stays, so that making them again as it comes on waits for no server). extension.js, with the above.
    screenOn(on) {
        this._screenOn = on;
        this._sync();
    }

    // what is held, from the switches, the keyboard and the screen; GStreamer and the connection first, from idles
    _sync() {
        const clicks = !this._destroyed && this.isEnabled(KEYBOARD_KEY);
        const volume = !this._destroyed && this.isEnabled(VOLUME_KEY);
        this._stream.hold(this._shown && clicks);
        if (this._destroyed || !this._started)
            return;
        if (!clicks && !volume) {
            this._clicks.hold(null);
            this._volumes.hold(null);
            this._disconnect();
            return;
        }
        if (this._noMaker)
            return;
        if (!this._maker) {
            this._loadMaker();
            return;
        }
        if (!this._connection?.ok) {
            this._scheduleConnect();
            return;
        }
        this._clicks.hold(clicks && this._shown ? CLICK_PROPS : null);
        const target = this._volumeTarget();
        this._volumes.hold(volume && this._screenOn && this._volumeFile && target ? volumeProps(target) : null);
    }

    _volumeTarget() {
        return this._target ?? this._mixer?.get_default_sink?.()?.name ?? null;
    }

    // GStreamer, loaded once either sound is switched on, after the start: a phone with both off never loads it
    _loadMaker() {
        if (this._maker || this._noMaker || this._loading)
            return;
        this._loading = true;
        loadGst().then(Gst => {
            this._loading = false;
            if (this._destroyed)
                return;
            if (!Gst) {
                this._noMaker = true;
                return;
            }
            this._maker = {
                connect: () => new PulseConnection(Gst),
                make: (file, props, log) => new ReadySound(Gst, file, {props, log}),
            };
            this._sync();
        });
    }

    // the connection from an idle, never from a key, a step or the keyboard's showing; again later while it fails
    _scheduleConnect() {
        if (this._connectId)
            return;
        const run = () => {
            this._connectId = 0;
            if (this._connect()) {
                this._connectTries = 0;
                this._sync();
            } else if (++this._connectTries < CONNECT_TRIES) {
                this._connectId = GLib.timeout_add(GLib.PRIORITY_LOW, this._retryMs, run);
            }
            return GLib.SOURCE_REMOVE;
        };
        this._connectId = GLib.idle_add(GLib.PRIORITY_LOW, run);
    }

    _connect() {
        if (this._connection?.ok)
            return true;
        this._connection?.destroy();
        try {
            this._connection = this._maker.connect();
        } catch (e) {
            this._connection = null;
            console.warn(`vibeos: the sounds' connection: ${e.message}`);
        }
        if (!this._connection?.ok)
            this._log('no connection to the pulse server');
        return !!this._connection?.ok;
    }

    _disconnect() {
        if (this._connectId)
            GLib.source_remove(this._connectId);
        this._connectId = 0;
        this._connection?.destroy();
        this._connection = null;
    }

    _make(what, file, props) {
        if (!file || !this._maker)
            return null;
        try {
            return this._maker.make(file, props, line => this._log(`${what} ${line}`));
        } catch (e) {
            console.warn(`vibeos: the ${what} sound: ${e.message}`);
            return null;
        }
    }

    // @pool's sound: one held ready, started; without GStreamer, or for a sound with no file to hold, the compositor's
    // player (@what). What became of it, for the log
    _start(pool, what, done) {
        if (this._noMaker || !what.held) {
            this._fallback(what);
            return 'sent to the compositor\'s player';
        }
        if (pool.play(done))
            return 'started';
        return pool.props ? 'left out (none ready yet)' : 'left out (none held)';
    }

    _streams(sink) {
        const streams = [sink];
        const event = this._mixer?.get_event_sink_input?.() ?? null;
        if (event)
            streams.push(event);
        return streams;
    }

    _silence(sink) {
        return silence({
            profile: this._feedbackd?.get_string('profile') ?? 'full',
            inCall: this._calls.busy,
            streams: this._streams(sink),
        });
    }

    // a key of the keyboard went down; @deleting, for a Backspace, the field's surrounding text ([text, cursor,
    // anchor])
    keyTap(deleting = null) {
        if (this._destroyed || !this.isEnabled(KEYBOARD_KEY))
            return;
        const t0 = this._now();
        if (deleting && nothingToDelete(deleting)) {
            this._log(`tap t=${t0} silent (nothing to delete)`);
            return;
        }
        const sink = this._mixer?.get_default_sink?.() ?? null;
        const reason = this._silence(sink);
        if (reason) {
            this._log(`tap t=${t0} silent (${reason})`);
            return;
        }
        const how = this._start(this._clicks, {file: KEY_SAMPLE, description: 'Key tap', held: true}, error => {
            this._log(`tap t=${t0} done t=${this._now()} (${this._now() - t0} us)${error ? ` error ${error.message}` : ''}`);
        });
        this._log(`tap t=${t0} ${how} t=${this._now()} (${this._now() - t0} us)`);
    }

    // the volume of @stream (a sink) was just changed by a step of a key or the slider
    volumeChanged(stream) {
        if (this._destroyed || !this.isEnabled(VOLUME_KEY))
            return;
        const t0 = this._now();
        if (!stream) {
            this._log(`volume t=${t0} no stream`);
            return;
        }
        const reason = this._silence(stream);
        if (reason) {
            this._log(`volume t=${t0} silent (${reason})`);
            return;
        }
        if (!this._throttle.allow()) {
            this._log(`volume t=${t0} throttled`);
            return;
        }
        // a sink that is not the one held for: its own from now on (this step's is left out)
        if (stream.name !== this._volumeTarget()) {
            this._target = stream.name;
            this._sync();
        }
        const how = this._start(this._volumes,
            {name: VOLUME_EVENT, description: 'Volume changed', held: !!this._volumeFile}, error => {
                this._log(`volume t=${t0} done t=${this._now()}${error ? ` error ${error.message}` : ''}`);
            });
        this._log(`volume t=${t0} ${how} sink=${stream.name} t=${this._now()} (${this._now() - t0} us)`);
    }

    destroy() {
        this._destroyed = true;
        this._stream.destroy();
        for (const id of this._settingsIds) {
            if (id)
                this._settings.disconnect(id);
        }
        this._settingsIds = [];
        for (const id of this._mixerIds)
            this._mixer.disconnect(id);
        this._mixerIds = [];
        if (this._startId)
            GLib.source_remove(this._startId);
        this._startId = 0;
        this._clicks.destroy();
        this._volumes.destroy();
        this._disconnect();
        this._calls.destroy?.();
        this._flag?.destroy();
    }
}

let shared = null;

// the shell's one, made at the first use
export function sounds() {
    shared ??= new Sounds();
    return shared;
}

export function destroySounds() {
    shared?.destroy();
    shared = null;
}
