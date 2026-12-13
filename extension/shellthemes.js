// The looks Settings > Home screen lets a person choose (vibeos.Shell): "vibeos", the shell's own, "miui", HyperOS's
// (the back gesture and the charging animation), or for the top shade "vibeos2": HyperOS's two pages in VibeOS's colours.
// Read when they are used, never kept, so a change shows at the next gesture or the next time the shade opens. A
// schema without the key (an older vibeos-launcher) reads as "vibeos".
import Gio from 'gi://Gio';

const LOOKS = {
    'back-gesture-theme': ['vibeos', 'miui'],
    'charging-theme': ['vibeos', 'miui'],
    'shade-notification-theme': ['vibeos', 'vibeos2'],
};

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
    return LOOKS[key].includes(v) ? v : 'vibeos';
}

// the back gesture's: the pill with its arrow (backpanel.js), or the edge's bulge (backmiui.js)
export const backGestureLook = () => look('back-gesture-theme');

// the notification shade's: the cards the shade has (notifications.js), or HyperOS's
export const shadeLook = () => look('shade-notification-theme');

// the charging animation's: nothing (the lock screen's line), or HyperOS's ring and beam (chargemiui.js)
export const chargeLook = () => look('charging-theme');
