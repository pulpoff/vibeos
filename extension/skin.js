// The shade's sculpted looks (Settings > Home screen > Top shade: VibeOS Business, VibeOS Space, ...): the quick
// settings' tiles, toggles, sliders and buttons as objects of leather, metal, wood or stone, lit by a sun, over the
// blurred screen as the VibeOS look's are (the layout is the VibeOS look's: shadelayout.js).
//
// Each element is a SkinSurface. What it shows is made once on the GPU, a bake: a shader of the look's (skinglsl.js)
// works out the element's shape as heights (signed distances: a pill, a coin, a ring, a groove), its material
// (procedural: leather's grain, wood's, brushed metal's, stone's veins), its icon embossed or engraved (glyphsdf.js),
// and lights it, shadows and all, into a texture at the screen's resolution; one for the element off and one for it on.
// Each frame then draws that texture, as St draws a background: the two textures crossfading while the state springs
// (Tile), or split where a slider's fill ends. A bake is made again only when the look, the element's size, its icon
// or its parameters change.
import Clutter from 'gi://Clutter';
import Cogl from 'gi://Cogl';
import GObject from 'gi://GObject';

import {glyphField} from './glyphsdf.js';
import {BUSINESS} from './skinbusiness.js';
import {ATLAS_SHADER, PART, skinShader} from './skinglsl.js';
import {SPACE} from './skinspace.js';
import {SCALE} from './units.js';

export {PART};

// the parts whose off and on are the same picture
const STATELESS = new Set([PART.PANEL, PART.PILL, PART.DECO, PART.CARD]);

// The looks, by their value of vibeos.Shell shade-notification-theme (each look's module: its materials, its labels'
// colours, its sun)
export const SKINS = {
    'vibeos-business': BUSINESS,
    'vibeos-space': SPACE,
};

export const SKIN_LOOKS = Object.keys(SKINS);

// the look's skin, or null for a look without one
export function skinOf(look) {
    return SKINS[look] ?? null;
}

const FIELD_RANGE_DP = 3;               // the glyph's field reaches this far each way of its outline...
const GLYPH_RANGE_DP = 7;               // ... a bare glyph's further: it is thickened and casts a shadow round it

let white = null;
const bakePipelines = new Map();        // a look's bake pipeline for a part, compiled once
let displayTemplate = null;
const atlases = new Map();              // the noise atlas for a density and a grain

// The materials' noise (skinglsl.js ATLAS_SHADER), tiling, a texel a screen px: baked once for each density
function atlasFor(ctx, pxPerDp, grain) {
    const key = `${pxPerDp}:${grain}`;
    let tex = atlases.get(key);
    if (tex)
        return tex;
    const n = pxPerDp <= 3.5 ? 512 : 1024;
    const pipeline = Cogl.Pipeline.new(ctx);
    pipeline.set_layer_texture(0, whiteTexture(ctx));
    pipeline.set_blend('RGBA = ADD(SRC_COLOR, 0)');
    pipeline.add_snippet(Cogl.Snippet.new(Cogl.SnippetHook.FRAGMENT, ATLAS_SHADER.declarations, ATLAS_SHADER.code));
    pipeline.set_uniform_float(pipeline.get_uniform_location('uAtlas'), 4, 1, [n, pxPerDp, grain, 0]);
    tex = Cogl.Texture2D.new_with_size(ctx, n, n);
    const fb = Cogl.Offscreen.new_with_texture(tex);
    fb.allocate();
    fb.orthographic(0, 0, n, n, -1, 1);
    fb.clear4f(Cogl.BufferBit.COLOR, 0, 0, 0, 0);
    fb.draw_textured_rectangle(pipeline, 0, 0, n, n, 0, 0, 1, 1);
    fb.flush();
    atlases.set(key, tex);
    return tex;
}

function whiteTexture(ctx) {
    white ??= Cogl.Texture2D.new_from_data(ctx, 1, 1, Cogl.PixelFormat.RGBA_8888_PRE, 4,
        new Uint8Array([255, 255, 255, 255]));
    return white;
}

function bakeTemplate(ctx, skin, part) {
    const key = `${skin.name}:${part}`;
    let t = bakePipelines.get(key);
    if (!t) {
        const shader = skinShader(skin.name, part);
        t = Cogl.Pipeline.new(ctx);
        t.set_layer_texture(0, whiteTexture(ctx));
        t.set_layer_texture(1, whiteTexture(ctx));
        t.set_layer_texture(2, whiteTexture(ctx));
        t.set_blend('RGBA = ADD(SRC_COLOR, 0)');
        t.add_snippet(Cogl.Snippet.new(Cogl.SnippetHook.FRAGMENT, shader.declarations, shader.code));
        bakePipelines.set(key, t);
    }
    return t;
}

