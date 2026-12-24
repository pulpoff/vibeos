// The screen on and off: the power key, the double tap, the screen timeout,
// the always-on display, and the session's org.gnome.ScreenSaver.
//
// Awake, the screen shows the shell. Asleep, the lock screen is up behind a black layer over everything, and the
// panel is in its low power mode; with the AOD on (vibeos.Shell aod), that layer shows the AOD (aod.js), the time
// drawn by the shell or a panel's clock of its own. The display is never turned off: the S10e's DSI link cannot be
// brought back up once it went down, so mutter keeps the outputs on whatever gnome-settings-daemon asks of them
// (power-save-blocked, patches/mutter/0002) and "off" is a black frame at the panel's lowest brightness.
//
// org.gnome.ScreenSaver is active while asleep, as Phosh had it: s10e-sleepd suspends the phone then, and
// gnome-settings-daemon's blank, which follows it, is refused by mutter.
//
// A panel without a low power mode (the POCO's, a tablet's) has its outputs off for real while asleep, and they are
// the shell's alone until it wakes: whatever else turns them on meanwhile (gnome-settings-daemon at a charger in or
// out, at any input, at a resume) is put back before a frame reaches the panel (_powerSaveChanged).
//
// A charger in or out with the screen off leaves it as it was, on every device (owner, 12-23: "phone should not react
// with screen, only the gnome sound"): no charging animation then (_playCharge), only gnome-settings-daemon's
// power-plug or power-unplug sound (chargesound.js). The AOD's own rule stays: a panel without a low power mode shows
// it only on a charger, when it is on (_aodWanted).
//
// With a TV or monitor on beside the phone (one it was unlocked with: tvhold.js), the screen off is the phone's own
// panel alone (owner, 12-05: "no change, just switch off the phone panel"): black over the panel and its low power
// mode where it has one, no outputs off, no screen saver active (a suspended phone drops the TV), no grab (the TV's
// mouse and keyboard work on), and the screen timeout counts again, as the TV no longer goes down with the panel.
// The TV gone while the panel is off: the whole sleep, as without one.
//
// At the ear in a call the screen goes off as on Android (owner, 12-24; proximity.js decides when): cover() puts the
// same black layer up, with its grab, so that a cheek presses nothing, and the panel's low power mode or its outputs
// off as a sleep has them, but nothing locks, org.gnome.ScreenSaver stays inactive and the shell stays awake (the
// volume keys set the call's volume). cover(false) brings the screen back at once, as it was. The power key on a covered
// screen is a wake: the screen comes back and the sensor is not followed until it reads far again (Android 11's
// PowerManagerService.interceptPowerKeyDown); its press neither sleeps nor opens the power menu. The screen timeout
// does not count while covered, as Android keeps the phone awake while its proximity sensor reads near
// (PowerManagerService.isBeingKeptAwakeLocked, mProximityPositive): a call at the ear longer than the timeout still
// comes back lit and unlocked, and the whole timeout counts again from then. A sleep while covered (another way in)
// takes the layer over as any sleep, and a far reading then wakes nothing.
//
// Every lock is the VibeOS keyguard's. GNOME Shell's own screen shield still runs under the extension, and each of
// its ways in (logind's Lock signal, `loginctl lock-session`, the shell's lock action, its org.gnome.ScreenSaver, the
// session going idle) built GNOME's own lock screen: an UnlockDialog under the keyguard, with the top modal grab, so
// that no touch reached the keyguard any more (the S20, 11-30 20:30: woken, the lock screen took no touch; "incorrect
// pop" from that UnlockDialog as the shell ended). holdShellLock() sends them all to the keyguard and keeps
// org.gnome.ScreenSaver ours, from the first Power to the end of the shell: a disable and enable of the extension
// leaves no moment where the shell's own object or shield could come back.
import Clutter from 'gi://Clutter';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import St from 'gi://St';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';
import * as Signals from 'resource:///org/gnome/shell/misc/signals.js';

import {Aod, Panel} from './aod.js';
import {MiuiCharge} from './chargemiui.js';
import {OneUiCharge} from './chargeoneui.js';
import {IdleInhibitors, serveScreenSaver} from './idleinhibit.js';
import {keyRepeat} from './keyrepeat.js';
import {HardwareKeys} from './keys.js';
import {animate, bezier, LINEAR} from './motion.js';
import {displayConfig, STATE_TYPE} from './rotation.js';
import {panelIndex} from './screens.js';
import {chargeLook} from './shellthemes.js';
import {geometry, TABLET} from './units.js';

Gio._promisify(Gio.DBusProxy.prototype, 'call');

export const State = {AWAKE: 'awake', DOZING: 'dozing', ASLEEP: 'asleep'};

// the phone's own screen, whichever display is the main one
function phoneMonitor() {
    return Main.layoutManager.monitors?.[panelIndex()] ?? Main.layoutManager.primaryMonitor;
}

// going to sleep, the AOD (or black) fades in over the screen; waking from the AOD it fades out the same way, and from
// black the wake-up scrim fades out over WAKE_FROM_OFF_MS, decelerating
const SLEEP_MS = 500;
const WAKE_FROM_AOD_MS = 500;
const WAKE_FROM_OFF_MS = 667;
// at the ear (cover): black at once, and the panel's low power mode or its outputs off with it, as Android turns the
// screen off for the proximity sensor without its fade (an 80 ms fade put the panel into its low power mode 274 ms
// after near on the S10e, 12-24); the screen back from it quickly, visible from the first frame of the fade
const COVER_MS = 0;
const UNCOVER_MS = 150;
const DECELERATE = t => 1 - (1 - t) * (1 - t);
// the lock screen's and the bouncer's own screen timeout: shorter than the session's, nobody is using the phone
const KEYGUARD_TIMEOUT_MS = 10000;
// a press of the power key held this long is a long press: the power menu, or Vibe (Agent) listens from then on
// (vibeos.Shell power-key-hold, keylaunch.js)
const LONG_PRESS_MS = 500;
// a press whose down comes less than this after a short press's down is a double press (keylaunch.js), as Android's
// GestureLauncherService counts one, down to down
const DOUBLE_PRESS_MS = 300;
// a sleep this soon after waking is taken as a bounce of the key. The tablet's panel lights about half a second after
// the wake: a press made then, by someone who saw nothing happen yet (a wake held for the floor below shows nothing
// for up to a second and a half), turned it straight off again (11-20), so there a press counts only once it is lit.
const MIN_AWAKE_MS = TABLET ? 1000 : 300;
// The tablet's panel hung for good when it was turned on again 0.64 s after it went off, and came back from 1.2 s
// and 2.2 s (Galaxy Tab S5e, 11-19): a wake sooner than this after its outputs went off waits until then. It counts
// from mutter putting the outputs in power save, about 0.2 s after they were asked to go off.
const WAKE_FLOOR_MS = 1500;
// org.gnome.Mutter.DisplayConfig's PowerSaveMode (META_POWER_SAVE_ON, META_POWER_SAVE_OFF)
const POWER_SAVE_ON = 0;
const POWER_SAVE_OFF = 3;
// the stage's frames held while the outputs that are off may have been turned on by someone else (_powerSaveChanged)
// are let go after this at the latest; the hold normally lasts two D-Bus round trips
const FRAME_HOLD_MS = 1000;

