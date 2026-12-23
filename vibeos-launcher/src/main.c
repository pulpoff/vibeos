/* VibeOS Launcher 2: the home screen as a Wayland client drawn with Vulkan or OpenGL ES (gfx.h): the parallax
 * wallpaper zoomed ×1.10, the workspace and dock, and the app drawer sheet whose depth zooms the wallpaper out, shrinks
 * the home to 0.97 and blurs both behind it (a tablet's: only under its sheet, as the tablet's shade blurs). */
#include <errno.h>
#include <glib.h>
#include <glib-unix.h>
#include <glib/gstdio.h>
#include <locale.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon.h>

#include "image.h"
#include "vibeos.h"
#include "parallax.h"
#include "vibeos-locale.h"

/* depth: how far the home is pushed back, 0 not at all; it zooms the wallpaper out and blurs what is behind */
#define DRAWER_DEPTH       0.33f      /* the drawer fully open */
#define SPRING_DEPTH       0.15f      /* an icon dragged: the wallpaper zooms out and blurs behind a sharp workspace */
#define BLUR_MAX_DP        30         /* the blur radius from BLUR_FULL_DEPTH on; shallower depths blur less */
#define BLUR_FULL_DEPTH    0.3f
#define HOLD_MS            375        /* a long press: the menu, measured on the S10e */
#define APPS_SETTLE_MS     300        /* an install writes several files: the app list is read once they are in */
#define DRAG_SLOP_DP       16         /* a held finger moving this far leaves the menu */

void drawer_prepare (void);
float drawer_backdrop_sigma (void);
void drawer_set_backdrop (GfxTex *blurred, bool changed);

Vibeos N;

/* OWNER_POPUP: a touch on an open menu; OWNER_HELD: the finger whose long press opened it, still down;
 * OWNER_BAR: a swipe up from the bar while the drawer is open (home); OWNER_WEDIT: the widgets' picker, chooser,
 * snackbar or a resize frame's handle (wedit.c) */
typedef enum { OWNER_NONE, OWNER_HOME, OWNER_DRAWER, OWNER_POPUP, OWNER_HELD, OWNER_BAR, OWNER_WEDIT } Owner;

static struct {
  bool        ready;
  int         gfx_w, gfx_h;     /* the size the renderer draws at */
  GMainLoop  *loop;
  Parallax   *par;
  bool        suspended;    /* the compositor's: an app covers the launcher */
  GSettings  *bg, *iface;         /* GNOME's wallpaper, and the style that picks its light or dark picture */
  guint       wallpaper_id;       /* a reload, once the keys that changed together are all in */
  GAppInfoMonitor *apps_monitor;  /* apps installed and removed */
  guint       apps_id;            /* the app list's read, once they settle and no tile is held */
  guint       locale_id;          /* the texts again in a new language, once no tile is held */
  GSettings  *fonts;              /* vibeos.Interface for the font picked; NULL without its key */
  guint       font_id;            /* the texts again in the font picked, once no tile is held */
  GfxTex     *home_target, *bg_target;
  /* a tablet's drawer sheet: the blur it shows, and what it is a blur of. The screen behind the open sheet keeps still
   * (the wallpaper holds while the drawer shows), so a scroll through the list blurs nothing again. What changes in
   * the home behind it meanwhile (the clock's minute, an icon arriving), under a blur of σ 51 px, waits for the next
   * change of these */
  GfxTex     *sheet_blur;
  float       sheet_key[9];
  guint       wallpaper_gen, sheet_wallpaper;   /* each wallpaper loaded (a set, a picture, the light or dark one) */
  guint       sheet_layers;       /* … and its layers' textures (a TV's come in after it shows: parallax_for_tv) */

  int         touch;              /* the finger being followed, or -1 */
  Owner       owner;
  float       down_x, down_y;
  float       last_x, last_y;     /* where it was last: wl_touch.up has no position of its own */
  bool        moved;
  bool        debug_touch;        /* VIBEOS_DEBUG_TOUCH or ~/.config/vibeos-launcher/debug-touch */
  Tile       *down_tile;
  ModelWidget *down_widget;       /* the touch began on a widget */
  char       *down_widget_id;
  float       down_wr[4];         /* … whose box on the screen this is */
  float       down_ix, down_iy;
  ModelPos    down_pos;
  guint       hold_id;            /* the long press's timeout */
  /* the minute's timer, which runs only while the home can be seen: not while an app covers it, nor with the screen
   * off or locked (org.gnome.ScreenSaver), so the widgets wake nothing then */
  guint       minute_id;
  bool        screen_off;

  /* a TV's (--external): the phone's layout file watched, read again once its writes settle */
  GFileMonitor *layout_monitor;
  guint       layout_reload_id;
  float       hover_x, hover_y;   /* where the mouse last was over the window */

  /* frame timing (VIBEOS_STATS) */
  TextFont   *stats_font;
  TextLayout *stats;
  gint64      prev, stats_t0;
  int         frames, late, drawn;
  double      worst_ms, cpu_ms;
  double      fill_blend, fill_opaque;   /* px shaded over the frames drawn */
} A = { .touch = -1 };

static gint64
mono_ns (void)
{
  struct timespec ts;
  clock_gettime (CLOCK_MONOTONIC, &ts);
  return (gint64) ts.tv_sec * 1000000000 + ts.tv_nsec;
}

/* an event's time (ms, 32 bits of CLOCK_MONOTONIC) on the frame clock's scale */
static double
event_ms (guint32 t)
{
  double now = mono_ns () / 1e6;
  guint32 behind = (guint32) (guint64) now - t;
  return behind < 10000 ? now - behind : now;
}

static void
wake (void *data)
{
  wl_schedule (N.wl);
}

/* the clocks in 12 or 24 hours */
static void
clock_format_changed (GSettings *settings, const char *key, gpointer data)
{
  wdraw_tick ();
}

static void minute_arm (void);
static void script_start (void);

static gboolean
minute_tick (gpointer data)
{
  A.minute_id = 0;
  wdraw_tick ();
  minute_arm ();
  return G_SOURCE_REMOVE;
}

/* the next minute's boundary, while the home can be seen */
static void
minute_arm (void)
{
  g_clear_handle_id (&A.minute_id, g_source_remove);
  if (A.suspended || A.screen_off)
    return;
  g_autoptr (GDateTime) now = g_date_time_new_now_local ();
  int ms = (60 - g_date_time_get_second (now)) * 1000 - g_date_time_get_microsecond (now) / 1000 + 20;
  A.minute_id = g_timeout_add (MAX (ms, 20), minute_tick, NULL);
}

/* the home seen again (or not): the widgets up to date at once, and the minute's timer on (or off) */
static void
home_seen (bool seen)
{
  wdraw_shown (seen);
  minute_arm ();
  if (seen)
    wl_schedule (N.wl);           /* (no frame for a screen going off) */
}

static void
screensaver_changed (GDBusConnection *bus, const char *sender, const char *path, const char *iface,
                     const char *signal, GVariant *params, gpointer data)
{
  gboolean active = FALSE;
  if (g_variant_is_of_type (params, G_VARIANT_TYPE ("(b)")))
    g_variant_get (params, "(b)", &active);
  if (A.screen_off == (bool) active)
    return;
  A.screen_off = active;
  home_seen (!A.screen_off && !A.suspended);
}

static void
screensaver_active (GObject *src, GAsyncResult *res, gpointer data)
{
  g_autoptr (GVariant) v = g_dbus_connection_call_finish (G_DBUS_CONNECTION (src), res, NULL);
  if (v)
    screensaver_changed (NULL, NULL, NULL, NULL, NULL, v, NULL);
}

static void
screensaver_watch (void)
{
  g_autoptr (GDBusConnection) bus = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, NULL);
  if (!bus)
    return;
  g_dbus_connection_signal_subscribe (bus, NULL, "org.gnome.ScreenSaver", "ActiveChanged", "/org/gnome/ScreenSaver",
                                      NULL, G_DBUS_SIGNAL_FLAGS_NONE, screensaver_changed, NULL, NULL);
  g_dbus_connection_call (bus, "org.gnome.ScreenSaver", "/org/gnome/ScreenSaver", "org.gnome.ScreenSaver",
                          "GetActive", NULL, G_VARIANT_TYPE ("(b)"), G_DBUS_CALL_FLAGS_NO_AUTO_START, -1, NULL,
                          screensaver_active, NULL);
}

