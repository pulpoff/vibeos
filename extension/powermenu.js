// The power menu, as LineageOS 23.2 has it: a black dim over everything, and a panel holding two columns of round
// buttons, each with its icon and a label under it; a short last row is packed in the middle. It comes in over 220 ms
// on the standard curve, sliding 60 px in from the power key's side as it fades in with the dim, and goes in 150 ms
// (standard-accelerate), 30 px the other way. A pressed button shrinks to 0.97 in 50 ms and comes back in 250. A tap
// outside the panel closes it.
//
// The items are the reference's that this phone can back: Lockdown, shown only with a PIN or a pattern
// set (the lock screen at once, its notifications kept off it until the next unlock), Power off and Restart
// (logind's: gnome-session 51 has only its dialog's Shutdown and Reboot, no RequestShutdown/RequestReboot any more).
// Emergency is left out: nothing here can place an emergency call. Between them, this device's own: Android, a restart
// into the LineageOS it dual-boots with, the way its device package writes in /etc/vibeos/android (a plain restart
// comes back here):
//   reboot=<mode>   logind's restart with this reboot parameter, the kernel's reboot mode ("android" on the Galaxy
//                   S10e; "recovery" on the S20 FE, whose recovery partition holds LineageOS's boot image)
//   helper=<path>   a program run through pkexec instead, for a device that also has to set the bootloader message
//                   in misc (the Tab S5e, the POCO X3); its polkit action lets the active session run it
// A device without the file (no Android beside VibeOS) has no Android item.
//
// Power off, Restart and Android end the session: the menu goes at once, under the end cover (endcover.js), black with
// the boot splash's logo over everything and taking every touch and key, and the system is asked once it is on the
// panel. The cover stays until the shell goes; when the system says no, it goes and the shell is usable again.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Shell from 'gi://Shell';
import St from 'gi://St';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';

import {EndCover} from './endcover.js';
import {VectorIcon} from './icons.js';
import {_} from './l10n.js';
import {animate, bezier, LINEAR} from './motion.js';
import {Color, cogl, rgba, themed} from './palette.js';
import {PowerMenuSkin} from './powermenuskin.js';
import {skinOf} from './qsskin.js';
import {shadeLook, watchShadeLook} from './shellthemes.js';
import {AndroidText} from './text.js';
import {HEIGHT, px, WIDTH} from './units.js';

Gio._promisify(Gio.DBusConnection.prototype, 'call');
Gio._promisify(Gio.Subprocess.prototype, 'wait_async');

// screen px
const PAD = 72;                 // around the grid and between its cells
const BUTTON = 288;
const ICON = 60;
const LABEL_GAP = 24;           // between a button and its label
const CORNER = 84;              // the panel's corners
const COLUMNS = 2;
const LABEL_SP = 14;
const LABEL_WGHT = 700;
// a label's widest: its button and half the space to the next, so labels side by side keep half a PAD between them.
// Android's are one line a cell wide that scrolls (a marquee); a label wider than this is drawn smaller to fit
// instead, down to LABEL_MIN_SCALE of its size, as Android's autoSize shrinks text
const LABEL_MAX = BUTTON + PAD / 2;
const LABEL_MIN_SCALE = 0.8;
const DIM = 0.6;                // the black dim behind the panel
const ENTER_MS = 220;           // the standard duration of a window coming in
const EXIT_MS = 150;            // and the short one, going
const ENTER_DX = 60;            // a popup's rise, turned to run along x: the power key is on the right
const EXIT_DX = -30;            // and its fall, going
const STANDARD = bezier(0.2, 0, 0, 1);
const STANDARD_ACCELERATE = bezier(0.3, 0, 1, 1);
const PRESSED_SCALE = 0.97;
const PRESS_MS = 50;
const RELEASE_MS = 250;

// a button's label: at LABEL_SP, or smaller where that is wider than LABEL_MAX; in @colour (a sculpted look's)
function itemLabel(text, colour = Color.onSurface) {
    const full = new AndroidText(text, LABEL_SP, LABEL_WGHT, {colour});
    if (full.textWidth <= LABEL_MAX)
        return full;
    const scale = Math.max(LABEL_MIN_SCALE, LABEL_MAX / full.textWidth);
    full.destroy();
    return new AndroidText(text, LABEL_SP * scale, LABEL_WGHT, {colour, opsz: LABEL_SP});
}

// every item's icon (_build), for a sculpted look's coins baked ahead
const ICONS = ['ic_lock_lockdown_round', 'ic_lock_power_off_round', 'ic_android', 'ic_restart_round'];

function shapeStyle(color, radius) {
    return `background-color: ${rgba(color)}; border-radius: ${px(radius).toFixed(2)}px;`;
}

