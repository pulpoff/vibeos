// The lock screen's sounds on a tablet, as LineageOS plays them there (SystemUI's KeyguardViewMediator playSounds): its
// Lock.ogg as the tablet locks and its Unlock.ogg as the user unlocks it, vibeos-sounds' ($datadir/sounds/vibeos/ui).
// Settings > Sound and vibration > Screen locking sound turns both off (vibeos.Shell lockscreen-sounds, on by default,
// as Android's lockscreen_sounds_enabled). Until the user sets it the switch is the device's: on a tablet, off on a phone
// (owner, 2026-11-30: tablets only; 2026-12-13: a phone's owner can turn them on).
//
// When: as Android decides, at the moment the lock or the unlock is decided, not when its animation is over:
//  - the lock sound as the screen starts going to sleep with a lock (the power key, the screen timeout, the cover
//    closing), at the start of its 500 ms fade: power.js's 'state-changed' with a lock pending (a sleep by the power
//    key while its double press opens an app locks once the screen is dark) or keyguard.js's `showing` turning true
//    in the sleep itself (Android: onStartedGoingToSleep with a lock pending). A lock with the screen staying on (the
//    screen saver's Lock, the power menu's Lockdown) sounds as `showing` turns true.
//  - the unlock sound as the lock screen starts going away (keyguard.js's 'unlocking', the right PIN, pattern or a
//    swipe with no secret, at the start of its 500 ms animation), with the screen on (Android's
//    onKeyguardExitFinished, mShowing && mDeviceInteractive).
//  - neither for the lock the session starts in (boot, a login, the shell starting again: the extension locks at start,
//    and started() comes after that lock); for the screen waking to the lock screen, or going off over it (showing
//    stays true); for an app's window over the lock screen (an alarm, a call: still locked); and a lock or an unlock
//    sounds once: a sound still playing stops when the next one starts (Android's SoundPool of one stream). A lock
//    sounded at a sleep's start and then taken back (the double press opened its app first) sounds no unlock.
//
// Held ready (readysound.js: a GStreamer stream made, linked and paused on its first sample), so that the sound starts
// in the output's next cycle: the lock sound while the screen is on and unlocked, the unlock sound while the screen is
// on over the lock screen. Neither while the screen is off: both are let go as it goes off (a sound playing plays to
// its end) and made again as it comes on. A paused stream keeps no output running. Made from an idle, never inside a
// lock, an unlock or an animation's frame; and only where they can play (a tablet, the switch on, the file there).
// Before 0.1.8 they waited for the end of the fade and of the unlock's animation, and then for a stream made at that
// moment, which libcanberra made with the shell's main loop standing still: on the Tab S5e a sound about 1 s late,
// the screen black or the home screen up before it.
//
// A tablet: units.js's rule, a smallest width of 600 dp or more, of the device's own panel (deviceIsTablet()), so a
// phone docked to a TV stays a phone. Asked at each lock and unlock: a display-size change can make one the other.
//
// How loud: Android's config_lockSoundVolumeDb, -6 dB under the UI sounds' stream (SoundPool's volume 10^(-6/20) on
// it), here the stream's own volume (pulsesink's, as libcanberra's canberra.volume was), an event stream as the shell's
// other sounds. Nothing here sets an output's volume or moves a stream.
//
// Silent, as the notifications' sounds are (notifysound.js quiet()): in feedbackd's Vibrate and Mute modes, in Do Not
// Disturb, during a call, a ringing one too; and as the keyboard's click is (sounds.js silence()): while the output or
// the event stream is muted or at zero (Android: the UI sounds' stream muted). Asked as it plays; and without
// GStreamer (gir1.2-gstreamer-1.0, gstreamer1.0-plugins-base and -good), which the extension recommends.
//
// Nothing here keeps the device awake: no inhibitor, no timer once the sound is sent, and a sleep that comes while it
// plays does not wait for it (VibeOS's sleep daemons suspend once nothing has played for seconds: the S5e 120 s after
// its panel went off).
//
// The flag file $XDG_RUNTIME_DIR/vibeos-sound-log (or VIBEOS_SOUND_LOG=1) logs each one, as sounds.js's sounds.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';

import {FlagFile} from './flagfile.js';
import {quiet} from './notifysound.js';
import {PulseConnection, ReadySound, loadGst} from './readysound.js';
import {SCHEMA, silence} from './sounds.js';

