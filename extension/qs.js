// Quick Settings in the shade: the header (clock, date, carrier, system icons), the tiles whose first two rows show on
// the first pull, the brightness row (and a tablet's volume row) and the footer. The shade lays it out once per frame
// from its expansion f and the QS expansion q, as its layout (shadelayout.js) places it; tiles act on SystemState.
import Clutter from 'gi://Clutter';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import GnomeDesktop from 'gi://GnomeDesktop';
import GObject from 'gi://GObject';
import Gvc from 'gi://Gvc';
import Pango from 'gi://Pango';
import Shell from 'gi://Shell';
import St from 'gi://St';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';
import * as SystemActions from 'resource:///org/gnome/shell/misc/systemActions.js';
import * as Volume from 'resource:///org/gnome/shell/ui/status/volume.js';

import {addEndMark} from './endmark.js';
import {Canvas, hasIcon, paintIcon, VectorIcon} from './icons.js';
import {_, DATE_SHORT, formatDate, N_, ngettext, pgettext} from './l10n.js';
import {animate, animateSpring, Animator, clamp, lerp, Spring} from './motion.js';
import {MediaCard} from './media.js';
import {Color, cogl, font, fontName, mix, rgba, setSource, SurfaceEffect, TabletShade, themed} from './palette.js';
import {ButtonSkin, dropSkinCaches, PanelSkin, PillSkin, prebake, SliderSkin, TileSkin} from './qsskin.js';
import {openSettings} from './settings.js';
import {qqsRowY, squished} from './shadematerial.js';
import {SpongyList} from './spongy.js';
import {BAR_HEIGHT, inkBox, SYSTEM_SPAN, SystemIcons} from './statusbar.js';
import {TileEditPage} from './tileedit.js';
import {sized, TileOrder} from './tileorder.js';
import {px, screenPixels, SCALE, SCREEN_H, SCREEN_W, TABLET} from './units.js';
import {FEEDBACKD_SCHEMA, RINGER_MODES} from './volume.js';

// --- geometry, screen px
export const QQS_HEIGHT = 644;          // a phone's notification panel's top on the first pull: 116 + 2 x 240 - 24 + 72
const TILE_W = 228;
const TILE_H = 216;
const ROW_GAP = 24;
const TABLET_COLUMNS = 3;
const ICON = 96;
const LARGE_ICON = 84;                  // a wide tile's icon, centred on LARGE_ICON_CX
const LARGE_ICON_CX = 108;
const LARGE_TEXT_X = 210;               // a wide tile's labels, past its icon
const TILE_RADIUS = 72;                 // every tile's corners, whatever its state
const CONTENT_FADE_FROM = 0.43;         // QS content fades in over q 0.43..1, the footer over 0.9..1
const FOOTER_FADE_FROM = 0.9;

// the brightness row as it is made; the layout sets where it goes (LevelSlider.setSpan)
const SLIDER_X = 48;
const SLIDER_END = 837;
const AUTO_X = 876;
const TRACK_H = 120;
const TRACK_RADIUS = 36;                // TRACK_INNER_RADIUS next to the thumb; the button's corners too
const TRACK_INNER_RADIUS = 6;
const THUMB_W = 12;
const THUMB_H = 156;
const THUMB_GAP = 18;                   // each side of the thumb
const TRACK_ICON = 84;                  // TRACK_ICON_PAD from the segment's end
const TRACK_ICON_PAD = 18;
const AUTO_SIZE = 156;

// a phone's quick settings turned sideways (QSPanel._setLand), the rest of their geometry in the layout's qs
const LAND_HANDLE_W = 96;               // the toggles card's handle: a bar this wide at its bottom...
const LAND_HANDLE_BAR = 12;             // ... this thick, in a strip of the card this tall that takes the tap
const LAND_HANDLE_H = 48;
const LAND_EXPAND_MS = 300;

const FOOTER_BUTTON = 120;              // circles
const FOOTER_ICON = 60;

const HEADER_FADE_OUT = 0.14;           // over q a phone's date and icons fade out by here, moving a tenth of their
const HEADER_FADE_IN = 0.58;            // way, and fade back in from here at their QS places
const HEADER_DISPLACEMENT = 0.1066;
// a tablet's header: a 56 dp row, the date 8 dp past the clock
const TABLET_HEADER_H = 168;
const TABLET_DATE_GAP = 24;
const PHONE_HEADER_H = 360;             // a phone's header with all the quick settings: the big clock and the date

// fonts (Google Sans Flex, rounded)
const TILE_LABEL_FONT = font(14, 600);
const TILE_SECONDARY_FONT = font(12, 500);
const CLOCK_FONT = font(14, 650);
const CLOCK_BIG_FONT = font(36, 650, {opsz: 36});
const DATE_FONT = font(14, 600);
const CARRIER_FONT = font(14, 550);
const WEATHER_ICON = 48;                // the weather's icon in the control center's header, screen px
const WEATHER_GAP = 12;

// Where °F is the weather's unit: the Weather app's own order, the Formats region (Settings > Region), else the time
// zone's country, else the interface language's
const FAHRENHEIT_COUNTRIES = ['US', 'BS', 'BZ', 'KY', 'PW', 'LR'];
function regionUsesFahrenheit() {
    const countryOf = locale => /_([A-Z]{2})/.exec(locale ?? '')?.[1] ?? null;
    let country = null;
    try {
        const schema = Gio.SettingsSchemaSource.get_default()?.lookup('org.gnome.system.locale', true);
        if (schema)
            country = countryOf(new Gio.Settings({settings_schema: schema}).get_string('region'));
    } catch (e) {
        // no region chosen
    }
    if (!country) {
        try {
            const zone = GLib.TimeZone.new_local().get_identifier();
            const table = new TextDecoder().decode(GLib.file_get_contents('/usr/share/zoneinfo/zone.tab')[1]);
            for (const line of table.split('\n')) {
                const [code, , id] = line.split('\t');
                if (id === zone && !line.startsWith('#')) {
                    country = code;
                    break;
                }
            }
        } catch (e) {
            // no zone table
        }
    }
    country ??= countryOf(GLib.get_language_names()[0]);
    return FAHRENHEIT_COUNTRIES.includes(country);
}

// The icon for Open-Meteo's weather code (the WMO's): clear, partly cloudy, overcast, fog, drizzle or rain, snow, storm
function weatherSky(code, day) {
    if (code === 0)
        return day ? 'weather-clear-symbolic' : 'weather-clear-night-symbolic';
    if (code <= 2)
        return day ? 'weather-few-clouds-symbolic' : 'weather-few-clouds-night-symbolic';
    if (code === 3)
        return 'weather-overcast-symbolic';
    if (code === 45 || code === 48)
        return 'weather-fog-symbolic';
    if (code >= 51 && code <= 57)
        return 'weather-showers-scattered-symbolic';
    if ((code >= 61 && code <= 67) || (code >= 80 && code <= 82))
        return 'weather-showers-symbolic';
    if ((code >= 71 && code <= 77) || code === 85 || code === 86)
        return 'weather-snow-symbolic';
    if (code >= 95)
        return 'weather-storm-symbolic';
    return 'weather-overcast-symbolic';
}

const CAP_HEIGHT = 0.73;                // cap height / em of the font (0.72-0.74)

// Every tile in the shade is a rounded rectangle (TILE_RADIUS) whatever its state: only its colours change.
// A tablet's tiles have the icon and the labels side by side, on an opaque scrim. On is the primary colour.
const TABLET_TILE = [TabletShade.tile, 1];
const TABLET_DIM = [Color.onSurfaceVariant, 0.38];
const TABLET_TILE_COLORS = {
    active: {bg: [Color.primary, 1], fg: [Color.onPrimary, 1]},
    inactive: {bg: TABLET_TILE, fg: [Color.onSurface, 1]},
    unavailable: {bg: [TabletShade.unavailable, 1], fg: TABLET_DIM},
};
// ... except Wi-Fi, Bluetooth and Do Not Disturb, whose icon sits on a target of its own, a rounded square
// (TABLET_TARGET_RADIUS) in the primary colour when on, on a tile that stays dark
const TABLET_TARGET = 168;
const TABLET_TARGET_INSET = 24;
const TABLET_TARGET_RADIUS = 48;
const TABLET_DUAL_COLORS = {
    active: {bg: TABLET_TILE, fg: [Color.onSurface, 1], target: [Color.primary, 1], glyph: [Color.onPrimary, 1]},
    inactive: {bg: TABLET_TILE, fg: [Color.onSurface, 1], target: [TabletShade.tileTarget, 1],
        glyph: [Color.onSurface, 1]},
    unavailable: {bg: [TabletShade.unavailable, 1], fg: TABLET_DIM, target: [TabletShade.unavailable, 1],
        glyph: TABLET_DIM},
};
const DUAL_TARGET = new Set(['wifi', 'bluetooth', 'dnd']);
const TABLET_TEXT_END = 24;             // the labels end this far from the tile's end

// A phone's tiles are translucent over the blurred screen. The large ones have the icon on a target of its own (a
// rounded square, in the primary colour when on, translucent when off) and the labels past it; the small ones show
// their icon only, in the primary colour when on.
const PHONE_TILE = SurfaceEffect[1];
const PHONE_UNAVAILABLE = [Color.surface, 0.18];
const PHONE_LARGE_COLORS = {
    active: {bg: PHONE_TILE, fg: [Color.onSurface, 1], target: [Color.primary, 1], glyph: [Color.onPrimary, 1]},
    inactive: {bg: PHONE_TILE, fg: [Color.onSurface, 1], target: SurfaceEffect[2], glyph: [Color.onSurface, 1]},
    unavailable: {bg: PHONE_UNAVAILABLE, fg: TABLET_DIM, target: [Color.surface, 0], glyph: TABLET_DIM},
};
const PHONE_SMALL_COLORS = {
    active: {bg: [Color.primary, 1], fg: [Color.onPrimary, 1]},
    inactive: {bg: PHONE_TILE, fg: [Color.onSurface, 1]},
    unavailable: {bg: PHONE_UNAVAILABLE, fg: TABLET_DIM},
};
// ... and turned sideways, its small tiles are round toggles in a card (QSPanel._setLand), lighter than the card when
// off
const PHONE_TOGGLE_COLORS = {
    active: {bg: [Color.primary, 1], fg: [Color.onPrimary, 1]},
    inactive: {bg: SurfaceEffect[2], fg: [Color.onSurface, 1]},
    unavailable: {bg: PHONE_UNAVAILABLE, fg: TABLET_DIM},
};
// A phone's tiles are in the order the owner sets in the edit mode (tileorder.js, tileedit.js): the first four shown
// large (the first two rows on the first pull), then the small ones. Ethernet only while an adapter is in
// (spec.present): by default Wi-Fi, Bluetooth, Mobile data and Ethernet are then the first pull's, the owner's order,
// and Modes is the first small tile.

const MOBILE_ICONS = ['ic_signal_cellular_0_4_bar', 'ic_signal_cellular_1_4_bar', 'ic_signal_cellular_2_4_bar',
    'ic_signal_cellular_3_4_bar', 'ic_signal_cellular_4_4_bar'];

