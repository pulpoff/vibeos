// "Turn on Location?" (locationprompt.js) in a headless GNOME Shell of the test's own (location-prompt.sh runs it as
// the shell's automation script), its settings in memory: the switch (org.gnome.system.location enabled) and
// vibeos.Shell location-not-now. The app in front, Settings' opening, the lock screen and the screen are stand-ins of
// this script's; touches come from a virtual touchscreen of this shell's.
//
//   A  Location on already: true at once, no dialog
//   B  a tap's ask: "Turn on Location?" naming the app by its desktop file, Settings at the start and Not now and Turn
//      on at the end; Turn on turns the switch on and answers true, after the switch is on
//   C  Not now: false, the switch off, the app remembered; its own ask is then answered false without a dialog, a
//      tap's still asks; Escape is a Not now as well; the app listed once
//   D  the switch turned on from anywhere empties the list
//   E  Settings: false, Settings opened on its Location page, nothing remembered
//   F  an app's own ask from behind another app: false, no dialog; from in front: the dialog
//   G  locked or the screen off: false, no dialog, nothing remembered; locking with the dialog up takes it away (false)
//   H  a second app asking while the dialog is up waits for its answer, which both get; the dialog names the first
//   I  the app leaving the bus takes the dialog away: false, nothing remembered; one of two leaving does not
//   J  destroyed with the dialog up: false, the dialog gone
//   K  buttons too wide for one line stack at the end, Turn on on top
//   L  in a sculpted look of the Top shade (Business, Space): the look's plate under the words, the
//      words in its colours, the buttons in its accent
import Clutter from 'gi://Clutter';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Shell from 'gi://Shell';
import St from 'gi://St';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';
import * as Signals from 'resource:///org/gnome/shell/misc/signals.js';

export const METRICS = {};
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
async function until(cond, ms) {
    const end = Date.now() + ms;
    while (Date.now() < end) {
        if (cond())
            return true;
        await sleep(50);
    }
    return cond();
}

let device = null;
const now = () => GLib.get_monotonic_time();
function touchscreen() {
    device ??= global.stage.context.get_backend().get_default_seat()
        .create_virtual_device(Clutter.InputDeviceType.TOUCHSCREEN_DEVICE);
    return device;
}
async function tap(actor) {
    if (!actor) {
        check('a button to tap', false);
        return;
    }
    const [x, y] = actor.get_transformed_position();
    const [w, h] = actor.get_transformed_size();
    touchscreen().notify_touch_down(now(), 0, x + w / 2, y + h / 2);
    await sleep(60);
    touchscreen().notify_touch_up(now(), 0);
    await sleep(100);
}
async function escape() {
    const keyboard = global.stage.context.get_backend().get_default_seat()
        .create_virtual_device(Clutter.InputDeviceType.KEYBOARD_DEVICE);
    keyboard.notify_keyval(now(), Clutter.KEY_Escape, Clutter.KeyState.PRESSED);
    keyboard.notify_keyval(now(), Clutter.KEY_Escape, Clutter.KeyState.RELEASED);
    await sleep(200);
}

function shot(name) {
    return new Promise(resolve => {
        try {
            const file = Gio.File.new_for_path(`${DIR}/shots/${name}.png`);
            const stream = file.replace(null, false, Gio.FileCreateFlags.NONE, null);
            new Shell.Screenshot().screenshot(false, stream, (o, res) => {
                try {
                    o.screenshot_finish(res);
                } catch (e) {
                    say('note: no picture', name, e.message);
                }
                stream.close(null);
                resolve();
            });
        } catch (e) {
            say('note: no picture', name, e.message);
            resolve();
        }
    });
}

class Keyguard extends Signals.EventEmitter {
    constructor() {
        super();
        this.showing = false;
    }

    set(showing) {
        this.showing = showing;
        this.emit('changed');
    }
}

function* actors(root) {
    for (const child of root.get_children()) {
        yield child;
        yield* actors(child);
    }
}
const button = (root, label) => root &&
    [...actors(root)].find(a => a instanceof St.Button && a.accessible_name === label);
const texts = root => root ? [...actors(root)].filter(a => a instanceof Clutter.Text).map(a => a.text) : [];
const dialogs = () => Main.layoutManager.modalDialogGroup.get_children().filter(a => a.visible &&
    a.name === 'vibeosDialog');
const dialogLayer = () => dialogs()[0] ?? null;

// the dialog up and laid out, its enter animation over (a tap before the first layout lands nowhere)
async function up(prompts) {
    await until(() => prompts.showing, 3000);
    await sleep(400);
}

// a promise's state without waiting for it
function watch(promise) {
    const p = {done: false, value: undefined};
    promise.then(v => {
        p.done = true;
        p.value = v;
    });
    return p;
}

