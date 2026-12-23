// Where the parts of the shade go, for the screen as it is turned now. Screen px (3 to a dp).
//
// A tablet's (a smallest width of 600 dp or more): turned sideways the shade is split: the quick settings fill the left
// half (the brightness and volume rows, every tile, the footer at the bottom) and the notifications sit in a rounded
// panel on the right half, under a header row that spans the screen; a second pull adds nothing. Upright it is one
// centred column 640 dp wide: two rows of tiles over the notification panel, and the rest of the quick settings on a
// second pull, which takes the panel down off the screen.
//
// A phone's: the header row on the status bar's line, two rows of two large tiles under it, and the notification
// panel under them across the screen, its cards 16 dp in from its sides. The second pull takes the panel down off the
// screen and shows the rest: a big clock with the date under it, the carrier and the icons at the right, the brightness
// row, the large tiles in two columns, the small ones in four, and the settings and power buttons at the bottom right.
// Turned sideways a phone's shade is two pages side by side, which a sideways swipe moves between (shadepages.js): the
// quick settings, which the pull opens on, in a column 82 % of the screen's width that scrolls (the power and settings
// buttons at its top right, the first four tiles large in a row, the others in a card of round toggles, a card with
// the brightness and volume rows beside the media card); and the notifications, their cards in a column 60 % wide
// under a big clock and the date, Notification settings and Clear all at the bottom. Both keep clear of a cutout at
// either end and of the gesture handle at the bottom.
import {HEIGHT, SCREEN_W, TABLET, WIDTH} from './units.js';

const DP = 3;
const COLUMN_W = 640 * DP;              // upright: the shade's column
const COLUMN_MARGIN = 16 * DP;          // ... and its least margin on a narrow tablet
const PANEL_RADIUS = 32 * DP;
const ROW_INSET_LAND = 16 * DP;         // the cards' inset in the notification panel, at its top and its sides
const ROW_INSET_PORT = 40 * DP;
const ROW_END_INSET = 16 * DP;          // the stack scrolls to end this far above the panel's bottom
const AUTO_SIZE = 52 * DP;              // the auto-brightness button
const VOLUME_ROW = 60 * DP;             // the volume row under the brightness one, and the tiles that far down
const AUTO_GAP = 13 * DP;               // between the track and the button
const FOOTER_PITCH = 48 * DP;           // between the footer's buttons

// a phone's
const PHONE_SIDE = 16 * DP;             // the tiles' and the cards' margin on each side
const PHONE_TILE_GAP = 8 * DP;          // between tiles, across and down
const PHONE_TILE_PITCH = 80 * DP;       // a row of tiles and the gap under it
const PHONE_PANEL_GAP = 24 * DP;        // from the second row of tiles to the notification panel
const PHONE_TRAVEL = 2190;              // the finger's way that opens the shade
const PHONE_GRID_TOP = 214 * DP;        // all the quick settings: the first row of tiles
const PHONE_BRIGHTNESS_CY = 174 * DP;
const PHONE_FOOTER_UP = 52 * DP;        // the settings and power buttons' centre above the screen's bottom
const PHONE_POWER_END = 36 * DP;        // ... the power button's centre from the column's end
const PHONE_FOOTER_PITCH = 48 * DP;
const PHONE_CLOCK_INK_TOP = 54 * DP;    // the big clock's digits
const PHONE_DATE_INK_TOP = 99 * DP;     // the date under it
const PHONE_DATE_GAP = 13 * DP;         // first pull: the date this far past the clock's digits
const PHONE_CARRIER_END = 21 * DP;      // the carrier's end from the column's end, and its top
const PHONE_CARRIER_INK_TOP = 63 * DP;
const PHONE_ICONS_END = 22 * DP;        // the system icons' end from the column's end, and their centre line
const PHONE_ICONS_CY = 103 * DP;
const PHONE_FOOTER_PILL_Y = 12 * DP;    // the notification footer's buttons: their top under the last card,
const PHONE_FOOTER_PILL_H = 48 * DP;    // ... and their height

