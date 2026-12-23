// A charger plugged in or out while the screen is off (plug-asleep.sh runs it on copies of power.js whose GNOME Shell
// imports are stand-ins; ARGV[0]: "phone", or "tablet" for the copy with units.js's TABLET).
//
// mutter is a stand-in for what power.js meets of it: org.gnome.Mutter.DisplayConfig's PowerSaveMode on the test's bus
// (asked for the value it has, nothing happens, as with a gdbus-codegen skeleton; with power_save_blocked, anything but
// "on" is refused and the value put back, patches/mutter/0002), MetaMonitorManager's power-save-mode-changed, emitted
// inside the request, after the stage's own reaction, and the stage's one view: "on" queues a frame at Clutter's redraw
// priority, and the first frame drawn with the outputs on lights the panel (the mode set); "off" darkens it at once.
// ClutterFrameClock's inhibit holds the frames back. gnome-settings-daemon's power plugin (51.0) is another connection on
// the bus: its idle mode goes to blank (the outputs off) at org.gnome.ScreenSaver's ActiveChanged true, and while it is
// blank a charger in or out turns the outputs on for POWER_UP_TIME_ON_AC (up_client_on_battery_cb's temporary unidle,
// 15 s there, 2 s here), as any input does (idle_became_active_cb) and a resume (handle_resume_actions). Its other rules
// change nothing here (no idle inhibitor, the lid open, the session active).
//
// A charger in or out with the screen off lights nothing, whichever the charging theme (owner, 12-23: "phone should not
// react with screen, only the gnome sound"): no animation plays then. On the lit lock screen it still plays over it.
//
//   tablet   (the Xiaomi Pad 5: no low power mode, a wake floor, the screen saver told only after it) unplugged asleep,
//            with only gnome-settings-daemon seeing it (a full battery, 12-22) or the shell too: the panel stays dark,
//            and Power then lights it at once; plugged in asleep with the charging theme "none", "vibeos" (the ring) or
//            "oneui" (the bar): no animation, dark whatever gnome-settings-daemon does; plugged in just after the
//            screen went off: dark within the wake floor and after it; a resume, a volume key: dark; Power while the
//            outputs are being put back: awake and lit
//   phone    the POCO (no low power mode, the theme "vibeos" as on the owner's): unplugged and plugged in asleep, with
//            the ring or the bar picked, a resume, a volume key: no animation, dark; the lock screen lit: the animation
//            over it, then gone; unlocked: none; the AOD on a charger: lit while plugged in, dark from the unplug on;
//            the S10e (a low power mode, the AOD on): its outputs are never turned off or on, and a charger in or out
//            changes nothing, its low power mode neither
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import System from 'system';

const DEVICE = ARGV[0];
const TABLET = DEVICE === 'tablet';
const dir = TABLET ? './q' : './p';

let failed = 0;
function check(name, ok, detail = '') {
    print(ok ? 'PASS' : 'FAIL', `${DEVICE}: ${name}`, detail);
    if (!ok)
        failed++;
}

// under emulation every time is four times as long (plug-asleep.sh), the waits here too
const SLOW = GLib.getenv('VIBEOS_TEST_EMULATED') ? 4 : 1;
const wait = ms => new Promise(resolve => GLib.timeout_add(GLib.PRIORITY_DEFAULT, ms * SLOW, () => {
    resolve();
    return GLib.SOURCE_REMOVE;
}));

const ON = 0;
const OFF = 3;
// CLUTTER_PRIORITY_REDRAW, the frame clock's
const REDRAW = GLib.PRIORITY_HIGH_IDLE + 50;
// gnome-settings-daemon's POWER_UP_TIME_ON_AC (15 s), shortened
const UNIDLE_MS = 2000;
// beyond a tablet's wake floor (1.5 s), when it has told the screen saver
const PAST_FLOOR_MS = 1800;
// a stand-in's round trips, and a frame, with room to spare
const SETTLE_MS = 300;

