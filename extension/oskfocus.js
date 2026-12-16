// A text field that a tap gives focus opens the keyboard, as a phone's does. GTK asks for the keyboard itself when its
// own text widget is tapped (gtk_im_context_activate_osk), but a WebKit page's fields never ask (a site's password box
// stayed without keys), and neither does a field an app focuses in answer to a tap elsewhere (the browser's address bar
// opened by its pill): their text input is enabled without show_input_panel, so mutter keeps the keyboard closed.
//
// So: a finger comes down while no client text field has the input focus; within FOCUS_WAIT_MS of it lifting, one
// does → the keyboard opens, on that window's monitor. The input method's focus is polled for that short while only
// (there is no signal for it): nothing runs between touches. A field that keeps the focus across the tap (a key on the
// keyboard, the send button) opens nothing, and the focus leaving the field closes the keyboard as before (the input
// method's own focus-out).
//
// That close waits for the finger, though. The shell closes the keyboard the moment the field loses the focus, and the
// window it had shrunk grows back at once. GTK moves the focus on a button's PRESS (focus-on-click), so a dialog's
// Cancel or Rename touched while the keyboard was up moved down the screen before the finger lifted: the release
// missed the button and the dialog stayed, re-centred lower, as if it had opened again (vibeos-settings' phone name,
// 2026-11-12). On Android a button takes no focus in touch mode and the keyboard goes once the tap is done. So while a
// finger is down, Keyboard.close only marks the keyboard to close; the last finger lifting closes it, unless a field
// took the focus meanwhile (open).
//
// A terminal's field (VTE's: Console) has the input focus all the while its window has, and VTE never asks for the
// keyboard either: once put away, the keyboard did not come back. The same for a page's field that has the focus
// already (a sign-in page's password box focused by the page itself, or the one whose keys were swiped away). On
// Android a tap on it brings them up. So a tap (one finger, not moved past the touch slop, lifted before a long
// press) in the focused window, after which the input focus is still that field's (a terminal; a page's field, when
// the tap was on the line of its caret), opens it. A tap that moved the focus elsewhere (a header bar's button) does
// not.
//
// And a window over its whole screen is no popover. The shell takes every skip-taskbar window for one and, with the
// keyboard up, moves popovers up until their bottom clears it: the launcher (full screen, skip-taskbar) went up by the
// keyboard's height, its drawer's search field under the status bar, and the next tap hit an app (2026-11-13).
import Clutter from 'gi://Clutter';
import GLib from 'gi://GLib';

import * as KeyboardUI from 'resource:///org/gnome/shell/ui/keyboard.js';
import * as Main from 'resource:///org/gnome/shell/ui/main.js';

const FOCUS_WAIT_MS = 800;      // a page's field: the tap goes to WebKit's web process and the focus comes back
const POLL_MS = 40;
const CLOSE_AFTER_LIFT_MS = 60; // the app has the lift (and its button its click) before its window grows back
const CLOSE_HELD_MAX_MS = 2000; // a lift that never came (a grab took the touch) cannot keep the keyboard up
const TAP_SLOP = 8;             // px of the stage (dp): Android's touch slop
const TAP_MAX_MS = 500;         // a long press is no tap
const TERMINAL_WAIT_MS = 120;   // a focused field tapped: the app has the tap (and a button it hit, the focus) first
const FIELD_REACH = 28;         // px of the stage (dp): how far from the caret's line a tap still meets its field

// the one running, for gestureTookTouches ()
let current = null;

// A gesture took the fingers that are down (the swipe home): the stage never sees a touch end once a gesture has the
// touch, so their lift would not come and the keyboard's close would wait out CLOSE_HELD_MAX_MS. They are counted
// gone, and a close from now on is not held.
export function gestureTookTouches() {
    current?._gestureTook();
}

export class TouchFocusKeyboard {
    constructor() {
        current = this;
        this._hadFocus = true;
        this._pollId = 0;
        this._touches = 0;
        this._tap = null;
        this._closeId = 0;
        this._holdClose();
        this._noFullScreenPopovers();
        global.stage.connectObject('captured-event', (_stage, event) => this._onEvent(event), this);
    }

