// A tablet's apps as windows of their own (the owner, 12-17): an app full screen in the one stack (stack.js) can be a
// window that is moved and resized, and full screen again. Only on a tablet's own screen (TABLET), never on a phone
// nor on the docked desktop, which has GNOME's own windows.
//
// The app asks (libvibeos's vibeos-window-mode.c, from its header: a double tap, a drag down, its ⋮ menu): it leaves
// its maximized state (xdg_toplevel.unset_maximized) or hands the touch to mutter to be moved (xdg_toplevel.move),
// which takes a maximized window out of that state once the finger is 48 dp away, under the finger. Here:
//   - which windows can (eligible): an app's own window, not a dialog over it, not the launcher, not an Android app's
//     (Waydroid's are full screen only), not one that cannot be resized. Mutter lets the client and the user move
//     those only (set_can_grab); every other window is held in place as on a phone.
//   - when a window that left its maximized state is a window of its own (takes): only after it was full screen, by
//     the user's hand (a touch, a click or a key a moment before, or mutter moving it under the finger); else
//     stack.js maximizes it again, as before (an app that lets go by itself as it starts, Console 11-19, or a game).
//   - its size and place (freegeometry.js): the last it had as a window, this app, this way round, else a new one,
//     wider than tall and clearly smaller than the screen; never smaller than 360 x 400 dp; moved whole, at the size
//     it has, under the finger, down past the screen's bottom too, its header always where a finger reaches it
//     (mutter's external constraint, on every move and resize, the user's and the app's), above the gesture bar.
//   - the resize handles: the bottom corners and the bottom centre, nothing drawn for them (the owner, 12-19: "i dont
//     want those markers"), none while the bottom edge is in the gesture bar's strip or under the screen; a drag from
//     one hands the touch to mutter's resize (begin_grab_op), a tap stays the app's.
//   - the screen turning: each window where it was that way round, else the same share of the screen.
//   - full screen again: maximized, held as before.
//
// The owner's decisions (12-17), to be kept as they are:
//   - an app opens full screen, a new one and one closed as a window alike (its rect as a window is kept, this way
//     round, for the next time it is one: Memory);
//   - a window let go with the finger at a side of the screen turned sideways is that half of it (mutter's edge
//     tiling, on in a tablet's stack.js; _settle), and full screen let go up in the status bar;
//   - an app that is not libvibeos's (GTK, libadwaita) has its own header bar and its × only with a mouse
//     (closebutton.js), as on the phone; it is closed from recents or by Back;
//   - Waydroid's apps stay full screen (isAndroid);
//   - Camera and Video do not go full screen by themselves on a tablet (as the screen turns): only when asked, by
//     Video's own button; the shell gives back the window as full screen proper ends (_fullscreen);
//   - the gesture bar's strip at the bottom stays the system's (a touch in it is always Home): no handle is in it.
// and the owner's of 12-18, on the Mi Pad 5, which replace 12-17's least size (the phone's view of an app, 360 x 721
// dp, which sideways left a window 19 dp of room up and down, its bottom stuck at the screen's) and its "Handles move
// up" (the marks drawn inside such a window, at the screen's bottom):
//   - a window is a window: moved whole with the finger, at a constant size; resized from its bottom corners and
//     bottom centre wherever it is; clearly smaller than the screen either way round (360 x 400 dp at least);
//   - nothing of its frame at the screen's bottom: a window moved down past it has no handles there (freegeometry.js
//     handles);
// and of 12-19: no marks for the handles anywhere (the corner brackets and the bottom centre's bar, drawn under the
// window's bottom edge till then): the handles are where they were, unseen.
import Clutter from 'gi://Clutter';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import GObject from 'gi://GObject';
import Meta from 'gi://Meta';
import Mtk from 'gi://Mtk';
import Shell from 'gi://Shell';
import St from 'gi://St';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';

import * as G from './freegeometry.js';
import {dp} from './units.js';
import {grabEnded, grabTookTouches} from './oskfocus.js';

// an unmaximize of the window with the focus, or the one the last touch or click came down on, this long after the
// user's last touch, click or key (since the window first showed: not the launcher's tap that started it) is theirs
const INPUT_US = 1000 * 1000;
// how long the size given as a window leaves full screen is held against the app's own first one (FreeConstraint)
const ENTER_US = 1500 * 1000;
// how long after a move or resize the place it ended at is asked again, should the app's least size have held it
const SETTLE_MS = 300;
const SETTLE_TRIES = 7;
// how often a move or resize whose finger lifted is looked at, until it has ended (_watchOrphan)
const ORPHAN_MS = 150;
// the system's strips, where its own swipes start and no handle does: the back strips and the gesture bar (back.js
// EDGE_W, task.js NAV_GESTURE_H), dp
const EDGE_DP = 30;
const BAR_DP = 32;
// what is kept, in the user's state directory
const MEMORY_FILE = ['vibeos', 'windows.json'];
const SAVE_MS = 1000;

const INTERFACE_SCHEMA = 'vibeos.Interface';
const WINDOW_MODE_KEY = 'window-mode';

// Tells the apps whether a window of their own is to be had here (vibeos.Interface window-mode, which libvibeos reads):
// on a tablet's own session while this runs, not on a phone nor docked
export function setWindowMode(on) {
    try {
        const schema = Gio.SettingsSchemaSource.get_default()?.lookup(INTERFACE_SCHEMA, true);
        if (!schema?.has_key(WINDOW_MODE_KEY))
            return;
        const settings = new Gio.Settings({settings_schema: schema});
        if (settings.get_boolean(WINDOW_MODE_KEY) !== on)
            settings.set_boolean(WINDOW_MODE_KEY, on);
    } catch (e) {
        logError(e, 'vibeos: window mode');
    }
}

