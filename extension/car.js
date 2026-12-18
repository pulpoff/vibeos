// The car's screen in the shell (apps/car). While Car projects to a car, the car's screen is a monitor of the
// shell's: a virtual one, made by Car through mutter's screen cast (its connector is vibeos.Car's Monitor). On it:
//
//  - the car's home (vibeos-car-home, app id vibeos.CarHome): that monitor's desktop, fullscreen, under every window,
//    on every workspace;
//  - the rail's strip, down the home's left side (vibeos.Car's RailWidth), kept free: a strut there, so that an app
//    maximized on the car's monitor takes the rest and the rail stays to be touched;
//  - the apps the home opens (vibeos.CarShell's Open: Navi, a player), maximized right of the rail. Home puts them
//    out of the way (minimized) for the home's own pages.
//
// The car's monitor is no TV: tvhome.js's launcher does not start on it (screens.js, externalMonitor). When it goes,
// the apps on it come back to the phone's screen, maximized there (mutter alone would leave a maximized window where
// it was, off the phone's screen). Works on the phone's shell and on a desk's (GNOME 48, for the desk test: tools in
// RESEARCH.md 10).
//
// Most phones never run Car: till Car's service (vibeos.Car.Link) is on the session bus, the shell only watches for its
// name. No name of its own, no signals, no handlers on windows or monitors, no timers; all of it comes with Car's
// service and goes with it (tests/car-idle.sh).
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Meta from 'gi://Meta';
import Shell from 'gi://Shell';
import St from 'gi://St';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';

const CAR_NAME = 'vibeos.Car.Link';
const CAR_PATH = '/vibeos/Car';
const CAR_IFACE = 'vibeos.Car';
const HOME_APP_ID = 'vibeos.CarHome';
// an app opened for the car: its first window within this long goes to the car's monitor
const OPEN_WAIT_US = 20 * 1000000;

const IFACE = `<node>
  <interface name="vibeos.CarShell">
    <method name="Open"><arg type="s" name="desktop_id" direction="in"/></method>
    <method name="Home"/>
  </interface>
</node>`;

let carConnector = null;
let carRunning = false;

// the car's monitor's connector while there is one (screens.js: no TV launcher on it)
export function carMonitorConnector() {
    return carConnector;
}

// Car's service is on the bus: a virtual monitor may be the car's, made before Car can say it is its (screens.js: no
// TV launcher on one then). With no Car running, a virtual monitor is a display as any other
export function carServiceRunning() {
    return carRunning;
}

function appIdOf(win) {
    return win.get_gtk_application_id?.() || win.get_wm_class() || '';
}

// the phone's mutter (51) has is_maximized and a maximize and unmaximize of both ways; a desk's 48 has the flags still
function isMaximized(win) {
    return win.is_maximized ? win.is_maximized() : win.get_maximized() === Meta.MaximizeFlags.BOTH;
}

function maximize(win) {
    if (win.is_maximized)
        win.maximize();
    else
        win.maximize(Meta.MaximizeFlags.BOTH);
}

function unmaximize(win) {
    if (win.is_maximized)
        win.unmaximize();
    else
        win.unmaximize(Meta.MaximizeFlags.BOTH);
}

export class CarScreen {
    constructor() {
        this._connector = '';
        this._railWidth = 0;
        this._index = -1;
        this._strut = null;
        this._home = null;
        this._opening = null;           // {app, id, since}: an app opened for the car, its window still to come
        this._placeLater = 0;
        this._above = new Set();        // a desk's: the apps kept above the home
        this._onCar = new Set();        // the apps sent to the car's monitor, to come back when it goes
        this._returning = new Set();    // those brought back, placed again as the monitors change (_backToPhone)
        this._returnId = 0;
        this._up = false;               // Car's service is on the bus, and the rest below with it
        this._impl = null;
        this._nameId = 0;
        this._signalId = 0;
        this._monitorsWatched = false;

        // nothing else till Car's service is there (it is not started for this: no auto-start)
        this._watchId = Gio.bus_watch_name(Gio.BusType.SESSION, CAR_NAME, Gio.BusNameWatcherFlags.NONE,
            () => this._carUp(), () => this._carDown());
    }

    // ---- Car's service: on the bus, and gone