/* the editing at rest: nothing of a widget being moved or put on the home */
static bool
widgets_still (void)
{
  return !wedit_holding () && !wedit_busy () && !wedit_showing ();
}

/* ---- the blur ------------------------------------------------------------------------------------------------- */

/* σ (full-size px) of gfx_blur on a half-size picture, per levels and offset 0.5 … 4 (simulated, then drawn back
 * up bilinearly): pick the levels whose range holds σ, interpolate the offset */
static const float SIGMA[4][8] = {
  { 1.7f, 1.7f, 2.1f, 2.4f, 2.5f, 2.6f, 3.1f, 3.3f },
  { 4.2f, 6.0f, 8.4f, 10.7f, 12.7f, 14.9f, 17.6f, 20.0f },
  { 8.7f, 13.0f, 18.5f, 23.5f, 27.9f, 33.0f, 38.8f, 44.2f },
  { 17.6f, 26.5f, 37.9f, 48.0f, 57.1f, 67.4f, 79.2f, 90.3f },
};

static void
blur_params (float sigma, int *levels, float *offset)
{
  int l = sigma <= 3.3f ? 0 : sigma <= 14.9f ? 1 : sigma <= 33.0f ? 2 : 3;
  const float *row = SIGMA[l];
  float o = 4;
  for (int i = 0; i < 7; i++)
    if (sigma <= row[i + 1]) {
      float span = row[i + 1] - row[i];
      o = 0.5f + 0.5f * (i + (span > 0 ? CLAMP ((sigma - row[i]) / span, 0, 1) : 1));
      break;
    }
  if (sigma < row[0])
    o = 0.5f;
  *levels = l + 1;
  *offset = o;
}

static GfxTex *
target (GfxTex **t, int w, int h)
{
  if (!*t || (*t)->w != w || (*t)->h != h) {
    gfx_tex_free (*t);
    *t = gfx_target_new (w, h);
  }
  return *t;
}

/* ---- frames --------------------------------------------------------------------------------------------------- */

/* A GNOME slideshow (an .xml: Debian's default wallpaper, desktop-base's desktop-background.xml, is one) as one
 * picture: its first slide's, and of the sizes that lists, the one nearest the screen's shape */
typedef struct {
  GString *text;
  char    *best;
  double   best_d, aspect;
  int      w, h;
  gboolean in_file, done;
} Slides;

static void
slides_start (GMarkupParseContext *ctx, const char *name, const char **names, const char **values, gpointer data,
              GError **error)
{
  Slides *s = data;
  if (s->done || (strcmp (name, "file") && strcmp (name, "size")))
    return;
  s->in_file = TRUE;
  g_string_truncate (s->text, 0);
  s->w = s->h = 0;
  for (int i = 0; names[i]; i++) {
    if (!strcmp (names[i], "width"))
      s->w = atoi (values[i]);
    else if (!strcmp (names[i], "height"))
      s->h = atoi (values[i]);
  }
}

static void
slides_text (GMarkupParseContext *ctx, const char *text, gsize len, gpointer data, GError **error)
{
  Slides *s = data;
  if (s->in_file && !s->done)
    g_string_append_len (s->text, text, len);
}

static void
slides_end (GMarkupParseContext *ctx, const char *name, gpointer data, GError **error)
{
  Slides *s = data;
  gboolean size = !strcmp (name, "size"), file = !strcmp (name, "file");
  if (s->done || (!size && !file))
    return;
  g_strstrip (s->text->str);
  s->text->len = strlen (s->text->str);
  if (s->text->len && (size || !s->best)) {
    double d = s->w > 0 && s->h > 0 ? fabs (log ((double) s->w / s->h / s->aspect)) : G_MAXDOUBLE / 2;
    if (!s->best || d < s->best_d) {
      g_free (s->best);
      s->best = g_strdup (s->text->str);
      s->best_d = d;
    }
  }
  g_string_truncate (s->text, 0);
  if (file) {
    s->in_file = FALSE;
    s->done = s->best != NULL;
  }
}

static char *
slideshow_picture (const char *xml, int w, int h)
{
  static const GMarkupParser parser = { slides_start, slides_end, slides_text, NULL, NULL };
  g_autofree char *contents = NULL;
  gsize len;
  if (!g_file_get_contents (xml, &contents, &len, NULL))
    return NULL;
  Slides s = { g_string_new (NULL), NULL, 0, w > 0 && h > 0 ? (double) w / h : 0.5, 0, 0, FALSE, FALSE };
  GMarkupParseContext *ctx = g_markup_parse_context_new (&parser, 0, &s, NULL);
  if (!g_markup_parse_context_parse (ctx, contents, len, NULL))
    g_clear_pointer (&s.best, g_free);
  g_markup_parse_context_free (ctx);
  g_string_free (s.text, TRUE);
  return s.best;
}

/* The wallpaper is GNOME's (org.gnome.desktop.background, its dark picture under the dark style), which Settings'
 * Background panel sets: a picture in a folder with a parallax.json is that parallax set (its picture is the set at
 * rest, for the panel and the lock screen), any other picture a still one. VIBEOS_PARALLAX names a set instead; with no
 * picture at all, the old vibeos.Shell wallpaper-parallax. */
static void
wallpaper_load (void)
{
  const char *env = g_getenv ("VIBEOS_PARALLAX");
  g_autofree char *scheme = g_settings_get_string (A.iface, "color-scheme");
  g_autofree char *uri = g_settings_get_string (A.bg, !g_strcmp0 (scheme, "prefer-dark") ? "picture-uri-dark"
                                                                                       : "picture-uri");
  if (!*uri) {
    g_free (uri);
    uri = g_settings_get_string (A.bg, "picture-uri");
  }
  g_autofree char *file = g_filename_from_uri (uri, NULL, NULL);
  if (file && g_str_has_suffix (file, ".xml")) {
    char *picture = slideshow_picture (file, N.W, N.H);
    g_free (file);
    file = picture;
  }
  g_autofree char *dir = file ? parallax_set_of (file) : NULL;
  g_autofree char *set = g_settings_get_string (N.settings, "wallpaper-parallax");
  Parallax *p = NULL;
  if (env)
    p = parallax_new (env, wake, NULL);
  else if (dir)
    p = parallax_new (dir, wake, NULL);
  else if (file)
    p = parallax_new_image (file);
  else if (*set)
    p = parallax_new (set, wake, NULL);
  parallax_free (A.par);
  A.par = p;
  A.wallpaper_gen++;
  if (p) {
    parallax_set_wake (p, wake, NULL);
    if (N.external)
      parallax_for_tv (p);
    parallax_resize (p, N.W, N.H, N.dp);
    if (N.tablet)
      parallax_keep_turned (p);
    /* a TV does not tilt with the phone: its wallpaper keeps still */
    parallax_run (p, !A.suspended && !N.external);
  }
  wl_schedule (N.wl);
}

static gboolean
wallpaper_reload (gpointer data)
{
  A.wallpaper_id = 0;
  wallpaper_load ();
  return G_SOURCE_REMOVE;
}

static void
wallpaper_changed (GSettings *settings, const char *key, gpointer data)
{
  if (!A.wallpaper_id)
    A.wallpaper_id = g_idle_add (wallpaper_reload, NULL);
}

/* An app installed or removed (a package, a Flatpak, an Android app in Waydroid) comes or goes at once. The tiles wait
 * while one may be held: under a finger, pressed, launching, in a popup or a drag. */
static gboolean
apps_sync (gpointer data)
{
  if (A.touch >= 0 || N.press.tile || N.launch_t0 || popup_showing () || drag_holding () || drag_busy () ||
      !widgets_still ())
    return G_SOURCE_CONTINUE;
  A.apps_id = 0;
  A.down_tile = NULL;
  if (tiles_sync ()) {
    home_layout ();
    drawer_layout ();
    wl_schedule (N.wl);
  }
  return G_SOURCE_REMOVE;
}

