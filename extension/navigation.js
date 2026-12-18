// Gesture navigation: the swipe up from the bottom edge. The app follows the finger, shrinking toward its recents
// card. Let go and it flies home into its icon on three springs (x, y and size) while the launcher scales the home
// back in (the launcher does its half itself, told over vibeos.Launcher), or it settles back to full screen; hold it
// first and the other tasks spring in beside it, and letting go settles it into recents (recents.js). Along the bar
// the tasks come in at once and page under the finger: quick switch.
//
// On the home screen the same swipe shrinks the workspace toward its hint pose under the finger; a pause takes it
// on to recents, the cards coming in from the side; let go before one and it springs back.
//
// Every length here is in the S10e's screen pixels (1080 × 2280); actors are placed in stage units (÷ the monitor
// scale).
import Clutter from 'gi://Clutter';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Meta from 'gi://Meta';
import Shell from 'gi://Shell';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';

import {EdgeBack} from './back.js';
import {SidewaysGestures, sideways} from './sideways.js';
import {capturing} from './capture.js';
import {TouchClaim} from './claim.js';
import {FlagFile} from './flagfile.js';
import {VelocityTracker} from './motion.js';
import {focusPhone, onPhone, phoneFront} from './screens.js';
import {geometry, SCALE, SCREEN_SCALE, TABLET} from './units.js';
import {forgetClosing, HINT_SCRIM, PAGER_SNAP_MS, Recents, SETTLE_MS, warmUp} from './recents.js';
import {
    ACCELERATE, DECELERATE, DECELERATE_3, FRAME_MS, FloatingIcon, HOME_ICON_PX, LINEAR,
    OVERSHOOT_1_2, SCALE_REVEAL, SCREEN_H, SCREEN_W, SCROLL, SCROLL_CUBIC, Spring, TASK, TASK_CORNER_R, TASK_PIVOT,
    TASK_W, animate, clamp, dropKeptViews, inHomeStrip, lerp, lerpRect, plateColour, warmViews,
} from './task.js';

const TOUCH_SLOP = 34;                  // the touch slop × √2, on the hypotenuse
const QUICKSWITCH_DEG = 15;
const PAUSE_MIN_UP = 108;               // the travel before a pause counts
const DRAG_LENGTH = 540;                // H − the recents card's bottom
let MAX_SHIFT;
const FLING_PX_MS = 1.5;
const MAX_SWIPE_MS = 350;
const WATCH_MS = 3000;                  // after a swipe or the recents key: everything it started has ended by then
const STALL_US = 1000000;               // an animation without a frame for this long has stopped
const DURATION_MULT = 1 / 0.7;
const RESIST_TRANS_END = -551.6;

// what counts as a pause in the swipe (px/ms)
const MP_VERY_SLOW = 0.0855;
const MP_SOMEWHAT_FAST = 0.855;
const MP_FAST = 4.2;
const MP_RAPID_DECEL = 0.6;
const MP_FORCE_PAUSE_MS = 300;

// the flight home: the springs of x, y and size (stiffness, damping ratio)
const HOME_X = [450, 0.965];
const HOME_Y = [400, 0.95];
const HOME_P = [500, 0.99];
const HOME_VX = [300, 500];             // px/s: the least start velocity, and where the soft cap starts
const HOME_VY = [2000, 5000];
const HOME_V_FALLOFF = 1.4;
const HOME_WIN_ALPHA_END = 0.85;        // window alpha 1 − (p/0.85)³
let HOME_DEFAULT_CENTER;               // no icon: availH 2092 − the hotseat's 312
const SHOW_ICON_WAIT_MS = 250;              // a launcher that never draws its icon again: the flying one goes anyway
let DOCK_TOP;
const REVEAL_SCALE_FROM = 0.85;
const REVEAL_MS = 1000;
let REVEAL_PIVOT;

// the swipe from the home screen: the hint pose, then recents
const HINT_SCALE = 0.92;                // the workspace's scale in the hint pose
const HINT_DEPTH = 0.05;
const HINT_MS = 80;                     // its transition, the rest of the way after a fling
const HINT_SPRING = [200, 0.7];         // hint → home: stiffness and damping ratio …
const HINT_SPRING_V = 0.9;              // … and its start velocity, scale per second
const HOME_PAUSE_MIN_UP = 24;           // the touch slop
const HOME_FLING = 3;                   // px/ms
const OVERVIEW_IN_MS = 380;             // the cards sliding in from the side
let OVERVIEW_WS_SCALE;                 // the workspace down to a card's width (the cell layout is 1032)
const OVERVIEW_WS_TY = -(312 - 36) / 2; // up by half the default swipe height (all-apps cell − its label)
const OVERVIEW_DEPTH = 0.7;
const OVERVIEW_MOVEMENT = 0.25;         // the cards follow the finger this much once there

const Target = {HOME: 'home', RECENTS: 'recents', NEW_TASK: 'new-task', LAST_TASK: 'last-task'};

// the lengths above that follow the screen (task.js's, read again when it changes)
function layoutScreen() {
    MAX_SHIFT = SCREEN_H / DRAG_LENGTH;
    HOME_DEFAULT_CENTER = [SCREEN_W / 2, SCREEN_H - 500];
    DOCK_TOP = SCREEN_H - 312;
    REVEAL_PIVOT = [SCREEN_W / 2, SCREEN_H / 2];
    OVERVIEW_WS_SCALE = TASK_W / 1032;
}
layoutScreen();
geometry.connect('changed', layoutScreen);

// The flight's start velocity: at least `min`, and past `softMax` only the 1/1.4th power of the rest, so a hard
// fling does not overshoot
function adjustVelocity(v, [min, softMax]) {
    const a = Math.abs(v), sign = Math.sign(v);
    if (a < min)
        return min * sign;
    if (a <= softMax)
        return v;
    return (softMax + Math.pow(a - softMax, 1 / HOME_V_FALLOFF)) * sign;
}

// ---- pause detection --------------------------------------------------------------------------------------------

class MotionPause {
    constructor(onFirstPause) {
        this._onFirstPause = onFirstPause;
        this._timeoutId = 0;
        this.reset();
    }

