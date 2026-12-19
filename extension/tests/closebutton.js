// closebutton.js against the real vibeos.Interface schema and a stand-in seat (closebutton.sh runs it). GNOME's
// button-layout is a stand-in schema with the same key and default.
//
//   rule      closeButtonShown for every setting, docked or not, pointer or not.
//   layouts   the layout written for each of those twelve, and the default put back by destroy().
//   live      a mouse plugged in and out (touch-mode), the setting changed, in one session.
//   own       the user's own layout: kept while the × shows, hidden over, put back at the end; one they change while it is
//             hidden is the one put back.
//   restart   the shell ends without destroy() (logout, reboot, crash) while the × is hidden: the next one finds ":" in
//             dconf and puts the user's layout back (or the default, where they had none) whenever the × shows.
//   absent    no vibeos.Interface key (second run): "auto", and no seat: a pointer.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import GObject from 'gi://GObject';
import System from 'system';

import {CloseButton, closeButtonShown, NO_BUTTONS} from './closebutton.js';

// GNOME Shell's connectObject and disconnectObject (misc/signalTracker.js), as far as closebutton.js uses them
GObject.Object.prototype.connectObject = function (...args) {
    const owner = args.pop();
    const ids = (this._testIds ??= new Map());
    if (!ids.has(owner))
        ids.set(owner, []);
    for (let i = 0; i < args.length; i += 2)
        ids.get(owner).push(this.connect(args[i], args[i + 1]));
};
GObject.Object.prototype.disconnectObject = function (owner) {
    (this._testIds?.get(owner) ?? []).splice(0).forEach(id => this.disconnect(id));
};

const SCHEMA_ABSENT = GLib.getenv('VIBEOS_TEST_NO_SCHEMA') === '1';
const DEFAULT = 'appmenu:close';

let failures = 0;
function check(name, ok, detail = '') {
    print(ok ? 'PASS' : 'FAIL', name, detail);
    if (!ok)
        failures++;
}

function sleep(ms) {
    return new Promise(resolve => GLib.timeout_add(GLib.PRIORITY_DEFAULT, ms, () => {
        resolve();
        return GLib.SOURCE_REMOVE;
    }));
}

// ClutterSeat's touch-mode: a property, and the getter the shell's code calls
const Seat = GObject.registerClass({
    Properties: {
        'touch-mode': GObject.ParamSpec.boolean('touch-mode', null, null, GObject.ParamFlags.READWRITE, false),
    },
}, class Seat extends GObject.Object {
    get_touch_mode() {
        return this.touch_mode;
    }
});

const wm = new Gio.Settings({schema_id: 'org.gnome.desktop.wm.preferences'});
const layout = () => wm.get_string('button-layout');
const interfaceSettings = SCHEMA_ABSENT ? null : new Gio.Settings({schema_id: 'vibeos.Interface'});
const setMode = mode => interfaceSettings.set_string('window-close-button', mode);

// the phone's touchscreen alone, or with a pointer
const seat = pointer => new Seat({touch_mode: !pointer});

if (SCHEMA_ABSENT) {
    check('no vibeos.Interface key: the schema is not there', !Gio.SettingsSchemaSource.get_default()
        .lookup('vibeos.Interface', true));
    const phone = new CloseButton(false, seat(false));
    check('absent: "auto"', phone.mode === 'auto');
    check('absent, touchscreen alone: no buttons', layout() === NO_BUTTONS, layout());
    phone.destroy();
    const docked = new CloseButton(true, seat(false));
    check('absent, docked: the default', layout() === DEFAULT, layout());
    docked.destroy();
    check('absent: the default put back', layout() === DEFAULT && wm.get_user_value('button-layout') === null);
    print(failures ? `${failures} FAILED` : 'all passed');
    System.exit(failures ? 1 : 0);
}

check('the setting defaults to "auto"', interfaceSettings.get_string('window-close-button') === 'auto');
check('the layout starts as GNOME has it', layout() === DEFAULT && wm.get_user_value('button-layout') === null);

