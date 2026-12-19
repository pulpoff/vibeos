// Where a tablet's app window goes once it is a window of its own (freewindows.js): its first size and place, its
// limits, and where it goes when the screen turns. Pure functions of rectangles ({x, y, width, height}, logical
// pixels), so that tests/free-geometry.js can check them without a shell; `unit` is logical pixels per dp (units.js
// dp(1), 1 on VibeOS, where the scale is the density).
//
// The smallest a window gets (the owner, 12-18, on the Mi Pad: "it should be window", one clearly smaller than the
// screen whichever way it is turned) is 360 dp wide, a phone's width, where the app has its phone layout (libvibeos's
// VibeosLayout classes a window of its own by its own size), and 400 dp tall: a little over half of the 728 dp a window
// has sideways on a 1280x800 dp tablet. Every VibeOS app takes it (the least heights measured on the desk, 12-18: 300
// dp for most, Software 316, Clock 371); below its natural height an app's pages scroll. Android's own minimum is
// 386x352 dp (WMShell desktop_mode_minimum_window_*). It was the S10e's app area, 360x721 (12-17), which turned
// sideways left a window 19 dp to move or resize up and down: its bottom stayed at the screen's.
export const MIN_W = 360;
export const MIN_H = 400;
// A window is kept where it can be taken hold of again (Android's DesktopModeWindowDecoration.calculateValidDragArea,
// with the header VibeOS's apps have, 64 dp, not Android's 40): its header wholly inside the work area from top to
// bottom, and at least 96 dp of it across on the screen (two of Android's 48 dp touch targets).
export const HEADER = 64;
export const KEEP_ACROSS = 96;
// a new window is kept this far in from the sides, and one opened where another is, moved on by this much (Android's
// cascade, DesktopTaskPosition.kt)
export const MARGIN = 16;
export const CASCADE = 48;

// Mutter's gravities (Meta.Gravity), for which edges a resize keeps where they are
export const Gravity = {NONE: 0, NORTH_WEST: 1, NORTH: 2, NORTH_EAST: 3, WEST: 4, CENTER: 5, EAST: 6, SOUTH_WEST: 7,
    SOUTH: 8, SOUTH_EAST: 9, STATIC: 10};

const clamp = (v, lo, hi) => Math.max(lo, Math.min(hi, v));

// the smallest window there is room for in `area`
export function minSize(area, unit = 1) {
    return [Math.min(Math.round(MIN_W * unit), area.width), Math.min(Math.round(MIN_H * unit), area.height)];
}

export function orientation(area) {
    return area.width >= area.height ? 'landscape' : 'portrait';
}

// A new window: wider than tall, whichever way the tablet is turned (the owner, 12-17: "a new window on a tablet opens
// in landscape"), centred in the work area, smaller than it both ways (Android's is 75 % of the display,
// DesktopModeUtils.kt DESKTOP_MODE_INITIAL_BOUNDS_SCALE): 75 % of the work area's width, at least the minimum height
// plus one, at most the work area less MARGIN each side; 3:4 of that tall, at most 75 % of the work area's height,
// within the minimum and one less than the width. Where the work area has room for it with a cascade's step above and
// below, it is at least TABLET_SIDE tall and 16:15 of that wide, so that the app keeps the tablet's layout it had full
// screen (libvibeos classes a window of its own by its smallest side: under 600 dp a phone's, Settings one pane, Files
// without its places; measured on the desk 12-18); the user can make it smaller. Turned sideways on a 1280x728 dp work
// area that is 960x600; upright on 800x1208, 640x600.
export const TABLET_SIDE = 600;     // libvibeos's VIBEOS_TABLET_MIN_WIDTH
export function defaultRect(area, unit = 1, others = []) {
    const [minW, minH] = minSize(area, unit);
    const margin = Math.round(MARGIN * unit);
    const most = Math.max(minW, area.width - 2 * margin);
    // upright, where 75 % of the width is not wider than the minimum height, as wide as it goes
    const share = Math.round(area.width * 0.75);
    let width = Math.min(Math.max(share > minH ? share : most, minW), most, area.width);
    let tall = Math.min(Math.round(width * 3 / 4), Math.round(area.height * 0.75));
    const side = Math.round(TABLET_SIDE * unit);
    if (area.height >= side + 2 * Math.round(CASCADE * unit) && most > side) {
        tall = Math.max(tall, side);
        width = Math.min(most, Math.max(width, Math.round(tall * 16 / 15)));
    }
    const height = clamp(tall, minH, Math.max(minH, Math.min(width - 1, area.height)));
    let rect = {
        x: area.x + Math.round((area.width - width) / 2),
        y: area.y + Math.round((area.height - height) / 2),
        width, height,
    };
    return cascade(rect, area, unit, others);
}

