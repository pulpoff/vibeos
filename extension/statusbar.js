// The status bar: 116 px tall, clock and notification icons on the left, mobile signal, Wi-Fi and the
// unified battery on the right, ending where a camera hole at the bar's end begins (the S10e's), or clear of a punch
// hole in its middle (the S20 FE's). A tablet's is 84 px tall whichever way it is turned, as a phone's turned one.
// It replaces the mobile shell's top
// panel, reserves its height for maximized windows (strut), is transparent with white icons over the launcher and
// black over an app, and hides under a fullscreen app.
import Clutter from 'gi://Clutter';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import GnomeDesktop from 'gi://GnomeDesktop';
import GObject from 'gi://GObject';
import Meta from 'gi://Meta';
import Pango from 'gi://Pango';
import PangoCairo from 'gi://PangoCairo';
import St from 'gi://St';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';

import {appCircle, sourceApp} from './appicon.js';
import {Canvas, paintIcon} from './icons.js';
import {Color, cogl, font, fontName, setSource, Type} from './palette.js';
import {px, screenPixels, SCALE, SCREEN_W, TABLET} from './units.js';

// --- geometry, screen px of the 1080x2280 reference
export const BAR_HEIGHT = 116;
const CLOCK_INK_X = 26;                 // glyph left edge
const CLOCK_INK_TOP = 40;               // digit top
const NOTIF_GAP = 22;                   // clock ink to the first icon's box
const NOTIF_ICON = 45;
const NOTIF_GLYPH = 38;                 // smaller: a symbolic icon has less padding, so it inks as much as the box
const NOTIF_PITCH = 71;
const NOTIF_MAX = 4;                    // then the overflow dot
const NOTIF_ALPHA = 0.9;
const DOT_RADIUS = 6;                   // the overflow dot
const CENTER_Y = 57.5;
const SYSTEM_END = 889;                 // the battery's right edge, the cutout begins here
const CUTOUT_GAP = 931 - SYSTEM_END;    // from there to the hole (cutout.js), on whichever side it is
// Turned (hole at the start): the bar is LAND_BAR_HEIGHT and its content LAND_RAISE higher. The clock starts
// PAD_START past the hole; at an end without one the battery stops OPEN_END short of the edge, in any rotation
// (StatusBarContentInsetsProvider: the hole's depth, else a minimum padding, plus the bar's own padding)
const LAND_BAR_HEIGHT = 84;
const LAND_RAISE = 16;
const PAD_START = 25;
const OPEN_END = 85;
const TABLET_END = 74;                  // a tablet's: the battery's charging bolt ends this far from the edge
export const SYSTEM_SPAN = 594;         // the microphone and camera off icons, Bluetooth, the data type, signal,
                                        // Wi-Fi and the widest battery (228) end to end, and room. With the LAN, the
                                        // GPS arrow and the VPN shield the widest is 570 (a LAN that is not the
                                        // default network beside Wi-Fi, Bluetooth, both off icons and a VPN;
                                        // tests/lan-status.sh); what does not fit is a dot
const ICONS_TAIL = 2;                   // the battery's antialiased edge past its end
const ICON_GAP = 19;                    // between signal, Wi-Fi and battery
const ICON_H = 36;                      // signal and Wi-Fi
const SIGNAL_W = 51;                    // 4 bars, SIGNAL_PAD apart, SIGNAL_BASE tall and SIGNAL_STEP more a level
const SIGNAL_PAD = 6;
const SIGNAL_BASE = 18;
const SIGNAL_STEP = 6;
const WIFI_W = ICON_H * 16.21 / 12;     // ic_wifi_N viewport 16.21 x 12
const PRIVACY_W = 42;                   // ic_mic_off, ic_device_camera_off: 24 x 24 icons, the size Android draws them
const BLUETOOTH_W = 42;                 // stat_sys_data_bluetooth_connected: a 17 dp system icon, drawn as those are
// Font Awesome Free's network-wired (640 x 512) for a connected LAN and its shield (512 x 512) for a connected VPN, the
// owner's choices where Android has its own: solid glyphs, so a little shorter than the Wi-Fi fan and the bars to weigh
// as much, and the shield narrower than Android's VPN key
const LAN_H = 30;
const LAN_W = LAN_H * 640 / 512;
const SHIELD_W = 32;
// Font Awesome Free's location-arrow (512 x 512) while an app gets the phone's position, the owner's choice; light
// blue once the GPS has a fix and navigation can start (the owner's), white while it is still looking
const GPS_W = 32;
const GPS_LOCKED_COLOUR = [100, 181, 246];
// the network type left of the signal (5G, LTE, H+…): a technical label, the same in every language, its capitals as
// tall as the signal's third bar; DATA_TYPE_GAP from the signal, the widest ("LTE") in DATA_TYPE_SPAN's 72 px
const DATA_TYPE_FONT = 'Google Sans Flex, VibeOS Roboto 37px @wght=600,wdth=100,ROND=100,opsz=17';
const DATA_TYPE_GAP = 6;
const BATTERY_H = 39;                   // the body's vector is 24 x 13 units, r 4: BATTERY_VP px a unit
const BATTERY_VP = BATTERY_H / 13;

