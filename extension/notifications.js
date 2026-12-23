// The notification stack in the shade: Main.messageTray's notifications as rounded rows, the
// low-urgency ones under a "Silent" header, the footer with Clear all, and "No notifications" when there is nothing.
// The shade places the stack once per frame (its top, its expansion ratio, the content alpha); rows expand and
// collapse, swipe away and close the gaps they leave on animations of their own.
import Clutter from 'gi://Clutter';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import GObject from 'gi://GObject';
import Pango from 'gi://Pango';
import St from 'gi://St';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';
import * as MessageTray from 'resource:///org/gnome/shell/ui/messageTray.js';
import {FdoNotificationDaemonSource} from 'resource:///org/gnome/shell/ui/notificationDaemon.js';

import {appCircle, sourceApp} from './appicon.js';
import {VectorIcon} from './icons.js';
import {_, pgettext} from './l10n.js';
import {animate, animateSpring, Animator, bezier, clamp, FAST_OUT_LINEAR_IN, FAST_OUT_SLOW_IN, flingDismissing,
    lerp, Spring, VelocityTracker} from './motion.js';
import {magnetic} from './magnetic.js';
import {RoundRect} from './roundrect.js';
import {SpongyList, stretchUnmap} from './spongy.js';
import {shadeLook} from './shellthemes.js';
import {Color, cogl, font, fontName, rgba, SurfaceEffect, TabletShade, themed} from './palette.js';
import {ButtonSkin, PillSkin, PlateSkin, Press, prebake, showPress, SINK, watchPress} from './qsskin.js';
import {packIcon} from './packicon.js';
import {openSettings} from './settings.js';
import {PART, SkinSurface} from './skin.js';
import {symbolicIcon} from './statusbar.js';
import {HEIGHT, px, SCALE, SCREEN_H, SCREEN_W, WIDTH} from './units.js';

// --- the stack, screen px
export const SIDE = 48;                 // the margin on each side
export const ROW_W = 984;
const GAP = 6;                          // between rows: the scrim shows through
const SECTION_GAP = 48;                 // before a new section
const TOP_PADDING = 48;                 // between the scrim top and the first row
const DISMISS_X = 1032;                 // a dismissed row leaves to ±(W − side padding)
const BOTTOM_INSET = 48;                // the stack scrolls to end above the navigation handle
const EMPTY_ROW = 64;                   // a tablet's short panel for "No notifications": this, the inset above and below
const EMPTY_PLATE_H = 2 * 48 + EMPTY_ROW;   // ... and a phone's plate round it in a sculpted look, as tall

// --- a row (the 2025 templates); y relative to the row's top
export const MIN_H = 216;               // a collapsed row
const RADIUS = 84;                      // the corners at a section's ends
const RADIUS_SMALL = 12;                // the corners between rows

// HyperOS's cards (Settings > Home screen > Themes > Top shade: MIUI): every corner as round as a section's ends,
// a wider gap between them. Measured on a POCO X3 NFC: the cards'
// corners 21 dp, the gap 6 dp. The cards keep the theme's own colour, the one of the quick settings' buttons above them.
// The look is read when the shade lays out (setFrame).
const MIUI_RADIUS = 66;
const MIUI_GAP = 18;
// A sculpted look (Settings: VibeOS Business, VibeOS Space; the shade's setSkin) has HyperOS's cards apart too, each
// a plate of its own (PART.CARD), the panel behind them its panel, the texts in its colours (makeText's roles).
const look = {miui: false, skin: null};
const apart = () => look.miui || !!look.skin;
const gapBetween = () => apart() ? MIUI_GAP : GAP;
const cornerRadii = () => apart() ? [MIUI_RADIUS, MIUI_RADIUS] : [RADIUS_SMALL, RADIUS];
const ICON_POS = 48;
const ICON = 120;                       // the app's circle; GLYPH is the symbol in it
const GLYPH = 72;
const CONTENT_X = 216;                  // the text column, past the icon
const COLLAPSED_END = 820;              // the collapsed text column ends short of the expand pill
const EXPANDED_END = 936;               // ... the expanded one a margin from the row's end
const DOT_MARGIN = 6;                   // either side of the "•" separator
const ONE_LINE_BASELINE = 125;          // collapsed, a title only
const TITLE_BASELINE = 95;              // collapsed, a title and a text line
const TEXT_BASELINE = 154;
const HEADER_BASELINE = 88;             // expanded: app name • time
const BIG_TITLE_BASELINE = 160;
const BIG_TEXT_BASELINE = 245;
const LINE = 60;                        // the body's line pitch
const MAX_LINES = 8;
const MAX_ACTIONS = 3;
const CUT_FADE = 48;                    // a sculpted look's row cut short: each text line fades out over this above the
const CUT_DESCENT = 14;                 // ... cut, gone before it reaches the line's glyphs (its baseline and this)
const ACTIONS_TOP = 12;                 // the action band starts under the last text line
const ACTIONS_H = 144;
const ACTION_BASELINE = 90;
const ACTION_PAD = 36;                  // each side of a label: the button's inset and padding
const ACTION_MARGIN = 12;               // between buttons
const BOTTOM_WITH_ACTIONS = 175;        // the row's end below its last baseline, the actions included
const BOTTOM_NO_ACTIONS = 61;           // the text's descent and the empty action list's minimum height
const HEADS_UP_ACTIONS_Y = 156;         // a heads-up's actions: under the collapsed layout, a little up into it,
const HEADS_UP_ACTIONS_H = 318;         // ... and the whole heads-up with them
const PILL_X = 858;                     // the expand pill, in the row's top right corner
const PILL_Y = 48;
const PILL_W = 78;
const PILL_H = 54;
const PILL_ICON = 48;
const PILL_TOUCH = 48;                  // the touch area around the pill
const PILL_FILL = Color.notificationPill;       // a translucent fill, pre-blended onto the card
const GLYPH_COLOR = Color.notificationGlyph;    // a circle's glyph is punched out in the card's colour
const PRESS_ALPHA = 0.1;

// --- the "Silent" header and the footer
const HEADER_H = 144;
const HEADER_LABEL_X = 96;
const FOOTER_H = 180;                   // padding above the buttons, and the buttons
const FOOTER_PILL_Y = 48;               // that padding and the buttons' inset
const FOOTER_PILL_H = 120;
const HISTORY_X = 48;
const ICON_BUTTON_W = 180;              // the icon with its own width of padding either side
const CLEAR_X = 252;
const CLEAR_W = 576;
const SETTINGS_X = 852;
const FOOTER_ICON = 60;

// --- motion
const STANDARD_MS = 360;                // expand/collapse, rows closing a gap, rows coming and going
const ROUNDNESS_MS = 200;
const ESCAPE_MS = 200;                  // a slow release's dismiss, and each of Clear all's slides
const MAX_ESCAPE_MS = 400;
const ESCAPE_VELOCITY = 1500;           // px/s
const MIN_DISMISS_VELOCITY = 6000;      // px/s: a row that let go of its neighbours leaves at least this fast
const MAX_VELOCITY = 12000;             // px/s
const FAR_ENOUGH = 0.6;                 // of the row's width: where the content has faded out
const SWIPE_SLOP = 48;                  // the paging touch slop
const SNAP_STIFFNESS = 550;             // the magnetic snap back of a row let go short of a dismiss
const SNAP_DAMPING = 0.52;
const CLEAR_DELAY = 60;                 // Clear all starts the rows bottom-up at 0, 60, 115, 165, ... ms
const CLEAR_DELAY_STEP = 5;
const CLEAR_DELAY_MIN = 30;
const ALPHA_IN = bezier(0.4, 0, 1, 1);  // collapsed <-> expanded: what only one layout has fades in its half
const ALPHA_OUT = bezier(0, 0, 0.8, 1);

// fonts
const TITLE_FONT = font(14, 600);
const TEXT_FONT = font(14, 400);
const INFO_FONT = font(12, 400);        // the app name, "•", the time
const ACTION_FONT = font(14, 600);
const SECTION_FONT = font(14, 600);
const CLEAR_ALL_FONT = font(16, 600);
const EMPTY_FONT = font(16, 600);

const CAP_HEIGHT = 0.73;                // of the em

const fadeIn = p => ALPHA_IN(clamp((p - 0.5) / 0.5));
const fadeOut = p => 1 - ALPHA_OUT(clamp(p / 0.5));

// a sculpted look's colour for a text's role: label, secondary, dim (skin.text), pill (on its pill) or accent
function skinColor(role) {
    const skin = look.skin;
    if (role === 'accent')
        return skin.accent;
    return role === 'pill' ? skin.text.pill ?? skin.text.label : skin.text[role];
}

// the texts that have a role, coloured again when the look changes (restyleTexts)
const roleTexts = new Set();

function restyleTexts() {
    for (const apply of roleTexts)
        apply();
}

// in `color` (a palette colour: as the theme changes too), in the font of now (palette.js fonts); in a sculpted look,
// in its colour for @role, and a label in its weight
function makeText(name, color, params = {}, role = null) {
    const text = new Clutter.Text({font_name: fontName(name), ...params});
    const apply = () => {
        const skin = role && look.skin;
        text.color = cogl(skin ? skinColor(role) : color);
        if (role === 'label' && name === TITLE_FONT)
            text.font_name = fontName(skin ? font(14, skin.text.weight ?? 600) : name);
    };
    themed(text, apply);
    if (role) {
        roleTexts.add(apply);
        text.connect('destroy', () => roleTexts.delete(apply));
    }
    return text;
}

// a text's natural width, screen px
function naturalWidth(text) {
    text.width = -1;
    return text.get_preferred_width(-1)[1] * SCALE;
}