// the frame's: the off texture (layer 0) and the on one (layer 1), mixed by mixOn, the on one only left of split (a
// fraction of the width), at the paint's opacity
const DISPLAY_DECLARATIONS = `
uniform vec4 show;     // mix towards on, the split (fraction of the width), the opacity, how far it is pressed
`;
// a press: the element dims a touch and its shadow (dark and translucent: what has little colour for its alpha) draws
// in, as it would sinking towards the screen
const DISPLAY_CODE = `
vec2 uv = cogl_tex_coord_in[0].xy;
vec4 off = texture2D(cogl_sampler0, uv);
vec4 on = texture2D(cogl_sampler1, uv);
float w = show.x * step(uv.x, show.y);
vec4 c = mix(off, on, w);
float shade = c.a > 0.0 ? 1.0 - clamp(max(c.r, max(c.g, c.b)) / c.a * 6.0, 0.0, 1.0) : 0.0;
c.rgb *= 1.0 - 0.07 * show.w;
c *= 1.0 - 0.6 * show.w * shade;
cogl_color_out = c * show.z;
`;

// A surface shown shorter than it was baked (setSlices): its picture's top and bottom kept as they are, the rows
// between taken from it three ways, cross-faded where each is still inside the picture: from the top down, its middle
// at the middle, from the bottom up. A plate's grain does not stretch, and what is at its middle stays there. Shown
// taller: the caps as they are, and between them the picture's band between its caps, mirrored again and again, its
// last stretch cross-faded into the bottom cap's own rows (a plate's grain and nothing of its ends repeats).
//   slice   the shown height, the baked one, the caps (each end, the margin with it) and the blends' height (px)
//   slice2  the band at the middle that shows the picture's middle (px)
const SLICED_DECLARATIONS = `${DISPLAY_DECLARATIONS}
uniform vec4 slice;
uniform vec4 slice2;
vec4 shown(float v, float x) {
    vec2 uv = vec2(x, v);
    vec4 off = texture2D(cogl_sampler0, uv);
    vec4 on = texture2D(cogl_sampler1, uv);
    return mix(off, on, show.x * step(x, show.y));
}
`;
const SLICED_CODE = `
vec2 uv = cogl_tex_coord_in[0].xy;
float hs = slice.x, hb = slice.y, cap = slice.z, blend = slice.w;
float y = uv.y * hs, a = hb - hs;
vec4 c;
if (a < 0.0) {
    float band = max(hb - 2.0 * cap, 1.0);
    if (y <= cap) {
        c = shown(y / hb, uv.x);
    } else if (y >= hs - cap) {
        c = shown((y + a) / hb, uv.x);
    } else {
        float k = mod(y - cap, 2.0 * band);
        c = shown((cap + (k < band ? k : 2.0 * band - k)) / hb, uv.x);
        float into = smoothstep(hs - cap - min(blend, band), hs - cap, y);
        if (into > 0.0)
            c = mix(c, shown((y + a) / hb, uv.x), into);
    }
} else {
float half_ = 0.5 * (slice2.x + blend);
float y1 = 0.5 * hs - half_;
if (a < 0.0)
    y1 = min(y1, 0.5 * hb - 0.25 * a);
// never into the caps; shorter than its two caps, the top half from the top and the bottom half from the bottom
y1 = min(max(y1, cap + 0.5 * blend), 0.5 * hs);
float y2 = max(hs - y1, y1);
float tc = smoothstep(y1 - 0.5 * blend, y1 + 0.5 * blend, y);
float cb = smoothstep(y2 - 0.5 * blend, y2 + 0.5 * blend, y);
if (tc <= 0.0)
    c = shown(y / hb, uv.x);
else if (cb >= 1.0)
    c = shown((y + a) / hb, uv.x);
else {
    vec4 mid = shown((y + 0.5 * a) / hb, uv.x);
    if (tc < 1.0)
        mid = mix(shown(y / hb, uv.x), mid, tc);
    if (cb > 0.0)
        mid = mix(mid, shown((y + a) / hb, uv.x), cb);
    c = mid;
}
}
float shade = c.a > 0.0 ? 1.0 - clamp(max(c.r, max(c.g, c.b)) / c.a * 6.0, 0.0, 1.0) : 0.0;
c.rgb *= 1.0 - 0.07 * show.w;
c *= 1.0 - 0.6 * show.w * shade;
cogl_color_out = c * show.z;
`;
let slicedTemplate = null;