// --- mutter

// the stage's one view's frame clock
const clock = {
    held: 0, pending: false, id: 0,
    schedule() {
        if (this.held) {
            this.pending = true;
            return;
        }
        if (!this.id) {
            this.id = GLib.idle_add(REDRAW, () => {
                this.id = 0;
                mutter.frame();
                return GLib.SOURCE_REMOVE;
            });
        }
    },
    inhibit() {
        if (this.held++ === 0 && this.id) {
            GLib.source_remove(this.id);
            this.id = 0;
            this.pending = true;
        }
    },
    uninhibit() {
        if (this.held === 0)
            throw new Error('a frame clock let go that was not held');
        if (--this.held === 0 && this.pending) {
            this.pending = false;
            this.schedule();
        }
    },
};
// GJS has a frame clock only as a ClutterTimeline's frame-clock property: the clock of the view its actor is on (the
// stage's one view here), none for an actor on no stage
const layer = {};
globalThis.global = {stage: {}};
const Timeline = class {
    constructor({actor}) {
        this.frame_clock = actor === layer || actor === global.stage ? clock : null;
    }
};

const mutter = {
    // the D-Bus property's value, the outputs' mode, power_save_blocked, the panel lit; each time it lit, what the
    // test called that moment; the mode's changes; power-save-mode-changed's handlers
    skeleton: ON, mode: ON, blocked: true, lit: true, lits: [], litAt: 0, changes: 0, handlers: [], moment: '',
    reset(moment) {
        Object.assign(this, {skeleton: ON, mode: ON, blocked: true, lit: true, lits: [], litAt: 0, changes: 0,
            handlers: [], moment});
        if (clock.id)
            GLib.source_remove(clock.id);
        Object.assign(clock, {held: 0, pending: false, id: 0});
    },
    // a request on D-Bus for a mode (power_save_mode_changed, meta_monitor_manager_set_power_save_mode)
    request(mode) {
        if (mode === this.skeleton)
            return;
        this.skeleton = mode;
        if (this.blocked && mode !== ON) {
            this.skeleton = this.mode;
            return;
        }
        if (mode === this.mode)
            return;
        this.mode = mode;
        this.changes++;
        // the stage and the renderer first (meta_stage_new and the renderer connect before the shell does)
        if (mode === ON)
            clock.schedule();
        else
            this.lit = false;
        for (const h of [...this.handlers])
            h.fn();
    },
    frame() {
        if (this.mode === ON && !this.lit) {
            this.lit = true;
            this.litAt = GLib.get_monotonic_time();
            this.lits.push(this.moment);
        }
    },
};
// MetaMonitorManager, as power.js uses it
const monitors = {
    get power_save_blocked() {
        return mutter.blocked;
    },
    set power_save_blocked(blocked) {
        mutter.blocked = blocked;
    },
    connectObject(name, fn, owner) {
        mutter.handlers.push({name, fn, owner});
    },
    disconnectObject(owner) {
        mutter.handlers = mutter.handlers.filter(h => h.owner !== owner);
    },
};
const DISPLAY_CONFIG_IFACE = `<node>
  <interface name="org.gnome.Mutter.DisplayConfig">
    <property name="PowerSaveMode" type="i" access="readwrite"/>
  </interface>
</node>`;
const displayConfig = Gio.DBusExportedObject.wrapJSObject(DISPLAY_CONFIG_IFACE, {
    get PowerSaveMode() {
        return mutter.skeleton;
    },
    set PowerSaveMode(mode) {
        mutter.request(mode);
    },
});

// --- gnome-settings-daemon's power plugin