static void
apps_changed (GAppInfoMonitor *monitor, gpointer data)
{
  if (A.apps_id)
    g_source_remove (A.apps_id);
  A.apps_id = g_timeout_add (APPS_SETTLE_MS, apps_sync, NULL);
}

/* Settings changed the session's language or formats (vibeos_locale_watch: this program's environment and locale
 * are the new ones already): what the launcher keeps laid out is made again in them, the apps' names read again
 * from their entries, the clock's date with them. Not while a tile is held, as for an app installed. */
static gboolean
locale_apply (gpointer data)
{
  if (A.touch >= 0 || N.press.tile || N.launch_t0 || popup_showing () || drag_holding () || drag_busy () ||
      !widgets_still ())
    return G_SOURCE_CONTINUE;
  A.locale_id = 0;
  A.down_tile = NULL;
  tiles_sync ();
  tiles_language_changed ();
  drawer_language_changed ();
  drag_language_changed ();
  wdraw_texts_changed ();
  wedit_texts_changed ();
  home_layout ();
  drawer_layout ();
  wl_schedule (N.wl);
  return G_SOURCE_REMOVE;
}

static void
locale_changed (gpointer data)
{
  if (!A.locale_id)
    A.locale_id = g_timeout_add (APPS_SETTLE_MS, locale_apply, NULL);
}

/* Settings' Home screen changed how icons look: drawn again once the changes settle (a pack and a shape picked one
 * after the other make one pass, not two) */
static guint icons_id;

static gboolean
icons_reload (gpointer data)
{
  icons_id = 0;
  tiles_reload_icons ();
  return G_SOURCE_REMOVE;
}

static void
icon_settings_changed (GSettings *s, const char *key, gpointer data)
{
  if (icons_id)
    g_source_remove (icons_id);
  icons_id = g_timeout_add (300, icons_reload, NULL);
}

/* ---- Settings' Home screen layout ------------------------------------------------------------------------------ */

#define LAYOUT_SETTLE_MS 150      /* the grid's columns and rows come as two changes: one new layout for both */

static guint layout_id;

static float
icon_scale (const char *key)
{
  return CLAMP (g_settings_get_double (N.settings, key), 0.5, 1.5);
}

/* A grid key: what Settings set, or with nothing set on a tablet the tablet's own default (the schema's is a phone's) */
static int
grid_setting (const char *key, int tablet_default)
{
  /* a TV's: only what it starts on; the phone's file brings the phone's grid (model_load, read only), and the grid
   * set in Settings is the phone's */
  if (N.external)
    return tablet_default;
  g_autoptr (GVariant) user = N.tablet ? g_settings_get_user_value (N.settings, key) : NULL;
  if (N.tablet && !user)
    return tablet_default;
  return g_settings_get_int (N.settings, key);
}

/* the layout keys (vibeos.Shell) into N; the home grid's columns and rows for the model */
static void
layout_read (int *cols, int *rows)
{
  *cols = CLAMP (grid_setting ("desktop-grid-columns", TAB_COLS), 3, GRID_MAX);
  *rows = CLAMP (grid_setting ("desktop-grid-rows", TAB_ROWS), 3, GRID_MAX);
  N.drawer_cols = CLAMP (grid_setting ("drawer-grid-columns", TAB_DRAWER_COLS), 3, GRID_MAX);
  N.icon_dp = (N.tablet ? TAB_ICON_DP : ICON_DP) * icon_scale ("desktop-icon-scale");
  N.drawer_icon_dp = ICON_DP * icon_scale ("drawer-icon-scale");
  N.labels = !g_settings_get_boolean (N.settings, "desktop-hide-app-labels");
  N.search = g_settings_get_boolean (N.settings, "search-drawer-enabled");
  /* a TV's keyboard types into the drawer's search, so it has one */
  if (N.external)
    N.search = true;
}

/* The layout keys are older than this launcher's reading them: the GTK VibeOS read them, the launcher after it did not,
 * so a phone may keep values from back then that its screen does not show (the S10e had 4 columns and no search
 * pill). The first start that finds a layout from before the grid was a setting puts them back to their defaults, so
 * that nothing on the screen changes; from then on they are Settings'. */
static void
layout_forget_old (void)
{
  static const char *const keys[] = { "desktop-grid-columns", "desktop-grid-rows", "drawer-grid-columns",
                                      "desktop-icon-scale", "drawer-icon-scale", "desktop-hide-app-labels",
                                      "search-drawer-enabled" };
  if (N.external || !model_layout_predates_grid ())
    return;
  for (guint i = 0; i < G_N_ELEMENTS (keys); i++)
    g_settings_reset (N.settings, keys[i]);
}

/* A layout setting changed: the pages on the new grid (model_set_grid: icons the new grid has no cell for move to the
 * next free one), the labels at their new width, the icons drawn at their new size. Not while a finger, a menu or a
 * drag holds an icon: their cells would move under them. */
static gboolean
layout_apply (gpointer data)
{
  if (A.touch >= 0 || N.launch_t0 || popup_showing () || drag_holding () || drag_busy () || !widgets_still ())
    return G_SOURCE_CONTINUE;
  layout_id = 0;
  wedit_close_all ();
  int px = tiles_icon_px (), cols, rows;
  layout_read (&cols, &rows);
  /* (a TV's keeps the phone's grid: the phone lays its icons out on a new one, and the file brings them here) */
  if (!N.external)
    model_set_grid (N.model, cols, rows);
  home_layout ();
  drawer_layout ();
  tiles_relabel ();
  home_model_changed ();
  if (tiles_icon_px () != px)
    tiles_reload_icons ();
  wl_schedule (N.wl);
  return G_SOURCE_REMOVE;
}

static void
layout_changed (GSettings *s, const char *key, gpointer data)
{
  if (layout_id)
    g_source_remove (layout_id);
  layout_id = g_timeout_add (LAYOUT_SETTLE_MS, layout_apply, NULL);
}

/* the font picked in Settings' Wallpaper and style (vibeos.Interface font), as the shell and the apps take it: a
 * family's name (letters of any script, digits, spaces, '.', '-', '_', as libvibeos has it), NULL for the system's */
static char *
font_picked (void)
{
  g_autofree char *name = A.fonts ? g_settings_get_string (A.fonts, "font") : NULL;

  if (!name || !*name || !strcmp (name, "system"))
    return NULL;
  for (const char *p = name; *p; p++)
    if (!g_ascii_isalnum (*p) && !strchr (" -_.", *p) && (guchar) *p < 0x80) {
      g_warning ("the font \"%s\" is not a font's name: the system's", name);
      return NULL;
    }
  return g_steal_pointer (&name);
}

/* every text the launcher keeps laid out made again in the font picked, the clock's, the labels', the search's, the
 * menu's and the drop bar's; not while a tile is held, as for a new language */
static gboolean
font_apply (gpointer data)
{
  if (A.touch >= 0 || N.press.tile || N.launch_t0 || popup_showing () || drag_holding () || drag_busy () ||
      !widgets_still ())
    return G_SOURCE_CONTINUE;
  A.font_id = 0;
  g_autofree char *picked = font_picked ();
  text_set_picked (picked);
  N.font_scale = label_scale (g_settings_get_double (A.iface, "text-scaling-factor"));
  /* every layout is made again below (the menu's when it next opens, the stats' each second), the labels in their
   * rooms laid out again */
  text_clear_glyphs ();
  wdraw_texts_changed ();
  wedit_texts_changed ();
  drawer_font_changed ();
  popup_font_changed ();
  drag_font_changed ();
  home_layout ();
  drawer_layout ();
  tiles_font_changed ();
  wl_schedule (N.wl);
  return G_SOURCE_REMOVE;
}

static void
font_changed (GSettings *s, const char *key, gpointer data)
{
  if (!A.font_id)
    A.font_id = g_timeout_add (50, font_apply, NULL);
}