function slicedPipeline(ctx) {
    if (!slicedTemplate) {
        slicedTemplate = Cogl.Pipeline.new(ctx);
        slicedTemplate.set_layer_texture(0, whiteTexture(ctx));
        slicedTemplate.set_layer_texture(1, whiteTexture(ctx));
        for (const layer of [0, 1])
            slicedTemplate.set_layer_wrap_mode(layer, Cogl.PipelineWrapMode.CLAMP_TO_EDGE);
        slicedTemplate.add_snippet(Cogl.Snippet.new(Cogl.SnippetHook.FRAGMENT, SLICED_DECLARATIONS, SLICED_CODE));
    }
    return slicedTemplate.copy();
}

function displayPipeline(ctx) {
    if (!displayTemplate) {
        displayTemplate = Cogl.Pipeline.new(ctx);
        displayTemplate.set_layer_texture(0, whiteTexture(ctx));
        displayTemplate.set_layer_texture(1, whiteTexture(ctx));
        displayTemplate.add_snippet(Cogl.Snippet.new(Cogl.SnippetHook.FRAGMENT, DISPLAY_DECLARATIONS,
            DISPLAY_CODE));
    }
    return displayTemplate.copy();
}

// Baked pictures by what they were baked from: an element made again as it was (the power menu's buttons, built at
// each opening; a popup's, baked while it is hidden) takes them as they are. The last BAKED_KEPT are kept.
// A key a pinned surface holds (pin: a stand-in kept so that every element of its kind finds its pictures, the
// notification cards') is never let go while it holds it.
const BAKED_KEPT = 48;
const baked = new Map();
const pinned = new Map();               // key -> how many pinned surfaces hold it

function keepBaked(key, textures) {
    baked.delete(key);
    baked.set(key, textures);
    for (const k of baked.keys()) {
        if (baked.size <= BAKED_KEPT)
            break;
        if (!pinned.has(k))
            baked.delete(k);
    }
}

// the tests' stand-in bake (shade-skins-shell.js SKINS_FAST) keeps its pictures as a bake does
export function keepPictures(key, textures) {
    keepBaked(key, textures);
}

// eight params, as a surface keeps them
function fullParams(params) {
    return [...params, 0, 0, 0, 0, 0, 0, 0, 0].slice(0, 8);
}

function sameParams(a, b) {
    return a.every((v, i) => Math.abs(v - b[i]) < 1e-3);
}

function pin(key, by) {
    if (by)
        pinned.set(key, (pinned.get(key) ?? 0) + 1);
    else if ((pinned.get(key) ?? 0) > 1)
        pinned.set(key, pinned.get(key) - 1);
    else
        pinned.delete(key);
}

// the pipelines and textures kept, for the extension's disable() and the tests
export function dropSkinCaches() {
    bakePipelines.clear();
    atlases.clear();
    baked.clear();
    pinned.clear();
    displayTemplate = null;
    slicedTemplate = null;
    white = null;
}