// Put a Clutter.Text's first baseline at @baseline and its box at @x (screen px in its parent)
function placeBaseline(text, x, baseline) {
    const b = text.get_layout().get_baseline() / Pango.SCALE / text.get_resource_scale();
    text.set_position(px(x), px(baseline) - b);
}

// The Pango line-height factor that puts the body's lines LINE apart
let lineFactor = 0;
function bodyLineFactor(text) {
    if (!lineFactor) {
        text.text = 'Hg';
        const [, logical] = text.get_layout().get_pixel_extents();
        lineFactor = LINE / (logical.height / text.get_resource_scale() * SCALE);
    }
    return lineFactor.toFixed(4);
}

// The lines @markup wraps to at @width (screen px), on a layout of its own: the text's may be cut to its old height
function countLines(text, markup, width) {
    const layout = text.create_pango_layout(null);
    layout.set_font_description(Pango.FontDescription.from_string(fontName(TEXT_FONT)));
    layout.set_wrap(Pango.WrapMode.WORD_CHAR);
    layout.set_width(Math.round(px(width) * Pango.SCALE));
    layout.set_markup(markup, -1);
    return layout.get_line_count();
}

// the short relative time a row's header shows (now, 5m, 2h, 3d, ...), Android's shortest durations
function shortTime(datetime) {
    if (!datetime)
        return '';
    const s = GLib.DateTime.new_now_local().difference(datetime) / 1e6;
    if (s < 60)
        /* TRANSLATORS: how long ago a notification came, shortest: under a minute */
        return _('now');
    /* TRANSLATORS: how long ago a notification came, shortest: %d minutes */
    const [format, n] = s < 3600 ? [_('%dm'), s / 60]
        /* TRANSLATORS: how long ago a notification came, shortest: %d hours */
        : s < 86400 ? [_('%dh'), s / 3600]
            /* TRANSLATORS: how long ago a notification came, shortest: %d days */
            : s < 365 * 86400 ? [_('%dd'), s / 86400]
                /* TRANSLATORS: how long ago a notification came, shortest: %d years */
                : [_('%dy'), s / (365 * 86400)];
    return format.replace('%d', String(Math.floor(n)));
}

// a running chronometer's text: whole seconds since @base (Unix ms), or left until it, as MM:SS or H:MM:SS;
// a count-down gone past zero gets a minus
function chronometer(base, countDown) {
    const now = GLib.get_real_time() / 1000;
    let s = Math.trunc((countDown ? base - now : now - base) / 1000);
    const minus = s < 0 ? '\u2212' : '';
    s = Math.abs(s);
    const mm = String(Math.floor(s / 60) % 60).padStart(2, '0');
    const ss = String(s % 60).padStart(2, '0');
    return s >= 3600 ? `${minus}${Math.floor(s / 3600)}:${mm}:${ss}` : `${minus}${mm}:${ss}`;
}

// what follows the "•" in the header: the chronometer, the sub-text, both, or else how long ago it came
function headerInfo(n) {
    const parts = [];
    if (n.vibeosSubtext)
        parts.push(n.vibeosSubtext);
    if (n.vibeosChronometer)
        parts.push(chronometer(n.vibeosChronometer, n.vibeosCountDown));
    return parts.length ? parts.join(' \u2022 ') : shortTime(n.datetime);
}

// The header's extras (a chronometer, counting up or down, and a sub text), which
// org.freedesktop.Notifications has no place for: the Clock sends them as hints (apps/clock/src/clock-notifier.h),
// and the shell's daemon keeps only the hints it knows. Its Notify unpacks the hints in place and then hands the notification to its source, so
// the source's processNotification can still read them, before a row is made for a new notification and before an
// old one's row updates (on an idle). Returns the undo.
function keepHeaderHints() {
    const daemon = Main.notificationDaemon?._fdoNotificationDaemon;
    if (!daemon)
        return () => {};
    const notify = daemon.NotifyAsync;
    daemon.NotifyAsync = function (params, invocation) {
        this._vibeosHints = params[6];
        try {
            return notify.call(this, params, invocation);
        } finally {
            this._vibeosHints = null;
        }
    };
    const proto = FdoNotificationDaemonSource.prototype;
    const process = proto.processNotification;
    proto.processNotification = function (notification, ...args) {
        const hints = daemon._vibeosHints;
        if (hints) {
            notification.vibeosChronometer = Number(hints['x-vibeos-chronometer'] ?? 0);
            notification.vibeosCountDown = !!hints['x-vibeos-chronometer-countdown'];
            notification.vibeosSubtext = hints['x-vibeos-subtext'] ?? '';
        }
        return process.call(this, notification, ...args);
    };
    return () => {
        delete daemon.NotifyAsync;
        if (daemon.NotifyAsync !== notify)
            daemon.NotifyAsync = notify;
        proto.processNotification = process;
    };
}

function plainBody(notification) {
    let body = notification.body ?? '';
    if (notification.useBodyMarkup) {
        try {
            [, , body] = Pango.parse_markup(body, -1, '');
        } catch {
            body = body.replace(/<[^>]*>/g, '');
        }
    }
    return body.trim();
}

// A sculpted look's app icon (skin.card.icon): the app's picture from the look's own icon pack, a coin already
// (skinbusiness.js card.pack), else a coin of the look's (PART.COIN: one picture for every row, iconCoin) with the
// app's icon, the sender's picture or the small symbolic icon (in the look's metal) on its face
function iconCoin(skin, size) {
    const coin = new SkinSurface(PART.COIN);
    coin.setSkin(skin);
    coin.place(0, 0, size, size);
    coin.setParams([size / 2, size / 2, skin.card.icon.r * size]);
    coin.setMix(1);
    return coin;
}

function coinIcon(skin, app, gicon, symbolic) {
    const size = Math.round(px(ICON));
    const packed = skin.card.pack && app ? packIcon(skin.card.pack, app.get_id()) : null;
    if (packed)
        return new St.Icon({gicon: packed, icon_size: size, width: size, height: size});
    const box = new St.Widget({width: size, height: size});
    box.add_child(iconCoin(skin, size));
    const face = Math.round(skin.card.icon.face * size);
    let child;
    if (symbolic) {
        const glyph = Math.round(face * GLYPH / ICON * 1.1);
        child = new St.Icon({
            gicon: symbolic, icon_size: glyph, width: glyph, height: glyph,
            style: ['color', 'warning-color', 'error-color', 'success-color']
                .map(c => `${c}: ${rgba(skin.glyph)};`).join(' '),
        });
    } else {
        // a sender's picture fills the face; an app's icon fills it if it is a tile, else lies on it
        const picture = !app && !(gicon instanceof Gio.ThemedIcon);
        child = appCircle(gicon, face, {disc: false, fill: picture});
    }
    const [w] = child.get_size();
    child.set_position(Math.round((size - (w || face)) / 2), Math.round((size - (w || face)) / 2));
    box.add_child(child);
    return box;
}

// --- a notification row

