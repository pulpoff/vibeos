/* The widgets' faces (widgets.h has the kinds), drawn by the launcher itself into the rect their cells take, and what
 * they show:
 *
 *   the clocks   the time and the date, made again on the minute (wdraw_tick, from main.c's minute, which runs only
 *                while the home can be seen: never while the screen is off or an app covers it), and the next alarm
 *                (the Clock's vibeos.Clock.Alarms NextAlarm, followed as it changes, never asked on a timer);
 *   the weather  the Weather app's own forecast and place (~/.cache/vibeos-launcher/forecast.json, weather.json),
 *                read again when the app writes them; when the forecast is WEATHER_STALE_S old and the home is
 *                shown, it is asked for again the app's way (curl, Open-Meteo, at most every WEATHER_STALE_S);
 *   the month    today, from the minute.
 *
 * The digital clock's VibeOS style is the clock row from before widgets, unchanged. The others are DeskClock's (its
 * Unbacked and Backed styles, its analog dial from the Clock app's own geometry) and, for the kinds stock Android
 * has none of, the same dark cards as Etar's: the 24 dp corners, the 16 dp inner ones.
 *
 * The Business look, while the UI is Business (vibeos.Theme ui-theme, Settings > Home screen > Themes > UI) or the
 * icon pack is: the cards warm and dark in a rose-gold rim, the texts near-white and bronze, the glyphs rose gold, as
 * the apps' Business parts (libvibeos/business.css); and the Business clock, the Business clock icon's dial without
 * its second hand, from its pictures (widgets/business/, tools/iconpack-business/make-business-pack.py --widgets).
 * The Space look, while the UI or the icon pack is Space: the cards gunmetal in a steel frame with a screw in each
 * corner, the texts white and blue-grey, the glyphs satin steel, as the apps' Space parts (libvibeos/space.css); the
 * small weather with no card, its sky's glyph in steel relief and its text shadowed, as the Space mock-up's; and the
 * Space clock, an aviation dial in a bezel, from its pictures (widgets/space/,
 * tools/iconpack-space/make-space-pack.py --widgets). */
#include <json-glib/json-glib.h>
#include <langinfo.h>
#include <librsvg/rsvg.h>
#include <math.h>
#include <string.h>

#include "image.h"
#include "vibeos.h"
#include "business.h"
#include "space.h"
#include "vibeos-locale.h"
#include "widgets.h"

#define PAD_DP              8             /* a widget's room inside its cells */
#define CARD_RGB            0x131B1C      /* a widget's surface: the menus' */
#define CARD_ALPHA          0.94f
#define CARD_RADIUS_DP      24
#define INNER_RADIUS_DP     16
#define TEXT_RGB            0xDDE7E9
#define DIM_RGB             0xA2ADAF
#define ACCENT_RGB          0xA9EEF8      /* the plain clock's time, the month's today */
#define ON_ACCENT_RGB       0x00363D
#define PILL_RGB            0x1F3436      /* the Backed clock's tonal pill */
#define SEARCH_RGB          0x1B2829

/* the digital clock's VibeOS style: the clock row as it was (home.c before widgets) */
#define CLOCK_TIME_DP       51
#define CLOCK_TIME_BASELINE_DP (208.5 / 3.0)   /* below the cell's top */
#define CLOCK_DATE_DP       9
#define CLOCK_DATE_BASELINE_DP (247 / 3.0)
#define CLOCK_TIME_RGB      0xE0E0E0
#define CLOCK_ROW_DP        116.5          /* the S10e's cell the baselines were measured in */
/* DeskClock's: the time up to 80 dp, auto-sized */
#define DIGITAL_MAX_DP      80
/* the analog dial (the Clock app's analog-clock.c, in its 1176-unit viewport) */
#define DIAL_VIEWPORT       1176.0f
#define DIAL_CENTRE         588.0f
#define DIAL_OUTER          509.1f
#define DIAL_WIDTH          26.0f
#define BIZ_SIZES           3             /* a pictured clock's pictures kept, at so many sizes */
#define WEATHER_STALE_S     (30 * 60)
#define WEATHER_UA          "vibeos-weather/1.0 (VibeOS)"
#define MAX_HOURS           8
#define MAX_DAYS            5

/* a pictured clock's (Business's, Space's) pictures, in the order drawn (clock-NAME.png; clock.json their boxes) */
enum { BIZ_DIAL, BIZ_HOUR_SHADOW, BIZ_HOUR, BIZ_MINUTE_SHADOW, BIZ_MINUTE, BIZ_CAP, BIZ_PARTS };
static const char *const BIZ_NAMES[BIZ_PARTS] = { "dial", "hour-shadow", "hour", "minute-shadow", "minute", "cap" };

typedef struct {
  int     side;                      /* px, 0: none */
  gint64  used;
  GfxTex *tex[BIZ_PARTS];
} BizClock;

/* a look's clock pictures: widgets/NAME/ */
typedef struct {
  const char *name;
  const char *title;                 /* for the log */
  bool        looked, found;         /* looked for, found whole */
  char       *dir;
  float       box[BIZ_PARTS][4];     /* each picture's box, of the side */
  float       off[2][2];             /* the hands' shadows' offsets, of the side */
  BizClock    sizes[BIZ_SIZES];
} Pictures;

static Pictures business_clock = { "business", "Business" }, space_clock = { "space", "Space" };

typedef struct {
  char  *label;                      /* "14:00", "Fri" */
  double t, hi, lo;                  /* °C */
  int    code;
  bool   day;
} WxSlot;

static struct {
  /* the clocks */
  int         hour, minute;
  char       *time, *date, *alarm;   /* the alarm: NULL without one */
  gint64      next_alarm;
  GDBusProxy *alarms;
  GDateTime  *today;
  GDateTime  *set_now;               /* the time the clocks show instead of the time (a script's, main.c), or NULL */
  /* the weather */
  bool        wx_read;               /* the files read since they last changed */
  bool        wx_have;
  double      wx_temp, wx_hi, wx_lo;
  int         wx_code;
  bool        wx_day;
  char       *wx_place;
  gint64      wx_mtime;
  double      wx_lat, wx_lon;
  bool        wx_where;              /* a place on file */
  WxSlot      hours[MAX_HOURS], days[MAX_DAYS];
  int         n_hours, n_days;
  GFileMonitor *wx_monitor;
  gint64      wx_asked;              /* the last fetch's start (s) */
  bool        wx_fetching;
  GSettings  *wx_settings;           /* vibeos.Weather, for the unit; NULL without the schema */
  bool        fahrenheit;
  /* the month shown by each month widget, from this one (its arrows): widget id → months on */
  GHashTable *months;
  /* the texts laid out, by font, room and text; and the symbolic icons drawn, by name and size */
  GHashTable *layouts, *icons;
  /* the look: vibeos.Theme (NULL without its ui-theme), vibeos.Shell (the icon pack) */
  GSettings  *theme, *shell;
  WdrawLook   look;
} D;

/* ---- text ---------------------------------------------------------------------------------------------------- */

/* a font of about px: sizes in steps, so that a widget being resized asks for a few fonts, not one a px */
static TextFont *
font (int weight, float px, const char *axes)
{
  float q = px < 40 ? 1 : px < 120 ? 4 : 8;
  px = MAX (1, floorf (px / q) * q);
  return text_font_axes ("VibeOS Roboto", weight, px, axes);
}

static TextLayout *
lay (TextFont *f, const char *text, float max_w, int lines, TextAlign align)
{
  if (!text)
    return NULL;
  if (!D.layouts)
    D.layouts = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, (GDestroyNotify) text_layout_free);
  if (g_hash_table_size (D.layouts) > 400)
    g_hash_table_remove_all (D.layouts);
  char *key = g_strdup_printf ("%p|%.0f|%d|%d|%s", (void *) f, max_w, lines, align, text);
  TextLayout *l = g_hash_table_lookup (D.layouts, key);
  if (l) {
    g_free (key);
    return l;
  }
  l = text_layout (f, text, max_w, lines, align);
  g_hash_table_insert (D.layouts, key, l);
  return l;
}

/* text in a box w × h: as large as max_px and the box let it be, one line */
static TextFont *
fit (const char *text, int weight, const char *axes, float max_px, float w, float h)
{
  float px = MIN (max_px, h);
  TextFont *f = font (weight, px, axes);
  float tw = text_layout_width (lay (f, text, 0, 1, TEXT_LEFT));
  if (tw > w && tw > 0)
    f = font (weight, px * w / tw, axes);
  return f;
}

/* one line of text with its baseline at y (left, centred or right of x) */
static float
line (TextFont *f, const char *text, float x, float baseline, float max_w, TextAlign align, GfxColor c, bool shadow)
{
  TextLayout *l = lay (f, text, max_w, 1, align);
  if (!l)
    return 0;
  label_draw (l, x, baseline - text_ascent (f), c, shadow);
  return text_layout_width (l);
}

/* the interface reads right to left (Hebrew among VibeOS's languages): the month's weeks run that way */
static int rtl = -1;