// One element of a skinned shade. Its allocation is the element's box and the room round it for the shadow
// (margin(), logical px each side): place() takes the element's own box. part: PART's; params: the part's numbers
// (skinglsl.js says which), in logical px of the element's box; glyph: an icon's name, its centre and its box (logical
// px); on, available: the state the next bake is for, both states being baked.
export const SkinSurface = GObject.registerClass(
class SkinSurface extends Clutter.Actor {
    constructor(part) {
        super({reactive: false});
        this._part = part;
        this._skin = null;
        this._w = this._h = 0;
        this._params = [0, 0, 0, 0, 0, 0, 0, 0];
        this._glyph = null;             // {name, x, y, size, onName}
        this._available = true;
        this._style = 0;
        this._seed = Math.random() * 97;
        this._textures = null;          // [off, on], for _key
        this._key = '';
        this._mixOn = 0;
        this._split = 1;
        this._press = 0;
        this._pipeline = null;
        this._pxPerDp = null;           // null: the shell's (3 reference px a dp, units.js SCALE)
        this._turn = 0;                 // quarter turns it is shown turned by (setTurn)
        this._slices = null;            // {bakeH, cap}: shown at any height from one picture (setSlices)
        this._shownH = 0;
        this._pin = false;              // its pictures kept for others (setPinned)
        this._pinnedKey = null;
        this._fill = null;              // as large as its parent, by this constraint (fill)
        this._bothAvailable = false;    // the other availability's pictures baked ahead too (setBakeBothAvailable)
        this._paramsAhead = [];         // ... and those with these params (setParamsAhead)
        this._aheadKeys = new Set();    // the keys of those baked, held while it is there
        this.gone = false;
        this.connect('destroy', () => {
            this.gone = true;
            if (this._pinnedKey)
                pin(this._pinnedKey, false);
            this._pinnedKey = null;
            this._hold([]);
            this._textures = this._pipeline = null;
        });
    }

    get skin() {
        return this._skin;
    }

    // logical px of room each side for the shadow
    get margin() {
        return this._skin ? this._skin.margin * this._dpPx() / this._scale() : 0;
    }

    // screen px to a dp
    _dpPx() {
        return this._pxPerDp ?? 3 * this._scale() / SCALE;
    }

    // screen px to a logical px: the stage view's it is on; before it is shown, the primary monitor's (it is baked
    // while the shade is shut)
    _scale() {
        if (this.mapped)
            return this.get_resource_scale?.() || 1;
        const display = global.display, primary = display?.get_primary_monitor() ?? -1;
        return (primary >= 0 && display.get_monitor_scale(primary)) || 1;
    }

    // @skin: SKINS's, or null (nothing drawn); @pxPerDp: screen px to a dp, or null for the shell's
    setSkin(skin, pxPerDp = this._pxPerDp) {
        if (skin === this._skin && pxPerDp === this._pxPerDp)
            return;
        this._skin = skin;
        this._pxPerDp = pxPerDp;
        this.visible = !!skin;
        this._dirty();
        this._place();
    }

    // the element's box, logical px of the parent's
    place(x, y, w, h) {
        this._x = x;
        this._y = y;
        this._shownH = h;
        const bakeH = this._slices ? this._slices.bakeH : h;
        if (w !== this._w || bakeH !== this._h) {
            this._w = w;
            this._h = bakeH;
            this._dirty();
        } else if (this._slices) {
            this.queue_redraw();
        }
        this._place();
    }

    _place() {
        const m = this.margin;
        if (this._fill) {
            // sized by its constraint as it is allocated; its place and the constraint's offset set only as the margin
            // changes (a new scale)
            if (m !== this._fillMargin) {
                this._fillMargin = m;
                this.set_position(-m, -m);
                this._fill.offset = 2 * m;
            }
            return;
        }
        this.set_position((this._x ?? 0) - m, (this._y ?? 0) - m);
        this.set_size(this._w + 2 * m, (this._slices ? this._shownH : this._h) + 2 * m);
    }

    // As large as @actor, its parent, from now on (a plate under what is in it: qsskin.js PlateSkin), its shadow's
    // margin round it: sized by a constraint in its own allocation, and place(0, 0, w, h) told @actor's size, from
    // its notify::width and ::height. A size set then instead comes in the frame's layout after its own allocation:
    // its relayout, and its holders', left for the next frame (one frame late; Clutter's "Can't update stage views
    // actor ... needs an allocation" in the journal)
    fill(actor) {
        this._fill = new Clutter.BindConstraint({source: actor, coordinate: Clutter.BindCoordinate.SIZE});
        this._fillMargin = null;
        this.add_constraint(this._fill);
        this._place();
    }

    // Shown at any height from one picture @bakeH logical px tall (SLICED_CODE): its top and bottom @cap px as they
    // are; @centre px at its middle shown from the picture's middle; cross-fades @blend px tall. A card whose height
    // changes as it opens and closes, or a panel that grows with what is in it, is never baked again for it.
    setSlices(bakeH, cap, centre = 0, blend = 0) {
        this._slices = {bakeH, cap, centre, blend};
        this._pipeline = null;
        if (this._shownH)
            this.place(this._x ?? 0, this._y ?? 0, this._w, this._shownH);
    }

    // its pictures kept for every surface baked as it is, as long as it is there (the stand-in a kind of element
    // is baked ahead on)
    setPinned(pinIt) {
        this._pin = pinIt;
        this._syncPin();
    }

    _syncPin() {
        const key = this._pin && this._textures ? this._key : null;
        if (key === this._pinnedKey)
            return;
        if (this._pinnedKey)
            pin(this._pinnedKey, false);
        this._pinnedKey = key;
        if (key)
            pin(key, true);
    }

    setParams(params) {
        const p = fullParams(params);
        if (sameParams(p, this._params))
            return;
        this._change(() => {
            this._params = p;
        });
    }

    // @name: an icon's (icons.js), or null; @x, @y its centre and @size its box, logical px of the element's box;
    // @onName: the icon on, if it is another
    setGlyph(name, x = 0, y = 0, size = 0, onName = name) {
        const g = name ? {name, x, y, size, onName} : null;
        if (JSON.stringify(g) === JSON.stringify(this._glyph))
            return;
        this._glyph = g;
        this._dirty();
    }

    // the part's style, a small number its look reads (a wide tile's surface, a slider's decoration: skinglsl.js)
    setStyle(style) {
        if (style === this._style)
            return;
        this._style = style;
        this._dirty();
    }

    // Shown turned by @quarters quarter turns clockwise (a vertical slider is a horizontal one turned): it is baked
    // with its look's light turned the other way, so that turned it is lit as everything else is
    setTurn(quarters) {
        const q = ((quarters % 4) + 4) % 4;
        if (q === this._turn)
            return;
        this._turn = q;
        this.set_pivot_point(0.5, 0.5);
        this.rotation_angle_z = 90 * q;
        this._dirty();
    }

    setAvailable(available) {
        if (available === this._available)
            return;
        this._change(() => {
            this._available = available;
        });
    }

    // A tile that can be unavailable (Wi-Fi's, Bluetooth's, ...): baked ahead available and unavailable, both kept
    // while it is there, so that the change takes no bake (5.4 MiB for a phone's five such tiles; 8.1 MiB with
    // VibeOS Business 2's shine pictures)
    setBakeBothAvailable(both) {
        this._bothAvailable = both;
        this._holdVariants();
    }

    // @list: the params it may be given next (a wide tile's where its labels end, in a look whose decoration keeps
    // clear of them: qsskin.js TileSkin), their pictures baked ahead with its own and held while it is there
    setParamsAhead(list) {
        this._paramsAhead = list.map(fullParams);
        this._holdVariants();
    }

    // its variants baked ahead (prebake): a few of its fields as they would be after a change
    _variants() {
        const v = this._paramsAhead.filter(p => !sameParams(p, this._params)).map(p => ({_params: p}));
        if (this._bothAvailable)
            v.push({_available: !this._available});
        return v;
    }

    // @fn run with @fields set as they are in a variant, then put back
    _as(fields, fn) {
        const was = {};
        for (const k of Object.keys(fields)) {
            was[k] = this[k];
            this[k] = fields[k];
        }
        try {
            return fn();
        } finally {
            Object.assign(this, was);
        }
    }

    _variantKeys() {
        const scale = this._scale();
        return this._variants().map(fields => this._as(fields, () => this._bakeKey(scale)));
    }

    // A change @fn makes to what it shows: with variants baked ahead, their pictures taken at once if this is one
    // (no bake at the shade's next opening), the ones it leaves kept, held as a variant if they are one
    _change(fn) {
        if (!this._bothAvailable && !this._paramsAhead.length) {
            fn();
            this._dirty();
            return;
        }
        const [was, wasTextures] = [this._key, this._textures];
        if (was && wasTextures && baked.get(was) !== wasTextures)
            keepBaked(was, wasTextures);
        fn();
        this._dirty();
        this._takeKept();
    }

    // its variants' pictures held, those of them that are baked; the rest let go
    _holdVariants() {
        const ready = this._skin && this._w > 0 && this._h > 0;
        this._hold(ready ? this._variantKeys().filter(k => baked.has(k)) : []);
    }

    _hold(keys) {
        const now = new Set(keys);
        for (const k of this._aheadKeys) {
            if (!now.has(k))
                pin(k, false);
        }
        for (const k of now) {
            if (!this._aheadKeys.has(k))
                pin(k, true);
        }
        this._aheadKeys = now;
    }

    // its pictures for what it shows now taken from those kept, if they are there
    _takeKept() {
        if (!this._skin || this._w <= 0 || this._h <= 0 || !this.get_stage())
            return;
        const key = this._bakeKey(this._scale());
        const kept = baked.get(key);
        if (!kept)
            return;
        this._key = key;
        this._textures = kept;
        this._pipeline = null;
        this._syncPin();
    }

    // how far on it shows, 0..1 (the state's spring)
    setMix(t) {
        if (t === this._mixOn)
            return;
        this._mixOn = t;
        this.queue_redraw();
    }

    // how far it is pressed in, 0..1 (a press's spring)
    setPress(t) {
        if (t === this._press)
            return;
        this._press = t;
        this.queue_redraw();
    }

    // a slider's fill: the on texture left of x (logical px of the element's box), the off one right of it
    setSplit(x) {
        const m = this.margin, w = this._w + 2 * m;
        const s = w > 0 ? (x + m) / w : 1;
        if (Math.abs(s - this._split) < 1e-5)
            return;
        this._split = s;
        this.queue_redraw();
    }

    _dirty() {
        this._key = '';
        // its variants as they are now held, if they are baked (after its size or look changed, they are not)
        this._holdVariants();
        this.queue_redraw();
    }

    _bakeKey(scale) {
        return JSON.stringify([this._skin?.name, this._part, this._w, this._h, this._params, this._glyph,
            this._available, this._style, scale, this._dpPx(), this._turn]);
    }

    // Baked now, if it is not (the shade does it while it is shut, so its first frame does not compile and bake):
    // false if it cannot be yet (no look, no size, not on the stage)
    prebake() {
        if (!this._skin || this._w <= 0 || this._h <= 0 || !this.get_stage())
            return false;
        const ctx = global.stage.context.get_backend().get_cogl_context();
        this._bake(ctx);
        const variants = this._variants();
        if (variants.length) {
            // its variants' too, kept and held; then back to its own
            const [key, textures] = [this._key, this._textures];
            for (const fields of variants)
                this._as(fields, () => this._bake(ctx));
            this._key = key;
            this._textures = textures;
            this._pipeline = null;
            this._syncPin();
            this._holdVariants();
        }
        return true;
    }

    get baked() {
        return !!this._textures && this._key === this._bakeKey(this._scale());
    }

    // baked, and its variants too (setBakeBothAvailable, setParamsAhead)
    get bakedAhead() {
        return this.baked && this._variantKeys().every(k => baked.has(k));
    }

    // both states baked, if anything they depend on changed
    _bake(ctx) {
        const scale = this._scale();
        const key = this._bakeKey(scale);
        if (key === this._key && this._textures)
            return;
        this._key = key;
        const kept = baked.get(key);
        if (kept) {
            this._textures = kept;
            this._pipeline = null;
            this._syncPin();
            return;
        }
        const m = this.margin;
        const tw = Math.max(1, Math.round((this._w + 2 * m) * scale));
        const th = Math.max(1, Math.round((this._h + 2 * m) * scale));
        const k = (tw / (this._w + 2 * m)) || scale;     // screen px per logical px, as the texture has them
        const template = bakeTemplate(ctx, this._skin, this._part);
        const pipeline = template.copy();
        // the icon's field for each state: its box and the reach of its distances round it
        let glyphBox = [0, 0, 0, 1];
        const fields = [null, null];
        if (this._glyph) {
            const sizePx = Math.max(8, Math.round(this._glyph.size * k));
            const reach = this._part === PART.GLYPH ? GLYPH_RANGE_DP : FIELD_RANGE_DP;
            const range = Math.max(2, Math.round(reach * this._dpPx()));
            const made = new Map();
            [this._glyph.name, this._glyph.onName ?? this._glyph.name].forEach((name, i) => {
                if (!made.has(name)) {
                    const field = glyphField(name, sizePx + 2 * range, range);
                    made.set(name, field ? {field, tex: Cogl.Texture2D.new_from_data(ctx, field.size, field.size,
                        Cogl.PixelFormat.RGBA_8888, 4 * field.size, field.data)} : null);
                }
                fields[i] = made.get(name);
            });
            const f = fields[0] ?? fields[1];
            if (f) {
                pipeline.set_layer_filters(1, Cogl.PipelineFilter.LINEAR, Cogl.PipelineFilter.LINEAR);
                glyphBox = [this._glyph.x * k, this._glyph.y * k, f.field.size, f.field.range];
            }
        }
        const dpPx = this._dpPx();
        const atlas = atlasFor(ctx, dpPx, this._skin.grain ?? 1.5);
        pipeline.set_layer_texture(2, atlas);
        pipeline.set_layer_wrap_mode(2, Cogl.PipelineWrapMode.REPEAT);
        pipeline.set_layer_filters(2, Cogl.PipelineFilter.LINEAR, Cogl.PipelineFilter.LINEAR);
        const loc = name => pipeline.get_uniform_location(name);
        // the light turned against the element's turn (screen y is down: a quarter turn clockwise takes x to y)
        let [lx, ly, lz] = this._skin.light;
        for (let i = 0; i < this._turn; i++)
            [lx, ly] = [ly, -lx];
        pipeline.set_uniform_float(loc('uBox'), 4, 1, [this._w * k, this._h * k, m * k, dpPx]);
        pipeline.set_uniform_float(loc('uShape'), 4, 1, this._params.slice(0, 4).map(v => v * k));
        pipeline.set_uniform_float(loc('uShape2'), 4, 1, this._params.slice(4, 8).map(v => v * k));
        pipeline.set_uniform_float(loc('uGlyph'), 4, 1, glyphBox);
        pipeline.set_uniform_float(loc('uLight'), 4, 1, [lx, ly, lz, this._turn]);
        pipeline.set_uniform_float(loc('uAtlas'), 4, 1, [atlas.get_width(), 0, 0, 0]);
        const textures = [];
        // a part with no state (a panel, a pill, a decoration) is baked once, for both
        const states = STATELESS.has(this._part) ? [0] : [0, 1];
        for (const on of states) {
            const f = fields[on] ?? fields[1 - on];
            if (f)
                pipeline.set_layer_texture(1, f.tex);
            pipeline.set_uniform_float(loc('uGlyph'), 4, 1, f ? [glyphBox[0], glyphBox[1], f.field.size,
                f.field.range] : glyphBox);
            pipeline.set_uniform_float(loc('uState'), 4, 1, [on, this._available ? 1 : 0, this._style, this._seed]);
            const tex = Cogl.Texture2D.new_with_size(ctx, tw, th);
            const fb = Cogl.Offscreen.new_with_texture(tex);
            fb.allocate();
            fb.orthographic(0, 0, tw, th, -1, 1);
            fb.clear4f(Cogl.BufferBit.COLOR, 0, 0, 0, 0);
            fb.draw_textured_rectangle(pipeline, 0, 0, tw, th, 0, 0, 1, 1);
            fb.flush();
            textures.push(tex);
        }
        if (textures.length === 1)
            textures.push(textures[0]);
        this._textures = textures;
        keepBaked(key, textures);
        this._pipeline = null;
        this._syncPin();
    }

    vfunc_paint_node(root, paintContext) {
        if (!this._skin || this._w <= 0 || this._h <= 0)
            return;
        const opacity = this.get_paint_opacity() / 255;
        if (opacity <= 0)
            return;
        const ctx = paintContext.get_framebuffer().get_context();
        this._bake(ctx);
        const slices = this._slices;
        if (!this._pipeline) {
            this._pipeline = slices ? slicedPipeline(ctx) : displayPipeline(ctx);
            this._pipeline.set_layer_texture(0, this._textures[0]);
            this._pipeline.set_layer_texture(1, this._textures[1]);
            this._show = this._pipeline.get_uniform_location('show');
            this._slice = slices ? this._pipeline.get_uniform_location('slice') : -1;
            this._slice2 = slices ? this._pipeline.get_uniform_location('slice2') : -1;
        }
        this._pipeline.set_uniform_float(this._show, 4, 1, [this._mixOn, this._split, opacity, this._press]);
        const [w, h] = this.allocation.get_size();
        if (slices) {
            // in the actor's px: the margins with the caps
            const m = this.margin;
            this._pipeline.set_uniform_float(this._slice, 4, 1, [h, this._h + 2 * m, slices.cap + m, slices.blend]);
            this._pipeline.set_uniform_float(this._slice2, 4, 1, [slices.centre, 0, 0, 0]);
        }
        const node = Clutter.PipelineNode.new(this._pipeline);
        node.add_texture_rectangle(new Clutter.ActorBox({x1: 0, y1: 0, x2: w, y2: h}), 0, 0, 1, 1);
        root.add_child(node);
    }
});

