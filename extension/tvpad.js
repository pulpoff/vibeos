// A game controller on a TV (owner, 12-15: "lets allow gamepad use as cursor to select apps", "and show recents and use
// back button etc"). While a display plugged into the phone shows a screen of its own (screens.js externalMonitor: not
// mirrored, not held off), the controller works that screen as a mouse and a TV remote do:
//
//   left stick     the pointer, on the TV only (it comes to the TV's middle when it was elsewhere)
//   A              a click (held: a drag)
//   B              back: Escape to the TV's window in front (the TV launcher closes its drawer or search)
//   right stick    scrolls
//   D-pad          the arrows, for the TV launcher's own focus
//   Home           the TV's home: its apps minimized, the launcher in front
//   Y, Start       recents on the TV: its apps, the newest first; the stick or D-pad picks, A opens, X closes the
//                  app, B or Y again goes back
//   Select (Share) the shade on the TV (shade.js openOnTv, owner 12-15: "i dont see the shade at all on tv"): A works
//                  its tiles, B or Select again closes it
//
// A game in front reads the controller itself (dock.js's rule: fullscreen, or a desktop file that calls it a game),
// and then only Home is the shell's. The docked desktop (dock.js) has its own controller handling; this is the
// phone's session with a TV joined. With no TV, the controller is the apps' alone.
import Clutter from 'gi://Clutter';
import GLib from 'gi://GLib';
import Meta from 'gi://Meta';
import Shell from 'gi://Shell';
import St from 'gi://St';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';

import {overWindows} from './scanout.js';
import {externalMonitor} from './screens.js';

// linux/input-event-codes.h, as libmanette reports a mapped controller's buttons and axes
const BTN_SOUTH = 0x130;
const BTN_EAST = 0x131;
const BTN_NORTH = 0x133;
const BTN_WEST = 0x134;
const BTN_SELECT = 0x13a;
const BTN_START = 0x13b;
const BTN_MODE = 0x13c;
const BTN_DPAD_UP = 0x220;
const BTN_DPAD_DOWN = 0x221;
const BTN_DPAD_LEFT = 0x222;
const BTN_DPAD_RIGHT = 0x223;
const ABS_X = 0x00;
const ABS_Y = 0x01;
const ABS_RX = 0x03;
const ABS_RY = 0x04;
const ABS_HAT0X = 0x10;
const ABS_HAT0Y = 0x11;

const TICK_MS = 16;
// a stick under DEAD is at rest (worn sticks drift); past it the pointer speeds up as the square of the push
const DEAD = 0.15;
const POINTER_MAX = 1500;       // px a second, the stick pushed all the way (stage px: the TV's scale is 1 or 2)
// the right stick: one wheel step every SCROLL_SLOW ms just past rest, every SCROLL_FAST ms pushed all the way
const SCROLL_SLOW = 260;
const SCROLL_FAST = 45;
// a direction held repeats, as a held arrow key does
const REPEAT_DELAY_MS = 400;
const REPEAT_MS = 110;
// the stick as a direction in recents: pushed past PRESS, let go under RELEASE
const PRESS = 0.6;
const RELEASE = 0.35;

const RECENTS_ICON = 128;

const now = () => GLib.get_monotonic_time();

// a task on the TV: an app's own window there (no dialog, no launcher), visible or minimized
function isTvTask(win, tv) {
    return win.get_monitor() === tv && win.get_window_type() === Meta.WindowType.NORMAL && !win.skip_taskbar &&
        !win.get_transient_for();
}

// the TV's tasks, the most recently used first
function tvTasks(tv) {
    return global.display.get_tab_list(Meta.TabList.NORMAL, null).filter(w => isTvTask(w, tv));
}

// the window in front on the TV: its topmost one shown, the launcher (its desktop) when nothing is over it
function tvFront(tv) {
    const workspace = global.workspace_manager.get_active_workspace();
    const stack = global.display.sort_windows_by_stacking(workspace.list_windows());
    for (let i = stack.length - 1; i >= 0; i--) {
        const w = stack[i];
        if (!w.minimized && !w.is_hidden() && w.get_monitor() === tv &&
            [Meta.WindowType.NORMAL, Meta.WindowType.DIALOG, Meta.WindowType.MODAL_DIALOG,
                Meta.WindowType.DESKTOP].includes(w.get_window_type()))
            return w;
    }
    return null;
}

