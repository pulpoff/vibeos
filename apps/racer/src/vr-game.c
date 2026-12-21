/* vr-game: the game in a window (vr-game.h). */
#include "vr-game.h"

#include "vr-audio.h"
#include "vr-hud.h"
#include "vr-mesh.h"
#include "vr-palette.h"
#include "vr-pad.h"
#include "vr-render.h"
#include "vr-screens.h"

#include <glib/gi18n.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <vibeos.h>

typedef enum {
    MODE_MENU,                          /* the demo behind the menu */
    MODE_LOADING,
    MODE_RACE,
    MODE_PAUSED,
    MODE_RESULTS,
} Mode;

/* a map and who holds it: the game, and a race being made on a thread (a cancelled one runs to its end) */
typedef struct {
    VrMap *map;
} MapBox;

static void
map_box_clear (gpointer p)
{
    vr_map_free (((MapBox *) p)->map);
}

static void
map_box_release (MapBox *box)
{
    if (box)
        g_atomic_rc_box_release_full (box, map_box_clear);
}

typedef struct {
    GtkWindow *window;
    GtkWidget *overlay, *area, *pause_button, *screen;
    GSettings *settings;

    VrRender *render;
    VrHud *hud;
    VrAudio *audio;
    VrPad *pad;
    bool gl_failed;

    MapBox *map_box;
    VrMap *map;                         /* map_box's */
    uint64_t map_seed;
    bool map_daily;
    int px_width, px_height;            /* the GL area's, from its resize */
    bool map_dirty;                     /* the renderer has not got it yet */
    VrRace *race;
    bool race_daily;                    /* the race's map is the map of the day */
    Mode mode;
    VrSkill skill;
    GCancellable *loading;
    float done_wait;                    /* since the race ended */

    gint64 last_us;
    double acc;
    VrCar prev[VR_CARS];
    VrPose pose[VR_CARS];
    float pitch_v[VR_CARS], roll_v[VR_CARS];
    VrCamera cam;
    int focus;
    float clock;
    bool portrait;
    bool on_tv;                         /* the window is on a television (a display plugged in, not the panel) */
    VrLook look;                        /* how the cards are laid out for it */
    bool hud_tv;                        /* the HUD's edges kept clear: on a television, or a pad in landscape */
    int tv_check;
    bool started_tv_check;
    int placed_w, placed_h;
    bool was_active;

    /* input */
    bool k_left, k_right, k_gas, k_brake, k_drift, k_boost, k_reset;
    float k_steer;
    VrThumb left, right;
    GdkEventSequence *seq_left, *seq_right;
    gint64 right_down_us;
    bool flicked;
    float boost_pulse, reset_pulse;
    bool touch_device;                  /* the seat has a touch screen */
    int input;                          /* the input played with last (VrInput), -1 none yet */
    int opacity;                        /* the touch controls': 0 faint, 1 medium, 2 clear */
    int races;                          /* races started, ever (the settings') */
    bool hints;                         /* this race explains the controls in words */
    float guide;
    const char *pause_title, *pause_note;
    VrCarInput last_input;

    /* the frame rate */
    bool fps_log;
    bool fps_finish;                    /* RACER_FPS=2: each frame waits for the GPU, to time it whole */
    gint64 stat_start_us;
    int stat_frames;
    double stat_max_ms, stat_render_ms, stat_render_max_ms, stat_sim_max_ms;
    float auto_scale_from;
    bool scale_fixed;
    double win_sum;
    int win_n, fast_windows;
    bool probing, adapt_off;
    double probe_avg;
    float probe_scale;

    /* the environment's */
    bool autopilot;
    bool log_input;                     /* RACER_LOG_INPUT: the input and the speed each second, for the tests */
    float log_next;
    double speed;
    double quit_at, pause_at, race_wall;
    gint64 start_us;
} Game;

static void show_screen (Game *g, GtkWidget *screen);
static void load (Game *g, uint64_t seed, bool daily, bool with_player);

/* ---- the map of the day ---- */

static uint64_t
daily_seed (void)
{
    g_autoptr (GDateTime) now = g_date_time_new_now_local ();
    return (uint64_t) (g_date_time_get_year (now) * 10000 + g_date_time_get_month (now) * 100
                       + g_date_time_get_day_of_month (now));
}

static char *
daily_date (void)
{
    g_autoptr (GDateTime) now = g_date_time_new_now_local ();
    /* TRANSLATORS: the map of the day's date, strftime-style: "21 December" */
    return g_date_time_format (now, _("%-d %B"));
}

static char *
map_label (Game *g)
{
    if (g->race_daily) {
        g_autofree char *date = daily_date ();
        /* TRANSLATORS: %s is the date, "21 December" */
        return g_strdup_printf (_("Map of the day, %s"), date);
    }
    /* TRANSLATORS: a map's number */
    return g_strdup_printf (_("Map %06u"), (unsigned) (g->map_seed % 1000000));
}

/* ---- loading a map and a race, on a thread ---- */

typedef struct {
    uint64_t seed;
    VrSkill skill;
    bool with_player, daily;
    MapBox *box;                        /* a reference: the game's map again, or one made here */
    bool made;
    VrRace *race;
} Load;

static void
load_free (gpointer p)
{
    Load *l = p;
    if (l->race)
        vr_race_free (l->race);
    map_box_release (l->box);
    g_free (l);
}

static void
load_thread (GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    Load *l = data;
    gint64 t0 = g_get_monotonic_time ();
    if (!l->box) {
        l->box = g_atomic_rc_box_new0 (MapBox);
        l->box->map = vr_map_new (l->seed);
        l->made = true;
    }
    gint64 t1 = g_get_monotonic_time ();
    l->race = vr_race_new (l->box->map, l->seed, l->skill, l->with_player);
    g_message ("map %" G_GUINT64_FORMAT ": %.0f ms, race %.0f ms", l->seed, (t1 - t0) / 1000.0,
               (g_get_monotonic_time () - t1) / 1000.0);
    g_task_return_boolean (task, TRUE);
}

static void
place_poses (Game *g)
{
    for (int k = 0; k < VR_CARS; k++) {
        const VrCar *c = &g->race->cars[k];
        g->prev[k] = *c;
        g->pose[k] = (VrPose) { c->x, c->z, c->y, c->heading, 0, 0 };
        g->pitch_v[k] = g->roll_v[k] = 0;
    }
    g->cam.ready = false;
    g->acc = 0;
    g->adapt_off = g->probing = false;
    g->win_sum = 0;
    g->win_n = g->fast_windows = 0;
    g->done_wait = 0;
}

static void
on_loaded (GObject *source, GAsyncResult *res, gpointer data)
{
    Game *g = data;
    GTask *task = G_TASK (res);
    if (g_task_had_error (task) || g_cancellable_is_cancelled (g_task_get_cancellable (task)))
        return;
    Load *l = g_task_get_task_data (task);
    g_clear_object (&g->loading);

    if (g->race)
        vr_race_free (g->race);
    if (l->made) {
        map_box_release (g->map_box);
        g->map_box = l->box;
        l->box = NULL;
        g->map = g->map_box->map;
        g->map_seed = l->seed;
        g->map_daily = l->daily;
        g->map_dirty = true;
    }
    g->race = l->race;
    l->race = NULL;
    g->race_daily = l->daily;
    if (g->autopilot && g->race->player >= 0)
        vr_race_autopilot (g->race, true);
    place_poses (g);
    g->last_us = 0;
    g->k_steer = 0;
    g->boost_pulse = g->reset_pulse = 0;
    if (l->with_player) {
        g->mode = MODE_RACE;
        g->focus = g->race->player;
        g->race_wall = 0;
        /* the controls explained in words in the first two races */
        g->hints = g->races < 2 || g_getenv ("RACER_HINTS");
        /* (the autopilot's races, the tests' and the measurements', not counted) */
        if (!g->autopilot) {
            g->races++;
            if (g->settings)
                g_settings_set_int (g->settings, "races", MIN (g->races, 1000));
        }
        g->guide = 0.0f;
        show_screen (g, NULL);
    } else {
        g->focus = g->race->order[0];
    }
    gtk_widget_set_visible (g->pause_button, g->mode == MODE_RACE);
    gtk_gl_area_queue_render (GTK_GL_AREA (g->area));
}

