// The shaders that bake the shade's sculpted looks (skin.js): what every look shares (the lighting, the studio its
// metals reflect, the noise atlas), and each look's own part from its module (skinbusiness.js, skinspace.js); a program
// for each look and part.
//
// Each look's code gives the element at a point p (screen px from its box's top left; the room round the box is for
// its shadow) as heights, H(p), whose slopes are its normals, and the material at p, M(p, n); outline(p) is the
// signed distance of its outline (negative inside), dropShadow(p) the shadow it casts round it. The tail lights it
// (a sun and a studio's soft light: a physically based model, its metals reflecting the studio) and composes it,
// premultiplied, over its shadow.
//
// The uniforms (skin.js sets them, screen px):
//   uBox    the element's box: width, height; the room round it; screen px to a dp
//   uShape, uShape2  the part's own numbers (below, for each part)
//   uGlyph  the icon: its centre x, y, its field's size (px, square) and range (px); a size of 0: none
//   uState  on (0 or 1), available (0 or 1), the part's style (STYLE: its look says what it means), a seed
//   uLight  the sun's direction, from the surface: x right, y down, z to the viewer, as baked; w the quarter turns it
//           is shown turned by, clockwise (skin.js setTurn: the studio and the sky stay where they are on the screen)
//   uAtlas  the atlas's size, px (its texture: layer 2)
//
// Parts and their numbers:
//   TILE    a wide tile: its corners' radius, the coin's centre x, y and radius (0: none); uShape2: where its labels
//           start and end x (0, 0: none; its decoration keeps clear of them); its style: its surface (Business:
//           leather, woven, saffiano, steel; Space: the decoration)
//   COIN    a toggle: its centre x, y and radius
//   TRACK   a slider's slab: its corners' radius, the groove's start and end x, the groove's height; uShape2: the
//           icon's centre x; its style: the icon's decoration (Space: 1 a sun's, 2 a sound's)
//   KNOB    a slider's knob, its box
//   BUTTON  a slider's button: its centre x, y and radius
//   GLYPH   a bare icon (the footer's buttons; Space: a gear coin round it, style 1 the icon alone)
//   PANEL   a card under a group of elements: its corners' radius
//   PILL    a button with text on it: its corners' radius; uShape2: an inner pill's start and end x
//   DECO    a look's decoration behind the elements (Space's radar, its brackets): its style says which
//   CARD    a notification's card: its corners' radius (Space: its corners' cut)
import {BUSINESS_GLSL} from './skinbusiness.js';
import {SPACE_GLSL} from './skinspace.js';

export const PART = {TILE: 0, COIN: 1, TRACK: 2, KNOB: 3, BUTTON: 4, GLYPH: 5, PANEL: 6, PILL: 7, DECO: 8, CARD: 9};

