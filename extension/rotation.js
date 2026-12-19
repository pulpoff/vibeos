// A phone turns its apps, not itself: the lock screen is portrait and so is the home screen (a launcher's "Allow home
// screen rotation" is off by default on a phone). A tablet turns everything: the lock screen, home and the drawer
// follow the sensor as its apps do (Launcher3 rotates its home screen on a tablet whatever its setting says), and
// "portrait" and "landscape" are its panel's natural shape or the other one, whichever that is (the Galaxy Tab S5e's
// panel is landscape at rotation 0). With GNOME's orientation lock
// (Android's auto-rotate) off, the panel follows the phone only while an app is in front; locked, at home or in the app
// drawer it is upright, and an app going away turns it back. An app opens the way the panel is now and turns when the
// phone is turned after that: the sensor's last reading may be older than the hold (the phone lay flat, or was
// turned while it was held), and applied as the app opened it turned an app started upright sideways (2026-11-17).
// An app can also have an orientation of its own, as an
// Android app's manifest gives it: X-Phone-Orientation=landscape in its desktop file (a game) keeps the panel sideways
// while it is in front, however the phone is held, or lies on the table; X-Phone-Orientation=portrait keeps it
// upright (an app laid out for portrait only). A window can ask the same for itself, at any time, with its toplevel
// tag (xdg-toplevel-tag-v1): "vibeos-orientation:landscape" or "vibeos-orientation:portrait", read before the desktop
// file and followed as it changes. Android apps' composer sets it on an Android app's window when the app asks Android
// for an orientation (YouTube's full-screen button), which nothing else tells the shell. As Android ends an app's
// request when the phone is turned, a tag holds the panel only until the next turn of the phone (its accelerometer's
// reading changes; the rule reads it itself, since mutter's tracking is held meanwhile): then the panel turns the way
// the phone is held and follows it, and that tag is spent until the window sets one again (the composer clears it
// once the panel has turned against it). The accelerometer is claimed for that only while the tagged window is in
// front with the screen on and unlocked: never for a window behind, a locked or dark phone, or a tag that has ended.
// The shell says it follows the tags (vibeos.Shell's OrientationTags, ORIENTATION_TAGS), and Android apps tag only a
// shell that does. It follows them only on a mutter that is safe from them: one whose list of VibeOS's patches, beside
// the libmutter the shell runs on, has 0007 (MUTTER_PATCHES). Mutter's orientation manager turns the panel with the
// accelerometer;
// while the panel is to stay upright or sideways its tracking is held and the panel set with a temporary monitor
// config, as mutter applies the sensor's own. The shell's UI is laid out for an upright panel too, so a shell started
// sideways turns before it is built (whenUpright). Docked (another monitor on) nothing is turned.
//
// Holding the tracking needs meta_orientation_manager_inhibit_tracking(), which a stock mutter has in its typelib but
// does not export (VibeOS's mutter patch 0004 does). GJS calling it there does not throw: it aborts the shell (an
// assertion in its function invoker), so the symbol is looked up first. Without it the panel is held with GNOME's
// orientation lock
// instead: set while held, and given back as the user had it when let go. The user's own setting is kept in a file
// meanwhile, so a shell that dies holding the lock gives it back as it starts again, and Android's Auto-rotate
// (state.js) reads and sets the user's setting, not the hold.
//
// With the user's orientation lock on (auto-rotate off), turning the phone the other way shows Android's rotation
// suggestion: a small round button with a phone in it (rotatebutton.js), in the corner that is bottom-right as the phone
// is held then, for SUGGEST_MS, then it fades out. Turning back, or laying the phone flat, takes it away at once. A tap
// turns the panel the way the phone is held at once, and the lock stays on: it holds the panel there, as Android's
// holds the rotation tapped, and auto-rotate is not turned on. From then on every app that follows the phone opens that
// way, as Android's user rotation holds (a phone's home stays upright), until a tap turns it back upright or the lock
// is turned off; a shell started again has forgotten it. It shows only where the panel would have followed the
// phone (an app with no orientation of its own in front; on a tablet, home too), with the screen on and unlocked, on
// the phone's own panel alone (not on a TV, nor beside one), in touch mode, and never for a phone upside down. The
// accelerometer is claimed for it on a connection of its own (as for a tag's turn) only then: never while the screen
// is off, locked, or the lock is off (mutter's own claim follows the phone then).
//
// iio-sensor-proxy can go away and come back (the Xiaomi Pad 5's crashed as Compass opened, 12-19; systemd did not
// start it again then, and does now: session/systemd-system). Mutter, its accelerometer gone, no longer managed the
// panel's way and turned it back to its natural one at once: portrait on a tablet lying in landscape on a table, stuck
// there until the service was started again by hand. The accelerometer's going is held from mutter now, and the panel
// stays as it is; its coming back is passed on. The first readings after it is back turn the panel only once one has
// held RESTART_SETTLE_MS (a reading from before it went, or the first of a sensor just opened, turns nothing), and the
// claims of this file's own (a tag's turn, the suggestion) are made again on the new one.
import Gio from 'gi://Gio';
import GIRepository from 'gi://GIRepository?version=3.0';
import GLib from 'gi://GLib';
import GObject from 'gi://GObject';
import Meta from 'gi://Meta';
import Shell from 'gi://Shell';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';

import {onPhone} from './screens.js';
import {RotateButton} from './rotatebutton.js';
import {coveredTurn, dropCover} from './turn.js';
import {isNaturalLandscape, LANDSCAPE, NORMAL, panelTransform, phoneTurn, SEASCAPE} from './turns.js';
import {TABLET} from './units.js';

const FOLLOW = -1;              // not a transform: the panel follows the phone
const TAG = 'vibeos-orientation:';      // a window's toplevel tag asking for an orientation: TAG + landscape|portrait
// A tag is safe only with VibeOS's mutter patch 0007: without it a tag set on a toplevel that has no window just then
// (a modal dialog unmanaged with its parent) crashes mutter, and the session with it. Each mutter build lists the
// patches it applied beside its library (image/mutter-patches-marker.sh: PREFIX/share/vibeos/mutter-patches, for
// /opt/gnome-mobile and /usr), and the libmutter this shell runs on is the one its process has mapped. A mutter built
// before the lists, a list without 0007, a library replaced on disk since it was loaded, anything unreadable: no tags.
const TAG_PATCH = '0007-wayland-a-toplevel-tag-for-a-toplevel-without-a-window-is-ignored.patch';
const MAPS = '/proc/self/maps';
const MUTTER_PATCHES = 'share/vibeos/mutter-patches';

