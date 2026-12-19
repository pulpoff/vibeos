// freegeometry.js: a tablet's app window of its own (free-geometry.sh)
import * as G from './freegeometry.js';

let failures = 0;
function check(what, got, want) {
    const g = JSON.stringify(got), w = JSON.stringify(want);
    if (g !== w) {
        print(`FAIL ${what}: ${g}, wanted ${w}`);
        failures++;
    }
}

// the Mi Pad 5 and the Tab S5e at scale 2: 1280x800 dp turned sideways, under the 28 dp status bar, above the 32 dp
// gesture strip and the marks' 12 dp (freewindows.js freeArea); upright, 800x1280
const wide = {x: 0, y: 28, width: 1280, height: 728};
const tall = {x: 0, y: 28, width: 800, height: 1208};
const floorWide = 800 - 32, floorTall = 1280 - 32;

// the minimum: 360 x 400 (the owner, 12-18: a window clearly smaller than the screen either way round), or the work
// area where it is smaller
check('min', G.minSize(wide), [360, 400]);
check('min small', G.minSize({x: 0, y: 0, width: 300, height: 300}), [300, 300]);
check('min at most 60 % of the height sideways', G.minSize(wide)[1] <= wide.height * 0.6, true);

// a new window: wider than tall, centred, inside the work area, at least the minimum, either way turned, and clearly
// smaller than the work area both ways (its bottom well above the gesture strip, not at the screen's bottom)
for (const area of [wide, tall]) {
    const r = G.defaultRect(area);
    check(`default wider ${area.width}`, r.width > r.height, true);
    check(`default min ${area.width}`, r.width >= 360 && r.height >= 400, true);
    check(`default inside ${area.width}`, r.x >= area.x && r.y >= area.y && r.x + r.width <= area.x + area.width &&
        r.y + r.height <= area.y + area.height, true);
    check(`default centred ${area.width}`, Math.abs(r.x - area.x - (area.width - r.width - (r.x - area.x))) <= 1, true);
    check(`default smaller ${area.width}`, r.width <= area.width * 0.8 && r.height <= area.height - 2 * 48, true);
    check(`default room under ${area.width}`, area.y + area.height - (r.y + r.height) >= 48, true);
    // the app's tablet layout kept (libvibeos: both sides 600 dp at least)
    check(`default tablet layout ${area.width}`, Math.min(r.width, r.height) >= 600, true);
}
check('default wide', G.defaultRect(wide), {x: 160, y: 92, width: 960, height: 600});
check('default tall', G.defaultRect(tall), {x: 80, y: 332, width: 640, height: 600});
// a second one where the first is: moved on 48 dp
check('cascade', G.defaultRect(wide, 1, [{x: 160, y: 92, width: 960, height: 600}]),
    {x: 208, y: 140, width: 960, height: 600});
check('cascade wraps', G.defaultRect(wide, 1, [{x: 160, y: 92, width: 960, height: 600},
    {x: 208, y: 140, width: 960, height: 600}]), {x: 256, y: 156, width: 960, height: 600});
// a work area too low for the tablet's side with room round it: 75 % of it, at least the minimum
check('default low area', G.defaultRect({x: 0, y: 28, width: 1280, height: 600}), {x: 160, y: 103, width: 960, height: 450});
// at another density (2 logical px a dp) everything doubles
check('default unit 2', G.defaultRect({x: 0, y: 56, width: 2560, height: 1456}, 2),
    {x: 320, y: 184, width: 1920, height: 1200});

// moved: header always in the work area, 96 dp of it across on the screen
check('move up', G.constrain({x: 100, y: -50, width: 960, height: 546}, wide), {x: 100, y: 28, width: 960, height: 546});
check('move down', G.constrain({x: 100, y: 790, width: 960, height: 546}, wide).y, 756 - 64);
check('move left', G.constrain({x: -2000, y: 100, width: 960, height: 546}, wide).x, 96 - 960);
check('move right', G.constrain({x: 2000, y: 100, width: 960, height: 546}, wide).x, 1280 - 96);
// a move proper keeps the size it carries, bigger than the work area too (a size already asked of the app is coming)
check('move keeps size', G.constrain({x: 0, y: 81, width: 1280, height: 800}, wide, 1, {move: true}),
    {x: 0, y: 81, width: 1280, height: 800});
