// A tablet's one stack (stack.js) in a headless GNOME Shell of the test's own (stack-dialogs.sh runs it as the shell's
// automation script): an app's window full screen, and the windows that are not an app's own full screen: a dialog
// with no parent (zenity's), a dialog over its parent, a window that cannot be resized, GTK 3's dialog that cannot be
// resized (IBus Preferences). A Wayland
// client says which it is after mutter made the window, which the stack had maximized by then: those were full screen
// or held in the top left corner (12-19). The monitor is STACK_MONITOR (default 2560x1600, a tablet on its side) at
// STACK_SCALE (default 2).
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Meta from 'gi://Meta';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';

const DIR = GLib.path_get_dirname(GLib.filename_from_uri(import.meta.url)[0]);
const SCALE = Number(GLib.getenv('STACK_SCALE') ?? '2');
const MONITOR = GLib.getenv('STACK_MONITOR') ?? '2560x1600';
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
const fmt = r => `${r.x},${r.y} ${r.width}x${r.height}`;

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

// the client's windows, shown and settled
async function open(kind, count = 1) {
    const before = new Set(global.display.list_all_windows());
    const launcher = new Gio.SubprocessLauncher({flags: Gio.SubprocessFlags.NONE});
    launcher.setenv('GDK_DEBUG', 'no-portals', true);
    launcher.setenv('GSK_RENDERER', 'cairo', true);
    launcher.setenv('GTK_A11Y', 'none', true);
    const proc = launcher.spawnv(['gjs', '-m', `${DIR}/stack-dialogs-client.js`, kind]);
    const mine = () => global.display.list_all_windows().filter(w => !before.has(w) &&
        w.get_compositor_private()?.visible);
    await until(() => mine().length >= count, 60000);
    await sleep(2500);
    return {proc, windows: mine()};
}
async function close({proc}) {
    proc.force_exit();
    await sleep(800);
}
const centred = (r, over) => Math.abs(r.x + r.width / 2 - (over.x + over.width / 2)) <= 1 &&
    Math.abs(r.y + r.height / 2 - (over.y + over.height / 2)) <= 1;
const maximized = w => w.maximized_horizontally || w.maximized_vertically;

export async function run() {
    await sleep(1000);
    await setScale();
    await sleep(800);
    const units = await import(`file://${DIR}/ext/units.js`);
    units.geometry.read();
    check('a tablet', units.TABLET, `${global.stage.width}x${global.stage.height}`);
    const {SingleStack} = await import(`file://${DIR}/ext/stack.js`);
    const stack = new SingleStack({isLauncher: () => false});
    Main.overview.hide();
    await until(() => !Main.overview.visible, 10000);
    await sleep(500);

    let c = await open('app');
    let [w] = c.windows;
    const area = w.get_work_area_current_monitor();
    check('an app\'s window: full screen', w.is_maximized() && fmt(w.get_frame_rect()) === fmt(area),
        `${fmt(w.get_frame_rect())}, work area ${fmt(area)}`);
    await close(c);

    c = await open('fixed');
    [w] = c.windows;
    let r = w.get_frame_rect();
    check('a window that cannot be resized: its own size, in the middle of the work area', !w.resizeable &&
        !maximized(w) && r.width === 500 && r.height === 300 && centred(r, area), fmt(r));
    await close(c);

    c = await open('dialog');
    [w] = c.windows;
    r = w.get_frame_rect();
    check('a dialog with no parent: its own size, in the middle of the work area', !w.get_transient_for() &&
        w.get_window_type() !== Meta.WindowType.NORMAL && !maximized(w) && r.width === 420 && r.height === 320 &&
        centred(r, area), `${fmt(r)} type ${w.get_window_type()}`);
    await close(c);

    c = await open('gtk3');
    [w] = c.windows;
    r = w.get_frame_rect();
    check('GTK 3\'s dialog that cannot be resized: its own size, in the middle of the work area', !w.resizeable &&
        !maximized(w) && r.width >= 480 && r.height >= 200 && r.width < area.width && centred(r, area),
        `${fmt(r)} type ${w.get_window_type()}`);
    await close(c);

    c = await open('child', 2);
    const dialog = c.windows.find(x => x.get_transient_for());
    const parent = dialog?.get_transient_for();
    r = dialog?.get_frame_rect();
    check('its parent: full screen', parent?.is_maximized(), parent ? fmt(parent.get_frame_rect()) : 'none');
    check('a dialog over its parent: its own size, in the middle of its parent', !!dialog && !maximized(dialog) &&
        r.width === 400 && r.height === 240 && centred(r, parent.get_frame_rect()), r ? fmt(r) : 'none');
    await close(c);

    stack.destroy();
    say(failures ? `FAILED ${failures}` : 'ALL PASSED');
    if (failures)
        throw new Error(`${failures} checks failed`);
}