const COMMON = `
uniform vec4 uBox;
uniform vec4 uShape;
uniform vec4 uShape2;
uniform vec4 uGlyph;
uniform vec4 uState;
uniform vec4 uLight;
uniform vec4 uAtlas;

#define PI 3.14159265
#define DP uBox.w
#define BOX uBox.xy
#define ON uState.x
#define AVAILABLE uState.y
#define STYLE uState.z

float hash12(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

vec2 hash22(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * vec3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.xx + p3.yz) * p3.zy);
}

float vnoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash12(i), hash12(i + vec2(1.0, 0.0)), u.x),
               mix(hash12(i + vec2(0.0, 1.0)), hash12(i + vec2(1.0, 1.0)), u.x), u.y);
}

float fbm(vec2 p) {
    float a = 0.5, s = 0.0;
    for (int i = 0; i < 5; i++) {
        s += a * vnoise(p);
        p = p * 2.03 + vec2(17.1, 9.7);
        a *= 0.5;
    }
    return s;
}

// the nearest and the second nearest cell point's distance (cells of 1)
vec2 worley(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    float f1 = 8.0, f2 = 8.0;
    for (int y = -1; y <= 1; y++) {
        for (int x = -1; x <= 1; x++) {
            vec2 g = vec2(float(x), float(y));
            vec2 o = 0.15 + 0.7 * hash22(i + g);
            float d = length(g + o - f);
            if (d < f1) {
                f2 = f1;
                f1 = d;
            } else if (d < f2) {
                f2 = d;
            }
        }
    }
    return vec2(f1, f2);
}

float sdBox(vec2 p, vec2 b, float r) {
    r = min(r, min(b.x, b.y));
    vec2 q = abs(p) - b + r;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

// a half-round bead across t in 0..w: 0 at its edges, 1 at its middle
float bead(float t, float w) {
    float x = clamp(t / w, 0.0, 1.0) * 2.0 - 1.0;
    return sqrt(max(1.0 - x * x, 0.0));
}

// a quarter round up from 0 to 1 over t in 0..w
float rise(float t, float w) {
    float x = 1.0 - clamp(t / w, 0.0, 1.0);
    return sqrt(max(1.0 - x * x, 0.0));
}

// where q (from the centre) is along a rounded box's outline (half size hb, corners r), clockwise from the top edge's
// left end, px; and the outline's whole length
vec2 along(vec2 q, vec2 hb, float r) {
    r = min(r, min(hb.x, hb.y));
    vec2 s = hb - r;
    float qa = 0.5 * PI * r;
    float P = 4.0 * (s.x + s.y) + 4.0 * qa;
    float L;
    if (q.y < 0.0 && abs(q.x) <= s.x)
        L = q.x + s.x;
    else if (q.x > 0.0 && abs(q.y) <= s.y)
        L = 2.0 * s.x + qa + q.y + s.y;
    else if (q.y > 0.0 && abs(q.x) <= s.x)
        L = 2.0 * s.x + 2.0 * qa + 2.0 * s.y + s.x - q.x;
    else if (q.x < 0.0 && abs(q.y) <= s.y)
        L = 4.0 * s.x + 3.0 * qa + 2.0 * s.y + s.y - q.y;
    else {
        vec2 d = q - sign(q) * s;
        float a = atan(d.y, d.x);
        if (q.x > 0.0 && q.y < 0.0)
            L = 2.0 * s.x + (a + 0.5 * PI) * r;
        else if (q.x > 0.0)
            L = 2.0 * s.x + qa + 2.0 * s.y + a * r;
        else if (q.y > 0.0)
            L = 4.0 * s.x + 2.0 * qa + 2.0 * s.y + (a - 0.5 * PI) * r;
        else
            L = 4.0 * s.x + 3.0 * qa + 4.0 * s.y + (a + PI) * r;
    }
    return vec2(L, P);
}

// the icon's signed distance at p (px, negative inside): x its solid parts, y its faint ones; far from its box, far
vec2 glyphSd(vec2 p) {
    if (uGlyph.z <= 0.0)
        return vec2(1e4);
    vec2 uv = (p - uGlyph.xy) / uGlyph.z + 0.5;
    if (uv.x < 0.0 || uv.y < 0.0 || uv.x > 1.0 || uv.y > 1.0)
        return vec2(uGlyph.w);
    vec4 t = texture2D(cogl_sampler1, uv);
    return (0.5 - t.rg) * 2.0 * uGlyph.w;
}

// the materials' noise (the atlas, baked once for the look and the density: ATLAS), at p px, tiling, each element
// somewhere else in it: r leather's pebbles, g a finer grain, b a mottle (wood's figure, stretched), a brushing's streaks
vec4 atlas(vec2 p) {
    return texture2D(cogl_sampler2, p / uAtlas.x + uState.w * vec2(0.137, 0.291));
}

float glyphD(vec2 p) {
    vec2 g = glyphSd(p);
    return min(g.x, g.y);
}

vec3 srgb(vec3 c) {
    return pow(c, vec3(2.2));
}

struct Mat {
    vec3 base;      // the albedo, linear; a metal's colour
    float metal;
    float rough;
    float brushed;  // 0 isotropic; up to 1, brushed along tdir
    vec2 tdir;
    vec3 emit;      // its own light, linear
    float ao;       // the light reaching it, 0..1 (its creases', its seams')
    float shadow;   // the sun's light reaching it, 0..1 (what casts a shadow on it)
    float coat;     // a clear coat over it (lacquer, polish), 0..1
    float alpha;    // 1, or less where it is translucent
};

Mat mat(vec3 base, float metal, float rough) {
    Mat m;
    m.base = base;
    m.metal = metal;
    m.rough = rough;
    m.brushed = 0.0;
    m.tdir = vec2(1.0, 0.0);
    m.emit = vec3(0.0);
    m.ao = 1.0;
    m.shadow = 1.0;
    m.coat = 0.0;
    m.alpha = 1.0;
    return m;
}

// a softbox in direction dir as r sees it: 1 inside its rectangle (in its plane at distance 1), its
// edges soft by soft (hs: its half size)
float softbox(vec3 r, vec3 dir, vec3 u, vec2 hs, float soft) {
    float c = dot(r, dir);
    if (c <= 0.05)
        return 0.0;
    vec3 v = cross(dir, u);
    vec2 q = abs(vec2(dot(r, u), dot(r, v)) / c);
    return (1.0 - smoothstep(hs.x - soft, hs.x + soft, q.x)) * (1.0 - smoothstep(hs.y - soft, hs.y + soft, q.y));
}

// The studio round the element, as its metals and lacquers reflect it (r from the surface: x right, y down, z to the
// viewer): a dark room, lighter overhead, its floor black; the key softbox where the sun is (a polished rim's
// top-left bevels flash with it), a long strip light high across (a bright line along every top edge), a broad soft
// fill above the viewer (a flat lacquer's sheen) and a narrow kicker on the right. rough blurs it.
// a direction of the element as baked, on the screen: turned as it is shown (uLight.w quarter turns clockwise)
vec3 onScreen(vec3 v) {
    for (int i = 0; i < 3; i++) {
        if (float(i) < uLight.w - 0.5)
            v = vec3(-v.y, v.x, v.z);
    }
    return v;
}

vec3 studio(vec3 r, float rough) {
    r = onScreen(r);
    float s = 0.02 + 0.55 * rough;
    float up = -r.y;
    // the room: a bright ceiling, a mid grey round the viewer, the floor near black
    vec3 c = mix(vec3(0.10), vec3(0.52), smoothstep(0.05, 0.9, up));
    c *= 1.0 - 0.70 * smoothstep(-0.05, 0.5, r.y);
    // the desk's warm bounce from below
    c += vec3(0.16, 0.12, 0.09) * smoothstep(0.1, 0.8, r.y);
    vec3 L = onScreen(normalize(uLight.xyz));
    vec3 Lu = normalize(vec3(L.z, 0.0, -L.x));
    c += vec3(3.4) * softbox(r, L, Lu, vec2(0.42, 0.30), s) * mix(1.0, 0.30, rough);
    c += vec3(2.4) * softbox(r, vec3(0.0, -0.934, 0.358), vec3(1.0, 0.0, 0.0), vec2(1.4, 0.06), s) * (1.0 - 0.6 * rough);
    c += vec3(0.42) * softbox(r, vec3(-0.12, -0.26, 0.958), vec3(0.992, 0.0, 0.124), vec2(0.6, 0.4), 0.25 + s);
    // a soft wall of light to the left, under the key: what the rims' left sides catch
    c += vec3(0.85) * softbox(r, vec3(-0.92, -0.10, 0.38), vec3(0.0, 1.0, 0.0), vec2(0.5, 0.7), 0.3 + s);
    c += vec3(1.25, 1.18, 1.10) * softbox(r, vec3(0.894, -0.179, 0.410), vec3(-0.417, 0.0, 0.909), vec2(0.09, 0.55), s) *
        (1.0 - 0.5 * rough);
    return c;
}

vec3 lightSurf(Mat m, vec3 n) {
    vec3 L = normalize(uLight.xyz);
    vec3 V = vec3(0.0, 0.0, 1.0);
    vec3 H = normalize(L + V);
    float ndl = max(dot(n, L), 0.0);
    float ndv = max(n.z, 0.05);
    float ndh = max(dot(n, H), 0.0);
    float vdh = max(dot(V, H), 0.0);
    vec3 F0 = mix(vec3(0.04), m.base, m.metal);
    vec3 F = F0 + (1.0 - F0) * pow(1.0 - vdh, 5.0);
    float a = max(m.rough * m.rough, 0.004);
    float D;
    if (m.brushed > 0.0) {
        vec3 t3 = vec3(m.tdir, 0.0);
        vec3 T = normalize(t3 - n * dot(n, t3) + vec3(1e-4, 0.0, 0.0));
        vec3 B = cross(n, T);
        float at = max(a * (1.0 - 0.8 * m.brushed), 0.003), ab = min(a * (1.0 + 4.0 * m.brushed), 1.0);
        float ht = dot(H, T) / at, hb = dot(H, B) / ab;
        float k = ht * ht + hb * hb + ndh * ndh;
        D = min(1.0 / (PI * at * ab * k * k), 8.0);
    } else {
        float a2 = a * a;
        float d = ndh * ndh * (a2 - 1.0) + 1.0;
        D = a2 / (PI * d * d);
    }
    float k = (m.rough + 1.0) * (m.rough + 1.0) / 8.0;
    float G = (ndl / (ndl * (1.0 - k) + k)) * (ndv / (ndv * (1.0 - k) + k));
    vec3 spec = D * F * G / (4.0 * ndv + 1e-3);
    vec3 diff = m.base * (1.0 - m.metal) * ndl / PI;
    vec3 sun = vec3(3.0);
    vec3 r = reflect(-V, n);
    vec3 Fe = F0 + (max(vec3(1.0 - m.rough), F0) - F0) * pow(1.0 - ndv, 5.0);
    vec3 refl = studio(r, m.rough) * Fe;
    vec3 amb = m.base * (1.0 - m.metal) * (0.20 + 0.10 * clamp(0.5 - 0.5 * onScreen(n).y, 0.0, 1.0));
    // a crease darkens all of its light; a cast shadow only the sun's
    vec3 c = (diff + spec) * sun * m.ao * m.shadow + (refl + amb) * (0.3 + 0.7 * m.ao);
    if (m.coat > 0.0) {
        float fc = 0.04 + 0.96 * pow(1.0 - ndv, 5.0);
        float a2 = 0.0016;
        float d = ndh * ndh * (a2 - 1.0) + 1.0;
        float Dc = a2 / (PI * d * d);
        c = c * (1.0 - fc * m.coat) + m.coat * (fc * studio(r, 0.05) * 0.8 + Dc * 0.04 * sun * ndl * m.ao * m.shadow);
    }
    return c + m.emit;
}

vec3 toDisplay(vec3 c) {
    c = max(c, 0.0);
    c = (c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14);
    return pow(clamp(c, 0.0, 1.0), vec3(1.0 / 2.2));
}

// how much of a shadow an occluder of signed distance d (at p moved towards the sun by its height) casts, soft over
// blur px
float castBy(float d, float blur) {
    return 1.0 - smoothstep(-blur, blur, d);
}

// 1 on the side of an outline away from the sun, 0 on its lit side (g: the outline's gradient there)
float shadeSide(vec2 g) {
    vec2 L = normalize(uLight.xy + 1e-4);
    return smoothstep(-0.3, 0.5, dot(normalize(g + 1e-6), -L));
}

// where to look for what shades p from the sun: p moved towards it by height h
vec2 sunward(vec2 p, float h) {
    vec3 L = normalize(uLight.xyz);
    return p + L.xy / max(L.z, 0.2) * h;
}
`;