// @stack takes the row's taps and swipes; a heads-up has a card of its own colour (@card [rgb, alpha]), and the
// circle's glyph is punched out in it (@glyph). @width: a tablet's wider card (screen px); the text column, the expand
// pill and the dismissal keep their distances from its end
export const Row = GObject.registerClass(
class Row extends St.Widget {
    constructor(stack, notification, {card = SurfaceEffect[1], glyph = GLYPH_COLOR, width = ROW_W} = {}) {
        super({reactive: true, width: px(width), height: px(MIN_H)});
        this._w = width;
        this._stack = stack;
        this.notification = notification;
        this._cardColor = card;
        this._glyphColor = glyph;
        // its card, its circle and its glyph in the theme's colours as it changes (its texts: makeText)
        themed(this, () => this.notification && this.setColors(this._cardColor, this._glyphColor), false);
        this.headsUp = false;
        this.userExpanded = null;       // the user's choice; else the stack opens the first alerting row
        this.expanded = false;
        this.expandP = 0;               // as laid out: 0 collapsed .. 1 expanded
        this.tx = 0;                    // the swipe's translation, px
        this._fadeTx = 0;               // ... the part the content fades by: the row's own swipe, not a neighbour's
        this.dismissing = false;
        this._roundness = [0, 0];       // top, bottom: 0 is RADIUS_SMALL, 1 is RADIUS
        this._baseRound = [0, 0];       // ... the row's own (a section's ends are round)
        this._swipeRound = [0, 0];      // ... what a swipe asks for; the larger of the two shows
        this._visibleTop = 0;
        this._visibleH = MIN_H;
        this._contentAlpha = 1;
        this._velocity = new VelocityTracker();

        // the card is the button that opens the notification; the content lies over it and takes no touches
        this._card = new St.Button({
            reactive: true,
            can_focus: true,
            button_mask: St.ButtonMask.PRIMARY,
            width: px(width),
            height: px(MIN_H),
        });
        // its fill a shader's: a swipe changes the corners every frame, which St would draw anew each time
        this._shape = new RoundRect();
        this._card.set_child(this._shape);
        this._card.connect('notify::pressed', () => this._applyCard());
        this._card.connect('clicked', () => this._stack.activate(this));
        this.add_child(this._card);

        this._content = new St.Widget({width: px(width), height: px(MIN_H)});
        this.add_child(this._content);
        this._iconBox = new St.Widget({x: px(ICON_POS), y: px(ICON_POS), width: px(ICON), height: px(ICON)});
        this._content.add_child(this._iconBox);

        const ellipsize = Pango.EllipsizeMode.END;
        this._title = makeText(TITLE_FONT, Color.onSurface, {ellipsize}, 'label');
        this._app = makeText(INFO_FONT, Color.onSurface, {ellipsize}, 'dim');
        this._dot = makeText(INFO_FONT, Color.onSurface, {text: '•'}, 'dim');
        this._time = makeText(INFO_FONT, Color.onSurface, {}, 'dim');
        this._text = makeText(TEXT_FONT, Color.onSurface, {ellipsize}, 'secondary');
        this._bigText = makeText(TEXT_FONT, Color.onSurface, {
            ellipsize, line_wrap: true, line_wrap_mode: Pango.WrapMode.WORD_CHAR,
        }, 'secondary');
        for (const text of [this._title, this._app, this._dot, this._time, this._text, this._bigText])
            this._content.add_child(text);
        this._dotW = naturalWidth(this._dot);

        this._actions = new St.Widget({visible: false});
        this._actionButtons = [];
        this._content.add_child(this._actions);

        // the expand pill and its touch padding; the chevron swaps without animation
        this._pill = new St.Button({
            can_focus: true,
            button_mask: St.ButtonMask.PRIMARY,
            accessible_name: _('Expand'),
            width: px(PILL_W + 2 * PILL_TOUCH),
            height: px(PILL_H + 2 * PILL_TOUCH),
        });
        const pillBox = new St.Widget({width: px(PILL_W + 2 * PILL_TOUCH), height: px(PILL_H + 2 * PILL_TOUCH)});
        const pillBg = new St.Widget({
            x: px(PILL_TOUCH), y: px(PILL_TOUCH), width: px(PILL_W), height: px(PILL_H),
        });
        this._pillBg = pillBg;
        themed(pillBg, () => this._stylePill());
        this._chevron = new VectorIcon('ic_notification_2025_expand', px(PILL_ICON), Color.onSurface);
        this._chevron.set_position(px((PILL_W - PILL_ICON) / 2), px((PILL_H - PILL_ICON) / 2));
        pillBg.add_child(this._chevron);
        pillBox.add_child(pillBg);
        this._pill.set_child(pillBox);
        this._pill.connect('clicked', () => this._stack.toggleExpanded(this));
        this._content.add_child(this._pill);

        // swiped sideways it goes, pulling its neighbours along (magnetic.js)
        const swipe = new Clutter.PanGesture({
            pan_axis: Clutter.PanAxis.X,
            max_n_points: 1,
            begin_threshold: px(SWIPE_SLOP),
        });
        swipe.connect('recognize', g => this._beginSwipe(g));
        swipe.connect('pan-update', g => this._updateSwipe(g));
        swipe.connect('end', () => this._endSwipe(false));
        swipe.connect('cancel', () => this._endSwipe(true));
        this.add_action(swipe);

        // a sculpted look's plate (setSkin) and its press
        this._plate = null;
        this._platePress = null;
        this._unwatchPlatePress = null;

        // a chronometer ticks while the row is on screen
        this._tickId = 0;
        this.connect('notify::mapped', () => this._setTime(false));
        this.connect('destroy', () => {
            this._dropPlate();
            this._swipeAnim?.stop();
            this._magneticAnim?.stop();
            this._roundAnim?.stop();
            if (this._tickId)
                GLib.source_remove(this._tickId);
        });

        this.setSkin(look.skin, true);
        this.update();
    }

    // A sculpted look's card, or the theme's (null): a plate of the look's (one picture for every card of its width,
    // cut to each one's height: qsskin.js PlateSkin), sinking a little as it is pressed
    setSkin(skin, making = false) {
        if (skin === (this._plate?.skin ?? null)) {
            this._applyCard();
            return;
        }
        this._dropPlate();
        if (skin) {
            const card = skin.card;
            this._plate = new PlateSkin(this._shape, skin, PART.CARD, {bakeH: card.bake, cap: card.cap,
                blend: card.blend, radius: card.radius});
            const plate = this._plate.surface;
            this._platePress = new Press(this._card, v => showPress(plate, plate, v, SINK / 3));
            this._unwatchPlatePress = watchPress(this._card, this._platePress);
        }
        // (made, update() shows its icon and actions next)
        if (!making) {
            this._iconKey = null;
            this._updateIcon();
            this._actionLabels = null;
            this._updateActions();
        }
        this._stylePill();
        this._chevron.setColor(skin ? skin.text.label : Color.onSurface);
        this._applyCard();
    }

    _dropPlate() {
        this._platePress?.stop();
        this._unwatchPlatePress?.();
        this._plate?.destroy();
        this._plate = this._platePress = this._unwatchPlatePress = null;
    }

    // the expand pill: the theme's translucent fill, or in a sculpted look a dark one in a thin line of its accent
    _stylePill() {
        const skin = look.skin, r = `border-radius: ${px(PILL_H / 2).toFixed(2)}px;`;
        this._pillBg.style = skin
            ? `background-color: rgba(0, 0, 0, 0.28); border: 1px solid ${rgba(skin.accent, 0.45)}; ${r}`
            : `background-color: ${rgba(PILL_FILL)}; ${r}`;
    }

    get silent() {
        return this._urgency === MessageTray.Urgency.LOW;
    }

    // the text column's ends and the pill, as far from the card's end as on the phone's card
    get _collapsedEnd() {
        return this._w - (ROW_W - COLLAPSED_END);
    }

    get _expandedEnd() {
        return this._w - (ROW_W - EXPANDED_END);
    }

    // the card's colour and the circle glyph's, as the constructor takes them
    setColors(card, glyph) {
        this._cardColor = card;
        this._glyphColor = glyph;
        this._iconKey = null;
        if (this.notification)
            this._updateIcon();
        this._applyCard();
    }

    // the card across another width: the text wraps again, and its height follows
    setWidth(w) {
        if (w === this._w)
            return;
        this._w = w;
        this.width = px(w);
        this._card.width = px(w);
        this._content.width = px(w);
        const top = this._visibleTop, bottom = this._visibleH;
        this._visibleH = -1;
        this.setVisibleRange(top, bottom);
        this.update();
        this._layoutContent();
    }

    get critical() {
        return this._urgency === MessageTray.Urgency.CRITICAL;
    }

    // the notification is gone: nothing may touch it any more
    forget() {
        this.notification = null;
    }

    // --- content

    update() {
        const n = this.notification;
        if (!n)
            return;
        this._urgency = n.urgency;
        // a notification without a title shows its text in the title's place
        let title = (n.title ?? '').trim();
        let body = plainBody(n);
        if (!title)
            [title, body] = [body, ''];
        this._title.text = title.replace(/\s*\n\s*/g, ' ');
        this._titleW = naturalWidth(this._title);
        this._app.text = n.source?.title ?? '';
        this._appW = naturalWidth(this._app);

        this._hasText = body.length > 0;
        this._text.text = body.replace(/\s*\n\s*/g, ' ');
        const markup = `<span line_height="${bodyLineFactor(this._bigText)}">` +
            `${GLib.markup_escape_text(body, -1)}</span>`;
        this._bigText.set_markup(markup);
        this._bigText.set_size(px(this._expandedEnd - CONTENT_X), -1);
        this._bigText.remove_clip();
        this._bigClip = 0;
        this._lines = this._hasText ? countLines(this._bigText, markup, this._expandedEnd - CONTENT_X) : 0;
        if (this._lines > MAX_LINES) {
            // a fixed height ends the wrapped text in an ellipsis at that line
            this._bigText.height = px(MAX_LINES * LINE);
            this._bigClip = px(MAX_LINES * LINE);
            this._bigText.set_clip(0, 0, px(this._expandedEnd - CONTENT_X), this._bigClip);
            this._lines = MAX_LINES;
        }
        // the collapsed line is cut short: the expanded text cross-fades in over it
        this._crossFade = this._lines > 1 || naturalWidth(this._text) > this._collapsedEnd - CONTENT_X;
        this._text.width = px(this._collapsedEnd - CONTENT_X);

        this._updateIcon();
        this._updateActions();

        const last = this._lines > 0 ? BIG_TEXT_BASELINE + (this._lines - 1) * LINE : BIG_TITLE_BASELINE;
        this._lastBaseline = last;
        this.expandedHeight = Math.max(MIN_H,
            last + (this._actionButtons.length > 0 ? BOTTOM_WITH_ACTIONS : BOTTOM_NO_ACTIONS));
        this._setTime();
    }

    // every row's time is looked at as the shade shows, in its first frame, and most say what they said
    updateTime() {
        if (this.notification && headerInfo(this.notification) !== this._time.text)
            this._setTime();
    }

    // @relayout: the rest of the row changed too (update); else only a different time moves anything
    _setTime(relayout = true) {
        const n = this.notification;
        if (!n)
            return;
        const text = headerInfo(n);
        if (relayout || text !== this._time.text) {
            this._time.text = text;
            this._timeW = naturalWidth(this._time);
            this._layoutContent();
        }
        // the next whole second from the chronometer's base, where its text changes
        if (n.vibeosChronometer && this.mapped && !this._tickId) {
            const phase = ((GLib.get_real_time() / 1000 - n.vibeosChronometer) % 1000 + 1000) % 1000;
            this._tickId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, Math.ceil(1000 - phase) + 1, () => {
                this._tickId = 0;
                this._setTime(false);
                return GLib.SOURCE_REMOVE;
            });
        }
    }

    // the app's own icon in a circle for an app (notificationsRedesignAppIcons); else the small icon in a primary circle,
    // punched out in the card's colour
    _updateIcon() {
        const n = this.notification;
        const source = n.source;
        const app = sourceApp(source);
        const gicon = n.gicon ?? source?.icon ?? null;
        const key = app ? `app:${app.get_id()}` : gicon?.to_string() ?? '';
        if (key === this._iconKey)
            return;
        this._iconKey = key;
        this._iconBox.destroy_all_children();

        const symbolic = app ? null : symbolicIcon(gicon ?? new Gio.ThemedIcon({name: 'dialog-information'}));
        if (look.skin) {
            this._iconBox.add_child(coinIcon(look.skin, app, app ? app.get_icon() : gicon, symbolic));
            return;
        }
        if (symbolic) {
            // made again when the theme changes (setColors)
            const circle = new St.Widget({width: px(ICON), height: px(ICON)});
            circle.style = `background-color: ${rgba(Color.primary)}; border-radius: ${px(ICON / 2).toFixed(2)}px;`;
            const glyph = new St.Icon({
                gicon: symbolic,
                icon_size: Math.round(px(GLYPH)),
                // every class of a symbolic icon in the one colour
                style: ['color', 'warning-color', 'error-color', 'success-color']
                    .map(p => `${p}: ${rgba(this._glyphColor)};`).join(' '),
            });
            glyph.set_position((px(ICON) - glyph.icon_size) / 2, (px(ICON) - glyph.icon_size) / 2);
            circle.add_child(glyph);
            this._iconBox.add_child(circle);
        } else {
            this._iconBox.add_child(appCircle(app ? app.get_icon() : gicon, Math.round(px(ICON))));
        }
    }

    // borderless buttons, the first label in line with the text, labels in the primary colour
    _updateActions() {
        const actions = this.notification.actions.slice(0, MAX_ACTIONS);
        const labels = actions.map(a => a.label).join('\n');
        if (labels === this._actionLabels)
            return;
        this._actionLabels = labels;
        this._actions.destroy_all_children();
        this._actionButtons = [];
        let x = CONTENT_X;
        for (const action of actions) {
            const label = makeText(ACTION_FONT, Color.primary, {text: action.label}, 'accent');
            const w = naturalWidth(label);
            const button = new St.Button({
                x: px(x - ACTION_PAD), y: 0,
                width: px(w + 2 * ACTION_PAD), height: px(ACTIONS_H),
                can_focus: true,
                button_mask: St.ButtonMask.PRIMARY,
                accessible_name: action.label,
            });
            const box = new St.Widget({width: px(w + 2 * ACTION_PAD), height: px(ACTIONS_H)});
            box.add_child(label);
            placeBaseline(label, ACTION_PAD, ACTION_BASELINE);
            button.set_child(box);
            button.connect('clicked', () => this._stack.activateAction(this, action));
            this._actions.add_child(button);
            this._actionButtons.push(button);
            x += w + 2 * ACTION_PAD + ACTION_MARGIN;
        }
    }

    // collapsed, a heads-up has its actions under the content
    get collapsedHeight() {
        return this.headsUp && this._actionButtons.length > 0 ? HEADS_UP_ACTIONS_H : MIN_H;
    }

    heightFor(p) {
        return lerp(this.collapsedHeight, this.expandedHeight, p);
    }

    setHeadsUp(headsUp) {
        this.headsUp = headsUp;
        this._layoutContent();
    }

    setChevron(expanded) {
        this._chevron.name = expanded ? 'ic_notification_2025_collapse' : 'ic_notification_2025_expand';
        this._pill.accessible_name = expanded ? _('Collapse') : _('Expand');
    }

    setExpansion(p) {
        if (p === this.expandP)
            return;
        this.expandP = p;
        this._layoutContent();
    }

    // Collapsed and expanded layouts cross-transform with the height: the title, the text and "• time" move in
    // place, the app name, the actions and a longer text fade in
    _layoutContent() {
        if (this._timeW === undefined)
            return;
        const p = this.expandP;
        const infoW = 2 * DOT_MARGIN + this._dotW + this._timeW;
        const collapsedBaseline = this._hasText ? TITLE_BASELINE : ONE_LINE_BASELINE;

        const titleW = lerp(Math.min(this._titleW, this._collapsedEnd - CONTENT_X - infoW),
            Math.min(this._titleW, this._expandedEnd - CONTENT_X), p);
        this._title.width = px(Math.max(titleW, 0));
        const titleBaseline = lerp(collapsedBaseline, BIG_TITLE_BASELINE, p);
        placeBaseline(this._title, CONTENT_X, titleBaseline);

        // "• time": behind the title collapsed, behind the app name expanded
        const appW = Math.min(this._appW, this._expandedEnd - CONTENT_X - infoW);
        this._app.width = px(Math.max(appW, 0));
        placeBaseline(this._app, CONTENT_X, HEADER_BASELINE);
        this._app.opacity = Math.round(255 * fadeIn(p));
        const collapsedInfoX = CONTENT_X + Math.min(this._titleW, this._collapsedEnd - CONTENT_X - infoW);
        const infoX = lerp(collapsedInfoX, CONTENT_X + appW, p) + DOT_MARGIN;
        const infoBaseline = lerp(collapsedBaseline, HEADER_BASELINE, p);
        placeBaseline(this._dot, infoX, infoBaseline);
        placeBaseline(this._time, infoX + this._dotW + DOT_MARGIN, infoBaseline);

        this._text.visible = this._hasText;
        this._bigText.visible = this._hasText && this._crossFade && p > 0;
        const baseline = lerp(TEXT_BASELINE, BIG_TEXT_BASELINE, p);
        if (this._hasText) {
            placeBaseline(this._text, CONTENT_X, baseline);
            this._text.opacity = this._crossFade ? Math.round(255 * (1 - p)) : 255;
            placeBaseline(this._bigText, CONTENT_X, baseline);
            this._bigText.opacity = Math.round(255 * p);
        }

        // the actions sit where the expanded layout has them; the growing row uncovers them. A heads-up shows them
        // under its collapsed layout, and they move down to there as it expands
        const headsUpActions = this.headsUp && this._actionButtons.length > 0;
        const actionsY = this._lastBaseline + ACTIONS_TOP;
        this._actions.visible = (p > 0 || headsUpActions) && this._actionButtons.length > 0;
        this._actions.set_position(0, px(headsUpActions ? lerp(HEADS_UP_ACTIONS_Y, actionsY, p) : actionsY));
        this._actions.opacity = headsUpActions ? 255 : Math.round(255 * fadeIn(p));

        // the pill: centred in a one-line row, at the top otherwise
        const pillY = this._hasText ? PILL_Y : lerp((MIN_H - PILL_H) / 2, PILL_Y, p);
        this._pill.set_position(px(this._w - (ROW_W - PILL_X) - PILL_TOUCH), px(pillY - PILL_TOUCH));

        // each line's own alpha and baseline, for a cut (_applyCut)
        this._cutLines = [[this._title, 255, titleBaseline], [this._app, this._app.opacity, HEADER_BASELINE],
            [this._dot, 255, infoBaseline], [this._time, 255, infoBaseline],
            [this._actions, this._actions.opacity, actionsY + ACTION_BASELINE]];
        if (this._hasText)
            this._cutLines.push([this._text, this._text.opacity, baseline]);
        this._bodyBaseline = baseline;
        this._bodyAlpha = this._bigText.opacity;
        this._applyCut();
    }

    // A sculpted look's row the stack's end cuts short (setVisibleRange): no line is cut through its glyphs. Each line
    // fades out over CUT_FADE above the cut, gone before the cut reaches it; the wrapped body shows whole lines only.
    // Opacities and a clip, nothing drawn offscreen.
    _applyCut() {
        if (!this._cutLines)
            return;
        const cut = look.skin && this._visibleH < this.heightFor(this.expandP) - 0.5 ? this._visibleH : Infinity;
        const fade = baseline => (cut === Infinity ? 1 : clamp((cut - baseline - CUT_DESCENT) / CUT_FADE));
        for (const [actor, alpha, baseline] of this._cutLines)
            actor.opacity = Math.round(alpha * fade(baseline));
        if (!this._hasText)
            return;
        // the body's lines wholly above the fade
        let shown = this._lines;
        while (shown > 0 && fade(this._bodyBaseline + (shown - 1) * LINE) < 1)
            shown--;
        const w = px(this._expandedEnd - CONTENT_X);
        this._bigText.opacity = shown > 0 ? this._bodyAlpha : 0;
        if (shown < this._lines) {
            const bottom = px(this._bodyBaseline + (shown - 1) * LINE + CUT_DESCENT) - this._bigText.y;
            this._bigText.set_clip(0, 0, w, Math.max(bottom, 0));
        } else if (this._bigClip) {
            this._bigText.set_clip(0, 0, w, this._bigClip);
        } else {
            this._bigText.remove_clip();
        }
    }

    // --- the card: its height (the stack's clip) and corners

    setVisibleHeight(h) {
        this.setVisibleRange(0, h);
    }

    // the card from @top to @bottom of the layout: a heads-up cycling out is cut from the top
    setVisibleRange(top, bottom) {
        if (Math.abs(top - this._visibleTop) < 0.01 && Math.abs(bottom - this._visibleH) < 0.01)
            return;
        this._visibleTop = top;
        this._visibleH = bottom;
        this.height = px(bottom);
        this._card.set_position(0, px(top));
        this._card.set_size(px(this._w), px(bottom - top));
        this._shape.set_size(px(this._w), px(bottom - top));
        this._content.set_clip(0, px(top), px(this._w), px(bottom - top));
        this._applyCut();
    }

    // the content's alpha in a heads-up's appear animation
    setContentAlpha(alpha) {
        this._contentAlpha = alpha;
        this._applyContentAlpha();
    }

    // the row's own corners
    setBaseRoundness(top, bottom, animated = false) {
        this._baseRound = [top, bottom];
        this._syncRoundness(animated);
    }

    // the corners a swipe asks for, rounder as the row comes loose; 0, 0 lets go
    setSwipeRoundness(top, bottom, animated = false) {
        this._swipeRound = [top, bottom];
        this._syncRoundness(animated);
    }

    _syncRoundness(animated) {
        this.setRoundness(Math.max(this._baseRound[0], this._swipeRound[0]),
            Math.max(this._baseRound[1], this._swipeRound[1]), animated);
    }

    setRoundness(top, bottom, animated = false) {
        const target = this._roundTarget;
        if (target && target[0] === top && target[1] === bottom)
            return;
        this._roundTarget = [top, bottom];
        this._roundAnim?.stop();
        this._roundAnim = null;
        if (!animated || !this.mapped) {
            this._roundness = [top, bottom];
            this._applyCard();
            return;
        }
        const [top0, bottom0] = this._roundness;
        this._roundAnim = animate(this, {
            from: 0, to: 1, duration: ROUNDNESS_MS, interpolator: FAST_OUT_SLOW_IN,
            onUpdate: v => {
                this._roundness = [lerp(top0, top, v), lerp(bottom0, bottom, v)];
                this._applyCard();
            },
            onDone: () => {
                this._roundAnim = null;
            },
        });
    }

    _applyCard() {
        const [top, bottom] = this._roundness;
        const [small, large] = cornerRadii();
        const rt = px(lerp(small, large, top)), rb = px(lerp(small, large, bottom));
        this._shape.setRadii(rt, rt, rb, rb);
        // a sculpted look's plate is the card (its press its own)
        if (this._plate) {
            this._shape.setColor(0, 0, 0, 0);
            return;
        }
        // pressed: the press highlight over the card, as one colour
        const [rgb, alpha] = this._cardColor;
        if (!this._card.pressed) {
            this._shape.setColor(...rgb, alpha);
            return;
        }
        const a = PRESS_ALPHA + alpha * (1 - PRESS_ALPHA);
        const mix = (c, i) => (Color.onSurface[i] * PRESS_ALPHA + c * alpha * (1 - PRESS_ALPHA)) / a;
        this._shape.setColor(...rgb.map(mix), a);
    }

    // --- swipe to dismiss

    get swiping() {
        return !!this._swiping;
    }

    _trackVelocity(gesture) {
        const event = gesture.get_point_event(0);
        const time = event ? event.get_time() : GLib.get_monotonic_time() / 1000;
        this._velocity.add(time, gesture.get_centroid_abs().x * SCALE, 0);
    }

    _beginSwipe(gesture) {
        if (this.dismissing)
            return;
        this._swipeAnim?.stop();
        this._swipeAnim = null;
        this._swiping = true;
        this._swipeStartX = gesture.get_centroid_abs().x;
        this._swipeStartTx = this.tx;
        this._velocity.clear();
        this._trackVelocity(gesture);
        magnetic.setTargets(this, this._stack.magneticRows?.(this));
        this._stack.onSwipeBegin(this);
    }

    _updateSwipe(gesture) {
        if (!this._swiping)
            return;
        this._trackVelocity(gesture);
        const t = this._swipeStartTx + (gesture.get_centroid_abs().x - this._swipeStartX) * SCALE;
        if (!magnetic.setTranslation(this, t))
            this.setTranslation(t);
    }

    _endSwipe(cancelled) {
        if (!this._swiping)
            return;
        const v = cancelled ? 0 : clamp(this._velocity.velocityX, -MAX_VELOCITY, MAX_VELOCITY);
        if (!cancelled && magnetic.isDismissible(this, v)) {
            // one that let go leaves the way it went, at MIN_DISMISS_VELOCITY at least
            const fast = Math.abs(v) > ESCAPE_VELOCITY && (v > 0) === (this.tx > 0);
            const direction = magnetic.detachDirection(this);
            const out = direction !== 0 ? direction * Math.max(MIN_DISMISS_VELOCITY, Math.abs(v)) : v;
            this._swiping = false;
            magnetic.end(this, true, out);
            this.dismiss(out, !fast);
        } else {
            this._swiping = false;
            magnetic.end(this, false, v);
            this._stack.onSwipeEnd(this);
            this._snapBack(v);
        }
    }

    // --- what magnetic.js calls on a row it moves

    get canBeDismissed() {
        return !this.dismissing;
    }

    // the finger's speed while this row is the one swiped, px/s
    get swipeVelocity() {
        return this._swiping ? this._velocity.velocityX : 0;
    }

    // to @t at once, or, while a magnetic spring runs, by that spring
    setMagneticTranslation(t) {
        if (this._magneticAnim)
            this._magneticSpring.target = t;
        else
            this.setTranslation(t, this._swiping);
    }

    triggerMagneticForce(t, {stiffness, dampingRatio}, v = 0) {
        this.cancelTranslationAnimations();
        this._magneticAnim?.stop();
        // the spring is done within 0.75 px and 46.9 px/s: a translation's settle thresholds
        this._magneticSpring = new Spring({stiffness, dampingRatio, value: this.tx, velocity: v, target: t,
            threshold: 0.75});
        const follow = x => this.setTranslation(x, this._swiping);
        this._magneticAnim = animateSpring(this, this._magneticSpring, follow, () => {
            this._magneticAnim = null;
        });
    }

    cancelMagneticAnimations() {
        this._magneticAnim?.stop();
        this._magneticAnim = null;
    }

    cancelTranslationAnimations() {
        this._swipeAnim?.stop();
        this._swipeAnim = null;
    }

    // the content fades as the row goes, the card does not; not for a neighbour a swipe pulls along (@fade false),
    // which only moves
    setTranslation(tx, fade = true) {
        this.tx = tx;
        this.translation_x = px(tx);
        if (fade || this._fadeTx !== 0) {
            this._fadeTx = fade ? tx : 0;
            this._applyContentAlpha();
        }
    }

    _applyContentAlpha() {
        this._content.opacity = Math.round(255 * this._contentAlpha *
            (1 - clamp(Math.abs(this._fadeTx) / this._w / FAR_ENOUGH)));
    }

    // off the screen: a slow release accelerates out, a fling keeps its speed
    dismiss(v, accelerate, {delay = 0, onDone = null} = {}) {
        this.dismissing = true;
        const away = this._w + (DISMISS_X - ROW_W);
        const target = (Math.abs(v) > ESCAPE_VELOCITY && v < 0) || this.tx < 0 ? -away : away;
        let duration, interpolator;
        if (accelerate) {
            duration = v !== 0 ? Math.min(MAX_ESCAPE_MS, Math.abs(target - this.tx) * 1000 / Math.abs(v))
                : ESCAPE_MS;
            interpolator = FAST_OUT_LINEAR_IN;
        } else {
            ({duration, interpolator} = flingDismissing(this.tx, target, v, this._w));
        }
        this._swipeAnim?.stop();
        this._magneticAnim?.stop();
        this._magneticAnim = null;
        this._swipeAnim = animate(this, {
            from: this.tx, to: target, duration, interpolator, delay,
            onUpdate: x => this.setTranslation(x),
            onDone: () => {
                this._swipeAnim = null;
                // the swipe's corners go (handleChildViewDismissed)
                magnetic.resetRoundness();
                if (onDone)
                    onDone();
                else
                    this._stack.onDismissed(this);
            },
        });
    }

    // the corners go back as it first swings past where it rests (onChildSnapBackOvershoots)
    _snapBack(v) {
        const spring = new Spring({
            stiffness: SNAP_STIFFNESS, dampingRatio: SNAP_DAMPING, value: this.tx, velocity: v, target: 0,
            threshold: 0.75,
        });
        let side = Math.sign(this.tx);
        this._swipeAnim?.stop();
        this._magneticAnim?.stop();
        this._magneticAnim = null;
        this._swipeAnim = animateSpring(this, spring, x => {
            this.setTranslation(x);
            if (side !== 0 && Math.sign(x) === -side) {
                side = 0;
                magnetic.resetRoundness();
            }
        }, () => {
            this._swipeAnim = null;
            if (side !== 0)
                magnetic.resetRoundness();
        });
    }

    // the shade went away mid-swipe
    resetSwipe() {
        if (this.dismissing)
            return;
        this._swiping = false;
        this._swipeAnim?.stop();
        this._swipeAnim = null;
        this.cancelMagneticAnimations();
        this.setSwipeRoundness(0, 0);
        this.setTranslation(0);
    }
});

