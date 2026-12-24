// The shell's brightness, seven changes (2026-11-09, 12-05, 12-19).
//
// Only the user and auto brightness change it (owner, 12-19: "check that nothing changes brightness if user did not
// ask for it, only user or automatic brightness sensor can change brightness"), and the shell owns it, through
// mutter: gnome-settings-daemon 51 writes no screen backlight of its own (its idle dim is ShellDBus.SetDimming, its
// adaptive brightness ShellDBus.SetAutoBrightnessTarget, both to the shell's BrightnessManager; the "max > min"
// assertions it logs are its keyboard backlight's, UPower's KbdBacklight with no LED behind it).
//
// A start keeps the backlight as the shell found it. The shell saved each monitor's slider level (persistent state
// 'brightnesses') and put it back at its next start, over the backlight as it was: a Galaxy S10e start on 12-19 went
// from 18 to 102 of 255, and on the Xiaomi Pad 5 the same day a start left 826 of 2047 in a 10 lux room. No level is
// saved any more: the shell's store is emptied, each scale takes its backlight as mutter reads it, at a start and at
// every monitor change, and a monitor there before a change gets its level back from memory (below).
//
// The shell writes the backlight on its own before its extensions are enabled, a few seconds into a start: a level
// saved, put back on its straight line (the Xiaomi Pad 5, 12-19: 87 of 2047 to 357, an older VibeOS's level found by a
// GNOME Shell with the old patch 0007, which no image has), and gsd-power's first target if that comes first, to its
// own auto brightness (the same day: 145 to 826, from the level put back). That auto is turned off here before
// anything else, and the shell's sync writes back the level it started with; a level of an older VibeOS's put back
// goes back on the curve, the backlight as it was when it was saved. A level a start found is no one's distance from
// auto's curve (below).
//
// The slider: the shell sets the backlight in proportion to it, and the S10e panel's light is in proportion to its
// level (AOR only), so every level comfortable indoors sat in the slider's first fifth. The backlight now follows the
// slider to the power GAMMA: the owner's night level, 14 of 255, at a fifth of the slider (their ask), the rest of it
// in steps up to the same full brightness as before.
//
// Auto: gsd-power's target is two thirds at whatever light there is when it starts or the slider moves, then follows
// the light's ratio to that, and the shell adds the slider to it as a +-0.5 bias: auto sat bright in a dark room, and
// the slider at its start did not darken it. Now auto moves the slider itself, as on Android: to a level per decade of
// lux, plus the user's distance from it. The first reading after the screen comes on leaves the level as it is
// (owner, 11-20): auto takes its distance from the curve there and follows the light from that point, by easing; the
// user moving the slider with auto on sets a new distance. Both are kept for the next start (persistent state
// DISTANCE_KEY), whose first reading eases to that distance from the curve (to the curve with none kept), unless the
// user has set the brightness since the start: the level a start found is no one's. Only turning auto on starts it
// from its curve, at once (the user asked for it). gsd-power's targets only say when auto is on (the setting, the
// screen on, its sensor claimed), and the shell stays in its manual mode. Nothing moves before a reading has held: at a
// start, as the screen comes on, and when iio-sensor-proxy started again, a reading counts once it has held
// LIGHT_SETTLE_MS. With auto off no reading is followed, and nothing is claimed.
//
// The Xiaomi Pad 5's brightness rose by itself when iio-sensor-proxy crashed (12-19): with the sensor gone the shell's
// own auto brightness was handed gsd-power's last target, which moved the backlight at once. That hand-over is now
// only for a sensor that has read in its vendor's units; a lux sensor's going and coming back leaves the brightness
// where it is. iio-sensor-proxy sends readings only to the clients that claimed the light: gsd-power's claim gave the
// shell none. The shell claims the light itself while auto follows it, and again from a new start of the service
// (gsd-power does not).
//
// A backlight set outside the shell (Settings' slider, through mutter) is the user's: the shade's slider follows it,
// and auto takes it as their distance from its curve. The shell followed it into that monitor's scale only, not into
// the slider the shade shows and auto moves, so the next change of the light put the backlight back where the slider
// was (the Xiaomi Pad 5, 12-19: from 826 to 118 of 2047). Any other writer is logged with the level it set.
//
// A monitor change (another scale, a turn, a display plugged in or out): mutter makes every monitor's backlight
// again, and the shell its scales. On the Tab S5e (owner, 12-05: "if I change screen scale, brightness drops to
// zero") a scale change put the backlight at 5 of 255, an old saved level. A monitor there before a change keeps the
// level it had, whatever set it, through the shell's own sync (so a dim or auto's bias stays as it was, and nothing
// flashes); the backlight read at its bottom is never kept, and is undone when it comes just after a change (a panel
// coming back up). The backlight is never set to 0: the darkest step is 1, as in Settings.
//
// Each change is logged ("vibeos: brightness: ..."): a start, a dim and its end, auto's eases, a level put back after a
// monitor change, a backlight set outside the shell, and the slider's own moves once it has stayed a second.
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
const OUTSIDE_LOG_MS = 1000;    // a backlight set outside the shell: logged once it has stayed this long
const DISTANCE_KEY = 'vibeos-auto-brightness-distance';    // the user's distance from auto's curve (persistent state)
const DISTANCE_SAVE_MS = 1000;  // after it last changed