static bool
rtl_ui (void)
{
  if (rtl < 0) {
    g_autofree char *lang = vibeos_interface_language ();
    static const char *const rtl_langs[] = { "he", "ar", "fa", "ur", "yi", "ps", "sd", "ug", "dv", NULL };
    rtl = g_strv_contains (rtl_langs, lang);
  }
  return rtl;
}

static GfxColor
rgba (guint32 rgb, float a)
{
  return GFX_RGBA (rgb, a);
}

/* ---- icons --------------------------------------------------------------------------------------------------- */

/* an icon theme's symbolic icon, found in the data dirs (Adwaita's), as a white mask */
static char *
symbolic_file (const char *name)
{
  static const char *const cats[] = { "status", "actions", "apps", "devices", "places", "legacy", "ui" };
  const char *const *dirs = g_get_system_data_dirs ();
  for (const char *const *d = dirs; d && *d; d++)
    for (guint c = 0; c < G_N_ELEMENTS (cats); c++) {
      g_autofree char *svg = g_strconcat (name, ".svg", NULL);
      char *f = g_build_filename (*d, "icons", "Adwaita", "symbolic", cats[c], svg, NULL);
      if (g_file_test (f, G_FILE_TEST_EXISTS))
        return f;
      g_free (f);
    }
  return NULL;
}

/* the white mask in the look's metal (rose gold, satin steel): lighter at its top, darker at its bottom, as lit from
 * above */
static void
gild (guint8 *p, int stride, int px, guint32 top_rgb, guint32 bottom_rgb)
{
  int y0 = px, y1 = -1;
  for (int y = 0; y < px; y++)
    for (int x = 0; x < px; x++)
      if (p[y * stride + x * 4 + 3]) {
        y0 = MIN (y0, y);
        y1 = MAX (y1, y);
      }
  GfxColor top = GFX_RGBA (top_rgb, 1), bottom = GFX_RGBA (bottom_rgb, 1);
  for (int y = MAX (y0, 0); y <= y1; y++) {
    float t = y1 > y0 ? (float) (y - y0) / (y1 - y0) : 0.5f;
    float c[3] = { bottom.b + (top.b - bottom.b) * (1 - t), bottom.g + (top.g - bottom.g) * (1 - t),
                   bottom.r + (top.r - bottom.r) * (1 - t) };
    for (int x = 0; x < px; x++) {
      guint8 *q = p + y * stride + x * 4;
      for (int i = 0; i < 3; i++)
        q[i] = (guint8) lroundf (c[i] * q[3]);
    }
  }
}

/* a symbolic icon's mask, white, or in the look's metal (WDRAW_LOOK_VIBEOS: white) */
static GfxTex *
symbolic (const char *name, float size, WdrawLook metal)
{
  static const char *const suffix[] = { "", "-gold", "-steel" };
  int px = MAX (4, (int) (ceilf (size / 4) * 4));
  if (!D.icons)
    D.icons = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  g_autofree char *key = g_strdup_printf ("%s@%d%s", name, px, suffix[metal]);
  if (g_hash_table_contains (D.icons, key))
    return g_hash_table_lookup (D.icons, key);
  GfxTex *t = NULL;
  g_autofree char *file = symbolic_file (name);
  RsvgHandle *h = file ? rsvg_handle_new_from_file (file, NULL) : NULL;
  if (h) {
    cairo_surface_t *s = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, px, px);
    cairo_t *cr = cairo_create (s);
    RsvgRectangle vp = { 0, 0, px, px };
    rsvg_handle_render_document (h, cr, &vp, NULL);
    cairo_destroy (cr);
    cairo_surface_flush (s);
    /* every colour white, at its own coverage: tinted when drawn */
    guint8 *p = cairo_image_surface_get_data (s);
    int stride = cairo_image_surface_get_stride (s);
    for (int y = 0; y < px; y++)
      for (int x = 0; x < px; x++) {
        guint8 *q = p + y * stride + x * 4;
        q[0] = q[1] = q[2] = q[3];
      }
    if (metal == WDRAW_LOOK_BUSINESS)
      gild (p, stride, px, BIZ_GLYPH_TOP_RGB, BIZ_GLYPH_BOTTOM_RGB);
    else if (metal == WDRAW_LOOK_SPACE)
      gild (p, stride, px, SPACE_GLYPH_TOP_RGB, SPACE_GLYPH_BOTTOM_RGB);
    t = gfx_tex_from_bgra (px, px, p, stride);
    cairo_surface_destroy (s);
    g_object_unref (h);
  }
  g_hash_table_insert (D.icons, g_steal_pointer (&key), t);
  return t;
}

static void
tint (GfxTex *tex, float x, float y, float s, GfxColor c)
{
  if (!tex)
    return;
  GfxInst *q = gfx_push (tex, GFX_PIPE_QUAD);
  float a = q->a * c.a;
  q->x = roundf (x); q->y = roundf (y); q->w = s; q->h = s;
  q->u1 = q->v1 = 1;
  q->r = c.r * a; q->g = c.g * a; q->b = c.b * a; q->a = a;
  q->mode = GFX_MODE_TEX;
}

/* a symbolic icon s px across at x, y in c; in the Business look in rose gold, in the Space look in satin steel, at
 * c's opacity */
static void
glyph (const char *name, float s, float x, float y, GfxColor c)
{
  if (D.look != WDRAW_LOOK_VIBEOS)
    tint (symbolic (name, s, D.look), x, y, s, (GfxColor) { 1, 1, 1, c.a });
  else
    tint (symbolic (name, s, WDRAW_LOOK_VIBEOS), x, y, s, c);
}

/* the Space look's glyph in relief, s px across at x, y: a soft shadow under it down and to the right, its edge lit at
 * the top left and dark at the bottom right, its face satin steel, lighter at its top: a raised plate of metal, as
 * the Space pack's glyphs (no card under it: it stands on the wallpaper) */
static void
embossed (const char *name, float s, float x, float y, float alpha)
{
  GfxTex *mask = symbolic (name, s, WDRAW_LOOK_VIBEOS), *steel = symbolic (name, s, WDRAW_LOOK_SPACE);
  float e = MAX (1.0f, s / 48);
  tint (mask, x + 2.5f * e, y + 3.5f * e, s, (GfxColor) { 0, 0, 0, 0.30f * alpha });
  tint (mask, x + 1.2f * e, y + 1.8f * e, s, (GfxColor) { 0, 0, 0, 0.50f * alpha });
  tint (mask, x + 0.9f * e, y + 0.9f * e, s, rgba (SPACE_SEAM_RGB, 0.95f * alpha));
  tint (mask, x - 0.8f * e, y - 0.8f * e, s, rgba (0xF4F8FB, 0.85f * alpha));
  tint (steel, x, y, s, (GfxColor) { 1, 1, 1, alpha });
}

/* ---- the clocks' data ---------------------------------------------------------------------------------------- */

static void
alarm_text (void)
{
  g_clear_pointer (&D.alarm, g_free);
  if (D.next_alarm <= 0)
    return;
  g_autoptr (GDateTime) at = g_date_time_new_from_unix_local (D.next_alarm);
  g_autoptr (GDateTime) now = g_date_time_new_now_local ();
  if (!at || g_date_time_difference (at, now) > 7 * G_TIME_SPAN_DAY || g_date_time_compare (at, now) < 0)
    return;
  g_autofree char *time = vibeos_format_time (at);
  g_autofree char *day = vibeos_format_date (at, "EEE");
  /* within a day: the time alone, as DeskClock's widget has it; later in the week, the day with it */
  D.alarm = g_date_time_difference (at, now) < G_TIME_SPAN_DAY - G_TIME_SPAN_HOUR ? g_strdup (time)
                                                                                 : g_strdup_printf ("%s %s", day, time);
}

static void
alarm_read (void)
{
  g_autoptr (GVariant) v = D.alarms ? g_dbus_proxy_get_cached_property (D.alarms, "NextAlarm") : NULL;
  D.next_alarm = v && g_variant_is_of_type (v, G_VARIANT_TYPE_INT64) ? g_variant_get_int64 (v) : 0;
  alarm_text ();
  wl_schedule (N.wl);
}

static void
alarm_props (GDBusProxy *proxy, GVariant *changed, GStrv invalidated, gpointer data)
{
  alarm_read ();
}

static void
alarm_owner (GObject *proxy, GParamSpec *pspec, gpointer data)
{
  alarm_read ();
}

static void
alarm_proxy (GObject *src, GAsyncResult *res, gpointer data)
{
  D.alarms = g_dbus_proxy_new_for_bus_finish (res, NULL);
  if (!D.alarms)
    return;
  g_signal_connect (D.alarms, "g-properties-changed", G_CALLBACK (alarm_props), NULL);
  g_signal_connect (D.alarms, "notify::g-name-owner", G_CALLBACK (alarm_owner), NULL);
  alarm_read ();
}

void
wdraw_tick (void)
{
  g_autoptr (GDateTime) now = D.set_now ? g_date_time_ref (D.set_now) : g_date_time_new_now_local ();
  g_free (D.time);
  g_free (D.date);
  D.time = vibeos_format_clock (now);
  D.date = vibeos_format_date (now, "EEEMMMd");
  D.hour = g_date_time_get_hour (now);
  D.minute = g_date_time_get_minute (now);
  g_clear_pointer (&D.today, g_date_time_unref);
  D.today = g_date_time_ref (now);
  alarm_text ();
  wl_schedule (N.wl);
}

