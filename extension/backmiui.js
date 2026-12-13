// The back gesture drawn the way HyperOS draws it (Settings > Home screen > Back gesture: MIUI): not a pill that
// follows the finger but the screen's own edge bulging in. A dark bell grows out of the edge at the height of the
// finger, as wide as the finger has gone in (to MAX_W, never more), its two tails thinning into the edge a good way
// above and below it; once it is wide enough a white chevron fades in on it, pointing at the edge. Let go, and it
// collapses into the edge in a few frames; the app (or the home screen) goes back as it always does, from back.js.
//
// Measured on a POCO X3 NFC running a HyperOS 1.0 build (a screen recording of a swipe in from the edge, 30 frames a
// second): the bulge is #333333, 75 px of 1080 at its widest (27 dp), its height from edge to edge about 330 dp; the
// width follows the finger's way in with a curve that slows toward the end (45 % of the way in: 60 % of the width);
// the chevron shows from about half the width. The collapse takes three frames.
//
// It takes the same calls as backpanel.js's BackPanelController and tells back.js the same things, so the two are
// swapped by name: {setTriggerBack(b), triggerBack(), cancelBack(), haptic()}. Lengths are the S10e's device pixels.
import Clutter from 'gi://Clutter';
import Cogl from 'gi://Cogl';
import GObject from 'gi://GObject';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';

import {Animator, VelocityTracker} from './motion.js';
import {overWindows} from './scanout.js';
import {SCREEN_H, SCREEN_W, clamp} from './task.js';
import {SCALE} from './units.js';

const DP = 3;

// the panel's window: as high as the bulge's tails reach, as wide as the bulge at its widest and a little over
const MAX_W = 27 * DP;
const BELL_H = 165 * DP;                // the tails reach this far above and below the finger
const PANEL_W = MAX_W + 6 * DP, PANEL_H = 2 * BELL_H + 6 * DP;
const REACH = 130 * DP;                 // the finger's way in at which the bulge is at its widest
const SHOW_SLOP = 4 * DP;               // the bulge starts with the finger this far in
const ACTIVE_AT = 54 * DP;              // a release from here on goes back: the chevron is showing by then
const INACTIVE_AT = 44 * DP;            // ... and a finger back under this has taken it back
const CHEVRON_FROM = 0.30, CHEVRON_TO = 0.55;   // the chevron's alpha, by the bulge's share of its full width
const CHEVRON_H = 5.5 * DP, CHEVRON_DEPTH = 5 * DP, CHEVRON_STROKE = 1.8 * DP;
const MIN_FLING_DISTANCE = 8 * DP * 3, MIN_FLING_V = 50 * DP;
const FOLLOW_MS = 40, FOLLOW_Y_MS = 55; // the bulge's time constants toward the finger's way in and its height
const COLLAPSE_MS = 28;                 // and into the edge on release: gone in three frames

// the bulge and its chevron
const BG = [0x33, 0x33, 0x33];
const FG = [255, 255, 255];

const PANEL_DECLARATIONS = `
uniform vec3 fgc;      // the chevron's colour
uniform vec3 bgc;      // the bulge's
uniform vec4 bounds;   // the effect's texture in actor coordinates: x, y, width, height
uniform float mirror;  // 1: the right edge's panel
uniform vec4 bell;     // the bulge's width, the finger's height in the panel, the tails' reach, the chevron's alpha
uniform vec4 mark;     // the chevron's half height, its depth, its stroke, unused
`;

