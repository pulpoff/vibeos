// The notifications page of a phone's shade turned sideways (shadelayout.js: pages): a big clock with the date past
// it over the notification cards, and Notification settings and Clear all at the bottom, where they stay however long
// the stack is (it ends over them, notifications.js: pinnedFooter). Clear all only while there is something to clear.
// The cards themselves are the stack's; this moves across with them as the page is swiped.
import Clutter from 'gi://Clutter';
import GLib from 'gi://GLib';
import GnomeDesktop from 'gi://GnomeDesktop';
import GObject from 'gi://GObject';
import Pango from 'gi://Pango';
import St from 'gi://St';

import {Canvas, VectorIcon} from './icons.js';
import {_, DATE_SHORT, formatDate, pgettext} from './l10n.js';
import {Color, cogl, font, fontName, rgba, setSource, SurfaceEffect, themed} from './palette.js';
import {inkBox} from './statusbar.js';
import {px, screenPixels} from './units.js';

const CLOCK_FONT = font(28, 700, {opsz: 28});
const DATE_FONT = font(16, 600);
const BUTTON_FONT = font(14, 600);
// HyperOS's (shadelayout.js: miui): the clock thin and big, the date under it, a round button to clear
const MIUI_CLOCK_FONT = font(56, 200, {opsz: 56});
const MIUI_DATE_FONT = font(14, 400);
const MIUI_DATE_GAP = 22;               // the date's top under the clock's digits
const MIUI_CLEAR_SIZE = 140;            // the round button, and its cross (a share of it)
const CROSS_ARM = 0.10, CROSS_STROKE = 0.036;
const MIUI_ICON = 66;                   // Notification settings' icon, at the date line's end
const DATE_GAP = 24;                    // the date past the clock's digits, on their baseline (screen px)
const BUTTON_PAD = 60;                  // a button's words this far in from its ends

function textButton(text) {
    const button = new St.Button({reactive: true, can_focus: true, button_mask: St.ButtonMask.PRIMARY,
        accessible_name: text});
    const box = new St.Widget({layout_manager: new Clutter.BinLayout()});
    const label = new Clutter.Text({font_name: fontName(BUTTON_FONT), text,
        x_align: Clutter.ActorAlign.CENTER, y_align: Clutter.ActorAlign.CENTER});
    box.add_child(label);
    button.set_child(box);
    // the words' actor (not button.label: St.Button's own label property, which takes a string)
    button.textActor = label;
    return button;
}

