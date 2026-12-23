/* The app drawer: a bottom sheet of all the apps. Its open fraction f follows the finger 1:1 after the slop; a
 * release flings (> 1 logical px/ms) or commits at f = 0.4 opening / 0.6 closing and
 * settles in max(100, 1200/max(2, |v|/2)·max(0.2, rest)) ms, quintic for fast flings, cubic otherwise. Every settle
 * into the open sheet starts with a stretch bump of the whole container; the list inside scrolls and stretches the
 * libspongy's way. A swipe up from the bar while it is open goes home:
 * the sheet shrinks towards 0.9 on 1 - (1 - x)^6 of the swipe over the screen's height, and the release closes it
 * past half of that or on an upward fling, else it grows back in 80 ms. A tile opens on a tap only: a finger that
 * moved past the slop, or that stopped a fling, opens nothing.
 *
 * The search pill (Settings can take it away; the list then starts where it was) searches the apps:
 * a tap gives it the typing and brings the keyboard up (text-input-v3, wl.c), and the list shows the apps whose name
 * has a word starting with each word typed, then the ones whose generic name or keywords
 * do. Enter opens the first; scrolling the list puts the keyboard away; back, or the sheet closing, ends the search.
 *
 * A tablet's sheet floats: narrower than the screen, centred; a tap beside it closes it as back does. It is only as
 * tall as all its apps need (the pill, the rows, below the last row as much room as above the first), up to the
 * screen's below the status bar, and stands on the screen's bottom; the finger, the commit and the fling go by its
 * own way up (a fling is as fast over it as 1 px/ms is over the screen's), and its list scrolls and stretches only
 * when the rows are more than the sheet at its tallest shows. While the search is in use (the pill has the typing, or
 * something is typed) it grows to its tallest in 200 ms, so the pill and what it finds stay above the keyboard,
 * and it goes back down when the search ends. It is the tablet
 * shade's material: the screen behind it blurred as the open shade blurs it, under the shade panel's tint, or opaque
 * where the shade is (extension/shadelook.js measures whether the GPU holds the frame rate under its blur, and keeps
 * the verdict in shade-look.json; none yet, the shade starts with the blur). The look changes only while the sheet is
 * gone, as the shade's does only while it is shut. */
#include <librsvg/rsvg.h>
#include <math.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "apps.h"
#include "image.h"
#include "look.h"
#include "vibeos.h"

#define SLOP_DP              8
#define FLING_PX_MS_DP       1.0
#define FAST_FLING_PX_MS_DP  (10 / 3.0)
#define OPEN_THRESHOLD       0.4f
#define SETTLE_BASE_MS       1200.0
#define SETTLE_MIN_MS        100.0
#define SINGLE_FRAME_MS      16.0
#define PULL_MULTIPLIER      0.02f
#define FLING_VELOCITY_MULTIPLIER 1200.0f
#define MIN_ABSORB           1000
#define INTERP_COEFF         1.7f
#define PROG_CLOSE_MS        200.0        /* back, a launch: ACCELERATE */
#define HOME_MIN_SCALE       0.9f         /* the sheet's scale at the end of the swipe home */
#define HOME_SUCCESS         0.5f         /* past this (decelerate3 of the swipe) the release goes home */
#define HOME_REVERT_MS       80.0
#define SHEET_RESIZE_MS      200.0        /* a tablet's sheet to its tallest for the search, and back */

#define SHEET_RGB            0x082D31     /* at SHEET_ALPHA over the blur */
#define SHEET_ALPHA          0.54f
#define HANDLE_RGB           0xDDE7E9
#define SEARCH_RGB           0x121F21
#define HINT_RGB             0xA2ADAF
#define LABEL_RGB            0xDDE7E9
#define THUMB_RGB            0xB8EBF3      /* also the caret */
#define TAB_SHEET_RGB        0x11353A      /* a tablet's where the shade is opaque (palette.js TabletShade.scrim) */
#define TAB_TINT_RGB         0x162C30      /* ... and where it blurs, the shade panel's tint over the blur */
#define TAB_TINT_ALPHA       0.72256f      /*     (palette.js SHADE_PANEL, its rgb rounded as shade.js's CSS has it) */
#define TAB_BLUR_SIGMA       51.0f         /* px: the open shade's Shell.BlurEffect radius 102, Clutter's σ = r / 2 */
#define TAB_SEARCH_RGB       0x102326
#define CARET_BLINK_MS       500           /* the caret's half period */
#define CARET_DP             2

/* Material "search" (Apache 2.0), 24 × 24 */
static const char SEARCH_SVG[] =
  "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24'><path fill='#fff' d='M15.5 14h-.79l-.28-.27C15.41 "
  "12.59 16 11.11 16 9.5 16 5.91 13.09 3 9.5 3S3 5.91 3 9.5 5.91 16 9.5 16c1.61 0 3.09-.59 4.23-1.57l.27.28v.79l5 "
  "4.99L20.49 19l-4.99-5zm-6 0C7.01 14 5 11.99 5 9.5S7.01 5 9.5 5 14 7.01 14 9.5 11.99 14 9.5 14z'/></svg>";

static struct {
  float       f;                   /* 0 home .. 1 open */
  /* the settle */
  bool        settling;
  double      t0, ms;
  float       from, to;
  SpongyCurve curve;
  /* the state drag */
  bool        down, dragging, decided, opening, overshot, list_touch, catch_anim;
  bool        moved;               /* past the slop: no tap */
  float       down_x, down_y, f_start;
  SpongyVelocity vel;
  /* the swipe up from the bar (home): its progress over the screen's height, and the way back */
  bool        home_down, home_dragging;
  float       home_x0, home_y0, home_p;
  double      revert_t0;           /* 0: none */
  float       revert_from;
  /* the container's own stretch (the bottom edge: over-drag past open and the settle bump) */
  SpongyEdge  bump;
  float       bump_amount;
  /* the list */
  SpongyList  list;
  float       list_top_amount, list_bottom_amount;
  float       list_top, list_h, cols_x0, col_w, icon, row_h, label_y;
  float       sheet_h;             /* open, from its top to the screen's bottom: a phone's below the status bar */
  float       sheet_from, sheet_to;
  double      sheet_t0;            /* 0: not resizing */
  int         cols;
  float       sx, sw;              /* the sheet's left and width: the screen's on a phone */
  bool        outside;             /* the finger came down beside a tablet's sheet */
  /* the search: what is typed into the pill, and the apps it finds (NULL while nothing is typed: every app) */
  bool        focused;             /* the pill takes the typing (the text input is on, the keyboard up) */
  GString    *query;
  GPtrArray  *found;               /* Tile* */
  TextFont   *search_font;
  TextLayout *query_text, *none;   /* the query as typed; "No apps found matching …" */
  bool        caret_on;
  guint       caret_id;
  /* a tablet's look: the shade's, as last read, and the one in use (taken up while the sheet is gone) */
  GFileMonitor *look_monitor;
  bool        look_read, look_blur, blur;
  GfxTex     *backdrop;            /* this frame's screen behind, blurred: a tablet's sheet with the blur */
  bool        backdrop_new;        /* a new blur: the sheet's picture is made again from it */
  GfxTex     *sheet_target;        /* the blur under the tint, at the blur's size: the sheet draws it in one quad */
  /* drawing */
  GfxTex     *search_icon;
  TextLayout *hint;
  GfxTex     *list_target, *box_target;
} D;

