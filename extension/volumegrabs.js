// The volume keys' grabs: every grab of a volume key reports the key's release, and the extension knows each one's
// direction from the accelerator it was grabbed with.
//
// gnome-settings-daemon grabs the keys through the shell's D-Bus service (GrabAccelerators) without asking for their
// releases, since it acts on a press only, and mutter tells of a release only to a grab made with TRIGGER_RELEASE: the
// shell was never told that a volume key was let go, and chord.js took volume up as held from its first press on. The
// next press of the power key, however short, then opened the power menu (owner, 11-28: "even a short click opens the
// menu"). Here every grab of a volume key a client makes through the service is made with TRIGGER_RELEASE, and
// `directions` maps its action to +1 (up) or -1 (down), read off its accelerator; volume.js takes every press of them.
//
// The plain keys, XF86AudioRaiseVolume and XF86AudioLowerVolume, are held from the start: a client's grab of one made
// before (gnome-settings-daemon's, which asked for no release) is let go and grabbed again here, under an action of the
// extension's own, and a key no one holds yet is grabbed here too. A client that grabs the key later gets it handed
// over: the grab here is let go and the client's made in its place. So the keys work from the moment the extension is
// enabled, whatever gnome-settings-daemon does and whenever it does it. Before 12-18 a key no one held was left to
// gnome-settings-daemon to grab, and a disable and enable (a theme or font chosen in Settings) left volume up with no
// grab at all: the up key did nothing (S10e, 12-17 23:30 to 12-18 16:35).
//
// A key that is down when its client's grab comes is not let go and grabbed again: mutter reports a release only to
// the grab that took the press (keybindings.c process_event, release_pending), so a grab made then would never hear
// it. The release went on to the app in front, and the press's step waited out the chord's 150 ms, the key held for
// the chord until its repeats were overdue. That was a press in the moment between the extension's enable and
// gnome-settings-daemon's grabbing the keys again, after a theme or font chosen in Settings (12-23: the tests' check
// of a press "at once" failed now and then on the desk, and every time under qemu, where the test waits four times
// longer and gnome-settings-daemon does not). The grab held here becomes the client's instead, entered in the shell's
// books as its own grab of a client is (shellDBus.js _grabAcceleratorForSender); volume.js tells which keys are down.
//
// Given up (the extension disabled), the keys are gnome-settings-daemon's again, grabbed as it grabs them. Only it can
// make those grabs: it acts on the actions its own GrabAccelerators call was answered with, and a grab made here for it
// would be one more action it does not know, whose presses it ignores ("Could not find accelerator for accel id"). It
// grabs a key again whenever the key's setting changes (gsettings_changed_cb), so its volume keys' settings are
// changed and changed back, each through a value that binds the same keys, so that a shell that dies between the two
// writes leaves every key bound as it was: a key at its default is set to it and reset, a key the user set gets an
// empty binding more, which it skips (keys_sync_continue), and its value again. Each round is one write of all the
// keys, the first made once dconf has nothing else on its way and the second once the first is done: dconf merges
// writes that queue up behind one in flight, and passes on to no one a key whose merged value is the one it had, so
// that before 12-18, writing key by key, gnome-settings-daemon heard of volume-down alone (dconf-service's
// dconf_changeset_filter_changes). Only on a real disable: the extension stays enabled on the lock screen
// (metadata.json's session-modes have unlock-dialog), so a lock gives nothing back. The grabs made here are let go
// first; it lets go of its own. Where its settings cannot be written, a client's grab that was made again here is made
// once more for that client and its modes, without TRIGGER_RELEASE.
import Gio from 'gi://Gio';
import Meta from 'gi://Meta';
import Shell from 'gi://Shell';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';