static void
load (Game *g, uint64_t seed, bool daily, bool with_player)
{
    if (g->loading) {
        g_cancellable_cancel (g->loading);
        g_clear_object (&g->loading);
    }
    Load *l = g_new0 (Load, 1);
    l->seed = seed;
    l->skill = with_player ? g->skill : VR_SKILL_STEADY;
    l->with_player = with_player;
    l->daily = daily;
    if (g->map_box && g->map_seed == seed)
        l->box = g_atomic_rc_box_acquire (g->map_box);
    if (with_player) {
        g->mode = MODE_LOADING;
        show_screen (g, vr_screen_note (_("Drawing the map…")));
    }
    g->loading = g_cancellable_new ();
    GTask *task = g_task_new (NULL, g->loading, on_loaded, g);
    g_task_set_task_data (task, l, load_free);
    g_task_run_in_thread (task, load_thread);
    g_object_unref (task);
}

/* ---- what the game is played with ---- */

/* the pad's look for the prompts: the pad's, or (no pad: the desk's pictures) RACER_PAD_FAMILY's */
static void
pad_look (Game *g, VrPadFamily *family, bool *triggers)
{
    VrPadState pad = { 0 };
    if (g->pad)
        vr_pad_state (g->pad, &pad);
    *family = pad.family;
    *triggers = pad.connected ? pad.triggers : true;
    const char *f = g_getenv ("RACER_PAD_FAMILY");
    if (!pad.connected && f)
        *family = g_str_equal (f, "playstation") ? VR_FAMILY_PLAYSTATION
                  : g_str_equal (f, "nintendo")  ? VR_FAMILY_NINTENDO
                                                 : VR_FAMILY_XBOX;
}

/* what the race is played with: what was used last; before anything is, a pad that is on, else the touch screen if
 * there is one, else the keys. RACER_INPUT=touch|keys|pad says it for the desk's pictures */
static VrInput
input_now (Game *g)
{
    const char *forced = g_getenv ("RACER_INPUT");
    if (forced)
        return g_str_equal (forced, "touch") ? VR_INPUT_TOUCH : g_str_equal (forced, "pad") ? VR_INPUT_PAD
                                                                                          : VR_INPUT_KEYS;
    if (g->input >= 0)
        return (VrInput) g->input;
    VrPadState pad = { 0 };
    if (g->pad)
        vr_pad_state (g->pad, &pad);
    if (pad.connected)
        return VR_INPUT_PAD;
    return g->touch_device ? VR_INPUT_TOUCH : VR_INPUT_KEYS;
}

/* the card's controls and prompts for it; with a pad, the focus ring shown */
static void
refresh_input (Game *g)
{
    VrPadFamily family;
    bool triggers;
    pad_look (g, &family, &triggers);
    VrInput input = input_now (g);
    if (g->screen)
        vr_screen_set_input (g->screen, g->look, input, family, triggers);
    if (input != VR_INPUT_TOUCH)
        gtk_window_set_focus_visible (g->window, TRUE);
}

static void
set_input (Game *g, VrInput input)
{
    if (g->input == (int) input)
        return;
    static const char *const names[3] = { "touch", "keys", "pad" };
    g_message ("input: %s", names[input]);
    g->input = (int) input;
    refresh_input (g);
}

/* ---- the cards ---- */

static void act_quick (void *user);
static void act_daily (void *user);
static void act_skill (void *user, VrSkill skill);
static void act_resume (void *user);
static void act_restart (void *user);
static void act_quit_race (void *user);
static void act_again (void *user);
static void act_new_map (void *user);
static void act_menu (void *user);
static void act_opacity (void *user, int level);

static const VrScreenActions actions = {
    act_quick, act_daily, act_skill, act_resume, act_restart, act_quit_race, act_again, act_new_map, act_menu,
    act_opacity,
};

static void
place_screen (Game *g)
{
    if (!g->screen)
        return;
    bool menu = g->mode == MODE_MENU;
    /* a television's: inside its safe area, 5% in from each edge; the menu a row of cards along the bottom */
    int mx = 20, mt = 20, mb = 28;
    if (g->look != VR_LOOK_HANDHELD) {
        mx = (int) (gtk_widget_get_width (g->overlay) * 0.05f) + 8;
        mt = mb = (int) (gtk_widget_get_height (g->overlay) * 0.05f) + 8;
    }
    gtk_widget_set_margin_start (g->screen, mx);
    gtk_widget_set_margin_end (g->screen, mx);
    gtk_widget_set_margin_top (g->screen, mt);
    gtk_widget_set_margin_bottom (g->screen, mb);
    if (menu && g->look != VR_LOOK_HANDHELD) {
        gtk_widget_set_halign (g->screen, GTK_ALIGN_FILL);
        gtk_widget_set_valign (g->screen, GTK_ALIGN_END);
    } else if (menu && !g->portrait) {
        gtk_widget_set_halign (g->screen, GTK_ALIGN_START);
        gtk_widget_set_valign (g->screen, GTK_ALIGN_CENTER);
    } else {
        gtk_widget_set_halign (g->screen, GTK_ALIGN_CENTER);
        gtk_widget_set_valign (g->screen, menu ? GTK_ALIGN_END : GTK_ALIGN_CENTER);
    }
}

static void
show_screen (Game *g, GtkWidget *screen)
{
    if (g->screen)
        gtk_overlay_remove_overlay (GTK_OVERLAY (g->overlay), g->screen);
    g->screen = screen;
    g_message ("card: %s", screen ? (const char *) g_object_get_data (G_OBJECT (screen), "vr-name") : "none, the race");
    if (!screen) {
        gtk_widget_grab_focus (g->area);
        return;
    }
    gtk_widget_set_size_request (screen, g->look == VR_LOOK_TV_LARGE ? 720 : g->look == VR_LOOK_TV ? 420 : 300, -1);
    gtk_overlay_add_overlay (GTK_OVERLAY (g->overlay), screen);
    place_screen (g);
    refresh_input (g);
    GtkWidget *first = g_object_get_data (G_OBJECT (screen), "vr-first");
    if (first)
        gtk_widget_grab_focus (first);
}

static void
show_menu (Game *g)
{
    g_autofree char *date = daily_date ();
    show_screen (g, vr_screen_menu (&actions, g, g->look, date, g->skill));
}

static void
to_menu (Game *g)
{
    g->mode = MODE_MENU;
    gtk_widget_set_visible (g->pause_button, FALSE);
    show_menu (g);
    load (g, daily_seed (), true, false);
}

static void
act_quick (void *user)
{
    Game *g = user;
    uint64_t seed = (uint64_t) g_random_int_range (1, 1000000);
    load (g, seed, false, true);
}

static void
act_daily (void *user)
{
    Game *g = user;
    load (g, daily_seed (), true, true);
}

static void
act_skill (void *user, VrSkill skill)
{
    Game *g = user;
    g->skill = skill;
    static const char *const names[3] = { "relaxed", "steady", "sharp" };
    if (g->settings)
        g_settings_set_string (g->settings, "skill", names[skill]);
}

static void
act_resume (void *user)
{
    Game *g = user;
    if (g->mode != MODE_PAUSED)
        return;
    g->mode = MODE_RACE;
    g->last_us = 0;
    gtk_widget_set_visible (g->pause_button, TRUE);
    show_screen (g, NULL);
}