// The on-screen keyboard up over a window of its own (keyboard/keyboard.js), its keys' top edge at `top` (stage
// coordinates): the window keeps its place and width, its header where it is (the critic's W4: after the keyboard
// too, the header in the work area; the phone's slide of a full-screen app took it off the top of the screen), and
// its bottom comes up to the keys, as Android's freeform window keeps its bounds and its app lays out above the IME:
// below the phone's least height while the keys are up. Moved up only as far as KEYS_LEAST_DP of it above the keys
// needs. Its bottom stops MARK_ROOM above the keys, as above the gesture strip (freeArea), so that its bottom handles
// are there, at the edge the user sees, above the keys and never on them (handleFloor; the owner, 12-19: "i cant
// resize them with bottom corners anymore": with the keys up a terminal's bottom edge was at their top, its handles'
// outer half under them). Back to its rect as the keys go (unfitFromKeys), unless the user moved or resized it
// meanwhile; never remembered (Memory).
const KEYS_LEAST_DP = 200;
export function fitAboveKeys(win, top) {
    // (under the user's finger: fitted once they let it go, from where they did)
    if (!win?.__vibeosFree || win.fullscreen || win.maximized_horizontally || win.maximized_vertically ||
        win.__vibeosGrabbed)
        return false;
    const area = freeArea(win);
    top -= Math.round(G.MARK_ROOM * dp(1));
    // (the rect the shell is still putting it at (FreeWindows._reach: just taken out of full screen, or let go),
    // else the rect last asked of it, FreeConstraint's, else the one the shell last gave it and kept (_settle's, of a
    // move with the keys up): the app may not have drawn it yet, as it leaves full screen. The one kept only, and a
    // move made since by anything but the user's grab was lost: the Mi Pad, 12-19, a terminal put back by the test's
    // script went back to where the user's move before had left it as the tap of a double tap on its header brought
    // the keys up, and the second tap hit what had been under its header. The one asked last only, and a terminal
    // that had the keys up from full screen (its first focus, the first app of a session) was fitted from mutter's
    // own place for its app's first size, which came between the shell's asks for its place as it entered, and that
    // was its own then: flush with the screen's right edge, its corner in the Back edge, and no reach of the shell's
    // to put it right, as the fit ends that (one-style's rig, 12-19). The one asked last only while the window has
    // not gone elsewhere since (lastAsked))
    const kept = win.__vibeosKeys?.rect ?? win.__vibeosReach ?? lastAsked(win) ??
        win.__vibeosRects?.[G.orientation(area)] ?? rectOf(win.get_frame_rect());
    const least = Math.round(KEYS_LEAST_DP * dp(1));
    let y = kept.y;
    if (top - y < least)
        y = Math.max(area.y, Math.min(y, top - least));
    const height = Math.max(1, Math.min(kept.height, top - y));
    const rect = {x: kept.x, y, width: kept.width, height};
    win.__vibeosKeys = {rect: kept, fitted: rect};
    unsettle(win);
    if (!same(rectOf(win.get_frame_rect()), rect))
        win.move_resize_frame(true, rect.x, rect.y, rect.width, rect.height);
    keepFitted(win);
    return true;
}

// The rect last asked of a window (FreeConstraint's), unless the window has gone somewhere else since: mutter puts a
// window through its constraints again for each configure its app acks, and an app slow to draw acks an older one
// after the shell's last ask, which it then takes all the same (next-026's keys run, 12-19: Dictate, taken out of full
// screen and put at 160,92, had mutter's 0,28 for its unmaximize as the one last asked, and was fitted above the keys
// from there as they came up 1.5 s later)
function lastAsked(win) {
    const wanted = win.__vibeosWanted;
    if (!wanted)
        return null;
    const frame = rectOf(win.get_frame_rect());
    return same(frame, wanted) || same(frame, win.__vibeosWantedFrom ?? frame) ? wanted : null;
}

// The fit asked again while it is not there, a few times SETTLE_MS apart, as FreeWindows._reach asks for a place: a
// window just made a window of its own from full screen has its app's size and mutter's own place for it come after
// the fit's (the critic's I7: back at 960x721 under the keys, the fit lost). Ends with the fit, a grab, full screen;
// where the window is then is where the fit settled (`settled`: larger than the fit's for an app's least size).
function keepFitted(win) {
    let tries = SETTLE_TRIES;
    win.__vibeosSettleId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, SETTLE_MS, () => {
        const fitted = win.__vibeosKeys?.fitted;
        if (!fitted || !win.__vibeosFree || win.__vibeosGrabbed || win.fullscreen || win.maximized_horizontally ||
            win.maximized_vertically || --tries < 0) {
            win.__vibeosSettleId = 0;
            if (win.__vibeosKeys)
                win.__vibeosKeys.settled = rectOf(win.get_frame_rect());
            return GLib.SOURCE_REMOVE;
        }
        if (!same(rectOf(win.get_frame_rect()), fitted))
            win.move_resize_frame(true, fitted.x, fitted.y, fitted.width, fitted.height);
        return GLib.SOURCE_CONTINUE;
    });
}

// Whether a window fitted above the keys was put elsewhere or resized since the fit settled (keepFitted), by anything
// but the user's grab (which ends the fit) and the fit's own asks: the shell's or a script's put, an app's own resize
// (a dialog grown, its size restored). It is to be fitted again (the keyboard's _kbFreeFit), from its own rect: where
// the put took it, at the put's size (its own height kept if the put left the fit's); an app's resize alone leaves
// its own rect as it was. Left as it was, it stayed where the change took it, under the keys with the fit's state
// and no bottom handles, until they went (one-style's rig, 12-19: a terminal put back by the test's script). Not
// while the fit is still asking (that puts it back itself), nor for its getting to the fit's rect late.
export function keysChanged(win) {
    const keys = win?.__vibeosKeys;
    if (!keys || win.__vibeosSettleId || win.__vibeosGrabbed || !win.__vibeosFree || win.fullscreen ||
        win.maximized_horizontally || win.maximized_vertically)
        return false;
    const now = rectOf(win.get_frame_rect());
    const was = keys.settled ?? keys.fitted;
    if (same(now, was) || same(now, keys.fitted)) {
        keys.settled = now;
        return false;
    }
    if (now.x !== was.x || now.y !== was.y) {
        keys.rect = {x: now.x, y: now.y, width: now.width,
            height: now.height === was.height ? keys.rect.height : now.height};
    }
    return true;
}

export function unfitFromKeys(win) {
    const keys = win?.__vibeosKeys;
    if (!keys)
        return;
    delete win.__vibeosKeys;
    if (win.__vibeosFree && !win.fullscreen && !win.maximized_horizontally && !win.maximized_vertically) {
        const own = G.ownAfterKeys(keys.rect, keys.fitted, rectOf(win.get_frame_rect()));
        win.move_resize_frame(true, own.x, own.y, own.width, own.height);
    }
}

// a window's asking again for a rect (FreeWindows._reach), stopped
function unsettle(win) {
    if (win.__vibeosSettleId)
        GLib.source_remove(win.__vibeosSettleId);
    win.__vibeosSettleId = 0;
    delete win.__vibeosReach;
}

// The window of its own in front, on a tablet: the top of the stack that is one, shown. Back's (back.js), when the
// touch that starts a back beside it, on the launcher behind it, gave the launcher the focus (the critic's I5).
export function frontFreeWindow() {
    const windows = global.display.sort_windows_by_stacking(global.display.list_all_windows());
    for (let i = windows.length - 1; i >= 0; i--) {
        const w = windows[i];
        if (w.__vibeosFree && !w.minimized && w.showing_on_its_workspace() &&
            w.get_window_type() === Meta.WindowType.NORMAL)
            return w;
    }
    return null;
}