// Where a hole sits in a status row W px wide and @height tall, from its box there ([x, y, width, height], screen
// px): 'start' (the clock clears it), 'end' (the system icons stop CUTOUT_GAP before it), 'middle' (a punch hole
// near the centre: the clock and the notification icons stay left of it and the system icons end where they would
// without one, as Android's StatusBarContentInsetsProvider splits the bar around it), or null (not in the row)
export function holePlace([x, y, w, h], W, height = BAR_HEIGHT) {
    if (h <= 0 || y >= height)
        return null;
    if (x + w < W / 3)
        return 'start';
    if (x > W * 2 / 3)
        return 'end';
    return 'middle';
}

// Where the system icons end in a status row W px wide, screen px: CUTOUT_GAP before a hole at the row's end, else
// OPEN_END short of the edge (TABLET_END on a tablet). Upright on the S10e (hole from 931) 889, on the S20 FE (hole
// in the middle) 995.
export function systemEnd(hole, W, height = BAR_HEIGHT) {
    return holePlace(hole, W, height) === 'end' ? hole[0] - CUTOUT_GAP : W - (TABLET ? TABLET_END : OPEN_END);
}

// The battery's fill colour by its charge, charging or not (the bolt says that, the plus the battery saver)
export function batteryFill(level) {
    return level > 50 ? Color.batteryGood : level >= 30 ? Color.batteryMedium : level >= 15 ? Color.batteryLow
        : Color.batteryCritical;
}

// The charging bolt and the power-save plus, viewport units
const BOLT = {w: 8, h: 9, d: 'M7.672,3.375L4.302,3.375L5.038,0.563C5.113,0.281 4.91,0 4.633,0C4.515,0 4.398,0.056 ' +
    '4.324,0.146L0.09,5.051C-0.102,5.276 0.047,5.625 0.335,5.625L3.705,5.625L2.969,8.438C2.895,8.719 3.097,9 3.374,' +
    '9C3.492,9 3.609,8.944 3.684,8.854L7.917,3.949C8.109,3.724 7.96,3.375 7.672,3.375Z'};
const PLUS = {w: 8.5, h: 8.5, d: 'M4.248,0C4.745,0 5.148,0.403 5.148,0.9V3.35H7.6C8.097,3.35 8.5,3.753 8.5,4.25C8.5,' +
    '4.747 8.097,5.149 7.6,5.149H5.148V7.6C5.148,8.097 4.745,8.5 4.248,8.5C3.751,8.5 3.349,8.097 3.349,7.6V5.149H0.9C' +
    '0.403,5.149 0,4.747 0,4.25C0,3.753 0.403,3.35 0.9,3.35H3.349V0.9C3.349,0.403 3.751,0 4.248,0Z'};

// A minimal path tracer for the two glyphs above (absolute M L H V C Z)
function traceSvg(cr, d, x0, y0, s) {
    const tokens = d.match(/[MLHVCZ]|-?[0-9]*\.?[0-9]+/g);
    let cmd = '', i = 0, cx = 0, cy = 0;
    const num = () => parseFloat(tokens[i++]);
    cr.newPath();
    while (i < tokens.length) {
        if (/[MLHVCZ]/.test(tokens[i]))
            cmd = tokens[i++];
        switch (cmd) {
        case 'M':
            cx = num();
            cy = num();
            cr.moveTo(x0 + cx * s, y0 + cy * s);
            cmd = 'L';
            break;
        case 'L':
            cx = num();
            cy = num();
            cr.lineTo(x0 + cx * s, y0 + cy * s);
            break;
        case 'H':
            cx = num();
            cr.lineTo(x0 + cx * s, y0 + cy * s);
            break;
        case 'V':
            cy = num();
            cr.lineTo(x0 + cx * s, y0 + cy * s);
            break;
        case 'C': {
            const c = [num(), num(), num(), num(), num(), num()];
            cr.curveTo(x0 + c[0] * s, y0 + c[1] * s, x0 + c[2] * s, y0 + c[3] * s, x0 + c[4] * s, y0 + c[5] * s);
            [cx, cy] = [c[4], c[5]];
            break;
        }
        case 'Z':
            cr.closePath();
            break;
        }
    }
}

function roundRect(cr, x, y, w, h, r) {
    r = Math.min(r, w / 2, h / 2);
    cr.newSubPath();
    cr.arc(x + w - r, y + r, r, -Math.PI / 2, 0);
    cr.arc(x + w - r, y + h - r, r, 0, Math.PI / 2);
    cr.arc(x + r, y + h - r, r, Math.PI / 2, Math.PI);
    cr.arc(x + r, y + r, r, Math.PI, 1.5 * Math.PI);
    cr.closePath();
}

// The 4-bar mobile signal: bars of the current level white, the others at 30 %
export function paintSignal(cr, x, bottom, level, color, alpha = 1) {
    const barW = (SIGNAL_W - SIGNAL_PAD * 3) / 4;
    for (let bar = 1; bar <= 4; bar++) {
        const h = SIGNAL_BASE + SIGNAL_STEP * (bar - 1);
        roundRect(cr, x + (bar - 1) * (barW + SIGNAL_PAD), bottom - h, barW, h, barW / 2);
        setSource(cr, color, alpha * (level >= bar ? 1 : 0.3));
        cr.fill();
    }
}

