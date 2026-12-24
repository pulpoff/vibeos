// NFC: the phone's tag reader, through neard (org.neard on the system bus: Debian's, which vibeos-session starts once
// the kernel has an adapter and lets the phone's user use: session/90-vibeos-nfc.rules, session/vibeos-neard.conf).
//
// As on Android, the reader looks for tags only while NFC is on (vibeos.Shell nfc-enabled: the quick settings' tile,
// Settings' Connection preferences > NFC) and the screen is on with the phone unlocked; otherwise neard's adapter is
// off (the controller powered down). neard's own polling is left as Debian ships it, off (no ConstantPoll, no
// DefaultPowered): this turns the adapter on, starts a poll loop, and starts another once a tag has gone.
//
// A tag is read once each time it comes, and nfcrecords.js says what for: a link opens in the default app for it, a
// text is a notification with Copy, a contact opens in Contacts (which asks before it imports it), a tag with records
// none of which VibeOS can use says so, and a tag with none says nothing. Nothing more: no tag is written, no card
// emulated, nothing sent to or taken from another phone (records under a device, not a tag, are let be), the secure
// element (org.neard.se) never asked, and a tag's identifier (Uid) neither read here nor logged.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Shell from 'gi://Shell';
import St from 'gi://St';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';
import * as MessageTray from 'resource:///org/gnome/shell/ui/messageTray.js';
import * as Signals from 'resource:///org/gnome/shell/misc/signals.js';

import {_} from './l10n.js';
import {CONTACT_TYPES, classify} from './nfcrecords.js';

const BUS = 'org.neard';
const ADAPTER = 'org.neard.Adapter';
const TAG = 'org.neard.Tag';
const RECORD = 'org.neard.Record';
const SCHEMA = 'vibeos.Shell';
const KEY = 'nfc-enabled';
const SETTLE_MS = 200;          // a tag's records come one by one once it is read: what it is for, after the last
const SHOWN_CHARS = 1000;       // of a text, in its notification (Copy copies all of it)
// a poll loop that ends again and again with no tag (a controller in trouble): after this many in this long, the
// next waits RESTING_S; a call that fails is tried again after FAILED_S, then twice as long each time, up to
// FAILED_MAX_S (a reader that does not come up is not asked every moment the phone is in use)
const RESTARTS = 5;
const RESTARTS_WITHIN_US = 10 * GLib.USEC_PER_SEC;
const RESTING_S = 30;
const FAILED_S = 2;
const FAILED_MAX_S = 64;

function prop(proxy, name) {
    return proxy?.get_cached_property(name)?.unpack() ?? null;
}

// record5 -> 5, for their order on the tag
function recordIndex(path) {
    return Number(/record(\d+)$/.exec(path)?.[1] ?? 0);
}

function parentOf(path) {
    return path.slice(0, path.lastIndexOf('/'));
}