static float
status_px (void)
{
  return roundf (dp (N.status_dp));
}

/* the sheet's way from gone (its top the status bar's height below the screen) to open: the screen's height for a
 * phone's */
static float
travel (void)
{
  return D.sheet_h + status_px ();
}

static float
sheet_top (void)
{
  return N.H - D.sheet_h + travel () * (1 - D.f);
}

float
drawer_progress (void)
{
  return D.f;
}

bool
drawer_is_open (void)
{
  return D.f > 0.5f || (D.settling && D.to == 1);
}

bool
drawer_dragging (void)
{
  return D.dragging;
}

float
drawer_icon_size (void)
{
  return D.icon;
}

/* a tablet's drawer for the way it is turned */
static const TabletDrawer *
tab (void)
{
  return N.W >= N.H ? &TAB_DRAWER_LAND : &TAB_DRAWER_PORT;
}

/* a tablet's sheet's width: its own, or the screen's less a margin when that is narrower */
static float
tab_sheet_w (void)
{
  return MIN (dp (tab ()->sheet_w), N.W - 2 * dp (TAB_LIST_SIDE_DP));
}

/* the first row's icons' top below the list's */
static float
first_icon_top (void)
{
  return dp (N.tablet ? tab ()->first_icon_top : LIST_ICON_TOP_DP);
}

/* the label's room: LABEL_DRAWER_MAX_DP in a column of 5, and what this many columns are wider (a tablet's: its
 * cell's width less a margin each side) */
float
drawer_label_width (void)
{
  if (N.tablet)
    return (tab_sheet_w () - 2 * dp (TAB_LIST_SIDE_DP)) / MAX (1, N.drawer_cols) - 2 * dp (TAB_LABEL_SIDE_DP);
  float span = N.W - 2 * dp (WS_SIDE_DP);
  return dp (LABEL_DRAWER_MAX_DP) + span / MAX (1, N.drawer_cols) - span / LABEL_REF_COLS;
}

/* a label's room (labels.h): the width above, or its column's less 3 dp a side for a name that does not fit it, and
 * down to 6 dp above the icon under it; nothing until the list has its columns */
void
drawer_label_room (LabelRoom *r)
{
  *r = (LabelRoom) { 0 };
  if (D.col_w <= 0 || D.icon <= 0)
    return;
  float base = dp (N.tablet ? TAB_LABEL_SP : LABEL_SP);
  r->narrow = drawer_label_width ();
  r->wide = MAX (r->narrow, D.col_w - dp (6));
  r->baseline = D.label_y;
  r->depth = D.row_h - dp (6) - (D.label_y - LABEL_CAP_HEIGHT * base);
}

/* what the list shows: the apps found, or every app */
static GPtrArray *
items (void)
{
  return D.found ? D.found : N.sorted;
}

/* A tablet's list scrolls and stretches only when its rows are more than the sheet shows; a phone's always */
static bool
list_scrolls (void)
{
  return !N.tablet || D.list.max_offset > 0.5f;
}

static void
list_sync (void)
{
  int rows = ((int) items ()->len + D.cols - 1) / D.cols;
  float content = first_icon_top () + rows * D.row_h;
  if (D.list.view_height == 0)
    spongy_list_init (&D.list, D.list_h, content);
  else
    spongy_list_set_size (&D.list, D.list_h, content);
}

/* The open sheet's height: the screen's below the status bar; a tablet's only what every app's row needs (a row's
 * pitch ends the last as the list's top and the first row's icon offset start the first; what the search finds does
 * not shrink it), but its tallest while the search is in use */
static float
sheet_h_wanted (void)
{
  float full = N.H - status_px ();
  if (!N.tablet || (D.query && (D.focused || D.query->len)))
    return full;
  int rows = MAX (1, ((int) (N.sorted ? N.sorted->len : 0) + D.cols - 1) / D.cols);
  return MIN (full, roundf (D.list_top + first_icon_top () + rows * D.row_h));
}

static void
sheet_resized (void)
{
  D.list_h = D.sheet_h - D.list_top;
  list_sync ();
  spongy_edge_set_size (&D.bump, D.sheet_h);
}

/* the search began or ended: the sheet grows or shrinks to its height for that, at once while it is gone */
static void
sheet_retarget (void)
{
  float to = sheet_h_wanted ();
  if (to == D.sheet_to)
    return;
  N.now = MAX (N.now, g_get_monotonic_time () / 1000.0);
  D.sheet_from = D.sheet_h;
  D.sheet_to = to;
  D.sheet_t0 = N.now;
  if (D.f <= 0 && !D.settling) {
    D.sheet_h = to;
    D.sheet_t0 = 0;
    sheet_resized ();
  }
  wl_schedule (N.wl);
}

static void search_filter (void);
static void search_blur (void);
static void search_end (void);

/* ---- a tablet's look: the shade's ------------------------------------------------------------------------------ */

/* the shade's verdict (look.h) */
static bool
read_look (void)
{
  g_autofree char *path = look_path ();
  return look_blurs (path);
}

/* the look in use follows the shade's while the sheet is gone */
static void
take_look (void)
{
  if (D.f <= 0 && !D.down && !D.settling && D.blur != D.look_blur) {
    D.blur = D.look_blur;
    g_message ("drawer: the tablet's sheet %s, as the shade", D.blur ? "blurs" : "is opaque");
  }
}

static void
on_look_changed (GFileMonitor *monitor, GFile *file, GFile *other, GFileMonitorEvent event, gpointer data)
{
  if (event == G_FILE_MONITOR_EVENT_CHANGED || event == G_FILE_MONITOR_EVENT_ATTRIBUTE_CHANGED)
    return;                        /* (a write ends in CHANGES_DONE_HINT, a replace in a create or a move) */
  D.look_blur = read_look ();
  take_look ();
}