// The Material look (Settings > Home screen > Themes > Top shade: Material): Android's own shade, measured on a POCO X3
// NFC with LineageOS 24 (1080 x 2400, 2.5 px to a dp; its status bar 39.2 dp, the S10e's 38.7). Its first pull is
// the same as above; all the quick settings sit higher: the big clock's digits from 44.8 dp (112 px) to 71.2, the date
// under them at 86 dp, the carrier at 54.4 dp and 21.6 dp from the end, the icons' centre line at 89.8 dp and their end
// 16.8 dp from the screen's, the brightness row's centre at 167 dp, the first row of tiles at 207.2 dp.
const MATERIAL_CLOCK_INK_TOP = 44.8 * DP;
const MATERIAL_DATE_INK_TOP = 86 * DP;
const MATERIAL_CARRIER_END = 21.6 * DP;
const MATERIAL_CARRIER_INK_TOP = 54.4 * DP;
const MATERIAL_ICONS_END = 16.8 * DP;
const MATERIAL_ICONS_CY = 89.8 * DP;
const MATERIAL_BRIGHTNESS_CY = 167 * DP;
const MATERIAL_GRID_TOP = 207.2 * DP;

// a phone's turned sideways: its two pages
const LAND_COLUMN = 0.82;               // the quick settings' column, of the screen's width
const LAND_ROWS = 0.6;                  // the notifications' column
const LAND_SIDE = 16 * DP;              // the least margin either side, past a cutout
const LAND_ACTIONS_CY = 26 * DP;        // the settings and power buttons' centre line
const LAND_ACTION_PITCH = 48 * DP;      // ... between them
const LAND_ACTION_END = 20 * DP;        // ... the power button's centre from the column's end, as upright
const LAND_TOP = 52 * DP;               // the first row of tiles
const LAND_GAP = 8 * DP;                // between tiles and cards, across and down
const LAND_TOGGLE = 52 * DP;            // a toggle in the toggles card, square
const LAND_CARD_PAD = 12 * DP;          // in from a card's edges
const LAND_BOTTOM = 24 * DP;            // over the screen's bottom: the gesture handle's room
const LAND_CLOCK_INK_TOP = 22 * DP;     // the notifications page: the clock's digits
const LAND_STACK_TOP = 64 * DP;         // ... the first card
const LAND_FOOTER_H = 44 * DP;          // ... Notification settings and Clear all

// A phone's in HyperOS's way (Settings > Home screen > Themes > Top shade: MIUI), upright: two pages, not one shade.
// A pull from the left half of the status bar opens the notifications, from the right half the quick settings (the
// control center), and neither has the other beside it. Measured on a POCO X3 NFC (1080 x 2400): the notifications'
// clock's digits start 98 dp below the top... in screen px: 196, the date under them, the first card at 448, the
// cards 40 px in from the sides, a round clear button at the bottom, its centre 176 px above the screen's end.
const MIUI_SIDE = 40;                   // the cards' margin on each side
const MIUI_CLOCK_INK_TOP = 190;         // the big clock's digits
const MIUI_STACK_TOP = 440;             // the first card
const MIUI_CLEAR = 140;                 // the round clear button's size
const MIUI_CLEAR_UP = 176;              // its centre above the screen's end
const MIUI_QS_SIDE = 40;                // the control center's margin
const MIUI_QS_TOP = 280;                // its first row of tiles, 76 px under the header's line
const MIUI_QS_GAP = 40;                 // between tiles and cards, across and down
const MIUI_TOGGLE = 190;                // a round toggle
const MIUI_CARRIER_INK_TOP = 126;       // the control center's carrier (under the camera's hole), the date and the icons
const MIUI_DATE_INK_TOP = 188;
const MIUI_ICONS_CY = 204;
const MIUI_ACTIONS_UP = 150;            // the edit, settings and power buttons' centre line above the screen's end