// moved on by CASCADE from any window of `others` that is where it would be (within half of that): down as far as
// the work area has room, across back to its left when it would leave it
export function cascade(rect, area, unit = 1, others = []) {
    const step = Math.round(CASCADE * unit);
    const near = r => Math.abs(r.x - rect.x) < step / 2 && Math.abs(r.y - rect.y) < step / 2;
    for (let i = 0; i < 20 && others.some(near); i++) {
        let x = rect.x + step;
        if (x + rect.width > area.x + area.width)
            x = area.x;
        const y = Math.max(area.y, Math.min(rect.y + step, area.y + area.height - rect.height));
        rect = {...rect, x, y};
    }
    return rect;
}

// the edges a resize with `gravity` keeps where they are: for each axis 'start' (left, top), 'end' (right, bottom) or
// null for neither (a resize from the bottom centre keeps its width: gravity NORTH)
function kept(gravity) {
    const G = Gravity;
    const h = [G.NORTH_WEST, G.WEST, G.SOUTH_WEST].includes(gravity) ? 'start'
        : [G.NORTH_EAST, G.EAST, G.SOUTH_EAST].includes(gravity) ? 'end' : null;
    const v = [G.NORTH_WEST, G.NORTH, G.NORTH_EAST].includes(gravity) ? 'start'
        : [G.SOUTH_WEST, G.SOUTH, G.SOUTH_EAST].includes(gravity) ? 'end' : null;
    return [h, v];
}

// One axis of a resize: [start, length] with the edge `keep` kept, the other stopping at the work area's edge
// ([lo, hi]), the length within [least, most].
function resizeAxis(start, length, keep, lo, hi, least, most) {
    let end = start + length;
    if (keep === 'start' && end > hi && start < hi)
        end = hi;
    else if (keep === 'end' && start < lo && end > lo)
        start = lo;
    length = clamp(end - start, least, most);
    return keep === 'end' ? [end - length, length] : [start, length];
}

// Where a window of its own may be: `rect` as mutter proposes it, `resize` true for the user's resize of it (a handle,
// mutter's resize keys), with `gravity` the edges it keeps.
//   - its size: no smaller than the minimum, no bigger than the work area; a resize stops where its moving edge meets
//     the work area's edge, the edges it keeps kept;
//   - its place: its header inside the work area from top to bottom, KEEP_ACROSS of it on the screen across.
// `move` true for a move proper (the user's, by its header): its place only. A move carries the size the window has
// on the screen, which can be older than one already asked of the app (mutter's move of a window the user just took
// out of full screen still carries the full screen's size), and a size put right in a move is a resize that undoes it.
// `minHeight`: a least height other than the phone's (the on-screen keyboard's fit: freewindows.js fitAboveKeys).
export function constrain(rect, area, unit = 1, {resize = false, move = false, gravity = Gravity.NORTH_WEST,
    minHeight = null} = {}) {
    let [minW, minH] = minSize(area, unit);
    if (minHeight !== null)
        minH = Math.min(minH, minHeight);
    let {x, y, width, height} = rect;
    if (resize) {
        const [h, v] = kept(gravity);
        [x, width] = resizeAxis(x, width, h, area.x, area.x + area.width, minW, area.width);
        [y, height] = resizeAxis(y, height, v, area.y, area.y + area.height, minH, area.height);
    } else if (!move) {
        width = clamp(width, minW, area.width);
        height = clamp(height, minH, area.height);
    }
    const across = Math.min(Math.round(KEEP_ACROSS * unit), width);
    x = clamp(x, area.x - width + across, area.x + area.width - across);
    y = clamp(y, area.y, Math.max(area.y, area.y + area.height - Math.round(HEADER * unit)));
    return {x, y, width, height};
}