// A look's backdrop over the blurred screen, under the elements: VibeOS Space's blueprint grid, the HUD's lines at the
// screen's edges, a radar and brackets in the corners and a few small labels, all decoration (backdrop: 'grid'). The
// grid and the lines are thin rectangles (a full-screen layer would blend every pixel of the screen at every frame of
// the shade); the radar and the brackets SkinSurfaces of their own, baked once. With setTint(true) it also lays the
// look's tint over the screen (the shade has a tint of its own: it takes the look's colour instead, skin.tint).
// Nothing for a look without a backdrop.
const GRID_DP = 12;                     // the grid's pitch, a heavier line every GRID_MAJOR
const GRID_MAJOR = 5;
const HUD_INSET_DP = 5;                 // the edges' lines, in from the screen's sides
const HUD_TICK_DP = 24;                 // ... their ticks' pitch
const RADAR_DP = 72;                    // the radar's size, its place from the screen's top right
const RADAR_AT_DP = [88, 30];
const BRACKET_DP = 56;
const LABEL_DP = 7;                     // the labels' size, and what they say: names, no figures read as state
const LABELS = [['VIBEOS / QS', 14, 22], ['GRID 12', -86, 108], ['A-01', 14, 108]];

export const SkinBackdrop = GObject.registerClass(
class SkinBackdrop extends Clutter.Actor {
    constructor() {
        super({reactive: false});
        this._skin = null;
        this._pxPerDp = null;           // null: the shell's
        this._tint = false;
        this._decor = [];
        this.connect('notify::allocation', () => this._placeDecor());
    }

    setSkin(skin, pxPerDp = this._pxPerDp) {
        if (skin === this._skin && pxPerDp === this._pxPerDp)
            return;
        this._skin = skin;
        this._pxPerDp = pxPerDp;
        this.visible = !!skin && (skin.backdrop === 'grid' || this._tint);
        this._makeDecor();
        this.queue_redraw();
    }

    setTint(tint) {
        this._tint = tint;
        this.visible = !!this._skin && (this._skin.backdrop === 'grid' || tint);
        this.queue_redraw();
    }

    // logical px to a dp
    _dp() {
        return this._pxPerDp ? this._pxPerDp / (this.get_resource_scale?.() || 1) : 3 / SCALE;
    }

    _makeDecor() {
        for (const a of this._decor)
            a.destroy();
        this._decor = [];
        if (this._skin?.backdrop !== 'grid')
            return;
        const radar = new SkinSurface(PART.DECO);
        radar.setStyle(1);
        const brackets = [0, 1].map(() => {
            const b = new SkinSurface(PART.DECO);
            b.setStyle(2);
            return b;
        });
        brackets[1].set_pivot_point(0.5, 0.5);
        brackets[1].scale_x = -1;
        const c = this._skin.text.secondary;
        const labels = LABELS.map(([text]) => new Clutter.Text({
            text, font_name: `Monospace ${Math.round(LABEL_DP * this._dp())}px`,
            color: new Cogl.Color({red: c[0], green: c[1], blue: c[2], alpha: 90}),
        }));
        this._decor = [radar, ...brackets, ...labels];
        for (const a of this._decor) {
            this.add_child(a);
            a.setSkin?.(this._skin, this._pxPerDp);
        }
        this._placeDecor();
    }

    _placeDecor() {
        if (!this._decor.length)
            return;
        const dp = this._dp();
        const [w] = this.allocation.get_size();
        const [radar, b0, b1, ...labels] = this._decor;
        radar.place(w - RADAR_AT_DP[0] * dp, RADAR_AT_DP[1] * dp, RADAR_DP * dp, RADAR_DP * dp);
        b0.place(4 * dp, 14 * dp, BRACKET_DP * dp, BRACKET_DP * dp);
        b1.place(w - (4 + BRACKET_DP) * dp, 14 * dp, BRACKET_DP * dp, BRACKET_DP * dp);
        labels.forEach((l, i) => {
            const [, x, y] = LABELS[i];
            l.set_position(x < 0 ? w + x * dp : x * dp, y * dp);
        });
    }

    _pipeline(ctx, rgba) {
        const p = Cogl.Pipeline.new(ctx);
        const [r, g, b, a] = rgba;
        p.set_color(new Cogl.Color({red: Math.round(r * a), green: Math.round(g * a), blue: Math.round(b * a),
            alpha: Math.round(255 * a)}));
        return p;
    }

    vfunc_paint_node(root, paintContext) {
        if (!this._skin)
            return;
        const opacity = this.get_paint_opacity() / 255;
        if (opacity <= 0)
            return;
        const ctx = paintContext.get_framebuffer().get_context();
        const [w, h] = this.allocation.get_size();
        const fade = a => [...a.slice(0, 3), a[3] * opacity];
        if (this._tint && this._skin.tint) {
            const node = Clutter.PipelineNode.new(this._pipeline(ctx, fade(this._skin.tint)));
            node.add_rectangle(new Clutter.ActorBox({x1: 0, y1: 0, x2: w, y2: h}));
            root.add_child(node);
        }
        if (this._skin.backdrop !== 'grid')
            return;
        const dp = this._dp();
        const one = 1 / (this.get_resource_scale?.() || 1);     // a screen pixel
        const minor = [], major = [], hud = [];
        const pitch = GRID_DP * dp;
        const x0 = (w % pitch) / 2, y0 = (h % pitch) / 2;
        for (let i = 0, x = x0; x < w; i++, x += pitch)
            (i % GRID_MAJOR ? minor : major).push(x, 0, x + one, h);
        for (let i = 0, y = y0; y < h; i++, y += pitch)
            (i % GRID_MAJOR ? minor : major).push(0, y, w, y + one);
        // the edges: a line down each side with ticks, longer every fifth
        const inset = HUD_INSET_DP * dp;
        for (const x of [inset, w - inset - one]) {
            hud.push(x, 0, x + one, h);
            for (let i = 0, y = HUD_TICK_DP * dp; y < h; i++, y += HUD_TICK_DP * dp) {
                const len = (i % 5 === 4 ? 4 : 2) * dp;
                const tx = x < w / 2 ? x : x + one - len;
                hud.push(tx, y, tx + len, y + one);
            }
        }
        const c = this._skin.backdropColors ?? {minor: [150, 200, 230, 0.035], major: [150, 200, 230, 0.07],
            hud: [170, 215, 240, 0.22]};
        // one rectangle at a time: add_rectangles' introspection takes the array's length for the count of rectangles
        for (const [rects, rgba] of [[minor, c.minor], [major, c.major], [hud, c.hud]]) {
            const node = Clutter.PipelineNode.new(this._pipeline(ctx, fade(rgba)));
            for (let i = 0; i < rects.length; i += 4) {
                node.add_rectangle(new Clutter.ActorBox({x1: rects[i], y1: rects[i + 1], x2: rects[i + 2],
                    y2: rects[i + 3]}));
            }
            root.add_child(node);
        }
    }
});
