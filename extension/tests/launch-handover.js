// A cold start whose first window closes under the splash (launch-handover.sh runs this as a headless GNOME Shell's
// automation script). The app (launch-handover-app.js) starts as LibreOffice does: a splash screen of its own first, a
// window of a fixed size, which it closes as its main window opens. The test closes it (win.delete(), as the app's
// own close) at the two moments that matter, with the shell's animations slowed (SLOW) so that the moments are
// there to be had:
//   A  while the shell's splash still grows: the splash waits for the app's next window and takes that one, and goes
//      with it, the main window seen (opacity 255, in its place) and in front
//   B  while the splash leaves: it goes without a window, and the main window that opens after is seen and in front
// In both, nothing is done to the window that closed: launch-handover.sh fails on any "already disposed" or JS
// ERROR in the shell's log, which the splash's exit logged on every frame before (LibreOffice in the desk rig, 12-19:
// launch.js moved the actor mutter had destroyed, then activated a window mutter no longer had).
//   S  an app that stops as its first window closes: the splash goes with it, long before its timeout
import GLib from 'gi://GLib';
import Gio from 'gi://Gio';
import Meta from 'gi://Meta';
import Shell from 'gi://Shell';
import St from 'gi://St';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';

const DIR = GLib.path_get_dirname(GLib.filename_from_uri(import.meta.url)[0]);
const EMULATED = !!GLib.getenv('VIBEOS_TEST_EMULATED');
const ID = 'vibeos.RigHandover.desktop';
const SLOW = 4;
let failures = 0;
const say = (...a) => print('TEST', ...a);
function check(name, ok, detail = '') {
    say(ok ? 'PASS' : 'FAIL', name, ok ? '' : detail);
    if (!ok)
        failures++;
}
const note = (...a) => print('TEST NOTE', ...a);
const sleep = ms => new Promise(resolve => GLib.timeout_add(GLib.PRIORITY_DEFAULT, ms * (EMULATED ? 4 : 1), () => {
    resolve();
    return GLib.SOURCE_REMOVE;
}));
async function until(cond, ms = 5000) {
    const end = Date.now() + ms * (EMULATED ? 4 : 1);
    while (Date.now() < end) {
        if (cond())
            return true;
        await sleep(20);
    }
    return cond();
}

const apps = Shell.AppSystem.get_default();
const tracker = Shell.WindowTracker.get_default();
const appWindows = () => global.get_window_actors().map(a => a.meta_window)
    .filter(w => w.get_window_type() === Meta.WindowType.NORMAL && tracker.get_window_app(w)?.get_id() === ID);
const titled = title => appWindows().find(w => w.get_title() === title) ?? null;
const focusTitle = () => global.display.focus_window?.get_title() ?? 'none';
// a home icon's box in device pixels, as the launcher sends it
function iconBox() {
    const area = Main.layoutManager.getWorkAreaForMonitor(Main.layoutManager.primaryIndex);
    const scale = global.display.get_monitor_scale(Main.layoutManager.primaryIndex);
    return [(area.x + area.width / 4) * scale, (area.y + area.height / 2) * scale, 150 * scale, 150 * scale];
}
function seen(win) {
    const actor = win?.get_compositor_private();
    return !!actor && actor.opacity === 255 && actor.translation_y === 0 && actor.visible;
}
// the app's windows closed, the app running on with none, so that the next launch is a cold one
async function closeAll() {
    for (const w of appWindows())
        w.delete(global.get_current_time());
    return until(() => appWindows().length === 0, 5000);
}

export const METRICS = {};