// a move takes the whole window where the finger puts it, at its size: down past the screen's bottom too (the owner,
// 12-18: "bottom should not be stuck at bottom"), its header above the strip
for (const y of [119, 250, 400, 600, 692]) {
    const m = G.constrain({x: 160, y, width: 960, height: 546}, wide, 1, {move: true});
    check(`move whole to ${y}`, m, {x: 160, y, width: 960, height: 546});
}
check('move whole: header kept up', G.constrain({x: 160, y: 760, width: 960, height: 546}, wide, 1, {move: true}),
    {x: 160, y: 692, width: 960, height: 546});
// and settled where it was let go (a constraint with neither move nor resize: _settle), its size kept
check('settled low', G.constrain({x: 160, y: 600, width: 960, height: 546}, wide), {x: 160, y: 600, width: 960, height: 546});

// resized from the bottom right (mutter's gravity NORTH_WEST): the top left kept, never below the minimum, the moving
// edges stopping at the work area's
const NW = G.Gravity.NORTH_WEST, NE = G.Gravity.NORTH_EAST, N = G.Gravity.NORTH;
const win = {x: 200, y: 40, width: 800, height: 600};
check('se small', G.constrain({...win, width: 100, height: 100}, wide, 1, {resize: true, gravity: NW}),
    {x: 200, y: 40, width: 360, height: 400});
check('se big', G.constrain({...win, width: 2000, height: 2000}, wide, 1, {resize: true, gravity: NW}),
    {x: 200, y: 40, width: 1080, height: 716});
// from the bottom left (NORTH_EAST): the right edge kept
check('sw small', G.constrain({x: 900, y: 40, width: 100, height: 100}, wide, 1, {resize: true, gravity: NE}),
    {x: 640, y: 40, width: 360, height: 400});
check('sw big', G.constrain({x: -500, y: 40, width: 1500, height: 740}, wide, 1, {resize: true, gravity: NE}),
    {x: 0, y: 40, width: 1000, height: 716});
// from the bottom centre (NORTH): the width and place kept, even a window partly off the side
check('s', G.constrain({x: 1000, y: 40, width: 800, height: 100}, wide, 1, {resize: true, gravity: N}),
    {x: 1000, y: 40, width: 800, height: 400});
// a resize where the window is low on the screen: smaller and back, up and down, as far as the work area's bottom
check('s low smaller', G.constrain({x: 160, y: 300, width: 960, height: 420}, wide, 1, {resize: true, gravity: N}),
    {x: 160, y: 300, width: 960, height: 420});
check('s low taller', G.constrain({x: 160, y: 300, width: 960, height: 600}, wide, 1, {resize: true, gravity: N}),
    {x: 160, y: 300, width: 960, height: 456});

// turned: the share of the work area, or the place it had that way round before
const r = {x: 160, y: 119, width: 960, height: 546};
const t = G.moved(r, wide, tall);
check('turned inside', t.x >= 0 && t.x + t.width <= 800 && t.y >= 28 && t.y + t.height <= 28 + 1208 &&
    t.width >= 360 && t.height >= 400, true);
check('turned back', G.moved(t, tall, wide, 1, r), r);
// turned, a window cascaded near the right edge: wholly on the new screen
const c = G.moved({x: 208, y: 167, width: 960, height: 546}, wide, tall);
check('turned cascaded inside', c.x >= 0 && c.x + c.width <= 800 && c.y >= 28 && c.y + c.height <= 28 + 1208, true);
// a window moved low, turned: wholly on the new screen
const low = G.moved({x: 160, y: 600, width: 960, height: 546}, wide, tall);
check('turned low inside', low.y + low.height <= 28 + 1208 && low.x + low.width <= 800, true);
check('fit', G.fit({x: 208, y: 47, width: 623, height: 1189}, tall), {x: 177, y: 47, width: 623, height: 1189});
check('fit too big', G.fit({x: 50, y: 40, width: 900, height: 721}, tall), {x: 0, y: 40, width: 800, height: 721});
check('fit low', G.fit({x: 160, y: 600, width: 960, height: 546}, wide), {x: 160, y: 210, width: 960, height: 546});