// --- "Silent"

const SectionHeader = GObject.registerClass(
class SectionHeader extends St.Widget {
    constructor() {
        super({width: px(SCREEN_W), height: px(HEADER_H)});
        /* TRANSLATORS: the heading of the low-priority notifications in the shade */
        this._label = makeText(SECTION_FONT, Color.onSurface, {text: _('Silent')}, 'secondary');
        this.add_child(this._label);
        // the cap height centred in the header
        placeBaseline(this._label, HEADER_LABEL_X, HEADER_H / 2 + CAP_HEIGHT * 14 * 3 / 2);
    }

    setVisibleHeight(h) {
        this.set_clip(0, 0, this.width, px(h));
    }

    // over rows of @rowW: the header spans them and their margins
    setRowWidth(rowW) {
        this.width = px(rowW + 2 * SIDE);
    }
});

// --- the footer: history, Clear all, settings

const Footer = GObject.registerClass(
class Footer extends St.Widget {
    constructor(stack) {
        super({width: px(SCREEN_W), height: px(FOOTER_H)});
        this._pillH = FOOTER_PILL_H;
        this._fill = SurfaceEffect[1];
        const history = this._button(HISTORY_X, ICON_BUTTON_W, _('Notification history'),
            new VectorIcon('notif_footer_btn_history', px(FOOTER_ICON), Color.onSurface));
        // a Clutter.Text right inside a button would take the button's theme font
        const label = new St.Widget({layout_manager: new Clutter.BinLayout()});
        const clearAll = pgettext('notifications', 'Clear all');
        this._clearAll = clearAll;
        this._clearText = makeText(CLEAR_ALL_FONT, Color.onSurface, {text: clearAll}, 'pill');
        label.add_child(this._clearText);
        const clear = this._button(CLEAR_X, CLEAR_W, clearAll, label);
        const settings = this._button(SETTINGS_X, ICON_BUTTON_W, _('Notification settings'),
            new VectorIcon('notif_footer_btn_settings', px(FOOTER_ICON), Color.onSurface));
        this._clear = clear;
        this._settings = settings;
        this._history = history;
        this._buttons = [history, clear, settings];
        this._miui = false;
        this._rowW = 0;
        this._skin = null;              // a sculpted look's (setSkin): its pill under Clear all, its glyphs
        this._skins = [];
        this._clearSkin = null;
        // this phone keeps no notification history: both icon buttons open the notification settings
        history.connect('clicked', () => stack.openSettings());
        settings.connect('clicked', () => stack.openSettings());
        clear.connect('clicked', () => stack.clearAll());
    }

    // translucent pills
    _button(x, w, name, child) {
        const button = new St.Button({
            x: px(x), y: px(FOOTER_PILL_Y), width: px(w), height: px(FOOTER_PILL_H),
            can_focus: true,
            button_mask: St.ButtonMask.PRIMARY,
            accessible_name: name,
        });
        // the pill's fill set by setFill (a phone's or a tablet's), again as the theme changes
        themed(button, () => this._styleButton(button));
        // centred at its own size, not stretched over the pill
        child.x_align = Clutter.ActorAlign.CENTER;
        child.y_align = Clutter.ActorAlign.CENTER;
        button.set_child(child);
        this.add_child(button);
        return button;
    }

    setVisibleHeight(h) {
        this.set_clip(0, 0, this.width, px(h));
    }

    // the pills' fill, [rgb, alpha]
    setFill(fill) {
        this._fill = fill;
        for (const button of this._buttons)
            this._styleButton(button);
    }

    _styleButton(button) {
        if (this._skin) {
            button.style = null;
            return;
        }
        button.style = `background-color: ${rgba(...this._fill)}; ` +
            `border-radius: ${px(this._pillH / 2).toFixed(2)}px;`;
    }

    // A sculpted look's footer, or the theme's (null): Clear all on the look's pill, the two icon buttons its glyphs
    setSkin(skin) {
        if (skin === this._skin)
            return;
        for (const s of this._skins)
            s.destroy();
        this._clearSkin?.destroy();
        this._skins = [];
        this._clearSkin = null;
        this._skin = skin;
        if (skin) {
            this._clearSkin = new PillSkin(this, skin, {texts: [this._clearText], button: this._clear,
                below: this._clear});
            for (const [button, icon] of [[this._history, 'notif_footer_btn_history'],
                [this._settings, 'notif_footer_btn_settings']]) {
                this._skins.push(new ButtonSkin(button, skin, FOOTER_PILL_H, icon));
                button.get_child().x_align = Clutter.ActorAlign.CENTER;
            }
        }
        this.setFill(this._fill);
        this._place();
    }

    // the pills' top in the footer and their height (a phone's are taller, nearer the last card)
    setPill(y, h) {
        this._pillH = h;
        for (const button of this._buttons) {
            button.y = px(y);
            button.height = px(h);
        }
        this.setFill(this._fill);
        this._place();
    }

    // HyperOS's footer: no history button, and Clear all a round button in the middle with a cross for its words
    setMiui(on) {
        this._miui = on;
        this._history.visible = !on;
        this._clearText.text = on ? '×' : this._clearAll;
        this._place();
    }

    // under rows of @rowW: Clear all takes what the two icon buttons leave
    setRowWidth(rowW) {
        this._rowW = rowW;
        this.width = px(rowW + 2 * SIDE);
        this._place();
    }

    _place() {
        const rowW = this._rowW;
        if (!rowW)
            return;
        this._settings.x = px(SIDE + rowW - ICON_BUTTON_W);
        if (this._miui) {
            // as wide as it is tall, in the middle of the cards' column
            this._clear.width = px(this._pillH);
            this._clear.x = px((rowW + 2 * SIDE - this._pillH) / 2);
        } else {
            this._clear.x = px(CLEAR_X);
            this._clear.width = px(rowW - 2 * (CLEAR_X - HISTORY_X));
        }
        const c = this._clear;
        this._clearSkin?.place(c.x * SCALE, c.y * SCALE, c.width * SCALE, c.height * SCALE);
    }
});