static void
show_pause (Game *g)
{
    show_screen (g, vr_screen_pause (&actions, g, g->look, g->pause_title, g->pause_note,
                                     input_now (g) == VR_INPUT_TOUCH ? g->opacity : -1));
}

/* the race paused, for a reason other than the player's: the card says it (NULL: "Paused") */
static void
pause_race_for (Game *g, const char *title, const char *note)
{
    if (g->mode != MODE_RACE)
        return;
    g->mode = MODE_PAUSED;
    g->pause_title = title ? title : _("Paused");
    g->pause_note = note;
    gtk_widget_set_visible (g->pause_button, FALSE);
    show_pause (g);
    if (g->audio)
        vr_audio_play (g->audio, VR_SND_CLICK, 1.0f);
}

static void
pause_race (Game *g)
{
    pause_race_for (g, NULL, NULL);
}

static void
act_restart (void *user)
{
    Game *g = user;
    load (g, g->map_seed, g->race_daily, true);
}

static void
act_quit_race (void *user)
{
    to_menu (user);
}

static void
act_again (void *user)
{
    act_restart (user);
}

static void
act_new_map (void *user)
{
    act_quick (user);
}

static void
act_menu (void *user)
{
    to_menu (user);
}

static void
act_opacity (void *user, int level)
{
    Game *g = user;
    static const char *const names[3] = { "low", "medium", "high" };
    g->opacity = CLAMP (level, 0, 2);
    if (g->settings)
        g_settings_set_string (g->settings, "controls-opacity", names[g->opacity]);
}

static void
show_results (Game *g)
{
    g->mode = MODE_RESULTS;
    gtk_widget_set_visible (g->pause_button, FALSE);
    g_autofree char *label = map_label (g);
    show_screen (g, vr_screen_results (&actions, g, g->look, g->race, label, !g->race_daily));
}

/* ---- input ---- */

static void
compose_input (Game *g, VrCarInput *in, float dt)
{
    VrPadState pad = { 0 };
    if (g->pad)
        vr_pad_state (g->pad, &pad);
    float want = (g->k_right ? 1.0f : 0.0f) - (g->k_left ? 1.0f : 0.0f);
    float rate = (fabsf (want) > fabsf (g->k_steer) || want * g->k_steer < 0.0f) ? 5.0f : 9.0f;
    g->k_steer += vr_clampf (want - g->k_steer, -rate * dt, rate * dt);

    float touch_steer = 0.0f, touch_brake = 0.0f;
    bool touch_drift = false;
    if (g->left.active) {
        float range = 56.0f;
        touch_steer = vr_clampf ((g->left.x - g->left.x0) / range, -1.0f, 1.0f);
        if (fabsf (touch_steer) < 0.06f)
            touch_steer = 0.0f;
    }
    if (g->right.active) {
        float down = g->right.y - g->right.y0;
        touch_brake = vr_clampf ((down - 18.0f) / 50.0f, 0.0f, 1.0f);
        bool held = g_get_monotonic_time () - g->right_down_us > 150000;
        touch_drift = held && touch_brake <= 0.0f && !g->flicked;
    }
    *in = (VrCarInput) { 0 };
    in->steer = vr_clampf (g->k_steer + pad.steer + touch_steer, -1.0f, 1.0f);
    float gas = fmaxf (g->k_gas ? 1.0f : 0.0f, pad.gas);
    in->brake = fmaxf (fmaxf (g->k_brake ? 1.0f : 0.0f, pad.brake), touch_brake);
    /* played by touch, the gas is on: the right thumb brakes */
    if (input_now (g) == VR_INPUT_TOUCH)
        gas = in->brake > 0.0f ? 0.0f : 1.0f;
    in->throttle = gas;
    in->drift = g->k_drift || pad.drift || touch_drift;
    in->boost = g->k_boost || pad.boost || g->boost_pulse > 0.0f;
    in->reset = g->k_reset || pad.reset || g->reset_pulse > 0.0f;
}

static gboolean
on_key (GtkEventControllerKey *c, guint keyval, guint keycode, GdkModifierType state, Game *g, bool down)
{
    if (down)
        set_input (g, VR_INPUT_KEYS);
    if (g->mode != MODE_RACE) {
        if (down && keyval == GDK_KEY_Escape) {
            if (g->mode == MODE_PAUSED)
                act_resume (g);
            else if (g->mode == MODE_RESULTS)
                to_menu (g);
            else
                return FALSE;
            return TRUE;
        }
        return FALSE;
    }
    switch (keyval) {
    case GDK_KEY_Left:
    case GDK_KEY_a:
    case GDK_KEY_A:
        g->k_left = down;
        break;
    case GDK_KEY_Right:
    case GDK_KEY_d:
    case GDK_KEY_D:
        g->k_right = down;
        break;
    case GDK_KEY_Up:
    case GDK_KEY_w:
    case GDK_KEY_W:
        g->k_gas = down;
        break;
    case GDK_KEY_Down:
    case GDK_KEY_s:
    case GDK_KEY_S:
        g->k_brake = down;
        break;
    case GDK_KEY_space:
        g->k_drift = down;
        break;
    case GDK_KEY_Shift_L:
    case GDK_KEY_Shift_R:
        g->k_boost = down;
        break;
    case GDK_KEY_r:
    case GDK_KEY_R:
        g->k_reset = down;
        break;
    case GDK_KEY_Escape:
    case GDK_KEY_p:
    case GDK_KEY_P:
        if (down)
            pause_race (g);
        break;
    default:
        return FALSE;
    }
    return TRUE;
}

static gboolean
on_key_pressed (GtkEventControllerKey *c, guint keyval, guint keycode, GdkModifierType state, Game *g)
{
    return on_key (c, keyval, keycode, state, g, true);
}

static void
on_key_released (GtkEventControllerKey *c, guint keyval, guint keycode, GdkModifierType state, Game *g)
{
    on_key (c, keyval, keycode, state, g, false);
}

static gboolean
on_touch (GtkEventControllerLegacy *c, GdkEvent *e, Game *g)
{
    GdkEventType t = gdk_event_get_event_type (e);
    if (t != GDK_TOUCH_BEGIN && t != GDK_TOUCH_UPDATE && t != GDK_TOUCH_END && t != GDK_TOUCH_CANCEL)
        return FALSE;
    g->touch_device = true;
    if (t == GDK_TOUCH_BEGIN)
        set_input (g, VR_INPUT_TOUCH);
    if (g->mode != MODE_RACE)
        return FALSE;
    GdkEventSequence *seq = gdk_event_get_event_sequence (e);
    double x, y;
    gdk_event_get_position (e, &x, &y);
    float width = (float) gtk_widget_get_width (g->area);
    if (t == GDK_TOUCH_BEGIN) {
        if (x < width * 0.5f && !g->seq_left) {
            g->seq_left = seq;
            g->left = (VrThumb) { true, (float) x, (float) y, (float) x, (float) y };
        } else if (x >= width * 0.5f && !g->seq_right) {
            g->seq_right = seq;
            g->right = (VrThumb) { true, (float) x, (float) y, (float) x, (float) y };
            g->right_down_us = g_get_monotonic_time ();
            g->flicked = false;
        }
        return TRUE;
    }
    VrThumb *thumb = seq == g->seq_left ? &g->left : seq == g->seq_right ? &g->right : NULL;
    if (!thumb)
        return TRUE;
    if (t == GDK_TOUCH_UPDATE) {
        thumb->x = (float) x;
        thumb->y = (float) y;
        if (thumb == &g->left) {
            /* past the slider's end the slider follows the thumb */
            float range = 56.0f;
            if (thumb->x - thumb->x0 > range)
                thumb->x0 = thumb->x - range;
            if (thumb->x0 - thumb->x > range)
                thumb->x0 = thumb->x + range;
        } else if (!g->flicked && thumb->y0 - thumb->y > 36.0f
                   && g_get_monotonic_time () - g->right_down_us < 350000) {
            g->flicked = true;
            g->boost_pulse = 0.12f;
        }
        return TRUE;
    }
    thumb->active = false;
    if (thumb == &g->left)
        g->seq_left = NULL;
    else
        g->seq_right = NULL;
    return TRUE;
}