/* ---- the weather's data -------------------------------------------------------------------------------------- */

static char *
cache_file (const char *name)
{
  return g_build_filename (g_get_user_cache_dir (), "vibeos-launcher", name, NULL);
}

static double
num (JsonArray *a, guint i)
{
  if (!a || i >= json_array_get_length (a))
    return NAN;
  JsonNode *n = json_array_get_element (a, i);
  return JSON_NODE_HOLDS_VALUE (n) ? json_node_get_double (n) : NAN;
}

static const char *
str (JsonArray *a, guint i)
{
  if (!a || i >= json_array_get_length (a))
    return NULL;
  JsonNode *n = json_array_get_element (a, i);
  return JSON_NODE_HOLDS_VALUE (n) && json_node_get_value_type (n) == G_TYPE_STRING ? json_node_get_string (n) : NULL;
}

static JsonArray *
arr (JsonObject *o, const char *name)
{
  JsonNode *n = o ? json_object_get_member (o, name) : NULL;
  return n && JSON_NODE_HOLDS_ARRAY (n) ? json_node_get_array (n) : NULL;
}

static double
member (JsonObject *o, const char *name)
{
  JsonNode *n = o ? json_object_get_member (o, name) : NULL;
  return n && JSON_NODE_HOLDS_VALUE (n) ? json_node_get_double (n) : NAN;
}

static GDateTime *
parse_local (const char *t)
{
  if (!t)
    return NULL;
  g_autoptr (GTimeZone) tz = g_time_zone_new_local ();
  g_autofree char *full = strlen (t) == 16 ? g_strconcat (t, ":00", NULL) : g_strdup (t);
  return g_date_time_new_from_iso8601 (full, tz);
}

static void
slots_clear (void)
{
  for (int i = 0; i < D.n_hours; i++)
    g_free (D.hours[i].label);
  for (int i = 0; i < D.n_days; i++)
    g_free (D.days[i].label);
  D.n_hours = D.n_days = 0;
}

static gint64
mtime (const char *path)
{
  g_autoptr (GFile) f = g_file_new_for_path (path);
  g_autoptr (GFileInfo) info = g_file_query_info (f, G_FILE_ATTRIBUTE_TIME_MODIFIED, 0, NULL, NULL);
  return info ? (gint64) g_file_info_get_attribute_uint64 (info, G_FILE_ATTRIBUTE_TIME_MODIFIED) : 0;
}

static void
unit_read (void)
{
  g_autofree char *u = D.wx_settings ? g_settings_get_string (D.wx_settings, "temperature-unit") : NULL;
  if (!g_strcmp0 (u, "celsius"))
    D.fahrenheit = false;
  else if (!g_strcmp0 (u, "fahrenheit"))
    D.fahrenheit = true;
  else
    D.fahrenheit = vibeos_locale_uses_fahrenheit ();
}

/* the place and the forecast on file, the current hour's and the next ones', today's and the next days' */
static void
weather_read (void)
{
  D.wx_read = true;
  D.wx_have = D.wx_where = false;
  slots_clear ();
  g_clear_pointer (&D.wx_place, g_free);
  unit_read ();

  g_autofree char *place = cache_file ("weather.json");
  g_autoptr (JsonParser) pp = json_parser_new ();
  if (json_parser_load_from_file (pp, place, NULL) && JSON_NODE_HOLDS_OBJECT (json_parser_get_root (pp))) {
    JsonObject *o = json_node_get_object (json_parser_get_root (pp));
    D.wx_lat = json_object_get_double_member_with_default (o, "lat", 0);
    D.wx_lon = json_object_get_double_member_with_default (o, "lon", 0);
    D.wx_where = D.wx_lat || D.wx_lon;
    const char *name = json_object_get_string_member_with_default (o, "place", "");
    D.wx_place = *name ? g_strdup (name) : NULL;
  }

  g_autofree char *path = cache_file ("forecast.json");
  g_autoptr (JsonParser) jp = json_parser_new ();
  if (!json_parser_load_from_file (jp, path, NULL) || !JSON_NODE_HOLDS_OBJECT (json_parser_get_root (jp)))
    return;
  JsonObject *o = json_node_get_object (json_parser_get_root (jp));
  /* a forecast for another place than the one on file is not this place's weather */
  double lat = json_object_get_double_member_with_default (o, "latitude", 999);
  double lon = json_object_get_double_member_with_default (o, "longitude", 999);
  if (D.wx_where && (fabs (lat - D.wx_lat) > 0.2 || fabs (lon - D.wx_lon) > 0.2))
    return;
  JsonNode *cn = json_object_get_member (o, "current");
  JsonObject *c = cn && JSON_NODE_HOLDS_OBJECT (cn) ? json_node_get_object (cn) : NULL;
  D.wx_temp = member (c, "temperature_2m");
  D.wx_code = (int) member (c, "weather_code");
  D.wx_day = member (c, "is_day") != 0;
  D.wx_have = !isnan (D.wx_temp);
  D.wx_mtime = mtime (path);
  const char *now = c && json_object_has_member (c, "time") ? json_object_get_string_member (c, "time") : NULL;

  JsonNode *hn = json_object_get_member (o, "hourly");
  JsonObject *h = hn && JSON_NODE_HOLDS_OBJECT (hn) ? json_node_get_object (hn) : NULL;
  JsonArray *ht = arr (h, "time"), *htemp = arr (h, "temperature_2m"), *hcode = arr (h, "weather_code");
  JsonArray *hday = arr (h, "is_day");
  /* the hours after the current one ("2026-12-17T13:15": from 14:00 on) */
  for (guint i = 0; ht && i < json_array_get_length (ht) && D.n_hours < MAX_HOURS; i++) {
    const char *t = str (ht, i);
    if (!t || (now && strcmp (t, now) <= 0))
      continue;
    g_autoptr (GDateTime) dt = parse_local (t);
    if (!dt)
      continue;
    D.hours[D.n_hours++] = (WxSlot) { vibeos_format_date (dt, "j"), num (htemp, i), NAN, NAN, (int) num (hcode, i),
                                      num (hday, i) != 0 };
  }
  JsonNode *dn = json_object_get_member (o, "daily");
  JsonObject *d = dn && JSON_NODE_HOLDS_OBJECT (dn) ? json_node_get_object (dn) : NULL;
  JsonArray *dt = arr (d, "time"), *dmax = arr (d, "temperature_2m_max"), *dmin = arr (d, "temperature_2m_min");
  JsonArray *dcode = arr (d, "weather_code");
  g_autoptr (GDateTime) today = g_date_time_new_now_local ();
  g_autofree char *ymd = g_date_time_format (today, "%Y-%m-%d");
  D.wx_hi = D.wx_lo = NAN;
  for (guint i = 0; dt && i < json_array_get_length (dt); i++) {
    const char *t = str (dt, i);
    if (!t || strcmp (t, ymd) < 0)
      continue;
    if (!strcmp (t, ymd)) {
      D.wx_hi = num (dmax, i);
      D.wx_lo = num (dmin, i);
      continue;
    }
    if (D.n_days >= MAX_DAYS)
      break;
    g_autofree char *full = g_strconcat (t, "T12:00", NULL);
    g_autoptr (GDateTime) day = parse_local (full);
    if (day)
      D.days[D.n_days++] = (WxSlot) { vibeos_format_date (day, "EEE"), NAN, num (dmax, i), num (dmin, i),
                                      (int) num (dcode, i), true };
  }
}

static void
weather_changed (GFileMonitor *m, GFile *f, GFile *other, GFileMonitorEvent event, gpointer data)
{
  if (event != G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT && event != G_FILE_MONITOR_EVENT_CREATED &&
      event != G_FILE_MONITOR_EVENT_RENAMED && event != G_FILE_MONITOR_EVENT_MOVED_IN &&
      event != G_FILE_MONITOR_EVENT_DELETED)
    return;
  D.wx_read = false;
  wl_schedule (N.wl);
}

static void
unit_changed (GSettings *s, const char *key, gpointer data)
{
  D.wx_read = false;
  wl_schedule (N.wl);
}

static bool
weather_shown (void)
{
  for (guint i = 0; N.model && i < N.model->widgets->len; i++)
    if (g_str_has_prefix (((ModelWidget *) N.model->widgets->pdata[i])->kind, "weather"))
      return true;
  return false;
}

static void
fetched (GObject *src, GAsyncResult *res, gpointer data)
{
  D.wx_fetching = false;
  g_autofree char *out = NULL;
  gboolean ok = g_subprocess_communicate_utf8_finish (G_SUBPROCESS (src), res, &out, NULL, NULL) && out;
  g_autoptr (JsonParser) jp = json_parser_new ();
  if (!ok || !json_parser_load_from_data (jp, out, -1, NULL) || !JSON_NODE_HOLDS_OBJECT (json_parser_get_root (jp))) {
    g_message ("widgets: Open-Meteo gave no forecast");
    return;
  }
  /* the Weather app's file: the app shows it at its next start, and the widgets read it again (weather_changed) */
  g_autofree char *path = cache_file ("forecast.json");
  g_autofree char *dir = g_path_get_dirname (path);
  g_mkdir_with_parents (dir, 0700);
  g_file_set_contents (path, out, -1, NULL);
}