function phoneMiuiShade(barHeight) {
    const W = WIDTH, H = HEIGHT;
    const rowsW = W - 2 * MIUI_SIDE;
    const clearY = H - MIUI_CLEAR_UP - MIUI_CLEAR / 2;
    const qsW = W - 2 * MIUI_QS_SIDE;
    return {
        phone: true,
        landscape: false,
        pages: true,
        miui: true,
        width: W,
        height: H,
        travel: H - barHeight,
        qsTravel: 0,
        // the date at the left of the line under the carrier's, the icons at its right (no clock: the status bar's is
        // gone from the page)
        header: {
            miui: true,
            width: W,
            height: barHeight,
            dateGap: PHONE_DATE_GAP,
            clockX: MIUI_QS_SIDE,
            clockInkTop: PHONE_CLOCK_INK_TOP,
            dateX: MIUI_QS_SIDE,
            dateInkTop: MIUI_DATE_INK_TOP,
            carrierEnd: W - MIUI_QS_SIDE,
            carrierInkTop: MIUI_CARRIER_INK_TOP,
            iconsEnd: W - MIUI_QS_SIDE,
            iconsCY: MIUI_ICONS_CY,
        },
        qs: {
            left: MIUI_QS_SIDE, width: qsW, gap: MIUI_QS_GAP, top: MIUI_QS_TOP, end: H - MIUI_ACTIONS_UP - 60,
            viewTop: MIUI_QS_TOP - MIUI_QS_GAP,
            large: 2, perRow: 4, toggle: MIUI_TOGGLE, cardPad: LAND_CARD_PAD, levelsFull: true, noMedia: true,
            autoSize: AUTO_SIZE, autoGap: AUTO_GAP,
            // at the bottom: the camera's hole is at the top right, and HyperOS has nothing there but its own icons
            actionsCY: H - MIUI_ACTIONS_UP, powerCX: W - MIUI_QS_SIDE - LAND_ACTION_END,
            settingsCX: W - MIUI_QS_SIDE - LAND_ACTION_END - LAND_ACTION_PITCH,
            editCX: W - MIUI_QS_SIDE - LAND_ACTION_END - 2 * LAND_ACTION_PITCH,
        },
        panel: {x: 0, top: barHeight, width: W, height: H, radius: PANEL_RADIUS, roundBottom: false},
        rows: {
            top: 0, left: MIUI_SIDE, width: rowsW, end: clearY - MIUI_QS_GAP, scrollEnd: clearY - MIUI_QS_GAP,
            clipX: 0, clipW: W, translucent: true, pinnedFooter: true,
        },
        notifications: {
            miui: true, left: MIUI_SIDE, width: rowsW, clockInkTop: MIUI_CLOCK_INK_TOP, stackTop: MIUI_STACK_TOP,
            footerY: clearY, footerH: MIUI_CLEAR, clearSize: MIUI_CLEAR,
        },
    };
}

// The shade's layout: a tablet's, or a phone's whose header row is the status bar's line, @barHeight tall. @insets:
// how far a cutout reaches in from each edge (cutout.js), which a phone's sideways pages keep clear of. @miui: the
// Top shade theme is HyperOS's (an upright phone's two pages); @material: Android's (an upright phone's, material:
// true; a tablet and a phone turned sideways keep their own)
export function shadeLayout(barHeight, insets = null, miui = false, material = false) {
    if (TABLET)
        return tabletShade();
    if (WIDTH > HEIGHT)
        return phoneLandShade(barHeight, insets ?? {top: 0, right: 0, bottom: 0, left: 0});
    return miui ? phoneMiuiShade(barHeight) : phoneShade(barHeight, material);
}

