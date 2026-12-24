// What the keys that open an app open (Settings > System > Gestures): a double press of the power key (power.js) and
// the side button (keys.js AppSwitchKey). vibeos.Shell power-double-press-app and side-key-app hold a desktop file id,
// 'recents' (the side button only) or '' for nothing, and are read at each press, so a change in Settings counts at
// once. An app that is not installed counts as nothing for the double press, and as recent apps for the side button,
// the button's job before it could open an app.
//
// An app opens the way Android opens the one a key asks for: the shade and recents close, the screen is on (power.js
// wakes it for the double press), and on a locked phone the bouncer comes up first and the app opens once the phone
// is unlocked, as KeyguardManager.requestDismissKeyguard has it.
//
// Vibe is the exception (plan 2.1, a11y-r3 item 4: a blind user cannot find the microphone on the screen): a double
// press that opens Vibe has it listen at once, as a hold and its letting go do. On an unlocked phone its window opens;
// on a locked one there is no bouncer and no window: Agent listens and answers aloud. Agent reads the lock itself on
// each turn (apps/vibe dictate-lock.h): with a PIN or pattern it only reads, as after a hold.
//
// In Vision help (vibeos.Interface vision-help, Vibe's Settings) holding the power key talks to Vibe whatever
// power-key-hold says (a11y-r3 item 4): the power menu is then on power and volume up (chord.js). And a short press,
// which still turns the screen off, ends a call that is up (as Android's accessibility "Power button ends call") and
// has Agent stop speaking; a ringing call is never declined by it, and Agent is not started for it.
//
// Holding the power key opens the power menu (power.js), or talks to Agent (Vibe), as Android 17's "Press & hold power
// button" has it: vibeos.Shell power-key-hold, 'power-menu' or 'vibe' (Settings > System > Gestures), the power menu
// by default and Vibe only when the user picks it (owner, 11-28). Read at each press. Held for Vibe, Agent listens from
// the long press, through any pause while the key is held, and once it is let go until the speaker pauses, as
// Android's assistant listens on; then it answers. Agent is told through its
// GApplication action "hold" ((bb): held, locked), which D-Bus activation queues for it while it starts. On an
// unlocked phone its window opens as an app a key opens; on a locked one nothing is unlocked and no window shows:
// Agent listens and answers aloud, and only reads (no alarm set, no call, no message) until the phone is unlocked.
// Which app the hold talks to is vibeos.Shell power-hold-app (a desktop file id, Vibe's by default): an assistant
// that takes the two actions on the bus name and object path GApplication derives from its id, its desktop file saying
// DBusActivatable=true so the first "hold" waits for it while it starts. An empty value, an app that is not installed
// or one that is not D-Bus activatable leaves the power menu: such an app's hold would reach nothing, and on a locked
// phone nothing else would answer the key. On a locked phone the app is told so (locked) and opens no window; it is
// trusted to keep to that, as Agent does.
//
// A hold that becomes part of a chord (volume up for the power menu, chord.js) is given up: Agent's "hold-cancel"
// stops the listening and drops what was heard.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Shell from 'gi://Shell';

const DOUBLE_PRESS_KEY = 'power-double-press-app';
const SIDE_KEY = 'side-key-app';
const HOLD_KEY = 'power-key-hold';
const HOLD_APP_KEY = 'power-hold-app';
const RECENTS = 'recents';
const AGENT = 'vibeos.Agent.desktop';
// the Phone's call service (apps/dialer calls-service.c), and the call states the power key ends in Vision help:
// connecting, dialing, active (call-types.h); never incoming or waiting, a ringing call
const DIALER_NAME = 'vibeos.Dialer.Calls';
const DIALER_PATH = '/vibeos/Dialer/Calls';
const CALL_UP = [0, 1, 4];
const CALL_RINGING = [2, 3];

// a desktop file id's GApplication: its bus name, and the object path g_application_id_to_object_path () makes of it
function gapplication(desktopId) {
    const name = desktopId.replace(/\.desktop$/, '');
    return {name, path: `/${name.replace(/\./g, '/').replace(/-/g, '_')}`};
}

export class KeyLaunch {
    // @service: service.js's Service (launchApp, toggleRecents); @keyguard; @power: power.js's Power (interactive);
    // @shade: closed for the app
    constructor({service, keyguard, power, shade}) {
        this._service = service;
        this._keyguard = keyguard;
        this._power = power;
        this._shade = shade;
        const schema = Gio.SettingsSchemaSource.get_default()?.lookup('vibeos.Shell', true);
        this._settings = schema ? new Gio.Settings({settings_schema: schema}) : null;
    }