export class TvPad {
    constructor(shade) {
        this._shade = shade;
        this._devices = new Set();
        this._held = new Map();         // arrow keyval -> its repeat's source id
        this._left = {x: 0, y: 0};
        this._right = {x: 0, y: 0};
        this._dir = {x: 0, y: 0};       // the left stick as a direction, in recents
        this._tick = 0;
        this._last = 0;
        this._scrollDue = 0;
        this._buttonDown = false;
        this._recents = null;
        const seat = global.stage.context.get_backend().get_default_seat();
        // the virtual mouse is made only while a controller works a TV (_mouse): mutter counts every pointer device,
        // a virtual one too, and with one there it leaves touch mode (meta-seat-impl.c update_touch_mode), which on
        // a phone stops its panel turning (panel-orientation-managed off) and puts the × in every app's title bar
        // (closebutton.js). Made at start, it did both on the S10e with no TV and no controller (2026-12-17)
        this._pointer = null;
        this._keyboard = seat.create_virtual_device(Clutter.InputDeviceType.KEYBOARD_DEVICE);
        // the TV unplugged with the controller left alone: the virtual mouse goes as well (_releaseAll)
        Main.layoutManager.connectObject('monitors-changed', () => {
            if (this._pointer && this._tv < 0)
                this._releaseAll();
        }, this);
        import('gi://Manette?version=0.2').then(({default: Manette}) => {
            if (this._destroyed)
                return;
            this._monitor = new Manette.Monitor();
            this._monitor.connectObject('device-connected', (monitor, device) => this._add(device), this);
            const iter = this._monitor.iterate();
            for (let [ok, device] = iter.next(); ok; [ok, device] = iter.next())
                this._add(device);
        }).catch(e => log(`vibeos: no game controller on the TV: ${e.message}`));
    }

    _add(device) {
        if (this._devices.has(device))
            return;
        this._devices.add(device);
        console.log(`vibeos: tv pad: ${device.get_name()}`);
        device.connectObject(
            'button-press-event', (d, event) => this._button(event, true),
            'button-release-event', (d, event) => this._button(event, false),
            'absolute-axis-event', (d, event) => this._axis(event),
            'hat-axis-event', (d, event) => this._hat(event),
            'disconnected', () => {
                device.disconnectObject(this);
                this._devices.delete(device);
                this._releaseAll();
            }, this);
    }

    // the TV's monitor index, or -1: no TV showing a screen of its own
    get _tv() {
        return externalMonitor()?.index ?? -1;
    }

    // a game in front takes the controller itself (dock.js's rule)
    get _shellsTurn() {
        if (this._recents || this._shadeOnTv)
            return true;
        const win = global.display.focus_window;
        if (!win)
            return true;
        if (win.is_fullscreen())
            return false;
        const categories = Shell.WindowTracker.get_default().get_window_app(win)?.get_app_info()?.get_categories();
        return !categories?.split(';').includes('Game');
    }

    // the shade is open on the TV
    get _shadeOnTv() {
        return (this._shade?.tv ?? null) !== null;
    }

    _button(event, pressed) {
        const [ok, button] = event.get_button();
        if (!ok)
            return;
        const tv = this._tv;
        if (tv < 0) {
            this._releaseAll();
            return;
        }
        if (button === BTN_MODE) {
            if (pressed) {
                this._shade?.close();
                this._home(tv);
            }
            return;
        }
        if (!this._shellsTurn) {
            this._releaseAll();
            return;
        }
        if (this._recents) {
            if (pressed)
                this._recentsButton(button);
            return;
        }
        // the shade on the TV: modal while open, the pointer works it; B or Select closes it
        if (this._shadeOnTv) {
            if (button === BTN_SOUTH)
                this._click(tv, pressed);
            else if (pressed && (button === BTN_EAST || button === BTN_SELECT))
                this._shade.close();
            return;
        }
        switch (button) {
        case BTN_SELECT:
            if (pressed) {
                this._releaseAll();
                this._shade?.openOnTv(tv);
            }
            break;
        case BTN_SOUTH:
            this._click(tv, pressed);
            break;
        case BTN_EAST:
            if (pressed)
                this._back(tv);
            break;
        case BTN_NORTH:
        case BTN_START:
            if (pressed)
                this._openRecents(tv);
            break;
        case BTN_DPAD_UP:
            this._arrow(tv, Clutter.KEY_Up, pressed);
            break;
        case BTN_DPAD_DOWN:
            this._arrow(tv, Clutter.KEY_Down, pressed);
            break;
        case BTN_DPAD_LEFT:
            this._arrow(tv, Clutter.KEY_Left, pressed);
            break;
        case BTN_DPAD_RIGHT:
            this._arrow(tv, Clutter.KEY_Right, pressed);
            break;
        }
    }