/* A TV's: the phone's launcher saved its layout (an icon moved, added, taken off): read again once its writes settle
 * and no tile is held, on the same tiles */
static gboolean
layout_reload (gpointer data)
{
  if (A.touch >= 0 || N.press.tile || N.launch_t0 || popup_showing () || drag_holding () || drag_busy () ||
      !widgets_still ())
    return G_SOURCE_CONTINUE;
  A.layout_reload_id = 0;
  g_message ("the phone's home changed: read again");
  int cols, rows;
  layout_read (&cols, &rows);
  tiles_reload_layout (cols, rows);
  N.hover = NULL;
  home_focus_off ();
  home_layout ();
  drawer_layout ();
  tiles_relabel ();
  home_model_changed ();
  wl_schedule (N.wl);
  return G_SOURCE_REMOVE;
}

static void
layout_file_changed (GFileMonitor *monitor, GFile *file, GFile *other, GFileMonitorEvent event, gpointer data)
{
  if (event != G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT && event != G_FILE_MONITOR_EVENT_CREATED &&
      event != G_FILE_MONITOR_EVENT_RENAMED && event != G_FILE_MONITOR_EVENT_MOVED_IN)
    return;
  if (A.layout_reload_id)
    g_source_remove (A.layout_reload_id);
  A.layout_reload_id = g_timeout_add (APPS_SETTLE_MS, layout_reload, NULL);
}

static void
layout_watch (void)
{
  g_autofree char *path = g_build_filename (g_get_user_config_dir (), "vibeos-launcher", "layout.json", NULL);
  g_autoptr (GFile) file = g_file_new_for_path (path);
  /* (g_file_set_contents replaces the file by a rename: watched for moves too) */
  A.layout_monitor = g_file_monitor_file (file, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);
  if (A.layout_monitor)
    g_signal_connect (A.layout_monitor, "changed", G_CALLBACK (layout_file_changed), NULL);
}

static bool
init_gpu (void)
{
  if (!gfx_init (wl_get_display (N.wl), wl_get_surface (N.wl), N.W, N.H) || !text_init ())
    return false;
  A.gfx_w = N.W;
  A.gfx_h = N.H;
  wallpaper_load ();
  g_signal_connect (A.bg, "changed", G_CALLBACK (wallpaper_changed), NULL);
  g_signal_connect (A.iface, "changed::color-scheme", G_CALLBACK (wallpaper_changed), NULL);
  g_signal_connect (A.iface, "changed::clock-format", G_CALLBACK (clock_format_changed), NULL);
  /* the Font size the labels follow (labels.h), and every text again when it changes, as for a font picked */
  N.font_scale = label_scale (g_settings_get_double (A.iface, "text-scaling-factor"));
  g_signal_connect (A.iface, "changed::text-scaling-factor", G_CALLBACK (font_changed), NULL);
  /* the font picked, before any text is laid out */
  {
    GSettingsSchemaSource *source = g_settings_schema_source_get_default ();
    g_autoptr (GSettingsSchema) schema = source ? g_settings_schema_source_lookup (source, "vibeos.Interface", TRUE)
                                                : NULL;
    if (schema && g_settings_schema_has_key (schema, "font")) {
      A.fonts = g_settings_new_full (schema, NULL, NULL);
      g_signal_connect (A.fonts, "changed::font", G_CALLBACK (font_changed), NULL);
      g_autofree char *picked = font_picked ();
      text_set_picked (picked);
    }
  }
  int cols, rows;
  layout_forget_old ();
  layout_read (&cols, &rows);
  /* a TV's launcher writes no layout, ever: the phone's is the only editor */
  if (N.external)
    model_set_read_only ();
  tiles_load (cols, rows);
  if (N.external)
    layout_watch ();
  static const char *const layout_keys[] = { "changed::desktop-grid-columns", "changed::desktop-grid-rows",
                                             "changed::drawer-grid-columns", "changed::desktop-icon-scale",
                                             "changed::drawer-icon-scale", "changed::desktop-hide-app-labels",
                                             "changed::search-drawer-enabled" };
  for (guint i = 0; i < G_N_ELEMENTS (layout_keys); i++)
    g_signal_connect (N.settings, layout_keys[i], G_CALLBACK (layout_changed), NULL);
  static const char *const icon_keys[] = { "changed::icon-pack", "changed::icon-shape", "changed::icon-wrap-unthemed",
                                           "changed::icon-shape-legacy" };
  for (guint i = 0; i < G_N_ELEMENTS (icon_keys); i++)
    g_signal_connect (N.settings, icon_keys[i], G_CALLBACK (icon_settings_changed), NULL);
  A.apps_monitor = g_app_info_monitor_get ();
  g_signal_connect (A.apps_monitor, "changed", G_CALLBACK (apps_changed), NULL);
  vibeos_locale_watch (locale_changed, NULL, NULL);
  home_layout ();
  drawer_layout ();
  tiles_relabel ();               /* the labels in the rooms the home and the list have now */
  nav_init ();
  wdraw_init ();
  screensaver_watch ();
  minute_arm ();
  script_start ();
  if (g_getenv ("VIBEOS_STATS")) {
    A.stats_font = text_font ("Roboto Mono", 400, dp (12));
    gfx_count_fill (true);
  }
  A.ready = true;
  return true;
}

static void
stats_frame (gint64 time, gint64 cpu_start)
{
  gint64 refresh = wl_refresh_ns (N.wl);
  if (A.prev) {
    double dt = (time - A.prev) / 1e6;
    if (dt < 100) {
      A.frames++;
      A.worst_ms = MAX (A.worst_ms, dt);
      if (refresh && time - A.prev > refresh * 3 / 2)
        A.late++;
    }
  }
  A.prev = time;
  A.cpu_ms = MAX (A.cpu_ms, (mono_ns () - cpu_start) / 1e6);
  double blend, opaque;
  gfx_fill (&blend, &opaque);
  A.fill_blend += blend;
  A.fill_opaque += opaque;
  A.drawn++;
  if (!A.stats_t0)
    A.stats_t0 = time;
  if (time - A.stats_t0 > 1000000000) {
    double secs = (time - A.stats_t0) / 1e9;
    /* the screens' worth of px shaded a frame: blended, and written opaque */
    double screen = (double) N.W * N.H * A.drawn;
    g_autofree char *s = g_strdup_printf ("%.1f fps  late %d  worst %.1f ms  cpu %.1f ms  fill %.2f + %.2f opaque",
                                          A.frames / secs, A.late, A.worst_ms, A.cpu_ms, A.fill_blend / screen,
                                          A.fill_opaque / screen);
    if (A.stats_font) {
      text_layout_free (A.stats);
      A.stats = text_layout (A.stats_font, s, 0, 1, TEXT_LEFT);
      g_message ("stats: %s", s);
    }
    A.frames = A.late = A.drawn = 0;
    A.worst_ms = A.cpu_ms = 0;
    A.fill_blend = A.fill_opaque = 0;
    A.stats_t0 = time;
  }
}

/* the workspace and dock, through the page stretch when one shows */
static void
draw_home (float scale, float stretch)
{
  float alpha = nav_home_alpha ();
  if (alpha <= 0)
    return;
  gfx_save ();
  gfx_opacity (alpha);
  float ty = nav_home_ty ();
  if (ty != 0)
    gfx_translate (0, ty);
  if (stretch != 0 && A.home_target) {
    float p[8] = { stretch, 0, N.W, N.H };
    gfx_effect_params (p);
    GfxInst *q = gfx_push (A.home_target, GFX_PIPE_STRETCH);
    q->w = N.W;
    q->h = N.H;
    q->u1 = q->v1 = 1;
    q->r = q->g = q->b = q->a;
    q->mode = GFX_MODE_TEX;
  } else {
    home_draw (scale);
  }
  gfx_restore ();
}

