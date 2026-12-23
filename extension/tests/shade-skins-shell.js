// The Top shade's sculpted looks in a whole VibeOS shell (shade-skins-shell.sh's automation script): the extension as
// a phone runs it, Wi-Fi and mobile data on (a stand-in's state), the looks chosen in Settings' key one after the other.
//
//   taken     a look chosen while the shade is shut is taken at once: every tile, slider, footer button and the panel
//             under the small tiles is the look's
//   ahead     its pictures are baked while the shade is shut, one at an idle moment each: opening it bakes nothing
//   open      the shade open on the whole quick settings (a screenshot: the look's render)
//   press     a finger on a tile sinks it and lets it up again, and its tap turns it on, the two states cross-fading
//             on their spring, nothing baked
//   slider    a finger on the brightness slider: the knob glides to it, then follows it, the fill with it, nothing baked
//             while it is held; the slab's icon may change once it is let go
//   toggles   every tile that can change here (Auto-rotate, Dark theme, Night Light, Location, Do Not Disturb), tapped:
//             its state changes and its look follows it on a spring, there and back, nothing baked; a wide tile's coin
//             slides along its track, to its start on and its end off
//   reduce    with Reduce animations a tap shows its state at once
//   decor     Space's wide tiles know where their labels end (their decoration keeps clear of them)
//   vibeos    back on the VibeOS look: the theme's colours again, nothing of the looks left
//
// Each look leaves screenshots in shots/ (SHOTS in shade-skins-shell.sh keeps them).
import Clutter from 'gi://Clutter';
import Cogl from 'gi://Cogl';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Shell from 'gi://Shell';
import St from 'gi://St';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';

const DIR = GLib.path_get_dirname(GLib.filename_from_uri(import.meta.url)[0]);
const EXT = GLib.getenv('SHADE_EXT');
const UUID = 'shell@vibeos';
const FAST = GLib.getenv('SKINS_FAST') === '1';
// the tiles a tap changes with nothing but settings behind them (the rest need NetworkManager, BlueZ, a torch...)
// how long a spring may take to show its end: under emulation each frame is a second or more
const SPRING_WAIT = 120 * 1000;
const TOGGLED = new Set(['rotation', 'dark', 'nightlight', 'location', 'dnd']);
let failures = 0;
// (on stderr: unbuffered, so a run that hangs shows how far it got)
const say = (...a) => printerr(['TEST', ...a].join(' '));
function check(name, ok, detail = '') {
    say(ok ? 'PASS' : 'FAIL', name, detail);
    if (!ok)
        failures++;
}
const sleep = ms => new Promise(resolve => GLib.timeout_add(GLib.PRIORITY_DEFAULT, ms, () => {
    resolve();
    return GLib.SOURCE_REMOVE;
}));
async function until(cond, ms) {
    const end = Date.now() + ms;
    while (Date.now() < end) {
        if (cond())
            return true;
        await sleep(100);
    }
    return cond();
}

// a screenshot, or nothing after a minute (a stage that is not drawn)
async function shot(name) {
    if (FAST)
        return;
    await Promise.race([takeShot(name), sleep(60000).then(() => say('INFO', 'shot timed out', name))]);
}

async function takeShot(name) {
    const shooter = new Shell.Screenshot();
    const stream = Gio.File.new_for_path(`${DIR}/shots/${name}.png`).replace(null, false, Gio.FileCreateFlags.NONE, null);
    await new Promise(resolve => shooter.screenshot(false, stream, (o, res) => {
        try {
            o.screenshot_finish(res);
        } catch (e) {
            say('INFO', 'shot failed', name, e.message);
        }
        stream.close(null);
        resolve();
    }));
}

const ext = () => Main.extensionManager?.lookup(UUID)?.stateObj ?? null;

// The shell runs run() once its startup is complete, which a shell with no session to lock may never get to: started
// here too a few seconds after the script is loaded, whichever comes first, the shell ended at its end
let started = false;
export function init() {
    GLib.timeout_add_seconds(GLib.PRIORITY_DEFAULT, 5, () => {
        if (!started) {
            run().catch(e => say('FAIL', 'threw', e, e.stack)).finally(() => global.context.terminate());
        }
        return GLib.SOURCE_REMOVE;
    });
}