// The network type, right-aligned at @right and its capitals centred on @centerY. Returns the width drawn.
let dataTypeFont = null, dataTypeFontName = null;
let measureContext = null;
// @cr null: for its size only (where the icons end before they are drawn)
function dataTypeLayout(cr, text) {
    // in the font of now (palette.js fonts)
    const name = fontName(DATA_TYPE_FONT);
    if (name !== dataTypeFontName) {
        dataTypeFont = Pango.FontDescription.from_string(name);
        dataTypeFontName = name;
    }
    if (!cr)
        measureContext ??= PangoCairo.FontMap.get_default().create_context();
    const layout = cr ? PangoCairo.create_layout(cr) : Pango.Layout.new(measureContext);
    layout.set_font_description(dataTypeFont);
    layout.set_text(text, -1);
    return layout;
}

export function paintDataType(cr, text, right, centerY, color, alpha = 1) {
    const layout = dataTypeLayout(cr, text);
    const [ink] = layout.get_pixel_extents();
    cr.moveTo(Math.round(right - ink.x - ink.width), Math.round(centerY - ink.y - ink.height / 2));
    setSource(cr, color, alpha);
    PangoCairo.show_layout(cr, layout);
    cr.newPath();
    return ink.width;
}

// The Wi-Fi fan, ic_wifi_0..3 (the new icons squash 5 levels into 4: 3 -> 2, 4 -> 3)
export function paintWifi(cr, x, top, level, color, alpha = 1) {
    const drawn = [0, 1, 2, 2, 3][level] ?? 0;
    paintIcon(cr, `ic_wifi_${drawn}`, x, top - (WIFI_W - ICON_H) / 2, WIFI_W, color, alpha);
}

// The battery: a 24 x 13 rounded body filled to the level in its charge's colour (batteryFill), then the cap, or an
// attribution glyph (bolt, plus) overlapping the body by 20 % with a clear 2 vp stroke around it. Returns the width
// drawn.
export function paintBattery(cr, x, top, battery, powerSave, scale = BATTERY_VP) {
    const charging = battery.plugged;
    const attribution = powerSave ? PLUS : charging ? BOLT : null;
    const fill = batteryFill(battery.level);
    const full = battery.level >= 100;
    const bodyW = 24 * scale, bodyH = 13 * scale;

    cr.pushGroup();
    // body: background, then the fill clipped to the level
    roundRect(cr, x, top, bodyW, bodyH, 4 * scale);
    if (full) {
        setSource(cr, fill);
        cr.fill();
    } else {
        cr.setSourceRGBA(1, 1, 1, attribution ? 0.55 : 0.45);
        cr.fillPreserve();
        cr.save();
        cr.clip();
        cr.rectangle(x, top, Math.ceil(battery.level / 100 * 24) * scale, bodyH);
        cr.clip();
        roundRect(cr, x, top, bodyW, bodyH, 4 * scale);
        setSource(cr, fill);
        cr.fill();
        cr.restore();
    }

    let width;
    if (attribution) {
        const gw = attribution.w * scale, gh = attribution.h * scale;
        const gx = x + bodyW - Math.round(0.2 * gw);
        const gy = top + Math.round((bodyH - gh) / 2);
        traceSvg(cr, attribution.d, gx, gy, scale);
        cr.setOperator(0);                            // CLEAR
        cr.setLineWidth(2 * scale);
        cr.setLineJoin(1);
        cr.strokePreserve();
        cr.setOperator(2);                            // OVER
        cr.setSourceRGBA(1, 1, 1, 1);
        cr.fill();
        width = bodyW + Math.round(gw * 0.8);
    } else {
        // the cap: 1.5 x 6.03 vp after a 1 vp gap
        const capX = x + bodyW + Math.round(scale);
        const capH = 6.03 * scale, capW = 1.5 * scale;
        const capY = top + Math.round((bodyH - capH) / 2);
        cr.newPath();
        cr.moveTo(capX, capY);
        cr.lineTo(capX + capW - 1.167 * scale, capY);
        cr.arc(capX + capW - 1.167 * scale, capY + 1.167 * scale, 1.167 * scale, -Math.PI / 2, 0);
        cr.arc(capX + capW - 1.167 * scale, capY + capH - 1.167 * scale, 1.167 * scale, 0, Math.PI / 2);
        cr.lineTo(capX, capY + capH);
        cr.closePath();
        if (full)
            setSource(cr, fill);
        else
            cr.setSourceRGBA(1, 1, 1, 0.45);
        cr.fill();
        width = bodyW + Math.round(scale) + Math.round(capW);
    }
    cr.popGroupToSource();
    cr.paint();
    return width;
}

// The width paintBattery draws: the attribution glyph's when it has one (the battery saver's plus too, charging or
// not), else the cap's
export const BATTERY_WIDTH = (battery, powerSave = false) => {
    const attribution = powerSave ? PLUS : battery.plugged ? BOLT : null;
    return attribution ? 24 * BATTERY_VP + Math.round(attribution.w * BATTERY_VP * 0.8)
        : 24 * BATTERY_VP + Math.round(BATTERY_VP) + 1.5 * BATTERY_VP;
};

// The ink rectangle of a Clutter.Text in its own logical pixels (its Pango layout is at the resource scale)
export function inkBox(text) {
    const [ink] = text.get_layout().get_extents();
    const k = 1024 * text.get_resource_scale();
    return {x: ink.x / k, y: ink.y / k, width: ink.width / k, height: ink.height / k};
}

let iconTheme = null;