const MODES = ['normal', 'dim', 'blank', 'sleep'];
const gsd = {
    bus: null, active: false, mode: 'normal', previous: 'normal', unidleId: 0, userWatch: false, asked: [],
    reset() {
        if (this.unidleId)
            GLib.source_remove(this.unidleId);
        Object.assign(this, {active: false, mode: 'normal', previous: 'normal', unidleId: 0, userWatch: false,
            asked: []});
    },
    // set_power_saving_mode: gsd_display_config_set_power_save_mode, a property set on its proxy
    setPowerSave(mode) {
        this.asked.push(mode);
        this.bus.call('org.gnome.Mutter.DisplayConfig', '/org/gnome/Mutter/DisplayConfig',
            'org.freedesktop.DBus.Properties', 'Set',
            new GLib.Variant('(ssv)', ['org.gnome.Mutter.DisplayConfig', 'PowerSaveMode', new GLib.Variant('i', mode)]),
            null, Gio.DBusCallFlags.NONE, -1, null, null);
    },
    // idle_set_mode
    setMode(mode) {
        if (MODES.indexOf(mode) <= MODES.indexOf(this.mode) && mode !== 'normal')
            return;
        if (mode !== 'normal')
            this.userWatch = true;
        if (mode === 'blank')
            this.setPowerSave(OFF);
        else if (mode === 'normal')
            this.setPowerSave(ON);
        this.mode = mode;
    },
    // set_temporary_unidle_on_ac
    unidle(enable) {
        if (!enable) {
            if (this.unidleId)
                GLib.source_remove(this.unidleId);
            this.unidleId = 0;
            return;
        }
        if (this.unidleId) {
            GLib.source_remove(this.unidleId);
        } else {
            this.previous = this.mode;
            this.setMode('normal');
        }
        this.unidleId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, UNIDLE_MS * SLOW, () => {
            this.unidleId = 0;
            this.setMode(this.previous);
            return GLib.SOURCE_REMOVE;
        });
    },
    // update_temporary_unidle_on_ac
    updateUnidle() {
        this.unidle(this.unidleId !== 0 || this.mode === 'blank' || this.mode === 'dim');
    },
    // up_client_on_battery_cb: UPower's OnBattery changed
    onBattery() {
        this.updateUnidle();
    },
    // idle_became_active_cb: an input, once the idle mode has left normal
    input() {
        if (!this.userWatch)
            return;
        this.userWatch = false;
        this.unidle(false);
        this.setMode('normal');
    },
    // handle_resume_actions
    resume() {
        this.setPowerSave(ON);
    },
    // handle_screensaver_active
    activeChanged(active) {
        if (active === this.active)
            return;
        this.active = active;
        if (active)
            this.setMode('blank');
    },
};

// --- the shell

let Power, State, MiuiCharge, OneUiCharge, look;

// a Power as far as sleeping, waking and a charger look at it: power.js's own _outputsOff, _setActive, its
// org.gnome.ScreenSaver (the test's bus) and its power save watch, against the stand-in mutter; the panel's low power
// mode and the AOD go into .did
function makePower({hasLowPower, plugged, aod = false}) {
    const p = Object.create(Power.prototype);
    const did = [];
    Object.assign(p, {
        _state: State.AWAKE, _sleptAt: 0, _wokeAt: 0, _besideTv: false, _lockId: 0, _menu: null, doublePress: null,
        _keyguard: {showing: false, ownsShellLock: true, lock() {}, tvShown: () => false, wokeUp() {}},
        _vibeos: {get_boolean: key => key === 'aod' ? aod : true},
        _panel: {hasLowPower, lowPower: on => did.push(`lpm ${on}`), wakeGesture() {}},
        _aod: {visible: false, prepare() {}, shown: () => did.push('aod'), hidden() {}},
        _charge: new MiuiCharge(), _chargeBar: new OneUiCharge(), _chargeNow: null, _chargeOver: false,
        _system: {battery: {plugged, level: 50}}, _plugged: plugged, _plugWaitId: 0,
        layer, _fadeAnim: null, _monitors: monitors, _framesHeld: null, _framesDark: false, _holdId: 0, _modeCheck: 0,
        _putBack: false, _offAt: 0, _activeId: 0, _wakeWaitId: 0,
        _fit() {}, _syncTimeout() {},
        // the black layer up and down (over the lock screen, for a charging animation)
        _showLayer: () => did.push('layer up'), _hideLayer: () => did.push('layer down'),
        // the sleep's fade ends at once
        _fade(to, duration, interpolator, onDone) {
            onDone?.();
        },
    });
    p.did = did;
    p._exportScreenSaver();
    p._watchPowerSave();
    return p;
}