    reset() {
        this.paused = false;
        this.everPaused = false;
        this.disallow = false;
        this._prev = null;
        this._clearTimeout();
    }

    _clearTimeout() {
        if (this._timeoutId)
            GLib.source_remove(this._timeoutId);
        this._timeoutId = 0;
    }

    _set(paused) {
        if (this.disallow)
            paused = false;
        if (paused === this.paused)
            return;
        this.paused = paused;
        if (paused && !this.everPaused) {
            this.everPaused = true;
            this._onFirstPause();
        }
    }

    // vy: the finger's speed along y now, px/ms
    add(vy) {
        // no move for 300 ms is a pause whatever the speeds said
        this._clearTimeout();
        this._timeoutId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, MP_FORCE_PAUSE_MS, () => {
            this._timeoutId = 0;
            this._set(true);
            return GLib.SOURCE_REMOVE;
        });
        if (this._prev === null) {
            this._prev = vy;
            return;
        }
        const speed = Math.abs(vy), prev = Math.abs(this._prev);
        let paused;
        if (this.paused) {
            paused = speed < MP_FAST || prev < MP_FAST;
        } else if (Math.sign(vy) !== Math.sign(this._prev)) {
            paused = false;
        } else {
            paused = speed < MP_VERY_SLOW && prev < MP_VERY_SLOW;
            if (!paused && !this.everPaused)
                paused = speed < MP_RAPID_DECEL * prev && speed < MP_SOMEWHAT_FAST;
        }
        this._set(paused);
        this._prev = vy;
    }

    destroy() {
        this._clearTimeout();
    }
}

// ---- the gesture --------------------------------------------------------------------------------------------------

export class Navigation {
    constructor(home) {
        this.home = home;
        this.icons = new Map();
        // reference px per stage px: touches are compared with the reference's lengths
        this.scale = SCALE;
        this._tracker = new VelocityTracker();
        this._pause = new MotionPause(() => this._paused());
        this.drawerOpen = false;
        this._g = null;
        this._anim = null;
        this._recents = null;
        // a tablet's taskbar (taskbar.js), told when a swipe or recents takes the screen and when it hands it back
        this.taskbar = null;
        // what the side button does (keylaunch.js), for recents, which takes the key while it is open
        this.sideKey = null;

        // the swipe's touch, once it is one, the system's: the app under it (or the launcher) has it cancelled
        this._claim = new TouchClaim();
        this._gesture = new Clutter.PanGesture({
            name: 'vibeos swipe up',
            begin_threshold: TOUCH_SLOP / this.scale,
            max_n_points: 1,
        });
        this._gesture.connectObject(
            'should-handle-sequence', (_g, event) => this._shouldHandle(event),
            'recognize', () => {
                this._begin();
                if (this._g)
                    this._claim.take();
            },
            'pan-update', () => this._move(),
            'end', () => {
                this._claim.release();
                this._release(false);
                this._watch();
            },
            'cancel', () => {
                this._claim.release();
                this._release(true);
                this._watch();
            },
            // (any other way out of the gesture lets the touch go too)
            'notify::state', () => {
                if (this._gesture.state !== Clutter.GestureState.RECOGNIZING)
                    this._claim.release();
            },
            this);
        global.stage.add_action_full('vibeos-swipe-up', Clutter.EventPhase.CAPTURE, this._gesture);

        // the mobile shell's own swipe up (to its overview), and its home bar; stock GNOME Shell has neither
        this._edgeDrag = Main.overview._singleFingerOverviewEdgeDrag;
        if (this._edgeDrag)
            this._edgeDrag.enabled = false;
        // and its overview and workspace swipes, with one finger and with three. The one-finger ones wait for that
        // edge drag only while it is on: off, any upward drag that no gesture here took began GNOME's overview,
        // which this session cannot lay out, and every gesture stopped with it. The shell turns them on again when
        // the first window opens or the last closes, so they are turned off after it each time.
        this._shellSwipes = ['_singleFingerOverviewGesture', '_threeFingerOverviewGesture',
            '_singleFingerWorkspacesGesture', '_threeFingerWorkspacesGesture']
            .map(name => Main.overview[name]).filter(swipe => swipe);
        const swipesOff = () => {
            for (const swipe of this._shellSwipes)
                swipe.enabled = false;
        };
        swipesOff();
        Main.wm.workspaceTracker?.connectObject('notify::zero-open-windows', swipesOff, this);
        global.workspace_manager.connectObject('notify::layout-rows', swipesOff, this);
        this._homeBar = Main.layoutManager.bottomPanelBox ?? null;
        if (this._homeBar) {
            Main.layoutManager.untrackChrome(this._homeBar);
            this._homeBar.hide();
        }

        this._back = new EdgeBack(this);
        // the swipe up's refusals in the journal while $XDG_RUNTIME_DIR/vibeos-swipe-log exists
        this._swipeLog = new FlagFile('vibeos-swipe-log');
        // the panel sideways (an app in landscape): sideways.js's swipes, not these
        this._sideways = new SidewaysGestures(this);

        this._warmId = GLib.idle_add(GLib.PRIORITY_LOW, () => {
            this._warmId = 0;
            warmUp();
            warmViews();
            return GLib.SOURCE_REMOVE;
        });
    }

    // The launcher's icons: app id → its rect on the current page or the dock (device px; w 0 when it is not
    // there) and its picture
    setIcons(icons) {
        // the launcher's rectangles are in its buffer's pixels, the screen's: in reference px here
        const k = SCALE / SCREEN_SCALE;
        this.icons = new Map(icons.map(([id, rect, path]) => [id, {rect: rect.map(v => v * k), path}]));
    }

    launcher(method, params) {
        Gio.DBus.session.call('vibeos.Launcher', '/vibeos/Launcher', 'vibeos.Launcher', method,
            params, null, Gio.DBusCallFlags.NO_AUTO_START, 1000, null, null);
    }

    launcherState(state, t0 = 0, app = '') {
        this.launcher('State', new GLib.Variant('(sxs)', [state, t0, app]));
    }

