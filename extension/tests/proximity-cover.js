// power.js's cover() (proximity.sh runs this on a copy whose GNOME Shell imports are stand-ins): the screen off at the
// ear and back, on a panel with a low power mode (the S10e's) and one without (the POCO's: its outputs off), a sleep
// taking it over, a charger plugged in, the AOD, a TV beside the phone. The Power is power.js's own prototype with
// stand-ins for what it reaches (the layer, the panel, the AOD, the keyguard, the brightness), as power-keys.js
// builds it; nothing draws.
import System from 'system';

import {modal} from './main.js';
import {Power} from './power.js';

let failed = 0;
function check(what, got, want) {
    const ok = JSON.stringify(got) === JSON.stringify(want);
    if (!ok)
        failed++;
    print(`${ok ? 'ok  ' : 'FAIL'} ${what}${ok ? '' : `: ${JSON.stringify(got)}, not ${JSON.stringify(want)}`}`);
}

// @lowPower: the panel has a low power mode (the S10e) or not (the POCO); @aod: vibeos.Shell aod; @locked: the lock
// screen up (a call over it); @tv: a TV beside the phone
function phone({lowPower = true, aod = false, locked = false, tv = false, asleep = false} = {}) {
    const did = [];
    const layer = {
        visible: false, opacity: 0,
        show() {
            this.visible = true;
        },
        hide() {
            this.visible = false;
        },
        set_position() {},
        set_size() {},
    };
    const power = Object.create(Power.prototype);
    Object.assign(power, {
        layer, did,
        _state: asleep ? 'asleep' : 'awake', _covered: false, _destroyed: false, _besideTv: false, _grab: null,
        _fadeAnim: null, _chargeOver: false, _plugged: false, _lockId: 0, _wokeAt: 0, _sleptAt: 0,
        _modeCheck: 0, _putBack: false, _framesHeld: null, _holdId: 0, coveredPress: null,
        _keyguard: {
            showing: locked,
            tvShown: () => tv,
            lock: () => did.push('lock'),
        },
        _menu: {closeNow: () => did.push('menu closed')},
        _panel: {
            hasLowPower: lowPower,
            lowPower: on => did.push(`lowPower ${on}`),
            wakeGesture: () => {},
        },
        _aod: {visible: false, fit() {}, prepare() {}, shown: () => did.push('aod shown'), hidden() {}},
        _charge: {stop() {}, play: () => did.push('charge played')},
        _chargeBar: {stop() {}, play: () => did.push('charge played')},
        _system: {battery: {plugged: false, level: 50}, pauseAutoBrightness: on => did.push(`brightness paused ${on}`)},
        _vibeos: {get_boolean: key => (key === 'aod' ? aod : key === 'double-tap-wake')},
        _monitors: {power_save_blocked: true},
        doublePress: null,
        emit: () => {},
    });
    power._setPowerSave = mode => did.push(`power save ${mode}`);
    power._setActive = active => did.push(`screensaver ${active}`);
    // mutter's idle monitor: its watches, the time since the last input (none at the ear) at @idle; the session's
    // screen timeout 30 s
    let nextWatch = 0;
    Object.assign(power, {
        watches: new Map(), idle: 0, _idleWatch: 0, _inhibited: false, _docked: false,
        _session: {get_uint: key => (key === 'idle-delay' ? 30 : 0)},
    });
    power._idleMonitor = {
        get_idletime: () => power.idle,
        add_idle_watch: (ms, fn) => {
            power.watches.set(++nextWatch, {ms, fn});
            return nextWatch;
        },
        remove_watch: id => power.watches.delete(id),
    };
    power._releaseFrames = () => {};
    return power;
}

// ---- a panel with a low power mode: the Galaxy S10e
let p = phone();
p.cover(true, 'near');
check('S10e at the ear: black over the screen, its grab up, the shell awake and covered',
    [p.layer.visible, p.layer.opacity, modal.length, p.interactive, p.covered], [true, 255, 1, true, true]);
check('... the panel in its low power mode, auto brightness paused; no lock, no screen saver, no outputs off',
    p.did, ['menu closed', 'brightness paused true', 'lowPower true']);