// the handles: on the bottom corners, 28 dp in and 36 out, a 48 dp square round each mark (5 dp out) inside; the
// bottom centre 96 dp wide
const h = G.handles(r, 1, floorWide);
check('handles', h.map(x => x.op), ['sw', 'se', 's']);
check('handle se', h[1].rect, {x: 1092, y: 637, width: 64, height: 64});
check('handle s', h[2].rect, {x: 592, y: 637, width: 96, height: 64});
const bottom = r.y + r.height;
for (const [d, e] of [[0, 0], [20, 0], [-20, 0], [0, 20], [0, -20]]) {
    check(`sw ${d},${e}`, G.inside(h[0].rect, {x: r.x - 5 + d, y: bottom + 5 + e}), true);
    check(`se ${d},${e}`, G.inside(h[1].rect, {x: r.x + r.width + 5 + d, y: bottom + 5 + e}), true);
    check(`s ${d},${e}`, G.inside(h[2].rect, {x: r.x + r.width / 2 + d, y: bottom + 5 + e}), true);
}
check('not inside', G.inside(h[0].rect, {x: r.x + 30, y: bottom - 10}), false);
check('far: unchanged', G.handles(r, 1, 2000), h);
check('far: mark 5 dp under', G.markY(r, 1, 2000), bottom + 5);
for (const [i, op, x] of [[0, 'sw', r.x - 5 + 21 / 2], [1, 'se', r.x + r.width + 5 - 21 / 2]]) {
    const my = G.markY(r, 1) - 21 / 2;
    for (const [d, e] of [[0, 0], [20, 0], [-20, 0], [0, 20], [0, -20]])
        check(`far ${op} ${d},${e}`, G.inside(h[i].rect, {x: x + d, y: my + e}), true);
}

// The owner, 12-18 ("on bottom it should not show the frame elements"): the handles and their marks are at the
// window's own bottom edge wherever the window is, never inside it at the screen's bottom; a window whose bottom
// edge is in the gesture strip or under the screen has none; none is ever in the strip
for (const y of [28, 119, 150, 210]) {
    const w = {x: 160, y, width: 960, height: 546};
    const hs = G.handles(w, 1, floorWide);
    check(`at ${y}: three handles`, hs.length, 3);
    check(`at ${y}: none in the strip`, hs.every(t => t.rect.y + t.rect.height <= floorWide), true);
    for (const op of ['sw', 'se', 's'])
        check(`at ${y}: ${op} mark under the edge`, G.markY(w, 1, floorWide, op), y + 546 + 5);
    check(`at ${y}: targets at the edge`, hs.every(t => t.rect.y === y + 546 - 28), true);
}
for (const y of [215, 230, 300, 400, 600, 692]) {
    const w = {x: 160, y, width: 960, height: 546};
    check(`moved down to ${y}: no handles`, G.handles(w, 1, floorWide), []);
    check(`moved down to ${y}: no marks`, G.hasHandles(w, 1, floorWide), false);
}
// the edge of it: 12 dp under the window's bottom edge above the strip
check('room 12', G.hasHandles({x: 0, y: 28, width: 960, height: 728}, 1, floorWide), true);
check('room 11', G.hasHandles({x: 0, y: 29, width: 960, height: 728}, 1, floorWide), false);
// the largest window the shell makes (the work area) has its handles
check('full area handles', G.handles(wide, 1, floorWide).length, 3);
check('full area upright handles', G.handles(tall, 1, floorTall).length, 3);
// at another density, the same in logical pixels
check('unit 2 room', G.hasHandles({x: 0, y: 56, width: 1920, height: 1456}, 2, 1600 - 64), true);
check('unit 2 no room', G.hasHandles({x: 0, y: 58, width: 1920, height: 1456}, 2, 1600 - 64), false);