    // a key's value, or null when the installed schema is older than the key
    _value(key) {
        return this._settings?.settings_schema.has_key(key) ? this._settings.get_string(key) : null;
    }

    _app(id) {
        return id ? Shell.AppSystem.get_default().lookup_app(id) : null;
    }

    // power.js: whether a second press of the power key opens an app (the first press's lock then waits for it)
    get doublePressArmed() {
        return !!this._app(this._value(DOUBLE_PRESS_KEY));
    }

    // the power key's second press, the screen already waking: Vibe listens, any other app opens. The first press's
    // hang-up in Vision help does not happen (shortPress)
    doublePress() {
        this._cancelShortPress();
        const id = this._value(DOUBLE_PRESS_KEY);
        const app = this._app(id);
        if (!app)
            return;
        if (id === AGENT && app.get_app_info()?.get_boolean('DBusActivatable')) {
            this._begin(AGENT, 'power key double press');
            this._agentAction('hold', [new GLib.Variant('(bb)', [true, !!this._holdLocked])], e =>
                log(`vibeos: Agent's listen: ${e.message}`));
            this._agentAction('hold', [new GLib.Variant('(bb)', [false, !!this._holdLocked])], e =>
                log(`vibeos: Agent's listen: ${e.message}`));
            return;
        }
        this._open(app, 'power key double press');
    }

    // power.js: whether holding the power key talks to Agent (else it opens the power menu): Vibe picked, or Vision
    // help on, and installed
    get holdArmed() {
        return (this._value(HOLD_KEY) === 'vibe' || this._visionHelp) && !!this._holdApp();
    }