static void
on_pause_clicked (GtkButton *b, Game *g)
{
    pause_race (g);
}

static void
on_long_press (GtkGestureLongPress *gesture, double x, double y, Game *g)
{
    gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
    if (g->mode == MODE_RACE)
        g->reset_pulse = 0.7f;
}

static void
on_pad (VrPadButton b, void *user)
{
    Game *g = user;
    GtkWidget *focus = gtk_root_get_focus (GTK_ROOT (g->window));
    if (b == VR_PAD_DISCONNECTED) {
        /* the pad that played went: the race waits for it, or for a thumb */
        bool was = input_now (g) == VR_INPUT_PAD;
        if (g->input == VR_INPUT_PAD)
            g->input = -1;
        refresh_input (g);
        if (was && g->mode == MODE_RACE)
            pause_race_for (g, _("Controller disconnected"),
                            g->touch_device ? _("Turn it on again, or play on by touch.")
                                            : _("Turn it on again, or play on with the keys."));
        return;
    }
    /* a pad turned on, or played: it takes over (the touch controls go) */
    if (g->input != VR_INPUT_PAD)
        set_input (g, VR_INPUT_PAD);
    else if (b == VR_PAD_CONNECTED)
        refresh_input (g);
    switch (b) {
    case VR_PAD_PAUSE:
        if (g->mode == MODE_RACE)
            pause_race (g);
        else if (g->mode == MODE_PAUSED)
            act_resume (g);
        break;
    case VR_PAD_BACK:
        if (g->mode == MODE_PAUSED)
            act_resume (g);
        else if (g->mode == MODE_RESULTS)
            to_menu (g);
        break;
    case VR_PAD_CHOOSE:
        if (g->mode != MODE_RACE && focus && g->screen && gtk_widget_is_ancestor (focus, g->screen))
            gtk_widget_activate (focus);
        else if (g->mode != MODE_RACE && g->screen) {
            GtkWidget *first = g_object_get_data (G_OBJECT (g->screen), "vr-first");
            if (first)
                gtk_widget_grab_focus (first);
        }
        break;
    case VR_PAD_UP:
    case VR_PAD_DOWN:
    case VR_PAD_LEFT:
    case VR_PAD_RIGHT:
        if (g->mode != MODE_RACE && g->screen) {
            gtk_window_set_focus_visible (g->window, TRUE);
            /* the focus elsewhere (on the map): first to the card's first button */
            if (!focus || !gtk_widget_is_ancestor (focus, g->screen)) {
                GtkWidget *first = g_object_get_data (G_OBJECT (g->screen), "vr-first");
                if (first)
                    gtk_widget_grab_focus (first);
                break;
            }
            GtkDirectionType d = b == VR_PAD_UP     ? GTK_DIR_UP
                                 : b == VR_PAD_DOWN ? GTK_DIR_DOWN
                                 : b == VR_PAD_LEFT ? GTK_DIR_LEFT
                                                    : GTK_DIR_RIGHT;
            if (!gtk_widget_child_focus (g->screen, d)) {
                GtkWidget *first = g_object_get_data (G_OBJECT (g->screen), "vr-first");
                if (first && !(focus && gtk_widget_is_ancestor (focus, g->screen)))
                    gtk_widget_grab_focus (first);
            }
            GtkWidget *now = gtk_root_get_focus (GTK_ROOT (g->window));
            while (now && !g_object_get_data (G_OBJECT (now), "vr-label") && !GTK_IS_TOGGLE_BUTTON (now))
                now = gtk_widget_get_parent (now);
            if (now)
                g_message ("focus: %s", g_object_get_data (G_OBJECT (now), "vr-label")
                                            ? (const char *) g_object_get_data (G_OBJECT (now), "vr-label")
                                            : gtk_button_get_label (GTK_BUTTON (now)));
        }
        break;
    default:
        break;
    }
}

/* ---- each frame ---- */

static float
wrapf (float a)
{
    while (a > VR_PI)
        a -= VR_TAU;
    while (a < -VR_PI)
        a += VR_TAU;
    return a;
}

static void
events (Game *g)
{
    const VrRace *race = g->race;
    int me = race->player;
    bool hear = g->mode == MODE_RACE && me >= 0;
    for (int i = 0; i < race->n_events && hear; i++) {
        const VrEvent *e = &race->events[i];
        if (e->car >= 0 && e->car != me)
            continue;
        switch (e->type) {
        case VR_EV_COUNT:
            vr_audio_play (g->audio, VR_SND_COUNT, 1.0f);
            break;
        case VR_EV_GO:
            vr_audio_play (g->audio, VR_SND_GO, 1.0f);
            break;
        case VR_EV_PIN:
            vr_audio_play (g->audio, VR_SND_PIN, 1.0f);
            break;
        case VR_EV_FINISH:
            vr_audio_play (g->audio, VR_SND_FINISH, 1.0f);
            break;
        case VR_EV_BOOST:
            vr_audio_play (g->audio, VR_SND_BOOST, 1.0f);
            break;
        case VR_EV_DROP:
            vr_audio_play (g->audio, VR_SND_DROP, 1.0f);
            break;
        case VR_EV_BUMP:
            vr_audio_play (g->audio, VR_SND_BUMP, vr_clampf (e->value / 14.0f, 0.1f, 1.0f));
            if (g->pad)
                vr_pad_rumble (g->pad, vr_clampf (e->value / 14.0f, 0.2f, 1.0f), 0.3f, 140);
            break;
        case VR_EV_JUMP:
            vr_audio_play (g->audio, VR_SND_JUMP, 1.0f);
            break;
        case VR_EV_LAND:
            vr_audio_play (g->audio, VR_SND_LAND, vr_clampf (e->value / 14.0f, 0.1f, 1.0f));
            if (g->pad)
                vr_pad_rumble (g->pad, vr_clampf (e->value / 18.0f, 0.1f, 0.8f), 0.2f, 100);
            break;
        case VR_EV_SPLASH:
            vr_audio_play (g->audio, VR_SND_SPLASH, 1.0f);
            break;
        case VR_EV_RESET:
            vr_audio_play (g->audio, VR_SND_RESET, 1.0f);
            break;
        default:
            break;
        }
    }
}