function appId(win) {
    const app = Shell.WindowTracker.get_default().get_window_app(win);
    return app?.get_id() ?? win.get_wm_class() ?? '';
}

// Waydroid's windows (recents.js isAndroidWindow, not imported: recents.js imports the stack)
function isAndroid(win) {
    const id = win.get_wm_class() ?? '';
    return id === 'Waydroid' || id.startsWith('waydroid.') || appId(win).startsWith('waydroid.');
}

const rectOf = r => ({x: r.x, y: r.y, width: r.width, height: r.height});

// the top of the gesture bar's strip at the bottom of the window's screen, stage coordinates
function stripTop(win) {
    const monitor = global.display.get_monitor_geometry(win.get_monitor());
    return monitor.y + monitor.height - Math.round(BAR_DP * dp(1));
}

// The top of the on-screen keys on the window's screen while they are up there (keyboard/keyboard.js fits a window
// of its own above them: fitAboveKeys), else null
function keysTop(win) {
    const keyboard = Main.keyboard?._keyboard;
    const monitor = Main.layoutManager.keyboardMonitor;
    if (!keyboard?._keyboardVisible || !monitor || monitor.index !== win.get_monitor())
        return null;
    return monitor.y + monitor.height - keyboard.height;
}

// Where a window's bottom handles end (freegeometry.js handles' floor): the gesture strip, and the keys' top while
// they are up, which are the keyboard's (a drag on its top row under a window fitted above it was the window's resize)
function handleFloor(win) {
    const keys = keysTop(win);
    return keys === null ? stripTop(win) : Math.min(stripTop(win), keys);
}

// Where the shell puts and sizes a window of its own: the work area, less the bottom's gesture strip (Home, recents)
// where the work area reaches the screen's bottom (the strip is not a strut, a full-screen app goes under it) and
// the room for the handles under a window's bottom edge (freegeometry.js MARK_ROOM), so that its bottom handles are
// always there and never in the strip, which is the system's (as Android keeps freeform windows above its taskbar).
// The user's move can take it lower: down past the screen's bottom, its header above the strip.
function freeArea(win) {
    const area = rectOf(win.get_work_area_current_monitor());
    const floor = stripTop(win) - Math.round(G.MARK_ROOM * dp(1));
    if (area.y + area.height > floor)
        area.height = Math.max(0, floor - area.y);
    return area;
}
const same = (a, b) => a.x === b.x && a.y === b.y && a.width === b.width && a.height === b.height;

// the finger or pointer an event is from
const spriteOf = event => global.stage.context.get_backend().get_sprite(global.stage, event);

// The finger moving a window (a touch point), else the pointer: the one `sprite` if it is still down, else the one
// nearest to the point (x, y). Stage coordinates, as the window's.
function spriteNear(x, y, sprite = null) {
    let found = null, best = Infinity, held = null;
    global.stage.foreach_sprite?.((_stage, s) => {
        if (s === sprite)
            held = s;
        const role = s.get_role();
        if (role !== Clutter.SpriteRole.TOUCHPOINT && role !== Clutter.SpriteRole.POINTER)
            return true;
        const p = s.get_coords();
        // a touch point before the pointer, which is always there
        const d = Math.hypot(p.x - x, p.y - y) + (role === Clutter.SpriteRole.POINTER ? 1e6 : 0);
        if (d < best) {
            best = d;
            found = s;
        }
        return true;
    });
    return sprite ? held : found;
}

// Mutter's word on where a window of its own may be, on every move and resize (mobile mutter's external constraints;
// a stock mutter has none, and the place is put right as a move or resize ends instead)
// `proposed` (a move's place, as mutter put it) where the finger holding the window is (win.__vibeosHold, taken as the
// grab began): the point of the window it took, as mutter keeps it (meta-window-drag.c calculate_window_position: the
// press's place, a share of the window's width and height, so a window out of full screen, smaller, keeps the same
// share of itself under the finger)
function held(win, proposed) {
    const hold = win.__vibeosHold;
    const sprite = hold && spriteNear(0, 0, hold.sprite);
    if (!sprite)
        return proposed;
    const p = sprite.get_coords();
    win.__vibeosFinger = [p.x, p.y];
    return {...proposed, x: Math.round(p.x - proposed.width * hold.rx), y: Math.round(p.y - proposed.height * hold.ry)};
}

const FreeConstraint = Meta.ExternalConstraint ? GObject.registerClass({
    Implements: [Meta.ExternalConstraint],
}, class FreeConstraint extends GObject.Object {
    vfunc_constrain(win, info) {
        if (!win.__vibeosFree || win.fullscreen || win.maximized_horizontally || win.maximized_vertically)
            return false;
        const area = freeArea(win);
        let proposed = rectOf(info.new_rect);
        const flags = info.flags;
        const resize = !!(flags & Meta.ExternalConstraintFlags.RESIZE) && !(flags & Meta.ExternalConstraintFlags.MOVE);
        const move = !!(flags & Meta.ExternalConstraintFlags.MOVE) && !(flags & Meta.ExternalConstraintFlags.RESIZE);
        // a move has no gravity: mutter's -1, which GJS cannot read as a Meta.Gravity (it throws)
        let gravity = G.Gravity.NORTH_WEST;
        if (resize) {
            try {
                gravity = info.resize_gravity;
            } catch {}
        }
        // A move in the user's grab carries the size the app last drew, which can be older than the one asked of it
        // since (the size of its own the window took as a drag took it out of full screen, after mutter's unmaximize
        // to its saved size): the size last asked for, which the move then asks for again
        if (move && win.__vibeosGrabbed && win.__vibeosWanted)
            proposed = {...proposed, width: win.__vibeosWanted.width, height: win.__vibeosWanted.height};
        // So does the app's first size as it leaves full screen: mutter's unmaximize leaves the size to it (or gives
        // its saved one), and what the app draws for that comes after the size given here (_enter), and asks again
        // for the size it drew (a new least size of its own asks it too); for a moment, until the user resizes it
        const entering = win.__vibeosEntering;
        if (entering && !resize && !win.__vibeosKeys && GLib.get_monotonic_time() < entering.until)
            proposed = {...proposed, width: entering.width, height: entering.height};
        // A move by the user's finger or pointer is where the finger is, the point of the window it took kept under
        // it, never held back by mutter's edge resistance (a GNOME desktop's way to line windows up: a window held
        // up to 32 px as one of its edges meets the screen's, or the work area's). On a tablet turned sideways a
        // window of the phone's height has 51 dp to go down before its bottom meets the screen's, where it would
        // stick at every move down (the critic's G8: the window under the finger within 2 dp).
        if (move && win.__vibeosGrabbed && win.__vibeosHold)
            proposed = held(win, proposed);
        // (fitted above the on-screen keyboard: as low as the keys leave room for, until they go)
        const rect = G.constrain(proposed, area, dp(1), {resize, move, gravity,
            minHeight: win.__vibeosKeys || win.__vibeosKeysMove ? 1 : null});
        if (!same(rect, rectOf(info.new_rect)))
            info.set_rect(new Mtk.Rectangle(rect));
        // what was last asked for, which the app may not have drawn yet as a grab ends: a move asks for a place only
        // (and where the window was then: lastAsked)
        if (flags) {
            const size = move ? win.__vibeosWanted ?? rect : rect;
            win.__vibeosWanted = {...rect, width: size.width, height: size.height};
            win.__vibeosWantedFrom = rectOf(win.get_frame_rect());
        }
        return true;
    }
}) : null;