static char *
deg (double v)
{
  char s[G_ASCII_DTOSTR_BUF_SIZE];
  double r = round (v * 10) / 10;
  g_ascii_formatd (s, sizeof s, "%.1f", r == 0 ? 0 : r);
  return g_strdup (s);
}

/* The forecast asked for again when a weather widget is on the home, the home is shown and the forecast is
 * WEATHER_STALE_S old, and no sooner after the last ask (answered or not); the Weather app's URL, for the place it
 * found (none: the widget says to open the app) */
static void
weather_maybe_fetch (void)
{
  if (N.external || D.wx_fetching || !weather_shown ())
    return;
  if (!D.wx_read)
    weather_read ();
  gint64 now = g_get_real_time () / G_USEC_PER_SEC;
  if (!D.wx_where || now - D.wx_mtime < WEATHER_STALE_S || now - D.wx_asked < WEATHER_STALE_S)
    return;
  D.wx_asked = now;
  g_autofree char *la = deg (D.wx_lat), *lo = deg (D.wx_lon);
  g_autofree char *url = g_strdup_printf (
    "https://api.open-meteo.com/v1/forecast?latitude=%s&longitude=%s&timezone=auto&past_days=1&forecast_days=8"
    "&current=temperature_2m,apparent_temperature,weather_code,is_day,relative_humidity_2m,wind_speed_10m,pressure_msl"
    "&hourly=temperature_2m,weather_code,precipitation_probability,is_day"
    "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max,sunrise,sunset,"
    "uv_index_max", la, lo);
  const char *argv[] = { "curl", "-sf", "--max-time", "20", "-A", WEATHER_UA, url, NULL };
  GSubprocess *sp = g_subprocess_newv (argv, G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL);
  if (!sp)
    return;
  D.wx_fetching = true;
  g_subprocess_communicate_utf8_async (sp, NULL, NULL, fetched, NULL);
  g_object_unref (sp);
}

static const char *
wx_icon (int code, bool day)
{
  if (code == 0)
    return day ? "weather-clear-symbolic" : "weather-clear-night-symbolic";
  if (code <= 2)
    return day ? "weather-few-clouds-symbolic" : "weather-few-clouds-night-symbolic";
  if (code == 3)
    return "weather-overcast-symbolic";
  if (code == 45 || code == 48)
    return "weather-fog-symbolic";
  if ((code >= 51 && code <= 57) || (code >= 80 && code <= 82))
    return "weather-showers-scattered-symbolic";
  if (code >= 61 && code <= 67)
    return "weather-showers-symbolic";
  if ((code >= 71 && code <= 77) || code == 85 || code == 86)
    return "weather-snow-symbolic";
  if (code >= 95)
    return "weather-storm-symbolic";
  return "weather-overcast-symbolic";
}

/* the sky's name, as the Weather app names it (in its own translations: the widgets show only while it is there) */
static const char *
wx_name (int code)
{
  static const struct { int upto; const char *name; } names[] = {
    { 0, "Clear" }, { 1, "Mostly clear" }, { 2, "Partly cloudy" }, { 3, "Cloudy" }, { 48, "Fog" },
    { 55, "Drizzle" }, { 57, "Freezing drizzle" }, { 63, "Rain" }, { 65, "Heavy rain" }, { 67, "Freezing rain" },
    { 75, "Snow" }, { 77, "Snow grains" }, { 81, "Showers" }, { 82, "Heavy showers" }, { 86, "Snow showers" },
    { 99, "Thunderstorm" },
  };
  for (guint i = 0; i < G_N_ELEMENTS (names); i++)
    if (code <= names[i].upto)
      return i == 0 ? g_dpgettext2 ("vibeos-weather", "sky", names[i].name)
                    : g_dgettext ("vibeos-weather", names[i].name);
  return g_dgettext ("vibeos-weather", "Cloudy");
}

static char *
temp (double c)
{
  if (isnan (c))
    return g_strdup ("–°");
  double r = round (D.fahrenheit ? c * 9 / 5 + 32 : c);
  return g_strdup_printf ("%.0f°", r == 0 ? 0 : r);
}

/* "H 9° L 3°", the day's highest and lowest */
static char *
high_low (double hi, double lo)
{
  g_autofree char *h = temp (hi), *l = temp (lo);
  /* TRANSLATORS: the day's highest and lowest temperatures, short ("H 9° L 3°") */
  return g_strdup_printf (_("H %s L %s"), h, l);
}

/* ---- drawing -------------------------------------------------------------------------------------------------- */

/* a colour of the look shown: VibeOS's, Business's or Space's */
static guint32
look (guint32 vibeos, guint32 business, guint32 space)
{
  return D.look == WDRAW_LOOK_BUSINESS ? business : D.look == WDRAW_LOOK_SPACE ? space : vibeos;
}

/* the Business look's rim round a rounded rect: rose gold, a lighter crest along it, a dark seam inside it */
static void
biz_rim (float x, float y, float w, float h, float r, float alpha)
{
  float rw = MIN (dp (BIZ_RIM_DP), MIN (w, h) / 4), o = rw / 4;
  gfx_ring (x, y, w, h, r, rw, rgba (BIZ_RIM_RGB, alpha));
  gfx_ring (x + o, y + o, w - 2 * o, h - 2 * o, MAX (0, r - o), rw * 0.38f, rgba (BIZ_CREST_RGB, 0.55f * alpha));
  gfx_ring (x + rw, y + rw, w - 2 * rw, h - 2 * rw, MAX (0, r - rw), rw / 2, rgba (BIZ_SEAM_RGB, 0.8f * alpha));
}

/* the Space look's frame round a rounded rect: a dark edge, the steel frame, its light along it, a dark seam inside
 * it; a screw in each corner of one big enough, and a lit slot down each side of one tall enough */
static void
space_frame (float x, float y, float w, float h, float r, float alpha)
{
  float rw = MIN (dp (SPACE_RIM_DP), MIN (w, h) / 4), o = rw / 3;
  gfx_ring (x, y, w, h, r, rw + o, rgba (SPACE_SEAM_RGB, 0.9f * alpha));
  gfx_ring (x + o, y + o, w - 2 * o, h - 2 * o, MAX (0, r - o), rw, rgba (SPACE_RIM_RGB, alpha));
  gfx_ring (x + o, y + o, w - 2 * o, h - 2 * o, MAX (0, r - o), rw * 0.35f, rgba (SPACE_CREST_RGB, 0.45f * alpha));
  float in = o + rw;
  gfx_ring (x + in, y + in, w - 2 * in, h - 2 * in, MAX (0, r - in), rw / 2, rgba (SPACE_SEAM_RGB, 0.8f * alpha));
  if (MIN (w, h) >= dp (56)) {
    float sr = dp (2), at = in + dp (5);
    for (int i = 0; i < 4; i++) {
      float cx = i & 1 ? x + w - at : x + at, cy = i & 2 ? y + h - at : y + at;
      gfx_rect (cx - sr - dp (0.5f), cy - sr - dp (0.5f), 2 * sr + dp (1), 2 * sr + dp (1), sr + dp (0.5f),
                rgba (SPACE_SEAM_RGB, 0.8f * alpha));
      gfx_rect (cx - sr, cy - sr, 2 * sr, 2 * sr, sr, rgba (SPACE_SCREW_RGB, alpha));
      gfx_rect (cx - sr * 0.45f, cy - sr * 0.45f, sr * 0.9f, sr * 0.9f, sr * 0.45f, rgba (SPACE_SEAM_RGB, 0.7f * alpha));
    }
  }
  if (h >= dp (72)) {
    float lh = MIN (dp (28), h * 0.3f), lw = dp (1.5f);
    for (int i = 0; i < 2; i++) {
      float lx = i ? x + w - o - rw / 2 - lw / 2 : x + o + rw / 2 - lw / 2, ly = y + (h - lh) / 2;
      gfx_rect (lx - dp (1.5f), ly - dp (1.5f), lw + dp (3), lh + dp (3), dp (2), rgba (SPACE_LIGHT_RGB, 0.18f * alpha));
      gfx_rect (lx, ly, lw, lh, lw / 2, rgba (SPACE_LIGHT_RGB, 0.9f * alpha));
    }
  }
}

/* a widget's surface, rgb at a of alpha; in the Business look the cards' leather in its rim, in the Space look their
 * gunmetal in its frame */
static void
plate (float x, float y, float w, float h, float r, guint32 rgb, float a, float alpha)
{
  if (D.look == WDRAW_LOOK_VIBEOS) {
    gfx_rect (x, y, w, h, r, rgba (rgb, a * alpha));
    return;
  }
  if (D.look == WDRAW_LOOK_SPACE) {
    gfx_rect (x, y, w, h, r, rgba (SPACE_CARD_RGB, a * alpha));
    space_frame (x, y, w, h, r, alpha);
    return;
  }
  gfx_rect (x, y, w, h, r, rgba (BIZ_CARD_RGB, a * alpha));
  biz_rim (x, y, w, h, r, alpha);
}

