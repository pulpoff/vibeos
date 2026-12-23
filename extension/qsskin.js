// The shade's sculpted looks on its quick settings (Settings > Home screen > Top shade: VibeOS Business, VibeOS Space;
// skin.js draws them). Each element gets its pictures laid under it in place of its colours, its own icon and labels
// restyled, and its motion is drawn from those pictures:
//   - a tile, a toggle or a button sinks as it is pressed (smaller, its shadow drawn in) and springs between off and
//     on, the two states cross-fading; a toggle rises a little on the way and settles;
//   - a slider's knob follows the finger, the fill split at it; it sinks as it is taken and let go.
// Nothing is baked again while a finger is on the shade: an element's two states are baked together, and an icon that
// changes with its state waits for the spring to end (a slider's, for the knob to be let go). GNOME's Reduce
// animations (St.Settings enable_animations) makes every change at once.
//
// qs.js's elements and media.js's card each keep one of these while a look with a skin is in use (their setSkin) and
// tell it their size and state. Sizes here are reference px (3 a dp; units.js px() makes them logical).
import Clutter from 'gi://Clutter';
import GLib from 'gi://GLib';
import GObject from 'gi://GObject';
import Pango from 'gi://Pango';
import St from 'gi://St';

import {hasIcon} from './icons.js';
import {animateSpring, clamp, Spring} from './motion.js';
import {cogl, font, fontName} from './palette.js';
import {PART, SkinSurface} from './skin.js';
import {px, SCALE} from './units.js';

export {dropSkinCaches, SkinBackdrop, skinOf} from './skin.js';

// the springs: a press (stiff, a little bounce as it comes up) and a state's change (as the tiles' colours spring)
const PRESS_SPRING = {stiffness: 2200, dampingRatio: 0.8};
export const STATE_SPRING = {stiffness: 1500, dampingRatio: 1};
const SLIDE_SPRING = {stiffness: 700, dampingRatio: 0.8};    // a wide tile's coin across its track: ~220 ms, a little over
const GLIDE_SPRING = {stiffness: 3000, dampingRatio: 1};    // a knob gliding to where the finger came down
const PRESS_MIN_MS = 90;                // a tap shows its press this long at the least
export const SINK = 0.05;                      // pressed in, an element is this much smaller...
export const KNOB_SINK = 0.08;                 // ... a slider's knob more
const RISE = 0.05;                      // a toggle grows by up to this as it turns on or off
const GLIDE_FROM = 0.02;                // a knob glides to a finger at least this far (of the slot) from it

// a wide tile (its height h): the coin's centre x, its radius and its icon; the labels from TEXT_X to TEXT_END of its
// end, a label too long for its room shrinking down to LABEL_MIN_SP before it is ellipsized
const COIN_CX = 108;
const COIN_R = 78;
const COIN_ICON = 76;
const TEXT_X = 200;
const TEXT_END = 22;
// a wide tile is a switch: its labels from TEXT_X with the coin on, from TEXT_OFF_X with it off (at the tile's end),
// their room the same both ways; they fade as the coin crosses them
const TEXT_OFF_X = 56;
const CROSSING_FADE = 0.85;
const LABEL_SP = 14;
const LABEL_MIN_SP = 12;
const SECONDARY_SP = 12;
const SECONDARY_MIN_SP = 10.5;          // ... a status that does not fit steps down to this, then is ellipsized
const LABELS_STEP = 8;                  // where the labels end, to this step (a picture made again only past it)
// a round toggle: its coin's radius and its icon, of its box's smaller side
const TOGGLE_R = 92 / 216;
const TOGGLE_ICON = 84 / 216;
// a slider's button: its coin, of the room it has, and its icon, of the coin
const BUTTON = 144 / 156;
const BUTTON_ICON = 66 / 144;
// the panel under a phone's small tiles: its room round them; a card's corners
const PANEL_PAD = [12, 10];
const PANEL_RADIUS = 72;
// a size that keeps changing (a card unfolding) is shown stretched, and made again once it has stopped this long
const SETTLE_MS = 150;
// the icons a look draws as others (Font Awesome Free's: faicondata.js)
const GLYPHS = {qs_edit: 'fa_pencil'};
// a wide tile's surface by its tile (Business: leather, woven, saffiano, steel; Space: its decoration), the others' by
// their name
const TILE_STYLES = {wifi: 0, bluetooth: 1, mobile: 2, dnd: 3};

function tileStyle(id) {
    return TILE_STYLES[id] ?? [...id].reduce((s, c) => s + c.charCodeAt(0), 0) % 4;
}

// the first state changes of the tiles in a session are told in the journal: how each was shown (a check on a device
// without looking at it)
const TOLD_CHANGES = 12;
let toldChanges = 0;

export function animationsOn() {
    return St.Settings.get().enable_animations;
}

// A value springing to its targets, @apply(value) at each frame; at once without animations or while @owner is not
// shown. onDone: after it gets there.
export class Sprung {
    constructor(owner, params, apply, value = 0) {
        this._owner = owner;
        this._params = params;
        this._apply = apply;
        this.value = value;
        this.target = value;
        this._velocity = 0;
        this._anim = null;
        this.onDone = null;
    }