// The app windows under `win` that a touch there would come down on (shown, under it in the stack, down to the
// launcher, which is the shell's): their frames
function framesUnder(win, isLauncher) {
    const windows = global.display.sort_windows_by_stacking(global.display.list_all_windows()).reverse();
    const out = [];
    for (const w of windows.slice(windows.indexOf(win) + 1)) {
        if (!shownWindow(w))
            continue;
        if (isLauncher(w) || w.get_window_type() === Meta.WindowType.DESKTOP)
            break;
        out.push(rectOf(w.get_frame_rect()));
    }
    return out;
}

function shownWindow(win) {
    const actor = win.get_compositor_private();
    return !!actor?.visible && !win.minimized && win.showing_on_its_workspace() && !win.is_override_redirect();
}

// The shadow of a window of its own and its handles' pads, in the window group with its actor: the shadow under it,
// the pads over it, under any window over it. Nothing marks the handles (the owner, 12-19).
class Decor {
    // @changed: called as the window moves or changes size, which can move the pads of the others
    constructor(win, isLauncher, changed) {
        this._win = win;
        this._isLauncher = isLauncher;
        this._actor = win.get_compositor_private();
        // the handles' parts outside the window, on no other app's window (G.handlePads): a touch there is the
        // resize's (Handles), nothing drawn; as many as they are in pieces
        this._pads = [];
        // the window's own shadow where its client draws none (a libvibeos window: no decorations); a GTK window with
        // client-side decorations draws its own, outside its frame
        this._shadow = new St.Widget({reactive: false});
        global.window_group.add_child(this._shadow);
        const sync = () => {
            this.sync();
            changed();
        };
        win.connectObject('position-changed', sync, 'size-changed', sync, 'notify::minimized', sync,
            'notify::fullscreen', sync, 'notify::appears-focused', sync, this);
        this._actor?.connectObject('notify::visible', sync, 'notify::scale-x', sync, 'notify::opacity', sync,
            'notify::translation-y', sync, this);
        this.sync();
        this.restack();
    }

    get actors() {
        return [this._shadow, ...this._pads];
    }

    sync() {
        const win = this._win, actor = this._actor;
        const frame = win.get_frame_rect();
        const shown = !!actor && actor.visible && !win.minimized && !win.fullscreen && !!win.__vibeosFree &&
            actor.scale_x === 1 && actor.opacity > 0;
        // (no handles with the bottom edge in the gesture strip or under the screen)
        const handled = shown && G.hasHandles(frame, dp(1), handleFloor(win));
        const monitor = Main.layoutManager.primaryMonitor;
        const u = dp(1);
        const pads = handled && monitor ? G.handlePads(frame, u, handleFloor(win), monitor.x + EDGE_DP * u,
            monitor.x + monitor.width - EDGE_DP * u, framesUnder(win, this._isLauncher)) : [];
        while (this._pads.length < pads.length) {
            const pad = new St.Widget({reactive: true, visible: false});
            global.window_group.add_child(pad);
            this._pads.push(pad);
            this._restackPad(pad);
        }
        this._pads.forEach((p, i) => {
            const pad = pads[i];
            p.visible = !!pad;
            if (!pad)
                return;
            p.set_position(pad.rect.x, pad.rect.y);
            p.set_size(pad.rect.width, pad.rect.height);
            p.translation_y = actor?.translation_y ?? 0;
        });
        const buffer = win.get_buffer_rect();
        const ownShadow = buffer.width > frame.width || buffer.height > frame.height;
        this._shadow.set_position(frame.x, frame.y);
        this._shadow.set_size(frame.width, frame.height);
        this._shadow.translation_y = actor?.translation_y ?? 0;
        this._shadow.opacity = actor?.opacity ?? 255;
        this._shadow.visible = shown && !ownShadow;
        // Android's: 20 dp deep for the window with the focus, 5 dp for the others (freeform_decor_shadow_*)
        const focused = win.appears_focused;
        if (this._focused !== focused) {
            this._focused = focused;
            const u = dp(1);
            this._shadow.style = focused
                ? `box-shadow: 0 ${Math.round(6 * u)}px ${Math.round(20 * u)}px ${Math.round(2 * u)}px rgba(0,0,0,0.5);`
                : `box-shadow: 0 ${Math.round(2 * u)}px ${Math.round(5 * u)}px 0 rgba(0,0,0,0.4);`;
        }
    }

    restack() {
        const actor = this._actor;
        if (!actor || actor.get_parent() !== global.window_group)
            return;
        global.window_group.set_child_below_sibling(this._shadow, actor);
        for (const p of this._pads)
            this._restackPad(p);
    }

    _restackPad(pad) {
        const actor = this._actor;
        if (actor && actor.get_parent() === global.window_group)
            global.window_group.set_child_above_sibling(pad, actor);
    }

    destroy() {
        this._win.disconnectObject(this);
        this._actor?.disconnectObject(this);
        this.actors.forEach(a => a.destroy());
    }
}

// The resize handles' touches: a drag that starts on one (and in no system strip, on no window over it) is handed to
// mutter's resize of the window (the bottom right corner RESIZING_SE, the bottom left RESIZING_SW, the bottom centre
// RESIZING_S), which follows it from where the finger went down. A touch that has not moved 8 dp is not taken: the
// app under it has it, its taps included.
const OPS = {se: 'RESIZING_SE', sw: 'RESIZING_SW', s: 'RESIZING_S'};

class Handles {
    constructor(free) {
        this._free = free;
        this._hit = null;
        if (!Clutter.PanGesture)
            return;
        this._gesture = new Clutter.PanGesture({name: 'vibeos resize', begin_threshold: dp(8), max_n_points: 1});
        this._gesture.connectObject('should-handle-sequence', (_g, event) => this._should(event),
            'recognize', () => this._begin(), this);
        global.stage.add_action_full('vibeos-resize', Clutter.EventPhase.CAPTURE, this._gesture);
    }