// --- the stack

export const NotificationStack = GObject.registerClass(
class NotificationStack extends St.Widget {
    constructor(shade) {
        super({width: px(SCREEN_W), height: px(SCREEN_H)});
        this._shade = shade;
        this._rows = new Map();         // Notification -> Row
        this._items = [];               // laid out top to bottom: rows, "Silent", the footer
        this._sections = [];            // the alerting rows and the silent ones, each in order
        this._layout = new Map();       // actor -> {offset, h, alpha, p} as shown, and the transition's ends
        this._order = 0;
        this._stackY = 0;
        this._ratio = 1;
        this._scroll = 0;
        this._list = new SpongyList();  // the scroll's physics: the stretch at the ends, the fling, the spring back
        this._stretch = {top: 0, bottom: 0};
        this._clearing = false;
        this._frame = null;             // the notification panel (setFrame); the screen less its margins before
        this._rowColors = {};           // ... and its cards' colours
        this._endShift = 0;             // a tablet's panel on its way in: how far above its place it is now
        this._clipTop = 0;              // ... and the line it comes out from under
        this._standIn = null;           // a sculpted look's card kept baked at the rows' width (setSkin)
        this._standInCoin = null;       // ... and its app icons' coin
        this._emptyPlate = null;        // ... and a phone's plate round "No notifications"
        this._unbake = null;

        this._header = new SectionHeader();
        this._header.visible = false;
        this.add_child(this._header);
        this._footer = new Footer(this);
        this._footer.visible = false;
        this.add_child(this._footer);
        this._empty = makeText(EMPTY_FONT, Color.onSurface, {text: _('No notifications')}, 'label');
        this.add_child(this._empty);
        this._emptyAlpha = {now: 1, from: 1, to: 1};

        Main.messageTray.connectObject(
            'source-added', (_tray, source) => this._addSource(source),
            'source-removed', (_tray, source) => this._removeSource(source),
            this);
        for (const source of Main.messageTray.getSources())
            this._addSource(source);
        shade.connectObject('notify::visible', () => this._shadeVisibleChanged(), this);
        this._undoHints = keepHeaderHints();
        this.connect('destroy', () => this._onDestroy());
        this._relayout(false);
    }

    get isEmpty() {
        return this._rows.size === 0;
    }

    // "No notifications" as shown: 1 with nothing in the stack, 0 with rows, between while they come or go
    get emptyAlpha() {
        return this._emptyAlpha.now;
    }

    // Where the rows go and where the stack ends, screen px: the notification panel, which the stack is cut to (a
    // tablet's where it is now, on its way in), or the screen less its margins before the shade has set one
    get _bounds() {
        if (!this._frame) {
            return {top: TOP_PADDING, left: SIDE, width: ROW_W, end: SCREEN_H, scrollEnd: SCREEN_H - BOTTOM_INSET,
                clipX: null, clipW: 0};
        }
        if (this._endShift === 0)
            return this._frame;
        return {...this._frame, end: this._frame.end + this._endShift,
            scrollEnd: this._frame.scrollEnd + this._endShift};
    }

    // the notification panel (shadelayout.js: rows) for the screen as it is turned now; the rows wrap their text again.
    // A tablet's cards are opaque, a phone's translucent over the blurred screen. A phone's turned sideways has its
    // footer's buttons pinned at the bottom of the page (frame.pinnedFooter: notifpage.js), not under the last card.
    setFrame(frame) {
        this._frame = frame;
        look.miui = shadeLook() === 'vibeos2';
        this._rowColors = frame.translucent ? {card: SurfaceEffect[1], glyph: GLYPH_COLOR}
            : {card: [TabletShade.card, 1], glyph: TabletShade.card};
        this.set_size(px(WIDTH), px(HEIGHT));
        const rows = new Set([...this._rows.values(), ...[...this._layout.keys()].filter(a => a instanceof Row)]);
        for (const row of rows) {
            row.setColors(this._rowColors.card, this._rowColors.glyph);
            row.setWidth(frame.width);
        }
        this._header.setRowWidth(frame.width);
        this._footer.setMiui(look.miui);
        this._footer.setRowWidth(frame.width);
        this._footer.setFill(this._rowColors.card);
        this._footer.setPill(frame.footerPillY ?? FOOTER_PILL_Y, frame.footerPillH ?? FOOTER_PILL_H);
        this._bakeAhead();
        this._relayout(false);
    }

    // A sculpted look (skin.js skinOf), or the theme's (null): its cards, its texts' colours, its footer; taken while
    // the shade is shut (shade.js _syncSkin), its card's picture baked then for the rows to come
    setSkin(skin) {
        if (skin === look.skin)
            return;
        look.skin = skin;
        restyleTexts();
        const rows = new Set([...this._rows.values(), ...[...this._layout.keys()].filter(a => a instanceof Row)]);
        for (const row of rows)
            row.setSkin(skin);
        this._footer.setSkin(skin);
        this._standIn?.destroy();
        this._standInCoin?.destroy();
        this._emptyPlate?.destroy();
        this._standIn = this._standInCoin = this._emptyPlate = null;
        if (skin) {
            // never shown: a card of a collapsed row's height and an app icon's coin, their pictures kept
            // (setPinned) for every row
            this._standIn = new SkinSurface(PART.CARD);
            this._standIn.setSkin(skin);
            this._standIn.setSlices(px(skin.card.bake), px(skin.card.cap), 0, px(skin.card.blend));
            this._standIn.setParams([px(skin.card.radius)]);
            this._standInCoin = iconCoin(skin, Math.round(px(ICON)));
            for (const s of [this._standIn, this._standInCoin]) {
                s.setPinned(true);
                this.add_child(s);
                s.visible = false;
            }
            // a phone's "No notifications" on the look's notification panel (a tablet's is the shade's panel itself)
            this._emptyPlate = new St.Widget({visible: false});
            this.insert_child_below(this._emptyPlate, this._empty);
            const panelStyle = skin.card.panelStyle;
            new PlateSkin(this._emptyPlate, skin, panelStyle ? PART.CARD : PART.PANEL, {
                bakeH: EMPTY_PLATE_H, cap: skin.card.cap, blend: skin.card.blend, radius: skin.card.radius,
                style: panelStyle ?? 0,
            });
            this._emptyPlate.set_size(px(this._bounds.width), px(EMPTY_PLATE_H));
        }
        this._bakeAhead();
        this._relayout(false);
    }

    _bakeAhead() {
        this._unbake?.();
        this._unbake = null;
        if (!this._standIn)
            return;
        this._standIn.place(0, 0, px(this._bounds.width), px(look.skin.card.bake));
        this._standIn.visible = false;
        this._emptyPlate.set_size(px(this._bounds.width), px(EMPTY_PLATE_H));
        this._unbake = prebake([this]);
    }

    // stackY: the scrim top (screen px); ratio: the stack's expansion without the shelf
    // (StackScrollAlgorithm.getExpansionFractionWithoutShelf); alpha: the content alpha. A tablet's panel coming
    // down: endShift moves its end with it, and nothing shows above clipTop (screen px).
    layoutFor({stackY, ratio, alpha, endShift = 0, clipTop = 0}) {
        this._stackY = stackY;
        this._ratio = ratio;
        this._endShift = endShift;
        this._clipTop = clipTop;
        this.opacity = Math.round(255 * alpha);
        this._place();
    }

    // A tablet's panel (frame.fitPanel) ends under the stack: its height from the scrim's top, screen px, as the
    // stack is shown now. The footer's bottom with the inset the panel has above its first row under it, or a short
    // panel around "No notifications", between the two while the stack empties or fills; never past the panel's
    // end, where the stack scrolls inside it. What is leaving holds its place only when nothing stays.
    get panelHeight() {
        const bounds = this._bounds;
        let bottom = 0, leaving = 0;
        for (const state of this._layout.values()) {
            if (state.leaving)
                leaving = Math.max(leaving, state.offset + state.h);
            else
                bottom = Math.max(bottom, state.offset + state.h);
        }
        bottom ||= leaving;
        const empty = 2 * bounds.top + EMPTY_ROW;
        const content = bottom > 0 ? 2 * bounds.top + this._ratio * bottom : empty;
        return Math.min(lerp(content, empty, this._emptyAlpha.now), Math.max(bounds.end - this._stackY, 0));
    }

    // --- scrolling, when the stack is longer than the screen under the QQS; the shade hands its drags over

    // The rows' height as they are laid out, unsqueezed: from the first row's top to the footer's end, screen px; 0
    // with none. From the heights as shown, so a row leaving a scrolled stack does not jump it.
    get rowsHeight() {
        let height = 0;
        for (const state of this._layout.values()) {
            if (!state.leaving)
                height = Math.max(height, state.offset + state.h);
        }
        return height;
    }

    get _maxScroll() {
        const bounds = this._bounds;
        const bottom = this._stackY + bounds.top + this.rowsHeight;
        return Math.max(0, bottom - bounds.scrollEnd);
    }

    // a drag up (or down) at screen y (and x: a tablet's panel is not the whole width) would scroll the stack
    canScroll(y, up, x = null) {
        if (y < this._stackY)
            return false;
        const {clipX, clipW} = this._bounds;
        if (x !== null && clipX !== null && (x < clipX || x > clipX + clipW))
            return false;
        // a stretch still showing is caught by the touch
        if (this._list.stretched)
            return true;
        return up ? this._scroll < this._maxScroll : this._scroll > 0;
    }

    // The shade hands a drag over once it is past the touch slop: from here the stack follows the finger, stretches at
    // an end it is dragged past, and on release flings with the finger's speed or springs back (spongy.js)
    beginScroll() {
        this.stopScroll();
        this._syncRange();
        this._list.begin(0, this._scroll, this._now());
    }

    // the finger @dy px from where it went down (down positive)
    dragScroll(dy) {
        this._syncRange();
        this._list.move(dy, this._now());
        this._showList();
    }

    // the finger let go at @velocity px/s (down positive)
    flingScroll(velocity) {
        this._syncRange();
        this._list.end(velocity, this._now());
        this._showList();
    }

    // the touch was taken away: a stretch goes back
    cancelScroll() {
        this._list.cancel(this._now());
        this._showList();
    }

    stopScroll() {
        this._scrollAnim?.stop();
        this._scrollAnim = null;
        this._list.fling = null;
        this._list.top.finish();
        this._list.bottom.finish();
        this._list.down_ = false;
        this._stretch = {top: 0, bottom: 0};
    }

    _now() {
        return GLib.get_monotonic_time() / 1000;
    }

    // the stack as it is laid out now: how far it scrolls, and the height of the panel it scrolls in
    _syncRange() {
        const bounds = this._bounds;
        this._list.setRange(Math.max(bounds.end - this._stackY, 1), this._maxScroll);
    }

    // the list's frame to the stack: where it scrolled to and how stretched it is, and the frames to come
    _showList() {
        this._syncRange();
        const {top, bottom, animating} = this._list.frame(this._now());
        this._scroll = this._list.offset;
        this._stretch = {top, bottom};
        this._place();
        if (animating && !this._scrollAnim) {
            this._scrollAnim = new Animator(this, () => {
                this._syncRange();
                const f = this._list.frame(this._now());
                this._scroll = this._list.offset;
                this._stretch = {top: f.top, bottom: f.bottom};
                this._place();
                return f.animating;
            }, () => {
                this._scrollAnim = null;
            });
        }
    }

    // --- the notifications

    _addSource(source) {
        source.connectObject(
            'notification-added', (_s, n) => this._addNotification(n),
            'notification-removed', (_s, n) => this._removeNotification(n),
            this);
        for (const n of source.notifications)
            this._addNotification(n);
    }

    _removeSource(source) {
        source.disconnectObject(this);
    }

    _addNotification(notification) {
        if (this._rows.has(notification))
            return;
        const row = new Row(this, notification, {...this._rowColors, width: this._bounds.width});
        row.order = ++this._order;
        this._rows.set(notification, row);
        this.insert_child_below(row, this._header);
        notification.connectObject(
            'notify', (_n, pspec) => {
                if (pspec.name !== 'acknowledged')
                    this._queueUpdate(row);
            },
            'action-added', () => this._queueUpdate(row),
            'action-removed', () => this._queueUpdate(row),
            this);
        this._relayout(this._shade.visible);
    }

    _queueUpdate(row) {
        row.updatePending = true;
        if (this._updateId)
            return;
        this._updateId = GLib.idle_add(GLib.PRIORITY_DEFAULT, () => {
            this._updateId = 0;
            for (const r of this._rows.values()) {
                if (r.updatePending) {
                    r.updatePending = false;
                    r.update();
                }
            }
            this._relayout(this._shade.visible);
            return GLib.SOURCE_REMOVE;
        });
    }

    _removeNotification(notification) {
        const row = this._rows.get(notification);
        if (!row)
            return;
        this._rows.delete(notification);
        notification.disconnectObject(this);
        row.forget();
        const state = this._layout.get(row);
        // a row swiped (or cleared) out is gone already; another one fades where it is
        if (row.dismissing || !state || !this._shade.visible) {
            this._layout.delete(row);
            row.destroy();
        } else {
            state.leaving = true;
        }
        this._relayout(this._shade.visible && !this._clearing);
    }

    activate(row) {
        if (this._busy(row))
            return;
        const n = row.notification;
        this._shade.close();
        n.activate();
    }

    activateAction(row, action) {
        if (this._busy(row))
            return;
        this._shade.close();
        action.activate();
    }

    _busy(row) {
        return !row.notification || row.dismissing || row.swiping || this._clearing;
    }

    // a notification's row is shown expanded
    rowExpanded(notification) {
        return this._rows.get(notification)?.expanded ?? false;
    }

    toggleExpanded(row) {
        if (this._busy(row))
            return;
        row.userExpanded = !row.expanded;
        this._relayout(true);
    }

    openSettings() {
        this._shade.close();
        openSettings('notifications');
    }

    // --- layout

    // Alerting rows first, the low-urgency ones under "Silent", then the footer; newest first, critical ones on top.
    // Each item's offset below the first row's top is what the shade's ratio squeezes; a section's ends are round.
    _relayout(animated) {
        const rows = [...this._rows.values()].sort((a, b) =>
            (b.critical - a.critical) || (b.order - a.order));
        const alerting = rows.filter(r => !r.silent);
        const silent = rows.filter(r => r.silent);
        const items = [...alerting];
        if (silent.length > 0)
            items.push(this._header, ...silent);
        if (rows.length > 0 && !this._frame?.pinnedFooter)
            items.push(this._footer);
        this._items = items;

        this._sections = [alerting, silent];
        for (const section of this._sections) {
            section.forEach((row, i) => {
                row.sectionTop = i === 0;
                row.sectionBottom = i === section.length - 1;
                if (!row.dismissing)
                    row.setBaseRoundness(row.sectionTop ? 1 : 0, row.sectionBottom ? 1 : 0, animated);
            });
        }

        let y = 0;
        items.forEach((item, i) => {
            if (i > 0 && item === this._header)
                y += SECTION_GAP;
            let state = this._layout.get(item);
            if (!state || state.leaving) {
                // coming in: in place, fading in
                state = {offset: y, h: 0, alpha: animated ? 0 : 1, p: 0};
                this._layout.set(item, state);
                item.visible = true;
            }
            let h;
            if (item instanceof Row) {
                item.expanded = item.userExpanded ?? (i === 0 && !item.silent);
                item.setChevron(item.expanded);
                state.toP = item.expanded ? 1 : 0;
                if (state.h === 0) {
                    state.p = state.toP;
                    state.h = item.heightFor(state.p);
                }
                h = item.heightFor(state.toP);
            } else {
                h = item === this._header ? HEADER_H : FOOTER_H;
                if (state.h === 0)
                    state.h = h;
            }
            // Clear all hides the footer while the rows go
            const alpha = item === this._footer && this._clearing ? 0 : 1;
            Object.assign(state, {toOffset: y, toH: h, toAlpha: alpha});
            y += h + gapBetween();
        });
        // what left the stack fades where it is
        for (const [actor, state] of this._layout) {
            if (items.includes(actor))
                continue;
            state.leaving = true;
            Object.assign(state, {toOffset: state.offset, toH: state.h, toAlpha: 0, toP: state.p});
        }
        this._emptyAlpha.to = rows.length === 0 && !this._clearing ? 1 : 0;

        this._transition?.stop();
        this._transition = null;
        for (const state of this._layout.values())
            Object.assign(state, {fromOffset: state.offset, fromH: state.h, fromAlpha: state.alpha, fromP: state.p});
        this._emptyAlpha.from = this._emptyAlpha.now;
        if (!animated) {
            this._step(1);
            this._settle();
            return;
        }
        this._transition = animate(this, {
            from: 0, to: 1, duration: STANDARD_MS, interpolator: FAST_OUT_SLOW_IN,
            onUpdate: e => this._step(e),
            onDone: () => {
                this._transition = null;
                this._settle();
            },
        });
    }

    _step(e) {
        for (const [actor, state] of this._layout) {
            state.offset = lerp(state.fromOffset, state.toOffset, e);
            state.h = lerp(state.fromH, state.toH, e);
            state.alpha = lerp(state.fromAlpha, state.toAlpha, e);
            state.p = lerp(state.fromP ?? 0, state.toP ?? 0, e);
            if (actor instanceof Row)
                actor.setExpansion(state.p);
        }
        const empty = this._emptyAlpha.now;
        this._emptyAlpha.now = lerp(this._emptyAlpha.from, this._emptyAlpha.to, e);
        this._place();
        if (this._emptyAlpha.now !== empty)
            this._shade.stackEmptyChanged?.();
    }

    // drop what has faded out
    _settle() {
        for (const [actor, state] of [...this._layout]) {
            if (!state.leaving)
                continue;
            this._layout.delete(actor);
            if (actor instanceof Row)
                actor.destroy();
            else
                actor.visible = false;
        }
    }

    _place() {
        // what scrolls above the scrim's top is cut there
        this._scroll = clamp(this._scroll, 0, this._maxScroll);
        const bounds = this._bounds;
        if (bounds.clipX !== null) {
            // the panel: the stack never shows past it
            const clipY = Math.max(this._stackY, this._clipTop);
            this.set_clip(px(bounds.clipX), px(clipY), px(bounds.clipW), px(Math.max(bounds.end - clipY, 0)));
        } else if (this._scroll > 0) {
            this.set_clip(0, px(this._stackY), px(SCREEN_W), px(SCREEN_H - this._stackY));
        } else {
            this.remove_clip();
        }
        const top = this._stackY + bounds.top - this._scroll;
        // a stretch (spongy.js): what is in the panel is drawn stretched from the edge it is pulled at, the panel
        // itself stays
        const amount = this._stretch.top || this._stretch.bottom;
        const dim = Math.max(bounds.end - this._stackY, 1);
        for (const [actor, state] of this._layout) {
            const x = actor instanceof Row ? bounds.left : bounds.left - SIDE;
            const h = state.h * this._ratio;
            let y = top + this._ratio * state.offset, k = 1;
            if (amount !== 0) {
                const clampPos = p => Math.min(Math.max(p, -dim), 2 * dim);
                const u0 = stretchUnmap(clampPos(y - this._stackY), amount, dim);
                const u1 = stretchUnmap(clampPos(y - this._stackY + h), amount, dim);
                if (h > 0)
                    k = (u1 - u0) / h;
                y = this._stackY + u0;
            }
            actor.set_position(px(x), px(y));
            if (actor.scale_y !== k) {
                actor.set_pivot_point(0, 0);
                actor.set_scale(1, k);
            }
            actor.setVisibleHeight(h);
            actor.opacity = Math.round(255 * state.alpha);
        }
        // "No notifications", centred in the space under the QQS, or in a tablet's short panel
        const fit = !!bounds.fitPanel;
        const panelHeight = fit ? this.panelHeight : 0;
        const emptyAlpha = this._emptyAlpha.now;
        this._empty.visible = emptyAlpha > 0;
        if (emptyAlpha > 0) {
            const [w, h] = this._empty.get_size();
            const centreY = fit ? this._stackY + panelHeight / 2 : (this._stackY + bounds.end) / 2;
            this._empty.set_position(px(bounds.left + bounds.width / 2) - w / 2, px(centreY) - h / 2);
            this._empty.opacity = Math.round(255 * emptyAlpha);
        }
        if (this._emptyPlate) {
            // a phone's plate round it, in a sculpted look
            this._emptyPlate.visible = !fit && emptyAlpha > 0;
            if (this._emptyPlate.visible) {
                const centreY = (this._stackY + bounds.end) / 2;
                this._emptyPlate.set_position(px(bounds.left), px(centreY - EMPTY_PLATE_H / 2));
                this._emptyPlate.set_size(px(bounds.width), px(EMPTY_PLATE_H));
                this._emptyPlate.opacity = Math.round(255 * emptyAlpha);
            }
        }
        if (fit)
            this._shade.stackPanelChanged?.(panelHeight);
    }

    // --- swipes

    // the rows a swipe pulls along: the swiped one's section, in order
    magneticRows(row) {
        const section = this._sections.find(rows => rows.includes(row)) ?? [row];
        return section.filter(r => r === row || !r.dismissing);
    }

    onSwipeBegin(_row) {
    }

    onSwipeEnd(_row) {
    }

    onDismissed(row) {
        if (this._clearing)
            return;
        row.notification?.destroy(MessageTray.NotificationDestroyedReason.DISMISSED);
    }

    // --- Clear all: the rows on screen slide right bottom-up, then the notifications go and the shade closes

    clearAll() {
        if (this._clearing)
            return;
        const rows = this._items.filter(item => item instanceof Row && !item.dismissing);
        if (rows.length === 0)
            return;
        this._clearing = true;
        const footer = this._layout.get(this._footer);
        if (footer)
            this._fadeFooter = animate(this, {
                from: footer.alpha, to: 0, duration: ESCAPE_MS, interpolator: FAST_OUT_SLOW_IN,
                onUpdate: v => {
                    footer.alpha = v;
                    this._footer.opacity = Math.round(255 * v);
                },
                onDone: () => {
                    this._fadeFooter = null;
                },
            });

        const bounds = this._bounds;
        const onScreen = rows.filter(row => this._stackY + bounds.top +
            this._ratio * (this._layout.get(row)?.offset ?? 0) < bounds.end);
        let delay = 0, step = CLEAR_DELAY, left = onScreen.length;
        const finish = () => {
            for (const row of rows)
                row.notification?.destroy(MessageTray.NotificationDestroyedReason.DISMISSED);
            this._shade.close();
        };
        for (const row of [...onScreen].reverse()) {
            row.setRoundness(1, 1, false);
            row.dismiss(0, true, {
                delay,
                onDone: () => {
                    if (--left === 0)
                        finish();
                },
            });
            delay += step;
            step = Math.max(step - CLEAR_DELAY_STEP, CLEAR_DELAY_MIN);
        }
        if (left === 0)
            finish();
    }

    // --- the shade opening and closing

    _shadeVisibleChanged() {
        if (this._shade.visible) {
            for (const row of this._rows.values())
                row.updateTime();
            this._relayout(false);
        } else {
            this._clearing = false;
            this._fadeFooter?.stop();
            this._fadeFooter = null;
            magnetic.reset();
            for (const row of this._rows.values())
                row.resetSwipe();
            this.stopScroll();
            this._list.offset = 0;
            this._scroll = 0;
            this._relayout(false);
        }
    }

    _onDestroy() {
        this._unbake?.();
        this._transition?.stop();
        this._scrollAnim?.stop();
        this._fadeFooter?.stop();
        if (this._updateId)
            GLib.source_remove(this._updateId);
        this._undoHints();
        for (const n of this._rows.keys())
            n.disconnectObject(this);
    }
});