static void
look_init (void)
{
  g_autofree char *path = look_path ();
  g_autoptr (GFile) file = g_file_new_for_path (path);
  D.look_monitor = g_file_monitor_file (file, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);
  if (D.look_monitor)
    g_signal_connect (D.look_monitor, "changed", G_CALLBACK (on_look_changed), NULL);
  D.look_read = true;
  D.blur = D.look_blur = read_look ();
  g_message ("drawer: the tablet's sheet %s, as the shade", D.blur ? "blurs" : "is opaque");
}

/* σ in px of the screen behind that this frame's sheet shows blurred, 0 for none (a phone's sheet, a tablet's that
 * is opaque or gone); main.c blurs it and hands it over (drawer_set_backdrop) before drawer_draw */
float
drawer_backdrop_sigma (void)
{
  return N.tablet && D.blur && D.f > 0 ? TAB_BLUR_SIGMA : 0;
}

void
drawer_set_backdrop (GfxTex *blurred, bool changed)
{
  D.backdrop = blurred;
  D.backdrop_new |= changed;
}

void
drawer_layout (void)
{
  if (!D.hint) {
    D.query = g_string_new (NULL);
    D.search_font = text_font_axes ("VibeOS Roboto", 400, dp (SEARCH_TEXT_SP), "opsz=16");
    D.hint = text_layout (D.search_font, _("Search apps"), 0, 1, TEXT_LEFT);
    int px = (int) lroundf (dp (24));
    RsvgHandle *h = rsvg_handle_new_from_data ((const guint8 *) SEARCH_SVG, sizeof SEARCH_SVG - 1, NULL);
    if (h) {
      cairo_surface_t *s = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, px, px);
      cairo_t *cr = cairo_create (s);
      RsvgRectangle vp = { 0, 0, px, px };
      rsvg_handle_render_document (h, cr, &vp, NULL);
      cairo_destroy (cr);
      cairo_surface_flush (s);
      D.search_icon = gfx_tex_from_bgra (px, px, cairo_image_surface_get_data (s), cairo_image_surface_get_stride (s));
      cairo_surface_destroy (s);
      g_object_unref (h);
    }
  }
  if (!N.search)
    search_end ();
  /* without the pill the list starts where the pill was */
  D.cols = MAX (1, N.drawer_cols);
  if (N.tablet && !D.look_read)
    look_init ();
  if (N.tablet) {
    D.sw = roundf (tab_sheet_w ());
    D.sx = roundf ((N.W - D.sw) / 2);
    D.list_top = dp (N.search ? TAB_LIST_TOP_DP : TAB_SEARCH_TOP_DP);
    D.cols_x0 = D.sx + dp (TAB_LIST_SIDE_DP);
  } else {
    D.sx = 0;
    D.sw = N.W;
    D.list_top = dp (N.search ? LIST_TOP_DP : SEARCH_TOP_DP);
    D.cols_x0 = dp (WS_SIDE_DP);
  }
  D.col_w = (D.sw - 2 * (D.cols_x0 - D.sx)) / D.cols;
  /* the icon at its set size while it fits its column (with the press's 1.1); the row grows or shrinks with it */
  D.icon = roundf (MIN (dp (N.drawer_icon_dp), D.col_w / 1.1f));
  D.row_h = dp (N.tablet ? tab ()->row : LIST_ROW_DP) + D.icon - roundf (dp (ICON_DP));
  D.label_y = D.icon + dp ((N.tablet ? TAB_LIST_LABEL_BASELINE_DP : LIST_LABEL_BASELINE_DP) - ICON_DP);
  D.sheet_h = D.sheet_to = sheet_h_wanted ();
  D.sheet_t0 = 0;
  D.list_h = D.sheet_h - D.list_top;
  search_filter ();                /* the apps again (an app installed or removed), or the list's size */
  spongy_edge_init (&D.bump, D.sheet_h);
}

/* ---- the search ----------------------------------------------------------------------------------------------- */

/* the pill's box, the sheet's top at y = 0 */
static void
pill_rect (float r[4])
{
  float side = dp (N.tablet ? tab ()->search_side : SEARCH_SIDE_DP), x = D.sx, w = D.sw;
  /* on a wide screen a phone's pill, in the middle of the sheet, as every search field on a tablet (the owner, 12-19:
   * "can be much smaller input for search") */
  if (N.W > dp (SEARCH_WIDE_SCREEN_DP) && w > dp (SEARCH_FIELD_MAX_DP)) {
    x += (w - dp (SEARCH_FIELD_MAX_DP)) / 2;
    w = dp (SEARCH_FIELD_MAX_DP);
    side = dp (SEARCH_SIDE_DP);
  }
  r[0] = roundf (x + side);
  r[1] = dp (N.tablet ? TAB_SEARCH_TOP_DP : SEARCH_TOP_DP);
  r[2] = roundf (w - 2 * side);
  r[3] = dp (SEARCH_H_DP);
}


static bool
pill_hit (float x, float y)
{
  if (!N.search || D.f < 1 || D.settling)
    return false;
  float r[4];
  pill_rect (r);
  y -= sheet_top ();
  return x >= r[0] && x < r[0] + r[2] && y >= r[1] && y < r[1] + r[3];
}

/* The text input's view of the field: on while the pill has the typing, its text with the cursor at the end, and
 * the pill's box on the screen (the shell keeps that in view over the keyboard) */
static void
ime_sync (void)
{
  float r[4];
  pill_rect (r);
  wl_text_input (N.wl, D.focused, D.query->str, (int) D.query->len, r[0], sheet_top () + r[1], r[2], r[3]);
}

static gboolean
caret_blink (gpointer data)
{
  D.caret_on = !D.caret_on;
  wl_schedule (N.wl);
  return G_SOURCE_CONTINUE;
}

/* the caret shows at once after a change, then blinks */
static void
caret_restart (void)
{
  g_clear_handle_id (&D.caret_id, g_source_remove);
  D.caret_on = D.focused;
  if (D.focused)
    D.caret_id = g_timeout_add (CARET_BLINK_MS, caret_blink, NULL);
}

static bool
name_matches (Tile *t)
{
  return g_str_match_string (D.query->str, app_name (t->info), TRUE);
}

