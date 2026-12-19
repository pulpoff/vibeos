// A tablet's window of its own with the on-screen keys about, in a headless GNOME Shell of the test's own (free-keys.sh
// runs it as the shell's automation script): the extension's keyboard swapped in, its touch-focus keyboard
// (oskfocus.js) and its windows of their own (freewindows.js), and a window of the test's own (free-keys-client.js:
// a header bar, a text field, a page) taken out of full screen as the user's hand does. Touches come from a virtual
// touchscreen of this shell's own. The monitor is FREE_MONITOR (default 2560x1600, a tablet on its side) at FREE_SCALE
// (default 2).
//
// The owner on the Mi Pad, 12-19: "i can resize calendar, but not terminal window". A terminal's field has the focus
// whenever its window has, so the keys came and went with every touch on it, and its window was fitted above them or
// grew back each time:
//   A  no keys open while a finger is down: an open asked for meanwhile (the stock keyboard's, as a field takes the
//      focus) comes as the finger lifts; and is dropped if the touch became a move of the window by its header.
//   B  the keys up: the window fitted above them stops MARK_ROOM above their top, and its bottom handles are there,
//      not on the keys (a touch on their top row under the window's corner is no resize).
//   C  the keys up, a drag from the window's bottom right corner: the corner ends where the finger let go, and the
//      keys go (they came back as the resize ended, and fitted the window above them again).
//   D  the keys up, the window put elsewhere (by the shell or a script): it keeps that place as the keys go.
//   E  a move by the header keeps the window's size and the keys as they were: down, they do not come up as the move
//      ends; up, they stay up, and the window's own size moves with it.
//   F  the least size (360 x 400 dp) holds, for this window that is no VibeOS app's too: asked of it by the shell, or
//      by a drag of its corner; below it only while fitted above the keys (gtk-apps, 12-19: Thunderbird came out
//      960 x 200, the fit's least height above the keys, KEYS_LEAST_DP), its own size back as they go.
import Clutter from 'gi://Clutter';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Meta from 'gi://Meta';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';

import {standInForTheMobileShell} from './keyboard-standin.js';

const DIR = GLib.path_get_dirname(GLib.filename_from_uri(import.meta.url)[0]);
const SCALE = Number(GLib.getenv('FREE_SCALE') ?? '2');
const MONITOR = GLib.getenv('FREE_MONITOR') ?? '2560x1600';
const APP_ID = 'test.vibeos.FreeKeys';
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
        await sleep(40);
    }
    return cond();
}
const near = (a, b, d = 4) => Math.abs(a - b) <= d;
const fmt = r => r ? `${r.x},${r.y} ${r.width}x${r.height}` : 'none';
const rectOf = r => ({x: r.x, y: r.y, width: r.width, height: r.height});

function spawnClient() {
    const lines = [];
    const launcher = new Gio.SubprocessLauncher({
        flags: Gio.SubprocessFlags.STDIN_PIPE | Gio.SubprocessFlags.STDOUT_PIPE,
    });
    // no portal answers on the test's bus (GTK waits for one), and the software renderer will do
    launcher.setenv('GDK_DEBUG', 'no-portals', true);
    launcher.setenv('GSK_RENDERER', 'cairo', true);
    launcher.setenv('GTK_A11Y', 'none', true);
    const proc = launcher.spawnv(['gjs', '-m', `${DIR}/free-keys-client.js`, APP_ID]);
    const out = new Gio.DataInputStream({base_stream: proc.get_stdout_pipe()});
    const read = () => out.read_line_async(GLib.PRIORITY_DEFAULT, null, (stream, res) => {
        const [line] = stream.read_line_finish_utf8(res);
        if (line === null)
            return;
        lines.push(line);
        read();
    });
    read();
    return {proc, lines, send: cmd => proc.get_stdin_pipe().write_all(new TextEncoder().encode(`${cmd}\n`), null)};
}