export const LOCK_SOUNDS_KEY = 'lockscreen-sounds';
// Android's config_lockSoundVolumeDb (frameworks/base, core/res/res/values/config.xml)
export const LOCK_SOUND_DB = -6;
export const LOCK = 'lock';
export const UNLOCK = 'unlock';

const FILES = {[LOCK]: 'Lock.ogg', [UNLOCK]: 'Unlock.ogg'};
const NAMES = {[LOCK]: 'Screen lock', [UNLOCK]: 'Screen unlock'};
const FEEDBACKD_SCHEMA = 'org.sigxcpu.feedbackd';
const DESKTOP_NOTIFICATIONS = 'org.gnome.desktop.notifications';

// vibeos-sounds' file for @what (LOCK or UNLOCK) in @dirs (data dirs, the first that has it), or null
export function lockSoundFile(what, dirs = GLib.get_system_data_dirs()) {
    for (const dir of dirs) {
        const path = GLib.build_filenamev([dir, 'sounds', 'vibeos', 'ui', FILES[what]]);
        if (GLib.file_test(path, GLib.FileTest.IS_REGULAR))
            return path;
    }
    return null;
}

// the stream of @what: an event sound (the role the shell's other sounds play in), with its own event id and name
// (pulsesink names the stream "Playback Stream" whatever the properties say)
export function lockSoundProps(what) {
    return {
        'event.id': `vibeos-${what}`,
        'media.role': 'event',
        'media.name': NAMES[what],
    };
}

// the stream's volume, linear: LOCK_SOUND_DB (10^(-6/20), 0.501)
export const LOCK_SOUND_VOLUME = 10 ** (LOCK_SOUND_DB / 20);

// whether the lock sounds are on: the user's value when there is one (a key's default in a schema cannot depend on the
// device), else the device's, on for a tablet and off for a phone; Settings reads it the same way
export function lockSoundsOn(settings, tablet) {
    const user = settings?.get_user_value(LOCK_SOUNDS_KEY) ?? null;
    return user ? user.get_boolean() : tablet;
}

// why a lock or unlock sound is not played, or null. @enabled the switch (lockSoundsOn), @profile feedbackd's, @dnd
// Do Not Disturb, @inCall, @streams the streams it would play on (each with is_muted and volume)
export function lockSilence({enabled, profile = 'full', dnd = false, inCall = false, streams = []}) {
    if (!enabled)
        return 'switched off';
    return quiet({profile, dnd, inCall}) ?? silence({profile, inCall, streams});
}

export class LockSounds {
    // Everything but @keyguard can be replaced, for the tests: @keyguard keyguard.js's Keyguard (showing, 'changed',
    // 'unlocking'); @power power.js's Power (interactive, lockPending, 'state-changed'), or null (a screen always on);
    // @sounds sounds.js's Sounds ({inCall, streams()}); @settings vibeos.Shell's; @notifications
    // org.gnome.desktop.notifications'; @feedbackd feedbackd's; @tablet () => whether the device is a tablet; @dirs the
    // data dirs; @log a function that takes a line; @maker {connect() => {ok, destroy()}, make(what, file, log) => a
    // ReadySound (play(done), stop(), ready, over)}, else GStreamer's once it has loaded; false (or no GStreamer): none,
    // silent
    constructor({keyguard, power, sounds, settings, notifications, feedbackd, tablet, dirs, log, maker} = {}) {
        const source = Gio.SettingsSchemaSource.get_default();
        const lookup = id => source?.lookup(id, true) ? new Gio.Settings({schema_id: id}) : null;
        this._keyguard = keyguard;
        this._power = power ?? null;
        this._sounds = sounds;
        this._settings = settings === undefined ? lookup(SCHEMA) : settings;
        this._notifications = notifications === undefined ? lookup(DESKTOP_NOTIFICATIONS) : notifications;
        this._feedbackd = feedbackd === undefined ? lookup(FEEDBACKD_SCHEMA) : feedbackd;
        this._tablet = tablet ?? (() => false);
        this._dirs = dirs ?? null;
        this._flag = log ? null : new FlagFile('vibeos-sound-log');
        this._log = log ?? (line => {
            if (this._flag.on || GLib.getenv('VIBEOS_SOUND_LOG'))
                console.log(`vibeos-sound: ${line}`);
        });
        this._started = false;
        this._destroyed = false;
        this._locked = !!keyguard.showing;
        this._awake = this._interactive();
        this._ahead = false;            // the lock sound went at a sleep's start, its lock still to come
        this._held = {[LOCK]: null, [UNLOCK]: null};
        this._playing = null;
        this._connection = null;        // the pulse server's connection, held while sounds are
        this._holdId = 0;               // the idle that makes the sounds to hold
        this._maker = maker || null;
        this._noMaker = maker === false;
        this._loading = false;
        this._changedId = keyguard.connect('changed', () => this._sync());
        this._unlockingId = keyguard.connect('unlocking', () => this._unlocking());
        this._powerId = this._power?.connect('state-changed', () => this._powerChanged()) ?? 0;
        this._settingsId = this._settings?.settings_schema?.has_key(LOCK_SOUNDS_KEY)
            ? this._settings.connect(`changed::${LOCK_SOUNDS_KEY}`, () => this._syncHeld()) : 0;
    }