// The tiles, in a tablet's order (a phone's is the edit mode's, tileorder.js; no power-profiles-daemon: battery saver
// shows unavailable). state: 'active' | 'inactive' | 'unavailable'. A wide tile's second line is secondary; a phone's
// large tile shows phoneLabel and phoneSecondary instead where a spec has them, and landLabel and landSecondary while
// the phone is turned sideways. A spec with present() is shown only while it says so; one whose state can be
// 'unavailable' says mayBeUnavailable (a sculpted look bakes its pictures for that ahead too, skin.js); secondaries
// (phoneSecondaries, landSecondaries for those lines) lists the second lines it may show in its other states, known
// now (a sculpted look whose decoration keeps clear of the labels bakes ahead for each).
const TILES = [
    {
        id: 'wifi', label: N_('Wi-Fi'), panel: 'wifi',
        icon: s => !s.wifi.enabled ? 'ic_signal_wifi_off'
            : s.wifi.connected ? `ic_wifi_${[0, 1, 2, 2, 3][s.wifi.level] ?? 0}` : 'ic_wifi_0',
        state: s => !s.wifi.available ? 'unavailable' : s.wifi.enabled ? 'active' : 'inactive',
        mayBeUnavailable: true,
        secondary: s => s.wifi.enabled && s.wifi.connected ? s.wifi.name : '',
        secondaries: s => [s.wifi.name ?? ''],
        toggle: s => s.setWifiEnabled(!s.wifi.enabled),
    },
    {
        id: 'bluetooth', label: N_('Bluetooth'), panel: 'bluetooth',
        icon: s => !s.bluetooth.powered ? 'qs_bluetooth_icon_off'
            : s.bluetooth.connected ? 'qs_bluetooth_icon_on' : 'qs_bluetooth_icon_disconnected',
        state: s => !s.bluetooth.available ? 'unavailable' : s.bluetooth.powered ? 'active' : 'inactive',
        mayBeUnavailable: true,
        secondary: s => s.bluetooth.powered && s.bluetooth.connected ? s.bluetooth.name : '',
        secondaries: s => [s.bluetooth.name ?? ''],
        toggle: s => s.setBluetooth(!s.bluetooth.powered),
    },
    {
        id: 'flashlight', label: N_('Flashlight'),
        icon: s => s.torch ? 'qs_flashlight_icon_on' : 'qs_flashlight_icon_off',
        state: s => s.torch === null ? 'unavailable' : s.torch ? 'active' : 'inactive',
        mayBeUnavailable: true,
        toggle: s => s.setTorch(!s.torch),
    },
    {
        id: 'dnd', label: N_('Do Not Disturb'), panel: 'notifications',
        icon: () => 'ic_qs_dnd_on',                 // the filled glyph in both states, as on the device
        state: s => s.dnd ? 'active' : 'inactive',
        // a phone's is Android's Modes tile, Do Not Disturb its one mode; turned sideways it is Do Not Disturb again
        phoneLabel: N_('Modes'),
        phoneSecondary: s => s.dnd ? _('Do Not Disturb') : '',
        phoneSecondaries: () => [_('Do Not Disturb')],
        landLabel: N_('Do Not Disturb'),
        landSecondary: () => '',
        toggle: s => {
            s.dnd = !s.dnd;
        },
    },
    {
        id: 'airplane', label: N_('Airplane mode'), panel: 'network',
        icon: s => s.airplane ? 'qs_airplane_icon_on' : 'qs_airplane_icon_off',
        state: s => s.airplane ? 'active' : 'inactive',
        toggle: s => s.setAirplane(!s.airplane),
    },
    {
        id: 'mobile', label: N_('Mobile data'), panel: 'wwan',
        icon: s => !s.mobile.present ? 'ic_qs_no_sim'
            : s.mobile.dataEnabled ? MOBILE_ICONS[s.mobile.level] ?? MOBILE_ICONS[0] : 'ic_signal_mobile_data_off',
        state: s => !s.mobile.present || s.airplane ? 'unavailable' : s.mobile.dataEnabled ? 'active' : 'inactive',
        mayBeUnavailable: true,
        secondary: s => !s.mobile.present ? _('No SIM')
            : s.mobile.dataEnabled ? s.mobile.operator || pgettext('mobile data', 'On') : pgettext('mobile data', 'Off'),
        secondaries: s => [_('No SIM'), s.mobile.operator || pgettext('mobile data', 'On'),
            pgettext('mobile data', 'Off')],
        phoneSecondary: s => !s.mobile.present ? _('No SIM') : s.mobile.dataEnabled ? s.mobile.operator : '',
        phoneSecondaries: s => [_('No SIM'), s.mobile.operator ?? ''],
        toggle: s => s.setMobileData(!s.mobile.dataEnabled),
    },
    {
        // a USB Ethernet adapter (a hub's), while one is in. Its icon is the status bar's LAN (Font Awesome Free's
        // network-wired). On and off as Wi-Fi's, off kept across a replug and a restart (state.js setEthernet); on
        // while it is up, a connection started by hand too. Its details: Settings' Network and VPN, at the adapter's
        // own page.
        id: 'ethernet', label: N_('Ethernet'), panel: 'ethernet',
        icon: () => 'fa_network_wired',
        present: s => s.ethernet.present,
        state: s => s.ethernet.on || s.ethernet.enabled ? 'active' : 'inactive',
        secondary: s => s.ethernet.connected ? _('Connected') : s.ethernet.enabled ? _('Connecting…') : '',
        secondaries: () => [_('Connected'), _('Connecting…')],
        toggle: s => s.setEthernet(!(s.ethernet.on || s.ethernet.enabled)),
    },
    {
        id: 'rotation', label: N_('Auto-rotate'), panel: 'display',
        icon: s => s.autoRotate ? 'qs_auto_rotate_icon_on' : 'qs_auto_rotate_icon_off',
        state: s => s.autoRotate ? 'active' : 'inactive',
        toggle: s => {
            s.autoRotate = !s.autoRotate;
        },
    },
    {
        id: 'location', label: N_('Location'), panel: 'location',
        icon: s => s.location ? 'qs_location_icon_on' : 'qs_location_icon_off',
        state: s => s.location ? 'active' : 'inactive',
        toggle: s => {
            s.location = !s.location;
        },
    },
    {
        id: 'dark', label: N_('Dark theme'), panel: 'display',
        icon: s => s.darkMode ? 'qs_light_dark_theme_icon_on' : 'qs_light_dark_theme_icon_off',
        state: s => s.darkMode ? 'active' : 'inactive',
        toggle: s => {
            s.darkMode = !s.darkMode;
        },
    },
    {
        id: 'saver', label: N_('Battery Saver'), panel: 'power',
        icon: s => s.powerSave ? 'qs_battery_saver_icon_on' : 'qs_battery_saver_icon_off',
        state: s => s.powerSave === null ? 'unavailable' : s.powerSave ? 'active' : 'inactive',
        mayBeUnavailable: true,
        toggle: s => s.setPowerSave(!s.powerSave),
    },
    {
        id: 'nightlight', label: N_('Night Light'), panel: 'night-light',
        icon: s => s.nightLight ? 'qs_nightlight_icon_on' : 'qs_nightlight_icon_off',
        state: s => s.nightLight ? 'active' : 'inactive',
        toggle: s => {
            s.nightLight = !s.nightLight;
        },
    },
    {
        // Android's NFC tile, on a phone with a reader (nfc.js): tags are read while it is on and the phone unlocked
        id: 'nfc', label: N_('NFC'), panel: 'nfc',
        icon: () => 'ic_qs_nfc',                    // one glyph in both states, as Android's
        present: s => !!s.nfc?.present,
        state: s => s.nfc?.enabled ? 'active' : 'inactive',
        toggle: s => s.setNfc(!s.nfc?.enabled),
    },
];

function colorStyle([c, a]) {
    return rgba(c.map(Math.round), a);
}

// interpolate two [rgb, alpha] colours
function mixColor([ca, aa], [cb, ab], t) {
    return [mix(ca, cb, t), lerp(aa, ab, t)];
}

// Position a Clutter.Text so its first line's cap height is centred on @capCenterY, text box start at @x (logical)
function placeCapCentered(text, x, capCenterY, sizePx) {
    const baseline = text.get_layout().get_baseline() / 1024 / text.get_resource_scale();
    text.set_position(x, capCenterY + CAP_HEIGHT * sizePx / 2 - baseline);
}

// --- tiles

const Tile = GObject.registerClass(
class Tile extends St.Button {
    // @kind: 'tablet', a tablet's wide tile; 'large', a phone's wide tile with a target; 'small', a phone's tile with
    // only its icon. The layout sets its width (setWidthPx).
    constructor(spec, state, onActivated, kind) {
        const w = kind === 'small' ? TILE_W : 2 * TILE_W + ROW_GAP;
        super({
            reactive: true,
            can_focus: true,
            button_mask: St.ButtonMask.PRIMARY,
            width: px(w),
            height: px(TILE_H),
        });
        this._spec = spec;
        this._state = state;
        this._w = w;
        this.wide = kind !== 'small';
        this._phone = kind !== 'tablet';
        this._land = false;             // a phone's turned sideways (setLand)
        this._radius = TILE_RADIUS;
        this._skinned = null;           // the Top shade's sculpted look on it (setSkin, qsskin.js)
        const label = _(this._phone ? spec.phoneLabel ?? spec.label : spec.label);
        this._secondaryText = (this._phone ? spec.phoneSecondary : null) ?? spec.secondary;
        this._secondaryChoices = this._phone && spec.phoneSecondary ? spec.phoneSecondaries : spec.secondaries;
        this.accessible_name = label;
        if (kind === 'tablet')
            this._palette = DUAL_TARGET.has(spec.id) ? TABLET_DUAL_COLORS : TABLET_TILE_COLORS;
        else
            this._palette = kind === 'large' ? PHONE_LARGE_COLORS : PHONE_SMALL_COLORS;

        this._content = new St.Widget({x_expand: true, y_expand: true});
        this.set_child(this._content);

        if (this._palette.active.target) {
            this._target = new St.Widget({width: px(TABLET_TARGET), height: px(TABLET_TARGET)});
            this._content.add_child(this._target);
        }
        this._icon = new VectorIcon(spec.icon(state), px(this.wide ? LARGE_ICON : ICON), Color.onSurface);
        this._content.add_child(this._icon);
        if (this.wide) {
            const ellipsize = Pango.EllipsizeMode.END;
            this._label = new Clutter.Text({font_name: fontName(TILE_LABEL_FONT), text: label, ellipsize});
            this._secondary = new Clutter.Text({font_name: fontName(TILE_SECONDARY_FONT), ellipsize});
            this._content.add_child(this._label);
            this._content.add_child(this._secondary);
        }

        // the press highlight
        this._highlight = new St.Widget({opacity: 0});
        this._content.add_child(this._highlight);
        this.connect('notify::pressed', () => {
            this._highlight.opacity = this.pressed ? 255 : 0;
        });

        // A two-target tile (a tablet's Wi-Fi, Bluetooth, Do Not Disturb, a phone's large tiles): its icon's square
        // toggles it, the rest of it opens its details, the setting's page, as a long press does
        this._onTarget = true;
        if (this._target && spec.panel) {
            this.connect('captured-event', (_a, event) => {
                const type = event.type();
                if (type === Clutter.EventType.TOUCH_BEGIN || type === Clutter.EventType.BUTTON_PRESS) {
                    const [ok, x] = this.transform_stage_point(...event.get_coords());
                    // a sculpted look's: its coin, at the track's start on, at its end off
                    this._onTarget = !ok || (this._skinned ? this._skinned.onTarget(x)
                        : x < px(2 * TABLET_TARGET_INSET + TABLET_TARGET));
                }
                return Clutter.EVENT_PROPAGATE;
            });
        }
        this.connect('clicked', () => {
            if (!this._onTarget) {
                openSettings(spec.panel);
                onActivated?.(this, true);
                return;
            }
            spec.toggle(state);
            onActivated?.(this);
        });
        if (spec.panel && Clutter.LongPressGesture) {
            const longPress = new Clutter.LongPressGesture({required_button: Clutter.BUTTON_PRIMARY});
            longPress.connect('recognize', () => {
                openSettings(spec.panel);
                onActivated?.(this, true);
            });
            this.add_action(longPress);
        }

        // the colours spring between inactive and active; the corner stays
        this._mode = spec.state(state);
        this._from = this._palette[this._mode];
        this._to = this._palette[this._mode];
        this._colorT = 1;
        state.connectObject('changed', () => this._sync(), this);
        this._heightPx = TILE_H;
        this._squish = 1;               // Material's first pull: the share of its height it has (setSquish)
        this._applyStyle();
        this._sync();
        // its colours are the palette's arrays: drawn again in the theme's as it changes
        themed(this, () => this._applyStyle(), false);
    }

    _sync() {
        const spec = this._spec, state = this._state;
        this._icon.name = spec.icon(state);
        if (this.wide)
            this._secondary.text = this._secondaryText?.(state) ?? '';

        const mode = spec.state(state);
        this.reactive = mode !== 'unavailable' || !!spec.panel;
        this._skinned?.sync(mode, this._icon.name);
        if (mode === this._mode) {
            this._layoutContent();
            return;
        }
        // restart the colour spring from where it is now
        const current = this._colors();
        this._from = current;
        this._to = this._palette[mode];
        this._mode = mode;
        this._colorT = 0;
        this._spring?.stop();
        const spring = new Spring({stiffness: 1500, dampingRatio: 1, value: 0, target: 1});
        this._spring = animateSpring(this, spring, v => {
            this._colorT = v;
            this._applyStyle();
        }, () => {
            this._spring = null;
        });
        this._applyStyle();
        this._layoutContent();
    }

    _colors() {
        const t = clamp(this._colorT, 0, 1), a = this._from, b = this._to;
        const colors = {bg: mixColor(a.bg, b.bg, t), fg: mixColor(a.fg, b.fg, t)};
        colors.glyph = mixColor(a.glyph ?? a.fg, b.glyph ?? b.fg, t);
        if (a.target)
            colors.target = mixColor(a.target, b.target, t);
        return colors;
    }

    // a sculpted look of the Top shade (qsskin.js) in place of its colours, or null for them again
    setSkin(skin) {
        if (skin === (this._skinned?.skin ?? null))
            return;
        this._skinned?.destroy();
        this._skinned = null;
        if (skin) {
            this._skinned = new TileSkin(this, skin, {content: this._content, icon: this._icon, label: this._label,
                secondary: this._secondary, target: this._target, highlight: this._highlight}, this._spec.id,
            {bothAvailable: !!this._spec.mayBeUnavailable,
                secondaries: () => this._secondaryChoices?.(this._state) ?? []});
            this._skinned.sync(this._mode, this._icon.name);
        } else if (this.wide) {
            this._label.font_name = fontName(TILE_LABEL_FONT);
            this._secondary.font_name = fontName(TILE_SECONDARY_FONT);
        }
        this._applyStyle();
        this._layoutContent();
    }

    _applyStyle() {
        if (this._skinned) {
            this._skinned.style();
            return;
        }
        const {bg, fg, glyph = fg, target} = this._colors();
        const r = px(this._radius).toFixed(2);
        this.style = `background-color: ${colorStyle(bg)}; border-radius: ${r}px;`;
        this._highlight.style = `background-color: ${rgba(Color.onSurface, 0.15)}; border-radius: ${r}px;`;
        if (this._target) {
            this._target.style = `background-color: ${colorStyle(target)}; ` +
                `border-radius: ${px(TABLET_TARGET_RADIUS).toFixed(2)}px;`;
        }
        this._icon.setColor(glyph[0], glyph[1]);
        if (this.wide) {
            this._label.color = cogl(fg[0], fg[1]);
            this._secondary.color = cogl(fg[0], fg[1]);
        }
    }

    // A phone turned sideways (QSPanel._setLand), or upright again (@land false). A large tile shows its spec's
    // landLabel and landSecondary where it has them, its label on two lines when there is no second one; a small one
    // is a toggle in the toggles card, @size square (screen px), its corners a third of that as a tile's are, in the
    // toggles' colours.
    setLand(land, size = TILE_H) {
        this.setSquish(1);
        if (land === this._land && (this.wide || !land || size === this._heightPx))
            return;
        this._land = land;
        const spec = this._spec;
        if (this.wide) {
            const label = _(land ? spec.landLabel ?? spec.phoneLabel ?? spec.label : spec.phoneLabel ?? spec.label);
            this._label.text = label;
            this.accessible_name = label;
            this._secondaryText = (land ? spec.landSecondary : null) ?? spec.phoneSecondary ?? spec.secondary;
            this._secondaryChoices = land && spec.landSecondary ? spec.landSecondaries
                : spec.phoneSecondary ? spec.phoneSecondaries : spec.secondaries;
            this._sync();
            return;
        }
        this._palette = land ? PHONE_TOGGLE_COLORS : PHONE_SMALL_COLORS;
        this._spring?.stop();
        this._spring = null;
        this._from = this._to = this._palette[this._mode];
        this._colorT = 1;
        this._heightPx = land ? size : TILE_H;
        this._radius = land ? size / 3 : TILE_RADIUS;
        this.height = px(this._heightPx);
        this._applyStyle();
        this._layoutContent();
    }

    // Material's first pull (shadematerial.js, SquishTile): the tile @k of its height, and its icon's target too, the
    // icon and the labels their size, centred and cut to it
    setSquish(k) {
        if (Math.abs(k - this._squish) < 0.0005)
            return;
        this._squish = k;
        this._applySquish();
    }

    _applySquish() {
        const k = this._squish;
        const {height, offset} = squished(this._heightPx, k);
        this.height = px(height);
        if (k < 1) {
            this._content.translation_y = px(offset);
            this._content.set_clip(0, px(-offset), px(this._w), px(height));
        } else {
            this._content.translation_y = 0;
            this._content.remove_clip();
        }
        this._placeTarget();
    }

    _placeTarget() {
        if (!this._target)
            return;
        const h = TABLET_TARGET * this._squish;
        this._target.set_size(px(TABLET_TARGET), px(h));
        this._target.set_position(px(TABLET_TARGET_INSET), px(this._heightPx / 2 - h / 2));
    }

    // the tile's width (screen px), from the layout
    setWidthPx(w) {
        if (Math.abs(w - this._w) < 0.01)
            return;
        this._w = w;
        this.width = px(w);
        this._layoutContent();
        if (this._squish < 1)
            this._applySquish();
    }

    _layoutContent() {
        const h = this._heightPx;
        const w = this._w;
        this._highlight.set_size(px(w), px(h));
        const cy = h / 2;
        if (!this.wide) {
            this._icon.set_position(px((w - ICON) / 2), px(cy - ICON / 2));
            this._skinned?.layout(w, h);
            return;
        }
        this._icon.set_position(px(LARGE_ICON_CX - LARGE_ICON / 2), px(cy - LARGE_ICON / 2));
        this._placeTarget();
        const textW = px(Math.max(w - LARGE_TEXT_X - TABLET_TEXT_END, 0));
        this._label.width = textW;
        this._secondary.width = textW;
        // sideways a label alone may take two lines (Do Not Disturb in a quarter of the column)
        const wrap = this._land && !this._secondary.text;
        // a sculpted look's labels: their own room, the label smaller to fit it (qsskin.js)
        const textX = this._skinned?.fit(w, wrap) ?? LARGE_TEXT_X;
        const labelSize = (this._skinned?.labelSp ?? 14) * 3, secondarySize = 12 * 3;
        this._label.line_wrap = wrap;
        this._label.line_wrap_mode = Pango.WrapMode.WORD_CHAR;
        this._label.ellipsize = wrap ? Pango.EllipsizeMode.NONE : Pango.EllipsizeMode.END;
        let wrapped = 0;
        if (wrap) {
            const [, oneLine] = this._label.get_preferred_height(-1);
            const [, h2] = this._label.get_preferred_height(this._label.width);
            if (h2 > 1.5 * oneLine)
                wrapped = h2;
        }
        if (this._secondary.text) {
            // the label and the secondary line, centred together
            placeCapCentered(this._label, px(textX), px(cy - 24), px(labelSize));
            placeCapCentered(this._secondary, px(textX), px(cy + 30), px(secondarySize));
        } else if (wrapped) {
            this._label.set_position(px(textX), px(cy) - wrapped / 2);
        } else {
            placeCapCentered(this._label, px(textX), px(cy), px(labelSize));
        }
        this._secondary.visible = !!this._secondary.text;
        this._skinned?.layout(w, h);
    }

    destroy() {
        this._spring?.stop();
        this._skinned?.destroy();
        this._skinned = null;
        super.destroy();
    }
});

