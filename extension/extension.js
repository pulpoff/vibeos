// VibeOS: turns GNOME Shell (mobile) into the phone the VibeOS launcher is the home screen of.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Shell from 'gi://Shell';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';
import {Extension} from 'resource:///org/gnome/shell/extensions/extension.js';

import {AuthPrompts} from './authprompt.js';
import {Bluetooth} from './bluetooth.js';
import {CarScreen} from './car.js';
import {ScreenshotChord} from './chord.js';
import {CloseButton, defaultSeat} from './closebutton.js';
import {CollectWhenStill} from './gc.js';
import {ComponentSync} from './componentsync.js';
import {Cutout, CutoutBand} from './cutout.js';
import {Desktop, isDesktopSession} from './dock.js';
import {setWindowMode} from './freewindows.js';
import {DisplayChangeOnPanel} from './displaychange.js';
import {HighContrast} from './contrast.js';
import {EndMark} from './endmark.js';
import {FingerprintUnlock} from './fingerprint.js';
import {FrameLog} from './framelog.js';
import {syncGtkCss} from './gtkcss.js';
import {HeadsUp} from './headsup.js';
import {Home} from './home.js';
import {ExternalHold} from './tvhold.js';
import {ExternalHome} from './tvhome.js';
import {TvPad} from './tvpad.js';
import {KeyboardSwap} from './keyboard/keyboard.js';
import {KeyHaptics} from './keyhaptics.js';
import {AppSwitchKey} from './keys.js';
import {Keyguard} from './keyguard.js';
import {KeyLaunch} from './keylaunch.js';
import {LanguageFollow} from './language.js';
import {ChargingSounds} from './chargesound.js';
import {LockSounds} from './locksound.js';
import {LocationPrompts} from './locationprompt.js';
import {MicrophonePrompts} from './micprompt.js';
import {guardMprisPlayers} from './mprisguard.js';
import {NoWindowMipmaps} from './mipmaps.js';
import {NotifySound} from './notifysound.js';
import {ModalWatch} from './modalwatch.js';
import {Nfc} from './nfc.js';
import {AndroidKeyboard} from './osk.js';
import {TouchFocusKeyboard} from './oskfocus.js';
import {PairingUI} from './pairdialog.js';
import {overWindows, restoreUnredirect} from './scanout.js';
import {Power} from './power.js';
import {ProximityGuard} from './proximity.js';
import {PowerMenu} from './powermenu.js';
import {Rotation} from './rotation.js';
import {OwnerSecret} from './secret.js';
import {Service} from './service.js';
import {Shade} from './shade.js';
import {shadeLook} from './shellthemes.js';
import {SideFps} from './sidefps.js';
import {LOCK_DEADLINE_S, StartCover, endSession} from './startcover.js';
import {destroySounds, sounds} from './sounds.js';
import {SystemState} from './state.js';
import {StatusBar, hideShellPanel, padShellPanelForCutout} from './statusbar.js';
import {Taskbar} from './taskbar.js';
import {SystemTheme} from './theme.js';
import {TABLET, deviceIsTablet, geometry} from './units.js';
import {VolumeDialog} from './volume.js';
import {WhenLocked} from './whenlocked.js';

// how long the boot splash waits for the lock screen's wallpaper after the lock at most (a POCO X3 decodes the
// 1080x2280 default in ~70 ms)
const WALLPAPER_WAIT_MS = 2000;

export default class VibeosExtension extends Extension {
    // The phone's session fails closed: from the first thing enable() does there until the lock screen has locked, a
    // cover is over everything the shell shows and takes every touch and key (startcover.js). Whatever keeps the lock
    // screen from coming up, a throw here, in _build() or in its lock(), or nothing coming of it for LOCK_DEADLINE_S,
    // the cover stays and the session starts again: the phone is never shown unlocked. The docked desktop has none of
    // this (dock.js: GNOME's own desktop on the display, which no lock screen of the phone's guards).
    enable() {
        this._docked = isDesktopSession();
        if (!this._docked) {
            // The session starts on the lock screen. Until it is up the shell draws nothing and the boot splash stays
            // on the screen, where the shell would otherwise show its overview and top panel for the seconds this
            // takes (holdStartup() is patches/gnome-shell/0004; a shell without it shows them). The shell stops
            // waiting after 15 s, a phone held sideways that long included: the cover is what it shows then.
            this._startupHold = Main.layoutManager.holdStartup?.() ?? null;
            try {
                this._cover = new StartCover(() =>
                    this._failClosed(`no lock screen ${LOCK_DEADLINE_S} s after the start`));
            } catch (e) {
                // no cover: the session ends at once, the stage held hidden meanwhile
                this._cover = null;
                endSession();
                throw e;
            }
        }
        try {
            this._enable();
        } catch (e) {
            // the shell logs the error, and the extension is left in it
            this._failClosed('the extension did not start');
            throw e;
        }
    }