    // The lock the session starts in is behind (extension.js calls this after it): from now on a lock or an unlock
    // sounds
    started() {
        if (this._destroyed)
            return;
        this._started = true;
        this._locked = !!this._keyguard.showing;
        this._syncHeld();
    }

    get _dataDirs() {
        return this._dirs ?? GLib.get_system_data_dirs();
    }

    _interactive() {
        return this._power ? !!this._power.interactive : true;
    }

    _enabled() {
        const s = this._settings;
        return lockSoundsOn(s?.settings_schema?.has_key(LOCK_SOUNDS_KEY) ? s : null, this._tablet());
    }

    // keyguard.js's 'changed': a lock as it shows (one that sounded at its sleep's start, not again); an unlock that
    // did not say 'unlocking' first sounds as the lock screen has gone
    _sync() {
        if (this._destroyed)
            return;
        const locked = !!this._keyguard.showing;
        if (locked !== this._locked) {
            this._locked = locked;
            if (locked && this._ahead)
                this._ahead = false;
            else if (this._started)
                this._sound(locked ? LOCK : UNLOCK);
        }
        this._syncHeld();
    }

    // keyguard.js's 'unlocking': the lock screen starts going away, the unlock decided
    _unlocking() {
        if (this._destroyed || !this._locked)
            return;
        this._locked = false;
        this._ahead = false;
        if (this._started)
            this._sound(UNLOCK);
        this._syncHeld();
    }

    // power.js's 'state-changed': a sleep starting with its lock still to come sounds now; a wake ends that
    _powerChanged() {
        if (this._destroyed)
            return;
        const awake = this._interactive();
        if (awake !== this._awake) {
            this._awake = awake;
            if (awake)
                this._ahead = false;
            else if (this._started && !this._locked && !this._keyguard.showing && this._power?.lockPending)
                this._sound(LOCK, true);
        }
        this._syncHeld();
    }

    _sound(what, ahead = false) {
        const t0 = GLib.get_monotonic_time();
        // one at a time: whatever plays stops (a lock the unlock comes right after)
        this._stopPlaying();
        let reason = null;
        if (what === UNLOCK && !this._interactive())
            reason = 'screen off';
        reason ??= lockSilence({
            enabled: this._enabled(),
            profile: this._feedbackd?.get_string('profile') ?? 'full',
            dnd: this._notifications ? !this._notifications.get_boolean('show-banners') : false,
            inCall: this._sounds.inCall,
            streams: this._sounds.streams(),
        });
        const file = reason ? null : lockSoundFile(what, this._dataDirs);
        if (!reason && !file)
            reason = 'not installed';
        if (!reason && !this._maker)
            reason = this._noMaker ? 'no GStreamer' : 'GStreamer not loaded yet';
        // the lock to come is this one: it does not sound again as it shows
        if (ahead)
            this._ahead = true;
        if (reason) {
            this._log(`${what} t=${t0} silent (${reason})`);
            return;
        }
        let sound = this._held[what];
        this._held[what] = null;
        const how = sound?.ready ? 'ready' : sound && !sound.over ? 'held, not ready yet' : 'made now';
        if (!sound || sound.over) {
            this._connect();
            sound = this._make(what, file);
        }
        if (!sound) {
            this._log(`${what} t=${t0} not sent`);
            return;
        }
        this._playing = sound;
        const sent = sound.play(error => {
            if (this._playing === sound)
                this._playing = null;
            this._log(`${what} t=${t0} done t=${GLib.get_monotonic_time()}${error ? ` (${error.message})` : ''}`);
            // a server gone: its connection too, made again with the next sounds
            if (error && error.message !== 'stopped')
                this._disconnect();
            this._scheduleHold();
        });
        this._log(`${what} t=${t0} play ${sent ? 'sent' : 'not sent'} (${how}${ahead ? ', the sleep\'s start' : ''}) ` +
            `${file} t=${GLib.get_monotonic_time()}`);
    }