static void
on_frame (gpointer data, gint64 time)
{
  gint64 cpu_start = mono_ns ();
  N.now = time / 1e6;
  if (!A.ready && !init_gpu ()) {
    g_main_loop_quit (A.loop);
    return;
  }
  if (A.gfx_w != N.W || A.gfx_h != N.H) {
    gfx_resize (N.W, N.H);
    A.gfx_w = N.W;
    A.gfx_h = N.H;
    if (A.par) {
      parallax_resize (A.par, N.W, N.H, N.dp);
      if (N.tablet)
        parallax_keep_turned (A.par);
    }
    home_layout ();
    drawer_layout ();
    tiles_relabel ();               /* the columns' widths changed */
    nav_icons_changed ();
  }
  bool home_moving = home_frame ();
  bool more = home_moving;
  more |= drawer_frame ();
  more |= popup_frame ();
  more |= drag_frame ();
  more |= wedit_frame ();
  nav_drawer (drawer_progress () > 0 || drawer_dragging ());
  more |= nav_frame ();
  more |= N.launch_t0 != 0;

  /* the drawer's depth, or an app's over the launcher: the wallpaper zooms out, the home shrinks, both blur */
  float f = drawer_progress ();
  float de = spongy_curve (SPONGY_LINEAR_OUT_SLOW_IN, f);           /* (0, 0, 0.2, 1) */
  float sdepth = SPRING_DEPTH * drag_spring ();
  bool sharp_home = sdepth > 0;      /* a drag: only the wallpaper blurs, the workspace stays sharp over the scrim */
  float depth = floorf (MAX (MAX (DRAWER_DEPTH * de, nav_depth ()), sdepth) * 256) / 256;
  /* (a tablet's drawer blurs the screen only under its sheet, the shade's way (drawer.c); the scrim around it plain) */
  float drawer_blur = N.tablet ? 0 : DRAWER_DEPTH * de;
  float sheet_sigma = drawer_backdrop_sigma ();
  float blurring = floorf (MAX (MAX (drawer_blur, nav_blurs () ? nav_depth () : 0), sdepth) * 256) / 256;
  float radius = MAX (floorf (MIN (1, blurring / BLUR_FULL_DEPTH) * dp (BLUR_MAX_DP)), nav_scrim_blur ());
  float scrim = nav_scrim_alpha ();
  float zoom = 1 + (WALLPAPER_ZOOM - 1) * (1 - depth);
  float scale = (1 + (CONTENT_SCALE - 1) * de) * launch_content_scale () * nav_home_scale ();
  float stretch = home_stretch ();
  /* Through a transition (the drawer, the pages moving, an app going or coming, a drag's depth, a launch) the
   * wallpaper keeps still whatever the tilt does, so its layers are drawn as one picture the whole way; at rest on
   * the home it follows the tilt again */
  if (A.par) {
    bool moving = f > 0 || drawer_dragging () || home_moving || home_dragging () || depth > 0 ||
                  fabsf (scale - 1) > 1e-4f || fabsf (stretch) > 1e-4f || nav_home_alpha () < 1 ||
                  nav_home_ty () != 0 || N.launch_t0 != 0;
    parallax_set_transform (A.par, wl_get_transform (N.wl));
    parallax_hold (A.par, moving);
    more |= parallax_tick (A.par);
  }

  if (!gfx_frame_begin ()) {
    wl_schedule (N.wl);
    return;
  }
  parallax_prepare (A.par, WALLPAPER_ZOOM);
  if (stretch != 0) {
    gfx_pass_begin (target (&A.home_target, N.W, N.H), (GfxColor) { 0, 0, 0, 0 });
    home_draw (scale);
    gfx_pass_end ();
  }
  GfxTex *blurred = NULL, *sheet = NULL;
  bool sheet_new = false;
  float key[9] = { sheet_sigma, zoom, scale, stretch, nav_home_alpha (), nav_home_ty (), N.W, N.H, sharp_home };
  if (sheet_sigma > 0 && A.sheet_blur && A.sheet_wallpaper == A.wallpaper_gen &&
      A.sheet_layers == parallax_generation (A.par) && !memcmp (key, A.sheet_key, sizeof key))
    sheet = A.sheet_blur;          /* the same picture behind as last frame */
  else
    A.sheet_blur = NULL;
  if (radius >= 1 || (sheet_sigma > 0 && !sheet)) {
    /* the wallpaper and home at half size, blurred with σ = 0.57735·r + 0.5, as the reference blurs a radius r; and
     * for a tablet's drawer, with the σ its sheet shows them at */
    gfx_pass_begin (target (&A.bg_target, N.W / 2, N.H / 2), (GfxColor) { 0, 0, 0, 1 });
    gfx_scale (0.5f, 0.5f, 0, 0);
    if (A.par)
      parallax_draw (A.par, zoom);
    if (!sharp_home)
      draw_home (scale, stretch);
    gfx_pass_end ();
    int levels;
    float offset;
    if (radius >= 1) {
      blur_params (0.57735f * radius + 0.5f, &levels, &offset);
      blurred = gfx_blur (A.bg_target, levels, offset, 0);
    }
    if (sheet_sigma > 0 && !sheet) {
      blur_params (sheet_sigma, &levels, &offset);
      sheet = A.sheet_blur = gfx_blur (A.bg_target, levels, offset, 1);
      sheet_new = true;
      memcpy (A.sheet_key, key, sizeof key);
      A.sheet_wallpaper = A.wallpaper_gen;
      A.sheet_layers = parallax_generation (A.par);
    }
  }
  drawer_set_backdrop (sheet, sheet_new);
  drawer_prepare ();

  gfx_pass_begin (NULL, (GfxColor) { 0, 0, 0, 1 });
  /* what the drawer's sheet will cover is not drawn under it */
  float cover[4];
  if (drawer_cover (cover))
    gfx_occlude (cover[0], cover[1], cover[2], cover[3]);
  if (blurred) {
    gfx_image_opaque (blurred, 0, 0, N.W, N.H);     /* (a blur of an opaque picture) */
  } else if (A.par) {
    parallax_draw (A.par, zoom);
  }
  if (sharp_home)
    drag_draw_scrim ();
  if (!blurred || sharp_home)
    draw_home (scale, stretch);
  drawer_draw ();
  gfx_occlude (0, 0, 0, 0);
  popup_draw ();
  drag_draw ();
  wedit_draw ();
  if (scrim > 0)
    gfx_rect (0, 0, N.W, N.H, 0, (GfxColor) { 0, 0, 0, scrim });
  if (A.stats)
    text_draw (A.stats, dp (16), dp (48), (GfxColor) { 1, 1, 1, 0.9f });
  gfx_pass_end ();
  wl_frame_requested (N.wl);       /* before the present, which commits it */
  more |= gfx_frame_end ();        /* (textures it wrote that wait for the next frame: one is drawn for them) */
  stats_frame (time, cpu_start);
  if (more || g_getenv ("VIBEOS_SPIN"))
    wl_schedule (N.wl);
}

/* ---- input ---------------------------------------------------------------------------------------------------- */

static void
hold_cancel (void)
{
  if (A.hold_id)
    g_source_remove (A.hold_id);
  A.hold_id = 0;
}

/* a finger held still: the icon's menu, or on the wallpaper the home's options; the finger stays the menu's */
static gboolean
on_hold (gpointer data)
{
  A.hold_id = 0;
  if (A.touch < 0 || A.moved)
    return G_SOURCE_REMOVE;
  N.now = MAX (N.now, mono_ns () / 1e6);
  float isz = A.owner == OWNER_DRAWER ? drawer_icon_size () : home_icon_size ();
  if (A.owner == OWNER_WEDIT) {
    wedit_hold_timeout (A.down_x, A.down_y);
    return G_SOURCE_REMOVE;
  }
  if (A.owner == OWNER_HOME) {
    if (nav_home_alpha () < 1 || launch_content_scale () != 1)
      return G_SOURCE_REMOVE;
    home_touch_cancel (N.now);
    haptic (HAPTIC_LONG_PRESS);
    ModelWidget *w = A.down_widget_id ? model_widget_find (N.model, A.down_widget_id) : NULL;
    if (A.down_tile) {
      popup_open_icon (A.down_tile, A.down_pos, false, A.down_ix, A.down_iy, isz);
      drag_hold (A.down_tile, A.down_pos, false, A.down_ix, A.down_iy, A.down_x, A.down_y);
    } else if (w) {
      wedit_hold (w, A.down_wr, A.down_x, A.down_y);
    } else {
      popup_open_options (A.down_x, A.down_y);
    }
  } else if (A.owner == OWNER_DRAWER) {
    float ix, iy;
    Tile *t = drawer_hold_tile (A.down_x, A.down_y, &ix, &iy);
    if (!t)
      return G_SOURCE_REMOVE;
    drawer_touch_cancel (N.now);
    haptic (HAPTIC_LONG_PRESS);
    popup_open_icon (t, MODEL_POS_NONE, true, ix, iy, isz);
    drag_hold (t, MODEL_POS_NONE, true, ix, iy, A.down_x, A.down_y);
  } else {
    return G_SOURCE_REMOVE;
  }
  A.owner = OWNER_HELD;
  return G_SOURCE_REMOVE;
}

