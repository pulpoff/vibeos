// "Turn on Location?": the system's offer to turn Location on (org.gnome.system.location enabled) for an app that needs
// the phone's position while it is off, as Android's location settings dialog offers it. With Location off GeoClue
// turns every app down ("Geolocation disabled for UID 1000") before it asks any agent, and says nothing about it on
// the bus, so there is nothing to watch: the app asks, through vibeos.Shell AskLocation (service.js), and starts GeoClue
// again once Location is on (libvibeos's vibeos-location.c follows the switch). Only the shell writes the switch, and
// only for a tap of the user's: apps never do.
//
// The question is the dialog the microphone's and Bluetooth's are (pairdialog.js, kind 'location'):
//   Turn on    the switch on; the answer is true a moment later (SETTLE_MS), once GNOME Shell's location agent has
//              told GeoClue the new level (it does it from an idle)
//   Not now    false, and the app is remembered (vibeos.Shell location-not-now): its own asks (user_action false: at
//              its start, when it needs a position) are answered false without a dialog from then on, until Location
//              is next turned on from anywhere, which empties the list; a user action of the app's (a tap on its
//              "Location is off" line, on its my-location button) still asks. Back or Escape is a Not now as well.
//   Settings   false; Settings opens on its Location page; nothing remembered
// Not asked, false at once, nothing remembered: the phone locked or its screen off, or an app's own ask while another
// app is in front. The phone locking with the dialog up, or every app waiting on it leaving the bus, takes the dialog
// away unanswered (false, nothing remembered). One question at a time: an ask while it is up waits for its answer.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Shell from 'gi://Shell';

import {Dialog} from './pairdialog.js';
import {openSettings} from './settings.js';

const LOCATION_SCHEMA = 'org.gnome.system.location';
const SHELL_SCHEMA = 'vibeos.Shell';
const NOT_NOW_KEY = 'location-not-now';
// GJS sends the agent's MaxAccuracyLevel change from an idle: an app that starts its client before GeoClue has it is
// turned down again (the apps try once more after a second, too)
const SETTLE_MS = 250;

function schemaSettings(id, key = null) {
    const schema = Gio.SettingsSchemaSource.get_default()?.lookup(id, true);
    if (!schema || key && !schema.has_key(key))
        return null;
    return new Gio.Settings({settings_schema: schema});
}

// the name the app is known by: its desktop file's, or its id
function appName(appId) {
    let info = null;
    try {
        info = Gio.DesktopAppInfo.new(`${appId}.desktop`);
    } catch {}
    return info?.get_name() || appId;
}

// the app id of the window in front, as an app gives it (its desktop file's id without .desktop), or null
function focusAppId() {
    return Shell.WindowTracker.get_default().focus_app?.get_id().replace(/\.desktop$/, '') ?? null;
}

export class LocationPrompts {
    // keyguard: keyguard.js's Keyguard ('changed', showing); power: power.js's Power (interactive), set once it exists.
    // The rest is for the test: the app in front, Settings' opening, how long a Turn on waits
    constructor(keyguard, {focus = focusAppId, settings = openSettings, settleMs = SETTLE_MS} = {}) {
        this._keyguard = keyguard;
        this.power = null;
        this._focus = focus;
        this._openSettings = settings;
        this._settleMs = settleMs;
        this._location = schemaSettings(LOCATION_SCHEMA, 'enabled');
        this._shell = schemaSettings(SHELL_SCHEMA, NOT_NOW_KEY);
        this._notNow = new Set();   // without the key (an older vibeos-launcher): for as long as the shell runs
        this._question = null;      // {appId, dialog, waiters: [{resolve, watch}], done}
        this._timers = new Map();   // a Turn on's wait -> its question
        keyguard.connectObject('changed', () => this._sync(), this);
        this._location?.connectObject('changed::enabled', () => {
            if (this.locationOn)
                this._forgetNotNow();
        }, this);
    }

    get locationOn() {
        return this._location?.get_boolean('enabled') ?? false;
    }

    get showing() {
        return !!this._question?.dialog?.showing;
    }

    // the apps that said Not now
    get notNow() {
        return this._shell ? this._shell.get_strv(NOT_NOW_KEY) : [...this._notNow];
    }