static bool
others_match (Tile *t)
{
  if (!G_IS_DESKTOP_APP_INFO (t->info))
    return false;
  GDesktopAppInfo *d = G_DESKTOP_APP_INFO (t->info);
  const char *generic = g_desktop_app_info_get_generic_name (d);
  if (generic && g_str_match_string (D.query->str, generic, TRUE))
    return true;
  for (const char *const *k = g_desktop_app_info_get_keywords (d); k && *k; k++)
    if (g_str_match_string (D.query->str, *k, TRUE))
      return true;
  return false;
}

/* The apps for the query, A→Z: every word typed starts a word of the name (g_str_match_string folds case and
 * accents), then the ones whose generic name or a keyword it starts ("web" finds the browser) */
static void
search_filter (void)
{
  g_clear_pointer (&D.found, g_ptr_array_unref);
  g_clear_pointer (&D.none, text_layout_free);
  if (D.query->len) {
    D.found = g_ptr_array_new ();
    for (guint i = 0; i < N.sorted->len; i++)
      if (name_matches (N.sorted->pdata[i]))
        g_ptr_array_add (D.found, N.sorted->pdata[i]);
    for (guint i = 0; i < N.sorted->len; i++)
      if (!name_matches (N.sorted->pdata[i]) && others_match (N.sorted->pdata[i]))
        g_ptr_array_add (D.found, N.sorted->pdata[i]);
    if (!D.found->len) {
      /* TRANSLATORS: %s is what was typed into the search; quote it as the language does */
      g_autofree char *s = g_strdup_printf (_("No apps found matching “%s”"), D.query->str);
      D.none = text_layout (D.search_font, s, D.sw - 2 * dp (24), 3, TEXT_CENTER);
    }
  }
  list_sync ();
}

/* the search's font asked for again, in the font picked (main.c font_apply), and its texts laid out in it */
void
drawer_font_changed (void)
{
  if (!D.hint)
    return;
  D.search_font = text_font_axes ("VibeOS Roboto", 400, dp (SEARCH_TEXT_SP), "opsz=16");
  g_clear_pointer (&D.query_text, text_layout_free);
  if (D.query->len)
    D.query_text = text_layout (D.search_font, D.query->str, 0, 1, TEXT_LEFT);
  drawer_language_changed ();
}

void
drawer_language_changed (void)
{
  if (!D.hint)
    return;
  text_layout_free (D.hint);
  D.hint = text_layout (D.search_font, _("Search apps"), 0, 1, TEXT_LEFT);
  search_filter ();
}

static void
query_changed (void)
{
  g_clear_pointer (&D.query_text, text_layout_free);
  if (D.query->len)
    D.query_text = text_layout (D.search_font, D.query->str, 0, 1, TEXT_LEFT);
  search_filter ();
  sheet_retarget ();
  spongy_list_scroll_to (&D.list, 0);
  caret_restart ();
  ime_sync ();
  wl_schedule (N.wl);
}

/* a tap on the pill: it takes the typing and the keyboard comes up (again, after it was put away) */
static void
search_focus (void)
{
  D.focused = true;
  sheet_retarget ();
  caret_restart ();
  ime_sync ();
  wl_text_input_show (N.wl);
  wl_schedule (N.wl);
}

/* the keyboard goes, what was typed stays (the list scrolled, an app opens, the sheet goes) */
static void
search_blur (void)
{
  if (!D.query || !D.focused)
    return;
  D.focused = false;
  sheet_retarget ();
  caret_restart ();
  ime_sync ();
  wl_schedule (N.wl);
}

/* every app again */
static void
search_end (void)
{
  search_blur ();
  if (!D.query || !D.query->len)
    return;
  g_string_truncate (D.query, 0);
  g_clear_pointer (&D.query_text, text_layout_free);
  search_filter ();
  sheet_retarget ();
  spongy_list_scroll_to (&D.list, 0);
  wl_schedule (N.wl);
}

void
drawer_search_text (const char *utf8)
{
  if (!D.focused || !utf8 || !g_utf8_validate (utf8, -1, NULL))
    return;
  for (const char *p = utf8; *p; p = g_utf8_next_char (p)) {
    gunichar c = g_utf8_get_char (p);
    if (!g_unichar_iscntrl (c))
      g_string_append_unichar (D.query, c);
  }
  query_changed ();
}

/* the input method's delete: `before` bytes before the cursor, which is at the end (`after` is past it: nothing) */
void
drawer_search_erase (int before, int after)
{
  if (!D.focused || before <= 0)
    return;
  gsize cut = (gsize) before >= D.query->len ? 0 : D.query->len - before;
  while (cut > 0 && (D.query->str[cut] & 0xC0) == 0x80)
    cut--;                         /* never half a character */
  g_string_truncate (D.query, cut);
  query_changed ();
}

/* Enter: the first app found opens, from where it is in the list */
void
drawer_search_submit (void)
{
  if (!D.focused || !D.found || !D.found->len)
    return;
  float x = roundf (D.cols_x0 + (D.col_w - D.icon) / 2);
  float y = roundf (sheet_top () + D.list_top + first_icon_top () - roundf (D.list.offset));
  search_blur ();
  tile_launch (D.found->pdata[0], x, y, D.icon, true);
}

/* a hardware keyboard's key (or one the on-screen keyboard sends as a key: Backspace, Enter) */
bool
drawer_search_key (guint32 keysym, const char *utf8)
{
  if (!D.focused)
    return false;
  switch (keysym) {
  case XKB_KEY_BackSpace:
    if (D.query->len) {
      const char *prev = g_utf8_find_prev_char (D.query->str, D.query->str + D.query->len);
      g_string_truncate (D.query, prev ? (gsize) (prev - D.query->str) : 0);
      query_changed ();
    }
    return true;
  case XKB_KEY_Return:
  case XKB_KEY_KP_Enter:
    drawer_search_submit ();
    return true;
  case XKB_KEY_Escape:
    search_end ();
    return true;
  default:
    break;
  }
  if (!utf8 || !*utf8 || !g_utf8_validate (utf8, -1, NULL) || g_unichar_iscntrl (g_utf8_get_char (utf8)))
    return false;
  drawer_search_text (utf8);
  return true;
}

/* A TV's keyboard: a character typed with no field taking it opens the drawer, the search taking it and what follows */
bool
drawer_type (const char *utf8)
{
  if (!D.query || !utf8 || !*utf8 || !g_utf8_validate (utf8, -1, NULL) || g_unichar_iscntrl (g_utf8_get_char (utf8)) ||
      g_unichar_isspace (g_utf8_get_char (utf8)))
    return false;
  drawer_open ();
  if (!D.focused)
    search_focus ();
  drawer_search_text (utf8);
  return true;
}