// done with a Power: none of its timers left to run into the next one's
function retire(p) {
    p._destroyed = true;
    for (const id of ['_activeId', '_wakeWaitId', '_plugWaitId', '_holdId']) {
        if (p[id])
            GLib.source_remove(p[id]);
        p[id] = 0;
    }
    p._charge.stop();
    p._chargeBar.stop();
    monitors.disconnectObject(p);
}

// a fresh shell, mutter and gnome-settings-daemon, awake with the screen lit
function start(moment, opts) {
    mutter.reset(moment);
    gsd.reset();
    return makePower(opts);
}

// the charger in or out: what the shell sees (its battery's plugged; nothing with a full battery, whose state stays
// "discharging" on the Xiaomi Pad 5) and gnome-settings-daemon's OnBattery a little later, as UPower tells each
async function charger(p, plugged, {shellSees = true, gsdAfter = 50} = {}) {
    if (shellSees) {
        p._system.battery.plugged = plugged;
        p._syncPlugged();
    }
    await wait(gsdAfter);
    gsd.onBattery();
}

const dark = () => !mutter.lit && mutter.mode === OFF;
const lits = () => JSON.stringify(mutter.lits);

async function tablet() {
    // the owner's case (12-22): the screen off with Power, the floor over, the cable out; a full battery, so the shell
    // sees nothing of it and gnome-settings-daemon alone does
    let p = start('asleep', {hasLowPower: false, plugged: true});
    p.goToSleep('power');
    await wait(PAST_FLOOR_MS);
    check('asleep past the floor: the screen saver active, gnome-settings-daemon blank, the panel dark',
        p.GetActive() && gsd.mode === 'blank' && dark(), `${gsd.mode} ${mutter.mode} ${mutter.lit}`);
    await charger(p, false, {shellSees: false});
    await wait(SETTLE_MS);
    check('unplugged asleep, only gnome-settings-daemon seeing it: it asked for the outputs on',
        gsd.asked.includes(ON) && gsd.unidleId !== 0, JSON.stringify(gsd.asked));
    check('... and the panel stayed dark: put back off before a frame', dark() && mutter.lits.length === 0 &&
        clock.held === 0, `lit at ${lits()}, mode ${mutter.mode}, held ${clock.held}`);
    await wait(UNIDLE_MS);
    check('... and after its unidle ran out: dark still', dark() && mutter.lits.length === 0 && gsd.mode === 'blank',
        `${lits()} ${gsd.mode}`);
    mutter.moment = 'woken';
    p.wakeUp('power');
    check('Power then: no wait for the floor (the panel had stayed off)', p.interactive && !p._wakeWaitId);
    await wait(SETTLE_MS);
    check('Power then: lit', mutter.lit && mutter.mode === ON && lits() === '["woken"]', lits());
    retire(p);

    // the same with the shell seeing the unplug too (the AOD off: black either way)
    p = start('asleep', {hasLowPower: false, plugged: true});
    p.goToSleep('power');
    await wait(PAST_FLOOR_MS);
    await charger(p, false);
    await wait(SETTLE_MS + UNIDLE_MS);
    check('unplugged asleep, the shell seeing it too: dark throughout', dark() && mutter.lits.length === 0 &&
        p.did.every(d => d !== 'lpm false'), `${lits()} ${p.did.join(', ')}`);
    retire(p);

    // plugged in asleep, whichever charging theme: no animation, and nothing lights, gnome-settings-daemon's "on"
    // coming at once or later (owner, 12-23: only the sound)
    for (const [theme, gsdAfter] of [['none', 50], ['vibeos', 50], ['oneui', 600]]) {
        look.charge = theme;
        p = start('asleep', {hasLowPower: false, plugged: false});
        p.goToSleep('power');
        await wait(PAST_FLOOR_MS);
        await charger(p, true, {gsdAfter});
        await wait(SETTLE_MS);
        check(`plugged in asleep, the theme "${theme}": no animation, dark, though gnome-settings-daemon asked for on`,
            p._charge.plays + p._chargeBar.plays === 0 && dark() && mutter.lits.length === 0 &&
            gsd.asked.includes(ON) && p.did.every(d => d !== 'lpm false'),
            `${lits()} ${JSON.stringify(gsd.asked)} ${p.did.join(', ')}`);
        await wait(UNIDLE_MS);
        check('... and dark after its unidle ran out', dark() && mutter.lits.length === 0, lits());
        retire(p);
    }

    // plugged in just after the screen went off: nothing within the wake floor, and nothing once it is over
    look.charge = 'vibeos';
    p = start('the floor', {hasLowPower: false, plugged: false});
    p.goToSleep('power');
    await wait(200);
    await charger(p, true);
    await wait(800);
    check('plugged in 0.2 s after the screen went off: no animation within the floor, dark', mutter.lits.length === 0 &&
        p._charge.plays === 0 && dark(), lits());
    await wait(PAST_FLOOR_MS);
    check('... nor after it: dark', p._charge.plays === 0 && dark() && mutter.lits.length === 0, lits());
    retire(p);

    // plugged in and out within the floor: no animation, dark
    p = start('the floor', {hasLowPower: false, plugged: false});
    p.goToSleep('power');
    await wait(200);
    p._system.battery.plugged = true;
    p._syncPlugged();
    await wait(200);
    p._system.battery.plugged = false;
    p._syncPlugged();
    await wait(PAST_FLOOR_MS);
    check('plugged in and out within the floor: no animation, dark', p._charge.plays === 0 && dark() &&
        mutter.lits.length === 0, lits());
    retire(p);

    // gnome-settings-daemon's other "on"s while asleep: a resume, a volume key
    p = start('asleep', {hasLowPower: false, plugged: false});
    p.goToSleep('power');
    await wait(PAST_FLOOR_MS);
    gsd.resume();
    await wait(SETTLE_MS);
    check('a resume (gnome-settings-daemon\'s outputs on): dark', dark() && mutter.lits.length === 0, lits());
    gsd.input();
    await wait(SETTLE_MS);
    check('a volume key (its outputs on at an input): dark', dark() && mutter.lits.length === 0 &&
        gsd.asked.filter(m => m === ON).length === 2, `${lits()} ${JSON.stringify(gsd.asked)}`);
    retire(p);

    // Power pressed as gnome-settings-daemon's "on" lands, before it is put back: awake and lit, and it stays so
    p = start('asleep', {hasLowPower: false, plugged: false});
    p.goToSleep('power');
    await wait(PAST_FLOOR_MS);
    mutter.handlers.push({fn: () => {
        mutter.handlers.pop();
        mutter.moment = 'woken';
        p.wakeUp('power');
    }});
    await charger(p, true, {shellSees: false});
    await wait(SETTLE_MS);
    check('Power as gnome-settings-daemon\'s "on" lands: awake and lit', p.interactive && mutter.lit &&
        mutter.mode === ON && lits() === '["woken"]' && clock.held === 0, `${lits()} ${mutter.mode} ${clock.held}`);
    await wait(UNIDLE_MS);
    check('... and lit still once its unidle ran out (its blank refused while awake)', mutter.lit &&
        mutter.mode === ON, `${mutter.mode}`);
    retire(p);

    await lockScreenLit('tablet');
}