static void
card (float x, float y, float w, float h, float alpha)
{
  float r = D.look == WDRAW_LOOK_SPACE ? dp (SPACE_RADIUS_DP) : dp (CARD_RADIUS_DP);
  plate (x, y, w, h, MIN (r, MIN (w, h) / 2), CARD_RGB, CARD_ALPHA, alpha);
}

static GfxColor
text_c (float alpha)
{
  return rgba (look (TEXT_RGB, BIZ_TEXT_RGB, SPACE_TEXT_RGB), alpha);
}

static GfxColor
dim_c (float alpha)
{
  return rgba (look (DIM_RGB, BIZ_DIM_RGB, SPACE_DIM_RGB), alpha);
}

/* the clock row as it was: the time and the date centred across the rect, at the baselines the row had (a taller
 * widget's block in its middle) */
static void
draw_clock_vibeos (float x, float y, float w, float h, float alpha)
{
  float top = y + MAX (0, (h - dp (CLOCK_ROW_DP)) / 2), cx = x + w / 2;
  TextFont *tf = font (600, dp (CLOCK_TIME_DP), "opsz=144,wdth=86");
  TextLayout *tl = lay (tf, D.time, 0, 1, TEXT_CENTER);
  if (tl && text_layout_width (tl) > w - dp (8)) {
    tf = font (600, dp (CLOCK_TIME_DP) * (w - dp (8)) / text_layout_width (tl), "opsz=144,wdth=86");
    tl = lay (tf, D.time, 0, 1, TEXT_CENTER);
  }
  float baseline = MIN (top + dp (CLOCK_TIME_BASELINE_DP), y + h - dp (CLOCK_DATE_BASELINE_DP - CLOCK_TIME_BASELINE_DP) -
                                                               dp (6));
  if (tl)
    text_draw (tl, cx, baseline - text_ascent (tf), rgba (CLOCK_TIME_RGB, alpha));
  TextFont *df = font (700, dp (CLOCK_DATE_DP), "opsz=18,ROND=100");
  TextLayout *dl = lay (df, D.date, w, 1, TEXT_CENTER);
  if (dl)
    label_draw (dl, x, baseline + dp (CLOCK_DATE_BASELINE_DP - CLOCK_TIME_BASELINE_DP) - text_ascent (df),
                (GfxColor) { 1, 1, 1, alpha }, false);
}

/* DeskClock's digital clock: the time as large as the rect lets it be (up to 80 dp), the date under it, and the next
 * alarm after the date; Unbacked in the accent, Backed on a tonal pill */
static void
draw_clock_digital (const char *style, float x, float y, float w, float h, float alpha)
{
  if (!g_strcmp0 (style, WIDGET_STYLE_VIBEOS) || !style) {
    draw_clock_vibeos (x, y, w, h, alpha);
    return;
  }
  bool pill = !g_strcmp0 (style, WIDGET_STYLE_PILL);
  if (pill) {
    float ph = MIN (h, MAX (dp (64), h * 0.9f));
    plate (x, y + (h - ph) / 2, w, ph, MIN (dp (80), ph / 2), PILL_RGB, 0.96f, alpha);
    x += dp (12);
    w -= dp (24);
  }
  float date_px = CLAMP (h * 0.13f, dp (12), dp (18));
  TextFont *df = font (500, date_px, "opsz=18");
  float date_h = text_line_height (df);
  TextFont *tf = fit (D.time, 300, "opsz=144", dp (DIGITAL_MAX_DP), w, (h - date_h) * 0.95f);
  float cap = text_ascent (tf) * 0.73f;                /* the digits' height, about */
  float top = y + (h - (cap + dp (6) + date_h)) / 2;
  GfxColor accent = pill ? text_c (alpha) : rgba (look (ACCENT_RGB, BIZ_ACCENT_RGB, SPACE_ACCENT_RGB), alpha);
  TextLayout *tl = lay (tf, D.time, 0, 1, TEXT_CENTER);
  if (tl)
    label_draw (tl, x + w / 2, top + cap - text_ascent (tf), accent, !pill);
  /* the date, and the next alarm with its icon */
  g_autofree char *date = g_strdup (D.date);
  float baseline = top + cap + dp (6) + text_ascent (df);
  TextLayout *dl = lay (df, date, 0, 1, TEXT_LEFT);
  float dw = dl ? text_layout_width (dl) : 0, iw = 0, aw = 0;
  TextLayout *al = D.alarm ? lay (df, D.alarm, 0, 1, TEXT_LEFT) : NULL;
  if (al) {
    iw = date_px;
    aw = dp (12) + iw + dp (4) + text_layout_width (al);
  }
  float total = MIN (w, dw + aw), lx = x + (w - total) / 2;
  if (dl)
    label_draw (dl, lx, baseline - text_ascent (df), text_c (alpha), !pill);
  if (al && dw + aw <= w) {
    float ax = lx + dw + dp (12);
    glyph ("alarm-symbolic", iw, ax, baseline - text_ascent (df) + (text_ascent (df) - iw) / 2 + dp (1),
           text_c (alpha));
    label_draw (al, ax + iw + dp (4), baseline - text_ascent (df), text_c (alpha), !pill);
  }
}

/* one hand, pointing up from the centre then turned clockwise: from top to bottom of the dial's viewport */
static void
hand (float cx, float cy, float s, float top, float bottom, float width, float turn, GfxColor c, float dy)
{
  float w = width * s, y0 = cy - (DIAL_CENTRE - top) * s, y1 = cy + (bottom - DIAL_CENTRE) * s;
  gfx_save ();
  gfx_rotate (turn, cx, cy + dy);
  gfx_rect (cx - w / 2, y0 + dy, w, y1 - y0, w / 2, c);
  gfx_restore ();
}

/* DeskClock's analog clock: the white ring, the hour and minute hands with a soft shadow, no seconds, no background */
static void
draw_clock_analog (float x, float y, float w, float h, float alpha)
{
  float side = MIN (w, h), s = side / DIAL_VIEWPORT, cx = x + w / 2, cy = y + h / 2, r = DIAL_OUTER * s;
  GfxColor white = { 1, 1, 1, alpha }, shadow = { 0, 0, 0, 0.28f * alpha };
  gfx_ring (cx - r + dp (0.75f), cy - r + dp (1), 2 * r, 2 * r, r, DIAL_WIDTH * s, shadow);
  gfx_ring (cx - r, cy - r, 2 * r, 2 * r, r, DIAL_WIDTH * s, white);
  float hour = (float) ((D.hour % 12) + D.minute / 60.0) * (float) G_PI / 6;
  float minute = D.minute * (float) G_PI / 30;
  float dy = dp (1.25f);
  hand (cx, cy, s, 376.2f, 648.2f, 16, hour, shadow, dy);
  hand (cx, cy, s, 183.9f, 647.9f, 16, minute, shadow, dy);
  hand (cx, cy, s, 376.2f, 648.2f, 16, hour, white, 0);
  hand (cx, cy, s, 183.9f, 647.9f, 16, minute, white, 0);
}

/* ---- the pictured clocks: Business's, Space's ----------------------------------------------------------------- */

/* clock.json's NAME: n numbers, each within the canvas (or about it) */
static bool
biz_numbers (JsonObject *o, const char *name, float *v, guint n)
{
  JsonArray *a = arr (o, name);
  if (!a || json_array_get_length (a) != n)
    return false;
  for (guint i = 0; i < n; i++) {
    double x = num (a, i);
    if (isnan (x) || x < -1 || x > 2)
      return false;
    v[i] = (float) x;
  }
  return n != 4 || (v[2] > v[0] && v[3] > v[1]);
}

/* widgets/NAME in the user's data dir, then each system one: the first with a clock.json that is whole */
static bool
biz_find (Pictures *pics)
{
  if (pics->looked)
    return pics->found;
  pics->looked = true;
  g_autoptr (GPtrArray) dirs = g_ptr_array_new_with_free_func (g_free);
  g_ptr_array_add (dirs, g_build_filename (g_get_user_data_dir (), "vibeos-launcher", "widgets", pics->name, NULL));
  for (const char *const *d = g_get_system_data_dirs (); d && *d; d++)
    g_ptr_array_add (dirs, g_build_filename (*d, "vibeos-launcher", "widgets", pics->name, NULL));
  for (guint i = 0; i < dirs->len && !pics->found; i++) {
    g_autofree char *file = g_build_filename (dirs->pdata[i], "clock.json", NULL);
    g_autoptr (JsonParser) jp = json_parser_new ();
    if (!json_parser_load_from_file (jp, file, NULL) || !JSON_NODE_HOLDS_OBJECT (json_parser_get_root (jp)))
      continue;
    JsonObject *o = json_node_get_object (json_parser_get_root (jp));
    bool whole = biz_numbers (o, "hour-shadow-offset", pics->off[0], 2) &&
                 biz_numbers (o, "minute-shadow-offset", pics->off[1], 2);
    for (int p = 0; p < BIZ_PARTS && whole; p++)
      whole = biz_numbers (o, BIZ_NAMES[p], pics->box[p], 4);
    if (whole) {
      pics->dir = g_strdup (dirs->pdata[i]);
      pics->found = true;
    }
  }
  if (!pics->found)
    g_message ("widgets: no %s clock pictures (vibeos-launcher/widgets/%s/clock.json)", pics->title, pics->name);
  return pics->found;
}