    // the status bar: clear over a window being dragged (the bar has no background of its own)
    statusBarOverApp(value) {
        Main.layoutManager.uiGroup.get_children().find(a => a.name === 'vibeosStatusBar')?.setOverApp?.(value);
    }

    // the launcher, at rest on its workspace, with nothing over it
    _atHome() {
        const focus = phoneFront();
        return !!this.home.window && !this.drawerOpen && (!focus || this.home.isHome(focus));
    }

    shadeOpen() {
        return !!Main.layoutManager.uiGroup.get_children().find(a => a.name === 'vibeosShade')?.isOpen;
    }

    // a swipe or its animation is under way
    get busy() {
        return !!(this._g || this._anim);
    }

    // the lock screen: while it is up its grab keeps touches from the stage, so back watches it; back from its
    // bouncer goes to the lock screen (StatusBarKeyguardViewManager.onBackPressed)
    setKeyguard(keyguard) {
        this._keyguard = keyguard;
        let locked = keyguard.showing;
        this._keyguardId = keyguard.connect('changed', () => {
            this._watchLocks();
            // locked: the launcher closes its menus and its drawer as the screen goes off, so nothing of them is
            // waiting after the unlock
            if (keyguard.showing && !locked)
                this.launcher('Locked', null);
            locked = keyguard.showing;
        });
    }

    // the admin prompts (authprompt.js): a bouncer of their own, whose grab keeps touches from the stage as the lock
    // screen's does; back dismisses one as Cancel does
    setPrompts(prompts) {
        if (this._prompts && this._promptsId)
            this._prompts.disconnect(this._promptsId);
        this._prompts = prompts;
        this._promptsId = prompts?.connect('changed', () => this._watchLocks()) ?? 0;
        this._watchLocks();
    }

    // back watches the lock screen's touches while it is up, else a prompt's
    _watchLocks() {
        if (this._keyguard?.showing)
            this.watchBack(this._keyguard.actor);
        else if (this._prompts?.showing)
            this.watchBack(this._prompts.layer);
        else if (this._watchingLock)
            this.watchBack(null);
        this._watchingLock = !!(this._keyguard?.showing || this._prompts?.showing);
    }

    get bouncerShown() {
        return !!this._keyguard?.bouncerShowing || (!this._keyguard?.showing && !!this._prompts?.showing);
    }

    get locked() {
        return !!this._keyguard?.showing;
    }

    keyguardBack() {
        if (!this._keyguard?.showing && this._prompts?.showing)
            this._prompts.back();
        else
            this._keyguard?.back();
    }

    get recentsShown() {
        return !!this._recents?.shown;
    }

    recentsBack() {
        this._recents?.back();
    }

    // The recents key (the Bixby key, keys.js) toggles recents: an app settles into its card as
    // a paused swipe lets it, the home screen goes HINT → OVERVIEW as after a pause, and in recents it's back again
    toggleRecents() {
        this._unstick();
        this._watch();
        if (this._recents?.shown) {
            this._recents.back();
            return;
        }
        if (this._g || this._anim || this._recents || this._back.busy || Main.actionMode !== Shell.ActionMode.NORMAL ||
            this.shadeOpen() || this._keyguard?.showing)
            return;
        const win = this._appWindow();
        if (win) {
            this.onGestureBegin?.();
            this.launcherState('background');
            this.statusBarOverApp(false);
            this.taskbar?.unstash();
            const recents = this._newRecents(win);
            this._g = {win, recents, shift: 0, rect: [0, 0, SCREEN_W, SCREEN_H], r: 0, x: 0};
            recents.toGrid(SETTLE_MS);
            this._settle(1, null, OVERSHOOT_1_2, () => {
                this._g = null;
                recents.show();
            }, SETTLE_MS, t => recents.setScrim(LINEAR(t)));
        } else if (this._atHome()) {
            this.onGestureBegin?.();
            const recents = this._newRecents(null);
            // let go already: the overview is up as soon as the cards are in
            this._g = {home: true, recents, p: 0, x: SCREEN_W / 2, y: SCREEN_H, entering: false, reached: false,
                released: true, anim: null};
            this._homeToOverview();
        }
    }

    // the actor whose grab keeps touches from the stage (recents), or null: back watches its touches
    watchBack(actor) {
        this._back.watch(actor);
    }

    // the tick as the swipe crosses into recents or back out: feedbackd's shortest
    haptic() {
        Gio.DBus.session.call('org.sigxcpu.Feedback', '/org/sigxcpu/Feedback', 'org.sigxcpu.Feedback',
            'TriggerFeedback', new GLib.Variant('(ssa{sv}i)', ['vibeos.Shell', 'button-released', {}, -1]),
            null, Gio.DBusCallFlags.NO_AUTO_START, -1, null, null);
    }

    // a key press for the focused window, with modifiers held
    key(keyval, modifiers = []) {
        // the key is the phone's: to the phone's window, not to one on a TV a click left the focus on
        focusPhone();
        this._keyboard ??= global.stage.context.get_backend().get_default_seat()
            .create_virtual_device(Clutter.InputDeviceType.KEYBOARD_DEVICE);
        let t = GLib.get_monotonic_time();
        for (const m of modifiers)
            this._keyboard.notify_keyval(t++, m, Clutter.KeyState.PRESSED);
        this._keyboard.notify_keyval(t++, keyval, Clutter.KeyState.PRESSED);
        this._keyboard.notify_keyval(t++, keyval, Clutter.KeyState.RELEASED);
        for (const m of [...modifiers].reverse())
            this._keyboard.notify_keyval(t++, m, Clutter.KeyState.RELEASED);
    }

    // an app's window (one RunningApps counts)
    isTask(win) {
        return !this.home.isHome(win) && win.get_window_type() === Meta.WindowType.NORMAL && !win.skip_taskbar &&
            !win.get_transient_for();
    }

    // a task on the phone's own screen: what recents shows, the taskbar keeps and going home puts away (one on a TV
    // is the TV's: screens.js)
    isPhoneTask(win) {
        return this.isTask(win) && onPhone(win);
    }