// --- the brightness and volume rows

// A row of the shade's quick settings: a track whose thumb sets a level, the level's icon on the track, and a round
// button at the row's end that turns into a rounded square while its option is on. Brightness's button is adaptive
// brightness (a LineageOS addition); volume's, below it, mutes the speaker. @spec:
//   get(): the level, 0..1, or null while there is none; set(v): sets it from the thumb
//   icon(v): the track's icon at level v
//   button: {name, icons: [off, on], on(): whether the option is on, toggle()}; name may be a function, and icon() a
//     button's icon when it has more than two (the sound mode's)
//   dragging(d): the thumb taken (true) and let go (false), if the shade does something about it
// sync() takes up the level and the option when they change.
const LevelSlider = GObject.registerClass(
class LevelSlider extends St.Widget {
    constructor(spec) {
        super({width: px(SCREEN_W), height: px(THUMB_H), reactive: false});
        this._spec = spec;
        // the track's ends and the auto button's size, screen px of the row; a tablet's layout moves them
        this._x0 = SLIDER_X;
        this._x1 = SLIDER_END;
        this._end = AUTO_X + AUTO_SIZE;
        this._autoSize = AUTO_SIZE;
        this._autoOff = SurfaceEffect[1];
        this.skinStyle = 0;             // its slab's decoration in a sculpted look (1 a sun's, 2 a sound's)
        this._skinned = null;

        this._track = new Canvas({
            x: px(SLIDER_X), y: 0, width: px(SLIDER_END - SLIDER_X), height: px(THUMB_H), reactive: true,
        });
        this._track.draw = cr => this._paintTrack(cr);
        this.add_child(this._track);

        this._value = spec.get() ?? 0.5;
        this._dragging = false;

        // press or drag anywhere on the track: with no threshold it takes the touch at once, so the shade's own
        // gestures give way (the Compose slider jumps to the press too)
        const pan = new Clutter.PanGesture({begin_threshold: 0, max_n_points: 1});
        pan.connect('recognize', g => this._dragTo(g));
        pan.connect('pan-update', g => this._dragTo(g));
        pan.connect('end', () => this._endDrag());
        pan.connect('cancel', () => this._endDrag());
        this._track.add_action(pan);

        // the button: a rounded square, in the primary colour when on
        this._auto = new St.Button({
            x: px(AUTO_X), y: px((THUMB_H - AUTO_SIZE) / 2), width: px(AUTO_SIZE), height: px(AUTO_SIZE),
            reactive: true, can_focus: true,
        });
        this._autoIcon = new VectorIcon(spec.button.icons[0], px(72), Color.onSurface);
        this._auto.set_child(this._autoIcon);
        this._auto.connect('clicked', () => this._spec.button.toggle());
        this.add_child(this._auto);
        this._autoOn = !!spec.button.on();
        this._autoT = this._autoOn ? 1 : 0;
        this._styleAuto();
        themed(this, () => this._styleAuto(), false);

        // the track icon cross-fades between the two segments (appear 100 ms after 33, disappear 50 ms)
        this._iconOnActive = false;
        this._activeIconAlpha = 0;
        this._inactiveIconAlpha = 1;
    }

    get dragging() {
        return this._dragging;
    }

    // a sculpted look of the Top shade (qsskin.js) in place of its colours, or null for them again
    setSkin(skin) {
        if (skin === (this._skinned?.skin ?? null))
            return;
        this._skinned?.destroy();
        this._skinned = skin ? new SliderSkin(this, skin, {track: this._track, auto: this._auto,
            autoIcon: this._autoIcon}, this.skinStyle, THUMB_H) : null;
        if (this._skinned) {
            // every icon its level can show (the spec's at a twentieth's steps), baked ahead
            this._skinned.setTrackIcons([...new Set(Array.from({length: 21}, (_, i) => this._spec.icon(i / 20)))]);
            this._skinned.setTrackIcon(this._spec.icon(this._value));
            this._skinned.setSpan(this._x0, this._x1, this._end, this._autoSize);
            this._skinned.setValue(this._value);
        }
        this._styleAuto();
        this._repaint();
    }

    _repaint() {
        if (!this._skinned)
            this._track.queue_repaint();
    }

    // the button at the row's end, another one (a phone's sideways rows: Dark theme for adaptive brightness)
    setButton(button) {
        if (button === this._spec.button)
            return;
        this._spec.button = button;
        this._autoSpring?.stop();
        this._autoSpring = null;
        this._autoOn = !!button.on();
        this._autoT = this._autoOn ? 1 : 0;
        this._styleAuto();
        this._skinned?.setTrackIcon(this._spec.icon(this._value));
    }

    // a tablet's row: the track from @x0 to @x1, then the auto button of @autoSize at the row's end @end, the parts
    // that are off in the colour of an off tile (screen px)
    setSpan(x0, x1, end, autoSize, offColor) {
        this._x0 = x0;
        this._x1 = x1;
        this._end = end;
        this._autoSize = autoSize;
        this._autoOff = offColor;
        this.set_size(px(end), px(THUMB_H));
        this._track.set_position(px(x0), 0);
        this._track.set_size(px(x1 - x0), px(THUMB_H));
        this._auto.set_position(px(end - autoSize), px((THUMB_H - autoSize) / 2));
        this._auto.set_size(px(autoSize), px(autoSize));
        this._auto.visible = autoSize > 0;
        this._styleAuto();
        this._skinned?.setSpan(x0, x1, end, autoSize);
        this._repaint();
    }

    sync() {
        if (!this._dragging) {
            const v = this._spec.get();
            if (v !== null && Math.abs(v - this._value) > 1e-4) {
                this._value = v;
                this._skinned?.setValue(v, this.mapped);
                this._skinned?.setTrackIcon(this._spec.icon(v));
                this._repaint();
            }
        }
        const on = !!this._spec.button.on();
        if (on !== this._autoOn) {
            this._autoOn = on;
            this._autoSpring?.stop();
            const from = this._autoT;
            const spring = new Spring({stiffness: 1500, dampingRatio: 1, value: from, target: this._autoOn ? 1 : 0});
            this._autoSpring = animateSpring(this, spring, v => {
                this._autoT = v;
                this._styleAuto();
            }, () => {
                this._autoSpring = null;
            });
        } else if (!this._autoSpring) {
            // the same on or off in another mode (the sound mode's Mute and Vibrate)
            this._styleAuto();
        }
    }

    _styleAuto() {
        if (this._skinned) {
            const button = this._spec.button;
            this._skinned.setButton(this._autoOn, button.icon?.() ?? button.icons[this._autoOn ? 1 : 0]);
            this._auto.accessible_name = typeof button.name === 'function' ? button.name() : button.name;
            return;
        }
        const t = clamp(this._autoT, 0, 1);
        const bg = mixColor(this._autoOff, [Color.primary, 1], t);
        const fg = mix(Color.onSurface, Color.onPrimary, t);
        this._auto.style = `background-color: ${colorStyle(bg)}; border-radius: ${px(TRACK_RADIUS).toFixed(2)}px;`;
        this._autoIcon.setColor(fg);
        const button = this._spec.button;
        this._autoIcon.name = button.icon?.() ?? button.icons[this._autoOn ? 1 : 0];
        this._auto.accessible_name = typeof button.name === 'function' ? button.name() : button.name;
    }

    _dragTo(gesture) {
        const point = gesture.get_point_coords(0);      // in the track's own coordinates
        const w = this._x1 - this._x0;
        // the level under the finger: a sculpted look's knob follows it along its slot
        const [a, b] = this._skinned?.slot(w) ?? [THUMB_W / 2, w - THUMB_W / 2];
        const v = clamp((point.x * SCALE - a) / (b - a));
        const first = !this._dragging;
        if (first) {
            this._dragging = true;
            this._spec.dragging?.(true);
            this._skinned?.setDragging(true);
        }
        this._value = v;
        this._spec.set(v);
        // the knob glides to where the finger came down, then follows it
        this._skinned?.setValue(v, first);
        this._repaint();
    }

    _endDrag() {
        if (!this._dragging)
            return;
        this._dragging = false;
        this._spec.dragging?.(false);
        this._skinned?.setDragging(false);
        this._skinned?.setTrackIcon(this._spec.icon(this._value));
        // what the level settled on, if it is not where the finger left it (the volume's steps)
        this.sync();
    }

    _setIconSide(onActive) {
        if (onActive === this._iconOnActive)
            return;
        this._iconOnActive = onActive;
        this._iconAnim?.stop();
        const a0 = this._activeIconAlpha, i0 = this._inactiveIconAlpha;
        // appear: 100 ms after 33 ms; disappear: 50 ms
        this._iconAnim = animate(this, {
            from: 0, to: 1, duration: 133, interpolator: x => x,
            onUpdate: (v, f, t) => {
                const ms = t * 133;
                const appear = clamp((ms - 33) / 100), disappear = clamp(ms / 50);
                this._activeIconAlpha = onActive ? lerp(a0, 1, appear) : lerp(a0, 0, disappear);
                this._inactiveIconAlpha = onActive ? lerp(i0, 0, disappear) : lerp(i0, 1, appear);
                this._track.queue_repaint();
            },
            onDone: () => {
                this._iconAnim = null;
            },
        });
    }

    _paintTrack(cr) {
        if (this._skinned)
            return;
        screenPixels(cr);
        const w = this._x1 - this._x0;
        const c = THUMB_W / 2 + this._value * (w - THUMB_W);
        const top = (THUMB_H - TRACK_H) / 2;
        const activeEnd = c - THUMB_W / 2 - THUMB_GAP;
        const inactiveStart = c + THUMB_W / 2 + THUMB_GAP;

        const segment = (x0, x1, r0, r1, color, alpha) => {
            if (x1 - x0 <= 0)
                return;
            const h = TRACK_H;
            const left = Math.min(r0, (x1 - x0) / 2), right = Math.min(r1, (x1 - x0) / 2);
            cr.newPath();
            cr.arc(x0 + left, top + left, left, Math.PI, 1.5 * Math.PI);
            cr.arc(x1 - right, top + right, right, 1.5 * Math.PI, 2 * Math.PI);
            cr.arc(x1 - right, top + h - right, right, 0, 0.5 * Math.PI);
            cr.arc(x0 + left, top + h - left, left, 0.5 * Math.PI, Math.PI);
            cr.closePath();
            setSource(cr, color, alpha);
            cr.fill();
        };
        segment(0, activeEnd, TRACK_RADIUS, TRACK_INNER_RADIUS, Color.primary, 1);
        segment(inactiveStart, w, TRACK_INNER_RADIUS, TRACK_RADIUS, ...this._autoOff);

        // the thumb: a narrow upright bar
        cr.newPath();
        const tr = THUMB_W / 2;
        cr.arc(c, tr, tr, Math.PI, 2 * Math.PI);
        cr.arc(c, THUMB_H - tr, tr, 0, Math.PI);
        cr.closePath();
        setSource(cr, Color.primary);
        cr.fill();

        // the icon at the end of the inactive segment while it fits there, else at the end of the active one
        const icon = this._spec.icon(this._value);
        const fitsInactive = TRACK_ICON < w - inactiveStart - 2 * TRACK_ICON_PAD;
        const fitsActive = TRACK_ICON < activeEnd - 2 * TRACK_ICON_PAD;
        if (fitsInactive)
            this._setIconSide(false);
        else if (fitsActive)
            this._setIconSide(true);
        const iy = top + (TRACK_H - TRACK_ICON) / 2;
        if (fitsInactive || this._inactiveIconAlpha > 0) {
            paintIcon(cr, icon, w - TRACK_ICON_PAD - TRACK_ICON, iy, TRACK_ICON, Color.onSurface,
                this._inactiveIconAlpha);
        }
        if (fitsActive && this._activeIconAlpha > 0) {
            paintIcon(cr, icon, activeEnd - TRACK_ICON_PAD - TRACK_ICON, iy, TRACK_ICON, Color.onPrimary,
                this._activeIconAlpha);
        }
    }

    destroy() {
        this._autoSpring?.stop();
        this._iconAnim?.stop();
        this._skinned?.destroy();
        this._skinned = null;
        super.destroy();
    }
});