function tabletShade() {
    const W = WIDTH, H = HEIGHT;
    // the header row across the top: the clock, the date and the icons on the status bar's line (qs.js), the rest of
    // the shade under it
    const header = {width: W, height: 56 * DP};

    if (W > H) {
        const left = 40 * DP, width = W / 2 - 2 * left;
        const panel = {x: W / 2, top: 56 * DP, right: W - 24 * DP, bottom: H - 40 * DP};
        const powerCX = left + width - 20 * DP;
        return {
            landscape: true,
            width: W,
            height: H,
            travel: 300 * DP,
            qsTravel: 0,
            header,
            qs: {
                left, width, trackEnd: left + width - AUTO_SIZE - AUTO_GAP, autoSize: AUTO_SIZE,
                qqsRows: 0, qqsTop: 160 * DP + VOLUME_ROW, gridTop: 160 * DP + VOLUME_ROW, brightnessCY: 120 * DP,
                volumeCY: 120 * DP + VOLUME_ROW,
                footerCY: H - 60 * DP, powerCX, settingsCX: powerCX - FOOTER_PITCH,
            },
            panel: {...panel, width: panel.right - panel.x, height: panel.bottom - panel.top, radius: PANEL_RADIUS,
                roundBottom: true},
            rows: {
                top: ROW_INSET_LAND,
                left: panel.x + ROW_INSET_LAND,
                width: panel.right - panel.x - 2 * ROW_INSET_LAND,
                end: panel.bottom,
                scrollEnd: panel.bottom - ROW_END_INSET,
                clipX: panel.x,
                clipW: panel.right - panel.x,
                fitPanel: true,
            },
        };
    }

    const columnW = Math.min(COLUMN_W, W - 2 * COLUMN_MARGIN);
    const columnX = (W - columnW) / 2;
    const left = columnX + ROW_INSET_PORT, width = columnW - 2 * ROW_INSET_PORT;
    const powerCX = left + width + 4 * DP;
    return {
        landscape: false,
        width: W,
        height: H,
        travel: 300 * DP,
        qsTravel: 400 * DP,
        header,
        qs: {
            left, width, trackEnd: left + width - AUTO_SIZE - AUTO_GAP, autoSize: AUTO_SIZE,
            qqsRows: 2, qqsTop: 56 * DP, gridTop: 152 * DP + VOLUME_ROW, brightnessCY: 112 * DP,
            volumeCY: 112 * DP + VOLUME_ROW,
            footerCY: H - 62 * DP, powerCX, settingsCX: powerCX - FOOTER_PITCH,
        },
        panel: {x: columnX, top: 248 * DP, width: columnW, height: H, radius: PANEL_RADIUS, roundBottom: false},
        rows: {top: ROW_INSET_PORT, left, width, end: H, scrollEnd: H - ROW_END_INSET, clipX: columnX, clipW: columnW,
            fitPanel: true},
    };
}

function phoneShade(barHeight, material = false) {
    const W = WIDTH, H = HEIGHT;
    const m = (vibeos, android) => material ? android : vibeos;
    const columnW = Math.min(W, SCREEN_W);
    const columnX = (W - columnW) / 2, columnEnd = columnX + columnW;
    const left = columnX + PHONE_SIDE, width = columnW - 2 * PHONE_SIDE;
    const qqsTop = barHeight;
    const panelTop = qqsTop + 2 * PHONE_TILE_PITCH - PHONE_TILE_GAP + PHONE_PANEL_GAP;
    const powerCX = columnEnd - PHONE_POWER_END;
    return {
        phone: true,
        landscape: false,
        ...material ? {material: true} : {},
        width: W,
        height: H,
        travel: PHONE_TRAVEL,
        qsTravel: H - panelTop,
        header: {
            width: W,
            height: barHeight,
            dateGap: PHONE_DATE_GAP,
            // all the quick settings: the big clock's start and the top of its digits, the date's, the carrier's end
            // and top, and the icons' end and centre line
            clockX: left,
            clockInkTop: m(PHONE_CLOCK_INK_TOP, MATERIAL_CLOCK_INK_TOP),
            dateX: left,
            dateInkTop: m(PHONE_DATE_INK_TOP, MATERIAL_DATE_INK_TOP),
            carrierEnd: columnEnd - m(PHONE_CARRIER_END, MATERIAL_CARRIER_END),
            carrierInkTop: m(PHONE_CARRIER_INK_TOP, MATERIAL_CARRIER_INK_TOP),
            iconsEnd: columnEnd - m(PHONE_ICONS_END, MATERIAL_ICONS_END),
            iconsCY: m(PHONE_ICONS_CY, MATERIAL_ICONS_CY),
        },
        qs: {
            left, width, gap: PHONE_TILE_GAP, pitch: PHONE_TILE_PITCH, columns: 2, smallColumns: 4,
            trackEnd: left + width - AUTO_SIZE - AUTO_GAP, autoSize: AUTO_SIZE,
            qqsRows: 2, qqsTop, gridTop: m(PHONE_GRID_TOP, MATERIAL_GRID_TOP),
            brightnessCY: m(PHONE_BRIGHTNESS_CY, MATERIAL_BRIGHTNESS_CY),
            footerCY: H - PHONE_FOOTER_UP, powerCX, settingsCX: powerCX - PHONE_FOOTER_PITCH,
            // the edit mode's pencil at the column's start, as the power button is at its end
            editCX: columnX + PHONE_POWER_END,
        },
        panel: {x: columnX, top: panelTop, width: columnW, height: H, radius: PANEL_RADIUS, roundBottom: false},
        rows: {
            top: PHONE_SIDE, left, width, end: H, scrollEnd: H - ROW_END_INSET, clipX: columnX, clipW: columnW,
            // translucent cards over the blurred screen, and the footer's taller buttons
            translucent: true, footerPillY: PHONE_FOOTER_PILL_Y, footerPillH: PHONE_FOOTER_PILL_H,
        },
    };
}