    _should(event) {
        const type = event.type();
        if (type !== Clutter.EventType.TOUCH_BEGIN && type !== Clutter.EventType.BUTTON_PRESS)
            return false;
        if (Main.modalCount > 0)
            return false;
        const [x, y] = event.get_coords();
        this._hit = this._free.handleAt(x, y);
        return !!this._hit;
    }

    _begin() {
        const hit = this._hit;
        this._hit = null;
        if (!hit || !hit.win.__vibeosFree)
            return;
        const event = this._gesture.get_point_event(0);
        const sprite = global.stage.get_context().get_backend().get_sprite(global.stage, event);
        const time = event.get_time();
        hit.win.activate(time);
        // where the finger came down (one finger: the centroid is its point; Clutter.Gesture's own per-point getters are not
        // introspectable)
        hit.win.begin_grab_op(Meta.GrabOp[OPS[hit.op]], sprite, time, this._gesture.get_begin_centroid_abs());
    }

    destroy() {
        if (this._gesture) {
            this._gesture.disconnectObject(this);
            global.stage.remove_action(this._gesture);
        }
        this._gesture = null;
    }
}

// What each app's window was as a window of its own, each way round: kept across starts (the user's state directory;
// freegeometry.js memoryFrom, memoryText)
class Memory {
    constructor() {
        this._path = GLib.build_filenamev([GLib.get_user_state_dir(), ...MEMORY_FILE]);
        this._rects = {};
        this._saveId = 0;
        try {
            const [, bytes] = GLib.file_get_contents(this._path);
            this._rects = G.memoryFrom(new TextDecoder().decode(bytes));
        } catch {
            // none yet, or unreadable: none
        }
    }

    // the window's rect as it was on a work area like `area`: {rect, area} or null
    get(id, area) {
        const kept = this._rects[id]?.[G.orientation(area)];
        return kept?.rect && kept?.area ? kept : null;
    }

    set(id, rect, area) {
        if (!id)
            return;
        (this._rects[id] ??= {})[G.orientation(area)] = {rect: rectOf(rect), area: rectOf(area)};
        if (!this._saveId) {
            this._saveId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, SAVE_MS, () => {
                this._saveId = 0;
                this.save();
                return GLib.SOURCE_REMOVE;
            });
        }
    }

    save() {
        if (this._saveId)
            GLib.source_remove(this._saveId);
        this._saveId = 0;
        try {
            GLib.mkdir_with_parents(GLib.path_get_dirname(this._path), 0o700);
            GLib.file_set_contents(this._path, G.memoryText(this._rects));
        } catch (e) {
            logError(e, 'vibeos: the windows\' places');
        }
    }
}

export class FreeWindows {
    // isLauncher(win): whether win is the launcher's (home.js)
    constructor(isLauncher) {
        this._isLauncher = isLauncher;
        this._decor = new Map();
        this._memory = new Memory();
        this._input = 0;
        this._grab = null;
        this._constraint = FreeConstraint ? new FreeConstraint() : null;
        this._handles = new Handles(this);
        this._restackId = 0;
        this._holdTracker();
        // the user's hand: a touch, a click or a key (mutter's keys, Super+Down, are its own: below)
        global.stage.connectObject('captured-event', (_s, event) => {
            switch (event.type()) {
            case Clutter.EventType.TOUCH_BEGIN:
            case Clutter.EventType.BUTTON_PRESS:
                // and the window it came down on (the one in front there), which need not have the focus yet: a
                // touch does not give it, a client's own request does
                this._inputWin = this._windowAt(...event.get_coords());
                this._input = GLib.get_monotonic_time();
                // where it came down, where mutter takes hold of a window a client asks it to move (xdg_toplevel.move:
                // the press's place, the grab's anchor), so the place the finger keeps (held())
                this._press = event.get_coords();
                this._pressSprite = spriteOf(event);
                break;
            case Clutter.EventType.TOUCH_END:
            case Clutter.EventType.BUTTON_RELEASE:
            case Clutter.EventType.KEY_PRESS:
                this._input = GLib.get_monotonic_time();
                break;
            }
            return Clutter.EVENT_PROPAGATE;
        }, this);
        global.display.connectObject(
            'grab-op-begin', (_d, win, op) => {
                // the finger (or pointer) that began it: the last to come down
                this._grab = {win, op, sprite: this._pressSprite ?? null};
                this._watchOrphan(this._grab);
                const resizing = !!win && ![Meta.GrabOp.MOVING, Meta.GrabOp.MOVING_UNCONSTRAINED,
                    Meta.GrabOp.KEYBOARD_MOVING].includes(op);
                if (win) {
                    this._unsettle(win);
                    delete win.__vibeosWanted;
                    const moving = [Meta.GrabOp.MOVING, Meta.GrabOp.MOVING_UNCONSTRAINED, Meta.GrabOp.KEYBOARD_MOVING]
                        .includes(op);
                    // Fitted above the keys: the user's resize from where it is now, kept as the keys go. A move keeps
                    // the window's size, the fitted one under the finger (never its least height, under the keys) and
                    // its own one, which goes where the move takes it, to be fitted again from there (_settle)
                    const keys = win.__vibeosKeys;
                    delete win.__vibeosKeys;
                    delete win.__vibeosKeysMove;
                    if (keys && moving)
                        win.__vibeosKeysMove = {rect: keys.rect, from: rectOf(win.get_frame_rect())};
                    win.__vibeosGrabbed = true;
                    // the user's resize: theirs from the start
                    if (!moving)
                        delete win.__vibeosEntering;
                    // the finger's (or the pointer's) hold on a window it moves (FreeConstraint, held())
                    delete win.__vibeosFinger;
                    const frame = win.get_frame_rect();
                    const sprite = this._press && spriteNear(...this._press);
                    if ((op === Meta.GrabOp.MOVING || op === Meta.GrabOp.MOVING_UNCONSTRAINED) && sprite &&
                        frame.width > 0 && frame.height > 0) {
                        const share = (v, from, size) => Math.min(1, Math.max(0, (v - from) / size));
                        win.__vibeosHold = {sprite, rx: share(this._press[0], frame.x, frame.width),
                            ry: share(this._press[1], frame.y, frame.height)};
                    }
                    // A drag down out of full screen: the window is under the finger as mutter takes it out (its
                    // unmaximize), not eased there from the full screen it was by the shell's size change effect
                    // (250 ms, the finger's point of it up to 17 dp off; the critic's G8). What the effect skipped,
                    // should the finger not take it out, is put back at the end.
                    if (moving && win.is_maximized() && this.eligible(win) && win.get_compositor_private()) {
                        win.__vibeosSkipped = win.get_compositor_private();
                        Main.wm.skipNextEffect(win.__vibeosSkipped);
                    }
                }
                // The finger is the grab's now: the stage never sees it lift, so a close of the keyboard is not held
                // for that lift (oskfocus.js), which kept the keys up 2 s after each move or resize; and the keys
                // stay as they were as it came down (the grab's own focus changes neither close nor open them), but
                // for a resize, which puts them away (the window already out of their fit, above: its size the
                // finger's from where it is)
                grabTookTouches(win, resizing);
            },
            'grab-op-end', (_d, win) => {
                this._grab = null;
                grabEnded(win);
                this._unorphan();
                if (win) {
                    delete win.__vibeosGrabbed;
                    delete win.__vibeosHold;
                    if (win.__vibeosSkipped)
                        Main.wm._skippedActors?.delete(win.__vibeosSkipped);
                    delete win.__vibeosSkipped;
                }
                this._settle(win);
            },
            'restacked', () => this._restackSoon(),
            'workareas-changed', () => this._turned(), this);
        Main.layoutManager.connectObject('monitors-changed', () => this._turned(), this);
        // the handles' floor (handleFloor) as the keys come and go, under windows they do not fit too
        Main.keyboard?.connectObject?.('visibility-changed', () => this._restackSoon(), this);
        this._keys = [];
        for (const name of ['unmaximize', 'maximize', 'toggle-maximized']) {
            try {
                Main.wm.setCustomKeybindingHandler(name, Shell.ActionMode.NORMAL, (_d, win) => {
                    this._input = GLib.get_monotonic_time();
                    if (!win)
                        return;
                    if (name === 'maximize' || (name === 'toggle-maximized' && !win.is_maximized()))
                        win.maximize();
                    else if (win.is_maximized())
                        win.unmaximize();
                });
                this._keys.push(name);
            } catch (e) {
                logError(e, `vibeos: the ${name} key`);
            }
        }
        setWindowMode(true);
    }

