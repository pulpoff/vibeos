// The shell's brightness, four changes (2026-11-09, 12-05).
//
// Saving: the shell keeps each monitor's brightness under its EDID vendor, product and serial, and a DSI panel has no
// EDID. The three are null, a GVariant string cannot be, and every save threw ("Argument string may not be null" from
// BrightnessManager._setState): nothing was ever kept, and each start took the backlight as it found it. They are
// saved as '' and read back as null.
//
// The slider: the shell sets the backlight in proportion to it, and the S10e panel's light is in proportion to its
// level (AOR only), so every level comfortable indoors sat in the slider's first fifth. The backlight now follows the
// slider to the power GAMMA: the owner's night level, 14 of 255, at a fifth of the slider (their ask), the rest of it
// in steps up to the same full brightness as before.
//
// Auto: gsd-power's target is two thirds at whatever light there is when it starts or the slider moves, then follows
// the light's ratio to that, and the shell adds the slider to it as a +-0.5 bias: auto sat bright in a dark room, and
// the slider at its start did not darken it. Now auto moves the slider itself, as on Android: to a level per decade of
// lux, plus however far the owner last dragged it from there. gsd-power's targets only say when auto is on (the
// setting, the screen on, its sensor claimed), and the shell stays in its manual mode.
//
// Only the user and auto change the brightness (owner, 12-19: "check that nothing changes brightness if user did not
// ask for it, only user or automatic brightness sensor can change brightness"). The Xiaomi Pad 5's brightness rose by
// itself when iio-sensor-proxy crashed (12-19): with the sensor gone the shell's own auto brightness was handed
// gsd-power's last target, which moved the backlight at once, and a new start of the service (its light in "vendor"
// units until its first reading) did the same. That hand-over is now only for a sensor that has read in its vendor's
// units; a lux sensor's going and coming back leaves the brightness where it is. iio-sensor-proxy sends readings only
// to the clients that claimed the light: gsd-power's claim gave the shell none, and auto had only the level read when
// the shell started. The shell claims the light itself while auto follows it, and again from a new start of the
// service (gsd-power does not); the first readings of each claim (a sensor just opened, a service just started) count
// once one has held LIGHT_SETTLE_MS, and auto then eases to it as for any change of the light. With auto off no
// reading is followed, and nothing is claimed.
//
// A monitor change (another scale, a turn, a display plugged in or out): mutter makes every monitor's backlight
// again, and the shell its scales, from the levels saved. Those it saved only when its own slider moved: a level set
// any other way (Settings' slider, through mutter) was followed and never saved, and at the next change the saved
// one came back, however old. On the Tab S5e (owner, 12-05: "if I change screen scale, brightness drops to zero")
// a scale change put the backlight at 5 of 255, the level adaptive brightness had saved at 0 lux in November. Now a
// monitor there before a change keeps the level it had, every level is saved whatever set it, and the backlight read
// at its bottom is never kept: not saved, not put back at a change, and undone when it comes just after one (a panel
// coming back up). The backlight is never set to 0: the darkest step is 1, as in Settings.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';

const GAMMA = 1.9;              // a fifth of the slider is 14 of 255 on the S10e (the owner's night level, 11-09)
const LUX_ZERO = 0.105;         // the slider at 0 lux; at 2 lux, the S10e's reading in a dark room, a fifth
const LUX_DECADE = 0.2;         // the slider per tenfold of lux: full at 30000 lux, daylight
const LUX_HYSTERESIS = 0.02;    // a quarter more or less light is not followed
const EASE_TICK_MS = 50;
const EASE_UP_S = 1;            // time constants: brighter quickly, darker slowly, as on Android
const EASE_DOWN_S = 3;
const EASE_DONE = 0.002;
// after the light is claimed: a reading counts once it has held this long (readings within LUX_HYSTERESIS of it hold
// it), so a sensor just opened, or iio-sensor-proxy just started again, moves nothing with a first reading of its own
const LIGHT_SETTLE_MS = 2000;
const BOTTOM = 0.001;           // a level at the bottom of the slider: the backlight at its minimum
const SETTLE_US = 2000000;      // after a monitor change: a backlight read at its bottom is the panel coming up

const SENSOR_BUS = 'net.hadess.SensorProxy';
const SENSOR_PATH = '/net/hadess/SensorProxy';
const ID_KEYS = ['_vendor', '_product', '_serial', '_colorMode', '_connector'];