    // Keyboard.close and open, wrapped while the extension runs (the keyboard is made again whenever the OSK setting
    // changes, so the class, not the instance)
    _holdClose() {
        const proto = KeyboardUI.Keyboard?.prototype;
        if (!proto?.close || !proto?.open)
            return;
        const close = proto.close;
        const open = proto.open;
        const self = this;
        proto.close = function (...args) {
            if (self._touches > 0) {
                this.__vibeosCloseHeld = true;
                self._closeLater(CLOSE_HELD_MAX_MS);
                return undefined;
            }
            this.__vibeosCloseHeld = false;
            return close.apply(this, args);
        };
        proto.open = function (...args) {
            this.__vibeosCloseHeld = false;
            return open.apply(this, args);
        };
        this._unholdClose = () => {
            proto.close = close;
            proto.open = open;
        };
        this._closeHeld = () => {
            const keyboard = Main.keyboard._keyboard;
            if (keyboard?.__vibeosCloseHeld) {
                keyboard.__vibeosCloseHeld = false;
                close.call(keyboard);
            }
        };
    }

    // Keyboard._animatePopovers, wrapped: windows over their whole monitor leave the keyboard's popovers first (moved
    // back if they were moved). Its handler for a new popover was bound when the keyboard was made, so the check is
    // made where the popovers are moved, which the keyboard looks up on every call.
    _noFullScreenPopovers() {
        const proto = KeyboardUI.Keyboard?.prototype;
        if (!proto?._animatePopovers || !proto?._onFocusPopoverRemoved)
            return;
        const animatePopovers = proto._animatePopovers;
        proto._animatePopovers = function (...args) {
            for (const win of [...(this._focusPopovers ?? [])]) {
                const rect = win.get_frame_rect();
                const monitor = global.display.get_monitor_geometry(win.get_monitor());
                if (win.is_fullscreen() || (rect.width >= monitor.width && rect.height >= monitor.height))
                    this._onFocusPopoverRemoved(null, win);
            }
            return animatePopovers.apply(this, args);
        };
        this._unwrapPopovers = () => {
            proto._animatePopovers = animatePopovers;
        };
    }

    _gestureTook() {
        this._touches = 0;
        if (this._closeId)
            GLib.source_remove(this._closeId);
        this._closeId = 0;
        // a close held for those fingers waits no longer (the keyboard's own swipe down takes them too)
        if (Main.keyboard._keyboard?.__vibeosCloseHeld)
            this._closeLater(0);
    }