// p.x is the way in from the edge, p.y down the panel. The bulge is the bell's cosine hump to the power 1.5, which
// thins the tails the way the recording's do.
const PANEL_CODE = `
vec2 p = (bounds.xy + cogl_tex_coord_in[0].xy * bounds.zw) * ${SCALE.toFixed(4)};
if (mirror > 0.5)
    p.x = ${PANEL_W.toFixed(1)} - p.x;
float u = abs(p.y - bell.y) / bell.z;
float hump = u < 1.0 ? pow(0.5 * (1.0 + cos(3.14159265 * u)), 1.5) : 0.0;
float edgeX = bell.x * hump;
float bg = clamp(edgeX - p.x + 0.5, 0.0, 1.0);

// the chevron "<": from (tip + depth, +h) to the tip at the finger's height and back out to (tip + depth, -h), folded
// about the finger's height; round caps. The tip sits a little in from the bulge's middle.
float tipX = bell.x * 0.5 - mark.y * 0.5;
vec2 q = vec2(p.x, abs(p.y - bell.y));
vec2 a = vec2(tipX + mark.y, mark.x);
vec2 b = vec2(tipX, 0.0);
vec2 ab = b - a;
float h = clamp(dot(q - a, ab) / dot(ab, ab), 0.0, 1.0);
float dist = length(q - a - ab * h) - mark.z * 0.5;
float fg = clamp(0.5 - dist, 0.0, 1.0) * bell.w * (bg > 0.0 ? 1.0 : 0.0);
cogl_color_out = vec4(fgc * fg + bgc * bg * (1.0 - fg), fg + bg * (1.0 - fg));
`;

const MiuiEffect = GObject.registerClass(
class MiuiEffect extends Clutter.ShaderEffect {
    vfunc_get_static_snippet() {
        return Cogl.Snippet.new(Cogl.SnippetHook.FRAGMENT, PANEL_DECLARATIONS, PANEL_CODE);
    }

    // where the offscreen texture lies in actor coordinates (backpanel.js PanelEffect.setBounds)
    setBounds(x, y, w, h) {
        const x2 = Math.ceil(x + w + 0.75), y2 = Math.ceil(y + h + 0.75);
        const rw = Math.round(w), rh = Math.round(h);
        this.set_uniform_float('bounds', 4, [x2 - rw - 3 - x, y2 - rh - 3 - y, rw + 3, rh + 3]);
    }
});

export class MiuiBackController {
    constructor(callbacks) {
        this._cb = callbacks;
        this.isLeft = true;
        this.state = 'gone';
        this._velocity = new VelocityTracker();
        this._startX = this._startY = 0;
        this._dist = 0;                     // the finger's way in from where it came down
        this._width = 0;                    // the bulge's width now, and where it is going
        this._target = 0;
        this._y = this._targetY = 0;        // the finger's height, now as drawn and as it is
        this._shown = false;
        this._released = false;
        this._active = false;
        this._anim = null;
        this._lastT = 0;

        // the actor paints a plain rectangle into the effect's texture; the effect draws the bulge over it
        this.actor = new Clutter.Actor({name: 'vibeosBackMiui', width: PANEL_W / SCALE, height: PANEL_H / SCALE,
            visible: false, reactive: false, background_color: new Cogl.Color({red: 0, green: 0, blue: 0, alpha: 255})});
        this._effect = new MiuiEffect();
        this._effect.set_uniform_float('fgc', 3, FG.map(v => v / 255));
        this._effect.set_uniform_float('bgc', 3, BG.map(v => v / 255));
        this._effect.set_uniform_float('mark', 4, [CHEVRON_H, CHEVRON_DEPTH, CHEVRON_STROKE, 0]);
        this.actor.add_effect(this._effect);
        Main.layoutManager.uiGroup.add_child(this.actor);
        overWindows(this.actor);
    }

    // ---- the touch: the same calls as backpanel.js's controller ------------------------------------------------

    onDown(x, y, t) {
        this._velocity.clear();
        this._velocity.add(t, x, y);
        this._lastT = t;
        this._startX = x;
        this._startY = y;
        this._dist = 0;
        this._width = this._target = 0;
        this._y = this._targetY = y;
        this._released = false;
        this._active = false;
        this._hide();
        this.state = 'down';
    }