    get running() {
        return !!this._anim;
    }

    to(target) {
        if (target === this.target && (this._anim || this.value === target))
            return;
        this.target = target;
        this._anim?.stop();
        this._anim = null;
        if (!animationsOn() || !this._owner.mapped) {
            this.now(target);
            return;
        }
        const spring = new Spring({...this._params, value: this.value, velocity: this._velocity, target});
        this._anim = animateSpring(this._owner, spring, (v, velocity) => {
            this.value = v;
            this._velocity = velocity;
            this._apply(v);
        }, () => {
            this._anim = null;
            this._velocity = 0;
            this.onDone?.();
        });
    }

    now(value) {
        this._anim?.stop();
        this._anim = null;
        this.value = this.target = value;
        this._velocity = 0;
        this._apply(value);
        this.onDone?.();
    }

    stop() {
        this._anim?.stop();
        this._anim = null;
    }
}

// A press's spring: down at once, up no sooner than PRESS_MIN_MS after (a quick tap shows too)
export class Press extends Sprung {
    constructor(owner, apply) {
        super(owner, PRESS_SPRING, apply);
        this._downAt = 0;
        this._upId = 0;
    }

    set(down) {
        if (this._upId)
            GLib.source_remove(this._upId);
        this._upId = 0;
        if (down) {
            this._downAt = GLib.get_monotonic_time();
            this.to(1);
            return;
        }
        const left = PRESS_MIN_MS - (GLib.get_monotonic_time() - this._downAt) / 1000;
        if (left <= 0 || !animationsOn()) {
            this.to(0);
            return;
        }
        this._upId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, Math.ceil(left), () => {
            this._upId = 0;
            this.to(0);
            return GLib.SOURCE_REMOVE;
        });
    }

    stop() {
        super.stop();
        if (this._upId)
            GLib.source_remove(this._upId);
        this._upId = 0;
    }
}

// A finger or a button on @actor (an St.Button) pressing @press: from the touch or the press itself, as it comes. Its
// pressed property comes too late on a tile with a long press gesture of its own (Shell 51: not until the gesture lets
// the touch go, on the release), and a press shown only once it is over is no press. Let go on the release, a cancel
// (the shade's own gesture taking the touch), the pointer leaving it, or its pressed going false. Returns the
// unwatch.
const PRESS_BEGIN = new Set([Clutter.EventType.TOUCH_BEGIN, Clutter.EventType.BUTTON_PRESS]);
const PRESS_END = new Set([Clutter.EventType.TOUCH_END, Clutter.EventType.TOUCH_CANCEL,
    Clutter.EventType.BUTTON_RELEASE]);
const PRESS_MOVE = new Set([Clutter.EventType.TOUCH_UPDATE, Clutter.EventType.MOTION]);
const PRESS_SLOP = 24;                  // a press moved this far is a drag (the shade's, a page's): it lets go

// An element's press from the touch (or the button) itself: down as it lands on @actor, up as it ends, wherever,
// or once it has moved past the slop. Not from St.Button's pressed, which a button with a long-press gesture (a
// tile that opens its settings) has only once the finger is lifted, nor from crossing events: a gesture taking
// the touch over sends the button a leave while the finger is still on it.
export function watchPress(actor, press) {
    let stageId = 0, x0 = 0, y0 = 0;
    const release = () => {
        if (stageId)
            global.stage.disconnect(stageId);
        stageId = 0;
        if (press.target > 0)
            press.set(false);
    };
    const ids = [
        actor.connect('captured-event', (_a, event) => {
            if (!PRESS_BEGIN.has(event.type()))
                return Clutter.EVENT_PROPAGATE;
            press.set(true);
            [x0, y0] = event.get_coords();
            stageId ||= global.stage.connect('captured-event', (_s, e) => {
                const type = e.type();
                if (PRESS_END.has(type)) {
                    release();
                } else if (PRESS_MOVE.has(type)) {
                    const [x, y] = e.get_coords();
                    if (Math.hypot(x - x0, y - y0) > px(PRESS_SLOP))
                        release();
                }
                return Clutter.EVENT_PROPAGATE;
            });
            return Clutter.EVENT_PROPAGATE;
        }),
        // a mouse that leaves it lets go; a touch's crossings are the gestures'
        actor.connect('leave-event', (_a, event) => {
            if (!event.get_event_sequence())
                release();
            return Clutter.EVENT_PROPAGATE;
        }),
        actor.connect('notify::pressed', () => {
            if (actor.pressed)
                press.set(true);
            else if (!stageId)
                release();
        }),
    ];
    return () => {
        release();
        for (const id of ids)
            actor.disconnect(id);
    };
}

// pressed in by @v: @actor smaller about its centre by @sink (and @scale besides), @surface's shadow drawn in
export function showPress(actor, surface, v, sink = SINK, scale = 1) {
    surface.setPress(clamp(v));
    const k = scale * (1 - sink * v);
    actor.set_pivot_point(0.5, 0.5);
    actor.set_scale(k, k);
}

// the icon's twin in the other state by its name (qs_flashlight_icon_off and qs_flashlight_icon_on), or null
function twinIcon(name, on) {
    const [a, b] = on ? ['_on', '_off'] : ['_off', '_on'];
    if (!name?.endsWith(a))
        return null;
    const twin = `${name.slice(0, -a.length)}${b}`;
    return hasIcon(twin) ? twin : null;
}

