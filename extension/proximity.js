// The screen off at the ear in a call, as on Android (owner, 12-24: the Galaxy S10e's screen stayed on at the ear, and
// a cheek pressed the call's buttons). The proximity sensor, through iio-sensor-proxy, is claimed only while a call
// is at the ear: a call that is dialling, up or on hold (not one only ringing in), its sound on the earpiece (the
// Phone's service says: AudioRoute, not the loudspeaker, a Bluetooth device or a wired headset), the screen awake, on
// a phone. Every other time it is let go at once: nothing reads it in the background.
//
// Something near: the screen goes off at once (power.js cover: black, every touch taken, the shell awake and
// unlocked). Far again: it comes back once the sensor has read far FAR_MS, as Android debounces it
// (DisplayPowerController's PROXIMITY_SENSOR_NEGATIVE_DEBOUNCE_DELAY, 250 ms; shorter here: the readings come late
// already, through the sensor's own reports and iio-sensor-proxy's poll, and a sensor that reads near and far itself,
// as the Samsung sensor hub's does, already keeps far from flickering), and at once when the call ends, its sound
// moves off the earpiece, the screen goes to sleep, or the sensor goes (iio-sensor-proxy gone or started again: its
// claim went with it, and is made again on the new one). The power key on a covered screen brings it back, and near
// is then not followed until the sensor reads far once (power.js).
//
// No sensor (HasProximity false: a phone without one, or one iio-sensor-proxy cannot read), a Phone's service from
// before AudioRoute, or a tablet: nothing is claimed, and nothing changes.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';

import {TABLET} from './units.js';

const SENSOR_BUS = 'net.hadess.SensorProxy';
const SENSOR_PATH = '/net/hadess/SensorProxy';
const DIALER_NAME = 'vibeos.Dialer.Calls';
const DIALER_PATH = '/vibeos/Dialer/Calls';

// the Phone's CallState (apps/dialer/src/call-types.h): connecting, dialling, active and on hold are at the ear;
// ringing in (incoming, waiting), hanging up and over are not
const AT_EAR = new Set([0, 1, 4, 5]);

// far this long before the screen comes back
export const FAR_MS = 100;

// whether one of the calls (their CallStates) is at the ear
export function callAtEar(states) {
    return states.some(state => AT_EAR.has(state));
}

// whether the proximity sensor is claimed: @tablet, @awake (the screen on, or covered), @states the calls' CallStates,
// @route the Phone's AudioRoute (null: a service without it), @hasSensor iio-sensor-proxy's HasProximity
export function wantsSensor({tablet, awake, states, route, hasSensor}) {
    return !tablet && awake && hasSensor && route === 'earpiece' && callAtEar(states);
}

export class ProximityGuard {
    // @power: power.js's Power (interactive, covered, cover(), coveredPress, its 'state-changed'); @session and
    // @system: the buses, as Gio.BusType or a connection (the tests' own); @tablet: whether this is a tablet now
    // (units.js)
    constructor({power, session = Gio.BusType.SESSION, system = Gio.BusType.SYSTEM, tablet = () => TABLET}) {
        this._power = power;
        this._tablet = tablet;
        this._cancellable = new Gio.Cancellable();
        this._dialer = null;
        this._sensor = null;
        this._claimOwner = null;    // the iio-sensor-proxy (its unique name) proximity is claimed on, or being claimed
        this._claimSerial = 0;      // a reply to an older claim, or to one let go since, is not this claim's
        this._ignoreNear = false;   // the power key uncovered the screen: near is not followed until a far reading
        this._farId = 0;
        this._destroyed = false;

        power.connectObject('state-changed', () => this._sync(), this);
        power.coveredPress = () => this._keyUncovered();

        this._proxy(session, DIALER_NAME, DIALER_PATH, 'the Phone\'s service', proxy => {
            this._dialer = proxy;
            proxy.connectObject('g-properties-changed', () => this._sync(), 'notify::g-name-owner', () => this._sync(),
                this);
        });
        this._proxy(system, SENSOR_BUS, SENSOR_PATH, 'iio-sensor-proxy', proxy => {
            this._sensor = proxy;
            proxy.connectObject('g-properties-changed', (p, changed) => this._onSensor(changed),
                'notify::g-name-owner', () => this._sync(), this);
        });
    }

    // a proxy for @name's object @path (its interface named as the service), never starting it; then @done, and the
    // claim decided again. A bus that is not there (no system bus) is logged, and nothing is claimed.
    _proxy(bus, name, path, what, done) {
        const byType = typeof bus === 'number';
        const made = (o, res) => {
            let proxy;
            try {
                proxy = byType ? Gio.DBusProxy.new_for_bus_finish(res) : Gio.DBusProxy.new_finish(res);
            } catch (e) {
                if (!e.matches(Gio.IOErrorEnum, Gio.IOErrorEnum.CANCELLED))
                    console.warn(`vibeos: proximity: ${what}: ${e.message}`);
                return;
            }
            done(proxy);
            this._sync();
        };
        const args = [Gio.DBusProxyFlags.DO_NOT_AUTO_START, null, name, path, name, this._cancellable, made];
        if (byType)
            Gio.DBusProxy.new_for_bus(bus, ...args);
        else
            Gio.DBusProxy.new(bus, ...args);
    }