    _rememberNotNow(appId) {
        if (!this._shell) {
            this._notNow.add(appId);
            return;
        }
        const list = this._shell.get_strv(NOT_NOW_KEY);
        if (!list.includes(appId))
            this._shell.set_strv(NOT_NOW_KEY, [...list, appId]);
    }

    _forgetNotNow() {
        this._notNow.clear();
        if (this._shell?.get_strv(NOT_NOW_KEY).length)
            this._shell.set_strv(NOT_NOW_KEY, []);
    }

    // Whether Location is on once the question is over: true at once when it is on already. userAction: the user's
    // tap asks (always shown); otherwise the app's own need (not for an app behind another, nor after its Not now).
    // connection and sender: the caller on the bus, whose leaving takes its wait away
    ask(appId, userAction, connection = null, sender = null) {
        if (this.locationOn)
            return Promise.resolve(true);
        if (typeof appId !== 'string' || !appId)
            return Promise.resolve(false);
        const asleep = this.power && !this.power.interactive;
        if (this._keyguard.showing || asleep) {
            console.log(`vibeos: ${appId} asks for Location with the phone ${asleep ? 'asleep' : 'locked'}: not asked`);
            return Promise.resolve(false);
        }
        if (!userAction && this.notNow.includes(appId))
            return Promise.resolve(false);
        if (!userAction && !this._question && this._focus() !== appId) {
            console.log(`vibeos: ${appId} asks for Location from behind ${this._focus() ?? 'nothing'}: not asked`);
            return Promise.resolve(false);
        }
        return new Promise(resolve => {
            const question = this._question ?? this._open(appId);
            const waiter = {resolve, watch: 0};
            if (connection && sender) {
                waiter.watch = Gio.bus_watch_name_on_connection(connection, sender, Gio.BusNameWatcherFlags.NONE,
                    null, () => this._left(question, waiter));
            }
            question.waiters.push(waiter);
        });
    }

    _open(appId) {
        console.log(`vibeos: ${appId} asks to turn Location on`);
        const question = {appId, dialog: null, waiters: [], done: false};
        this._question = question;
        question.dialog = new Dialog({kind: 'location', name: appName(appId)},
            value => this._answered(question, value));
        question.dialog.show();
        return question;
    }

    // the dialog's answer: 'yes', 'no', 'settings'; null when it was dismissed (back, Escape) or taken away
    _answered(question, value) {
        if (question.done)
            return;
        if (value === 'yes') {
            this._end(question);
            this._location?.set_boolean('enabled', true);
            Gio.Settings.sync();
            const id = GLib.timeout_add(GLib.PRIORITY_LOW, this._settleMs, () => {
                this._timers.delete(id);
                this._reply(question, this.locationOn);
                return GLib.SOURCE_REMOVE;
            });
            this._timers.set(id, question);
            return;
        }
        this._end(question);
        if (value === 'settings')
            this._openSettings('location');
        else
            this._rememberNotNow(question.appId);
        this._reply(question, false);
    }

    // a caller left the bus: once none waits, the dialog goes unanswered
    _left(question, waiter) {
        Gio.bus_unwatch_name(waiter.watch);
        waiter.watch = 0;
        const i = question.waiters.indexOf(waiter);
        if (i >= 0)
            question.waiters.splice(i, 1);
        waiter.resolve(false);
        if (!question.done && !question.waiters.length)
            this._takeAway(question);
    }

    // the phone locked, or the screen went off, with the question up
    _sync() {
        if (this._question && this._keyguard.showing)
            this._takeAway(this._question);
    }

    _takeAway(question) {
        if (question.done)
            return;
        this._end(question);
        this._reply(question, false);
    }

    // the dialog away; no more answers for this question
    _end(question) {
        question.done = true;
        if (this._question === question)
            this._question = null;
        const dialog = question.dialog;
        question.dialog = null;
        dialog?.close();
    }

    _reply(question, on) {
        for (const waiter of question.waiters.splice(0)) {
            if (waiter.watch)
                Gio.bus_unwatch_name(waiter.watch);
            waiter.resolve(on);
        }
    }

    destroy() {
        this._keyguard.disconnectObject(this);
        this._location?.disconnectObject(this);
        // a Turn on's wait cut short: the switch is on already
        for (const [id, question] of this._timers) {
            GLib.source_remove(id);
            this._reply(question, this.locationOn);
        }
        this._timers.clear();
        const question = this._question;
        if (question)
            this._takeAway(question);
    }
}