    _enable() {
        // the screen's geometry first: every module lays out with it, and its monitors-changed handler runs before
        // theirs
        geometry.start();
        // Accessibility's High contrast: the colours the extension draws with, before anything is drawn with them
        try {
            this._highContrast = new HighContrast();
        } catch (e) {
            logError(e, 'vibeos: High contrast');
            this._highContrast = null;
        }
        // the system's colours (Settings' Wallpaper and style), before anything is drawn with them too
        try {
            this._theme = new SystemTheme();
        } catch (e) {
            logError(e, 'vibeos: the system theme');
            this._theme = null;
        }

        // ~/.config/vibeos/debug: the shell's Eval and Screenshot D-Bus calls are open to every client, for
        // development only
        const debug = GLib.build_filenamev([GLib.get_user_config_dir(), 'vibeos', 'debug']);
        if (GLib.file_test(debug, GLib.FileTest.EXISTS))
            global.context.unsafe_mode = true;
        // frame times in the journal while $XDG_RUNTIME_DIR/vibeos-frame-log exists
        this._frameLog = new FrameLog();

        this._keepThroughLock();
        // the shell's media players: one gone from the bus at once (Podcasts' background refresh) no longer leaves
        // "Unhandled promise rejection" in the journal (mprisguard.js)
        try {
            this._unguardMpris = guardMprisPlayers();
        } catch (e) {
            logError(e, 'vibeos: the media players\' guard');
            this._unguardMpris = null;
        }
        // the keyring's dialog and the other components off while locked, as the mode has it (componentsync.js)
        this._componentSync = new ComponentSync(Main.componentManager, Main.sessionMode);
        // a new language from Settings: the shell's password prompt in it from the next one on (language.js)
        try {
            this._languageFollow = new LanguageFollow(Main.componentManager, Main.sessionMode);
        } catch (e) {
            logError(e, 'vibeos: the shell in a new language');
            this._languageFollow = null;
        }

        // Android apps' keyboard requests open GNOME's on-screen keyboard, docked as on the phone; without it the rest
        // still comes up
        try {
            this._androidKeyboard = new AndroidKeyboard();
        } catch (e) {
            logError(e, 'vibeos: the on-screen keyboard for Android apps');
            this._androidKeyboard = null;
        }
        // a text field a tap focuses opens the keyboard (WebKit's page fields never ask for it themselves)
        try {
            this._touchFocusKeyboard = new TouchFocusKeyboard();
        } catch (e) {
            logError(e, 'vibeos: the keyboard for a tapped text field');
            this._touchFocusKeyboard = null;
        }

        // the phone's rules for GTK 4 apps (gtkcss.js), taken out again on the docked desktop
        try {
            syncGtkCss(!this._docked);
        } catch (e) {
            logError(e, 'vibeos: the GTK apps\' stylesheet');
        }

        // the × in the apps' title bars where a mouse or a display is, and nowhere else by default (closebutton.js)
        try {
            this._closeButton = new CloseButton(this._docked, defaultSeat());
        } catch (e) {
            logError(e, 'vibeos: the close button');
            this._closeButton = null;
        }

        // docked to a display: GNOME's own desktop there, and none of the phone's UI (dock.js); nor a tablet's
        // apps' header gestures (freewindows.js), whatever a session before this one left
        if (this._docked) {
            this._desktop = new Desktop();
            setWindowMode(false);
            return;
        }

        // the on-screen keyboard: VibeOS's own in place of GNOME's while vibeos.Shell keyboard is 'vibeos'
        try {
            this._keyboardSwap = new KeyboardSwap();
            this._keyboardSwap.connect('changed', () => this._keyHaptics?.pause(this._keyboardSwap.active));
        } catch (e) {
            logError(e, 'vibeos: the on-screen keyboard');
            this._keyboardSwap = null;
        }

        // a phone's lock screen and home are portrait, the session starts locked, and everything is laid out for an
        // upright panel: a shell started sideways turns upright first. A tablet's follow the sensor and lay out
        // whichever way it is turned: built at once.
        this._rotation = new Rotation();
        this._rotation.holdHome();
        this._buildId = this._rotation.whenUpright(() => {
            this._buildId = 0;
            try {
                this._build();
            } catch (e) {
                this._failClosed('the phone\'s UI was not built', e);
            }
        });
    }