export class Nfc extends Signals.EventEmitter {
    // @keyguard: keyguard.js's (showing, 'changed'); @power: power.js's (interactive, 'state-changed'); @open(app,
    // uri): opens @uri in @app (a Shell.App) as the shell opens a file in an app (service.js openUri)
    constructor({keyguard, power, open}) {
        super();
        this._keyguard = keyguard;
        this._power = power;
        this._open = open;
        const schema = Gio.SettingsSchemaSource.get_default()?.lookup(SCHEMA, true);
        this._settings = schema?.has_key(KEY) ? new Gio.Settings({schema_id: SCHEMA}) : null;
        this._enabled = this._settings?.get_boolean(KEY) ?? true;
        this._settings?.connectObject(`changed::${KEY}`, () => {
            this._enabled = this._settings.get_boolean(KEY);
            this.emit('changed');
            this._sync();
        }, this);
        this.present = false;
        this._manager = null;
        this._cancellable = new Gio.Cancellable();
        this._busy = false;             // a call to neard waits for its reply
        this._waitId = 0;               // the wait before the next call (RESTING_S, FAILED_S)
        this._failures = 0;             // calls that failed in a row
        this._wanted = false;           // what _want() said last
        // neard's Polling is its own idea, kept through a power off and a StopPollLoop the kernel refused: just
        // powered on, the controller is not polling whatever it says (fresh), and a stop that failed is not tried
        // again before the power off (stopFailed)
        this._fresh = false;
        this._stopFailed = false;
        this._starts = [];              // when the poll loops that found no tag started (µs, monotonic)
        this._tagSeen = false;          // a tag came since the last poll loop started
        this._tags = new Map();         // tag path -> -1 (read, no record yet), its settle timeout, or 0 (handled)
        this._source = null;
        keyguard.connectObject('changed', () => this._sync(), this);
        power.connectObject('state-changed', () => this._sync(), this);

        Gio.DBusObjectManagerClient.new(Gio.DBus.system, Gio.DBusObjectManagerClientFlags.DO_NOT_AUTO_START, BUS, '/',
            null, this._cancellable, (_o, res) => {
                try {
                    this._manager = Gio.DBusObjectManagerClient.new_finish(res);
                } catch (e) {
                    if (!e.matches?.(Gio.IOErrorEnum, Gio.IOErrorEnum.CANCELLED))
                        console.warn(`vibeos: NFC: no neard: ${e.message}`);
                    return;
                }
                this._manager.connectObject(
                    'object-added', (_m, obj) => this._added(obj),
                    'interface-added', (_m, obj) => this._added(obj),
                    'object-removed', (_m, obj) => this._removed(obj.get_object_path()),
                    'interface-removed', () => this._removed(null),
                    'interface-proxy-properties-changed', () => this._sync(),
                    // neard starting or stopping: every object comes or goes
                    'notify::name-owner', () => this._sync(),
                    this);
                for (const obj of this._manager.get_objects())
                    this._added(obj, true);
                this._sync();
            });
    }

    get enabled() {
        return this._enabled;
    }

    set enabled(on) {
        if (this._settings) {
            this._settings.set_boolean(KEY, on);
            return;
        }
        // a vibeos.Shell without the key: for this session
        this._enabled = on;
        this.emit('changed');
        this._sync();
    }

    _adapter() {
        let best = null;
        for (const obj of this._manager?.get_objects() ?? []) {
            const proxy = obj.get_interface(ADAPTER);
            if (proxy && (!best || obj.get_object_path() < best.get_object_path()))
                best = proxy;
        }
        return best;
    }

    // a tag (or another phone) in the adapter's field: neard starts no poll loop meanwhile
    _hasTarget(adapterPath) {
        return (this._manager?.get_objects() ?? []).some(obj => obj.get_object_path().startsWith(`${adapterPath}/`) &&
            (obj.get_interface(TAG) || obj.get_interface('org.neard.Device')));
    }

    _added(obj, quiet = false) {
        const path = obj.get_object_path();
        if (obj.get_interface(TAG) && !this._tags.has(path)) {
            this._tagSeen = true;
            // a tag there already when this started was read before: let be
            this._tags.set(path, quiet ? 0 : -1);
        }
        if (!quiet && obj.get_interface(RECORD))
            this._settle(parentOf(path));
        if (!quiet)
            this._sync();
    }

    // a record of @tag: what the tag is for, once its last record is in
    _settle(tag) {
        const state = this._tags.get(tag);
        // under another phone (a device, not a tag), or under a tag already handled
        if (state === undefined || state === 0)
            return;
        if (state > 0)
            GLib.source_remove(state);
        this._tags.set(tag, GLib.timeout_add(GLib.PRIORITY_DEFAULT, SETTLE_MS, () => {
            this._tags.set(tag, 0);
            this._handle(tag);
            return GLib.SOURCE_REMOVE;
        }));
    }

    // @gone: the object removed (object-removed), or null (an interface removed): the tags no longer there forgotten
    _removed(gone) {
        for (const [path, state] of [...this._tags]) {
            if (path !== gone && this._manager?.get_object(path)?.get_interface(TAG))
                continue;
            if (state > 0)
                GLib.source_remove(state);
            this._tags.delete(path);
        }
        this._sync();
    }

    // --- the reader on and off, and its poll loop

    _want() {
        return this._enabled && !!this._power?.interactive && !this._keyguard?.showing;
    }