// rule and layouts: [mode, docked, pointer, shown]
const TABLE = [
    ['auto', false, false, false],
    ['auto', false, true, true],
    ['auto', true, false, true],
    ['auto', true, true, true],
    ['always', false, false, true],
    ['always', false, true, true],
    ['always', true, false, true],
    ['always', true, true, true],
    ['never', false, false, false],
    ['never', false, true, false],
    ['never', true, false, false],
    ['never', true, true, false],
];
for (const [mode, docked, pointer, shown] of TABLE) {
    const name = `${mode}, ${docked ? 'docked' : 'phone'}, ${pointer ? 'pointer' : 'touchscreen alone'}`;
    check(`rule: ${name}`, closeButtonShown(mode, {docked, pointer}) === shown);
    setMode(mode);
    const button = new CloseButton(docked, seat(pointer));
    check(`layout: ${name}`, layout() === (shown ? DEFAULT : NO_BUTTONS), layout());
    button.destroy();
    check(`destroy: ${name}`, layout() === DEFAULT && wm.get_user_value('button-layout') === null, layout());
}
// a tablet's window mode (vibeos.Interface window-mode): the × as with a pointer, unless "never"
for (const [mode, shown] of [['auto', true], ['always', true], ['never', false]]) {
    check(`rule: ${mode}, a tablet's window mode, touchscreen alone`,
        closeButtonShown(mode, {docked: false, pointer: false, windows: true}) === shown);
}
check('an unknown mode is "auto"', closeButtonShown('sometimes', {docked: false, pointer: false}) === false &&
    closeButtonShown('sometimes', {docked: false, pointer: true}) === true);

// live: the phone, "auto"
setMode('auto');
const mouse = seat(false);
const live = new CloseButton(false, mouse);
check('live: touchscreen alone', layout() === NO_BUTTONS, layout());
mouse.touch_mode = false;
await sleep(20);
check('live: a mouse plugged in', layout() === DEFAULT, layout());
mouse.touch_mode = true;
await sleep(20);
check('live: the mouse unplugged', layout() === NO_BUTTONS, layout());
setMode('always');
await sleep(20);
check('live: "always" at once', layout() === DEFAULT, layout());
mouse.touch_mode = false;
mouse.touch_mode = true;
await sleep(20);
check('live: "always" keeps it without the mouse', layout() === DEFAULT, layout());
setMode('never');
await sleep(20);
check('live: "never" at once', layout() === NO_BUTTONS, layout());
mouse.touch_mode = false;
await sleep(20);
check('live: "never" with a mouse', layout() === NO_BUTTONS, layout());
setMode('auto');
await sleep(20);
check('live: back to "auto" with the mouse', layout() === DEFAULT, layout());
mouse.touch_mode = true;
await sleep(20);
interfaceSettings.set_boolean('window-mode', true);
await sleep(20);
check('live: a tablet\'s window mode on, touchscreen alone: the ×', layout() === DEFAULT, layout());
setMode('never');
await sleep(20);
check('live: window mode, "never"', layout() === NO_BUTTONS, layout());
setMode('auto');
interfaceSettings.set_boolean('window-mode', false);
await sleep(20);
check('live: window mode off again: no buttons', layout() === NO_BUTTONS, layout());
live.destroy();
mouse.touch_mode = true;
await sleep(20);
check('live: after destroy nothing follows the mouse', layout() === DEFAULT, layout());
setMode('never');
await sleep(20);
check('live: nor the setting', layout() === DEFAULT, layout());

// own: a layout the user set
const OWN = 'close,minimize:maximize';
wm.set_string('button-layout', OWN);
setMode('auto');
const shown = new CloseButton(false, seat(true));
check('own: shown, kept', layout() === OWN, layout());
shown.destroy();
check('own: destroy keeps it', layout() === OWN && wm.get_user_value('button-layout').get_string()[0] === OWN);