// `rect` wholly in the work area: its size within the minimum and the area, its place where all of it is on the
// screen (the turn's: the critic's W8). A window larger than the area (an app's own least size) keeps its top left at
// the area's.
export function fit(rect, area, unit = 1) {
    const [minW, minH] = minSize(area, unit);
    const width = clamp(rect.width, minW, area.width), height = clamp(rect.height, minH, area.height);
    return {
        x: Math.max(area.x, Math.min(rect.x, area.x + area.width - width)),
        y: Math.max(area.y, Math.min(rect.y, area.y + area.height - height)),
        width, height,
    };
}

// The window's place on a work area that changed (the tablet turned, a status bar's height): the one it had last on a
// work area of that orientation if there is one, else the same share of the new work area as of the old one; wholly
// in the new area (fit).
export function moved(rect, from, to, unit = 1, before = null) {
    if (before)
        return fit(before, to, unit);
    const sx = to.width / from.width, sy = to.height / from.height;
    return fit({
        x: to.x + Math.round((rect.x - from.x) * sx),
        y: to.y + Math.round((rect.y - from.y) * sy),
        width: Math.round(rect.width * sx),
        height: Math.round(rect.height * sy),
    }, to, unit);
}

// A window's own rect as the on-screen keys go (freewindows.js unfitFromKeys): `own`, the one it had before they came
// (the fit only took its bottom up to them, and its place up as far as that needed), at its place now if something
// other than the fit moved it while they were up (`fitted`: where the fit put it; `now`: where it is). An app cannot
// move its own window, nor the user without a grab (which ends the fit first): the shell or a test's script did, and
// that place is kept (the Mi Pad, 12-19: a terminal put back by the test while the keys were up went back where it had
// been as they went, and the double tap aimed at it hit the launcher). Its size is its own: the size an app takes
// under the keys (larger than the fit's, for a least size of its own) is no change of the user's.
export function ownAfterKeys(own, fitted, now) {
    if (now.x === fitted.x && now.y === fitted.y)
        return {...own};
    return {x: now.x, y: now.y, width: own.width, height: own.height};
}

// The windows' rects kept across starts (freewindows.js Memory): {app id: {orientation: {rect, area}}}, written as
// {version: MEMORY_VERSION, rects}. Rects kept under other rules are forgotten: 12-17's (no version) were all at least
// the phone's 721 dp tall, a window's bottom at the screen's sideways.
export const MEMORY_VERSION = 2;
export function memoryFrom(text) {
    try {
        const data = JSON.parse(text);
        return data?.version === MEMORY_VERSION && data.rects && typeof data.rects === 'object' &&
            !Array.isArray(data.rects) ? data.rects : {};
    } catch {
        return {};
    }
}

export function memoryText(rects) {
    return JSON.stringify({version: MEMORY_VERSION, rects});
}

// whether `point` ({x, y}) is in `rect`
export function inside(rect, point) {
    return point.x >= rect.x && point.x < rect.x + rect.width && point.y >= rect.y && point.y < rect.y + rect.height;
}

// The resize handles of a window of its own at `rect`: {op, rect}, op 'sw', 's' or 'se', the rect where a drag
// takes it. Their marks are drawn just outside the window's bottom corners and under its bottom edge's middle
// (freewindows.js, MARK_OUT); each target is a square of HANDLE dp (Android's touch corners, DragResizeWindowGeometry:
// 48 dp centred on the corner) and more, reaching OUTER dp out from the corner and INNER dp in, so that a 48 dp square
// round the mark is in it; the bottom centre's is CENTRE_W wide (the owner's own handle; Android has none). A touch
// there that does not move stays the app's (freewindows.js), a tap on the button in the corner included.
//
// The gesture bar's strip at the screen's bottom (`floor`, its top) is always the system's, Home. The handles and
// their marks are where the window's bottom edge is, wherever the window is, and only there: a window moved down so
// far that MARK_ROOM under its bottom edge is not above the strip (its edge in the strip, or under the screen) has
// none, and nothing of its frame is drawn at the screen's bottom (the owner, 12-18: "on bottom it should not show the
// frame elements"); moved up again, it has them. The shell keeps that room under every window it places or resizes
// (freewindows.js freeArea). (12-17's "Handles move up" drew them inside a window whose bottom was near the strip:
// over the app, at the screen's bottom, while the window went on under it.)
export const HANDLE = 48;
export const OUTER = 36;
export const INNER = 28;
export const CENTRE_W = 96;
export const MARK_OUT = 5;
export const MARK_ARM = 16;     // a corner mark's arms (an L), from MARK_OUT beyond the corner
export const MARK_ROOM = 12;    // under a window's bottom edge, for its marks (MARK_OUT and their stroke), dp