// The tail: the normals from the heights, the element lit and laid over its shadow
const TAIL = `
vec3 normalAt(vec2 p) {
    float e = 0.7;
    float hx = H(p - vec2(e, 0.0)) - H(p + vec2(e, 0.0));
    float hy = H(p - vec2(0.0, e)) - H(p + vec2(0.0, e));
    return normalize(vec3(hx, hy, 2.0 * e));
}
`;

const MAIN = `
vec2 p = cogl_tex_coord_in[0].xy * (uBox.xy + 2.0 * uBox.z) - uBox.z;
float d = outline(p);
float cov = clamp(0.5 - d, 0.0, 1.0);
vec4 col = vec4(0.0);
if (cov > 0.0) {
    vec3 n = normalAt(p);
    Mat m = M(p, n);
    vec3 c = toDisplay(lightSurf(m, n));
    if (AVAILABLE < 0.5) {
        float l = dot(c, vec3(0.3, 0.55, 0.15));
        c = mix(c, vec3(l), 0.75) * 0.55;
    }
    float a = cov * m.alpha;
    col = vec4(c * a, a);
}
float sh = dropShadow(p, d);
col += vec4(0.0, 0.0, 0.0, sh) * (1.0 - col.a);
col = post(p, col);
cogl_color_out = col;
`;