// The -symbolic variant of a themed icon when the theme has one, else null
export function symbolicIcon(gicon) {
    if (!(gicon instanceof Gio.ThemedIcon))
        return null;
    // a symbolic name may be one of the shell's own icons, which the icon theme does not list
    if (gicon.get_names()[0]?.endsWith('-symbolic'))
        return gicon;
    iconTheme ??= new St.IconTheme();
    const name = gicon.get_names().map(n => n.endsWith('-symbolic') ? n : `${n}-symbolic`)
        .find(n => iconTheme.has_icon(n));
    return name ? new Gio.ThemedIcon({name}) : null;
}

// The notification icon for a source, @size logical px: the app's logo in a circle, as the shade's rows draw it
// (appicon.js); a source with no app (the shell's own, a D-Bus client with no desktop file) its -symbolic icon in
// @glyph (a CSS colour) when the theme has one, else its own icon in the circle too. Masked white, a colour icon was a
// white blob: a square for every tile. @grey: the circle in greys (the always-on display)
export function notificationIcon(source, size, {glyph = 'white', grey = false} = {}) {
    const app = sourceApp(source);
    // a source with no icon (a D-Bus client with no desktop file, Waydroid's apps): the fallback the shade's rows
    // show. Not a notification's own picture: the one icon stands for all of the source's notifications
    const gicon = app?.get_icon() ?? source.icon ?? new Gio.ThemedIcon({name: 'dialog-information'});
    // an app's logo, unless the app's icon is a symbolic one itself: drawn in the shell's light text colour, a white
    // disc would lose it
    const logo = app && !gicon.get_names?.()[0]?.endsWith('-symbolic');
    const symbolic = logo ? null : symbolicIcon(gicon);
    if (!symbolic) {
        const circle = appCircle(gicon, Math.round(size));
        if (grey)
            circle.add_effect(new Clutter.DesaturateEffect({factor: 1}));
        return circle;
    }
    return new St.Icon({
        gicon: symbolic,
        icon_size: size,
        style: `color: ${glyph};`,
        opacity: Math.round(NOTIF_ALPHA * 255),
    });
}

// Wi-Fi's icon while it is connected; not while a LAN is the phone's network on a phone with a modem, as Android
// (WifiViewModel: Wi-Fi that is not the default network shows no icon where there is mobile data). A tablet without
// a modem shows both.
function wifiShown({wifi, mobile, ethernet}) {
    return wifi.connected && !(ethernet?.default && mobile.present);
}

// The right-hand system icons, right-aligned at @end (screen px) and centred on @centerY; the shade header draws the
// same cluster. From the end: battery, Wi-Fi, the mobile signal and its data type, the LAN, the GPS arrow while the
// position is in use, Bluetooth, the camera and microphone off icons, the VPN shield: Android's order
// (config_statusBarIcons: vpn, bluetooth…, ethernet, wifi, mobile, battery) where it has the icon, the LAN left of
// both the networks Android puts it before, the arrow beside the networks (the owner's place for it). None starts
// before @start (a punch hole in the bar's middle, the S20 FE's): those that would are one dot, as Android's
// StatusIconContainer draws them, the battery and the networks the last to go. Returns where they start.
export function paintSystemIcons(cr, state, end, centerY, start = -Infinity) {
    const {shown, dot, left} = fitSystemIcons(state, end, start, cr, centerY);
    let x = end;
    for (const [w, paint] of shown) {
        paint(x - w);
        x -= w + ICON_GAP;
    }
    if (dot) {
        cr.arc(left + DOT_RADIUS, centerY, DOT_RADIUS, 0, 2 * Math.PI);
        setSource(cr, Color.white);
        cr.fill();
    }
    return left;
}

// The icons paintSystemIcons draws ([width, paint(x)], from the end), whether the dot is drawn, and where they start;
// @cr null: the sizes only
export function fitSystemIcons(state, end, start = -Infinity, cr = null, centerY = 0) {
    const {wifi, mobile, battery, powerSave, micOff, cameraOff, bluetooth, ethernet, vpn, gps} = state;
    const icons = [];
    if (battery.present)
        icons.push([BATTERY_WIDTH(battery, !!powerSave), x => paintBattery(cr, x, centerY - BATTERY_H / 2, battery, !!powerSave)]);
    if (wifiShown(state))
        icons.push([WIFI_W, x => paintWifi(cr, x, centerY - ICON_H / 2, wifi.level, Color.white)]);
    if (mobile.present) {
        // while mobile data is connected, its network type, as Android draws it
        let typeW = 0;
        if (mobile.dataType) {
            const [ink] = dataTypeLayout(cr, mobile.dataType).get_pixel_extents();
            typeW = DATA_TYPE_GAP + ink.width;
        }
        icons.push([typeW + SIGNAL_W, x => {
            paintSignal(cr, x + typeW, centerY + ICON_H / 2, mobile.level, Color.white);
            if (mobile.dataType)
                paintDataType(cr, mobile.dataType, x + typeW - DATA_TYPE_GAP, centerY, Color.white);
        }]);
    }
    // a USB Ethernet adapter's connection that is up (Android shows its own Ethernet icon only while it is the
    // default network; one with no gateway, a cable to a PC, is shown here too: the owner's "LAN icon when the
    // adapter is in")
    if (ethernet?.connected)
        icons.push([LAN_W, x => paintIcon(cr, 'fa_network_wired', x, centerY - LAN_W / 2, LAN_W, Color.white)]);
    if (gps?.inUse) {
        icons.push([GPS_W, x => paintIcon(cr, 'fa_location_arrow', x, centerY - GPS_W / 2, GPS_W,
            gps.locked ? GPS_LOCKED_COLOUR : Color.white)]);
    }
    // a device connected over Bluetooth (a car, headphones), as Android 12 on shows it: left of the mobile network,
    // or of Wi-Fi without one; nothing for Bluetooth that is only on
    if (bluetooth?.connected) {
        icons.push([BLUETOOTH_W, x => paintIcon(cr, 'stat_sys_data_bluetooth_connected', x,
            centerY - BLUETOOTH_W / 2, BLUETOOTH_W, Color.white)]);
    }
    // Settings' Camera and Microphone switches off: no app gets them (privacy.js)
    for (const [off, icon] of [[cameraOff, 'ic_device_camera_off'], [micOff, 'ic_mic_off']]) {
        if (off)
            icons.push([PRIVACY_W, x => paintIcon(cr, icon, x, centerY - PRIVACY_W / 2, PRIVACY_W, Color.white)]);
    }
    // a VPN that is connected, not one only set up or still connecting, as Android
    if (vpn?.connected)
        icons.push([SHIELD_W, x => paintIcon(cr, 'fa_shield', x, centerY - SHIELD_W / 2, SHIELD_W, Color.white)]);

    // all of them, or as many as fit beside the dot
    const width = list => list.reduce((sum, [w]) => sum + w + ICON_GAP, -ICON_GAP);
    if (width(icons) <= end - start)
        return {shown: icons, dot: false, left: end - Math.max(width(icons), 0)};
    let n = 0, used = 2 * DOT_RADIUS;
    while (n < icons.length && used + icons[n][0] + ICON_GAP <= end - start)
        used += icons[n++][0] + ICON_GAP;
    return {shown: icons.slice(0, n), dot: true, left: end - used};
}