// A phone's turned sideways: the pages (pages: true). The pull is the screen's height under the status bar, with no
// second one. qs: the quick settings' column; notifications: the clock, the cards' column and the pinned buttons.
// rows: the stack's frame, which ends over those buttons and is cut to the whole screen's width, so a card swiped
// away goes off its side.
function phoneLandShade(barHeight, insets) {
    const W = WIDTH, H = HEIGHT;
    const side = Math.max(insets.left, insets.right) + LAND_SIDE;
    const columnW = Math.min(Math.round(W * LAND_COLUMN), W - 2 * side);
    const columnX = (W - columnW) / 2, columnEnd = columnX + columnW;
    const rowsW = Math.min(Math.round(W * LAND_ROWS), columnW);
    const rowsX = (W - rowsW) / 2;
    const footerY = H - LAND_BOTTOM - LAND_FOOTER_H;
    const powerCX = columnEnd - LAND_ACTION_END;
    return {
        phone: true,
        landscape: true,
        pages: true,
        width: W,
        height: H,
        travel: H - barHeight,
        qsTravel: 0,
        // the upright header's places, for its clock and icons while it is not shown (qs.js)
        header: {
            width: W,
            height: barHeight,
            dateGap: PHONE_DATE_GAP,
            clockX: columnX,
            clockInkTop: PHONE_CLOCK_INK_TOP,
            dateX: columnX,
            dateInkTop: PHONE_DATE_INK_TOP,
            carrierEnd: columnEnd,
            carrierInkTop: PHONE_CARRIER_INK_TOP,
            iconsEnd: columnEnd,
            iconsCY: PHONE_ICONS_CY,
        },
        qs: {
            left: columnX, width: columnW, gap: LAND_GAP, top: LAND_TOP, end: H - LAND_BOTTOM,
            // the scroll cuts the column under the buttons
            viewTop: LAND_TOP - LAND_GAP,
            large: 4, perRow: 8, toggle: LAND_TOGGLE, cardPad: LAND_CARD_PAD,
            autoSize: AUTO_SIZE, autoGap: AUTO_GAP,
            actionsCY: LAND_ACTIONS_CY, powerCX, settingsCX: powerCX - LAND_ACTION_PITCH,
            editCX: powerCX - 2 * LAND_ACTION_PITCH,
        },
        panel: {x: 0, top: barHeight, width: W, height: H, radius: PANEL_RADIUS, roundBottom: false},
        rows: {
            top: 0, left: rowsX, width: rowsW, end: footerY - LAND_GAP, scrollEnd: footerY - LAND_GAP,
            clipX: 0, clipW: W, translucent: true, pinnedFooter: true,
        },
        notifications: {
            left: rowsX, width: rowsW, clockInkTop: LAND_CLOCK_INK_TOP, stackTop: LAND_STACK_TOP,
            footerY, footerH: LAND_FOOTER_H,
        },
    };
}