p.did.length = 0;
p.cover(true, 'near');
check('near again: nothing more', [p.did, modal.length], [[], 1]);
p.cover(false, 'far');
check('far: the panel out of its low power mode, auto brightness back, the layer and its grab gone',
    [p.did, p.layer.visible, p.layer.opacity, modal.length, p.covered],
    [['lowPower false', 'brightness paused false'], false, 0, 0, false]);

// ---- a panel without one: the POCO's outputs off for real, and on again
p = phone({lowPower: false});
p.cover(true, 'near');
check('POCO at the ear: the outputs off (power save 3), mutter\'s block off for it',
    [p.did.filter(d => d.startsWith('power save')), p._monitors.power_save_blocked, modal.length],
    [['power save 3'], false, 1]);
p.did.length = 0;
p.cover(false, 'far');
check('POCO back: the outputs on (power save 0), blocked again, the grab gone',
    [p.did.filter(d => d.startsWith('power save')), p._monitors.power_save_blocked, modal.length],
    [['power save 0'], true, 0]);

// ---- asleep: nothing to cover
p = phone({asleep: true});
p.cover(true, 'near');
check('asleep: near covers nothing', [p.covered, p.did, modal.length], [false, [], 0]);

// ---- the screen timeout: none while covered, the whole of it again from the screen's return
p = phone();
p._syncTimeout();
check('awake in a call: the screen timeout set (30 s)', [...p.watches.values()].map(w => w.ms), [30000]);
p.cover(true, 'near');
check('at the ear: no screen timeout', [p.watches.size, p._idleWatch], [0, 0]);
p._syncTimeout();
check('... and none set again meanwhile (a setting or the lock screen changing)', p.watches.size, 0);
p.idle = 300000;
p.cover(false, 'far');
check('back after 5 min at the ear: the whole 30 s from now', [...p.watches.values()].map(w => w.ms), [330000]);
check('... awake, unlocked', [p.interactive, p.did.includes('lock')], [true, false]);

// ---- a sleep while covered (another way in) takes the layer over; far then wakes nothing
p = phone({locked: true});
p.cover(true, 'near');
p.did.length = 0;
p.goToSleep('timeout');
check('a sleep while covered: locked, the screen saver active, no longer covered, auto brightness unpaused',
    [p.covered, p.did.includes('lock'), p.did.includes('screensaver true'), p.did.includes('brightness paused false'),
        p.interactive], [false, true, true, true, false]);
p.did.length = 0;
p.cover(false, 'far');
check('... and far afterwards: the screen stays dark, the grab stays', [p.did, p.layer.visible, modal.length],
    [[], true, 1]);
modal.length = 0;

// ---- no charging animation at the ear, and none fading the black out
p = phone({locked: true});
p.cover(true, 'near');
p.did.length = 0;
p._playCharge();
check('a charger in at the ear: no charging animation, the screen still black',
    [p.did, p.layer.opacity, p.layer.visible], [[], 255, true]);
p._chargeOver = true;
p._chargeDone();
check('an animation\'s end while covered does not take the black away', [p.layer.visible, p.layer.opacity],
    [true, 255]);
p.cover(false, 'far');
modal.length = 0;

// ---- the AOD on: still black at the ear, and a charger does not bring it
p = phone({aod: true, lowPower: true});
p.cover(true, 'near');
p._plugged = true;
p._applyPlugged();
check('the AOD on: nothing of it at the ear, a charger in or not', [p._aod.visible, p.did.includes('aod shown'),
    p.state], [false, false, 'awake']);
p.cover(false, 'far');
modal.length = 0;

// ---- a TV beside the phone: the panel alone, no grab (the TV's mouse and keyboard work on), no outputs off
p = phone({tv: true, lowPower: false});
p.cover(true, 'near');
check('a TV beside: black on the panel, no grab, the outputs left on',
    [p.layer.visible, modal.length, p.did.filter(d => d.startsWith('power save'))], [true, 0, []]);
p.cover(false, 'far');

print(failed ? `${failed} failed` : 'all passed');
System.exit(failed ? 1 : 0);
