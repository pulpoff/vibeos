// Where a tablet's app window goes once it is a window of its own (freewindows.js): its first size and place, its
// limits, and where it goes when the screen turns. Pure functions of rectangles ({x, y, width, height}, logical
// pixels), so that tests/free-geometry.js can check them without a shell; `unit` is logical pixels per dp (units.js
// dp(1), 1 on VibeOS, where the scale is the density).
//
// The smallest a window gets is a phone's view of an app: the S10e's, the phone VibeOS is made on, a 1080x2280 panel
// at scale 3, 360x760 dp, of which its 39 dp status bar leaves the app 360x721 (the owner, 12-17: "the minimum window
// size is the phone screen view"). At that size the app has its phone layout (libvibeos's VibeosLayout classes a
// window of its own by its own size). Android's own minimum is 386x352 dp (WMShell desktop_mode_minimum_window_*).

export const MIN_W = 360;
export const MIN_H = 721;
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
// in landscape"), centred in the work area. Android's is 75 % of the display (DesktopModeUtils.kt
// DESKTOP_MODE_INITIAL_BOUNDS_SCALE): here 75 % of the work area's width, at least the minimum height plus one, at
// most the work area less MARGIN each side; as tall as 3:4 of that, within the minimum and one less than the width.
// Turned sideways on a 1280x772 dp work area that is 960x721; upright on 800x1252, 768x721.
export function defaultRect(area, unit = 1, others = []) {
    const [minW, minH] = minSize(area, unit);
    const margin = Math.round(MARGIN * unit);
    const most = Math.max(minW, area.width - 2 * margin);
    // upright, where 75 % of the width is not wider than the minimum height, as wide as it goes
    const share = Math.round(area.width * 0.75);
    const width = Math.min(Math.max(share > minH ? share : most, minW), most, area.width);
    const height = clamp(Math.round(width * 3 / 4), minH, Math.max(minH, Math.min(width - 1, area.height)));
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
// The owner, 12-17 ("Handles move up"): the gesture bar's strip at the screen's bottom (`floor`, its top) is always the
// system's, Home. A window whose bottom is near it or under it has its targets moved up into it instead, each a whole
// HANDLE dp tall above the strip and none in it, and its marks with them (markY): turned sideways a window of the
// phone's height has its bottom 19 dp at most above the strip.
export const HANDLE = 48;
export const OUTER = 36;
export const INNER = 28;
export const CENTRE_W = 96;
export const MARK_OUT = 5;
export const MARK_ARM = 16;     // a corner mark's arms (an L), from MARK_OUT beyond the corner
export function handles(rect, unit = 1, floor = Infinity) {
    const out = Math.round(OUTER * unit), inn = Math.round(INNER * unit);
    const right = rect.x + rect.width, bottom = rect.y + rect.height;
    const size = out + inn;
    const end = Math.min(bottom + out, floor);
    const top = Math.min(bottom - inn, floor - Math.round(HANDLE * unit));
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

// Where the mark of `op` ('sw', 'se': the corner of its L; 's': the bottom centre's bar) is for a window at `rect`:
// MARK_OUT under its bottom edge, or, near the gesture bar's strip (`floor`), inside the window with what is seen of
// it centred on its target, half a target above the strip: an L reaches up from its corner, so that corner is half
// its arm lower (the critic's R5, round 2: an L at the top of its target, a drag 20 dp above it missed)
export function markY(rect, unit = 1, floor = Infinity, op = 's') {
    const lift = op === 's' ? 0 : Math.round((MARK_ARM + MARK_OUT) * unit / 2);
    return Math.min(rect.y + rect.height + Math.round(MARK_OUT * unit), floor - Math.round(HANDLE * unit / 2) + lift);
}

// The middle of what is seen of the mark of `op`: a finger aims there
export function markCentre(rect, unit = 1, floor = Infinity, op = 's') {
    return markY(rect, unit, floor, op) - (op === 's' ? 0 : (MARK_ARM + MARK_OUT) * unit / 2);
}