// the lock screen lit (woken, not unlocked): a charger in plays the animation over it, the layer up for it and gone
// once it is over, the outputs as they were; with the theme "none", or unlocked, nothing
async function lockScreenLit(name) {
    look.charge = 'vibeos';
    const p = start('lit', {hasLowPower: false, plugged: false});
    p._keyguard.showing = true;
    await charger(p, true);
    check(`${name}, the lock screen lit, plugged in: the ring over it`, p._charge.plays === 1 && p._chargeOver &&
        p.did.includes('layer up'), p.did.join(', '));
    await wait(600);
    check('... and the layer gone once it is over', !p._chargeOver && !p._charge.playing &&
        p.did[p.did.length - 1] === 'layer down', p.did.join(', '));
    await charger(p, false);
    look.charge = 'none';
    p.did.length = 0;
    await charger(p, true);
    check('... the theme "none": nothing', p._charge.plays === 1 && p._chargeBar.plays === 0 && p.did.length === 0,
        p.did.join(', '));
    await charger(p, false);
    look.charge = 'oneui';
    p._keyguard.showing = false;
    await charger(p, true);
    check('... unlocked, the theme "oneui": nothing', p._chargeBar.plays === 0 && p.did.length === 0,
        p.did.join(', '));
    await wait(SETTLE_MS);
    check('... the panel lit throughout, its outputs never changed', mutter.lit && mutter.mode === ON &&
        mutter.changes === 0 && mutter.lits.length === 0, `${mutter.changes} ${lits()}`);
    retire(p);
}