// What paintSystemIcons draws. The state changes far more often than that (an access point's strength within a bar,
// UPower's energy rate), and a repaint is a texture across the whole bar converted on the CPU on its way to the GPU:
// 15 ms of the shell's frame, wherever it lands in an animation
function systemIconsKey(state) {
    const {wifi, mobile, battery, powerSave, micOff, cameraOff, bluetooth, ethernet, vpn, gps} = state;
    return [battery.present, battery.level, battery.plugged, !!powerSave, wifiShown(state), wifi.level, mobile.present,
        mobile.level, mobile.dataType, !!micOff, !!cameraOff, !!bluetooth?.connected, !!ethernet?.connected,
        !!vpn?.connected, !!gps?.inUse, !!gps?.locked].join();
}

export const SystemIcons = GObject.registerClass(
class SystemIcons extends Canvas {
    // @end, @centerY in screen px of the area. With @span the canvas is only the @span px left of @end, not the whole
    // area from 0: a landscape bar is 2280 px, and the repaint costs by the width
    constructor(state, {end = SYSTEM_END, centerY = CENTER_Y, height = BAR_HEIGHT, span = 0} = {}) {
        super({x: 0, y: 0, width: px(SCREEN_W), height: px(height)});
        this._state = state;
        this._span = span;
        this._left = 0;
        this._start = -Infinity;
        this._centerY = centerY;
        this._drawn = null;
        this.setEnd(end);
        state.connectObject('changed', () => {
            if (systemIconsKey(state) !== this._drawn)
                this.queue_repaint();
        }, this);
    }

    // where the icons end and their vertical centre, screen px of the area
    get end() {
        return this._end;
    }

    get centerY() {
        return this._centerY;
    }

    setCenterY(centerY) {
        if (centerY === this._centerY)
            return;
        this._centerY = centerY;
        this.queue_repaint();
    }

    // where the icons may start at the most, screen px of the area: past a punch hole in the bar's middle; -Infinity
    // where nothing is in their way. The rest are a dot (paintSystemIcons).
    get start() {
        return this._start;
    }

    setStart(start) {
        if (start === this._start)
            return;
        this._start = start;
        this.queue_repaint();
    }

    // where the icons end, screen px of the area; without a span the canvas runs from 0 to there (a phone's, made the
    // screen's width, only grows: past it when a Display size step widens the screen)
    setEnd(end) {
        this._end = end;
        if (this._span) {
            this._left = Math.max(0, end - this._span);
            this.set_position(px(this._left), 0);
            this.set_width(px(end + ICONS_TAIL - this._left));
        } else if (TABLET || px(end + ICONS_TAIL) > this.width) {
            this.set_width(px(end + ICONS_TAIL));
        }
        this.queue_repaint();
    }

    // and never past the canvas: an icon would be cut in two
    _fitStart() {
        return Math.max(this._start, this._span ? this._left : -Infinity);
    }

    // where the icons start, the dot's start when some are left out: the notification icons stop short of it
    get left() {
        return fitSystemIcons(this._state, this._end, this._fitStart()).left;
    }

    draw(cr) {
        screenPixels(cr);
        cr.translate(-this._left, 0);
        paintSystemIcons(cr, this._state, this._end, this._centerY, this._fitStart());
        this._drawn = systemIconsKey(this._state);
    }
});