    // The VibeOS session turns the extension on through its session mode (vibeos.json). The unlock-dialog
    // mode the lock screen pushes over it lists no extensions of its own, so the shell would turn this one off at
    // every lock, its lock screen with it, and on again as that pops the mode: a loop. While the session is locked,
    // the extension stays among the mode's. (Turned on in the user's settings instead, it stays on by its
    // session-modes alone.)
    _keepThroughLock() {
        const manager = Main.extensionManager;
        if (!Main.sessionMode.enabledExtensions?.includes(this.uuid) || Object.hasOwn(manager, '_getModeExtensions'))
            return;
        const uuid = this.uuid;
        manager._getModeExtensions = function () {
            const extensions = Object.getPrototypeOf(this)._getModeExtensions.call(this);
            return Main.sessionMode.isLocked && !extensions.includes(uuid) ? [...extensions, uuid] : extensions;
        };
        this._keptThroughLock = true;
    }

    _build() {
        this._gc = new CollectWhenStill();
        this._mipmaps = new NoWindowMipmaps();
        this._home = new Home(this);
        this._service = new Service(this._home);

        // the system UI: the status bar in place of the shell's top panel, unless the top shade's theme is "gnome":
        // the mobile shell's own panel and shade left up instead, its camera hole padding the mobile shell's panel
        // in place of the status bar (a restart-only choice: shellthemes.js, ns-pages.c)
        this._state = new SystemState();
        this._gnomeShade = shadeLook() === 'gnome';
        // the camera hole: under the status bar upright, on a short edge turned, where apps keep clear of it
        this._cutout = new Cutout();
        this._restorePanel = this._gnomeShade ? padShellPanelForCutout(this._cutout) : hideShellPanel();
        this._statusBar = new StatusBar(this._state, this._home, this._cutout);
        this._cutoutBand = new CutoutBand(this._cutout, this._statusBar);
        Main.layoutManager.addChrome(this._cutoutBand, {affectsStruts: true});
        overWindows(this._cutoutBand);
        // "gnome": no struts of its own (the mobile shell's own panel, left up, already reserves that space)
        Main.layoutManager.addChrome(this._statusBar, {affectsStruts: !this._gnomeShade});
        overWindows(this._statusBar);
        if (this._gnomeShade) {
            // the status bar shows and hides itself under a fullscreen app on its own (StatusBar's _queueSyncMode):
            // left hidden for good instead, since the mobile shell's own panel is up in its place
            this._statusBar.connectObject('notify::visible', () => {
                if (this._statusBar.visible)
                    this._statusBar.hide();
            }, this);
            this._statusBar.hide();
        }
        // a tablet's taskbar, over apps and recents
        if (TABLET) {
            this._taskbar = new Taskbar(this._service.navigation, this._home);
            Main.layoutManager.addChrome(this._taskbar.actor);
            overWindows(this._taskbar.actor);
            this._service.navigation.taskbar = this._taskbar;
        }
        // ... and the notification shade pulled from it, above everything (left hidden for "gnome": the mobile
        // shell's own shade opens from its own panel instead, with no pull from a status bar that is itself hidden)
        this._shade = new Shade(this._state, this._statusBar);
        Main.layoutManager.addTopChrome(this._shade);
        overWindows(this._shade);
        if (this._gnomeShade)
            this._shade.hide();
        // heads-up notifications in place of GNOME's banners, over the shade too: it takes them along as it opens
        // ("gnome": GNOME's own banners show instead, like the rest of its notification UI)
        this._headsUp = new HeadsUp(this._shade);
        Main.layoutManager.addTopChrome(this._headsUp.layer);
        overWindows(this._headsUp.layer);
        if (this._gnomeShade)
            this._headsUp.layer.hide();
        // ... and their sounds, as each is posted, peeking or not (notifysound.js)
        this._notifySound = new NotifySound({
            tray: Main.messageTray,
            focusApp: () => Shell.WindowTracker.get_default().focus_app,
        });
        // the lock screen, over them all (the heads-ups hold back while it is up)
        // the owner's secret: whether there is one (Swipe is root's state), how it is asked for, the wrong attempts
        // counted, one for the lock screen and the admin prompts (secret.js)
        this._secret = new OwnerSecret();
        this._keyguard = new Keyguard(this._state, this._cutout, this._secret);
        Main.layoutManager.addTopChrome(this._keyguard.actor);
        overWindows(this._keyguard.actor);
        this._service.setKeyguard(this._keyguard);
        // polkit's prompts as the lock screen asks: the PIN pad or the pattern, nothing with Swipe (authprompt.js).
        // Without it the shell's own agent stays.
        try {
            this._authPrompts = new AuthPrompts(this._secret, this._keyguard);
            this._service.navigation.setPrompts(this._authPrompts);
        } catch (e) {
            logError(e, "vibeos: the lock screen's polkit agent");
            this._authPrompts?.destroy();
            this._authPrompts = null;
        }
        // a display plugged in while locked: off until the unlock; one on while unlocked stays on through a lock, which
        // is the phone's alone (tvhold.js). Without it a display plugged in is never let show: fails closed.
        try {
            this._hold = new ExternalHold(this._keyguard);
            this._keyguard.setDisplays(this._hold);
        } catch (e) {
            logError(e, 'vibeos: the displays plugged in while locked');
            this._hold = null;
        }
        // the launcher on a TV or monitor plugged in, from the unlock on (tvhome.js)
        try {
            if (!this._hold)
                throw new Error('no hold: no launcher on a display plugged in');
            this._external = new ExternalHome(this._home, this._hold);
            this._service.external = this._external;
        } catch (e) {
            logError(e, 'vibeos: the launcher on a display plugged in');
        }
        // a car's screen, while Car projects to one: its home, its rail, the apps opened on it (car.js)
        try {
            this._car = new CarScreen();
        } catch (e) {
            logError(e, 'vibeos: the car\'s screen');
        }
        // a game controller works that display as a mouse and a remote do (tvpad.js)
        try {
            this._tvPad = new TvPad(this._shade);
        } catch (e) {
            logError(e, 'vibeos: a game controller on a display plugged in');
            this._tvPad = null;
        }
        // an app's window over the lock screen: the ringing alarm, a call coming in
        this._whenLocked = new WhenLocked(this._keyguard);
        this._rotation.follow(this._keyguard, this._home, this._authPrompts);
        // the shell's "Keep these display settings?" on the built-in panel, where a finger can answer it
        this._displayChange = new DisplayChangeOnPanel();
        // the volume keys show the volume dialog, over the shade and the lock screen too
        this._volume = new VolumeDialog();
        // ... unless the app in front took them (a ringing timer stops on one)
        this._volume.keysTaker = () => this._service.volumeKeysTaker();
        Main.layoutManager.addTopChrome(this._volume);
        overWindows(this._volume);
        // power and volume down together: a screenshot; power and volume up: the power menu (power.js)
        this._chord = new ScreenshotChord();
        this._volume.chord = this._chord;
        // the power menu a long press of the power key opens, over the lock screen too
        this._powerMenu = new PowerMenu({
            secure: () => this._keyguard._secure,
            lockdown: () => this._keyguard.lockdown(),
        });
        Main.layoutManager.addTopChrome(this._powerMenu.layer);
        overWindows(this._powerMenu.layer);
        // Bluetooth as on a phone: the system's pairing agent, whose questions are dialogs (behind a notification
        // while locked), trust for what was paired, and the paired car or headset connected again by itself
        // (bluetooth.js, pairdialog.js). Without it the rest still comes up.
        try {
            this._pairing = new PairingUI(this._keyguard);
            this._bluetooth = new Bluetooth({ui: this._pairing});
        } catch (e) {
            logError(e, 'vibeos: Bluetooth');
            this._destroyBluetooth();
        }
        // "Allow <app> to use the microphone?" for an app in the sandbox that records for the first time (micprompt.js)
        try {
            this._micPrompts = new MicrophonePrompts(this._keyguard);
        } catch (e) {
            logError(e, 'vibeos: the microphone question');
        }
        // "Turn on Location?" for an app that needs the position while Location is off (vibeos.Shell AskLocation:
        // locationprompt.js)
        try {
            this._locationPrompts = new LocationPrompts(this._keyguard);
            this._service.setLocationPrompts(this._locationPrompts);
        } catch (e) {
            logError(e, 'vibeos: the Location question');
        }
        // the screen off, the AOD or black, over everything: the power key, the double tap, the timeout
        this._power = new Power(this._keyguard, this._state, this._powerMenu, this._chord);
        Main.layoutManager.addTopChrome(this._power.layer);
        // ... which a Bluetooth question turns on
        if (this._pairing)
            this._pairing.power = this._power;
        overWindows(this._power.layer);
        this._service.setPower(this._power);
        // ... which asks nothing with the screen off
        if (this._locationPrompts)
            this._locationPrompts.power = this._power;
        // ... the panel's alone beside a TV (after the keyguard's hold: its grab goes over the lock screen's)
        this._power.setDisplays(this._hold);
        // ... and the rotation, which watches no turn of the phone with it off
        this._rotation.setPower(this._power);
        // ... and the fingerprint sensor, held only while the lock screen is up with the screen on
        this._fingerprint = new FingerprintUnlock({keyguard: this._keyguard, power: this._power});
        this._keyguard.fingerprint = this._fingerprint;
        // ... and while it is off, the volume keys do nothing (an app that took them still gets them: a call)
        this._volume.screenOff = () => this._power && !this._power.interactive;
        // ... and with it off at the ear in a call, they step the volume with no panel over the black
        this._volume.screenCovered = () => !!this._power?.covered;
        // ... and off at the ear in a call, from the proximity sensor (claimed only then), the shell awake meanwhile
        this._proximity = new ProximityGuard({power: this._power});
        // ... and NFC tags read only while it is on and the phone unlocked (nfc.js), for the quick settings' tile too
        try {
            this._nfc = new Nfc({keyguard: this._keyguard, power: this._power,
                open: (app, uri) => this._service.openUri(app, uri)});
            this._state.attachNfc(this._nfc);
        } catch (e) {
            logError(e, 'vibeos: NFC');
            this._nfc = null;
        }
        // the apps a double press of the power key and the side button open (Settings > System > Gestures), or the
        // side button's recents; and Agent, listening while the power key is held, once Vibe is picked for it
        this._keyLaunch = new KeyLaunch({service: this._service, keyguard: this._keyguard, power: this._power,
            shade: this._shade});
        this._power.doublePress = this._keyLaunch;
        // ... and a short press while an app sets a fingerprint up on the sensor in the key: Android's toast instead
        this._sideFps = new SideFps({service: this._service, power: this._power});
        // a tablet's lock and unlock sounds, LineageOS's (locksound.js): from after the lock the session starts in, as
        // the sleep or the unlock starts
        this._lockSounds = new LockSounds({keyguard: this._keyguard, power: this._power, sounds: sounds(),
            tablet: () => deviceIsTablet()});
        // the charger's plug and unplug sounds (gsd-power's), off when Settings says so (chargesound.js)
        this._chargingSounds = new ChargingSounds();
        this._appSwitch = new AppSwitchKey(() => this._keyLaunch.sideKey());
        // ... and in recents, which takes the keys while it is open
        this._service.navigation.sideKey = () => this._keyLaunch.sideKey();
        // a modal grab still up with the shell at rest on the home screen goes to the journal
        const nav = this._service.navigation;
        this._modalWatch = new ModalWatch(() => this._power.interactive && !this._power.covered &&
            !this._keyguard.showing && !nav.recentsShown && !this._shade?.isOpen && !this._powerMenu?.showing &&
            !this._pairing?.showing && !this._micPrompts?.showing && !this._locationPrompts?.showing &&
            !this._authPrompts?.showing && nav._atHome());
        // ... and over them all, the end of uiGroup
        this._endMark = new EndMark();
        // GNOME's on-screen keyboard's keys tick under the finger (paused while VibeOS's keyboard is in use)
        this._keyHaptics = new KeyHaptics();
        this._keyHaptics.pause(this._keyboardSwap?.active ?? false);
        // the keyboard's and the volume's sounds (on where there is no motor to tick): made now, so that their
        // connection to the sound server is made from an idle after the start, not at the first key
        sounds();
        // held ready (sounds.js): the volume sounds while the screen is on, the clicks and the keyboard's stream of
        // silence (so that a click does not wait for the output to start) while the keyboard is up with the screen on;
        // let go as the keyboard hides or the screen goes off
        this._syncKeyboardSound = () => {
            const on = this._power?.interactive ?? true;
            sounds().screenOn(on);
            sounds().keyboardShown(!!Main.keyboard?.visible && on);
        };
        Main.keyboard?.connectObject?.('visibility-changed', () => this._syncKeyboardSound?.(), this);
        this._power.connectObject('state-changed', () => this._syncKeyboardSound?.(), this);
        this._syncKeyboardSound();
        // The shell's haptics never start feedbackd (NO_AUTO_START), they only find it running: Calls' and Chatty's
        // daemons started it at login, the Phone and Messaging apps in their place only on a ring. So it starts here.
        Gio.DBus.session.call('org.freedesktop.DBus', '/org/freedesktop/DBus', 'org.freedesktop.DBus',
            'StartServiceByName', new GLib.Variant('(su)', ['org.sigxcpu.Feedback', 0]), null,
            Gio.DBusCallFlags.NONE, -1, null, null);
        // locked from the start, as a phone after boot, once the extension system is done with this
        this._lockId = GLib.idle_add(GLib.PRIORITY_DEFAULT, () => {
            this._lockId = 0;
            try {
                this._keyguard.lock();
            } catch (e) {
                this._failClosed('the lock screen did not lock', e);
                return GLib.SOURCE_REMOVE;
            }
            if (!this._keyguard.showing) {
                this._failClosed('the lock screen is not up after its lock()');
                return GLib.SOURCE_REMOVE;
            }
            // locked: the cover goes
            this._cover?.lockedUp();
            this._cover = null;
            // that lock made no sound; the next ones do
            try {
                this._lockSounds?.started();
            } catch (e) {
                logError(e, 'vibeos: the lock sounds');
            }
            // ... and the first frame the shell draws is the lock screen, with its wallpaper (the keyguard decodes it
            // in a worker thread)
            this._releaseStartupWithWallpaper();
            return GLib.SOURCE_REMOVE;
        });
    }

