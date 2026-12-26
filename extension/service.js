// vibeos.Shell on the session bus: what the launcher asks of the shell.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Meta from 'gi://Meta';
import Shell from 'gi://Shell';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';

import {isAppWindow} from './appwindows.js';
import {KeyboardClaims} from './keyboard/claims.js';
import {dismissKeyboard, keyboardClaimChanged, keyboardOverlays} from './keyboard/keyboard.js';
import {KeyboardMotion} from './keyboard/motion.js';
import {LaunchTransition} from './launch.js';
import {Navigation} from './navigation.js';
import {ORIENTATION_TAGS} from './rotation.js';
import {openAppInfo, setExpectWindow, settingsApp} from './settings.js';

const IFACE = `<node>
  <interface name="vibeos.Shell">
    <!-- start an app; from = the icon's rectangle on screen, in pixels, the window grows out of it; icon = the
         launcher's picture of the icon (a PNG, for the splash), or '' for the app's themed icon. Asked by the
         launcher on a TV (tvhome.js), the app opens on the TV instead, maximized, without growing from the icon -->
    <method name="Launch">
      <arg type="s" name="app_id" direction="in"/>
      <arg type="(dddd)" name="from" direction="in"/>
      <arg type="s" name="icon" direction="in"/>
    </method>
    <!-- "App info" from the launcher on a TV (tvhome.js): Settings on the app's page, on the TV -->
    <method name="AppInfo">
      <arg type="s" name="app_id" direction="in"/>
    </method>
    <!-- an app's own shortcut (its desktop file's action) from the launcher on a TV: it opens on the TV -->
    <method name="LaunchAction">
      <arg type="s" name="app_id" direction="in"/>
      <arg type="s" name="action" direction="in"/>
    </method>
    <!-- open a file in an app as a launch out of the file's box: an app opening one of its files (Files). uri: the
         file; app_id: the app for it (a desktop file id); from: the file's box in the caller's window, in its
         surface's px. Back at the root of the window it opens in takes it back into the file (back.js) -->
    <method name="Open">
      <arg type="s" name="uri" direction="in"/>
      <arg type="s" name="app_id" direction="in"/>
      <arg type="(dddd)" name="from" direction="in"/>
    </method>
    <!-- the icons on the launcher's current page and dock: app id, the icon's box on screen in pixels, its picture
         (a PNG, or '') -->
    <method name="Icons">
      <arg type="a(s(dddd)s)" name="icons" direction="in"/>
    </method>
    <!-- the launcher's app drawer opened (or started to) or closed -->
    <method name="Drawer">
      <arg type="b" name="open" direction="in"/>
    </method>
    <!-- reloads the shell extension (Settings, after a theme that only takes effect at the next one, like the
         top shade's "gnome": shellthemes.js). Replies at once, then reloads on the next turn of the loop, so the
         reply reaches the caller before the extension that would otherwise be answering it is torn down -->
    <method name="RestartShell"/>
    <!-- Android's full-screen intent (Notification.Builder.setFullScreenIntent): an app's urgent screen, a ringing alarm
         or a call coming in, starts when the phone is asleep or locked, and the screen comes on for it; with the phone
         in use the app's heads-up notification is enough. app_id: a desktop file id; started: whether it started it.
         Over the lock screen it shows if its desktop file says X-Vibeos-ShowWhenLocked=true (whenlocked.js) -->
    <method name="LaunchFullScreen">
      <arg type="s" name="app_id" direction="in"/>
      <arg type="b" name="started" direction="out"/>
    </method>
    <!-- Android hands a key to the focused activity first, and a ringing alarm or timer stops on a volume key. Here
         the volume keys are the shell's, so an app asks for them: while a window of app_id (the caller's GApplication
         id) has the focus, a volume key does not change the volume but activates the app's "volume-key" action, with
         1 for up and -1 for down, when it is pressed. take = false gives them back, and so does the caller leaving
         the bus. -->
    <method name="TakeVolumeKeys">
      <arg type="s" name="app_id" direction="in"/>
      <arg type="b" name="take" direction="in"/>
    </method>
    <!-- how much of the window in front the on-screen keyboard covers: the logical pixels from the keys' top edge down
         to the window's bottom, 0 when the keyboard is down. A window the shell slides up over the keys, or fits
         above them, is not counted; one whose app's desktop file says X-Vibeos-Keyboard=overlay, or whose app
         claimed the keys (HandleKeyboard), is, and the app makes room itself (keyboard.js). Changes are announced
         as the keyboard starts to come up and to go down, and whenever the keys' height, the window in front or its
         size or place change while they are up (a turn of the screen), or a claim is made or ends. -->
    <property name="KeyboardOverlap" type="u" access="read"/>
    <!-- an app makes room for the on-screen keyboard itself while it runs: with on = true, the windows of app_id
         (the caller's GApplication id, its desktop file's id without ".desktop") are what an X-Vibeos-Keyboard=overlay
         app's are: the keys go over them with no slide and no fit, and KeyboardOverlap and KeyboardMotion are told for
         them. It is for an app that can do it only some of the time (with an optional helper) and so cannot ship the
         desktop key. on = false gives the keyboard back to the shell, and so does the caller leaving the bus (a crash
         included): the windows are slid or fitted again, at once if the keys are up (keyboard/claims.js). -->
    <method name="HandleKeyboard">
      <arg type="s" name="app_id" direction="in"/>
      <arg type="b" name="on" direction="in"/>
    </method>
    <!-- the keys start to slide in or out, for a window whose app's desktop file says X-Vibeos-Keyboard=overlay, or
         whose app claimed the keys (HandleKeyboard), so the app moves its own bottom with them on each frame rather
         than jumping to KeyboardOverlap (keyboard/motion.js).
         from, to: the keys' top edge above the window's bottom at the slide's start and end, in logical pixels,
         negative while it is below it; the keys cover max(0, edge) of the window, and at the end that is
         KeyboardOverlap. start: the slide's first frame, in microseconds of CLOCK_MONOTONIC, the clock of
         g_get_monotonic_time() and of a GdkFrameClock's frame time; announced at that frame, so it is in the past
         when it arrives. duration: in milliseconds; 0 when the keys are there at once (animations off, or their
         height changed while they are up). curve: the easing's name, as Clutter's AnimationMode and Adw.Easing
         have it: 'ease-out-cubic' in, 'ease-in-quad' out, 'linear' for a jump; a swipe down let go eases out with
         'ease-out-expo' back up or 'ease-out-back' down. At time t the edge is
         from + (to - from) * curve((t - start) / duration). A slide that takes over one still running is announced
         again, and so is one whose keys change height during it, with its start kept. While a swipe down holds the
         keys under the finger nothing is announced; where it lets go is the next slide's from. -->
    <signal name="KeyboardMotion">
      <arg type="i" name="from"/>
      <arg type="i" name="to"/>
      <arg type="x" name="start"/>
      <arg type="u" name="duration"/>
      <arg type="s" name="curve"/>
    </signal>
    <!-- true when the shell follows a window's toplevel tag "vibeos-orientation:landscape" or ":portrait" until the
         phone is next turned (rotation.js): with a mutter that has the tags and whose patch list, beside its library,
         has 0007 (share/vibeos/mutter-patches). Android apps' composer tags an app's window only for a shell that says
         so, asked once per start of Android, after Android has started (vibeos-android-boot-guard) -->
    <property name="OrientationTags" type="b" access="read"/>
    <!-- the screen's brightness as the quick settings' slider shows it and sets it, 0..1; -1 when the phone has no
         backlight the shell drives. For Agent, which sets it when asked ("brightness to 50 percent") -->
    <property name="Brightness" type="d" access="readwrite"/>
    <!-- the always-on display shows: the screen is off with vibeos.Shell aod on (power.js). For the sleep daemon
         (s10e-sleepd, r8s-sleepd), which wakes a sleeping phone every AodInterval minutes for the AOD's time. A panel
         with a low power mode (the S10e's) is lit for black as well, so the panel cannot tell the AOD from black.
         Changes are announced -->
    <property name="AodShowing" type="b" access="read"/>
    <!-- vibeos.Shell aod-interval: every how many minutes the sleep daemon wakes a sleeping phone to bring the AOD
         up to date (s10e-sleepd, r8s-sleepd read it before each sleep); 0 when the key is not there -->
    <property name="AodInterval" type="u" access="read"/>
    <!-- the app whose window has the focus while the screen is on, its id (its desktop file's, without ".desktop");
         "" with the screen off, or with no app's window in front. For the data usage daemon (vibeos-datausage),
         which counts an app's traffic in front apart from its traffic behind. Changes are announced -->
    <property name="FocusedApp" type="s" access="read"/>
    <!-- the apps open now, the ones recents shows a card for, the most recently used first: each app's id (its
         desktop file's, without ".desktop") and its name. For Agent, which answers "which apps are open?" -->
    <method name="RunningApps">
      <arg type="a(ss)" name="apps" direction="out"/>
    </method>
    <!-- the notifications in the shade now, the newest first: each one's app id (its desktop file's, without
         ".desktop", or the sender's name), the app's name, the title, the body, and when it came (Unix seconds). For
         Agent, which answers "what did I miss?" with counts and app names, and reads them only when asked -->
    <method name="Notifications">
      <arg type="a(ssssx)" name="notifications" direction="out"/>
    </method>
    <!-- Android's KeyguardManager.createConfirmDeviceCredentialIntent: the owner's PIN or pattern asked for, for an
         app that must know the owner is in front of the phone (Vibe, before its voice sample is replaced or deleted).
         The phone locks and its bouncer comes up; confirmed is true once the secret was entered and the phone is
         unlocked again, back in the app. The bouncer leaving without it (back, a swipe down, the screen going off)
         answers false, and the phone stays locked. With no secret (swipe), true at once; while the phone is locked,
         or another app's confirmation waits, false. app_id: the caller's desktop file id, for the journal. -->
    <!-- A fingerprint sensor in the power key (the POCO X3's) is touched with the key, and a press of the key would
         turn the screen off under the finger. So while an app sets a fingerprint up, as Android does while it enrols
         one (SideFpsEventHandler), a short press of the key with a window of app_id (the caller's GApplication id) in
         front turns nothing off and shows Android's "To end setup, turn off screen" with Turn off (sidefps.js).
         enrolling = false ends it, and so does the caller leaving the bus. -->
    <method name="FingerprintEnrolling">
      <arg type="s" name="app_id" direction="in"/>
      <arg type="b" name="enrolling" direction="in"/>
    </method>
    <method name="ConfirmOwner">
      <arg type="s" name="app_id" direction="in"/>
      <arg type="b" name="confirmed" direction="out"/>
    </method>
    <!-- Android's location settings dialog: an app that needs the phone's position while Location
         (org.gnome.system.location enabled) is off asks, and the shell offers "Turn on Location?" with Turn on, Not
         now and Settings (locationprompt.js). on: whether Location is on once the question is over, true at once when
         it is on already; the reply waits for the user, so call it without a timeout. app_id: the caller's desktop
         file id without ".desktop", which the question names. user_action: true for a tap of the user's (the app's
         "Location is off" line, its my-location button), which always asks; false for the app's own need (its
         start), which asks only while the app is in front and never after its Not now, until Location is next
         turned on. Not asked while the phone is locked or its screen off. Apps never write the switch themselves:
         they start GeoClue again when it goes on (libvibeos's vibeos-location.h) -->
    <method name="AskLocation">
      <arg type="s" name="app_id" direction="in"/>
      <arg type="b" name="user_action" direction="in"/>
      <arg type="b" name="on" direction="out"/>
    </method>
  </interface>
</node>`;

