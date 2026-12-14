// The charging animation One UI plays when a charger goes in (Settings > Home screen > Themes > Charging: One UI): a
// wide pill along the bottom of a black screen, in a slightly lighter rounded box, its fill green, running from the
// left end to the battery's level, with a white-blue round badge with a lightning bolt at its left end and the level's
// figure in bold white. The fill grows in as the animation starts, then a light runs along it from the badge to its
// leading edge again and again, and the edge glows, as if the charge flowed in.
//
// Drawn here in code (the pill, the badge and the bolt are one fragment shader, the figure is text over it), from two
// screenshots of a Galaxy running One UI 7: the pill's proportions (about five times as wide as it is high), the
// green running from a deep green at the left to a lighter, bluer one at the edge, the badge, the figure. Samsung's art
// is not used: nothing of it is in VibeOS.
//
// power.js plays it like chargemiui.js's: OneUiCharge.play(percent, onDone) fills the layer's frame, stop() ends it at
// once.
import Clutter from 'gi://Clutter';
import Cogl from 'gi://Cogl';
import GObject from 'gi://GObject';
import St from 'gi://St';

import {Animator} from './motion.js';
import {SCALE} from './units.js';

const DURATION_MS = 8000;               // lit this long, then it fades out
const FADE_IN_MS = 350;
const FADE_OUT_MS = 450;
const FILL_DELAY_MS = 150;              // the fill starts to grow ... and takes this long to reach the level
const FILL_MS = 1100;

// shares of the screen's width
const PILL_W = 0.64;                    // the pill's width
const PILL_ASPECT = 0.195;              // its height, as a share of its width
const PILL_CY_UP = 0.17;                // its centre above the screen's end
const BOX_PAD = 0.75;                   // the box round it: this much of the pill's half height on every side
const FIGURE = 1.2;                     // the figure's font size, in the pill's half heights

const DECLARATIONS = `
uniform vec4 bounds;   // the effect's texture in actor coordinates: x, y, width, height
uniform vec4 geo;      // the pill's centre x and y, its half width and half height (device pixels)
uniform vec4 anim;     // the time in seconds, the intensity 0..1, how much of the fill is drawn 0..1, the level 0..1
float sdRound(vec2 q, vec2 b, float r) {
    vec2 d = abs(q) - b + r;
    return length(max(d, 0.0)) + min(max(d.x, d.y), 0.0) - r;
}
float inTri(vec2 p, vec2 a, vec2 b, vec2 c) {
    float d1 = (p.x - b.x) * (a.y - b.y) - (a.x - b.x) * (p.y - b.y);
    float d2 = (p.x - c.x) * (b.y - c.y) - (b.x - c.x) * (p.y - c.y);
    float d3 = (p.x - a.x) * (c.y - a.y) - (c.x - a.x) * (p.y - a.y);
    bool neg = d1 < 0.0 || d2 < 0.0 || d3 < 0.0;
    bool pos = d1 > 0.0 || d2 > 0.0 || d3 > 0.0;
    return (neg && pos) ? 0.0 : 1.0;
}
// the lightning bolt in a badge's own coordinates (the badge is the unit circle, y down)
float bolt(vec2 p) {
    vec2 a = vec2(0.18, -0.62), b = vec2(-0.30, 0.12), c = vec2(-0.03, 0.12);
    vec2 d = vec2(-0.18, 0.62), e = vec2(0.30, -0.12), f = vec2(0.03, -0.12);
    return min(inTri(p, a, b, c) + inTri(p, a, c, f) + inTri(p, c, d, e) + inTri(p, c, e, f), 1.0);
}
`;

