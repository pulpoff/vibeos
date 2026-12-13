// The charger's plug and unplug sounds. GNOME's settings daemon (gsd-power) plays the sound theme's power-plug and
// power-unplug through libcanberra as the charger comes and goes; nothing in it can be told not to. Settings > Sound
// and vibration > System sounds > Charging sounds (vibeos.Shell charging-sounds, on by default) turns them off, and
// libcanberra has a way to say it: a file named <event>.disabled in a sound theme's directory means "no sound for this
// event" (CA_ERROR_DISABLED), and the user's own data directory is read before the system's. So with the switch off the
// shell keeps two empty files there, for the theme in use and for freedesktop (the one the others fall back to), and
// takes them away when it is on. Nothing else in those directories is touched, and a file that is there already is
// let be. The files stay when the shell does not run, as the user's setting does.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';


const SCHEMA = 'vibeos.Shell';

export const CHARGING_SOUNDS_KEY = 'charging-sounds';
export const EVENTS = ['power-plug', 'power-unplug'];
const FALLBACK_THEME = 'freedesktop';
const PROFILE = 'stereo';

// the directories the files are in: the theme in use (org.gnome.desktop.sound's theme-name) and freedesktop
export function disabledFiles(dataDir, theme) {
    const themes = [...new Set([theme || FALLBACK_THEME, FALLBACK_THEME])];
    return themes.flatMap(name => EVENTS.map(event =>
        GLib.build_filenamev([dataDir, 'sounds', name, PROFILE, `${event}.disabled`])));
}

export class ChargingSounds {
    // @settings vibeos.Shell's, @sound org.gnome.desktop.sound's (theme-name), @dataDir the user's data directory: all
    // replaceable, for the tests
    constructor({settings, sound, dataDir} = {}) {
        const source = Gio.SettingsSchemaSource.get_default();
        const lookup = id => source?.lookup(id, true) ? new Gio.Settings({schema_id: id}) : null;
        this._settings = settings === undefined ? lookup(SCHEMA) : settings;
        this._sound = sound === undefined ? lookup('org.gnome.desktop.sound') : sound;
        this._dataDir = dataDir ?? GLib.get_user_data_dir();
        this._files = [];
        if (!this._settings?.settings_schema?.has_key(CHARGING_SOUNDS_KEY))
            return;
        this._ids = [[this._settings, this._settings.connect(`changed::${CHARGING_SOUNDS_KEY}`, () => this._sync())]];
        if (this._sound?.settings_schema?.has_key('theme-name'))
            this._ids.push([this._sound, this._sound.connect('changed::theme-name', () => this._sync())]);
        this._sync();
    }

    get on() {
        return this._settings?.settings_schema?.has_key(CHARGING_SOUNDS_KEY)
            ? this._settings.get_boolean(CHARGING_SOUNDS_KEY) : true;
    }

    _sync() {
        const theme = this._sound?.settings_schema?.has_key('theme-name') ? this._sound.get_string('theme-name') : '';
        const files = disabledFiles(this._dataDir, theme);
        // a theme that is no longer the one in use gives its files back too
        for (const file of new Set([...this._files, ...files])) {
            if (this.on || !files.includes(file))
                this._remove(file);
            else
                this._make(file);
        }
        this._files = files;
    }

    _make(path) {
        try {
            GLib.mkdir_with_parents(GLib.path_get_dirname(path), 0o755);
            if (!GLib.file_test(path, GLib.FileTest.EXISTS))
                GLib.file_set_contents(path, '');
        } catch (e) {
            console.log(`vibeos: charging sounds: ${path}: ${e.message}`);
        }
    }

    // only ours: an empty file; the directories that are empty after it go too, the sounds directory among them
    _remove(path) {
        try {
            const [ok, contents] = GLib.file_get_contents(path);
            if (!ok || contents.length > 0)
                return;
            GLib.unlink(path);
            const sounds = GLib.build_filenamev([this._dataDir, 'sounds']);
            for (let dir = GLib.path_get_dirname(path); dir === sounds || dir.startsWith(`${sounds}/`);
                dir = GLib.path_get_dirname(dir)) {
                if (GLib.rmdir(dir) !== 0)
                    break;
            }
        } catch (e) {
            // not there
        }
    }

    destroy() {
        for (const [object, id] of this._ids ?? [])
            object.disconnect(id);
        this._ids = [];
    }
}
