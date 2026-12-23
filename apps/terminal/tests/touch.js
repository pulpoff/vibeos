// The Terminal under a finger, in a headless GNOME Shell of the test's own (touch.sh runs it as the shell's automation
// script): the extension's keyboard swapped in, its touch-focus opening, and a Terminal of the test's own. Touches
// and keys come from virtual devices of this shell's own, text from its input method. A program of the test's
// (probe.py) asks for a program's modes and logs what the terminal sends it.
//
//   A  a tap opens the keyboard over the window: the window keeps its size, and output to the bottom has the shell
//      slide it up until the cursor's line is just over the keys (the extra keys among them); closed, it is back.
//   B  on the alternate screen (less) two fingers going up 5½ rows past the touch slop send 5 Down keys, and back
//      down 3½ rows 3 Up; one finger going up 5½ rows 5 more Down keys; with application cursor keys (DECCKM) they
//      are ESC O B.
//   C  a flung two-finger scroll goes on after the fingers lift: more keys than the fingers' travel.
//   D  a program that tracks the mouse (htop) gets wheel buttons, SGR and the original encoding, at the cell under
//      the fingers, from two fingers and from one; a tap is a click there.
//   E  a long press selects the word under the finger; Ctrl+Shift+C copies it.
//   F  two fingers going down 10 rows past the slop scroll the history back 10 rows: the word under the same spot
//      is 10 lines up; one finger going down 10 rows, 10 more.
//   G  the selection's end handle dragged 2 rows down takes the selection to there.
//   K  the keyboard's extra keys (vibeos.Shell keyboard-extra-keys on), in its strip's place in the terminal: Esc,
//      Tab and the cursor keys send theirs, a held cursor key repeats, Ctrl and Alt are on for the next key only, of
//      the keyboard or of the row, and locked on by a long press until tapped off; with the keyboard down they are
//      gone, and with the setting off the terminal has the strip.
//   H  a tap ends the selection; Ctrl+Shift+V pastes into the shell.
//   P  two fingers going twice as far apart double the text's size: the cursor's cell twice as tall, the program
//      told half the rows and columns and sent nothing else (no wheel, no click), the size kept in the settings;
//      back together, back to the size it was.
//   T  the button beside ⋮ puts the window full screen: over the whole screen, no bar, a grid of more rows, and no
//      keyboard brought by the tap (the terminal has its focus again a moment later); two fingers scrolling, pinching
//      or held do not take it out, nor does Escape, which goes to the program; a two-finger tap does (the program sent
//      nothing: no click, no wheel; no keyboard), and out of full screen it does nothing. A Back key first ends a
//      selection, then leaves full screen. Full screen and turned sideways (as rotation.js turns the screen), it fills
//      the sideways screen, a grid of more columns; out of it sideways, the window fits the sideways screen; upright
//      again, it is as it was.
//   S  sideways (the screen turned, extension/sideways.js's swipes), full screen: back in from the edge takes the
//      window out of it (the shell clicks the Terminal's unseen Back button); out of full screen, back is Escape to
//      the program, as it always was sideways.
//
// touch.sh runs turn.js the same way (TOUCH_SCRIPT=turn.js): the keyboard and the screen turned, 20 times, against
// the terminal's size.
import Clutter from 'gi://Clutter';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Meta from 'gi://Meta';
import Shell from 'gi://Shell';
import St from 'gi://St';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';

const DIR = GLib.path_get_dirname(GLib.filename_from_uri(import.meta.url)[0]);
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
// TEST_SLOW: every wait for the shell or the app this many times longer (an emulated arm64 shell, under load); the
// gestures keep their own timing
const SLOW = Number(GLib.getenv('TEST_SLOW') ?? '1');
async function until(cond, ms) {
    const end = Date.now() + ms * SLOW;
    while (Date.now() < end) {
        if (cond())
            return true;
        await sleep(50);
    }
    return cond();
}

const keyboard = () => Main.keyboard._keyboard;
function drawn() {
    const k = keyboard();
    return !!k && Main.layoutManager.keyboardBox.visible && k.mapped && k.opacity > 0 &&
        k.translation_y < k.height - 1;
}
const terminalFocused = () => Main.inputMethod.currentFocus !== null &&
    Main.inputMethod.content_purpose === Clutter.InputContentPurpose.TERMINAL;

