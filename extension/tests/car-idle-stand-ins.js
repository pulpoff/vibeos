// GNOME Shell's and mutter's parts car.js and screens.js use, for tests/car-idle.js: the phone's panel (DSI-1) and a
// virtual monitor (Meta-1), signals that record who is connected, and no windows.
export const state = {
    monitors: [
        {connector: 'DSI-1', builtin: true, virtual: false},
        {connector: 'Meta-1', builtin: false, virtual: true},
    ],
};

// connectObject (signal, handler, ..., owner) as GNOME Shell adds it to every GObject, and its disconnectObject
function signals() {
    const handlers = [];
    return {
        handlers,
        connectObject(...args) {
            const owner = args.pop();
            for (let i = 0; i < args.length; i += 2)
                handlers.push({signal: args[i], fn: args[i + 1], owner});
        },
        disconnectObject(owner) {
            for (let i = handlers.length - 1; i >= 0; i--) {
                if (handlers[i].owner === owner)
                    handlers.splice(i, 1);
            }
        },
        emit(signal, ...rest) {
            for (const h of [...handlers]) {
                if (h.signal === signal)
                    h.fn(this, ...rest);
            }
        },
    };
}

const monitor = m => ({
    is_builtin: () => m.builtin,
    is_virtual: () => m.virtual,
    get_connector: () => m.connector,
});

const monitorManager = {
    get_monitors: () => state.monitors.map(monitor),
    get_monitor_for_connector: c => state.monitors.findIndex(m => m.connector === c),
};

export const display = Object.assign(signals(), {
    get_monitor_geometry: () => ({x: 0, y: 0, width: 800, height: 480}),
    get_n_monitors: () => state.monitors.length,
});

export const layoutManager = Object.assign(signals(), {
    primaryIndex: 0,
    addChrome() {},
    removeChrome() {},
});

globalThis.global = {
    display,
    backend: {get_monitor_manager: () => monitorManager},
    get_window_actors: () => [],
    compositor: {get_laters: () => ({add: () => 1, remove() {}})},
};

export const Meta = {
    WindowType: {NORMAL: 0, DESKTOP: 1, DIALOG: 2, MODAL_DIALOG: 3},
    MaximizeFlags: {BOTH: 3},
    LaterType: {BEFORE_REDRAW: 0},
    Window: {prototype: {}},
};

export const Shell = {
    AppSystem: {get_default: () => ({lookup_app: () => null})},
    WindowTracker: {get_default: () => ({get_window_app: () => null})},
};

export const St = {
    Widget: class {
        set_position() {}
        set_size() {}
        destroy() {}
    },
};