export const StatusBar = GObject.registerClass({
    // the clock's text or the bar's layout changed (contentLine)
    Signals: {'content-changed': {}},
}, class StatusBar extends St.Widget {
    constructor(state, home, cutout) {
        const monitor = Main.layoutManager.primaryMonitor;
        super({
            name: 'vibeosStatusBar',
            reactive: true,
            x: monitor.x,
            y: monitor.y,
            width: monitor.width,
            // the strut is whole logical pixels (39 = 117 px at scale 3, 47 = 117.5 px at 2.5); the bar's content is
            // laid out on 116
            height: Math.ceil(px(BAR_HEIGHT)),
        });
        this._state = state;
        this._home = home;
        this._cutout = cutout;
        this._clockInkX = CLOCK_INK_X;
        this._notificationsEnd = Infinity;  // where the notification icons stop: before a hole in the bar's middle
        this._systemKey = null;             // the system icons' (systemIconsKey), for the notifications' room
        this._notificationCount = 0;        // sources with a non-silent notification
        this._raise = 0;                // how much higher than upright the content sits (turned: LAND_RAISE)

        // black over apps, nothing over the launcher
        this._background = new St.Widget({
            style: 'background-color: black;',
            opacity: 0,
            width: this.width,
            height: this.height,
        });
        this.add_child(this._background);

        this._clock = new Clutter.Text({
            font_name: font(...Type.labelLargeEmphasized),
            color: cogl(Color.white),
        });
        this.add_child(this._clock);
        this._wallClock = new GnomeDesktop.WallClock({time_only: true});
        this._wallClock.connectObject('notify::clock', () => this._syncClock(), this);
        // Settings' "24-hour time" (Date and time), as the lock screen follows it
        this._interface = new Gio.Settings({schema_id: 'org.gnome.desktop.interface'});
        this._interface.connectObject('changed::clock-format', () => this._syncClock(), this);
        this._syncClock();

        this._notifications = new St.Widget({x: 0, y: 0});
        this.add_child(this._notifications);

        this._system = new SystemIcons(state, {span: SYSTEM_SPAN});
        this.add_child(this._system);
        // the notification icons get the room the system icons leave (Android's), less as a LAN or a VPN comes up
        state.connectObject('changed', () => {
            const key = systemIconsKey(state);
            if (key === this._systemKey)
                return;
            this._systemKey = key;
            this._layoutNotifications();
        }, this);

        // turned with the panel: across its whole width, the clock after the hole when it is at the bar's start
        cutout.connectObject('changed', () => this._relayout(), this);
        Main.layoutManager.connectObject('monitors-changed', () => {
            this._relayout();
            this._queueSyncMode();      // the windows on its screen may be others now
        }, this);
        this._relayout();

        this._sources = new Set();
        Main.messageTray.connectObject(
            'source-added', (t, source) => this._addSource(source),
            'source-removed', (t, source) => this._removeSource(source),
            this);
        for (const source of Main.messageTray.getSources())
            this._addSource(source);

        global.display.connectObject(
            'restacked', () => this._queueSyncMode(),
            'in-fullscreen-changed', () => this._queueSyncMode(),
            'notify::focus-window', () => this._queueSyncMode(),
            'window-entered-monitor', () => this._queueSyncMode(),
            'window-left-monitor', () => this._queueSyncMode(),
            this);
        global.window_manager.connectObject(
            'minimize', () => this._queueSyncMode(),
            'unminimize', () => this._queueSyncMode(),
            'map', () => this._queueSyncMode(),
            'destroy', () => this._queueSyncMode(),
            this);
        this._overAppOverride = null;
        this._syncMode();
    }

    // the time in the reference's format: 24 h with a leading zero ("05:09"), or 12 h as Android's status bar has
    // it, without a leading zero or AM/PM ("5:09")
    _syncClock() {
        const now = GLib.DateTime.new_now_local();
        const h24 = this._interface.get_string('clock-format') === '24h';
        this._clock.text = now.format(h24 ? '%H:%M' : '%-I:%M');
        // place the digits' ink, not the text box: digit tops at y 40, the first glyph at x 26
        const ink = inkBox(this._clock);
        this._clock.set_position(px(this._clockInkX) - ink.x, px(CLOCK_INK_TOP - this._raise) - ink.y);
        this._clockInkRight = this._clockInkX + ink.width * SCALE;
        this._layoutNotifications();
        this.emit('content-changed');
    }

    // Upright the hole is at the bar's end (the S10e: the battery ends CUTOUT_GAP before it) or in its middle (the S20
    // FE: the notification icons stop CUTOUT_GAP before it, the battery ends as without one). Turned the bar is lower
    // and runs the panel's whole length, the hole at its start (the clock clears it), at its end (as upright) or on
    // an edge the bar is not on
    _relayout() {
        const m = Main.layoutManager.primaryMonitor;
        if (!m)
            return;
        const turned = TABLET || m.width > m.height;
        const height = turned ? LAND_BAR_HEIGHT : BAR_HEIGHT;
        this._raise = turned ? LAND_RAISE : 0;
        this.set_position(m.x, m.y);
        this.set_size(m.width, Math.ceil(px(height)));
        this._background.set_size(m.width, this.height);
        const hole = this._cutout.rect;
        const W = m.width * SCALE;
        const place = holePlace(hole, W, height);
        this._clockInkX = place === 'start' ? hole[0] + hole[2] + PAD_START : CLOCK_INK_X;
        this._notificationsEnd = place === 'middle' ? hole[0] - CUTOUT_GAP : Infinity;
        this._system.setEnd(systemEnd(hole, W, height));
        this._system.setStart(place === 'middle' ? hole[0] + hole[2] + CUTOUT_GAP : -Infinity);
        this._system.setCenterY(CENTER_Y - this._raise);
        this._syncClock();
    }

    // Where the clock and the system icons are, for a tablet's shade header to draw its own at the same place: the
    // clock's text and font, its ink's start and top, the icons' end and centre line (screen px)
    get contentLine() {
        return {
            clockText: this._clock.text,
            clockFont: this._clock.font_name,
            clockInkX: this._clockInkX,
            clockInkTop: CLOCK_INK_TOP - this._raise,
            systemEnd: this._system.end,
            systemStart: this._system.start,
            centerY: this._system.centerY,
        };
    }

    // The clock and the system icons hidden while a tablet's shade draws them over the bar at the same place: one
    // set drawn over the other would thicken their edges
    setLineHidden(hidden) {
        this._clock.visible = !hidden;
        this._system.visible = !hidden;
    }

    // the bar's height in screen px: 116 upright, 84 turned or on a tablet
    get barHeight() {
        return this._raise ? LAND_BAR_HEIGHT : BAR_HEIGHT;
    }

    // For gestures that move windows (the home gesture): true or false overrides whether the bar draws as over an
    // app (black) or over the launcher (clear); null follows the windows again
    setOverApp(value) {
        this._overAppOverride = value;
        this._syncMode();
    }

    // an app (not the launcher) is on screen under the bar
    get overApp() {
        return !!this._overApp;
    }

    // the camera hole the bar keeps clear of
    get cutout() {
        return this._cutout;
    }

    get clockInkRight() {
        return this._clockInkRight;
    }

    // --- notification icons, one per source with a non-silent notification

    _addSource(source) {
        if (this._sources.has(source))
            return;
        this._sources.add(source);
        source.connectObject(
            'notification-added', () => this._syncNotifications(),
            'notification-removed', () => this._syncNotifications(),
            'notify::icon', () => this._syncNotifications(),
            this);
        this._syncNotifications();
    }

    _removeSource(source) {
        source.disconnectObject(this);
        this._sources.delete(source);
        this._syncNotifications();
    }

    _syncNotifications() {
        this._notifications.destroy_all_children();
        const sources = [...this._sources].filter(s =>
            s.notifications.some(n => n.urgency !== 0 /* LOW: silent */));
        this._notificationCount = sources.length;
        const size = px(NOTIF_GLYPH);
        sources.slice(0, NOTIF_MAX).forEach(source => {
            const icon = notificationIcon(source, size);
            this._notifications.add_child(icon);
        });
        // the dot stands for the sources without an icon (_layoutNotifications shows it)
        this._dot = null;
        if (sources.length > 0) {
            const dot = new Canvas({width: px(DOT_RADIUS * 2), height: px(DOT_RADIUS * 2)});
            dot.draw = (cr, w, h) => {
                cr.arc(w / 2, h / 2, w / 2, 0, 2 * Math.PI);
                cr.setSourceRGBA(1, 1, 1, NOTIF_ALPHA);
                cr.fill();
            };
            this._notifications.add_child(dot);
            this._dot = dot;
        }
        this._layoutNotifications();
    }

    // up to NOTIF_MAX icons after the clock, as many as end before _notificationsEnd, then the dot for the rest
    _layoutNotifications() {
        if (!this._notifications)
            return;
        const x0 = this._clockInkRight + NOTIF_GAP;
        const total = this._notificationCount;
        const right = n => n < total ? x0 + n * NOTIF_PITCH + DOT_RADIUS * 2 : x0 + (n - 1) * NOTIF_PITCH + NOTIF_ICON;
        // before a hole in the bar's middle, and clear of the system icons
        const end = Math.min(this._notificationsEnd, (this._system?.left ?? Infinity) - NOTIF_GAP);
        let shown = Math.min(total, NOTIF_MAX);
        while (shown > 0 && right(shown) > end)
            shown--;
        const centerY = CENTER_Y - this._raise;
        let i = 0;
        for (const child of this._notifications) {
            if (child !== this._dot) {
                child.visible = i < shown;
                child.set_position(px(x0 + i * NOTIF_PITCH + (NOTIF_ICON - NOTIF_GLYPH) / 2),
                    px(centerY - NOTIF_GLYPH / 2));
                i++;
            } else {
                child.visible = shown < total && right(shown) <= end;
                child.set_position(px(x0 + shown * NOTIF_PITCH), px(centerY - DOT_RADIUS));
            }
        }
    }

    // --- over the launcher, over an app, under a fullscreen app

    _queueSyncMode() {
        if (this._syncModeId)
            return;
        this._syncModeId = global.compositor.get_laters().add(Meta.LaterType.BEFORE_REDRAW, () => {
            this._syncModeId = 0;
            this._syncMode();
            return GLib.SOURCE_REMOVE;
        });
    }

    _syncMode() {
        // the windows on its own screen only: a fullscreen game on a plugged-in TV does not hide it on the device's
        // panel, nor does an app there make it black over the launcher
        const here = Main.layoutManager.primaryIndex;
        const workspace = global.workspace_manager.get_active_workspace();
        const apps = workspace.list_windows().filter(w =>
            !w.minimized && !this._home.isHome(w) && w.get_window_type() === Meta.WindowType.NORMAL &&
            w.get_monitor() === here);
        const overApp = this._overAppOverride ?? apps.length > 0;
        // the window in front decides (the one with the focus, else the top of the stack), not any window behind it:
        // Vibe's face stays full screen behind an app opened over it, and that app keeps its bar and the shade's pull
        // (a11y-r9 P1-3)
        const focus = global.display.focus_window;
        const front = apps.includes(focus) ? focus : global.display.sort_windows_by_stacking(apps).at(-1);
        const fullscreen = !!front && front.is_fullscreen();
        // an ease is 1.5-7 ms of the shell's frame here, and this runs on every restack and focus change
        if (overApp !== this._overApp) {
            this._background.ease({
                opacity: overApp ? 255 : 0,
                duration: 200,
                mode: Clutter.AnimationMode.EASE_OUT_QUAD,
            });
        }
        this._overApp = overApp;
        this.visible = !fullscreen;
    }

    destroy() {
        if (this._syncModeId)
            global.compositor.get_laters().remove(this._syncModeId);
        for (const source of this._sources)
            source.disconnectObject(this);
        this._sources.clear();
        Main.messageTray.disconnectObject(this);
        Main.layoutManager.disconnectObject(this);
        this._cutout.disconnectObject(this);
        global.display.disconnectObject(this);
        global.window_manager.disconnectObject(this);
        this._wallClock.disconnectObject(this);
        this._wallClock = null;
        this._interface.disconnectObject(this);
        super.destroy();
    }
});