let touch = null, keys = null;
const now = () => GLib.get_monotonic_time();
const seat = () => global.stage.context.get_backend().get_default_seat();
const finger = () => (touch ??= seat().create_virtual_device(Clutter.InputDeviceType.TOUCHSCREEN_DEVICE));
async function tap(x, y) {
    finger().notify_touch_down(now(), 0, x, y);
    await sleep(60);
    touch.notify_touch_up(now(), 0);
}
// a tap of 60 ms by the events' times, down and up at once: a key of the keyboard (a shell slower than the tap ran a
// long press's timer between them and took the tap for a hold)
function quickTap(x, y) {
    finger().notify_touch_down(now() - 60000, 0, x, y);
    touch.notify_touch_up(now(), 0);
}
// the finger kept down for ms, trembling by a pixel, then (after whileDown) moved to `to` and lifted
async function longPress(x, y, ms, to = null) {
    finger().notify_touch_down(now(), 0, x, y);
    const end = Date.now() + ms;
    for (let n = 0; Date.now() < end; n++) {
        await sleep(40);
        touch.notify_touch_motion(now(), 0, x, y + n % 2);
    }
    if (to) {
        for (let i = 1; i <= 10; i++) {
            await sleep(16);
            touch.notify_touch_motion(now(), 0, x + (to.x - x) * i / 10, y + (to.y - y) * i / 10);
        }
        await sleep(100);
    }
    touch.notify_touch_up(now(), 0);
}
// two fingers 120 px apart, centred on x, going dy from y over ms; held still for `hold` ms before they lift (no
// fling), or lifted at once (a fling)
async function swipe2(x, y, dy, ms, hold = 150) {
    const steps = Math.max(3, Math.round(ms / 16));
    finger().notify_touch_down(now(), 0, x - 60, y);
    touch.notify_touch_down(now(), 1, x + 60, y);
    await sleep(30);
    for (let i = 1; i <= steps; i++) {
        await sleep(ms / steps);
        touch.notify_touch_motion(now(), 0, x - 60, y + dy * i / steps);
        touch.notify_touch_motion(now(), 1, x + 60, y + dy * i / steps);
    }
    if (hold)
        await sleep(hold);
    touch.notify_touch_up(now(), 0);
    touch.notify_touch_up(now(), 1);
}
// two fingers on a level, `from` px apart and centred on (x, y), going `to` px apart over ms, held still before they lift
async function pinch(x, y, from, to, ms) {
    const steps = Math.max(3, Math.round(ms / 16));
    finger().notify_touch_down(now(), 0, x - from / 2, y);
    touch.notify_touch_down(now(), 1, x + from / 2, y);
    await sleep(30);
    for (let i = 1; i <= steps; i++) {
        await sleep(ms / steps);
        const half = (from + (to - from) * i / steps) / 2;
        touch.notify_touch_motion(now(), 0, x - half, y);
        touch.notify_touch_motion(now(), 1, x + half, y);
    }
    await sleep(150);
    touch.notify_touch_up(now(), 0);
    touch.notify_touch_up(now(), 1);
}
// two fingers 120 px apart, centred on (x, y), down and up again after ms without moving
async function tap2(x, y, ms = 80) {
    finger().notify_touch_down(now(), 0, x - 60, y);
    touch.notify_touch_down(now(), 1, x + 60, y);
    await sleep(ms);
    touch.notify_touch_up(now(), 0);
    touch.notify_touch_up(now(), 1);
}
// one finger going dy from y over ms, held still before it lifts as swipe2's
// one finger going dx from x over ms (the shell's back swipe in from an edge)
async function swipeAcross(x, y, dx, ms) {
    const steps = Math.max(3, Math.round(ms / 16));
    finger().notify_touch_down(now(), 0, x, y);
    for (let i = 1; i <= steps; i++) {
        await sleep(ms / steps);
        touch.notify_touch_motion(now(), 0, x + dx * i / steps, y);
    }
    touch.notify_touch_up(now(), 0);
}
async function swipe1(x, y, dy, ms, hold = 150) {
    const steps = Math.max(3, Math.round(ms / 16));
    finger().notify_touch_down(now(), 0, x, y);
    await sleep(30);
    for (let i = 1; i <= steps; i++) {
        await sleep(ms / steps);
        touch.notify_touch_motion(now(), 0, x, y + dy * i / steps);
    }
    if (hold)
        await sleep(hold);
    touch.notify_touch_up(now(), 0);
}
// the Terminal's touch slop (term-view.c): a scroll moves the text by the fingers' travel less this
const SLOP = 8;
// the extra keys, from the left (keyboard.js EXTRA_KEYS)
const [ESC, TAB, CTRL, ALT, LEFT, UP, DOWN, RIGHT] = [0, 1, 2, 3, 4, 5, 6, 7];

async function keyCombo(modifiers, keyval) {
    keys ??= seat().create_virtual_device(Clutter.InputDeviceType.KEYBOARD_DEVICE);
    for (const m of modifiers)
        keys.notify_keyval(now(), m, Clutter.KeyState.PRESSED);
    keys.notify_keyval(now(), keyval, Clutter.KeyState.PRESSED);
    await sleep(30);
    keys.notify_keyval(now(), keyval, Clutter.KeyState.RELEASED);
    for (const m of [...modifiers].reverse())
        keys.notify_keyval(now(), m, Clutter.KeyState.RELEASED);
}

Gio._promisify(Gio.DBusConnection.prototype, 'call', 'call_finish');
const displayConfig = (method, args) => Gio.DBus.session.call('org.gnome.Mutter.DisplayConfig',
    '/org/gnome/Mutter/DisplayConfig', 'org.gnome.Mutter.DisplayConfig', method, args, null, Gio.DBusCallFlags.NONE,
    -1, null);
// the monitor turned to @transform (0 upright, 1 a quarter turn) at the scale it has (or @to), as rotation.js turns it
async function turn(transform, to = null) {
    const state = await displayConfig('GetCurrentState', null);
    const serial = state.get_child_value(0).get_uint32();
    const [[[connector], modes]] = state.get_child_value(1).deepUnpack();
    const mode = modes.find(m => m[6]?.['is-current']?.deepUnpack()) ?? modes[0];
    const scale = to ?? state.get_child_value(2).deepUnpack()[0][2];
    const config = GLib.Variant.parse(null, `(uint32 ${serial}, uint32 1, [(0, 0, ${scale.toFixed(1)}, ` +
        `uint32 ${transform}, true, [('${connector}', '${mode[0]}', @a{sv} {})])], @a{sv} {})`, null, null);
    await displayConfig('ApplyMonitorsConfig', config);
}