// what a launch grows out of when no window of the caller's gives a box: a small one in the screen's middle
function middleBox() {
    const area = Main.layoutManager.getWorkAreaForMonitor(Main.layoutManager.primaryIndex);
    const s = Math.min(area.width, area.height) / 5;
    return {x: area.x + (area.width - s) / 2, y: area.y + (area.height - s) / 2, w: s, h: s};
}

export class Service {
    constructor(home) {
        this._home = home;
        this._launch = new LaunchTransition(home);
        this._nav = new Navigation(home);
        this._nav.onGestureBegin = () => {
            this._launch.cancelSplash();
            // the keyboard goes with the app (and the key a swipe from its bottom row landed on lets go)
            dismissKeyboard();
        };
        setExpectWindow(app => this._launch.expect(app));
        this.external = null;           // tvhome.js's ExternalHome, while there is one
        this._volumeKeys = new Map();   // app id -> {sender, watch}: who took the volume keys
        this._enrolling = new Map();    // app id -> {sender, watch}: who sets a fingerprint up (FingerprintEnrolling)
        this.enrollingChanged = null;   // sidefps.js's: called when that changes
        this._confirming = false;       // an app's ConfirmOwner waits for the bouncer
        this._locationPrompts = null;   // AskLocation's
        this._overlap = 0;
        this._power = null;
        this._powerId = 0;
        this._aodShowing = false;       // as last announced
        this._focusedApp = '';          // as last announced
        const schema = Gio.SettingsSchemaSource.get_default()?.lookup('vibeos.Shell', true);
        this._vibeos = schema?.has_key('aod-interval') ? new Gio.Settings({settings_schema: schema}) : null;
        this._sizedKeyboard = null;     // the keyboard whose height is watched
        this._sizedWindow = null;       // and the window in front, whose size and place are
        Main.keyboard.connectObject('visibility-changed', () => this._updateOverlap(), this);
        // (the window tracker's focus_app follows the same notify, connected to before this one)
        global.display.connectObject('notify::focus-window', () => {
            this._updateOverlap();
            this._syncFocusedApp();
        }, this);
        this._impl = Gio.DBusExportedObject.wrapJSObject(IFACE, this);
        this._impl.export(Gio.DBus.session, '/vibeos/Shell');
        this._keyboardClaims = new KeyboardClaims(appId => {
            keyboardClaimChanged(appId);
            this._updateOverlap();
        });
        this._motion = new KeyboardMotion((...motion) =>
            this._impl.emit_signal('KeyboardMotion', new GLib.Variant('(iixus)', motion)));
        // (a plain connect: the settings object is the service's own, and the AOD test has no shell to give it
        // connectObject)
        this._intervalId = this._vibeos?.connect('changed::aod-interval', () =>
            this._impl.emit_property_changed('AodInterval', GLib.Variant.new_uint32(this.AodInterval))) ?? 0;
        this._nameId = Gio.bus_own_name(Gio.BusType.SESSION, 'vibeos.Shell',
            Gio.BusNameOwnerFlags.REPLACE, null, null, null);
    }