const LOOKS = {business: BUSINESS_GLSL, space: SPACE_GLSL};

// A look's program for one part: the part a constant (PARTID), so the compiler leaves the other parts' code out and
// each program compiles in a fraction of the time all of them would take together
export function skinShader(look, part) {
    if (!(look in LOOKS) || !Object.values(PART).includes(part))
        return null;
    return {declarations: `#define PARTID ${part.toFixed(1)}\n${COMMON}${LOOKS[look]}${TAIL}`, code: MAIN};
}

export const SHADER_LOOKS = Object.keys(LOOKS);

// The atlas: the materials' noise, tiling every uAtlas.x px (a texel a screen px), baked once for each density; each
// channel 0..1. r: leather's pebbles, rounded cells GRAIN dp across with creases between them, a little wrinkled;
// g: a finer grain's, a third of that; b: a mottle, soft fbm; a: brushing's streaks, long across x, fine down y.
const ATLAS_DECLARATIONS = `
uniform vec4 uAtlas;   // the size (px), px to a dp, the pebbles' size (dp)

float hash12(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

vec2 hash22(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * vec3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.xx + p3.yz) * p3.zy);
}

// value noise on cells of 1, n cells round each way
float tnoise(vec2 p, vec2 n) {
    vec2 i = floor(p), f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash12(mod(i, n)), hash12(mod(i + vec2(1.0, 0.0), n)), u.x),
               mix(hash12(mod(i + vec2(0.0, 1.0), n)), hash12(mod(i + vec2(1.0, 1.0), n)), u.x), u.y);
}

// the nearest and second nearest cell point's distances, n cells round
vec2 tworley(vec2 p, float n) {
    vec2 i = floor(p), f = fract(p);
    float f1 = 8.0, f2 = 8.0;
    for (int y = -1; y <= 1; y++) {
        for (int x = -1; x <= 1; x++) {
            vec2 g = vec2(float(x), float(y));
            vec2 o = 0.12 + 0.76 * hash22(mod(i + g, n));
            float d = length(g + o - f);
            if (d < f1) {
                f2 = f1;
                f1 = d;
            } else if (d < f2) {
                f2 = d;
            }
        }
    }
    return vec2(f1, f2);
}
`;