const type = text => Main.inputMethod.commit(text);
function readFile(path) {
    try {
        return new TextDecoder().decode(GLib.file_get_contents(path)[1]);
    } catch {
        return '';
    }
}
// what probe.py logged: the bytes the terminal sent it, as a string
function sent(log) {
    const lines = readFile(log).split('\n').slice(1).filter(l => l);
    return lines.map(l => l.match(/../g).map(h => String.fromCharCode(parseInt(h, 16))).join('')).join('');
}
const count = (text, part) => text.split(part).length - 1;
const show = text => JSON.stringify(text).replace(/\\u001b/g, 'ESC');
function clipboard() {
    return new Promise(resolve => St.Clipboard.get_default().get_text(St.ClipboardType.CLIPBOARD,
        (_c, text) => resolve(text)));
}
async function shot(name) {
    const shooter = new Shell.Screenshot();
    const file = Gio.File.new_for_path(`${DIR}/shots/${name}.png`);
    const stream = file.replace(null, false, Gio.FileCreateFlags.NONE, null);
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

export async function run() {
    await sleep(1000);
    new Gio.Settings({schema_id: 'org.gnome.desktop.a11y.applications'}).set_boolean('screen-keyboard-enabled', true);
    const shellSettings = new Gio.Settings({schema_id: 'vibeos.Shell'});
    shellSettings.set_string('keyboard', 'vibeos');
    await sleep(300);
    const kb = await import(`file://${DIR}/ext/keyboard/keyboard.js`);
    const {TouchFocusKeyboard} = await import(`file://${DIR}/ext/oskfocus.js`);
    const {dp} = await import(`file://${DIR}/ext/units.js`);
    const swap = new kb.KeyboardSwap();
    const touchFocus = new TouchFocusKeyboard();
    check('the extension\'s keyboard is in', swap.active && keyboard()?.constructor.name.includes('VibeosKeyboard'));
    // the mobile shell's own home bar and its strut taken away, as navigation.js takes them on a VibeOS phone (left,
    // the work area changes as the keyboard comes and goes, and every maximized window with it)
    const homeBar = Main.layoutManager.bottomPanelBox ?? null;
    if (homeBar) {
        Main.layoutManager.untrackChrome(homeBar);
        homeBar.hide();
    }
    // the touchscreen there from the start, as on a phone: mutter's touch mode comes with the first one, and the
    // shell's size class with it (xsmall on a phone's screen); a class that changed under A laid the shell out again
    // there
    finger();
    await until(() => seat().touch_mode, 10000);

    // the text cursor's cell as mutter has it (the window unslid)
    let cursor = null, cursorMoves = 0;
    Main.inputMethod.connect('cursor-location-changed', (_im, rect) => {
        if (Number.isFinite(rect.get_y()) && Number.isFinite(rect.get_height())) {
            cursor = {x: rect.get_x(), y: rect.get_y(), width: rect.get_width(), height: rect.get_height()};
            cursorMoves++;
        }
    });

    const launcher = new Gio.SubprocessLauncher({flags: Gio.SubprocessFlags.NONE});
    launcher.setenv('GDK_DEBUG', 'no-portals', true);
    launcher.setenv('GSK_RENDERER', 'cairo', true);
    // (on the accessibility bus, the test's own as the session bus is, as on a phone: the shell's back asks the
    // Terminal over it, S)
    // the Terminal's settings in a key file of the test's, for P to read what it kept
    launcher.setenv('GSETTINGS_BACKEND', 'keyfile', true);
    launcher.set_cwd(GLib.get_home_dir());
    const proc = launcher.spawnv([readFile(`${DIR}/binary`).trim()]);
    const tracker = Shell.WindowTracker.get_default();
    const terminal = () => global.display.list_all_windows().find(w =>
        w.get_window_type() === Meta.WindowType.NORMAL && tracker.get_window_app(w)?.get_id() === 'vibeos.Terminal.desktop');
    // (the session starts in the overview, where no window's actor is mapped)
    await until(() => !!terminal()?.get_compositor_private(), 120000);
    const win = terminal();
    Main.overview.hide();
    await until(() => !Main.overview.visible, 10000);
    global.stage.set_key_focus(null);
    win?.activate(global.get_current_time());
    await until(() => global.display.focus_window === win && terminalFocused(), 15000);
    check('the Terminal is up, its terminal focused', !!win && global.display.focus_window === win &&
        terminalFocused(), global.display.list_all_windows().map(w => `"${w.title}"`).join(' '));
    check('the shell slides it over the keyboard (no X-Vibeos-Keyboard)', !kb.keyboardOverlays(win) &&
        !kb.keyboardFits(win));
    win.maximize();
    const tall = () => win.get_frame_rect().height > Main.layoutManager.primaryMonitor.height / 2;
    await until(() => win.maximized_vertically && tall(), 10000);
    await sleep(1500);
    check('it is maximized', win.maximized_vertically && tall(),
        `${win.get_frame_rect().width}x${win.get_frame_rect().height}`);
    global.force_animations = true;

    const actor = win.get_compositor_private();
    const frame0 = win.get_frame_rect();
    const frameText = r => `${r.x},${r.y} ${r.width}x${r.height}`;
    const sameFrame = () => {
        const r = win.get_frame_rect();
        return r.x === frame0.x && r.y === frame0.y && r.width === frame0.width && r.height === frame0.height;
    };
    let resized = 0;
    win.connect('size-changed', () => resized++);
    const monitor = Main.layoutManager.primaryMonitor;
    const midX = monitor.x + monitor.width / 2;
    const top = () => monitor.y + monitor.height - keyboard().height;
    const settled = async () => {
        await until(() => !actor.get_transition('translation-y'), 5000);
        await sleep(300);
    };
    const state = () => `open=${!!Main.keyboard.visible} slid=${actor.translation_y.toFixed(1)} ` +
        `frame=${frameText(win.get_frame_rect())} cursor=${cursor ? `${cursor.x.toFixed(0)},` +
        `${cursor.y.toFixed(0)} ${cursor.width.toFixed(0)}x${cursor.height.toFixed(0)}` : '-'} resized=${resized}`;
    const closeKeyboard = async () => {
        if (Main.keyboard.visible)
            kb.dismissKeyboard();
        await until(() => !Main.keyboard.visible && actor.translation_y === 0, 5000);
        await settled();
    };
    say('INFO', 'before', state());
    await shot('0-start');

    // A
    await tap(midX, frame0.y + frame0.height / 3);
    await until(() => Main.keyboard.visible && drawn(), 5000);
    await settled();
    check('A: a tap on the terminal opens the keyboard', Main.keyboard.visible && drawn(), state());
    check('A: the window keeps its size and its place', sameFrame() && resized === 0 && actor.translation_y === 0,
        state());
    type('seq 300\r');
    await sleep(1500);
    type(' ');
    await sleep(500);
    await settled();
    // the cursor's rectangle is mutter's, where the window is unslid
    const cursorBottom = () => cursor.y + cursor.height + actor.translation_y;
    check('A: output to the bottom slides the window up: the cursor\'s line just over the keys',
        actor.translation_y < 0 && cursorBottom() <= top() + 0.5 && cursorBottom() >= top() - dp(8) - 1, state());
    check('A: the window still its size', sameFrame() && resized === 0, state());
    await shot('1-keyboard');
    await closeKeyboard();
    type('\x15');
    await sleep(500);
    check('A: the keyboard closed, the window back down', !Main.keyboard.visible && actor.translation_y === 0 &&
        cursor.y + cursor.height > frame0.y + frame0.height - 2 * cursor.height, state());

    // the grid: probe.py parks the cursor at row 10, column 5
    let grid = null;
    const runProbe = async (mode, log) => {
        const moves = cursorMoves;
        type(`python3 ${DIR}/probe.py ${mode} ${log}\r`);
        await until(() => readFile(log).startsWith('READY') && cursorMoves > moves, 15000);
        await sleep(300);
        const [, rows, columns] = readFile(log).split('\n')[0].split(' ').map(Number);
        grid = {cw: cursor.width, ch: cursor.height, x: cursor.x - 4 * cursor.width, y: cursor.y - 9 * cursor.height,
            rows, columns};
        return readFile(log).startsWith('READY');
    };
    const cellX = col => grid.x + (col + 0.5) * grid.cw;
    const cellY = row => grid.y + (row + 0.5) * grid.ch;
    const quit = async log => {
        type('q');
        await until(() => readFile(log).includes('71'), 5000);
        await sleep(500);
    };

    // B
    const altLog = `${DIR}/alt.log`;
    check('B: the probe is up on the alternate screen', await runProbe('alt', altLog), readFile(altLog));
    say('INFO', 'grid', JSON.stringify(grid));
    await swipe2(midX, cellY(25), -(5.5 * grid.ch + SLOP), 400);
    await until(() => count(sent(altLog), '\x1b[B') >= 5, 3000);
    await sleep(300);
    let s = sent(altLog);
    check('B: two fingers up 5½ rows past the slop: 5 Down keys', count(s, '\x1b[B') === 5 && count(s, '\x1b[A') === 0, show(s));
    await swipe2(midX, cellY(15), 3.5 * grid.ch + SLOP, 300);
    await sleep(500);
    s = sent(altLog);
    check('B: down 3½ rows: 3 Up keys', count(s, '\x1b[B') === 5 && count(s, '\x1b[A') === 3, show(s));
    await swipe1(midX, cellY(25), -(5.5 * grid.ch + SLOP), 400);
    await sleep(500);
    s = sent(altLog);
    check('B: one finger up 5½ rows: 5 more Down keys',
        count(s, '\x1b[B') === 10 && count(s, '\x1b[A') === 3, show(s));
    await quit(altLog);
    const appLog = `${DIR}/altapp.log`;
    check('B: the probe with application cursor keys', await runProbe('altapp', appLog), readFile(appLog));
    await swipe2(midX, cellY(25), -(2.5 * grid.ch + SLOP), 300);
    await sleep(500);
    s = sent(appLog);
    check('B: DECCKM: ESC O B', count(s, '\x1bOB') === 2 && !s.includes('\x1b[B'), show(s));

    // C
    await swipe2(midX, cellY(25), -(3 * grid.ch + SLOP), 50, 0);
    await sleep(2500);
    s = sent(appLog);
    check('C: a fling goes on after the fingers lift', count(s, '\x1bOB') - 2 > 4, show(s));
    await quit(appLog);

    // D
    const mouseLog = `${DIR}/mouse.log`;
    check('D: the probe tracking the mouse', await runProbe('mouse', mouseLog), readFile(mouseLog));
    const centreCol = Math.floor((midX - grid.x) / grid.cw);
    await swipe2(midX, cellY(20) - grid.ch / 2 + 1, -(4.5 * grid.ch + SLOP), 400);
    await sleep(500);
    s = sent(mouseLog);
    // the reports' cell: where the fingers' centre is at each step, a row up each
    const wheels = s.match(/\x1b\[<65;\d+;\d+M/g) ?? [];
    check('D: 4 wheel-down reports (SGR)', wheels.length === 4 && wheels.every(w => w.includes(`;${centreCol + 1};`)),
        show(s));
    await swipe1(midX, cellY(20) - grid.ch / 2 + 1, -(2.5 * grid.ch + SLOP), 300);
    await sleep(500);
    s = sent(mouseLog);
    check('D: one finger up 2½ rows: 2 more', (s.match(/\x1b\[<65;\d+;\d+M/g) ?? []).length === 6, show(s));
    await tap(cellX(7), cellY(3));
    await sleep(500);
    s = sent(mouseLog);
    check('D: a tap is a click at its cell', s.includes('\x1b[<0;8;4M\x1b[<0;8;4m'), show(s));
    await closeKeyboard();
    await quit(mouseLog);
    const legacyLog = `${DIR}/legacy.log`;
    check('D: the probe tracking the mouse, without SGR', await runProbe('mouse-legacy', legacyLog));
    await swipe2(midX, cellY(20) - grid.ch / 2 + 1, 1.5 * grid.ch + SLOP, 300);
    await sleep(500);
    s = sent(legacyLog);
    check('D: a wheel-up report in the original encoding', s.startsWith(`\x1b[M${String.fromCharCode(32 + 64)}`) &&
        count(s, '\x1b[M') === 1, show(s));
    await quit(legacyLog);
    await closeKeyboard();

    // K
    shellSettings.set_string('keyboard-extra-keys', 'on');
    const keysLog = `${DIR}/keys.log`;
    check('K: the probe is up', await runProbe('alt', keysLog));
    await tap(midX, cellY(30));
    await until(() => Main.keyboard.visible && drawn(), 5000);
    await settled();
    await sleep(300);
    const extraRow = () => keyboard()._kbExtra;
    check('K: the terminal has the extra keys, in the strip\'s place',
        extraRow().visible && !keyboard()._kbStrip.visible);
    const view = () => keyboard()._kb.view;
    const keyAt = i => {
        const [x, y] = extraRow().get_transformed_position();
        const place = view().extraKeys[i];
        return [x + (view().m.insetLeft + place.x + place.w / 2) / view().scale, y + extraRow().height / 2];
    };
    const letterAt = l => {
        const [x, y] = keyboard()._kbKeys.get_transformed_position();
        for (const line of view().rows) {
            const key = line.keys.find(k => k.key.l === l);
            if (key) {
                return [x + (view().m.insetLeft + key.x + key.w / 2) / view().scale,
                    y + (key.y + key.h / 2) / view().scale];
            }
        }
        return null;
    };
    const pressKey = async i => {
        quickTap(...keyAt(i));
        await sleep(200);
    };
    // a letter of the keyboard, tapped (the modifiers go with the keyboard's own keys, not with text sent past it)
    const typeKey = async l => {
        quickTap(...letterAt(l));
        await sleep(200);
    };
    let mark = sent(keysLog).length;
    const since = () => {
        const all = sent(keysLog);
        const out = all.slice(mark);
        mark = all.length;
        return out;
    };
    const step = async () => {
        await sleep(300);
        return since();
    };
    await shot('5-extra-keys');
    await pressKey(ESC);
    await pressKey(TAB);
    await pressKey(UP);
    await pressKey(LEFT);
    s = await step();
    check('K: Esc, Tab, ↑ and ← on the extra keys', s === '\x1b\t\x1b[A\x1b[D', show(s));
    await pressKey(CTRL);
    await typeKey('c');
    s = await step();
    check('K: Ctrl, then c: ^C', s === '\x03', show(s));
    await typeKey('c');
    s = await step();
    check('K: Ctrl went off after it', s === 'c', show(s));
    await pressKey(ALT);
    await typeKey('x');
    s = await step();
    check('K: Alt, then x: ESC x', s === '\x1bx', show(s));
    await pressKey(CTRL);
    await pressKey(RIGHT);
    s = await step();
    check('K: Ctrl, then → of the row: ESC [ 1 ; 5 C', s === '\x1b[1;5C', show(s));
    await pressKey(CTRL);
    await pressKey(CTRL);
    await typeKey('e');
    s = await step();
    check('K: Ctrl tapped twice is off', s === 'e', show(s));
    await longPress(...keyAt(CTRL), 800);
    await sleep(150);
    await typeKey('a');
    await typeKey('b');
    s = await step();
    check('K: Ctrl held: locked on, for every key', s === '\x01\x02', show(s));
    await pressKey(CTRL);
    await typeKey('d');
    s = await step();
    check('K: a tap puts the lock off', s === 'd', show(s));
    await longPress(...keyAt(DOWN), 1000);
    s = await step();
    check('K: ↓ held repeats', count(s, '\x1b[B') >= 8 && s.replace(/\x1b\[B/g, '') === '', show(s));
    const rowAt = keyAt(ESC);
    await closeKeyboard();
    await sleep(300);
    await tap(...rowAt);
    s = await step();
    check('K: with the keyboard down the extra keys are gone', s === '', show(s));
    await closeKeyboard();
    shellSettings.set_string('keyboard-extra-keys', 'off');
    await tap(midX, cellY(30));
    await until(() => Main.keyboard.visible && drawn(), 5000);
    await settled();
    check('K: the setting off, the terminal has the strip', !extraRow().visible && keyboard()._kbStrip.visible);
    await closeKeyboard();
    shellSettings.reset('keyboard-extra-keys');
    await quit(keysLog);

    // E: lines L0001 to L0300, the prompt under them
    type('clear; seq -f L%04g 300\r');
    await sleep(2000);
    const promptRow = Math.round((cursor.y - grid.y) / grid.ch);
    const lineAt = row => 300 - (promptRow - 1 - row);
    say('INFO', 'the prompt on row', promptRow, state());
    const row = 12;
    await longPress(cellX(1), cellY(row), 900);
    await sleep(300);
    await shot('2-selected');
    await keyCombo([Clutter.KEY_Control_L, Clutter.KEY_Shift_L], Clutter.KEY_C);
    await sleep(300);
    let copied = await clipboard();
    const name = n => `L${String(n).padStart(4, '0')}`;
    check('E: a long press selects the word; Ctrl+Shift+C copies it', copied === name(lineAt(row)),
        `${show(copied)} expected ${name(lineAt(row))}`);

    // F
    await swipe2(midX, cellY(10), 10 * grid.ch + SLOP, 500);
    await sleep(500);
    await longPress(cellX(1), cellY(row), 900);
    await sleep(300);
    await keyCombo([Clutter.KEY_Control_L, Clutter.KEY_Shift_L], Clutter.KEY_C);
    await sleep(300);
    copied = await clipboard();
    check('F: two fingers down 10 rows past the slop: the history 10 lines back', copied === name(lineAt(row) - 10),
        `${show(copied)} expected ${name(lineAt(row) - 10)}`);
    await swipe1(midX, cellY(10), 10 * grid.ch + SLOP, 500);
    await sleep(500);
    await longPress(cellX(1), cellY(row), 900);
    await sleep(300);
    await keyCombo([Clutter.KEY_Control_L, Clutter.KEY_Shift_L], Clutter.KEY_C);
    await sleep(300);
    copied = await clipboard();
    check('F: one finger down 10 rows: 10 more', copied === name(lineAt(row) - 20),
        `${show(copied)} expected ${name(lineAt(row) - 20)}`);

    // G: the end handle (at the word's end, under its row) 2 rows down
    await longPress(cellX(1), cellY(row), 900);
    await sleep(300);
    const handle = {x: grid.x + 5 * grid.cw + 11, y: grid.y + (row + 1) * grid.ch + 11};
    await longPress(handle.x, handle.y, 100, {x: handle.x, y: handle.y + 2 * grid.ch});
    await sleep(300);
    await shot('3-handle');
    await keyCombo([Clutter.KEY_Control_L, Clutter.KEY_Shift_L], Clutter.KEY_C);
    await sleep(300);
    copied = await clipboard();
    const first = lineAt(row) - 20;
    const want = [name(first), name(first + 1), name(first + 2)].join('\n');
    check('G: the end handle 2 rows down: three lines', copied === want, `${show(copied)} expected ${show(want)}`);

    // H
    await longPress(cellX(1), cellY(row), 900);
    await sleep(300);
    await tap(cellX(20), cellY(row + 5));
    await sleep(500);
    St.Clipboard.get_default().set_text(St.ClipboardType.CLIPBOARD, 'unchanged');
    await keyCombo([Clutter.KEY_Control_L, Clutter.KEY_Shift_L], Clutter.KEY_C);
    await sleep(300);
    copied = await clipboard();
    check('H: a tap ends the selection (nothing left to copy)', copied === 'unchanged', show(copied));
    await closeKeyboard();
    St.Clipboard.get_default().set_text(St.ClipboardType.CLIPBOARD, `echo pasted-ok > ${DIR}/pasted`);
    await sleep(200);
    await keyCombo([Clutter.KEY_Control_L, Clutter.KEY_Shift_L], Clutter.KEY_V);
    await sleep(500);
    type('\r');
    await until(() => readFile(`${DIR}/pasted`).trim() === 'pasted-ok', 5000);
    check('H: Ctrl+Shift+V pastes into the shell', readFile(`${DIR}/pasted`).trim() === 'pasted-ok',
        show(readFile(`${DIR}/pasted`)));
    // the view was left 10 rows back in the history (F): typing took it back to the end, the new prompt on the window
    const onWindow = () => cursor.x < grid.x + 20 * grid.cw && cursor.y >= grid.y &&
        cursor.y + cursor.height <= frame0.y + frame0.height;
    await until(onWindow, 5000);
    check('H: typing goes back from the history to the prompt', onWindow(), state());

    // P
    let sizes = 0;
    const ttySize = async () => {
        const file = `${DIR}/size${++sizes}`;
        type(`stty size > ${file}\r`);
        await until(() => readFile(file).trim() !== '', 5000);
        await sleep(300);
        return readFile(file).trim().split(' ').map(Number);
    };
    const kept = () => parseFloat((readFile(`${GLib.get_user_config_dir()}/glib-2.0/settings/keyfile`)
        .match(/^font-scale=(.*)$/m) ?? [])[1]);
    const [rows0, columns0] = await ttySize();
    const height0 = cursor.height;
    const pinchLog = `${DIR}/pinch.log`;
    check('P: the probe tracking the mouse', await runProbe('mouse', pinchLog));
    await pinch(midX, cellY(20), 200, 400, 400);
    await sleep(800);
    s = sent(pinchLog);
    check('P: a pinch sends the program nothing', s === '', show(s));
    await quit(pinchLog);
    let [rows, columns] = await ttySize();
    check('P: apart to twice the span: the text twice the size',
        cursor.height > 1.8 * height0 && cursor.height < 2.2 * height0, `${height0} -> ${cursor.height}`);
    check('P: the program told about half the rows and columns', rows > 0.4 * rows0 && rows < 0.6 * rows0 &&
        columns > 0.4 * columns0 && columns < 0.6 * columns0, `${rows0}x${columns0} -> ${rows}x${columns}`);
    check('P: the size kept in the settings', Math.abs(kept() - 2) < 0.01, `${kept()}`);
    await shot('6-zoomed');
    await pinch(midX, frame0.y + frame0.height / 2, 400, 200, 400);
    await sleep(800);
    [rows, columns] = await ttySize();
    check('P: back together, back to its size', cursor.height === height0 && rows === rows0 && columns === columns0,
        `${height0} -> ${cursor.height}, ${rows0}x${columns0} -> ${rows}x${columns}`);
    check('P: and that kept', Math.abs(kept() - 1) < 0.01, `${kept()}`);
    check('the window never changed its size', sameFrame() && resized === 0, state());
    await shot('4-end');

    // T: the full screen button, beside ⋮: the bar's buttons are 48 dp, the last one's centre VIBEOS_TOP_BAR_END_CENTRE
    // (22 dp) from its end, on the 64 dp bar's middle
    const fullAt = [frame0.x + frame0.width - 22 - 48, frame0.y + 64 / 2];
    const whole = () => {
        const r = win.get_frame_rect(), m = Main.layoutManager.primaryMonitor;
        return r.x === m.x && r.y === m.y && r.width === m.width && r.height === m.height;
    };
    const full = () => win.is_fullscreen() && whole();
    const tapLog = `${DIR}/tap2.log`;
    await closeKeyboard();
    await tap(...fullAt);
    await until(full, 5000);
    // (the button takes the terminal's focus for a second: past the shell's watch of the tap, it has it back)
    await sleep(1500);
    check('T: the button puts the window full screen, over the whole screen', full(), state());
    check('T: the button brings no keyboard', !Main.keyboard.visible, state());
    check('T: and the terminal has its focus again', terminalFocused(), state());
    await shot('7-full-screen');
    await closeKeyboard();
    const [rowsFull, columnsFull] = await ttySize();
    check('T: the grid made again for the whole screen: more rows, as many columns',
        rowsFull > rows0 && columnsFull === columns0, `${rows0}x${columns0} -> ${rowsFull}x${columnsFull}`);
    check('T: the probe tracking the mouse, full screen', await runProbe('mouse', tapLog));
    const midY = monitor.y + monitor.height / 2;
    await swipe2(midX, midY, -(2.5 * grid.ch + SLOP), 300);
    await sleep(500);
    check('T: two fingers scrolling stay full screen', full(), state());
    await pinch(midX, midY, 200, 300, 300);
    await sleep(500);
    await pinch(midX, midY, 300, 200, 300);
    await sleep(800);
    check('T: two fingers pinching stay full screen', full(), state());
    await tap2(midX, midY, 700);
    await sleep(800);
    check('T: two fingers held longer than a tap stay full screen', full(), state());
    await keyCombo([], Clutter.KEY_Escape);
    await sleep(500);
    s = sent(tapLog);
    check('T: Escape stays full screen and goes to the program', full() && s.endsWith('\x1b'), show(s));
    const before = sent(tapLog);
    await tap2(midX, midY);
    await until(() => !win.is_fullscreen(), 5000);
    await sleep(1000);
    s = sent(tapLog).slice(before.length);
    check('T: a two-finger tap leaves full screen, the window as it was', !win.is_fullscreen() && sameFrame(), state());
    check('T: it sent the program nothing and brought no keyboard', s === '' && !Main.keyboard.visible,
        `${show(s)} ${state()}`);
    await tap2(midX, frame0.y + frame0.height / 2);
    await sleep(1000);
    s = sent(tapLog).slice(before.length);
    check('T: out of full screen a two-finger tap does nothing', !win.is_fullscreen() && sameFrame() && s === '' &&
        !Main.keyboard.visible, `${show(s)} ${state()}`);
    await quit(tapLog);
    await closeKeyboard();
    // a Back key (a keyboard's): the selection first, then out of full screen
    await tap(...fullAt);
    await until(full, 5000);
    await sleep(1000);
    await closeKeyboard();
    type('clear; seq -f L%04g 300\r');
    await sleep(2000);
    await longPress(cellX(1), midY, 900);
    await sleep(300);
    await keyCombo([], Clutter.KEY_Back);
    await sleep(500);
    St.Clipboard.get_default().set_text(St.ClipboardType.CLIPBOARD, 'unchanged');
    await keyCombo([Clutter.KEY_Control_L, Clutter.KEY_Shift_L], Clutter.KEY_C);
    await sleep(300);
    copied = await clipboard();
    check('T: a Back key ends the selection first, still full screen', full() && copied === 'unchanged',
        `${show(copied)} ${state()}`);
    await keyCombo([], Clutter.KEY_Back);
    await until(() => !win.is_fullscreen(), 5000);
    await sleep(1000);
    check('T: then it leaves full screen', !win.is_fullscreen() && sameFrame(), state());
    const [rowsBack, columnsBack] = await ttySize();
    check('T: and the grid is the window\'s again', rowsBack === rows0 && columnsBack === columns0,
        `${rowsFull}x${columnsFull} -> ${rowsBack}x${columnsBack}`);

    // T, turned: full screen upright, then sideways
    await closeKeyboard();
    await tap(...fullAt);
    await until(full, 5000);
    await sleep(1000);
    await closeKeyboard();
    await turn(1);
    await until(() => Main.layoutManager.primaryMonitor.width > Main.layoutManager.primaryMonitor.height && full(),
        10000);
    await sleep(1500);
    check('T: turned sideways, full screen fills the sideways screen', full(), state());
    await shot('8-full-screen-sideways');
    const [rowsSide, columnsSide] = await ttySize();
    check('T: sideways, a grid of more columns and fewer rows', columnsSide > columns0 && rowsSide < rowsFull,
        `${rowsFull}x${columnsFull} -> ${rowsSide}x${columnsSide}`);
    const side = Main.layoutManager.primaryMonitor;
    await tap2(side.x + side.width / 2, side.y + side.height / 2);
    await until(() => !win.is_fullscreen(), 5000);
    await sleep(2000);
    const work = Main.layoutManager.getWorkAreaForMonitor(win.get_monitor());
    const fits = () => {
        const r = win.get_frame_rect();
        return r.x === work.x && r.y === work.y && r.width === work.width && r.height === work.height;
    };
    await until(fits, 5000);
    check('T: out of full screen sideways, the window fits the sideways screen', !win.is_fullscreen() && fits(),
        `${state()} work=${work.x},${work.y} ${work.width}x${work.height}`);
    await shot('9-sideways');
    await turn(0);
    await until(() => sameFrame(), 10000);
    await sleep(1500);
    check('T: upright again, the window as it was', sameFrame(), state());

    // T, the other way: full screen sideways, turned upright and taken out of it there (mutter puts a window leaving
    // full screen back at the size it went full screen at: the Video Player's fit_window ())
    const sideways = () => Main.layoutManager.primaryMonitor.width > Main.layoutManager.primaryMonitor.height;
    await turn(1);
    await until(() => sideways() && win.get_frame_rect().width > win.get_frame_rect().height, 10000);
    await sleep(1500);
    const sideFrame = win.get_frame_rect();
    await tap(sideFrame.x + sideFrame.width - 22 - 48, sideFrame.y + 64 / 2);
    await until(full, 5000);
    await sleep(1500);
    check('T: sideways, the button puts the window full screen', full(), state());
    await closeKeyboard();
    await turn(0);
    await until(() => !sideways() && full(), 10000);
    await sleep(1500);
    const upright = Main.layoutManager.primaryMonitor;
    await tap2(upright.x + upright.width / 2, upright.y + upright.height / 3);
    await until(() => !win.is_fullscreen() && sameFrame(), 5000);
    await sleep(1000);
    check('T: full screen sideways, turned upright and out of it there: the window as it was upright', sameFrame(),
        state());

    // S: back sideways (extension/sideways.js; here with a stand-in for navigation.js: its scale and its keys, and
    // nothing else under way). Full screen, the shell finds the Terminal's Back button over the accessibility bus and
    // clicks it, as upright; out of full screen there is none, and back is Escape to the program, as it was. The
    // swipes are a phone's only: the monitor at a phone's scale (3: 360 dp across), the extension's geometry read
    // again for it.
    const {SidewaysGestures} = await import(`file://${DIR}/ext/sideways.js`);
    const units = await import(`file://${DIR}/ext/units.js`);
    const navKeys = seat().create_virtual_device(Clutter.InputDeviceType.KEYBOARD_DEVICE);
    // the mobile shell's own swipes off, as navigation.js turns them off (its edge drags would take the swipe)
    if (Main.overview._singleFingerOverviewEdgeDrag)
        Main.overview._singleFingerOverviewEdgeDrag.enabled = false;
    for (const name of ['_singleFingerOverviewGesture', '_threeFingerOverviewGesture',
        '_singleFingerWorkspacesGesture', '_threeFingerWorkspacesGesture']) {
        if (Main.overview[name])
            Main.overview[name].enabled = false;
    }
    const sidewaysNav = {
        get scale() {
            return units.SCALE;
        },
        busy: false, _back: null, _keyguard: null, recentsShown: false,
        shadeOpen: () => false,
        haptic: () => {},
        isTask: w => w.get_window_type() === Meta.WindowType.NORMAL && !w.skip_taskbar && !w.get_transient_for(),
        key(keyval) {
            navKeys.notify_keyval(now(), keyval, Clutter.KeyState.PRESSED);
            navKeys.notify_keyval(now(), keyval, Clutter.KeyState.RELEASED);
        },
    };
    const sidewaysGestures = new SidewaysGestures(sidewaysNav);
    // (the swipes the gesture took and ended, and what the app answered it, for the record)
    const seen = {taken: 0, ended: 0, answers: []};
    for (const [method, key] of [['_shouldHandle', 'taken'], ['_end', 'ended']]) {
        const original = sidewaysGestures[method].bind(sidewaysGestures);
        sidewaysGestures[method] = (...args) => {
            const r = original(...args);
            if (method !== '_shouldHandle' || r)
                seen[key]++;
            return r;
        };
    }
    const askApp = sidewaysGestures._probe.probe.bind(sidewaysGestures._probe);
    sidewaysGestures._probe.probe = pid => askApp(pid).then(result => {
        seen.answers.push(result.kind);
        return result;
    });
    // in from the right edge, a third of the way across
    const backSwipe = async () => {
        const m = Main.layoutManager.primaryMonitor;
        await swipeAcross(m.x + m.width - 4, m.y + m.height / 2, -m.width / 3, 300);
    };
    await turn(1, 3);
    await until(() => sideways() && win.get_frame_rect().width > win.get_frame_rect().height, 10000);
    units.geometry.read();
    await sleep(1500);
    check('S: a phone\'s screen, turned', !units.TABLET && sideways(), `${Main.layoutManager.primaryMonitor.width}x` +
        `${Main.layoutManager.primaryMonitor.height} at ${units.SCREEN_SCALE}`);
    const sideFrame2 = win.get_frame_rect(), px = 3 / units.SCALE;
    await tap(sideFrame2.x + sideFrame2.width - (22 + 48) * px, sideFrame2.y + 64 / 2 * px);
    await until(full, 5000);
    await sleep(1500);
    await closeKeyboard();
    check('S: sideways and full screen', full(), state());
    const escLog = `${DIR}/sideways.log`;
    check('S: the probe is up, full screen', await runProbe('alt', escLog));
    await backSwipe();
    await until(() => !win.is_fullscreen(), 3000);
    await sleep(1000);
    s = sent(escLog);
    check('S: sideways, back takes the window out of full screen (its Back button clicked), and sends no Escape',
        !win.is_fullscreen() && !win.minimized && !s.includes('\x1b') && seen.answers[0] === 'button',
        `${show(s)} ${state()} ${JSON.stringify(seen)}`);
    await backSwipe();
    await sleep(1500);
    s = sent(escLog);
    check('S: out of full screen, no Back button: back is Escape to the program, as before',
        !win.is_fullscreen() && !win.minimized && s.endsWith('\x1b') && seen.answers[1] === 'none',
        `${show(s)} ${state()} ${JSON.stringify(seen)}`);
    await quit(escLog);
    sidewaysGestures.destroy();
    await turn(0, 1);
    await until(() => !sideways() && sameFrame(), 10000);
    units.geometry.read();
    await sleep(1000);
    check('S: upright again, the window as it was', sameFrame(), state());

    proc.force_exit();
    touchFocus.destroy();
    swap.destroy();
    say(failures ? `FAILED ${failures}` : 'ALL PASSED');
    if (failures)
        throw new Error(`${failures} checks failed`);
}
