// The × in an app's title bar, where it belongs. A GTK or libadwaita app draws its window buttons from the button
// layout (org.gnome.desktop.wm.preferences button-layout: GTK reads it as gtk-decoration-layout, through the settings
// portal in the sandbox, and follows a change live). On the phone every app is maximized in the one stack and is left
// with Back and Home, so the × is clutter there. With a mouse or docked to a display it is what people expect, and
// what makes an app closable at all there.
//
// vibeos.Interface window-close-button:
//   never   no buttons: the layout ":" (GtkWindowControls hides itself when the layout has none)
//   always  the layout the user had: their own, or GNOME's default ("appmenu:close") where they never set one
//   auto    always while a mouse or a touchpad is there, the session is the docked one or a tablet's apps can be
//           windows of their own (vibeos.Interface window-mode, freewindows.js), never otherwise
//
// A mouse: mutter's touch mode (ClutterSeat touch-mode, meta-seat-impl.c update_touch_mode) is off without a
// touchscreen, off while a pointer or a touchpad is there (a phone has no tablet-mode switch), on otherwise. So it
// follows a USB or Bluetooth mouse as it comes and goes, and a machine with no touchscreen at all (a tablet-less
// desktop, a VM) always shows the ×. Docked: the docked session is a session of its own (dock.js), and the extension
// is told which one it runs in; a session never changes from one to the other while it runs. A tablet's window mode:
// a GNOME app made a window of its own needs its × as much as VibeOS's apps do (the owner, 12-19: "all gnome apps
// should also get it in window mode"). GTK reads the layout for every app at once, not for one window, so it is
// shown on a tablet full screen too; a phone is as before.
//
// Dialogs: libadwaita's AdwDialog, shown in a window over its parent (a sheet or a floating one), has a header bar
// whose buttons are AdwSheetControls: one × however the layout reads, only its side follows the layout (the left
// where the layout starts with "close", the right otherwise: ":" puts it on the right). So an AdwDialog keeps its ×
// where the layout is empty. What the empty layout does take away: the × of a dialog that is a window of its own (an
// AdwWindow or a GtkDialog with a header bar, GtkFileChooser's too), which then closes with Escape or its own button
// only. AdwAlertDialog has no × in either case: it ends with its response buttons.
//
// The user's own layout is saved and put back as SingleStack._set (stack.js) does with its keys; one the user changes
// while we hold ":" is theirs from then on (put back at the end, not overwritten by the old one). The shell never calls
// disable() at a logout, a reboot or a crash, so ":" can outlive us in dconf: the layout is also kept in
// vibeos.Interface saved-button-layout, written before ":" is, and a ":" found at the next start is ours, not theirs.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';

const WM_SCHEMA = 'org.gnome.desktop.wm.preferences';
const LAYOUT_KEY = 'button-layout';
const INTERFACE_SCHEMA = 'vibeos.Interface';
const MODE_KEY = 'window-close-button';
const SAVED_KEY = 'saved-button-layout';
const WINDOW_MODE_KEY = 'window-mode';

// a layout with no button at all
export const NO_BUTTONS = ':';

// Does the × belong in the title bars now?
// @mode 'auto', 'always' or 'never' (anything else is 'auto')
// @docked the session is the docked one
// @pointer a mouse or a touchpad is there
// @windows a tablet's apps can be windows of their own
export function closeButtonShown(mode, {docked, pointer, windows = false}) {
    if (mode === 'never')
        return false;
    if (mode === 'always')
        return true;
    return docked || pointer || windows;
}

export class CloseButton {
    // @docked is this the docked session (isDesktopSession in dock.js)
    // @seat the Clutter seat, whose touch-mode says whether a pointer is there; null: none is told, a pointer is assumed
    constructor(docked, seat) {
        this._docked = docked;
        this._seat = seat;
        this._wm = new Gio.Settings({schema_id: WM_SCHEMA});
        this._user = this._wm.get_user_value(LAYOUT_KEY);
        this._written = null;
        this._interface = null;
        const source = Gio.SettingsSchemaSource.get_default();
        const schema = source.lookup(INTERFACE_SCHEMA, true);
        if (schema?.has_key(MODE_KEY))
            this._interface = new Gio.Settings({schema_id: INTERFACE_SCHEMA});
        this._keeps = !!schema?.has_key(SAVED_KEY);
        this._hasWindowMode = !!schema?.has_key(WINDOW_MODE_KEY);

        // ":" at the start is ours, left by a session that did not end through destroy(): theirs is in the saved key
        if (this._user?.get_string()[0] === NO_BUTTONS) {
            const saved = this._keeps ? this._interface.get_string(SAVED_KEY) : '';
            this._user = saved ? new GLib.Variant('s', saved) : null;
        }

        this._interface?.connectObject(`changed::${MODE_KEY}`, () => this._apply(), this);
        if (this._hasWindowMode)
            this._interface?.connectObject(`changed::${WINDOW_MODE_KEY}`, () => this._apply(), this);
        this._seat?.connectObject('notify::touch-mode', () => this._apply(), this);
        // a layout the user sets meanwhile (GNOME Tweaks) is theirs: it is what is put back, and what shows again
        this._wm.connectObject(`changed::${LAYOUT_KEY}`, () => this._changed(), this);
        this._apply();
    }

    get mode() {
        return this._interface?.get_string(MODE_KEY) ?? 'auto';
    }

    get shown() {
        return closeButtonShown(this.mode, {docked: this._docked, pointer: this._pointer,
            windows: this._hasWindowMode && !!this._interface?.get_boolean(WINDOW_MODE_KEY)});
    }

    get _pointer() {
        return this._seat ? !this._seat.get_touch_mode() : true;
    }

    _apply() {
        if (this.shown)
            this._putBack();
        else
            this._write(NO_BUTTONS);
    }

    _write(layout) {
        this._written = layout;
        // theirs first: ":" must never be in dconf without it
        this._save(this._user?.get_string()[0] ?? '');
        if (this._wm.get_string(LAYOUT_KEY) !== layout)
            this._wm.set_string(LAYOUT_KEY, layout);
    }

    _save(layout) {
        if (this._keeps && this._interface.get_string(SAVED_KEY) !== layout)
            this._interface.set_string(SAVED_KEY, layout);
    }

    // the user's own layout, or GNOME's default where they have none
    _putBack() {
        this._written = null;
        if (this._user)
            this._wm.set_value(LAYOUT_KEY, this._user);
        else
            this._wm.reset(LAYOUT_KEY);
        this._save('');
    }

    _changed() {
        const hiding = this._written !== null;
        if (hiding && this._wm.get_string(LAYOUT_KEY) === this._written)
            return;
        // shown, the layout is the user's own (our put-back changes nothing there); hidden, it is theirs over our ":"
        this._user = this._wm.get_user_value(LAYOUT_KEY);
        if (hiding)
            this._apply();
    }

    destroy() {
        this._interface?.disconnectObject(this);
        this._seat?.disconnectObject(this);
        this._wm.disconnectObject(this);
        this._putBack();
    }
}

// the Clutter seat of the shell's backend, or null where there is none
export function defaultSeat() {
    try {
        return global.stage.context.get_backend().get_default_seat();
    } catch (e) {
        logError(e, 'vibeos: the seat for the close button');
        return null;
    }
}