    // The app on screen: the focused task, or the task a focused dialog belongs to; otherwise the topmost task stacked
    // over the launcher. A file picker, an alert or a preferences window is a window of its own, transient for the
    // app's: taken as is, it is no task, and the swipe up did nothing at all while one was open (Image Viewer's "Open
    // Image" picker, 11-15). The app goes to recents with its dialogs (task.js draws them on its card; mutter hides a
    // transient with its minimized parent).
    // A window shorter than the app area leaves a strip of the launcher bare at the bottom (Waydroid's display was
    // 753 px under a 761 px app area on the POCO), and a touch there focuses the launcher before the swipe up sees
    // it: the swipe then took the at-home path and the app sprang back.
    _appWindow() {
        // the phone's: never a window on a TV, even with the focus there (screens.js)
        const focus = phoneFront();
        if (focus && !this.home.isHome(focus)) {
            const owner = focus.find_root_ancestor();
            if (!owner.minimized && this.isTask(owner))
                return owner;
        }
        const ws = global.workspace_manager.get_active_workspace();
        const stack = global.display.sort_windows_by_stacking(ws.list_windows());
        for (let i = stack.length - 1; i >= 0; i--) {
            const w = stack[i];
            if (w.minimized || w.is_hidden() || !onPhone(w))
                continue;
            if (this.home.isHome(w))
                return null;
            if (this.isTask(w))
                return w;
        }
        return null;
    }

    recentsClosed(recents) {
        if (this._recents === recents)
            this._recents = null;
        this.taskbar?.sync();
    }

    // a new recents: one still there goes first, its modal grab with it (left up, it would filter out every key)
    _newRecents(win) {
        if (this._recents) {
            console.warn('vibeos: a recents was still there, destroyed');
            this._recents.destroy();
        }
        return (this._recents = new Recents(this, win));
    }

    // A tablet's taskbar's all-apps button: home, the drawer opening there (from recents, as recents goes home)
    openApps() {
        if (this._recents?.shown) {
            this._recents.goHome('home');
        } else {
            if (this._g || this._anim || this._recents)
                return;
            for (const win of global.display.get_tab_list(Meta.TabList.NORMAL, null)) {
                if (!this.isPhoneTask(win) || win.minimized)
                    continue;
                const actor = win.get_compositor_private();
                if (actor)
                    Main.wm.skipNextEffect(actor);
                win.minimize();
            }
            this.home.window?.activate(global.get_current_time());
            this.home.markHome();
            this.launcherState('normal');
        }
        this.launcher('Apps', null);
    }

    // ... and an app's icon on it: the app opens, or its window comes back (from recents, as its card if it has one)
    openApp(app) {
        if (this._recents?.shown) {
            this._recents.openApp(app);
            return;
        }
        if (this._g || this._anim || this._recents)
            return;
        app.activate();
    }

    _shouldHandle(event) {
        if (event.type() !== Clutter.EventType.TOUCH_BEGIN)
            return false;
        const [x, y] = event.get_coords();
        if (this._g || this._anim || this._recents)
            this._unstick();
        const refusal = this._refusal(y);
        if (refusal) {
            if (this._swipeLog.on && inHomeStrip(y, this.scale))
                this._logRefusal(refusal, y);
            return false;
        }
        this._down = {x: x * this.scale, y: y * this.scale};
        this._tracker.clear();
        this._tracker.add(event.get_time(), this._down.x, this._down.y);
        this._lastT = event.get_time();
        this._pause.reset();
        return true;
    }

    // why a touch at y (stage px) is not the swipe up's, or null when it is
    _refusal(y) {
        if (this._g)
            return 'a swipe under way';
        if (this._anim)
            return 'its animation under way';
        if (this._recents)
            return 'recents open';
        if (sideways() || this._sideways?.busy)
            return 'sideways';
        if (this._back.busy)
            return 'a back under way';
        if (Main.actionMode !== Shell.ActionMode.NORMAL)
            return `action mode ${Main.actionMode}`;
        if (this.shadeOpen())
            return 'the shade open';
        if (!this._appWindow() && !this._atHome())
            return 'no app and not home';
        // locked with an app's window over the lock screen (whenlocked.js): no way home past the lock
        if (this._keyguard?.showing)
            return 'locked';
        if (!inHomeStrip(y, this.scale))
            return 'above the strip';
        return null;
    }

    _logRefusal(refusal, y) {
        const name = win => win?.get_wm_class() ?? 'none';
        const r = this._recents;
        console.log(`vibeos: swipe refused: ${refusal}; y ${Math.round(y * this.scale)} of ${SCREEN_H}, ` +
            `focus ${name(global.display.focus_window)}, app ${name(this._appWindow())}, home ${this._atHome()}, ` +
            `drawer ${!!this.drawerOpen}, recents ${r ? `shown ${!!r.shown} destroyed ${!!r._destroyed}` : 'none'}, ` +
            `anim ${this._anim ? `running ${this._anim.running}` : 'none'}, back ${this._back.busy}`);
    }

    _begin() {
        this.onGestureBegin?.();
        const win = this._appWindow();
        if (!win) {
            if (this._atHome())
                this._beginHome();
            else
                this._gesture.cancel();
            return;
        }
        this.launcherState('background');
        this.statusBarOverApp(false);
        this.taskbar?.unstash();
        // the colour behind the app's icon, for a flight home this may end in: read now, in the background
        const app = Shell.WindowTracker.get_default().get_window_app(win);
        const iconPath = app ? this.icons.get(app.get_id())?.path : null;
        if (iconPath)
            plateColour(iconPath);
        const recents = this._newRecents(win);
        this._g = {win, recents, shift: 0, rect: [0, 0, SCREEN_W, SCREEN_H], r: 0, x: this._down.x};
        this._move();
    }