// whether the window at `rect` has its handles: MARK_ROOM under its bottom edge above `floor`
export function hasHandles(rect, unit = 1, floor = Infinity) {
    return rect.y + rect.height + Math.round(MARK_ROOM * unit) <= floor;
}

export function handles(rect, unit = 1, floor = Infinity) {
    if (!hasHandles(rect, unit, floor))
        return [];
    const out = Math.round(OUTER * unit), inn = Math.round(INNER * unit);
    const right = rect.x + rect.width, bottom = rect.y + rect.height;
    const size = out + inn;
    const end = Math.min(bottom + out, floor);
    const top = bottom - inn;
    const list = [
        {op: 'sw', rect: {x: rect.x - out, y: top, width: size, height: end - top}},
        {op: 'se', rect: {x: right - inn, y: top, width: size, height: end - top}},
    ];
    // between the corners' (not on a window too narrow for it)
    const cw = Math.min(Math.round(CENTRE_W * unit), Math.max(0, rect.width - 2 * inn));
    if (cw > 0) {
        const cx = rect.x + Math.round(rect.width / 2);
        list.push({op: 's', rect: {x: cx - Math.round(cw / 2), y: top, width: cw, height: end - top}});
    }
    return list;
}

// The parts of the handles (handles()) outside the window at `rect`, between `left` and `right` (the screen's sides
// less the Back gesture's edges), and on no app's window under it (`under`, their frames): {op, rect}. There the
// shell puts pads of its own (freewindows.js Decor), so that a touch on nothing else, or on the launcher, is the
// resize's. A touch on another app's window is that window's, as GNOME's click to focus has it, the handles there
// or not (the owner, 12-19: "just like normal windows in gnome with focus switching with tap on another window
// content"): mutter raises it, gives it the focus and the app has the touch. Inside the window the handles' parts
// are its own, where a tap stays the app's.
export function handlePads(rect, unit = 1, floor = Infinity, left = -Infinity, right = Infinity, under = []) {
    let pads = [];
    for (const h of handles(rect, unit, floor)) {
        for (const p of outside(h.rect, rect)) {
            const x0 = Math.max(p.x, left), x1 = Math.min(p.x + p.width, right);
            if (x1 > x0 && p.height > 0)
                pads.push({op: h.op, rect: {x: x0, y: p.y, width: x1 - x0, height: p.height}});
        }
    }
    for (const w of under)
        pads = pads.flatMap(p => outside(p.rect, w).map(r => ({op: p.op, rect: r})));
    return pads.filter(p => p.rect.width > 0 && p.rect.height > 0);
}

// `a` less `r`: the bands of it above, below, left and right of their overlap
function outside(a, r) {
    const ax1 = a.x + a.width, ay1 = a.y + a.height;
    const ix0 = Math.max(a.x, r.x), iy0 = Math.max(a.y, r.y);
    const ix1 = Math.min(ax1, r.x + r.width), iy1 = Math.min(ay1, r.y + r.height);
    if (ix1 <= ix0 || iy1 <= iy0)
        return [a];
    const out = [];
    if (iy0 > a.y)
        out.push({x: a.x, y: a.y, width: a.width, height: iy0 - a.y});
    if (ay1 > iy1)
        out.push({x: a.x, y: iy1, width: a.width, height: ay1 - iy1});
    if (ix0 > a.x)
        out.push({x: a.x, y: iy0, width: ix0 - a.x, height: iy1 - iy0});
    if (ax1 > ix1)
        out.push({x: ix1, y: iy0, width: ax1 - ix1, height: iy1 - iy0});
    return out;
}

// Where the mark of `op` ('sw', 'se': the corner of its L; 's': the bottom centre's bar) is for a window at `rect`:
// MARK_OUT under its bottom edge
export function markY(rect, unit = 1) {
    return rect.y + rect.height + Math.round(MARK_OUT * unit);
}

// The middle of what is seen of the mark of `op`: a finger aims there
export function markCentre(rect, unit = 1, op = 's') {
    return markY(rect, unit) - (op === 's' ? 0 : (MARK_ARM + MARK_OUT) * unit / 2);
}