static void
update_poses (Game *g, float alpha, float dt)
{
    for (int k = 0; k < VR_CARS; k++) {
        const VrCar *c = &g->race->cars[k], *p = &g->prev[k];
        VrPose *o = &g->pose[k];
        bool jumped = fabsf (c->x - p->x) + fabsf (c->z - p->z) > 6.0f;     /* a reset */
        float a = jumped ? 1.0f : alpha;
        o->x = p->x + (c->x - p->x) * a;
        o->z = p->z + (c->z - p->z) * a;
        o->y = p->y + (c->y - p->y) * a;
        o->heading = p->heading + wrapf (c->heading - p->heading) * a;
        /* the body on its springs: the nose down braking, up speeding; leaning out of a turn; in the air, the nose
         * with the flight */
        float accel = (vr_car_forward_speed (c) - vr_car_forward_speed (p)) / VR_DT;
        float pitch = vr_clampf (accel * 0.0045f, -0.09f, 0.07f);
        if (c->airborne)
            pitch = vr_clampf (c->vy * 0.022f, -0.3f, 0.25f);
        float roll = vr_clampf (-c->yaw_rate * vr_car_forward_speed (c) * 0.0045f, -0.12f, 0.12f);
        /* a drift leans it out further */
        if (c->drifting)
            roll = vr_clampf (roll - c->slip * 0.006f, -0.16f, 0.16f);
        if (dt > 0.0f) {
            g->pitch_v[k] += ((pitch - o->pitch) * 140.0f - g->pitch_v[k] * 16.0f) * dt;
            o->pitch += g->pitch_v[k] * dt;
            g->roll_v[k] += ((roll - o->roll) * 140.0f - g->roll_v[k] * 16.0f) * dt;
            o->roll += g->roll_v[k] * dt;
        }

        /* the wheels: the front ones turned as far as the turn asks (against it in a drift), all rolling with the
         * speed */
        float fwd = vr_car_forward_speed (c);
        float steer = vr_clampf (c->yaw_rate * 2.2f / fmaxf (fabsf (fwd), 5.0f), -0.5f, 0.5f);
        if (fwd < 0.0f)
            steer = -steer;
        if (c->drifting)
            steer = vr_clampf (-steer * 0.8f, -0.5f, 0.5f);
        VrWheelSpec ws;
        vr_car_wheels (g->race->body[k], &ws);
        if (dt > 0.0f) {
            o->steer += (steer - o->steer) * fminf (1.0f, dt * 12.0f);
            if (!c->airborne || fabsf (fwd) > 1.0f)
                o->spin = fmodf (o->spin + fwd * dt / ws.radius, VR_TAU * 64.0f);
        }

        /* puffs: ink while boosting, dust in a drift or off the road at speed, spray in the shallows */
        float speed = vr_car_speed (c);
        o->dust = 0.0f;
        if (!c->airborne && g->race->phase == VR_PHASE_RACE) {
            int kind = c->surface == VR_SURF_SAND ? VR_DUST_SAND : c->surface == VR_SURF_MEADOW ? VR_DUST_MEADOW
                       : c->surface == VR_SURF_SHALLOW ? VR_DUST_WATER : VR_DUST_ROAD;
            if (c->boost_left > 0.0f) {
                o->dust = 1.0f;
                kind = VR_DUST_INK;
            } else if (c->drifting && speed > 6.0f) {
                o->dust = vr_clampf (fabsf (c->slip) / 8.0f, 0.3f, 1.0f);
            } else if (kind != VR_DUST_ROAD && speed > 9.0f) {
                o->dust = vr_clampf ((speed - 9.0f) / 14.0f, 0.15f, kind == VR_DUST_WATER ? 1.0f : 0.6f);
            }
            o->dust_kind = kind;
        }
    }
}

static void
stats (Game *g, gint64 now, double frame_ms)
{
    if (!g->stat_start_us)
        g->stat_start_us = now;
    g->stat_frames++;
    if (frame_ms > g->stat_max_ms)
        g->stat_max_ms = frame_ms;
    double span = (now - g->stat_start_us) / 1e6;
    if (span < 5.0)
        return;
    double fps = g->stat_frames / span;
    if (g->fps_log && g->render)
        g_message ("fps %.1f, frame %.1f ms (slowest %.1f), drawing %.1f ms%s (slowest %.1f), the race's steps at "
                   "most %.1f ms a frame, scene at %.2f of the pixels",
                   fps, 1000.0 / fps, g->stat_max_ms, g->stat_render_ms / g->stat_frames,
                   g->fps_finish ? " (CPU and GPU)" : " on the CPU", g->stat_render_max_ms, g->stat_sim_max_ms,
                   vr_render_get_scale (g->render) * vr_render_get_scale (g->render));
    g->stat_start_us = now;
    g->stat_frames = 0;
    g->stat_max_ms = 0;
    g->stat_render_ms = 0;
    g->stat_render_max_ms = 0;
    g->stat_sim_max_ms = 0;
}

/* fewer pixels when the frames come late, more again when they come early for long. Each two seconds' frames are
 * averaged; after a step down the next two seconds say whether it helped: if not, the pace is not the scene's (the
 * compositor's, a slow display's) and the step is undone and no other is tried in this race */
static void
adapt_scale (Game *g, double frame_s)
{
    if (g->scale_fixed || !g->render || g->mode != MODE_RACE || g->adapt_off || vr_race_time (g->race) < 1.0f)
        return;
    g->win_sum += frame_s;
    g->win_n++;
    if (g->win_sum < 2.0)
        return;
    double avg = g->win_sum / g->win_n;
    g->win_sum = 0;
    g->win_n = 0;
    double period = 1.0 / 60.0;
    GdkSurface *surface = gtk_native_get_surface (GTK_NATIVE (g->window));
    GdkMonitor *monitor = surface ? gdk_display_get_monitor_at_surface (gdk_surface_get_display (surface), surface)
                                  : NULL;
    if (monitor && gdk_monitor_get_refresh_rate (monitor) > 20000)
        period = 1000.0 / gdk_monitor_get_refresh_rate (monitor);
    float s = vr_render_get_scale (g->render);
    if (g->probing) {
        g->probing = false;
        if (avg > g->probe_avg * 0.92) {
            vr_render_set_scale (g->render, g->probe_scale);
            g->adapt_off = true;
            if (g->fps_log)
                g_message ("fewer pixels did not help (%.1f ms a frame, %.1f before): back to %.2f", avg * 1000,
                           g->probe_avg * 1000, g->probe_scale);
            return;
        }
    }
    if (avg > period * 1.2 && s > 0.5f) {
        g->probing = true;
        g->probe_avg = avg;
        g->probe_scale = s;
        g->fast_windows = 0;
        vr_render_set_scale (g->render, s - 0.1f);
    } else if (avg < period * 1.05 && s < g->auto_scale_from) {
        if (++g->fast_windows >= 4) {
            vr_render_set_scale (g->render, fminf (s + 0.05f, g->auto_scale_from));
            g->fast_windows = 0;
        }
    } else {
        g->fast_windows = 0;
    }
}

/* ---- a television ---- */

/* whether the window is on a display plugged into the phone (HDMI, DisplayPort) rather than its own panel (DSI, eDP;
 * a desk's headless or virtual ones are not televisions either). RACER_TV=1 or 0 says it for the desk */
static bool
on_tv_monitor (Game *g)
{
    const char *forced = g_getenv ("RACER_TV");
    if (forced)
        return atoi (forced) != 0;
    GdkSurface *surface = gtk_native_get_surface (GTK_NATIVE (g->window));
    GdkMonitor *monitor = surface ? gdk_display_get_monitor_at_surface (gdk_surface_get_display (surface), surface)
                                  : NULL;
    const char *connector = monitor ? gdk_monitor_get_connector (monitor) : NULL;
    if (!connector)
        return false;
    static const char *const panels[] = { "DSI", "eDP", "LVDS", "DPI", "Meta-", "headless", "Virtual", "WL-", "X11-" };
    for (unsigned i = 0; i < G_N_ELEMENTS (panels); i++)
        if (g_str_has_prefix (connector, panels[i]))
            return false;
    return true;
}

/* the card in front again, laid out for where the window is now */
static void
rebuild_screen (Game *g)
{
    switch (g->mode) {
    case MODE_MENU:
        show_menu (g);
        break;
    case MODE_PAUSED:
        show_pause (g);
        break;
    case MODE_RESULTS:
        show_results (g);
        break;
    default:
        place_screen (g);
        break;
    }
}