    _axis(event) {
        const [ok, axis, value] = event.get_absolute();
        if (!ok)
            return;
        if (this._tv < 0 || !this._shellsTurn) {
            this._releaseAll();
            return;
        }
        switch (axis) {
        case ABS_X:
            this._left.x = value;
            break;
        case ABS_Y:
            this._left.y = value;
            break;
        case ABS_RX:
            this._right.x = value;
            break;
        case ABS_RY:
            this._right.y = value;
            break;
        default:
            return;
        }
        if (this._recents) {
            this._recentsStick();
            return;
        }
        this._run();
    }

    // a D-pad libmanette has no mapping for comes as a hat
    _hat(event) {
        const [ok, axis, value] = event.get_hat();
        if (!ok || (axis !== ABS_HAT0X && axis !== ABS_HAT0Y))
            return;
        const tv = this._tv;
        if (tv < 0 || !this._shellsTurn) {
            this._releaseAll();
            return;
        }
        if (this._shadeOnTv)
            return;
        if (this._recents) {
            if (axis === ABS_HAT0X && value)
                this._recents.step(value < 0 ? -1 : 1);
            return;
        }
        const [negative, positive] = axis === ABS_HAT0X ? [Clutter.KEY_Left, Clutter.KEY_Right]
            : [Clutter.KEY_Up, Clutter.KEY_Down];
        this._arrow(tv, negative, value < 0);
        this._arrow(tv, positive, value > 0);
    }

    // the sticks' motion runs on a tick while either is pushed: libmanette says only when a value changes
    _run() {
        const moving = Math.hypot(this._left.x, this._left.y) > DEAD || Math.abs(this._right.y) > DEAD ||
            Math.abs(this._right.x) > DEAD;
        if (!moving || this._tick)
            return;
        this._last = now();
        this._scrollDue = 0;
        this._tick = GLib.timeout_add(GLib.PRIORITY_HIGH, TICK_MS, () => this._step());
    }

    _step() {
        const tv = this._tv;
        const t = now();
        const dt = (t - this._last) / 1e6;
        this._last = t;
        const leftOn = Math.hypot(this._left.x, this._left.y) > DEAD;
        const rightOn = Math.abs(this._right.y) > DEAD || Math.abs(this._right.x) > DEAD;
        if (tv < 0 || this._recents || (!leftOn && !rightOn) || !this._shellsTurn) {
            this._tick = 0;
            return GLib.SOURCE_REMOVE;
        }
        if (leftOn)
            this._movePointer(tv, dt);
        if (rightOn && t >= this._scrollDue)
            this._scroll(t);
        return GLib.SOURCE_CONTINUE;
    }

    _movePointer(tv, dt) {
        const g = global.display.get_monitor_geometry(tv);
        let [x, y] = global.get_pointer();
        if (x < g.x || x >= g.x + g.width || y < g.y || y >= g.y + g.height) {
            // elsewhere (on the phone's screen): to the TV's middle first
            x = g.x + g.width / 2;
            y = g.y + g.height / 2;
        } else {
            const push = Math.hypot(this._left.x, this._left.y);
            const speed = POINTER_MAX * ((Math.min(push, 1) - DEAD) / (1 - DEAD)) ** 2;
            x += this._left.x / push * speed * dt;
            y += this._left.y / push * speed * dt;
        }
        x = Math.min(Math.max(x, g.x), g.x + g.width - 1);
        y = Math.min(Math.max(y, g.y), g.y + g.height - 1);
        this._mouse().notify_absolute_motion(now(), x, y);
    }

    // one wheel step, up or down (or sideways) by the right stick's larger push; the next sooner the further it is
    // pushed
    _scroll(t) {
        const {x, y} = this._right;
        let direction, push;
        if (Math.abs(y) >= Math.abs(x)) {
            direction = y < 0 ? Clutter.ScrollDirection.UP : Clutter.ScrollDirection.DOWN;
            push = Math.abs(y);
        } else {
            direction = x < 0 ? Clutter.ScrollDirection.LEFT : Clutter.ScrollDirection.RIGHT;
            push = Math.abs(x);
        }
        this._mouse().notify_discrete_scroll(now(), direction, Clutter.ScrollSource.WHEEL);
        const f = (Math.min(push, 1) - DEAD) / (1 - DEAD);
        this._scrollDue = t + (SCROLL_SLOW - (SCROLL_SLOW - SCROLL_FAST) * f) * 1000;
    }

