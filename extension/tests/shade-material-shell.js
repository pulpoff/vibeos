// The Material top shade in a whole VibeOS shell (shade-material-shell.sh's automation script): the extension as a
// phone runs it, three notifications in its stack, the shade laid out at points of the first pull and the second,
// then pulled from the status bar by a finger of the test's own, and the VibeOS look after it as it was.
//
//   material  the look in Settings is Material: the layout is marked, and the pull's way is the QQS's and the stack's
//   first     over the first pull the stack comes down from the screen's top, its rows squeezed, the QQS tiles
//             squished with it, their rows closing up; whole at the end
//   second    over the second pull the notifications and their panel slide down unfaded
//   finger    a pull from the status bar is where the finger is from where it went down, and the release opens it
//   vibeos    back on the VibeOS look: the tiles whole on the first pull, the notifications fading on the second
//
// Each step leaves a screenshot in shots/ (SHADE_SHOTS in shade-material-shell.sh keeps them).
import Clutter from 'gi://Clutter';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Shell from 'gi://Shell';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';
import * as MessageTray from 'resource:///org/gnome/shell/ui/messageTray.js';

const DIR = GLib.path_get_dirname(GLib.filename_from_uri(import.meta.url)[0]);
const EXT = GLib.getenv('SHADE_EXT');
const UUID = 'shell@vibeos';
let failures = 0;
const say = (...a) => print('TEST', ...a);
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
const near = (a, b, tol = 1.5) => Math.abs(a - b) <= tol;

