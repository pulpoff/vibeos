// pack-icon.sh's checks: a pack's picture for a GNOME app by its id, for one of ours by its own entry, the GNOME app
// it took over or the Android app it copies, for an Android app by its package; none for an app the pack has no
// picture for, for a drawable whose picture is missing, or without the pack; the user's pack before the system's.
// The packs are read once: each case has a pack of its own.
import GLib from 'gi://GLib';
import System from 'system';

import {packIcon} from './packicon.js';

const T = GLib.getenv('TEST_DATA');
let failures = 0;
function check(ok, what) {
    print(`${ok ? 'ok' : 'FAIL'}: ${what}`);
    if (!ok)
        failures++;
}

// a pack in @data (user or system): its maps and an empty picture for each of @pictures
function pack(data, name, map, filter, pictures) {
    const dir = GLib.build_filenamev([T, data, 'vibeos-launcher', 'iconpacks', name]);
    GLib.mkdir_with_parents(GLib.build_filenamev([dir, 'icons']), 0o755);
    GLib.file_set_contents(GLib.build_filenamev([dir, 'gnome-map.json']), JSON.stringify(map));
    if (filter)
        GLib.file_set_contents(GLib.build_filenamev([dir, 'appfilter.json']), JSON.stringify(filter));
    for (const p of pictures)
        GLib.file_set_contents(GLib.build_filenamev([dir, 'icons', `${p}.png`]), 'png');
    return dir;
}
const pathOf = icon => icon?.get_file().get_path() ?? null;
const picture = (dir, name) => GLib.build_filenamev([dir, 'icons', `${name}.png`]);

const a = pack('system', 'a', {'org.gnome.Nautilus.desktop': 'files', 'org.gnome.clocks.desktop': 'clock',
    'vibeos.Settings.desktop': 'gear', 'org.gnome.Weather.desktop': 'gone'},
{'com.android.messaging': 'bubbles', 'org.example.app': 'example'}, ['files', 'clock', 'gear', 'bubbles', 'example']);
check(pathOf(packIcon('a', 'org.gnome.Nautilus.desktop')) === picture(a, 'files'), 'a GNOME app by its id');
check(pathOf(packIcon('a', 'vibeos.Settings.desktop')) === picture(a, 'gear'), 'one of ours by its own entry');
check(pathOf(packIcon('a', 'vibeos.Clock.desktop')) === picture(a, 'clock'),
    'one of ours by the GNOME app it took over (Clock: GNOME Clocks)');
check(pathOf(packIcon('a', 'vibeos.Messaging.desktop')) === picture(a, 'bubbles'),
    'one of ours by the Android app it copies (Messaging: com.android.messaging)');
check(pathOf(packIcon('a', 'waydroid.org.example.app.desktop')) === picture(a, 'example'),
    'an Android app by its package');
check(packIcon('a', 'org.gnome.Weather.desktop') === null, 'none for a drawable whose picture is missing');
check(packIcon('a', 'org.example.Other.desktop') === null, 'none for an app the pack has no picture for');
check(packIcon('a', '') === null && packIcon('none', 'org.gnome.Nautilus.desktop') === null,
    'none without an app or without the pack');

pack('system', 'b', {'org.gnome.Nautilus.desktop': 'system-files'}, null, ['system-files']);
const bUser = pack('user', 'b', {'org.gnome.Nautilus.desktop': 'user-files'}, null, ['user-files']);
check(pathOf(packIcon('b', 'org.gnome.Nautilus.desktop')) === picture(bUser, 'user-files'),
    "the user's pack before the system's");

pack('system', 'c', {}, null, []);
GLib.file_set_contents(GLib.build_filenamev([T, 'system', 'vibeos-launcher', 'iconpacks', 'c', 'gnome-map.json']),
    'not json');
check(packIcon('c', 'org.gnome.Nautilus.desktop') === null, 'none from a pack whose map cannot be read');

print(failures ? `${failures} failed` : 'all passed');
System.exit(failures ? 1 : 0);
