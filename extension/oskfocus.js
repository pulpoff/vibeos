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
// The field's focus back after a window's move, for an app that is busy as the move ends (the Mi Pad with an app
// starting; the rig with six shells at once, where the keys went after a move whenever it came back later than
// FOCUS_WAIT_MS, or than CLOSE_AFTER_LIFT_MS after the lift): waited for until it comes, or the window is no longer
// the one with the focus; no longer than this, so that a field the app let go of meanwhile does not keep them up
const FOCUS_BACK_MAX_MS = 4000;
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

// A window moved or resized by the finger (mutter's grab, from its header or a handle: freewindows.js). The finger
// that comes down on a window behind gives it the focus (mutter's), and the grab takes the keyboard's focus from the
// app while it lasts and gives it back after, which the input method sees as its field's focus coming, going and
// coming again: none of it a field the user tapped or left. So the keys stay as they were as the finger came down:
// up for this window's field, through a move (a close the grab asks for waits for its end and is dropped if the
// field has the focus again then); down, they open neither as the finger comes down (opens wait for its lift: below)
// nor as the grab ends. Up for another window's field, they go as the grab begins. A resize with them up puts them
// away: the window fitted above them takes the size the finger gives it from there (the Mi Pad, 12-19: "i can resize
// calendar, but not terminal window"; a terminal's bottom corner, dragged, had the keys come up under the finger, at
// its touch on a terminal behind or as its resize ended, and the window fitted above them, its bottom away from where
// the finger left it; a terminal moved by its header had the keys go as the move began, or come up as it ended: a
// size change with every move).
//
// So the keys never open while a finger is down: an open asked for meanwhile (the stock keyboard's, as a field takes
// the focus) waits for the lift and is dropped if a grab took the finger, or the field's focus went; a close asked
// for after it drops it. Android's field, too, brings its keyboard up as the tap ends.
export function grabTookTouches(win, resizing = false) {
    current?._grabTook(win, resizing);
}

export function grabEnded(win) {
    current?._grabEnded(win);
}

export class TouchFocusKeyboard {
    constructor() {
        current = this;
        this._hadFocus = true;
        this._pollId = 0;
        this._touches = 0;
        this._tap = null;
        this._closeId = 0;
        this._grab = null;          // {win, keys}: a window's grab and whether the keys were up for its field
        this._grabbedTouch = false; // the touch that is down began a grab: its lift opens nothing
        this._grabPollId = 0;
        this._noOpenUntil = 0;      // a grab with the keys down just ended: its focus coming back opens nothing
        this._keysWin = null;       // the window whose field the keys last opened for
        this._holdClose();
        this._noFullScreenPopovers();
        // The fingers are counted as mutter has them, not as the stage does: mutter gives a window the focus (and its
        // app the touch) as the event comes in, by its event filter, while the stage's own events wait for the next
        // frame; so the app's field asked for the keyboard (the stock keyboard's open, as its text input came) up to
        // 30 ms before the stage's touch began, and the open was not held for the finger (the rig, 12-19: a resize
        // from the corner of a terminal behind another window had the keys up under the finger 4 times in 8)
        const addFilter = Clutter.Event?.add_filter;
        if (addFilter) {
            this._filterId = addFilter(global.stage, (event, actor) => this._onEvent(event, actor));
        } else {
            global.stage.connectObject('captured-event',
                (_stage, event) => this._onEvent(event, global.stage.get_event_actor(event)), this);
        }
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
            if (self._grab?.keys) {
                this.__vibeosCloseHeld = true;
                return undefined;
            }
            this.__vibeosOpenHeld = null;
            if (self._touches > 0) {
                this.__vibeosCloseHeld = true;
                self._closeLater(CLOSE_HELD_MAX_MS);
                return undefined;
            }
            this.__vibeosCloseHeld = false;
            return close.apply(this, args);
        };
        proto.open = function (...args) {
            if ((self._grab && !self._grab.keys) || GLib.get_monotonic_time() < self._noOpenUntil)
                return undefined;
            // (up for the field of the window that has the focus: kept, a close held meanwhile dropped)
            if (self._touches > 0 && (!this._keyboardVisible || global.display.focus_window !== self._keysWin)) {
                this.__vibeosOpenHeld = args;
                return undefined;
            }
            return self._openNow(this, args);
        };
        this._openNow = (keyboard, args) => {
            keyboard.__vibeosCloseHeld = false;
            keyboard.__vibeosOpenHeld = null;
            this._keysWin = global.display.focus_window;
            return open.apply(keyboard, args);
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
        // a close held for those fingers waits no longer (the keyboard's own swipe down takes them too); an open, for
        // a lift that will not come, is dropped
        if (Main.keyboard._keyboard)
            Main.keyboard._keyboard.__vibeosOpenHeld = null;
        if (Main.keyboard._keyboard?.__vibeosCloseHeld)
            this._closeLater(0);
    }