async function shot(name) {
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

function notify(title, body) {
    const source = new MessageTray.Source({title, iconName: 'dialog-information-symbolic'});
    Main.messageTray.add(source);
    source.addNotification(new MessageTray.Notification({source, title, body}));
}

const ext = () => Main.extensionManager?.lookup(UUID)?.stateObj ?? null;

export async function run() {
    say('INFO', 'waiting for the extension');
    if (!await until(() => !!ext()?._shade, 15 * 60 * 1000)) {
        say('FAIL', 'the extension never came up');
        throw new Error('no extension');
    }
    const shade = ext()._shade;
    // the lock screen the shell starts on: Swipe for a lock here, so it goes at once
    const keyguard = ext()._keyguard;
    new Gio.Settings({schema_id: 'vibeos.Shell'}).set_string('lock-type', 'swipe');
    if (keyguard?.showing) {
        await sleep(2000);
        keyguard.dismissThen(() => {});
        check('the lock screen goes', await until(() => !keyguard.showing, 60000));
    }
    const {SCALE} = await import(`file://${EXT}/units.js`);
    const M = await import(`file://${EXT}/shadematerial.js`);
    const settings = new Gio.Settings({schema_id: 'vibeos.Shell'});
    say('INFO', `scale ${SCALE}, look ${settings.get_string('shade-notification-theme')}`);
    await sleep(3000);
    notify('Calendar', 'Stand-up at 10:00');
    notify('USB', 'Charging this device via USB');
    notify('Messages', 'See you at the station at six, the train leaves at a quarter past');
    // the heads-up banners go
    await sleep(12000);

    const tiles = () => shade._qs._tiles.filter(t => !t._hidden && t._row < 2 && t.visible)
        .sort((a, b) => a._row - b._row || a.x - b.x);
    const rows = () => [...shade._stack._rows.values()].sort((a, b) => a.y - b.y);
    const ref = v => v * SCALE;     // logical px to the layout's screen px
    const state = () => ({
        f: shade._f, q: shade._q, stackY: Math.round(shade._stackY),
        tiles: tiles().map(t => [Math.round(ref(t.y)), Math.round(ref(t.height))]),
        rows: rows().map(r => [Math.round(ref(r.y)), Math.round(ref(r.height))]),
        stack: shade._stack.opacity, scrim: [Math.round(ref(shade._scrim.y)), shade._scrim.opacity],
    });
    // the shade as a pull leaves it at expansion f and QS expansion q
    const at = async (f, q = 0) => {
        shade.visible = true;
        shade._f = f;
        shade._q = q;
        shade._over = 0;
        shade._apply();
        await sleep(400);
        say('INFO', JSON.stringify(state()));
    };
    const shut = async () => {
        shade._stopAnimation();
        shade._closed();
        await sleep(400);
    };

    // --- material
    settings.set_string('shade-notification-theme', 'material');
    shade._syncLook();
    const layout = shade._layout;
    check('material: the layout is Material\'s', layout.material === true);
    // (and what the shell itself said as it started: no SIM)
    check('material: the three notifications in the stack', shade._stack._rows.size >= 3, `${shade._stack._rows.size}`);
    shade._syncTravel();
    shade._f = 1;
    const travel = shade.pulledHeight;
    shade._f = 0;
    const want = layout.panel.top + layout.rows.top + shade._stack.rowsHeight;
    check('material: the pull is the QQS\'s and the stack\'s', near(travel, Math.min(want, layout.travel)) &&
        travel < layout.travel, `${travel} (QQS ${layout.panel.top}, rows ${shade._stack.rowsHeight})`);

    // --- first
    const E = M.stackEndHeight(layout.panel.top, layout.rows.top, shade._stack.rowsHeight, layout.travel);
    for (const f of [0.15, 0.3, 0.45, 0.6, 0.8, 1]) {
        await at(f);
        await shot(`material-f${f}`);
        const k = M.stackFraction(f, E, layout.rows.top), squish = M.tileSquish(k);
        const s = state();
        check(`first f ${f}: the stack at f · the QQS's bottom`, near(s.stackY, f * layout.panel.top), `${s.stackY}`);
        const h = layout.qs.pitch - layout.qs.gap;
        check(`first f ${f}: the tiles ${Math.round(100 * squish)} % tall`,
            s.tiles.length === 4 && s.tiles.every(([, th]) => near(th, h * squish, 2)), JSON.stringify(s.tiles));
        check(`first f ${f}: their second row right under the first`,
            s.tiles.length === 4 && near(s.tiles[2][0] - s.tiles[0][0], h * squish + layout.qs.gap, 2),
            JSON.stringify(s.tiles));
        const first = s.rows[0];
        check(`first f ${f}: the first card under the stack's top and inset`,
            !!first && near(first[0], s.stackY + layout.rows.top, 2), JSON.stringify(s.rows));
    }

    // --- second
    for (const q of [0.3, 0.6, 1]) {
        await at(1, q);
        await shot(`material-q${q}`);
        const s = state();
        check(`second q ${q}: the stack slides down with the quick settings`,
            near(s.stackY, layout.panel.top + q * (layout.height - layout.panel.top)), `${s.stackY}`);
        check(`second q ${q}: the notifications unfaded`, s.stack === 255, `${s.stack}`);
        check(`second q ${q}: the panel unfaded`, q === 1 || s.scrim[1] >= 120, `${s.scrim}`);
        check(`second q ${q}: the tiles whole`, s.tiles.every(([, th]) => near(th, layout.qs.pitch - layout.qs.gap, 2)),
            JSON.stringify(s.tiles));
    }
    await shut();

    // --- finger: a slow pull from the status bar, as far as the travel's middle and a bit more, then let go
    const touch = global.stage.context.get_backend().get_default_seat()
        .create_virtual_device(Clutter.InputDeviceType.TOUCHSCREEN_DEVICE);
    const now = () => GLib.get_monotonic_time();
    const x = shade.width / 2, y0 = 20;
    touch.notify_touch_down(now(), 0, x, y0);
    await sleep(200);
    const samples = [];
    for (let y = y0 + 10; y <= y0 + travel * 0.6 / SCALE; y += 15) {
        touch.notify_touch_motion(now(), 0, x, y);
        await sleep(120);
        if (shade._tracking)
            samples.push([y, shade.pulledHeight]);
    }
    say('INFO', 'finger', JSON.stringify(samples.filter((_s, i) => i % 5 === 0)));
    const last = samples.at(-1);
    check('finger: the shade follows the finger from where it went down',
        !!last && near(last[1], ref(last[0] - y0), 3 * SCALE), JSON.stringify(last));
    await shot('material-finger');
    touch.notify_touch_up(now(), 0);
    await until(() => !shade._anim && !shade._tracking, 10000);
    await sleep(500);
    check('finger: let go past half, it opens', shade._f === 1 && shade._over === 0, `f ${shade._f}`);
    await shot('material-finger-open');
    await shut();

    // --- vibeos
    settings.set_string('shade-notification-theme', 'vibeos');
    shade._syncLook();
    check('vibeos: the layout is VibeOS\'s', !shade._layout.material);
    await at(0.3);
    await shot('vibeos-f0.3');
    let s = state();
    check('vibeos f 0.3: the tiles whole', s.tiles.every(([, th]) => near(th, layout.qs.pitch - layout.qs.gap, 2)),
        JSON.stringify(s.tiles));
    check('vibeos f 0.3: the stack from the status bar\'s bottom', near(s.stackY,
        shade._layout.header.height + 0.3 * (shade._layout.panel.top - shade._layout.header.height)), `${s.stackY}`);
    await at(1, 0.6);
    await shot('vibeos-q0.6');
    s = state();
    check('vibeos q 0.6: the notifications fading', s.stack < 255 && s.stack > 0, `${s.stack}`);
    await shut();

    touch.run_dispose?.();
    say(failures ? `FAILED ${failures}` : 'ALL PASSED');
    if (failures)
        throw new Error(`${failures} checks failed`);
}