// Takes the mobile shell's top panel out: hidden, no strut, no fullscreen tracking. Returns the undo.
export function hideShellPanel() {
    const layout = Main.layoutManager;
    const data = layout._trackedActors.find(a => a.actor === layout.panelBox);
    const saved = data ? {affectsStruts: data.affectsStruts, trackFullscreen: data.trackFullscreen} : null;
    if (data) {
        data.affectsStruts = false;
        data.trackFullscreen = false;
    }
    layout.panelBox.hide();
    layout._queueUpdateRegions();
    return () => {
        if (data)
            Object.assign(data, saved);
        layout.panelBox.show();
        layout._updateVisibility();
        layout._queueUpdateRegions();
    };
}

// The mobile shell's own top panel left up (shade-notification-theme "gnome"): the bar ends before a camera hole in
// its top-left or top-right corner (the S10e's), not under it - stock panel.js's own vfunc_allocate lays its three
// boxes out edge to edge in whatever width it is given, ignoring CSS padding entirely, so the only way to keep them
// off the hole is to give the bar itself less width, flush to the side the hole is not on (x_align, set_width()). A
// hole in the middle (the S20 FE's) cannot be dodged that way without splitting panelCenter around it; padded clear
// of it from above instead, the one case stock #panel's fixed CSS height still leaves the bar visibly taller for.
// transparent (stock #panel's own background-color, over St's "transparent" keyword, which it does not take), over
// the launcher the way the status bar it replaces is too. Follows the hole as the panel turns with the phone; a
// side the panel is not along (left, right, bottom here: the panel stays physically on top) does nothing extra,
// matching how a phone's status bar never moves off the top edge either. Hidden under a fullscreen app's own window
// (not the home screen's, fullscreen too, under the panel): matching the status bar it replaces, the only time
// that one hides (CutoutBand). Its own fullscreen tracking (stock layout.js's _init(), trackFullscreen: true) does
// not tell those two apart and would leave it hidden under the home screen as well: turned off here, replaced with
// the narrower check. Returns the undo.
export function padShellPanelForCutout(cutout) {
    const panel = Main.panel;
    const layout = Main.layoutManager;
    const data = layout._trackedActors.find(a => a.actor === layout.panelBox);
    const savedTrackFullscreen = data?.trackFullscreen;
    if (data)
        data.trackFullscreen = false;
    layout.panelBox.show();
    const savedXAlign = panel.x_align;
    const fullscreenApp = () => {
        const win = global.display.focus_window;
        return !!win && win.is_fullscreen() && win.get_window_type() === Meta.WindowType.NORMAL &&
            win.get_monitor() === layout.primaryIndex;
    };
    const watch = win => win.connectObject('notify::fullscreen', sync, panel);
    const sync = () => {
        layout.panelBox.visible = !fullscreenApp();
        const m = layout.primaryMonitor;
        const [x, y, w, h] = cutout.upright;
        let style = 'background-color: rgba(0, 0, 0, 0);';
        panel.x_align = savedXAlign;
        panel.set_width(-1);
        if (w > 0 && h > 0 && cutout.side === 'top' && m) {
            if (x >= SCREEN_W / 2) {
                panel.x_align = Clutter.ActorAlign.START;
                panel.set_width(m.width - Math.ceil(px(SCREEN_W - x)));
            } else if (x + w <= SCREEN_W / 2) {
                panel.x_align = Clutter.ActorAlign.END;
                panel.set_width(m.width - Math.ceil(px(x + w)));
            } else {
                style += ` padding-top: ${Math.ceil(px(y + h))}px;`;
            }
        }
        panel.set_style(style);
        layout._queueUpdateRegions();
    };
    cutout.connectObject('changed', sync, panel);
    global.display.connectObject('notify::focus-window', sync, 'window-created', (_d, win) => watch(win), panel);
    for (const win of global.display.list_all_windows())
        watch(win);
    sync();
    return () => {
        cutout.disconnectObject(panel);
        global.display.disconnectObject(panel);
        for (const win of global.display.list_all_windows())
            win.disconnectObject(panel);
        panel.set_style(null);
        panel.set_width(-1);
        panel.x_align = savedXAlign;
        if (data)
            data.trackFullscreen = savedTrackFullscreen;
        layout.panelBox.show();
        layout._updateVisibility();
        layout._queueUpdateRegions();
    };
}