    _carUp() {
        carRunning = true;
        if (this._up)
            return;
        this._up = true;
        this._impl = Gio.DBusExportedObject.wrapJSObject(IFACE, this);
        this._impl.export(Gio.DBus.session, '/vibeos/CarShell');
        this._nameId = Gio.bus_own_name(Gio.BusType.SESSION, 'vibeos.CarShell', Gio.BusNameOwnerFlags.NONE,
            null, null, null);
        this._signalId = Gio.DBus.session.signal_subscribe(CAR_NAME, 'org.freedesktop.DBus.Properties',
            'PropertiesChanged', CAR_PATH, null, Gio.DBusSignalFlags.NONE,
            (_c, _s, _p, _i, _n, params) => {
                const [iface, changed] = params.deepUnpack();
                if (iface === CAR_IFACE)
                    this._take(changed);
            });
        global.display.connectObject('window-created', (_d, win) => this._windowCreated(win), this);
        this._watchMonitors(true);
        this._readCar();
    }

    // At the shell's start with no Car this is all there is. Car gone: its apps come back to the phone (_backToPhone,
    // which wants the monitors a while longer), and the rest goes
    _carDown() {
        carRunning = false;
        if (!this._up)
            return;
        this._up = false;
        this._take({Monitor: new GLib.Variant('s', ''), RailWidth: new GLib.Variant('i', 0)});
        this._opening = null;
        this._letGo();
        if (!this._returnId)
            this._watchMonitors(false);
    }

    _letGo() {
        if (this._signalId)
            Gio.DBus.session.signal_unsubscribe(this._signalId);
        this._signalId = 0;
        if (this._nameId)
            Gio.bus_unown_name(this._nameId);
        this._nameId = 0;
        this._impl?.unexport();
        this._impl = null;
        global.display.disconnectObject(this);
    }

    _watchMonitors(on) {
        if (on === this._monitorsWatched)
            return;
        this._monitorsWatched = on;
        if (on)
            Main.layoutManager.connectObject('monitors-changed', () => this._sync(), this);
        else
            Main.layoutManager.disconnectObject(this);
    }

    // ---- vibeos.Car

    _readCar() {
        Gio.DBus.session.call(CAR_NAME, CAR_PATH, 'org.freedesktop.DBus.Properties', 'GetAll',
            new GLib.Variant('(s)', [CAR_IFACE]), new GLib.VariantType('(a{sv})'), Gio.DBusCallFlags.NONE, -1,
            null, (bus, res) => {
                try {
                    const [props] = bus.call_finish(res).deepUnpack();
                    this._take(props);
                } catch (e) {
                    logError(e, 'vibeos: car: its state');
                }
            });
    }

    _take(props) {
        if (props.Monitor)
            this._connector = props.Monitor.deepUnpack();
        if (props.RailWidth)
            this._railWidth = props.RailWidth.deepUnpack();
        this._sync();
    }

    // ---- the car's monitor

    _sync() {
        const monitors = global.backend.get_monitor_manager();
        const index = this._connector ? monitors.get_monitor_for_connector(this._connector) : -1;
        if (index !== this._index)
            console.log(`vibeos: car: monitor ${this._connector || 'none'} (${index})`);
        this._index = index;
        carConnector = index >= 0 ? this._connector : null;
        if (index < 0) {
            this._dropStrut();
            this._dropAbove();
            this._backToPhone();
            return;
        }
        this._returning.clear();
        this._placeStrut();
        if (this._home)
            this._place(this._home);
        else
            this._findHome();
    }

    _placeStrut() {
        const width = this._railWidth;
        if (width <= 0) {
            this._dropStrut();
            return;
        }
        const g = global.display.get_monitor_geometry(this._index);
        if (!this._strut) {
            // nothing to see and nothing to touch: the home's rail is under it
            this._strut = new St.Widget({reactive: false, opacity: 0, name: 'vibeosCarRail'});
            Main.layoutManager.addChrome(this._strut, {affectsStruts: true, affectsInputRegion: false,
                trackFullscreen: false});
        }
        this._strut.set_position(g.x, g.y);
        this._strut.set_size(width, g.height);
    }

    _dropAbove() {
        for (const win of this._above)
            win.unmake_above();
        this._above.clear();
    }