    _move() {
        const g = this._g;
        if (!g)
            return;
        const c = this._gesture.get_centroid_abs();
        const x = c.x * this.scale, y = c.y * this.scale;
        // the recognition and the first update come with the same event: one sample, or the pause detector reads
        // two zero speeds as a stop
        const t = Clutter.get_current_event_time() || GLib.get_monotonic_time() / 1000;
        const fresh = t > this._lastT;
        if (fresh) {
            this._tracker.add(t, x, y);
            this._lastT = t;
        }
        const dx = x - this._down.x, dy = y - this._down.y, up = Math.max(0, -dy);
        if (g.home) {
            this._moveHome(x, y, up, fresh);
            return;
        }
        g.up = up;
        g.likelyQuickSwitch = Math.atan2(up, Math.abs(dx)) * 180 / Math.PI <= QUICKSWITCH_DEG;
        this._pause.disallow = up < PAUSE_MIN_UP || g.likelyQuickSwitch;
        if (fresh)
            this._pause.add(this._tracker.velocityY / 1000);
        // the other tasks beside the app from the pause on, or for as long as the swipe runs along the bar. A tablet's
        // swipe up shows the app alone: letting go into recents forms the grid in place (recents.toGrid), with no row
        // of other apps sliding in over it first (owner, 11-21); only a swipe along the bar brings the row
        if ((this._pause.everPaused && !TABLET) || g.likelyQuickSwitch)
            g.recents.attach();
        else
            g.recents.detach();
        // the recents pager follows the horizontal motion, the whole swipe long
        g.recents.pagerMove(x - g.x, (g.rect[2] - g.rect[0]) / TASK_W);
        g.x = x;
        this._apply(clamp((-dy - TOUCH_SLOP) / DRAG_LENGTH, 0, MAX_SHIFT));
    }

    // The window as a card: the screen lerps into the recents card with shift, the corners to 84 px; past the card the
    // overview resistance shrinks it further and lifts it, the corners staying 84 px on screen
    _apply(shift) {
        const g = this._g;
        g.shift = shift;
        let rect, r;
        if (shift <= 1) {
            rect = lerpRect([0, 0, SCREEN_W, SCREEN_H], TASK, shift);
            r = TASK_CORNER_R * shift;
        } else {
            const u = (shift - 1) / (MAX_SHIFT - 1);
            const prog = u <= 0.134 ? u : 0.134 + DECELERATE((u - 0.134) / 0.866) * 0.134;
            const s = lerp(1, 1 - 0.001072 * TASK[3], prog);
            const ty = RESIST_TRANS_END * u;
            rect = [
                TASK_PIVOT[0] + (TASK[0] - TASK_PIVOT[0]) * s,
                TASK_PIVOT[1] + (TASK[1] - TASK_PIVOT[1]) * s + ty,
                TASK_PIVOT[0] + (TASK[2] - TASK_PIVOT[0]) * s,
                TASK_PIVOT[1] + (TASK[3] - TASK_PIVOT[1]) * s + ty,
            ];
            r = TASK_CORNER_R;
        }
        g.rect = rect;
        g.r = r;
        g.recents.follow(rect, r);
    }

    _paused() {
        if (this._g?.home)
            this._homeToOverview();
        else if (!TABLET)
            this._g?.recents.attach();
    }

    _release(cancelled) {
        const g = this._g;
        if (!g)
            return;
        // a lift-off 40 ms after the last move means the finger had stopped: no fling
        const t = Clutter.get_current_event_time();
        if (t && t - this._lastT > 40)
            this._tracker.clear();
        if (g.home) {
            this._releaseHome(cancelled);
            return;
        }
        const v = {x: this._tracker.velocityX / 1000, y: this._tracker.velocityY / 1000};
        const paused = this._pause.paused;
        this._pause.reset();
        const {recents} = g;
        // the pager hears the release first: the page it snaps to decides as much as the swipe does
        const slop = recents.pagerDragged, centred = recents.centredPage();
        let page = recents.pagerRelease(cancelled ? 0 : v.x * 1000);
        if (cancelled) {
            page = 0;
            recents.snapTo(0, MAX_SWIPE_MS);
        }
        const scrollingNew = page !== 0, sideways = Math.abs(v.x) > Math.abs(v.y);
        let target;
        const fling = !cancelled && !paused && Math.abs(v.y) > FLING_PX_MS;
        if (cancelled)
            target = Target.LAST_TASK;
        else if (fling && v.y < 0)
            target = scrollingNew && sideways ? Target.NEW_TASK : Target.HOME;
        else if (fling)
            target = (scrollingNew && sideways) || centred !== 0 ? Target.NEW_TASK : Target.LAST_TASK;
        else if (scrollingNew && Math.abs(v.x) > FLING_PX_MS && slop)
            target = Target.NEW_TASK;
        else if (paused)
            target = Target.RECENTS;
        else if (scrollingNew)
            target = Target.NEW_TASK;
        else if (v.y < 0 && g.up >= PAUSE_MIN_UP)
            target = Target.HOME;
        else
            target = Target.LAST_TASK;

        if (target === Target.HOME) {
            recents.detach();
            this.taskbar?.hide();
            this._flyHome(v);
        } else if (target === Target.RECENTS) {
            // OVERSHOOT_1_2 into the card, the scrim coming up LINEAR on the same clock, the strip to the nearest card
            if (page !== centred)
                recents.snapTo(centred, SETTLE_MS);
            // (a tablet's row forms its grid meanwhile)
            recents.toGrid(SETTLE_MS);
            this._settle(1, null, OVERSHOOT_1_2, () => {
                this._g = null;
                recents.show();
            }, SETTLE_MS, t => recents.setScrim(LINEAR(t)));
        } else if (target === Target.NEW_TASK) {
            // the shift back to full screen; once the strip is there too, the snapped task is the app (raised now,
            // under its card, so nothing is missing when the cards go)
            if (!scrollingNew) {
                page = centred;
                recents.snapTo(page, PAGER_SNAP_MS);
            }
            const win = recents.task(page)?.win;
            if (!win) {
                this._settle(0, null, DECELERATE, () => this._backToApp());
                return;
            }
            if (win.minimized)
                Main.wm.skipNextEffect(win.get_compositor_private());
            win.activate(global.get_current_time());
            this._settle(0, fling ? v : null, DECELERATE, () => recents.afterScroll(() => this._backToApp()));
        } else {
            recents.detach();
            // (the taskbar the swipe brought out stays over the app)
            this.taskbar?.keepOpen();
            const ms = this._settle(0, fling ? v : null, DECELERATE, () => recents.afterScroll(() => this._backToApp()));
            if (scrollingNew)
                recents.snapTo(0, ms);
        }
    }