    // the calls' states and their route, as the Phone's service has them now (none while it is not running)
    _calls() {
        const calls = this._dialer?.g_name_owner ? this._dialer.get_cached_property('Calls') : null;
        const states = [];
        for (let i = 0; calls && i < calls.n_children(); i++) {
            const state = calls.get_child_value(i).lookup_value('state', null);
            if (state)
                states.push(state.get_uint32());
        }
        const route = this._dialer?.g_name_owner ? this._dialer.get_cached_property('AudioRoute')?.unpack() : null;
        return {states, route: route ?? null};
    }

    get _wanted() {
        const owner = this._sensor?.g_name_owner ?? null;
        const {states, route} = this._calls();
        return owner !== null && wantsSensor({
            tablet: this._tablet(), awake: this._power.interactive, states, route,
            hasSensor: this._sensor.get_cached_property('HasProximity')?.unpack() ?? false,
        });
    }

    // the sensor claimed while a call is at the ear, on the iio-sensor-proxy that runs now; let go otherwise, and the
    // screen back at once
    _sync() {
        if (this._destroyed)
            return;
        const owner = this._sensor?.g_name_owner ?? null;
        const want = this._wanted;
        if (want && this._claimOwner === owner)
            return;
        if (this._claimOwner !== null) {
            const gone = this._claimOwner !== owner;
            if (!gone)
                this._release(owner);
            console.log(`vibeos: proximity: ${gone ? 'iio-sensor-proxy gone or started again' : 'let go'}`);
            this._claimOwner = null;
            this._claimSerial++;
            this._ignoreNear = false;
            this._uncover(gone ? 'the sensor gone' : 'no call at the ear now');
        }
        if (!want)
            return;
        this._claimOwner = owner;
        const serial = ++this._claimSerial;
        console.log('vibeos: proximity: claimed, a call at the ear');
        this._call(owner, SENSOR_BUS, 'ClaimProximity', null).then(async () => {
            if (serial !== this._claimSerial)
                return;
            // near as it is once claimed (a claim returns once the sensor has read): the proxy's copy may be an
            // older claim's, as iio-sensor-proxy tells its readings only to the clients that claimed
            const [near] = (await this._call(owner, 'org.freedesktop.DBus.Properties', 'Get',
                new GLib.Variant('(ss)', [SENSOR_BUS, 'ProximityNear']))).deepUnpack();
            if (serial === this._claimSerial)
                this._reading(near.deepUnpack());
        }).catch(e => {
            if (!e.matches?.(Gio.IOErrorEnum, Gio.IOErrorEnum.CANCELLED) && serial === this._claimSerial)
                console.warn(`vibeos: proximity: claiming the sensor: ${e.message}`);
        });
    }

    _call(owner, iface, method, params) {
        return new Promise((resolve, reject) => this._sensor.get_connection().call(owner, SENSOR_PATH, iface,
            method, params, null, Gio.DBusCallFlags.NO_AUTO_START, GLib.MAXINT32, this._cancellable, (bus, res) => {
                try {
                    resolve(bus.call_finish(res));
                } catch (e) {
                    reject(e);
                }
            }));
    }

    _release(owner) {
        this._sensor.get_connection().call(owner, SENSOR_PATH, SENSOR_BUS, 'ReleaseProximity', null, null,
            Gio.DBusCallFlags.NO_AUTO_START, -1, null, null);
    }

    // A reading, sent to the claim; HasProximity changing (the sensor found or gone) decides the claim again
    _onSensor(changed) {
        const props = changed.deepUnpack();
        if ('HasProximity' in props)
            this._sync();
        if (this._claimOwner === null || this._claimOwner !== this._sensor.g_name_owner || !('ProximityNear' in props))
            return;
        this._reading(props.ProximityNear.deepUnpack());
    }

    _reading(near) {
        if (near) {
            this._cancelFar();
            if (this._ignoreNear)
                return;
            this._power.cover(true, 'near');
            return;
        }
        this._ignoreNear = false;
        if (!this._power.covered || this._farId)
            return;
        this._farId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, FAR_MS, () => {
            this._farId = 0;
            this._power.cover(false, 'far');
            return GLib.SOURCE_REMOVE;
        });
    }

    // the power key uncovered the screen (power.js): near is left alone until the sensor next reads far
    _keyUncovered() {
        this._cancelFar();
        if (this._claimOwner === null)
            return;
        console.log('vibeos: proximity: the power key: the screen stays on until the sensor reads far');
        this._ignoreNear = true;
    }

    _cancelFar() {
        if (this._farId)
            GLib.source_remove(this._farId);
        this._farId = 0;
    }

    _uncover(why) {
        this._cancelFar();
        this._power.cover(false, why);
    }

    destroy() {
        this._destroyed = true;
        this._cancellable.cancel();
        const owner = this._sensor?.g_name_owner ?? null;
        if (this._claimOwner !== null && this._claimOwner === owner)
            this._release(owner);
        this._claimOwner = null;
        this._uncover('the extension off');
        if (this._power.coveredPress)
            this._power.coveredPress = null;
        this._power.disconnectObject(this);
        this._dialer?.disconnectObject(this);
        this._sensor?.disconnectObject(this);
        this._dialer = null;
        this._sensor = null;
    }
}