const SCREENSAVER_IFACE = `<node>
  <interface name="org.gnome.ScreenSaver">
    <method name="Lock"/>
    <method name="GetActive"><arg name="active" direction="out" type="b"/></method>
    <method name="SetActive"><arg name="value" direction="in" type="b"/></method>
    <method name="GetActiveTime"><arg name="value" direction="out" type="u"/></method>
    <signal name="ActiveChanged"><arg name="new_value" type="b"/></signal>
    <signal name="WakeUpScreen"/>
  </interface>
</node>`;

// feedbackd's shortest tick, as the back gesture's
function haptic() {
    Gio.DBus.session.call('org.sigxcpu.Feedback', '/org/sigxcpu/Feedback', 'org.sigxcpu.Feedback',
        'TriggerFeedback', new GLib.Variant('(ssa{sv}i)', ['vibeos.Shell', 'button-released', {}, -1]),
        null, Gio.DBusCallFlags.NONE, -1, null, null);
}

// GNOME's lock entries, held for the life of the shell (holdShellLock): the Power that answers them (null between a
// disable and the next enable), org.gnome.ScreenSaver's object and name, the screen shield that is held
const held = {power: null, dbus: null, nameId: 0, shield: null};

// org.gnome.ScreenSaver's methods, for whichever Power is up. Between a disable and the next enable: not active, and a
// Lock is the lock every enable starts in (extension.js)
const screenSaver = {
    Lock() {
        held.power?.Lock();
    },
    GetActive() {
        return held.power?.GetActive() ?? false;
    },
    SetActive(value) {
        held.power?.SetActive(value);
    },
    GetActiveTime() {
        return held.power?.GetActiveTime() ?? 0;
    },
};

// GNOME Shell's screen shield (ui/screenShield.js), each way into its own lock screen sent to the keyguard: lock() (from
// logind's Lock signal, the lock action, its D-Bus object, a restart's re-lock), activate() and showDialog(); the idle
// lightbox (_onStatusChanged) does nothing, and no UnlockDialog of its own is ever made (_ensureUnlockDialog). logind's
// Unlock (deactivate()) is the keyguard's to refuse: a secret or a swipe is the only way off the lock screen, as on
// Android, where nothing unlocks the keyguard for an app. On the instance, as the shell calls them through `this`.
function holdShield(shield) {
    if (!shield || held.shield === shield)
        return;
    held.shield = shield;
    const toKeyguard = why => () => {
        log(`vibeos: GNOME's lock (${why}) on the VibeOS lock screen`);
        held.power?.lockFromShell();
    };
    shield.lock = toKeyguard('lock');
    shield.activate = toKeyguard('activate');
    shield.showDialog = toKeyguard('dialog');
    shield.deactivate = () => log("vibeos: logind's Unlock refused: only the lock screen's secret or swipe unlocks");
    shield._onStatusChanged = () => {};
    shield._ensureUnlockDialog = () => false;
}

// Once for the shell: the shell's org.gnome.ScreenSaver object steps aside for good (Debian's GNOME Shell exports its
// shield's own there, shellDBus.js ScreenSaverDBus, and a second export fails), ours takes the path and the name, and
// the shield's ways in go to the keyguard
function holdShellLock() {
    holdShield(Main.screenShield);
    if (held.dbus)
        return;
    const shell = Main.screenShield?._screenSaverDBus?._dbusImpl ?? null;
    if (shell?.get_object_path?.())
        shell.unexport();
    held.dbus = Gio.DBusExportedObject.wrapJSObject(SCREENSAVER_IFACE, screenSaver);
    held.dbus.export(Gio.DBus.session, '/org/gnome/ScreenSaver');
    held.nameId = Gio.bus_own_name_on_connection(Gio.DBus.session, 'org.gnome.ScreenSaver',
        Gio.BusNameOwnerFlags.REPLACE, null, null);
}

function vibeosSettings() {
    const schema = Gio.SettingsSchemaSource.get_default()?.lookup('vibeos.Shell', true);
    return schema ? new Gio.Settings({settings_schema: schema}) : null;
}

