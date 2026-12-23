// VibeOS Business's look (Settings > Home screen > Top shade: VibeOS Business): leather, walnut and dark steel in
// polished rose gold. Its materials are here in one place, BUSINESS_MATERIALS, for everything drawn in the look (the
// shade's bake below, and what matches it elsewhere: the icon pack, the apps' styling, the launcher's clock).
//
// BUSINESS: the look's numbers for the JS side (skin.js): the labels' colours, the sun. BUSINESS_GLSL: its part of
// the bake (skinglsl.js says what each part's functions give and what the uniforms hold).

// Colours: sRGB 0..255 where they are seen as colours (an albedo), linear 0..1 for a metal's reflectance (F0).
// Sizes: dp, or a fraction of the element's height where they grow with it.
export const BUSINESS_MATERIALS = {
    // polished rose gold: every rim, ring, lip and the knob; F0 (linear) and its roughness
    roseGold: {f0: [0.95, 0.53, 0.28], rough: 0.15},
    // the glyphs' bronze, lit to a bright cream (a toggle on) and dull dark (off); a lit glyph's, ring's and
    // groove's glow, linear
    bronze: {on: [1.0, 0.84, 0.62], off: [0.30, 0.22, 0.17], roughOn: 0.20, roughOff: 0.58},
    glow: [1.0, 0.56, 0.26],
    // A toggle's coin on and off, told apart at a glance: on, raised by rise (dp), its ring lit (ringGlow of the glow
    // on its crown) and its glyph glowing (glyphGlow); off, sunk by sink (dp), its ring dulled to offRing of its
    // colour and rougher, its face to offFace, no light anywhere
    coinState: {rise: 1.3, sink: 1.1, ringGlow: 0.34, glyphGlow: 0.30, offRing: 0.40, offRough: 0.36, offFace: 0.55},
    // A wide tile's track (its coin slides along it, on at its start, off at its end): on, a warm light inside its rim
    // (glow of the glow) and its field a little lit (onField); off, its rim dulled to offRim, the field to offField
    trackState: {glow: 0.26, onField: 1.12, offRim: 0.62, offField: 0.80},
    // the rims: a polished round band (a small round up the outside, then the band, down inside to the field), its
    // width a fraction of the element's height, its crown's height and the field's level inside it (dp above the screen)
    rim: {width: 0.060, tall: 4.8, field: 2.6},
    // the coins: their ring a fraction of the radius (the round toggles', a wide tile's, a side button's), the crown's
    // height above what they stand on, the face's below it
    coin: {ring: 0.21, tileRing: 0.16, buttonRing: 0.17, tall: 3.8, face: 1.8},
    // pebbled leather: dark brown, mottled; its pebbles dp across, their relief (dp); a little sheen
    leather: {dark: [28, 19, 13], light: [54, 37, 26], grain: 1.5, relief: 0.16, sheen: 0.10},
    // the stitches: thread colour, how far in from the rim (dp) and their pitch (dp)
    thread: {color: [150, 128, 106], inset: 4.0, pitch: 6.0},
    // saffiano leather (a fine cross-hatch pressed in) and a woven charcoal (the double-rimmed tile's)
    saffiano: {dark: [32, 25, 21], light: [50, 38, 32], pitch: 0.9},
    woven: {dark: [30, 29, 28], light: [58, 56, 54], pitch: 1.5},
    // dark steel, brushed (the pill, a plate) or spun (the coins' faces): F0 (linear), roughness
    steel: {f0: [0.075, 0.071, 0.066], rough: 0.44},
    // walnut under lacquer: its dark and light wood (sRGB), the grain lines' pitch (dp) and how far they wander (dp)
    walnut: {dark: [34, 18, 10], light: [98, 60, 36], pitch: 2.8, wander: 14.0, lacquer: 0.3},
    // the ruler: dark satin, ticks in bronze
    ruler: {color: [46, 45, 40]},
    // the sliders: the slab's rim and the slot (fractions of the slab's height), the handle (of the slab's height:
    // width and height) and its knurl's pitch (dp)
    slider: {rim: 0.068, slot: 0.12, handle: [0.34, 1.10], knurl: 2.3},
    // a notification's card: leather in a thin rose-gold rim, its width, its crown's height and the leather's level
    // inside it (dp), its corners' radius (dp)
    card: {rim: 1.6, tall: 2.6, field: 1.5, radius: 18, panelRim: 0.9, panelTone: 0.62},
    // the labels: cream, embossed; a pill's, near white
    cream: [226, 199, 168],
    pillText: [232, 227, 216],
};

const M = BUSINESS_MATERIALS;

export const BUSINESS = {
    name: 'business',
    light: [-0.45, -0.62, 0.64],
    text: {label: M.cream, secondary: [189, 167, 148], dim: [130, 112, 96], pill: M.pillText,
        highlight: [255, 236, 210, 0.10], shadow: [0, 0, 0, 0.90], depth: 1.5, weight: 700, secondaryWeight: 600},
    glyph: [214, 168, 120],
    press: [255, 236, 210, 0.10],
    margin: 10,
    grain: M.leather.grain,
    // over the blurred screen behind the shade: a warm near black, most of the way
    tint: [40, 31, 25, 0.78],
    // the elements' geometry where it is the look's own (reference px: 3 a dp). A slider: the slab's height; the
    // slot's start, its end from the slab's end and its height; the handle's width and height; the icon's centre x
    // and size. The footer's buttons: their box and their glyph's.
    slider: {height: 132, slot: [120, 44, 16], knob: [46, 146], icon: [78, 72]},
    footer: {box: 104, glyph: 78},
    // the notifications: a card's corners, the height its picture is baked at (a collapsed row's) and how it is cut
    // to others (skin.js setSlices: its ends, the cross-fades; an expanded row is most often shorter than it), the
    // panel's picture's height; the app's circle's glyph
    // and an action's words. panelStyle: the panel under the cards (and round "No notifications") a card of this style
    // (PART.CARD's: darker, a finer rim) instead of the look's PART.PANEL. icon: the app's coin (PART.COIN), its
    // radius and its face's diameter, of the icon's box; pack: the launcher's icon pack whose icons are this look's
    // coins already (vibeos-launcher/iconpacks/<pack>)
    card: {radius: 54, bake: 600, cap: 66, blend: 36, panelBake: 1800, glyphOn: [44, 30, 21], panelStyle: 1,
        icon: {r: 0.445, face: 0.68}, pack: 'business'},
    accent: [236, 178, 136],
};