// the running mutter's list has TAG_PATCH (the reason it has not, in the journal, once)
function mutterHasTagPatch() {
    let why;
    try {
        const decoder = new TextDecoder();
        // "ADDRESS PERMS OFFSET DEV INODE PATH": the first libmutter-N.so* (not its clutter, cogl or mtk)
        const lib = decoder.decode(GLib.file_get_contents(MAPS)[1]).split('\n')
            .map(line => line.match(/^\S+\s+\S+\s+\S+\s+\S+\s+\d+\s+(\/.*)$/)?.[1])
            .find(path => path && /\/libmutter-\d+\.so[^/]*$/.test(path));
        if (!lib) {
            why = 'no libmutter mapped';
        } else if (lib.endsWith(' (deleted)')) {
            why = `${lib}: replaced on disk since it was loaded`;
        } else if (!lib.includes('/lib/')) {
            why = `${lib}: not in a PREFIX/lib`;
        } else {
            const list = `${lib.slice(0, lib.lastIndexOf('/lib/'))}/${MUTTER_PATCHES}`;
            if (decoder.decode(GLib.file_get_contents(list)[1]).split('\n').some(line => line.trim() === TAG_PATCH))
                return true;
            why = `${list} has not got 0007`;
        }
    } catch (e) {
        why = e.message;        // no list (a mutter built before them), or no maps
    }
    console.log(`vibeos: rotation: Android apps' orientation tags off, mutter is not safe from them: ${why}`);
    return false;
}

// a mutter with xdg-toplevel-tag and patch 0007
const TAGS = typeof Meta.Window.prototype.get_tag === 'function' && mutterHasTagPatch();
// what the shell says it does (vibeos.Shell's OrientationTags): Android apps' composer tags only if it is true
export const ORIENTATION_TAGS = TAGS;
// iio-sensor-proxy, read while a tag holds the panel: its accelerometer's readings, as the transforms they turn to
const SENSOR_BUS = 'net.hadess.SensorProxy';
const SENSOR_PATH = '/net/hadess/SensorProxy';
const READINGS = new Map([['normal', 0], ['left-up', 1], ['bottom-up', 2], ['right-up', 3]]);
// a tablet's, not transforms: which one is found when the panel turns (_resolve), from its natural shape
const PORTRAIT = 'portrait';
const LANDSCAPE_ANY = 'landscape';
// the sensor's reading as the transform mutter would give the panel for it
const SENSOR_TRANSFORMS = new Map([
    [Meta.Orientation.NORMAL, 0],
    [Meta.Orientation.LEFT_UP, 1],
    [Meta.Orientation.BOTTOM_UP, 2],
    [Meta.Orientation.RIGHT_UP, 3],
]);
const TEMPORARY = 1;            // MetaMonitorsConfigMethod
// a shell started sideways is built anyway if the panel has not turned by then
const UPRIGHT_TIMEOUT_MS = 2000;
// an app that asks for landscape is turned for as it starts, before its window maps; held for it this long at most
const STARTING_MS = 10000;
// a sideways app's window gone with nothing in front: upright only if none comes back by then (a game re-creating
// its window, or a dialog of its own between two of its windows)
const SETTLE_MS = 400;
// A new reading of the sensor turns a panel that follows it only once it has held this long: mutter turned at once,
// and the Xiaomi Pad 5 turned 81 times in 105 s, 0.4-0.8 s apart, often to upside down and back (2026-11-26; the
// owner: "it is rotating quite willfully"). A reading that goes back meanwhile turns nothing.
const TURN_SETTLE_MS = 450;
// how long the rotation suggestion shows before it fades out, as Android's does
const SUGGEST_MS = 3000;
// iio-sensor-proxy back after it went away: a reading turns the panel once it has held this long
const RESTART_SETTLE_MS = 1500;
// mutter's handlers of its orientation manager's has-accelerometer (its monitor manager's: the panel's way managed)
const ACCEL_NOTIFY = {signalId: 'notify', detail: 'has-accelerometer'};

export const STATE_TYPE = '(ua((ssss)a(siiddada{sv})a{sv})a(iiduba(ssss)a{sv})a{sv})';

// what a turn decided, one line each (the journal, as "vibeos: rotation: ..."), for a panel or a window that ends up
// the wrong way round
function turnName(t) {
    if (t === FOLLOW)
        return 'follow';
    if (t === null || t === undefined)
        return 'none';
    return typeof t === 'number' ? `t${t}` : t;
}

const LOCK_KEY = 'orientation-lock';
// the user's orientation lock while the panel is held with it: 'true' or 'false'
const SAVED_LOCK = GLib.build_filenamev([GLib.get_user_state_dir(), 'vibeos', 'orientation-lock']);

// The Rotations holding the panel with GNOME's orientation lock, and the user's own setting meanwhile. Two can hold
// at once (the extension turned on again before its last instance is gone): the first takes the user's setting, the
// last gives it back.
const lockHolders = new Set();
let userLock = false;

// mutter exports the tracking inhibit: both symbols found as GJS finds them before a call
function canInhibitTracking() {
    try {
        const info = GIRepository.Repository.dup_default().find_by_name('Meta', 'OrientationManager');
        const typelib = info?.get_typelib();
        return !!typelib && ['inhibit_tracking', 'uninhibit_tracking'].every(name => {
            const method = info.find_method(name);
            return !!method && typelib.symbol(method.get_symbol())[0];
        });
    } catch (e) {
        logError(e, 'vibeos: looking up mutter\'s orientation tracking inhibit');
        return false;
    }
}

function readSavedLock() {
    try {
        const [, bytes] = GLib.file_get_contents(SAVED_LOCK);
        const text = new TextDecoder().decode(bytes).trim();
        return text === 'true' ? true : text === 'false' ? false : null;
    } catch {
        return null;
    }
}

function writeSavedLock(locked) {
    try {
        GLib.mkdir_with_parents(GLib.path_get_dirname(SAVED_LOCK), 0o700);
        GLib.file_set_contents(SAVED_LOCK, locked ? 'true' : 'false');
    } catch (e) {
        logError(e, 'vibeos: saving the orientation lock');
    }
}

function dropSavedLock() {
    GLib.unlink(SAVED_LOCK);
}

// GNOME's orientation lock as the user set it (Android's auto-rotate, inverted), whether or not the panel is held
// with it now
export function userOrientationLock(settings) {
    return lockHolders.size ? userLock : settings.get_boolean(LOCK_KEY);
}

export function setUserOrientationLock(settings, locked) {
    if (lockHolders.size) {
        userLock = locked;
        writeSavedLock(locked);
    } else {
        settings.set_boolean(LOCK_KEY, locked);
    }
}

export function displayConfig(method, params, type = null) {
    return new Promise((resolve, reject) => Gio.DBus.session.call('org.gnome.Mutter.DisplayConfig',
        '/org/gnome/Mutter/DisplayConfig', 'org.gnome.Mutter.DisplayConfig', method, params,
        type ? new GLib.VariantType(type) : null, Gio.DBusCallFlags.NONE, -1, null, (bus, res) => {
            try {
                resolve(bus.call_finish(res));
            } catch (e) {
                reject(e);
            }
        }));
}