function login1(method, params) {
    return Gio.DBus.system.call('org.freedesktop.login1', '/org/freedesktop/login1',
        'org.freedesktop.login1.Manager', method, params, null, Gio.DBusCallFlags.NONE, -1, null);
}

// PowerOff or Reboot, a reboot with the kernel's reboot mode `mode` ('' for the default: this system again); the
// shell's session may (polkit says yes without asking). Throws when logind says no
async function logind(method, mode = '') {
    try {
        if (method === 'Reboot')
            await login1('SetRebootParameter', new GLib.Variant('(s)', [mode]));
        await login1(method, new GLib.Variant('(b)', [false]));
    } catch (e) {
        throw new Error(`${method}: ${e.message}`);
    }
}

// The helper run through pkexec; throws when it (or pkexec: the action not allowed, the helper missing) says no by its
// exit status. One that a signal ended is the shutdown it asked for taking the session down: not a no.
async function runHelper(helper) {
    const proc = Gio.Subprocess.new(['pkexec', helper], Gio.SubprocessFlags.NONE);
    await proc.wait_async(null);
    if (proc.get_if_exited() && proc.get_exit_status() !== 0)
        throw new Error(`${helper}: exit status ${proc.get_exit_status()}`);
}

const ANDROID_CONF = '/etc/vibeos/android';

// the Android item's action, or null without one
function androidRestart() {
    let conf;
    try {
        const [, bytes] = GLib.file_get_contents(ANDROID_CONF);
        conf = new TextDecoder().decode(bytes);
    } catch {
        return null;
    }
    const keys = {};
    for (const line of conf.split('\n')) {
        const m = line.match(/^\s*(reboot|helper)\s*=\s*(\S+)\s*$/);
        if (m)
            keys[m[1]] = m[2];
    }
    if (keys.helper)
        return () => runHelper(keys.helper);
    return keys.reboot ? () => logind('Reboot', keys.reboot) : null;
}

export class PowerMenu {
    // secure(): a PIN or pattern is set; lockdown(): lock now
    constructor({secure, lockdown}) {
        this._secure = secure;
        this._lockdown = lockdown;
        this._closing = false;
        this._grab = null;
        this._anim = null;
        this._cover = new EndCover();

        this.layer = new St.Widget({visible: false});
        // the dim, which a tap closes the menu on
        this._scrim = new St.Button({button_mask: St.ButtonMask.PRIMARY});
        this._scrim.connect('clicked', () => this.close());
        this.layer.add_child(this._scrim);
        this._panel = new St.Widget({reactive: true});
        themed(this._panel, () => (this._panel.style = this._skin ? null
            : shapeStyle(Color.surfaceContainerLow, CORNER)));
        this.layer.add_child(this._panel);

        // the Top shade's sculpted look (Settings: VibeOS Business, VibeOS Space): its pictures baked as it is
        // chosen, taken while the menu is shut
        this._skin = null;
        this._skinPending = false;
        this._unwatchSkin = watchShadeLook(() => this._syncSkin());
        this._syncSkin();
    }

    _syncSkin() {
        if (this.layer.visible) {
            this._skinPending = true;
            return;
        }
        this._skinPending = false;
        const skin = skinOf(shadeLook());
        if (skin === (this._skin?.skin ?? null))
            return;
        this._skin?.destroy();
        this._skin = null;
        if (skin) {
            // the panel at its tallest: two rows of buttons, their labels one line
            const sample = itemLabel(_('Power off'));
            const cellH = BUTTON + LABEL_GAP + sample.textHeight;
            sample.destroy();
            this._skin = new PowerMenuSkin(this.layer, skin, {button: BUTTON, panelW: PAD + COLUMNS * (BUTTON + PAD),
                panelH: PAD + 2 * (cellH + PAD), radius: CORNER, icons: ICONS});
        }
        this._panel.style = this._skin ? null : shapeStyle(Color.surfaceContainerLow, CORNER);
    }

    get showing() {
        return this.layer.visible && !this._closing;
    }

    open() {
        if (this.layer.visible || this._cover.showing)
            return;
        this._build();
        this.layer.show();
        this._grab = Main.pushModal(this.layer, {actionMode: Shell.ActionMode.SYSTEM_MODAL});
        this._animate(true);
    }

    // then: what the pressed item does, once the menu is gone
    close(then = null) {
        if (!this.layer.visible || this._closing)
            return;
        this._closing = true;
        this._animate(false, () => this._hide(then));
    }

    closeNow() {
        if (!this.layer.visible)
            return;
        this._anim?.stop();
        this._hide(null);
    }

    _hide(then) {
        this._anim = null;
        this._closing = false;
        this.layer.hide();
        if (this._grab)
            Main.popModal(this._grab);
        this._grab = null;
        this._panel.destroy_all_children();
        if (this._skinPending)
            this._syncSkin();
        then?.();
    }