    _closeLater(ms) {
        if (!this._closeHeld)
            return;
        if (this._closeId)
            GLib.source_remove(this._closeId);
        this._closeId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, ms, () => {
            this._closeId = 0;
            this._touches = 0;
            this._closeHeld();
            return GLib.SOURCE_REMOVE;
        });
        GLib.Source.set_name_by_id(this._closeId, '[vibeos] keyboard close after the lift');
    }

    _onEvent(event) {
        const type = event.type();
        if (type === Clutter.EventType.TOUCH_BEGIN) {
            // a finger alone may tap, and not on the keyboard: its hide chevron puts it away on the lift, the window
            // grows back under the spot, and the terminal check found the tap on the terminal and opened the
            // keyboard again (owner, 11-21)
            const [x, y] = event.get_coords();
            const actor = global.stage.get_event_actor(event);
            const onKeys = !!actor && Main.layoutManager.keyboardBox.contains(actor);
            this._tap = this._touches === 0 && !onKeys
                ? {x, y, time: event.get_time(), focus: Main.inputMethod.currentFocus} : null;
            this._touches++;
            this._stop();
            this._hadFocus = Main.inputMethod.currentFocus !== null;
        } else if (type === Clutter.EventType.TOUCH_UPDATE) {
            if (this._tap && this._moved(this._tap, event))
                this._tap = null;
        } else if (type === Clutter.EventType.TOUCH_END || type === Clutter.EventType.TOUCH_CANCEL) {
            this._touches = Math.max(0, this._touches - 1);
            if (this._touches === 0 && Main.keyboard._keyboard?.__vibeosCloseHeld)
                this._closeLater(CLOSE_AFTER_LIFT_MS);
            const tap = this._tap;
            this._tap = null;
            if (type === Clutter.EventType.TOUCH_END) {
                const tapped = tap && !this._moved(tap, event) && event.get_time() - tap.time < TAP_MAX_MS;
                this._watch(tapped ? tap : null);
            }
        }
        return Clutter.EVENT_PROPAGATE;
    }

    _moved(tap, event) {
        const [x, y] = event.get_coords();
        return Math.hypot(x - tap.x, y - tap.y) > TAP_SLOP;
    }

    // the tap was on the focused window and its field, still focused: a terminal's (which never asks for the keyboard),
    // or a field a tap on its own line meets with the keyboard put away (a page's, which keeps its focus when the
    // keys are swiped down, or takes it by itself as a sign-in page does for its password box: the tap lands on a field
    // that has the focus already, so no focus comes and nothing opened the keys, 2026-12-14). Android's tap on the
    // focused field brings them back. A tap that took the focus elsewhere (a button, the box's own "show password")
    // ends the field's focus, and so is no tap on it; a key a page leaves the field's focus alone for (a send button)
    // is told by the caret: only a tap on the line of the field's own caret (a line of the field above and below it
    // too) counts.
    _onFocusedField(tap) {
        if (Main.inputMethod.currentFocus !== tap.focus)
            return false;
        const rect = global.display.focus_window?.get_frame_rect();
        if (!rect || tap.x < rect.x || tap.x >= rect.x + rect.width || tap.y < rect.y || tap.y >= rect.y + rect.height)
            return false;
        if (Main.inputMethod.content_purpose === Clutter.InputContentPurpose.TERMINAL)
            return true;
        const caret = Main.keyboard._keyboard?._focusTracker?._rect;
        if (!caret || !(caret.height > 0))
            return true;
        return tap.y >= caret.y - FIELD_REACH && tap.y < caret.y + caret.height + FIELD_REACH;
    }

    _watch(tap = null) {
        this._stop();
        const start = GLib.get_monotonic_time();
        const end = start + FOCUS_WAIT_MS * 1000;
        // a tap with a field focused already: on it, with the keys put away?
        let held = tap?.focus ? tap : null;
        this._pollId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, POLL_MS, () => {
            if (Main.inputMethod.currentFocus === null) {
                // the focus left a field: it may come back to another one
                this._hadFocus = false;
                held = null;
            } else if (!this._hadFocus) {
                this._pollId = 0;
                this._open();
                return GLib.SOURCE_REMOVE;
            } else if (held && GLib.get_monotonic_time() - start >= TERMINAL_WAIT_MS * 1000) {
                const terminal = this._onFocusedField(held);
                held = null;
                if (terminal) {
                    this._pollId = 0;
                    this._open();
                    return GLib.SOURCE_REMOVE;
                }
            }
            if (GLib.get_monotonic_time() < end)
                return GLib.SOURCE_CONTINUE;
            this._pollId = 0;
            return GLib.SOURCE_REMOVE;
        });
        GLib.Source.set_name_by_id(this._pollId, '[vibeos] touch focus keyboard');
    }

    _open() {
        if (Main.sessionMode.isLocked || Main.keyboard.visible)
            return;
        const win = global.display.focus_window;
        Main.keyboard.open(win ? win.get_monitor() : Main.layoutManager.primaryIndex);
    }

    _stop() {
        if (this._pollId)
            GLib.source_remove(this._pollId);
        this._pollId = 0;
    }

    destroy() {
        if (current === this)
            current = null;
        this._stop();
        global.stage.disconnectObject(this);
        if (this._closeId)
            GLib.source_remove(this._closeId);
        this._closeId = 0;
        this._closeHeld?.();
        this._unholdClose?.();
        this._unwrapPopovers?.();
    }
}