// The accelerometer's readings while the watch runs: ONREADING(reading) with each, iio-sensor-proxy's
// AccelerometerOrientation ('normal', 'left-up', 'bottom-up', 'right-up', or 'undefined'), the first as it is once
// claimed. A phone lying flat keeps the orientation it had when it was laid down (iio-sensor-proxy changes it only for
// a phone that is held), with AccelerometerTilt 'face-up' or 'face-down': that is no way it is held, and is read as
// 'undefined' (the S10e on a table offered a turn to the way it last stood). The accelerometer is claimed on a system bus connection of the watch's own: iio-sensor-proxy keeps
// claims per connection, and the shell's own (mutter's, released while its tracking is held, claimed again as it is
// let go) must not be released with the watch's. Closing the connection releases it. iio-sensor-proxy gone (it
// crashed) is ONREADING(null): no reading, and the next is the first of a new claim, made again as it comes back.
// @what: what it is for, for the journal when there is no accelerometer.
class SensorWatch {
    constructor(onReading, what) {
        this._onReading = onReading;
        this._what = what;
        this._cancellable = new Gio.Cancellable();
        this._bus = null;
        this._watchId = 0;
        this._claims = 0;               // a claim's reply after a newer one (or the service gone) is not the watch's
        this._open().catch(e => {
            if (!e.matches?.(Gio.IOErrorEnum, Gio.IOErrorEnum.CANCELLED))
                console.log(`vibeos: rotation: no accelerometer for ${what} (${e.message})`);
        });
    }

    async _open() {
        const address = Gio.dbus_address_get_for_bus_sync(Gio.BusType.SYSTEM, this._cancellable);
        this._bus = await new Promise((resolve, reject) => Gio.DBusConnection.new_for_address(address,
            Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION, null,
            this._cancellable, (_o, res) => {
                try {
                    resolve(Gio.DBusConnection.new_for_address_finish(res));
                } catch (e) {
                    reject(e);
                }
            }));
        if (this._cancellable.is_cancelled()) {
            this._close();
            return;
        }
        this._bus.signal_subscribe(SENSOR_BUS, 'org.freedesktop.DBus.Properties', 'PropertiesChanged', SENSOR_PATH,
            SENSOR_BUS, Gio.DBusSignalFlags.NONE, (_c, _s, _p, _i, _n, params) => {
                const {AccelerometerOrientation: orientation, AccelerometerTilt: tilt} = params.deepUnpack()[1];
                if (tilt)
                    this._tilt = tilt.deepUnpack();
                if (orientation)
                    this._orientation = orientation.deepUnpack();
                if (orientation || tilt)
                    this._emit();
            });
        // claimed on iio-sensor-proxy as it runs, and again on a new start of it (its claims went with the old one)
        this._watchId = Gio.bus_watch_name_on_connection(this._bus, SENSOR_BUS, Gio.BusNameWatcherFlags.NONE,
            (_c, _n, owner) => this._claim(owner).catch(e => {
                if (!e.matches?.(Gio.IOErrorEnum, Gio.IOErrorEnum.CANCELLED))
                    console.log(`vibeos: rotation: no accelerometer for ${this._what} (${e.message})`);
            }), () => this._lost());
    }

    async _claim(owner) {
        const claim = ++this._claims;
        await this._call(owner, 'ClaimAccelerometer', SENSOR_BUS, null);
        if (this._cancellable.is_cancelled() || claim !== this._claims)
            return;
        // the property as it is once claimed (a reading from before the claim may be stale)
        const [all] = (await this._call(owner, 'GetAll', 'org.freedesktop.DBus.Properties',
            new GLib.Variant('(s)', [SENSOR_BUS]))).deepUnpack();
        if (this._cancellable.is_cancelled() || claim !== this._claims)
            return;
        this._orientation = all.AccelerometerOrientation?.deepUnpack() ?? 'undefined';
        this._tilt = all.AccelerometerTilt?.deepUnpack() ?? '';
        this._emit();
    }

    // iio-sensor-proxy gone: no reading until a claim on its next start has one
    _lost() {
        this._claims++;
        this._orientation = 'undefined';
        this._tilt = '';
        if (this._last === undefined)
            return;             // none read yet (the service not running as the watch began)
        this._last = undefined;
        this._read(null);
    }

    // the reading as the phone is held: none lying face up or face down
    _emit() {
        const flat = this._tilt === 'face-up' || this._tilt === 'face-down';
        const reading = flat ? 'undefined' : this._orientation;
        if (reading !== this._last) {
            this._last = reading;
            this._read(reading);
        }
    }

    _call(owner, method, iface, params) {
        return new Promise((resolve, reject) => this._bus.call(owner, SENSOR_PATH, iface, method, params, null,
            Gio.DBusCallFlags.NO_AUTO_START, -1, this._cancellable, (bus, res) => {
                try {
                    resolve(bus.call_finish(res));
                } catch (e) {
                    reject(e);
                }
            }));
    }

    _read(reading) {
        this._onReading?.(reading);
    }

    _close() {
        if (this._watchId)
            Gio.bus_unwatch_name(this._watchId);
        this._watchId = 0;
        this._bus?.close(null, null);
        this._bus = null;
    }

    stop() {
        this._onReading = null;
        this._cancellable.cancel();
        this._close();
    }
}

// The first turn of the phone from the way it is held now: ONTURN(transform) once, with the transform of its new
// way, from the readings of a SensorWatch of its own
class TurnWatch {
    constructor(onTurn) {
        this._onTurn = onTurn;
        this._from = null;              // the first reading: the way the phone was held as the watch began
        this._watch = new SensorWatch(reading => this._read(reading), 'a tag\'s turn');
    }

    _read(reading) {
        // iio-sensor-proxy gone: the way the phone is held read again from the first reading once it is back, not
        // from one before it went
        if (reading === null) {
            this._from = null;
            return;
        }
        if (!READINGS.has(reading) || !this._onTurn)
            return;
        if (this._from === null) {
            this._from = reading;
        } else if (reading !== this._from) {
            const onTurn = this._onTurn;
            this._onTurn = null;
            onTurn(READINGS.get(reading));
        }
    }

    stop() {
        this._onTurn = null;
        this._watch.stop();
    }
}

// The rotation suggestion's corner and the turn of the phone in it, from the panel's transform now (@current) to the
// one the phone is held for (@target, another): the screen's corner that is bottom-right as the phone is held
// (rotatebutton.js: 0 top left, clockwise to 3 bottom left), and the turn of the screen's content that gets there, in
// degrees clockwise. A phone turned to the left (its right side up, t3 from t0) has its bottom-right corner at the
// screen's bottom left, and the screen turns clockwise.
export function suggestion(current, target) {
    const turn = (target - current + 4) % 4;
    return {corner: (2 - turn + 4) % 4, angle: turn === 1 ? -90 : turn === 3 ? 90 : 180};
}

// one screen, the phone's own panel (with the phone's panel off, a TV alone is not)
function phonePanelOnly() {
    if (Main.layoutManager.monitors.length !== 1)
        return false;
    const manager = global.backend.get_monitor_manager();
    return manager.get_monitors().some(monitor => monitor.is_builtin() &&
        manager.get_monitor_for_connector(monitor.get_connector()) >= 0);
}