const f = v => Number(v).toFixed(4);
const lin = c => `vec3(${c.map(v => f(v)).join(', ')})`;
const srgb = c => `vec3(${c.map(v => f((v / 255) ** 2.2)).join(', ')})`;

export const BUSINESS_GLSL = `
// --- VibeOS Business (skinbusiness.js: BUSINESS_MATERIALS)
const vec3 ROSE = ${lin(M.roseGold.f0)};
const float ROSE_ROUGH = ${f(M.roseGold.rough)};
const vec3 BRONZE_ON = ${lin(M.bronze.on)};
const vec3 BRONZE_OFF = ${lin(M.bronze.off)};
const float BRONZE_ROUGH_ON = ${f(M.bronze.roughOn)};
const float BRONZE_ROUGH_OFF = ${f(M.bronze.roughOff)};
const vec3 GLOW = ${lin(M.glow)};
const float COIN_RISE = ${f(M.coinState.rise)};
const float COIN_SINK = ${f(M.coinState.sink)};
const float RING_GLOW = ${f(M.coinState.ringGlow)};
const float GLYPH_GLOW = ${f(M.coinState.glyphGlow)};
const float OFF_RING = ${f(M.coinState.offRing)};
const float OFF_ROUGH = ${f(M.coinState.offRough)};
const float OFF_FACE = ${f(M.coinState.offFace)};
const float TRACK_GLOW = ${f(M.trackState.glow)};
const float TRACK_ON_FIELD = ${f(M.trackState.onField)};
const float TRACK_OFF_RIM = ${f(M.trackState.offRim)};
const float TRACK_OFF_FIELD = ${f(M.trackState.offField)};
const float RIM_W = ${f(M.rim.width)};
const float RIM_TALL = ${f(M.rim.tall)};
const float RIM_FIELD = ${f(M.rim.field)};
const float COIN_RING = ${f(M.coin.ring)};
const float TILE_RING = ${f(M.coin.tileRing)};
const float BUTTON_RING = ${f(M.coin.buttonRing)};
const float COIN_TALL = ${f(M.coin.tall)};
const float COIN_FACE = ${f(M.coin.face)};
const vec3 LEATHER_DARK = ${srgb(M.leather.dark)};
const vec3 LEATHER_LIGHT = ${srgb(M.leather.light)};
const float LEATHER_RELIEF = ${f(M.leather.relief)};
const float LEATHER_SHEEN = ${f(M.leather.sheen)};
const vec3 THREAD = ${srgb(M.thread.color)};
const float STITCH_INSET = ${f(M.thread.inset)};
const float STITCH_PITCH = ${f(M.thread.pitch)};
const vec3 SAFFIANO_DARK = ${srgb(M.saffiano.dark)};
const vec3 SAFFIANO_LIGHT = ${srgb(M.saffiano.light)};
const float SAFFIANO_PITCH = ${f(M.saffiano.pitch)};
const vec3 WOVEN_DARK = ${srgb(M.woven.dark)};
const vec3 WOVEN_LIGHT = ${srgb(M.woven.light)};
const float WOVEN_PITCH = ${f(M.woven.pitch)};
const vec3 STEEL = ${lin(M.steel.f0)};
const float STEEL_ROUGH = ${f(M.steel.rough)};
const vec3 WALNUT_DARK = ${srgb(M.walnut.dark)};
const vec3 WALNUT_LIGHT = ${srgb(M.walnut.light)};
const float WALNUT_PITCH = ${f(M.walnut.pitch)};
const float WALNUT_WANDER = ${f(M.walnut.wander)};
const float SLIDER_RIM = ${f(M.slider.rim)};
const float KNURL = ${f(M.slider.knurl)};
const float LACQUER = ${f(M.walnut.lacquer)};
const vec3 RULER = ${srgb(M.ruler.color)};
const vec3 CREAM = ${srgb(M.cream)};
const float CARD_RIM = ${f(M.card.rim)};
const float CARD_TALL = ${f(M.card.tall)};
const float CARD_FIELD = ${f(M.card.field)};
const float CARD_PANEL_RIM = ${f(M.card.panelRim)};
const float CARD_PANEL_TONE = ${f(M.card.panelTone)};
const float PILL_RIM = 0.065;            // a pill's rim, of its height (its crown about 6 px at 140)

// a wide tile's surface (its style): 0 pebbled leather, stitched; 1 woven charcoal in a double rim; 2 saffiano
// leather; 3 brushed steel
#define VARIANT STYLE

// The rims' profile across x = t / w (t px in from its outer edge, w its width), as a fraction of its crown's height:
// rounded up the outside, a broad crown sloping gently down outwards from its peak at 0.75 (so its lit side catches
// the lights and its far side the room), then a short drop to foot by 0.9
float rimProfile(float x, float foot) {
    float h = rise(x, 0.12) * (1.0 - 0.34 * pow(max(0.75 - x, 0.0) / 0.63, 2.0));
    return mix(h, foot, smoothstep(0.75, 0.9, x));
}

// The coins' ring profile across u (0 at the ring's inside, 1 at its outer edge), as a fraction of the crown's height
// over the face's level (face): a lip bead at the inside, one narrow crease, a short ramp up, a broad flat crown from
// 0.30, the outer edge rounded off
float coinProfile(float u, float face) {
    float h = u < 0.1 ? face + 0.10 * bead(u, 0.1) : mix(face, 1.0, smoothstep(0.13, 0.30, u));
    h -= 0.05 * exp(-pow((u - 0.15) / 0.025, 2.0));
    // the whole crown leans a little outwards, so the ring's lit side catches the key and its far side the room
    h *= 1.0 - 0.16 * max(u - 0.30, 0.0) / 0.70;
    return h * rise(1.0 - u, 0.05);
}

Mat rose(vec2 p) {
    Mat m = mat(ROSE, 1.0, ROSE_ROUGH);
    m.rough += 0.06 * atlas(p * 0.5).a;
    return m;
}

// dark steel spun round c (a coin's face): concentric streaks, its highlight a bow across it
Mat spun(vec2 p, vec2 c) {
    vec2 q = p - c;
    float rr = length(q);
    float streak = texture2D(cogl_sampler2, vec2(atan(q.y, q.x) / (2.0 * PI), rr / uAtlas.x)).a;
    Mat m = mat(STEEL * mix(0.90, 1.08, streak), 1.0, STEEL_ROUGH);
    m.brushed = 0.5;
    m.tdir = normalize(vec2(-q.y, q.x) + 1e-4);
    return m;
}

// dark steel brushed across
Mat brushed(vec2 p) {
    vec4 a = atlas(p);
    Mat m = mat(STEEL * mix(0.65, 1.15, a.a), 1.0, STEEL_ROUGH + 0.08);
    m.brushed = 0.85;
    m.tdir = vec2(1.0, 0.0);
    return m;
}

// --- coins: a thick rose-gold ring, double bevelled, round a face of dark spun steel a little domed, the glyph
// raised on it in bronze; standing on a surface at base px. Their height at p, or -1 off them. On, a coin stands
// higher, its ring and glyph lit; off, lower and dull.
float coinTall() {
    return COIN_TALL + (ON > 0.5 ? COIN_RISE : -COIN_SINK);
}

float coinH(vec2 p, vec2 c, float r, float ring, float base, float dome) {
    float rr = length(p - c);
    float t = r - rr;
    if (t < 0.0)
        return -1.0;
    float w = ring * r;
    float top = base + coinTall() * DP;
    float face = top - COIN_FACE * DP;
    if (t < w)
        return top * coinProfile(1.0 - t / w, face / top);
    float u = rr / (r - w);
    float h = face + dome * DP * (1.0 - u * u);
    h -= 0.6 * DP * exp(-pow((t - w - 0.6 * DP) / (0.5 * DP), 2.0));
    vec2 g = glyphSd(p);
    h += 1.1 * DP * rise(0.3 * DP - g.x, 0.8 * DP);
    h -= 0.3 * DP * rise(-g.y, 0.4 * DP);
    return h;
}

// glow: how bright its groove's light is when on
Mat coinM(vec2 p, vec2 c, float r, float ring, float glow) {
    float rr = length(p - c);
    float t = r - rr;
    float w = ring * r;
    if (t < w) {
        Mat m = rose(p);
        // the crease inside the lip, and the foot outside
        float u = 1.0 - t / w;
        m.ao *= 1.0 - 0.5 * exp(-pow((u - 0.15) / 0.03, 2.0));
        m.ao *= 0.75 + 0.25 * smoothstep(0.0, 0.8 * DP, t);
        if (ON > 0.5) {
            // lit: a warm light along its crown
            m.emit = GLOW * RING_GLOW * smoothstep(0.22, 0.42, u) * (1.0 - smoothstep(0.82, 1.0, u));
        } else {
            m.base *= OFF_RING;
            m.rough = max(m.rough, OFF_ROUGH);
        }
        return m;
    }
    vec2 g = glyphSd(p);
    float gx = g.x - 0.3 * DP;
    if (gx < 0.4) {
        Mat m = mat(ON > 0.5 ? BRONZE_ON : BRONZE_OFF, 1.0, ON > 0.5 ? BRONZE_ROUGH_ON : BRONZE_ROUGH_OFF);
        if (ON > 0.5)
            m.emit = GLOW * GLYPH_GLOW;
        return m;
    }
    Mat m = spun(p, c);
    if (ON < 0.5)
        m.base *= OFF_FACE;
    float groove = exp(-pow((t - w - 0.6 * DP) / (0.5 * DP), 2.0));
    m.ao *= 1.0 - 0.4 * groove;
    m.ao *= 0.75 + 0.25 * smoothstep(0.0, 1.0 * DP, t - w);
    float gs = glyphSd(sunward(p, 1.1 * DP)).x - 0.3 * DP;
    m.shadow *= 1.0 - 0.65 * castBy(gs, 0.8 * DP);
    if (ON > 0.5)
        m.emit = GLOW * (0.55 * glow * groove + 0.05 * exp(-max(gx, 0.0) / (2.0 * DP)));
    if (g.y < 0.0)
        m.ao *= 0.5;
    return m;
}

// --- a wide tile: a pill in a rose-gold rim (variant 1: two thin ones), its surface inside, the coin at its start

// how far in from the rim the surface starts, px
float rimWidth() {
    return RIM_W * BOX.y * (VARIANT > 0.5 && VARIANT < 1.5 ? 1.35 : 1.0);
}

float rimH(float t) {
    float w = rimWidth();
    float top = RIM_TALL * DP, foot = RIM_FIELD * DP;
    if (VARIANT > 0.5 && VARIANT < 1.5) {
        // two rims, a dark channel between them
        float w1 = 0.42 * w;
        if (t < w1)
            return top * rimProfile(t / w1, 0.45);
        if (t < 0.56 * w)
            return 0.45 * top;
        return top * 0.9 * rimProfile((t - 0.56 * w) / (0.44 * w), foot / (top * 0.9));
    }
    return top * rimProfile(t / w, foot / top);
}

// the stitches along a line s px in from the rim (tin px in; a: along() on the line): the thread's height 0..1, and
// in hole how near a needle hole is
float stitches(float tin, float s, vec2 a, out float hole) {
    float period = a.y / max(floor(a.y / (STITCH_PITCH * DP) + 0.5), 1.0);
    float fr = fract(a.x / period);
    float len = 0.62;
    float across = (tin - s) / (0.5 * DP);
    float dash = smoothstep(0.02, 0.09, fr) * (1.0 - smoothstep(len - 0.07, len, fr));
    float h = sqrt(max(1.0 - across * across, 0.0)) * dash;
    h *= 0.8 + 0.2 * sin((fr * period / DP + across * 0.6) * 7.0);
    float e = min(fr, min(1.0 - fr, abs(fr - len - 0.04))) * period;
    hole = 1.0 - smoothstep(0.2 * DP, 0.5 * DP, length(vec2(e, tin - s)));
    return h;
}

// the surface's relief at p, tin px in from the rim
float fieldH(vec2 p, float tin) {
    float h = RIM_FIELD * DP;
    if (VARIANT < 0.5) {
        // leather: puffed between the rim and the stitches, pulled in at them, puffed again inside; pebbled
        h += 0.9 * DP * rise(tin, 2.2 * DP);
        float s = STITCH_INSET * DP;
        h -= 0.3 * DP * exp(-pow((tin - s) / (0.8 * DP), 2.0));
        h += 0.6 * DP * rise(tin - s, 9.0 * DP);
        vec2 hb = BOX * 0.5;
        float hole;
        float w = rimWidth();
        h += 0.3 * DP * stitches(tin, s, along(p - hb, hb - w - s, uShape.x - w - s), hole);
        h += LEATHER_RELIEF * DP * atlas(p).r;  // relief: BUSINESS_MATERIALS.leather
        h -= 0.25 * DP * hole;
    } else if (VARIANT < 1.5) {
        // woven: fine diamonds, a slow swirl through them
        h += 0.5 * DP * rise(tin, 2.0 * DP);
        vec2 q = p / (WOVEN_PITCH * DP);
        q += 3.0 * sin(p.yx / (40.0 * DP));
        float wv = abs(sin((q.x + q.y) * PI * 0.5)) * abs(sin((q.x - q.y) * PI * 0.5));
        h += 0.18 * DP * sqrt(wv);
    } else if (VARIANT < 2.5) {
        // saffiano: a cross-hatch pressed into the leather
        h += 0.7 * DP * rise(tin, 2.4 * DP) + 0.4 * DP * rise(tin - 3.0 * DP, 10.0 * DP);
        vec2 q = p / (SAFFIANO_PITCH * DP) + 0.6 * atlas(p * 0.25).b;
        float x1 = abs(fract((q.x + q.y) * 0.5) - 0.5), x2 = abs(fract((q.x - q.y) * 0.5) - 0.5);
        h -= 0.05 * DP * (1.0 - smoothstep(0.0, 0.18, min(x1, x2)));
        h += 0.08 * DP * atlas(p).g;
    } else {
        // steel: a plate, its edge rounded down to the rim
        h += 0.6 * DP * rise(tin, 1.8 * DP);
    }
    return h;
}

Mat fieldM(vec2 p, float tin) {
    Mat m;
    if (VARIANT < 0.5) {
        vec4 a = atlas(p);
        float mottle = atlas(p * 0.3).b;
        m = mat(mix(LEATHER_DARK, LEATHER_LIGHT, mottle) * mix(0.78, 1.04, a.r), 0.0, mix(0.68, 0.58, a.r));
        m.coat = LEATHER_SHEEN;
        float s = STITCH_INSET * DP;
        vec2 hb = BOX * 0.5;
        float w = rimWidth();
        float hole;
        float th = stitches(tin, s, along(p - hb, hb - w - s, uShape.x - w - s), hole);
        if (th > 0.08) {
            m = mat(THREAD * (0.75 + 0.25 * th), 0.0, 0.55);
            m.coat = 0.15;
        }
        m.ao *= 1.0 - 0.8 * hole;
        m.ao *= 1.0 - 0.45 * exp(-pow((tin - s) / (0.9 * DP), 2.0)) * (1.0 - step(0.08, th));
    } else if (VARIANT < 1.5) {
        vec2 q = p / (WOVEN_PITCH * DP);
        q += 3.0 * sin(p.yx / (40.0 * DP));
        float wv = abs(sin((q.x + q.y) * PI * 0.5)) * abs(sin((q.x - q.y) * PI * 0.5));
        m = mat(mix(WOVEN_DARK, WOVEN_LIGHT, 0.25 + 0.6 * sqrt(wv)), 0.0, 0.5);
        m.coat = 0.12;
    } else if (VARIANT < 2.5) {
        float mottle = atlas(p * 0.3).b;
        vec2 q = p / (SAFFIANO_PITCH * DP) + 0.6 * atlas(p * 0.25).b;
        float x1 = abs(fract((q.x + q.y) * 0.5) - 0.5), x2 = abs(fract((q.x - q.y) * 0.5) - 0.5);
        float line = 1.0 - smoothstep(0.0, 0.18, min(x1, x2));
        m = mat(mix(SAFFIANO_DARK, SAFFIANO_LIGHT, mottle) * (1.0 - 0.3 * line), 0.0, 0.5);
        m.coat = 0.2;
    } else {
        m = brushed(p);
    }
    // the seam at the rim's foot
    m.ao *= 0.35 + 0.65 * smoothstep(0.0, 1.6 * DP, tin);
    return m;
}

float tileH(vec2 p) {
    vec2 hb = BOX * 0.5;
    float t = -sdBox(p - hb, hb, uShape.x);
    if (t < 0.0)
        return 0.0;
    float w = rimWidth();
    float h = t < w ? rimH(t) : fieldH(p, t - w);
    if (uShape.w > 0.0)
        h = max(h, coinH(p, uShape.yz, uShape.w, TILE_RING, (RIM_FIELD + 0.9) * DP, 0.5));
    return h;
}

Mat tileM(vec2 p, vec3 n) {
    vec2 c = uShape.yz;
    if (uShape.w > 0.0 && length(p - c) < uShape.w)
        return coinM(p, c, uShape.w, TILE_RING, 0.6);
    vec2 hb = BOX * 0.5;
    float t = -sdBox(p - hb, hb, uShape.x);
    float w = rimWidth();
    Mat m;
    if (t < w) {
        m = rose(p);
        m.ao = 0.7 + 0.3 * smoothstep(0.0, 0.8 * DP, t);
        if (VARIANT > 0.5 && VARIANT < 1.5 && t > 0.42 * w && t < 0.56 * w) {
            m = mat(srgb(vec3(0.08, 0.07, 0.06)), 0.0, 0.6);
            m.ao = 0.4;
        }
        if (ON < 0.5)
            m.base *= TRACK_OFF_RIM;
        return m;
    }
    m = fieldM(p, t - w);
    // the track on: a warm light inside the rim, the field lit a little; off: duller
    if (ON > 0.5) {
        m.base *= TRACK_ON_FIELD;
        m.emit += GLOW * TRACK_GLOW * exp(-(t - w) / (2.2 * DP));
    } else {
        m.base *= TRACK_OFF_FIELD;
    }
    if (uShape.w > 0.0) {
        // the coin's shadow on the field, and its foot's
        float cs = length(sunward(p, (coinTall() + 0.9) * DP) - c) - uShape.w;
        m.shadow *= 1.0 - 0.75 * castBy(cs, 1.6 * DP);
        m.ao *= 1.0 - 0.5 * exp(-max(length(p - c) - uShape.w, 0.0) / (1.0 * DP));
    } else {
        // no coin: the glyph pressed into the surface, in bronze
        vec2 g = glyphSd(p);
        if (g.x - 0.3 * DP < 0.4) {
            m = mat(ON > 0.5 ? BRONZE_ON : BRONZE_OFF, 1.0, ON > 0.5 ? BRONZE_ROUGH_ON : BRONZE_ROUGH_OFF);
            if (ON > 0.5)
                m.emit = GLOW * 0.12;
        }
    }
    return m;
}

// a round toggle's coin; style 1: a wide tile's, sliding along its track (a thinner ring, a flatter face)
float coinPartH(vec2 p) {
    if (STYLE > 0.5)
        return max(coinH(p, uShape.xy, uShape.z, TILE_RING, 0.0, 0.5), 0.0);
    return max(coinH(p, uShape.xy, uShape.z, COIN_RING, 0.0, 0.6), 0.0);
}

// --- a slider: one slab in a polished rim, its field walnut left of the handle (the fill) and dark satin right of it,
// ruled with ticks above and below the slot; the slot runs its length through both, a fine rose-gold lip round it.
// Its icon raised in bronze at its start (style 1: a sun, drawn here). uShape: corners, the slot's start and end x, its
// height; uShape2: the icon's x.

float slotD(vec2 p) {
    vec2 c = vec2((uShape.y + uShape.z) * 0.5, BOX.y * 0.5);
    return sdBox(p - c, vec2((uShape.z - uShape.y) * 0.5, uShape.w * 0.5), uShape.w * 0.5);
}

const float SLOT_LIP = 1.7;             // dp

// the ruler's ticks above and below the slot, long and short in turn: 1 on a tick
float ticks(vec2 p) {
    float y = abs(p.y - BOX.y * 0.5);
    float pitch = (uShape.z - uShape.y) / 28.0;
    float i = floor((p.x - uShape.y) / pitch + 0.5);
    float major = mod(i, 2.0) < 0.5 ? 1.0 : 0.0;
    float dx = abs(p.x - uShape.y - i * pitch);
    float y0 = uShape.w * 0.5 + (SLOT_LIP + 1.8) * DP;
    float y1 = y0 + (major > 0.5 ? 5.3 : 2.9) * DP;
    if (i < 0.5 || i > 27.5 || y < y0 || y > y1)
        return 0.0;
    return (1.0 - smoothstep(0.3 * DP, 0.55 * DP, dx)) * smoothstep(y0, y0 + 0.4 * DP, y) *
        (1.0 - smoothstep(y1 - 0.4 * DP, y1, y));
}

// the icon's distance (px, < 0 inside): style 1 a sun (a flat disc, eight straight rays half its radius long and 2 dp
// wide), else the glyph thickened a little
float sunD(vec2 p, out float ball) {
    float s = uGlyph.z - 2.0 * uGlyph.w;
    vec2 q = p - uGlyph.xy;
    float r = length(q);
    ball = r - 0.28 * s;
    float a = atan(q.y, q.x);
    float k = floor(a / (PI / 4.0) + 0.5);
    float c = cos(k * PI / 4.0), sn = sin(k * PI / 4.0);
    vec2 rq = vec2(c * q.x + sn * q.y, -sn * q.x + c * q.y);
    float ray = sdBox(rq - vec2(0.43 * s, 0.0), vec2(0.07 * s, 1.0 * DP), 0.6 * DP);
    return min(ball, ray);
}

float iconD(vec2 p) {
    if (uGlyph.z <= 0.0)
        return 1e4;
    if (STYLE > 0.5 && STYLE < 1.5) {
        float ball;
        return sunD(p, ball);
    }
    return glyphSd(p).x - 0.3 * DP;
}

float iconH(vec2 p) {
    float d = iconD(p);
    if (d > 0.5 * DP)
        return 0.0;
    // raised flat, as the coins' glyphs are; the sun's disc and rays too
    if (STYLE > 0.5 && STYLE < 1.5)
        return 1.0 * DP * rise(-d, 0.7 * DP);
    return 1.3 * DP * rise(-d, 0.9 * DP);
}

float trackH(vec2 p) {
    vec2 hb = BOX * 0.5;
    float t = -sdBox(p - hb, hb, uShape.x);
    if (t < 0.0)
        return 0.0;
    float w = SLIDER_RIM * BOX.y;
    float top = 3.6 * DP, foot = 2.0 * DP;
    if (t < w)
        return top * rimProfile(t / w, foot / top);
    float tin = t - w;
    float h = foot + 0.25 * DP * rise(tin, 1.2 * DP);
    float gd = slotD(p);
    float lip = SLOT_LIP * DP;
    if (gd > 0.0 && gd < lip)
        h += 0.6 * DP * bead(gd, lip);
    if (gd < 0.0)
        h -= 1.8 * DP * rise(-gd, 0.6 * DP);
    if (ON < 0.5)
        h += 0.25 * DP * ticks(p);
    h += iconH(p);
    return h;
}

// walnut: long grain lines along the slab, wandering slowly, in bands of lighter and darker wood, its pores dark dashes
// along them; under a lacquer. lines: 0..1, how dark the wood is there (for its relief)
vec3 walnut(vec2 p, out float lines) {
    vec2 seed = uState.w * vec2(0.137, 0.291);
    vec4 lo = texture2D(cogl_sampler2, vec2(p.x * 0.035, p.y * 0.25) / uAtlas.x + seed);
    vec4 mid = texture2D(cogl_sampler2, vec2(p.x * 0.09, p.y * 0.6) / uAtlas.x + seed * 1.7);
    vec4 fine = texture2D(cogl_sampler2, vec2(p.x * 0.25, p.y * 1.0) / uAtlas.x + seed * 2.3);
    float v = p.y / DP + WALNUT_WANDER * (lo.b - 0.5) + 2.5 * (mid.b - 0.5);
    float f = fract(v / WALNUT_PITCH);
    float line = 1.0 - smoothstep(0.0, 0.18, abs(f - 0.5) * 2.0 - 0.72);
    float band = smoothstep(0.25, 0.75, 0.5 + 0.5 * sin(v * 0.42 + 6.0 * lo.r));
    float pore = step(0.78, fine.g) * step(0.45, fine.a);
    lines = clamp(0.55 * line + 0.6 * pore, 0.0, 1.0);
    float k = 0.46 + 0.26 * band + 0.22 * (fine.a - 0.5) + 0.25 * (mid.r - 0.5) - 0.38 * line - 0.24 * pore;
    return mix(WALNUT_DARK, WALNUT_LIGHT, clamp(k, 0.0, 1.0));
}

Mat trackM(vec2 p, vec3 n) {
    vec2 hb = BOX * 0.5;
    float t = -sdBox(p - hb, hb, uShape.x);
    float w = SLIDER_RIM * BOX.y;
    if (t < w) {
        Mat m = rose(p);
        m.ao = 0.7 + 0.3 * smoothstep(0.0, 0.8 * DP, t);
        return m;
    }
    float tin = t - w;
    float gd = slotD(p);
    float id = iconD(p);
    if (id < 0.4) {
        return mat(BRONZE_ON, 1.0, BRONZE_ROUGH_ON);
    }
    if (gd > -0.2 * DP && gd < SLOT_LIP * DP) {
        Mat m = rose(p);
        m.ao *= 0.75 + 0.25 * smoothstep(0.0, 0.5 * DP, gd);
        return m;
    }
    if (gd < 0.0) {
        Mat m = mat(srgb(vec3(0.075, 0.07, 0.06)), 0.0, 0.55);
        float dy = (p.y - BOX.y * 0.5) / (uShape.w * 0.5);
        m.ao = 0.25 + 0.75 * smoothstep(-1.0, 0.9, dy) * smoothstep(0.0, 1.2 * DP, -gd);
        return m;
    }
    Mat m;
    if (ON > 0.5) {
        float lines;
        m = mat(walnut(p, lines), 0.0, 0.42 + 0.2 * lines);
        m.coat = LACQUER;
    } else {
        float sh = 1.0 - 0.18 * smoothstep(0.0, BOX.y, p.y);
        m = mat(RULER * sh * mix(0.92, 1.05, atlas(p).a), 0.0, 0.5);
        m.coat = 0.2;
        if (ticks(p) > 0.3)
            m = mat(ROSE * 0.95, 1.0, 0.25);
    }
    // the rim's shadow into the field, the icon's cast on it, the lip's crease
    m.ao *= 0.3 + 0.7 * smoothstep(0.0, 1.4 * DP, tin);
    m.shadow *= 1.0 - 0.55 * castBy(iconD(sunward(p, 1.0 * DP)), 0.8 * DP);
    m.ao *= 1.0 - 0.5 * exp(-max(gd - SLOT_LIP * DP, 0.0) / (0.7 * DP)) * step(0.0, gd);
    return m;
}

// --- the handle: a tall knurled cylinder standing across the slab, polished bands at its ends rounded over
float knobH(vec2 p) {
    vec2 hb = BOX * 0.5;
    float d = sdBox(p - hb, hb, 0.35 * BOX.x);
    if (d > 0.0)
        return 0.0;
    float x = clamp((p.x - hb.x) / hb.x, -1.0, 1.0);
    float base = 4.0 * DP;
    float h = base + 0.45 * BOX.x * sqrt(max(1.0 - x * x, 0.0));
    float yt = min(p.y, BOX.y - p.y);
    float band = 0.075 * BOX.y;
    h = mix(base * 0.6, h, rise(-d, 0.32 * BOX.x));
    // a groove between each band and the knurl
    h -= 0.6 * DP * exp(-pow((yt - band) / (0.45 * DP), 2.0));
    if (yt > band + 0.6 * DP) {
        float s = asin(x) * hb.x;
        float k = PI / (KNURL * DP);
        float g1 = abs(sin((s + p.y) * k)), g2 = abs(sin((s - p.y) * k));
        h -= 0.2 * DP * (1.0 - min(g1, g2));
    }
    return h;
}

Mat knobM(vec2 p, vec3 n) {
    vec2 hb = BOX * 0.5;
    float x = clamp((p.x - hb.x) / hb.x, -1.0, 1.0);
    float yt = min(p.y, BOX.y - p.y);
    float band = 0.075 * BOX.y;
    Mat m = rose(p);
    m.base *= 1.04;
    if (yt > band + 0.6 * DP) {
        float s = asin(x) * hb.x;
        float k = PI / (KNURL * DP);
        float g = min(abs(sin((s + p.y) * k)), abs(sin((s - p.y) * k)));
        m.rough = 0.24 + 0.1 * (1.0 - g);
        m.ao *= 0.45 + 0.55 * smoothstep(0.05, 0.55, g);
    } else {
        m.rough = 0.12;
    }
    m.ao *= 1.0 - 0.45 * exp(-pow((yt - band) / (0.5 * DP), 2.0));
    return m;
}

// --- a side button: a domed coin
float buttonH(vec2 p) {
    return max(coinH(p, uShape.xy, uShape.z, BUTTON_RING, 0.0, 0.3), 0.0);
}

Mat buttonM(vec2 p, vec3 n) {
    return coinM(p, uShape.xy, uShape.z, BUTTON_RING, 0.5);
}

// --- a bare glyph (the footer's): solid rose gold, thickened and rounded over
float glyphPartH(vec2 p) {
    float g = glyphD(p) - 1.4 * DP;
    return 3.0 * DP * rise(-g, 1.8 * DP);
}

Mat glyphPartM(vec2 p, vec3 n) {
    Mat m = rose(p);
    m.rough = 0.24;
    m.base *= 0.95;
    return m;
}

// --- a pill with text on it (the media card's, the active apps'): brushed dark steel in a thin rim; uShape2: an
// inner pill's start and end x (a button on it), half the pill's height, pressed in with a crisp edge and darker
float innerD(vec2 p) {
    if (uShape2.y <= uShape2.x)
        return 1e4;
    float ih = BOX.y * 0.50;
    vec2 c = vec2((uShape2.x + uShape2.y) * 0.5, BOX.y * 0.5);
    return sdBox(p - c, vec2((uShape2.y - uShape2.x) * 0.5, ih * 0.5), ih * 0.5);
}

float pillH(vec2 p) {
    vec2 hb = BOX * 0.5;
    float t = -sdBox(p - hb, hb, uShape.x);
    if (t < 0.0)
        return 0.0;
    float w = PILL_RIM * BOX.y;
    float top = 3.6 * DP, foot = 2.2 * DP;
    if (t < w)
        return top * rimProfile(t / w, foot / top);
    float h = foot + 0.5 * DP * rise(t - w, 2.0 * DP);
    float id = innerD(p);
    if (id < 0.0)
        h -= 0.5 * DP * rise(-id, 0.35 * DP);
    return h;
}

Mat pillM(vec2 p, vec3 n) {
    vec2 hb = BOX * 0.5;
    float t = -sdBox(p - hb, hb, uShape.x);
    float w = PILL_RIM * BOX.y;
    if (t < w) {
        Mat m = rose(p);
        m.ao = 0.7 + 0.3 * smoothstep(0.0, 0.8 * DP, t);
        return m;
    }
    Mat m = brushed(p);
    m.base *= 0.90 * (1.0 + 0.3 * (1.0 - smoothstep(0.0, BOX.y, p.y)));
    m.ao *= 0.4 + 0.6 * smoothstep(0.0, 1.6 * DP, t - w);
    float id = innerD(p);
    if (id < 0.0) {
        // the inset: the same steel at half its light, no rim; a dark line a pixel wide along its top edge
        m = brushed(p);
        m.base *= 0.5;
        float topEdge = 1.0 - smoothstep(0.0, 1.0, -id);
        m.ao *= 1.0 - 0.6 * topEdge * step(p.y, BOX.y * 0.5);
    }
    return m;
}

// --- a notification's card: pebbled leather in a thin rose-gold rim, no stitches (its rows are cut to any height:
// skin.js setSlices), the leather puffed a little inside the rim. Style 1, the notification panel under the cards (and
// round "No notifications"): a darker leather in a finer rim, lower, so the cards stand out on it
float cardT(vec2 p) {
    vec2 hb = BOX * 0.5;
    return -sdBox(p - hb, hb, uShape.x);
}

float cardH(vec2 p) {
    float t = cardT(p);
    if (t < 0.0)
        return 0.0;
    float w = CARD_RIM * (STYLE > 0.5 ? CARD_PANEL_RIM : 1.0) * DP;
    if (t < w)
        return CARD_TALL * DP * rimProfile(t / w, CARD_FIELD / CARD_TALL);
    float h = CARD_FIELD * DP + 0.5 * DP * rise(t - w, 3.0 * DP);
    return h + LEATHER_RELIEF * DP * atlas(p).r;
}

Mat cardM(vec2 p) {
    float t = cardT(p), w = CARD_RIM * (STYLE > 0.5 ? CARD_PANEL_RIM : 1.0) * DP;
    if (t < w) {
        Mat m = rose(p);
        m.ao = 0.7 + 0.3 * smoothstep(0.0, 0.6 * DP, t);
        return m;
    }
    vec4 a = atlas(p);
    float mottle = atlas(p * 0.3).b;
    Mat m = mat(mix(LEATHER_DARK, LEATHER_LIGHT, mottle) * mix(0.78, 1.04, a.r) * (STYLE > 0.5 ? CARD_PANEL_TONE : 1.0),
        0.0, mix(0.68, 0.58, a.r));
    m.coat = LEATHER_SHEEN;
    // the seam at the rim's foot
    m.ao *= 0.35 + 0.65 * smoothstep(0.0, 1.4 * DP, t - w);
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
    if (PARTID < 1.5) return coinM(p, uShape.xy, uShape.z, STYLE > 0.5 ? TILE_RING : COIN_RING, 0.6);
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
    if (PARTID > 0.5 && PARTID < 1.5) return length(p - uShape.xy) - uShape.z;
    if (PARTID > 3.5 && PARTID < 4.5) return length(p - uShape.xy) - uShape.z;
    if (PARTID > 2.5 && PARTID < 3.5) return sdBox(p - BOX * 0.5, BOX * 0.5, 0.35 * BOX.x);
    if (PARTID > 4.5 && PARTID < 5.5) return glyphD(p) - 1.4 * DP;
    if (PARTID > 7.5 && PARTID < 8.5) return 1e4;
    return sdBox(p - BOX * 0.5, BOX * 0.5, uShape.x);
}

// how high the element stands off the screen, px: its shadow's reach
float lift() {
    if (PARTID > 2.5 && PARTID < 3.5) return 6.0 * DP;
    if (PARTID > 4.5 && PARTID < 5.5) return 2.6 * DP;
    if (PARTID > 5.5 && PARTID < 6.5) return 0.0;
    if (PARTID > 7.5 && PARTID < 8.5) return 0.0;
    if (PARTID > 8.5) return (STYLE > 0.5 ? 1.2 : 2.6) * DP;
    if (PARTID > 0.5 && PARTID < 1.5) return (ON > 0.5 ? 6.4 : 3.6) * DP;
    if (PARTID > 3.5 && PARTID < 4.5) return (ON > 0.5 ? 6.4 : 3.6) * DP;
    return 4.6 * DP;
}

float dropShadow(vec2 p, float d) {
    float l = lift();
    if (l <= 0.0)
        return 0.0;
    // the element's shadow on the screen falls away from the sun: p is in it where moving it towards the sun meets the
    // element; and a contact shadow round its foot, a pixel on its lit side
    float ds = outline(sunward(p, l * 0.7));
    float soft = 0.62 * castBy(ds, l * 0.8);
    vec2 e = vec2(1.0, 0.0);
    float side = shadeSide(vec2(outline(p + e.xy) - outline(p - e.xy), outline(p + e.yx) - outline(p - e.yx)));
    float contact = 0.55 * mix(0.3, 1.0, side) * exp(-max(d, 0.0) / (mix(0.33, 1.0, side) * DP));
    return max(soft, contact) * smoothstep(-0.5, 0.5, d);
}

vec4 post(vec2 p, vec4 c) {
    if (PARTID > 5.5 && PARTID < 6.5) {
        // a card: smoked glass, frosted, its rim a thin light line brighter at the top
        float d = outline(p);
        float inside = clamp(0.5 - d, 0.0, 1.0);
        float rim = inside * (1.0 - smoothstep(0.35 * DP, 0.8 * DP, -d));
        float top = 1.0 - smoothstep(0.0, BOX.y * 0.6, p.y);
        vec4 fill = vec4(vec3(0.16, 0.13, 0.11) * 0.36 * 1.8, 0.36) * inside;
        float la = (0.10 + 0.22 * top) * 0.75;
        vec4 line = vec4(vec3(1.0, 0.86, 0.74) * la, la) * rim;
        return line + fill * (1.0 - line.a);
    }
    return c;
}
`;