const hidden = new CloseButton(false, seat(false));
check('own: hidden', layout() === NO_BUTTONS, layout());
setMode('always');
await sleep(20);
check('own: shown again, theirs back', layout() === OWN, layout());
setMode('never');
await sleep(20);
check('own: hidden again', layout() === NO_BUTTONS, layout());
wm.set_string('button-layout', 'minimize,close:');
await sleep(20);
check('own: a layout set meanwhile is hidden too', layout() === NO_BUTTONS, layout());
setMode('always');
await sleep(20);
check('own: and is what shows', layout() === 'minimize,close:', layout());
setMode('never');
await sleep(20);
hidden.destroy();
check('own: destroy puts the last of theirs back', layout() === 'minimize,close:', layout());

// shown, the user changes it: that is the one put back
setMode('always');
const watching = new CloseButton(false, seat(false));
wm.set_string('button-layout', 'close:');
await sleep(20);
check('own: changed while shown, left alone', layout() === 'close:', layout());
watching.destroy();
check('own: and put back', layout() === 'close:');

// no user value: the default comes back through reset, so the key is not the user's afterwards
wm.reset('button-layout');
setMode('never');
const fresh = new CloseButton(false, seat(true));
check('none of theirs: hidden', layout() === NO_BUTTONS);
fresh.destroy();
check('none of theirs: reset, not written', wm.get_user_value('button-layout') === null && layout() === DEFAULT);

// restart: the shell is gone with ":" in dconf; its signals die with it, nothing is put back
const kill = button => {
    button._interface?.disconnectObject(button);
    button._seat?.disconnectObject(button);
    button._wm.disconnectObject(button);
};
const saved = () => interfaceSettings.get_string('saved-button-layout');
// [name, mode, docked, pointer] of the session after the restart, where the × shows
const RESTARTS = [
    ['docked', 'auto', true, false],
    ['mouse', 'auto', false, true],
    ['always', 'always', false, false],
];
for (const [own, mine] of [['their layout', OWN], ['no layout of theirs', null]]) {
    for (const [name, mode, docked, pointer] of RESTARTS) {
        if (mine)
            wm.set_string('button-layout', mine);
        else
            wm.reset('button-layout');
        setMode('auto');
        const before = new CloseButton(false, seat(false));
        check(`restart, ${own}: hidden before`, layout() === NO_BUTTONS && saved() === (mine ?? ''), saved());
        kill(before);
        setMode(mode);
        const after = new CloseButton(docked, seat(pointer));
        check(`restart, ${own}, ${name}: the × shows`, layout() === (mine ?? DEFAULT), layout());
        check(`restart, ${own}, ${name}: theirs is back for good`, mine ?
            wm.get_user_value('button-layout')?.get_string()[0] === mine : wm.get_user_value('button-layout') === null);
        check(`restart, ${own}, ${name}: nothing left saved`, saved() === '', saved());
        after.destroy();
        check(`restart, ${own}, ${name}: destroy keeps it`, layout() === (mine ?? DEFAULT), layout());
    }
    // restarted into a session that hides it again: ":" is not taken for theirs
    if (mine)
        wm.set_string('button-layout', mine);
    else
        wm.reset('button-layout');
    setMode('auto');
    const before = new CloseButton(false, seat(false));
    kill(before);
    const again = new CloseButton(false, seat(false));
    check(`restart, ${own}: hidden again`, layout() === NO_BUTTONS && saved() === (mine ?? ''), layout());
    again.destroy();
    check(`restart, ${own}: hidden again, destroy`, layout() === (mine ?? DEFAULT) && saved() === '', layout());
}
wm.reset('button-layout');

// no seat: a pointer is assumed (no way to tell it is not there)
setMode('auto');
const blind = new CloseButton(false, null);
check('no seat: shown', layout() === DEFAULT, layout());
blind.destroy();

print(failures ? `${failures} FAILED` : 'all passed');
System.exit(failures ? 1 : 0);