/* plugged in or out mid-game: the race waits, the cards are laid out again; on the television full screen */
static void
check_tv (Game *g, int width, int height)
{
    bool tv = on_tv_monitor (g);
    int short_side = MIN (width, height);
    VrLook look = !tv ? VR_LOOK_HANDHELD : short_side >= 760 ? VR_LOOK_TV_LARGE : VR_LOOK_TV;
    if (tv != g->on_tv) {
        g->on_tv = tv;
        g_message ("%s", tv ? "on a television" : "on the phone's own screen");
        GdkSurface *surface = gtk_native_get_surface (GTK_NATIVE (g->window));
        GdkMonitor *monitor = surface ? gdk_display_get_monitor_at_surface (gdk_surface_get_display (surface), surface)
                                      : NULL;
        if (tv && monitor)
            gtk_window_fullscreen_on_monitor (g->window, monitor);
        else if (!tv && vibeos_window_mode_enabled ())
            gtk_window_unfullscreen (g->window);
        if (g->mode == MODE_RACE && g->started_tv_check)
            pause_race (g);
    }
    g->started_tv_check = true;
    if (look != g->look) {
        g->look = look;
        if (look == VR_LOOK_TV_LARGE)
            gtk_widget_add_css_class (g->overlay, "vr-tv");
        else
            gtk_widget_remove_css_class (g->overlay, "vr-tv");
        rebuild_screen (g);
    }
}

static gboolean
tick (GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
    Game *g = data;
    gint64 now = gdk_frame_clock_get_frame_time (clock);
    float dt = g->last_us ? (float) ((now - g->last_us) / 1e6) : 0.0f;
    g->last_us = now;
    dt = vr_clampf (dt, 0.0f, 0.1f);
    g->clock += dt;
    if (!g->start_us)
        g->start_us = now;
    double wall = (now - g->start_us) / 1e6;
    if (g->quit_at > 0 && wall > g->quit_at) {
        gtk_window_close (g->window);
        return G_SOURCE_REMOVE;
    }
    stats (g, now, dt * 1000.0);
    adapt_scale (g, dt);

    int width = gtk_widget_get_width (g->area), height = gtk_widget_get_height (g->area);
    bool portrait = height > width;
    /* a large landscape screen, seen from further off (a television at its own scale): the cards' type and buttons
     * larger; a docked phone's television, at the phone's scale, has the phone's cards, already large there */
    /* (before its first layout the area has no size yet) */
    if (width > 0 && height > 0 && g->tv_check-- <= 0) {
        g->tv_check = 15;
        check_tv (g, width, height);
    }
    /* the cards' margins follow the size (a television's safe area is a share of it) */
    if (width != g->placed_w || height != g->placed_h) {
        g->placed_w = width;
        g->placed_h = height;
        place_screen (g);
    }
    /* the display's edges kept clear of a television's overscan: there, or wherever a pad plays in landscape */
    g->hud_tv = g->on_tv || (!portrait && input_now (g) == VR_INPUT_PAD);
    if (portrait != g->portrait) {
        g->portrait = portrait;
        place_screen (g);
    }

    if (!g->race) {
        gtk_gl_area_queue_render (GTK_GL_AREA (g->area));
        return G_SOURCE_CONTINUE;
    }
    bool running = (g->mode == MODE_RACE || g->mode == MODE_MENU || g->mode == MODE_LOADING)
                   && g->race->phase != VR_PHASE_DONE;
    if (g->mode == MODE_LOADING && g->race->player >= 0)
        running = false;
    if (g->mode == MODE_RACE) {
        g->race_wall += dt;
        if (g->pause_at > 0 && g->race_wall > g->pause_at) {
            g->pause_at = 0;
            pause_race (g);
            running = false;
        }
    }
    if (running) {
        g->acc += dt * g->speed;
        int steps = 0, max_steps = (int) (12 * g->speed);
        gint64 sim_t0 = g_get_monotonic_time ();
        while (g->acc >= VR_DT && steps < max_steps) {
            VrCarInput in;
            compose_input (g, &in, VR_DT);
            g->last_input = in;
            memcpy (g->prev, g->race->cars, sizeof g->prev);
            vr_race_step (g->race, &in);
            events (g);
            g->acc -= VR_DT;
            g->boost_pulse = fmaxf (0.0f, g->boost_pulse - VR_DT);
            g->reset_pulse = fmaxf (0.0f, g->reset_pulse - VR_DT);
            steps++;
            if (g->race->phase == VR_PHASE_DONE)
                break;
        }
        if (steps == max_steps)
            g->acc = 0;
        g->stat_sim_max_ms = fmax (g->stat_sim_max_ms, (g_get_monotonic_time () - sim_t0) / 1000.0);
    }
    if (g->log_input && g->mode == MODE_RACE && g->race->player >= 0 && (g->log_next -= dt) <= 0.0f) {
        g->log_next = 1.0f;
        const VrCar *c = &g->race->cars[g->race->player];
        static const char *const names[3] = { "touch", "keys", "pad" };
        g_message ("race: %.1f s, %s, steer %.2f gas %.2f brake %.2f drift %d boost %d, speed %.1f, pin %d",
                   vr_race_time (g->race), names[input_now (g)], g->last_input.steer, g->last_input.throttle,
                   g->last_input.brake, g->last_input.drift, g->last_input.boost, vr_car_speed (c),
                   g->race->next_pin[g->race->player]);
    }
    if (g->mode == MODE_MENU) {
        /* the camera on the demo's leader, changing only when the lead does for a while */
        int lead = g->race->order[0];
        if (lead != g->focus && g->race->step % (VR_HZ * 4) == 0)
            g->focus = lead;
        if (g->race->phase == VR_PHASE_DONE && !g->loading)
            load (g, g->map_seed, g->map_daily, false);
    }
    update_poses (g, (float) (g->acc / VR_DT), dt);
    VrFrame f = { g->race, { { 0 } }, g->focus, g->clock };
    memcpy (f.poses, g->pose, sizeof f.poses);
    /* over the menu's card (low on a phone, at the left on a wide screen) the car is shown clear of it */
    float place = g->mode == MODE_MENU ? ((portrait || g->look != VR_LOOK_HANDHELD) ? -0.75f : 0.3f) : 1.0f;
    g->cam.place += (place - g->cam.place) * fminf (1.0f, dt * 2.0f);
    vr_camera_update (&g->cam, &f, MAX (width, 1), MAX (height, 1), dt);
    if (g_getenv ("RACER_CLOSEUP")) {
        g->cam.span = (float) g_ascii_strtod (g_getenv ("RACER_CLOSEUP"), NULL);
        g->cam.place = 0.0f;
    }

    if (g->mode == MODE_RACE && g->race->phase == VR_PHASE_DONE) {
        g->done_wait += dt;
        if (g->done_wait > 1.2f)
            show_results (g);
    }

    /* what is heard */
    if (g->audio) {
        VrAudioState s = { 0 };
        int me = g->race->player;
        if (me >= 0 && (g->mode == MODE_RACE || g->mode == MODE_RESULTS)) {
            const VrCar *c = &g->race->cars[me];
            float speed = vr_car_speed (c);
            s.engine = true;
            s.speed = vr_clampf (speed / 30.0f, 0.0f, 1.0f);
            s.throttle = g->race->phase == VR_PHASE_DONE ? 0.0f : g->last_input.throttle;
            s.drift = c->drifting && !c->airborne ? vr_clampf (fabsf (c->slip) / 7.0f, 0.0f, 1.0f) : 0.0f;
            s.rough = (!c->airborne && (c->surface == VR_SURF_MEADOW || c->surface == VR_SURF_SAND))
                          ? vr_clampf (speed / 20.0f, 0.0f, 1.0f)
                          : 0.0f;
            s.boosting = c->boost_left > 0.0f;
            s.airborne = c->airborne;
            s.volume = g->mode == MODE_RACE ? 1.0f : 0.4f;
        }
        /* the map's music: calm under the menu and the results, the band in the race, busier on the last stretch */
        s.music_seed = g->map_seed;
        s.music = g->mode == MODE_PAUSED ? 3 : g->mode == MODE_RACE ? 1 : 0;
        if (g->mode == MODE_RACE && me >= 0 && g->race->next_pin[me] >= g->race->map->n_pins - 1
            && g->race->finish_step[me] < 0)
            s.music = 2;
        if (g_getenv ("RACER_NO_MUSIC"))
            s.music = -1;
        vr_audio_set (g->audio, &s);
    }

    {
        float t = vr_race_time (g->race);
        float want = (g->hints && t < 6.0f && g->mode == MODE_RACE) ? 1.0f : 0.0f;
        g->guide += (want - g->guide) * fminf (1.0f, dt * 2.0f);
    }
    gtk_gl_area_queue_render (GTK_GL_AREA (g->area));
    return G_SOURCE_CONTINUE;
}