export async function run() {
    if (started)
        return;
    started = true;
    say('INFO', 'waiting for the extension');
    if (!await until(() => !!ext()?._shade, 15 * 60 * 1000)) {
        say('FAIL', 'the extension never came up');
        throw new Error('no extension');
    }
    const shade = ext()._shade;
    const settings = new Gio.Settings({schema_id: 'vibeos.Shell'});
    const keyguard = ext()._keyguard;
    settings.set_string('lock-type', 'swipe');
    if (keyguard?.showing) {
        await sleep(2000);
        keyguard.dismissThen(() => {});
        check('the lock screen goes', await until(() => !keyguard.showing, 60000));
    }
    const S = await import(`file://${EXT}/skin.js`);
    const {SCALE, TABLET} = await import(`file://${EXT}/units.js`);
    const qs = shade._qs, state = qs._state;
    const iface = new Gio.Settings({schema_id: 'org.gnome.desktop.interface'});
    say('INFO', `scale ${SCALE}, resource scale ${global.stage.get_resource_scale?.()}`);
    // a shell drawing in software (this one, emulated) has its animations held off by GNOME Shell's main.js: let go,
    // so that the springs are seen as on a phone
    if (!St.Settings.get().enable_animations && iface.get_boolean('enable-animations')) {
        St.Settings.get().uninhibit_animations();
        say('INFO', 'animations held off (software rendering): let go for the test');
    }

    // every bake, counted and timed. SKINS_FAST=1: a stand-in pixel for each state instead of the bake, for a quick
    // run of the wiring under emulation (a real bake there takes a minute or more)
    const proto = S.SkinSurface.prototype, bake = FAST ? function (ctx) {
        const key = this._bakeKey(this._scale());
        if (key === this._key && this._textures)
            return;
        this._key = key;
        this._textures = [60, 220].map(v => Cogl.Texture2D.new_from_data(ctx, 1, 1, Cogl.PixelFormat.RGBA_8888_PRE, 4,
            new Uint8Array([v, v, v, 255])));
        this._pipeline = null;
    } : proto._bake;
    let bakes = 0, bakeUs = 0;
    proto._bake = function (ctx) {
        const before = this._textures, t0 = GLib.get_monotonic_time();
        bake.call(this, ctx);
        if (this._textures !== before) {
            bakes++;
            bakeUs += GLib.get_monotonic_time() - t0;
        }
    };
    const surfaces = () => {
        const all = [];
        const walk = a => {
            for (const c of a.get_children()) {
                if (c instanceof S.SkinSurface)
                    all.push(c);
                walk(c);
            }
        };
        walk(qs);
        return all;
    };
    const shown = s => s.skin && s._w > 0 && s._h > 0 && s.visible;

    // the stand-in's state: Wi-Fi on a network, Bluetooth off, mobile data on, as the mock-ups have them
    state.wifi = {available: true, enabled: true, connected: true, level: 4, name: 'Home'};
    state.bluetooth = {available: true, powered: false, connected: false, name: ''};
    state.mobile = {...state.mobile, present: true, level: 3, operator: 'Carrier', dataEnabled: true,
        dataConnected: true};
    state.emit('changed');
    await sleep(500);

    const at = async (f, q = 0) => {
        shade.visible = true;
        shade._f = f;
        shade._q = q;
        shade._over = 0;
        shade._apply();
        await sleep(600);
    };
    const shut = async () => {
        shade._stopAnimation();
        shade._closed();
        shade._apply();
        await sleep(400);
    };
    const touch = global.stage.context.get_backend().get_default_seat()
        .create_virtual_device(Clutter.InputDeviceType.TOUCHSCREEN_DEVICE);
    const now = () => GLib.get_monotonic_time();
    const centre = a => {
        const [x, y] = a.get_transformed_position();
        const [w, h] = a.get_transformed_size();
        return [x + w / 2, y + h / 2];
    };
    const tileOf = id => qs._tiles.find(t => t.spec.id === id);

    for (const look of ['vibeos-business', 'vibeos-space']) {
        const skin = S.skinOf(look);
        // --- taken
        bakes = 0;
        bakeUs = 0;
        const t0 = GLib.get_monotonic_time();
        settings.set_string('shade-notification-theme', look);
        check(`${look} taken: the shade's look`, await until(() => shade._skin === skin, 5000));
        check(`${look} taken: every tile`, qs._tiles.every(t => t._skinned?.skin === skin),
            qs._tiles.filter(t => !t._skinned).map(t => t.spec.id).join());
        check(`${look} taken: the brightness slider`, qs._brightness._skinned?.skin === skin);
        check(`${look} taken: the footer's buttons`,
            [qs._settingsButton, qs._powerButton, qs._editButton].filter(b => b).every(b => b._skinned?.skin === skin));
        if (TABLET)
            check(`${look} taken: the volume slider`, qs._volume._skinned?.skin === skin);
        else
            check(`${look} taken: the panel under the small tiles`, !!qs._smallPanel);
        check(`${look} taken: the tint`, `${shade._tint.style}`.includes(`rgba(${skin.tint.slice(0, 3).join(', ')}`),
            shade._tint.style);

        // --- ahead
        const done = await until(() => surfaces().filter(shown).every(s => s.baked), 10 * 60 * 1000);
        const n = surfaces().filter(shown).length;
        check(`${look} ahead: baked while shut`, done, `${bakes} bakes of ${n} surfaces, ` +
            `${Math.round(bakeUs / 1000)} ms in all, ${Math.round((GLib.get_monotonic_time() - t0) / 1000)} ms ` +
            'from the choice');

        // --- open
        let before = bakes;
        await at(1, 1);
        await sleep(1500);
        check(`${look} open: nothing baked as it opens`, bakes === before, `${bakes - before} bakes`);
        await shot(`${look}-open`);
        if (!TABLET) {
            check(`${look} open: the panel round the small tiles shows`, qs._smallPanel._surface.visible &&
                qs._smallPanel._surface.opacity === 255, `${qs._smallPanel._surface.opacity}`);
        }

        // --- decor
        if (skin.labelsClear) {
            const wide = qs._tiles.filter(t => t.wide);
            check(`${look} decor: the wide tiles know where their labels end`,
                wide.every(t => t._skinned._surface._params[5] > 0),
                wide.map(t => `${t.spec.id} ${Math.round(t._skinned._surface._params[5] * SCALE)}`).join(', '));
        }

        // --- press: a finger on Modes (Do Not Disturb), held, then let go: a tap
        const dnd = tileOf('dnd');
        const wasOn = !!state.dnd;
        before = bakes;
        // on its coin, wherever it is along the track: the tile's toggle (the rest of it opens its settings)
        const [dx, dy] = centre(dnd._skinned._coin ?? dnd._skinned._surface);
        // the springs run on the frame clock, at most 0.1 s a frame (motion.js): under emulation, at a frame or two a
        // second, the waits are for what the frames show, not for times
        touch.notify_touch_down(now(), 0, dx, dy);
        const sank = await until(() => dnd._skinned._surface._press > 0.9, SPRING_WAIT);
        const pressedScale = dnd._content.scale_x, pressed = dnd._skinned._surface._press;
        say('INFO', `${look} press: held, St.Button's own pressed ${dnd.pressed}, the skin's press ` +
            `${dnd._skinned._press.target}`);
        touch.notify_touch_up(now(), 0);
        const from = wasOn ? 1 : 0;
        await until(() => dnd._skinned._surface._mixOn !== from, SPRING_WAIT);
        const mid = dnd._skinned._surface._mixOn;
        await until(() => !dnd._skinned._state.running && dnd._skinned._surface._press < 0.01, SPRING_WAIT);
        check(`${look} press: the tile sinks under the finger`, sank && pressedScale < 0.99 && pressed > 0.9,
            `scale ${pressedScale.toFixed(3)}, press ${pressed.toFixed(2)}`);
        check(`${look} press: and comes up again`, Math.abs(dnd._content.scale_x - 1) < 0.002 &&
            dnd._skinned._surface._press < 0.01, `${dnd._content.scale_x.toFixed(3)}`);
        check(`${look} press: the tap turns it on, on a spring`, !!state.dnd !== wasOn &&
            dnd._skinned._surface._mixOn === 1 - from && mid > 0 && mid < 1,
            `dnd ${state.dnd}, mix midway ${mid.toFixed(2)}, now ${dnd._skinned._surface._mixOn}`);
        check(`${look} press: nothing baked`, bakes === before, `${bakes - before} bakes`);
        await shot(`${look}-dnd-on`);

        // --- slider: the brightness knob taken from the slot's start, then dragged along it
        const slider = qs._brightness, sk = slider._skinned;
        const [tx, ty] = slider._track.get_transformed_position();
        const [tw] = slider._track.get_transformed_size();
        const [a, b] = sk.slot(tw * SCALE).map(v => tx + v / SCALE);
        before = bakes;
        touch.notify_touch_down(now(), 0, a + 0.2 * (b - a), ty + slider._track.height / 2);
        const knobAt = () => centre(sk._knob)[0];
        const glided = await until(() => Math.abs(knobAt() - (a + 0.2 * (b - a))) < 3, SPRING_WAIT);
        await until(() => sk._knob._press > 0.9, SPRING_WAIT);
        const knobPressed = sk._knob._press;
        const follow = [];
        for (let i = 1; i <= 12; i++) {
            const x = a + (0.2 + 0.05 * i) * (b - a);
            touch.notify_touch_motion(now(), 0, x, ty + slider._track.height / 2);
            await sleep(120);
            follow.push(Math.abs(knobAt() - x));
        }
        const heldBakes = bakes - before;
        touch.notify_touch_up(now(), 0);
        await until(() => sk._knob._press < 0.01, SPRING_WAIT);
        check(`${look} slider: the knob glides to the finger`, glided, `${knobAt().toFixed(1)}`);
        check(`${look} slider: it sinks as it is taken`, knobPressed > 0.9, knobPressed.toFixed(2));
        check(`${look} slider: then follows it`, follow.every(d => d < 3), follow.map(d => d.toFixed(1)).join());
        check(`${look} slider: nothing baked while it is held`, heldBakes === 0, `${heldBakes} bakes`);
        check(`${look} slider: the fill split at the knob`, Math.abs(sk._track._split * (sk._track._w +
            2 * sk._track.margin) - sk._track.margin - (knobAt() - tx)) < 3, `${sk._track._split.toFixed(3)}`);
        check(`${look} slider: let go, it comes up`, sk._knob._press < 0.01, sk._knob._press.toFixed(2));
        await shot(`${look}-slider`);

        // --- toggles: every tile that can change here, tapped (its 'clicked', as St.Button gives it): its state
        // changes, and its look follows on the state's spring, from off to on and back
        for (const tile of qs._tiles) {
            const id = tile.spec.id;
            if (!TOGGLED.has(id) || tile.spec.state(state) === 'unavailable')
                continue;
            const was = tile.spec.state(state) === 'active' ? 1 : 0;
            before = bakes;
            tile._onTarget = true;
            tile.emit('clicked', 1);
            // the state's change comes to the tiles before the next frame (state.js: a later)
            const changed = await until(() => tile._skinned._on === 1 - was, SPRING_WAIT);
            await until(() => tile._skinned._surface._mixOn !== was, SPRING_WAIT);
            const midway = tile._skinned._surface._mixOn;
            const coin = tile._skinned._coin, slideMid = coin?.translation_x ?? 0;
            await until(() => !tile._skinned._state.running, SPRING_WAIT);
            const end = tile._skinned._surface._mixOn;
            check(`${look} toggles: ${id} turns ${was ? 'off' : 'on'}, its look on a spring`, changed &&
                end === 1 - was && midway > 0 && midway < 1 && bakes === before,
                `state ${tile.spec.state(state)}, mix midway ${midway.toFixed(2)}, then ${end}, ${bakes - before} bakes`);
            if (coin) {
                // a wide tile: its coin at the track's start on, at its end off, slid between
                const offX = tile.width - 2 * 108 / SCALE, endX = coin.translation_x;
                check(`${look} toggles: ${id}'s coin slides to its ${was ? 'end' : 'start'}`,
                    Math.abs(endX - (was ? offX : 0)) < 0.5 && slideMid > 0.5 && slideMid < offX - 0.5,
                    `${slideMid.toFixed(1)} midway, then ${endX.toFixed(1)} (its end ${offX.toFixed(1)})`);
            }
            tile.emit('clicked', 1);
            await until(() => tile._skinned._on === was, SPRING_WAIT);
            await until(() => !tile._skinned._state.running, SPRING_WAIT);
            check(`${look} toggles: ${id} back`, tile._skinned._surface._mixOn === was, `${tile._skinned._surface._mixOn}`);
        }

        // --- reduce: Reduce animations, a tap at once
        iface.set_boolean('enable-animations', false);
        await sleep(300);
        const rot = tileOf('rotation');
        rot.emit('clicked', 1);
        await until(() => rot._skinned._surface._mixOn === (state.autoRotate ? 1 : 0), 2000);
        await sleep(30);
        check(`${look} reduce: the state shows at once`, rot._skinned._surface._mixOn === (state.autoRotate ? 1 : 0) &&
            !rot._skinned._state.running, `${rot._skinned._surface._mixOn}`);
        rot.emit('clicked', 1);
        iface.set_boolean('enable-animations', true);
        await sleep(300);
        state.dnd = wasOn;
        await shut();
        say('INFO', `${look}: ${bakes} bakes, ${Math.round(bakeUs / 1000)} ms baking in all`);
    }

    // --- vibeos
    settings.set_string('shade-notification-theme', 'vibeos');
    check('vibeos: the look goes', await until(() => shade._skin === null, 5000));
    check('vibeos: the tiles in the theme\'s colours', qs._tiles.every(t => !t._skinned && `${t.style}`.includes(
        'background-color')));
    check('vibeos: nothing of the looks left', surfaces().length === 0, `${surfaces().length} surfaces`);
    await at(1, 1);
    await shot('vibeos-open');
    await shut();

    touch.run_dispose?.();
    proto._bake = bake;
    say(failures ? `FAILED ${failures}` : 'ALL PASSED');
    if (failures)
        throw new Error(`${failures} checks failed`);
}