const SENSOR_BUS = 'net.hadess.SensorProxy';
const SENSOR_PATH = '/net/hadess/SensorProxy';

// a logical monitor's panel, as the levels kept through a monitor change know it: its connector and EDID (if any)
function monitorKey(logicalMonitor) {
    const m = logicalMonitor.get_monitors()[0];
    return [m.get_connector(), m.get_vendor(), m.get_product(), m.get_serial()].map(s => s ?? '').join('|');
}

export class Brightness {
    constructor() {
        this._manager = Main.brightnessManager;
        this._cancellable = new Gio.Cancellable();
        this._levels = new Map();       // monitorKey -> the level it has (kept through a monitor change)
        this._changedAt = 0;            // the last monitor change, monotonic us
        this._restoreIds = new Set();
        this._rebuilding = false;       // the shell making its scales again (a monitor change): no finger on them
        this._outsideId = 0;
        this._sliderId = 0;
        this._outside = false;          // the slider following a backlight set outside the shell (_followOutside)
        this._shellTarget = Object.getOwnPropertyDescriptor(Object.getPrototypeOf(this._manager),
            'autoBrightnessTarget');
        this._gsdTarget = this._manager._abTarget;     // gsd-power's, if it came before VibeOS (_handBack)
        const curveLevels = this._savedCurveLevels();
        this._dropSavedLevels();
        this._handBack();
        this._keepLevels();
        this._patchScales();
        this._curveAgain(curveLevels);
        this._trackScales();
        this._watchDimming();
        this._initAuto();
        // the shell made its scales again (a monitor change)
        this._manager.connectObject('changed', () => {
            this._changedAt = GLib.get_monotonic_time();
            this._patchScales();
            this._restoreLevels();
            this._trackScales();
            this._connectScale();
            this._rebuilding = false;
        }, this);
        const kept = this._kept === null ? 'none kept' : `${this._kept.toFixed(3)}, kept from before`;
        console.log(`vibeos: brightness: started: the backlight kept as it is (${this._raw()}), auto ` +
            `${this._autoOn ? 'on' : 'off'}, the user's distance from its curve: ${kept}`);
    }

    // the first monitor's backlight, as mutter has it: "RAW of MAX"
    _raw(scale = this._manager._monitorScales.values().next().value) {
        const backlight = scale?._getBacklights()[0];
        return backlight ? `${backlight.brightness} of ${backlight.brightnessMax}` : 'no backlight';
    }

    // --- no level saved

    // The shell's store of levels (persistent state 'brightnesses', put back by BrightnessManager at its next start
    // and at each monitor change) is emptied and kept empty: a start takes each backlight as it is. The levels saved
    // before (0.2.5 and earlier) go here too.
    _dropSavedLevels() {
        this._manager._getState = () => [];
        this._manager._setState = () => {};
        if (global.get_persistent_state('a(sssssd)', 'brightnesses'))
            global.set_persistent_state('brightnesses', null);
    }

