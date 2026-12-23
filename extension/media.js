// The media card of a phone's quick settings turned sideways (qs.js): what plays now, as GNOME Shell's own message list
// finds it (MPRIS: org.mpris.MediaPlayer2.*), with its previous, play or pause and next buttons, and Media output,
// which opens the sound settings. With nothing to play it says so, its buttons off. A tap on the title brings the
// player up. The player shown is the first one playing, else the first that can play.
import Clutter from 'gi://Clutter';
import GObject from 'gi://GObject';
import Pango from 'gi://Pango';
import St from 'gi://St';

import {MprisSource} from 'resource:///org/gnome/shell/ui/mpris.js';

import {Canvas} from './icons.js';
import {_, pgettext} from './l10n.js';
import {Color, cogl, font, fontName, rgba, setSource, SurfaceEffect, themed} from './palette.js';
import {ButtonSkin, PillSkin} from './qsskin.js';
import {openSettings} from './settings.js';
import {px, SCALE, screenPixels} from './units.js';

// screen px
const PAD = 36;                         // in from the card's edges
const OUTPUT_H = 108;                   // Media output: a squircle of a tile's corners, a third of its height
const OUTPUT_PAD = 48;                  // ... its text this far in
const CONTROL = 144;                    // previous, play and next: their buttons, and the glyphs in them
const CONTROL_GAP = 96;
const MIN_GAP = 24;                     // the least between them, on a narrow card
const GLYPH = 72;
const TITLE_GAP = 12;                   // between the title and the artist under it
const DIM = 0.38;                       // a button that cannot act
// a sculpted look's glyphs for the controls (Font Awesome Free's: faicondata.js), off and on
const SKIN_GLYPHS = {previous: ['fa_backward_step'], play: ['fa_play', 'fa_pause'], pause: ['fa_play', 'fa_pause'],
    next: ['fa_forward_step']};

const TITLE_FONT = font(16, 650);
const ARTIST_FONT = font(14, 500);
const OUTPUT_FONT = font(14, 600);

// a control's glyph in a square of GLYPH, screen px: 'previous', 'play', 'pause' or 'next'
function traceGlyph(cr, glyph, x, y) {
    const s = GLYPH;
    const tri = (x0, x1) => {
        cr.moveTo(x + x0 * s, y + 0.2 * s);
        cr.lineTo(x + x1 * s, y + 0.5 * s);
        cr.lineTo(x + x0 * s, y + 0.8 * s);
        cr.closePath();
    };
    const bar = (x0, x1) => cr.rectangle(x + x0 * s, y + 0.2 * s, (x1 - x0) * s, 0.6 * s);
    switch (glyph) {
    case 'play':
        tri(0.27, 0.83);
        break;
    case 'pause':
        bar(0.24, 0.42);
        bar(0.58, 0.76);
        break;
    case 'next':
        tri(0.2, 0.66);
        bar(0.68, 0.8);
        break;
    case 'previous':
        tri(0.8, 0.34);
        bar(0.2, 0.32);
        break;
    }
}

const ControlButton = GObject.registerClass(
class ControlButton extends St.Button {
    constructor(glyph, name) {
        super({
            width: px(CONTROL), height: px(CONTROL), reactive: true, can_focus: true,
            button_mask: St.ButtonMask.PRIMARY, accessible_name: name,
        });
        this.glyph = glyph;
        this._canvas = new Canvas({width: px(CONTROL), height: px(CONTROL)});
        this._canvas.draw = cr => {
            screenPixels(cr);
            traceGlyph(cr, this.glyph, (CONTROL - GLYPH) / 2, (CONTROL - GLYPH) / 2);
            setSource(cr, Color.onSurface, this.reactive ? 1 : DIM);
            cr.fill();
        };
        this.set_child(this._canvas);
        themed(this, () => this._canvas.queue_repaint(), false);
        this._skinned = null;
        this.connect('notify::pressed', () => {
            this.style = this.pressed && !this._skinned
                ? `background-color: ${rgba(Color.onSurface, 0.15)}; border-radius: ${px(CONTROL / 2)}px;` : '';
        });
    }

    // a sculpted look of the Top shade (qsskin.js): its glyph raised, play and pause cross-fading; null: its own
    setSkin(skin) {
        if (skin === (this._skinned?.skin ?? null))
            return;
        this._skinned?.destroy();
        this._skinned = skin ? new ButtonSkin(this, skin, CONTROL, SKIN_GLYPHS[this.glyph]) : null;
        this._skinned?.set(this.glyph === 'pause', this.reactive);
    }

    set(glyph, name, enabled) {
        if (glyph !== this.glyph || enabled !== this.reactive) {
            this.glyph = glyph;
            this.reactive = enabled;
            this._canvas.queue_repaint();
        }
        this._skinned?.set(glyph === 'pause', enabled);
        this.accessible_name = name;
    }

    destroy() {
        this._skinned?.destroy();
        this._skinned = null;
        super.destroy();
    }
});