// The two icons an element shows off and on: the one it has now for the state it is in; for the other its twin by
// name, else the one it showed in that state last, else the same
class IconPair {
    constructor() {
        this.icons = [null, null];
    }

    // true if they changed
    take(name, on) {
        const icons = [...this.icons];
        icons[on] = name;
        icons[1 - on] = twinIcon(name, on) ?? icons[1 - on] ?? name;
        const changed = icons[0] !== this.icons[0] || icons[1] !== this.icons[1];
        this.icons = icons;
        return changed;
    }
}

// A label's embossed shadow: a copy of it under it, a little down and right (away from the light), in the look's
// shadow colour. It follows the label's text, font, place, width and showing.
const COPIED = ['text', 'font-name', 'ellipsize', 'line-wrap', 'line-wrap-mode', 'line-alignment', 'x', 'y', 'width',
    'visible'];
class Emboss {
    constructor(text, skin) {
        this._copy = new Clutter.Text({reactive: false});
        text.get_parent().insert_child_below(this._copy, text);
        this._bindings = COPIED.map(p => text.bind_property(p, this._copy, p, GObject.BindingFlags.SYNC_CREATE));
        const [r, g, b, a] = skin.text.shadow;
        this._copy.color = cogl([r, g, b], a);
        const depth = (skin.text.depth ?? 1) * 2;
        this._dx = px(depth * 0.6);
        this._copy.translation_x = this._dx;
        this._copy.translation_y = px(depth * 0.9);
    }

    // moved across by @dx logical px with its text, as faded as it is (@alpha)
    slide(dx, alpha = 255) {
        this._copy.translation_x = this._dx + dx;
        this._copy.opacity = alpha;
    }

    destroy() {
        for (const binding of this._bindings)
            binding.unbind();
        this._copy.destroy();
    }
}

// a text's width (logical px) set on one line, whatever room it has
function naturalWidth(text) {
    const layout = text.get_layout().copy();
    layout.set_width(-1);
    layout.set_ellipsize(Pango.EllipsizeMode.NONE);
    const [, logical] = layout.get_pixel_extents();
    return logical.width / (text.get_resource_scale?.() || 1);
}

// where a text's ink ends, logical px of its parent
function inkEnd(text) {
    const [, logical] = text.get_layout().get_pixel_extents();
    return text.x + logical.width / (text.get_resource_scale?.() || 1);
}

// Where a wide tile's labels end (reference px, to LABELS_STEP) with @text its second line ('' for none): the line's
// width measured on a copy of its own layout, as it would be shown (no change to what is shown); kept in @cache by
// what it was measured with
function labelsEnd(label, secondary, text, cache) {
    let w = 0;
    if (text) {
        const scale = secondary.get_resource_scale?.() || 1;
        const key = `${text}\n${secondary.font_name}\n${secondary.width}\n${scale}`;
        w = cache.get(key);
        if (w === undefined) {
            const layout = secondary.get_layout().copy();
            layout.set_text(text, -1);
            const [, logical] = layout.get_pixel_extents();
            w = logical.width / scale;
            if (cache.size > 32)
                cache.clear();
            cache.set(key, w);
        }
    }
    // the second line starts where the label does
    const ink = Math.max(inkEnd(label), text ? label.x + w : 0);
    return Math.ceil(ink * SCALE / LABELS_STEP) * LABELS_STEP;
}

function setFont(text, description) {
    const name = fontName(description);
    if (text.font_name !== name)
        text.font_name = name;
}

// --- a tile (qs.js Tile): a wide one a pill with its icon on a coin and its labels embossed, a small one a coin

export class TileSkin {
    // @parts: the tile's {content, icon, label, secondary, target, highlight}; @id: its spec's; @bothAvailable: it can
    // be unavailable (its spec's mayBeUnavailable): its pictures for that baked ahead too; @secondaries: the second
    // lines it may show next, known now (in a look whose decoration keeps clear of the labels, its track's pictures
    // for each baked ahead too)
    constructor(tile, skin, parts, id, {bothAvailable = false, secondaries = () => []} = {}) {
        this._secondaries = secondaries;
        this._ends = new Map();         // second lines' widths measured (labelsEnd)
        this._tile = tile;
        this._skin = skin;
        this._parts = parts;
        this._wide = !!parts.label;
        this._id = id;
        this._surface = new SkinSurface(this._wide ? PART.TILE : PART.COIN);
        this._surface.setSkin(skin);
        this._surface.setStyle(this._wide ? tileStyle(id) : 0);
        parts.content.insert_child_at_index(this._surface, 0);
        // A wide tile is a switch: its coin (its icon on it) slides along the track, at its start on, at its end off,
        // the labels going the other way; over everything as it passes them
        this._coin = null;
        if (this._wide) {
            this._coin = new SkinSurface(PART.COIN);
            this._coin.setSkin(skin);
            this._coin.setStyle(1);
            parts.content.add_child(this._coin);
        }
        for (const s of [this._surface, this._coin])
            s?.setBakeBothAvailable(bothAvailable);
        this._w = 0;
        this._rtl = Clutter.get_default_text_direction() === Clutter.TextDirection.RTL;
        this._embosses = this._wide ? [new Emboss(parts.label, skin), new Emboss(parts.secondary, skin)] : [];
        this.labelSp = LABEL_SP;
        this._pair = new IconPair();
        this._glyph = null;             // [x, y, size], logical px of the tile
        this._iconsWaiting = false;
        this._mode = null;
        this._on = null;                // 0 or 1, as it is now
        this._rise = 0;
        this._state = new Sprung(tile, this._wide ? SLIDE_SPRING : STATE_SPRING, v => this._showState(v));
        this._state.onDone = () => this._applyIcons();
        this._press = new Press(tile, v => this._showPress(v));
        this._unwatchPress = watchPress(tile, this._press);
        for (const a of [parts.icon, parts.target, parts.highlight])
            a?.hide();
    }

