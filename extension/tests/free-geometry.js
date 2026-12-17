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

// the Mi Pad 5 and the Tab S5e at scale 2: 1280x800 dp turned sideways, under the 28 dp status bar; upright, 800x1280
const wide = {x: 0, y: 28, width: 1280, height: 772};
const tall = {x: 0, y: 28, width: 800, height: 1252};

// the minimum: the S10e's app area, 360x721, or the work area where it is smaller
check('min', G.minSize(wide), [360, 721]);
check('min small', G.minSize({x: 0, y: 0, width: 300, height: 600}), [300, 600]);

// a new window: wider than tall, centred, inside the work area, at least the minimum, either way turned
for (const area of [wide, tall]) {
    const r = G.defaultRect(area);
    check(`default wider ${area.width}`, r.width > r.height, true);
    check(`default min ${area.width}`, r.width >= 360 && r.height >= 721, true);
    check(`default inside ${area.width}`, r.x >= area.x && r.y >= area.y && r.x + r.width <= area.x + area.width &&
        r.y + r.height <= area.y + area.height, true);
    check(`default centred ${area.width}`, Math.abs(r.x - area.x - (area.width - r.width - (r.x - area.x))) <= 1, true);
}
check('default wide', G.defaultRect(wide), {x: 160, y: 54, width: 960, height: 721});
check('default tall', G.defaultRect(tall), {x: 16, y: 294, width: 768, height: 721});
// a second one where the first is: moved on 48 dp
check('cascade', G.defaultRect(wide, 1, [{x: 160, y: 54, width: 960, height: 721}]),
    {x: 208, y: 79, width: 960, height: 721});
check('cascade wraps', G.defaultRect(wide, 1, [{x: 160, y: 54, width: 960, height: 721},
    {x: 208, y: 79, width: 960, height: 721}]), {x: 256, y: 79, width: 960, height: 721});
// at another density (2 logical px a dp) everything doubles
check('default unit 2', G.defaultRect({x: 0, y: 56, width: 2560, height: 1544}, 2),
    {x: 320, y: 107, width: 1920, height: 1442});

// moved: header always in the work area, 96 dp of it across on the screen
check('move up', G.constrain({x: 100, y: -50, width: 960, height: 721}, wide), {x: 100, y: 28, width: 960, height: 721});
check('move down', G.constrain({x: 100, y: 790, width: 960, height: 721}, wide).y, 800 - 64);
check('move left', G.constrain({x: -2000, y: 100, width: 960, height: 721}, wide).x, 96 - 960);
check('move right', G.constrain({x: 2000, y: 100, width: 960, height: 721}, wide).x, 1280 - 96);
// a move proper keeps the size it carries, bigger than the work area too (a size already asked of the app is coming)
check('move keeps size', G.constrain({x: 0, y: 81, width: 1280, height: 800}, wide, 1, {move: true}),
    {x: 0, y: 81, width: 1280, height: 800});

// resized from the bottom right (mutter's gravity NORTH_WEST): the top left kept, never below the minimum, the moving
// edges stopping at the work area's
const NW = G.Gravity.NORTH_WEST, NE = G.Gravity.NORTH_EAST, N = G.Gravity.NORTH;
const win = {x: 200, y: 40, width: 800, height: 740};
check('se small', G.constrain({...win, width: 100, height: 100}, wide, 1, {resize: true, gravity: NW}),
    {x: 200, y: 40, width: 360, height: 721});
check('se big', G.constrain({...win, width: 2000, height: 2000}, wide, 1, {resize: true, gravity: NW}),
    {x: 200, y: 40, width: 1080, height: 760});
// from the bottom left (NORTH_EAST): the right edge kept
check('sw small', G.constrain({x: 900, y: 40, width: 100, height: 100}, wide, 1, {resize: true, gravity: NE}),
    {x: 640, y: 40, width: 360, height: 721});
check('sw big', G.constrain({x: -500, y: 40, width: 1500, height: 740}, wide, 1, {resize: true, gravity: NE}),
    {x: 0, y: 40, width: 1000, height: 740});
// from the bottom centre (NORTH): the width and place kept, even a window partly off the side
check('s', G.constrain({x: 1000, y: 40, width: 800, height: 100}, wide, 1, {resize: true, gravity: N}),
    {x: 1000, y: 40, width: 800, height: 721});