    LaunchAsync([appId, from, icon], invocation) {
        invocation.return_value(null);
        const app = Shell.AppSystem.get_default().lookup_app(appId);
        if (!app) {
            console.warn(`vibeos: no app ${appId}`);
            return;
        }
        // the caller is the TV's launcher only by its bus name, which tvhome.js checked is that launcher's process
        const monitor = this.external?.monitorFor(invocation.get_sender()) ?? null;
        if (monitor !== null)
            this._launch.launchOn(app, monitor);
        else
            this._launch.launch(app, from, icon);
    }

    AppInfoAsync([appId], invocation) {
        invocation.return_value(null);
        const monitor = this.external?.monitorFor(invocation.get_sender()) ?? null;
        const settings = settingsApp();
        if (monitor !== null && settings)
            this._launch.launchOn(settings, monitor, () => openAppInfo(appId));
        else
            openAppInfo(appId);
    }

    LaunchActionAsync([appId, action], invocation) {
        invocation.return_value(null);
        const app = Shell.AppSystem.get_default().lookup_app(appId);
        if (!app) {
            console.warn(`vibeos: no app ${appId}`);
            return;
        }
        const start = () => app.launch_action(action, global.get_current_time(), -1);
        const monitor = this.external?.monitorFor(invocation.get_sender()) ?? null;
        if (monitor !== null)
            this._launch.launchOn(app, monitor, start);
        else
            start();
    }