    get skin() {
        return this._skin;
    }

    // the tile's own colours and labels' style put away; the skin's instead
    style() {
        this._tile.style = null;
        for (const a of [this._parts.icon, this._parts.target, this._parts.highlight])
            a?.hide();
        if (!this._wide)
            return;
        const {label, secondary} = this._parts, text = this._skin.text;
        const unavailable = this._mode === 'unavailable';
        label.color = cogl(unavailable ? text.dim : text.label);
        secondary.color = cogl(unavailable ? text.dim : text.secondary);
    }

    // The tile's state and icon now: off and on cross-fade on their spring
    sync(mode, iconName) {
        const on = mode === 'active' ? 1 : 0;
        if (mode !== this._mode) {
            this._mode = mode;
            this._surface.setAvailable(mode !== 'unavailable');
            this._coin?.setAvailable(mode !== 'unavailable');
            this.style();
        }
        if (this._pair.take(iconName, on))
            this._iconsWaiting = true;
        if (this._on === null) {
            this._on = on;
            this._state.now(on);
        } else if (on !== this._on) {
            this._on = on;
            this._state.to(on);
            this._tell(on);
        }
        if (!this._state.running)
            this._applyIcons();
    }

    _tell(on) {
        if (toldChanges >= TOLD_CHANGES)
            return;
        toldChanges++;
        const start = GLib.get_monotonic_time(), s = this._surface;
        const how = `${this._id}: ${on ? 'on' : 'off'}, ${this._state.running ? 'on its spring' : 'at once'} ` +
            `(animations ${animationsOn() ? 'on' : 'off'}, ${this._tile.mapped ? 'shown' : 'not shown'})`;
        const done = () => console.log(`VibeOS shade look: ${how}, there in ` +
            `${Math.round((GLib.get_monotonic_time() - start) / 1000)} ms; its pictures ${s.baked ? 'baked' : 'not baked'}` +
            `${s._textures && s._textures[0] === s._textures[1] ? ', ONE PICTURE FOR BOTH STATES' : ''}`);
        if (!this._state.running) {
            done();
            return;
        }
        const was = this._state.onDone;
        this._state.onDone = () => {
            this._state.onDone = was;
            was?.();
            done();
        };
    }

    _applyIcons() {
        if (!this._iconsWaiting || !this._glyph)
            return;
        this._iconsWaiting = false;
        const [x, y, size] = this._glyph;
        (this._coin ?? this._surface).setGlyph(this._pair.icons[0], x, y, size, this._pair.icons[1]);
    }

    // whether a touch @x logical px along the tile is on its toggle: a wide tile's coin, where it is now
    onTarget(x) {
        if (!this._wide)
            return true;
        const reach = px(2 * COIN_CX);
        const atEnd = (this._on === 0) !== this._rtl;
        return atEnd ? x > px(this._w) - reach : x < reach;
    }

    // a toggle rises a little halfway between its states, and settles; a wide tile's coin slides between its ends
    // (a little past them on the spring), its labels the other way, the pictures cross-fading as it goes
    _showState(v) {
        const t = clamp(v);
        this._surface.setMix(t);
        if (this._wide) {
            this._coin.setMix(t);
            const dir = this._rtl ? -1 : 1;
            this._coin.translation_x = dir * (1 - v) * px(this._w - 2 * COIN_CX);
            const dx = dir * (1 - v) * px(TEXT_OFF_X - TEXT_X);
            const alpha = Math.round(255 * (1 - CROSSING_FADE * 4 * t * (1 - t)));
            for (const text of [this._parts.label, this._parts.secondary]) {
                text.translation_x = dx;
                text.opacity = alpha;
            }
            for (const emboss of this._embosses)
                emboss.slide(dx, alpha);
        }
        this._rise = this._wide ? 0 : RISE * 4 * t * (1 - t);
        this._showPress(this._press?.value ?? 0);
    }

    _showPress(v) {
        this._coin?.setPress(clamp(v));
        showPress(this._parts.content, this._surface, v, SINK, 1 + this._rise);
    }

