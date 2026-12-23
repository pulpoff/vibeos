// The on-screen keys for a window that is one field to the input method, in a headless GNOME Shell of the test's own
// (osk-fields.sh runs it as the shell's automation script): the extension's keyboard swapped in and its touch-focus
// keyboard (oskfocus.js), and a window of the test's own (osk-fields-client.js: GTK 3, all of it one drawing area with
// an input method context, a menu, a toolbar, a document, a dialog with a text field) as LibreOffice Writer's is.
// Touches come from a virtual touchscreen of this shell's own. The monitor is FREE_MONITOR (default 2560x1600, a tablet
// on its side) at FREE_SCALE (default 2).
//
// The owner on the Mi Pad, 12-19: "the virtual keyboard keeps popping out when i click anywhere in libreoffice
// writer, it should only open when clicking in text entry i.e. on document field, not when i click on menu buttons
// like file/edit/help". GTK 3's text input asks for the keyboard each time it is enabled, and it is enabled by every
// click on its widget (LibreOffice's is the whole window) and every return of its focus; and with no caret ever known,
// the touch-focus keyboard took every tap on the focused window for one on its field.
//   K  a new document (no caret told, no text): a tap on it opens the keys.
//   L  text typed (the caret told): a tap on the toolbar leaves the keys down; one on the text, which moves the caret,
//      opens them; one on the page that moves nothing, away from the caret's line, does not.
//   M  a tap on the menu, then on its item: the keys stay down as the menu goes and the focus comes back.
//   N  a tap that opens a dialog with a text field: the keys come up for the field (its own ask, as GTK's entry tells
//      its caret); a tap on the dialog's Close: the keys go, and stay down as the focus comes back to the document.
import Clutter from 'gi://Clutter';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';

import {standInForTheMobileShell} from './keyboard-standin.js';

const DIR = GLib.path_get_dirname(GLib.filename_from_uri(import.meta.url)[0]);
const SCALE = Number(GLib.getenv('FREE_SCALE') ?? '2');
const MONITOR = GLib.getenv('FREE_MONITOR') ?? '2560x1600';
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

function spawnClient() {
    const lines = [];
    const launcher = new Gio.SubprocessLauncher({
        flags: Gio.SubprocessFlags.STDIN_PIPE | Gio.SubprocessFlags.STDOUT_PIPE,
    });
    // no portal answers on the test's bus (GTK waits for one); GTK's own input method for Wayland, as LibreOffice
    // has it
    launcher.setenv('GDK_DEBUG', 'no-portals', true);
    launcher.setenv('GDK_BACKEND', 'wayland', true);
    launcher.unsetenv('GTK_IM_MODULE');
    const proc = launcher.spawnv(['gjs', '-m', `${DIR}/osk-fields-client.js`]);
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
async function tap(x, y) {
    touch.notify_touch_down(now(), 0, x, y);
    await sleep(60);
    touch.notify_touch_up(now(), 0);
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
    // the shell's notice that there is no display manager here ("Screen Lock disabled") stays as a banner over the
    // window's top until the user is active: put away, so that a tap there is the window's (a header tap of G's took
    // the banner, which took the key focus and closed the keys)
    for (const source of Main.messageTray.getSources())
        source.destroy();
    await sleep(800);
    const kb = await import(`file://${DIR}/ext/keyboard/keyboard.js`);
    const {TouchFocusKeyboard} = await import(`file://${DIR}/ext/oskfocus.js`);
    standInForTheMobileShell();
    const swap = new kb.KeyboardSwap();
    const osk = new TouchFocusKeyboard();
    const keyboard = () => Main.keyboard._keyboard;
    const keysUp = () => !!keyboard()?._keyboardVisible;
    check('the extension\'s keyboard is in', swap.active && keyboard()?.constructor.name.includes('VibeosKeyboard'));

    const client = spawnClient();
    const said = line => client.lines.includes(line);
    const named = title => global.display.list_all_windows().find(w => w.title === title);
    await until(() => named('osk-fields')?.get_compositor_private()?.mapped, 60000);
    const win = named('osk-fields');
    Main.overview.hide();
    await until(() => !Main.overview.visible, 10000);
    win.activate(global.get_current_time());
    win.maximize();
    await until(() => win.maximized_horizontally && win.maximized_vertically, 10000);
    await until(() => Main.inputMethod.currentFocus !== null, 10000);
    await sleep(1000);
    const f = win.get_frame_rect();
    const at = (x, y) => [f.x + x, f.y + y];
    check('the window is up, its field focused', !!win && Main.inputMethod.currentFocus !== null,
        `${f.x},${f.y} ${f.width}x${f.height}`);
    // the keys down before each tap, and up or down a while after it
    async function tapped(x, y, wait = 1500) {
        if (keysUp()) {
            Main.keyboard.close();
            await until(() => !keysUp(), 3000);
            await sleep(400);
        }
        await tap(x, y);
        await sleep(wait);
        return keysUp();
    }

    check('K: a tap on a new document opens the keys', await tapped(...at(400, 300)));
    const typed = 'Hello world';
    Main.inputMethod.commit(typed);
    await until(() => said(`typed ${typed}`), 3000);
    await sleep(500);
    check('L: typed, the caret told', said(`typed ${typed}`), client.lines.join(' | '));
    check('L: a tap on the toolbar leaves the keys down', !await tapped(...at(400, 60)));
    check('L: a tap on the text that moves the caret opens them', await tapped(...at(20 + 10 * 3, 118)) &&
        said('caret 3'));
    check('L: one on the page away from the caret\'s line, moving nothing, does not',
        !await tapped(...at(20 + 10 * 3, 500)));
    check('L: and the toolbar again', !await tapped(...at(500, 70)));

    check('M: a tap on the menu: no keys', !await tapped(...at(60, 25), 1000) && said('menu'));
    const menuOpen = Main.inputMethod.currentFocus === null;
    await tap(...at(60 + 30, 25 + 12));
    await until(() => said('menu item'), 3000);
    await until(() => Main.inputMethod.currentFocus !== null, 3000);
    await sleep(1500);
    check('M: its item: the menu goes, the focus comes back, the keys stay down',
        menuOpen && said('menu item') && Main.inputMethod.currentFocus !== null && !keysUp(),
        `focus out with the menu ${menuOpen}; ${client.lines.slice(-3).join(' | ')}`);

    const opened = await tapped(...at(f.width - 60, 40), 2500);
    const dialog = named('osk-fields dialog');
    check('N: a tap that opens a dialog: the keys up for its text field', said('dialog') && !!dialog && opened);
    if (dialog) {
        const d = dialog.get_frame_rect();
        await tap(d.x + d.width / 2, d.y + d.height * 0.75);
        await until(() => said('dialog closed'), 3000);
        await until(() => !keysUp(), 3000);
        const gone = !keysUp();
        await sleep(1500);
        check('N: its Close: the keys go, and stay down as the focus comes back to the document',
            said('dialog closed') && gone && !keysUp() && Main.inputMethod.currentFocus !== null,
            `went ${gone}, up now ${keysUp()}`);
    }
    check('L: after it all, a tap on the text that moves the caret opens them', await tapped(...at(20 + 10 * 6, 118)));

    client.send('quit');
    osk.destroy();
    swap.destroy();
    say(failures ? `FAILED ${failures}` : 'ALL PASSED');
    if (failures)
        throw new Error(`${failures} checks failed`);
}