    _click(tv, pressed) {
        if (pressed === this._buttonDown)
            return;
        // a click lands where the pointer is: on the TV, the first one brings it there
        const g = global.display.get_monitor_geometry(tv);
        const [x, y] = global.get_pointer();
        if (pressed && (x < g.x || x >= g.x + g.width || y < g.y || y >= g.y + g.height)) {
            this._mouse().notify_absolute_motion(now(), g.x + g.width / 2, g.y + g.height / 2);
            return;
        }
        this._buttonDown = pressed;
        this._mouse().notify_button(now(), Clutter.BUTTON_PRIMARY,
            pressed ? Clutter.ButtonState.PRESSED : Clutter.ButtonState.RELEASED);
    }

    // the keyboard's focus on the TV's window in front, for a key meant for the TV
    _focusTv(tv) {
        const focus = global.display.focus_window;
        if (focus && focus.get_monitor() === tv && !focus.minimized)
            return;
        tvFront(tv)?.activate(global.get_current_time());
    }

    _tap(keyval) {
        const t = now();
        this._keyboard.notify_keyval(t, keyval, Clutter.KeyState.PRESSED);
        this._keyboard.notify_keyval(t + 1, keyval, Clutter.KeyState.RELEASED);
    }

    _back(tv) {
        this._focusTv(tv);
        this._tap(Clutter.KEY_Escape);
    }

    // the TV's home: its apps minimized, so its launcher is in front
    _home(tv) {
        this._closeRecents();
        this._releaseAll();
        for (const win of tvTasks(tv)) {
            if (!win.minimized)
                win.minimize();
        }
        const launcher = tvFront(tv);
        if (launcher?.get_window_type() === Meta.WindowType.DESKTOP)
            launcher.activate(global.get_current_time());
    }

    // a direction pushed: one step, then steps on while held
    _arrow(tv, keyval, pressed) {
        if (!pressed) {
            const id = this._held.get(keyval);
            if (id)
                GLib.source_remove(id);
            this._held.delete(keyval);
            return;
        }
        if (this._held.has(keyval))
            return;
        this._focusTv(tv);
        this._tap(keyval);
        const id = GLib.timeout_add(GLib.PRIORITY_DEFAULT, REPEAT_DELAY_MS, () => {
            this._tap(keyval);
            this._held.set(keyval, GLib.timeout_add(GLib.PRIORITY_DEFAULT, REPEAT_MS, () => {
                this._tap(keyval);
                return GLib.SOURCE_CONTINUE;
            }));
            return GLib.SOURCE_REMOVE;
        });
        this._held.set(keyval, id);
    }

    // ---- recents on the TV ----

    _openRecents(tv) {
        this._releaseAll();
        this._recents = new TvRecents(tv, () => {
            this._recents = null;
        });
    }

    _closeRecents() {
        this._recents?.close();
        this._recents = null;
    }

    _recentsButton(button) {
        switch (button) {
        case BTN_SOUTH:
            this._recents.open();
            break;
        case BTN_WEST:
            this._recents.closeApp();
            break;
        case BTN_EAST:
        case BTN_NORTH:
        case BTN_START:
            this._closeRecents();
            break;
        case BTN_DPAD_LEFT:
            this._recents.step(-1);
            break;
        case BTN_DPAD_RIGHT:
            this._recents.step(1);
            break;
        }
    }

    // the left stick as left and right: one step a push, with some play between pushed and let go
    _recentsStick() {
        const value = this._left.x;
        let dir = this._dir.x;
        if (value <= -PRESS)
            dir = -1;
        else if (value >= PRESS)
            dir = 1;
        else if (Math.abs(value) < RELEASE)
            dir = 0;
        if (dir !== this._dir.x && dir)
            this._recents.step(dir);
        this._dir.x = dir;
    }

    _releaseAll() {
        for (const id of this._held.values())
            GLib.source_remove(id);
        this._held.clear();
        if (this._buttonDown) {
            this._buttonDown = false;
            this._pointer?.notify_button(now(), Clutter.BUTTON_PRIMARY, Clutter.ButtonState.RELEASED);
        }
        this._left = {x: 0, y: 0};
        this._right = {x: 0, y: 0};
        this._dir = {x: 0, y: 0};
        if (this._tick)
            GLib.source_remove(this._tick);
        this._tick = 0;
        // no TV or no controller left: the virtual mouse goes, and touch mode comes back
        if (this._tv < 0 || !this._devices.size)
            this._dropMouse();
    }