/* back while searching ends the search (the next one closes the sheet) */
bool
drawer_search_back (void)
{
  if (!D.query || D.f <= 0 || (!D.focused && !D.query->len))
    return false;
  search_end ();
  return true;
}

/* ---- the settle ----------------------------------------------------------------------------------------------- */

static void
settle (float to, float v_px_ms)
{
  /* progress of the transition being finished, in its own direction */
  bool open = to == 1;
  if (!open)
    search_blur ();                /* the keyboard goes as the sheet does; the results stay until it is gone */
  float rest = open ? 1 - D.f : D.f;
  /* the speed as it would be over the screen's way: a shorter sheet settles as soon after the finger as a phone's */
  float av = fabsf (v_px_ms), aw = av * (N.H / travel ());
  double ms = MAX (SETTLE_MIN_MS, SETTLE_BASE_MS / MAX (2, aw / 2) * MAX (0.2, rest));
  float start = D.f + (open ? 1 : -1) * av * SINGLE_FRAME_MS / travel ();   /* one frame ahead */
  D.from = CLAMP (start, 0, 1);
  D.to = to;
  D.t0 = N.now;
  D.ms = ms;
  D.curve = aw > dp (FAST_FLING_PX_MS_DP) ? SPONGY_DECELERATE_QUINT : SPONGY_DECELERATE_CUBIC;
  D.settling = true;
  if (open) {
    if (D.overshot) {
      spongy_edge_release (&D.bump, N.now);
    } else {
      /* the container's bump: at least 13 × 1000 px/s into its bottom edge */
      float s = MIN (0, (1 - D.f) * D.sheet_h / (INTERP_COEFF * ms) + v_px_ms);
      int v = MAX (MIN_ABSORB, abs ((int) lroundf (s * FLING_VELOCITY_MULTIPLIER)));
      spongy_edge_absorb (&D.bump, v, N.now);
    }
  }
  D.overshot = false;
  wl_schedule (N.wl);
}

void
drawer_close_now (void)
{
  search_end ();
  D.settling = false;
  D.f = 0;
  D.home_p = 0;
  D.revert_t0 = 0;
  spongy_list_scroll_to (&D.list, 0);
  spongy_edge_finish (&D.bump);
}

/* back with the drawer open, or home from the bar: the programmatic close, 200 ms on ACCELERATE (back comes over
 * D-Bus, between frames) */
void
drawer_back (void)
{
  if (D.f <= 0)
    return;
  search_blur ();
  N.now = MAX (N.now, g_get_monotonic_time () / 1000.0);
  D.revert_t0 = 0;
  D.from = D.f;
  D.to = 0;
  D.t0 = N.now;
  D.ms = PROG_CLOSE_MS;
  D.curve = SPONGY_ACCELERATE;
  D.settling = true;
  D.overshot = false;
  wl_schedule (N.wl);
}

/* a drag took an icon out: the sheet slides away in 150 ms, decelerating (1 - (1 - t)^3) */
void
drawer_close_for_drag (void)
{
  if (D.f <= 0)
    return;
  search_blur ();
  D.down = D.dragging = false;
  D.revert_t0 = 0;
  D.from = D.f;
  D.to = 0;
  D.t0 = N.now;
  D.ms = 150;
  D.curve = SPONGY_DECELERATE_CUBIC;
  D.settling = true;
  D.overshot = false;
  wl_schedule (N.wl);
}

void
drawer_open (void)
{
  if (D.f >= 1 && !D.settling)
    return;
  N.now = MAX (N.now, g_get_monotonic_time () / 1000.0);
  settle (1, 0);
}

bool
drawer_frame (void)
{
  bool more = false;
  if (D.settling) {
    float t = CLAMP ((N.now - D.t0) / D.ms, 0, 1);
    D.f = D.from + (D.to - D.from) * spongy_curve (D.curve, t);
    if (t >= 1) {
      D.settling = false;
      D.f = D.to;
      if (D.f == 0) {
        search_end ();
        spongy_list_scroll_to (&D.list, 0);
        D.home_p = 0;               /* the sheet's scale goes back to 1 once it is gone */
      }
    }
    more = true;
  }
  if (D.revert_t0) {
    float t = CLAMP ((N.now - D.revert_t0) / HOME_REVERT_MS, 0, 1);
    D.home_p = D.revert_from * (1 - t);
    if (t >= 1)
      D.revert_t0 = 0;
    more = true;
  }
  if (D.sheet_t0) {
    float t = CLAMP ((N.now - D.sheet_t0) / SHEET_RESIZE_MS, 0, 1);
    D.sheet_h = roundf (D.sheet_from + (D.sheet_to - D.sheet_from) * spongy_curve (SPONGY_DECELERATE_CUBIC, t));
    if (t >= 1) {
      D.sheet_h = D.sheet_to;
      D.sheet_t0 = 0;
    }
    sheet_resized ();
    if (t >= 1)
      ime_sync ();                 /* the pill where it came to rest, for the keyboard */
    more = true;
  }
  take_look ();
  bool a = false;
  D.bump_amount = spongy_edge_frame (&D.bump, N.now, true, &a);
  more |= a;
  if (D.f > 0)
    more |= spongy_list_frame (&D.list, N.now, &D.list_top_amount, &D.list_bottom_amount);
  return more;
}

/* ---- touch ---------------------------------------------------------------------------------------------------- */

static void
drag_to (float y, double t)
{
  /* past the slop the displacement counts from the slop's edge, 1:1 with the finger, so the sheet does not jump */
  float disp = y - D.down_y;
  if (!D.catch_anim)
    disp += D.opening ? dp (SLOP_DP) : -dp (SLOP_DP);
  float f = D.f_start - disp / travel ();
  if (f > 1) {
    /* over-drag past open: the whole overshoot × 0.02 goes to the bottom edge's stretch on every move */
    spongy_edge_pull (&D.bump, PULL_MULTIPLIER * (f - 1), t);
    D.overshot = true;
    f = 1;
  }
  D.f = MAX (0, f);
  wl_schedule (N.wl);
}

void
drawer_drag_begin (float y_down, float y, double t)
{
  D.down = D.dragging = D.decided = true;
  D.list_touch = false;
  D.opening = true;
  D.catch_anim = D.settling;
  D.settling = false;
  D.f_start = D.f;
  D.down_y = y_down;
  D.overshot = false;
  spongy_velocity_clear (&D.vel);
  spongy_velocity_add (&D.vel, t, 0, y);
  drag_to (y, t);
}