    // A wide tile @w wide: its labels' room and the label's size, smaller to fit its room down to LABEL_MIN_SP (but
    // for one set on two lines, @wrap); the labels' x (reference px)
    fit(w, wrap = false) {
        const {label, secondary} = this._parts;
        const room = px(Math.max(w - TEXT_X - TEXT_OFF_X, 0));
        label.width = room;
        secondary.width = room;
        const weight = this._skin.text.weight ?? 600;
        setFont(secondary, font(SECONDARY_SP, this._skin.text.secondaryWeight ?? 500));
        setFont(label, font(LABEL_SP, weight));
        let sp = LABEL_SP;
        const natural = wrap ? 0 : naturalWidth(label);
        if (natural > room && room > 0)
            sp = Math.max(LABEL_MIN_SP, Math.floor(LABEL_SP * room / natural * 4) / 4);
        this.labelSp = sp;
        if (sp !== LABEL_SP)
            setFont(label, font(sp, weight));
        // the status too, a little smaller to fit; what still does not fit ends in an ellipsis, never cut
        const secondaryNatural = secondary.text ? naturalWidth(secondary) : 0;
        if (secondaryNatural > room && room > 0) {
            const ssp = Math.max(SECONDARY_MIN_SP, Math.floor(SECONDARY_SP * room / secondaryNatural * 4) / 4);
            setFont(secondary, font(ssp, this._skin.text.secondaryWeight ?? 500));
        }
        secondary.ellipsize = Pango.EllipsizeMode.END;
        if (!wrap)
            label.ellipsize = Pango.EllipsizeMode.END;
        // right to left, the switch is mirrored: on, its coin at the tile's right end and the labels before it
        return this._rtl ? TEXT_OFF_X : TEXT_X;
    }

    // its box, @w x @h; after its labels are placed
    layout(w, h) {
        this._surface.place(0, 0, px(w), px(h));
        if (this._wide) {
            const cy = h / 2;
            // a look that keeps its decoration clear of the labels is told where they end
            let end = 0, ahead = null;
            if (this._skin.labelsClear) {
                // ... and where they would end with each second line it may show next: those pictures baked ahead
                const {label, secondary} = this._parts;
                const endOf = text => labelsEnd(label, secondary, text, this._ends);
                end = endOf(secondary.visible ? secondary.text : '');
                ahead = [...new Set(['', ...this._secondaries()].map(endOf))].filter(e => e !== end);
            }
            // the track without its coin, which is a surface of its own, at the start (on)
            this._w = w;
            const trackAt = e => [h / 2, COIN_CX, cy, 0, TEXT_X, e].map(px);
            this._surface.setParams(trackAt(end));
            if (ahead)
                this._surface.setParamsAhead(ahead.map(trackAt));
            const coinX = this._rtl ? w - COIN_CX : COIN_CX;
            this._coin.place(px(coinX - COIN_R), px(cy - COIN_R), px(2 * COIN_R), px(2 * COIN_R));
            this._coin.setParams([COIN_R, COIN_R, COIN_R].map(px));
            this._glyph = [px(COIN_R), px(COIN_R), px(COIN_ICON)];
            this._showState(this._state.value);
        } else {
            const s = Math.min(w, h);
            this._surface.setParams([w / 2, h / 2, TOGGLE_R * s].map(px));
            this._glyph = [px(w / 2), px(h / 2), px(TOGGLE_ICON * s)];
        }
        this._iconsWaiting = true;
        if (!this._state.running)
            this._applyIcons();
    }

    destroy() {
        this._state.stop();
        this._press.stop();
        this._unwatchPress();
        for (const emboss of this._embosses)
            emboss.destroy();
        this._surface.destroy();
        this._coin?.destroy();
        for (const text of [this._parts.label, this._parts.secondary]) {
            if (text) {
                text.translation_x = 0;
                text.opacity = 255;
            }
        }
        const content = this._parts.content;
        content.set_scale(1, 1);
        for (const a of [this._parts.icon, this._parts.target, this._parts.highlight])
            a?.show();
    }
}

// --- a slider (qs.js LevelSlider): its slab with the fill, its knob and its button

export class SliderSkin {
    // @parts: the slider's {track (its touch area), auto (the button), autoIcon}; @style: the slab's decoration (1 a
    // sun's, 2 a sound's); @rowH: the row's height
    constructor(slider, skin, parts, style, rowH) {
        this._slider = slider;
        this._skin = skin;
        this._parts = parts;
        this._g = skin.slider;
        this._rowH = rowH;
        this._track = new SkinSurface(PART.TRACK);
        this._knob = new SkinSurface(PART.KNOB);
        this._button = new SkinSurface(PART.BUTTON);
        for (const s of [this._track, this._knob, this._button]) {
            s.setSkin(skin);
            slider.insert_child_below(s, parts.track);
        }
        this._track.setStyle(style);
        // its fill (the on picture) up to the split at the knob, the slot's own (off) past it
        this._track.setMix(1);
        this._style = style;
        // the slab with each icon it can take, never shown, its pictures kept (setPinned) and baked ahead with the
        // rest: the icon changed as the knob is let go finds them (setTrackIcons)
        this._iconStandIns = new Map();
        this._trackAt = null;
        // a look with a scale under the slot: its ends' figures
        this._figures = this._g.scale ? ['0', '100'].map(t => {
            const text = new Clutter.Text({text: t, font_name: fontName(font(8, 500)),
                color: cogl(skin.text.secondary)});
            slider.insert_child_below(text, parts.track);
            return text;
        }) : [];
        this._span = null;
        this._shown = 0;
        this._glide = null;
        this._glideSpring = null;
        this._trackIcon = null;
        this._iconAt = null;
        this._pendingIcon = null;
        this._pair = new IconPair();
        this._buttonOn = null;
        this._iconsWaiting = false;
        this._auto = new Sprung(slider, STATE_SPRING, v => this._button.setMix(clamp(v)));
        this._auto.onDone = () => this._applyButtonIcons();
        this._autoPress = new Press(slider, v => showPress(this._button, this._button, v));
        this._unwatchAutoPress = watchPress(parts.auto, this._autoPress);
        this._knobPress = new Press(slider, v => showPress(this._knob, this._knob, v, KNOB_SINK));
        // the track's icon, held while the knob is taken, once it is let go
        this._knobPress.onDone = () => {
            if (this._knobPress.target === 0 && this._pendingIcon)
                this._setTrackIcon(this._pendingIcon);
        };
        parts.auto.style = null;
        parts.autoIcon.hide();
    }

