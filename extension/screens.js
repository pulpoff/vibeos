// The phone's own screen and a display plugged into it (a TV, a monitor): which is which, and what is in front on the
// phone's. A gesture on the phone's screen (back, home, recents, the swipe up) is the phone's: it acts on the phone's
// windows only, never on a window on the TV, even while the keyboard's focus is there (a click on the TV) (owner via
// main, 12-04).
import Meta from 'gi://Meta';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';

import {carMonitorConnector, carServiceRunning} from './car.js';

// The phone's own screen: its built-in panel, or (no built-in one on: a desk's virtual monitors) the primary monitor
export function panelIndex() {
    const monitors = global.backend.get_monitor_manager();
    for (const monitor of monitors.get_monitors()) {
        if (!monitor.is_builtin())
            continue;
        const index = monitors.get_monitor_for_connector(monitor.get_connector());
        if (index >= 0)
            return index;
    }
    return Main.layoutManager.primaryIndex;
}

// The display plugged in: the first monitor that is not the panel and shows a screen of its own (a mirrored one is the
// panel's logical monitor; one turned off has none), as {index, connector}, or null
export function externalMonitor() {
    const monitors = global.backend.get_monitor_manager();
    const panel = panelIndex();
    for (const monitor of monitors.get_monitors()) {
        // a car's screen is Car's (car.js), not a TV; nor, while Car's service runs, is any virtual monitor (Car's is
        // one, made before Car can say it is its). With no Car a virtual monitor is a display as before (a desk's
        // second one is the TV of tests/lock-fail-closed.sh's tv case)
        if (monitor.is_builtin() || (carServiceRunning() && monitor.is_virtual?.()) ||
            monitor.get_connector() === carMonitorConnector())
            continue;
        const index = monitors.get_monitor_for_connector(monitor.get_connector());
        if (index >= 0 && index !== panel)
            return {index, connector: monitor.get_connector()};
    }
    return null;
}

// one screen only (no display plugged in, or one mirrored): every window is the phone's, as it was before there were
// two, a window not placed yet too
function phoneOnly() {
    return global.display.get_n_monitors() <= 1;
}

// what a window in front on the phone's screen can be: an app's, its dialog, the launcher (the desktop)
const FRONT_TYPES = [Meta.WindowType.NORMAL, Meta.WindowType.DIALOG, Meta.WindowType.MODAL_DIALOG,
    Meta.WindowType.DESKTOP];

// What the phone's gestures act on: the focused window when it is on the phone's screen; with the focus on another
// display, the topmost window on the phone's (its launcher when nothing is over it). null: no focus at all. With no
// display plugged in, this is the focused window.
export function phoneFront() {
    const focus = global.display.focus_window;
    if (phoneOnly())
        return focus;
    const panel = panelIndex();
    if (!focus || focus.get_monitor() === panel)
        return focus;
    const workspace = global.workspace_manager.get_active_workspace();
    const stack = global.display.sort_windows_by_stacking(workspace.list_windows());
    for (let i = stack.length - 1; i >= 0; i--) {
        const w = stack[i];
        if (!w.minimized && !w.is_hidden() && w.get_monitor() === panel && FRONT_TYPES.includes(w.get_window_type()))
            return w;
    }
    return null;
}

// whether a window is on the phone's own screen
export function onPhone(win) {
    return phoneOnly() || win.get_monitor() === panelIndex();
}

// The keyboard's focus back on the phone's screen, before a key the phone's navigation types (back's Escape) goes to
// the focused window
export function focusPhone() {
    const focus = global.display.focus_window;
    if (!focus || onPhone(focus))
        return;
    phoneFront()?.focus(global.get_current_time());
}
