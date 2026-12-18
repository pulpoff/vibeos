// Car's part of the shell (car.js) with no car, against stand-ins of the shell and a stand-in of Car's service on a
// bus of the test's own (car-idle.sh). Every phone has it, and most never run Car: till Car's service is on the bus the
// shell only watches for its name.
//
//   start     no Car: no name of the shell's (vibeos.CarShell), no signal subscribed, no D-Bus call, no timer, nothing
//             connected to windows or monitors; a virtual monitor is a display as any other (screens.js).
//   car up    Car's service on the bus: vibeos.CarShell, the windows and monitors watched, Car's state read once;
//             a virtual monitor is no TV now (it may be the car's), the car's monitor named by Car neither.
//   car down  Car's service gone (no car's windows to bring back): all of it gone again, no timer left, a virtual
//             monitor a display again.
//   destroy   Car's service back, then the extension disabled: everything let go.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import System from 'system';

import {display, layoutManager} from './stand-ins.js';
import * as Car from './car.js';
import {externalMonitor} from './screens.js';

let failures = 0;
function check(what, ok) {
    print(`${ok ? 'ok' : 'FAIL'}  ${what}`);
    if (!ok)
        failures++;
}

// what car.js does on the bus and with GLib's timers, counted
const timeoutAdd = GLib.timeout_add;
const counts = {timers: 0, owned: 0, subscribed: 0, calls: 0};
for (const f of ['timeout_add', 'timeout_add_seconds', 'idle_add']) {
    const real = GLib[f];
    GLib[f] = (...args) => {
        counts.timers++;
        return real(...args);
    };
}
const ownName = Gio.bus_own_name;
Gio.bus_own_name = (...args) => {
    counts.owned++;
    return ownName(...args);
};
const session = Gio.DBus.session;
const subscribe = session.signal_subscribe.bind(session);
session.signal_subscribe = (...args) => {
    counts.subscribed++;
    return subscribe(...args);
};
const call = session.call.bind(session);
session.call = (...args) => {
    counts.calls++;
    return call(...args);
};

function waitFor(what, cond) {
    const ctx = GLib.MainContext.default();
    let late = false;
    const id = timeoutAdd(GLib.PRIORITY_DEFAULT, 10000, () => {
        late = true;
        return GLib.SOURCE_REMOVE;
    });
    while (!cond() && !late)
        ctx.iteration(true);
    if (!late)
        GLib.source_remove(id);
    if (late)
        print(`(waited 10 s for ${what})`);
}

// a moment for anything queued to happen (a name lost, a signal)
function settle() {
    let done = false;
    timeoutAdd(GLib.PRIORITY_DEFAULT, 300, () => {
        done = true;
        return GLib.SOURCE_REMOVE;
    });
    const ctx = GLib.MainContext.default();
    while (!done)
        ctx.iteration(true);
}

function hasOwner(name) {
    const [owned] = session.call_sync('org.freedesktop.DBus', '/org/freedesktop/DBus', 'org.freedesktop.DBus',
        'NameHasOwner', new GLib.Variant('(s)', [name]), null, Gio.DBusCallFlags.NONE, -1, null).deepUnpack();
    return owned;
}

const {CarScreen, carMonitorConnector} = Car;
const carServiceRunning = () => Car.carServiceRunning?.() ?? false;
const connected = (signals, signal) => signals.handlers.filter(h => h.signal === signal).length;
const isVirtualTv = () => externalMonitor()?.connector === 'Meta-1';

// Car's service: vibeos.Car.Link on a connection of its own, its Monitor and RailWidth
const CAR_IFACE = `<node><interface name="vibeos.Car">
  <property name="Monitor" type="s" access="read"/>
  <property name="RailWidth" type="i" access="read"/>
</interface></node>`;
const car = {Monitor: '', RailWidth: 0};
let carBus = null, carObject = null;
function carStart() {
    carBus = Gio.DBusConnection.new_for_address_sync(GLib.getenv('DBUS_SESSION_BUS_ADDRESS'),
        Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION, null, null);
    carObject = Gio.DBusExportedObject.wrapJSObject(CAR_IFACE, car);
    carObject.export(carBus, '/vibeos/Car');
    carBus.call_sync('org.freedesktop.DBus', '/org/freedesktop/DBus', 'org.freedesktop.DBus', 'RequestName',
        new GLib.Variant('(su)', ['vibeos.Car.Link', 4]), null, Gio.DBusCallFlags.NONE, -1, null);
}
function carSays(monitor) {
    car.Monitor = monitor;
    carObject.emit_property_changed('Monitor', new GLib.Variant('s', monitor));
    carObject.flush();
}
function carStop() {
    carObject.unexport();
    carBus.close_sync(null);
    carBus = carObject = null;
}

// ---- start
const screen = new CarScreen();
settle();
check('start: no vibeos.CarShell on the bus', !hasOwner('vibeos.CarShell'));
check('start: no name owned, no signal subscribed, no D-Bus call', counts.owned === 0 && counts.subscribed === 0 &&
    counts.calls === 0);
check('start: no timer', counts.timers === 0);
check('start: nothing on new windows', connected(display, 'window-created') === 0);
check('start: nothing on the monitors', connected(layoutManager, 'monitors-changed') === 0);
check('start: Car is not running', !carServiceRunning() && carMonitorConnector() === null);
check('start: a virtual monitor is a display (the TV)', isVirtualTv());

// ---- car up
carStart();
waitFor('Car\'s service', () => carServiceRunning() && counts.calls > 0);
settle();
check('car up: Car is running', carServiceRunning());
check('car up: vibeos.CarShell on the bus', hasOwner('vibeos.CarShell'));
check('car up: its state read once', counts.calls === 1);
check('car up: new windows watched', connected(display, 'window-created') === 1);
check('car up: the monitors watched', connected(layoutManager, 'monitors-changed') === 1);
check('car up: a virtual monitor is no TV now', externalMonitor() === null);
carSays('Meta-1');
waitFor('the car\'s monitor', () => carMonitorConnector() === 'Meta-1');
check('car up: the car\'s monitor is Car\'s', carMonitorConnector() === 'Meta-1' && externalMonitor() === null);
carSays('');
waitFor('no car\'s monitor', () => carMonitorConnector() === null);
check('car up: the car\'s monitor gone', carMonitorConnector() === null);

// ---- car down
const timersBefore = counts.timers;
carStop();
waitFor('Car gone', () => !carServiceRunning());
settle();
check('car down: Car is not running', !carServiceRunning());
check('car down: vibeos.CarShell gone from the bus', !hasOwner('vibeos.CarShell'));
check('car down: nothing on new windows', connected(display, 'window-created') === 0);
check('car down: nothing on the monitors', connected(layoutManager, 'monitors-changed') === 0);
check('car down: no timer (no car\'s windows to bring back)', counts.timers === timersBefore);
check('car down: a virtual monitor is a display again', isVirtualTv());

// ---- destroy
carStart();
waitFor('Car\'s service again', () => carServiceRunning() && hasOwner('vibeos.CarShell'));
check('destroy: Car back, vibeos.CarShell back', hasOwner('vibeos.CarShell') &&
    connected(display, 'window-created') === 1);
screen.destroy();
settle();
check('destroy: vibeos.CarShell gone', !hasOwner('vibeos.CarShell'));
check('destroy: nothing connected', display.handlers.length === 0 && layoutManager.handlers.length === 0);
check('destroy: Car no longer counted as running', !carServiceRunning() && isVirtualTv());
carStop();

if (failures) {
    print(`${failures} failed`);
    System.exit(1);
}
print('all passed');