    // the car went: its apps to the phone's screen, maximized there as the phone's apps are. Car keeps the car's
    // monitor a moment after it says so, for this: moved while it is there, mutter has none of them to put back
    // where they were on it as it goes. One mutter did put back is placed again as the monitors change, for a while
    _backToPhone() {
        const primary = Main.layoutManager.primaryIndex;
        for (const win of this._onCar) {
            this._returning.add(win);
            if (win.get_monitor() !== primary) {
                win.move_to_monitor(primary);
                console.log(`vibeos: car: ${appIdOf(win)} back on the phone`);
            }
        }
        this._onCar.clear();
        for (const win of this._returning) {
            const r = win.get_frame_rect();
            const area = global.display.get_monitor_geometry(primary);
            if (r.x >= area.x + area.width || r.y >= area.y + area.height || r.x + r.width <= area.x ||
                r.y + r.height <= area.y) {
                // off the phone's screen, where the car's monitor was
                console.log(`vibeos: car: ${appIdOf(win)} placed on the phone again (${r.width}x${r.height}+${r.x}+${r.y})`);
                if (isMaximized(win))
                    unmaximize(win);
                win.move_frame(true, area.x, area.y);
                if (win.can_maximize())
                    maximize(win);
            }
        }
        if (!this._returning.size || this._returnId)
            return;
        this._returnId = GLib.timeout_add_seconds(GLib.PRIORITY_DEFAULT, 5, () => {
            this._returnId = 0;
            this._returning.clear();
            if (!this._up)
                this._watchMonitors(false);
            return GLib.SOURCE_REMOVE;
        });
    }

    _dropStrut() {
        if (!this._strut)
            return;
        Main.layoutManager.removeChrome(this._strut);
        this._strut.destroy();
        this._strut = null;
    }

    // ---- the home: the car's monitor's desktop

    _findHome() {
        for (const actor of global.get_window_actors()) {
            const win = actor.get_meta_window();
            if (appIdOf(win) === HOME_APP_ID) {
                this._takeHome(win);
                return;
            }
        }
    }

    _takeHome(win) {
        console.log(`vibeos: car: the home's window (monitor ${win.get_monitor()}, the car's ${this._index})`);
        this._home = win;
        // under every window: the phone's shell gives it the desktop type. A desk's (mutter 48 has no set_type)
        // lowers it, and keeps the apps it opens above it (_toCar): lowering it again as a touch raises it would
        // cancel that touch
        if (win.set_type)
            win.set_type(Meta.WindowType.DESKTOP);
        win.stick();
        win.connectObject('unmanaged', () => {
            if (this._home === win)
                this._home = null;
        }, 'shown', () => this._place(win), 'notify::fullscreen', () => {
            if (!win.is_fullscreen())
                this._place(win);
        }, this);
        this._place(win);
    }

    // fullscreen on the car's monitor, once mutter is done with what it is doing to the window
    _place(win) {
        if (this._placeLater || this._index < 0)
            return;
        this._placeLater = global.compositor.get_laters().add(Meta.LaterType.BEFORE_REDRAW, () => {
            this._placeLater = 0;
            if (win !== this._home || this._index < 0)
                return GLib.SOURCE_REMOVE;
            if (win.get_monitor() !== this._index)
                win.move_to_monitor(this._index);
            if (!win.is_fullscreen())
                win.make_fullscreen();
            // a desk's: lowered once it is placed and stacked (_takeHome)
            if (!win.set_type)
                win.lower();
            const r = win.get_frame_rect();
            console.log(`vibeos: car: the home placed: ${r.width}x${r.height}+${r.x}+${r.y} on ${win.get_monitor()}`);
            return GLib.SOURCE_REMOVE;
        });
    }

    // ---- the apps on the car's monitor

    _toCar(win) {
        if (this._index < 0)
            return;
        if (win.minimized)
            win.unminimize();
        if (win.is_fullscreen())
            win.unmake_fullscreen();
        if (win.get_monitor() !== this._index)
            win.move_to_monitor(this._index);
        if (!isMaximized(win) && win.can_maximize())
            maximize(win);
        if (!this._onCar.has(win)) {
            this._onCar.add(win);
            win.disconnectObject(this);
            win.connectObject('unmanaged', () => {
                this._onCar.delete(win);
                this._above.delete(win);
                this._returning.delete(win);
            }, this);
        }
        // a desk's shell: over the home, which is a normal window there (_takeHome); once it is shown and stacked
        if (!Meta.Window.prototype.set_type && !win.is_above() && win.get_compositor_private()?.visible) {
            win.make_above();
            this._above.add(win);
        }
    }