    // whether an app's window, which mutter lets be moved and resized on a tablet
    eligible(win) {
        return win.get_window_type() === Meta.WindowType.NORMAL && !win.get_transient_for() &&
            !win.is_override_redirect() && !this._isLauncher(win) && !isAndroid(win) && win.resizeable;
    }

    // An app's window of the stack's: let go of in mutter if it may be a window of its own, and followed. Its app and
    // its parent come with the client's first requests, after mutter made it: looked at again as they come (a
    // Waydroid window is known by its app).
    watch(win) {
        if (win.__vibeosWatched)
            return;
        win.__vibeosWatched = true;
        if (this._constraint)
            win.add_external_constraint?.(this._constraint);
        const sync = () => this._sync(win);
        const grab = () => win.set_can_grab?.(this.eligible(win));
        win.connectObject('notify::maximized-horizontally', sync, 'notify::maximized-vertically', sync,
            'notify::fullscreen', () => this._fullscreen(win),
            'notify::wm-class', grab, 'notify::gtk-application-id', grab, 'notify::transient-for', grab,
            'notify::resizeable', grab,
            // (what is under the pads of the windows of their own)
            'notify::minimized', () => this._restackSoon(), 'size-changed', () => this._restackSoon(),
            'position-changed', () => this._restackSoon(),
            'unmanaged', () => this._forget(win), this);
        grab();
        sync();
        // shown: from its first frame on, the user's hand can make it a window of its own
        const actor = win.get_compositor_private();
        if (actor && !actor.first_frame_drawn?.())
            actor.connectObject('first-frame', () => (win.__vibeosShownAt = GLib.get_monotonic_time()), this);
        else
            win.__vibeosShownAt = GLib.get_monotonic_time();
    }

    // Whether win, which is not maximized, is (or now becomes) a window of its own: asked by stack.js before it
    // maximizes it again
    takes(win) {
        if (win.__vibeosFree)
            return true;
        // the keyboard's fit (the shell's keyboard.js) lets go of the vertical maximize only: a window fitted above the
        // keys that lets go of the other too is the app's or mutter's doing (a double tap, a drag down)
        if (!win.__vibeosSeenMaximized || !this.eligible(win) || win.fullscreen ||
            win.maximized_horizontally || win.maximized_vertically)
            return false;
        const grabbed = this._grab?.win === win;
        const theirs = win.has_focus() || win === this._inputWin;
        if (!grabbed && (!theirs || !(this._input > (win.__vibeosShownAt ?? Infinity)) ||
            GLib.get_monotonic_time() - this._input > INPUT_US))
            return false;
        // out of the keyboard's fit, which would fit it again as it moves, and maximize it as the keys go
        if (win.__keyboardMoved) {
            win.__keyboardUnfit?.();
            delete win.__keyboardMoved;
        }
        this._enter(win, grabbed);
        return true;
    }

    isFree(win) {
        return !!win.__vibeosFree;
    }

    // the app's window in front at a point of the stage (none over the shell's own chrome)
    _windowAt(x, y) {
        const actors = global.get_window_actors();
        for (let i = actors.length - 1; i >= 0; i--) {
            const win = actors[i].meta_window;
            if (!actors[i].visible || win.minimized || win.get_window_type() !== Meta.WindowType.NORMAL)
                continue;
            const r = win.get_frame_rect();
            if (x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height)
                return win;
        }
        return null;
    }

    _area(win) {
        return freeArea(win);
    }

    // full screen (maximized) again: as before
    _sync(win) {
        if (win.maximized_horizontally && win.maximized_vertically) {
            win.__vibeosSeenMaximized = true;
            if (win.__vibeosFree)
                this._leave(win);
        }
    }

    _enter(win, grabbed) {
        win.__vibeosFree = true;
        const area = this._area(win);
        const others = [...this._decor.keys()].filter(w => w !== win).map(w => rectOf(w.get_frame_rect()));
        const kept = this._memory.get(appId(win), area);
        const rect = kept ? G.moved(kept.rect, kept.area, area, dp(1), same(kept.area, area) ? kept.rect : null)
            : G.defaultRect(area, dp(1), others);
        win.__vibeosArea = area;
        win.__vibeosEntering = {width: rect.width, height: rect.height, until: GLib.get_monotonic_time() + ENTER_US};
        if (grabbed) {
            // under the finger: mutter places it from the next move on, the finger on the same part of its header
            const frame = win.get_frame_rect();
            win.move_resize_frame(true, frame.x, frame.y, rect.width, rect.height);
        } else {
            win.move_resize_frame(true, rect.x, rect.y, rect.width, rect.height);
            this._remember(win, rect);
            // asked again until it is there: an app slow to leave full screen can have mutter's own place for a
            // window out of full screen come after the one asked for (Dictate's, 144 dp left of its cascade)
            this._reach(win, rect);
        }
        if (!this._decor.has(win))
            this._decor.set(win, new Decor(win, this._isLauncher, () => this._restackSoon()));
        this._restackSoon();
        this._keysSoon(win);
    }

