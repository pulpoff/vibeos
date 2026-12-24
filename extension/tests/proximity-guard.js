// The screen off at the ear (proximity.js, proximity.sh runs this on a copy): when the proximity sensor is claimed
// (a call's state, its sound's route, the screen awake, a tablet, the sensor there), what near and far do, the power
// key's way out, and the sensor or the Phone's service going. iio-sensor-proxy and the Phone's service are this test,
// each on a connection of its own to the test's bus (the system bus too here): iio-sensor-proxy as 3.9 has it, a
// claim answered once the sensor has read, its readings sent only to the clients that claimed, HasProximity to all.
// The Power is a stand-in that counts what it is asked (power.js's own cover() is proximity-cover.js's).
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import System from 'system';

import {FAR_MS, ProximityGuard, callAtEar, wantsSensor} from './proximity.js';

const SENSOR_IFACE = `<node>
  <interface name="net.hadess.SensorProxy">
    <property name="HasProximity" type="b" access="read"/>
    <property name="ProximityNear" type="b" access="read"/>
    <method name="ClaimProximity"/>
    <method name="ReleaseProximity"/>
  </interface>
</node>`;
const DIALER_IFACE = `<node>
  <interface name="vibeos.Dialer.Calls">
    <property name="Calls" type="aa{sv}" access="read"/>
    <property name="Speaker" type="b" access="read"/>
    <property name="AudioRoute" type="s" access="read"/>
  </interface>
</node>`;
// the same without AudioRoute: a Phone's service from before it
const OLD_DIALER_IFACE = DIALER_IFACE.replace(/ *<property name="AudioRoute"[^\n]*\n/, '');

// call-types.h
const CONNECTING = 0, DIALING = 1, INCOMING = 2, WAITING = 3, ACTIVE = 4, ONHOLD = 5, DISCONNECTING = 6,
    DISCONNECTED = 7;

// GNOME Shell's connectObject and disconnectObject (misc/signalTracker.js), on a proxy as far as proximity.js uses them
Gio.DBusProxy.prototype.connectObject = function (...args) {
    args.pop();
    for (let i = 0; i < args.length; i += 2)
        (this._testIds ??= []).push(this.connect(args[i], args[i + 1]));
};
Gio.DBusProxy.prototype.disconnectObject = function () {
    (this._testIds ?? []).splice(0).forEach(id => this.disconnect(id));
};

let failed = 0;
function check(what, got, want) {
    const ok = JSON.stringify(got) === JSON.stringify(want);
    if (!ok)
        failed++;
    print(`${ok ? 'ok  ' : 'FAIL'} ${what}${ok ? '' : `: ${JSON.stringify(got)}, not ${JSON.stringify(want)}`}`);
}

const SLOW = GLib.getenv('VIBEOS_TEST_EMULATED') ? 4 : 1;
const wait = ms => new Promise(resolve => GLib.timeout_add(GLib.PRIORITY_DEFAULT, ms * SLOW, () => {
    resolve();
    return GLib.SOURCE_REMOVE;
}));

// the far debounce as proximity.js has it, unstretched: wait() stretches it again under emulation
const FAR = FAR_MS / SLOW;

const address = GLib.getenv('DBUS_SESSION_BUS_ADDRESS');
const connect = () => Gio.DBusConnection.new_for_address_sync(address,
    Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION, null, null);
const own = (bus, name) => new Promise(resolve => Gio.bus_own_name_on_connection(bus, name,
    Gio.BusNameOwnerFlags.NONE, () => resolve(), () => resolve()));

// ---- iio-sensor-proxy: started, restarted (a new unique name), gone
class Sensor {
    async start({has = true, near = false, readMs = 100} = {}) {
        this.bus = connect();
        this.has = has;
        this.near = near;
        this.readMs = readMs;
        this.claimants = new Set();
        this.claims = 0;
        this.releases = 0;
        this.obj = Gio.DBusExportedObject.wrapJSObject(SENSOR_IFACE, {
            get HasProximity() {
                return sensor.has;
            },
            get ProximityNear() {
                return sensor.near;
            },
            ClaimProximityAsync: (params, invocation) => {
                this.claims++;
                this.claimants.add(invocation.get_sender());
                // answered once the sensor has read, as iio-sensor-proxy's delayed invocations
                GLib.timeout_add(GLib.PRIORITY_DEFAULT, this.readMs * SLOW, () => {
                    invocation.return_value(null);
                    return GLib.SOURCE_REMOVE;
                });
            },
            ReleaseProximityAsync: (params, invocation) => {
                this.releases++;
                this.claimants.delete(invocation.get_sender());
                invocation.return_value(null);
            },
        });
        this.obj.export(this.bus, '/net/hadess/SensorProxy');
        await own(this.bus, 'net.hadess.SensorProxy');
    }