static void
on_touch (gpointer data, WlTouchType type, int id, double x, double y, guint32 time)
{
  if (!A.ready)
    return;
  double t = event_ms (time);
  N.now = MAX (N.now, t);
  if (type == WL_TOUCH_UP && id == A.touch) {
    x = A.last_x;
    y = A.last_y;
  } else if (type == WL_TOUCH_MOTION && id == A.touch) {
    A.last_x = x;
    A.last_y = y;
  }
  if (A.debug_touch && type != WL_TOUCH_MOTION)
    g_message ("touch %d id %d at %.0f,%.0f owner %d", type, id, x, y, A.owner);
  switch (type) {
  case WL_TOUCH_DOWN: {
    if (A.touch >= 0)
      return;
    /* the shell's from the bar: on the workspace that swipe is the hint and recents, never the drawer; with the
     * drawer open it is ours, and home (a TV has no bar) */
    bool bar = !N.external && y >= N.H - dp (NAV_GESTURE_DP);
    if (bar && drawer_progress () == 0)
      return;
    /* a drop landing, the workspace about to come back: that comes now, and the touch is spent */
    if (drag_busy ()) {
      drag_hurry ();
      return;
    }
    if (wedit_busy ())
      return;
    A.touch = id;
    A.down_x = A.last_x = x;
    A.down_y = A.last_y = y;
    A.moved = false;
    A.down_tile = NULL;
    A.down_widget = NULL;
    g_clear_pointer (&A.down_widget_id, g_free);
    hold_cancel ();
    if (bar && drawer_home_down (x, y, t)) {
      A.owner = OWNER_BAR;
      break;
    }
    /* the widgets' picker, chooser, snackbar, a frame's handle; anything else of theirs showing goes */
    if (drawer_progress () == 0 && wedit_touch_down (x, y, t)) {
      A.owner = OWNER_WEDIT;
      if (!N.external)
        A.hold_id = g_timeout_add (HOLD_MS, on_hold, NULL);
      break;
    }
    if (popup_is_open ()) {
      A.owner = OWNER_POPUP;
      popup_touch_down (x, y);
      break;
    }
    /* a long press is a finger's; a mouse has its right button for the menu (and moves no icon) */
    if (!N.external)
      A.hold_id = g_timeout_add (HOLD_MS, on_hold, NULL);
    if (drawer_touch_down (x, y, t)) {
      A.owner = OWNER_DRAWER;
      break;
    }
    A.owner = OWNER_HOME;
    home_touch_down (x, y, t);
    A.down_tile = home_tile_at (x, y, &A.down_ix, &A.down_iy, &A.down_pos);
    if (A.down_tile) {
      press_down (A.down_tile);
    } else {
      A.down_widget = home_widget_at (x, y, A.down_wr);
      A.down_widget_id = A.down_widget ? g_strdup (A.down_widget->id) : NULL;
    }
    break;
  }
  case WL_TOUCH_MOTION:
    if (id != A.touch)
      return;
    if (hypot (x - A.down_x, y - A.down_y) > dp (8)) {
      A.moved = true;
      hold_cancel ();
    }
    if (A.owner == OWNER_BAR) {
      drawer_home_move (x, y, t);
    } else if (A.owner == OWNER_WEDIT) {
      wedit_touch_move (x, y, t);
    } else if (A.owner == OWNER_POPUP) {
      popup_touch_move (x, y);
    } else if (A.owner == OWNER_HELD) {
      /* an icon's or a widget's: the drag; the wallpaper's options just go */
      if (drag_holding ()) {
        drag_move (x, y);
      } else if (wedit_holding ()) {
        wedit_move (x, y);
      } else if (hypot (x - A.down_x, y - A.down_y) > dp (DRAG_SLOP_DP)) {
        popup_close ();
        press_up ();
        A.owner = OWNER_NONE;
      }
    } else if (A.owner == OWNER_HOME) {
      bool vertical = false;
      home_touch_move (x, y, t, &vertical);
      if (A.moved)
        press_up ();
      if (vertical) {
        if (y < A.down_y) {
          A.owner = OWNER_DRAWER;
          drawer_drag_begin (A.down_y, y, t);
        } else {
          A.owner = OWNER_NONE;     /* down: the shell's notification shade */
        }
      }
    } else if (A.owner == OWNER_DRAWER) {
      drawer_touch_move (x, y, t);
    }
    break;
  case WL_TOUCH_UP:
    if (id != A.touch)
      return;
    hold_cancel ();
    if (A.owner == OWNER_BAR) {
      if (drawer_home_up (x, y, t))
        popup_close ();               /* home closes every open view */
    } else if (A.owner == OWNER_WEDIT) {
      wedit_touch_up (x, y, t);
    } else if (A.owner == OWNER_POPUP) {
      popup_touch_up (x, y);
    } else if (A.owner == OWNER_HELD) {
      if (drag_holding ())
        drag_up (x, y);
      else if (wedit_holding ())
        wedit_up (x, y);
      N.press.tile = NULL;          /* the held icon snaps back to 1 as the finger lifts */
    } else if (A.owner == OWNER_HOME) {
      home_touch_up (x, y, t);
      press_up ();
      ModelWidget *w = A.down_widget_id ? model_widget_find (N.model, A.down_widget_id) : NULL;
      if (!A.moved && A.down_tile)
        tile_launch (A.down_tile, A.down_ix, A.down_iy, home_icon_size (), false);
      else if (!A.moved && w && !wdraw_tap (w->id, w->kind, x, y, A.down_wr[0], A.down_wr[1], A.down_wr[2],
                                            A.down_wr[3]))
        home_open_widget (w, A.down_wr);
    } else if (A.owner == OWNER_DRAWER) {
      drawer_touch_up (x, y, t);
    }
    A.touch = -1;
    A.owner = OWNER_NONE;
    break;
  case WL_TOUCH_CANCEL:
    hold_cancel ();
    if (A.owner == OWNER_BAR)
      drawer_home_cancel (t);
    else if (A.owner == OWNER_WEDIT)
      wedit_touch_cancel (t);
    else if (A.owner == OWNER_POPUP)
      popup_touch_cancel ();
    else if (A.owner == OWNER_HELD) {
      drag_cancel (true);
      wedit_cancel (true);
      N.press.tile = NULL;
    } else if (A.owner == OWNER_HOME)
      home_touch_cancel (t);
    else if (A.owner == OWNER_DRAWER)
      drawer_touch_cancel (t);
    press_up ();
    A.touch = -1;
    A.owner = OWNER_NONE;
    break;
  }
  wl_schedule (N.wl);
}

void
touch_drop (void)
{
  if (A.touch >= 0)
    on_touch (NULL, WL_TOUCH_CANCEL, -1, 0, 0, (guint32) (mono_ns () / 1000000));
}