    _sync() {
        const adapter = this._adapter();
        if (!!adapter !== this.present) {
            this.present = !!adapter;
            this.emit('changed');
        }
        // on and off again, unlocked or locked: no more waiting for an earlier try
        const want = this._want();
        if (want !== this._wanted) {
            this._wanted = want;
            this._failures = 0;
            this._stopFailed = false;
            this._starts = [];
            if (this._waitId)
                GLib.source_remove(this._waitId);
            this._waitId = 0;
        }
        if (!adapter || this._busy || this._waitId)
            return;
        const path = adapter.get_object_path();
        const powered = !!prop(adapter, 'Powered'), polling = !!prop(adapter, 'Polling');
        if (!want) {
            // the poll loop first: neard keeps its Polling through a power off
            if (powered && polling && !this._stopFailed)
                this._call(path, 'StopPollLoop', null);
            else if (powered)
                this._setPowered(path, false);
            this._starts = [];
            return;
        }
        if (!powered) {
            this._setPowered(path, true);
        } else if ((!polling || this._fresh) && !this._hasTarget(path)) {
            const now = GLib.get_monotonic_time();
            if (this._tagSeen)
                this._starts = [];
            this._starts = this._starts.filter(t => now - t < RESTARTS_WITHIN_US);
            if (this._starts.length >= RESTARTS) {
                console.warn('vibeos: NFC: the poll loop keeps ending with no tag; again in a while');
                this._starts = [];
                this._wait(RESTING_S);
                return;
            }
            this._starts.push(now);
            this._tagSeen = false;
            this._fresh = false;
            this._call(path, 'StartPollLoop', new GLib.Variant('(s)', ['Initiator']));
        }
    }

    _wait(seconds) {
        this._waitId = GLib.timeout_add_seconds(GLib.PRIORITY_DEFAULT, seconds, () => {
            this._waitId = 0;
            this._sync();
            return GLib.SOURCE_REMOVE;
        });
    }

    _setPowered(path, on) {
        this._call(path, 'Set', new GLib.Variant('(ssv)', [ADAPTER, 'Powered', GLib.Variant.new_boolean(on)]),
            'org.freedesktop.DBus.Properties', () => {
                this._fresh = on;
                this._stopFailed = false;
            });
    }

    // @done: after a reply that is no error, before the next look
    _call(path, method, params, iface = ADAPTER, done = null) {
        this._busy = true;
        Gio.DBus.system.call(BUS, path, iface, method, params, null, Gio.DBusCallFlags.NONE, 10000, this._cancellable,
            (bus, res) => {
                try {
                    bus.call_finish(res);
                } catch (e) {
                    if (e.matches?.(Gio.IOErrorEnum, Gio.IOErrorEnum.CANCELLED))
                        return;
                    this._busy = false;
                    Gio.DBusError.strip_remote_error(e);
                    console.warn(`vibeos: NFC: ${method === 'Set' ? 'Powered' : method}: ${e.message}`);
                    if (method === 'StopPollLoop')
                        this._stopFailed = true;
                    this._failures++;
                    this._wait(Math.min(FAILED_S * 2 ** (this._failures - 1), FAILED_MAX_S));
                    return;
                }
                this._busy = false;
                this._failures = 0;
                done?.();
                this._sync();
            });
    }

    // --- a tag read

    _records(tag) {
        return (this._manager?.get_objects() ?? [])
            .filter(obj => parentOf(obj.get_object_path()) === tag && obj.get_interface(RECORD))
            .sort((a, b) => recordIndex(a.get_object_path()) - recordIndex(b.get_object_path()))
            .map(obj => {
                const r = obj.get_interface(RECORD);
                return {
                    type: prop(r, 'Type'),
                    uri: prop(r, 'URI'),
                    text: prop(r, 'Representation'),
                    mime: prop(r, 'MIME'),
                    payload: r.get_cached_property('MIMEPayload')?.get_data_as_bytes()?.toArray() ?? null,
                };
            });
    }

