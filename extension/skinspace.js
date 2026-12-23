// VibeOS Space's look (Settings > Home screen > Top shade: VibeOS Space): sci-fi hardware. Heavy gunmetal plates
// with chamfered corners, screws, vents and cyan lights in their side rails; lens rings round dark glass with pale-blue
// glyphs; the sliders lit tubes on a 0-100 scale; frames and brackets round the cards; a blueprint grid behind
// (skin.js). The HUD's marks are decoration: no figures that could be read as the phone's state.
//
// SPACE_MATERIALS: the look's materials in one place. SPACE: its numbers for the JS side (skin.js): the labels'
// colours, the sun, the backdrop. SPACE_GLSL: its part of the bake (skinglsl.js says what each part's functions give).

// Colours: sRGB 0..255 for what is seen as a colour (an albedo, a light), linear 0..1 for a metal's reflectance (F0)
export const SPACE_MATERIALS = {
    // the plates' gunmetal: the frame (bevelled, cast), the inner panel, F0 and roughness
    frame: {f0: [0.14, 0.15, 0.165], rough: 0.32},
    panel: {f0: [0.075, 0.083, 0.095], rough: 0.42},
    // dark anodised rings (the lenses', the knob's) and the dark glass in them
    black: {f0: [0.20, 0.21, 0.23], rough: 0.32},
    glass: [52, 62, 74],
    // the glyphs' metal (raised, satin) and the slider's lit rod (its body, sRGB)
    glyphMetal: {f0: [0.46, 0.55, 0.64], rough: 0.38},
    rod: [135, 154, 164],
    // the lights: the rails' LEDs and lit lines, and the glyphs' pale blue
    cyan: [110, 215, 255],
    pale: [200, 228, 245],
    // sizes (dp): the side rails' width, the frame's width as a fraction of the plate's height, its height
    rail: 2.6,
    frameWidth: 0.14,
    frameTall: 3.4,
    // A toggle's lens on and off, told apart at a glance: on, raised by rise (dp), a cyan ring lit round the glass
    // (ring), its glyph glowing pale (glyph); off, sunk by sink (dp), the glass darker (offGlass of it), the glyph dull
    // metal (offGlyph of it), nothing lit
    lensState: {rise: 1.0, sink: 0.8, ring: 1.15, glyph: 0.30, offGlass: 0.55, offGlyph: 0.45},
    // a notification's card: a gunmetal plate, its corners cut (dp), its bevel's width and height (dp), a groove round
    // it inset (dp), a cyan mark at its start
    card: {cut: 9, bevel: 1.8, tall: 2.2, groove: 4.5},
};

const M = SPACE_MATERIALS;

export const SPACE = {
    name: 'space',
    light: [-0.35, -0.70, 0.62],
    text: {label: [226, 236, 244], secondary: [168, 192, 210], dim: [110, 125, 135],
        highlight: [255, 255, 255, 0.10], shadow: [0, 0, 0, 0.9], depth: 1.0},
    glyph: M.pale,
    press: [170, 215, 240, 0.14],
    margin: 10,
    grain: 1.2,
    backdrop: 'grid',
    // over the blurred screen behind the shade: a deep navy, most of the way
    tint: [24, 30, 36, 0.86],
    // as Business's (skinbusiness.js); the slider with a 0-100 scale under its slot. Its wide tiles keep their
    // decoration clear of their labels: they are told where the labels end (labelsClear).
    slider: {height: 120, slot: [150, 30, 28], knob: [96, 96], icon: [78, 72], scale: true},
    footer: {box: 96, glyph: 58},
    labelsClear: true,
    // as Business's (skinbusiness.js); a card's corners are cut, not round
    card: {radius: 27, bake: 600, cap: 54, blend: 36, panelBake: 1800, glyphOn: [26, 32, 40], pill: 40,
        icon: {r: 0.46, face: 0.64}},
    accent: [120, 218, 255],
};

const f = v => Number(v).toFixed(4);
const lin = c => `vec3(${c.map(v => f(v)).join(', ')})`;
const srgb = c => `vec3(${c.map(v => f((v / 255) ** 2.2)).join(', ')})`;