async function phone() {
    // the POCO: no low power mode, the screen saver active at once; the AOD off, the charging theme "vibeos" (the
    // owner's, 12-23)
    look.charge = 'vibeos';
    let p = start('asleep', {hasLowPower: false, plugged: true});
    p.goToSleep('power');
    await wait(SETTLE_MS);
    check('POCO asleep: gnome-settings-daemon blank, the panel dark', gsd.mode === 'blank' && dark(),
        `${gsd.mode} ${mutter.mode}`);
    await charger(p, false);
    await wait(SETTLE_MS);
    check('POCO unplugged asleep: gnome-settings-daemon asked for on, the panel dark', gsd.asked.includes(ON) &&
        dark() && mutter.lits.length === 0, `${lits()} ${JSON.stringify(gsd.asked)}`);
    await wait(UNIDLE_MS);
    await charger(p, true);
    await wait(SETTLE_MS);
    check('POCO plugged in asleep, the theme "vibeos": no ring, dark', p._charge.plays === 0 && dark() &&
        mutter.lits.length === 0 && p.did.every(d => d !== 'lpm false'), `${lits()} ${p.did.join(', ')}`);
    await wait(UNIDLE_MS);
    check('... and dark after gnome-settings-daemon\'s unidle ran out', dark() && mutter.lits.length === 0, lits());
    look.charge = 'oneui';
    await charger(p, false);
    await wait(SETTLE_MS + UNIDLE_MS);
    await charger(p, true);
    await wait(SETTLE_MS + UNIDLE_MS);
    check('POCO out and in again asleep, the theme "oneui": no bar, dark', p._chargeBar.plays === 0 && dark() &&
        mutter.lits.length === 0, lits());
    gsd.resume();
    await wait(SETTLE_MS);
    gsd.input();
    await wait(SETTLE_MS);
    check('POCO, a resume and a volume key: dark', dark() && mutter.lits.length === 0, lits());
    mutter.moment = 'woken';
    p.wakeUp('power');
    await wait(SETTLE_MS);
    check('POCO, Power: lit', mutter.lit && lits() === '["woken"]', lits());
    retire(p);

    // the POCO with the AOD on: lit on a charger (the AOD), dark again once unplugged
    p = start('asleep', {hasLowPower: false, plugged: false, aod: true});
    p.goToSleep('power');
    await wait(SETTLE_MS);
    mutter.moment = 'the AOD';
    await charger(p, true);
    await wait(SETTLE_MS + UNIDLE_MS);
    check('POCO, the AOD on, plugged in asleep: the AOD lit, and it stays so past gnome-settings-daemon\'s unidle',
        p.aodShowing && mutter.lit && lits() === '["the AOD"]', lits());
    mutter.moment = 'unplugged';
    await charger(p, false);
    await wait(SETTLE_MS + UNIDLE_MS);
    check('POCO, the AOD on, unplugged asleep: black, the panel dark', !p.aodShowing && dark() &&
        lits() === '["the AOD"]', lits());
    retire(p);

    await lockScreenLit('POCO');

    // the S10e: a low power mode, the outputs never off; gnome-settings-daemon's blank refused, its "on" changes
    // nothing. The AOD on and the ring picked: the AOD stays at its few nits, no animation lights the panel
    look.charge = 'vibeos';
    p = start('asleep', {hasLowPower: true, plugged: false, aod: true});
    p.goToSleep('power');
    await wait(SETTLE_MS);
    p.did.length = 0;
    await charger(p, true);
    await wait(SETTLE_MS);
    await charger(p, false);
    await wait(SETTLE_MS + UNIDLE_MS);
    check('S10e: a charger in and out asleep changes neither the outputs nor the low power mode, no ring',
        p.state === State.DOZING && mutter.changes === 0 && mutter.mode === ON && p.did.length === 0 &&
        p._charge.plays === 0 && gsd.asked.includes(OFF),
        `${mutter.changes} ${p.did.join(', ')} ${JSON.stringify(gsd.asked)}`);
    retire(p);
}