// brightness: the backlight through SystemState; dragging it fades the shade around it (the brightness mirror). Its
// button is adaptive brightness, or on a phone turned sideways Dark theme (slider.landButton)
function brightnessSlider(state, shade) {
    const auto = {
        name: _('Adaptive brightness'),
        icons: ['ic_qs_brightness_auto_off', 'ic_qs_brightness_auto_on'],
        on: () => state.autoBrightness,
        toggle: () => {
            state.autoBrightness = !state.autoBrightness;
        },
    };
    const slider = new LevelSlider({
        get: () => state.brightness,
        set: v => {
            state.brightness = v;
        },
        icon: v => v <= 0.2 ? 'ic_brightness_low' : v >= 0.8 ? 'ic_brightness_full' : 'ic_brightness_medium',
        button: auto,
        dragging: d => shade.setBrightnessDragging?.(d),
    });
    slider.button = auto;
    slider.skinStyle = 1;
    slider.landButton = {
        name: _('Dark theme'),
        icons: ['qs_light_dark_theme_icon_off', 'qs_light_dark_theme_icon_on'],
        on: () => state.darkMode,
        toggle: () => {
            state.darkMode = !state.darkMode;
        },
    };
    state.connectObject('changed', () => slider.sync(), slider);
    return slider;
}

// The sound mode, feedbackd's profile, as a level row's button: on in Ring (the sound on), off in Vibrate and Mute,
// with the ringer's icon of each; a tap goes Ring, Vibrate, Mute and round again, as Android's ringer button does.
// Without feedbackd's schema it stays at Ring.
const NEXT_RINGER = {full: 'quiet', quiet: 'silent', silent: 'full'};

function soundModeButton(slider) {
    const source = Gio.SettingsSchemaSource.get_default();
    const feedback = source?.lookup(FEEDBACKD_SCHEMA, true) ? new Gio.Settings({schema_id: FEEDBACKD_SCHEMA}) : null;
    const mode = () => RINGER_MODES.find(m => m.profile === feedback?.get_string('profile')) ?? RINGER_MODES[0];
    feedback?.connectObject('changed::profile', () => slider.sync(), slider);
    return {
        name: () => mode().name(),
        icons: [RINGER_MODES[1].icon, RINGER_MODES[0].icon],
        icon: () => mode().icon,
        on: () => mode() === RINGER_MODES[0],
        toggle: () => feedback?.set_string('profile', NEXT_RINGER[mode().profile] ?? 'full'),
    };
}

// volume: the default output's, as the volume keys set it (volume.js); the button mutes it, and a level above none
// unmutes it again. Below a tablet's brightness row, its look (owner, 11-21); a phone's upright quick settings have
// none. A phone's turned sideways has it under the brightness row with the sound mode's button (@soundMode).
function volumeSlider(soundMode = false) {
    const control = Volume.getMixerControl();
    // "Louder than 100%" (Settings > Sound): the slider's top is PulseAudio's amplified maximum, as in volume.js
    const sound = new Gio.Settings({schema_id: 'org.gnome.desktop.sound'});
    const max = () => sound.get_boolean('allow-volume-above-100-percent')
        ? control.get_vol_max_amplified() : control.get_vol_max_norm();
    let stream = null;
    const slider = new LevelSlider({
        get: () => {
            if (!stream)
                return null;
            return stream.is_muted ? 0 : clamp(stream.volume / max());
        },
        set: v => {
            if (!stream)
                return;
            if (v > 0 && stream.is_muted)
                stream.change_is_muted(false);
            stream.volume = Math.round(max() * v);
            stream.push_volume();
        },
        icon: v => v <= 0 ? 'ic_volume_media_mute' : 'ic_volume_media',
        button: {
            name: pgettext('media volume', 'Mute'),
            icons: ['ic_volume_media', 'ic_volume_media_mute'],
            on: () => !!stream?.is_muted,
            toggle: () => stream?.change_is_muted(!stream.is_muted),
        },
    });
    const syncStream = () => {
        const s = control.get_state() === Gvc.MixerControlState.READY ? control.get_default_sink() : null;
        if (s !== stream) {
            stream?.disconnectObject(slider);
            stream = s;
            stream?.connectObject('notify::volume', () => slider.sync(), 'notify::is-muted', () => slider.sync(),
                slider);
        }
        slider.sync();
    };
    slider.skinStyle = 2;
    control.connectObject('default-sink-changed', syncStream, 'state-changed', syncStream, slider);
    sound.connectObject('changed::allow-volume-above-100-percent', () => slider.sync(), slider);
    slider.connect('destroy', () => stream?.disconnectObject(slider));
    if (soundMode)
        slider.setButton(soundModeButton(slider));
    syncStream();
    return slider;
}

// --- footer: settings and power, and on a tablet the active apps' pill

const PILL_FONT = font(14, 500);
const PILL_ICON = 60;                   // the info glyph and the chevron
const PILL_ICON_X = 73.5;               // the info glyph's centre from the pill's start
const PILL_TEXT_X = 138;
const PILL_CHEVRON_END = 73.5;          // the chevron's centre from the pill's end
const PILL_GAP = 24;                    // the pill's end before the settings button