// turned: the share of the work area, or the place it had that way round before
const r = {x: 160, y: 54, width: 960, height: 721};
const t = G.moved(r, wide, tall);
check('turned inside', t.x >= 0 && t.x + t.width <= 800 && t.y >= 28 && t.width >= 360 && t.height >= 721, true);
check('turned back', G.moved(t, tall, wide, 1, r), r);
// turned, a window cascaded near the right edge: wholly on the new screen
const c = G.moved({x: 208, y: 47, width: 960, height: 721}, wide, tall);
check('turned cascaded inside', c.x >= 0 && c.x + c.width <= 800 && c.y >= 28 && c.y + c.height <= 28 + 1252, true);
check('fit', G.fit({x: 208, y: 47, width: 623, height: 1189}, tall), {x: 177, y: 47, width: 623, height: 1189});
check('fit too big', G.fit({x: 50, y: 40, width: 900, height: 721}, tall), {x: 0, y: 40, width: 800, height: 721});

// the handles: on the bottom corners, 28 dp in and 36 out, a 48 dp square round each mark (5 dp out) inside; the
// bottom centre 96 dp wide
const h = G.handles(r);
check('handles', h.map(x => x.op), ['sw', 'se', 's']);
check('handle se', h[1].rect, {x: 1092, y: 747, width: 64, height: 64});
check('handle s', h[2].rect, {x: 592, y: 747, width: 96, height: 64});
const bottom = r.y + r.height;
for (const [d, e] of [[0, 0], [20, 0], [-20, 0], [0, 20], [0, -20]]) {
    check(`sw ${d},${e}`, G.inside(h[0].rect, {x: r.x - 5 + d, y: bottom + 5 + e}), true);
    check(`se ${d},${e}`, G.inside(h[1].rect, {x: r.x + r.width + 5 + d, y: bottom + 5 + e}), true);
    check(`s ${d},${e}`, G.inside(h[2].rect, {x: r.x + r.width / 2 + d, y: bottom + 5 + e}), true);
}
check('not inside', G.inside(h[0].rect, {x: r.x + 30, y: bottom - 10}), false);

// near the gesture bar's strip (its top at 768 turned sideways): every target a whole 48 dp above it and none in it,
// the marks half a target above it, a 48 dp square round each mark in its target (the owner: "Handles move up")
for (const w of [{x: 160, y: 38, width: 960, height: 721}, {x: 160, y: 28, width: 960, height: 740},
    {x: 160, y: 300, width: 960, height: 721}]) {
    const floor = 768;
    const hs = G.handles(w, 1, floor);
    check(`${w.y}: targets above the strip`, hs.every(t => t.rect.y + t.rect.height <= floor && t.rect.height >= 48), true);
    // a 48 dp square round what is seen of each mark (an L's middle, the critic's r2) in its target, the mark above
    // the strip
    for (const [i, op, x] of [[0, 'sw', w.x - 5 + 21 / 2], [1, 'se', w.x + w.width + 5 - 21 / 2], [2, 's', w.x + w.width / 2]]) {
        const my = G.markCentre(w, 1, floor, op);
        check(`${w.y} ${op}: mark above the strip`, G.markY(w, 1, floor, op) <= floor - 12 && Math.abs(my - (floor - 24)) <= 1, true);
        for (const [d, e] of [[0, 0], [20, 0], [-20, 0], [0, 20], [0, -20]])
            check(`${w.y} ${op} ${d},${e}`, G.inside(hs[i].rect, {x: x + d, y: my + e}), true);
    }
}
// far from it: as before
check('far: unchanged', G.handles(r, 1, 2000), h);
check('far: mark 5 dp under', G.markY(r, 1, 2000), bottom + 5);
check('far: corner mark 5 dp under', G.markY(r, 1, 2000, 'se'), bottom + 5);
for (const [i, op, x] of [[0, 'sw', r.x - 5 + 21 / 2], [1, 'se', r.x + r.width + 5 - 21 / 2]]) {
    const my = G.markCentre(r, 1, 2000, op);
    for (const [d, e] of [[0, 0], [20, 0], [-20, 0], [0, 20], [0, -20]])
        check(`far ${op} ${d},${e}`, G.inside(h[i].rect, {x: x + d, y: my + e}), true);
}

if (failures) {
    print(`${failures} failed`);
    imports.system.exit(1);
}
print('ok');