    // the virtual mouse, made at the first move, click or scroll on a TV
    _mouse() {
        this._pointer ??= global.stage.context.get_backend().get_default_seat()
            .create_virtual_device(Clutter.InputDeviceType.POINTER_DEVICE);
        return this._pointer;
    }

    _dropMouse() {
        this._pointer?.run_dispose();
        this._pointer = null;
    }

    destroy() {
        this._destroyed = true;
        this._closeRecents();
        this._releaseAll();
        for (const device of this._devices)
            device.disconnectObject(this);
        this._devices.clear();
        this._monitor?.disconnectObject(this);
        this._monitor = null;
        Main.layoutManager.disconnectObject(this);
        this._dropMouse();
        this._keyboard.run_dispose();
    }
}

// Recents on the TV: its apps in a row across the middle of the TV, the newest first and picked. The controller works
// it (TvPad); a click works it too.
class TvRecents {
    constructor(tv, onClosed) {
        this._tv = tv;
        this._onClosed = onClosed;
        this._tasks = tvTasks(tv);
        this._index = 0;
        const g = global.display.get_monitor_geometry(tv);

        this._actor = new St.Widget({
            reactive: true,
            x: g.x, y: g.y, width: g.width, height: g.height,
            style: 'background-color: rgba(0, 0, 0, 0.72);',
            layout_manager: new Clutter.BinLayout(),
        });
        this._actor.connect('button-release-event', () => {
            this.close();
            return Clutter.EVENT_STOP;
        });
        const column = new St.BoxLayout({
            vertical: true,
            x_align: Clutter.ActorAlign.CENTER,
            y_align: Clutter.ActorAlign.CENTER,
            style: 'spacing: 28px;',
        });
        this._actor.add_child(column);
        column.add_child(new St.Label({
            text: this._tasks.length ? 'Recent apps' : 'No recent apps',
            x_align: Clutter.ActorAlign.CENTER,
            style: 'color: white; font-size: 28px; font-weight: bold;',
        }));
        this._row = new St.BoxLayout({x_align: Clutter.ActorAlign.CENTER, style: 'spacing: 24px;'});
        column.add_child(this._row);
        this._cards = this._tasks.map(win => this._card(win));
        if (this._tasks.length) {
            column.add_child(new St.Label({
                text: 'A open  ·  X close the app  ·  B back',
                x_align: Clutter.ActorAlign.CENTER,
                style: 'color: rgba(255, 255, 255, 0.7); font-size: 18px;',
            }));
        }

        Main.layoutManager.addTopChrome(this._actor);
        overWindows(this._actor);
        this._show();
    }

    _card(win) {
        const app = Shell.WindowTracker.get_default().get_window_app(win);
        const box = new St.BoxLayout({
            vertical: true,
            style: 'spacing: 12px; padding: 20px; border-radius: 24px; width: 200px;',
        });
        if (app)
            box.add_child(app.create_icon_texture(RECENTS_ICON));
        box.add_child(new St.Label({
            text: app?.get_name() ?? win.get_title() ?? '',
            x_align: Clutter.ActorAlign.CENTER,
            style: 'color: white; font-size: 20px;',
        }));
        const button = new St.Button({child: box, reactive: true, can_focus: false});
        button.connect('clicked', () => {
            this._index = this._cards.indexOf(button);
            this.open();
        });
        this._row.add_child(button);
        return button;
    }

    _show() {
        this._cards.forEach((card, i) => {
            card.child.style = `spacing: 12px; padding: 20px; border-radius: 24px; width: 200px; ${
                i === this._index ? 'background-color: rgba(255, 255, 255, 0.22);' : ''}`;
        });
    }

    step(d) {
        if (!this._cards.length)
            return;
        this._index = Math.min(Math.max(this._index + d, 0), this._cards.length - 1);
        this._show();
    }

    open() {
        const win = this._tasks[this._index];
        this.close();
        win?.activate(global.get_current_time());
    }

    closeApp() {
        const win = this._tasks[this._index];
        if (!win)
            return;
        win.delete(global.get_current_time());
        this._tasks.splice(this._index, 1);
        this._cards.splice(this._index, 1)[0].destroy();
        this._index = Math.min(this._index, this._cards.length - 1);
        if (!this._cards.length) {
            this.close();
            return;
        }
        this._show();
    }

    close() {
        if (!this._actor)
            return;
        Main.layoutManager.removeChrome(this._actor);
        this._actor.destroy();
        this._actor = null;
        this._onClosed();
    }
}