// the virtual touchscreen: made first, so that the seat is in touch mode (the keyboard's)
let touch = null;
const now = () => GLib.get_monotonic_time();
const down = (x, y) => touch.notify_touch_down(now(), 0, x, y);
const up = () => touch.notify_touch_up(now(), 0);
async function tap(x, y) {
    down(x, y);
    await sleep(60);
    up();
}
// a finger down at `from`, held a moment, moved to `to` over `ms`, lifted
async function drag(from, to, ms = 600, hold = 80) {
    down(...from);
    await sleep(hold);
    const steps = Math.max(2, Math.round(ms / 16));
    for (let i = 1; i <= steps; i++) {
        touch.notify_touch_motion(now(), 0, from[0] + (to[0] - from[0]) * i / steps,
            from[1] + (to[1] - from[1]) * i / steps);
        await sleep(16);
    }
    await sleep(40);
    up();
}

async function setScale() {
    Gio._promisify(Gio.DBusConnection.prototype, 'call', 'call_finish');
    const reply = await Gio.DBus.session.call('org.gnome.Mutter.DisplayConfig', '/org/gnome/Mutter/DisplayConfig',
        'org.gnome.Mutter.DisplayConfig', 'GetCurrentState', null, null, Gio.DBusCallFlags.NONE, -1, null);
    const serial = reply.get_child_value(0).get_uint32();
    const config = GLib.Variant.parse(null, `(uint32 ${serial}, uint32 1, [(0, 0, ${SCALE.toFixed(1)}, uint32 0, true, ` +
        `[('Meta-0', '${MONITOR}@60.000', @a{sv} {})])], @a{sv} {})`, null, null);
    await Gio.DBus.session.call('org.gnome.Mutter.DisplayConfig', '/org/gnome/Mutter/DisplayConfig',
        'org.gnome.Mutter.DisplayConfig', 'ApplyMonitorsConfig', config, null, Gio.DBusCallFlags.NONE, -1, null);
}