    onMove(x, y, t) {
        this._velocity.add(t, x, y);
        this._lastT = t;
        if (this.state === 'gone' || this.state === 'down' && !this._wentIn(x))
            return;
        this._dist = Math.max(0, this.isLeft ? x - this._startX : this._startX - x);
        this._targetY = y;
        const p = clamp(this._dist / REACH, 0, 1);
        this._target = MAX_W * (1 - (1 - p) * (1 - p));
        if (this.state === 'down') {
            this.state = 'dragging';
            this._cb.setTriggerBack(false);
            this._show();
        }
        if (!this._active && this._dist >= ACTIVE_AT) {
            this._active = true;
            this._cb.setTriggerBack(true);
            this._cb.haptic();
        } else if (this._active && this._dist < INACTIVE_AT) {
            this._active = false;
            this._cb.setTriggerBack(false);
            this._cb.haptic();
        }
    }

    onUp(x, _y, t) {
        if (t - this._lastT > 40)
            this._velocity.clear();
        if (this.state !== 'dragging') {
            this.state = 'gone';
            this._cb.cancelBack();
            return;
        }
        const dist = this.isLeft ? x - this._startX : this._startX - x;
        const vx = this._velocity.velocityX;
        const flung = dist > MIN_FLING_DISTANCE && (this.isLeft ? vx : -vx) > MIN_FLING_V;
        if (flung && !this._active)
            this._cb.setTriggerBack(true);
        this._release();
        if (this._active || flung)
            this._cb.triggerBack();
        else
            this._cb.cancelBack();
    }

    // something else took the touch: gone at once
    onCancel() {
        this._hide();
        this.state = 'gone';
    }

    destroy() {
        this._anim?.stop();
        this._anim = null;
        this.actor.destroy();
    }

    // ---- the drawing -------------------------------------------------------------------------------------------

    // the finger has gone in far enough to show anything
    _wentIn(x) {
        const d = this.isLeft ? x - this._startX : this._startX - x;
        return d > SHOW_SLOP;
    }

    _show() {
        this._shown = true;
        this._y = this._targetY;
        this._draw();
        this.actor.show();
        Main.layoutManager.uiGroup.set_child_above_sibling(this.actor, null);
        this._run();
    }

    _hide() {
        this._shown = false;
        this._anim?.stop();
        this._anim = null;
        this._width = this._target = 0;
        this.actor.hide();
    }

    // the panel's window on the edge, centred on the finger's height, which it follows
    _place(m = Main.layoutManager.primaryMonitor) {
        const ax = m.x + (this.isLeft ? 0 : SCREEN_W - PANEL_W) / SCALE;
        const ay = m.y + (clamp(this._y, 0, SCREEN_H) - PANEL_H / 2) / SCALE;
        this.actor.set_position(ax, ay);
        this._effect.setBounds(ax, ay, PANEL_W / SCALE, PANEL_H / SCALE);
    }

    _release() {
        this._released = true;
        this._target = 0;
        this.state = 'gone';
    }

    _run() {
        if (this._anim)
            return;
        this._anim = new Animator(global.stage, dt => {
            const ms = dt * 1000;
            const toward = (a, b, tau) => a + (b - a) * (1 - Math.exp(-ms / tau));
            this._width = toward(this._width, this._target, this._released ? COLLAPSE_MS : FOLLOW_MS);
            this._y = toward(this._y, this._targetY, FOLLOW_Y_MS);
            this._draw();
            if (this._released && this._width < 0.5) {
                this._anim = null;
                this._hide();
                return false;
            }
            return true;
        });
    }

    // the state to the shader
    _draw() {
        this._place();
        const share = this._width / MAX_W;
        const chevron = clamp((share - CHEVRON_FROM) / (CHEVRON_TO - CHEVRON_FROM), 0, 1) * (this._released ? 0 : 1);
        const fx = this._effect;
        fx.set_uniform_float('mirror', 1, [this.isLeft ? 0 : 1]);
        fx.set_uniform_float('bell', 4, [this._width, PANEL_H / 2, BELL_H, chevron]);
        fx.queue_repaint();
    }
}
