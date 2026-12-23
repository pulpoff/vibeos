// The power menu (powermenu.js) in a sculpted look of the Top shade (Settings: VibeOS Business, VibeOS Space): its
// panel the look's plate (PART.CARD: Business's leather in rose gold, Space's gunmetal), its buttons the look's coins
// lit, each with its icon. The menu is built anew at each opening; its pictures are baked when the look is chosen,
// on stand-ins kept hidden in its layer (their pictures pinned: skin.js setPinned), so an opening finds them all and
// bakes nothing.
import St from 'gi://St';

import {Press, prebake, showPress, watchPress} from './qsskin.js';
import {PART, SkinSurface} from './skin.js';
import {px} from './units.js';

const COIN_R = 0.46;                    // a coin's radius, of its button
const COIN_GLYPH = 0.42;                // its icon, of its button

export class PowerMenuSkin {
    // in @layer (the menu's); reference px: @button a button's size, @panelW the panel's width and @panelH its tallest
    // (two rows of buttons: one row is that cut shorter), @radius its corners; @icons every button's icon
    constructor(layer, skin, {button, panelW, panelH, radius, icons}) {
        this._skin = skin;
        this._button = button;
        this._panelH = panelH;
        this._radius = skin.card.pill ?? radius;
        this._keep = new St.Widget({visible: false});
        layer.add_child(this._keep);
        const panel = this._panel(panelW, panelH);
        this._keep.add_child(panel);
        for (const icon of icons)
            this._keep.add_child(this._coin(icon));
        for (const s of this._keep.get_children())
            s.setPinned(true);
        this._unbake = prebake([this._keep]);
    }

    get skin() {
        return this._skin;
    }

    _panel(w, h) {
        const s = new SkinSurface(PART.CARD);
        s.setSkin(this._skin);
        const card = this._skin.card;
        s.setSlices(px(this._panelH), px(this._radius + card.cap - card.radius), 0, px(card.blend));
        s.setParams([px(this._radius)]);
        s.place(0, 0, px(w), px(h));
        return s;
    }

    _coin(icon) {
        const b = this._button;
        const s = new SkinSurface(PART.COIN);
        s.setSkin(this._skin);
        s.place(0, 0, px(b), px(b));
        s.setParams([b / 2, b / 2, COIN_R * b].map(px));
        s.setGlyph(icon, px(b / 2), px(b / 2), px(COIN_GLYPH * b));
        s.setMix(1);
        return s;
    }

    // the panel actor's plate, @w by @h reference px, under its buttons
    dressPanel(panel, w, h) {
        panel.style = null;
        panel.insert_child_at_index(this._panel(w, h), 0);
    }

    // a button's coin with @icon in its @box, under the rest of it, sinking a little as it is pressed
    dressButton(button, box, icon) {
        const coin = this._coin(icon);
        box.insert_child_at_index(coin, 0);
        const press = new Press(button, v => showPress(coin, coin, v, 0.03));
        const unwatch = watchPress(button, press);
        button.connect('destroy', () => {
            press.stop();
            unwatch();
        });
    }

    destroy() {
        this._unbake?.();
        this._keep.destroy();
    }
}