    // A Wayland window is made before it says its app id: the decision waits for the id, or for the window to show
    _windowCreated(win) {
        if (appIdOf(win)) {
            this._windowKnown(win);
            return;
        }
        const ids = [];
        const known = () => {
            if (!ids.length || (!appIdOf(win) && !win.get_compositor_private()?.visible && ids.length))
                return;
            ids.splice(0).forEach(id => win.disconnect(id));
            this._windowKnown(win);
        };
        ids.push(win.connect('notify::wm-class', known), win.connect('notify::gtk-application-id', known),
            win.connect('shown', () => {
                if (!ids.length)
                    return;
                ids.splice(0).forEach(id => win.disconnect(id));
                this._windowKnown(win);
            }));
    }

    _windowKnown(win) {
        if (appIdOf(win) === HOME_APP_ID) {
            if (this._home !== win)
                this._takeHome(win);
            return;
        }
        const opening = this._opening;
        if (!opening || win.get_window_type() !== Meta.WindowType.NORMAL)
            return;
        if (GLib.get_monotonic_time() - opening.since > OPEN_WAIT_US) {
            this._opening = null;
            return;
        }
        // the app's id as the window says it, else the window tracker's
        if (appIdOf(win) !== opening.id &&
            Shell.WindowTracker.get_default().get_window_app(win) !== opening.app)
            return;
        this._opening = null;
        this._toCar(win);
        // mutter places a new window as it first shows: on the car's monitor again if it went elsewhere
        const shownId = win.connect('shown', () => {
            win.disconnect(shownId);
            this._toCar(win);
        });
    }

    Open(desktopId) {
        const app = Shell.AppSystem.get_default().lookup_app(desktopId);
        if (!app)
            throw new Error(`no app ${desktopId}`);
        const windows = app.get_windows().filter(w => w.get_window_type() === Meta.WindowType.NORMAL);
        if (windows.length) {
            this._toCar(windows[0]);
            Main.activateWindow(windows[0]);
            return;
        }
        this._opening = {app, id: desktopId.replace(/\.desktop$/, ''), since: GLib.get_monotonic_time()};
        // an app with a car's layout (X-Vibeos-Car, a D-Bus activatable one: Navi) is asked for it, "app.car"
        const info = app.get_app_info();
        if (info?.get_boolean('X-Vibeos-Car') && info.get_boolean('DBusActivatable')) {
            const name = desktopId.replace(/\.desktop$/, '');
            const platform = {'desktop-startup-id': new GLib.Variant('s', '')};
            Gio.DBus.session.call(name, `/${name.replace(/\./g, '/')}`, 'org.freedesktop.Application',
                'ActivateAction', new GLib.Variant('(sava{sv})', ['car', [], platform]), null,
                Gio.DBusCallFlags.NONE, -1, null, (bus, res) => {
                    try {
                        bus.call_finish(res);
                    } catch (e) {
                        logError(e, `vibeos: car: ${desktopId} for the car`);
                        app.activate();
                    }
                });
            return;
        }
        app.activate();
    }

    Home() {
        if (this._index < 0)
            return;
        for (const actor of global.get_window_actors()) {
            const win = actor.get_meta_window();
            if (win !== this._home && win.get_monitor() === this._index &&
                win.get_window_type() === Meta.WindowType.NORMAL && !win.minimized && win.can_minimize())
                win.minimize();
        }
        if (this._home)
            Main.activateWindow(this._home);
    }

    destroy() {
        if (this._placeLater)
            global.compositor.get_laters().remove(this._placeLater);
        this._dropStrut();
        this._dropAbove();
        if (this._returnId)
            GLib.source_remove(this._returnId);
        for (const win of [...this._onCar, ...this._returning])
            win.disconnectObject(this);
        this._onCar.clear();
        this._returning.clear();
        this._home?.disconnectObject(this);
        this._home = null;
        carConnector = null;
        carRunning = false;
        Gio.bus_unwatch_name(this._watchId);
        this._watchId = 0;
        this._up = false;
        this._letGo();
        this._watchMonitors(false);
    }
}