const loop = new GLib.MainLoop(null, false);
(async () => {
    ({Power, State} = await import(`${dir}/power.js`));
    ({MiuiCharge} = await import(`${dir}/chargemiui.js`));
    ({OneUiCharge} = await import(`${dir}/chargeoneui.js`));
    ({look} = await import(`${dir}/shellthemes.js`));
    (await import(`${dir}/shell.js`)).Clutter.Timeline = Timeline;
    // mutter on the session's connection, as the shell's own; gnome-settings-daemon on one of its own
    displayConfig.export(Gio.DBus.session, '/org/gnome/Mutter/DisplayConfig');
    Gio.bus_own_name_on_connection(Gio.DBus.session, 'org.gnome.Mutter.DisplayConfig', Gio.BusNameOwnerFlags.NONE,
        null, null);
    gsd.bus = Gio.DBusConnection.new_for_address_sync(Gio.dbus_address_get_for_bus_sync(Gio.BusType.SESSION, null),
        Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION, null, null);
    gsd.bus.signal_subscribe(null, 'org.gnome.ScreenSaver', null, '/org/gnome/ScreenSaver', null,
        Gio.DBusSignalFlags.NONE, (_c, _sender, _path, _iface, signal, params) => {
            if (signal === 'ActiveChanged')
                gsd.activeChanged(params.deepUnpack()[0]);
            else if (signal === 'WakeUpScreen')
                gsd.updateUnidle();
        });
    for (let i = 0; i < 50; i++) {
        const [owned] = (await new Promise((resolve, reject) => gsd.bus.call('org.freedesktop.DBus',
            '/org/freedesktop/DBus', 'org.freedesktop.DBus', 'NameHasOwner',
            new GLib.Variant('(s)', ['org.gnome.Mutter.DisplayConfig']), null, Gio.DBusCallFlags.NONE, -1, null,
            (c, res) => {
                try {
                    resolve(c.call_finish(res));
                } catch (e) {
                    reject(e);
                }
            }))).deepUnpack();
        if (owned)
            break;
        await wait(20);
    }
    if (TABLET)
        await tablet();
    else
        await phone();
})().catch(e => {
    failed++;
    logError(e);
}).finally(() => loop.quit());
loop.run();
print(failed ? `${DEVICE}: ${failed} FAILED` : `${DEVICE}: all passed`);
System.exit(failed ? 1 : 0);
