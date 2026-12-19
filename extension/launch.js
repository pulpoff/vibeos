// App launch from a launcher icon: the window grows out of the icon's box in 500 ms, its crop opening from a square
// around the icon (CROP_START_DP) to the whole window, its corners from round to square, x on APP_OPEN_X and the
// rest on EMPHASIZED. A cold start shows a splash meanwhile (the app's icon on a flat background) that leaves with a
// radial vanish from the top centre while the window slides up (SPLASH_SHIFT_DP) under it.
import Clutter from 'gi://Clutter';
import Cogl from 'gi://Cogl';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import GObject from 'gi://GObject';
import Meta from 'gi://Meta';
import Shell from 'gi://Shell';
import St from 'gi://St';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';
import * as MessageTray from 'resource:///org/gnome/shell/ui/messageTray.js';

import {appWindows, isAppWindow} from './appwindows.js';
import {Attention} from './attention.js';
import {capture, capturing} from './capture.js';
import {_} from './l10n.js';
import {dp} from './units.js';

const LAUNCH_MS = 500;
const START_DELAY_MS = 16;
const CROP_START_DP = 160;              // the square around the icon the crop opens from
const ICON_ALPHA_DELAY_MS = 25;         // the floating icon of a warm launch fades out in 25..75 ms
const ICON_ALPHA_MS = 50;

const SPLASH_ICON_FADE_MS = 133;
const SPLASH_REVEAL_DELAY_MS = 83;
const SPLASH_REVEAL_MS = 266;
const SPLASH_EXIT_MS = 349;
const SPLASH_SHIFT_DP = 20;
const SPLASH_SOLID = 0.8;               // the vanish gradient is opaque to 0.8 R
const SPLASH_TIMEOUT_MS = 15000;        // no window by then: the splash goes
const PROCESS_POLL_MS = 200;            // how often the splash looks for an app whose window closed under it
const SPLASH_RGB = [47, 47, 47];        // the splash's flat background
const FAIL_FADE_MS = 150;               // the splash of an app that cannot start


// A window to a monitor: moved there and maximized (a TV's apps, launchOn), out of recents first
function toMonitor(win, monitor) {
    if (win.minimized)
        win.unminimize();
    if (win.is_fullscreen() && win.get_monitor() !== monitor)
        win.unmake_fullscreen();
    if (win.get_monitor() !== monitor)
        win.move_to_monitor(monitor);
    if (!win.is_maximized() && !win.fullscreen && win.can_maximize())
        win.maximize();
}


// ---- curves -------------------------------------------------------------------------------------------------------

// an easing curve given as a path of cubic segments ("M0,0 C… …"), y as a function of x
export class PathInterpolator {
    constructor(path) {
        const n = path.match(/-?[\d.]+/g).map(Number);
        this._segs = [];
        let x0 = n[0], y0 = n[1];
        for (let i = 2; i + 5 < n.length; i += 6) {
            this._segs.push([x0, y0, n[i], n[i + 1], n[i + 2], n[i + 3], n[i + 4], n[i + 5]]);
            x0 = n[i + 4];
            y0 = n[i + 5];
        }
    }

    get(x) {
        if (x <= 0)
            return 0;
        if (x >= 1)
            return 1;
        const s = this._segs.find(g => x <= g[6]) ?? this._segs[this._segs.length - 1];
        const at = (t, a, b, c, d) => {
            const u = 1 - t;
            return u * u * u * a + 3 * u * u * t * b + 3 * u * t * t * c + t * t * t * d;
        };
        let lo = 0, hi = 1;
        for (let i = 0; i < 30; i++) {
            const mid = (lo + hi) / 2;
            if (at(mid, s[0], s[2], s[4], s[6]) < x)
                lo = mid;
            else
                hi = mid;
        }
        return at((lo + hi) / 2, s[1], s[3], s[5], s[7]);
    }
}

export const cubic = (x1, y1, x2, y2) => new PathInterpolator(`M0,0 C${x1},${y1} ${x2},${y2} 1,1`);