const CODE = `
vec2 p = (bounds.xy + cogl_tex_coord_in[0].xy * bounds.zw) * ${SCALE.toFixed(4)};
float t = anim.x;
float inten = anim.y;
float level = anim.w;
float fillEnd = level * anim.z;
vec2 hs = geo.zw;
vec2 q = p - geo.xy;

// the box and the pill
float pad = hs.y * ${BOX_PAD.toFixed(2)};
float boxMask = clamp(0.5 - sdRound(q, hs + vec2(pad), hs.y + pad), 0.0, 1.0);
float sd = sdRound(q, hs, hs.y);
float pillMask = clamp(0.5 - sd, 0.0, 1.0);

// along the pill, 0 at its left end to 1 at its right
float u = (q.x + hs.x) / (2.0 * hs.x);
float inFill = clamp(0.5 - ((q.x + hs.x) - fillEnd * 2.0 * hs.x), 0.0, 1.0);

// the fill: a deep green at the left, a lighter, bluer one at its leading edge, lighter above than below
float v = clamp(u / max(fillEnd, 0.02), 0.0, 1.0);
vec3 green = mix(vec3(0.07, 0.52, 0.22), vec3(0.10, 0.78, 0.32), smoothstep(0.0, 0.6, v));
green = mix(green, vec3(0.16, 0.86, 0.58), smoothstep(0.55, 1.0, v));
green *= 1.0 + 0.14 * (-q.y / hs.y);
// the light that runs along it, and the glow of its edge
float pos = -0.15 + fract(t * 0.45) * (fillEnd + 0.3);
green += vec3(0.25, 0.35, 0.30) * exp(-pow((u - pos) / 0.07, 2.0)) * smoothstep(0.0, 0.1, fillEnd) * 0.7;
green += vec3(0.10, 0.25, 0.20) * exp(-pow((u - fillEnd) / 0.035, 2.0)) * smoothstep(0.0, 0.05, fillEnd);
vec3 pill = mix(vec3(0.17, 0.17, 0.18), green, inFill);

// the badge at the left end: a round light disc with a bolt
vec2 bc = vec2(-hs.x + hs.y, 0.0);
float br = hs.y * 0.78;
float badgeMask = clamp(0.5 - (length(q - bc) - br), 0.0, 1.0);
vec2 bq = (q - bc) / br;
float o = 0.35 / br;
float bl = 0.25 * (bolt(bq + vec2(-o, -o)) + bolt(bq + vec2(o, -o)) + bolt(bq + vec2(-o, o)) + bolt(bq + vec2(o, o)));
vec3 badge = mix(vec3(0.78, 0.90, 1.0), vec3(0.10, 0.40, 0.95), bl);

// the glow of the fill on the box and the dark round it
float outside = exp(-max(sd, 0.0) / (hs.y * 0.45));
float near = 1.0 - smoothstep(fillEnd - 0.05, fillEnd + 0.12, u);
vec3 glow = vec3(0.08, 0.80, 0.35) * outside * near * 0.28 * smoothstep(0.0, 0.1, fillEnd);

vec3 col = vec3(0.085) * boxMask;
col = mix(col, pill, pillMask);
col += glow * (1.0 - pillMask);
col = mix(col, badge, badgeMask);
cogl_color_out = vec4(clamp(col, 0.0, 1.0) * inten, 1.0);
`;

const BarEffect = GObject.registerClass(
class BarEffect extends Clutter.ShaderEffect {
    vfunc_get_static_snippet() {
        return Cogl.Snippet.new(Cogl.SnippetHook.FRAGMENT, DECLARATIONS, CODE);
    }

    // where the offscreen texture lies in actor coordinates (chargemiui.js ChargeEffect.setBounds)
    setBounds(x, y, w, h) {
        const x2 = Math.ceil(x + w + 0.75), y2 = Math.ceil(y + h + 0.75);
        const rw = Math.round(w), rh = Math.round(h);
        this.set_uniform_float('bounds', 4, [x2 - rw - 3 - x, y2 - rh - 3 - y, rw + 3, rh + 3]);
    }
});

const easeOutCubic = x => 1 - (1 - x) ** 3;