export class Rotation {
    constructor() {
        this._sensor = global.backend.get_orientation_manager();
        this._touchscreen = new Gio.Settings({schema_id: 'org.gnome.settings-daemon.peripherals.touchscreen'});
        this._keyguard = null;
        this._prompts = null;
        this._home = null;
        this._tracker = Shell.WindowTracker.get_default();
        this._held = false;
        this._wanted = FOLLOW;          // FOLLOW or the transform the panel is held at
        this._forced = false;           // held sideways for an app
        this._busy = false;
        this._again = false;
        this._resyncId = 0;
        this._syncId = 0;
        this._starting = null;          // an app asking for landscape that is starting, before its window maps
        this._startingId = 0;
        this._destroyedAt = 0;          // when a window last went away (monotonic us)
        this._settleId = 0;
        this._waits = new Map();        // whenUpright's: id -> its timeout
        this._nextWait = 0;
        this._canInhibit = canInhibitTracking();    // else the orientation lock holds the panel
        this._lastNote = null;
        this._spent = new WeakMap();    // window -> its tag that a turn of the phone ended
        this._turns = null;             // {win, tag, watch}: the turn ending the tag that holds the panel
        this._power = null;             // the screen's state (power.js): no turn watched while it is off
        // where a turn that ended a tag is to turn the panel: a phone's turn (turns.js), a tablet's transform
        this._followTo = null;
        this._turnSettleId = 0;
        this._turnQueue = Promise.resolve();    // the sensor's turns, one at a time
        this._naturalLandscape = false;     // the panel's natural shape (turns.js), from its mode
        // the rotation suggestion: its accelerometer watch while it may show, the last reading, the panel's transform
        // now (null: not read yet), the transform it was offered for (shown, timed out or tapped: not again until the
        // reading changes), the button and its timeout
        this._suggestWatch = null;
        this._reading = null;
        this._panelNow = null;
        this._panelReads = 0;
        this._offered = null;
        this._button = null;
        this._suggestId = 0;
        // the way a tap on it turned the panel (a phone's turn, turns.js; a tablet's transform), which the orientation
        // lock holds for every app that follows the phone from then on; null: upright (a tablet: as it is)
        this._lockedTo = null;
        this._learnPanel();
        // a shell that died holding the orientation lock: the user's own setting back first
        const saved = lockHolders.size ? null : readSavedLock();
        if (saved !== null) {
            this._touchscreen.set_boolean(LOCK_KEY, saved);
            dropSavedLock();
        }
        // Mutter turns the panel the moment the sensor's reading changes, before anything connected here runs, and
        // with nothing over the windows still at the old size. Its own handlers of the reading are held while this
        // is on, and the panel turns here instead: once the reading has settled, under a picture of the screen
        // (turn.js). Held before connecting this one, as holding matches every handler of the signal.
        this._mutterHeld = ['orientation-changed', 'sensor-active'].map(signalId =>
            GObject.signal_handlers_block_matched(this._sensor, {signalId}));
        this._note(`mutter's own turns held (${this._mutterHeld.join(' + ')} handlers)`);
        this._sensor.connectObject('orientation-changed', () => this._sensorChanged(false),
            'sensor-active', () => this._sensorChanged(true), this);
        // iio-sensor-proxy gone (it crashed: the Xiaomi Pad 5, 12-19): mutter's monitor manager, the accelerometer
        // gone, no longer manages the panel's way and turns it back to its natural one at once. Its handlers of
        // has-accelerometer are held, and only its coming back is passed on (_accelChanged): the panel stays as it is.
        this._accelLost = false;        // gone since, and no reading after its coming back has held yet
        this._accelPassId = 0;          // its coming back, to be passed on to mutter's handlers
        this._note(`mutter's handlers of the accelerometer's going held (${
            GObject.signal_handlers_block_matched(this._sensor, ACCEL_NOTIFY)})`);
        this._accelId = this._sensor.connect('notify::has-accelerometer', () => this._accelChanged());
        // Touch mode back (a keyboard or mouse put away): the panel follows the sensor again, at once. Mutter got
        // there through its own inhibit of the sensor while it did not manage the panel's way, set up by its first
        // handling of a reading, which may now never run.
        global.backend.get_monitor_manager().connectObject('notify::panel-orientation-managed', manager => {
            if (manager.panel_orientation_managed)
                this._sensorChanged(true);
        }, this);
        Main.layoutManager.connectObject('monitors-changed', () => this._monitorsChanged(), this);
    }

    // the panel upright, or not ours to turn; a tablet's lays out whichever way it is turned
    get upright() {
        const monitors = Main.layoutManager.monitors;
        if (monitors.length !== 1 || TABLET)
            return true;
        return monitors[0].height >= monitors[0].width;
    }

    // Upright until this is called (the shell starts locked); then upright while the lock screen shows, or an admin
    // prompt (@prompts, authprompt.js: the lock screen's bouncer, laid out upright as it is), or no app is in front of
    // the launcher
    follow(keyguard, home, prompts = null) {
        this._keyguard = keyguard;
        this._home = home;
        this._prompts = prompts;
        keyguard.connectObject('changed', () => this._sync(), this);
        prompts?.connectObject('changed', () => this._sync(), this);
        // the rotation suggestion: the user's orientation lock (the hold's with it is not theirs: userOrientationLock),
        // touch mode
        this._touchscreen.connectObject(`changed::${LOCK_KEY}`, () => this._lockChanged(), this);
        global.backend.get_monitor_manager().connectObject('notify::panel-orientation-managed',
            () => this._syncSuggest(), this);
        const queue = () => this._queueSync();
        global.display.connectObject('restacked', queue, 'notify::focus-window', queue, this);
        if (TAGS) {
            const watch = win => win.connectObject('notify::tag', () => {
                this._spent.delete(win);
                queue();
            }, this);
            for (const win of global.display.list_all_windows())
                watch(win);
            global.display.connectObject('window-created', (_d, win) => watch(win), this);
        }
        global.window_manager.connectObject('minimize', queue, 'unminimize', queue, 'map', queue,
            'destroy', () => {
                this._destroyedAt = GLib.get_monotonic_time();
                queue();
            }, this);
        Shell.AppSystem.get_default().connectObject('app-state-changed', (_sys, app) => this._appStateChanged(app),
            this);
        this._sync();
    }

    // the screen's state (power.js's Power, made after follow()): asleep, no turn of the phone is watched
    setPower(power) {
        this._power?.disconnectObject(this);
        this._power = power;
        power.connectObject('state-changed', () => this._queueSync(), this);
        this._queueSync();
    }