export class Power extends Signals.EventEmitter {
    // @keyguard: a ScreenLock (screenlock.js): lock() as the screen goes off, .showing; GNOME Shell's own shield and
    // org.gnome.ScreenSaver are held only when it has ownsShellLock. @state: the SystemState; @menu: the power
    // menu a long press opens, or power and volume up together (@chord)
    constructor(keyguard, state, menu, chord) {
        super();
        this._keyguard = keyguard;
        this._menu = menu;
        this._chord = chord;
        if (chord)
            chord.onPowerMenu = () => this._chordMenu();
        this._longPressId = 0;
        this._agentHeld = false;    // the key held now has Agent listening (keylaunch.js hold): its up lets go
        // keylaunch.js's KeyLaunch, set by the extension: what a double press of the key opens
        this.doublePress = null;
        // sidefps.js's, set by the extension: a function that takes a short press which would turn the screen off,
        // true when it did (a fingerprint being set up on the sensor in the key)
        this.takeShortPress = null;
        this._tapAt = 0;            // the last short press's down (the event's time, ms), for a double press
        this._doublePressed = false;// the press held now was a double press: its up does nothing
        this._lockId = 0;           // a sleep's lock that waits for the screen to be dark (_lockWhenDark)
        this._state = State.AWAKE;
        this._sleptAt = 0;
        this._wokeAt = GLib.get_monotonic_time();
        this._besideTv = false;     // this sleep is the panel's alone: a TV on beside it
        this._covered = false;      // the screen off at the ear, the shell awake (cover)
        // proximity.js's, set by it: told of a press of the power key on a covered screen, which uncovered it
        this.coveredPress = null;

        this._vibeos = vibeosSettings();
        this._session = new Gio.Settings({schema_id: 'org.gnome.desktop.session'});
        this._vibeos?.connectObject('changed', () => this._syncTimeout(), this);
        this._session.connectObject('changed::idle-delay', () => this._syncTimeout(), this);

        // mutter keeps the outputs on (see above)
        this._monitors = global.backend.get_monitor_manager();
        this._monitors.power_save_blocked = true;
        this._framesHeld = null;    // the stage's frame clocks held (_holdFrames)
        this._framesDark = false;   // ... all of them: no frame drawn while they are
        this._holdId = 0;
        this._modeCheck = 0;        // the latest read of the power save mode (_powerSaveChanged)
        this._putBack = false;      // ours put back to off after someone else's "on", the panel dark all along
        this._watchPowerSave();
        this._panel = new Panel();
        // whatever a shell that crashed asleep left behind
        this._panel.lowPower(false);
        this._panel.wakeGesture(false);

        // over everything, uiGroup's last: the AOD, or black, on the phone's own screen
        const monitor = phoneMonitor();
        this.layer = new St.Widget({
            name: 'vibeosScreenOff',
            style: 'background-color: black;',
            reactive: true,
            visible: false,
            opacity: 0,
            x: monitor.x,
            y: monitor.y,
            width: monitor.width,
            height: monitor.height,
        });
        this._aod = new Aod(this._panel, state);
        this.layer.add_child(this._aod);
        // the charging animation (Settings > Home screen > Themes > Charging), over the lit lock screen (_playCharge)
        this._charge = new MiuiCharge();
        this._chargeBar = new OneUiCharge();
        this._chargeNow = null;     // the one of the two that was played last
        this.layer.add_child(this._charge.actor);
        this.layer.add_child(this._chargeBar.actor);
        this._chargeOver = false;   // it plays over the lock screen of a lit screen (the layer comes up for it)
        this.layer.connectObject('touch-event', () => this._chargeTouched(), 'button-press-event',
            () => this._chargeTouched(), this);
        // a charger plugged in or out while the screen is off (_syncPlugged)
        this._system = state;
        this._plugged = state?.battery.plugged ?? false;
        this._plugWaitId = 0;
        state?.connectObject('changed', () => this._syncPlugged(), this);
        // the screen as it is turned now: a layer left the size it was built at covered part of a turned screen
        geometry.connectObject('changed', () => this._fit(), this);

        this._keys = new HardwareKeys({
            onPower: (pressed, time, repeat) => this._powerKey(pressed, time, repeat),
            onWake: () => this._doubleTap(),
        });

        this._idleMonitor = global.backend.get_core_idle_monitor();
        this._idleWatch = 0;
        this._inhibited = false;
        this._watchInhibitors();
        // A display plugged in, anything but the device's own panel: docked. Docked it sleeps when told to (the power
        // key, the cover) and never on a timeout (owner, 11-20): a sleep on a timeout took the TV down with it. A TV
        // beside the phone, a screen of its own, stays on through the panel's sleep: the timeout is back for it
        // (setDisplays).
        this._docked = false;
        this._dockCheck = 0;
        Main.layoutManager.connectObject('monitors-changed', () => this._checkDocked(), this);
        this._checkDocked();
        keyguard.connectObject('changed', () => this._syncTimeout(), this);

        this._watchCover();
        this._exportScreenSaver();
        this._syncTimeout();
    }

    // the displays' hold (tvhold.js): whether a TV is on beside the phone. Set after the keyguard's, so that the
    // TV gone, the black layer's grab goes over the lock screen's.
    setDisplays(hold) {
        this._hold?.disconnectObject(this);
        this._hold = hold;
        hold?.connectObject('changed', () => this._syncTv(), this);
    }

    _syncTv() {
        this._syncTimeout();
        if (this.interactive || !this._besideTv || this._keyguard.tvShown?.())
            return;
        // the TV gone while the panel is off beside it: asleep as without one
        log('vibeos: the TV gone while the screen is off: the whole sleep');
        this._besideTv = false;
        if (!this._grab && this.layer.visible)
            this._grab = Main.pushModal(this.layer, {actionMode: Main.actionMode});
        if (!this._fadeAnim && this._state === State.ASLEEP) {
            this._panel.lowPower(true);
            this._outputsOff(true);
        }
        if (!TABLET)
            this._setActive(true);
    }

    get state() {
        return this._state;
    }

    get interactive() {
        return this._state === State.AWAKE;
    }

    // a sleep's lock waits for the screen to be dark (_lockWhenDark): locksound.js sounds it as the sleep starts
    get lockPending() {
        return !!this._lockId;
    }

    // the screen is off with the AOD on it, from the start of its fade-in to the start of the wake (vibeos.Shell
    // AodShowing, service.js). A panel with a low power mode stays lit for black too, so only this tells them apart
    get aodShowing() {
        return this._state === State.DOZING;
    }

    // --- the keys