    // the swipe's shift animated on to `end` after the release
    _settle(end, v, interpolator, done, fixedMs = 0, onProgress = null) {
        const g = this._g;
        let start = g.shift, ms;
        if (v) {
            start = clamp(start - v.y * FRAME_MS / DRAG_LENGTH, 0, MAX_SHIFT);
            ms = Math.min(MAX_SWIPE_MS, 2 * Math.abs((end - start) * DRAG_LENGTH / v.y));
        } else {
            ms = Math.min(MAX_SWIPE_MS, Math.abs(end - start) * MAX_SWIPE_MS * DURATION_MULT);
        }
        if (fixedMs)
            ms = fixedMs;
        this._anim = animate(g.recents.layer, 'settle', (_dt, elapsed) => {
            const t = ms > 0 ? clamp(elapsed * 1000 / ms, 0, 1) : 1;
            this._apply(lerp(start, end, interpolator(t)));
            onProgress?.(t);
            return t < 1;
        }, () => {
            this._anim = null;
            done();
        });
        return ms;
    }

    // the strip's app is the app again: the one the swipe started over, or the one it paged to
    _backToApp() {
        if (!this._g)
            return;
        this._g.recents.destroy();
        this._g = null;
        this.launcherState('normal');
        this.statusBarOverApp(null);
        this.taskbar?.sync();
    }

    // The springs from the window's rect into its icon (or the icon-sized square above the dock when it has none),
    // with the launcher scaling the home screen back in from the same moment
    _flyHome(v) {
        const g = this._g;
        const task = g.recents.takeRunning();
        this.flight(g.win, task, task.rect ?? g.rect, g.r, v, {state: 'reveal'}, () => {
            g.recents.destroy();
            this._g = null;
        });
    }

    // The window, shown by task (its recents card) at start with corners r on screen, flies into its icon (or the
    // icon-sized square above the dock when it has none) on the flight's springs from velocity v (px/ms), the
    // launcher playing `state` from the same moment. cropTop: the window keeps its top as it narrows (predictive
    // back), not its middle.
    flight(win, task, start, r, v, {state, cropTop = false}, done) {
        const app = Shell.WindowTracker.get_default().get_window_app(win);
        const known = app ? this.icons.get(app.get_id()) : null;
        const icon = known?.rect[2] > 0 ? known : null;
        const t0 = GLib.get_monotonic_time();
        this.launcherState(state, t0, icon ? app.get_id() : '');

        // the app goes to recents and the launcher takes the focus now; the clone flies on. Every other app window on
        // the phone's screen goes too, as with the Home key: one left there (the app a quick switch or a recents card
        // came from) was in front of the launcher again as the flight ended, and the next swipe home showed the next.
        if (task.actor)
            Main.wm.skipNextEffect(task.actor);
        win.minimize();
        this.home.appsToRecents(true);
        this.home.window?.activate(global.get_current_time());
        this.home.markHome();
        this.statusBarOverApp(null);

        const startW = start[2] - start[0], startH = start[3] - start[1];
        const r0 = r / (startW / SCREEN_W);            // the start radius in window px
        // the icon moves while the home scales in, so the target is re-read every frame
        const target = elapsed => {
            if (!icon) {
                const [cx, cy] = HOME_DEFAULT_CENTER, h = HOME_ICON_PX / 2;
                return [cx - h, cy - h, cx + h, cy + h];
            }
            const s = lerp(REVEAL_SCALE_FROM, 1, SCALE_REVEAL(clamp(elapsed / REVEAL_MS, 0, 1)));
            const [x, y, w, h] = icon.rect;
            return [x, y, x + w, y + h].map((c, i) => REVEAL_PIVOT[i % 2] + (c - REVEAL_PIVOT[i % 2]) * s);
        };
        const end0 = target(0);
        // an icon in the dock, or below the top third, is followed by its centre; higher up by its top
        const byTop = icon && end0[3] <= DOCK_TOP && end0[1] < SCREEN_H / 3;
        const ty = r => byTop ? r[1] : (r[1] + r[3]) / 2;
        const X = new Spring(HOME_X, (start[0] + start[2]) / 2, adjustVelocity(v.x * 1000, HOME_VX),
            (end0[0] + end0[2]) / 2);
        const Y = new Spring(HOME_Y, ty(start), adjustVelocity(v.y * 1000, HOME_VY), ty(end0));
        const P = new Spring(HOME_P, 0, 0, 1, 1 / startH, 1);
        const floating = icon ? new FloatingIcon(app, icon.path, this.scale, task.root) : null;

        task.flying = true;
        this._anim = animate(task.root, 'home', (dt, elapsed) => {
            // the task or the flying icon gone under the flight (see TaskView.destroy): nothing is left to move, and
            // the flight ends now, the launcher's icon back, not when the watchdog finds it still
            if (task.root.is_finalized?.() || !task.root.get_stage() || (floating && !floating.alive))
                return false;
            const end = target(elapsed * 1000);
            X.animateTo((end[0] + end[2]) / 2);
            Y.animateTo(ty(end));
            // sub-steps for the stiff springs over a long frame
            for (let left = Math.min(dt, 0.1); left > 0; left -= 0.004) {
                const h = Math.min(left, 0.004);
                X.step(h);
                Y.step(h);
                P.step(h);
            }
            const p = P.x;
            const w = lerp(startW, end[2] - end[0], p), h = lerp(startH, end[3] - end[1], p);
            const top = byTop ? Y.x : Y.x - h / 2;
            const rect = [X.x - w / 2, top, X.x + w / 2, top + h];
            const r = lerp(r0, SCREEN_W / 2, p) * w / SCREEN_W;
            const alpha = p < HOME_WIN_ALPHA_END ? 1 - Math.pow(p / HOME_WIN_ALPHA_END, 3) : 0;
            task.place(rect, r, alpha, cropTop);
            floating?.place(rect, r, p);
            if (capturing())
                log(`vibeos: home ${Math.round(elapsed * 1000)} p=${p.toFixed(3)} a=${alpha.toFixed(3)} ` +
                    `rect=${rect.map(Math.round)} r=${Math.round(r)}`);
            return !(X.done && Y.done && P.done);
        }, () => {
            this._anim = null;
            task.flying = false;
            // whatever the flying icon does, the swipe is over and the launcher's icon comes back
            try {
                floating?.lift();
            } catch (e) {
                logError(e, 'vibeos: lifting the flying icon');
            }
            try {
                done();
            } finally {
                this._showIcon(floating);
            }
        });
        // the task let go of under the flight (its window closed: TaskView.destroy): the flight ends at once
        const anim = this._anim;
        task.onGone = () => GLib.idle_add(GLib.PRIORITY_DEFAULT, () => {
            if (anim.running)
                anim.finish();
            return GLib.SOURCE_REMOVE;
        });
    }