bool
drawer_touch_down (float x, float y, double t)
{
  if (D.f == 0 && !D.settling)
    return false;
  D.down = true;
  D.down_x = x;
  D.down_y = y;
  D.dragging = D.decided = D.moved = D.outside = false;
  D.overshot = false;
  D.opening = false;
  spongy_velocity_clear (&D.vel);
  spongy_velocity_add (&D.vel, t, x, y);
  if (D.settling) {
    /* caught mid-settle: the drag goes on from here, no slop */
    D.settling = false;
    D.catch_anim = true;
    D.dragging = D.decided = true;
    D.f_start = D.f;
    return true;
  }
  D.catch_anim = false;
  D.f_start = D.f;
  /* beside a tablet's sheet, or above a short one */
  D.outside = x < D.sx || x >= D.sx + D.sw || (N.tablet && y < sheet_top ());
  D.list_touch = !D.outside && y >= sheet_top () + D.list_top;
  if (D.list_touch && list_scrolls ())
    spongy_list_down (&D.list, y, t);
  return true;
}

void
drawer_touch_move (float x, float y, double t)
{
  if (!D.down)
    return;
  spongy_velocity_add (&D.vel, t, x, y);
  if (D.dragging) {
    drag_to (y, t);
    return;
  }
  float dx = x - D.down_x, dy = y - D.down_y;
  if (hypotf (dx, dy) > dp (SLOP_DP))
    D.moved = true;
  /* sideways past the slop first: not the list's (a back swipe from the edge) */
  if (D.list_touch && !D.decided && !D.list.dragging && fabsf (dx) > dp (SLOP_DP) && fabsf (dx) > fabsf (dy)) {
    spongy_list_cancel (&D.list, t);
    D.list_touch = false;
    D.decided = true;
    wl_schedule (N.wl);
    return;
  }
  if (!D.decided) {
    /* down: closing, when the list is at its top or the finger is on the handle/search */
    bool at_top = !D.list_touch || D.list.offset <= 0;
    if (dy > dp (SLOP_DP) && at_top && fabsf (dy) > fabsf (x - D.down_x)) {
      D.decided = D.dragging = true;
      search_blur ();
      if (D.list_touch)
        spongy_list_cancel (&D.list, t);
      D.list_touch = false;
      drag_to (y, t);
      return;
    }
  }
  /* (a list that does not scroll draws nothing new for the finger: no frame) */
  if (D.list_touch && list_scrolls ()) {
    if (spongy_list_move (&D.list, y, t)) {
      D.decided = true;
      search_blur ();              /* a scroll puts the keyboard away */
    }
    wl_schedule (N.wl);
  }
}

/* the drawer tile under a point, and its icon box */
static Tile *
tile_at (float x, float y, float *ix, float *iy)
{
  float top = sheet_top () + D.list_top;
  if (y < top)
    return NULL;
  float ly = y - top + roundf (D.list.offset) - first_icon_top ();
  int row = (int) floorf (ly / D.row_h), col = (int) floorf ((x - D.cols_x0) / D.col_w);
  if (ly < -dp (8) || col < 0 || col >= D.cols)
    return NULL;
  row = MAX (row, 0);
  float in_row = ly - row * D.row_h;
  guint i = row * D.cols + col;
  if (i >= items ()->len)
    return NULL;
  /* the icon and its label, its second line too */
  Tile *t = items ()->pdata[i];
  float bottom = t->dlabel.layout ? t->dlabel.top + text_layout_height (t->dlabel.layout) : 0;
  if (in_row > MAX (D.label_y + dp (8), bottom))
    return NULL;
  *ix = roundf (D.cols_x0 + col * D.col_w + (D.col_w - D.icon) / 2);
  *iy = roundf (top + first_icon_top () + row * D.row_h - roundf (D.list.offset));
  return t;
}

Tile *
drawer_tile_at (float x, float y, float *ix, float *iy)
{
  if (D.f < 1 || D.settling || D.dragging)
    return NULL;
  return tile_at (x, y, ix, iy);
}

/* the wheel over the list, as a drag of it would scroll it: to where it goes, no fling */
void
drawer_scroll (float dy)
{
  if (D.f < 1 || D.settling || D.dragging || !list_scrolls ())
    return;
  search_blur ();
  spongy_list_scroll_to (&D.list, CLAMP (D.list.offset + dy, 0, D.list.max_offset));
  wl_schedule (N.wl);
}

Tile *
drawer_hold_tile (float x, float y, float *ix, float *iy)
{
  if (!D.down || !D.list_touch || D.decided || D.dragging || D.list.dragging || D.settling || D.f < 1)
    return NULL;
  return tile_at (x, y, ix, iy);
}

void
drawer_touch_up (float x, float y, double t)
{
  if (!D.down)
    return;
  D.down = false;
  if (D.dragging) {
    D.dragging = false;
    float vx, vy;
    spongy_velocity_get (&D.vel, t, &vx, &vy);
    float v = vy / 1000;                       /* px/ms, + down */
    bool fling = fabsf (v) > dp (FLING_PX_MS_DP) * (travel () / N.H);   /* (the screen's way's 1 px/ms, scaled) */
    /* opening commits past 0.4, closing past 0.6 of its own way: the same line, f = 0.4 */
    float to = fling ? (v < 0 ? 1 : 0) : (D.f > OPEN_THRESHOLD ? 1 : 0);
    settle (to, v);
    return;
  }
  if (D.list_touch) {
    bool tap = !D.list.dragging && !D.decided && !D.moved;
    spongy_list_up (&D.list, t);
    float ix, iy;
    Tile *tile = tap ? tile_at (D.down_x, D.down_y, &ix, &iy) : NULL;
    if (tile) {
      search_blur ();
      tile_launch (tile, ix, iy, D.icon, true);
    }
  } else if (!D.moved && !D.decided && D.outside) {
    drawer_back ();                /* a tap beside a tablet's sheet */
    return;
  } else if (!D.moved && !D.decided && pill_hit (D.down_x, D.down_y)) {
    search_focus ();
  }
  wl_schedule (N.wl);
}

/* ---- home from the bar ---------------------------------------------------------------------------------------- */

static float
decelerate3 (float t)
{
  return 1 - powf (1 - t, 6);
}