    // No lock screen, for @what (@error, when there is one to log): the cover stays, the session starts again
    // (startcover.js), and the stage is shown, with the cover on it in place of the boot splash
    _failClosed(what, error = null) {
        if (!this._cover)
            return;
        const message = `vibeos: ${what}: the screen stays covered`;
        if (error)
            logError(error, message);
        else
            log(message);
        this._cover.restart();
        this._releaseStartup();
    }

    _releaseStartupWithWallpaper() {
        const hold = this._startupHold;
        if (!hold)
            return;
        this._startupWaitId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, WALLPAPER_WAIT_MS, () => {
            this._startupWaitId = 0;
            this._releaseStartup();
            return GLib.SOURCE_REMOVE;
        });
        this._keyguard.wallpaperLoaded.then(() => {
            if (this._startupHold === hold)
                this._releaseStartup();
        });
    }

    _releaseStartup() {
        if (this._startupWaitId)
            GLib.source_remove(this._startupWaitId);
        this._startupWaitId = 0;
        this._startupHold?.();
        this._startupHold = null;
    }

    _destroyBluetooth() {
        try {
            this._bluetooth?.destroy();
        } catch (e) {
            logError(e, 'vibeos: Bluetooth');
        }
        this._bluetooth = null;
        try {
            this._pairing?.destroy();
        } catch (e) {
            logError(e, 'vibeos: Bluetooth');
        }
        this._pairing = null;
    }

    disable() {
        Main.keyboard?.disconnectObject?.(this);
        this._power?.disconnectObject(this);
        this._syncKeyboardSound = null;
        destroySounds();
        this._frameLog?.destroy();
        this._frameLog = null;
        if (this._keptThroughLock)
            delete Main.extensionManager._getModeExtensions;
        this._keptThroughLock = false;
        this._unguardMpris?.();
        this._unguardMpris = null;
        this._componentSync?.destroy();
        this._componentSync = null;
        this._languageFollow?.destroy();
        this._languageFollow = null;
        this._closeButton?.destroy();
        this._closeButton = null;
        this._androidKeyboard?.destroy();
        this._androidKeyboard = null;
        this._touchFocusKeyboard?.destroy();
        this._touchFocusKeyboard = null;
        this._desktop?.destroy();
        this._desktop = null;
        this._rotation?.cancelWait(this._buildId);
        this._buildId = 0;
        if (this._lockId)
            GLib.source_remove(this._lockId);
        this._lockId = 0;
        this._releaseStartup();
        this._keyHaptics?.destroy();
        this._keyHaptics = null;
        this._keyboardSwap?.destroy();
        this._keyboardSwap = null;
        this._endMark?.destroy();
        this._endMark = null;
        this._appSwitch?.destroy();
        this._appSwitch = null;
        this._lockSounds?.destroy();
        this._lockSounds = null;
        this._chargingSounds?.destroy();
        this._chargingSounds = null;
        if (this._service?.navigation)
            this._service.navigation.sideKey = null;
        if (this._power)
            this._power.doublePress = null;
        this._keyLaunch?.destroy();
        this._keyLaunch = null;
        this._modalWatch?.destroy();
        this._modalWatch = null;
        if (this._keyguard)
            this._keyguard.fingerprint = null;
        this._fingerprint?.destroy();
        this._fingerprint = null;
        this._sideFps?.destroy();
        this._sideFps = null;
        this._proximity?.destroy();
        this._proximity = null;
        this._state?.attachNfc(null);
        this._nfc?.destroy();
        this._nfc = null;
        this._power?.destroy();
        this._power = null;
        this._destroyBluetooth();
        this._micPrompts?.destroy();
        this._micPrompts = null;
        this._service?.setLocationPrompts(null);
        this._locationPrompts?.destroy();
        this._locationPrompts = null;
        this._powerMenu?.destroy();
        this._powerMenu = null;
        this._volume?.destroy();
        this._volume = null;
        this._displayChange?.destroy();
        this._displayChange = null;
        this._highContrast?.destroy();
        this._highContrast = null;
        this._theme?.destroy();
        this._theme = null;
        this._chord?.destroy();
        this._chord = null;
        this._whenLocked?.destroy();
        this._whenLocked = null;
        if (this._service)
            this._service.external = null;
        this._tvPad?.destroy();
        this._tvPad = null;
        this._external?.destroy();
        this._external = null;
        this._car?.destroy();
        this._car = null;
        this._keyguard?.setDisplays(null);
        this._power?.setDisplays?.(null);
        this._hold?.destroy();
        this._hold = null;
        this._service?.navigation.setPrompts(null);
        this._authPrompts?.destroy();
        this._authPrompts = null;
        this._keyguard?.destroy();
        this._keyguard = null;
        this._secret?.destroy();
        this._secret = null;
        this._notifySound?.destroy();
        this._notifySound = null;
        this._headsUp?.destroy();
        this._headsUp = null;
        this._shade?.destroy();
        this._shade = null;
        this._cutoutBand?.destroy();
        this._cutoutBand = null;
        if (this._service?.navigation)
            this._service.navigation.taskbar = null;
        this._taskbar?.destroy();
        this._taskbar = null;
        this._statusBar?.destroy();
        this._statusBar = null;
        this._cutout?.destroy();
        this._cutout = null;
        this._restorePanel?.();
        this._restorePanel = null;
        this._state?.destroy();
        this._state = null;

        this._service?.destroy();
        this._service = null;
        this._home?.destroy();
        this._home = null;
        this._mipmaps?.destroy();
        this._mipmaps = null;
        this._gc?.destroy();
        this._gc = null;
        this._rotation?.destroy();
        this._rotation = null;
        this._cover?.destroy();
        this._cover = null;
        // every actor that held the display composited is gone by now
        restoreUnredirect();
        geometry.stop();
    }
}