    get skin() {
        return this._skin;
    }

    // the slot's ends, reference px of the track (@w wide): the levels 0 and 1
    slot(w) {
        return [this._g.slot[0], w - this._g.slot[1]];
    }

    // the track from @x0 to @x1, the button of @autoSize at the row's end @end
    setSpan(x0, x1, end, autoSize) {
        this._span = {x0, x1, end, autoSize};
        const g = this._g, th = g.height, w = x1 - x0, cy = this._rowH / 2;
        this._trackAt = [[px(x0), px(cy - th / 2), px(w), px(th)], [th / 2, ...this.slot(w), g.slot[2], g.icon[0]].map(px)];
        this._track.place(...this._trackAt[0]);
        this._track.setParams(this._trackAt[1]);
        this._iconAt = [px(g.icon[0]), px(th / 2), px(g.icon[1])];
        if (this._trackIcon)
            this._track.setGlyph(this._trackIcon, ...this._iconAt);
        this._placeStandIns();
        const s = autoSize * BUTTON;
        this._button.visible = autoSize > 0;
        this._button.place(px(end - (autoSize + s) / 2), px(cy - s / 2), px(s), px(s));
        this._button.setParams([s / 2, s / 2, s / 2].map(px));
        this._iconsWaiting = true;
        this._applyButtonIcons();
        const [a, b] = this.slot(w);
        if (this._figures.length) {
            this._figures[0].set_position(px(x0 + a - 6), px(cy + 22));
            this._figures[1].set_position(px(x0 + b - 40), px(cy + 22));
        }
        this._showValue(this._shown);
    }

    // the icons the slab can take (@names), each baked ahead
    setTrackIcons(names) {
        for (const [name, s] of this._iconStandIns) {
            if (!names.includes(name)) {
                s.destroy();
                this._iconStandIns.delete(name);
            }
        }
        for (const name of names) {
            if (this._iconStandIns.has(name))
                continue;
            const s = new SkinSurface(PART.TRACK);
            s.setSkin(this._skin);
            s.setStyle(this._style);
            s.setPinned(true);
            s.visible = false;
            this._slider.insert_child_below(s, this._track);
            this._iconStandIns.set(name, s);
        }
        this._placeStandIns();
    }

    _placeStandIns() {
        if (!this._trackAt || !this._iconAt)
            return;
        for (const [name, s] of this._iconStandIns) {
            s.place(...this._trackAt[0]);
            s.setParams(this._trackAt[1]);
            s.setGlyph(name, ...this._iconAt);
        }
    }

    // the slab's icon: one for the slider, changed only while the knob is not held (a drag never bakes it again)
    setTrackIcon(name) {
        if (this._knobPress.target > 0 || this._knobPress.running) {
            this._pendingIcon = name;
            return;
        }
        this._setTrackIcon(name);
    }

    _setTrackIcon(name) {
        this._pendingIcon = null;
        if (name === this._trackIcon)
            return;
        this._trackIcon = name;
        if (this._iconAt)
            this._track.setGlyph(name, ...this._iconAt);
    }

    // the level, 0..1; @glide: to it on a spring (the finger came down away from the knob), else at once. A level
    // that comes while it glides moves where it glides to.
    setValue(v, glide = false) {
        if (glide && animationsOn() && this._slider.mapped && Math.abs(v - this._shown) > GLIDE_FROM) {
            this._glide?.stop();
            const spring = this._glideSpring = new Spring({...GLIDE_SPRING, value: this._shown, target: v,
                threshold: 0.0005});
            this._glide = animateSpring(this._slider, spring, x => this._showValue(x), () => {
                this._glide = null;
                this._glideSpring = null;
            });
            return;
        }
        if (this._glideSpring) {
            this._glideSpring.target = v;
            return;
        }
        this._showValue(v);
    }

    // the knob at level @v, the fill to it: a move and a split, nothing baked
    _showValue(v) {
        this._shown = v;
        const span = this._span;
        if (!span)
            return;
        const cy = this._rowH / 2, [kw, kh] = this._g.knob;
        const [a, b] = this.slot(span.x1 - span.x0);
        const kx = a + clamp(v) * (b - a);
        this._knob.place(px(span.x0 + kx - kw / 2), px(cy - kh / 2), px(kw), px(kh));
        this._track.setSplit(px(kx));
    }