const EMPHASIZED = new PathInterpolator('M0,0 C0.05,0 0.133333,0.06 0.166666,0.4 C0.208333,0.82 0.25,1 1,1');
const APP_OPEN_X = new PathInterpolator('M0,0 C0.1217,0.0462 0.15,0.4686 0.1667,0.66 C0.1834,0.8878 0.1667,1 1,1');
const ICON_FADE = cubic(0.15, 0, 1, 1);
const REVEAL_RADIUS = cubic(0, 0, 0.4, 1);
const ALPHA_OUT = cubic(0, 0, 0.8, 1);
const SHIFT = cubic(0, 0, 0, 1);

const lerp = (a, b, t) => a + (b - a) * t;
const clamp = (v, lo, hi) => Math.min(hi, Math.max(lo, v));

// ---- the crop ------------------------------------------------------------------------------------------------------

const DECLARATIONS = `
uniform vec4 bounds;   // the effect's texture in actor coordinates: x, y, width, height
uniform vec4 crop;     // x0, y0, x1, y1
uniform float radius;
uniform float aa;      // actor units per screen pixel
uniform vec4 hole;     // centre x, y, radius, strength: the splash's radial vanish
uniform float hole_top;
uniform float alpha;
`;

const CODE = `
vec2 p = bounds.xy + cogl_tex_coord_in[0].xy * bounds.zw;
vec2 c = (crop.xy + crop.zw) * 0.5;
vec2 q = abs(p - c) - (crop.zw - crop.xy) * 0.5 + vec2(radius);
float d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - radius;
float cov = clamp(0.5 - d / aa, 0.0, 1.0);
if (hole.z > 0.0 && p.y >= hole_top) {
    float m = 1.0 - clamp((length(p - hole.xy) - ${SPLASH_SOLID.toFixed(2)} * hole.z) /
                          (${(1 - SPLASH_SOLID).toFixed(2)} * hole.z), 0.0, 1.0);
    cov *= 1.0 - hole.w * m;
}
cogl_color_out *= cov * alpha;
`;

// The window (or splash) through a rounded crop: a rectangle cut out of it, with round corners
export const CropEffect = GObject.registerClass(
class CropEffect extends Clutter.ShaderEffect {
    vfunc_get_static_snippet() {
        return Cogl.Snippet.new(Cogl.SnippetHook.FRAGMENT, DECLARATIONS, CODE);
    }

    // Where the offscreen texture lies in actor coordinates: the actor's paint box, enlarged the way
    // _clutter_actor_box_enlarge_for_effects does (whole pixels, 3 px of slack)
    setGeometry(actor, crop, radius, aa) {
        let x = 0, y = 0, [w, h] = actor.get_size();
        const pv = actor.get_paint_volume();
        if (pv) {
            const o = pv.get_origin();
            x = o.x;
            y = o.y;
            w = pv.get_width();
            h = pv.get_height();
        }
        const x2 = Math.ceil(x + w + 0.75), y2 = Math.ceil(y + h + 0.75);
        const rw = Math.round(w), rh = Math.round(h);
        this.set_uniform_float('bounds', 4, [x2 - rw - 3, y2 - rh - 3, rw + 3, rh + 3]);
        this.set_uniform_float('crop', 4, crop);
        this.set_uniform_float('radius', 1, [radius]);
        this.set_uniform_float('aa', 1, [aa]);
        this.queue_repaint();
    }

    setHole(x, y, r, strength, top) {
        this.set_uniform_float('hole', 4, [x, y, r, strength]);
        this.set_uniform_float('hole_top', 1, [top]);
        this.queue_repaint();
    }

    // The window's alpha. Kept here, not in the actor's opacity: with this effect on the actor, Clutter keeps
    // painting at the opacity of the first frame that had one below 255
    setAlpha(a) {
        this.set_uniform_float('alpha', 1, [a]);
        this.queue_repaint();
    }
});

// a process that is there and not a zombie
function running(pid) {
    try {
        const [, bytes] = GLib.file_get_contents(`/proc/${pid}/stat`);
        const stat = new TextDecoder().decode(bytes);
        return stat.slice(stat.lastIndexOf(')') + 2, stat.lastIndexOf(')') + 3) !== 'Z';
    } catch {
        return false;
    }
}