const VOLUME = /^(<[^>]+>)*XF86Audio(Raise|Lower)Volume$/;
// the plain keys, held here, and their XKB keycodes (evdev KEY_VOLUMEDOWN 114 and KEY_VOLUMEUP 115, + 8), to find a
// grab of them without a press
const KEYS = [[122, 'XF86AudioLowerVolume'], [123, 'XF86AudioRaiseVolume']];
// gnome-settings-daemon's settings of the volume keys it grabs (plugins/media-keys/shortcuts-list.h)
const MEDIA_KEYS = 'org.gnome.settings-daemon.plugins.media-keys';
const GSD_VOLUME_KEYS = ['volume-down', 'volume-up', 'volume-down-quiet', 'volume-up-quiet', 'volume-down-precise',
    'volume-up-precise'];

// a volume key's direction by the accelerator it is grabbed with: +1 up, -1 down, 0 not a volume key
export function volumeDirection(accelerator) {
    const m = VOLUME.exec(accelerator ?? '');
    return !m ? 0 : m[2] === 'Raise' ? 1 : -1;
}

function mediaKeys() {
    const schema = Gio.SettingsSchemaSource.get_default()?.lookup(MEDIA_KEYS, true);
    return schema ? new Gio.Settings({settings_schema: schema}) : null;
}

export class VolumeGrabs {
    // @dbus: Main.shellDBusService; @settings: gnome-settings-daemon's media keys' (the tests: their own, or null for
    // none installed)
    constructor(dbus, settings = mediaKeys()) {
        this._dbus = dbus;
        this._settings = settings;
        this.directions = new Map();    // every volume key's grab whose presses come here: action -> +1 / -1
        this._held = new Map();         // the plain keys' grabs made here: action -> {accelerator, client}, client
                                        // {sender, modes} when it was a client's grab made again here
        this._down = new Set();         // the actions whose key is down: pressed, its release not yet come
        this._own = dbus._grabAcceleratorForSender;
        this._wrapped = (accelerator, modeFlags, grabFlags, sender) => {
            const direction = volumeDirection(accelerator);
            if (!direction)
                return this._own.call(dbus, accelerator, modeFlags, grabFlags, sender);
            // held here: handed over to the client's grab; the key down, the grab itself
            const held = [...this._held].find(([, h]) => h.accelerator === accelerator);
            if (held && this._down.has(held[0]) && !(grabFlags & ~Meta.KeyBindingFlags.TRIGGER_RELEASE) &&
                this._giveTo(held[0], modeFlags, sender))
                return held[0];
            if (held)
                this._letGo(held[0]);
            const action = this._own.call(dbus, accelerator, modeFlags,
                grabFlags | Meta.KeyBindingFlags.TRIGGER_RELEASE, sender);
            if (action !== Meta.KeyBindingAction.NONE)
                this.directions.set(action, direction);
            else if (held)
                this._hold(accelerator, held[1].client);
            return action;
        };
        dbus._grabAcceleratorForSender = this._wrapped;

        for (const [keycode, accelerator] of KEYS) {
            const action = global.display.get_keybinding_action(keycode, 0);
            if (!action) {
                this._hold(accelerator, null);
                continue;
            }
            // a binding that is not a client's (the shell's own): left as it is
            const sender = dbus._grabbedAccelerators.get(action);
            if (!sender) {
                log(`vibeos: ${accelerator}: bound to something else, left to it`);
                continue;
            }
            const modes = Main.wm._allowedKeybindings[Meta.external_binding_name_for_action(action)] ??
                Shell.ActionMode.ALL;
            if (dbus._ungrabAccelerator(action))
                this._hold(accelerator, {sender, modes});
            else
                log(`vibeos: ${accelerator}: its grab could not be taken over to report releases`);
        }
    }

    // a grab of a plain key here, in every action mode, its release reported
    _hold(accelerator, client) {
        const action = global.display.grab_accelerator(accelerator, Meta.KeyBindingFlags.TRIGGER_RELEASE);
        if (action === Meta.KeyBindingAction.NONE) {
            log(`vibeos: ${accelerator}: could not be grabbed`);
            return;
        }
        Main.wm.allowKeybinding(Meta.external_binding_name_for_action(action), Shell.ActionMode.ALL);
        this._held.set(action, {accelerator, client});
        this.directions.set(action, volumeDirection(accelerator));
    }