    // the finger on the knob (true) and off it
    setDragging(dragging) {
        this._knobPress.set(dragging);
    }

    // the button's state and its icon now
    setButton(on, icon) {
        if (this._pair.take(icon, on ? 1 : 0))
            this._iconsWaiting = true;
        if (this._buttonOn === null) {
            this._buttonOn = on;
            this._auto.now(on ? 1 : 0);
        } else if (on !== this._buttonOn) {
            this._buttonOn = on;
            this._auto.to(on ? 1 : 0);
        }
        if (!this._auto.running)
            this._applyButtonIcons();
    }

    _applyButtonIcons() {
        const span = this._span;
        if (!this._iconsWaiting || !span || !this._pair.icons[0])
            return;
        this._iconsWaiting = false;
        const s = span.autoSize * BUTTON;
        this._button.setGlyph(this._pair.icons[0], px(s / 2), px(s / 2), px(BUTTON_ICON * s), this._pair.icons[1]);
    }

    destroy() {
        this._glide?.stop();
        this._auto.stop();
        this._autoPress.stop();
        this._knobPress.stop();
        this._unwatchAutoPress();
        for (const a of [this._track, this._knob, this._button, ...this._figures, ...this._iconStandIns.values()])
            a.destroy();
        this._iconStandIns.clear();
        this._parts.autoIcon.show();
    }
}

// --- a round button (qs.js FooterButton, media.js ControlButton): its icon alone, raised (Space: on a gear's coin);
// one with two icons (play and pause) cross-fades between them

export class ButtonSkin {
    // @size: the button's (square, reference px); @icons: its icon, or its icons off and on
    constructor(button, skin, size, icons) {
        this._skin = skin;
        this._button = button;
        this._child = button.get_child();
        this._box = new St.Widget({width: px(size), height: px(size)});
        this._surface = new SkinSurface(PART.GLYPH);
        this._surface.setSkin(skin);
        this._box.add_child(this._surface);
        const {box, glyph} = skin.footer;
        const at = (size - box) / 2;
        this._surface.place(px(at), px(at), px(box), px(box));
        const [off, on = off] = [icons].flat().map(icon => GLYPHS[icon] ?? icon);
        this._surface.setGlyph(off, px(box / 2), px(box / 2), px(glyph), on);
        button.set_child(this._box);
        button.style = null;
        this._press = new Press(button, v => showPress(this._surface, this._surface, v));
        this._unwatchPress = watchPress(button, this._press);
        this._state = new Sprung(button, STATE_SPRING, v => this._surface.setMix(clamp(v)));
        this._on = null;
    }

    get skin() {
        return this._skin;
    }

    // on (the second icon) or off; @enabled: whether it can act (dimmed if not)
    set(on, enabled = true) {
        this._surface.opacity = enabled ? 255 : 97;
        if (this._on === null) {
            this._on = on;
            this._state.now(on ? 1 : 0);
        } else if (on !== this._on) {
            this._on = on;
            this._state.to(on ? 1 : 0);
        }
    }

    destroy() {
        this._press.stop();
        this._state.stop();
        this._unwatchPress();
        this._button.set_child(this._child);
        this._box.destroy();
    }
}

// --- a card under a group of elements (a phone's small tiles; turned sideways, its cards): the look's panel

export class PanelSkin {
    // in @parent, under its other children, or above @above
    constructor(parent, skin, above = null) {
        this._skin = skin;
        this._surface = new SkinSurface(PART.PANEL);
        this._surface.setSkin(skin);
        if (above)
            parent.insert_child_above(this._surface, above);
        else
            parent.insert_child_at_index(this._surface, 0);
        this._box = null;               // the size it was baked at
        this._settleId = 0;
    }

    get skin() {
        return this._skin;
    }

    // Its box (reference px of its parent), @radius its corners. A size that keeps changing is the one baked stretched
    // to it until it stops (SETTLE_MS), then baked anew; a move is only a move.
    place(x, y, w, h, radius = PANEL_RADIUS) {
        const s = this._surface;
        s.setParams([px(radius)]);
        const box = this._box;
        if (!box || !s.baked || box.w === w && box.h === h) {
            this._placeNow(x, y, w, h);
            return;
        }
        // stretched about its box's top left
        const m = s.margin;
        s.set_pivot_point(m / (px(box.w) + 2 * m), m / (px(box.h) + 2 * m));
        s.set_scale(w / box.w, h / box.h);
        s.set_position(px(x) - m, px(y) - m);
        if (this._settleId)
            GLib.source_remove(this._settleId);
        this._settleId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, SETTLE_MS, () => {
            this._settleId = 0;
            this._placeNow(x, y, w, h);
            return GLib.SOURCE_REMOVE;
        });
    }

    _placeNow(x, y, w, h) {
        if (this._settleId)
            GLib.source_remove(this._settleId);
        this._settleId = 0;
        this._box = {w, h};
        this._surface.set_scale(1, 1);
        this._surface.place(px(x), px(y), px(w), px(h));
    }

    // round a phone's small tiles: their box (reference px), as far in as they show (@alpha)
    placeAround(x0, y0, x1, y1, alpha) {
        const [padX, padY] = PANEL_PAD;
        this.place(x0 - padX, y0 - padY, x1 - x0 + 2 * padX, y1 - y0 + 2 * padY);
        this.show(alpha);
    }

    show(alpha) {
        this._surface.opacity = Math.round(255 * clamp(alpha));
        this._surface.visible = alpha > 0;
    }

    destroy() {
        if (this._settleId)
            GLib.source_remove(this._settleId);
        this._settleId = 0;
        this._surface.destroy();
    }
}