// ---- the windows files were opened in -----------------------------------------------------------------------------

// A window an app's file opened in (Files' photo, video or text): the app's window it was opened from and the file's
// box there, stage px. Back at its root goes back into the file rather than home (back.js), as Android's back goes to
// the activity that started the viewer.
const openers = new Map();

function remember(win, from, box) {
    if (!from || win === from)
        return;
    if (!openers.has(win))
        win.connectObject('unmanaged', () => openers.delete(win), openers);
    openers.set(win, {from, box});
}

// {from, box} while the window it was opened from is there to go back to, else null
export function openerOf(win) {
    const o = win ? openers.get(win) : null;
    if (!o || !o.from.get_compositor_private() || o.from.minimized)
        return null;
    return o;
}

// ---- the transition -----------------------------------------------------------------------------------------------

export class LaunchTransition {
    // home: home.js's Home, for attention.js
    constructor(home) {
        this._running = null;
        this._launched = null;
        this._launchedAt = 0;
        // a window asking for attention: the app just launched comes to the front, GNOME's banner never shows
        this._attention = new Attention(() => ({
            app: this._launched, at: this._launchedAt, splash: this._running?.app ?? null,
        }), home);
    }

    _scale() {
        return global.display.get_monitor_scale(Main.layoutManager.primaryIndex);
    }

    // Android dp as stage px
    _dp(v) {
        return dp(v);
    }

    // app: Shell.App; from: the icon's box on screen in device pixels; icon: the launcher's own picture of the
    // icon (a file), or '' for the app's themed icon
    launch(app, from, icon) {
        this._finish();
        this._launched = app;
        this._launchedAt = GLib.get_monotonic_time();
        const scale = this._scale();
        const box = {x: from[0] / scale, y: from[1] / scale, w: from[2] / scale, h: from[3] / scale};
        const win = this._lastWindow(app);
        if (win)
            this._warm(app, win, box, icon);
        else
            this._cold(app, box, icon);
    }

    // A file opened from an app (Files): its app starts with it, or a running one takes it, out of the file's box
    // (stage px) as from an icon: the splash with the app's icon until the window is there
    open(app, box, uri, opener) {
        this._finish();
        this._launched = app;
        this._launchedAt = GLib.get_monotonic_time();
        this._cold(app, box, '', [uri], opener);
    }