    // The caller is known by its bus name's process: its window holds the box, at the window's surface. No window
    // of the caller's (it has none, or gave none): from a small box in the screen's middle.
    OpenAsync([uri, appId, from], invocation) {
        const app = Shell.AppSystem.get_default().lookup_app(appId);
        if (!app) {
            invocation.return_dbus_error('org.freedesktop.DBus.Error.InvalidArgs', `No app ${appId}`);
            return;
        }
        Gio.DBus.session.call('org.freedesktop.DBus', '/org/freedesktop/DBus', 'org.freedesktop.DBus',
            'GetConnectionUnixProcessID', new GLib.Variant('(s)', [invocation.get_sender()]),
            new GLib.VariantType('(u)'), Gio.DBusCallFlags.NONE, -1, null, (bus, res) => {
                let pid = -1;
                try {
                    [pid] = bus.call_finish(res).deepUnpack();
                } catch {}
                const wins = global.display.get_tab_list(Meta.TabList.NORMAL, null).filter(w => w.get_pid() === pid);
                const opener = wins.find(w => w.has_focus()) ?? wins[0] ?? null;
                let box;
                if (opener && from[2] > 0 && from[3] > 0) {
                    const buf = opener.get_buffer_rect();
                    box = {x: buf.x + from[0], y: buf.y + from[1], w: from[2], h: from[3]};
                } else {
                    box = middleBox();
                }
                this._launch.open(app, box, uri, opener);
                invocation.return_value(null);
            });
    }