    // --- a level of VibeOS's put back by the shell

    // The shell puts back a level saved for a monitor as it starts, on its straight line, before VibeOS is there. Only
    // a GNOME Shell with the old patch 0007 finds one for a panel without EDID (the Xiaomi Pad 5's, built 12-05; no
    // image has it), and VibeOS before this one saved its slider's levels there, on its curve: 87 of 2047 saved as
    // 0.166 came back as 357 (12-19). The scales that started from such a level, one between the backlight's steps on
    // the straight line (the shell saves the levels it read itself, which are on them), are found here before the store
    // is emptied, and put back on the curve (_curveAgain): the backlight as it was when the level was saved.
    _savedCurveLevels() {
        const levels = new Map();
        const scales = [...this._manager._monitorScales.values()];
        let saved;
        try {
            saved = this._manager._getSavedBrightnesses(scales.map(scale => scale.monitor));
        } catch (e) {
            console.warn(`vibeos: brightness: the shell's saved levels: ${e.message}`);
            return levels;
        }
        for (const scale of scales) {
            const level = saved.get(scale.monitor);
            const backlight = scale._getBacklights()[0];
            if (!(level >= 0) || !backlight || scale.value !== level)
                continue;
            const {brightnessMin: min, brightnessMax: max} = backlight;
            const line = min + (max - min) * level;
            if (Math.abs(line - Math.round(line)) > 1e-6)
                levels.set(scale, level);
        }
        return levels;
    }

    _curveAgain(levels) {
        for (const [scale, level] of levels) {
            if (this._manager._monitorScales.get(scale.monitor) !== scale)
                continue;
            const before = this._raw(scale);
            this._manager._inhibitUpdates = true;
            scale.value = level;
            this._manager._inhibitUpdates = false;
            scale._scaleChanged = true;
            this._manager._sync({showOSD: false});
            console.log(`vibeos: brightness: ${monitorKey(scale.monitor).split('|')[0]}: the shell had put back a ` +
                `level an older VibeOS saved, ${level.toFixed(3)}, on its straight line (${before}): on the curve ` +
                `again, ${this._raw(scale)}`);
        }
    }

    // --- the shell's own auto brightness, before VibeOS's

    // gsd-power can be running before the shell has enabled its extensions (that takes a start a few seconds): its
    // first target then went to the shell's own auto brightness, which wrote the backlight at once, on its straight
    // line, from the level the shell had started with plus the target less a half (the Xiaomi Pad 5, 12-19: 826 of
    // 2047). That auto is turned off before anything else, and the shell's sync writes back the level it started with.
    _handBack() {
        const target = this._manager._abTarget;
        if (!(target >= 0))
            return;
        const before = this._raw();
        this._shellTarget.set.call(this._manager, -1);
        console.log(`vibeos: brightness: gsd-power's target (${target.toFixed(3)}) had reached the shell's own auto ` +
            `brightness before VibeOS: the backlight from ${before} back to ${this._raw()}, as the shell started`);
    }

    // --- the level kept through a monitor change

    // The shell makes each monitor's scale again at a monitor change (BrightnessManager._monitorsChanged), from the
    // level it finds saved for it, which it writes to the new backlight at once. None is found now: each new scale
    // takes its backlight as mutter has just read it, and one there before gets its level back after (_restoreLevels)
    _keepLevels() {
        this._manager._getSavedBrightnesses = monitors => new Map(monitors.map(monitor => [monitor, -1]));
    }