    // power.js: a short press (after the fingerprint sensor's turn); `window`: the ms in which a second press makes it
    // a double press. In Vision help, once that has passed with no second press: a call up (or being made) is hung
    // up, and Agent is told to be quiet if it runs. While a call rings, nothing: the press neither declines it nor
    // cuts Agent saying who calls
    shortPress(window) {
        if (!this._visionHelp)
            return;
        this._cancelShortPress();
        this._shortPressId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, window + 50, () => {
            this._shortPressId = 0;
            this._endCallQuiet();
            return GLib.SOURCE_REMOVE;
        });
    }

    // power.js: another press came (after the double-press window): the short press before it does nothing
    cancelShortPress() {
        this._cancelShortPress();
    }

    _cancelShortPress() {
        if (this._shortPressId)
            GLib.source_remove(this._shortPressId);
        this._shortPressId = 0;
    }

    _endCallQuiet() {
        Gio.DBus.session.call(DIALER_NAME, DIALER_PATH, 'org.freedesktop.DBus.Properties', 'Get',
            new GLib.Variant('(ss)', [DIALER_NAME, 'Calls']), null, Gio.DBusCallFlags.NO_AUTO_START, 2000, null,
            (bus, res) => {
                const up = [];
                let ringing = false;
                try {
                    const calls = bus.call_finish(res).get_child_value(0).get_variant();
                    for (let i = 0; i < calls.n_children(); i++) {
                        const call = calls.get_child_value(i);
                        const state = call.lookup_value('state', null)?.get_uint32();
                        const id = call.lookup_value('id', null)?.get_uint32();
                        ringing ||= CALL_RINGING.includes(state);
                        if (id !== undefined && CALL_UP.includes(state))
                            up.push(id);
                    }
                } catch (e) {
                    // no call service: no call
                }
                if (ringing) {
                    log('vibeos: power key in Vision help: a call rings, so nothing');
                    return;
                }
                log(`vibeos: power key in Vision help: Agent quiet${up.length ? `, hanging up ${up}` : ''}`);
                for (const id of up) {
                    Gio.DBus.session.call(DIALER_NAME, DIALER_PATH, DIALER_NAME, 'Hangup',
                        new GLib.Variant('(u)', [id]), null, Gio.DBusCallFlags.NO_AUTO_START, -1, null, (b, r) => {
                            try {
                                b.call_finish(r);
                            } catch (e) {
                                log(`vibeos: hang up: ${e.message}`);
                            }
                        });
                }
                const {name: busName, path} = gapplication(AGENT);
                Gio.DBus.session.call(busName, path, 'org.freedesktop.Application', 'ActivateAction',
                    new GLib.Variant('(sava{sv})', ['quiet', [], {}]), null, Gio.DBusCallFlags.NO_AUTO_START, -1,
                    null, (b, r) => {
                        try {
                            b.call_finish(r);
                        } catch (e) {
                            // not running, or older than the action: nothing to quieten
                        }
                    });
            });
    }

    // Vision help is on; false where libvibeos's schema is older than the key. Read at each press
    get _visionHelp() {
        if (this._interface === undefined) {
            const schema = Gio.SettingsSchemaSource.get_default()?.lookup('vibeos.Interface', true);
            this._interface = schema?.has_key('vision-help') ? new Gio.Settings({settings_schema: schema}) : null;
        }
        return this._interface?.get_boolean('vision-help') ?? false;
    }

    // the app the hold talks to: power-hold-app's, Vibe when the installed schema is older than the key; none unless
    // its desktop file says DBusActivatable=true
    _holdApp() {
        const app = this._app(this._value(HOLD_APP_KEY) ?? AGENT);
        return app?.get_app_info()?.get_boolean('DBusActivatable') ? app : null;
    }

    // the power key held long enough (held), and let go (!held): Agent listens from the one until the speaker pauses
    // after the other
    hold(held) {
        // and the app as well: a setting changed during the hold does not split it between two apps
        if (held)
            this._begin(this._holdApp()?.get_id() ?? AGENT, 'power key held');
        // after the launch's own activation, on the same connection: Agent gets them in this order
        this._agentAction('hold', [new GLib.Variant('(bb)', [held, !!this._holdLocked])], e =>
            log(`vibeos: Agent's hold (${held}): ${e.message}`));
    }

    // Agent (`target`) about to listen: the phone as it is now (a hold begun locked stays a locked one to its end), and
    // on an unlocked phone its window, as an app a key opens
    _begin(target, why) {
        this._holdLocked = this._keyguard.showing;
        this._holdTarget = target;
        log(`vibeos: ${why}: Agent listens${this._holdLocked ? ', the phone locked' : ''}`);
        if (this._holdLocked)
            return;
        if (this._shade?.isOpen)
            this._shade.close();
        if (this._service.navigation.recentsShown)
            this._service.navigation.recentsBack();
        this._service.launchApp(this._app(target));
    }

    // the hold given up before the key's up: Agent stops listening and sends nothing. An Agent without the action
    // (older than the chord's) is let go instead, as at the key's up: it sends what it heard, mostly nothing
    cancelHold() {
        log('vibeos: power key hold given up: Agent stops');
        this._agentAction('hold-cancel', [], e => {
            log(`vibeos: Agent's hold-cancel: ${e.message}`);
            this.hold(false);
        });
    }

    // one of Agent's GApplication actions, with its parameter ([] for none); onError(e) if Agent refuses it
    _agentAction(name, parameter, onError) {
        const {name: busName, path} = gapplication(this._holdTarget ?? AGENT);
        Gio.DBus.session.call(busName, path, 'org.freedesktop.Application', 'ActivateAction',
            new GLib.Variant('(sava{sv})', [name, parameter, {}]),
            null, Gio.DBusCallFlags.NONE, -1, null, (bus, res) => {
                try {
                    bus.call_finish(res);
                } catch (e) {
                    onError(e);
                }
            });
    }

    // a press of the side button: with the screen on only, as before it could open an app
    sideKey() {
        // nothing with the screen off, or off at the ear in a call (a grip on the phone's side presses it there)
        if (!this._power.interactive || this._power.covered)
            return;
        const value = this._value(SIDE_KEY) ?? RECENTS;
        if (value === '')
            return;
        const app = value === RECENTS ? null : this._app(value);
        if (app)
            this._open(app, 'side button');
        else if (!this._keyguard.showing)
            this._service.toggleRecents();
    }

    _open(app, why) {
        log(`vibeos: ${why}: ${app.get_id()}${this._keyguard.showing ? ', after the unlock' : ''}`);
        if (this._shade?.isOpen)
            this._shade.close();
        if (this._service.navigation.recentsShown)
            this._service.navigation.recentsBack();
        this._keyguard.dismissThen(() => this._service.launchApp(app));
    }

    destroy() {
        this._cancelShortPress();
        this._settings = null;
        this._interface = null;
    }
}
