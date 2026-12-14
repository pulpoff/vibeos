// The looks Settings > Home screen lets a person choose (vibeos.Shell): the back gesture's "vibeos" (the edge bulging
// under the finger) or "material" (the pill with its arrow), the charging animation's "vibeos" (the ring and the beam),
// "oneui" (the bar along the bottom) or "none", and the top shade's "vibeos" (the cards) or "vibeos2", VibeOS split: two
// pages, the notifications and the quick settings.
// Read when they are used, never kept, so a change shows at the next gesture or the next time the shade opens. A
// schema without the key (an older vibeos-launcher) reads as "vibeos".
import Gio from 'gi://Gio';

const LOOKS = {
    'back-gesture-theme': ['vibeos', 'material'],
    'charging-theme': ['vibeos', 'oneui', 'none'],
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

// the back gesture's: the edge's bulge (backmiui.js), or the pill with its arrow (backpanel.js)
export const backGestureLook = () => look('back-gesture-theme');

// the notification shade's: the cards the shade has (notifications.js), or HyperOS's
export const shadeLook = () => look('shade-notification-theme');

// the charging animation's: the ring and beam (chargemiui.js), the bar (chargeoneui.js), or nothing (the lock screen's line)
export const chargeLook = () => look('charging-theme');