    // The mobile shell's workspace tracker maximizes a window whenever it can be maximized again (its
    // can-maximize-changed handler, _maximizeInSingleWindowWorkspace), which a window can as it leaves its app's own
    // full screen (a video's, Dictate's full-screen button): a window of its own came back from that maximized, not
    // to its rect (the critic's I12). The tracker leaves a window of its own alone; _fullscreen gives it its rect.
    _holdTracker() {
        const tracker = Main.wm.workspaceTracker;
        const maximize = tracker?._maximizeInSingleWindowWorkspace;
        if (typeof maximize !== 'function')
            return;
        const own = Object.getOwnPropertyDescriptor(tracker, '_maximizeInSingleWindowWorkspace');
        tracker._maximizeInSingleWindowWorkspace = function (window) {
            if (window?.__vibeosFree)
                return undefined;
            return maximize.call(this, window);
        };
        this._unholdTracker = () => {
            if (own)
                Object.defineProperty(tracker, '_maximizeInSingleWindowWorkspace', own);
            else
                delete tracker._maximizeInSingleWindowWorkspace;
        };
    }

    // Made a window of its own with the on-screen keys up over it (from full screen, where they were slid over it or
    // left it as it was): fitted above them, as a window of its own is when they come up (the critic's I7: it came
    // back at its rect, under the keys, its field hidden). Once the shell has put it in its place.
    _keysSoon(win) {
        global.compositor.get_laters().add(Meta.LaterType.BEFORE_REDRAW, () => {
            const keyboard = Main.keyboard?._keyboard;
            if (win.__vibeosFree && !win.__vibeosKeys && !win.__vibeosGrabbed && keyboard?._keyboardVisible &&
                !Main.overview.visible && keyboard._kbFree?.window !== win &&
                (keyboard._focusWindow ?? global.display.focus_window) === win)
                keyboard._animateWindow?.(win, true);
            return GLib.SOURCE_REMOVE;
        });
    }

    _leave(win) {
        win.__vibeosFree = false;
        delete win.__vibeosKeys;
        delete win.__vibeosKeysMove;
        this._decor.get(win)?.destroy();
        this._decor.delete(win);
    }

    _forget(win) {
        if (this._inputWin === win)
            this._inputWin = null;
        this._unsettle(win);
        this._leave(win);
        win.disconnectObject(this);
        if (this._constraint)
            win.remove_external_constraint?.(this._constraint);
        delete win.__vibeosWatched;
    }

    _remember(win, rect = win.get_frame_rect()) {
        const area = this._area(win);
        (win.__vibeosRects ??= {})[G.orientation(area)] = rectOf(rect);
        win.__vibeosArea = area;
        this._memory.set(appId(win), rect, area);
    }

    // A move or a resize ended: a window put by mutter against a side (its edge tiling: the finger at the screen's
    // side) is a window of its own of that half's size; then its place is put right where mutter has no constraint
    // of ours, and kept
    _settle(win) {
        let keysMove = win?.__vibeosKeysMove;
        delete win?.__vibeosKeysMove;
        if (!win?.__vibeosFree)
            return;
        if (win.maximized_vertically && !win.maximized_horizontally) {
            // the half on the side the finger let it go (not the frame: the app has not drawn the tile yet), in the
            // area a window of its own has, straight from where it was (no size change effect: it is under the
            // finger)
            const area = this._area(win);
            const frame = win.get_frame_rect();
            const x = win.__vibeosFinger?.[0] ?? frame.x + frame.width / 2;
            const width = Math.floor(area.width / 2);
            const left = x < area.x + area.width / 2;
            const actor = win.get_compositor_private();
            if (actor)
                Main.wm.skipNextEffect(actor);
            win.unmaximize();
            win.move_resize_frame(true, left ? area.x : area.x + area.width - width, area.y, width, area.height);
            keysMove = null;
        }
        if (win.maximized_horizontally || win.maximized_vertically)
            return;
        // the last the grab asked for: the app may not have drawn it yet
        const frame = win.__vibeosWanted ?? rectOf(win.get_frame_rect());
        delete win.__vibeosWanted;
        if (keysMove) {
            // moved with the keys up: its own rect as far as it went, and fitted above the keys again from there (as
            // they went meanwhile: given its own rect)
            const own = G.constrain({...keysMove.rect, x: keysMove.rect.x + frame.x - keysMove.from.x,
                y: keysMove.rect.y + frame.y - keysMove.from.y}, this._area(win), dp(1));
            this._remember(win, own);
            const keyboard = Main.keyboard?._keyboard;
            if (keyboard?._keyboardVisible && keyboard._kbFree?.window === win && keyboard._kbFreeFit) {
                keyboard._kbFreeFit(win);
                return;
            }
            win.move_resize_frame(true, own.x, own.y, own.width, own.height);
            this._reach(win, own);
            return;
        }
        const rect = G.constrain(frame, this._area(win), dp(1));
        if (!same(rect, frame))
            win.move_resize_frame(true, rect.x, rect.y, rect.width, rect.height);
        this._remember(win, rect);
        // An app's own least size held the edge back while a layout of its for a bigger size was still up (Files on
        // its way down to the phone's): asked again once it has laid out for the new size, where the finger left it
        this._reach(win, rect);
    }