// "N apps are active", where Android counts the apps with a foreground service: here the apps running with no window
// of theirs open, an app's own name on the session bus with no window (the Phone and Messaging apps' daemons, a
// player playing on) and the apps the desktop portal's background monitor reports. None, no pill. A tap opens the apps'
// settings.
const ActiveAppsPill = GObject.registerClass(
class ActiveAppsPill extends St.Button {
    constructor(onTap) {
        super({reactive: true, can_focus: true, visible: false, height: px(FOOTER_BUTTON)});
        this._box = new St.Widget({x_expand: true, y_expand: true});
        this.set_child(this._box);
        this._info = new VectorIcon('ic_qs_footer_info', px(PILL_ICON), Color.onSurface);
        this._text = new Clutter.Text({font_name: fontName(PILL_FONT), ellipsize: Pango.EllipsizeMode.END});
        themed(this, () => {
            if (this._skinned)
                return;
            this.style = `background-color: ${colorStyle(TABLET_TILE)}; border-radius: ${px(FOOTER_BUTTON / 2)}px;`;
            this._text.color = cogl(Color.onSurface);
        });
        this._chevron = new VectorIcon('ic_chevron_end', px(PILL_ICON), Color.onSurface);
        for (const child of [this._info, this._text, this._chevron])
            this._box.add_child(child);
        this._skinned = null;
        this.connect('clicked', () => onTap());
        this.count = 0;
        this._names = [];               // the well-known names on the session bus
        this._portalIds = [];
        this._proxy = null;
        const bus = Gio.DBus.session;
        this._busSub = bus.signal_subscribe('org.freedesktop.DBus', 'org.freedesktop.DBus', 'NameOwnerChanged',
            '/org/freedesktop/DBus', null, Gio.DBusSignalFlags.NONE, (_c, _s, _p, _i, _n, params) => {
                if (!params.get_child_value(0).get_string()[0].startsWith(':'))
                    this._listLater();
            });
        Shell.AppSystem.get_default().connectObject('app-state-changed', () => this._count(), this);
        this._listLater();
        Gio.DBusProxy.new_for_bus(Gio.BusType.SESSION, Gio.DBusProxyFlags.DO_NOT_AUTO_START, null,
            'org.freedesktop.background.Monitor', '/org/freedesktop/background/monitor',
            'org.freedesktop.background.Monitor', null, (_o, res) => {
                try {
                    this._proxy = Gio.DBusProxy.new_for_bus_finish(res);
                } catch {
                    return;
                }
                if (this._destroyed) {
                    this._proxy = null;
                    return;
                }
                this._proxy.connectObject('g-properties-changed', () => this._read(), this);
                this._read();
            });
        this.connect('destroy', () => {
            this._destroyed = true;
            this._proxy?.disconnectObject(this);
            this._proxy = null;
            Gio.DBus.session.signal_unsubscribe(this._busSub);
            Shell.AppSystem.get_default().disconnectObject(this);
            if (this._listId)
                GLib.source_remove(this._listId);
            this._listId = 0;
        });
    }

    // names come and go in bursts: the list once they settle
    _listLater() {
        if (this._listId)
            return;
        this._listId = GLib.timeout_add(GLib.PRIORITY_DEFAULT_IDLE, 500, () => {
            this._listId = 0;
            Gio.DBus.session.call('org.freedesktop.DBus', '/org/freedesktop/DBus', 'org.freedesktop.DBus',
                'ListNames', null, new GLib.VariantType('(as)'), Gio.DBusCallFlags.NONE, -1, null, (bus, res) => {
                    try {
                        [this._names] = bus.call_finish(res).deepUnpack();
                    } catch {
                        return;
                    }
                    if (!this._destroyed)
                        this._count();
                });
            return GLib.SOURCE_REMOVE;
        });
    }

    _read() {
        const apps = this._proxy?.get_cached_property('BackgroundApps')?.deepUnpack() ?? [];
        this._portalIds = apps.map(app => app.app_id?.deepUnpack?.() ?? app.app_id).filter(id => id);
        this._count();
    }

    _count() {
        const appSystem = Shell.AppSystem.get_default();
        const ids = new Set();
        for (const name of this._names) {
            if (name.startsWith(':') || name.startsWith('vibeos.Shell') || name.startsWith('vibeos.Launcher'))
                continue;
            const app = appSystem.lookup_app(`${name}.desktop`);
            // its windows by its id: after a language change a running app's are another Shell.App's than the one
            // lookup_app gives, which has none (appwindows.js)
            if (app && !appSystem.get_running().some(a => a.get_id() === app.get_id() && a.get_n_windows() > 0))
                ids.add(app.get_id());
        }
        for (const id of this._portalIds)
            ids.add(id.endsWith('.desktop') ? id : `${id}.desktop`);
        if (ids.size !== this.count)
            this.setCount(ids.size);
    }

    // a sculpted look of the Top shade (qsskin.js), or null for the theme's colours
    setSkin(skin) {
        if (skin === (this._skinned?.skin ?? null))
            return;
        this._skinned?.destroy();
        this._skinned = skin ? new PillSkin(this._box, skin, {texts: [this._text], icons: [this._info, this._chevron],
            button: this}) : null;
        if (!skin) {
            this.style = `background-color: ${colorStyle(TABLET_TILE)}; border-radius: ${px(FOOTER_BUTTON / 2)}px;`;
            this._text.color = cogl(Color.onSurface);
            this._info.setColor(Color.onSurface);
            this._chevron.setColor(Color.onSurface);
        } else {
            this.style = null;
        }
        this.setWidthPx(this._w ?? 0);
    }

    setCount(n) {
        this.count = n;
        // the footer of quick settings: how many apps are running with no window (Android counts the apps with a
        // foreground service)
        this._text.text = ngettext('%d app is active', '%d apps are active', n).replace('%d', String(n));
        this.visible = n > 0;
        this.setWidthPx(this._w ?? 0);
    }

    // its width (screen px), from the column's start to the settings button
    setWidthPx(w) {
        this._w = w;
        this.width = px(w);
        const cy = FOOTER_BUTTON / 2;
        this._info.set_position(px(PILL_ICON_X - PILL_ICON / 2), px(cy - PILL_ICON / 2));
        this._chevron.set_position(px(w - PILL_CHEVRON_END - PILL_ICON / 2), px(cy - PILL_ICON / 2));
        this._text.width = px(Math.max(0, w - PILL_TEXT_X - PILL_CHEVRON_END - PILL_ICON / 2 - 24));
        placeCapCentered(this._text, px(PILL_TEXT_X), px(cy), px(14 * 3));
        this._skinned?.place(0, 0, w, FOOTER_BUTTON);
    }
});

const FooterButton = GObject.registerClass(
class FooterButton extends St.Button {
    constructor(icon, bg, fg, x, name) {
        super({
            x: px(x), y: 0, width: px(FOOTER_BUTTON), height: px(FOOTER_BUTTON),
            reactive: true, can_focus: true, accessible_name: name,
        });
        this.set_child(new VectorIcon(icon, px(FOOTER_ICON), fg));
        this._iconName = icon;
        this._skinned = null;
        this._bg = bg;
        themed(this, () => this.setFill(this._bg));
    }

    // a sculpted look of the Top shade (qsskin.js): its icon alone, raised; null: its fill again
    setSkin(skin) {
        if (skin === (this._skinned?.skin ?? null))
            return;
        this._skinned?.destroy();
        this._skinned = skin ? new ButtonSkin(this, skin, FOOTER_BUTTON, this._iconName) : null;
        this.setFill(this._bg);
    }

    // its fill, [rgb, alpha] (a tablet's settings button is a tile's)
    setFill(bg) {
        this._bg = bg;
        if (this._skinned) {
            this.style = null;
            return;
        }
        this.style = `background-color: ${colorStyle(bg)}; border-radius: ${px(FOOTER_BUTTON / 2)}px;`;
    }
});

// --- header

const ShadeHeader = GObject.registerClass(
class ShadeHeader extends St.Widget {
    constructor(state) {
        super({width: px(SCREEN_W), height: px(TABLET_HEADER_H)});
        this._state = state;

        this._clock = new Clutter.Text({font_name: fontName(CLOCK_FONT), color: cogl(Color.white)});
        this._bigClock = new Clutter.Text({font_name: fontName(CLOCK_BIG_FONT), color: cogl(Color.white),
            visible: false});
        this._date = new Clutter.Text({font_name: fontName(DATE_FONT), color: cogl(Color.white)});
        this._carrier = new Clutter.Text({font_name: fontName(CARRIER_FONT), color: cogl(Color.white), opacity: 0});
        // the icons are the status bar's, on a canvas of its size: a drawing area of a fractional size stretches its
        // whole-pixel texture over it, and two sizes would draw the same icons a fraction apart
        this._icons = new SystemIcons(state, {height: BAR_HEIGHT, span: SYSTEM_SPAN});
        this._tabletHeader = null;
        this._phoneHeader = null;
        this._barLine = null;
        this._miuiAlpha = 1;
        // HyperOS's control center: the weather at the left over the date, as the carrier is over the icons
        this._weather = new Clutter.Text({font_name: fontName(CARRIER_FONT), color: cogl(Color.white), visible: false});
        this._weatherIcon = new St.Icon({icon_name: 'weather-clear-symbolic', icon_size: 1, visible: false,
            style: `color: ${rgba(Color.white, 1)};`});
        this._weatherOn = false;
        for (const child of [this._weather, this._weatherIcon])
            this.add_child(child);
        for (const child of [this._icons, this._clock, this._bigClock, this._date, this._carrier])
            this.add_child(child);

        this._wallClock = new GnomeDesktop.WallClock({time_only: true});
        this._wallClock.connectObject('notify::clock', () => this._syncTime(), this);
        state.connectObject('changed', () => this._syncCarrier(), this);
        this._q = 0;
        this._syncTime();
        this._syncCarrier();
    }

    _syncTime() {
        const now = GLib.DateTime.new_now_local();
        // the clocks are the status bar's (setBarLine) once there is one
        if (!this._barLine) {
            const time = now.format('%H:%M');
            this._clock.text = time;
            this._bigClock.text = time;
        }
        this._date.text = formatDate(now, DATE_SHORT);
        this._clockInk = inkBox(this._clock);
        this._bigInk = inkBox(this._bigClock);
        this._dateInk = inkBox(this._date);
        this.setProgress(this._q);
    }

    _syncCarrier() {
        const {mobile} = this._state;
        const text = mobile.present ? mobile.operator || '' : _('No SIM');
        if (this._carrier.text !== text) {
            this._carrier.text = text;
            this._carrierInk = inkBox(this._carrier);
            this.setProgress(this._q);
        }
    }

    // A tablet's header row spans the screen (@header: width, screen px). Its clock and icons are the status bar's
    // (setBarLine), and the date follows the clock
    setTablet(header) {
        this._tabletHeader = header;
        this._phoneHeader = null;
        this.set_size(px(header.width), px(TABLET_HEADER_H));
        this.opacity = 255;
        this._icons.set_translation(0, 0, 0);
        this.setProgress(this._q);
    }

    // A phone's (@header: shadelayout.js): the status bar's clock and icons with the date past the clock on the first
    // pull, and with all the quick settings a big clock with the date under it and the carrier over the icons at the
    // right
    setPhone(header) {
        this._phoneHeader = header;
        this._tabletHeader = null;
        this.set_size(px(header.width), px(PHONE_HEADER_H));
        this.setProgress(this._q);
    }

    // The clock and the icons are drawn where the status bar has its own, in its clock's text and font, so a tablet's
    // stay in place all the while the shade opens over the bar and closes, and a phone's are where the bar's were
    // (@line: StatusBar.contentLine)
    setBarLine(line) {
        this._barLine = line;
        this._clock.font_name = line.clockFont;
        this._clock.text = line.clockText;
        this._clockInk = inkBox(this._clock);
        if (this._bigClock.text !== line.clockText) {
            this._bigClock.text = line.clockText;
            this._bigInk = inkBox(this._bigClock);
        }
        if (this._icons.end !== line.systemEnd)
            this._icons.setEnd(line.systemEnd);
        this._icons.setStart(line.systemStart ?? -Infinity);
        this._icons.setCenterY(line.centerY);
        this.setProgress(this._q);
    }

    // the date fades in and out with the shade's content; the clock and the icons are there all the while
    setDateAlpha(alpha) {
        this._date.opacity = Math.round(255 * alpha);
    }

    _layoutTablet() {
        const line = this._barLine;
        this._bigClock.visible = false;
        this._carrier.visible = false;
        this._clock.visible = !!line;
        this._icons.visible = !!line;
        this._date.visible = !!line;
        if (!line)
            return;
        // the clock's ink where the status bar's is
        const ink = this._clockInk;
        const top = px(line.clockInkTop);
        this._clock.set_position(px(line.clockInkX) - ink.x, top - ink.y);
        // the date on the clock's baseline, past its end
        const baseline = top + ink.height;
        const dateBaseline = this._date.get_layout().get_baseline() / 1024 / this._date.get_resource_scale();
        this._date.set_position(px(line.clockInkX + TABLET_DATE_GAP) + ink.width - this._dateInk.x,
            baseline - dateBaseline);
        this._icons.set_position(this._icons.x, 0);
        this._icons.opacity = 255;
    }

    // A phone's over the QS expansion q: the big clock grows out of the bar's clock's digits and moves to its place;
    // the date and the icons fade out by 14 %, moving a tenth of their way, and back in from 58 % at their places; the
    // carrier fades in from 58 %. Logical px.
    // HyperOS's control center (header.miui, shadelayout.js): no clock, the date at the left of its line, the carrier
    // over the icons at the right, all at one alpha
    setMiuiAlpha(alpha) {
        if (alpha === this._miuiAlpha)
            return;
        if (alpha > 0 && this._miuiAlpha <= 0)
            this._readWeather();
        this._miuiAlpha = alpha;
        this.setProgress(this._q);
    }

    // The place and the weather the Weather app (and the home screen's widget) last kept, ~/.cache/vibeos-launcher:
    // read, never asked of the network. Nothing shows for a forecast more than a day old, or none.
    _readWeather() {
        this._weatherOn = false;
        try {
            const dir = GLib.build_filenamev([GLib.get_user_cache_dir(), 'vibeos-launcher']);
            const read = name => JSON.parse(new TextDecoder().decode(
                GLib.file_get_contents(GLib.build_filenamev([dir, name]))[1]));
            const place = read('weather.json').place ?? '';
            const forecast = read('forecast.json');
            const current = forecast.current;
            const when = GLib.DateTime.new_from_iso8601(`${current.time}:00`, GLib.TimeZone.new_local());
            if (!current || typeof current.temperature_2m !== 'number' ||
                (when && GLib.DateTime.new_now_local().difference(when) > 24 * 3600 * 1e6))
                throw new Error('no current weather');
            const sky = weatherSky(current.weather_code, current.is_day !== 0);
            const celsius = current.temperature_2m;
            const schema = Gio.SettingsSchemaSource.get_default()?.lookup('vibeos.Weather', true);
            const unit = schema ? new Gio.Settings({settings_schema: schema}).get_string('temperature-unit') : 'automatic';
            const fahrenheit = unit === 'fahrenheit' || (unit !== 'celsius' && regionUsesFahrenheit());
            const degrees = Math.round(fahrenheit ? celsius * 9 / 5 + 32 : celsius);
            this._weather.text = `${place}   ${degrees}°`.trim();
            this._weatherIconName = sky;
            this._weatherOn = true;
        } catch (e) {
            // no place or no forecast kept yet: no line
        }
    }

    _layoutMiui() {
        const line = this._barLine, header = this._phoneHeader;
        for (const child of [this._date, this._icons, this._carrier])
            child.visible = !!line;
        this._clock.visible = this._bigClock.visible = false;
        if (!line)
            return;
        const alpha = Math.round(255 * clamp(this._miuiAlpha));
        this._layoutWeather(header, alpha);
        this._date.set_position(px(header.dateX) - this._dateInk.x, px(header.dateInkTop) - this._dateInk.y);
        this._date.opacity = alpha;
        this._icons.set_position(this._icons.x, 0);
        this._icons.set_translation(px(header.iconsEnd - line.systemEnd), px(header.iconsCY - line.centerY), 0);
        this._icons.opacity = alpha;
        const ink = this._carrierInk ??= inkBox(this._carrier);
        this._carrier.set_position(px(header.carrierEnd) - ink.x - ink.width, px(header.carrierInkTop) - ink.y);
        this._carrier.opacity = alpha;
    }

    // "Berlin", the sky's icon, the temperature: at the left, on the line of the carrier at the right
    _layoutWeather(header, alpha) {
        const on = this._weatherOn && alpha > 0;
        this._weather.visible = this._weatherIcon.visible = on;
        if (!on)
            return;
        const ink = inkBox(this._weather);
        const size = px(WEATHER_ICON);
        this._weatherIcon.icon_name = this._weatherIconName;
        this._weatherIcon.icon_size = Math.round(size);
        this._weatherIcon.opacity = this._weather.opacity = alpha;
        const cy = px(header.carrierInkTop) + (this._carrierInk ?? ink).height / 2;
        this._weatherIcon.set_position(px(header.dateX), cy - size / 2);
        this._weather.set_position(px(header.dateX) + size + px(WEATHER_GAP) - ink.x, cy - ink.y - ink.height / 2);
    }

    _layoutPhone(q) {
        if (this._phoneHeader?.miui) {
            this._layoutMiui();
            return;
        }
        const line = this._barLine, header = this._phoneHeader;
        for (const child of [this._clock, this._bigClock, this._date, this._icons, this._carrier])
            child.visible = !!line;
        if (!line)
            return;
        const small = this._clockInk;
        const clockX = px(line.clockInkX), clockY = px(line.clockInkTop);
        this._clock.visible = q <= 0;
        this._bigClock.visible = q > 0;
        if (q <= 0) {
            this._clock.set_position(clockX - small.x, clockY - small.y);
        } else {
            const big = this._bigInk;
            const k = lerp(small.height / big.height, 1, q);
            const x = lerp(clockX, px(header.clockX) + big.x, q), y = lerp(clockY, px(header.clockInkTop), q);
            this._bigClock.set_scale(k, k);
            this._bigClock.set_position(x - big.x * k, y - big.y * k);
        }

        // the spring overshoots q past 1 (and under 0): alpha is kept to 0..1, or opacity 256 throws mid-layout
        const keyed = (sx, sy, ex, ey) => {
            if (q <= HEADER_FADE_OUT) {
                const t = q / HEADER_FADE_OUT;
                return {x: sx, y: sy + t * HEADER_DISPLACEMENT * (ey - sy), alpha: clamp(1 - t)};
            }
            if (q < HEADER_FADE_IN)
                return {x: ex, y: lerp(sy, ey, q), alpha: 0};
            return {x: ex, y: lerp(sy, ey, q), alpha: clamp((q - HEADER_FADE_IN) / (1 - HEADER_FADE_IN))};
        };
        // the date's ink: on the clock's baseline past its digits, then under the big clock
        const dateInk = this._dateInk;
        const dateBaseline = this._date.get_layout().get_baseline() / 1024 / this._date.get_resource_scale();
        const date = keyed(clockX + small.width + px(header.dateGap), clockY + small.height - dateBaseline + dateInk.y,
            px(header.dateX) + dateInk.x, px(header.dateInkTop));
        this._date.set_position(date.x - dateInk.x, date.y - dateInk.y);
        this._date.opacity = Math.round(255 * date.alpha);
        const icons = keyed(0, 0, px(header.iconsEnd - line.systemEnd), px(header.iconsCY - line.centerY));
        this._icons.set_position(this._icons.x, 0);
        this._icons.set_translation(icons.x, icons.y, 0);
        this._icons.opacity = Math.round(255 * icons.alpha);

        const ink = this._carrierInk ??= inkBox(this._carrier);
        this._carrier.set_position(px(header.carrierEnd) - ink.x - ink.width, px(header.carrierInkTop) - ink.y);
        this._carrier.opacity = Math.round(255 * clamp((q - HEADER_FADE_IN) / (1 - HEADER_FADE_IN)));
    }

    // q: the QS expansion
    setProgress(q) {
        this._q = q;
        if (this._tabletHeader)
            this._layoutTablet();
        else if (this._phoneHeader)
            this._layoutPhone(q);
    }
});

