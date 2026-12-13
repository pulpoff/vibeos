// charging-sound-check.js (run by charging-sound.sh): chargesound.js keeps libcanberra's <event>.disabled files in the
// user's sounds directory while vibeos.Shell's charging-sounds is off, in a temporary data directory against the real
// schema on a memory GSettings backend. No sound, no shell, no device.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';

import {CHARGING_SOUNDS_KEY, ChargingSounds, disabledFiles} from './chargesound.js';

let failed = 0;
const check = (name, ok, detail = '') => {
    print(`${ok ? 'PASS' : 'FAIL'} ${name} ${ok ? '' : detail}`);
    if (!ok)
        failed++;
};
const exists = path => GLib.file_test(path, GLib.FileTest.EXISTS);
const spin = ms => new Promise(resolve => GLib.timeout_add(GLib.PRIORITY_DEFAULT, ms, () => {
    resolve();
    return GLib.SOURCE_REMOVE;
}));

const dataDir = GLib.dir_make_tmp('charging-sound-XXXXXX');
const shell = new Gio.Settings({schema_id: 'vibeos.Shell'});
shell.reset(CHARGING_SOUNDS_KEY);
const sound = new Gio.Settings({schema_id: 'org.gnome.desktop.sound'});
sound.set_string('theme-name', 'freedesktop');

check('files: freedesktop alone', disabledFiles(dataDir, 'freedesktop').length === 2);
check('files: another theme and freedesktop', disabledFiles(dataDir, 'ocean').length === 4);
check('files: where libcanberra looks', disabledFiles(dataDir, 'freedesktop')[0] ===
    `${dataDir}/sounds/freedesktop/stereo/power-plug.disabled`);

const mine = new ChargingSounds({settings: shell, sound, dataDir});
check('on by default: no files', disabledFiles(dataDir, 'freedesktop').every(f => !exists(f)));
shell.set_boolean(CHARGING_SOUNDS_KEY, false);
await spin(50);
check('switched off: both files, empty', disabledFiles(dataDir, 'freedesktop').every(f => exists(f) &&
    GLib.file_get_contents(f)[1].length === 0));
sound.set_string('theme-name', 'ocean');
await spin(50);
check('another theme: its files too', disabledFiles(dataDir, 'ocean').every(exists));
sound.set_string('theme-name', 'freedesktop');
await spin(50);
check('back to freedesktop: ocean\'s are given back', disabledFiles(dataDir, 'ocean').slice(0, 2).every(f => !exists(f)) &&
    disabledFiles(dataDir, 'freedesktop').every(exists));
shell.set_boolean(CHARGING_SOUNDS_KEY, true);
await spin(50);
check('switched on: the files and the directories are gone', disabledFiles(dataDir, 'freedesktop').every(f => !exists(f)) &&
    !exists(`${dataDir}/sounds`));
// a file of the user's, not empty: let be
const own = `${dataDir}/sounds/freedesktop/stereo/power-plug.disabled`;
GLib.mkdir_with_parents(GLib.path_get_dirname(own), 0o755);
GLib.file_set_contents(own, 'mine');
shell.set_boolean(CHARGING_SOUNDS_KEY, false);
await spin(50);
shell.set_boolean(CHARGING_SOUNDS_KEY, true);
await spin(50);
check('a file that is not ours is let be', exists(own) && GLib.file_get_contents(own)[1].length === 4);
mine.destroy();
GLib.spawn_command_line_sync(`rm -rf ${dataDir}`);
print(failed ? `${failed} FAILED` : 'all passed');
imports.system.exit(failed ? 1 : 0);
