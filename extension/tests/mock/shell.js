// What power-keys.js's modules take from GNOME Shell, as little as they use of it: none of it draws or grabs
// anything. The test sets `apps` (desktop id -> app) and `focusApp` (the app in front), and reads `launched`.
export const state = {apps: new Map(), launched: [], focusApp: null};

export const Clutter = {
    Actor: class {
        constructor(props) {
            Object.assign(this, props);
        }

        show() {}

        hide() {}

        destroy() {}
    },
    get_current_event: () => null,
    EventFlags: {FLAG_REPEATED: 1},
};

// as much of the key bindings as power.js's modules use
export const Meta = {
    KeyBindingFlags: {NONE: 0, TRIGGER_RELEASE: 1 << 7},
    KeyBindingAction: {NONE: 0},
    external_binding_name_for_action: action => `external-grab-${action}`,
};

export const Shell = {
    ActionMode: {NORMAL: 1, ALL: ~0},
    AppSystem: {get_default: () => ({lookup_app: id => state.apps.get(id) ?? null})},
    WindowTracker: {get_default: () => ({get focus_app() {
        return state.focusApp;
    }})},
    Screenshot: class {},
};

export const St = {
    Widget: class {},
    Settings: {get: () => ({enable_animations: false})},
};

export const Main = {
    wm: {_allowedKeybindings: {}},
    layoutManager: {
        primaryMonitor: {x: 0, y: 0, width: 1080, height: 2280},
        uiGroup: {add_child() {}, set_child_above_sibling() {}},
    },
};