// --- a plate that grows and shrinks with what it is under (a notification's card, the notification panel): one
// picture, cut to its height as it changes (skin.js setSlices), never baked again for a new height

export class PlateSkin {
    // in @actor (a child of it, under its other children), as large as it is. @part: PART.CARD or PART.PANEL;
    // reference px: @bakeH the height its picture is baked at, @cap its ends kept whole, @centre its middle's band,
    // @blend its cross-fades; @radius its corners; @style the part's variant (skin.js setStyle)
    constructor(actor, skin, part, {bakeH, cap, centre = 0, blend = 0, radius, style = 0}) {
        this._actor = actor;
        this._skin = skin;
        this._surface = new SkinSurface(part);
        this._surface.setSkin(skin);
        this._surface.setStyle(style);
        this._surface.setSlices(px(bakeH), px(cap), px(centre), px(blend));
        this._surface.setParams([px(radius)]);
        actor.insert_child_at_index(this._surface, 0);
        this._surface.fill(actor);
        actor.connectObject('notify::width', () => this._fit(), 'notify::height', () => this._fit(), this);
        this._fit();
    }

    get skin() {
        return this._skin;
    }

    get surface() {
        return this._surface;
    }

    _fit() {
        const [w, h] = [this._actor.width, this._actor.height];
        if (w > 0 && h > 0)
            this._surface.place(0, 0, w, h);
    }

    destroy() {
        this._actor.disconnectObject(this);
        this._surface.destroy();
    }
}

// --- a pill with words on it (a tablet's active apps; the media card's Media output, sunk into it)

export class PillSkin {
    // in @parent under its other children, or under @below; @texts: its words, @icons its VectorIcons, in the look's
    // colours; @inset: its middle sunk; @button: whose press it shows
    constructor(parent, skin, {texts = [], icons = [], inset = false, button = null, below = null} = {}) {
        this._surface = new SkinSurface(PART.PILL);
        this._surface.setSkin(skin);
        if (below)
            parent.insert_child_below(this._surface, below);
        else
            parent.insert_child_at_index(this._surface, 0);
        this._inset = inset;
        this._texts = texts;
        this._icons = icons;
        this._skin = skin;
        this._embosses = texts.map(text => new Emboss(text, skin));
        this.style();
        this._button = button;
        this._press = button ? new Press(button, v => showPress(this._surface, this._surface, v, SINK / 2)) : null;
        this._unwatchPress = button ? watchPress(button, this._press) : null;
    }

    get skin() {
        return this._skin;
    }

    style() {
        const text = this._skin.text, c = text.pill ?? text.label;
        for (const t of this._texts)
            t.color = cogl(c);
        for (const icon of this._icons)
            icon.setColor(c);
    }

    // its box, reference px of its parent
    place(x, y, w, h) {
        this._surface.place(px(x), px(y), px(w), px(h));
        const inner = this._inset ? [h / 4, w - h / 4] : [0, 0];
        this._surface.setParams([h / 2, 0, 0, 0, ...inner].map(px));
    }

    show(shown) {
        this._surface.visible = shown;
    }

    destroy() {
        this._press?.stop();
        this._unwatchPress?.();
        for (const emboss of this._embosses)
            emboss.destroy();
        this._surface.destroy();
    }
}

// Every surface under @actors baked now, one at an idle moment each (the shade does it while it is shut, so its first
// frame neither compiles nor bakes); a function that stops it
export function prebake(actors) {
    const surfaces = [];
    const walk = a => {
        for (const child of a.get_children()) {
            if (child instanceof SkinSurface)
                surfaces.push(child);
            walk(child);
        }
    };
    for (const actor of actors)
        walk(actor);
    // how long it took, in the journal: the first pull after a look is chosen waits for what is left of it
    const start = GLib.get_monotonic_time();
    let baked = 0, work = 0;
    let id = GLib.idle_add(GLib.PRIORITY_LOW, () => {
        while (surfaces.length > 0) {
            const s = surfaces.shift();
            const t0 = GLib.get_monotonic_time();
            if (!s.gone && !s.bakedAhead && s.prebake()) {
                baked++;
                work += GLib.get_monotonic_time() - t0;
                return GLib.SOURCE_CONTINUE;
            }
        }
        id = 0;
        if (baked > 0) {
            console.log(`VibeOS shade look: ${baked} pictures baked ahead, ${Math.round(work / 1000)} ms of work ` +
                `in ${Math.round((GLib.get_monotonic_time() - start) / 1000)} ms`);
        }
        return GLib.SOURCE_REMOVE;
    });
    return () => {
        if (id)
            GLib.source_remove(id);
        id = 0;
    };
}
