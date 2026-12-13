// The charging animation HyperOS plays when a charger goes in with the phone locked (Settings > Home screen >
// Themes > Charging: MIUI): the screen goes black, a ring of blue light opens in it with the battery's percent, thin
// and white, in its middle, and a beam runs from the ring's foot down to the screen's end, with streaks of light
// travelling up it, from the screen's end to the ring (the way the charge goes). The ring's lower edge brightens now and then, as if the current arrived in pulses.
//
// Drawn here in code (the ring, the beam and the streaks are one fragment shader), from a screen recording of a POCO
// X3 NFC on a HyperOS 1.0 build, 1080 x 2400: the ring about 660 px across, centred at 50 % of the width and 50 % of
// the height, two or three concentric arcs of light (the outer one thin and white-hot, the others softer and bluer),
// brightest at the top and, in pulses, at the foot; the figure is a thin face (weight 200) with its digits 130 px
// tall, the % sign a third of that; the lock screen goes to black in about 0.3 s and the animation goes on for as
// long as the screen is lit. The recording's art is Xiaomi's and is not used: nothing of it is in VibeOS.
//
// power.js plays it: MiuiCharge.play(percent, onDone) fills the layer's frame, stop() ends it at once.
import Clutter from 'gi://Clutter';
import Cogl from 'gi://Cogl';
import GObject from 'gi://GObject';
import St from 'gi://St';

import {Animator} from './motion.js';
import {SCALE} from './units.js';

const DURATION_MS = 8000;               // lit this long, then it fades out
const FADE_IN_MS = 350;
const FADE_OUT_MS = 450;

// shares of the screen's width (the ring is round whatever the screen is: of the shorter side)
const RING_R = 0.306;                   // the ring's radius
const RING_CY = 0.504;                  // the ring's centre down the screen
const DIGITS = 0.165;                   // the font size of the figure
const SIGN = 0.075;                     // ... and of the % sign, which is under it

const DECLARATIONS = `
uniform vec4 bounds;   // the effect's texture in actor coordinates: x, y, width, height
uniform vec4 geo;      // the ring's centre x and y, its radius, the beam's length (all in device pixels)
uniform vec4 anim;     // the time in seconds, the intensity 0..1, unused, unused
float hash(float n) {
    return fract(sin(n * 91.345) * 47453.5453);
}
`;

const CODE = `
vec2 p = (bounds.xy + cogl_tex_coord_in[0].xy * bounds.zw) * ${SCALE.toFixed(4)};
vec2 c = geo.xy;
float R = geo.z;
float t = anim.x;
vec2 d = p - c;
float r = length(d);
float ang = atan(d.y, d.x);                 // 0 to the right, +pi/2 down
float up = 0.5 - 0.5 * sin(ang);
float down = 0.5 + 0.5 * sin(ang);
float pulse = pow(0.5 + 0.5 * sin(t * 2.3), 2.0);

// the arcs: bright at the top, the foot brightening in pulses, a lighter run round the side
float arcW = 0.30 + 0.50 * pow(up, 2.0) + (0.25 + 0.95 * pulse) * pow(down, 4.0);
arcW *= 0.80 + 0.20 * (0.5 + 0.5 * cos(ang - t * 1.1));
float ring1 = exp(-pow((r - R) / (R * 0.007), 2.0));
float halo1 = exp(-pow((r - R) / (R * 0.055), 2.0)) * 0.50;
float ring2 = exp(-pow((r - R * 0.945) / (R * 0.013), 2.0)) * 0.55;
float ring3 = exp(-pow((r - R * 0.86) / (R * 0.024), 2.0)) * (0.30 + 0.25 * sin(t * 1.7 + 1.0));
float haze = smoothstep(R * 0.80, R * 0.97, r) * (1.0 - smoothstep(R * 0.97, R * 1.01, r)) * 0.14;
float ringLight = (ring1 + halo1 + ring2 + ring3 + haze) * arcW;

// the beam from the ring's foot to the screen's end, and the foot's flare where they meet
float footY = c.y + R;
float dx = abs(p.x - c.x);
float below = smoothstep(footY - R * 0.01, footY + R * 0.03, p.y);
float along = clamp((p.y - footY) / geo.w, 0.0, 1.0);
float core = exp(-pow(dx / (R * 0.012), 2.0));
float glow = exp(-pow(dx / (R * 0.10), 2.0)) * (0.30 + 0.08 * sin(t * 3.1));
float beam = (core + glow) * below * (1.0 - 0.30 * along);
float streaks = 0.0;
for (int i = 0; i < 7; i++) {
    float fi = float(i);
    float ox = (hash(fi) - 0.5) * R * 0.16;
    float line = exp(-pow(abs(p.x - c.x - ox) / (R * 0.0035), 2.0));
    float speed = 0.35 + hash(fi + 9.0) * 0.55;
    float at = fract(t * speed + hash(fi + 3.0));
    float spot = exp(-pow((p.y - (footY + (1.0 - at) * geo.w)) / (R * 0.11), 2.0));   // from the screen's end up to the ring
    streaks += line * spot * below * 0.9;
}
float flare = exp(-pow(length(vec2(dx * 0.6, p.y - footY)) / (R * 0.13), 2.0)) * (0.35 + 0.65 * pulse);

float total = ringLight + beam * 0.85 + streaks + flare;
vec3 blue = vec3(0.14, 0.28, 1.0);
vec3 hot = vec3(0.80, 0.88, 1.0);
vec3 col = blue * total + hot * pow(clamp(total, 0.0, 1.5), 3.0) * 0.55;
col += blue * exp(-pow((r - R) / (R * 0.28), 2.0)) * 0.07;
cogl_color_out = vec4(clamp(col, 0.0, 1.0) * anim.y, 1.0);
`;