// --- the panel

// @actor (a child of the panel) cut where it reaches above @y (the panel's px); whole again below it
export function clipAbove(actor, y) {
    const top = y - actor.y;
    if (top > 0)
        actor.set_clip(0, top, actor.width, Math.max(actor.height - top, 0));
    else if (actor.has_clip)
        actor.remove_clip();
}

export const QSPanel = GObject.registerClass(
class QSPanel extends St.Widget {
    constructor(state, shade) {
        super({width: px(SCREEN_W), height: px(SCREEN_H), clip_to_allocation: false});
        this._state = state;
        this._shade = shade;

        this._header = new ShadeHeader(state);
        this.add_child(this._header);

        this._brightness = brightnessSlider(state, shade);
        this.add_child(this._brightness);
        // a tablet's volume row under it
        this._volume = TABLET ? volumeSlider() : null;
        if (this._volume)
            this.add_child(this._volume);
        // a phone's sideways quick settings: their cards and the volume row, made at the first turn (_makeLand);
        // they open at their top each time
        this._land = null;
        shade.connectObject?.('notify::visible', () => {
            if (shade.visible)
                return;
            // the edit mode ends as the shade closes
            this.exitEdit(false);
            if (this._land) {
                this.stopScroll();
                this._land.scroll = 0;
                this._land.list.offset = 0;
            }
        }, this);

        // the tiles: in a tablet's order, or a phone's as the owner set them (_phoneTiles), made again as one
        // becomes large or small
        this._order = TABLET ? null : new TileOrder();
        this._tileById = new Map();
        this._tiles = TABLET ? TILES.map(spec => this._makeTile(spec, 'tablet')) : [];
        if (!TABLET)
            this._phoneTiles();
        this._order?.connectChanged(() => this._refit());
        // a tile that comes and goes (Ethernet): the grid laid out again without it
        this._present = this._presentKey();
        state.connectObject('changed', () => {
            const key = this._presentKey();
            if (key === this._present)
                return;
            this._present = key;
            this._refit();
        }, this);

        this._footer = new St.Widget({width: px(SCREEN_W), height: px(FOOTER_BUTTON)});
        const settings = new FooterButton('ic_qs_footer_settings', SurfaceEffect[1], Color.onSurface, 0,
            _('Settings'));
        settings.connect('clicked', () => {
            shade.close?.();
            openSettings();
        });
        const power = new FooterButton('ic_qs_footer_power', [Color.primary, 1], Color.onPrimary, 0,
            _('Power menu'));
        power.connect('clicked', () => {
            shade.close?.();
            SystemActions.getDefault().activatePowerOff();
        });
        this._footer.add_child(settings);
        this._footer.add_child(power);
        this._settingsButton = settings;
        this._powerButton = power;
        // a phone's: the tiles' edit mode
        if (!TABLET) {
            this._editButton = new FooterButton('qs_edit', SurfaceEffect[1], Color.onSurface, 0, _('Edit tiles'));
            this._editButton.connect('clicked', () => this.enterEdit());
            this._footer.add_child(this._editButton);
        }
        this._edit = null;
        if (TABLET) {
            this._activeApps = new ActiveAppsPill(() => {
                shade.close?.();
                openSettings('applications');
            });
            this._footer.add_child(this._activeApps);
        }
        this.add_child(this._footer);
        addEndMark(this);

        this._layout = null;
        this._q = -1;
        // the Top shade's sculpted look (setSkin): the panel under a phone's small tiles, the bakes ahead of a pull
        this._skin = null;
        this._smallPanel = null;
        this._unbake = null;
        this.connect('destroy', () => {
            this._unbake?.();
            this._smallPanel?.destroy();
        });
    }

    // A sculpted look of the Top shade (qsskin.js, skin.js) on every element, or null for the theme's colours again.
    // The shade sets it while it is shut; its pictures are baked then, one at a time when the shell is idle.
    setSkin(skin) {
        if (skin === this._skin)
            return;
        this._skin = skin;
        this._unbake?.();
        this._unbake = null;
        for (const tile of this._tileById.size ? this._tileById.values() : this._tiles)
            tile.setSkin(skin);
        for (const slider of [this._brightness, this._volume, this._land?.volume])
            slider?.setSkin(skin);
        for (const button of [this._settingsButton, this._powerButton, this._editButton])
            button?.setSkin(skin);
        this._activeApps?.setSkin(skin);
        this._smallPanel?.destroy();
        this._smallPanel = skin && !TABLET ? new PanelSkin(this, skin, this._header) : null;
        if (this._land)
            this._skinLand();
        if (this._layout)
            this.setLayout(this._layout);
        this._relayout();
        if (!skin)
            dropSkinCaches();
    }

    // the sideways cards: the look's panels under them, or their own fill again
    _skinLand() {
        const land = this._land, skin = this._skin;
        for (const card of [land.toggles, land.levels, land.media]) {
            card._panel?.destroy();
            card._panel = skin ? new PanelSkin(card, skin) : null;
        }
        for (const restyle of land.restyle)
            restyle();
        land.media.setSkin(skin);
        land.volume.setSkin(skin);
    }

    _placeLandPanels() {
        const land = this._land;
        if (!land || !this._skin)
            return;
        const {qs} = this._layout;
        land.toggles._panel?.place(0, 0, qs.width, lerp(land.collapsedH, land.expandedH, land.expand));
        land.levels._panel?.place(0, 0, land.halfW, land.levelsH);
        land.media._panel?.place(0, 0, land.halfW, land.levelsH);
    }

    // a sculpted look's panel round a phone's small tiles where they are at @q, @alpha as they show (a phone's upright
    // layout: they keep their size as they come down)
    _placeSmallPanel(q, alpha) {
        const panel = this._smallPanel;
        if (!panel)
            return;
        const small = this._tiles.filter(tile => tile.kind === 'small' && !tile._hidden);
        if (!this._layout?.phone || this._layout.pages || small.length === 0) {
            panel.show(0);
            return;
        }
        const {qs} = this._layout;
        const shift = (q - 1) * (qs.gridTop - qs.qqsTop);
        let x0 = Infinity, y0 = Infinity, x1 = -Infinity, y1 = -Infinity;
        for (const tile of small) {
            const y = qs.gridTop + tile._row * qs.pitch + shift;
            x0 = Math.min(x0, tile._x);
            x1 = Math.max(x1, tile._x + tile._w);
            y0 = Math.min(y0, y);
            y1 = Math.max(y1, y + TILE_H);
        }
        panel.placeAround(x0, y0, x1, y1, alpha);
    }

    _presentKey() {
        return TILES.map(spec => spec.present?.(this._state) ?? true).join();
    }

    _makeTile(spec, kind) {
        const tile = new Tile(spec, this._state, (t, longPress) => this._shade.onTileActivated?.(t, longPress), kind);
        tile.kind = kind;
        tile.spec = spec;
        if (this._skin)
            tile.setSkin(this._skin);
        // over the sideways cards, under the footer (before it is there: in order)
        if (this._footer)
            this.insert_child_below(tile, this._footer);
        else
            this.add_child(tile);
        return tile;
    }

    // A phone's tiles as the owner set them, in order, each made again when it turns large or small; the ones taken
    // out are destroyed. this._tiles: the ones shown (whether there now or not), in order.
    _phoneTiles() {
        const {shown} = this._order.get();
        const present = id => TILES.find(spec => spec.id === id).present?.(this._state) ?? true;
        const kinds = new Map(sized(shown, present));
        const tiles = [];
        for (const id of shown) {
            const kind = kinds.get(id) ?? 'small';
            let tile = this._tileById.get(id);
            if (tile && tile.kind !== kind) {
                tile.destroy();
                tile = null;
            }
            tile ??= this._makeTile(TILES.find(spec => spec.id === id), kind);
            this._tileById.set(id, tile);
            tiles.push(tile);
        }
        for (const [id, tile] of this._tileById) {
            if (!shown.includes(id)) {
                tile.destroy();
                this._tileById.delete(id);
            }
        }
        this._tiles = tiles;
    }

    // the order or the tiles there changed: laid out again
    _refit() {
        if (!TABLET)
            this._phoneTiles();
        if (this._layout) {
            this.setLayout(this._layout);
            if (this._lastFor)
                this.layoutFor(this._lastFor);
        }
    }

    // the tiles shown now; the others hidden
    _shownTiles() {
        return this._tiles.filter(tile => {
            const shown = tile.spec.present?.(this._state) ?? true;
            tile._hidden = !shown;
            if (!shown)
                tile.visible = false;
            return shown;
        });
    }

    // --- a phone's edit mode (tileedit.js)

    get editing() {
        return !!this._edit?.isOpen;
    }

    enterEdit() {
        if (TABLET || !this._layout || this.editing)
            return;
        this._edit ??= this._makeEdit();
        this.set_child_above_sibling(this._edit, null);
        this._edit.setLayout(this._layout);
        this._edit.open();
        this._relayout();
    }

    exitEdit(animated = true) {
        if (!this._edit?.isOpen)
            return;
        this._edit.close(animated);
        // what the edit mode hid that the layouts leave as they find it
        this._header.visible = !this._layout?.pages || !!this._layout.header?.miui;
        this._relayout();
    }

    _makeEdit() {
        const edit = new TileEditPage({
            specs: TILES,
            state: this._state,
            order: this._order,
            look: {
                tileH: TILE_H, radius: TILE_RADIUS, icon: ICON, largeIcon: LARGE_ICON, largeIconCX: LARGE_ICON_CX,
                textX: LARGE_TEXT_X, textEnd: TABLET_TEXT_END, target: TABLET_TARGET, targetInset: TABLET_TARGET_INSET,
                targetRadius: TABLET_TARGET_RADIUS, tile: PHONE_TILE, toggle: SurfaceEffect[2],
            },
            onDone: () => this.exitEdit(),
        });
        this.add_child(edit);
        return edit;
    }

    get brightnessDragging() {
        return this._brightness.dragging;
    }

    // where the status bar has its clock and icons (StatusBar.contentLine)
    setBarLine(line) {
        this._header.setBarLine(line);
    }

    // the shade's layout (shadelayout.js) for the screen as it is turned now
    setLayout(layout) {
        this._layout = layout;
        if (layout.pages)
            this._setLand(layout);
        else if (layout.phone)
            this._setPhone(layout);
        else
            this._setTablet(layout);
        this._q = -1;
        // the edit mode turns with the phone
        if (this._edit?.isOpen)
            this._edit.setLayout(layout);
        // a sculpted look's pictures at their new sizes, baked ahead
        if (this._skin) {
            this._unbake?.();
            this._unbake = prebake([this]);
        }
    }

    _setTablet(layout) {
        const {qs} = layout;
        this.set_size(px(layout.width), px(layout.height));
        this._header.setTablet(layout.header);
        const tileW = (qs.width - (TABLET_COLUMNS - 1) * ROW_GAP) / TABLET_COLUMNS;
        this._shownTiles().forEach((tile, i) => {
            tile._row = Math.floor(i / TABLET_COLUMNS);
            tile._col = i % TABLET_COLUMNS;
            tile.setWidthPx(tileW);
        });
        this._tilePitch = tileW + ROW_GAP;
        this._brightness.setSpan(qs.left, qs.trackEnd, qs.left + qs.width, qs.autoSize, TABLET_TILE);
        this._volume.setSpan(qs.left, qs.trackEnd, qs.left + qs.width, qs.autoSize, TABLET_TILE);
        this._footer.set_size(px(layout.width), px(FOOTER_BUTTON));
        this._settingsButton.x = px(qs.settingsCX - FOOTER_BUTTON / 2);
        this._powerButton.x = px(qs.powerCX - FOOTER_BUTTON / 2);
        if (this._activeApps) {
            this._activeApps.x = px(qs.left);
            this._activeApps.setWidthPx(qs.settingsCX - FOOTER_BUTTON / 2 - PILL_GAP - qs.left);
        }
        this._settingsButton.setFill(TABLET_TILE);
        this._placeSmallPanel(1, 0);
    }

    // A phone's: the large tiles two to a row, the small ones four to a row under them
    _setPhone(layout) {
        const {qs} = layout;
        this._leaveLand();
        this.set_size(px(layout.width), px(layout.height));
        this._header.setPhone(layout.header);
        const largeW = (qs.width - (qs.columns - 1) * qs.gap) / qs.columns;
        const smallW = (qs.width - (qs.smallColumns - 1) * qs.gap) / qs.smallColumns;
        const tiles = this._shownTiles();
        const largeRows = Math.ceil(tiles.filter(tile => tile.kind === 'large').length / qs.columns);
        let large = 0, small = 0;
        for (const tile of tiles) {
            if (tile.kind === 'large') {
                tile._row = Math.floor(large / qs.columns);
                tile._x = qs.left + large % qs.columns * (largeW + qs.gap);
                tile.setWidthPx(largeW);
                large++;
            } else {
                tile._row = largeRows + Math.floor(small / qs.smallColumns);
                tile._x = qs.left + small % qs.smallColumns * (smallW + qs.gap);
                tile.setWidthPx(smallW);
                small++;
            }
        }
        this._brightness.setSpan(qs.left, qs.trackEnd, qs.left + qs.width, qs.autoSize, SurfaceEffect[1]);
        this._footer.set_size(px(layout.width), px(FOOTER_BUTTON));
        this._settingsButton.x = px(qs.settingsCX - FOOTER_BUTTON / 2);
        this._powerButton.x = px(qs.powerCX - FOOTER_BUTTON / 2);
        this._editButton.x = px(qs.editCX - FOOTER_BUTTON / 2);
        this._placeSmallPanel(1, 0);
    }

    // @contentAlpha: the header's; @mirror: all but the brightness slider fade while it is dragged; @slide: a tablet's
    // quick settings on their way down, how far above their places they are (screen px, 0 or less); @squish: the
    // Material look's QQS tiles on the first pull, the share of their height they have (1: whole)
    layoutFor({q, contentAlpha, mirror = 0, slide = 0, squish = 1}) {
        this._lastFor = {q, contentAlpha, mirror, slide, squish};
        if (!this._layout)
            return;
        if (this._layout.pages)
            this._layoutLand(contentAlpha, 1 - mirror, slide);
        else if (this._layout.phone)
            this._layoutPhone(q, contentAlpha, 1 - mirror, squish);
        else
            this._layoutTablet(q, contentAlpha, 1 - mirror, slide);
        // in the edit mode only its page shows
        if (this.editing) {
            for (const child of this.get_children()) {
                if (child !== this._edit)
                    child.visible = false;
            }
            this._edit.layoutFor({alpha: contentAlpha, slide: this._layout.pages ? slide : 0});
        }
    }

    // A phone's quick settings on the first pull are the first two rows of tiles, where they stay as the notification
    // panel comes down and uncovers them (the shade cuts them at its top), and the header, fading in with the shade's
    // content. The second pull moves those rows down to make room for the brightness row while the header turns into
    // the big clock's, and the other rows, the brightness row and the footer fade in. The Material look squishes the
    // QQS tiles on the first pull (@squish), and their rows close up with them.
    _layoutPhone(q, contentAlpha, keep, squish = 1) {
        const {qs} = this._layout;
        if (q !== this._q)
            this._header.setProgress(q);
        this._header.opacity = Math.round(255 * contentAlpha * keep);

        const content = clamp((q - CONTENT_FADE_FROM) / (1 - CONTENT_FADE_FROM));
        const footer = clamp((q - FOOTER_FADE_FROM) / (1 - FOOTER_FADE_FROM));
        const shift = (q - 1) * (qs.gridTop - qs.qqsTop);
        for (const tile of this._tiles) {
            if (tile._hidden)
                continue;
            const qqs = tile._row < qs.qqsRows;
            const qsY = qs.gridTop + tile._row * qs.pitch;
            const qqsY = squish < 1 ? qqsRowY(qs.qqsTop, tile._row, TILE_H, qs.gap, squish)
                : qs.qqsTop + tile._row * qs.pitch;
            const y = qqs ? lerp(qqsY, qsY, q) : qsY + shift;
            tile.setSquish(qqs ? squish : 1);
            tile.set_position(px(tile._x), px(y));
            const alpha = (qqs ? 1 : content) * keep;
            tile.opacity = Math.round(255 * alpha);
            tile.visible = alpha > 0;
        }

        this._brightness.set_position(0, px(qs.brightnessCY - THUMB_H / 2 + shift));
        this._brightness.opacity = Math.round(255 * content);
        this._brightness.visible = content > 0;

        this._footer.set_position(0, px(qs.footerCY - FOOTER_BUTTON / 2));
        this._footer.opacity = Math.round(255 * footer * keep);
        this._footer.visible = footer > 0;
        this._q = q;
        const qqsSmall = this._tiles.some(tile => tile.kind === 'small' && !tile._hidden && tile._row < qs.qqsRows);
        this._placeSmallPanel(q, (qqsSmall ? 1 : content) * keep);
    }

    // --- a phone turned sideways: the quick settings page (shadelayout.js: pages)

    _makeLand() {
        const restyle = [];
        const card = actor => {
            // (a sculpted look's panel instead: _skinLand)
            const style = () => {
                actor.style = this._skin ? null : `background-color: ${colorStyle(SurfaceEffect[1])}; ` +
                    `border: ${px(3).toFixed(2)}px solid ${rgba(Color.onSurface, 0.12)}; ` +
                    `border-radius: ${px(TILE_RADIUS).toFixed(2)}px;`;
            };
            themed(actor, style);
            restyle.push(style);
            // under the tiles and the rows
            this.insert_child_above(actor, this._header);
            return actor;
        };
        const land = {
            toggles: card(new St.Widget({reactive: true})),
            levels: card(new St.Widget({reactive: true})),
            media: card(new MediaCard(() => this._shade.close?.())),
            handle: new St.Button({reactive: true, can_focus: true, button_mask: St.ButtonMask.PRIMARY,
                accessible_name: _('Expand')}),
            volume: volumeSlider(true),
            big: [], rest: [], small: [], rows: 1,
            scroll: 0, list: new SpongyList(), scrollAnim: null,
            expanded: false, expand: 0, expandAnim: null,
        };
        const bar = new St.Widget({width: px(LAND_HANDLE_W), height: px(LAND_HANDLE_BAR),
            x_align: Clutter.ActorAlign.CENTER, y_align: Clutter.ActorAlign.CENTER});
        themed(bar, () => {
            bar.style = `background-color: ${rgba(Color.onSurface, 0.4)}; ` +
                `border-radius: ${px(LAND_HANDLE_BAR / 2).toFixed(2)}px;`;
        });
        const barBox = new St.Widget({layout_manager: new Clutter.BinLayout(), x_expand: true, y_expand: true});
        barBox.add_child(bar);
        land.handle.set_child(barBox);
        land.handle.connect('clicked', () => this._toggleExpanded());
        this.add_child(land.handle);
        this.insert_child_above(land.volume, this._brightness);
        land.actors = [land.toggles, land.levels, land.media, land.handle, land.volume];
        land.restyle = restyle;
        this._land = land;
        if (this._skin)
            this._skinLand();
        return land;
    }

    // upright again: the cards hidden, the tiles and the brightness row as they were
    _leaveLand() {
        const land = this._land;
        if (!land)
            return;
        this.stopScroll();
        land.scroll = 0;
        land.list.offset = 0;
        for (const actor of land.actors)
            actor.visible = false;
        for (const tile of this._tiles) {
            tile.setLand(false);
            tile.remove_clip();
        }
        this._brightness.setButton(this._brightness.button);
        this._brightness.remove_clip();
        this._header.visible = true;
    }

    // The first large tiles (qs.large) in a row across the column; the small ones as toggles in a card under them,
    // qs.perRow to a row, the first row shown and the rest under the card's handle; a card with the brightness row
    // (its button Dark theme) over the volume row (its button the sound mode) beside the media card; the large tiles
    // past the first row in a row of their own under those. The settings and power buttons at the column's top right.
    _setLand(layout) {
        const {qs} = layout;
        this.set_size(px(layout.width), px(layout.height));
        this._header.setPhone(layout.header);
        this._header.visible = !!layout.header.miui;
        // the upright layouts fade the header with the shade's content and leave it at the last fade's end, 0 once the
        // shade has closed: switching to the split look then showed no carrier, date or icons at all
        this._header.opacity = 255;
        const land = this._land ??= this._makeLand();
        for (const actor of land.actors)
            actor.visible = true;
        const tiles = this._shownTiles();
        const large = tiles.filter(tile => tile.kind === 'large');
        const small = tiles.filter(tile => tile.kind === 'small');
        land.big = large.slice(0, qs.large);
        land.rest = large.slice(qs.large);
        land.small = small;
        const tileW = (qs.width - (qs.large - 1) * qs.gap) / qs.large;
        large.forEach((tile, i) => {
            tile.setLand(true);
            tile.setWidthPx(tileW);
            tile._x = qs.left + i % qs.large * (tileW + qs.gap);
        });
        // spread across the card: as many as there are up to a full row
        const perRow = Math.max(Math.min(qs.perRow, small.length), 1);
        const slot = (qs.width - 2 * qs.cardPad) / perRow;
        land.rows = Math.max(Math.ceil(small.length / perRow), 1);
        small.forEach((tile, i) => {
            tile.setLand(true, qs.toggle);
            tile.setWidthPx(qs.toggle);
            tile._row = Math.floor(i / perRow);
            tile._x = qs.left + qs.cardPad + i % perRow * slot + (slot - qs.toggle) / 2;
        });
        // (VibeOS 2 has no handle: the card ends as a single row's does, and a slide opens and folds it)
        const handle = land.rows > 1 && !this._layout.miui;
        const strip = handle ? LAND_HANDLE_H : qs.cardPad;
        land.collapsedH = qs.cardPad + qs.toggle + strip;
        land.expandedH = qs.cardPad + land.rows * qs.toggle + (land.rows - 1) * qs.gap + strip;
        if (land.rows === 1) {
            land.expanded = false;
            land.expand = 0;
        }
        land.toggles.set_size(px(qs.width), px(lerp(land.collapsedH, land.expandedH, land.expand)));
        land.handle.set_size(px(qs.width), px(LAND_HANDLE_H));
        this._smallPanel?.show(0);

        // the two cards side by side, a row's height and a gap between the rows inside
        // (qs.levelsFull, HyperOS's upright: the levels card across the column, the media card, if any, in a row of its
        // own under it; the auto-brightness button and the sound mode's stay at the tracks' ends)
        const full = !!qs.levelsFull;
        const halfW = full ? qs.width : (qs.width - qs.gap) / 2;
        land.halfW = halfW;
        land.full = full;
        land.levelsH = 2 * qs.cardPad + 2 * THUMB_H + qs.gap;
        land.noMedia = !!qs.noMedia;           // (no media card at all)
        land.mediaH = full && !land.noMedia ? land.levelsH : 0;
        land.levels.set_size(px(halfW), px(land.levelsH));
        land.media.setSizePx(halfW, land.levelsH);
        const x0 = qs.left + qs.cardPad, end = qs.left + halfW - qs.cardPad;
        const autoSize = qs.autoSize, autoGap = qs.autoGap;
        const trackEnd = end - autoSize - autoGap;
        this._brightness.setSpan(x0, trackEnd, end, autoSize, SurfaceEffect[2]);
        // (HyperOS's upright keeps adaptive brightness's own button; the sideways rows have Dark theme there)
        this._brightness.setButton(full ? this._brightness.button : this._brightness.landButton);
        land.volume.setSpan(x0, trackEnd, end, autoSize, SurfaceEffect[2]);

        this._footer.set_size(px(layout.width), px(FOOTER_BUTTON));
        this._settingsButton.x = px(qs.settingsCX - FOOTER_BUTTON / 2);
        this._powerButton.x = px(qs.powerCX - FOOTER_BUTTON / 2);
        this._editButton.x = px(qs.editCX - FOOTER_BUTTON / 2);
        land.list.offset = land.scroll = clamp(land.scroll, 0, this._maxScroll());
        this._placeLandPanels();
    }

    // the column's height as laid out now, from the first row's top, and how far it scrolls
    _landHeight() {
        const {qs} = this._layout, land = this._land;
        return TILE_H + qs.gap + lerp(land.collapsedH, land.expandedH, land.expand) + qs.gap + land.levelsH +
            (land.full && !land.noMedia ? qs.gap + land.mediaH : 0) + (land.rest.length > 0 ? qs.gap + TILE_H : 0);
    }

    _maxScroll() {
        const {qs} = this._layout;
        return Math.max(0, qs.top + this._landHeight() - qs.end);
    }

    // Everything in the column comes down by @slide as the shade is pulled and fades in with its content; scrolled,
    // it is cut under the buttons' row. The brightness row stays while it is dragged (@keep: the rest).
    _layoutLand(contentAlpha, keep, slide) {
        const {qs} = this._layout, land = this._land;
        const alpha = contentAlpha * keep;
        const cut = px(qs.viewTop + slide);
        const place = (actor, x, y, a) => {
            actor.set_position(px(x), px(y));
            actor.opacity = Math.round(255 * clamp(a));
            actor.visible = a > 0;
            clipAbove(actor, cut);
        };
        let y = qs.top + slide - land.scroll;
        for (const tile of land.big)
            place(tile, tile._x, y, alpha);
        y += TILE_H + qs.gap;

        // the brightness and volume levels card: VibeOS 2 has it right under Wi-Fi and Bluetooth, above the toggles
        const placeLevels = () => {
            place(land.levels, qs.left, y, alpha);
            if (land.noMedia) {
                land.media.visible = false;
            } else if (land.full) {
                place(land.media, qs.left, y + land.levelsH + qs.gap, alpha);
            } else {
                place(land.media, qs.left + land.halfW + qs.gap, y, alpha);
            }
            place(this._brightness, 0, y + qs.cardPad, contentAlpha);
            place(land.volume, 0, y + qs.cardPad + THUMB_H + qs.gap, alpha);
            y += land.levelsH + qs.gap + (land.full && !land.noMedia ? land.mediaH + qs.gap : 0);
        };
        const levelsFirst = !!this._layout.miui;
        if (levelsFirst)
            placeLevels();

        const togglesH = lerp(land.collapsedH, land.expandedH, land.expand);
        land.toggles.height = px(togglesH);
        land.toggles._panel?.place(0, 0, qs.width, togglesH);
        place(land.toggles, qs.left, y, alpha);
        for (const tile of land.small) {
            const rowAlpha = tile._row === 0 ? 1 : land.expand ** 2;
            place(tile, tile._x, y + qs.cardPad + tile._row * (qs.toggle + qs.gap), alpha * rowAlpha);
        }
        if (land.rows > 1 && !this._layout.miui)
            place(land.handle, qs.left, y + togglesH - LAND_HANDLE_H, alpha);
        else
            land.handle.visible = false;
        y += togglesH + qs.gap;

        if (!levelsFirst)
            placeLevels();

        for (const tile of land.rest)
            place(tile, tile._x, y, alpha);

        this._footer.set_position(0, px(qs.actionsCY - FOOTER_BUTTON / 2 + slide));
        this._footer.opacity = Math.round(255 * alpha);
        this._footer.visible = alpha > 0;
        if (this._layout.header.miui)
            this._header.setMiuiAlpha(alpha);
    }

    // VibeOS 2's toggles card is shut again once the shade has closed: the next pull shows its first row (the sideways
    // quick settings stay as they were left)
    foldToggles() {
        const land = this._land;
        if (!land || !this._layout?.miui || !land.expand && !land.expanded)
            return;
        land.expandAnim?.stop();
        land.expandAnim = null;
        land.expanded = false;
        land.expand = 0;
        land.handle.accessible_name = _('Expand');
        land.list.offset = land.scroll = 0;
        this._relayout();
    }

    _toggleExpanded() {
        this._setExpanded(!this._land.expanded);
    }

    _setExpanded(open) {
        const land = this._land;
        land.expanded = open;
        land.handle.accessible_name = land.expanded ? _('Collapse') : _('Expand');
        land.expandAnim?.stop();
        land.expandAnim = animate(this, {
            from: land.expand, to: land.expanded ? 1 : 0, duration: LAND_EXPAND_MS,
            onUpdate: v => {
                land.expand = v;
                land.list.offset = land.scroll = clamp(land.scroll, 0, this._maxScroll());
                this._relayout();
            },
            onDone: () => {
                land.expandAnim = null;
            },
        });
    }

    _relayout() {
        if (this._lastFor)
            this.layoutFor(this._lastFor);
    }

    // --- the sideways column's scroll: the shade hands over a drag that would scroll it (canScroll), as it does the
    // notification stack's (spongy.js's physics, without the stretch's picture)

    // a drag up (or down) at screen y would scroll the column; in the edit mode every drag is its page's
    canScroll(y, up) {
        if (this.editing)
            return this._edit.canScroll();
        const land = this._land;
        if (!this._layout?.pages || !land)
            return false;
        // a slide down anywhere on the page opens the rest of the toggles, the card following the finger
        // (beginScroll takes it from here); VibeOS 2 has no handle, so a slide up folds them, and the next one closes
        // the shade; the sideways quick settings keep their handle to fold them, a slide up closing the shade
        land.expandDrag = land.rows > 1 && (land.expanded ? up && this._layout.miui : !up);
        if (land.expandDrag)
            return true;
        if (y < this._layout.qs.viewTop)
            return false;
        if (land.list.stretched)
            return true;
        return up ? land.scroll < this._maxScroll() : land.scroll > 0;
    }

    beginScroll() {
        if (this.editing) {
            this._edit.beginScroll();
            return;
        }
        this.stopScroll();
        const land = this._land;
        if (land.expandDrag) {
            land.expandAnim?.stop();
            land.expandAnim = null;
            land.expandFrom = land.expand;
            return;
        }
        this._syncRange();
        land.list.begin(0, land.scroll, this._now());
    }

    // the finger @dy px (reference px) from where it went down, on the toggles' card: the card grows or shrinks by it
    _dragExpand(dy) {
        const land = this._land;
        land.expand = clamp(land.expandFrom + dy / Math.max(land.expandedH - land.collapsedH, 1));
        land.list.offset = land.scroll = clamp(land.scroll, 0, this._maxScroll());
        this._relayout();
    }

    // the finger @dy px from where it went down (down positive)
    dragScroll(dy) {
        if (this.editing) {
            this._edit.dragScroll(dy);
            return;
        }
        if (this._land.expandDrag) {
            this._dragExpand(dy);
            return;
        }
        this._syncRange();
        this._land.list.move(dy, this._now());
        this._showScroll();
    }

    // let go at @velocity px/s (down positive)
    flingScroll(velocity) {
        if (this.editing) {
            this._edit.flingScroll(velocity);
            return;
        }
        const land = this._land;
        if (land.expandDrag) {
            land.expandDrag = false;
            // settles the way the finger was going, else by how far it got
            this._setExpanded(Math.abs(velocity) > 300 ? velocity > 0 : land.expand > 0.5);
            return;
        }
        this._syncRange();
        land.list.end(velocity, this._now());
        this._showScroll();
    }

    cancelScroll() {
        if (this.editing) {
            this._edit.cancelScroll();
            return;
        }
        const land = this._land;
        if (land.expandDrag) {
            land.expandDrag = false;
            this._setExpanded(land.expand > 0.5);
            return;
        }
        land.list.cancel(this._now());
        this._showScroll();
    }

    stopScroll() {
        this._edit?.stopScroll();
        const land = this._land;
        if (!land)
            return;
        land.scrollAnim?.stop();
        land.scrollAnim = null;
        land.list.fling = null;
        land.list.top.finish();
        land.list.bottom.finish();
        land.list.down_ = false;
    }

    _now() {
        return GLib.get_monotonic_time() / 1000;
    }

    _syncRange() {
        const {qs} = this._layout;
        this._land.list.setRange(Math.max(qs.end - qs.viewTop, 1), this._maxScroll());
    }

    _showScroll() {
        const land = this._land;
        const frame = this._land.list.frame(this._now());
        land.scroll = land.list.offset;
        this._relayout();
        if (frame.animating && !land.scrollAnim) {
            land.scrollAnim = new Animator(this, () => {
                const f = land.list.frame(this._now());
                land.scroll = land.list.offset;
                this._relayout();
                return f.animating;
            }, () => {
                land.scrollAnim = null;
            });
        }
    }

    // A tablet's quick settings come down with the shade, fading in, rather than squish; the header stays and they
    // come out from under it. In landscape they are all there at once. Upright the first two rows come first; the
    // second pull moves them down to make room for the brightness row, and the other rows and the footer fade in as
    // on a phone.
    _layoutTablet(q, contentAlpha, keep, slide) {
        const {qs, landscape, header} = this._layout;
        const under = px(header.height);
        if (landscape)
            q = 1;
        if (q !== this._q)
            this._header.setProgress(q);
        this._header.setDateAlpha(contentAlpha * keep);

        const content = clamp((q - CONTENT_FADE_FROM) / (1 - CONTENT_FADE_FROM));
        const footer = landscape ? 1 : clamp((q - FOOTER_FADE_FROM) / (1 - FOOTER_FADE_FROM));
        const shift = (q - 1) * (qs.gridTop - qs.qqsTop);
        for (const tile of this._tiles) {
            if (tile._hidden)
                continue;
            const qqs = tile._row < qs.qqsRows;
            const qsY = qs.gridTop + tile._row * (TILE_H + ROW_GAP);
            const y = qqs ? lerp(qs.qqsTop + tile._row * (TILE_H + ROW_GAP), qsY, q) : qsY + shift;
            tile.set_position(px(qs.left + tile._col * this._tilePitch), px(y + slide));
            const alpha = (qqs ? 1 : content) * contentAlpha * keep;
            tile.opacity = Math.round(255 * alpha);
            tile.visible = alpha > 0;
            clipAbove(tile, under);
        }

        this._brightness.set_position(0, px(qs.brightnessCY - THUMB_H / 2 + shift + slide));
        this._brightness.opacity = Math.round(255 * content * contentAlpha);
        this._brightness.visible = content * contentAlpha > 0;
        clipAbove(this._brightness, under);

        this._volume.set_position(0, px(qs.volumeCY - THUMB_H / 2 + shift + slide));
        this._volume.opacity = Math.round(255 * content * contentAlpha * keep);
        this._volume.visible = content * contentAlpha * keep > 0;
        clipAbove(this._volume, under);

        this._footer.set_position(0, px(qs.footerCY - FOOTER_BUTTON / 2 + slide));
        this._footer.opacity = Math.round(255 * footer * contentAlpha * keep);
        this._footer.visible = footer * contentAlpha > 0;
        clipAbove(this._footer, under);
        this._q = q;
    }
});

export {hasIcon};