    _animate(enter, onDone = null) {
        this._anim?.stop();
        this._anim = animate(this.layer, {
            from: 0, to: 1,
            duration: enter ? ENTER_MS : EXIT_MS,
            interpolator: enter ? STANDARD : STANDARD_ACCELERATE,
            onUpdate: p => {
                const alpha = enter ? p : 1 - p;
                this._panel.opacity = Math.round(alpha * 255);
                this._panel.translation_x = px(enter ? ENTER_DX * (1 - p) : EXIT_DX * p);
                this.layer.background_color = cogl(Color.black, DIM * alpha);
            },
            onDone,
        });
    }

    // the session ends: the menu gone and the cover up in the same frame, then the system asked (@ask)
    _end(ask) {
        this.closeNow();
        this._cover.end(ask);
    }

    _build() {
        const items = [];
        if (this._secure())
            items.push([_('Lockdown'), 'ic_lock_lockdown_round', () => this._lockdown()]);
        items.push([_('Power off'), 'ic_lock_power_off_round', () => logind('PowerOff'), true]);
        const android = androidRestart();
        if (android)
            items.push(['Android', 'ic_android', android, true]);
        items.push([_('Restart'), 'ic_restart_round', () => logind('Reboot'), true]);

        const skin = this._skin;
        const labels = items.map(([label]) => itemLabel(label, skin ? skin.skin.text.label : Color.onSurface));
        const cellH = BUTTON + LABEL_GAP + Math.max(...labels.map(l => l.textHeight));
        const columns = Math.min(items.length, COLUMNS);
        const rows = Math.ceil(items.length / COLUMNS);
        const w = PAD + columns * (BUTTON + PAD);
        const h = PAD + rows * (cellH + PAD);
        // over the whole screen as it is turned now, the panel in its middle
        const monitor = Main.layoutManager.primaryMonitor;
        this.layer.set_position(monitor.x, monitor.y);
        this.layer.set_size(monitor.width, monitor.height);
        this._scrim.set_size(monitor.width, monitor.height);
        this._panel.set_position(px(Math.round((WIDTH - w) / 2)), px(Math.round((HEIGHT - h) / 2)));
        this._panel.set_size(px(w), px(h));
        skin?.dressPanel(this._panel, w, h);
        items.forEach(([label, icon, action, ends], i) => {
            const row = Math.floor(i / COLUMNS);
            const inRow = Math.min(COLUMNS, items.length - row * COLUMNS);
            const rowX = (w - inRow * BUTTON - (inRow - 1) * PAD) / 2;
            const x = rowX + (i % COLUMNS) * (BUTTON + PAD);
            this._panel.add_child(this._item(label, labels[i], icon, action, ends ?? false, x,
                PAD + row * (cellH + PAD), cellH));
        });
    }

    // @ends: the item ends the session (Power off, Restart, Android), under the cover
    _item(label, text, icon, action, ends, x, y, height) {
        const button = new St.Button({
            x: px(x), y: px(y), width: px(BUTTON), height: px(height),
            can_focus: true,
            button_mask: St.ButtonMask.PRIMARY,
            accessible_name: label,
        });
        button.set_pivot_point(0.5, 0.5);
        const box = new St.Widget({width: px(BUTTON), height: px(height)});
        if (this._skin) {
            // a sculpted look's coin, its icon on it
            this._skin.dressButton(button, box, icon);
        } else {
            const circle = new St.Widget({width: px(BUTTON), height: px(BUTTON)});
            themed(circle, () => (circle.style = shapeStyle(Color.surfaceContainerHighest, BUTTON / 2)));
            box.add_child(circle);
            const glyph = new VectorIcon(icon, px(ICON), Color.onSurface);
            glyph.set_position(px((BUTTON - ICON) / 2), px((BUTTON - ICON) / 2));
            box.add_child(glyph);
        }
        text.set_position(px(BUTTON / 2 - text.textWidth / 2 - text.inset), px(BUTTON + LABEL_GAP - text.inset));
        box.add_child(text);
        button.set_child(box);

        let scale = null;
        button.connect('notify::pressed', () => {
            scale?.stop();
            scale = animate(button, {
                from: button.scale_x, to: button.pressed ? PRESSED_SCALE : 1,
                duration: button.pressed ? PRESS_MS : RELEASE_MS,
                interpolator: LINEAR,
                onUpdate: s => button.set_scale(s, s),
            });
        });
        button.connect('clicked', () => {
            if (ends)
                this._end(action);
            else
                this.close(action);
        });
        return button;
    }

    destroy() {
        this._unwatchSkin();
        this._skin?.destroy();
        this.closeNow();
        this._cover.destroy();
        this.layer.destroy();
    }
}