    // a plain key's grab held here, its key down, made @sender's for @modeFlags as the shell makes a client's grab its
    // own (shellDBus.js _grabAcceleratorForSender, after mutter's grab): false where the shell's books are not those
    _giveTo(action, modeFlags, sender) {
        const dbus = this._dbus;
        if (!(dbus._grabbedAccelerators instanceof Map) || !(dbus._grabbers instanceof Map) ||
            typeof dbus._onGrabberBusNameVanished !== 'function')
            return false;
        Main.wm.allowKeybinding(Meta.external_binding_name_for_action(action), modeFlags);
        dbus._grabbedAccelerators.set(action, sender);
        if (!dbus._grabbers.has(sender)) {
            dbus._grabbers.set(sender, Gio.bus_watch_name(Gio.BusType.SESSION, sender, 0, null,
                dbus._onGrabberBusNameVanished.bind(dbus)));
        }
        this._held.delete(action);
        return true;
    }

    _letGo(action) {
        Main.wm.allowKeybinding(Meta.external_binding_name_for_action(action), Shell.ActionMode.NONE);
        global.display.ungrab_accelerator(action);
        this._held.delete(action);
        this.directions.delete(action);
        this._down.delete(action);
    }

    // volume.js: a press of @action's key, whose presses come here, and its release
    keyDown(action) {
        this._down.add(action);
    }

    keyUp(action) {
        this._down.delete(action);
    }

    // a volume key's direction (+1 up, -1 down) if @action is the grab of one whose presses come here, else 0
    direction(action) {
        return this.directions.get(action) ?? 0;
    }

    // gnome-settings-daemon's volume keys' settings that it can be told of by a change (lists of bindings), or []
    _gsdKeys() {
        const schema = this._settings?.settings_schema;
        return schema ? GSD_VOLUME_KEYS.filter(k => schema.has_key(k) && this._settings.is_writable(k) &&
            schema.get_key(k).get_value_type().dup_string() === 'as') : [];
    }

    destroy() {
        const dbus = this._dbus;
        if (dbus._grabAcceleratorForSender === this._wrapped)
            dbus._grabAcceleratorForSender = this._own;
        const taken = [...this._held.values()].filter(h => h.client);
        // anything to give back: the keys held here, or a client's grabs made through the extension
        const theirs = [...this.directions.keys()].some(action => !this._held.has(action) &&
            dbus._grabbedAccelerators.has(action));
        const held = this._held.size > 0;
        for (const action of [...this._held.keys()])
            this._letGo(action);
        if (!held && !theirs)
            return;
        const keys = this._gsdKeys();
        if (!keys.length) {
            for (const {accelerator, client: {sender, modes}} of taken) {
                // its client gone from the bus: nothing to give back to
                if (dbus._grabbers && !dbus._grabbers.has(sender))
                    continue;
                if (dbus._grabAcceleratorForSender(accelerator, modes, Meta.KeyBindingFlags.NONE, sender) ===
                    Meta.KeyBindingAction.NONE)
                    log(`vibeos: ${accelerator}: its grab could not be made again as its client made it`);
            }
            return;
        }
        // a settings object of its own, delayed: each round one write of every key
        const settings = new Gio.Settings({settings_schema: this._settings.settings_schema});
        const before = keys.map(key => settings.get_user_value(key));
        Gio.Settings.sync();
        settings.delay();
        keys.forEach((key, i) => {
            if (before[i])
                settings.set_strv(key, [...before[i].deepUnpack(), '']);
            else
                settings.set_value(key, settings.get_default_value(key));
        });
        settings.apply();
        Gio.Settings.sync();
        keys.forEach((key, i) => {
            if (before[i])
                settings.set_value(key, before[i]);
            else
                settings.reset(key);
        });
        settings.apply();
        log('vibeos: volume keys: gnome-settings-daemon told to grab them again, as it grabs them');
    }
}