    _stopPlaying() {
        const playing = this._playing;
        this._playing = null;
        playing?.stop();
    }

    // GStreamer, loaded once where the sounds can play (a tablet, the switch on), after the start: a phone never loads
    // it, and its first load (which can scan the plugins after an update) is not in the extension's enable()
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
                make: (what, file, line) => new ReadySound(Gst, file,
                    {props: lockSoundProps(what), volume: LOCK_SOUND_VOLUME, log: line}),
            };
            this._syncHeld();
        });
    }

    // Which sounds are held ready now: null where none can play (the switch off, no GStreamer: the
    // connection goes too); else the lock sound while the screen is on and unlocked, the unlock sound while it is on
    // over the lock screen, and neither while it is off (the connection stays, so that making them again as it comes
    // on waits for no server)
    _wanted() {
        if (this._destroyed || !this._started || !this._enabled())
            return null;
        if (!this._maker) {
            this._loadMaker();
            return null;
        }
        const on = this._interactive();
        const showing = !!this._keyguard.showing;
        return {[LOCK]: on && !this._locked && !showing, [UNLOCK]: on && this._locked && showing};
    }

    // let go of what is no longer wanted at once; what is, made from an idle
    _syncHeld() {
        const wanted = this._wanted();
        for (const what of [LOCK, UNLOCK]) {
            const held = this._held[what];
            if (held && (!wanted?.[what] || held.over)) {
                this._held[what] = null;
                held.stop();
                this._log(`${what} let go`);
            }
        }
        if (!wanted)
            this._disconnect();
        else if (!this._connection?.ok || wanted[LOCK] && !this._held[LOCK] || wanted[UNLOCK] && !this._held[UNLOCK])
            this._scheduleHold();
    }

    _scheduleHold() {
        if (this._holdId || this._destroyed)
            return;
        this._holdId = GLib.idle_add(GLib.PRIORITY_DEFAULT_IDLE, () => {
            this._holdId = 0;
            this._hold();
            return GLib.SOURCE_REMOVE;
        });
    }

    _hold() {
        const wanted = this._wanted();
        if (!wanted) {
            this._disconnect();
            return;
        }
        // the connection from the start, so that the first sound to hold does not wait for it at a wake
        this._connect();
        for (const what of [LOCK, UNLOCK]) {
            if (!wanted[what] || this._held[what])
                continue;
            const file = lockSoundFile(what, this._dataDirs);
            if (!file || !this._connect())
                continue;
            this._held[what] = this._make(what, file);
            if (this._held[what])
                this._log(`${what} held`);
        }
    }

    // the pulse server's connection, held while sounds are (readysound.js PulseConnection), or false when there is none
    _connect() {
        if (!this._connection?.ok) {
            this._connection?.destroy();
            try {
                this._connection = this._maker.connect();
            } catch (e) {
                this._connection = null;
                console.warn(`vibeos: the lock sounds' connection: ${e.message}`);
            }
        }
        return !!this._connection?.ok;
    }

    _disconnect() {
        this._connection?.destroy();
        this._connection = null;
    }

    _make(what, file) {
        let sound = null;
        try {
            sound = this._maker.make(what, file, line => this._log(`${what} ${line}`));
        } catch (e) {
            console.warn(`vibeos: the ${what} sound: ${e.message}`);
        }
        // one that failed as it was made (a server gone since the connection was made): the connection goes too, and
        // the next sound connects again
        if (!sound || sound.over)
            this._disconnect();
        return sound;
    }

    destroy() {
        this._destroyed = true;
        this._stopPlaying();
        for (const what of [LOCK, UNLOCK]) {
            this._held[what]?.stop();
            this._held[what] = null;
        }
        this._disconnect();
        if (this._holdId)
            GLib.source_remove(this._holdId);
        this._holdId = 0;
        for (const [object, id] of [[this._keyguard, this._changedId], [this._keyguard, this._unlockingId],
            [this._power, this._powerId], [this._settings, this._settingsId]]) {
            if (id)
                object.disconnect(id);
        }
        this._changedId = this._unlockingId = this._powerId = this._settingsId = 0;
        this._flag?.destroy();
    }
}