// the handles' parts outside the window (the Mi Pad 5, 12-19: there a touch was the window's behind it, which came to
// the front): the shell's pads, wholly outside the window, in the handles, between the screen's side edges; for a
// 360 x 400 window at 208,140 (bottom 540, right 568): below and right of se, below of s, below and left of sw
{
    const w = {x: 208, y: 140, width: 360, height: 400};
    const pads = G.handlePads(w, 1, floorWide, 30, 1250);
    const rects = pads.map(p => `${p.op} ${p.rect.x},${p.rect.y} ${p.rect.width}x${p.rect.height}`).sort();
    check('pads', rects, ['s 340,540 96x36', 'se 540,540 64x36', 'se 568,512 36x28', 'sw 172,512 36x28',
        'sw 172,540 64x36']);
    const hs = G.handles(w, 1, floorWide);
    for (const p of pads) {
        const corners = [[p.rect.x, p.rect.y], [p.rect.x + p.rect.width - 1, p.rect.y + p.rect.height - 1]];
        check(`pad ${p.op} outside the window`, corners.some(([x, y]) => G.inside(w, {x, y})), false);
        check(`pad ${p.op} in its handle`, corners.every(([x, y]) => G.inside(hs.find(h => h.op === p.op).rect, {x, y})),
            true);
    }
    // where the window's corner touches the screen's left edge strip: none in it
    const left = G.handlePads({x: 40, y: 140, width: 360, height: 400}, 1, floorWide, 30, 1250);
    check('pads clear of the left edge', left.every(p => p.rect.x >= 30), true);
    // a window with no handles has no pads
    check('no handles, no pads', G.handlePads({x: 160, y: 400, width: 960, height: 546}, 1, floorWide), []);
    // another app's window under the bottom right corner (12-19, GNOME's click to focus): none on it, the rest kept
    const other = {x: 560, y: 500, width: 400, height: 300};
    const kept = G.handlePads(w, 1, floorWide, 30, 1250, [other]);
    check('pads off a window under them', kept.every(p => !G.inside(other, {x: p.rect.x, y: p.rect.y}) &&
        !G.inside(other, {x: p.rect.x + p.rect.width - 1, y: p.rect.y + p.rect.height - 1})), true);
    check('pads off a window under them: the rest kept', kept.map(p => p.op).sort(), ['s', 'se', 'sw', 'sw']);
    check('a window under all of them: no pads', G.handlePads(w, 1, floorWide, 30, 1250,
        [{x: 0, y: 0, width: 1280, height: 800}]), []);
}

// what is kept across starts: this version's rects; 12-17's (no version, every one 721 dp tall) forgotten
const kept = {'vibeos.Calculator.desktop': {landscape: {rect: r, area: wide}}};
check('memory round trip', G.memoryFrom(G.memoryText(kept)), kept);
check('memory 12-17 forgotten', G.memoryFrom(JSON.stringify({'vibeos.Gallery.desktop': {landscape: {rect:
    {x: 267, y: 159, width: 776, height: 721}, area: {x: 0, y: 28, width: 1280, height: 740}}}})), {});
check('memory unreadable', G.memoryFrom('{'), {});
check('memory other version', G.memoryFrom(JSON.stringify({version: 3, rects: kept})), {});
check('memory not an object', G.memoryFrom(JSON.stringify({version: 2, rects: []})), {});

// the on-screen keys going (freewindows.js unfitFromKeys): the window's own rect back, at the place it was put while
// they were up by anything but the fit (the Mi Pad, 12-19: a terminal moved by the test under the keys went back to
// where it had been as they went); its own size either way
const own = {x: 140, y: 100, width: 760, height: 660}, fitted = {x: 140, y: 100, width: 760, height: 324};
check('keys gone: as it was', G.ownAfterKeys(own, fitted, fitted), own);
check('keys gone: its app at a size of its own', G.ownAfterKeys(own, fitted, {...fitted, height: 400}), own);
check('keys gone: not drawn fitted yet', G.ownAfterKeys(own, fitted, own), own);
check('keys gone: moved meanwhile', G.ownAfterKeys(own, fitted, {x: 80, y: 60, width: 760, height: 660}),
    {x: 80, y: 60, width: 760, height: 660});
check('keys gone: moved meanwhile, fitted size', G.ownAfterKeys(own, fitted, {x: 80, y: 60, width: 760, height: 324}),
    {x: 80, y: 60, width: 760, height: 660});
// fitted higher up than its own place (KEYS_LEAST_DP): back down, unless moved from there
const ownLow = {x: 100, y: 500, width: 600, height: 280}, lifted = {x: 100, y: 224, width: 600, height: 200};
check('keys gone: back down', G.ownAfterKeys(ownLow, lifted, lifted), ownLow);
check('keys gone: back down before drawn', G.ownAfterKeys(ownLow, lifted, ownLow), ownLow);

if (failures) {
    print(`${failures} failed`);
    imports.system.exit(1);
}
print('ok');