static void
on_key (gpointer data, guint32 key, guint32 keysym, const char *utf8, bool pressed)
{
  /* the drawer's search field takes the typing while it has it */
  if (pressed && drawer_search_key (keysym, utf8)) {
    wl_schedule (N.wl);
    return;
  }
  if (!pressed || !N.external || !A.ready || A.touch >= 0 || drag_holding () || drag_busy () || !widgets_still ())
    return;
  /* a TV's keyboard: Esc closes what is open, the arrows and Enter go over the home screen, and a character typed
   * opens the drawer's search with it */
  if (keysym == XKB_KEY_Escape) {
    if (popup_is_open ())
      popup_close ();
    else if (!drawer_search_back ())
      drawer_back ();
    home_focus_off ();
  } else if (popup_showing ()) {
    return;
  } else if (drawer_progress () == 0 && home_focus_key (keysym)) {
    ;
  } else if (drawer_type (utf8)) {
    home_focus_off ();
  }
  wl_schedule (N.wl);
}

/* ---- a TV's mouse (wl_set_desktop) ---------------------------------------------------------------------------- */

/* the icon under the mouse is drawn a little larger; moving it takes the keyboard's focus away */
static void
on_hover (gpointer data, double x, double y, bool inside)
{
  if (!A.ready)
    return;
  bool moved = !inside || fabsf ((float) x - A.hover_x) > 0.5f || fabsf ((float) y - A.hover_y) > 0.5f;
  A.hover_x = x;
  A.hover_y = y;
  if (moved)
    home_focus_off ();
  Tile *t = NULL;
  float ix, iy;
  ModelPos pos;
  if (inside && !popup_showing () && A.touch < 0 && !N.launch_t0) {
    if (drawer_progress () >= 1)
      t = drawer_tile_at (x, y, &ix, &iy);
    else if (drawer_progress () == 0)
      t = home_tile_at (x, y, &ix, &iy, &pos);
  }
  if (t != N.hover) {
    N.hover = t;
    wl_schedule (N.wl);
  }
}

/* the right button: an icon's menu, or the home's on the wallpaper; with a menu open, it goes */
static void
on_secondary (gpointer data, double x, double y, guint32 time)
{
  if (!A.ready || A.touch >= 0 || drag_holding () || drag_busy () || !widgets_still () || N.launch_t0)
    return;
  N.now = MAX (N.now, event_ms (time));
  N.hover = NULL;
  if (popup_is_open ()) {
    popup_close ();
    wl_schedule (N.wl);
    return;
  }
  float ix, iy;
  if (drawer_progress () >= 1) {
    Tile *t = drawer_tile_at (x, y, &ix, &iy);
    if (t)
      popup_open_icon (t, MODEL_POS_NONE, true, ix, iy, drawer_icon_size ());
  } else if (drawer_progress () == 0) {
    ModelPos pos;
    Tile *t = home_tile_at (x, y, &ix, &iy, &pos);
    if (t)
      popup_open_icon (t, pos, false, ix, iy, home_icon_size ());
    else {
      float r[4];
      if (!home_widget_at (x, y, r))
        popup_open_options (x, y);
    }
  }
  wl_schedule (N.wl);
}

/* the wheel: the drawer's list scrolls; on the home screen a notch (or a touchpad's swipe) turns a page */
static void
on_scroll (gpointer data, double dy, int steps)
{
  static double pending;
  if (!A.ready || A.touch >= 0 || popup_showing () || drag_holding () || drag_busy () || !widgets_still ())
    return;
  if (drawer_progress () >= 1) {
    drawer_scroll ((float) (steps ? steps * dp (LIST_ROW_DP) / 2 : dy));
    return;
  }
  if (drawer_progress () > 0 || home_snapping ())
    return;
  int dir = steps;
  if (!dir) {
    pending += dy;
    if (fabs (pending) < dp (48))
      return;
    dir = pending > 0 ? 1 : -1;
  }
  pending = 0;
  int page = CLAMP (home_page () + (dir > 0 ? 1 : -1), 0, MAX (1, (int) N.model->pages->len) - 1);
  if (page != home_page ())
    home_snap (page, 0);
  wl_schedule (N.wl);
}

/* the input method's (the on-screen keyboard's) text for the search field */
static void
on_text (gpointer data, const char *utf8)
{
  drawer_search_text (utf8);
}

static void
on_erase (gpointer data, int before, int after)
{
  drawer_search_erase (before, after);
}

static void
on_submit (gpointer data)
{
  drawer_search_submit ();
}

static void
on_resize (gpointer data, int w, int h, double scale)
{
  double was_dp = N.dp;
  bool was_tablet = N.tablet;
  N.W = w;
  N.H = h;
  /* dp () counts in the compositor's logical pixels; it picks the scale from the panel's DPI (3 on the S10e, the
   * reference's own density there); VIBEOS_DENSITY overrides it */
  const char *d = g_getenv ("VIBEOS_DENSITY");
  N.dp = d ? g_ascii_strtod (d, NULL) : scale > 0 ? scale : 3.0;
  /* a TV's: a tablet's landscape grid as tall as the screen, whatever the TV's size and scale (TV_HEIGHT_DP) */
  if (N.external && !d && MIN (w, h) > 0)
    N.dp = MIN (w, h) / TV_HEIGHT_DP;
  spongy_set_density (N.dp);
  N.tablet = N.external || MIN (w, h) / N.dp >= TABLET_SW_DP;
  N.status_dp = N.external ? 0 : N.tablet ? TAB_STATUS_BAR_DP : STATUS_BAR_DP;
  /* the density changed after the fonts were made at the old one: every font again (as for a font picked). A TV's
   * launcher's first size is the phone's screen, where its window maps before the shell moves it to the TV: its
   * labels and clock stayed at the phone's density, a third of their size on the TV (desk, 12-05) */
  if (N.tiles && (N.dp != was_dp || N.tablet != was_tablet) && !A.font_id)
    A.font_id = g_timeout_add (50, font_apply, NULL);
}

static void
on_close (gpointer data)
{
  g_main_loop_quit (A.loop);
}

static void
on_shown (gpointer data, guint64 frame)
{
  nav_shown (frame);
}

/* an app over the launcher (the launcher is not seen then): the wallpaper stops following the phone, its sensor polls
 * and its frames with it, until the launcher shows again */
static void
on_suspended (gpointer data, bool suspended)
{
  g_message ("%s", suspended ? "suspended: the parallax stops" : "shown again: the parallax follows the phone");
  A.suspended = suspended;
  parallax_run (A.par, !suspended && !N.external);
  /* an app over the home: whatever of the widgets' editing showed goes; the minute's timer stops until the home shows
   * again, which brings the widgets up to date at once */
  if (suspended)
    wedit_close_all ();
  home_seen (!suspended && !A.screen_off);
}

/* ---- a script (VIBEOS_LAUNCHER_SCRIPT) ------------------------------------------------------------------------- */

/* A file of steps that drives the launcher without a finger, for its tests and screenshots on a headless compositor:
 *   wait MS         nothing for MS
 *   down X Y        a finger down at X, Y (px)
 *   move X Y MS N   the finger to X, Y in N steps over MS
 *   up              the finger lifted
 *   back            the shell's Back
 *   key NAME        a key pressed and let go (an xkb keysym's name: Right, Return)
 *   shot NAME       logs "script: shot NAME" and waits for $XDG_RUNTIME_DIR/shot-done-K (the K-th shot taken); it
 *                   draws no frame of its own: the screen is taken as the last frame left it
 *   clock TIME      the clocks at TIME (ISO 8601, local: 2026-12-22T03:50) from now on, as at the minute's turn: the
 *                   frame it draws is the only one, as on a home at rest
 *   redraw          a frame drawn again, nothing changed
 *   end             logs "script: end"
 * Every other step draws a frame. */
static struct {
  char  **lines;
  int     at, shots;
  float   x, y, tx, ty;
  int     steps;
  double  step_ms;
} S;

static gboolean script_step (gpointer data);

static guint32
now_ms32 (void)
{
  return (guint32) (mono_ns () / 1000000);
}