    // A game tapped on the home screen turns the panel as it starts: waiting for its window, the game first drew a
    // portrait window for a second and a half, then the turn
    _appStateChanged(app) {
        if (app.state === Shell.AppState.STARTING) {
            if (this._bouncer || app.get_app_info()?.get_string('X-Phone-Orientation') !== 'landscape')
                return;
            this._setStarting(app);
            this.holdSideways();
        } else if (app === this._starting) {
            this._setStarting(null);
            this._queueSync();
        }
    }

    _setStarting(app) {
        if (this._startingId)
            GLib.source_remove(this._startingId);
        this._startingId = 0;
        this._starting = app;
        if (app) {
            this._startingId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, STARTING_MS, () => {
                this._startingId = 0;
                this._starting = null;
                this._queueSync();
                return GLib.SOURCE_REMOVE;
            });
        }
    }

    // the top app window over the launcher on this workspace (going home minimizes them all), as the status bar has
    // it; null at home. The phone's: an app on a TV does not turn the phone (screens.js)
    _frontApp() {
        const workspace = global.workspace_manager.get_active_workspace();
        const windows = workspace.list_windows().filter(w =>
            !w.minimized && !this._home.isHome(w) && w.get_window_type() === Meta.WindowType.NORMAL && onPhone(w));
        return global.display.sort_windows_by_stacking(windows).at(-1) ?? null;
    }

    // the window's own tag (an Android app asking), unless a turn of the phone ended it: landscape, portrait or null
    _taggedOrientation(win) {
        const tag = TAGS ? win.get_tag() ?? '' : '';
        if (this._spent.get(win) === tag)
            return null;
        return tag === `${TAG}landscape` ? 'landscape' : tag === `${TAG}portrait` ? 'portrait' : null;
    }

    // the window's tag, else X-Phone-Orientation in the window's app's desktop file: landscape (a game), portrait (an
    // app laid out for portrait only, turning its icons itself as Aperture's nosensor activity does), or null to
    // follow the phone
    _wantedOrientation(win) {
        const tagged = this._taggedOrientation(win);
        if (tagged)
            return tagged;
        const info = this._tracker.get_window_app(win)?.get_app_info();
        return info?.get_string('X-Phone-Orientation') ?? null;
    }

    // an idle, not a later before the next redraw: a fullscreen game is scanned out, and the shell may not redraw
    // until something of its own moves (a game opened sideways stayed upright)
    _queueSync() {
        if (this._syncId)
            return;
        this._syncId = GLib.idle_add(GLib.PRIORITY_DEFAULT, () => {
            this._syncId = 0;
            this._sync();
            return GLib.SOURCE_REMOVE;
        });
    }

    // the lock screen, or an admin prompt, is up: the panel as the lock screen has it
    get _bouncer() {
        return !!(this._keyguard?.showing || this._prompts?.showing);
    }

    _sync() {
        if (!this._keyguard)
            return;
        this._syncHolds();
        this._syncSuggest();
    }

    _syncHolds() {
        const front = this._bouncer ? null : this._frontApp();
        const wanted = front ? this._wantedOrientation(front) : null;
        const awake = !this._power || this._power.interactive;
        this._watchTurns(awake && front && this._taggedOrientation(front) ? front : null);
        if (!front && this._starting && !this._bouncer) {
            this.holdSideways();
            return;
        }
        if (!front && this._forced && !this._bouncer && this._settle())
            return;
        if (wanted === 'portrait')
            this.holdPortrait();
        else if (wanted === 'landscape')
            this.holdSideways();
        else if (!front)
            this.holdHome();
        else
            this.release();
    }

    // A tag holding the panel for WIN (null: none) ends at the phone's next turn: the tag spent, the panel turned the
    // way the phone is held then, and following it
    _watchTurns(win) {
        const tag = win?.get_tag() ?? null;
        if (this._turns?.win === win && this._turns?.tag === tag)
            return;
        this._turns?.watch.stop();
        this._turns = null;
        if (!win)
            return;
        const watch = this._watchTurn(transform => {
            if (this._turns?.watch !== watch)
                return;
            this._turns = null;
            watch.stop();
            this._spent.set(win, tag);
            // the reading is the panel's transform; a phone's panel is turned by the phone's turn (_turnTo)
            this._followTo = TABLET ? transform : phoneTurn(transform, this._naturalLandscape);
            this._note(`turned: ${tag} ends, to ${turnName(transform)}`);
            this._sync();
        });
        this._turns = {win, tag, watch};
    }

    // the phone's next turn: ONTURN(transform); stop() on what it returns
    _watchTurn(onTurn) {
        return new TurnWatch(onTurn);
    }

    // true while a window that went away may still be followed by another of the same app: sync again after
    _settle() {
        const left = SETTLE_MS - (GLib.get_monotonic_time() - this._destroyedAt) / 1000;
        if (left <= 0)
            return false;
        if (!this._settleId) {
            this._settleId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, Math.ceil(left), () => {
                this._settleId = 0;
                this._sync();
                return GLib.SOURCE_REMOVE;
            });
        }
        return true;
    }

    // upright, whichever way the phone is held
    hold() {
        this._want(NORMAL);
    }

    // the lock screen's and home's: upright on a phone, the sensor's on a tablet
    holdHome() {
        if (TABLET)
            this.release();
        else
            this.hold();
    }

    // portrait, whichever way the device is held: a phone upright; a tablet's panel turned to portrait, the way it
    // is held if it is
    holdPortrait() {
        if (!TABLET)
            this.hold();
        else if (this._wanted !== PORTRAIT)
            this._want(PORTRAIT);
    }

    // sideways, whichever way the phone is held: the way it is turned if it is (Android's sensorLandscape, read as
    // it starts), else Android's landscape. A tablet: landscape, the way it is held if it is.
    holdSideways() {
        if (TABLET) {
            if (this._wanted !== LANDSCAPE_ANY)
                this._want(LANDSCAPE_ANY);
            return;
        }
        if (this._wanted === LANDSCAPE || this._wanted === SEASCAPE)
            return;
        const turnedRight = !this._held &&
            phoneTurn(this._sensorTransform(), this._naturalLandscape) === SEASCAPE;
        this._want(turnedRight ? SEASCAPE : LANDSCAPE);
    }

    // following the phone
    release() {
        this._want(FOLLOW);
    }

    _want(wanted) {
        this._wanted = wanted;
        if (wanted !== FOLLOW)
            this._grab();
        this._converge();
    }

    // a decision in the journal; the same line twice in a row only once (a restack syncs again with nothing changed)
    _note(text) {
        if (text === this._lastNote)
            return;
        this._lastNote = text;
        console.log(`vibeos: rotation: ${text}`);
    }

    // the screen as the shell lays it out now, and the sensor's way
    _where() {
        const monitors = Main.layoutManager.monitors;
        const screen = monitors.length === 1 ? `${monitors[0].width}x${monitors[0].height}`
            : `${monitors.length} monitors`;
        return `screen ${screen}, sensor ${turnName(this._sensorTransform())}`;
    }

    // one turn at a time, towards whatever is wanted when it ends
    async _converge() {
        if (this._busy) {
            this._again = true;
            return;
        }
        this._busy = true;
        try {
            do {
                this._again = false;
                const wanted = this._wanted;
                if (wanted === FOLLOW) {
                    // held sideways for an app: upright first, as the phone lying flat has no way of its own; a
                    // tablet turns the way it is held (mutter turns the panel on the sensor's next change only).
                    // A turn of the phone that ended a tag: the way it was turned to.
                    // With the orientation lock on, after a tap on the rotation suggestion: the way it turned the
                    // panel, which the lock holds for apps (home, the lock screen or an app's own way held it).
                    const turned = this._followTo;
                    this._followTo = null;
                    const locked = turned === null ? this._lockedWay() : null;
                    const back = (this._forced || turned !== null || locked !== null) && this._held;
                    const to = turned ?? locked ?? (TABLET ? this._sensorTransform() : NORMAL);
                    this._note(`converge: wanted follow, ${back ? `held for an app: back to ${turnName(to)} first`
                        : 'nothing held for an app'}; ${this._where()}`);
                    if (back)
                        await this._turnTo(to);
                    if (this._again)
                        continue;
                    this._forced = false;
                    this._letGo();
                } else {
                    this._forced = wanted !== NORMAL;
                    const turn = wanted !== NORMAL || !this.upright;
                    this._note(`converge: wanted ${turnName(wanted)}, ${turn ? 'turning' : 'upright already'}; ${
                        this._where()}`);
                    if (turn)
                        await this._turnTo(wanted);
                }
            } while (this._again && !this._destroyed);
        } catch (e) {
            logError(e, 'vibeos: turning the panel');
        } finally {
            this._busy = false;
        }
    }

    _grab() {
        this._cancelResync();
        if (!this._held) {
            this._held = true;
            this._inhibit(true);
        }
    }

    _letGo() {
        if (!this._held)
            return;
        this._note(`letGo: the panel back to mutter's tracking; ${this._where()}`);
        this._held = false;
        // mutter claims the sensor again and turns the panel on the next change of its reading only
        this._inhibit(false);
        this._cancelResync();
        // ... or, with the user's orientation lock on, nothing does: the rotation suggestion may show now
        this._syncSuggest();
    }

    // call back once the panel is upright (at once if it is): the id to cancel it with, 0 if called already
    whenUpright(callback) {
        if (this.upright) {
            callback();
            return 0;
        }
        const id = ++this._nextWait;
        const timeoutId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, UPRIGHT_TIMEOUT_MS, () => {
            this._waits.delete(id);
            callback();
            return GLib.SOURCE_REMOVE;
        });
        this._waits.set(id, {timeoutId, callback});
        return id;
    }

    cancelWait(id) {
        const wait = this._waits.get(id);
        if (!wait)
            return;
        GLib.source_remove(wait.timeoutId);
        this._waits.delete(id);
    }

    _monitorsChanged() {
        // a turn, a TV plugged in or out: the suggestion's panel read again, or none
        this._syncSuggest();
        if (this._suggestWatch)
            this._readPanel();
        if (!this.upright)
            return;
        const waits = [...this._waits.values()];
        this._waits.clear();
        for (const {timeoutId, callback} of waits) {
            GLib.source_remove(timeoutId);
            callback();
        }
    }

    // the transform the sensor's reading would turn the panel to, null without one (lying flat)
    _sensorTransform() {
        return SENSOR_TRANSFORMS.get(this._sensor.get_orientation()) ?? null;
    }

    // A tablet's portrait or landscape as a transform: none if the panel is that way already; else the way the
    // device is held if the sensor says it is, else the first of the two. The panel's natural shape is its mode's.
    _resolve(target, mode, current) {
        const naturalLandscape = mode[1] > mode[2];
        const sideways = current === 1 || current === 3;
        const isLandscape = naturalLandscape !== sideways;
        if ((target === LANDSCAPE_ANY) === isLandscape)
            return current;
        const fromSensor = this._sensorTransform();
        const turned = (target === LANDSCAPE_ANY) !== naturalLandscape;
        if (fromSensor !== null && (fromSensor === 1 || fromSensor === 3) === turned)
            return fromSensor;
        return turned ? 1 : 0;
    }

    // The sensor's new reading (@active: the sensor has just come on: the shell starting, the screen coming on, the
    // panel let go): a panel that follows it turns there once the reading has held TURN_SETTLE_MS; at once when the
    // sensor has just come on, as mutter did
    _sensorChanged(active) {
        this._cancelResync();
        if (this._turnSettleId)
            GLib.source_remove(this._turnSettleId);
        this._turnSettleId = 0;
        if (this._accelLost) {
            this._restartReading();
            return;
        }
        this._note(`sensor: ${turnName(this._sensorTransform())}${active ? ', just on' : ''}${this._held ? ', held'
            : active ? ': turning now' : `: turning if it holds ${TURN_SETTLE_MS} ms`}`);
        if (this._held)
            return;
        if (active) {
            this._followTurn();
            return;
        }
        this._turnSettleId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, TURN_SETTLE_MS, () => {
            this._turnSettleId = 0;
            this._followTurn();
            return GLib.SOURCE_REMOVE;
        });
    }

    // A reading since iio-sensor-proxy came back (mutter's, once it has claimed the accelerometer again): it turns
    // the panel only once it has held RESTART_SETTLE_MS, whether or not the sensor has just come on; none while the
    // service is still gone, or lying flat. The first one that holds ends the wait (_accelLost).
    _restartReading() {
        const reading = this._sensor.has_accelerometer ? this._sensorTransform() : null;
        this._note(`sensor: ${turnName(reading)}, iio-sensor-proxy ${this._sensor.has_accelerometer
            ? `back: turning if it holds ${RESTART_SETTLE_MS} ms` : 'gone: the panel stays'}${this._held ? ', held'
            : ''}`);
        if (reading === null || this._held)
            return;
        this._turnSettleId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, RESTART_SETTLE_MS, () => {
            this._turnSettleId = 0;
            this._accelLost = false;
            this._followTurn();
            return GLib.SOURCE_REMOVE;
        });
    }

    // The accelerometer gone or back (iio-sensor-proxy stopped, crashed or started). Gone: mutter does not hear of it
    // (its handlers are held), the panel stays, and readings wait to hold once it is back. Back: mutter's handlers
    // hear of it once, this one not with them, so that a panel mutter stopped managing meanwhile (touch mode ended
    // and came back while it was gone) is managed again. That is outside this emission: GObject's notify does not
    // recurse, it starts over, and would run this handler again.
    _accelChanged() {
        if (!this._sensor.has_accelerometer) {
            this._accelLost = true;
            if (this._turnSettleId)
                GLib.source_remove(this._turnSettleId);
            this._turnSettleId = 0;
            this._note('the accelerometer gone (iio-sensor-proxy stopped): the panel stays as it is');
            return;
        }
        this._note(`the accelerometer back${this._accelLost ? `: a reading turns the panel once it has held ${
            RESTART_SETTLE_MS} ms` : ''}`);
        this._accelPassId ||= GLib.idle_add(GLib.PRIORITY_DEFAULT, () => {
            this._accelPassId = 0;
            if (this._accelId && this._sensor.has_accelerometer)
                this._passAccel();
            return GLib.SOURCE_REMOVE;
        });
    }

    _passAccel() {
        this._sensor.disconnect(this._accelId);
        GObject.signal_handlers_unblock_matched(this._sensor, ACCEL_NOTIFY);
        try {
            this._sensor.notify('has-accelerometer');
        } finally {
            GObject.signal_handlers_block_matched(this._sensor, ACCEL_NOTIFY);
            this._accelId = this._sensor.connect('notify::has-accelerometer', () => this._accelChanged());
        }
    }

    // where the sensor's reading turns a panel that follows it: none lying flat, none for a phone held upside down
    // (Android's default: a phone's screen has three ways, a tablet's four; upside down as the phone's turn, turns.js,
    // which on a panel that is landscape in its natural orientation is t3), none while mutter does not manage the
    // panel's way (a keyboard or mouse in use: no touch mode), as mutter's own turn checked
    _followTarget() {
        const target = this._sensorTransform();
        if (target === null || (!TABLET && phoneTurn(target, this._naturalLandscape) === 2))
            return null;
        if (!global.backend.get_monitor_manager().panel_orientation_managed)
            return null;
        return target;
    }

    _followTurn() {
        const target = this._followTarget();
        if (target === null || this._held)
            return;
        this._turnQueue = this._turnQueue.then(() => this._turnTo(target, true)).catch(e =>
            logError(e, 'vibeos: turning the panel with the sensor'));
    }

    // the windows a turn waits for, laid out the new way round, before its picture goes: the app in front, else the
    // launcher's
    _turnWindows() {
        if (!this._home || this._keyguard?.showing)
            return [];
        const front = this._frontApp();
        if (front)
            return [front];
        return global.get_window_actors().map(a => a.meta_window).filter(w => this._home.isHome(w));
    }

    // the single panel's current mode and transform, null docked or without one
    _panelState(monitors, logical) {
        if (logical.length !== 1)
            return null;
        const [, , scale, current, , specs] = logical[0];
        const connector = specs[0][0];
        const mode = monitors.find(([spec]) => spec[0] === connector)?.[1].find(m => m[6]['is-current']);
        return mode ? {scale, current, connector, mode} : null;
    }

    // the panel's natural shape, before the first turn needs it (which way a landscape game is turned)
    async _learnPanel() {
        try {
            const [, monitors, logical] = (await displayConfig('GetCurrentState', null, STATE_TYPE))
                .recursiveUnpack();
            const panel = this._panelState(monitors, logical);
            if (panel)
                this._naturalLandscape = isNaturalLandscape(panel.mode[1], panel.mode[2]);
        } catch (e) {
            logError(e, 'vibeos: reading the panel\'s mode');
        }
    }

    // @target: a phone's turn (turns.js), a tablet's transform, or with @follow the transform the sensor's reading
    // turns the panel to; null for none, or a tablet's PORTRAIT or LANDSCAPE_ANY; @follow: the sensor's turn of a
    // panel nothing holds
    async _turnTo(target, follow = false) {
        if (target === null) {
            this._note('turnTo: no target (the sensor has no way: lying flat)');
            return;
        }
        const [serial, monitors, logical] = (await displayConfig('GetCurrentState', null, STATE_TYPE))
            .recursiveUnpack();
        if (logical.length !== 1 || this._held === follow) {
            this._note(`turnTo: target ${turnName(target)}${follow ? ' (the sensor)' : ''}, no turn: ${
                logical.length !== 1 ? `${logical.length} logical monitors` : follow ? 'held meanwhile'
                    : 'let go meanwhile'}`);
            return;
        }
        const panel = this._panelState(monitors, logical);
        if (!panel) {
            this._note(`turnTo: target ${turnName(target)}, current t${logical[0][3]}, no turn: the panel has no ` +
                'current mode');
            return;
        }
        const {scale, current, connector, mode} = panel;
        this._naturalLandscape = isNaturalLandscape(mode[1], mode[2]);
        const transform = typeof target !== 'number' ? this._resolve(target, mode, current)
            : TABLET || follow ? target : panelTransform(target, this._naturalLandscape);
        this._note(`turnTo: target ${turnName(target)}${follow ? ' (the sensor)' : ''}, current t${current}, mode ${
            mode[1]}x${mode[2]}: ${transform === current ? 'stays' : `to t${transform}`}; sensor ${
            turnName(this._sensorTransform())}`);
        if (transform === current)
            return;
        await coveredTurn(() => displayConfig('ApplyMonitorsConfig', new GLib.Variant('(uua(iiduba(ssa{sv}))a{sv})',
            [serial, TEMPORARY, [[0, 0, scale, transform, true, [[connector, mode[0], {}]]]], {}])),
        current, transform, this._turnWindows());
    }

    // The rotation suggestion may show: the user's orientation lock on, the panel following the phone (nothing holds
    // it: no app with an orientation of its own, no game starting, not home on a phone, and let go: not while it is
    // still turned back from a hold), unlocked, the screen on, the phone's own panel alone, in touch mode (mutter
    // turns the panel with the phone in it only)
    _suggesting() {
        return !!this._keyguard && this._wanted === FOLLOW && !this._held && !this._starting && !this._bouncer &&
            userOrientationLock(this._touchscreen) && (!this._power || this._power.interactive) && phonePanelOnly() &&
            global.backend.get_monitor_manager().panel_orientation_managed;
    }

    // the accelerometer claimed while the suggestion may show, released (and the button gone) as soon as it may not
    _syncSuggest() {
        const on = this._suggesting();
        if (on === !!this._suggestWatch) {
            if (on)
                this._offer();
            return;
        }
        if (on) {
            this._reading = null;
            this._offered = null;
            this._panelNow = null;
            this._note('suggestion: watching the accelerometer');
            this._suggestWatch = this._watchReadings(reading => this._suggestReading(reading));
            this._readPanel();
        } else {
            this._note('suggestion: the accelerometer let go');
            this._suggestWatch.stop();
            this._suggestWatch = null;
            this._reading = null;
            this._offered = null;
            this._hideSuggestion(false);
        }
    }

    // the accelerometer's readings: ONREADING(reading); stop() on what it returns
    _watchReadings(onReading) {
        return new SensorWatch(onReading, 'the rotation suggestion');
    }

    _suggestReading(reading) {
        if (!this._suggestWatch)
            return;
        if (reading !== this._reading) {
            this._reading = reading;
            this._offered = null;
        }
        this._offer();
    }

    // the panel's transform now, for the suggestion (the lock holds it: it changes only as it is turned)
    async _readPanel() {
        const read = ++this._panelReads;
        try {
            const [, monitors, logical] = (await displayConfig('GetCurrentState', null, STATE_TYPE))
                .recursiveUnpack();
            if (read !== this._panelReads || !this._suggestWatch)
                return;
            const panel = this._panelState(monitors, logical);
            if (panel)
                this._naturalLandscape = isNaturalLandscape(panel.mode[1], panel.mode[2]);
            this._panelNow = panel?.current ?? null;
            this._offer();
        } catch (e) {
            logError(e, 'vibeos: reading the panel for the rotation suggestion');
        }
    }

    // where the phone as it is held would turn the panel: none lying flat, none for a phone upside down
    _suggestTarget() {
        const target = READINGS.get(this._reading) ?? null;
        if (target === null || (!TABLET && phoneTurn(target, this._naturalLandscape) === 2))
            return null;
        return target;
    }

    // the button for the phone as it is held now: none held as the panel is (turned back: gone at once), lying flat or
    // upside down; shown once for each new way it is held
    _offer() {
        if (!this._suggestWatch)
            return;
        const target = this._suggestTarget();
        if (target === null || this._panelNow === null || target === this._panelNow) {
            this._hideSuggestion(false);
            return;
        }
        if (this._offered === target)
            return;
        this._offered = target;
        const {corner, angle} = suggestion(this._panelNow, target);
        this._note(`suggestion: t${this._panelNow} held for t${target}: the button in corner ${corner}`);
        this._button ??= this._makeButton(() => this._tapped());
        this._button.show(corner, angle);
        this._cancelSuggestTimeout();
        this._suggestId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, SUGGEST_MS, () => {
            this._suggestId = 0;
            this._button?.hide(true);
            return GLib.SOURCE_REMOVE;
        });
    }

    // the user's orientation lock changed: turned off (auto-rotate on), a tapped way is forgotten
    _lockChanged() {
        if (this._lockedTo !== null && !userOrientationLock(this._touchscreen)) {
            this._note('the orientation lock off: the way a tap left the panel is forgotten');
            this._lockedTo = null;
        }
        this._syncSuggest();
    }

    // the way a tap on the suggestion turned the panel while the user's orientation lock still holds it, else null
    // (forgotten: the lock turned off while a hold of ours had it, which changes no setting, is seen only here)
    _lockedWay() {
        if (this._lockedTo !== null && !userOrientationLock(this._touchscreen))
            this._lockedTo = null;
        return this._lockedTo;
    }

    // the button (rotatebutton.js): ONTAP() on a tap
    _makeButton(onTap) {
        return new RotateButton(onTap);
    }

    _hideSuggestion(fade) {
        this._cancelSuggestTimeout();
        this._button?.hide(fade);
    }

    _cancelSuggestTimeout() {
        if (this._suggestId)
            GLib.source_remove(this._suggestId);
        this._suggestId = 0;
    }

    // The button tapped: the panel turned the way the phone is held, at once, as the sensor turns a panel that follows
    // it; the orientation lock stays on and holds it there
    _tapped() {
        const target = this._suggestWatch ? this._suggestTarget() : null;
        this._hideSuggestion(false);
        if (target === null || target === this._panelNow)
            return;
        this._offered = target;
        // the lock holds it there from now on, for every app that follows the phone; a phone's upright is no hold
        const turn = TABLET ? target : phoneTurn(target, this._naturalLandscape);
        this._lockedTo = !TABLET && turn === NORMAL ? null : turn;
        this._note(`suggestion: tapped, to t${target}; the orientation lock stays on${
            this._lockedTo === null ? '' : ` and holds ${turnName(this._lockedTo)} for apps`}`);
        this._turnQueue = this._turnQueue.then(() => this._turnTo(target, true)).catch(e =>
            logError(e, 'vibeos: turning the panel to the rotation suggestion'));
    }

    // mutter's tracking, held or let go: with its own call where mutter exports it (VibeOS's mutter patch 0004),
    // else with GNOME's orientation lock
    _inhibit(held) {
        if (!this._canInhibit) {
            if (!this._warned)
                log('vibeos: mutter does not export its orientation tracking inhibit: the panel is held upright ' +
                    'with the orientation lock');
            this._warned = true;
            if (held)
                this._holdLock();
            else
                this._releaseLock();
        } else if (held) {
            this._sensor.inhibit_tracking();
        } else {
            this._sensor.uninhibit_tracking();
        }
    }

    _holdLock() {
        if (lockHolders.has(this))
            return;
        if (!lockHolders.size) {
            userLock = this._touchscreen.get_boolean(LOCK_KEY);
            writeSavedLock(userLock);
        }
        lockHolders.add(this);
        this._touchscreen.set_boolean(LOCK_KEY, true);
    }

    _releaseLock() {
        if (!lockHolders.delete(this) || lockHolders.size)
            return;
        this._touchscreen.set_boolean(LOCK_KEY, userLock);
        dropSavedLock();
    }

    _cancelResync() {
        if (this._resyncId)
            GLib.source_remove(this._resyncId);
        this._resyncId = 0;
    }

    destroy() {
        this._destroyed = true;
        for (const id of [...this._waits.keys()])
            this.cancelWait(id);
        this._cancelResync();
        if (this._syncId)
            GLib.source_remove(this._syncId);
        this._syncId = 0;
        if (this._settleId)
            GLib.source_remove(this._settleId);
        this._settleId = 0;
        this._setStarting(null);
        this._turns?.watch.stop();
        this._turns = null;
        this._suggestWatch?.stop();
        this._suggestWatch = null;
        this._cancelSuggestTimeout();
        this._button?.destroy();
        this._button = null;
        this._touchscreen.disconnectObject(this);
        this._power?.disconnectObject(this);
        if (this._turnSettleId)
            GLib.source_remove(this._turnSettleId);
        this._turnSettleId = 0;
        dropCover();
        Shell.AppSystem.get_default().disconnectObject(this);
        global.backend.get_monitor_manager().disconnectObject(this);
        this._sensor.disconnectObject(this);
        // mutter's own turns back (this one's handlers are gone: unholding matches every handler of the signal)
        for (const signalId of ['orientation-changed', 'sensor-active'])
            GObject.signal_handlers_unblock_matched(this._sensor, {signalId});
        // and its handlers of the accelerometer's going: told once how it is now
        if (this._accelPassId)
            GLib.source_remove(this._accelPassId);
        this._accelPassId = 0;
        if (this._accelId) {
            this._sensor.disconnect(this._accelId);
            this._accelId = 0;
            GObject.signal_handlers_unblock_matched(this._sensor, ACCEL_NOTIFY);
            this._sensor.notify('has-accelerometer');
        }
        Main.layoutManager.disconnectObject(this);
        this._keyguard?.disconnectObject(this);
        this._prompts?.disconnectObject(this);
        this._prompts = null;
        global.display.disconnectObject(this);
        global.window_manager.disconnectObject(this);
        if (TAGS) {
            for (const win of global.display.list_all_windows())
                win.disconnectObject(this);
        }
        if (this._held)
            this._inhibit(false);
        this._held = false;
    }
}
