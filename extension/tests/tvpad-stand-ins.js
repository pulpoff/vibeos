// What tvpad.js takes from GNOME Shell and mutter, as little as tests/tvpad.js drives of it: the seat's virtual devices
// (each records what it was told and whether it was disposed), the layout manager's monitors-changed, the pointer and
// the monitors' geometry. The phone's screen is monitor 0 (1080x2280), the TV monitor 1 (1680x1080 to its right),
// there only while `state.tv` says so.
export const state = {
    devices: [],
    tv: null,                   // what screens.js externalMonitor() returns: null, or {index, connector}
    pointerAt: [0, 0],
    monitorsChanged: new Map(), // owner -> handler
    emitMonitorsChanged() {
        for (const handler of [...this.monitorsChanged.values()])
            handler();
    },
};

class VirtualDevice {
    constructor(type) {
        this.type = type;
        this.events = [];
        this.disposed = false;
    }

    notify_absolute_motion(time, x, y) {
        this.events.push(['motion', x, y]);
    }

    notify_button(time, button, buttonState) {
        this.events.push(['button', button, buttonState]);
    }

    notify_discrete_scroll(time, direction) {
        this.events.push(['scroll', direction]);
    }

    notify_keyval(time, keyval, keyState) {
        this.events.push(['key', keyval, keyState]);
    }

    run_dispose() {
        this.disposed = true;
    }
}

export const Clutter = {
    InputDeviceType: {POINTER_DEVICE: 'pointer', KEYBOARD_DEVICE: 'keyboard'},
    ButtonState: {RELEASED: 0, PRESSED: 1},
    KeyState: {RELEASED: 0, PRESSED: 1},
    BUTTON_PRIMARY: 1,
    ScrollDirection: {UP: 'up', DOWN: 'down', LEFT: 'left', RIGHT: 'right'},
    ScrollSource: {WHEEL: 'wheel'},
};

export const Meta = {
    WindowType: {NORMAL: 0, DIALOG: 1, MODAL_DIALOG: 2, DESKTOP: 3},
    TabList: {NORMAL: 0},
};

export const Shell = {};
export const St = {};

export const layoutManager = {
    connectObject(signal, handler, owner) {
        if (signal === 'monitors-changed')
            state.monitorsChanged.set(owner, handler);
    },
    disconnectObject(owner) {
        state.monitorsChanged.delete(owner);
    },
};

const seat = {
    create_virtual_device(type) {
        const device = new VirtualDevice(type);
        state.devices.push(device);
        return device;
    },
};

globalThis.global = {
    stage: {context: {get_backend: () => ({get_default_seat: () => seat})}},
    get_pointer: () => [...state.pointerAt, 0],
    display: {
        focus_window: null,
        get_monitor_geometry: index => index === 1
            ? {x: 1080, y: 0, width: 1680, height: 1080} : {x: 0, y: 0, width: 1080, height: 2280},
    },
};