    // A monitor there before a change: the level it had, set through the shell's own sync, so that the backlight
    // stays as it was, dimmed or not, and moves only if the new one read the panel otherwise (coming back up)
    _restoreLevels() {
        for (const scale of this._manager._monitorScales.values()) {
            const key = monitorKey(scale.monitor);
            const level = this._levels.get(key);
            if (scale._vibeosTracked || level === undefined || Math.abs(scale.value - level) < 1e-6)
                continue;
            const before = this._raw(scale);
            this._manager._inhibitUpdates = true;
            scale.value = level;
            this._manager._inhibitUpdates = false;
            scale._scaleChanged = true;
            this._manager._sync({showOSD: false});
            const after = this._raw(scale);
            if (after !== before) {
                console.log(`vibeos: brightness: ${key.split('|')[0]}: a monitor change read the panel at ${before}: ` +
                    `its level ${level.toFixed(3)} put back (${after})`);
            }
        }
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
            scale.connectObject(
                'notify::value', () => this._levelChanged(scale, key),
                // the shell destroys its scales as it starts making them again: until 'changed', no slider of the
                // user's moves (_onScale)
                'destroy', () => (this._rebuilding = true), this);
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
        // the backlight set outside the shell (Settings' slider through mutter, or written behind mutter's back and
        // read again on its uevent): followed by the slider too, and logged once it has stayed
        if (scale._vibeosReading) {
            this._followOutside();
            this._logOutside(scale, key);
        }
    }

    // The shell's sync follows a backlight read into that monitor's scale only (BrightnessManager._sync): the slider
    // (the shade's, the one auto moves) is set as the sync sets it when a scale moves, to the brightest monitor's level
    // with the others' factors from it. This runs inside that sync, which writes nothing again and leaves the slider's
    // own handler out; auto's (_onScale) takes it as the user's.
    _followOutside() {
        const slider = this._manager.globalScale;
        const scales = [...this._manager._monitorScales.values()];
        if (!slider || scales.length === 0)
            return;
        const max = Math.max(...scales.map(s => s.value));
        if (max > 0.01) {
            for (const scale of scales)
                scale.updateScaleFactor(max);
        }
        this._outside = true;
        try {
            slider.value = max;
        } finally {
            this._outside = false;
        }
    }