    // a reading: to the claimants only
    read(near) {
        this.near = near;
        const changed = new GLib.Variant('(sa{sv}as)', ['net.hadess.SensorProxy',
            {ProximityNear: GLib.Variant.new_boolean(near)}, []]);
        for (const client of this.claimants) {
            this.bus.emit_signal(client, '/net/hadess/SensorProxy', 'org.freedesktop.DBus.Properties',
                'PropertiesChanged', changed);
        }
    }

    // the sensor found or gone: to every client
    setHas(has) {
        this.has = has;
        this.obj.emit_property_changed('HasProximity', GLib.Variant.new_boolean(has));
    }

    stop() {
        this.obj.unexport();
        this.bus.close_sync(null);
        this.claimants.clear();
    }
}

// ---- the Phone's service
class Dialer {
    async start({old = false} = {}) {
        this.bus = connect();
        this.old = old;
        this.calls = [];
        this.route = '';
        const impl = {
            get Calls() {
                return new GLib.Variant('aa{sv}', dialer.calls.map((state, i) => ({
                    id: new GLib.Variant('u', i + 1), state: new GLib.Variant('u', state),
                })));
            },
            get Speaker() {
                return dialer.route === 'speaker';
            },
        };
        if (!old)
            Object.defineProperty(impl, 'AudioRoute', {get: () => dialer.route});
        this.obj = Gio.DBusExportedObject.wrapJSObject(old ? OLD_DIALER_IFACE : DIALER_IFACE, impl);
        this.obj.export(this.bus, '/vibeos/Dialer/Calls');
        await own(this.bus, 'vibeos.Dialer.Calls');
    }

    // every property at once, as calls-service.c's emit_properties (AudioRoute only where the service has it)
    set(calls, route) {
        this.calls = calls;
        this.route = route;
        const props = {
            Calls: new GLib.Variant('aa{sv}', calls.map((state, i) => ({
                id: new GLib.Variant('u', i + 1), state: new GLib.Variant('u', state),
            }))),
            Speaker: GLib.Variant.new_boolean(route === 'speaker'),
        };
        if (!this.old)
            props.AudioRoute = GLib.Variant.new_string(route);
        this.bus.emit_signal(null, '/vibeos/Dialer/Calls', 'org.freedesktop.DBus.Properties', 'PropertiesChanged',
            new GLib.Variant('(sa{sv}as)', ['vibeos.Dialer.Calls', props, []]));
    }

    stop() {
        this.obj.unexport();
        this.bus.close_sync(null);
    }
}

// ---- the Power, as far as the guard uses it
function makePower() {
    return {
        interactive: true,
        covered: false,
        covers: [],
        coveredPress: null,
        _handlers: [],
        cover(on, reason) {
            if (on === this.covered)
                return;
            if (on && !this.interactive)
                return;
            this.covered = on;
            this.covers.push(`${on ? 'cover' : 'uncover'} ${reason}`);
        },
        connectObject(signal, handler) {
            this._handlers.push(handler);
        },
        disconnectObject() {
            this._handlers = [];
        },
        setAwake(awake) {
            this.interactive = awake;
            // a sleep takes the layer over (power.js goToSleep)
            if (!awake)
                this.covered = false;
            this._handlers.forEach(h => h());
        },
        // the power key on a covered screen, as power.js's _uncoverByKey
        key() {
            this.cover(false, 'power');
            this.coveredPress?.();
        },
    };
}

const sensor = new Sensor();
const dialer = new Dialer();