bool
drawer_home_down (float x, float y, double t)
{
  if (!drawer_is_open () || D.down)
    return false;
  D.home_down = true;
  D.home_dragging = false;
  D.home_x0 = x;
  D.home_y0 = y;
  D.revert_t0 = 0;
  spongy_velocity_clear (&D.vel);
  spongy_velocity_add (&D.vel, t, x, y);
  return true;
}

void
drawer_home_move (float x, float y, double t)
{
  if (!D.home_down)
    return;
  spongy_velocity_add (&D.vel, t, x, y);
  float up = D.home_y0 - y;
  if (!D.home_dragging) {
    /* a swipe up only: further up than the slop, and than it went across */
    if (up < MAX (dp (SLOP_DP), fabsf (x - D.home_x0)))
      return;
    D.home_dragging = true;
    D.home_y0 -= dp (SLOP_DP);        /* from the slop's edge on */
    up = D.home_y0 - y;
  }
  D.home_p = CLAMP (up / N.H, 0, 1);
  wl_schedule (N.wl);
}

bool
drawer_home_up (float x, float y, double t)
{
  if (!D.home_down)
    return false;
  D.home_down = false;
  if (!D.home_dragging)
    return false;
  D.home_dragging = false;
  float vx, vy;
  spongy_velocity_get (&D.vel, t, &vx, &vy);
  float v = vy / 1000;                       /* px/ms, + down */
  bool home = decelerate3 (D.home_p) >= HOME_SUCCESS || (v < 0 && fabsf (v) > dp (FLING_PX_MS_DP));
  if (home) {
    drawer_back ();
  } else {
    D.revert_from = D.home_p;
    D.revert_t0 = N.now;
  }
  wl_schedule (N.wl);
  return home;
}

void
drawer_home_cancel (double t)
{
  if (!D.home_down)
    return;
  D.home_down = D.home_dragging = false;
  D.revert_from = D.home_p;
  D.revert_t0 = N.now;
  wl_schedule (N.wl);
}

void
drawer_touch_cancel (double t)
{
  if (D.list_touch)
    spongy_list_cancel (&D.list, t);
  if (D.dragging)
    settle (D.f > OPEN_THRESHOLD ? 1 : 0, 0);
  D.down = D.dragging = false;
}

/* ---- drawing -------------------------------------------------------------------------------------------------- */

static void
tinted (GfxTex *tex, float x, float y, float w, float h, GfxColor c)
{
  GfxInst *q = gfx_push (tex, GFX_PIPE_QUAD);
  float a = q->a;
  q->x = x; q->y = y; q->w = w; q->h = h;
  q->u1 = q->v1 = 1;
  q->r = c.r * c.a * a; q->g = c.g * c.a * a; q->b = c.b * c.a * a; q->a = c.a * a;
  q->mode = GFX_MODE_TEX;
}

/* the list's rows from `top` (screen y of the list window's top) */
static void
draw_list (float top, float view_h)
{
  float off = roundf (D.list.offset), row_h = D.row_h, first_icon = first_icon_top ();
  GPtrArray *list = items ();
  int first = MAX (0, (int) floorf ((off - first_icon - row_h) / row_h)) * D.cols;   /* a label reaches the next row */
  int last = MIN ((int) list->len, ((int) ceilf ((off + view_h) / row_h) + 1) * D.cols);
  for (int i = first; i < last; i++) {
    Tile *t = list->pdata[i];
    float x = roundf (D.cols_x0 + (i % D.cols) * D.col_w + (D.col_w - D.icon) / 2);
    float y = roundf (top + first_icon + (i / D.cols) * row_h - off);
    if (t == N.hover) {
      float w = MAX (D.icon, t->dlabel.room);
      tile_hover_draw (x + D.icon / 2 - w / 2, y, w, D.label_y + dp (6));
    }
    if (t != drag_drawer_tile ())   /* held or dragged out: the drag view is it */
      tile_draw_icon (t, x, y, D.icon, 1);
    text_draw (t->dlabel.layout, x + D.icon / 2 - t->dlabel.room / 2, y + t->dlabel.top, GFX_RGBA (LABEL_RGB, 1));
  }
  if (D.none)
    text_draw (D.none, D.sx + dp (24), roundf (top + first_icon + dp (16) - off), GFX_RGBA (HINT_RGB, 1));
}

/* the pill: the hint, or what is typed (its end in view: the caret is there), and the caret while it has the typing */
static void
draw_search (void)
{
  float r[4];
  pill_rect (r);
  float sx = r[0], sy = r[1], sw = r[2], sh = r[3];
  gfx_rect (sx, sy, sw, sh, sh / 2, GFX_RGBA (N.tablet ? TAB_SEARCH_RGB : SEARCH_RGB, 1));
  float isz = dp (24);
  if (D.search_icon)
    tinted (D.search_icon, sx + dp (12), roundf (sy + (sh - isz) / 2), isz, isz, GFX_RGBA (HINT_RGB, 1));
  float tx = roundf (sx + dp (12 + 24 + 8) - dp (0.3)), lh = text_line_height (D.search_font);
  float ty = roundf (sy + (sh - lh) / 2), room = sx + sw - dp (20) - tx;
  float tw = D.query_text ? text_layout_width (D.query_text) : 0;
  float shift = MAX (0, tw + dp (CARET_DP) - room);
  if (D.query_text) {
    gfx_save ();
    gfx_clip (tx, sy, tx + room, sy + sh);
    text_draw (D.query_text, tx - shift, ty, GFX_RGBA (LABEL_RGB, 1));
    gfx_restore ();
  } else {
    text_draw (D.hint, tx, ty, GFX_RGBA (HINT_RGB, 1));
  }
  if (D.focused && D.caret_on)
    gfx_rect (roundf (tx + tw - shift), ty, MAX (1, roundf (dp (CARET_DP))), roundf (lh), 0, GFX_RGBA (THUMB_RGB, 1));
}

