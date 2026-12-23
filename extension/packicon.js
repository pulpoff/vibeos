// An app's icon from one of the launcher's icon packs (vibeos-launcher/iconpacks/<pack>: gnome-map.json maps desktop
// ids to its drawables, appfilter.json Android packages, icons/<drawable>.png the pictures), found the way the
// launcher finds it (vibeos-launcher/src/icons.c current_pack): a GNOME app by its id; one of ours by the pack's own
// entry for it, else the one for the GNOME app it took over, else for the Android app it copies; an Android app
// (Waydroid's waydroid.<package>.desktop) by its package. For the notifications in a sculpted look whose pack draws
// its coins (skinbusiness.js card.pack). A pack is read once, when it is first asked for (the look's choice).
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';

// as icons.c's ours[] (keep the two together): our app, the GNOME app it took over, the Android apps it copies
const OURS = [
    ['vibeos.Dialer.desktop', 'org.gnome.Calls.desktop',
        ['com.android.dialer', 'com.google.android.dialer', 'com.samsung.android.dialer', 'com.oneplus.dialer']],
    ['vibeos.Messaging.desktop', 'sm.puri.Chatty.desktop', ['com.android.messaging',
        'com.google.android.apps.messaging', 'com.samsung.android.messaging', 'com.oneplus.mms']],
    ['vibeos.Contacts.desktop', 'org.gnome.Contacts.desktop', ['com.android.contacts',
        'com.google.android.contacts', 'com.samsung.android.contacts', 'com.oneplus.contacts']],
    ['vibeos.Clock.desktop', 'org.gnome.clocks.desktop', ['com.android.deskclock', 'com.google.android.deskclock',
        'com.sec.android.app.clockpackage', 'com.oneplus.deskclock']],
    ['vibeos.Calendar.desktop', 'org.gnome.Calendar.desktop', ['org.lineageos.etar', 'com.android.calendar',
        'com.google.android.calendar', 'com.samsung.android.calendar', 'com.oneplus.calendar']],
    ['vibeos.Calculator.desktop', 'org.gnome.Calculator.desktop', ['com.android.calculator2',
        'com.google.android.calculator', 'com.sec.android.app.popupcalculator', 'com.oneplus.calculator']],
    ['vibeos.Camera.desktop', 'org.gnome.Snapshot.desktop', ['org.lineageos.aperture', 'com.android.camera2',
        'com.android.camera', 'com.google.android.GoogleCamera', 'com.sec.android.app.camera', 'com.oneplus.camera']],
    ['vibeos.Gallery.desktop', 'org.gnome.Loupe.desktop', ['com.android.gallery3d', 'com.google.android.apps.photos',
        'com.sec.android.gallery3d', 'com.miui.gallery', 'com.oneplus.gallery']],
    ['vibeos.Files.desktop', 'org.gnome.Nautilus.desktop', ['com.alphainventor.filemanager',
        'com.android.documentsui', 'com.google.android.apps.nbu.files', 'com.sec.android.app.myfiles',
        'com.oneplus.filemanager']],
    ['vibeos.Documents.desktop', 'org.gnome.Papers.desktop', ['com.google.android.apps.pdfviewer']],
    ['vibeos.Browser.desktop', 'org.gnome.Epiphany.desktop', ['org.lineageos.jelly', 'com.android.browser',
        'com.sec.android.app.sbrowser']],
    ['vibeos.Settings.desktop', 'org.gnome.Settings.desktop', ['com.android.settings']],
    ['vibeos.Weather.desktop', 'org.gnome.Weather.desktop', ['com.google.android.apps.weather',
        'net.oneplus.weather', 'com.sec.android.daemonapp']],
    ['vibeos.Compass.desktop', null, ['com.vincentlee.compass', 'com.coloros.compass', 'com.oneplus.compass',
        'com.google.android.apps.compass']],
    ['vibeos.Terminal.desktop', 'org.gnome.Console.desktop', ['com.termux']],
    ['vibeos.Podcasts.desktop', null, ['com.google.android.apps.podcasts', 'au.com.shiftyjelly.pocketcasts',
        'com.bambuna.podcastaddict', 'fm.player', 'com.podcast.podcasts']],
];
const OURS_BY_ID = new Map(OURS.map(([id, gnome, android]) => [id, {gnome, android}]));

const packs = new Map();        // pack -> {dir, map, filter} or null (not installed)

function readJson(path) {
    try {
        const [, bytes] = GLib.file_get_contents(path);
        const o = JSON.parse(new TextDecoder().decode(bytes));
        return o && typeof o === 'object' ? o : null;
    } catch {
        return null;
    }
}

// the pack's files, from the user's data dir first, then the system's ($XDG_DATA_DIRS), as the launcher looks
function loadPack(pack) {
    if (packs.has(pack))
        return packs.get(pack);
    let found = null;
    for (const data of [GLib.get_user_data_dir(), ...GLib.get_system_data_dirs()]) {
        const dir = GLib.build_filenamev([data, 'vibeos-launcher', 'iconpacks', pack]);
        const map = readJson(GLib.build_filenamev([dir, 'gnome-map.json']));
        if (!map)
            continue;
        found = {dir, map, filter: readJson(GLib.build_filenamev([dir, 'appfilter.json'])) ?? {}};
        break;
    }
    packs.set(pack, found);
    return found;
}

const drawableOf = v => (typeof v === 'string' && v ? v : null);

// @pack's picture for the app with desktop id @id, as a Gio.FileIcon, or null (no pack, or the pack has none for it)
export function packIcon(pack, id) {
    const p = id ? loadPack(pack) : null;
    if (!p)
        return null;
    let drawable = drawableOf(p.map[id]);
    const ours = OURS_BY_ID.get(id);
    if (!drawable && ours) {
        drawable = ours.gnome ? drawableOf(p.map[ours.gnome]) : null;
        for (const pkg of ours.android) {
            if (drawable)
                break;
            drawable = drawableOf(p.filter[pkg]);
        }
    }
    const android = id.match(/^waydroid\.(.+)\.desktop$/);
    if (!drawable && android)
        drawable = drawableOf(p.filter[android[1]]);
    if (!drawable)
        return null;
    const file = Gio.File.new_for_path(GLib.build_filenamev([p.dir, 'icons', `${drawable}.png`]));
    return file.query_exists(null) ? new Gio.FileIcon({file}) : null;
}
