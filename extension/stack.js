// One window stack, as on Android: every app on the one workspace, maximized and held in place, the launcher under
// them all. The mobile shell gives each window a workspace of its own instead, and removes it the moment the window
// closes: with a window still on its list, so mutter aborts the shell (workspace.c assert_workspace_empty) whenever
// an app's last window goes. With dynamic workspaces off the shell keeps out of it, and one workspace is all there is.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Meta from 'gi://Meta';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';

import {FreeWindows} from './freewindows.js';
import {TABLET} from './units.js';

// the keys this changes, saved as the user had them (null: the default)
const KEYS = [
    ['org.gnome.mutter', 'dynamic-workspaces', 'b', false],
    ['org.gnome.desktop.wm.preferences', 'num-workspaces', 'i', 1],
];

// how long after a window is let go of (SingleStack._maximize) it is put in the middle again as its size changes
const CENTRE_US = 1500 * 1000;

// win in the middle of its parent, or of the work area (where it is bigger than its parent), within the work area
export function centre(win) {
    const area = win.get_work_area_current_monitor();
    const r = win.get_frame_rect();
    const parent = win.get_transient_for()?.get_frame_rect();
    const over = parent && parent.width >= r.width && parent.height >= r.height ? parent : area;
    const at = (from, size, own, start, room) =>
        Math.max(start, Math.min(from + Math.round((size - own) / 2), start + room - own));
    const x = at(over.x, over.width, r.width, area.x, area.width);
    const y = at(over.y, over.height, r.height, area.y, area.height);
    if (x !== r.x || y !== r.y)
        win.move_frame(true, x, y);
}

export class SingleStack {
    constructor(home) {
        this._home = home;
        this._saved = [];
        // dynamic workspaces off first: with them on, a window leaving its workspace is what removes it
        this._set(...KEYS[0]);
        // mutter's own prefs take the change from the same signal as the shell's tracker, in no set order: once
        // both have it, the stack is put together
        this._idleId = GLib.idle_add(GLib.PRIORITY_DEFAULT, () => {
            this._idleId = 0;
            this._gather();
            return GLib.SOURCE_REMOVE;
        });
        // a tablet's apps can be windows of their own, from their header (freewindows.js); a phone's are full screen
        this._free = TABLET ? new FreeWindows(win => this._home.isLauncher(win)) : null;
        // and a window of its own let go with the finger at a side of the screen is that half of it (mutter's edge
        // tiling, which mobile mutter has off: FreeWindows._settle makes the half a window of its own), or full screen
        // with the finger up in the status bar (the owner, 12-17: half-screen snapping at the sides stays on)
        if (TABLET)
            this._set('org.gnome.mutter', 'edge-tiling', 'b', true);
        global.display.connectObject('window-created', (_d, win) => this._hold(win), this);
    }

    _set(schema, key, type, value) {
        const settings = new Gio.Settings({schema_id: schema});
        this._saved.push({settings, key, user: settings.get_user_value(key)});
        settings.set_value(key, new GLib.Variant(type, value));
    }

    // every window to the first workspace, then the others go: mutter has nothing left to relocate
    _gather() {
        Main.wm.workspaceTracker?._redoLayout?.();
        const first = global.workspace_manager.get_workspace_by_index(0);
        for (const actor of global.get_window_actors()) {
            const win = actor.meta_window;
            if (!win.on_all_workspaces && !win.get_transient_for() && win.get_workspace() !== first)
                win.change_workspace(first);
        }
        if (!first.active)
            first.activate(global.display.get_current_time_roundtrip());
        this._set(...KEYS[1]);
        for (const actor of global.get_window_actors())
            this._hold(actor.meta_window);
    }

    // full screen and fixed: no dragging an app off its place by its header bar. The mobile shell's tracker
    // maximizes a window once, as it comes; on a phone's screen no app's window is smaller than that anyway. A
    // tablet's screen is bigger than many an app's window wants to be, and one that let go of its maximized state
    // stayed a window in the middle of the screen (Console, 11-19): there it is held maximized as on a stock shell,
    // unless the user made it a window of its own (FreeWindows), which mutter lets be moved and resized there.
    _hold(win) {
        if (this._home.isLauncher(win) || win.is_override_redirect())
            return;
        const tracker = Main.wm.workspaceTracker;
        if (tracker?._maximizeInSingleWindowWorkspace)
            tracker._maximizeInSingleWindowWorkspace(win);
        if (TABLET || !tracker?._maximizeInSingleWindowWorkspace)
            this._maximize(win);
        if (win.get_window_type() !== Meta.WindowType.NORMAL || win.get_transient_for())
            return;
        if (this._free)
            this._free.watch(win);
        else
            win.set_can_grab?.(false);
    }