    // The launcher's icon back. The flying one stays over it until the launcher's first frame with it is on screen
    // (it answers then): dropped at once, a frame or two had neither, and the icon blinked.
    _showIcon(floating) {
        Gio.DBus.session.call('vibeos.Launcher', '/vibeos/Launcher', 'vibeos.Launcher', 'ShowIcon',
            null, null, Gio.DBusCallFlags.NO_AUTO_START, SHOW_ICON_WAIT_MS, null, (bus, res) => {
                try {
                    bus.call_finish(res);
                } catch {}
                try {
                    floating?.destroy();
                } catch (e) {
                    logError(e, 'vibeos: the flying icon, at its end');
                }
            });
    }

    // ---- from the home screen --------------------------------------------------------------------------------------

    _beginHome() {
        const recents = this._newRecents(null);
        this._g = {home: true, recents, p: 0, entering: false, reached: false, released: false, anim: null};
        this._move();
    }

    // the launcher's workspace and dock, frame by frame; ty in reference px, the launcher's in its buffer's
    _pose(scale, alpha, depth, ty = 0) {
        this.launcher('Pose', new GLib.Variant('(dddd)', [scale, alpha, depth, ty * SCREEN_SCALE / SCALE]));
    }

    // home → the hint pose, linear in p: the workspace 1 → 0.92, the depth 0 → 0.05, the scrim up to the hint's
    _hint(p) {
        this._g.p = p;
        this._pose(lerp(1, HINT_SCALE, p), 1, HINT_DEPTH * p);
        this._g.recents.setScrim(HINT_SCRIM * p);
    }

    _moveHome(x, y, up, fresh) {
        const g = this._g;
        g.x = x;
        g.y = y;
        this._pause.disallow = up < HOME_PAUSE_MIN_UP;
        if (fresh)
            this._pause.add(this._tracker.velocityY / 1000);
        if (!g.entering) {
            // the hint tracks the finger over the whole height of the screen
            this._hint(clamp(up / SCREEN_H, 0, 1));
        } else if (!g.reached) {
            g.from = {x, y};
        } else {
            // there: the cards follow the finger a quarter of the way; up, the overview's resistance instead
            const tx = (x - g.from.x) * OVERVIEW_MOVEMENT, rise = (g.from.y - y) / g.from.y;
            if (rise > 0)
                g.recents.drag(tx, 0, rise);
            else
                g.recents.drag(tx, (y - g.from.y) * OVERVIEW_MOVEMENT, 0);
        }
    }

    // The pause: HINT → OVERVIEW in 380 ms, on OVERSHOOT_1_2 nearly throughout. The workspace shrinks to a card's
    // width, fades and rises (ACCELERATE), the depth goes to the overview's, the cards come in from the side.
    _homeToOverview() {
        const g = this._g;
        g.entering = true;
        this.taskbar?.unstash();
        g.from = {x: g.x, y: g.y};
        const s0 = lerp(1, HINT_SCALE, g.p), d0 = HINT_DEPTH * g.p;
        g.recents.enterFromHome(OVERVIEW_IN_MS, () => {
            g.reached = true;
            this._homeSettle();
        });
        g.anim = animate(g.recents.layer, 'hint-overview', (_dt, elapsed) => {
            const t = clamp(elapsed * 1000 / OVERVIEW_IN_MS, 0, 1), o = OVERSHOOT_1_2(t);
            this._pose(lerp(s0, OVERVIEW_WS_SCALE, o), clamp(1 - o, 0, 1), lerp(d0, OVERVIEW_DEPTH, o),
                OVERVIEW_WS_TY * ACCELERATE(t));
            return t < 1;
        }, () => {
            g.anim = null;
            this.launcherState('background');
        });
    }

    // there, and let go (in either order): the cards settle back under the finger's quarter, and the overview is up
    _homeSettle() {
        const g = this._g;
        if (!g?.home || !g.reached || !g.released)
            return;
        this._g = null;
        g.recents.settleDrag(() => g.recents.show());
    }

    _releaseHome(cancelled) {
        const g = this._g;
        const vy = cancelled ? 0 : this._tracker.velocityY / 1000;
        const paused = this._pause.paused;
        this._pause.reset();
        g.released = true;
        if (!g.entering) {
            this._hintRelease(vy);
        } else if (!paused || cancelled) {
            // moving again when let go: back home
            g.anim?.stop();
            this._g = null;
            g.recents.goHome(vy < 0 ? 'home-reveal' : 'home');
        } else {
            this._homeSettle();
        }
    }