/* ---- drawing ---- */

static void
on_realize (GtkGLArea *area, Game *g)
{
    gtk_gl_area_make_current (area);
    if (gtk_gl_area_get_error (area)) {
        g_warning ("no OpenGL ES: %s", gtk_gl_area_get_error (area)->message);
        g->gl_failed = true;
        return;
    }
    g_message ("%s, %s", (const char *) glGetString (GL_VERSION), (const char *) glGetString (GL_RENDERER));
    g->render = vr_render_new ();
    g->hud = vr_hud_new ();
    g->map_dirty = g->map != NULL;
}

static void
on_unrealize (GtkGLArea *area, Game *g)
{
    gtk_gl_area_make_current (area);
    if (gtk_gl_area_get_error (area))
        return;
    vr_render_free (g->render);
    vr_hud_free (g->hud);
    g->render = NULL;
    g->hud = NULL;
}

static void
on_resize (GtkGLArea *area, int width, int height, Game *g)
{
    g->px_width = width;
    g->px_height = height;
}

static gboolean
on_render (GtkGLArea *area, GdkGLContext *context, Game *g)
{
    VrRgb paper = VR_PAPER;
    if (g->gl_failed || !g->render)
        return FALSE;
    GLint fb = 0;
    glGetIntegerv (GL_DRAW_FRAMEBUFFER_BINDING, &fb);
    int width = g->px_width, height = g->px_height;
    if (width <= 0 || height <= 0)
        return FALSE;
    if (!g->auto_scale_from) {
        /* the scene's pixels: about 1.6 million at most at first, fewer if the frames come late */
        const char *forced = g_getenv ("RACER_SCALE");
        float s = forced ? (float) g_ascii_strtod (forced, NULL) : fminf (1.0f, sqrtf (1.6e6f / (float) (width * height)));
        g->scale_fixed = forced != NULL;
        g->auto_scale_from = vr_clampf (s, 0.4f, 1.0f);
        vr_render_set_scale (g->render, g->auto_scale_from);
    }
    if (g->map_dirty && g->map) {
        gint64 t0 = g_get_monotonic_time ();
        vr_render_set_map (g->render, g->map);
        g_message ("map's meshes: %.0f ms", (g_get_monotonic_time () - t0) / 1000.0);
        g->map_dirty = false;
    }
    if (!g->race || g->map_dirty) {
        glClearColor (paper.r, paper.g, paper.b, 1.0f);
        glClear (GL_COLOR_BUFFER_BIT);
        return TRUE;
    }
    gint64 t0 = g_get_monotonic_time ();
    VrFrame f = { g->race, { { 0 } }, g->focus, g->clock };
    memcpy (f.poses, g->pose, sizeof f.poses);
    if (g_getenv ("RACER_SHOWROOM")) {
        /* the four bodies in a row, each its own colour and pattern, seen from the front quarter, wheels rolling */
        int shift = g_getenv ("RACER_SHOWROOM_PATTERN") ? atoi (g_getenv ("RACER_SHOWROOM_PATTERN")) : 1;
        VrShowroom sh = { 4, { { 0 } }, { 0, 1, 2, 3 }, { 0, 1, 2, 3 }, { shift & 3, (1 + shift) & 3, (2 + shift) & 3, (3 + shift) & 3 },
                          0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
        sh.yaw = (float) g_ascii_strtod (g_getenv ("RACER_SHOWROOM"), NULL);
        sh.pitch = 0.62f;
        sh.span = height > width ? 8.0f : 7.0f;
        for (int k = 0; k < 4; k++) {
            float along = ((float) k - 1.5f) * 3.4f;
            sh.poses[k] = (VrPose) { -sinf (sh.yaw) * along, cosf (sh.yaw) * along, 0.0f, sh.yaw + VR_PI - 0.7f, 0, 0,
                                     k == 2 ? 0.3f : 0.0f, g->clock * 6.0f, 0, 0 };
        }
        if (height > width) {
            for (int k = 0; k < 4; k++) {
                float along = ((float) k - 1.5f) * 2.9f;
                sh.poses[k].x = cosf (sh.yaw) * along;
                sh.poses[k].z = sinf (sh.yaw) * along;
            }
        }
        sh.span = height > width ? 13.0f : 9.5f;
        vr_render_draw_showroom (g->render, &sh, width, height, (GLuint) fb);
        return TRUE;
    }
    vr_render_draw (g->render, &f, &g->cam, width, height, (GLuint) fb);
    if (g->mode == MODE_RACE || g->mode == MODE_PAUSED || g->mode == MODE_RESULTS) {
        float scale = (float) width / (float) MAX (gtk_widget_get_width (GTK_WIDGET (area)), 1);
        VrHudFrame h = { 0 };
        h.race = g->race;
        h.focus = g->focus;
        h.scale = scale;
        h.tv = g->hud_tv ? 1.0f : 0.0f;
        h.vp = vr_render_view_proj (g->render);
        h.clock = g->clock;
        VrInput input = input_now (g);
        static const float rest[3] = { 0.26f, 0.4f, 0.55f }, active[3] = { 0.6f, 0.72f, 0.85f };
        h.touch = input == VR_INPUT_TOUCH;
        h.rest = rest[g->opacity];
        h.active = active[g->opacity];
        h.pad = input == VR_INPUT_PAD;
        pad_look (g, &h.family, &h.triggers);
        h.guide = g->guide;
        h.left = g->left;
        h.right = g->right;
        h.left.x0 *= scale;
        h.left.y0 *= scale;
        h.left.x *= scale;
        h.left.y *= scale;
        h.right.x0 *= scale;
        h.right.y0 *= scale;
        h.right.x *= scale;
        h.right.y *= scale;
        h.steer = g->last_input.steer;
        if (g->mode == MODE_RACE)
            vr_hud_draw (g->hud, &h, width, height);
    }
    if (g->fps_finish)
        glFinish ();
    double render_ms = (g_get_monotonic_time () - t0) / 1000.0;
    g->stat_render_ms += render_ms;
    g->stat_render_max_ms = fmax (g->stat_render_max_ms, render_ms);
    return TRUE;
}

/* ---- the game ---- */

static void
game_free (gpointer p)
{
    Game *g = p;
    if (g->loading)
        g_cancellable_cancel (g->loading);
    g_clear_object (&g->loading);
    vr_audio_free (g->audio);
    vr_pad_free (g->pad);
    if (g->race)
        vr_race_free (g->race);
    map_box_release (g->map_box);
    g_clear_object (&g->settings);
    g_free (g);
}

static GSettings *
settings_new (void)
{
    GSettingsSchemaSource *source = g_settings_schema_source_get_default ();
    g_autoptr (GSettingsSchema) schema = source ? g_settings_schema_source_lookup (source, "vibeos.Racer", TRUE)
                                                : NULL;
    return schema ? g_settings_new_full (schema, NULL, NULL) : NULL;
}

/* a touch anywhere: played by touch */
static gboolean
on_any_event (GtkEventControllerLegacy *c, GdkEvent *e, Game *g)
{
    if (gdk_event_get_event_type (e) == GDK_TOUCH_BEGIN) {
        g->touch_device = true;
        set_input (g, VR_INPUT_TOUCH);
    }
    return FALSE;
}

/* the window no longer in front (the shell's Home on a television, another app): the race waits */
static void
on_active (GtkWindow *window, GParamSpec *pspec, Game *g)
{
    bool active = gtk_window_is_active (window);
    if (g->was_active && !active && !g->autopilot)
        pause_race (g);
    g->was_active = active;
}

static void
on_map (GtkWidget *window, Game *g)
{
    /* the card made before the window had it: its first button focused now */
    GtkWidget *first = g->screen ? g_object_get_data (G_OBJECT (g->screen), "vr-first") : NULL;
    if (first)
        gtk_widget_grab_focus (first);
    /* full screen on a phone (and a docked one's TV); a window of its own where apps are windows */
    if (!vibeos_window_mode_enabled ())
        gtk_window_fullscreen (g->window);
}

GtkWidget *
vr_game_new (GtkWindow *window)
{
    Game *g = g_new0 (Game, 1);
    g->window = window;
    g->settings = settings_new ();
    g->skill = VR_SKILL_STEADY;
    if (g->settings) {
        g_autofree char *s = g_settings_get_string (g->settings, "skill");
        g->skill = g_str_equal (s, "relaxed") ? VR_SKILL_RELAXED : g_str_equal (s, "sharp") ? VR_SKILL_SHARP
                                                                                            : VR_SKILL_STEADY;
    }
    g->autopilot = g_getenv ("RACER_AUTOPILOT") != NULL;
    g->log_input = g_getenv ("RACER_LOG_INPUT") != NULL;
    g->fps_log = g_getenv ("RACER_FPS") != NULL;
    g->fps_finish = g->fps_log && g_str_equal (g_getenv ("RACER_FPS"), "2");
    g->quit_at = g_getenv ("RACER_QUIT") ? g_ascii_strtod (g_getenv ("RACER_QUIT"), NULL) : 0;
    g->pause_at = g_getenv ("RACER_PAUSE") ? g_ascii_strtod (g_getenv ("RACER_PAUSE"), NULL) : 0;
    g->speed = g_getenv ("RACER_SPEED") ? vr_clampf ((float) g_ascii_strtod (g_getenv ("RACER_SPEED"), NULL), 0.25f, 16.0f)
                                            : 1.0;
    g->portrait = true;
    g->input = -1;
    g->opacity = 1;
    if (g->settings) {
        g_autofree char *o = g_settings_get_string (g->settings, "controls-opacity");
        g->opacity = g_str_equal (o, "low") ? 0 : g_str_equal (o, "high") ? 2 : 1;
        g->races = g_settings_get_int (g->settings, "races");
    }

    g->overlay = gtk_overlay_new ();
    gtk_widget_add_css_class (g->overlay, "vr-game");
    g_object_set_data_full (G_OBJECT (g->overlay), "vr-game", g, game_free);

    g->area = gtk_gl_area_new ();
    gtk_gl_area_set_allowed_apis (GTK_GL_AREA (g->area), GDK_GL_API_GLES);
    gtk_gl_area_set_required_version (GTK_GL_AREA (g->area), 3, 0);
    gtk_gl_area_set_has_depth_buffer (GTK_GL_AREA (g->area), FALSE);
    gtk_gl_area_set_auto_render (GTK_GL_AREA (g->area), FALSE);
    gtk_widget_set_focusable (g->area, TRUE);
    gtk_widget_set_hexpand (g->area, TRUE);
    gtk_widget_set_vexpand (g->area, TRUE);
    g_signal_connect (g->area, "realize", G_CALLBACK (on_realize), g);
    g_signal_connect (g->area, "unrealize", G_CALLBACK (on_unrealize), g);
    g_signal_connect (g->area, "render", G_CALLBACK (on_render), g);
    g_signal_connect (g->area, "resize", G_CALLBACK (on_resize), g);
    gtk_widget_add_tick_callback (g->area, tick, g, NULL);
    GtkEventController *legacy = gtk_event_controller_legacy_new ();
    g_signal_connect (legacy, "event", G_CALLBACK (on_touch), g);
    gtk_widget_add_controller (g->area, legacy);
    gtk_overlay_set_child (GTK_OVERLAY (g->overlay), g->area);

    /* a touch anywhere (a card's button too) says the game is played by touch */
    GtkEventController *seen = gtk_event_controller_legacy_new ();
    gtk_event_controller_set_propagation_phase (seen, GTK_PHASE_CAPTURE);
    g_signal_connect (seen, "event", G_CALLBACK (on_any_event), g);
    gtk_widget_add_controller (GTK_WIDGET (window), seen);

    GtkEventController *keys = gtk_event_controller_key_new ();
    gtk_event_controller_set_propagation_phase (keys, GTK_PHASE_CAPTURE);
    g_signal_connect (keys, "key-pressed", G_CALLBACK (on_key_pressed), g);
    g_signal_connect (keys, "key-released", G_CALLBACK (on_key_released), g);
    gtk_widget_add_controller (GTK_WIDGET (window), keys);

    /* the corner button: pause; held, back on the road. The shell's back gesture presses it (its name is "Back") */
    g->pause_button = gtk_button_new_from_icon_name ("vr-pause-symbolic");
    gtk_widget_add_css_class (g->pause_button, "vr-round");
    gtk_widget_add_css_class (g->pause_button, "vr-pause");
    gtk_widget_set_halign (g->pause_button, GTK_ALIGN_END);
    gtk_widget_set_valign (g->pause_button, GTK_ALIGN_START);
    gtk_widget_set_margin_top (g->pause_button, 14);
    gtk_widget_set_margin_end (g->pause_button, 14);
    gtk_widget_set_tooltip_text (g->pause_button, _("Pause; hold to get back on the road"));
    gtk_accessible_update_property (GTK_ACCESSIBLE (g->pause_button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Back"),
                                    GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, _("Pause"), -1);
    gtk_widget_set_focusable (g->pause_button, FALSE);
    g_signal_connect (g->pause_button, "clicked", G_CALLBACK (on_pause_clicked), g);
    GtkGesture *hold = gtk_gesture_long_press_new ();
    gtk_gesture_long_press_set_delay_factor (GTK_GESTURE_LONG_PRESS (hold), 1.0);
    g_signal_connect (hold, "pressed", G_CALLBACK (on_long_press), g);
    gtk_widget_add_controller (g->pause_button, GTK_EVENT_CONTROLLER (hold));
    gtk_widget_set_visible (g->pause_button, FALSE);
    gtk_overlay_add_overlay (GTK_OVERLAY (g->overlay), g->pause_button);

    g->audio = vr_audio_new ();
    g->pad = vr_pad_new (on_pad, g);
    GdkSeat *seat = gdk_display_get_default_seat (gtk_widget_get_display (GTK_WIDGET (window)));
    g->touch_device = seat && (gdk_seat_get_capabilities (seat) & GDK_SEAT_CAPABILITY_TOUCH);
    g_signal_connect (window, "map", G_CALLBACK (on_map), g);
    g_signal_connect (window, "notify::is-active", G_CALLBACK (on_active), g);

    const char *start = g_getenv ("RACER_START");
    if (start && g_str_equal (start, "daily")) {
        load (g, daily_seed (), true, true);
    } else if (start && g_str_equal (start, "quick")) {
        act_quick (g);
    } else if (start && *start) {
        load (g, g_ascii_strtoull (start, NULL, 10), false, true);
    } else {
        to_menu (g);
    }
    return g->overlay;
}