const ChargeEffect = GObject.registerClass(
class ChargeEffect extends Clutter.ShaderEffect {
    vfunc_get_static_snippet() {
        return Cogl.Snippet.new(Cogl.SnippetHook.FRAGMENT, DECLARATIONS, CODE);
    }

    // where the offscreen texture lies in actor coordinates (backpanel.js PanelEffect.setBounds)
    setBounds(x, y, w, h) {
        const x2 = Math.ceil(x + w + 0.75), y2 = Math.ceil(y + h + 0.75);
        const rw = Math.round(w), rh = Math.round(h);
        this.set_uniform_float('bounds', 4, [x2 - rw - 3 - x, y2 - rh - 3 - y, rw + 3, rh + 3]);
    }
});

export class MiuiCharge {
    constructor() {
        this.actor = new St.Widget({name: 'vibeosChargeMiui', style: 'background-color: black;', visible: false,
            reactive: false, layout_manager: new Clutter.FixedLayout()});
        // the light is drawn on a plain black actor, the figure over it as text
        this._glow = new Clutter.Actor({background_color: new Cogl.Color({red: 0, green: 0, blue: 0, alpha: 255})});
        this._effect = new ChargeEffect();
        this._glow.add_effect(this._effect);
        this._number = new St.Label({text: ''});
        this._sign = new St.Label({text: '%'});
        this.actor.add_child(this._glow);
        this.actor.add_child(this._number);
        this.actor.add_child(this._sign);
        this._anim = null;
        this._onDone = null;
        this._w = this._h = 0;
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
        this._layout(Math.round(percent));
        this._effect.setBounds(parent?.x ?? 0, parent?.y ?? 0, this._w, this._h);
        this.actor.show();
        this._set(0, 0);
        this._anim = new Animator(this.actor, (delta, seconds) => {
            // the Animator counts in seconds
            const elapsed = seconds * 1000;
            if (!this._placed) {
                this._placed = true;
                this._placeText();
            }
            const fadeIn = Math.min(1, elapsed / FADE_IN_MS);
            const left = DURATION_MS - elapsed;
            const fadeOut = left >= FADE_OUT_MS ? 1 : Math.max(0, left / FADE_OUT_MS);
            this._set(seconds, Math.min(fadeIn, fadeOut));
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

    _set(seconds, intensity) {
        this._effect.set_uniform_float('anim', 4, [seconds, intensity, 0, 0]);
        this._number.opacity = this._sign.opacity = Math.round(255 * intensity);
        this._glow.queue_redraw();
    }

    // the ring and the figure, for a screen of this size
    _layout(percent) {
        const w = this._w, h = this._h;
        const side = Math.min(w, h);
        const cx = w / 2, cy = h * RING_CY;
        const R = side * RING_R;
        this._effect.set_uniform_float('geo', 4, [cx * SCALE, cy * SCALE, R * SCALE, Math.max(1, h - (cy + R)) * SCALE]);
        const weight = 'font-weight: 200; color: white;';
        this._number.set_style(`font-size: ${Math.round(side * DIGITS)}px; ${weight}`);
        this._sign.set_style(`font-size: ${Math.round(side * SIGN)}px; ${weight}`);
        this._number.text = `${percent}`;
        this._cx = cx;
        this._cy = cy;
        this._side = side;
        this._placeText();
    }

    // the figure over the ring's middle, the sign under it: measured once the font is in (the first frame does it
    // again)
    _placeText() {
        this._number.ensure_style();
        this._sign.ensure_style();
        const [, nw] = this._number.get_preferred_width(-1);
        const [, nh] = this._number.get_preferred_height(-1);
        const [, sw] = this._sign.get_preferred_width(-1);
        const [, sh] = this._sign.get_preferred_height(-1);
        // the figure centred over the ring's middle and the sign under it, centred too
        const up = sh * 0.45;
        this._number.set_position(Math.round(this._cx - nw / 2), Math.round(this._cy - nh / 2 - up));
        this._sign.set_position(Math.round(this._cx - sw / 2), Math.round(this._cy + nh / 2 - up - sh * 0.15));
    }
}