export const SPACE_GLSL = `
// --- VibeOS Space (skinspace.js: SPACE_MATERIALS)
const vec3 GUN = ${lin(M.frame.f0)};
const float GUN_ROUGH = ${f(M.frame.rough)};
const vec3 INNER = ${lin(M.panel.f0)};
const float INNER_ROUGH = ${f(M.panel.rough)};
const vec3 BLACK = ${lin(M.black.f0)};
const float BLACK_ROUGH = ${f(M.black.rough)};
const vec3 GLASS = ${srgb(M.glass)};
const vec3 CYAN = ${srgb(M.cyan)};
const vec3 PALE = ${srgb(M.pale)};
const vec3 GLYPH_METAL = ${lin(M.glyphMetal.f0)};
const float GLYPH_ROUGH = ${f(M.glyphMetal.rough)};
const vec3 ROD = ${srgb(M.rod)};
const float RAIL = ${f(M.rail)};
const float FRAME_W = ${f(M.frameWidth)};
const float FRAME_TALL = ${f(M.frameTall)};

#define LIT (ON > 0.5 ? 1.0 : 0.0)
const float LENS_RISE = ${f(M.lensState.rise)};
const float LENS_SINK = ${f(M.lensState.sink)};
const float LENS_RING = ${f(M.lensState.ring)};
const float LENS_GLYPH = ${f(M.lensState.glyph)};
const float OFF_GLASS = ${f(M.lensState.offGlass)};
const float OFF_GLYPH = ${f(M.lensState.offGlyph)};
const float CARD_BEVEL = ${f(M.card.bevel)};
const float CARD_TALL = ${f(M.card.tall)};
const float CARD_GROOVE = ${f(M.card.groove)};

float sdChamfer(vec2 q, vec2 b, float r, float c) {
    float d = sdBox(q, b, r);
    float cut = (abs(q.x) + abs(q.y) - (b.x + b.y - c)) * 0.7071;
    return max(d, cut);
}

Mat gun(vec2 p, float rough) {
    vec4 a = atlas(p * 0.35);
    Mat m = mat(GUN * mix(0.92, 1.06, a.b), 1.0, rough + 0.05 * a.a);
    return m;
}

Mat glassM() {
    Mat m = mat(GLASS, 0.0, 0.05);
    m.coat = 1.0;
    return m;
}

// --- lenses: a thick black ring round dark glass, a band of fine lit marks inside the ring; lugs: four tabs with
// screws on the diagonals (the round toggles'). Their height at p, or -1 off them.
vec2 lugQ(vec2 q) {
    vec2 a = abs(q);
    return vec2(a.x + a.y, a.x - a.y) * 0.7071;
}

float lugD(vec2 q, float r) {
    return sdBox(lugQ(q) - vec2(0.80 * r, 0.0), vec2(0.17 * r, 0.15 * r), 0.04 * r);
}

float lensR(float r, float lugs) {
    return lugs > 0.5 ? 0.86 * r : r;
}

float lensH(vec2 p, vec2 c, float r, float base, float lugs) {
    vec2 q = p - c;
    float rr = length(q);
    float h = -1.0;
    if (lugs > 0.5) {
        float ld = lugD(q, r);
        if (ld < 0.0) {
            h = base + 2.4 * DP * rise(-ld, 0.9 * DP);
            float sd = length(lugQ(q) - vec2(0.85 * r, 0.0)) - 0.06 * r;
            if (sd < 0.0)
                h -= 0.7 * DP * rise(-sd, 0.35 * DP);
        }
    }
    float R = lensR(r, lugs);
    float t = R - rr;
    if (t < 0.0)
        return h;
    // on, the lens stands higher; off, lower (the lugs stay)
    base += (ON > 0.5 ? LENS_RISE : -LENS_SINK) * DP;
    float rw = 0.22 * R, band = 0.10 * R;
    float hh;
    if (t < rw) {
        hh = base + 3.6 * DP * (0.45 * rise(t, 0.10 * R) + 0.55 * bead(t, rw));
        hh = mix(hh, base + 2.0 * DP, smoothstep(0.75 * rw, rw, t));
    } else if (t < rw + band) {
        hh = base + 2.0 * DP;
    } else {
        float u = rr / (R - rw - band);
        hh = base + 1.4 * DP + 0.5 * DP * bead(t - rw - band, 0.9 * DP) + 1.8 * DP * sqrt(max(1.0 - u * u, 0.0));
        // the glyph raised on the glass
        hh += 0.9 * DP * rise(0.2 * DP - glyphSd(p).x, 0.6 * DP);
    }
    return max(h, hh);
}

// the band's marks: short dashes like fine print round the ring, in four arcs between the lugs
float lensMarks(vec2 q, float rb) {
    float a = atan(q.y, q.x);
    float rr = length(q);
    float across = abs(rr - rb) / (0.55 * DP);
    float n = floor(2.0 * PI * rb / (1.1 * DP));
    float cell = floor((a + PI) / (2.0 * PI) * n);
    float on = step(0.3, hash12(vec2(cell, 11.0))) * step(fract((a + PI) / (2.0 * PI) * n), 0.7);
    float quad = abs(fract((a + PI) / (0.5 * PI) + 0.5) - 0.5);
    on *= smoothstep(0.06, 0.09, quad);
    return on * (1.0 - smoothstep(0.6, 1.0, across));
}

Mat lensM(vec2 p, vec2 c, float r, float lugs) {
    vec2 q = p - c;
    float rr = length(q);
    if (lugs > 0.5 && lugD(q, r) < 0.0 && rr > lensR(r, lugs) - 0.5 * DP) {
        Mat m = gun(p, GUN_ROUGH);
        float sd = length(lugQ(q) - vec2(0.85 * r, 0.0)) - 0.06 * r;
        if (sd < 0.0)
            m.ao = 0.4;
        return m;
    }
    float R = lensR(r, lugs);
    float t = R - rr;
    float rw = 0.22 * R, band = 0.10 * R;
    if (t < rw) {
        Mat m = mat(BLACK, 1.0, BLACK_ROUGH);
        m.ao = 0.7 + 0.3 * smoothstep(0.0, 0.8 * DP, t);
        return m;
    }
    if (t < rw + band) {
        Mat m = mat(srgb(vec3(0.07, 0.08, 0.09)), 0.0, 0.5);
        float mk = lugs > 0.5 ? lensMarks(q, R - rw - band * 0.5) : 0.0;
        m.emit = PALE * mk * mix(0.0, 1.0, LIT);
        m.ao = 0.6 + 0.4 * smoothstep(0.0, 1.0 * DP, t - rw);
        return m;
    }
    Mat m = glassM();
    if (lugs < 0.5)
        m.base *= 1.8;
    if (ON < 0.5)
        m.base *= OFF_GLASS;
    m.ao = 0.55 + 0.45 * smoothstep(0.0, 2.5 * DP, t - rw - band);
    // a thin lit ring at the glass's edge when on
    float edge = exp(-pow((t - rw - band - 0.9 * DP) / (0.35 * DP), 2.0));
    m.emit = CYAN * edge * LENS_RING * LIT;
    vec2 g = glyphSd(p);
    float gi = 1.0 - smoothstep(-0.5, 0.5, g.x);
    float gf = 1.0 - smoothstep(-0.5, 0.5, g.y);
    float halo = exp(-max(g.x, 0.0) / (2.0 * DP));
    // the glyph: raised satin metal, a little lit when on (its edge blended over a pixel)
    m.emit += PALE * (gf * 0.12 + halo * 0.10) * LIT;
    m.shadow *= 1.0 - 0.5 * castBy(glyphSd(sunward(p, 0.9 * DP)).x, 0.6 * DP) * (1.0 - gi);
    m.base = mix(m.base, GLYPH_METAL * mix(OFF_GLYPH, 1.0, LIT), gi);
    m.metal = mix(m.metal, 1.0, gi);
    m.rough = mix(m.rough, mix(0.55, GLYPH_ROUGH, LIT), gi);
    m.coat *= 1.0 - gi;
    m.emit += PALE * gi * LENS_GLYPH * LIT;
    return m;
}

// --- a wide tile: the plate, its rails, vents, screws, the inner panel with a window of traces, the lens at its start

vec2 hbPlate() {
    return BOX * 0.5 - vec2(RAIL * DP, 0.0);
}

float plateSd(vec2 p) {
    return sdChamfer(p - BOX * 0.5, hbPlate(), 1.6 * DP, 0.17 * BOX.y);
}

float railSd(vec2 p) {
    vec2 q = p - BOX * 0.5;
    return sdBox(vec2(abs(q.x) - (BOX.x * 0.5 - RAIL * DP), q.y), vec2(RAIL * DP, 0.2 * BOX.y), RAIL * DP);
}

float ledSd(vec2 p) {
    vec2 q = p - BOX * 0.5;
    return sdBox(vec2(abs(q.x) - (BOX.x * 0.5 - RAIL * DP * 1.05), q.y), vec2(0.5 * RAIL * DP, 0.15 * BOX.y),
                 0.5 * RAIL * DP);
}

// the vents in the frame's top and bottom edges: a housing narrowing inwards, slats at its ends, a light bar between
float ventSd(vec2 p) {
    vec2 q = p - BOX * 0.5;
    float y = BOX.y * 0.5 - abs(q.y);
    float hw = 0.21 * BOX.x - 0.9 * y;
    return max(abs(q.x - 0.12 * BOX.x) - hw, y - 5.0 * DP);
}

float ventBar(vec2 p) {
    vec2 q = p - BOX * 0.5;
    float y = BOX.y * 0.5 - abs(q.y);
    return sdBox(vec2(q.x - 0.12 * BOX.x, y - 2.4 * DP), vec2(0.075 * BOX.x, 0.6 * DP), 0.6 * DP);
}

float ventSlats(vec2 p) {
    vec2 q = p - BOX * 0.5;
    float x = abs(q.x - 0.12 * BOX.x);
    if (x < 0.095 * BOX.x)
        return 0.0;
    float y = BOX.y * 0.5 - abs(q.y);
    float s = fract((q.x + y) / (1.6 * DP));
    return step(0.5, s) * step(y, 4.0 * DP) * step(1.0 * DP, y);
}

vec2 screwQ(vec2 p) {
    vec2 q = abs(p - BOX * 0.5);
    vec2 at = hbPlate() - vec2(0.105 * BOX.y, 0.088 * BOX.y);
    return q - at;
}

float innerSd(vec2 p) {
    return plateSd(p) + FRAME_W * BOX.y;
}

// where the tile's labels end, px (uShape2.y; 0: no labels): its decoration keeps right of them
float labelsEnd() {
    return uShape2.y;
}

// the decoration at the plate's end only where it has room: 64 px (at 3 px a dp) between the labels' end and 12 px
// past it, and the inner plate's right edge
float decoRoom() {
    if (labelsEnd() <= 0.0)
        return 1.0;
    float room = BOX.x - RAIL * DP - FRAME_W * BOX.y - (labelsEnd() + 4.0 * DP);
    return step(64.0 / 3.0 * DP, room);
}

// the window over the traces at the plate's end, moved right of the labels (gone where they reach the end)
float windowSd(vec2 p) {
    if (STYLE > 0.5 || decoRoom() < 0.5)
        return 1e4;
    vec2 q = p - BOX * 0.5;
    float x0 = max(0.30 * BOX.x, labelsEnd() + 3.0 * DP - 0.5 * BOX.x + 0.2 * BOX.y);
    return max(innerSd(p) + 0.8 * DP, (x0 - q.x) + 0.35 * abs(q.y) - 0.2 * BOX.y);
}

// a line segment's distance
float segD(vec2 p, vec2 a, vec2 b) {
    vec2 pa = p - a, ba = b - a;
    return length(pa - ba * clamp(dot(pa, ba) / dot(ba, ba), 0.0, 1.0));
}

// a lit line of distance d: thin, its edge over a pixel
float lineAt(float d) {
    return 1.0 - smoothstep(0.18 * DP, 0.5 * DP, d);
}

// printed circuit in the window: traces from its edge running right, each bending 45 degrees once, ending in a pad
// with a hole; a small chip with pins among them. 0..1, how lit
float traces(vec2 p) {
    vec2 q = p - BOX * 0.5;
    float pitch = 0.085 * BOX.y;
    float x0 = 0.31 * BOX.x;
    float x1 = 0.5 * BOX.x - RAIL * DP - 0.16 * BOX.y;
    float v = 0.0;
    for (int i = 0; i < 5; i++) {
        float fi = float(i);
        float y = (fi - 2.0) * pitch;
        float up = hash12(vec2(fi, 7.0)) > 0.5 ? 1.0 : -1.0;
        float bx = x0 + (0.25 + 0.45 * hash12(vec2(fi, 3.0))) * (x1 - x0) * 0.6;
        float dy = up * pitch * 0.5;
        float ex = x1 - (0.1 + 0.3 * hash12(vec2(fi, 9.0))) * (x1 - x0);
        float d = min(segD(q, vec2(x0 - 2.0 * DP, y), vec2(bx, y)),
                      min(segD(q, vec2(bx, y), vec2(bx + abs(dy), y + dy)), segD(q, vec2(bx + abs(dy), y + dy), vec2(ex, y + dy))));
        v = max(v, lineAt(d));
        float pr = length(q - vec2(ex, y + dy));
        v = max(v, lineAt(abs(pr - 0.9 * DP)));
        v = max(v, 0.6 * (1.0 - smoothstep(0.4 * DP, 0.6 * DP, pr)));
    }
    // the chip: a small rectangle outlined, pins along its long sides
    vec2 cc = vec2(x0 + 0.55 * (x1 - x0), -2.6 * pitch);
    vec2 cq = q - cc;
    float cb = sdBox(cq, vec2(3.2 * DP, 1.4 * DP), 0.2 * DP);
    v = max(v, lineAt(abs(cb)));
    float pin = step(abs(fract(cq.x / (1.2 * DP)) - 0.5), 0.22) * step(abs(cq.x), 2.8 * DP) *
        step(1.4 * DP, abs(cq.y)) * step(abs(cq.y), 2.2 * DP);
    v = max(v, pin * 0.8);
    return v;
}

// fine print: rows of short dashes of random lengths, read as tiny text (nothing in it says anything). At c, rows
// rows, n characters wide
float microText(vec2 p, vec2 c, float rows, float n) {
    vec2 q = p - c;
    float ch = 1.3 * DP, lh = 2.1 * DP;
    if (q.x < 0.0 || q.y < 0.0 || q.x > n * ch || q.y > rows * lh)
        return 0.0;
    vec2 cell = floor(vec2(q.x / ch, q.y / lh));
    vec2 f = vec2(fract(q.x / ch), fract(q.y / lh));
    float word = hash12(vec2(floor(cell.x / 5.0), cell.y + 11.0));
    float gap = step(0.82, hash12(cell + 3.0)) + step(0.75, fract(cell.x / 5.0 + word));
    float lineLen = n * (0.55 + 0.45 * hash12(vec2(cell.y, 4.0)));
    float on = step(gap, 0.5) * step(cell.x, lineLen) * step(0.15, f.x) * step(f.x, 0.85) *
        step(0.2, f.y) * step(f.y, 0.62);
    return on * (0.6 + 0.4 * hash12(cell));
}

// the plate's decoration, by its style: 0 the circuit window; 1 fine print and a crosshair; 2 a radar target;
// 3 a gauge's arc. 0..1, how lit
float plateDeco(vec2 p) {
    vec2 q = p - BOX * 0.5;
    float x1 = 0.5 * BOX.x - RAIL * DP - 0.16 * BOX.y;
    float v = 0.0;
    if (STYLE < 0.5) {
        v = traces(p);
    } else if (STYLE < 1.5) {
        v = microText(p, BOX * 0.5 + vec2(0.18 * BOX.x, -0.33 * BOX.y), 3.0, 18.0);
        v = max(v, microText(p, BOX * 0.5 + vec2(0.05 * BOX.x, 0.24 * BOX.y), 1.0, 10.0));
        vec2 ch = BOX * 0.5 + vec2(x1 - 0.07 * BOX.y, 0.2 * BOX.y);
        float r = 0.07 * BOX.y;
        float ring = abs(length(p - ch) - r);
        vec2 a = abs(p - ch);
        float arms = min(max(a.x - 1.7 * r, a.y), max(a.y - 1.7 * r, a.x));
        v = max(v, max(lineAt(ring), lineAt(arms) * step(0.45 * r, max(a.x, a.y))));
        v = max(v, lineAt(segD(q, vec2(0.0, 0.33 * BOX.y), vec2(x1 - 0.22 * BOX.y, 0.33 * BOX.y))));
        v = max(v, lineAt(segD(q, vec2(x1 - 0.22 * BOX.y, 0.33 * BOX.y), vec2(x1 - 0.14 * BOX.y, 0.26 * BOX.y))));
    } else if (STYLE < 2.5) {
        vec2 rc = BOX * 0.5 + vec2(x1 - 0.2 * BOX.y, 0.0);
        float r = 0.2 * BOX.y;
        float rr = length(p - rc);
        for (int i = 1; i <= 3; i++)
            v = max(v, lineAt(abs(rr - r * float(i) / 3.0)) * (0.5 + 0.17 * float(i)));
        vec2 a = abs(p - rc);
        v = max(v, 0.6 * lineAt(min(a.x, a.y)) * step(rr, r * 1.1));
        float ang = atan(p.y - rc.y, p.x - rc.x);
        v = max(v, 0.8 * lineAt(segD(p, rc, rc + r * vec2(0.766, -0.643))));
        v = max(v, 0.9 * (1.0 - smoothstep(0.5 * DP, 0.8 * DP, length(p - rc - r * 0.55 * vec2(0.766, -0.643)))));
        v = max(v, microText(p, BOX * 0.5 + vec2(0.02 * BOX.x, -0.34 * BOX.y), 2.0, 12.0));
    } else {
        vec2 gc = BOX * 0.5 + vec2(x1 - 0.16 * BOX.y, 0.12 * BOX.y);
        float r = 0.2 * BOX.y;
        float rr = length(p - gc);
        float ang = atan(-(p.y - gc.y), p.x - gc.x);
        float arc = lineAt(abs(rr - r)) * step(0.0, ang);
        float tick = step(abs(fract(ang / (PI / 10.0)) - 0.5), 0.12) * step(r * 0.78, rr) * step(rr, r) * step(0.0, ang);
        v = max(arc, tick * 0.8);
        v = max(v, 0.85 * lineAt(segD(p, gc, gc + r * 0.8 * vec2(-0.5, -0.866))));
        v = max(v, microText(p, BOX * 0.5 + vec2(0.06 * BOX.x, 0.25 * BOX.y), 1.0, 14.0));
    }
    // none under the labels, and none where there is no room for it
    return v * decoRoom() * smoothstep(labelsEnd() + 2.0 * DP, labelsEnd() + 6.0 * DP, p.x);
}

float crosshair(vec2 p, vec2 c, float r) {
    float w = 0.3 * DP;
    vec2 q = p - c;
    float ring = abs(length(q) - r);
    float v = 1.0 - smoothstep(w * 0.5, w * 1.5, ring);
    vec2 a = abs(q);
    float arms = min(max(a.x - 1.6 * r, a.y), max(a.y - 1.6 * r, a.x));
    v = max(v, (1.0 - smoothstep(w * 0.5, w * 1.5, arms)) * step(0.5 * r, max(a.x, a.y)));
    return v;
}

float tileH(vec2 p) {
    float h = -1.0;
    float rd = railSd(p);
    if (rd < 0.0) {
        h = 2.6 * DP * rise(-rd, 1.0 * DP);
        if (ledSd(p) < 0.0)
            h -= 0.6 * DP * rise(-ledSd(p), 0.4 * DP);
    }
    float d = plateSd(p);
    float t = -d;
    if (t >= 0.0) {
        float fw = FRAME_W * BOX.y;
        float ph = FRAME_TALL * DP * rise(t, 1.2 * DP);
        ph -= 1.4 * DP * smoothstep(fw - 0.9 * DP, fw + 0.3 * DP, t);
        float vs = ventSd(p);
        if (vs < 0.0) {
            ph -= 1.5 * DP * rise(-vs, 0.5 * DP);
            ph -= 0.5 * DP * ventSlats(p);
            if (ventBar(p) < 0.0)
                ph += 0.3 * DP;
        }
        vec2 sq = screwQ(p);
        float sr = 0.042 * BOX.y;
        if (length(sq) < sr) {
            float dome = FRAME_TALL * DP + 0.6 * DP * sqrt(max(1.0 - dot(sq, sq) / (sr * sr), 0.0));
            float cr = min(abs(sq.x + sq.y), abs(sq.x - sq.y)) * 0.7071;
            dome -= 0.45 * DP * (1.0 - smoothstep(0.2 * DP, 0.4 * DP, cr)) * step(length(sq), sr * 0.7);
            ph = dome;
        }
        if (windowSd(p) < 0.0)
            ph += 0.5 * DP * rise(-windowSd(p), 0.5 * DP);
        h = max(h, ph);
    }
    if (h < 0.0)
        return 0.0;
    if (uShape.w > 0.0)
        h = max(h, lensH(p, uShape.yz, uShape.w, 1.6 * DP, 0.0));
    return h;
}

Mat tileM(vec2 p, vec3 n) {
    vec2 c = uShape.yz;
    if (uShape.w > 0.0 && length(p - c) < uShape.w)
        return lensM(p, c, uShape.w, 0.0);
    float led = ledSd(p);
    if (led < 0.0) {
        Mat m = glassM();
        m.emit = CYAN * mix(0.03, 1.5, LIT) * (0.6 + 0.4 * smoothstep(-1.5 * DP, -0.2 * DP, -abs(led)));
        return m;
    }
    float d = plateSd(p);
    if (d > 0.0) {
        Mat m = gun(p, GUN_ROUGH);
        m.emit = CYAN * 0.25 * LIT * exp(-max(led, 0.0) / (1.0 * DP));
        return m;
    }
    float t = -d;
    float fw = FRAME_W * BOX.y;
    vec2 sq = screwQ(p);
    if (length(sq) < 0.042 * BOX.y) {
        Mat m = mat(GUN * 1.4, 1.0, 0.3);
        return m;
    }
    Mat m;
    float vs = ventSd(p);
    if (vs < 0.0) {
        m = mat(srgb(vec3(0.03, 0.035, 0.04)), 0.0, 0.6);
        m.ao = 0.5 + 0.5 * ventSlats(p);
        float vb = ventBar(p);
        if (vb < 0.0) {
            m = glassM();
            m.emit = PALE * mix(0.05, 1.0, LIT);
        }
        return m;
    }
    if (t < fw) {
        m = gun(p, GUN_ROUGH);
        m.ao = 0.7 + 0.3 * smoothstep(0.0, 0.8 * DP, t);
    } else {
        vec4 a = atlas(p * 0.35);
        m = mat(INNER * mix(0.92, 1.06, a.b), 1.0, INNER_ROUGH);
        m.ao = 0.4 + 0.6 * smoothstep(0.0, 2.5 * DP, t - fw);
        float ws = windowSd(p);
        float tr = plateDeco(p);
        if (ws < 0.0) {
            // the circuit's window: smoked glass, lighter than the panel, its edge a cyan line
            m = glassM();
            m.base = srgb(vec3(0.16, 0.20, 0.23));
            m.emit = PALE * tr * mix(0.12, 0.42, LIT);
            m.emit += CYAN * 0.5 * (1.0 - smoothstep(0.2 * DP, 0.6 * DP, -ws)) * mix(0.2, 1.0, LIT);
        } else {
            m.emit = PALE * tr * mix(0.08, 0.30, LIT);
        }
        if (uShape.w <= 0.0) {
            // no lens: the glyph lit on the panel
            vec2 g = glyphSd(p);
            m.emit += PALE * (1.0 - smoothstep(-0.5, 0.5, g.x)) * mix(0.35, 1.1, LIT);
        }
        if (uShape.w > 0.0) {
            float cs = length(sunward(p, 3.6 * DP) - c) - uShape.w;
            m.shadow *= 1.0 - 0.6 * castBy(cs, 1.5 * DP);
        }
    }
    return m;
}

// a round toggle's lens, with its lugs; style 1: a wide tile's, sliding along its plate (no lugs)
float coinPartH(vec2 p) {
    return max(lensH(p, uShape.xy, uShape.z, 0.0, STYLE > 0.5 ? 0.0 : 1.0), 0.0);
}

// --- a slider: a dark slot in the card, the fill a lit pale-blue rod in it (the on texture all lit, split where the
// fill ends); its scale, figures and the icon's HUD drawn as light (post)
float tubeSd(vec2 p) {
    return sdBox(p - vec2((uShape.y + uShape.z) * 0.5, BOX.y * 0.5), vec2((uShape.z - uShape.y) * 0.5, uShape.w * 0.5),
                 uShape.w * 0.5);
}

float trackH(vec2 p) {
    float gd = tubeSd(p);
    float h = 0.0;
    float rim = 1.0 * DP;
    if (gd < rim) {
        h = 1.4 * DP * bead(gd + rim, 2.0 * rim) * step(-rim, gd);
        if (gd < 0.0) {
            float u = (p.y - BOX.y * 0.5) / (uShape.w * 0.5);
            h = -1.2 * DP * rise(-gd, 0.6 * DP) + (ON > 0.5 ? 1.0 : 0.3) * DP * sqrt(max(1.0 - u * u, 0.0));
        }
    }
    float g = glyphSd(p).x;
    if (g < 0.5 * DP)
        h = max(h, 0.6 * DP * rise(0.5 * DP - g, 0.6 * DP));
    return h + 2.0 * DP;
}

// the scale round the tube: ticks under and over it (its figures, 0 and 100, are the slider's text); a sun's rays round
// the icon or a sound's wave before it
float scale(vec2 p) {
    float y = p.y - BOX.y * 0.5;
    float x0 = uShape.y, x1 = uShape.z;
    float v = 0.0;
    float k = 0.4 * DP;
    float pitch = (x1 - x0) / 25.0;
    float i = floor((p.x - x0) / pitch + 0.5);
    float dx = abs(p.x - x0 - i * pitch);
    float major = mod(i, 5.0) < 0.5 ? 1.0 : 0.0;
    float y0 = uShape.w * 0.5 + 3.0 * DP;
    float len = major > 0.5 ? 3.2 * DP : 1.6 * DP;
    if (p.x > x0 - k && p.x < x1 + k && i >= 0.0 && i <= 25.0) {
        float under = step(y0, y) * step(y, y0 + len);
        float over = step(-y0 - len, y) * step(y, -y0) * major;
        v = max(v, (under + over) * (1.0 - smoothstep(k * 0.5, k * 1.2, dx)) * (0.45 + 0.55 * major));
    }
    vec2 ic = vec2(uShape2.x, BOX.y * 0.5);
    vec2 iq = p - ic;
    float ir = length(iq);
    float r0 = uGlyph.z * 0.42, r1 = uGlyph.z * 0.62;
    if (STYLE > 0.5 && STYLE < 1.5) {
        // eight rays round the sun, long and short in turn
        float a = atan(iq.y, iq.x);
        float s8 = fract(a / (PI / 4.0) + 0.5) - 0.5;
        float longer = mod(floor(a / (PI / 4.0) + 0.5), 2.0);
        float reach = mix(r1 * 0.85, r1 * 1.15, longer);
        float width = mix(0.9, 0.25, clamp((ir - r0) / (reach - r0), 0.0, 1.0)) * 1.2 * DP;
        float ray = step(r0, ir) * step(ir, reach) * (1.0 - smoothstep(width * 0.5, width, abs(s8) * ir * PI / 4.0));
        v = max(v, ray * 0.8);
        v = max(v, 0.35 * (1.0 - smoothstep(k * 0.5, k * 1.5, abs(ir - r0 * 0.98))));
    } else if (STYLE > 1.5) {
        // a wave before the icon
        float wx = ic.x - r0 - 0.5 * DP - p.x;
        float span = ic.x - r0 - 1.0 * DP;
        if (wx > 0.0 && wx < span) {
            float bar = floor(wx / (1.5 * DP));
            float env = sin(clamp(wx / span, 0.0, 1.0) * PI);
            float bh = (0.2 + 0.8 * hash12(vec2(bar, 5.0))) * env * 7.0 * DP + 0.4 * DP;
            float inBar = step(fract(wx / (1.5 * DP)), 0.5) * step(abs(iq.y), bh);
            v = max(v, inBar * 0.75);
        }
    }
    return v;
}

Mat trackM(vec2 p, vec3 n) {
    float g = glyphSd(p).x;
    if (g < 0.5 * DP + 0.4) {
        Mat m = mat(GLYPH_METAL, 1.0, GLYPH_ROUGH);
        m.emit = PALE * 0.08;
        return m;
    }
    float gd = tubeSd(p);
    if (gd >= 0.0) {
        Mat m = mat(BLACK * 3.0, 1.0, 0.35);
        m.alpha = 1.0 - smoothstep(0.6 * DP, 1.0 * DP, gd);
        return m;
    }
    Mat m;
    float u = (p.y - BOX.y * 0.5) / (uShape.w * 0.5);
    if (ON > 0.5) {
        // the lit rod: pale blue, brightest along its middle
        m = glassM();
        m.base = ROD * 0.55;
        m.coat = 0.5;
        m.emit = mix(CYAN, PALE, 0.65) * 0.14 * (0.30 + 0.75 * (1.0 - u * u));
    } else {
        m = glassM();
        m.ao = 0.5 + 0.5 * smoothstep(0.0, uShape.w * 0.6, -gd);
    }
    return m;
}

// --- the knob: a big black knurled cylinder seen from above, its top spun, a bevel between
float knobH(vec2 p) {
    vec2 q = p - BOX * 0.5;
    float r = min(BOX.x, BOX.y) * 0.5;
    float t = r - length(q);
    if (t < 0.0)
        return 0.0;
    float a = atan(q.y, q.x);
    float skirt = 0.2 * r;
    float n = floor(2.0 * PI * r / (1.4 * DP));
    float ridge = 0.5 + 0.5 * cos(a * n);
    float h = 6.0 * DP * rise(t, 1.2 * DP);
    if (t < skirt)
        h -= 0.6 * DP * (1.0 - ridge) * smoothstep(0.0, 0.5 * DP, t);
    h -= 0.5 * DP * exp(-pow((t - skirt) / (0.4 * DP), 2.0));
    if (t > skirt)
        h += 0.5 * DP * rise(t - skirt, 2.0 * DP);
    return h;
}

Mat knobM(vec2 p, vec3 n) {
    vec2 q = p - BOX * 0.5;
    float r = min(BOX.x, BOX.y) * 0.5;
    float t = r - length(q);
    if (t < 0.2 * r) {
        Mat m = mat(BLACK * 2.6, 1.0, 0.3);
        return m;
    }
    float streak = texture2D(cogl_sampler2, vec2(atan(q.y, q.x) / (2.0 * PI), length(q) / uAtlas.x)).a;
    Mat m = mat(BLACK * mix(2.2, 3.4, streak), 1.0, 0.32);
    m.brushed = 0.6;
    m.tdir = normalize(vec2(-q.y, q.x) + 1e-4);
    return m;
}

// --- a side button: a dark glass dome in a black ring, its glyph pale blue; a thin cyan line round the glass when on
float buttonH(vec2 p) {
    return max(lensH(p, uShape.xy, uShape.z, 0.0, 0.0), 0.0);
}

Mat buttonM(vec2 p, vec3 n) {
    return lensM(p, uShape.xy, uShape.z, 0.0);
}

// --- the footer's buttons: a gunmetal coin, its bezel a gear's eight broad teeth, a dark groove inside it, then a dark
// grey face a little domed; the glyph raised on it, pale blue, solid. Fractions of the coin's radius r (the teeth's
// tips):
const float GEAR_ROOT = 0.90;           // the bezel's edge between the teeth
const float GEAR_TOOTH = 0.20;          // a tooth's half width at its root (a little less at its tip)
const float GEAR_FACE = 0.68;           // the face's edge, the groove just outside it

float coinEdge(vec2 q, float r) {
    float sector = PI / 4.0;
    float a = atan(q.y, q.x);
    float k = floor(a / sector + 0.5);
    float c = cos(k * sector), sn = sin(k * sector);
    vec2 rq = vec2(c * q.x + sn * q.y, -sn * q.x + c * q.y);
    // a tooth: a box narrowing to its tip, rounded
    float along = clamp((rq.x - GEAR_ROOT * r) / ((1.0 - GEAR_ROOT) * r), 0.0, 1.0);
    float hw = r * (GEAR_TOOTH - 0.02 * along);
    float tooth = sdBox(rq - vec2(r * (GEAR_ROOT + 1.0) * 0.5 - 0.04 * r, 0.0),
        vec2(r * (1.0 - GEAR_ROOT) * 0.5 + 0.04 * r, hw), 0.05 * r);
    return min(length(q) - GEAR_ROOT * r, tooth);
}

float footGlyphD(vec2 p) {
    return glyphSd(p).x - 0.3 * DP;
}

// style 1: the glyph alone, raised in the same pale metal (a media control's)
float bareGlyphH(vec2 p) {
    return 1.6 * DP * rise(-(footGlyphD(p) - 0.6 * DP), 0.9 * DP);
}

Mat bareGlyphM(vec2 p) {
    float up = 1.0 - smoothstep(-0.5 * BOX.y, 0.5 * BOX.y, p.y - BOX.y * 0.5);
    Mat m = mat(PALE * mix(0.55, 0.80, up), 1.0, 0.3);
    m.emit = PALE * mix(0.06, 0.10, up);
    return m;
}

float glyphPartH(vec2 p) {
    if (STYLE > 0.5)
        return bareGlyphH(p);
    vec2 q = p - BOX * 0.5;
    float r = min(BOX.x, BOX.y) * 0.5;
    float d = coinEdge(q, r);
    if (d > 0.0)
        return 0.0;
    float rr = length(q);
    float fr = GEAR_FACE * r;
    float top = 2.8 * DP;
    // the bezel, one piece with its teeth: rounded over at its outer edge, one broad crown
    float h = top * rise(-d, 1.2 * DP) + 0.7 * DP * bead(rr - fr - 1.0 * DP, r - fr - 1.0 * DP);
    float groove = fr + 0.6 * DP;
    if (rr < groove + 1.2 * DP) {
        float u = rr / fr;
        float face = top - 0.8 * DP + 0.8 * DP * (1.0 - u * u);
        float gv = smoothstep(groove - 0.4 * DP, groove + 1.2 * DP, rr);
        h = mix(face, h, gv);
        h -= 1.0 * DP * exp(-pow((rr - groove) / (0.45 * DP), 2.0));
        h += 1.0 * DP * rise(-footGlyphD(p), 0.6 * DP) * step(rr, fr);
    }
    return h;
}

Mat glyphPartM(vec2 p, vec3 n) {
    if (STYLE > 0.5)
        return bareGlyphM(p);
    vec2 q = p - BOX * 0.5;
    float r = min(BOX.x, BOX.y) * 0.5;
    float rr = length(q);
    float fr = GEAR_FACE * r;
    float gd = footGlyphD(p);
    Mat m;
    if (rr > fr + 0.3 * DP) {
        // the bezel: satin painted gunmetal, dark blue-grey, not polished
        m = mat(srgb(vec3(0.26, 0.28, 0.31)) * mix(0.94, 1.04, atlas(p * 0.35).b), 0.0, 0.45);
        m.coat = 0.12;
    } else {
        // the face: dark grey, spun a little; the glyph on it pale satin metal, lighter at its top, a little lit (its
        // edge blended over a pixel: the two are both metals)
        float streak = texture2D(cogl_sampler2, vec2(atan(q.y, q.x) / (2.0 * PI), rr / uAtlas.x)).a;
        m = mat(srgb(vec3(0.19, 0.205, 0.23)) * mix(0.9, 1.08, streak), 0.0, 0.45);
        m.coat = 0.2;
        m.ao *= 0.55 + 0.45 * smoothstep(0.0, 2.0 * DP, fr - rr);
        float cov = 1.0 - smoothstep(-0.5, 0.5, gd);
        float up = 1.0 - smoothstep(-0.5 * r, 0.5 * r, q.y);
        m.shadow *= mix(1.0 - 0.6 * castBy(footGlyphD(sunward(p, 1.0 * DP)), 0.7 * DP), 1.0, cov);
        m.base = mix(m.base, PALE * mix(0.55, 0.80, up), cov);
        m.metal = mix(m.metal, 1.0, cov);
        m.rough = mix(m.rough, 0.3, cov);
        m.emit = PALE * mix(0.06, 0.10, up) * cov;
    }
    m.ao *= 1.0 - 0.45 * exp(-pow((rr - fr - 0.6 * DP) / (0.5 * DP), 2.0));
    return m;
}

// --- a pill (the media card's): a plate with vent tabs on its edges, a gauge's arc at each end, and an inner pill of
// lighter glass in a thin frame (uShape2: its start and end x)
float innerD(vec2 p) {
    if (uShape2.y <= uShape2.x)
        return 1e4;
    float ih = BOX.y * 0.56;
    vec2 c = vec2((uShape2.x + uShape2.y) * 0.5, BOX.y * 0.5);
    return sdBox(p - c, vec2((uShape2.y - uShape2.x) * 0.5, ih * 0.5), ih * 0.5);
}

float pillTabs(vec2 p) {
    float y = min(p.y, BOX.y - p.y);
    float x1 = abs(p.x - BOX.x * 0.2), x2 = abs(p.x - BOX.x * 0.8);
    float hw = 0.09 * BOX.x - 0.9 * y;
    return max(min(x1, x2) - hw, y - 3.6 * DP);
}

float pillH(vec2 p) {
    vec2 hb = BOX * 0.5;
    float t = -sdBox(p - hb, hb, uShape.x);
    if (t < 0.0)
        return 0.0;
    float h = 3.0 * DP * rise(t, 1.4 * DP);
    h -= 1.0 * DP * smoothstep(2.6 * DP, 3.4 * DP, t);
    float tb = pillTabs(p);
    if (tb < 0.0)
        h -= 1.2 * DP * rise(-tb, 0.5 * DP);
    float id = innerD(p);
    if (id < 1.0 * DP)
        h += 0.5 * DP * rise(1.0 * DP - id, 1.0 * DP);
    return h;
}

Mat pillM(vec2 p, vec3 n) {
    vec2 hb = BOX * 0.5;
    float t = -sdBox(p - hb, hb, uShape.x);
    Mat m = t < 3.4 * DP ? gun(p, GUN_ROUGH) : mat(INNER * 0.8, 1.0, INNER_ROUGH);
    m.ao *= 0.5 + 0.5 * smoothstep(3.0 * DP, 5.0 * DP, t) + 0.5 * step(t, 3.0 * DP);
    float tb = pillTabs(p);
    if (tb < 0.0) {
        m = mat(srgb(vec3(0.03, 0.035, 0.04)), 0.0, 0.6);
        float y = min(p.y, BOX.y - p.y);
        float bar = step(abs(fract(p.x / BOX.x * 2.5 + 0.0) - 0.5), 0.12);
        float x1 = abs(p.x - BOX.x * 0.2), x2 = abs(p.x - BOX.x * 0.8);
        float lit = step(min(x1, x2), 0.045 * BOX.x) * step(abs(y - 1.8 * DP), 0.5 * DP);
        m.emit = PALE * lit * 0.9;
        m.ao = 0.5 + 0.5 * step(0.5, fract((p.x + y) / (1.5 * DP))) * (1.0 - lit);
    }
    float id = innerD(p);
    if (id < 0.0) {
        m = glassM();
        m.base = srgb(vec3(0.20, 0.23, 0.26));
        m.coat = 0.8;
    }
    return m;
}

// --- a notification's card: a gunmetal plate, its corners cut, a bevel round it and a fine groove inside that; screws
// in the cut corners, a short cyan light at its start (its rows are cut to any height: skin.js setSlices)
float cardSd(vec2 p) {
    return sdChamfer(p - BOX * 0.5, BOX * 0.5, 0.8 * DP, uShape.x);
}

vec2 cardScrewQ(vec2 p) {
    vec2 q = abs(p - BOX * 0.5);
    return q - (BOX * 0.5 - vec2(0.55 * uShape.x + 1.6 * DP));
}

float cardH(vec2 p) {
    float t = -cardSd(p);
    if (t < 0.0)
        return 0.0;
    float h = CARD_TALL * DP * rise(t, CARD_BEVEL * DP);
    h -= 0.35 * DP * exp(-pow((t - CARD_GROOVE * DP) / (0.35 * DP), 2.0));
    float sr = length(cardScrewQ(p));
    if (sr < 1.5 * DP)
        h += 0.5 * DP * sqrt(max(1.0 - pow(sr / (1.5 * DP), 2.0), 0.0)) - 0.25 * DP *
            step(min(abs(cardScrewQ(p).x), abs(cardScrewQ(p).y)), 0.2 * DP);
    return h;
}

Mat cardM(vec2 p) {
    float t = -cardSd(p);
    Mat m = t < CARD_BEVEL * DP ? gun(p, GUN_ROUGH) : gun(p, INNER_ROUGH);
    if (t > CARD_BEVEL * DP)
        m.base = INNER * mix(0.94, 1.06, atlas(p * 0.35).b);
    m.ao *= 1.0 - 0.5 * exp(-pow((t - CARD_GROOVE * DP) / (0.4 * DP), 2.0));
    if (length(cardScrewQ(p)) < 1.5 * DP)
        m = gun(p, 0.26);
    // the lights at its start: a short bar in the groove's line under its top corner and one over its bottom corner
    // (in the ends, which are never cut: skin.js setSlices)
    float e = min(p.y, BOX.y - p.y);
    float bar = step(abs(t - CARD_GROOVE * DP), 0.45 * DP) * step(p.x, BOX.x * 0.5) *
        step(uShape.x + 1.0 * DP, e) * step(e, uShape.x + 6.0 * DP);
    m.emit += CYAN * 0.55 * bar;
    return m;
}

float H(vec2 p) {
    if (PARTID < 0.5) return tileH(p);
    if (PARTID < 1.5) return coinPartH(p);
    if (PARTID < 2.5) return trackH(p);
    if (PARTID < 3.5) return knobH(p);
    if (PARTID < 4.5) return buttonH(p);
    if (PARTID < 5.5) return glyphPartH(p);
    if (PARTID < 6.5) return 0.0;
    if (PARTID < 7.5) return pillH(p);
    if (PARTID > 8.5) return cardH(p);
    return 0.0;
}

Mat M(vec2 p, vec3 n) {
    if (PARTID < 0.5) return tileM(p, n);
    if (PARTID < 1.5) return lensM(p, uShape.xy, uShape.z, STYLE > 0.5 ? 0.0 : 1.0);
    if (PARTID < 2.5) return trackM(p, n);
    if (PARTID < 3.5) return knobM(p, n);
    if (PARTID < 4.5) return buttonM(p, n);
    if (PARTID < 5.5) return glyphPartM(p, n);
    if (PARTID > 8.5) return cardM(p);
    if (PARTID < 6.5 || PARTID > 7.5) {
        Mat m = mat(vec3(0.0), 0.0, 1.0);
        m.alpha = 0.0;
        return m;
    }
    return pillM(p, n);
}

float outline(vec2 p) {
    if (PARTID < 0.5) return min(plateSd(p), railSd(p));
    if (PARTID < 1.5) {
        vec2 q = p - uShape.xy;
        if (STYLE > 0.5)
            return length(q) - uShape.z;
        return min(length(q) - lensR(uShape.z, 1.0), lugD(q, uShape.z));
    }
    if (PARTID < 2.5) return min(tubeSd(p) - 1.0 * DP, glyphD(p) - 0.5 * DP);
    if (PARTID < 3.5) return length(p - BOX * 0.5) - min(BOX.x, BOX.y) * 0.5;
    if (PARTID < 4.5) return length(p - uShape.xy) - uShape.z;
    if (PARTID < 5.5) return STYLE > 0.5 ? footGlyphD(p) - 0.6 * DP : coinEdge(p - BOX * 0.5, min(BOX.x, BOX.y) * 0.5);
    if (PARTID > 8.5) return cardSd(p);
    if (PARTID > 7.5) return 1e4;
    return sdBox(p - BOX * 0.5, BOX * 0.5, uShape.x);
}

float lift() {
    if (PARTID > 1.5 && PARTID < 2.5) return 0.8 * DP;
    if (PARTID > 2.5 && PARTID < 3.5) return 6.0 * DP;
    if (PARTID > 5.5 && PARTID < 6.5) return 0.0;
    if (PARTID > 8.5) return 2.2 * DP;
    if (PARTID > 7.5) return 0.0;
    if (PARTID > 4.5 && PARTID < 5.5 && STYLE > 0.5) return 2.0 * DP;
    // a lens on stands higher, its shadow longer
    if ((PARTID > 0.5 && PARTID < 1.5) || (PARTID > 3.5 && PARTID < 4.5)) return (ON > 0.5 ? 5.2 : 3.0) * DP;
    return 4.0 * DP;
}

float dropShadow(vec2 p, float d) {
    float l = lift();
    if (l <= 0.0)
        return 0.0;
    // the element's shadow on the screen falls away from the sun: p is in it where moving it towards the sun meets the
    // element; and a contact shadow round its foot, a pixel on its lit side
    float ds = outline(sunward(p, l * 0.7));
    float soft = 0.65 * castBy(ds, l * 0.8);
    vec2 e = vec2(1.0, 0.0);
    float side = shadeSide(vec2(outline(p + e.xy) - outline(p - e.xy), outline(p + e.yx) - outline(p - e.yx)));
    float contact = 0.55 * mix(0.3, 1.0, side) * exp(-max(d, 0.0) / (mix(0.33, 0.9, side) * DP));
    return max(soft, contact) * smoothstep(-0.5, 0.5, d);
}

// lines drawn as light over what is there: the slider's scale, a card's frame
vec4 glow(vec4 c, vec3 rgb, float a) {
    vec4 l = vec4(rgb * a, a);
    return l + c * (1.0 - l.a);
}

// the sun's HUD round the brightness icon: an arc, four long points and four short ones outside it
float sunHud(vec2 p) {
    vec2 ic = vec2(uShape2.x, BOX.y * 0.5);
    vec2 q = p - ic;
    float r = length(q);
    float a = atan(q.y, q.x);
    float R = uGlyph.z * 0.62;
    float k = 0.32 * DP;
    float arc = (1.0 - smoothstep(k * 0.5, k * 1.6, abs(r - R))) * step(0.12, abs(fract(a / (2.0 * PI) + 0.125) - 0.5));
    float s4 = abs(fract(a / (0.5 * PI) + 0.5) - 0.5) * 0.5 * PI;
    float s8 = abs(fract(a / (0.25 * PI)) - 0.5) * 0.25 * PI;
    float spike = step(R + 0.8 * DP, r) * step(r, R + 6.0 * DP) *
        step(s4 * r, 1.3 * DP * (1.0 - (r - R - 0.8 * DP) / (5.2 * DP)));
    float small = step(R + 0.8 * DP, r) * step(r, R + 2.6 * DP) * step(s8 * r, 0.7 * DP) * (1.0 - step(s4 * r, 1.4 * DP));
    return max(arc * 0.8, max(spike, small * 0.6));
}

vec4 post(vec2 p, vec4 c) {
    if (PARTID > 1.5 && PARTID < 2.5) {
        float v = scale(p) * 0.85;
        if (STYLE > 0.5 && STYLE < 1.5)
            v = max(v, sunHud(p));
        return glow(c, vec3(0.70, 0.82, 0.92), v);
    }
    if (PARTID > 5.5 && PARTID < 6.5) {
        // a card: dark slate glass, a thin frame, an inner one broken at the corners, lines ending in dots at its
        // corners, cyan marks at its sides
        float d = outline(p);
        float inside = clamp(0.5 - d, 0.0, 1.0);
        float k = 0.35 * DP;
        vec4 col = vec4(vec3(0.17, 0.195, 0.22) * 0.78, 0.78) * inside;
        float rim = inside * (1.0 - smoothstep(k, 2.2 * k, -d));
        vec2 e = BOX * 0.5 - abs(p - BOX * 0.5);
        float near = step(min(e.x, e.y), 1e4);
        float inner = 1.0 - smoothstep(k * 0.5, k * 1.6, abs(-d - 4.0 * DP));
        float corner = step(e.x, uShape.x * 1.1) * step(e.y, uShape.x * 1.1);
        float topLine = (1.0 - smoothstep(k * 0.5, k * 1.6, abs(e.y - 4.0 * DP))) * step(uShape.x, e.x) *
            step(e.x, uShape.x + 0.2 * BOX.x);
        float dotAt = 1.0 - smoothstep(0.7 * DP, 1.1 * DP, length(vec2(e.x - uShape.x - 0.2 * BOX.x, e.y - 4.0 * DP)));
        float side = step(abs(p.y - BOX.y * 0.5), 5.0 * DP) * step(e.x, 2.2 * DP) * step(1.2 * DP, e.x);
        col = glow(col, vec3(0.62, 0.70, 0.78), rim * 0.45 + inner * corner * 0.35 + topLine * 0.4 + dotAt * 0.5);
        col = glow(col, CYAN, side * 0.95);
        return col;
    }
    if (PARTID > 7.5 && PARTID < 8.5) {
        // the decorations behind: 1 a radar (rings, a crosshair, a sweep fading behind its arm); 2 a corner's bracket
        // (an L of two lines and a few ticks along them)
        float k = 0.3 * DP;
        float v = 0.0;
        if (STYLE < 1.5) {
            vec2 c = BOX * 0.5;
            vec2 q = p - c;
            float r = length(q), R = min(BOX.x, BOX.y) * 0.46;
            for (int i = 1; i <= 3; i++) {
                float ri = R * float(i) / 3.0;
                v = max(v, (1.0 - smoothstep(k * 0.5, k * 1.6, abs(r - ri))) * (0.35 + 0.15 * float(i)));
            }
            vec2 a = abs(q);
            float cross = min(a.x, a.y);
            v = max(v, 0.4 * (1.0 - smoothstep(k * 0.5, k * 1.6, cross)) * step(r, R * 1.12));
            float ang = atan(-q.y, q.x);
            float arm = 0.78;
            float behind = mod(arm - ang, 2.0 * PI);
            float sweep = step(r, R) * exp(-behind * 2.2) * 0.35;
            float armLine = (1.0 - smoothstep(k * 0.5, k * 1.8, abs(dot(q, vec2(-sin(arm), -cos(arm)))))) *
                step(0.0, dot(q, vec2(cos(arm), -sin(arm)))) * step(r, R);
            v = max(v, max(sweep, armLine * 0.8));
        } else {
            vec2 q = p - vec2(3.0 * DP);
            float lx = (1.0 - smoothstep(k * 0.5, k * 1.6, abs(q.y))) * step(0.0, q.x) * step(q.x, BOX.x - 6.0 * DP);
            float ly = (1.0 - smoothstep(k * 0.5, k * 1.6, abs(q.x))) * step(0.0, q.y) * step(q.y, BOX.y - 6.0 * DP);
            float tick = step(abs(fract(q.x / (6.0 * DP)) - 0.5), 0.05) * step(0.0, q.y) * step(q.y, 1.6 * DP) +
                step(abs(fract(q.y / (6.0 * DP)) - 0.5), 0.05) * step(0.0, q.x) * step(q.x, 1.6 * DP);
            v = max(max(lx, ly), tick * 0.7);
        }
        return vec4(vec3(0.55, 0.72, 0.85) * 0.5 * v, 0.5 * v);
    }
    if (PARTID > 6.5 && PARTID < 7.5) {
        // the media pill's gauges: an arc at each end with ticks, a frame round the inner pill
        float k = 0.32 * DP;
        float v = 0.0;
        for (int i = 0; i < 2; i++) {
            float side = float(i) * 2.0 - 1.0;
            vec2 ac = vec2(BOX.x * 0.5 + side * (BOX.x * 0.5 - BOX.y * 0.5), BOX.y * 0.5);
            vec2 q = p - ac;
            float r = length(q);
            float R = BOX.y * 0.36;
            float facing = side * q.x;
            float arc = (1.0 - smoothstep(k * 0.5, k * 1.6, abs(r - R))) * step(0.0, facing);
            float a = atan(q.y, q.x * side);
            float tick = step(R + 1.0 * DP, r) * step(r, R + 2.4 * DP) * step(abs(fract(a / 0.16) - 0.5), 0.12) *
                step(abs(a), 1.2);
            v = max(v, max(arc * 0.5, tick * 0.4));
        }
        float id = innerD(p);
        v = max(v, 0.5 * (1.0 - smoothstep(k * 0.5, k * 1.6, abs(id - 2.0 * DP))) *
            step(0.25, abs(fract(p.x / (BOX.x * 0.08)) - 0.5)));
        return glow(c, vec3(0.65, 0.78, 0.9), v * c.a);
    }
    return c;
}
`;