    get KeyboardOverlap() {
        return this._overlap;
    }

    get Brightness() {
        return Main.brightnessManager.globalScale?.value ?? -1;
    }

    set Brightness(value) {
        const scale = Main.brightnessManager.globalScale;
        if (scale)
            scale.value = Math.clamp(value, 0, 1);
    }

    // The keys' top edge against the bottom of the window in front. The keyboard is measured, not where it is in its
    // slide: the app hears the end of the slide at its start, and moves with it. Measured again whenever either
    // changes: turned, the keys get their new height a frame before the app's window its new size, and an overlap
    // worked out only then, against the window as it was, stayed (2026-11-30: the Terminal's text slid far up in
    // landscape, or left under the keys back upright).
    _updateOverlap() {
        const keyboard = Main.keyboard._keyboard ?? null;
        if (keyboard !== this._sizedKeyboard) {
            this._sizedKeyboard?.disconnectObject(this);
            this._sizedKeyboard = keyboard;
            keyboard?.connectObject('notify::height', () => this._updateOverlap(), 'destroy', () => {
                this._sizedKeyboard = null;
            }, this);
        }
        const window = global.display.focus_window;
        if (window !== this._sizedWindow) {
            this._sizedWindow?.disconnectObject(this);
            this._sizedWindow = window;
            window?.connectObject('size-changed', () => this._updateOverlap(),
                'position-changed', () => this._updateOverlap(), 'unmanaged', () => {
                    this._sizedWindow = null;
                }, this);
        }
        let overlap = 0;
        const monitor = Main.layoutManager.keyboardMonitor;
        if (Main.keyboard.visible && keyboard && monitor && window && keyboardOverlays(window)) {
            const top = monitor.y + monitor.height - keyboard.height;
            const frame = window.get_frame_rect();
            overlap = Math.max(0, Math.round(frame.y + frame.height - top));
        }
        if (overlap === this._overlap)
            return;
        this._overlap = overlap;
        this._impl.emit_property_changed('KeyboardOverlap', GLib.Variant.new_uint32(overlap));
    }

    // the navigation (a tablet's taskbar works with it)
    get navigation() {
        return this._nav;
    }

    Icons(icons) {
        this._nav.setIcons(icons);
    }

    Drawer(open) {
        this._nav.drawerOpen = open;
    }

    // Settings calls this once the owner has confirmed the restart a theme they just picked needs. Reloading the
    // extension that is itself answering this call, from inside the call, would tear this object down while its own
    // method is still on the stack; GLib.idle_add waits for the reply to go out first
    RestartShell() {
        GLib.idle_add(GLib.PRIORITY_DEFAULT, () => {
            const manager = Main.extensionManager;
            manager.reloadExtension(manager.lookup('shell@vibeos')).catch(e =>
                logError(e, 'vibeos: restarting the shell'));
            return GLib.SOURCE_REMOVE;
        });
    }

    ConfirmOwnerAsync([appId], invocation) {
        const keyguard = this._keyguard;
        const answer = confirmed => invocation.return_value(new GLib.Variant('(b)', [confirmed]));
        if (!keyguard) {
            invocation.return_dbus_error('org.freedesktop.DBus.Error.Failed', 'The lock screen is not running');
            return;
        }
        if (!keyguard._secure) {
            answer(true);
            return;
        }
        if (keyguard.showing || this._confirming) {
            answer(false);
            return;
        }
        console.log(`vibeos: ${appId} asks for the owner's secret`);
        this._confirming = true;
        let answered = false;
        const once = confirmed => {
            if (answered)
                return;
            answered = true;
            this._confirming = false;
            answer(confirmed);
        };
        keyguard.lock();
        keyguard.dismissThen(() => once(true), () => once(false));
    }

