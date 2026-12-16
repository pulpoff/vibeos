// A window asking for attention. GNOME puts up "“Window” is ready" (WindowAttentionHandler), a banner and a row in
// the tray, for a window that maps without the focus (mutter's focus-stealing prevention) or asks to be shown with no
// activation token of the user's. Android has nothing of the kind, so here no such window gets anything to see:
// GNOME's handler is off while the extension is on, and back as it was after. Apps started with no token (from a
// shell over ssh, or a service) put up "Messages is ready" and "Contacts is ready" in the status bar, and the owner
// found them pointless (11-24).
//
// A window the user did ask for comes to the front instead:
//   - one of the app just launched from the launcher (launch.js, whose launch gives it the activation token), for
//     ATTENTION_MS: a cold start's window maps without the focus and asks for it a moment later;
//   - one asking within INTENT_MS of a tap or key: one app opening another's screen (the call log's contact,
//     Contacts' Send SMS) is Android's intent, and GTK asks for its token as the finger lifts, when mutter no longer
//     counts the touch (owner, 11-10). Not when the phone went home after that tap or key: after Home nothing comes
//     up over the home screen by itself, only what the user opens next.
//   - the Phone's call screen (vibeos.Dialer.InCall), always: it only asks once the user acted on a call (Answer,
//     Call back or the notification itself, which the Phone's call service carries out and then starts the screen
//     with no token of that tap; with the shade's own tap long gone by mutter's count, Home before it kept the
//     launcher in front of a call just answered, owner 12-16) or once the shell itself put it up full-screen for a
//     call coming in while the phone slept (service.js's LaunchFullScreen). As on Android, an answered call's screen
//     is in front, over whatever was there.
// Any other window gets nothing and stays where it is, in recents or behind the app on the screen.
// Each request is in the journal ("vibeos: attention: <app id> asked; <what was done> (<n> ms after the last tap or
// key)"): the app id only, never a window's title.
import GLib from 'gi://GLib';
import Shell from 'gi://Shell';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';

export const ATTENTION_MS = 10000;      // how long a launched app's windows are its launch's
export const INTENT_MS = 3000;          // a window asking within this of a tap or key was asked for by the user
export const ALWAYS = new Set(['vibeos.Dialer.InCall.desktop']);   // brought to the front whenever they ask

// one app: by its id, as appwindows.js's sameApp (after a language change a running app's window is another Shell.App's
// than the one the launcher launched by the app's id)
const same = (a, b) => !!a && !!b && (a === b || a.get_id() === b.get_id());

export class Attention {
    // launched(): the launch the launcher made last, {app, at (monotonic µs), splash (the app its splash is up for,
    // or null)}; home: home.js's Home, whose homeAt is the user time as the phone last went home
    constructor(launched, home) {
        this._launched = launched;
        this._home = home;
        this._gnome = Main.windowAttentionHandler;
        if (this._gnome)
            global.display.disconnectObject(this._gnome);
        global.display.connectObject(
            'window-demands-attention', (display, win) => this._onAttention(display, win),
            'window-marked-urgent', (display, win) => this._onAttention(display, win),
            this);
    }

    _onAttention(display, win) {
        if (!win || win.has_focus())
            return;
        const app = Shell.WindowTracker.get_default().get_window_app(win);
        const {app: launched, at, splash} = this._launched();
        const userTime = display.get_last_user_time();
        const sinceTap = display.get_current_time_roundtrip() - userTime;
        if (ALWAYS.has(app?.get_id())) {
            Main.activateWindow(win);
            this._log(app, win, 'to the front: a call\'s screen', sinceTap);
            return;
        }
        if (same(app, launched) && GLib.get_monotonic_time() - at < ATTENTION_MS * 1000) {
            // under the splash it is focused as the splash goes; after it, now
            if (!same(splash, app))
                Main.activateWindow(win);
            this._log(app, win, !same(splash, app) ? 'to the front: launched' : 'left to its splash', sinceTap);
            return;
        }
        if (sinceTap < INTENT_MS && userTime !== (this._home?.homeAt ?? 0)) {
            Main.activateWindow(win);
            this._log(app, win, 'to the front: a tap\'s intent', sinceTap);
        } else {
            const homeAt = this._home?.homeAt ?? 0;
            this._log(app, win, homeAt && userTime === homeAt ? 'left where it is: Home since the last tap'
                : 'left where it is', sinceTap);
        }
    }

    // Every request in the journal, so that an app that came up over the one in use can be named afterwards (the
    // owner's Browser "vanished" under an app that asked, 12-05): its app id, never its window's title (a chat's can
    // hold a name or a message), what was done, and how long after the last tap or key
    _log(app, win, what, sinceTap) {
        const id = app?.get_id?.()?.replace(/\.desktop$/, '') || win.get_wm_class?.() || 'a window of no app';
        log(`vibeos: attention: ${id} asked; ${what} (${sinceTap} ms after the last tap or key)`);
    }

    destroy() {
        global.display.disconnectObject(this);
        const handler = this._gnome;
        if (!handler)
            return;
        global.display.connectObject(
            'window-demands-attention', handler._onWindowDemandsAttention.bind(handler),
            'window-marked-urgent', handler._onWindowDemandsAttention.bind(handler),
            handler);
    }
}