// a logical monitor's panel, as the levels kept through a monitor change know it: its connector and EDID (if any)
function monitorKey(logicalMonitor) {
    const m = logicalMonitor.get_monitors()[0];
    return [m.get_connector(), m.get_vendor(), m.get_product(), m.get_serial()].map(s => s ?? '').join('|');
}

// the same of a saved level's MonitorId
const idKey = id => [id._connector, id._vendor, id._product, id._serial].map(s => s ?? '').join('|');

export class Brightness {
    constructor() {
        this._manager = Main.brightnessManager;
        this._cancellable = new Gio.Cancellable();
        this._levels = new Map();       // monitorKey -> the level it has (kept through a monitor change)
        this._changedAt = 0;            // the last monitor change, monotonic us
        this._restoreIds = new Set();
        this._fixSaving();
        this._keepLevels();
        this._patchScales();
        this._trackScales();
        this._initAuto();
        // the shell made its scales again (a monitor change)
        this._manager.connectObject('changed', () => {
            this._changedAt = GLib.get_monotonic_time();
            this._patchScales();
            this._trackScales();
            this._connectScale();
        }, this);
    }

    // --- saving

    _fixSaving() {
        const getState = this._manager._getState;
        this._manager._getState = function () {
            const states = getState.call(this);
            for (const {id} of states) {
                for (const key of ID_KEYS) {
                    if (id[key] === '')
                        id[key] = null;
                }
            }
            return states;
        };
        // a backlight read at its bottom is never saved: the level kept for that panel instead (_levelChanged)
        const levels = this._levels;
        this._manager._setState = function (values) {
            global.set_persistent_state('brightnesses', new GLib.Variant('a(sssssd)',
                [...values].map(({id, brightness}) => {
                    const kept = levels.get(idKey(id));
                    return [...id.toTuple().map(s => s ?? ''), brightness <= BOTTOM && kept > BOTTOM ? kept
                        : brightness];
                })));
        };
    }

    // --- the level kept through a monitor change

    // The shell makes each monitor's scale again from the saved levels (BrightnessManager._monitorsChanged): a
    // monitor there before takes the level it had instead
    _keepLevels() {
        const manager = this._manager;
        const lookup = manager._getSavedBrightnesses;
        manager._getSavedBrightnesses = monitors => {
            const levels = lookup.call(manager, monitors);
            for (const monitor of monitors) {
                const level = this._levels.get(monitorKey(monitor));
                if (level !== undefined)
                    levels.set(monitor, level);
            }
            return levels;
        };
    }

    // each scale's level from now on, whatever sets it
    _trackScales() {
        for (const scale of this._manager._monitorScales.values()) {
            if (scale._vibeosTracked)
                continue;
            scale._vibeosTracked = true;
            const key = monitorKey(scale.monitor);
            if (scale.value > BOTTOM || !this._levels.has(key))
                this._levels.set(key, scale.value);
            scale.connectObject('notify::value', () => this._levelChanged(scale, key), this);
        }
    }

    _levelChanged(scale, key) {
        const value = scale.value;
        const before = this._levels.get(key);
        // the backlight read at its bottom (the scale follows it, syncWithBacklight): never kept, and just after a
        // monitor change the level before put back, as that is the panel coming back up
        if (scale._vibeosReading && value <= BOTTOM) {
            if (before > BOTTOM && GLib.get_monotonic_time() - this._changedAt < SETTLE_US) {
                console.log(`vibeos: brightness: ${key.split('|')[0]} read at its bottom just after a monitor ` +
                    `change: ${before.toFixed(3)} put back`);
                this._putBack(scale, before);
            }
            return;
        }
        this._levels.set(key, value);
        // saved, whatever set it: the shell saves its own slider's moves only
        this._manager._saveBrightnesses();
    }

    // outside the shell's sync, which ignores a scale moved while it runs
    _putBack(scale, level) {
        const id = GLib.idle_add(GLib.PRIORITY_DEFAULT, () => {
            this._restoreIds.delete(id);
            if (this._manager._monitorScales.get(scale.monitor) === scale && scale.value <= BOTTOM)
                scale.value = level;
            return GLib.SOURCE_REMOVE;
        });
        this._restoreIds.add(id);
    }

    // --- the slider's curve