export const MediaCard = GObject.registerClass(
class MediaCard extends St.Widget {
    // @onAction: called after a button that leaves the shade (the player brought up, the sound settings)
    constructor(onAction) {
        super({reactive: true});
        this._onAction = onAction;
        this._w = this._h = 0;

        this._titleButton = new St.Button({reactive: true, can_focus: true, button_mask: St.ButtonMask.PRIMARY});
        const titleBox = new St.Widget();
        this._title = new Clutter.Text({font_name: fontName(TITLE_FONT), ellipsize: Pango.EllipsizeMode.END});
        this._artist = new Clutter.Text({font_name: fontName(ARTIST_FONT), ellipsize: Pango.EllipsizeMode.END});
        titleBox.add_child(this._title);
        titleBox.add_child(this._artist);
        this._titleButton.set_child(titleBox);
        this._titleButton.connect('clicked', () => {
            if (!this._player)
                return;
            this._player.raise();
            this._onAction?.();
        });
        this.add_child(this._titleButton);

        this._output = new St.Button({reactive: true, can_focus: true, button_mask: St.ButtonMask.PRIMARY,
            height: px(OUTPUT_H)});
        this._outputText = new Clutter.Text({font_name: fontName(OUTPUT_FONT), text: _('Media output'),
            x_align: Clutter.ActorAlign.CENTER, y_align: Clutter.ActorAlign.CENTER});
        const outputBox = new St.Widget({layout_manager: new Clutter.BinLayout()});
        outputBox.add_child(this._outputText);
        this._output.set_child(outputBox);
        this._output.accessible_name = this._outputText.text;
        this._output.connect('clicked', () => {
            this._onAction?.();
            openSettings('sound');
        });
        this.add_child(this._output);

        this._previous = new ControlButton('previous', _('Previous track'));
        this._play = new ControlButton('play', pgettext('media', 'Play'));
        this._next = new ControlButton('next', _('Next track'));
        this._previous.connect('clicked', () => this._player?.previous());
        this._play.connect('clicked', () => this._player?.playPause());
        this._next.connect('clicked', () => this._player?.next());
        for (const button of [this._previous, this._play, this._next])
            this.add_child(button);

        themed(this, () => this._style());

        this._skin = null;              // a sculpted look's (setSkin)
        this._outputSkin = null;
        this._player = null;
        this._players = new Set();
        this._source = new MprisSource();
        this._source.connectObject(
            'player-added', (_s, player) => this._watch(player),
            'player-removed', (_s, player) => this._unwatch(player),
            this);
        for (const player of this._source.players)
            this._watch(player);
        this.connect('destroy', () => {
            for (const player of this._players)
                player.disconnectObject(this);
            this._players.clear();
            this._source.disconnectObject(this);
            this._outputSkin?.destroy();
        });
        this._sync();
    }

    // a sculpted look of the Top shade (qsskin.js): Media output a pill sunk into its middle, the controls' glyphs
    // raised; the card's panel is the quick settings' (qs.js). null: the theme's colours.
    setSkin(skin) {
        if (skin === this._skin)
            return;
        this._skin = skin;
        this._outputSkin?.destroy();
        this._outputSkin = skin ? new PillSkin(this, skin, {texts: [this._outputText], inset: true,
            button: this._output, below: this._output}) : null;
        for (const button of [this._previous, this._play, this._next])
            button.setSkin(skin);
        this._style();
        this._layout();
    }

    get player() {
        return this._player;
    }

    _style() {
        if (this._skin) {
            this._title.color = cogl(this._skin.text.label);
            this._artist.color = cogl(this._skin.text.secondary);
            this._outputSkin.style();
            this._output.style = null;
            return;
        }
        this._title.color = cogl(Color.onSurface);
        this._artist.color = cogl(Color.onSurfaceVariant);
        this._outputText.color = cogl(Color.onSurface);
        this._output.style = `background-color: ${rgba(...SurfaceEffect[2])}; ` +
            `border-radius: ${px(OUTPUT_H / 3).toFixed(2)}px;`;
    }

    _watch(player) {
        if (this._players.has(player))
            return;
        this._players.add(player);
        player.connectObject('changed', () => this._sync(), this);
        this._sync();
    }

    _unwatch(player) {
        if (!this._players.delete(player))
            return;
        player.disconnectObject(this);
        this._sync();
    }

    _sync() {
        const players = [...this._players].filter(p => p.canPlay);
        const player = players.find(p => p.status === 'Playing') ?? players[0] ?? null;
        this._player = player;
        const playing = player?.status === 'Playing';
        this._title.text = player ? player.trackTitle || player.app?.get_name() || '' : _('Nothing playing');
        this._artist.text = player ? (player.trackArtists ?? []).join(', ') : '';
        this._titleButton.accessible_name = this._title.text;
        this._previous.set('previous', _('Previous track'), !!player?.canGoPrevious);
        this._play.set(playing ? 'pause' : 'play', playing ? pgettext('media', 'Pause') : pgettext('media', 'Play'),
            !!player);
        this._next.set('next', _('Next track'), !!player?.canGoNext);
        this._layout();
    }

    // the card's size, screen px
    setSizePx(w, h) {
        if (w === this._w && h === this._h)
            return;
        this._w = w;
        this._h = h;
        this.set_size(px(w), px(h));
        this._layout();
    }

    _layout() {
        const w = this._w, h = this._h;
        if (w <= 0)
            return;
        // Media output at the top right at the width of its words, the title and the artist beside it at the left
        const [, textW] = this._outputText.get_preferred_width(-1);
        const outputW = Math.min(textW * SCALE + 2 * OUTPUT_PAD, w / 2);
        this._output.set_position(px(w - PAD - outputW), px(PAD));
        this._output.width = px(outputW);
        this._outputSkin?.place(w - PAD - outputW, PAD, outputW, OUTPUT_H);
        const titleW = Math.max(w - 3 * PAD - outputW, 0);
        this._title.width = px(titleW);
        this._artist.width = px(titleW);
        const [, titleH] = this._title.get_preferred_height(-1);
        this._artist.visible = !!this._artist.text;
        this._artist.y = titleH + px(TITLE_GAP);
        const [, boxH] = this._titleButton.get_preferred_height(px(titleW));
        const titleY = px(PAD + OUTPUT_H / 2) - (this._artist.visible ? titleH / 2 : boxH / 2);
        this._titleButton.set_position(px(PAD), titleY);
        this._titleButton.width = px(titleW);
        // the controls centred in what is left under them; on a card too narrow for them at their size (an upright
        // phone's, half the screen's width) they shrink to fit, their gaps with them
        const cy = (PAD + OUTPUT_H + h) / 2;
        const fit = (w - 2 * PAD) / (3 * CONTROL + 2 * MIN_GAP);
        const k = Math.min(1, Math.max(fit, 0.5));
        const gap = Math.min(CONTROL_GAP * k, (w - 2 * PAD - 3 * CONTROL * k) / 2);
        const x0 = (w - 3 * CONTROL * k - 2 * gap) / 2;
        [this._previous, this._play, this._next].forEach((button, i) => {
            button.set_pivot_point(0.5, 0.5);
            button.set_scale(k, k);
            button.set_position(px(x0 + i * (CONTROL * k + gap) - CONTROL * (1 - k) / 2), px(cy - CONTROL / 2));
        });
    }
});