    AskLocationAsync([appId, userAction], invocation) {
        const answer = on => invocation.return_value(new GLib.Variant('(b)', [on]));
        if (!this._locationPrompts) {
            invocation.return_dbus_error('org.freedesktop.DBus.Error.Failed', 'The shell cannot ask for Location');
            return;
        }
        this._locationPrompts.ask(appId, userAction, invocation.get_connection(), invocation.get_sender())
            .then(answer, e => {
                logError(e, 'vibeos: the Location question');
                answer(false);
            });
    }

    // locationprompt.js's LocationPrompts, which AskLocation asks
    setLocationPrompts(prompts) {
        this._locationPrompts = prompts;
    }

    setKeyguard(keyguard) {
        this._keyguard = keyguard;
        this._nav.setKeyguard(keyguard);
    }

    // power.js's Power: whether the screen is on, and waking it
    setPower(power) {
        if (this._powerId)
            this._power.disconnect(this._powerId);
        this._power = power;
        this._powerId = power?.connect('state-changed', () => {
            this._syncAod();
            this._syncFocusedApp();
        }) ?? 0;
        this._syncAod();
        this._syncFocusedApp();
    }

    get AodShowing() {
        return this._power?.aodShowing ?? false;
    }

    get AodInterval() {
        return this._vibeos?.get_uint('aod-interval') ?? 0;
    }

    _syncAod() {
        const showing = this.AodShowing;
        if (showing === this._aodShowing)
            return;
        this._aodShowing = showing;
        this._impl.emit_property_changed('AodShowing', GLib.Variant.new_boolean(showing));
    }

    get FocusedApp() {
        if (this._power && !this._power.interactive)
            return '';
        return Shell.WindowTracker.get_default().focus_app?.get_id()?.replace(/\.desktop$/, '') ?? '';
    }

    _syncFocusedApp() {
        const app = this.FocusedApp;
        if (app === this._focusedApp)
            return;
        this._focusedApp = app;
        this._impl.emit_property_changed('FocusedApp', GLib.Variant.new_string(app));
    }

    get OrientationTags() {
        return ORIENTATION_TAGS;
    }

    LaunchFullScreen(appId) {
        if (this._power?.interactive && !this._keyguard?.showing)
            return false;
        // an app id ("vibeos.Clock.Ringing") or a desktop id ("vibeos.Clock.Ringing.desktop")
        const appSystem = Shell.AppSystem.get_default();
        const app = appSystem.lookup_app(appId) ?? appSystem.lookup_app(`${appId}.desktop`);
        if (!app) {
            console.warn(`vibeos: no app ${appId} to launch full-screen`);
            return false;
        }
        app.activate();
        this._power?.wakeUp('full-screen');
        return true;
    }

    RunningApps() {
        const tracker = Shell.WindowTracker.get_default();
        const seen = new Set();
        const apps = [];
        // recents' order: the tab list is the most recently used first (every workspace's)
        for (const win of global.display.get_tab_list(Meta.TabList.NORMAL, null)) {
            if (!this._nav.isTask(win))
                continue;
            const app = tracker.get_window_app(win);
            const id = app?.get_id().replace(/\.desktop$/, '');
            if (!id || seen.has(id))
                continue;
            seen.add(id);
            apps.push([id, app.get_name()]);
        }
        return apps;
    }

    Notifications() {
        const list = [];
        for (const source of Main.messageTray.getSources()) {
            const id = (source.app?.get_id() ?? source.policy?.id ?? '').replace(/\.desktop$/, '');
            for (const n of source.notifications) {
                const when = n.datetime?.to_unix() ?? 0;
                list.push([id, source.title ?? '', n.title ?? '', n.body ?? n.bannerBodyText ?? '', when]);
            }
        }
        list.sort((a, b) => b[4] - a[4]);
        return list;
    }

    HandleKeyboardAsync([appId, on], invocation) {
        this._keyboardClaims.handle(appId, on, invocation);
        invocation.return_value(null);
    }

    TakeVolumeKeysAsync([appId, take], invocation) {
        this._giveVolumeKeysBack(appId);
        if (take) {
            const sender = invocation.get_sender();
            const watch = Gio.bus_watch_name_on_connection(invocation.get_connection(), sender,
                Gio.BusNameWatcherFlags.NONE, null, () => this._giveVolumeKeysBack(appId));
            this._volumeKeys.set(appId, {sender, watch});
        }
        invocation.return_value(null);
    }