static void
biz_clear (BizClock *c)
{
  for (int p = 0; p < BIZ_PARTS; p++)
    g_clear_pointer (&c->tex[p], gfx_tex_free);
  c->side = 0;
}

/* the pictures for a clock side px across (in 8 px steps: a clock being resized asks for a few), scaled down from
 * the canvas on the CPU (the renderer samples without mipmaps), at most BIZ_SIZES sizes kept; NULL without them */
static BizClock *
biz_clock (Pictures *pics, float side)
{
  if (!biz_find (pics))
    return NULL;
  int px = MAX (8, ((int) roundf (side) + 4) / 8 * 8);
  BizClock *c = NULL;
  for (int i = 0; i < BIZ_SIZES && !c; i++)
    if (pics->sizes[i].side == px)
      c = &pics->sizes[i];
  if (!c) {
    c = &pics->sizes[0];
    for (int i = 1; i < BIZ_SIZES; i++)
      if (pics->sizes[i].used < c->used)
        c = &pics->sizes[i];
    biz_clear (c);
    c->side = px;
    for (int p = 0; p < BIZ_PARTS; p++) {
      const float *b = pics->box[p];
      int w = MAX (1, (int) roundf ((b[2] - b[0]) * px)), h = MAX (1, (int) roundf ((b[3] - b[1]) * px));
      g_autofree char *name = g_strdup_printf ("clock-%s.png", BIZ_NAMES[p]);
      g_autofree char *file = g_build_filename (pics->dir, name, NULL);
      g_autoptr (GdkPixbuf) pb = gdk_pixbuf_new_from_file_at_scale (file, w, h, FALSE, NULL);
      c->tex[p] = pb ? image_texture (pb) : NULL;
    }
    if (!c->tex[BIZ_DIAL]) {
      g_message ("widgets: the %s clock's dial in %s cannot be read", pics->title, pics->dir);
      biz_clear (c);
      pics->found = false;
      return NULL;
    }
  }
  c->used = g_get_monotonic_time ();
  return c;
}

/* a pictured clock: the dial, the hour and minute hands over their shadows, the cap; no seconds. false: no pictures
 * (DeskClock's dial is drawn instead) */
static bool
draw_clock_pictured (Pictures *pics, float x, float y, float w, float h, float alpha)
{
  float side = MIN (w, h);
  BizClock *c = side >= 8 ? biz_clock (pics, side) : NULL;
  if (!c)
    return false;
  float ox = x + (w - side) / 2, oy = y + (h - side) / 2, cx = ox + side / 2, cy = oy + side / 2;
  float hour = (float) ((D.hour % 12) + D.minute / 60.0) * (float) G_PI / 6;
  float minute = D.minute * (float) G_PI / 30;
  const float turn[BIZ_PARTS] = { 0, hour, hour, minute, minute, 0 };
  for (int p = 0; p < BIZ_PARTS; p++) {
    const float *b = pics->box[p];
    if (!c->tex[p])
      continue;
    gfx_save ();
    /* a hand's shadow: away from the sun whichever way the hand points */
    if (p == BIZ_HOUR_SHADOW || p == BIZ_MINUTE_SHADOW) {
      const float *o = pics->off[p == BIZ_HOUR_SHADOW ? 0 : 1];
      gfx_translate (o[0] * side, o[1] * side);
    }
    if (turn[p] != 0)
      gfx_rotate (turn[p], cx, cy);
    gfx_image (c->tex[p], ox + b[0] * side, oy + b[1] * side, (b[2] - b[0]) * side, (b[3] - b[1]) * side, 0, alpha);
    gfx_restore ();
  }
  return true;
}

/* no forecast on file: the sky unknown, and what to do */
static bool
weather_none (float x, float y, float w, float h, float alpha)
{
  if (D.wx_have)
    return false;
  float px = MIN (dp (28), h * 0.4f);
  TextFont *f = font (400, px, "opsz=36");
  TextFont *small = font (500, MIN (dp (13), h * 0.2f), "opsz=14");
  float block = text_ascent (f) + dp (6) + text_line_height (small);
  float top = y + (h - block) / 2;
  line (f, "–°", x + w / 2, top + text_ascent (f), 0, TEXT_CENTER, text_c (alpha), false);
  line (small, _("Tap to load"), x + dp (4), top + text_ascent (f) + dp (6) + text_ascent (small), w - dp (8),
        TEXT_CENTER, dim_c (alpha), false);
  return true;
}

/* the Space look's small one, as its mock-up: no card, the sky's glyph in steel relief, the temperature large beside
 * it and under it the place, after a pin, when the widget knows it; the text shadowed to stay legible on any
 * wallpaper */
static void
draw_weather_space (float x, float y, float w, float h, float alpha)
{
  if (weather_none (x, y, w, h, alpha))
    return;
  g_autofree char *t = temp (D.wx_temp);
  float isz = roundf (MIN (h * 0.86f, MIN (w * 0.42f, dp (56))));
  TextFont *tf = font (500, MIN (h * 0.5f, dp (40)), "opsz=36");
  TextFont *pf = font (500, CLAMP (h * 0.17f, dp (12), dp (15)), "opsz=14");
  float cap = text_ascent (tf) * 0.73f, ph = text_line_height (pf), gap = dp (6);
  float block = cap + (D.wx_place ? gap + ph : 0), top = y + (h - block) / 2;
  float left = x, tx = left + isz + dp (8), tw = x + w - tx;
  embossed (wx_icon (D.wx_code, D.wx_day), isz, left, y + (h - isz) / 2, alpha);
  line (tf, t, tx, top + cap, tw, TEXT_LEFT, text_c (alpha), true);
  if (!D.wx_place)
    return;
  float pin = roundf (ph * 0.9f), py = top + cap + gap;
  embossed ("mark-location-symbolic", pin, tx - dp (1), py + (ph - pin) / 2, alpha);
  line (pf, D.wx_place, tx + pin + dp (3), py + text_ascent (pf) + (ph - text_line_height (pf)) / 2,
        tw - pin - dp (3), TEXT_LEFT, text_c (alpha), true);
}

/* the small one: the sky's icon and the temperature; wide enough, the place and the day's highest and lowest beside */
static void
draw_weather (float x, float y, float w, float h, float alpha)
{
  if (D.look == WDRAW_LOOK_SPACE) {
    draw_weather_space (x, y, w, h, alpha);
    return;
  }
  card (x, y, w, h, alpha);
  float pad = MIN (dp (12), MIN (w, h) / 6);
  x += pad;
  y += pad;
  w -= 2 * pad;
  h -= 2 * pad;
  if (weather_none (x, y, w, h, alpha))
    return;
  g_autofree char *t = temp (D.wx_temp);
  float isz = MIN (h * 0.8f, MIN (w * 0.4f, dp (40)));
  TextFont *tf = font (400, MIN (h * 0.6f, dp (34)), "opsz=36");
  TextLayout *tl = lay (tf, t, 0, 1, TEXT_LEFT);
  float tw = tl ? text_layout_width (tl) : 0;
  bool wide = w >= isz + dp (8) + tw + dp (72);
  float left = wide ? x : x + (w - (isz + dp (6) + tw)) / 2, mid = y + h / 2;
  glyph (wx_icon (D.wx_code, D.wx_day), isz, left, mid - isz / 2, text_c (alpha));
  float cap = text_ascent (tf) * 0.73f;
  if (tl)
    text_draw (tl, left + isz + dp (6), mid + cap / 2 - text_ascent (tf), text_c (alpha));
  if (!wide)
    return;
  float rx = left + isz + dp (6) + tw + dp (12), rw = x + w - rx;
  TextFont *f = font (500, CLAMP (h * 0.22f, dp (11), dp (14)), "opsz=14");
  g_autofree char *hl = high_low (D.wx_hi, D.wx_lo);
  float lh = text_line_height (f);
  line (f, D.wx_place ? D.wx_place : wx_name (D.wx_code), rx, mid - lh / 2 + text_ascent (f) - lh / 2, rw, TEXT_LEFT,
        text_c (alpha), false);
  line (f, hl, rx, mid + lh / 2 + text_ascent (f) - lh / 2, rw, TEXT_LEFT, dim_c (alpha), false);
}

