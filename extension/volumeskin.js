// The volume dialog (volume.js) in a sculpted look of the Top shade (Settings: VibeOS Business, VibeOS Space): its pill
// the look's plate (PART.CARD, cut to its height as the ringer's drawer opens and closes: skin.js setSlices), the
// slider the quick settings' slab turned upright (its groove, its fill to the knob, the knob), the stream's icon over
// its foot, the ringer's buttons the look's coins (the chosen one on), the settings button the look's glyph. All of it
// baked when the look is chosen, while the dialog is hidden (volume.js _syncSkin: prebake); a key's step, a drag and
// the drawer only move and cross-fade what is baked.
import {VectorIcon} from './icons.js';
import {clamp} from './motion.js';
import {ButtonSkin, KNOB_SINK, Press, showPress, watchPress} from './qsskin.js';
import {PART, SkinSurface} from './skin.js';
import {px} from './units.js';

const TURN = 3;                         // the slab and its knob, baked lying, shown a quarter turn anticlockwise: start
                                        // at the bottom
const SLAB_STYLE = 2;                   // the slab's decoration: a sound's (Space)
const COIN_GLYPH = 0.92;                // a ringer coin's icon, of its radius
const SETTINGS_ICON = 'ic_qs_footer_settings';

export class VolumeSkin {
    // @g: the dialog's geometry, reference px (volume.js SKIN_GEOMETRY)
    constructor(dialog, skin, g) {
        this._dialog = dialog;
        this._skin = skin;
        this._g = g;
        this._s = skin.slider;
        const add = (part, below = null) => {
            const s = new SkinSurface(part);
            s.setSkin(skin);
            if (below)
                dialog.insert_child_below(s, below);
            else
                dialog.insert_child_at_index(s, 0);
            return s;
        };

        // the pill: one picture, as tall as it is with the drawer shut
        this._plate = add(PART.CARD);
        const card = skin.card;
        // its ends round (Business), or cut as the look's cards are (Space: card.pill)
        const radius = card.pill ?? g.pillRadius;
        this._plate.setSlices(px(g.pillBottom - g.ringerClosed), px(radius + card.cap - card.radius), 0,
            px(card.blend));
        this._plate.setParams([px(radius)]);

        // the slab, its centre the slider's, baked lying along x
        const L = g.sliderH, T = this._s.height;
        this._L = L;
        this._track = add(PART.TRACK, dialog._slider);
        this._track.setStyle(SLAB_STYLE);
        this._track.setTurn(TURN);
        // its fill (the on picture) up to the split at the knob
        this._track.setMix(1);
        const cx = g.sliderX + g.sliderW / 2, cy = g.sliderTop + g.sliderH / 2;
        this._cx = cx;
        this._cy = cy;
        this._track.place(px(cx - L / 2), px(cy - T / 2), px(L), px(T));
        this._track.setParams([T / 2, ...this.slot, this._s.slot[2], this._s.icon[0]].map(px));
        this._knob = add(PART.KNOB, dialog._slider);
        this._knob.setTurn(TURN);
        this._knobPress = new Press(dialog, v => showPress(this._knob, this._knob, v, KNOB_SINK));

        // the stream's icon at the slab's foot, upright, not baked: one of the two shown as it is muted or not
        const size = this._s.icon[1];
        this._icons = Object.fromEntries(['ic_volume_media', 'ic_volume_media_mute'].map(name => {
            const icon = new VectorIcon(name, px(size), skin.glyph);
            dialog.insert_child_above(icon, this._knob);
            icon.set_position(px(cx - size / 2), px(cy + L / 2 - this._s.icon[0] - size / 2));
            return [name, icon];
        }));
        this.setStreamIcon('ic_volume_media');

        // the ringer's coins in its buttons' boxes, the buttons' own circles hidden
        this._coins = dialog._ringerButtons.map((b, i) => {
            const coin = new SkinSurface(PART.COIN);
            coin.setSkin(skin);
            const box = b.button.get_child();
            box.insert_child_at_index(coin, 0);
            const slot = g.ringerSlot, r = g.ringerButton / 2;
            coin.place(0, 0, px(slot), px(slot));
            coin.setParams([slot / 2, slot / 2, r].map(px));
            coin.setGlyph(g.ringerIcons[i], px(slot / 2), px(slot / 2), px(COIN_GLYPH * r));
            b.circle.visible = false;
            const press = new Press(b.button, v => showPress(coin, coin, v));
            const unwatch = watchPress(b.button, press);
            return {b, coin, press, unwatch};
        });

        this._settings = new ButtonSkin(dialog._settings, skin, g.button, SETTINGS_ICON);
    }

    get skin() {
        return this._skin;
    }

    // the slot's ends along the slab, reference px from its foot: the levels 0 and 1
    // (at 0 the knob clear of the stream's icon under it)
    get slot() {
        const [at, size] = this._s.icon;
        return [Math.max(this._s.slot[0], at + size / 2 + this._s.knob[0] / 2 + 6), this._L - this._s.slot[1]];
    }

    // the level under the finger at @y, reference px down the slider from its top, unclamped
    fractionAt(y) {
        const [a, b] = this.slot;
        return (this._L - a - y) / (b - a);
    }

    // the pill from @top down (the ringer's drawer opening moves it), reference px
    placePill(top) {
        const g = this._g;
        this._plate.place(px(g.pillX), px(top), px(g.pillW), px(g.pillBottom - top));
    }

    // the level shown, 0..1: the knob there, the fill to it; a move and a split, nothing baked
    setValue(v) {
        const [a, b] = this.slot, [kw, kh] = this._s.knob;
        const k = a + clamp(v) * (b - a);
        this._track.setSplit(px(k));
        const y = this._cy + this._L / 2 - k;
        this._knob.place(px(this._cx - kw / 2), px(y - kh / 2), px(kw), px(kh));
    }

    setStreamIcon(name) {
        for (const [n, icon] of Object.entries(this._icons))
            icon.visible = n === name;
    }

    // the finger on the slider (true) and off it
    setDragging(dragging) {
        this._knobPress.set(dragging);
    }

    // a ringer button's choice, 0..1 as it changes (volume.js _styleRingerButton)
    setRinger(b, c) {
        this._coins.find(x => x.b === b)?.coin.setMix(clamp(c));
    }

    destroy() {
        this._knobPress.stop();
        for (const {b, coin, press, unwatch} of this._coins) {
            press.stop();
            unwatch();
            coin.destroy();
            b.circle.visible = true;
        }
        this._settings.destroy();
        for (const a of [this._plate, this._track, this._knob, ...Object.values(this._icons)])
            a.destroy();
    }
}