export async function run() {
    await sleep(1000);
    const units = await import(`file://${DIR}/ext/units.js`);
    units.geometry.start();
    const {LocationPrompts} = await import(`file://${DIR}/ext/locationprompt.js`);
    const {Dialog} = await import(`file://${DIR}/ext/pairdialog.js`);
    Main.overview.hide();
    await until(() => !Main.overview.visible, 10000);

    const location = new Gio.Settings({schema_id: 'org.gnome.system.location'});
    const shellSettings = new Gio.Settings({schema_id: 'vibeos.Shell'});
    const notNow = () => shellSettings.get_strv('location-not-now');
    location.set_boolean('enabled', false);
    shellSettings.set_strv('location-not-now', []);

    const keyguard = new Keyguard();
    let front = 'vibeos.Navi';
    const opened = [];
    const prompts = new LocationPrompts(keyguard, {focus: () => front, settings: p => opened.push(p),
        settleMs: 300});
    const power = {interactive: true};
    prompts.power = power;
    await sleep(300);

    // A: on already
    location.set_boolean('enabled', true);
    let a = watch(prompts.ask('vibeos.Navi', false));
    await sleep(100);
    check('A: on already: true at once', a.done && a.value === true, JSON.stringify(a));
    check('A: no dialog', !prompts.showing && !dialogLayer());
    location.set_boolean('enabled', false);
    await sleep(100);

    // B: a tap's ask, Turn on
    a = watch(prompts.ask('vibeos.Navi', true));
    await up(prompts);
    let layer = dialogLayer();
    check('B: the dialog is up', prompts.showing && !!layer);
    let said = texts(layer);
    check('B: its title', said.includes('Turn on Location?'), said.join(' | '));
    check('B: it names the app by its desktop file', said.includes('Navi needs your location, and Location is off.'),
        said.join(' | '));
    const settingsB = button(layer, 'Settings'), notNowB = button(layer, 'Not now'), onB = button(layer, 'Turn on');
    check('B: its three buttons', !!settingsB && !!notNowB && !!onB);
    if (settingsB && notNowB && onB) {
        const [panelX] = layer.get_first_child().get_transformed_position();
        const [panelW] = layer.get_first_child().get_transformed_size();
        const x = b => b.get_transformed_position()[0];
        const right = b => x(b) + b.get_transformed_size()[0];
        check('B: Settings at the start', x(settingsB) - panelX < panelW / 3, `${x(settingsB) - panelX} of ${panelW}`);
        check('B: Not now then Turn on at the end', x(notNowB) < x(onB) && panelX + panelW - right(onB) < panelW / 6,
            `${x(notNowB)} ${x(onB)} ${right(onB)} ${panelX + panelW}`);
        check('B: one line', Math.abs(settingsB.get_transformed_position()[1] - onB.get_transformed_position()[1]) < 2);
    }
    await sleep(1000);
    await shot('location-prompt');
    await tap(onB);
    await sleep(100);
    check('B: Turn on turns the switch on', location.get_boolean('enabled'));
    check('B: ... the answer waits a moment for GeoClue', !a.done);
    await until(() => a.done, 2000);
    check('B: Turn on answers true', a.done && a.value === true, JSON.stringify(a));
    await until(() => !dialogLayer(), 2000);
    check('B: the dialog is gone', !prompts.showing && !dialogLayer());
    check('B: nothing remembered', notNow().length === 0, JSON.stringify(notNow()));
    location.set_boolean('enabled', false);
    await sleep(100);

    // C: Not now
    a = watch(prompts.ask('vibeos.Navi', false));
    await up(prompts);
    check('C: the app\'s own ask from in front: the dialog', prompts.showing);
    await tap(button(dialogLayer(), 'Not now'));
    await until(() => a.done, 2000);
    check('C: Not now answers false', a.done && a.value === false, JSON.stringify(a));
    check('C: the switch stays off', !location.get_boolean('enabled'));
    check('C: the app is remembered', JSON.stringify(notNow()) === '["vibeos.Navi"]', JSON.stringify(notNow()));
    await until(() => !dialogLayer(), 2000);
    a = watch(prompts.ask('vibeos.Navi', false));
    await sleep(300);
    check('C: its own ask then: false without a dialog', a.done && a.value === false && !prompts.showing &&
        !dialogLayer(), JSON.stringify(a));
    a = watch(prompts.ask('vibeos.Navi', true));
    await up(prompts);
    check('C: a tap\'s ask still asks', prompts.showing);
    await escape();
    await until(() => a.done, 2000);
    check('C: Escape: false', a.done && a.value === false, JSON.stringify(a));
    check('C: ... the app listed once', JSON.stringify(notNow()) === '["vibeos.Navi"]', JSON.stringify(notNow()));
    await until(() => !dialogLayer(), 2000);
    front = 'vibeos.Weather';
    a = watch(prompts.ask('vibeos.Weather', false));
    await up(prompts);
    await tap(button(dialogLayer(), 'Not now'));
    await until(() => a.done, 2000);
    check('C: a second app remembered too', JSON.stringify(notNow()) === '["vibeos.Navi","vibeos.Weather"]',
        JSON.stringify(notNow()));
    await until(() => !dialogLayer(), 2000);

    // D: turned on from anywhere (the quick settings' tile)
    location.set_boolean('enabled', true);
    await sleep(200);
    check('D: the switch on empties the list', notNow().length === 0, JSON.stringify(notNow()));
    location.set_boolean('enabled', false);
    await sleep(100);

    // E: Settings
    front = 'vibeos.Navi';
    a = watch(prompts.ask('vibeos.Navi', true));
    await up(prompts);
    await tap(button(dialogLayer(), 'Settings'));
    await until(() => a.done, 2000);
    check('E: Settings answers false', a.done && a.value === false, JSON.stringify(a));
    check('E: Settings opens on its Location page', JSON.stringify(opened) === '["location"]', JSON.stringify(opened));
    check('E: nothing remembered', notNow().length === 0, JSON.stringify(notNow()));
    check('E: the switch stays off', !location.get_boolean('enabled'));
    await until(() => !dialogLayer(), 2000);

    // F: an app's own ask from behind another
    front = 'org.example.Maps';
    a = watch(prompts.ask('vibeos.Navi', false));
    await sleep(300);
    check('F: from behind: false without a dialog', a.done && a.value === false && !dialogLayer(), JSON.stringify(a));
    front = null;
    a = watch(prompts.ask('vibeos.Navi', false));
    await sleep(300);
    check('F: with nothing in front: the same', a.done && a.value === false && !dialogLayer(), JSON.stringify(a));
    front = 'vibeos.Navi';

    // G: locked, the screen off
    keyguard.set(true);
    a = watch(prompts.ask('vibeos.Navi', true));
    await sleep(300);
    check('G: locked: false without a dialog', a.done && a.value === false && !dialogLayer(), JSON.stringify(a));
    keyguard.set(false);
    power.interactive = false;
    a = watch(prompts.ask('vibeos.Navi', true));
    await sleep(300);
    check('G: the screen off: false without a dialog', a.done && a.value === false && !dialogLayer(),
        JSON.stringify(a));
    power.interactive = true;
    a = watch(prompts.ask('vibeos.Navi', true));
    await up(prompts);
    keyguard.set(true);
    await until(() => a.done, 2000);
    check('G: locking takes the dialog away: false', a.done && a.value === false, JSON.stringify(a));
    await until(() => !dialogLayer(), 2000);
    check('G: ... the dialog gone', !prompts.showing && !dialogLayer());
    check('G: nothing remembered in all that', notNow().length === 0, JSON.stringify(notNow()));
    keyguard.set(false);

    // H: two apps
    a = watch(prompts.ask('vibeos.Navi', true));
    await up(prompts);
    const b = watch(prompts.ask('vibeos.Weather', false));
    await sleep(300);
    check('H: one dialog', dialogs().length === 1, `${dialogs().length}`);
    check('H: the second waits', !b.done);
    check('H: it names the first app', texts(dialogLayer()).includes('Navi needs your location, and Location is off.'));
    await tap(button(dialogLayer(), 'Turn on'));
    await until(() => a.done && b.done, 2000);
    check('H: both get the answer', a.value === true && b.value === true, `${JSON.stringify(a)} ${JSON.stringify(b)}`);
    location.set_boolean('enabled', false);
    await until(() => !dialogLayer(), 2000);

    // I: the app leaving the bus
    const address = Gio.dbus_address_get_for_bus_sync(Gio.BusType.SESSION, null);
    const connect = () => Gio.DBusConnection.new_for_address_sync(address,
        Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION, null, null);
    let app = connect();
    a = watch(prompts.ask('vibeos.Navi', true, Gio.DBus.session, app.get_unique_name()));
    await up(prompts);
    app.close_sync(null);
    await until(() => a.done, 3000);
    check('I: the app gone: false', a.done && a.value === false, JSON.stringify(a));
    await until(() => !dialogLayer(), 2000);
    check('I: ... the dialog away', !prompts.showing && !dialogLayer());
    check('I: nothing remembered', notNow().length === 0, JSON.stringify(notNow()));
    app = connect();
    const other = connect();
    a = watch(prompts.ask('vibeos.Navi', true, Gio.DBus.session, app.get_unique_name()));
    await up(prompts);
    const c = watch(prompts.ask('vibeos.Weather', true, Gio.DBus.session, other.get_unique_name()));
    app.close_sync(null);
    await until(() => a.done, 3000);
    await sleep(200);
    check('I: one of two gone: it gets false', a.done && a.value === false);
    check('I: ... the dialog stays for the other', prompts.showing && !c.done);
    await tap(button(dialogLayer(), 'Turn on'));
    await until(() => c.done, 2000);
    check('I: ... which gets the answer', c.value === true, JSON.stringify(c));
    other.close_sync(null);
    location.set_boolean('enabled', false);
    await until(() => !dialogLayer(), 2000);

    // J: destroyed with the dialog up
    a = watch(prompts.ask('vibeos.Navi', true));
    await up(prompts);
    prompts.destroy();
    await until(() => a.done, 2000);
    check('J: destroyed: false', a.done && a.value === false, JSON.stringify(a));
    await until(() => !dialogLayer(), 2000);
    check('J: the dialog gone', !dialogLayer());

    // K: too wide for one line (a long translation): stacked at the end, Turn on on top
    class Narrow extends Dialog {
        get _innerW() {
            return units.dp(150);
        }
    }
    const narrow = new Narrow({kind: 'location', name: 'Navi'}, () => {});
    narrow.show();
    await sleep(500);
    layer = dialogLayer();
    const [s, n, o] = ['Settings', 'Not now', 'Turn on'].map(l => button(layer, l));
    if (s && n && o) {
        const y = btn => btn.get_transformed_position()[1];
        check('K: stacked, Turn on on top', y(o) < y(n) && y(n) < y(s), `${y(o)} ${y(n)} ${y(s)}`);
        const [px] = layer.get_first_child().get_transformed_position();
        const [pw] = layer.get_first_child().get_transformed_size();
        const ends = [s, n, o].map(btn => px + pw - (btn.get_transformed_position()[0] + btn.get_transformed_size()[0]));
        check('K: ... at the end', ends.every(e => Math.abs(e - ends[0]) < 2), ends.join(' '));
    } else {
        check('K: the three buttons', false);
    }
    await shot('location-prompt-stacked');
    narrow.close();
    await until(() => !dialogLayer(), 2000);

    // L: the sculpted looks
    const {SKINS, SkinSurface} = await import(`file://${DIR}/ext/skin.js`);
    const rgb = c => [c.red, c.green, c.blue].join(',');
    const textOf = (root, str) => [...actors(root)].find(a => a instanceof Clutter.Text && a.text === str);
    for (const look of ['vibeos-business', 'vibeos-space']) {
        shellSettings.set_string('shade-notification-theme', look);
        const skin = SKINS[look];
        const d = new Dialog({kind: 'location', name: 'Navi'}, () => {});
        d.show();
        // (its plate's picture is made on its first frame, which under qemu takes long: the enter animation over,
        // and a frame drawn after it)
        await until(() => !d._anim, 20000);
        await sleep(1500);
        layer = dialogLayer();
        const plates = layer ? [...actors(layer)].filter(a => a instanceof SkinSurface) : [];
        check(`L ${look}: the look's plate`, plates.length === 1 && plates[0].visible && plates[0].skin === skin,
            `${plates.length}`);
        const sheet = layer?.get_first_child();
        if (plates.length && sheet) {
            const [pw, ph] = plates[0].get_size(), m = plates[0].margin;
            check(`L ${look}: ... as large as the dialog`, Math.abs(pw - 2 * m - sheet.width) < 2 &&
                Math.abs(ph - 2 * m - sheet.height) < 2, `${pw} ${ph} ${m} ${sheet.width} ${sheet.height}`);
        }
        const t = layer && textOf(layer, 'Turn on Location?');
        const body = layer && textOf(layer, 'Navi needs your location, and Location is off.');
        const on = layer && textOf(layer, 'Turn on');
        check(`L ${look}: the words in its colours`, !!t && !!body && rgb(t.color) === skin.text.label.join(',') &&
            rgb(body.color) === skin.text.secondary.join(','), t && body ? `${rgb(t.color)} ${rgb(body.color)}` : '');
        check(`L ${look}: the buttons in its accent`, !!on && rgb(on.color) === skin.accent.join(','),
            on ? rgb(on.color) : '');
        await shot(`location-prompt-${look}`);
        d.close();
        await until(() => !dialogLayer(), 2000);
    }
    shellSettings.set_string('shade-notification-theme', 'vibeos');
    const plain = new Dialog({kind: 'location', name: 'Navi'}, () => {});
    plain.show();
    await sleep(500);
    layer = dialogLayer();
    check('L: the VibeOS look again: no plate', layer && ![...actors(layer)].some(a => a instanceof SkinSurface));
    plain.close();
    await until(() => !dialogLayer(), 2000);

    say(failures ? `FAILED ${failures}` : 'ALL PASSED');
    if (failures)
        throw new Error(`${failures} checks failed`);
}