export const NotificationsPage = GObject.registerClass(
class NotificationsPage extends St.Widget {
    // @stack: the shade's NotificationStack, whose settings and Clear all the buttons are
    constructor(stack) {
        super({visible: false});
        this._stack = stack;
        this._clock = new Clutter.Text({font_name: fontName(CLOCK_FONT)});
        this._date = new Clutter.Text({font_name: fontName(DATE_FONT)});
        this.add_child(this._clock);
        this.add_child(this._date);

        this._settings = textButton(_('Notification settings'));
        this._settings.connect('clicked', () => stack.openSettings());
        this._clear = textButton(pgettext('notifications', 'Clear all'));
        this._clear.connect('clicked', () => stack.clearAll());
        this.add_child(this._settings);
        this.add_child(this._clear);
        // HyperOS's: the settings as an icon at the date line's end, and Clear all as a round button with a cross
        this._miuiSettings = new St.Button({reactive: true, can_focus: true, button_mask: St.ButtonMask.PRIMARY,
            accessible_name: _('Notification settings'), visible: false});
        this._miuiSettings.set_child(new VectorIcon('notif_footer_btn_settings', px(MIUI_ICON), Color.onSurface));
        this._miuiSettings.connect('clicked', () => stack.openSettings());
        this._miuiClear = new St.Button({reactive: true, can_focus: true, button_mask: St.ButtonMask.PRIMARY,
            accessible_name: pgettext('notifications', 'Clear all'), visible: false});
        // the cross is drawn, two strokes about the button's middle: a "×" in text sits where the font puts it, not
        // in the middle
        this._cross = new Canvas({width: px(MIUI_CLEAR_SIZE), height: px(MIUI_CLEAR_SIZE)});
        this._cross.draw = cr => {
            screenPixels(cr);
            const size = this._frame?.clearSize ?? MIUI_CLEAR_SIZE, arm = size * CROSS_ARM, m = size / 2 - arm;
            cr.setLineWidth(size * CROSS_STROKE);
            cr.setLineCap(1);
            cr.moveTo(m, m);
            cr.lineTo(size - m, size - m);
            cr.moveTo(size - m, m);
            cr.lineTo(m, size - m);
            setSource(cr, Color.onSurface);
            cr.stroke();
        };
        this._miuiClear.set_child(this._cross);
        this._miuiClear.connect('clicked', () => stack.clearAll());
        this.add_child(this._miuiSettings);
        this.add_child(this._miuiClear);
        this._miui = false;

        this._frame = null;
        themed(this, () => this._style());
        this._wallClock = new GnomeDesktop.WallClock({time_only: true});
        this._wallClock.connectObject('notify::clock', () => this._syncTime(), this);
        this._syncTime();
        this.sync();
    }

    _style() {
        this._cross.queue_repaint();
        this._miuiClear.style = `background-color: ${rgba(...SurfaceEffect[1])}; ` +
            `border-radius: ${px(this._frame?.clearSize ?? 0).toFixed(2)}px;`;
        this._clock.color = cogl(Color.onSurface);
        this._date.color = cogl(Color.onSurface);
        for (const button of [this._settings, this._clear]) {
            button.textActor.color = cogl(Color.onSurface);
            button.style = `background-color: ${rgba(...SurfaceEffect[1])}; ` +
                `border-radius: ${px(this._frame ? this._frame.footerH / 3 : 0).toFixed(2)}px;`;
        }
    }

    _syncTime() {
        const now = GLib.DateTime.new_now_local();
        this._clock.text = now.format('%H:%M');
        this._date.text = formatDate(now, DATE_SHORT);
        this._place();
    }

    // Clear all while the stack has something in it
    sync() {
        const has = !this._stack.isEmpty;
        this._clear.visible = has && !this._miui;
        this._miuiClear.visible = has && this._miui;
    }

    // @frame: the layout's notifications (shadelayout.js), screen px
    setFrame(frame) {
        this._frame = frame;
        this._miui = !!frame.miui;
        this._clock.font_name = fontName(this._miui ? MIUI_CLOCK_FONT : CLOCK_FONT);
        this._date.font_name = fontName(this._miui ? MIUI_DATE_FONT : DATE_FONT);
        this._settings.visible = !this._miui;
        this._miuiSettings.visible = this._miui;
        this.sync();
        this._style();
        this._place();
    }

    _place() {
        const frame = this._frame;
        if (!frame)
            return;
        // the clock's digits at their top, the date on their baseline past them
        const ink = inkBox(this._clock);
        this._clock.set_position(px(frame.left) - ink.x, px(frame.clockInkTop) - ink.y);
        if (frame.miui) {
            // under them instead, with the settings icon at the end of its line, and the round button at the bottom
            const dateInk = inkBox(this._date);
            this._date.set_position(px(frame.left) - dateInk.x,
                this._clock.y + ink.y + ink.height + px(MIUI_DATE_GAP) - dateInk.y);
            const lineCY = this._date.y + dateInk.y + dateInk.height / 2;
            this._miuiSettings.set_size(px(MIUI_ICON), px(MIUI_ICON));
            this._miuiSettings.set_position(px(frame.left + frame.width) - px(MIUI_ICON), lineCY - px(MIUI_ICON) / 2);
            this._miuiClear.set_size(px(frame.clearSize), px(frame.clearSize));
            this._miuiClear.set_position(px(frame.left + frame.width / 2) - px(frame.clearSize) / 2, px(frame.footerY));
            return;
        }
        const baseline = this._clock.get_layout().get_baseline() / 1024 / this._clock.get_resource_scale();
        const dateBaseline = this._date.get_layout().get_baseline() / 1024 / this._date.get_resource_scale();
        this._date.set_position(this._clock.x + ink.x + ink.width + px(DATE_GAP),
            this._clock.y + baseline - dateBaseline);

        // the buttons at the ends of the cards' column, as wide as their words: Clear all first, then Notification
        // settings in what is left beside it (German's is wider than half the column); words that do not fit even so
        // end in an ellipsis, never past the button's ends
        const h = frame.footerH;
        const fit = (button, max) => {
            const label = button.textActor;
            label.set_width(-1);
            const [, w] = label.get_preferred_width(-1);
            const inner = max - px(2 * BUTTON_PAD);
            label.ellipsize = w > inner ? Pango.EllipsizeMode.END : Pango.EllipsizeMode.NONE;
            if (w > inner)
                label.set_width(inner);
            button.set_size(Math.min(w, inner) + px(2 * BUTTON_PAD), px(h));
        };
        fit(this._clear, px(frame.width / 2) - px(BUTTON_PAD));
        fit(this._settings, px(frame.width) - this._clear.width - px(BUTTON_PAD));
        this._settings.set_position(px(frame.left), px(frame.footerY));
        this._clear.set_position(px(frame.left + frame.width) - this._clear.width, px(frame.footerY));
    }

    // the page across the screen at @x (screen px; null: off it), down by @slide as the shade is pulled, at @alpha
    layoutFor({x, slide, alpha}) {
        this.visible = x !== null && alpha > 0;
        if (!this.visible)
            return;
        this.set_translation(px(x), px(slide), 0);
        this.opacity = Math.round(255 * alpha);
    }
});