    // An app started from the launcher on a TV (tvhome.js): its window on that monitor, maximized, and no grow from an
    // icon (the phone's icons are not on the TV). A window the app has comes there; else the app starts, and its first
    // window is taken there as it comes, kept out of sight until it is. Games and players make themselves
    // fullscreen as they would anywhere. @start: what starts it instead of activating the app (Settings on an app's
    // page, an app's shortcut): a window the app has comes to the TV, and a new one it opens goes there too.
    launchOn(app, monitor, start = null) {
        this._finish();
        this._launched = app;
        this._launchedAt = GLib.get_monotonic_time();
        const win = this._lastWindow(app);
        if (win) {
            toMonitor(win, monitor);
            Main.activateWindow(win);
            if (!start)
                return;
        }
        const tracker = Shell.WindowTracker.get_default();
        const run = {app, monitor, window: null, external: true};
        this._running = run;
        global.display.connectObject('window-created', (_d, w) => {
            if (run.window || w.get_window_type() !== Meta.WindowType.NORMAL)
                return;
            if (tracker.get_window_app(w) && !isAppWindow(w, app))
                return;
            run.window = w;
            const actor = w.get_compositor_private();
            if (actor) {
                Main.wm.skipNextEffect(actor);
                actor.opacity = 0;
            }
            toMonitor(w, monitor);
            // mutter places a new window as it first shows: on the TV again if it went elsewhere, then seen
            w.connectObject('shown', () => {
                toMonitor(w, monitor);
                global.compositor.get_laters().add(Meta.LaterType.BEFORE_REDRAW, () => {
                    toMonitor(w, monitor);
                    if (actor)
                        actor.opacity = 255;
                    if (this._running === run)
                        this._finish();
                    return GLib.SOURCE_REMOVE;
                });
            }, run);
        }, run);
        run.timeoutId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, SPLASH_TIMEOUT_MS, () => {
            run.timeoutId = 0;
            if (this._running === run)
                this._finish();
            return GLib.SOURCE_REMOVE;
        });
        run.finish = () => {
            if (run.timeoutId)
                GLib.source_remove(run.timeoutId);
            run.timeoutId = 0;
            global.display.disconnectObject(run);
            run.window?.disconnectObject(run);
            const actor = run.window?.get_compositor_private();
            if (actor)
                actor.opacity = 255;
        };
        if (start)
            start();
        else
            this._activate(app, run);
    }

    // a window of app's the shell opened without a launch to animate (Settings from a recents card's menu): raised
    // as it asks for attention, as a launched app's is
    expect(app) {
        this._launched = app;
        this._launchedAt = GLib.get_monotonic_time();
    }

    // the window of app's that comes to the front: by its id, whichever Shell.App the shell has for it (appwindows.js:
    // after a language change a running app's windows are another Shell.App's than the one the launcher's id gives)
    _lastWindow(app) {
        return appWindows(app)[0] ?? null;
    }

    _iconActor(app, icon, size) {
        const gicon = icon ? new Gio.FileIcon({file: Gio.File.new_for_path(icon)}) : app.get_icon();
        return new St.Icon({gicon, icon_size: size, style: 'padding: 0;'});
    }

    // One frame of the grow: the crop, scale, place and corners of `actor`, whose `frame` (actor coordinates) is
    // the window's own rectangle, at linear progress p
    _apply(run, p) {
        const e = EMPHASIZED.get(p), ex = APP_OPEN_X.get(p);
        const {box, target, actor, frame, effect} = run;
        const crop0 = this._dp(CROP_START_DP);
        const iconScale = lerp(1, Math.min(target.width, target.height) / box.w, e);
        const iconW = box.w * iconScale, iconH = box.h * iconScale;
        const cropW = lerp(Math.min(crop0, target.width), target.width, e);
        const cropH = lerp(Math.min(crop0, target.height), target.height, e);
        const s = Math.min(1, Math.max(iconW / cropW, iconH / cropH));
        const cx = box.x + box.w / 2 + (target.x + target.width / 2 - box.x - box.w / 2) * ex;
        const cy = box.y + box.h / 2 + (target.y + target.height / 2 - box.y - box.h / 2) * e;

        // scale about the frame's centre, and that centre moved to (cx, cy)
        const fcx = frame.x + frame.width / 2, fcy = frame.y + frame.height / 2;
        const [aw, ah] = actor.get_size();
        actor.set_pivot_point(aw ? fcx / aw : 0.5, ah ? fcy / ah : 0.5);
        actor.scale_x = actor.scale_y = s;
        const [ax, ay] = [actor.x, actor.y];
        actor.translation_x = cx - (ax + fcx);
        actor.translation_y = cy - (ay + fcy);

        const r = lerp(crop0 / 2, 0, e);     // r0 = half the square crop, r1 = 0 (the S10e's screen corners)
        effect.setGeometry(actor,
            [fcx - cropW / 2, fcy - cropH / 2, fcx + cropW / 2, fcy + cropH / 2], r, 1 / (s * this._scale()));
        return {cx, cy, iconW, iconH, s};
    }

    _reset(actor, effect) {
        actor.remove_effect(effect);
        actor.scale_x = actor.scale_y = 1;
        actor.translation_x = actor.translation_y = 0;
        actor.set_pivot_point(0, 0);
    }

    // A frame-clock driven run of `ms` from now, stretched by the shell's slow-down factor (St.Settings, set from
    // Looking Glass) like the shell's own animations
    _timeline(actor, ms, tick, done) {
        const slow = St.Settings.get().slow_down_factor;
        const timeline = new Clutter.Timeline({actor, duration: Math.round(ms * slow)});
        const name = capturing() ? `launch${this._captures = (this._captures ?? 0) + 1}` : null;
        timeline.connect('new-frame', () => {
            const t = timeline.get_elapsed_time() / slow;
            tick(t);
            if (name)
                capture(name, t);
        });
        timeline.connect('completed', () => done());
        timeline.start();
        return timeline;
    }

    // ---- a running app: its window grows, the floating icon fades out over it

    _warm(app, win, box, icon) {
        const actor = win.get_compositor_private();
        if (!actor) {
            Main.activateWindow(win);
            return;
        }
        Main.wm.skipNextEffect(actor);
        Main.activateWindow(win);
        const target = win.get_frame_rect();
        const buf = win.get_buffer_rect();
        const frame = {x: target.x - buf.x, y: target.y - buf.y, width: target.width, height: target.height};
        const effect = new CropEffect();
        effect.setHole(0, 0, 0, 0, 0);
        actor.add_effect_with_name('vibeos-launch', effect);
        const floating = this._iconActor(app, icon, box.w);
        global.window_group.add_child(floating);

        const run = {box, target, actor, frame, effect, floating};
        this._running = run;
        const step = elapsed => {
            const p = clamp((elapsed - START_DELAY_MS) / LAUNCH_MS, 0, 1);
            const g = this._apply(run, p);
            const iconAlpha = 1 - clamp((p * LAUNCH_MS - ICON_ALPHA_DELAY_MS) / ICON_ALPHA_MS, 0, 1);
            effect.setAlpha(1 - iconAlpha);
            floating.visible = iconAlpha > 0;
            floating.set_pivot_point(0.5, 0.5);
            floating.scale_x = g.iconW / box.w;
            floating.scale_y = g.iconH / box.h;
            floating.set_position(g.cx - box.w / 2, g.cy - box.h / 2);
            floating.opacity = Math.round(255 * iconAlpha);
        };
        step(0);
        run.timeline = this._timeline(actor, START_DELAY_MS + LAUNCH_MS, step, () => this._finish());
        run.finish = () => {
            run.timeline?.stop();
            floating.destroy();
            this._reset(actor, effect);
        };
    }

    // ---- a cold start: the splash grows, the window arrives under it, the splash vanishes

    _cold(app, box, icon, uris = null, opener = null) {
        const area = Main.layoutManager.getWorkAreaForMonitor(Main.layoutManager.primaryIndex);
        const splash = new Clutter.Actor({
            background_color: new Cogl.Color({red: SPLASH_RGB[0], green: SPLASH_RGB[1], blue: SPLASH_RGB[2],
                alpha: 255}),
            x: area.x, y: area.y, width: area.width, height: area.height,
            reactive: true,
        });
        const size = this._dp(CROP_START_DP);
        const iconActor = this._iconActor(app, icon, size);
        iconActor.set_position(Math.round((area.width - size) / 2), Math.round((area.height - size) / 2));
        splash.add_child(iconActor);
        global.window_group.add_child(splash);
        const effect = new CropEffect();
        effect.setAlpha(1);
        splash.add_effect_with_name('vibeos-launch', effect);

        const frame = {x: 0, y: 0, width: area.width, height: area.height};
        const run = {box, target: area, actor: splash, frame, effect, app, iconActor, grown: false, window: null};
        this._running = run;
        effect.setHole(0, 0, 0, 0, 0);
        const step = elapsed => this._apply(run, clamp((elapsed - START_DELAY_MS) / LAUNCH_MS, 0, 1));
        if (capturing())
            log(`vibeos: launch ${JSON.stringify({box, target: [area.x, area.y, area.width, area.height]})}`);
        step(0);
        run.timeline = this._timeline(splash, START_DELAY_MS + LAUNCH_MS, step, () => {
            run.timeline = null;
            run.grown = true;
            this._maybeExit(run);
        });

        // no window by the timeout: the splash goes
        const wait = () => {
            run.timeoutId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, SPLASH_TIMEOUT_MS * St.Settings.get().slow_down_factor,
                () => {
                    run.timeoutId = 0;
                    this._finish();
                    return GLib.SOURCE_REMOVE;
                });
        };
        // The window taken may close before the splash goes: LibreOffice's own splash screen, its first window, closes
        // as its main window opens (12-19). Nothing more is done to that window or its actor: the exit went on moving
        // the actor mutter had destroyed (GJS's "already disposed" on every frame) and then activated a window mutter
        // no longer had (a TypeError in Main.activateWindow). The splash waits for the app's next window as for the
        // first, its timeout again from now; one already leaving goes without a window.
        // An app whose process ended with its window (one that crashed as it started) takes the splash with it rather
        // than leave it up over nothing till the timeout, the gestures dead under it. (Not by the app's state: a
        // Shell.App with no window is STOPPED, LibreOffice too between its two windows.)
        const lost = () => {
            run.window?.disconnectObject(run);
            run.windowActor?.disconnectObject(run);
            run.window = null;
            run.windowActor = null;
            if (run.exiting)
                return;
            run.drawn = false;
            if (!run.timeoutId)
                wait();
            const pid = run.pid;
            if (pid > 0 && !run.pollId) {
                run.pollId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, PROCESS_POLL_MS, () => {
                    if (!run.window && running(pid))
                        return GLib.SOURCE_CONTINUE;
                    run.pollId = 0;
                    if (!run.window)
                        this._finish();
                    return GLib.SOURCE_REMOVE;
                });
            }
        };
        const take = (win, actor) => {
            run.window = win;
            run.windowActor = actor;
            run.pid = win.get_pid();
            remember(win, opener, box);
            win.connectObject('unmanaging', lost, run);
        };

        // the app's first window: no map animation, hidden under the splash until it has drawn
        const tracker = Shell.WindowTracker.get_default();
        global.display.connectObject('window-created', (_d, win) => {
            // (one opening as the splash leaves without one shows as any window does)
            if (run.window || run.exiting || win.get_window_type() !== Meta.WindowType.NORMAL)
                return;
            if (tracker.get_window_app(win) && !isAppWindow(win, app))
                return;
            const actor = win.get_compositor_private();
            take(win, actor);
            Main.wm.skipNextEffect(actor);
            actor.opacity = 0;
            actor.connectObject('first-frame', () => {
                run.drawn = true;
                if (run.timeoutId)
                    GLib.source_remove(run.timeoutId);
                run.timeoutId = 0;
                this._maybeExit(run);
            }, run);
        }, run);
        // The start may reach the app running, which brings a window it has to the front and maps none: a player taking
        // the file in its one window, or any app whose window the launch did not find (by its id, as appwindows.js
        // finds them). That window coming to the front is the app ready; the splash waited its whole timeout for a new
        // one before (12-07)
        global.display.connectObject('notify::focus-window', () => {
            const win = global.display.focus_window;
            if (run.window || run.exiting || !win || win.get_window_type() !== Meta.WindowType.NORMAL ||
                !isAppWindow(win, app))
                return;
            take(win, win.get_compositor_private());
            run.drawn = true;
            if (run.timeoutId)
                GLib.source_remove(run.timeoutId);
            run.timeoutId = 0;
            this._maybeExit(run);
        }, run);
        wait();
        run.finish = () => {
            run.timeline?.stop();
            if (run.timeoutId)
                GLib.source_remove(run.timeoutId);
            if (run.pollId)
                GLib.source_remove(run.pollId);
            global.display.disconnectObject(run);
            run.window?.disconnectObject(run);
            run.windowActor?.disconnectObject(run);
            if (run.windowActor) {
                run.windowActor.opacity = 255;
                run.windowActor.translation_y = 0;
            }
            splash.destroy();
        };
        this._activate(app, run, uris);
    }

    // A D-Bus activatable app is started through its bus name first: app.activate() only logs a service that cannot
    // start (masked: the GSM gateway masks Calls and Chatty), and the splash waited its whole timeout for a window
    // that never came, the gestures dead under it (2026-11-04)
    // (uris: the app opens them, a file opened from an app)
    _activate(app, run, uris = null) {
        const start = () => {
            if (!uris) {
                app.activate();
                return;
            }
            try {
                app.get_app_info().launch_uris(uris, global.create_app_launch_context(0, -1));
            } catch (e) {
                if (this._running === run)
                    this._failed(run, app, e);
            }
        };
        if (!app.get_app_info()?.get_boolean('DBusActivatable')) {
            start();
            return;
        }
        const name = app.get_id().replace(/\.desktop$/, '');
        Gio.DBus.session.call('org.freedesktop.DBus', '/org/freedesktop/DBus', 'org.freedesktop.DBus',
            'StartServiceByName', new GLib.Variant('(su)', [name, 0]), null, Gio.DBusCallFlags.NONE, -1, null,
            (bus, res) => {
                try {
                    bus.call_finish(res);
                } catch (e) {
                    if (this._running === run)
                        this._failed(run, app, e);
                    return;
                }
                if (this._running === run)
                    start();
            });
    }

    // the app cannot start: the splash fades where it got to, and a notification says why
    _failed(run, app, error) {
        Gio.DBusError.strip_remote_error(error);
        console.warn(`vibeos: ${app.get_id()} cannot start: ${error.message}`);
        run.timeline?.stop();
        run.timeline = null;
        run.exiting = true;
        const {actor: splash} = run;
        if (splash) {
            run.timeline = this._timeline(splash, FAIL_FADE_MS, t => {
                splash.opacity = Math.round(255 * (1 - clamp(t / FAIL_FADE_MS, 0, 1)));
            }, () => {
                run.timeline = null;
                this._finish();
            });
        } else {
            // a start on the TV has no splash
            this._finish();
        }
        // from the app itself, with its icon
        const source = new MessageTray.Source({title: app.get_name(), icon: app.get_icon()});
        Main.messageTray.add(source);
        source.addNotification(new MessageTray.Notification({
            source,
            /* TRANSLATORS: an app that failed to start; %s is its name */
            title: _("%s can't open").replace('%s', app.get_name()),
            body: /masked/.test(error.message) ? _("It's turned off on this phone") : error.message,
        }));
    }

    // a swipe home or to recents over a splash still waiting for its window: the splash goes
    cancelSplash() {
        if (this._running && !this._running.exiting && this._running.app)
            this._finish();
    }

    // The splash exit: the icon fades, a hole opens from the top
    // centre, the window slides up from SPLASH_SHIFT_DP below
    _maybeExit(run) {
        if (!run.grown || !run.drawn || run.exiting)
            return;
        run.exiting = true;
        const {actor: splash, effect, iconActor} = run;
        this._reset(splash, effect);
        splash.add_effect_with_name('vibeos-launch', effect);
        const [w, h] = splash.get_size();
        const R = Math.sqrt(h * h + (w / 2) * (w / 2)) / SPLASH_SOLID;
        const shift = this._dp(SPLASH_SHIFT_DP);
        // (run.windowActor, not one kept from now: the window may close meanwhile, lost() in _cold)
        if (run.windowActor) {
            run.windowActor.opacity = 255;
            run.windowActor.translation_y = shift;
        }
        const step = t => {
            iconActor.opacity = Math.round(255 * (1 - ICON_FADE.get(clamp(t / SPLASH_ICON_FADE_MS, 0, 1))));
            const lp = clamp((t - SPLASH_REVEAL_DELAY_MS) / SPLASH_REVEAL_MS, 0, 1);
            const dy = shift * (1 - SHIFT.get(lp));
            if (run.windowActor)
                run.windowActor.translation_y = dy;
            effect.setGeometry(splash, [0, 0, w, h], 0, 1 / this._scale());
            // the hole stops at the window's top while it slides: the splash colour fills the gap (the occluding
            // view WM Shell puts there)
            effect.setHole(w / 2, 0, R * REVEAL_RADIUS.get(lp), ALPHA_OUT.get(lp), dy);
        };
        step(0);
        run.timeline = this._timeline(splash, SPLASH_EXIT_MS, step, () => {
            run.timeline = null;
            this._finish();
            // the window taken, or the app's newest should that one have closed meanwhile
            const win = run.window ?? this._lastWindow(run.app);
            if (win && !win.has_focus())
                Main.activateWindow(win);
        });
    }

    _finish() {
        const run = this._running;
        if (!run)
            return;
        this._running = null;
        run.finish?.();
    }

    destroy() {
        this._finish();
        global.display.disconnectObject(this);
        this._attention.destroy();
    }
}