/* the handle, search pill and list, with the container at y = 0 */
static void
draw_box (bool list_stretched)
{
  float hw = dp (HANDLE_W_DP), hh = dp (HANDLE_H_DP);
  gfx_rect (roundf ((N.W - hw) / 2), dp (HANDLE_TOP_DP), hw, hh, hh / 2, GFX_RGBA (HANDLE_RGB, 1));
  if (N.search)
    draw_search ();

  float lt = D.list_top;
  if (list_stretched && D.list_target) {
    float p[8] = { 0, D.list_top_amount + D.list_bottom_amount, N.W, D.list_h };
    gfx_effect_params (p);
    GfxInst *q = gfx_push (D.list_target, GFX_PIPE_STRETCH);
    q->x = 0; q->y = lt; q->w = N.W; q->h = D.list_h;
    q->u1 = q->v1 = 1;
    q->r = q->g = q->b = q->a;
    q->mode = GFX_MODE_TEX;
  } else {
    gfx_save ();
    gfx_clip (D.sx, lt, D.sx + D.sw, lt + D.list_h);
    draw_list (lt, D.list_h);
    gfx_restore ();
  }

  /* the fast scroller's thumb */
  if (D.list.max_offset > 0) {
    float th = dp (FASTSCROLL_H_DP), tw = roundf (dp (FASTSCROLL_W_DP));
    float t0 = lt + dp (FASTSCROLL_TOP_DP), t1 = lt + D.list_h - dp (FASTSCROLL_TOP_DP) - th;
    float y = t0 + (t1 - t0) * CLAMP (D.list.offset / D.list.max_offset, 0, 1);
    gfx_rect (D.sx + D.sw - tw - dp (FASTSCROLL_END_DP), roundf (y), tw, th, tw / 2, GFX_RGBA (THUMB_RGB, 1));
  }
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

/* Offscreen passes, before the screen's: a tablet's sheet picture from a new blur, the list and the container when
 * they are stretched */
void drawer_prepare (void);
void
drawer_prepare (void)
{
  if (D.f <= 0)
    return;
  if (D.backdrop && (D.backdrop_new || !D.sheet_target)) {
    int w = D.backdrop->w, h = D.backdrop->h;
    gfx_pass_begin (target (&D.sheet_target, w, h), (GfxColor) { 0, 0, 0, 1 });
    gfx_image_opaque (D.backdrop, 0, 0, w, h);
    gfx_rect (0, 0, w, h, 0, GFX_RGBA (TAB_TINT_RGB, TAB_TINT_ALPHA));
    gfx_pass_end ();
    D.backdrop_new = false;
  }
  bool list_stretched = D.list_top_amount + D.list_bottom_amount != 0;
  if (list_stretched) {
    gfx_pass_begin (target (&D.list_target, N.W, (int) ceilf (D.list_h)), (GfxColor) { 0, 0, 0, 0 });
    draw_list (0, D.list_h);
    gfx_pass_end ();
  }
  if (D.bump_amount != 0) {
    int h = (int) ceilf (D.sheet_h);
    gfx_pass_begin (target (&D.box_target, N.W, h), (GfxColor) { 0, 0, 0, 0 });
    draw_box (list_stretched);
    gfx_pass_end ();
  }
}

/* a tablet's sheet, at this frame's scale about the screen's centre */
static float
sheet_scale (void)
{
  return 1 - (1 - HOME_MIN_SCALE) * decelerate3 (D.home_p);
}

/* What the sheet will cover whole this frame, in screen px: a tablet's (opaque, or the opaque screen's blur under its
 * tint) from below its top corners to the screen's bottom, a pixel in from its antialiased edge and on whole pixels.
 * The screen pass takes it as its hole (gfx_occlude), so the wallpaper, the home and the scrim are not drawn under it;
 * drawer_draw takes it away before the sheet. A phone's sheet is see-through: none. */
bool
drawer_cover (float r[4])
{
  if (!N.tablet || D.f <= 0)
    return false;
  float top = roundf (sheet_top ()) + dp (SHEET_RADIUS_DP), k = sheet_scale ();
  float cx = N.W / 2.0f, cy = N.H / 2.0f;
  float x0 = cx + (D.sx - cx) * k, x1 = cx + (D.sx + D.sw - cx) * k;
  float y0 = cy + (top - cy) * k, y1 = cy + (N.H - cy) * k;
  r[0] = ceilf (MAX (x0, 0)) + 1;
  r[1] = ceilf (MAX (y0, 0)) + 1;
  r[2] = floorf (MIN (x1, N.W)) - 1;
  r[3] = MIN (y1, N.H) >= N.H ? N.H : floorf (y1) - 1;
  return r[2] > r[0] && r[3] > r[1];
}

/* the scrim, the sheet and its contents (the screen pass) */
void
drawer_draw (void)
{
  if (D.f <= 0)
    return;
  float scrim = CLAMP ((D.f - 0.1f) / 0.4f, 0, 1) * 0.40f;
  if (scrim > 0)
    gfx_rect (0, 0, N.W, N.H, 0, (GfxColor) { 0x40 / 255.f, 0x40 / 255.f, 0x40 / 255.f, scrim });
  float top = roundf (sheet_top ());
  if (top >= N.H)
    return;
  float r = dp (SHEET_RADIUS_DP);
  float scale = sheet_scale ();
  gfx_occlude (0, 0, 0, 0);        /* (drawer_cover's: what comes from here on is drawn whole) */
  gfx_save ();
  if (scale != 1)
    gfx_scale (scale, scale, N.W / 2.0f, N.H / 2.0f);   /* the apps view and its header, about their centre */
  if (N.tablet && D.backdrop) {
    /* the blurred screen as it is behind the sheet: its rect on the screen, through this frame's scale */
    float h = N.H - top + r, cx = N.W / 2.0f, cy = N.H / 2.0f;
    float x0 = cx + (D.sx - cx) * scale, x1 = cx + (D.sx + D.sw - cx) * scale;
    float y0 = cy + (top - cy) * scale, y1 = cy + (top + h - cy) * scale;
    gfx_image_uv (D.sheet_target, D.sx, top, D.sw, h, x0 / N.W, y0 / N.H, x1 / N.W, y1 / N.H, r, 1);
  } else if (N.tablet)
    gfx_rect (D.sx, top, D.sw, N.H - top + r, r, GFX_RGBA (TAB_SHEET_RGB, 1));
  else
    gfx_rect (0, top, N.W, N.H - top + r, r, GFX_RGBA (SHEET_RGB, SHEET_ALPHA));
  gfx_save ();
  gfx_translate (0, top);
  if (D.bump_amount != 0 && D.box_target) {
    float p[8] = { 0, D.bump_amount, N.W, D.box_target->h };
    gfx_effect_params (p);
    GfxInst *q = gfx_push (D.box_target, GFX_PIPE_STRETCH);
    q->w = N.W; q->h = D.box_target->h;
    q->u1 = q->v1 = 1;
    q->r = q->g = q->b = q->a;
    q->mode = GFX_MODE_TEX;
  } else {
    draw_box (D.list_top_amount + D.list_bottom_amount != 0);
  }
  gfx_restore ();
  gfx_restore ();
}