    // Let go before a pause. A fling up (or past half the screen) finishes the hint in its 80 ms and HINT → NORMAL
    // springs the workspace back; otherwise it goes straight back, in the time the swipe detector gives
    _hintRelease(vy) {
        const g = this._g, p0 = g.p;
        const fling = Math.abs(vy) > HOME_FLING;
        const toHint = fling ? vy < 0 : p0 > 0.5;
        const curve = Math.abs(vy) > 10 ? SCROLL : SCROLL_CUBIC;
        const start = clamp(p0 - vy * FRAME_MS / SCREEN_H, 0, 1);
        const finish = () => {
            g.anim = null;
            this.launcherState('normal');
            g.recents.destroy();
            this._g = null;
        };
        const tween = (ms, to, done) => {
            g.anim = animate(g.recents.layer, 'hint', (_dt, elapsed) => {
                const t = clamp(elapsed * 1000 / ms, 0, 1);
                this._hint(lerp(start, to, curve(t)));
                return t < 1;
            }, done);
        };
        if (toHint)
            tween(HINT_MS, 1, () => this._hintToNormal(finish));
        else
            tween(Math.max(100, 1200 / Math.max(2, Math.abs(0.5 * vy)) * Math.max(0.2, p0)), 0, finish);
    }

    // HINT → NORMAL: the scale on the hint spring; the depth (DECELERATE_3) and the scrim over its settle time
    _hintToNormal(done) {
        const g = this._g;
        const spring = new Spring(HINT_SPRING, HINT_SCALE, HINT_SPRING_V, 1, 1 / 500);
        const probe = new Spring(HINT_SPRING, HINT_SCALE, HINT_SPRING_V, 1, 1 / 500);
        let ms = 0;
        for (; !probe.done && ms < 2000; ms += 4)
            probe.step(0.004);
        g.anim = animate(g.recents.layer, 'hint-normal', (dt, elapsed) => {
            spring.advance(dt);
            const t = clamp(elapsed * 1000 / ms, 0, 1);
            this._pose(spring.x, 1, HINT_DEPTH * (1 - DECELERATE_3(t)));
            g.recents.setScrim(HINT_SCRIM * (1 - t));
            return !(spring.done && t >= 1);
        }, done);
    }

    // ---- a swipe that never ended --------------------------------------------------------------------------------

    // A swipe holds _g (with its recents) and _anim until its animation's done, refusing every other swipe and the
    // recents key till then. A done that never came (S20, 11-20 and 21) left a window's card halfway home on the screen
    // and recents and the drawer dead until the shell restarted. A while after each swipe and recents key, and at the
    // next touch, whatever is still held with nothing moving is ended.
    _watch() {
        if (this._watchId)
            GLib.source_remove(this._watchId);
        this._watchId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, WATCH_MS, () => {
            this._watchId = 0;
            if (this._unstick())
                this._watch();
            return GLib.SOURCE_REMOVE;
        });
    }

    // true while something still moves (a finger, an animation): watched again later
    _unstick() {
        const state = this._gesture.state;
        if (state === Clutter.GestureState.POSSIBLE || state === Clutter.GestureState.RECOGNIZING)
            return true;
        const moving = a => !!a && !a.stalled(STALL_US);
        const recents = this._g?.recents ?? this._recents;
        if (moving(this._anim) || moving(this._g?.anim) || recents?.moving)
            return true;
        // an animation stopped short of its end: ended now, its done run (which may start the next step)
        const stopped = [this._anim, this._g?.anim].filter(a => a?.stalled(STALL_US));
        for (const anim of stopped) {
            console.warn(`vibeos: navigation: an animation stopped short of its end, ended now (${anim.describe?.()})`);
            try {
                anim.finish();
            } catch (e) {
                logError(e, 'vibeos: ending a stopped animation');
            }
        }
        if (stopped.length)
            return true;
        // held with nothing left to end it: dropped, the launcher at rest
        if (this._g || this._anim) {
            console.warn('vibeos: navigation: a swipe held with nothing moving, dropped');
            const g = this._g;
            this._anim?.stop();
            this._anim = null;
            this._g = null;
            g?.recents?.destroy();
            this.launcherState('normal');
            this.statusBarOverApp(null);
        }
        // recents in a transition out that no longer moves, or neither shown nor part of a swipe
        if (this._recents?.stuck || (this._recents && !this._recents.shown && !this._g)) {
            console.warn('vibeos: navigation: recents stuck, closed');
            this._recents.abandon();
        }
        return false;
    }

    destroy() {
        if (this._warmId)
            GLib.source_remove(this._warmId);
        if (this._watchId)
            GLib.source_remove(this._watchId);
        this._watchId = 0;
        this._anim?.stop();
        this._anim = null;
        this._g?.anim?.stop();
        this._g = null;
        this._recents?.destroy();
        this._recents = null;
        forgetClosing();
        if (this._keyguardId)
            this._keyguard.disconnect(this._keyguardId);
        this._keyguard = null;
        if (this._promptsId)
            this._prompts.disconnect(this._promptsId);
        this._promptsId = 0;
        this._prompts = null;
        this._pause.destroy();
        this._back.destroy();
        this._sideways.destroy();
        this._swipeLog.destroy();
        dropKeptViews();
        this._keyboard?.run_dispose();
        global.stage.remove_action(this._gesture);
        this._gesture.disconnectObject(this);
        this._claim.release();
        if (this._edgeDrag)
            this._edgeDrag.enabled = true;
        // the shell's swipes as it keeps them: the overview's while a window is open, the workspaces' with rows
        Main.wm.workspaceTracker?.disconnectObject(this);
        global.workspace_manager.disconnectObject(this);
        const windows = !(Main.wm.workspaceTracker?.zeroOpenWindows ?? true);
        const rows = global.workspace_manager.layoutRows !== -1;
        const {_singleFingerOverviewGesture: one, _threeFingerOverviewGesture: three} = Main.overview;
        const {_singleFingerWorkspacesGesture: oneWs, _threeFingerWorkspacesGesture: threeWs} = Main.overview;
        for (const [swipe, on] of [[one, windows], [three, windows], [oneWs, rows], [threeWs, rows]]) {
            if (swipe)
                swipe.enabled = on;
        }
        this._shellSwipes = [];
        if (this._homeBar) {
            this._homeBar.show();
            Main.layoutManager.trackChrome(this._homeBar, {affectsStruts: true, trackFullscreen: true});
        }
        this._homeBar = null;
    }
}