export async function run() {
    await sleep(1000);
    Main.overview.hide();
    await until(() => !Main.overview.visible, 10000);
    St.Settings.get().slow_down_factor = SLOW;
    const {LaunchTransition} = await import(`file://${DIR}/ext/launch.js`);
    const launch = new LaunchTransition(null);
    const app = apps.lookup_app(ID);
    check('the app is known', !!app);
    if (!app) {
        finish(launch);
        return;
    }
    // the app running with no window, through its bus name (each launch below is then an activation), and its first
    // windows already made once, with no launch (GTK's first window takes long enough for the splash to have grown)
    await new Promise(resolve => Gio.DBus.session.call('org.freedesktop.DBus', '/org/freedesktop/DBus',
        'org.freedesktop.DBus', 'StartServiceByName', new GLib.Variant('(su)', ['vibeos.RigHandover', 0]), null,
        Gio.DBusCallFlags.NONE, -1, null, () => resolve()));
    app.activate();
    if (await until(() => !!titled('first'), 15000))
        titled('first').delete(global.get_current_time());
    check('the app warmed up: its two windows made once', await until(() => !!titled('main'), 15000) &&
        await closeAll());

    // A
    launch.launch(app, iconBox(), '');
    const a = launch._running;
    check('A the splash is up', !!a?.app);
    const firstA = await until(() => !!titled('first'), 10000) ? titled('first') : null;
    check('A the app\'s first window', !!firstA);
    const drawn = await until(() => a.drawn, 10000);
    check('A the splash took it, and it has drawn, the splash still growing', drawn && a.window === firstA &&
        !a.grown, `drawn ${drawn}, taken ${a.window === firstA}, grown ${a.grown}`);
    firstA?.delete(global.get_current_time());
    const mainA = await until(() => !!titled('main'), 10000) ? titled('main') : null;
    check('A the app\'s main window, its first gone', !!mainA && !titled('first'));
    check('A the splash takes the main window', await until(() => a.window === mainA, 5000),
        `the splash's window: ${a.window?.get_title?.() ?? a.window}`);
    const goneA = await until(() => launch._running !== a, 15000 * SLOW);
    check('A the splash goes', goneA);
    check('A the main window is seen', await until(() => seen(mainA), 3000),
        `opacity ${mainA?.get_compositor_private()?.opacity}, ` +
        `translation_y ${mainA?.get_compositor_private()?.translation_y}`);
    check('A ... and in front', await until(() => global.display.focus_window === mainA, 3000), `focus ${focusTitle()}`);

    // B
    check('B the app\'s windows closed', await closeAll());
    launch.launch(app, iconBox(), '');
    const b = launch._running;
    check('B the splash is up (a cold start: the app has no window)', !!b?.app);
    const firstB = await until(() => !!titled('first'), 10000) ? titled('first') : null;
    const leaving = await until(() => b.exiting, 10000 * SLOW);
    check('B the splash leaves with the first window', leaving && b.window === firstB,
        `leaving ${leaving}, taken ${b.window === firstB}`);
    firstB?.delete(global.get_current_time());
    check('B the splash goes', await until(() => launch._running !== b, 5000 * SLOW));
    const mainB = await until(() => !!titled('main'), 10000) ? titled('main') : null;
    check('B the app\'s main window', !!mainB && !titled('first'));
    check('B the main window is seen', await until(() => seen(mainB), 5000),
        `opacity ${mainB?.get_compositor_private()?.opacity}`);
    check('B ... and in front', await until(() => global.display.focus_window === mainB, 3000), `focus ${focusTitle()}`);

    // S
    check('S the app\'s windows closed', await closeAll());
    launch.launch(app, iconBox(), '');
    const s = launch._running;
    const firstS = await until(() => !!titled('first'), 10000) ? titled('first') : null;
    await until(() => s.drawn, 10000);
    const started = GLib.get_monotonic_time();
    // the app stops with its window: killed, as a crash would end it
    const pid = firstS?.get_pid() ?? -1;
    check('S the app\'s first window under the splash, its pid known', !!firstS && pid > 0 && !s.grown);
    if (pid > 0)
        Gio.Subprocess.new(['kill', '-KILL', `${pid}`], Gio.SubprocessFlags.NONE);
    const goneS = await until(() => launch._running !== s, 5000 * SLOW);
    const ms = Math.round((GLib.get_monotonic_time() - started) / 1000);
    check('S the splash goes with the app, long before its timeout', goneS, `still up after ${ms} ms`);
    if (goneS)
        note(`the splash went ${ms} ms after the app was killed`);

    finish(launch);
}

function finish(launch) {
    St.Settings.get().slow_down_factor = 1;
    launch.destroy();
    say(failures ? `${failures} FAILED` : 'ALL PASSED');
}