    // MonitorBrightnessScale is not exported: its prototype is reached through a scale, once there is one
    _patchScales() {
        const [first] = this._manager._monitorScales.values();
        if (!first || this._scaleProto)
            return;
        const proto = this._scaleProto = Object.getPrototypeOf(first);
        this._scaleMethods = {
            _setRelativeBrightness: proto._setRelativeBrightness,
            _getRelativeBrightness: proto._getRelativeBrightness,
            syncWithBacklight: proto.syncWithBacklight,
        };
        // never 0: a backlight whose range starts at 0 (mutter's for one of fewer than 100 steps) would go dark
        proto._setRelativeBrightness = function (backlight, brightness) {
            const {brightnessMin: min, brightnessMax: max} = backlight;
            backlight.brightness = Math.max(Math.round(min + (max - min) * Math.clamp(brightness, 0, 1) ** GAMMA),
                min, Math.min(1, max));
        };
        // the scale following its backlight (a level read, not set): _levelChanged tells the two apart
        const syncWithBacklight = proto.syncWithBacklight;
        proto.syncWithBacklight = function () {
            this._vibeosReading = true;
            try {
                return syncWithBacklight.call(this);
            } finally {
                this._vibeosReading = false;
            }
        };
        proto._getRelativeBrightness = function (backlight) {
            const {brightness, brightnessMin: min, brightnessMax: max} = backlight;
            return Math.clamp((brightness - min) / (max - min), 0, 1) ** (1 / GAMMA);
        };
        // the scales took their values before: what was saved (the shell's own lookup missed it, see above), or the
        // backlight as it is, on the curve
        for (const scale of this._manager._monitorScales.values()) {
            const saved = this._manager._getSavedBrightnesses([scale.monitor]).get(scale.monitor);
            if (saved >= 0) {
                scale.value = saved;
            } else {
                scale._currentBacklightBrightness = -1;
                scale.syncWithBacklight();
            }
        }
    }

    _unpatchScales() {
        if (!this._scaleProto)
            return;
        Object.assign(this._scaleProto, this._scaleMethods);
        this._scaleProto = null;
        // the backlight stays where it is, the scales go back to the shell's straight line
        for (const scale of this._manager._monitorScales.values()) {
            scale._currentBacklightBrightness = -1;
            scale.syncWithBacklight();
        }
    }

    // --- auto

    _initAuto() {
        this._active = false;       // auto follows the light: the setting on, gsd-power's target (the screen on)
        this._gsdTarget = this._manager._abTarget;
        this._luxGoal = -1;          // the slider for the light, -1 until a reading has held
        this._offset = 0;            // the owner's drag from it
        this._target = -1;           // where the slider is easing to
        this._setting = false;
        this._easeId = 0;
        this._lux = null;            // the sensor reads lux (true) or its vendor's units (false); null: not read yet
        this._claimOwner = null;     // the iio-sensor-proxy (its unique name) the light is claimed on, or being claimed
        this._claimSerial = 0;       // a reply to an older claim, or to one let go since, is not this claim's
        this._settled = false;       // a reading of this claim has held LIGHT_SETTLE_MS
        this._settleGoal = -1;       // the reading waiting to hold, as a slider level
        this._settleId = 0;

        // a new choice of auto starts it from its curve; auto turned off follows no reading from then on
        this._fromCurve = false;
        this._power = new Gio.Settings({schema_id: 'org.gnome.settings-daemon.plugins.power'});
        this._power.connectObject('changed::ambient-enabled', () => {
            this._offset = 0;
            this._fromCurve = true;
            this._update();
        }, this);

        const target = Object.getOwnPropertyDescriptor(Object.getPrototypeOf(this._manager), 'autoBrightnessTarget');
        this._setShellTarget = v => {
            if (this._manager._abTarget !== v)
                target.set.call(this._manager, v);
        };
        // gsd-power's D-Bus call lands here (ShellDBus.SetAutoBrightnessTarget)
        Object.defineProperty(this._manager, 'autoBrightnessTarget', {
            configurable: true,
            get: () => this._gsdTarget,
            set: v => {
                this._gsdTarget = v;
                this._update();
            },
        });
        this._connectScale();

        // iio-sensor-proxy: the light's readings, to the shell's claim (_syncClaim); its going and coming back
        Gio.DBusProxy.new_for_bus(Gio.BusType.SYSTEM, Gio.DBusProxyFlags.DO_NOT_AUTO_START, null, SENSOR_BUS,
            SENSOR_PATH, SENSOR_BUS, this._cancellable, (o, res) => {
                try {
                    this._sensor = Gio.DBusProxy.new_for_bus_finish(res);
                } catch (e) {
                    if (!e.matches(Gio.IOErrorEnum, Gio.IOErrorEnum.CANCELLED))
                        console.warn(`vibeos: brightness: ${e.message}`);
                    return;
                }
                this._sensor.connectObject(
                    'g-properties-changed', (proxy, changed) => this._onProperties(changed),
                    'notify::g-name-owner', () => this._ownerChanged(), this);
                this._update();
            });
    }