    _handle(tag) {
        // read while unlocked, but locked by now: nothing opens over the lock screen
        if (!this._want())
            return;
        const what = classify(this._records(tag));
        switch (what.kind) {
        case 'link':
            if (this._openIn(Gio.AppInfo.get_default_for_uri_scheme(what.scheme), what.uri))
                return;
            // no app for it: shown as text
            this._notifyText(what.uri);
            return;
        case 'text':
            this._notifyText(what.text);
            return;
        case 'contact':
            if (this._openContact(what.payload))
                return;
            break;
        case 'empty':
            return;
        }
        this._notify(new MessageTray.Notification({
            source: this._ensureSource(),
            /* TRANSLATORS: an NFC tag was read; its body says what came of it */
            title: _('NFC tag'),
            /* TRANSLATORS: an NFC tag holds something (a Wi-Fi network, an Android app) that no app here opens */
            body: _('No app can open this tag.'),
            isTransient: true,
        }));
    }

    _openIn(info, uri) {
        const app = info ? Shell.AppSystem.get_default().lookup_app(info.get_id()) : null;
        if (!app)
            return false;
        this._open(app, uri);
        return true;
    }

    // a vCard: into a file of the user's own (the cache, 0600), which Contacts opens and asks about
    _openContact(payload) {
        const info = CONTACT_TYPES.map(t => Gio.AppInfo.get_default_for_type(t, false)).find(i => i) ?? null;
        if (!info)
            return false;
        const dir = GLib.build_filenamev([GLib.get_user_cache_dir(), 'vibeos-nfc']);
        const file = Gio.File.new_for_path(GLib.build_filenamev([dir, 'contact.vcf']));
        try {
            GLib.mkdir_with_parents(dir, 0o700);
            file.replace_contents(payload, null, false,
                Gio.FileCreateFlags.PRIVATE | Gio.FileCreateFlags.REPLACE_DESTINATION, null);
        } catch (e) {
            console.warn(`vibeos: NFC: a contact not saved: ${e.message}`);
            return false;
        }
        return this._openIn(info, file.get_uri());
    }

    _notifyText(text) {
        const shown = text.length > SHOWN_CHARS ? `${text.slice(0, SHOWN_CHARS)}…` : text;
        const notification = new MessageTray.Notification({
            source: this._ensureSource(),
            title: _('NFC tag'),
            body: shown,
            urgency: MessageTray.Urgency.HIGH,
        });
        /* TRANSLATORS: a button on an NFC tag's notification: its text to the clipboard */
        notification.addAction(_('Copy'), () => St.Clipboard.get_default().set_text(St.ClipboardType.CLIPBOARD, text));
        this._notify(notification);
    }

    _notify(notification) {
        this._ensureSource().addNotification(notification);
    }

    _ensureSource() {
        if (!this._source) {
            this._source = new MessageTray.Source({
                /* TRANSLATORS: the name NFC tags' notifications show, as an app's */
                title: _('NFC'),
                icon: new Gio.ThemedIcon({names: ['vibeos-nfc-symbolic', 'dialog-information-symbolic']}),
            });
            this._source.connect('destroy', () => (this._source = null));
            Main.messageTray.add(this._source);
        }
        return this._source;
    }

    destroy() {
        // the reader off as the shell goes (a restart turns it on again): its poll loop first, as in _sync
        const adapter = this._adapter();
        if (adapter && prop(adapter, 'Powered')) {
            const path = adapter.get_object_path();
            if (prop(adapter, 'Polling'))
                Gio.DBus.system.call(BUS, path, ADAPTER, 'StopPollLoop', null, null, Gio.DBusCallFlags.NONE, -1, null,
                    null);
            Gio.DBus.system.call(BUS, path, 'org.freedesktop.DBus.Properties', 'Set',
                new GLib.Variant('(ssv)', [ADAPTER, 'Powered', GLib.Variant.new_boolean(false)]), null,
                Gio.DBusCallFlags.NONE, -1, null, null);
        }
        this._keyguard.disconnectObject(this);
        this._power.disconnectObject(this);
        this._settings?.disconnectObject(this);
        this._manager?.disconnectObject(this);
        this._cancellable.cancel();
        if (this._waitId)
            GLib.source_remove(this._waitId);
        this._waitId = 0;
        for (const id of this._tags.values()) {
            if (id > 0)
                GLib.source_remove(id);
        }
        this._tags.clear();
        this._source?.destroy();
        this._source = null;
        this._manager = null;
    }
}