    // An app's own window, which is held full screen: not a dialog, nor a window over another (its parent), nor one that
    // cannot be resized
    _held(win) {
        return win.get_window_type() === Meta.WindowType.NORMAL && !win.get_transient_for() && win.resizeable;
    }

    // A stock shell maximizes nothing by itself (the mobile shell's tracker above does): an app's window is maximized
    // as it comes, and again whenever it lets go (a double click on its header bar)
    _maximize(win) {
        if (!this._held(win))
            return;
        // Not while the keyboard has it, for an app that is fitted above the keys (keyboardFits): with the keyboard up,
        // the shell unmaximizes the focused window and fits it from the top down to the keys (keyboard.js
        // _animateWindow, which marks it __keyboardMoved), and maximizes it again as the keyboard goes. Held maximized
        // through that, the window stayed under the keys, and so did the dialog centred in it: Settings' "Add a
        // printer" and Wi-Fi password fields typed blind (owner, 11-21).
        // Nor a window of its own on a tablet: the user's (FreeWindows.takes), out of the keyboard's fit too
        const maximize = () => {
            if (this._held(win) && !win.is_maximized() && !win.fullscreen && win.can_maximize() &&
                !this._free?.takes(win) && !win.__keyboardMoved)
                win.maximize();
        };
        maximize();
        // not from inside mutter's own change of the state: once it is done
        let laterId = 0;
        const again = () => {
            if (!laterId) {
                laterId = global.compositor.get_laters().add(Meta.LaterType.BEFORE_REDRAW, () => {
                    laterId = 0;
                    maximize();
                    return GLib.SOURCE_REMOVE;
                });
            }
        };
        // A Wayland client says what its window is (a dialog: xdg-dialog's or GTK's modal; its parent; its size hints,
        // a fixed size) with its first requests, after mutter made the window, which was maximized here then (and by
        // the mobile shell's tracker, which takes it for an app's window as well till then). One that turns out a
        // dialog, a window over another or one of a fixed size is let go of: the size of its own, in the middle of its
        // parent or of the screen's work area, as mutter places such a window (a dialog bigger than the screen the
        // tracker maximizes where it does not fit, as it does every dialog). Zenity's dialogs were full screen with no
        // ×, IBus's fixed size windows held in the top left corner (a tablet, 12-19).
        // (unmaximized before mutter placed it, as it first shows, when its maximize waits for that: it is not done)
        let centreUntil = 0;
        const letGo = () => {
            if (this._held(win))
                return;
            win.unmaximize();
            centreUntil = GLib.get_monotonic_time() + CENTRE_US;
            centre(win);
        };
        // (the size the client takes once it is let go of comes later)
        const resized = () => {
            if (GLib.get_monotonic_time() < centreUntil && !this._held(win))
                centre(win);
        };
        // (and one that is an app's window again, full screen)
        const changed = () => (this._held(win) ? again() : letGo());
        win.connectObject('notify::maximized-horizontally', again, 'notify::maximized-vertically', again,
            'notify::window-type', changed, 'notify::transient-for', changed, 'notify::resizeable', changed,
            'size-changed', resized,
            'unmanaged', () => {
                if (laterId)
                    global.compositor.get_laters().remove(laterId);
                laterId = 0;
                win.disconnectObject(this);
            }, this);
    }

    destroy() {
        if (this._idleId)
            GLib.source_remove(this._idleId);
        global.display.disconnectObject(this);
        this._free?.destroy();
        this._free = null;
        for (const {settings, key, user} of this._saved) {
            if (user)
                settings.set_value(key, user);
            else
                settings.reset(key);
        }
        for (const actor of global.get_window_actors()) {
            actor.meta_window.disconnectObject(this);
            actor.meta_window.set_can_grab?.(true);
        }
    }
}
