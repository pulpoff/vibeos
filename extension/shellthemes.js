// The looks Settings > Home screen lets a person choose (vibeos.Shell): the back gesture's "vibeos" (the edge bulging
// under the finger) or "material" (the pill with its arrow), the charging animation's "vibeos" (the ring and the beam),
// "oneui" (the bar along the bottom) or "none", and the top shade's "vibeos" (the cards), "vibeos2", VibeOS split (two
// pages, the notifications and the quick settings), "material", the cards in Android's own motion (shadematerial.js:
// the tiles squeezed and the notifications spreading out under them on the first pull, the header turning into the big
// clock's on the second), or "gnome", the mobile shell's own panel and shade left up instead of VibeOS's
// (extension.js), its own icons and widgets, padded clear of the camera hole (statusbar.js's padShellPanelForCutout).
// Read when they are used, never kept, so a change shows at the next gesture or the next time the shade opens - except
// "gnome", which only takes effect at the next restart of the shell (extension.js builds the panel or VibeOS's own
// once, at enable()); Settings asks to restart it the moment that one is picked (ns-pages.c).
// A schema without the key (an older vibeos-launcher) reads as "vibeos".
import Gio from 'gi://Gio';

const LOOKS = {
    'back-gesture-theme': ['vibeos', 'material'],
    'charging-theme': ['vibeos', 'oneui', 'none'],
    'shade-notification-theme': ['vibeos', 'vibeos2', 'material', 'gnome'],
};

// The top shade's sculpted looks, "vibeos-business" and "vibeos-space" (VibeOS Business, VibeOS Space): the VibeOS
// look's layout and motion, its quick settings drawn as objects of leather, wood, metal (skin.js; its SKIN_LOOKS are
// these). Everything else reads them as "vibeos". Apart from LOOKS so that a look added there merges in as it is.
const SHADE_SKIN_LOOKS = ['vibeos-business', 'vibeos-space'];

let settings;
function shellSettings() {
    if (settings === undefined) {
        const schema = Gio.SettingsSchemaSource.get_default()?.lookup('vibeos.Shell', true);
        settings = schema ? new Gio.Settings({settings_schema: schema}) : null;
    }
    return settings;
}

function look(key) {
    const s = shellSettings();
    if (!s?.settings_schema.has_key(key))
        return 'vibeos';
    const v = s.get_string(key);
    return LOOKS[key].includes(v) || key === 'shade-notification-theme' && SHADE_SKIN_LOOKS.includes(v) ? v : 'vibeos';
}

// the back gesture's: the edge's bulge (backmiui.js), or the pill with its arrow (backpanel.js)
export const backGestureLook = () => look('back-gesture-theme');

// the notification shade's: the cards the shade has (notifications.js), HyperOS's, Android's motion, or GNOME's
export const shadeLook = () => look('shade-notification-theme');

// the charging animation's: the ring and beam (chargemiui.js), the bar (chargeoneui.js), or nothing (the lock screen's line)
export const chargeLook = () => look('charging-theme');

// @callback at each change of the top shade's look, as Settings sets it; a function that stops it. (The sculpted
// looks make their elements' pictures while the shade is shut, before it is pulled.)
export function watchShadeLook(callback) {
    const s = shellSettings();
    if (!s?.settings_schema.has_key('shade-notification-theme'))
        return () => {};
    const id = s.connect('changed::shade-notification-theme', () => callback(shadeLook()));
    return () => s.disconnect(id);
}