/* Today: the temperature large, the icon at the top right, the sky, the highest and lowest, the place */
static void
draw_header (float x, float y, float w, float h, float alpha, bool compact)
{
  g_autofree char *t = temp (D.wx_temp), *hl = high_low (D.wx_hi, D.wx_lo);
  float big = compact ? MIN (h * 0.62f, dp (44)) : MIN (MIN (h * 0.42f, w * 0.38f), dp (56));
  TextFont *tf = font (400, big, "opsz=48");
  TextFont *f = font (500, CLAMP (h * (compact ? 0.2f : 0.11f), dp (11), dp (14)), "opsz=14");
  float isz = compact ? MIN (h * 0.5f, dp (36)) : MIN (MIN (h, w) * 0.3f, dp (44));
  glyph (wx_icon (D.wx_code, D.wx_day), isz, x + w - isz, y, text_c (alpha));
  float lh = text_line_height (f), cap = text_ascent (tf) * 0.73f;
  if (compact) {
    /* in a row: the temperature, then the sky and the place over the highest and lowest */
    TextLayout *tl = lay (tf, t, 0, 1, TEXT_LEFT);
    float tw = tl ? text_layout_width (tl) : 0, mid = y + h / 2;
    if (tl)
      text_draw (tl, x, mid + cap / 2 - text_ascent (tf), text_c (alpha));
    float rx = x + tw + dp (12), rw = w - tw - dp (12) - isz - dp (8);
    g_autofree char *where = D.wx_place ? g_strdup_printf ("%s · %s", wx_name (D.wx_code), D.wx_place)
                                        : g_strdup (wx_name (D.wx_code));
    line (f, where, rx, mid - dp (2), rw, TEXT_LEFT, text_c (alpha), false);
    line (f, hl, rx, mid + lh, rw, TEXT_LEFT, dim_c (alpha), false);
    return;
  }
  float base = y + cap;
  line (tf, t, x, base, w - isz, TEXT_LEFT, text_c (alpha), false);
  float yy = y + h;
  /* from the bottom up: the place, the highest and lowest, the sky */
  if (D.wx_place) {
    line (f, D.wx_place, x, yy - text_descent (f), w, TEXT_LEFT, dim_c (alpha), false);
    yy -= lh;
  }
  line (f, hl, x, yy - text_descent (f), w, TEXT_LEFT, text_c (alpha), false);
  yy -= lh;
  if (yy - lh > base)
    line (f, wx_name (D.wx_code), x, yy - text_descent (f), w, TEXT_LEFT, text_c (alpha), false);
}

static void
draw_weather_today (float x, float y, float w, float h, float alpha)
{
  card (x, y, w, h, alpha);
  float pad = MIN (dp (16), MIN (w, h) / 8);
  if (weather_none (x + pad, y + pad, w - 2 * pad, h - 2 * pad, alpha))
    return;
  draw_header (x + pad, y + pad, w - 2 * pad, h - 2 * pad, alpha, h < dp (110));
}

/* a strip of slots across: each its label, its icon and its temperature (or highest over lowest) */
static void
slots (const WxSlot *s, int n, float x, float y, float w, float h, float alpha)
{
  if (n <= 0 || h < dp (30))
    return;
  int cols = MIN (n, MAX (1, (int) (w / dp (52))));
  float cw = w / cols;
  TextFont *f = font (500, CLAMP (h * 0.16f, dp (11), dp (13)), "opsz=14");
  float lh = text_line_height (f), isz = MIN (h - 2 * lh - dp (8), MIN (cw * 0.5f, dp (28)));
  if (isz < dp (12))
    isz = 0;
  float top = y + (h - (lh + dp (4) + isz + dp (4) + lh)) / 2;
  for (int i = 0; i < cols; i++) {
    float cx = x + cw * i + cw / 2;
    line (f, s[i].label, cx - cw / 2, top + text_ascent (f), cw, TEXT_CENTER, dim_c (alpha), false);
    if (isz > 0)
      glyph (wx_icon (s[i].code, s[i].day), isz, cx - isz / 2, top + lh + dp (4), text_c (alpha));
    g_autofree char *t = isnan (s[i].t) ? temp (s[i].hi) : temp (s[i].t);
    line (f, t, cx - cw / 2, top + lh + dp (4) + isz + dp (4) + text_ascent (f), cw, TEXT_CENTER, text_c (alpha),
          false);
  }
}

/* the forecast: the Today header in a row, the next hours under it, and with the room the next days */
static void
draw_weather_forecast (float x, float y, float w, float h, float alpha)
{
  card (x, y, w, h, alpha);
  float pad = MIN (dp (16), MIN (w, h) / 8);
  x += pad;
  y += pad;
  w -= 2 * pad;
  h -= 2 * pad;
  if (weather_none (x, y, w, h, alpha))
    return;
  float head = MIN (dp (56), h * 0.3f);
  draw_header (x, y, w, head, alpha, true);
  float rest = h - head - dp (8);
  bool days = rest >= dp (220) && D.n_days > 0;
  float hours_h = days ? rest / 2 : rest;
  slots (D.hours, D.n_hours, x, y + head + dp (8), w, hours_h, alpha);
  if (days) {
    gfx_rect (x, y + head + dp (8) + hours_h, w, MAX (1, dp (0.5f)), 0,
              D.look == WDRAW_LOOK_VIBEOS ? rgba (DIM_RGB, 0.25f * alpha)
                                          : rgba (look (DIM_RGB, BIZ_RIM_RGB, SPACE_RIM_RGB), 0.5f * alpha));
    slots (D.days, D.n_days, x, y + head + dp (8) + hours_h, w, rest - hours_h, alpha);
  }
}

/* the locale's first day of the week, 0 Sunday … 6 Saturday (glibc's, as GTK's calendar has it) */
static int
first_weekday (void)
{
#ifdef _NL_TIME_FIRST_WEEKDAY
  union { unsigned int word; char *string; } week_origin = { .string = nl_langinfo (_NL_TIME_WEEK_1STDAY) };
  int first = nl_langinfo (_NL_TIME_FIRST_WEEKDAY)[0];
  int week_1stday = week_origin.word == 19971130 ? 0 : week_origin.word == 19971201 ? 1 : 0;
  return ((week_1stday + first - 1) % 7 + 7) % 7;
#else
  return 1;
#endif
}

/* the month: its name with ‹ › to go through the months, the days' initials, and its days in weeks, today in an
 * accent circle */
static void
draw_month (const char *id, float x, float y, float w, float h, float alpha)
{
  card (x, y, w, h, alpha);
  if (!D.today)
    return;
  float pad = MIN (dp (12), MIN (w, h) / 10);
  x += pad;
  y += pad;
  w -= 2 * pad;
  h -= 2 * pad;
  int off = D.months && id ? GPOINTER_TO_INT (g_hash_table_lookup (D.months, id)) : 0;
  g_autoptr (GDateTime) first = g_date_time_add_full (D.today, 0, off, 1 - g_date_time_get_day_of_month (D.today),
                                                      -g_date_time_get_hour (D.today), 0, 0);
  if (!first)
    return;
  g_autofree char *title = vibeos_format_date (first, "yMMMM");
  float head = MIN (dp (36), h / 7);
  TextFont *tf = font (600, MIN (dp (16), head * 0.5f), "opsz=18");
  float arrow = head;
  line (tf, title, x + dp (4), y + head / 2 + text_ascent (tf) * 0.36f, w - 2 * arrow - dp (4), TEXT_LEFT,
        text_c (alpha), false);
  /* ‹ and ›, at the right */
  float as = MIN (dp (20), head * 0.6f);
  bool rtl = rtl_ui ();
  glyph (rtl ? "go-next-symbolic" : "go-previous-symbolic", as, x + w - 2 * arrow + (arrow - as) / 2,
         y + (head - as) / 2, text_c (alpha));
  glyph (rtl ? "go-previous-symbolic" : "go-next-symbolic", as, x + w - arrow + (arrow - as) / 2,
         y + (head - as) / 2, text_c (alpha));

  int fw = first_weekday ();
  int dow = g_date_time_get_day_of_week (first) % 7;                    /* 0 Sunday */
  int lead = ((dow - fw) % 7 + 7) % 7;
  int days = g_date_get_days_in_month (g_date_time_get_month (first), g_date_time_get_year (first));
  int weeks = (lead + days + 6) / 7;
  float cw = w / 7, rows_top = y + head, rh = (h - head) / (weeks + 1);
  /* (as large as a row lets it be, up to 14 dp: a phone's short landscape rows too) */
  TextFont *f = font (500, MIN (MIN (rh * 0.62f, cw * 0.42f), dp (14)), "opsz=14");
  /* the days' initials, from the locale's first day */
  for (int i = 0; i < 7; i++) {
    g_autoptr (GDateTime) d = g_date_time_add_days (first, ((fw + i - dow) % 7 + 7) % 7);
    g_autofree char *name = vibeos_format_date (d, "EEEEE");
    int col = rtl ? 6 - i : i;
    line (f, name, x + col * cw, rows_top + rh / 2 + text_ascent (f) * 0.36f, cw, TEXT_CENTER, dim_c (alpha), false);
  }
  bool this_month = off == 0;
  int today = g_date_time_get_day_of_month (D.today);
  for (int d = 1; d <= days; d++) {
    int cell = lead + d - 1, col = cell % 7, row = cell / 7 + 1;
    if (rtl)
      col = 6 - col;
    float cx = x + col * cw + cw / 2, cy = rows_top + row * rh + rh / 2;
    char num[4];
    g_snprintf (num, sizeof num, "%d", d);
    GfxColor c = text_c (alpha);
    if (this_month && d == today) {
      float r = MIN (MIN (cw, rh) / 2 - dp (1), dp (16));
      gfx_rect (cx - r, cy - r, 2 * r, 2 * r, r, rgba (look (ACCENT_RGB, BIZ_ACCENT_RGB, SPACE_ACCENT_RGB), alpha));
      c = rgba (look (ON_ACCENT_RGB, BIZ_ON_ACCENT_RGB, SPACE_ON_ACCENT_RGB), alpha);
    }
    line (f, num, cx - cw / 2, cy + text_ascent (f) * 0.36f, cw, TEXT_CENTER, c, false);
  }
}