    // (the grab's first close came as it began, under the finger, and is held: _holdClose; an open the finger's
    // focus asked for is dropped)
    _grabTook(win, resizing = false) {
        const keyboard = Main.keyboard._keyboard;
        const up = !!keyboard?._keyboardVisible;
        const keys = !!win && !resizing && up && this._keysWin === win;
        this._touches = 0;
        if (this._closeId)
            GLib.source_remove(this._closeId);
        this._closeId = 0;
        if (keyboard)
            keyboard.__vibeosOpenHeld = null;
        if (up && !keys) {
            keyboard.__vibeosCloseHeld = true;
            this._closeHeld?.();
        }
        this._stop();
        this._stopGrabPoll();
        this._tap = null;
        this._grabbedTouch = true;
        this._noOpenUntil = 0;
        this._grab = {win, keys};
    }

    _grabEnded(win) {
        const grab = this._grab;
        this._grab = null;
        if (!grab)
            return;
        if (!grab.keys) {
            this._noOpenUntil = GLib.get_monotonic_time() + FOCUS_WAIT_MS * 1000;
            return;
        }
        if ((win && grab.win !== win) || !Main.keyboard._keyboard?.__vibeosCloseHeld)
            return;
        // the field's focus back as the grab lets go of the keyboard's: the keys stay. The input method tells of it by
        // no signal (its focus-in is a vfunc), so it is looked for every POLL_MS, as a tap's (_watch). Waited for while
        // the window keeps the focus, however busy its app is (FOCUS_BACK_MAX_MS at most); the keys go as soon as
        // another window has the focus, or none
        const end = GLib.get_monotonic_time() + FOCUS_BACK_MAX_MS * 1000;
        this._grabPollId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, POLL_MS, () => {
            const keyboard = Main.keyboard._keyboard;
            if (!keyboard?.__vibeosCloseHeld) {
                this._grabPollId = 0;
                return GLib.SOURCE_REMOVE;
            }
            const focused = global.display.focus_window === grab.win;
            if (Main.inputMethod.currentFocus !== null && focused) {
                keyboard.__vibeosCloseHeld = false;
                this._grabPollId = 0;
                return GLib.SOURCE_REMOVE;
            }
            if (focused && GLib.get_monotonic_time() < end)
                return GLib.SOURCE_CONTINUE;
            this._grabPollId = 0;
            this._closeHeld?.();
            return GLib.SOURCE_REMOVE;
        });
        GLib.Source.set_name_by_id(this._grabPollId, '[vibeos] keyboard kept through a window grab');
    }

    _stopGrabPoll() {
        if (this._grabPollId)
            GLib.source_remove(this._grabPollId);
        this._grabPollId = 0;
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

    _onEvent(event, actor) {
        const type = event.type();
        if (type === Clutter.EventType.TOUCH_BEGIN) {
            // a finger alone may tap, and not on the keyboard: its hide chevron puts it away on the lift, the window
            // grows back under the spot, and the terminal check found the tap on the terminal and opened the
            // keyboard again (owner, 11-21)
            const [x, y] = event.get_coords();
            const onKeys = !!actor && Main.layoutManager.keyboardBox.contains(actor);
            this._tap = this._touches === 0 && !onKeys
                ? {x, y, time: event.get_time(), focus: Main.inputMethod.currentFocus} : null;
            if (this._touches === 0) {
                this._grabbedTouch = false;
                this._noOpenUntil = 0;
            }
            this._touches++;
            this._stop();
            this._hadFocus = Main.inputMethod.currentFocus !== null;
        } else if (type === Clutter.EventType.TOUCH_UPDATE) {
            if (this._tap && this._moved(this._tap, event))
                this._tap = null;
        } else if (type === Clutter.EventType.TOUCH_END || type === Clutter.EventType.TOUCH_CANCEL) {
            this._touches = Math.max(0, this._touches - 1);
            // an open held for the finger: now, the field still focused and no grab having taken the finger
            const keyboard = Main.keyboard._keyboard;
            const held = this._touches === 0 ? keyboard?.__vibeosOpenHeld : null;
            if (held) {
                keyboard.__vibeosOpenHeld = null;
                if (type === Clutter.EventType.TOUCH_END && !this._grabbedTouch && Main.inputMethod.currentFocus !== null)
                    this._openNow(keyboard, held);
            }
            // (the lift of a move that kept the keys up for its window's field: the grab's end decides, once the
            // field's focus is back or not (_grabEnded); this close, 60 ms after the lift, put them away whenever the
            // app was slower than that to take the focus back, E on the rig with six shells at once)
            if (this._touches === 0 && Main.keyboard._keyboard?.__vibeosCloseHeld && !this._grab?.keys)
                this._closeLater(CLOSE_AFTER_LIFT_MS);
            const tap = this._tap;
            this._tap = null;
            if (type === Clutter.EventType.TOUCH_END && !this._grabbedTouch) {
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
        this._stopGrabPoll();
        this._grab = null;
        global.stage.disconnectObject(this);
        if (this._filterId)
            Clutter.Event.remove_filter(this._filterId);
        this._filterId = 0;
        if (this._closeId)
            GLib.source_remove(this._closeId);
        this._closeId = 0;
        this._closeHeld?.();
        this._unholdClose?.();
        this._unwrapPopovers?.();
    }
}