    // Asks for `rect` until the app has taken it, a few times SETTLE_MS apart: an app whose least size is its wider
    // layout's (Clock's rail, 623 dp; Files 520; Dictate 640) takes the least it can first, lays out again for that
    // size, and then takes the one asked for (as a finger's drag gets there, through the sizes between). One that
    // cannot (a size between two of its layouts) keeps what it took. `inside`: the window wholly in the work area for
    // the size the app took as well (a turn: W8), its place moved in as far as that needs.
    _reach(win, rect, inside = false) {
        this._unsettle(win);
        let tries = SETTLE_TRIES;
        // where to ask for it now: with `inside`, where the size the app has drawn (larger, while it is still to lay
        // out again) is wholly in the area too
        const target = frame => {
            if (!inside)
                return rect;
            const big = G.fit({...rect, width: Math.max(rect.width, frame.width),
                height: Math.max(rect.height, frame.height)}, this._area(win), dp(1));
            return {...rect, x: big.x, y: big.y};
        };
        // (fitted above the keys: the keyboard's)
        const settled = () => !win.__vibeosFree || win.is_maximized() || win.fullscreen || this._grab?.win === win ||
            !!win.__vibeosKeys;
        let frame = rectOf(win.get_frame_rect());
        let to = target(frame);
        // (the rect it is on its way to: its own, should the keys come up meanwhile, fitAboveKeys)
        win.__vibeosReach = to;
        if (!same(frame, to))
            win.move_resize_frame(true, to.x, to.y, to.width, to.height);
        win.__vibeosSettleId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, SETTLE_MS, () => {
            frame = rectOf(win.get_frame_rect());
            to = target(frame);
            if (settled() || same(frame, to) || --tries < 0) {
                win.__vibeosSettleId = 0;
                delete win.__vibeosReach;
                if (!settled() && !this._grab)
                    this._remember(win, frame);
                return GLib.SOURCE_REMOVE;
            }
            win.__vibeosReach = to;
            win.move_resize_frame(true, to.x, to.y, to.width, to.height);
            return GLib.SOURCE_CONTINUE;
        });
    }

    _unsettle(win) {
        unsettle(win);
    }

    // Leaving full screen proper (a video's) back to the window it was
    _fullscreen(win) {
        this._decor.get(win)?.sync();
        if (win.fullscreen || !win.__vibeosFree)
            return;
        const rect = win.__vibeosRects?.[G.orientation(this._area(win))];
        if (!rect)
            return;
        const laterId = global.compositor.get_laters().add(Meta.LaterType.BEFORE_REDRAW, () => {
            if (win.__vibeosFree && !win.fullscreen && !win.is_maximized())
                win.move_resize_frame(true, rect.x, rect.y, rect.width, rect.height);
            return GLib.SOURCE_REMOVE;
        });
        win.connectObject('unmanaged', () => global.compositor.get_laters().remove(laterId), this);
    }

    // The screen turned or its work area changed: each window where it was that way round before, else the same share
    // of the new work area
    _turned() {
        for (const win of this._decor.keys()) {
            const to = this._area(win), from = win.__vibeosArea ?? to;
            if (same(to, from))
                continue;
            const before = G.orientation(to) !== G.orientation(from) ? win.__vibeosRects?.[G.orientation(to)] : null;
            // (fitted above the keys: turned from its own rect; the keyboard fits it again as it comes up again)
            const frame = win.__vibeosKeys?.rect ?? rectOf(win.get_frame_rect());
            delete win.__vibeosKeys;
            const rect = G.moved(frame, from, to, dp(1), before ?? null);
            win.__vibeosArea = to;
            (win.__vibeosRects ??= {})[G.orientation(to)] = rect;
            this._reach(win, rect, true);
        }
    }

    // the decor in the stack with its window, and the pads off what is under it now: as the stack changes, a window
    // moves, changes size, comes, goes or is hidden
    _restackSoon() {
        if (this._restackId)
            return;
        this._restackId = global.compositor.get_laters().add(Meta.LaterType.BEFORE_REDRAW, () => {
            this._restackId = 0;
            for (const decor of this._decor.values()) {
                decor.restack();
                decor.sync();
            }
            return GLib.SOURCE_REMOVE;
        });
    }

    // The handle at (x, y), stage coordinates: {win, op}, or null where there is none (a system strip, a window over
    // it, no window of its own there)
    handleAt(x, y) {
        const monitor = Main.layoutManager.primaryMonitor;
        if (!monitor)
            return null;
        const u = dp(1);
        if (x < monitor.x + EDGE_DP * u || x >= monitor.x + monitor.width - EDGE_DP * u ||
            y >= monitor.y + monitor.height - BAR_DP * u)
            return null;
        const point = {x, y};
        const windows = global.display.sort_windows_by_stacking(global.display.list_all_windows()).reverse();
        for (const win of windows) {
            const actor = win.get_compositor_private();
            if (!actor?.visible || win.minimized || !win.showing_on_its_workspace())
                continue;
            if (this._isLauncher(win) || win.get_window_type() === Meta.WindowType.DESKTOP)
                return null;
            const frame = rectOf(win.get_frame_rect());
            // (outside the window, on another app's window under it: that window's, G.handlePads)
            if (win.__vibeosFree && !win.fullscreen) {
                const hit = G.handles(frame, u, handleFloor(win)).find(h => G.inside(h.rect, point));
                if (hit && (G.inside(frame, point) ||
                    !framesUnder(win, this._isLauncher).some(r => G.inside(r, point))))
                    return {win, op: hit.op};
            }
            if (G.inside(frame, point))
                return null;
        }
        return null;
    }

    // Mutter's move or resize ends as its finger lifts, the touch's end delivered to its grab only: a lift that a
    // grab of the shell's over it took (the screen locked by the power key mid-move, a system gesture claiming the
    // touch) left it waiting for that end, its grab back on top once the other went, every later touch its, the
    // apps' and the shell's touches gone (the critic's B1). Such a grab is ended as soon as it is on top again, the
    // way mutter has to end it from outside: Escape, which puts the window back where the move or resize began.
    _watchOrphan(grab) {
        this._unorphan();
        if (!grab.sprite)
            return;
        this._orphanId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, ORPHAN_MS, () => {
            if (this._grab !== grab) {
                this._orphanId = 0;
                return GLib.SOURCE_REMOVE;
            }
            // its finger lifted (no longer a touch point the stage has), or its pointer's buttons all up, and the
            // stage's grab mutter's again (clutter_stage_grab_input_only: "input only grab actor")
            const lifted = grab.sprite.get_role() === Clutter.SpriteRole.POINTER
                ? !(global.get_pointer()[2] & (Clutter.ModifierType.BUTTON1_MASK | Clutter.ModifierType.BUTTON2_MASK |
                    Clutter.ModifierType.BUTTON3_MASK))
                : !spriteNear(0, 0, grab.sprite);
            if (lifted && global.stage.get_grab_actor?.()?.get_name?.() === 'input only grab actor') {
                this._escapeKeys ??= global.stage.context.get_backend().get_default_seat()
                    .create_virtual_device(Clutter.InputDeviceType.KEYBOARD_DEVICE);
                const now = GLib.get_monotonic_time();
                this._escapeKeys.notify_keyval(now, Clutter.KEY_Escape, Clutter.KeyState.PRESSED);
                this._escapeKeys.notify_keyval(now + 1, Clutter.KEY_Escape, Clutter.KeyState.RELEASED);
            }
            return GLib.SOURCE_CONTINUE;
        });
    }

    _unorphan() {
        if (this._orphanId)
            GLib.source_remove(this._orphanId);
        this._orphanId = 0;
    }

    destroy() {
        setWindowMode(false);
        this._unholdTracker?.();
        this._unholdTracker = null;
        this._unorphan();
        this._handles.destroy();
        global.stage.disconnectObject(this);
        global.display.disconnectObject(this);
        Main.layoutManager.disconnectObject(this);
        Main.keyboard?.disconnectObject?.(this);
        for (const name of this._keys)
            Meta.keybindings_set_custom_handler(name, null);
        if (this._restackId)
            global.compositor.get_laters().remove(this._restackId);
        for (const win of [...this._decor.keys()])
            this._leave(win);
        for (const actor of global.get_window_actors()) {
            const win = actor.meta_window;
            if (win.__vibeosWatched)
                this._forget(win);
        }
        this._memory.save();
    }
}