export class OneUiCharge {
    constructor() {
        this.actor = new St.Widget({name: 'vibeosChargeOneUi', style: 'background-color: black;', visible: false,
            reactive: false, layout_manager: new Clutter.FixedLayout()});
        // the pill is drawn on a plain black actor, the figure over it as text
        this._glow = new Clutter.Actor({background_color: new Cogl.Color({red: 0, green: 0, blue: 0, alpha: 255})});
        this._effect = new BarEffect();
        this._glow.add_effect(this._effect);
        this._figure = new St.Label({text: ''});
        this.actor.add_child(this._glow);
        this.actor.add_child(this._figure);
        this._anim = null;
        this._onDone = null;
        this._w = this._h = 0;
        this._level = 0;
    }

    get playing() {
        return !!this._anim;
    }

    // @percent: the battery's level; @onDone: once it has faded out (not after a stop)
    play(percent, onDone) {
        this.stop();
        this._onDone = onDone ?? null;
        const parent = this.actor.get_parent();
        this._w = parent?.width || this.actor.width;
        this._h = parent?.height || this.actor.height;
        this.actor.set_size(this._w, this._h);
        this._glow.set_size(this._w, this._h);
        this._placed = false;
        this._level = Math.max(0, Math.min(100, Math.round(percent)));
        this._layout();
        this._effect.setBounds(parent?.x ?? 0, parent?.y ?? 0, this._w, this._h);
        this.actor.show();
        this._set(0, 0, 0);
        this._anim = new Animator(this.actor, (delta, seconds) => {
            // the Animator counts in seconds
            const elapsed = seconds * 1000;
            if (!this._placed) {
                this._placed = true;
                this._placeFigure();
            }
            const fadeIn = Math.min(1, elapsed / FADE_IN_MS);
            const left = DURATION_MS - elapsed;
            const fadeOut = left >= FADE_OUT_MS ? 1 : Math.max(0, left / FADE_OUT_MS);
            const fill = easeOutCubic(Math.max(0, Math.min(1, (elapsed - FILL_DELAY_MS) / FILL_MS)));
            this._set(seconds, Math.min(fadeIn, fadeOut), fill);
            if (left > 0)
                return true;
            this._finish(true);
            return false;
        });
    }

    // ends it at once, without the callback
    stop() {
        this._finish(false);
    }

    _finish(done) {
        const anim = this._anim;
        this._anim = null;
        anim?.stop();
        if (anim)
            this.actor.hide();
        const cb = this._onDone;
        this._onDone = null;
        if (done)
            cb?.();
    }

    _set(seconds, intensity, fill) {
        this._effect.set_uniform_float('anim', 4, [seconds, intensity, fill, this._level / 100]);
        this._figure.opacity = Math.round(255 * intensity);
        this._glow.queue_redraw();
    }

    // the pill and the figure, for a screen of this size
    _layout() {
        const w = this._w, h = this._h;
        const hw = w * PILL_W / 2, hh = w * PILL_W * PILL_ASPECT / 2;
        const cx = w / 2, cy = h - w * PILL_CY_UP;
        this._effect.set_uniform_float('geo', 4, [cx * SCALE, cy * SCALE, hw * SCALE, hh * SCALE]);
        this._figure.set_style(`font-size: ${Math.round(hh * FIGURE)}px; font-weight: 700; color: white;`);
        this._figure.clutter_text.use_markup = true;
        this._figure.clutter_text.set_markup(`${this._level}<span size="smaller">%</span>`);
        this._cx = cx;
        this._cy = cy;
        this._hh = hh;
        this._placeFigure();
    }

    // the figure in the middle of the pill beyond the badge: measured once the font is in (the first frame does it
    // again)
    _placeFigure() {
        this._figure.ensure_style();
        const [, fw] = this._figure.get_preferred_width(-1);
        const [, fh] = this._figure.get_preferred_height(-1);
        this._figure.set_position(Math.round(this._cx + this._hh * 0.45 - fw / 2), Math.round(this._cy - fh / 2));
    }
}