    _connectScale() {
        const scale = this._manager.globalScale;
        if (scale === this._scale)
            return;
        this._scale?.disconnectObject(this);
        this._scale = scale;
        scale?.connectObject('notify::value', () => this._onScale(), this);
    }

    // Auto follows the light with the setting on and gsd-power's target set (the screen on, the session active). A
    // sensor that has read in its vendor's units is the shell's own auto brightness, on gsd-power's target, as before;
    // a lux sensor's, or one not read yet (iio-sensor-proxy gone, or just started), is never handed to it.
    _update() {
        const auto = this._power.get_boolean('ambient-enabled');
        this._setShellTarget(auto && this._lux === false ? this._gsdTarget : -1);
        const active = auto && this._lux !== false && this._gsdTarget >= 0;
        if (active !== this._active) {
            this._active = active;
            this._luxGoal = -1;
            this._stopEase();
        }
        this._syncClaim();
    }

    // The light claimed while auto follows it, on the iio-sensor-proxy that runs now: it sends its readings only to
    // the clients that claimed the light, and one started again (it crashed) has no claim from before; gsd-power does
    // not claim it again there. Each claim's readings wait to hold (_reading).
    _syncClaim() {
        const owner = this._sensor?.g_name_owner ?? null;
        const want = this._active && owner !== null;
        if (want && this._claimOwner === owner)
            return;
        if (this._claimOwner !== null) {
            if (this._claimOwner === owner)
                this._release(owner);
            this._claimOwner = null;
            this._claimSerial++;
            this._stopSettle();
        }
        if (!want)
            return;
        this._claimOwner = owner;
        const serial = ++this._claimSerial;
        this._call(owner, SENSOR_BUS, 'ClaimLight', null).then(async () => {
            if (serial !== this._claimSerial)
                return;
            // the light as it is once claimed (a claim returns once the sensor has read)
            const [all] = (await this._call(owner, 'org.freedesktop.DBus.Properties', 'GetAll',
                new GLib.Variant('(s)', [SENSOR_BUS]))).deepUnpack();
            if (serial === this._claimSerial && all.LightLevel)
                this._reading(all.LightLevel.deepUnpack(), all.LightLevelUnit?.deepUnpack());
        }).catch(e => {
            if (!e.matches?.(Gio.IOErrorEnum, Gio.IOErrorEnum.CANCELLED) && serial === this._claimSerial)
                console.warn(`vibeos: brightness: claiming the light: ${e.message}`);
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
        this._sensor.get_connection().call(owner, SENSOR_PATH, SENSOR_BUS, 'ReleaseLight', null, null,
            Gio.DBusCallFlags.NO_AUTO_START, -1, null, null);
    }

    // iio-sensor-proxy gone (it crashed: the Xiaomi Pad 5, 12-19) or started again: its claim went with it. The
    // brightness stays where it is, an ease under way stops, and the light is claimed again from the new one.
    _ownerChanged() {
        if (this._claimOwner !== null && this._claimOwner !== this._sensor.g_name_owner) {
            console.log('vibeos: brightness: iio-sensor-proxy gone or started again: the brightness kept, the light ' +
                'claimed again');
            this._stopEase();
        }
        this._syncClaim();
    }

    // A reading of the light, sent to the shell's claim. The light appearing (HasAmbientLight, with LightLevel as it
    // is, 0 in "vendor" units before the sensor's first reading) is no reading.
    _onProperties(changed) {
        const props = changed.deepUnpack();
        if (this._claimOwner === null || this._claimOwner !== this._sensor.g_name_owner ||
            'HasAmbientLight' in props || !props.LightLevel)
            return;
        this._reading(props.LightLevel.deepUnpack(), props.LightLevelUnit?.deepUnpack() ??
            this._sensor.get_cached_property('LightLevelUnit')?.unpack());
    }

    _reading(lux, unit) {
        if (!this._active || typeof lux !== 'number')
            return;
        if (unit !== 'lux') {
            // its vendor's units: the shell's own auto brightness on gsd-power's target (_update)
            if (unit === 'vendor' && this._lux === null) {
                console.log('vibeos: brightness: the light sensor reads in its vendor\'s units: the shell\'s own ' +
                    'auto brightness');
                this._lux = false;
                this._update();
            }
            return;
        }
        this._lux = true;
        const goal = Math.clamp(LUX_ZERO + LUX_DECADE * Math.log10(1 + Math.max(lux, 0)), 0, 1);
        if (this._settled) {
            this._follow(goal);
            return;
        }
        // the claim's first readings: one counts once it has held LIGHT_SETTLE_MS
        if (this._settleGoal >= 0 && Math.abs(goal - this._settleGoal) < LUX_HYSTERESIS)
            return;
        this._settleGoal = goal;
        if (this._settleId)
            GLib.source_remove(this._settleId);
        this._settleId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, LIGHT_SETTLE_MS, () => {
            this._settleId = 0;
            this._settled = true;
            this._follow(this._settleGoal);
            return GLib.SOURCE_REMOVE;
        });
    }

    _stopSettle() {
        if (this._settleId)
            GLib.source_remove(this._settleId);
        this._settleId = 0;
        this._settled = false;
        this._settleGoal = -1;
    }

    _follow(goal) {
        if (!this._active)
            return;
        // The first reading since the screen came on (or the shell started) leaves the brightness as it was when
        // the screen went off, or as it was saved (owner, 11-20): auto keeps that distance from its curve and follows
        // the light from there. Only turning auto on starts it from the curve, at once. A reading after
        // iio-sensor-proxy started again is a change of the light from the one before it went.
        if (this._luxGoal < 0) {
            this._luxGoal = goal;
            if (this._fromCurve || !this._scale) {
                this._fromCurve = false;
                this._easeTo(Math.clamp(goal + this._offset, 0, 1), true);
            } else {
                this._offset = this._scale.value - goal;
            }
            return;
        }
        if (Math.abs(goal - this._luxGoal) < LUX_HYSTERESIS)
            return;
        // the light changing: eased
        this._luxGoal = goal;
        this._easeTo(Math.clamp(goal + this._offset, 0, 1), false);
    }

    // the owner moved the slider (or something set the backlight): auto keeps that distance from its curve
    _onScale() {
        if (this._setting || !this._active || this._luxGoal < 0)
            return;
        this._stopEase();
        this._offset = this._scale.value - this._luxGoal;
    }

    _setScale(v) {
        this._setting = true;
        this._scale.value = v;
        this._setting = false;
    }

    _easeTo(target, now) {
        this._target = target;
        if (!this._scale)
            return;
        if (now) {
            this._stopEase();
            this._setScale(target);
            return;
        }
        if (this._easeId)
            return;
        let last = GLib.get_monotonic_time();
        this._easeId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, EASE_TICK_MS, () => {
            const time = GLib.get_monotonic_time();
            const value = this._scale?.value;
            if (value === undefined) {
                this._easeId = 0;
                return GLib.SOURCE_REMOVE;
            }
            const tau = this._target > value ? EASE_UP_S : EASE_DOWN_S;
            let next = value + (this._target - value) * (1 - Math.exp(-(time - last) / 1e6 / tau));
            last = time;
            if (Math.abs(this._target - next) < EASE_DONE)
                next = this._target;
            this._setScale(next);
            if (next !== this._target)
                return GLib.SOURCE_CONTINUE;
            this._easeId = 0;
            return GLib.SOURCE_REMOVE;
        });
    }

    _stopEase() {
        if (this._easeId)
            GLib.source_remove(this._easeId);
        this._easeId = 0;
    }

    destroy() {
        this._cancellable.cancel();
        this._stopEase();
        this._stopSettle();
        if (this._claimOwner !== null && this._claimOwner === this._sensor?.g_name_owner)
            this._release(this._claimOwner);
        this._claimOwner = null;
        for (const id of this._restoreIds)
            GLib.source_remove(id);
        this._restoreIds.clear();
        for (const scale of this._manager._monitorScales.values()) {
            scale.disconnectObject(this);
            delete scale._vibeosTracked;
        }
        delete this._manager._getSavedBrightnesses;
        this._manager.disconnectObject(this);
        this._scale?.disconnectObject(this);
        this._sensor?.disconnectObject(this);
        this._power.disconnectObject(this);
        // The shell's own auto brightness again from gsd-power's next target. Its last one is not handed over: it
        // would move the backlight now (and is stale after iio-sensor-proxy started again, as gsd-power does not
        // claim the light again there).
        delete this._manager.autoBrightnessTarget;
        this._unpatchScales();
        delete this._manager._getState;
        delete this._manager._setState;
    }
}