export async function run() {
    await sleep(1000);
    new Gio.Settings({schema_id: 'org.gnome.desktop.a11y.applications'}).set_boolean('screen-keyboard-enabled', true);
    new Gio.Settings({schema_id: 'vibeos.Shell'}).set_string('keyboard', 'vibeos');
    touch = global.stage.context.get_backend().get_default_seat()
        .create_virtual_device(Clutter.InputDeviceType.TOUCHSCREEN_DEVICE);
    await setScale();
    await sleep(800);
    const kb = await import(`file://${DIR}/ext/keyboard/keyboard.js`);
    const G = await import(`file://${DIR}/ext/freegeometry.js`);
    const {dp} = await import(`file://${DIR}/ext/units.js`);
    const {TouchFocusKeyboard} = await import(`file://${DIR}/ext/oskfocus.js`);
    const {FreeWindows} = await import(`file://${DIR}/ext/freewindows.js`);
    standInForTheMobileShell();
    const swap = new kb.KeyboardSwap();
    const osk = new TouchFocusKeyboard();
    const free = new FreeWindows(() => false);
    const keyboard = () => Main.keyboard._keyboard;
    const keysUp = () => !!keyboard()?._keyboardVisible;
    const monitor = Main.layoutManager.primaryMonitor;
    const keysTop = () => monitor.y + monitor.height - keyboard().height;
    check('the extension\'s keyboard is in', swap.active && keyboard()?.constructor.name.includes('VibeosKeyboard'));
    say('INFO', `monitor ${monitor.width}x${monitor.height} at scale ${monitor.geometry_scale}, dp(8)=${dp(8)}`);

    // followed from its start, as the stack has every window (FreeWindows.watch: shown from its first frame on)
    const createdId = global.display.connect('window-created', (_d, w) => free.watch(w));
    const client = spawnClient();
    const appWindow = () => global.display.list_all_windows().find(w => w.get_window_type() === Meta.WindowType.NORMAL &&
        (w.get_wm_class() === APP_ID || w.get_gtk_application_id?.() === APP_ID));
    await until(() => appWindow()?.get_compositor_private()?.mapped, 60000);
    global.display.disconnect(createdId);
    const win = appWindow();
    Main.overview.hide();
    await until(() => !Main.overview.visible, 10000);
    win.activate(global.get_current_time());
    win.maximize();
    await until(() => win.maximized_horizontally && win.maximized_vertically, 10000);
    await sleep(1000);
    // out of full screen by the user's hand (a touch on it, then its unmaximize, as a double tap on its header has it),
    // which the stack hands to FreeWindows.takes before it would maximize the window again
    const frame0 = win.get_frame_rect();
    await tap(frame0.x + frame0.width / 2, frame0.y + frame0.height / 2);
    await sleep(100);
    win.unmaximize();
    const taken = free.takes(win);
    await until(() => !win.maximized_vertically, 5000);
    await sleep(1500);
    check('the window is a window of its own', taken && free.isFree(win), `${fmt(win.get_frame_rect())}, keys ${keysUp()}`);

    const frame = () => rectOf(win.get_frame_rect());
    const own = () => win.__vibeosKeys?.rect ?? frame();
    // put where the test wants it, the keys down, asked again until the app has taken it
    async function put(x, y, w, h) {
        await closeKeys();
        for (let i = 0; i < 8; i++) {
            win.move_resize_frame(true, x, y, w, h);
            if (await until(() => {
                const f = frame();
                return f.x === x && f.y === y && f.width === w && f.height === h;
            }, 600))
                break;
        }
        await sleep(400);
        return fmt(frame());
    }
    async function closeKeys() {
        if (keysUp()) {
            Main.keyboard.close();
            await until(() => !keysUp(), 3000);
        }
        await sleep(400);
    }
    // the field focused and the keys asked for, as the stock keyboard does as the field takes the focus
    async function openKeys() {
        client.send('focus');
        await until(() => Main.inputMethod.currentFocus !== null, 5000);
        if (!keysUp())
            Main.keyboard.open(win.get_monitor());
        await until(() => keysUp() && !!win.__vibeosKeys, 5000);
        await sleep(800);
    }
    // a point of the header bar that is no button (a drag there is the window's move)
    const header = () => [frame().x + frame().width * 0.3, frame().y + 18];

    // A
    await put(160, 92, 960, 600);
    client.send('focus');
    await until(() => Main.inputMethod.currentFocus !== null, 5000);
    await closeKeys();
    let f = frame();
    down(f.x + f.width / 2, f.y + f.height / 2);
    await sleep(200);
    keyboard().open();
    await sleep(500);
    const whileDown = keysUp();
    up();
    await until(() => keysUp(), 2000);
    check('A: no keys while the finger is down; they open as it lifts', !whileDown && keysUp(),
        `while down ${whileDown}, after the lift ${keysUp()}`);
    await closeKeys();
    f = frame();
    const [hx, hy] = header();
    down(hx, hy);
    await sleep(80);
    keyboard().open();
    for (let i = 1; i <= 30; i++) {
        touch.notify_touch_motion(now(), 0, hx + 2 * i, hy + 1.5 * i);
        await sleep(16);
    }
    await sleep(40);
    up();
    await sleep(1500);
    check('A: an open asked for under a finger that moved the window is dropped', !keysUp() &&
        !near(frame().x, f.x, 10), `keys ${keysUp()}, ${fmt(f)} -> ${fmt(frame())}`);

    // B, C
    await put(160, 92, 960, 600);
    await openKeys();
    const fitted = frame();
    const room = Math.round(G.MARK_ROOM * dp(1));
    const right = fitted.x + fitted.width, bottom = fitted.y + fitted.height;
    check('B: fitted above the keys, MARK_ROOM above their top', keysUp() && bottom + room <= keysTop() + 1 &&
        near(bottom, keysTop() - room, 2) && own().height === 600, `${fmt(fitted)} own ${fmt(own())} keys top ${keysTop()}`);
    const corner = free.handleAt(right + 4, bottom + 5);
    const onKeys = free.handleAt(right - 10, keysTop() + 8);
    check('B: the bottom right handle just outside the corner, none on the keys\' top row', corner?.op === 'se' &&
        corner.win === win && onKeys === null, `${corner?.op ?? null} at the corner, ${onKeys?.op ?? null} on the keys`);
    await drag([right + 4, bottom + 5], [right + 64, bottom + 125]);
    await sleep(1800);
    f = frame();
    check('C: a resize from the corner with the keys up: the corner where the finger let go, the keys gone',
        !keysUp() && near(f.x, fitted.x) && near(f.y, fitted.y) && near(f.x + f.width, right + 60) &&
        near(f.y + f.height, bottom + 120) && !win.__vibeosKeys, `${fmt(fitted)} -> ${fmt(f)} keys ${keysUp()}`);

    // D
    await put(160, 92, 960, 600);
    await openKeys();
    // (once the fit has settled: it asks for its rect again a few times, against mutter's own place for a window)
    await until(() => !win.__vibeosSettleId, 5000);
    const before = frame();
    win.move_frame(true, 240, 132);
    await until(() => frame().x === 240, 2000);
    await sleep(500);
    await closeKeys();
    await sleep(800);
    f = frame();
    check('D: put elsewhere with the keys up, it keeps that place as they go, at its own size',
        f.x === 240 && f.y === 132 && f.width === 960 && f.height === 600, `${fmt(before)} -> ${fmt(f)}`);

    // E
    await put(160, 92, 960, 600);
    client.send('focus');
    await until(() => Main.inputMethod.currentFocus !== null, 5000);
    await closeKeys();
    let [x, y] = header();
    await drag([x, y], [x + 60, y + 40], 700, 60);
    await sleep(1500);
    f = frame();
    check('E: a move with the keys down: its size kept, the keys still down', !keysUp() && f.width === 960 &&
        f.height === 600 && near(f.x, 220, 6) && near(f.y, 132, 6), `${fmt(f)} keys ${keysUp()}`);
    await put(160, 92, 960, 600);
    await openKeys();
    const ownBefore = own();
    [x, y] = header();
    await drag([x, y], [x + 60, y + 40], 700, 60);
    await sleep(1800);
    const o = own();
    check('E: a move with the keys up: the keys still up, its own size moved whole', keysUp() && !!win.__vibeosKeys &&
        o.width === ownBefore.width && o.height === ownBefore.height && near(o.x, ownBefore.x + 60, 6) &&
        near(o.y, ownBefore.y + 40, 6), `own ${fmt(ownBefore)} -> ${fmt(o)}; frame ${fmt(frame())} keys ${keysUp()}`);

    // F: the least size (360 x 400 dp) holds for a window of its own whatever asks it to be smaller, the app (this one
    // is no VibeOS app) or the shell, but for the keys' fit; and as they go
    const [minW, minH] = G.minSize(free._area(win), dp(1));
    await put(160, 92, 960, 600);
    win.move_resize_frame(true, 160, 92, 960, 200);
    await sleep(1200);
    f = frame();
    check('F: asked to be 960 x 200, it is the least height', f.width === 960 && f.height === minH, fmt(f));
    win.move_resize_frame(true, 160, 92, 200, 600);
    await sleep(1200);
    f = frame();
    check('F: asked to be 200 x 600, it is the least width', f.width === minW && f.height === 600, fmt(f));
    await put(160, 92, 960, 600);
    let r = frame();
    await drag([r.x + r.width + 4, r.y + r.height + 5], [r.x + r.width - 800, r.y + r.height - 400]);
    await sleep(1800);
    f = frame();
    check('F: a corner dragged up and in past it stops at the least size', f.x === r.x && f.y === r.y &&
        f.width === minW && f.height === minH, `${fmt(r)} -> ${fmt(f)}`);
    await put(160, 92, 960, 600);
    await openKeys();
    const fittedLow = frame();
    await closeKeys();
    await sleep(800);
    f = frame();
    check('F: fitted above the keys lower than it, its own size again as they go', fittedLow.height < minH &&
        f.width === 960 && f.height === 600, `${fmt(fittedLow)} -> ${fmt(f)}`);

    await closeKeys();
    client.send('quit');
    free.destroy();
    osk.destroy();
    swap.destroy();
    say(failures ? `FAILED ${failures}` : 'ALL PASSED');
    if (failures)
        throw new Error(`${failures} checks failed`);
}