    _logOutside(scale, key) {
        if (this._outsideId)
            GLib.source_remove(this._outsideId);
        this._outsideId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, OUTSIDE_LOG_MS, () => {
            this._outsideId = 0;
            console.log(`vibeos: brightness: ${key.split('|')[0]}: the backlight set outside the shell, followed: ` +
                `${this._raw(scale)}`);
            return GLib.SOURCE_REMOVE;
        });
    }

    // outside the shell's sync, which ignores a scale moved while it runs; no move of the user's (_onScale)
    _putBack(scale, level) {
        const id = GLib.idle_add(GLib.PRIORITY_DEFAULT, () => {
            this._restoreIds.delete(id);
            if (this._manager._monitorScales.get(scale.monitor) === scale && scale.value <= BOTTOM) {
                this._setting = true;
                scale.value = level;
                this._setting = false;
            }
            return GLib.SOURCE_REMOVE;
        });
        this._restoreIds.add(id);
    }

    // --- the idle dim

    // gsd-power's idle dim ("Dim the screen", its idle-dim key) is ShellDBus.SetDimming: the shell lowers the
    // backlight through mutter to idle-brightness of the slider at most, and puts it back exactly as the slider has it.
    // Logged here, as it is a change the user's finger did not make
    _watchDimming() {
        const dimming = Object.getOwnPropertyDescriptor(Object.getPrototypeOf(this._manager), 'dimming');
        Object.defineProperty(this._manager, 'dimming', {
            configurable: true,
            get: () => dimming.get.call(this._manager),
            set: v => {
                const was = this._manager._dimmingEnabled;
                dimming.set.call(this._manager, v);
                if (v !== was)
                    console.log(`vibeos: brightness: ${v ? 'dimmed, idle' : 'undimmed'}: ${this._raw()}`);
            },
        });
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
        // the scales took their values before, on the shell's straight line: the backlight as it is, on the curve (the
        // shell's sync then writes it the same value, which mutter does not write again). Never a level saved
        for (const scale of this._manager._monitorScales.values()) {
            scale._currentBacklightBrightness = -1;
            scale.syncWithBacklight();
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
        this._paused = false;       // the screen off at the ear in a call (pause)
        this._luxGoal = -1;          // the slider for the light, -1 until a reading has held
        // the user's distance from it: kept from before for a start (null: none yet), else taken where the first held
        // reading after the screen came on finds the level
        this._kept = global.get_persistent_state('d', DISTANCE_KEY)?.unpack() ?? null;
        this._offset = this._kept ?? 0;
        this._distanceId = 0;
        this._found = true;          // the level is the one the start found: no one's distance (_follow)
        this._target = -1;           // where the slider is easing to
        this._setting = false;
        this._easeId = 0;
        this._lux = null;            // the sensor reads lux (true) or its vendor's units (false); null: not read yet
        this._claimOwner = null;     // the iio-sensor-proxy (its unique name) the light is claimed on, or being claimed
        this._claimSerial = 0;       // a reply to an older claim, or to one let go since, is not this claim's
        this._settled = false;       // a reading of this claim has held LIGHT_SETTLE_MS
        this._settleGoal = -1;       // the reading waiting to hold, as a slider level
        this._settleLux = 0;
        this._settleId = 0;

        // auto turned on starts from its curve; auto turned off follows no reading from then on. The setting written
        // again as it was (a write signals a change all the same) turns nothing on.
        this._fromCurve = false;
        this._power = new Gio.Settings({schema_id: 'org.gnome.settings-daemon.plugins.power'});
        this._autoOn = this._power.get_boolean('ambient-enabled');
        this._power.connectObject('changed::ambient-enabled', () => {
            const on = this._power.get_boolean('ambient-enabled');
            if (on !== this._autoOn)
                this._fromCurve = on;
            this._autoOn = on;
            this._update();
        }, this);

        this._setShellTarget = v => {
            if (this._manager._abTarget !== v)
                this._shellTarget.set.call(this._manager, v);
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
        const auto = this._power.get_boolean('ambient-enabled') && !this._paused;
        this._setShellTarget(auto && this._lux === false ? this._gsdTarget : -1);
        const active = auto && this._lux !== false && this._gsdTarget >= 0;
        if (active !== this._active) {
            this._active = active;
            this._luxGoal = -1;
            this._stopEase();
        }
        this._syncClaim();
    }

    // The screen off at the ear in a call (power.js cover): auto follows no light meanwhile, as with the screen off,
    // and the light is let go. The cheek covers the light sensor beside the proximity sensor: auto's ease down to a
    // dark room's level would write the backlight under the black layer (the S10e's panel takes it as it leaves its low
    // power mode, so the screen came back dim; a panel with its outputs off could light its backlight alone). The level
    // stays as it was, and once the screen is back the first reading that holds takes it from there, as after any
    // screen-on.
    pause(paused) {
        paused = !!paused;
        if (paused === this._paused)
            return;
        this._paused = paused;
        this._update();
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
            this._follow(goal, lux);
            return;
        }
        // the claim's first readings: one counts once it has held LIGHT_SETTLE_MS
        if (this._settleGoal >= 0 && Math.abs(goal - this._settleGoal) < LUX_HYSTERESIS)
            return;
        this._settleGoal = goal;
        this._settleLux = lux;
        if (this._settleId)
            GLib.source_remove(this._settleId);
        this._settleId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, LIGHT_SETTLE_MS, () => {
            this._settleId = 0;
            this._settled = true;
            this._follow(this._settleGoal, this._settleLux);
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

    // Auto's level for the light: the slider at GOAL (LUX's place on the curve) plus the user's distance from it
    _follow(goal, lux) {
        if (!this._active || !this._scale)
            return;
        const level = this._scale.value;
        const light = `${lux < 10 ? lux.toFixed(1) : Math.round(lux)} lux`;
        // The first reading that has held since the screen came on leaves the level as it is (owner, 11-20): auto
        // takes its distance from the curve here and follows the light from this point. The level a start found is
        // no one's (the shell can have written the backlight before VibeOS took it over: the Xiaomi Pad 5, 12-19,
        // 87 of 2047 to 357, which auto took as the user's +0.19): unless the user has set it since, the first reading
        // after a start eases to the user's distance kept from before, or to the curve with none kept. Only turning
        // auto on starts it from the curve, at once. After iio-sensor-proxy started again a reading is a change of
        // the light from the one before it went.
        if (this._luxGoal < 0) {
            this._luxGoal = goal;
            const found = this._found;
            this._found = false;
            if (this._fromCurve) {
                this._fromCurve = false;
                this._setDistance(0);
                console.log(`vibeos: brightness: auto turned on: the light held at ${light}: the level from ` +
                    `${level.toFixed(3)} (${this._raw()}) to its curve, ${goal.toFixed(3)}`);
                this._easeTo(goal, true);
                return;
            }
            if (found) {
                const target = Math.clamp(goal + this._offset, 0, 1);
                const kept = this._kept === null ? 'none kept: its curve' : `the user's distance ` +
                    `${this._offset.toFixed(3)}, kept from before`;
                if (Math.abs(target - level) < EASE_DONE) {
                    console.log(`vibeos: brightness: auto: the light held at ${light} after the start: the level ` +
                        `kept at ${level.toFixed(3)} (${this._raw()}), auto's ${goal.toFixed(3)} plus ${kept}`);
                    return;
                }
                console.log(`vibeos: brightness: auto: the light held at ${light} after the start: the level found, ` +
                    `${level.toFixed(3)} (${this._raw()}), is no one's: easing to ${target.toFixed(3)}, auto's ` +
                    `${goal.toFixed(3)} plus ${kept}`);
                this._easeTo(target, false);
                return;
            }
            this._setDistance(level - goal);
            console.log(`vibeos: brightness: auto: the light held at ${light}: the level kept at ${level.toFixed(3)} ` +
                `(${this._raw()}), the user's distance from auto's ${this._offset.toFixed(3)}`);
            return;
        }
        if (Math.abs(goal - this._luxGoal) < LUX_HYSTERESIS)
            return;
        // the light changed: eased
        this._luxGoal = goal;
        const target = Math.clamp(goal + this._offset, 0, 1);
        if (Math.abs(target - level) >= EASE_DONE) {
            console.log(`vibeos: brightness: auto: ${light}: easing from ${level.toFixed(3)} (${this._raw()}) to ` +
                `${target.toFixed(3)}, the user's distance ${this._offset.toFixed(3)}`);
        }
        this._easeTo(target, false);
    }

    // the user moved the slider (the shade's, a key, Settings' through mutter): auto keeps that distance from its
    // curve from now on, and for the next start. Before a reading has held, the first one takes it from where they
    // left the slider, also just after auto was turned on or the shell started. A backlight set outside the shell
    // leaves the level a start found no one's: the shell's own writes from before VibeOS took it over can be read back
    // so (mutter reads the backlight again on its uevent), and Settings is not open seconds into a start.
    _onScale() {
        if (this._setting || this._rebuilding)
            return;
        if (!this._outside) {
            this._logSlider();
            this._found = false;
        }
        if (!this._active)
            return;
        this._stopEase();
        if (this._luxGoal < 0)
            this._fromCurve = false;
        else
            this._setDistance(this._scale.value - this._luxGoal);
    }

    // the user's distance from auto's curve, kept for the next start once it has stayed DISTANCE_SAVE_MS
    _setDistance(v) {
        this._offset = v;
        if (this._distanceId)
            GLib.source_remove(this._distanceId);
        this._distanceId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, DISTANCE_SAVE_MS, () => {
            this._distanceId = 0;
            this._saveDistance();
            return GLib.SOURCE_REMOVE;
        });
    }

    _saveDistance() {
        if (this._kept === this._offset)
            return;
        this._kept = this._offset;
        global.set_persistent_state(DISTANCE_KEY, new GLib.Variant('d', this._offset));
    }

    // a finger's move on the shell's slider (or a key's): one line once the slider has stayed OUTSIDE_LOG_MS
    _logSlider() {
        if (this._sliderId)
            GLib.source_remove(this._sliderId);
        this._sliderId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, OUTSIDE_LOG_MS, () => {
            this._sliderId = 0;
            console.log(`vibeos: brightness: the slider moved to ${this._scale?.value.toFixed(3)}: ${this._raw()}`);
            return GLib.SOURCE_REMOVE;
        });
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
        for (const id of [this._outsideId, this._sliderId]) {
            if (id)
                GLib.source_remove(id);
        }
        this._outsideId = this._sliderId = 0;
        if (this._distanceId) {
            GLib.source_remove(this._distanceId);
            this._distanceId = 0;
            this._saveDistance();
        }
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
        delete this._manager.dimming;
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