    _powerKey(pressed, time, repeat = false) {
        if (repeat) {
            this._powerRepeat();
            return;
        }
        const now = GLib.get_monotonic_time();
        // the event's own time where it has one: the gap between two presses as the keys made it
        const at = time || now / 1000;
        if (pressed && this._isDoublePress(at)) {
            this._doublePressDown(now);
            return;
        }
        // a covered screen (at the ear) is dark: its press is a wake, as from a sleep
        const dark = !this.interactive || this._covered;
        // Vision help: any press after a short one, too late for a double press, takes back that press's hang-up
        // (keylaunch.js shortPress), so a hold that follows never also ends the call (arch-a11y-b3)
        if (pressed)
            this.doublePress?.cancelShortPress?.();
        if (pressed) {
            this._pressedAt = now;
            this._pressedTime = at;
            this._repeated = false;
            // a press with the menu up closes it; the key then does what it would have. First: after the chord, it
            // closed the menu that this very press opened with volume up held (11-24)
            this._menu?.closeNow();
            // with a volume key, a screenshot or the power menu (chord.js); the press then does nothing more
            this._chord?.powerDown(!dark);
            // the key wakes the screen as it goes down, not on its release
            this._wokeByPress = dark;
            if (this._covered)
                this._uncoverByKey();
            else if (this._wokeByPress)
                this.wakeUp('power');
            // ... and held, opens the power menu, or has Agent listen, on after it is let go until the speaker pauses
            // (Settings > System > Gestures > Press & hold power button: the power menu unless Vibe is picked; on a
            // locked phone too, where Agent only reads); either with a long-press tick
            this._cancelLongPress();
            this._longPressId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, LONG_PRESS_MS, () => {
                this._longPressId = 0;
                this._heldLong();
                return GLib.SOURCE_REMOVE;
            });
            return;
        }
        this._cancelLongPress();
        const held = (now - (this._pressedAt ?? now)) / 1000;
        this._pressedAt = null;
        const chord = this._chord?.powerUp();
        // the hold's end: Agent listens on until the speaker pauses, and the key does nothing more
        if (this._agentHeld) {
            this._agentHeld = false;
            this.doublePress?.hold(false);
            return;
        }
        if (this._doublePressed) {
            this._doublePressed = false;
            return;
        }
        // a short press: a second one soon after it is a double press, whatever this one did
        this._tapAt = !chord && held < LONG_PRESS_MS ? this._pressedTime : 0;
        // ... and goes to sleep on its up, if the down did not wake it and the press was short. In Vision help a short
        // press also ends a call that is up and quietens Agent (keylaunch.js), once no second press came for a double
        // press, and whether it woke the screen or not: a blind user cannot know which (after the fingerprint
        // sensor's turn, for a press that did not wake it)
        if (chord || held >= LONG_PRESS_MS)
            return;
        if (this._wokeByPress || (now - this._wokeAt) / 1000 < MIN_AWAKE_MS) {
            this.doublePress?.shortPress?.(DOUBLE_PRESS_MS);
            return;
        }
        if (this.takeShortPress?.())
            return;
        this.doublePress?.shortPress?.(DOUBLE_PRESS_MS);
        this.goToSleep('power');
    }

    // a repeat of the key held down (keyrepeat.js): down still, and a long press waiting for that goes ahead
    _powerRepeat() {
        if (this._pressedAt === null || this._pressedAt === undefined)
            return;
        this._repeated = true;
        this._chord?.powerRepeat();
        if (this._holdDue) {
            this._cancelLongPress();
            this._longPress();
        }
    }

    // LONG_PRESS_MS after the key's down, and no up: a long press, once the key is known to be down still. An up can go
    // missing, and a press whose up never came was a long press to the shell however short it was. So the key must be
    // repeating by now as well (keyrepeat.js), or the press waits for its first repeat; one that is overdue means the
    // key was let go, and the press is no long press. Not for keys that do not repeat, or not until long after, nor
    // with a volume key pressed meanwhile, which mutter repeats instead: the up alone tells then.
    _heldLong() {
        const r = keyRepeat();
        if (!r || this._repeated || r.delay > 2 * LONG_PRESS_MS || this._chord?.volumeSince(this._pressedAt / 1000)) {
            this._longPress();
            return;
        }
        const elapsed = (GLib.get_monotonic_time() - this._pressedAt) / 1000;
        this._holdDue = true;
        this._longPressId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, Math.max(0, r.delay + r.slack - elapsed), () => {
            this._longPressId = 0;
            this._holdDue = false;
            log(`vibeos: power key: no repeat ${r.delay + r.slack} ms after its down, so it was let go and its up lost`);
            return GLib.SOURCE_REMOVE;
        });
    }

    // the key held LONG_PRESS_MS, neither part of a chord nor a double press
    _longPress() {
        if (this._chord?.powerTaken)
            return;
        // the screen may still be dark here (a tablet's wake waits for its floor): Agent listens all the same
        if (this.doublePress?.holdArmed) {
            haptic();
            this._agentHeld = true;
            this.doublePress.hold(true);
            return;
        }
        // the power menu, for the key held with the screen on, the lock screen's too, and never for a press that woke the
        // screen, as Android's default has it (config_supportLongPressPowerWhenNonInteractive)
        if (!this.interactive || this._wokeByPress)
            return;
        haptic();
        this._menu?.open();
    }

    // power and volume up together (chord.js): the power menu, and the key held on does nothing more. Agent, listening
    // since the key was held long enough, stops without acting
    _chordMenu() {
        this._cancelLongPress();
        if (this._agentHeld) {
            this._agentHeld = false;
            this.doublePress?.cancelHold();
        }
        if (!this.interactive)
            return;
        haptic();
        this._menu?.open();
    }

    _cancelLongPress() {
        if (this._longPressId)
            GLib.source_remove(this._longPressId);
        this._longPressId = 0;
        this._holdDue = false;
    }

    // A down within DOUBLE_PRESS_MS of a short press's down, while a double press opens something. The first press
    // already did what a single press does (the screen off or on): the double press takes nothing from it.
    _isDoublePress(at) {
        const gap = at - this._tapAt;
        const tapped = this._tapAt !== 0;
        this._tapAt = 0;
        // gap < 0: the event clock (32-bit ms) wrapped between the presses; a missed double press, never a false one
        return tapped && gap >= 0 && gap < DOUBLE_PRESS_MS && !!this.doublePress?.doublePressArmed;
    }

    // the double press: the screen on, unlocked if the first press's sleep had not locked it yet, and the app; the
    // press neither opens the power menu when held nor sleeps on its up
    _doublePressDown(now) {
        this._pressedAt = now;
        this._doublePressed = true;
        this._cancelLongPress();
        this._chord?.powerDown(false);
        this._menu?.closeNow();
        log('vibeos: power key double press');
        this._cancelLock();
        if (this._covered)
            this._uncoverByKey();
        else if (!this.interactive)
            this.wakeUp('power double press');
        haptic();
        this.doublePress.doublePress();
    }

    _doubleTap() {
        if (!this.interactive && this._vibeos?.get_boolean('double-tap-wake') !== false)
            this.wakeUp('double-tap');
    }

    // --- going to sleep and waking

    get _aodEnabled() {
        return this._vibeos?.get_boolean('aod') ?? false;
    }

    // The AOD where it stays true. A panel with a low power mode (the S10e's) shows it at a few nits, and its sleep
    // daemon wakes the phone at every minute for the time. One without (the S20's) shows it at the backlight's level,
    // and its daemon wakes the phone for it only on a charger (r8s-sleepd aod_clock=charging): on the battery its time
    // and level would stand still for hours, so there it shows none and is black (the owner, 2026-11-29)
    get _aodWanted() {
        return this._aodEnabled && (this._panel.hasLowPower || this._plugged);
    }

    // A charger plugged in or out while the screen is off: its interrupts wake a sleeping phone, and the AOD comes or
    // goes at once, with the time and the level as they are now. Only a panel without a low power mode changes
    _syncPlugged() {
        const plugged = this._system?.battery.plugged ?? false;
        if (plugged === this._plugged)
            return;
        const was = this._plugged;
        this._plugged = plugged;
        this._applyPlugged();
        if (plugged && !was)
            this._playCharge();
    }

    // A charger goes in on the lit lock screen: the ring and beam ("vibeos"), or One UI's bar, whichever the theme is;
    // nothing with "none". The layer comes up over the lock screen for it and goes again once it is over, or at a
    // touch. With the screen off (black, or the AOD on a panel with a low power mode) nothing plays and nothing lights,
    // on every device: the plug sound alone tells of it (owner, 12-23). Until then the screen lit for the animation
    // and went back, on a tablet once its wake floor was over.
    _playCharge() {
        if (this._destroyed || this._besideTv)
            return;
        // at the ear: nothing lights there
        if (this._covered) {
            log('vibeos: a charger went in with the screen off at the ear: no charging animation');
            return;
        }
        if (!this.interactive) {
            log('vibeos: a charger went in with the screen off: no charging animation, the screen left dark');
            return;
        }
        const look = chargeLook();
        if (look === 'none' || !this._keyguard.showing)
            return;
        this._chargeOver = true;
        this._fit();
        this._showLayer();
        this._fade(255, 300, LINEAR);
        log('vibeos: a charger went in: the charging animation');
        this._chargeNow = look === 'oneui' ? this._chargeBar : this._charge;
        this._chargeNow.play(this._system?.battery.level ?? 0, () => this._chargeDone());
    }

    // the animation over the lock screen is over: the layer goes (a sleep or a wake meanwhile stopped it, _stopCharge)
    _chargeDone() {
        if (!this._chargeOver)
            return;
        this._chargeOver = false;
        if (this.interactive && !this._covered)
            this._fade(0, 400, LINEAR, () => this._hideLayer());
    }

    // ended before its time (a wake, a sleep, a touch): what _chargeDone would have put back is the caller's
    _stopCharge() {
        const over = this._chargeOver;
        this._chargeOver = false;
        this._charge.stop();
        this._chargeBar.stop();
        return over;
    }

    _chargeTouched() {
        if (!this._chargeOver || !this._chargeNow?.playing || this._covered)
            return Clutter.EVENT_PROPAGATE;
        this._stopCharge();
        this._fade(0, 300, LINEAR, () => this._hideLayer());
        return Clutter.EVENT_STOP;
    }

    _applyPlugged() {
        const want = this._aodWanted ? State.DOZING : State.ASLEEP;
        if (this.interactive || want === this._state)
            return;
        // a tablet's panel that went off only just now comes back once its wake floor is over, as on a wake
        if (want === State.DOZING && TABLET && this._outputsAreOff && this._floorLeft() > 0) {
            if (!this._plugWaitId) {
                this._plugWaitId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, this._floorLeft(), () => {
                    this._plugWaitId = 0;
                    this._applyPlugged();
                    return GLib.SOURCE_REMOVE;
                });
            }
            return;
        }
        log(`vibeos: ${want === State.DOZING ? 'on a charger: the AOD' : 'on the battery: black'}`);
        this._state = want;
        this._aod.visible = want === State.DOZING;
        if (want === State.DOZING) {
            this._outputsOff(false);
            this._panel.lowPower(false);
            this._aod.prepare();
        } else {
            this._aod.hidden();
        }
        // a sleep's fade still under way ends in the new state by itself (goToSleep)
        if (!this._fadeAnim) {
            if (want === State.DOZING) {
                this._aod.shown();
            } else {
                this._panel.lowPower(true);
                this._outputsOff(true);
            }
        }
        this.emit('state-changed');
    }

    // the layer and the AOD over the whole screen as it is now
    _fit() {
        const monitor = phoneMonitor();
        if (!monitor)
            return;
        this.layer.set_position(monitor.x, monitor.y);
        this.layer.set_size(monitor.width, monitor.height);
        this._aod.fit(monitor);
    }

    goToSleep(reason) {
        if (!this.interactive)
            return;
        // the screen covered at the ear: the sleep takes its layer and grab over, and nothing uncovers it now
        if (this._covered) {
            this._covered = false;
            this._system?.pauseAutoBrightness?.(false);
        }
        this._stopCharge();
        this._besideTv = this._keyguard.tvShown?.() ?? false;
        log(`vibeos: going to sleep (${reason})${this._besideTv ? ': the panel alone, a TV beside it' : ''}`);
        this._fit();
        this._state = this._aodWanted ? State.DOZING : State.ASLEEP;
        this._sleptAt = GLib.get_monotonic_time();
        this._menu?.closeNow();
        // As Android's KeyguardViewMediator has a pending lock: a sleep by the power key, while a double press opens an
        // app, locks once the screen is dark, and a double press before that wakes the phone still unlocked
        if (reason === 'power' && this.doublePress?.doublePressArmed)
            this._lockWhenDark();
        else
            this._keyguard.lock();

        this._aod.visible = this._state === State.DOZING;
        this._aod.prepare();
        this._showLayer();
        this._fade(255, SLEEP_MS, LINEAR, () => {
            // all black or all AOD on the panel: its low power mode, and with it the clock
            if (this._state === State.DOZING) {
                this._aod.shown();
            } else {
                this._panel.lowPower(true);
                this._outputsOff(true);
            }
            this._panel.wakeGesture(this._vibeos?.get_boolean('double-tap-wake') !== false);
        });
        this._syncTimeout();
        // (a tablet's: once its outputs have been off for the wake floor, _outputsOff)
        if (!TABLET)
            this._setActive(true);
        this.emit('state-changed');
    }

    wakeUp(reason) {
        if (this.interactive)
            return;
        // the panel went off only just now: the wake waits for the floor, from any source (one waiting wake stands for
        // every one made meanwhile)
        if (TABLET && this._outputsAreOff) {
            const wait = this._floorLeft();
            if (wait > 0) {
                if (!this._wakeWaitId) {
                    log(`vibeos: waking up (${reason}) in ${wait} ms: the panel went off just now`);
                    this._wakeWaitId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, wait, () => {
                        this._wakeWaitId = 0;
                        this.wakeUp(reason);
                        return GLib.SOURCE_REMOVE;
                    });
                }
                return;
            }
        }
        log(`vibeos: waking up (${reason})`);
        this._stopCharge();
        // the sleep's lock still waiting: now, before anything shows (a double press took it back before this)
        if (this._lockId)
            this._lockNow();
        const from = this._state;
        this._state = State.AWAKE;
        this._wokeAt = GLib.get_monotonic_time();
        // out of the low power mode (or off) before anything shows through
        this._outputsOff(false);
        this._panel.wakeGesture(false);
        this._aod.hidden();
        this._panel.lowPower(false);
        this._keyguard.wokeUp?.();
        if (from === State.DOZING)
            this._fade(0, WAKE_FROM_AOD_MS, bezier(0.4, 0, 0.2, 1), () => this._hideLayer());
        else
            this._fade(0, WAKE_FROM_OFF_MS, DECELERATE, () => this._hideLayer());
        this._besideTv = false;
        this._syncTimeout();
        this._setActive(false);
        this._emitScreenSaver('WakeUpScreen');
        this.emit('state-changed');
    }

    // --- at the ear in a call (proximity.js)

    // the screen off at the ear: black over it, every touch taken, the shell awake and unlocked
    get covered() {
        return this._covered;
    }

    // @on: the screen off at the ear, or back; @reason for the journal. Only an awake screen is covered: asleep, it
    // is dark already, and uncovering it then is nothing
    cover(on, reason) {
        if (on === this._covered || this._destroyed)
            return;
        if (on && !this.interactive)
            return;
        this._covered = on;
        if (on) {
            this._stopCharge();
            this._menu?.closeNow();
            this._besideTv = this._keyguard.tvShown?.() ?? false;
            const tv = this._besideTv ? ': the panel alone, a TV beside it' : '';
            log(`vibeos: the screen off at the ear (${reason})${tv}`);
            this._fit();
            // auto brightness follows no light meanwhile: the cheek covers the light sensor, and its ease down to a
            // dark room's level would leave the screen dim when it comes back (or light a backlight under the black)
            this._system?.pauseAutoBrightness?.(true);
            this._aod.visible = false;
            this._syncTimeout();
            this._showLayer();
            this._fade(255, COVER_MS, LINEAR, () => {
                // all black on the panel: its low power mode where it has one, else its outputs off
                if (!this._covered)
                    return;
                this._panel.lowPower(true);
                this._outputsOff(true);
            });
            return;
        }
        // a sleep took the layer over meanwhile: it stays dark
        if (!this.interactive)
            return;
        log(`vibeos: the screen back from the ear (${reason})`);
        this._outputsOff(false);
        this._panel.lowPower(false);
        this._system?.pauseAutoBrightness?.(false);
        this._fade(0, UNCOVER_MS, DECELERATE, () => this._hideLayer());
        this._besideTv = false;
        // the whole timeout from now: no input came at the ear (_syncTimeout counts from the last one)
        this._syncTimeout();
    }

    // the power key pressed on a covered screen: back at once, and the sensor not followed until it reads far
    _uncoverByKey() {
        this.cover(false, 'power');
        this.coveredPress?.();
    }

    // the layer's fade; a fade the other way picks up from where this one got to
    _fade(to, duration, interpolator, onDone) {
        this._fadeAnim?.stop();
        const from = this.layer.opacity;
        if (!St.Settings.get().enable_animations)
            duration = 0;
        this._fadeAnim = animate(this.layer, {
            from, to, duration: duration * Math.abs(to - from) / 255, interpolator,
            onUpdate: v => {
                this.layer.opacity = Math.round(v);
            },
            onDone: () => {
                this._fadeAnim = null;
                onDone?.();
            },
        });
    }

    _showLayer() {
        this.layer.show();
        // touches on a dark screen go nowhere, and what is under it stops taking them. Beside a TV the layer, on top
        // of the panel, takes the panel's touches itself, and the TV's mouse and keyboard work on.
        if (!this._grab && !this._besideTv)
            this._grab = Main.pushModal(this.layer, {actionMode: Main.actionMode});
    }

    _hideLayer() {
        this.layer.hide();
        if (this._grab)
            Main.popModal(this._grab);
        this._grab = null;
    }

    // the lock once the sleep's fade is over (SLEEP_MS, longer than DOUBLE_PRESS_MS), whether animations run or not
    _lockWhenDark() {
        this._cancelLock();
        this._lockId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, SLEEP_MS, () => {
            this._lockId = 0;
            this._lockNow();
            return GLib.SOURCE_REMOVE;
        });
    }

    _cancelLock() {
        if (this._lockId)
            GLib.source_remove(this._lockId);
        this._lockId = 0;
    }

    // Locked now. The black layer's grab stays the top one (it went up before the keyguard's, the other way round from
    // a sleep that locks at once): touches on the dark screen still go nowhere.
    _lockNow() {
        this._cancelLock();
        const grabbed = !!this._grab;
        if (grabbed)
            Main.popModal(this._grab);
        this._grab = null;
        this._keyguard.lock();
        if (grabbed)
            this._grab = Main.pushModal(this.layer, {actionMode: Main.actionMode});
    }

    // --- the screen timeout: the lock screen's own, else the session's idle delay (0: never) unless an app in front
    // inhibits idle (idleinhibit.js: a few count wherever they are); after any input. None while docked.

    _syncTimeout() {
        if (this._idleWatch)
            this._idleMonitor.remove_watch(this._idleWatch);
        this._idleWatch = 0;
        if (!this.interactive || this._docked && !this._keyguard.tvShown?.() || this._covered)
            return;
        let ms;
        if (this._keyguard.showing)
            ms = KEYGUARD_TIMEOUT_MS;
        else if (!this._inhibited)
            ms = this._session.get_uint('idle-delay') * 1000;
        if (!ms)
            return;
        // the idle watch counts from the last input: a screen woken without one (a call) long after it gets its whole
        // timeout from now
        const idle = this._idleMonitor.get_idletime();
        // an idle watch stays after it fires (mutter removes only user-active ones): one left behind slept the phone
        // 10 s into every idle spell, unlocked, ever after the lock screen had once timed out
        const id = this._idleMonitor.add_idle_watch(idle > ms - 1000 ? idle + ms : ms, () => {
            this._idleMonitor.remove_watch(id);
            if (this._idleWatch === id)
                this._idleWatch = 0;
            this.goToSleep('timeout');
        });
        this._idleWatch = id;
    }

    async _checkDocked() {
        const check = ++this._dockCheck;
        let docked;
        try {
            const [, monitors] = (await displayConfig('GetCurrentState', null, STATE_TYPE)).recursiveUnpack();
            docked = monitors.some(([, , props]) => !props['is-builtin']);
        } catch (e) {
            logError(e, 'vibeos: the displays plugged in');
            return;
        }
        // only the latest answer counts: a plug and an unplug in quick succession
        if (this._destroyed || check !== this._dockCheck || docked === this._docked)
            return;
        this._docked = docked;
        log(`vibeos: ${docked ? 'docked, no screen timeout unless a TV beside has a screen of its own'
            : 'undocked'}`);
        this._syncTimeout();
    }

    // the apps' idle inhibitors that count now (idleinhibit.js: an app's only while it is in front, a few always);
    // org.freedesktop.ScreenSaver is the shell's, so that its inhibitors have their app
    _watchInhibitors() {
        serveScreenSaver();
        this._idleInhibitors = new IdleInhibitors();
        this._idleInhibitors.connectObject('changed', () => {
            if (this._idleInhibitors.inhibited !== this._inhibited) {
                this._inhibited = this._idleInhibitors.inhibited;
                this._syncTimeout();
            }
        }, this);
    }

    // --- the cover

    // A cover's lid switch (gpio-keys SW_LID: the Xiaomi Pad 5's hall sensor, the Galaxy Tab S5e's book cover) as
    // Android has it: closed, the screen goes to sleep and locks as by the power key; opened, it wakes to the lock
    // screen. logind leaves the lid alone (session/logind.conf.d/vibeos-lid.conf), so a cover never asks for a
    // suspend. UPower follows the switch; the state the shell starts in is taken as it is, and only a change acts.
    _watchCover() {
        this._coverClosed = false;
        this._coverCancellable = new Gio.Cancellable();
        Gio.DBusProxy.new(Gio.DBus.system, Gio.DBusProxyFlags.NONE, null, 'org.freedesktop.UPower',
            '/org/freedesktop/UPower', 'org.freedesktop.UPower', this._coverCancellable, (o, res) => {
                try {
                    this._upower = Gio.DBusProxy.new_finish(res);
                } catch (e) {
                    if (!e.matches(Gio.IOErrorEnum, Gio.IOErrorEnum.CANCELLED))
                        logError(e, 'vibeos: the cover (UPower)');
                    return;
                }
                this._coverClosed = this._upower.get_cached_property('LidIsClosed')?.unpack() ?? false;
                this._upower.connectObject('g-properties-changed', () => this._syncCover(), this);
            });
    }

    _syncCover() {
        if (!this._upower.get_cached_property('LidIsPresent')?.unpack())
            return;
        const closed = this._upower.get_cached_property('LidIsClosed')?.unpack() ?? false;
        if (closed === this._coverClosed)
            return;
        this._coverClosed = closed;
        log(`vibeos: the cover ${closed ? 'closed' : 'opened'}`);
        if (closed)
            this.goToSleep('cover');
        else
            this.wakeUp('cover');
    }

    // --- org.gnome.ScreenSaver: active while the screen is asleep

    // org.gnome.ScreenSaver and GNOME's other ways into a lock screen, this Power's from now (holdShellLock: once, and
    // kept after destroy)
    _exportScreenSaver() {
        if (this._keyguard.ownsShellLock)
            holdShellLock();
        held.power = this;
        this._active = false;
    }

    // a lock that came through GNOME Shell (holdShield): the keyguard's, under the black layer if the screen is dark
    lockFromShell() {
        if (!this._destroyed)
            this._lockNow();
    }

    // Black on a panel without a low power mode (the POCO's) is still a lit panel: it glowed until the phone suspended
    // a few seconds later (owner, 2026-11-12: "closes the screen but does not switch it off ... glows black"). There
    // the outputs go off for real once the black is up, as gnome-settings-daemon would have them: power_save_blocked
    // comes off for that, and back on before they are turned on again (an "on" goes through it anyway). A panel with
    // a low power mode (the S10e's, whose DSI link does not come back from off) stays on, at its lowest brightness.
    // what is left of the wake floor, in ms (0 or less: none)
    _floorLeft() {
        return Math.ceil(WAKE_FLOOR_MS - (GLib.get_monotonic_time() - this._offAt) / 1000);
    }

    _outputsOff(off) {
        // beside a TV the outputs stay on: the TV's is one of them
        if (off && this._besideTv)
            return;
        if (this._panel.hasLowPower || off === (this._outputsAreOff ?? false))
            return;
        this._outputsAreOff = off;
        if (off) {
            this._offAt = GLib.get_monotonic_time();
        } else {
            // ours on: a read of the mode still under way decides nothing, and frames go again (_powerSaveChanged)
            this._modeCheck++;
            this._putBack = false;
            this._releaseFrames();
        }
        // The screen saver's "active" is gnome-settings-daemon's cue to take the outputs as its to blank, and from
        // then on any input at all (a touch, a volume key) has it turn them on again by itself, past this file and its
        // wake floor: on a tablet it is told only once the floor is over
        if (TABLET && off) {
            const afterFloor = () => {
                this._activeId = 0;
                const left = this._floorLeft();
                if (left > 0)
                    this._activeId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, left, afterFloor);
                else if (!this.interactive && !this._wakeWaitId)
                    this._setActive(true);
                return GLib.SOURCE_REMOVE;
            };
            this._activeId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, WAKE_FLOOR_MS, afterFloor);
        }
        this._monitors.power_save_blocked = !off;
        this._setPowerSave(off ? POWER_SAVE_OFF : POWER_SAVE_ON);
    }

    // org.gnome.Mutter.DisplayConfig's PowerSaveMode: the mode is only on D-Bus, read and set
    _setPowerSave(mode) {
        Gio.DBus.session.call('org.gnome.Mutter.DisplayConfig', '/org/gnome/Mutter/DisplayConfig',
            'org.freedesktop.DBus.Properties', 'Set',
            new GLib.Variant('(ssv)', ['org.gnome.Mutter.DisplayConfig', 'PowerSaveMode', new GLib.Variant('i', mode)]),
            null, Gio.DBusCallFlags.NONE, -1, null, (bus, res) => {
                try {
                    bus.call_finish(res);
                } catch (e) {
                    log(`vibeos: outputs ${mode === POWER_SAVE_ON ? 'on' : 'off'}: ${e.message}`);
                }
            });
    }

    _watchPowerSave() {
        this._monitors.connectObject('power-save-mode-changed', () => this._powerSaveChanged(), this);
    }

    // A change of the outputs' power save mode while ours are off. Anyone's, as each one is a request on D-Bus, and this
    // runs inside mutter's change, before any frame: mutter's "on" only queues a mode set for the next frame, and that
    // frame lights the panel. gnome-settings-daemon, whose blank follows the screen saver's "active", asks for "on" by
    // itself: for 15 s when a charger goes in or out while its idle mode is blank (up_client_on_battery_cb's temporary
    // unidle), at any input (a volume key, a keyboard's), at every resume; and mutter's power_save_blocked refuses
    // anything but an "on" (patches/mutter/0002). Under the black layer that lit a black panel with the shell asleep
    // (the Xiaomi Pad 5, 12-22: unplugged with the screen off, lit 2.5 s later until Power). So the stage's frames are
    // held until the mode is known: off, they go again; on, someone else's, it is put back to off first. The panel
    // never lights for it.
    // The outputs off for real: the wake floor counts from here. Only a change to off, and not one that puts back an
    // "on" no frame showed: the outputs turned on by someone else while ours are off are no new "off", and taking them
    // as one held the next wake back as if the panel had only just gone off.
    _powerSaveChanged() {
        if (!this._outputsAreOff)
            return;
        const at = GLib.get_monotonic_time();
        this._holdFrames();
        const check = ++this._modeCheck;
        Gio.DBus.session.call('org.gnome.Mutter.DisplayConfig', '/org/gnome/Mutter/DisplayConfig',
            'org.freedesktop.DBus.Properties', 'Get',
            new GLib.Variant('(ss)', ['org.gnome.Mutter.DisplayConfig', 'PowerSaveMode']),
            new GLib.VariantType('(v)'), Gio.DBusCallFlags.NONE, -1, null, (bus, res) => {
                // a later change's read decides, and ours turned on meanwhile decided already
                if (check !== this._modeCheck || this._destroyed)
                    return;
                let mode;
                try {
                    mode = bus.call_finish(res).recursiveUnpack()[0];
                } catch (e) {
                    log(`vibeos: the outputs' power save mode: ${e.message}`);
                    this._releaseFrames();
                    return;
                }
                if (mode === POWER_SAVE_ON) {
                    this._putBack = this._framesDark;
                    log(`vibeos: the outputs turned on by someone else with the screen off: off again${
                        this._framesDark ? ', no frame shown' : ''}`);
                    this._setPowerSave(POWER_SAVE_OFF);
                    return;
                }
                if (mode === POWER_SAVE_OFF && !this._putBack)
                    this._offAt = at;
                this._putBack = false;
                this._releaseFrames();
            });
    }

    // The frame clocks to hold: the phone's own panel's, the black layer's view's, and the stage's (the view it picks,
    // the one of the highest refresh rate). GJS reaches a ClutterFrameClock only as a timeline's frame-clock property,
    // the clock of its actor's view: clutter_stage_view_get_frame_clock is not introspectable.
    _frameClocks() {
        const clocks = [];
        for (const actor of [this.layer, global.stage]) {
            const clock = new Clutter.Timeline({actor, duration: 1}).frame_clock;
            if (clock && !clocks.includes(clock))
                clocks.push(clock);
        }
        return clocks;
    }

    // Holds the stage's frames: none is drawn, so no mode set reaches the panel. _framesDark: the panel's clock is held
    // (false where it is out of reach: then the panel may light for a moment, and its wake floor counts again). Let go
    // FRAME_HOLD_MS after the first hold at the latest.
    _holdFrames() {
        if (this._framesHeld)
            return;
        const held = [];
        let dark = true;
        try {
            for (const clock of this._frameClocks()) {
                clock.inhibit();
                held.push(clock);
            }
        } catch (e) {
            dark = false;
            log(`vibeos: the frames not held: ${e.message}`);
        }
        this._framesHeld = held;
        this._framesDark = dark && held.length > 0;
        this._holdId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, FRAME_HOLD_MS, () => {
            this._holdId = 0;
            log(`vibeos: the frames held ${FRAME_HOLD_MS} ms: let go`);
            this._putBack = false;
            this._releaseFrames();
            return GLib.SOURCE_REMOVE;
        });
    }

    // the frames go again; a clock that is no view's any more (a display unplugged meanwhile) is left be: mutter
    // destroyed it with its view
    _releaseFrames() {
        if (this._holdId)
            GLib.source_remove(this._holdId);
        this._holdId = 0;
        const held = this._framesHeld;
        this._framesHeld = null;
        this._framesDark = false;
        if (!held?.length)
            return;
        let live;
        try {
            live = this._frameClocks();
        } catch (e) {
            live = held;
        }
        for (const clock of held) {
            if (!live.includes(clock))
                continue;
            try {
                clock.uninhibit();
            } catch (e) {
                logError(e, 'vibeos: the frames let go');
            }
        }
    }

    _setActive(active) {
        if (this._activeId)
            GLib.source_remove(this._activeId);
        this._activeId = 0;
        // beside a TV the screen saver stays inactive: s10e-sleepd would suspend the phone, and the TV with it
        if (active && this._besideTv)
            return;
        if (active === this._active)
            return;
        this._active = active;
        if (held.power === this)
            held.dbus?.emit_signal('ActiveChanged', new GLib.Variant('(b)', [active]));
    }

    _emitScreenSaver(signal) {
        if (held.power === this)
            held.dbus?.emit_signal(signal, null);
    }

    Lock() {
        this.goToSleep('lock');
    }

    GetActive() {
        return this._active;
    }

    SetActive(value) {
        if (value)
            this.goToSleep('screensaver');
        else
            this.wakeUp('screensaver');
    }

    GetActiveTime() {
        return this._active ? Math.floor((GLib.get_monotonic_time() - this._sleptAt) / 1e6) : 0;
    }

    destroy() {
        this._cancelLongPress();
        // a hold under way is let go with the extension: Agent listens on until the speaker pauses
        if (this._agentHeld)
            this.doublePress?.hold(false);
        this._agentHeld = false;
        this._cancelLock();
        if (this._covered)
            this._system?.pauseAutoBrightness?.(false);
        this._covered = false;
        this.coveredPress = null;
        if (this._wakeWaitId)
            GLib.source_remove(this._wakeWaitId);
        this._wakeWaitId = 0;
        if (this._plugWaitId)
            GLib.source_remove(this._plugWaitId);
        this._plugWaitId = 0;
        this._system?.disconnectObject(this);
        if (this._activeId)
            GLib.source_remove(this._activeId);
        this._activeId = 0;
        this._fadeAnim?.stop();
        this._destroyed = true;
        if (this._idleWatch)
            this._idleMonitor.remove_watch(this._idleWatch);
        Main.layoutManager.disconnectObject(this);
        this._idleInhibitors?.disconnectObject(this);
        this._idleInhibitors?.destroy();
        this._keyguard.disconnectObject(this);
        geometry.disconnectObject(this);
        this._keys.destroy();
        this._coverCancellable?.cancel();
        this._upower?.disconnectObject(this);
        this._upower = null;
        // org.gnome.ScreenSaver and the shield stay held (holdShellLock), answered by the next Power
        if (held.power === this)
            held.power = null;
        this._panel.wakeGesture(false);
        this._panel.lowPower(false);
        this._outputsOff(false);
        this._releaseFrames();
        this._charge.stop();
        this._chargeBar.stop();
        this.layer.disconnectObject(this);
        this._aod.destroy();
        this._hideLayer();
        this.layer.destroy();
        this._monitors.power_save_blocked = false;
        this._hold?.disconnectObject(this);
        this._monitors.disconnectObject(this);
        this._vibeos?.disconnectObject(this);
        this._session.disconnectObject(this);
    }
}