/* the browser's search: a pill with the browser's icon and "Search", every search bar's height (SEARCH_H_DP) and
 * its hint's regular 16 sp */
static void
draw_search (float x, float y, float w, float h, float alpha)
{
  float ph = MIN (h, dp (SEARCH_H_DP));
  y += (h - ph) / 2;
  plate (x, y, w, ph, ph / 2, SEARCH_RGB, 0.96f, alpha);
  Tile *t = tiles_get ("vibeos.Browser.desktop");
  float isz = roundf (ph * 0.5f);
  if (t && t->icon)
    gfx_image (t->icon, x + ph / 2 - isz / 2 + dp (4), y + (ph - isz) / 2, isz, isz, 0, alpha);
  TextFont *f = font (400, MIN (dp (SEARCH_TEXT_SP), ph * 0.36f), "opsz=16");
  line (f, _("Search"), x + ph + dp (4), y + ph / 2 + text_ascent (f) * 0.36f, w - ph - dp (8), TEXT_LEFT,
        dim_c (alpha), false);
  float ss = roundf (ph * 0.46f);
  glyph ("system-search-symbolic", ss, x + w - ph / 2 - ss / 2 - dp (4), y + (ph - ss) / 2, dim_c (alpha));
}

void
wdraw (const char *id, const char *kind, const char *style, float x, float y, float w, float h, float alpha)
{
  if (alpha <= 0 || w < 1 || h < 1)
    return;
  if (!D.time)
    wdraw_tick ();
  if (g_str_has_prefix (kind, "weather") && !D.wx_read)
    weather_read ();
  /* the widget inside its cells, as Launcher3 pads one */
  float pad = MIN (dp (PAD_DP), MIN (w, h) / 8);
  if (strcmp (kind, WIDGET_CLOCK_DIGITAL) || g_strcmp0 (style, WIDGET_STYLE_PLAIN) == 0 ||
      g_strcmp0 (style, WIDGET_STYLE_PILL) == 0) {
    x += pad;
    y += pad;
    w -= 2 * pad;
    h -= 2 * pad;
  }
  if (!strcmp (kind, WIDGET_CLOCK_DIGITAL))
    draw_clock_digital (style, x, y, w, h, alpha);
  else if (!strcmp (kind, WIDGET_CLOCK_ANALOG))
    draw_clock_analog (x, y, w, h, alpha);
  else if (!strcmp (kind, WIDGET_CLOCK_BUSINESS) || !strcmp (kind, WIDGET_CLOCK_SPACE)) {
    if (!draw_clock_pictured (strcmp (kind, WIDGET_CLOCK_SPACE) ? &business_clock : &space_clock, x, y, w, h, alpha))
      draw_clock_analog (x, y, w, h, alpha);
  }
  else if (!strcmp (kind, WIDGET_WEATHER))
    draw_weather (x, y, w, h, alpha);
  else if (!strcmp (kind, WIDGET_WEATHER_TODAY))
    draw_weather_today (x, y, w, h, alpha);
  else if (!strcmp (kind, WIDGET_WEATHER_FORECAST))
    draw_weather_forecast (x, y, w, h, alpha);
  else if (!strcmp (kind, WIDGET_CALENDAR_MONTH))
    draw_month (id, x, y, w, h, alpha);
  else if (!strcmp (kind, WIDGET_BROWSER_SEARCH))
    draw_search (x, y, w, h, alpha);
}

/* the month's arrows: a tap on one goes a month back or on, and stays in the widget */
bool
wdraw_tap (const char *id, const char *kind, float tx, float ty, float x, float y, float w, float h)
{
  if (strcmp (kind, WIDGET_CALENDAR_MONTH) || !id)
    return false;
  float pad = MIN (dp (PAD_DP), MIN (w, h) / 8);
  x += pad;
  y += pad;
  w -= 2 * pad;
  h -= 2 * pad;
  float inner = MIN (dp (12), MIN (w, h) / 10);
  x += inner;
  y += inner;
  w -= 2 * inner;
  h -= 2 * inner;
  float head = MIN (dp (36), h / 7);
  /* the arrows' targets: at least 48 dp across, over the header's right */
  float slop = MAX (0, (dp (48) - head) / 2);
  if (ty < y - slop || ty > y + head + slop || tx < x + w - 2 * head - slop || tx > x + w + slop)
    return false;
  bool back = tx < x + w - head;
  if (rtl_ui ())
    back = !back;
  if (!D.months)
    D.months = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  int off = GPOINTER_TO_INT (g_hash_table_lookup (D.months, id)) + (back ? -1 : 1);
  g_hash_table_insert (D.months, g_strdup (id), GINT_TO_POINTER (off));
  haptic (HAPTIC_TICK);
  wl_schedule (N.wl);
  return true;
}

/* the home shown again (or hidden): the months go back to this one; the weather asked for if it is old */
void
wdraw_shown (bool shown)
{
  if (!shown) {
    if (D.months)
      g_hash_table_remove_all (D.months);
    return;
  }
  wdraw_tick ();
  weather_maybe_fetch ();
}

/* a widget added: the weather asked for at once when it is old */
void
wdraw_added (void)
{
  weather_maybe_fetch ();
}

void
wdraw_clock_set (GDateTime *now)
{
  g_clear_pointer (&D.set_now, g_date_time_unref);
  D.set_now = now ? g_date_time_ref (now) : NULL;
  wdraw_tick ();
}

void
wdraw_texts_changed (void)
{
  if (D.layouts)
    g_hash_table_remove_all (D.layouts);
  D.wx_read = false;
  rtl = -1;
  wdraw_tick ();
}

/* the look: Business or Space while the UI is (vibeos.Theme ui-theme), or else while the icon pack is */
static WdrawLook
look_of (const char *name)
{
  return !g_strcmp0 (name, "business") ? WDRAW_LOOK_BUSINESS : !g_strcmp0 (name, "space") ? WDRAW_LOOK_SPACE
                                                                                        : WDRAW_LOOK_VIBEOS;
}

static void
look_read (void)
{
  g_autofree char *ui = D.theme ? g_settings_get_string (D.theme, "ui-theme") : NULL;
  g_autofree char *pack = D.shell ? g_settings_get_string (D.shell, "icon-pack") : NULL;
  WdrawLook look = look_of (ui);
  if (look == WDRAW_LOOK_VIBEOS)
    look = look_of (pack);
  if (look == D.look)
    return;
  D.look = look;
  wl_schedule (N.wl);
}

static void
look_changed (GSettings *s, const char *key, gpointer data)
{
  look_read ();
}

WdrawLook
wdraw_look (void)
{
  return D.look;
}

const char *
wdraw_look_name (void)
{
  return D.look == WDRAW_LOOK_BUSINESS ? "business" : D.look == WDRAW_LOOK_SPACE ? "space" : NULL;
}

void
wdraw_init (void)
{
  wdraw_tick ();
  g_dbus_proxy_new_for_bus (G_BUS_TYPE_SESSION, G_DBUS_PROXY_FLAGS_DO_NOT_AUTO_START, NULL, "vibeos.Clock.Alarms",
                            "/vibeos/Clock/Alarms", "vibeos.Clock.Alarms", NULL, alarm_proxy, NULL);
  g_autofree char *dir = g_build_filename (g_get_user_cache_dir (), "vibeos-launcher", NULL);
  g_mkdir_with_parents (dir, 0700);
  g_autoptr (GFile) f = g_file_new_for_path (dir);
  D.wx_monitor = g_file_monitor_directory (f, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);
  if (D.wx_monitor)
    g_signal_connect (D.wx_monitor, "changed", G_CALLBACK (weather_changed), NULL);
  GSettingsSchemaSource *source = g_settings_schema_source_get_default ();
  g_autoptr (GSettingsSchema) schema = source ? g_settings_schema_source_lookup (source, "vibeos.Weather", TRUE)
                                              : NULL;
  if (schema && g_settings_schema_has_key (schema, "temperature-unit")) {
    D.wx_settings = g_settings_new_full (schema, NULL, NULL);
    g_signal_connect (D.wx_settings, "changed::temperature-unit", G_CALLBACK (unit_changed), NULL);
  }
  g_autoptr (GSettingsSchema) theme = source ? g_settings_schema_source_lookup (source, "vibeos.Theme", TRUE) : NULL;
  if (theme && g_settings_schema_has_key (theme, "ui-theme")) {
    D.theme = g_settings_new_full (theme, NULL, NULL);
    g_signal_connect (D.theme, "changed::ui-theme", G_CALLBACK (look_changed), NULL);
  }
  D.shell = g_settings_new ("vibeos.Shell");
  g_signal_connect (D.shell, "changed::icon-pack", G_CALLBACK (look_changed), NULL);
  look_read ();
}