async function main() {
    // ---- the rule alone
    check('at the ear: connecting, dialling, active, on hold', [CONNECTING, DIALING, ACTIVE, ONHOLD].map(
        s => callAtEar([s])), [true, true, true, true]);
    check('not at the ear: ringing in, waiting, hanging up, over, none',
        [[INCOMING], [WAITING], [DISCONNECTING], [DISCONNECTED], []].map(callAtEar), [false, false, false, false,
            false]);
    check('a call waiting beside one up: at the ear', callAtEar([ACTIVE, WAITING]), true);
    const base = {tablet: false, awake: true, states: [ACTIVE], route: 'earpiece', hasSensor: true};
    check('claimed: a call up on the earpiece, awake, a phone with the sensor', wantsSensor(base), true);
    check('not on the loudspeaker, Bluetooth, a headset, an unknown route, a service without AudioRoute',
        ['speaker', 'bluetooth', 'headset', '', null].map(route => wantsSensor({...base, route})),
        [false, false, false, false, false]);
    check('not asleep, on a tablet, without the sensor, while only ringing in',
        [{awake: false}, {tablet: true}, {hasSensor: false}, {states: [INCOMING]}].map(
            o => wantsSensor({...base, ...o})), [false, false, false, false]);

    // ---- the guard, on the buses
    await sensor.start();
    await dialer.start();
    const power = makePower();
    let guard = new ProximityGuard({power, session: Gio.DBus.session, system: Gio.DBus.session});
    await wait(300);
    check('no call: nothing claimed', [sensor.claims, power.covers], [0, []]);

    dialer.set([INCOMING], '');
    await wait(200);
    check('a call ringing in: nothing claimed', sensor.claims, 0);
    dialer.set([ACTIVE], '');
    await wait(200);
    check('answered, the sound server not heard yet (AudioRoute ""): nothing claimed', sensor.claims, 0);
    dialer.set([ACTIVE], 'earpiece');
    await wait(300);
    check('on the earpiece: claimed once, far, the screen on', [sensor.claims, sensor.claimants.size, power.covers],
        [1, 1, []]);

    sensor.read(true);
    await wait(60);
    check('near: the screen off at once', power.covers, ['cover near']);
    sensor.read(false);
    await wait(FAR / 2);
    check('far: not yet before FAR_MS', power.covered, true);
    await wait(FAR);
    check('far for FAR_MS: the screen back', power.covers, ['cover near', 'uncover far']);

    sensor.read(true);
    await wait(60);
    sensor.read(false);
    await wait(FAR / 3);
    sensor.read(true);
    await wait(FAR * 2);
    check('near, far for less than FAR_MS, near again: off all along', [power.covered, power.covers.length],
        [true, 3]);

    dialer.set([ACTIVE], 'speaker');
    await wait(200);
    check('the loudspeaker turned on while near: let go, the screen back at once',
        [sensor.claimants.size, sensor.releases, power.covered, power.covers.at(-1)],
        [0, 1, false, 'uncover no call at the ear now']);
    sensor.near = true;
    dialer.set([ACTIVE], 'earpiece');
    await wait(300);
    check('back on the earpiece, still near: claimed again, and off at once from the claim\'s reading',
        [sensor.claims, power.covered], [2, true]);

    // the power key on the covered screen: back, and near not followed until a far reading
    power.key();
    sensor.read(true);
    await wait(100);
    check('the power key: the screen back, near after it not followed', [power.covered, power.covers.at(-1)],
        [false, 'uncover power']);
    sensor.read(false);
    await wait(FAR * 2);
    sensor.read(true);
    await wait(100);
    check('then far once, and near again: off again', power.covered, true);

    // Bluetooth and a headset coming during the call
    dialer.set([ACTIVE], 'bluetooth');
    await wait(200);
    check('a Bluetooth headset takes the call: let go, the screen back', [sensor.claimants.size, power.covered],
        [0, false]);
    dialer.set([ACTIVE], 'headset');
    await wait(200);
    check('a wired headset: nothing claimed', sensor.claimants.size, 0);

    // held, a second call waiting, then the end
    sensor.near = false;
    dialer.set([ONHOLD], 'earpiece');
    await wait(300);
    check('a call on hold, on the earpiece: claimed', sensor.claimants.size, 1);
    dialer.set([ONHOLD, ACTIVE], 'earpiece');
    sensor.read(true);
    await wait(100);
    check('a second call up beside it, near: off', power.covered, true);
    dialer.set([ACTIVE, WAITING], 'earpiece');
    await wait(150);
    check('a call waiting beside the one up: still claimed, still off', [sensor.claimants.size, power.covered],
        [1, true]);
    dialer.set([DISCONNECTED], 'earpiece');
    await wait(150);
    check('the call over (Call ended), still near: let go, the screen back at once',
        [sensor.claimants.size, power.covered], [0, false]);
    dialer.set([], '');
    await wait(100);

    // asleep: let go; awake again: claimed again
    dialer.set([ACTIVE], 'earpiece');
    sensor.near = false;
    await wait(300);
    const claims = sensor.claims;
    power.setAwake(false);
    await wait(150);
    check('the screen asleep in a call: the sensor let go', sensor.claimants.size, 0);
    sensor.near = true;
    power.setAwake(true);
    await wait(300);
    check('awake again, at the ear: claimed again and off', [sensor.claims, power.covered], [claims + 1, true]);

    // the sensor going: back at once, and claimed again from the new iio-sensor-proxy
    sensor.stop();
    await wait(200);
    check('iio-sensor-proxy gone while near: the screen back at once', [power.covered, power.covers.at(-1)],
        [false, 'uncover the sensor gone']);
    await sensor.start({near: true});
    await wait(400);
    check('iio-sensor-proxy back: claimed on the new one, and its near followed',
        [sensor.claims, sensor.claimants.size, power.covered], [1, 1, true]);
    sensor.setHas(false);
    await wait(200);
    check('HasProximity gone: let go, the screen back', [sensor.claimants.size, power.covered], [0, false]);
    sensor.setHas(true);
    await wait(300);
    check('HasProximity back: claimed again', sensor.claimants.size, 1);

    // a reply to a claim let go before it came is not followed
    dialer.set([], '');
    await wait(150);
    sensor.readMs = 400;
    sensor.near = true;
    dialer.set([ACTIVE], 'earpiece');
    await wait(100);
    dialer.set([], '');
    await wait(600);
    check('a claim let go before its answer: its near reading is not followed', [power.covered,
        sensor.claimants.size], [false, 0]);
    sensor.readMs = 100;

    // the Phone's service gone mid-call
    sensor.near = true;
    dialer.set([ACTIVE], 'earpiece');
    await wait(300);
    check('at the ear again: off', power.covered, true);
    dialer.stop();
    await wait(200);
    check('the Phone\'s service gone: let go, the screen back', [sensor.claimants.size, power.covered], [0, false]);

    // a service from before AudioRoute: nothing, whatever the call
    await dialer.start({old: true});
    dialer.set([ACTIVE], 'earpiece');
    await wait(300);
    check('a Phone\'s service without AudioRoute: nothing claimed', sensor.claimants.size, 0);
    dialer.stop();
    await dialer.start();

    // the extension off mid-call
    dialer.set([ACTIVE], 'earpiece');
    await wait(300);
    check('claimed before the extension goes', [sensor.claimants.size, power.covered], [1, true]);
    guard.destroy();
    await wait(150);
    check('the extension off: let go, the screen back', [sensor.claimants.size, power.covered], [0, false]);

    // a tablet: never
    const tabletPower = makePower();
    guard = new ProximityGuard({power: tabletPower, session: Gio.DBus.session, system: Gio.DBus.session,
        tablet: () => true});
    await wait(300);
    sensor.read(true);
    await wait(100);
    check('a tablet in a call on its earpiece: nothing claimed, nothing covered',
        [sensor.claimants.size, tabletPower.covers], [0, []]);
    guard.destroy();

    // no sensor at all
    sensor.stop();
    await sensor.start({has: false});
    const bare = makePower();
    guard = new ProximityGuard({power: bare, session: Gio.DBus.session, system: Gio.DBus.session});
    await wait(300);
    check('a phone without the sensor (HasProximity false): nothing claimed', [sensor.claims, bare.covers], [0, []]);
    guard.destroy();
}

const loop = new GLib.MainLoop(null, false);
main().catch(e => {
    failed++;
    logError(e);
}).finally(() => loop.quit());
loop.run();
print(failed ? `${failed} failed` : 'all passed');
System.exit(failed ? 1 : 0);