static gboolean
script_move (gpointer data)
{
  S.x += (S.tx - S.x) / S.steps;
  S.y += (S.ty - S.y) / S.steps;
  on_touch (NULL, WL_TOUCH_MOTION, 99, S.x, S.y, now_ms32 ());
  if (--S.steps > 0) {
    g_timeout_add ((guint) S.step_ms, script_move, NULL);
    return G_SOURCE_REMOVE;
  }
  g_idle_add (script_step, NULL);
  return G_SOURCE_REMOVE;
}

static gboolean
script_shot_done (gpointer data)
{
  g_autofree char *name = g_strdup_printf ("shot-done-%d", S.shots);
  g_autofree char *flag = g_build_filename (g_get_user_runtime_dir (), name, NULL);
  if (!g_file_test (flag, G_FILE_TEST_EXISTS))
    return G_SOURCE_CONTINUE;
  g_idle_add (script_step, NULL);
  return G_SOURCE_REMOVE;
}

static gboolean
script_step (gpointer data)
{
  while (S.lines && S.lines[S.at]) {
    g_auto (GStrv) w = g_strsplit_set (g_strstrip (S.lines[S.at++]), " \t", -1);
    int n = g_strv_length (w);
    if (n == 0 || !*w[0] || w[0][0] == '#')
      continue;
    if (strcmp (w[0], "shot") && strcmp (w[0], "clock"))
      wl_schedule (N.wl);
    if (!strcmp (w[0], "wait") && n > 1) {
      g_timeout_add (atoi (w[1]), script_step, NULL);
      return G_SOURCE_REMOVE;
    } else if (!strcmp (w[0], "down") && n > 2) {
      S.x = atof (w[1]);
      S.y = atof (w[2]);
      on_touch (NULL, WL_TOUCH_DOWN, 99, S.x, S.y, now_ms32 ());
    } else if (!strcmp (w[0], "move") && n > 2) {
      S.tx = atof (w[1]);
      S.ty = atof (w[2]);
      double ms = n > 3 ? atof (w[3]) : 100;
      S.steps = MAX (1, n > 4 ? atoi (w[4]) : 10);
      S.step_ms = ms / S.steps;
      g_timeout_add ((guint) S.step_ms, script_move, NULL);
      return G_SOURCE_REMOVE;
    } else if (!strcmp (w[0], "up")) {
      on_touch (NULL, WL_TOUCH_UP, 99, S.x, S.y, now_ms32 ());
    } else if (!strcmp (w[0], "back")) {
      nav_back ();
    } else if (!strcmp (w[0], "key") && n > 1) {
      xkb_keysym_t sym = xkb_keysym_from_name (w[1], XKB_KEYSYM_NO_FLAGS);
      on_key (NULL, 0, sym, "", true);
      on_key (NULL, 0, sym, "", false);
    } else if (!strcmp (w[0], "shot") && n > 1) {
      S.shots++;
      g_message ("script: shot %s", w[1]);
      g_timeout_add (100, script_shot_done, NULL);
      return G_SOURCE_REMOVE;
    } else if (!strcmp (w[0], "clock") && n > 1) {
      g_autoptr (GTimeZone) tz = g_time_zone_new_local ();
      /* (GLib's ISO 8601 has the seconds) */
      g_autofree char *iso = strlen (w[1]) == 16 ? g_strconcat (w[1], ":00", NULL) : g_strdup (w[1]);
      g_autoptr (GDateTime) t = g_date_time_new_from_iso8601 (iso, tz);
      if (t)
        wdraw_clock_set (t);
      else
        g_warning ("script: what time is \"%s\"?", w[1]);
    } else if (!strcmp (w[0], "redraw")) {
      /* (drawn) */
    } else if (!strcmp (w[0], "end")) {
      g_message ("script: end");
      return G_SOURCE_REMOVE;
    } else {
      g_warning ("script: what is \"%s\"?", w[0]);
    }
  }
  return G_SOURCE_REMOVE;
}

static void
script_start (void)
{
  const char *file = g_getenv ("VIBEOS_LAUNCHER_SCRIPT");
  g_autofree char *text = NULL;
  if (!file || !*file || !g_file_get_contents (file, &text, NULL, NULL))
    return;
  S.lines = g_strsplit (text, "\n", -1);
  g_timeout_add (1500, script_step, NULL);       /* (the first frames, the icons drawn) */
}

static gboolean
on_signal (gpointer data)
{
  g_main_loop_quit (A.loop);
  return G_SOURCE_REMOVE;
}

/* vibeos-launcher --rest-picture FILE W H DENSITY OUT: the wallpaper FILE as the home shows it at rest on a W × H px
 * screen of DENSITY px per dp (parallax_rest_picture ()), written to OUT as a JPEG, whole or not at all. The lock
 * screen shows it (the vibeos extension's keyguard.js), so that unlocking into the home moves nothing. */
static int
rest_picture (int argc, char **argv)
{
  if (argc != 7) {
    g_printerr ("usage: %s --rest-picture FILE W H DENSITY OUT\n", argv[0]);
    return 2;
  }
  int w = atoi (argv[3]), h = atoi (argv[4]);
  double density = g_ascii_strtod (argv[5], NULL);
  if (w <= 0 || h <= 0 || w > 16384 || h > 16384 || !(density > 0)) {
    g_printerr ("%s: not a screen: %s x %s at %s\n", argv[0], argv[3], argv[4], argv[5]);
    return 2;
  }
  g_autoptr (GdkPixbuf) pb = parallax_rest_picture (argv[2], w, h, density, WALLPAPER_ZOOM);
  if (!pb) {
    g_printerr ("%s: no picture in %s\n", argv[0], argv[2]);
    return 1;
  }
  g_autofree char *tmp = g_strdup_printf ("%s.%d.part", argv[6], (int) getpid ());
  g_autoptr (GError) error = NULL;
  if (!gdk_pixbuf_save (pb, tmp, "jpeg", &error, "quality", "95", NULL) || g_rename (tmp, argv[6]) != 0) {
    g_printerr ("%s: %s: %s\n", argv[0], argv[6], error ? error->message : g_strerror (errno));
    g_unlink (tmp);
    return 1;
  }
  return 0;
}

int
main (int argc, char **argv)
{
  if (argc > 1 && !strcmp (argv[1], "--rest-picture"))
    return rest_picture (argc, argv);
  setlocale (LC_ALL, "");
  bindtextdomain (GETTEXT_PACKAGE, LOCALEDIR);
  bind_textdomain_codeset (GETTEXT_PACKAGE, "UTF-8");
  textdomain (GETTEXT_PACKAGE);
  static const WlCallbacks cb = { on_resize, on_frame,  on_touch, on_key,   on_close,
                                  on_shown,  on_suspended, on_text, on_erase, on_submit,
                                  on_hover,  on_secondary, on_scroll };
  /* vibeos-launcher --external [CONNECTOR]: the home screen on a TV plugged in (vibeos.h), fullscreen on the output
   * of that connector (the shell's tvhome.js names the TV's) */
  N.external = argc > 1 && !strcmp (argv[1], "--external");
  const char *tv = N.external && argc > 2 ? argv[2] : NULL;
  A.loop = g_main_loop_new (NULL, FALSE);
  N.settings = g_settings_new ("vibeos.Shell");
  A.bg = g_settings_new ("org.gnome.desktop.background");
  A.iface = g_settings_new ("org.gnome.desktop.interface");
  g_autofree char *flag = g_build_filename (g_get_user_config_dir (), "vibeos-launcher", "debug-touch", NULL);
  A.debug_touch = g_getenv ("VIBEOS_DEBUG_TOUCH") || g_file_test (flag, G_FILE_TEST_EXISTS);
  N.wl = wl_open (N.external ? "vibeos.Launcher.External" : "vibeos.Launcher", tv, &cb, NULL);
  if (!N.wl)
    return 1;
  if (N.external) {
    g_message ("on a TV: the phone's home, read only, for a mouse and a keyboard");
    wl_set_desktop (N.wl);
  }
  g_unix_signal_add (SIGTERM, on_signal, NULL);
  g_unix_signal_add (SIGINT, on_signal, NULL);
  wl_schedule (N.wl);
  g_main_loop_run (A.loop);
  if (A.ready)
    gfx_finish ();
  return 0;
}