    _giveVolumeKeysBack(appId) {
        const taker = this._volumeKeys.get(appId);
        if (!taker)
            return;
        Gio.bus_unwatch_name(taker.watch);
        this._volumeKeys.delete(appId);
    }

    FingerprintEnrollingAsync([appId, enrolling], invocation) {
        this._enrollingEnded(appId, false);
        if (enrolling) {
            const sender = invocation.get_sender();
            const watch = Gio.bus_watch_name_on_connection(invocation.get_connection(), sender,
                Gio.BusNameWatcherFlags.NONE, null, () => this._enrollingEnded(appId));
            this._enrolling.set(appId, {sender, watch});
        }
        console.log(`vibeos: ${appId} ${enrolling ? 'sets a fingerprint up' : 'is done setting a fingerprint up'}`);
        invocation.return_value(null);
        this.enrollingChanged?.();
    }

    _enrollingEnded(appId, tell = true) {
        const app = this._enrolling.get(appId);
        if (!app)
            return;
        Gio.bus_unwatch_name(app.watch);
        this._enrolling.delete(appId);
        if (tell)
            this.enrollingChanged?.();
    }

    // the app id of the window in front, as an app gives it (its GApplication id), or null
    _focusAppId() {
        return Shell.WindowTracker.get_default().focus_app?.get_id().replace(/\.desktop$/, '') ?? null;
    }

    // sidefps.js: whether the app in front sets a fingerprint up
    get fingerprintEnrolling() {
        const appId = this._focusAppId();
        return !!appId && this._enrolling.has(appId);
    }

    // volume.js: whether the app in front took the volume keys; if so, a function that hands it one (+1 or -1)
    volumeKeysTaker() {
        const app = Shell.WindowTracker.get_default().focus_app;
        const appId = app?.get_id().replace(/\.desktop$/, '');
        const taker = appId && this._volumeKeys.get(appId);
        if (!taker)
            return null;
        // the GApplication's object path: its id as a path, vibeos.Clock.Ringing at /vibeos/Clock/Ringing
        const path = `/${appId.replaceAll('.', '/')}`;
        return direction => Gio.DBus.session.call(taker.sender, path, 'org.freedesktop.Application',
            'ActivateAction', new GLib.Variant('(sava{sv})', ['volume-key', [new GLib.Variant('i', direction)], {}]),
            null, Gio.DBusCallFlags.NONE, -1, null, null);
    }

    // the side button's recents (keylaunch.js)
    toggleRecents() {
        this._nav.toggleRecents();
    }

    // A link or a file the shell itself opens in @app (an NFC tag's, nfc.js): as Open's with no window of the caller's
    openUri(app, uri) {
        this._launch.open(app, middleBox(), uri, null);
    }

    // An app a key opens (keylaunch.js), with the launch's animation out of a box in the screen's middle, as an app
    // opened from another; one already in front only stays there
    launchApp(app) {
        const focus = global.display.focus_window;
        if (isAppWindow(focus, app)) {
            Main.activateWindow(focus);
            return;
        }
        const index = Main.layoutManager.primaryIndex;
        const area = Main.layoutManager.getWorkAreaForMonitor(index);
        const scale = global.display.get_monitor_scale(index);
        const s = Math.min(area.width, area.height) / 5;
        this._launch.launch(app, [(area.x + (area.width - s) / 2) * scale, (area.y + (area.height - s) / 2) * scale,
            s * scale, s * scale], '');
    }

    destroy() {
        Main.keyboard.disconnectObject(this);
        this._motion.destroy();
        this._keyboardClaims.destroy();
        global.display.disconnectObject(this);
        if (this._intervalId)
            this._vibeos.disconnect(this._intervalId);
        this._intervalId = 0;
        this._sizedKeyboard?.disconnectObject(this);
        this._sizedWindow?.disconnectObject(this);
        setExpectWindow(null);
        this._launch.destroy();
        this._nav.destroy();
        for (const appId of [...this._volumeKeys.keys()])
            this._giveVolumeKeysBack(appId);
        for (const appId of [...this._enrolling.keys()])
            this._enrollingEnded(appId, false);
        this.enrollingChanged = null;
        if (this._powerId)
            this._power.disconnect(this._powerId);
        this._powerId = 0;
        Gio.bus_unown_name(this._nameId);
        this._impl.unexport();
    }
}