const ATLAS_CODE = `
float N = uAtlas.x;
vec2 p = cogl_tex_coord_in[0].xy * N;
vec2 u = p / N;
float n1 = max(floor(N / (uAtlas.z * uAtlas.y)), 4.0);
vec2 w = tworley(u * n1, n1);
float pebble = sqrt(clamp((w.y - w.x) / 0.42, 0.0, 1.0));
float wrinkle = tnoise(u * n1 * 2.7, vec2(floor(n1 * 2.7)));
float n2 = floor(n1 * 2.8);
vec2 w2 = tworley(u * n2, n2);
float fine = sqrt(clamp((w2.y - w2.x) / 0.5, 0.0, 1.0));
float mottle = 0.0, a = 0.5;
for (int i = 0; i < 4; i++) {
    float n = 5.0 * pow(2.0, float(i));
    mottle += a * tnoise(u * n, vec2(n));
    a *= 0.5;
}
float ny = floor(N / (0.18 * uAtlas.y));
float streak = 0.6 * tnoise(vec2(u.x * 3.0, u.y * ny), vec2(3.0, ny)) +
               0.4 * tnoise(vec2(u.x * 11.0, u.y * ny * 2.0), vec2(11.0, ny * 2.0));
cogl_color_out = vec4(clamp(0.82 * pebble + 0.18 * wrinkle, 0.0, 1.0), fine, clamp(mottle / 0.94, 0.0, 1.0), streak);
`;

export const ATLAS_SHADER = {declarations: ATLAS_DECLARATIONS, code: ATLAS_CODE};
