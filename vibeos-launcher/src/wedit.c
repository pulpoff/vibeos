/* Putting widgets on the home screen and changing them, as Android 17's launcher does on the Galaxy Tab S5e
 * (spec/widgets/observe-a17-widgets.md; the lengths are logical px, dp ()):
 *
 *   the picker   the home's menu's Widgets: a bottom sheet (500 ms FastOutSlowIn in and out, a swipe down on its top
 *                closes it past 56 dp in 267 ms) titled Widgets, listing the apps that have widgets A→Z. A phone's is
 *                one pane, each app a row that opens to its widgets' previews; a tablet's two, the apps on the left
 *                and the one picked's previews on the right. A preview is the widget itself, live, at the size it
 *                would take on this home, scaled down, its name and its cells ("2 × 2") under it. A tap on a preview
 *                shows "+ Add" on it, which puts it on the first room from the page on show (a new page after the
 *                last when there is none), the frame round it; a long press drags it out (the sheet goes in 100 ms).
 *   the drag     a widget long-pressed lifts, its menu over it; moved past START_DP the menu goes, the workspace
 *                zooms out as for an icon (drag.c's spring, scrim and drop bar: Remove, or Cancel for one from the
 *                picker) and the widget follows the finger at the workspace's scale. Where its top left would fall
 *                (the nearest cell, the span kept on the grid) a rounded outline shows when it may go there: over no
 *                other widget, and the icons there able to move to the page's free cells, which they do after
 *                REORDER_MS held still (150 ms). A neighbouring page under the finger scrolls in after 500 ms; an
 *                empty page waits after the last. The drop flies it in (100 to 500 ms, by the distance), the icons
 *                under it moving to the free cells nearest them, and its frame shows once the workspace is back; on
 *                Remove it shrinks into the X in 285 ms and goes, "Item removed" with Undo showing for 4 s.
 *   the frame    after a long press let go without moving, a drop or an add: a rounded outline FRAME_OUTSET_DP out
 *                from the widget, a handle in the middle of each side it may be resized across (48 dp to touch).
 *                The side dragged follows the finger, only its handle showing, between the least and most cells the
 *                widget may take; the widget takes or gives back a cell once the side is 0.66 of one past (the icons
 *                in the way moving aside), and let go the frame snaps to the cells in 150 ms. A touch anywhere else
 *                closes it at once (and goes on to what it touched).
 *   the menu     over the frame (popup.c): Remove, and Settings for a widget with styles, which shows the chooser.
 *   the chooser  "Choose your style" (DeskClock's configure page): the styles' previews stacked on a card, a tap
 *                picking one. It shows for a new widget with styles before it is on the home for good: closing it
 *                without a pick takes the widget off again, as Launcher3 does when a configure page is backed out of.
 *   the snackbar a widget's Remove, and an icon's (its menu's, or a drop on Remove: popup.c home_remove_icon), shows
 *                one for 4 s with Undo, which puts it back where it was. An icon's names the app and says it is still
 *                in the apps list (beside Undo on two lines, above it on more), so that nobody takes Remove for an
 *                uninstall.
 *
 * Left out: the picker's search and featured list (a handful of widgets), the drag view's springs on a cancel (it
 * flies back as an icon does), widgets from other apps (the widgets are the launcher's own, widgets.c). */
#include <math.h>
#include <string.h>

#include "apps.h"
#include "vibeos.h"
#include "business.h"
#include "space.h"
#include "widgets.h"

#define START_DP          16
#define SPRING_MS         150.0
#define EXIT_DELAY_MS     500.0
#define BAR_FADE_MS       175.0
#define BAR_MIN_PATH_DP   30
#define HOVER_ALPHA       0.65f
#define HOVER_SCALE       0.75f
#define REORDER_MS        650.0
#define MOVE_MS           150.0
#define PAGE_ALARM_MS     500.0
#define PAGE_SCROLL_MS    750.0
#define NEIGHBOUR_DROP_MS 300.0
#define REMOVE_MS         285.0
#define REMOVE_SCALE      0.1f
#define REMOVE_ALPHA      0.3f
#define OUTLINE_FADE_MS   150.0
/* each colour VibeOS's (_VIBEOS), or the Business or the Space look's (vibeos.h) while that is the UI */
#define ACCENT_RGB_VIBEOS  0xB8EBF3      /* drag.c's: the bar's ink, the drop preview */
#define ACCENT_RGB         WDRAW_LOOK_PICK (ACCENT_RGB_VIBEOS, BIZ_ACCENT_RGB, SPACE_ACCENT_RGB)
#define ON_ACCENT_RGB_VIBEOS 0x001F23
#define ON_ACCENT_RGB      WDRAW_LOOK_PICK (ON_ACCENT_RGB_VIBEOS, BIZ_ON_ACCENT_RGB, SPACE_ON_ACCENT_RGB)
#define HANDLE_RGB_VIBEOS  0xE3F8FB
#define HANDLE_RGB         WDRAW_LOOK_PICK (HANDLE_RGB_VIBEOS, BIZ_CREST_RGB, SPACE_ACCENT_RGB)

#define FRAME_OUTSET_DP   15            /* from the cells: 23 dp from a widget inside its 8 dp padding */
#define FRAME_STROKE_DP   2
#define FRAME_RADIUS_DP   28
#define HANDLE_DP         16
#define HANDLE_STROKE_DP  2
#define HANDLE_TOUCH_DP   48
#define SNAP_MS           150.0

#define SHEET_RGB_VIBEOS   0x131B1C
#define SHEET_RGB          WDRAW_LOOK_PICK (SHEET_RGB_VIBEOS, BIZ_SHEET_RGB, SPACE_SHEET_RGB)
#define SHEET_RADIUS_DP   28
#define SHEET_MS          500.0
#define SHEET_CLOSE_MS    267.0
#define SHEET_DRAG_CLOSE_MS 100.0
#define SHEET_DISMISS_DP  56
#define SHEET_SCRIM       0.32f
#define HANDLE_W_DP       32
#define HANDLE_H_DP       4
#define HANDLE_TOP_DP     16
#define TITLE_SP          24
#define CONTENT_TOP_DP    84
#define SIDE_DP           16
#define ROW_H_DP          72
#define TAB_ROW_H_DP      64
#define APP_ICON_DP       40
#define BOX_RGB_VIBEOS     0x1B2526
#define BOX_RGB            WDRAW_LOOK_PICK (BOX_RGB_VIBEOS, BIZ_CARD_RGB, SPACE_CARD_RGB)
#define BOX_RADIUS_DP     16
#define PREVIEW_MAX_DP    170
#define TEXT_RGB_VIBEOS    0xDDE7E9
#define TEXT_RGB           WDRAW_LOOK_PICK (TEXT_RGB_VIBEOS, BIZ_TEXT_RGB, SPACE_TEXT_RGB)
#define DIM_RGB_VIBEOS     0xA2ADAF
#define DIM_RGB            WDRAW_LOOK_PICK (DIM_RGB_VIBEOS, BIZ_DIM_RGB, SPACE_DIM_RGB)
#define PICKED_RGB_VIBEOS  0x24393C      /* a tablet's app picked */
#define PICKED_RGB         WDRAW_LOOK_PICK (PICKED_RGB_VIBEOS, BIZ_PICKED_RGB, SPACE_PICKED_RGB)
#define ADD_H_DP          40

#define CHOOSER_MS        200.0
#define CHOOSER_SCRIM     0.6f
#define CHOOSER_W_DP      360
#define CHOOSER_PREVIEW_DP 120

#define SNACK_SHOW_MS     180.0
#define SNACK_TIMEOUT_MS  4000.0
#define SNACK_H_DP        48
#define SNACK_RGB_VIBEOS   0x2B3A3C
#define SNACK_RGB          WDRAW_LOOK_PICK (SNACK_RGB_VIBEOS, BIZ_PICKED_RGB, SPACE_PICKED_RGB)
#define SNACK_ABOVE_DP    16
#define SNACK_LINES       4
#define SNACK_BUTTON_DP   36

#define MAX_CELLS         (GRID_MAX * GRID_MAX)
#define MAX_APPS          8
#define MAX_KINDS         8

typedef enum { PHASE_NONE, PHASE_HOLD, PHASE_DRAG, PHASE_DONE } Phase;
typedef enum { LAND_NONE, LAND_CELL, LAND_HOME, LAND_REMOVE } Land;

/* an icon moving aside for a widget: its offset from its cell, from → to over MOVE_MS */
typedef struct {
  float  fx, fy, tx, ty;
  double t0;
} Shift;

typedef struct {
  Tile *tile;
  const WidgetInfo *kinds[MAX_KINDS];
  int   n;
} PickApp;

typedef enum { ITEM_ROW, ITEM_PREVIEW } ItemType;

typedef struct {
  ItemType type;
  int      app, kind;
  float    x, y, w, h;        /* content coordinates: y from the list's top, before the scroll */
  bool     scrolls;
} Item;

#define MAX_ITEMS (MAX_APPS * (MAX_KINDS + 1))

static struct {
  /* icons moving aside on one page */
  int    shift_page;
  Shift  shifts[MAX_CELLS];

  /* the frame */
  char  *frame_id;
  int    handle;                 /* the one held: 0 left, 1 top, 2 right, 3 bottom; -1 none */
  float  grab_x, grab_y;
  int    c0, r0, w0, h0;         /* the span when it was grabbed */
  int    col, row, w, h;         /* the span now */
  float  live[4];                /* the frame's edges x0 y0 x1 y1 under the finger (the strip's) */
  double snap_t0;
  float  snap_from[4];

  /* the drag */
  Phase  phase;
  char  *drag_id;                /* the widget moved; NULL for a new one from the picker (until it is dropped) */
  bool   from_picker;
  char  *kind, *style;
  int    sw, sh;                 /* its span */
  float  nat_w, nat_h;           /* its size on the home, px */
  float  gx, gy;                 /* where the finger holds it, 0..1 across and down */
  float  k0;                     /* the view's scale when it was lifted */
  float  x, y, path, snap_path;
  double t_hold;
  bool   sprung;
  float  sp_from, sp_to;
  double sp_t0, exit_at;
  float  bar_from, bar_to;
  double bar_t0;
  bool   hover;
  int    tp, tc, tr;             /* the target: page, column, row */
  bool   tok;
  double t_target;
  double reorder_at;
  bool   reordered;
  int    page_to;
  double page_at;
  Land   land;
  bool   flying;
  double fly_t0, fly_ms;
  float  fly_from[4], fly_a;     /* the view's rect on the screen when it began, its alpha */
  char  *landed_id;              /* its frame shows once the workspace is back */
  bool   configure;              /* … and before that the chooser, for a new one with styles */

  /* the picker */
  bool   pick_open;
  float  pick_from, pick_to;     /* how far open: 0 … 1 */
  double pick_t0, pick_ms;
  SpongyCurve pick_curve;
  PickApp apps[MAX_APPS];
  int    n_apps, pick_app, pick_add;    /* the app opened (phone) or picked (tablet); the preview showing Add */
  SpongyList list;
  float  list_top_amount, list_bottom_amount;
  bool   pick_down, pick_sheet_drag, pick_scrolled;
  float  pick_dy, down_x, down_y;
  int    down_item;
  bool   down_add;

  /* the chooser */
  bool   ch_open, ch_closing, ch_new;
  double ch_t0;
  char  *ch_id;
  int    ch_down;

  /* the snackbar */
  bool   snack;
  double snack_t0, snack_hide_t0;
  char  *snack_text;             /* what it says ("Item removed", or the app's name and where it still is) */
  ModelWidget removed;           /* the widget it can bring back (strings owned) */
  char  *icon_id;                /* or the icon: its app's id (owned), where it was, whether Remove took the app off */
  ModelPos icon_pos;             /* the home screen (the last copy) and whether it left its page empty */
  bool   icon_hidden, icon_page_dropped;
  bool   snack_down, snack_expired;
  guint  snack_timer;

  TextFont *title_font, *name_font, *small_font, *button_font;
} E = { .shift_page = -1, .handle = -1, .pick_add = -1, .down_item = -1, .ch_down = -1 };

static float
progress (double t0, double ms)
{
  return ms <= 0 ? 1 : CLAMP ((N.now - t0) / ms, 0, 1);
}

static ModelWidget *
find (const char *id)
{
  return id ? model_widget_find (N.model, id) : NULL;
}

static void
fonts (void)
{
  if (E.title_font)
    return;
  E.title_font = text_font_axes ("VibeOS Roboto", 400, dp (TITLE_SP), "opsz=24");
  E.name_font = text_font_axes ("VibeOS Roboto", 500, dp (14), "opsz=14");
  E.small_font = text_font_axes ("VibeOS Roboto", 400, dp (14), "opsz=14");
  E.button_font = text_font_axes ("VibeOS Roboto", 600, dp (14), "opsz=14");
}

void
wedit_texts_changed (void)
{
  E.title_font = E.name_font = E.small_font = E.button_font = NULL;
}

/* a text laid out for one frame */
static void
say (TextFont *f, const char *text, float x, float baseline, float max_w, TextAlign align, GfxColor c)
{
  TextLayout *l = text_layout (f, text, max_w, 1, align);
  text_draw (l, x, baseline - text_ascent (f), c);
  text_layout_free (l);
}

static float
say_width (TextFont *f, const char *text)
{
  TextLayout *l = text_layout (f, text, 0, 1, TEXT_LEFT);
  float w = text_layout_width (l);
  text_layout_free (l);
  return w;
}

/* ---- spans ------------------------------------------------------------------------------------------------------- */

static void
spans (const WidgetInfo *info, int span[2], int least[2], int most[2])
{
  float cw, ch;
  home_cell_size (&cw, &ch);
  widget_spans (info, N.model->cols, N.model->rows, cw / N.dp, ch / N.dp, span, least, most);
}

static void
nat_size (int sw, int sh, float *w, float *h)
{
  float cw, ch;
  home_cell_size (&cw, &ch);
  *w = sw * cw;
  *h = sh * ch;
}

/* ---- icons moving aside ------------------------------------------------------------------------------------------- */

static void
shift_now (const Shift *s, float *dx, float *dy)
{
  float e = s->t0 ? spongy_curve (SPONGY_ACCELERATE_DECELERATE, progress (s->t0, MOVE_MS)) : 1;
  *dx = s->fx + (s->tx - s->fx) * e;
  *dy = s->fy + (s->ty - s->fy) * e;
}

void
wedit_offset (int page, int index, float *dx, float *dy)
{
  *dx = *dy = 0;
  if (page != E.shift_page || index < 0 || index >= MAX_CELLS)
    return;
  shift_now (&E.shifts[index], dx, dy);
}

static void
shifts_clear (void)
{
  memset (E.shifts, 0, sizeof E.shifts);
  E.shift_page = -1;
}

/* the page's icons shown where to[] puts them (to[i] i: at home), moving there from where they show */
static void
shift_to (int page, const int *to)
{
  if (E.shift_page != page) {
    shifts_clear ();
    E.shift_page = page;
  }
  int n = MIN (model_per_page (N.model), MAX_CELLS);
  for (int i = 0; i < n; i++) {
    float tx = 0, ty = 0, ox, oy, nx, ny;
    if (to && to[i] >= 0 && to[i] != i) {
      home_icon_pos (page, to[i], &nx, &ny);
      home_icon_pos (page, i, &ox, &oy);
      tx = nx - ox;
      ty = ny - oy;
    }
    Shift *s = &E.shifts[i];
    if (fabsf (tx - s->tx) < 0.5f && fabsf (ty - s->ty) < 0.5f)
      continue;
    float cx, cy;
    shift_now (s, &cx, &cy);
    *s = (Shift) { cx, cy, tx, ty, N.now };
  }
}

/* the icons back home, from where they show */
static void
shift_back (void)
{
  if (E.shift_page >= 0)
    shift_to (E.shift_page, NULL);
}

/* the model changed as to[] had it (the icon of cell i is in to[i] now): each goes on from where it shows */
static void
shift_commit (int page, const int *to)
{
  int n = MIN (model_per_page (N.model), MAX_CELLS);
  float sx[MAX_CELLS], sy[MAX_CELLS];
  for (int i = 0; i < n; i++) {
    float dx = 0, dy = 0;
    if (page == E.shift_page)
      shift_now (&E.shifts[i], &dx, &dy);
    home_icon_pos (page, i, &sx[i], &sy[i]);
    sx[i] += dx;
    sy[i] += dy;
  }
  shifts_clear ();
  E.shift_page = page;
  for (int i = 0; i < n; i++) {
    int k = to[i] >= 0 ? to[i] : i;
    float px, py;
    home_icon_pos (page, k, &px, &py);
    if (fabsf (sx[i] - px) >= 0.5f || fabsf (sy[i] - py) >= 0.5f)
      E.shifts[k] = (Shift) { sx[i] - px, sy[i] - py, 0, 0, N.now };
  }
}

static bool
shifts_moving (void)
{
  if (E.shift_page < 0)
    return false;
  for (int i = 0; i < MAX_CELLS; i++)
    if (E.shifts[i].t0 && N.now - E.shifts[i].t0 < MOVE_MS)
      return true;
  return false;
}

/* ---- the frame --------------------------------------------------------------------------------------------------- */

static void
frame_close (void)
{
  if (!E.frame_id)
    return;
  if (E.handle >= 0)
    shift_back ();
  g_clear_pointer (&E.frame_id, g_free);
  E.handle = -1;
  wl_schedule (N.wl);
}

static void
frame_open (const char *id)
{
  ModelWidget *w = find (id);
  if (!w || N.external)
    return;
  g_free (E.frame_id);
  E.frame_id = g_strdup (id);
  E.handle = -1;
  E.snap_t0 = 0;
  E.col = w->col;
  E.row = w->row;
  E.w = w->w;
  E.h = w->h;
  wl_schedule (N.wl);
}

void
wedit_span (const ModelWidget *w, int *col, int *row, int *ww, int *hh)
{
  if (!E.frame_id || E.handle < 0 || g_strcmp0 (w->id, E.frame_id))
    return;
  *col = E.col;
  *row = E.row;
  *ww = E.w;
  *hh = E.h;
}


/* the frame round a span: x0 y0 x1 y1 in the strip, kept on the page's screen with its handles */
static void
frame_rect (int page, int col, int row, int w, int h, float f[4])
{
  float r[4];
  home_span_box (page, col, row, w, h, r);
  float o = dp (FRAME_OUTSET_DP), keep = dp (HANDLE_DP) / 2 + dp (2), left = home_page_left (page);
  f[0] = MAX (r[0] - o, left + keep);
  f[1] = MAX (r[1] - o, dp (N.status_dp) + keep);
  f[2] = MIN (r[0] + r[2] + o, left + N.W - keep);
  f[3] = MIN (r[1] + r[3] + o, home_dock_top () - keep);
}

/* the handles the widget has: a side it may be resized across */
static bool
handle_on (const ModelWidget *w, int k)
{
  const WidgetInfo *info = widget_info (w->kind);
  if (!info)
    return false;
  int span[2], least[2], most[2];
  spans (info, span, least, most);
  return k % 2 == 0 ? least[0] < most[0] : least[1] < most[1];
}

/* the frame as it shows now: under the finger, snapping to its cells, or at them */
static void
frame_now (const ModelWidget *w, float f[4])
{
  if (E.handle >= 0) {
    memcpy (f, E.live, sizeof E.live);
    return;
  }
  frame_rect (w->page, w->col, w->row, w->w, w->h, f);
  if (E.snap_t0) {
    float e = spongy_curve (SPONGY_DECELERATE, progress (E.snap_t0, SNAP_MS));
    for (int i = 0; i < 4; i++)
      f[i] = E.snap_from[i] + (f[i] - E.snap_from[i]) * e;
  }
}

static void
handle_centre (const float f[4], int k, float *x, float *y)
{
  *x = k == 0 ? f[0] : k == 2 ? f[2] : (f[0] + f[2]) / 2;
  *y = k == 1 ? f[1] : k == 3 ? f[3] : (f[1] + f[3]) / 2;
}

static void
draw_frame (int page)
{
  ModelWidget *w = find (E.frame_id);
  if (!w || w->page != page || E.phase != PHASE_NONE)
    return;
  float f[4];
  frame_now (w, f);
  GfxColor accent = GFX_RGBA (ACCENT_RGB, 1);
  gfx_ring (f[0], f[1], f[2] - f[0], f[3] - f[1], dp (FRAME_RADIUS_DP), dp (FRAME_STROKE_DP), accent);
  float d = dp (HANDLE_DP);
  for (int k = 0; k < 4; k++) {
    if (!handle_on (w, k) || (E.handle >= 0 && E.handle != k))
      continue;
    float x, y;
    handle_centre (f, k, &x, &y);
    gfx_rect (x - d / 2, y - d / 2, d, d, d / 2, GFX_RGBA (HANDLE_RGB, 1));
    gfx_ring (x - d / 2, y - d / 2, d, d, d / 2, dp (HANDLE_STROKE_DP), accent);
  }
}

/* the handle under a finger on the screen, or -1 */
static int
handle_at (float x, float y)
{
  ModelWidget *w = find (E.frame_id);
  if (!w || E.phase != PHASE_NONE)
    return -1;
  float f[4], sx, sy, best = dp (HANDLE_TOUCH_DP) / 2;
  int found = -1;
  frame_now (w, f);
  for (int k = 0; k < 4; k++) {
    if (!handle_on (w, k))
      continue;
    float hx, hy;
    handle_centre (f, k, &hx, &hy);
    home_to_screen (hx, hy, &sx, &sy);
    float d = MAX (fabsf (sx - x), fabsf (sy - y));
    if (d <= best) {
      best = d;
      found = k;
    }
  }
  return found;
}

/* a span the widget may take: on the grid, over no other widget, the icons under it able to move aside */
static bool
room_for (const ModelWidget *except, int page, int col, int row, int w, int h, int *to)
{
  return model_widget_fits (N.model, page, col, row, w, h, except) &&
         model_widget_displace (N.model, page, col, row, w, h, except, to);
}

static void
resize_move (float x, float y)
{
  ModelWidget *w = find (E.frame_id);
  const WidgetInfo *info = w ? widget_info (w->kind) : NULL;
  if (!info)
    return;
  float sx, sy, gx, gy;
  home_from_screen (x, y, &sx, &sy);
  home_from_screen (E.grab_x, E.grab_y, &gx, &gy);
  float d = E.handle % 2 == 0 ? sx - gx : sy - gy, cw, ch;
  home_cell_size (&cw, &ch);
  float cell = E.handle % 2 == 0 ? cw : ch;
  int span[2], least[2], most[2];
  spans (info, span, least, most);
  /* the side the finger moves: out (+) or in (-), in cells; the far side stays */
  float out = E.handle < 2 ? -d : d;
  int along = E.handle % 2, now = along ? E.h0 : E.w0, start = along ? E.r0 : E.c0, n = along ? N.model->rows
                                                                                                 : N.model->cols;
  int room = E.handle < 2 ? start + now : n - start;          /* the most it can have on the grid */
  int lo = least[along], hi = MIN (most[along], room);
  int cells = CLAMP (now + widget_resize_step (out, cell), lo, MAX (lo, hi));
  /* the side follows the finger, between the least and the most */
  float fo = CLAMP (out, (lo - now) * cell, (MAX (lo, hi) - now) * cell);
  float f[4];
  frame_rect (w->page, E.c0, E.r0, E.w0, E.h0, f);
  f[E.handle] += E.handle < 2 ? -fo : fo;          /* f is x0 y0 x1 y1: the handles' own order */
  memcpy (E.live, f, sizeof f);
  int col = E.c0, row = E.r0, ww = E.w0, hh = E.h0;
  if (along) {
    hh = cells;
    if (E.handle == 1)
      row = E.r0 + E.h0 - cells;
  } else {
    ww = cells;
    if (E.handle == 0)
      col = E.c0 + E.w0 - cells;
  }
  if (col != E.col || row != E.row || ww != E.w || hh != E.h) {
    int to[MAX_CELLS];
    if (room_for (w, w->page, col, row, ww, hh, to)) {
      E.col = col;
      E.row = row;
      E.w = ww;
      E.h = hh;
      shift_to (w->page, to);
      haptic (HAPTIC_TICK);
    }
  }
  wl_schedule (N.wl);
}

static void
resize_end (void)
{
  ModelWidget *w = find (E.frame_id);
  int handle = E.handle;
  E.handle = -1;
  if (!w || handle < 0)
    return;
  memcpy (E.snap_from, E.live, sizeof E.live);
  E.snap_t0 = N.now;
  if (E.col != w->col || E.row != w->row || E.w != w->w || E.h != w->h) {
    int to[MAX_CELLS];
    if (room_for (w, w->page, E.col, E.row, E.w, E.h, to)) {
      model_widget_move (N.model, w, w->page, E.col, E.row, E.w, E.h);
      model_save (N.model);
      shift_commit (w->page, to);
      home_model_changed ();
    } else {
      shift_back ();
    }
  }
  wl_schedule (N.wl);
}

/* ---- the drag's spring ------------------------------------------------------------------------------------------- */

float
wedit_spring (void)
{
  if (!E.sprung)
    return 0;
  if (!E.sp_t0)
    return E.sp_to;
  return E.sp_from + (E.sp_to - E.sp_from) * drag_zoom_out (progress (E.sp_t0, SPRING_MS));
}

float
wedit_scrim (void)
{
  if (!E.sprung)
    return 0;
  if (!E.sp_t0)
    return E.sp_to;
  return E.sp_from + (E.sp_to - E.sp_from) * progress (E.sp_t0, SPRING_MS);
}

static void
spring_to (float to)
{
  E.sp_from = wedit_spring ();
  E.sp_to = to;
  E.sp_t0 = N.now;
  E.sprung = true;
}

static float
bar_alpha (void)
{
  if (!E.bar_t0)
    return E.bar_to;
  return E.bar_from + (E.bar_to - E.bar_from) * spongy_curve (SPONGY_ACCELERATE, progress (E.bar_t0, BAR_FADE_MS));
}

static void
bar_to (float to)
{
  if (E.bar_to == to)
    return;
  E.bar_from = bar_alpha ();
  E.bar_to = to;
  E.bar_t0 = N.now;
}

/* ---- the drag ---------------------------------------------------------------------------------------------------- */

bool
wedit_holding (void)
{
  return E.phase == PHASE_HOLD || E.phase == PHASE_DRAG;
}

bool
wedit_busy (void)
{
  return E.phase == PHASE_DONE;
}

bool
wedit_hides (const ModelWidget *w)
{
  if (!E.drag_id || g_strcmp0 (w->id, E.drag_id))
    return false;
  return E.phase == PHASE_DRAG || (E.phase == PHASE_DONE && E.flying);
}

/* the view's scale: the workspace's, grown into from the preview's for one from the picker; smaller over Remove */
static float
view_scale (void)
{
  float s = home_spring_scale ();
  float e = spongy_curve (SPONGY_DECELERATE, progress (E.t_hold, SPRING_MS));
  float k = E.k0 + (s - E.k0) * e;
  return E.hover && E.phase == PHASE_DRAG ? k * HOVER_SCALE : k;
}

static void
view_rect (float r[4])
{
  float k = view_scale ();
  r[2] = E.nat_w * k;
  r[3] = E.nat_h * k;
  r[0] = E.x - E.gx * r[2];
  r[1] = E.y - E.gy * r[3];
}

static void
lift (const char *id, const char *kind, const char *style, int sw, int sh, const float r[4], float x, float y,
      float k0)
{
  g_free (E.drag_id);
  g_free (E.kind);
  g_free (E.style);
  E.drag_id = g_strdup (id);
  E.from_picker = !id;
  E.kind = g_strdup (kind);
  E.style = g_strdup (style);
  E.sw = sw;
  E.sh = sh;
  nat_size (sw, sh, &E.nat_w, &E.nat_h);
  E.k0 = k0;
  E.gx = r[2] > 0 ? CLAMP ((x - r[0]) / r[2], 0, 1) : 0.5f;
  E.gy = r[3] > 0 ? CLAMP ((y - r[1]) / r[3], 0, 1) : 0.5f;
  E.x = x;
  E.y = y;
  E.path = E.snap_path = 0;
  E.t_hold = N.now;
  E.sprung = false;
  E.sp_from = E.sp_to = 0;
  E.sp_t0 = E.exit_at = 0;
  E.bar_from = E.bar_to = 0;
  E.bar_t0 = 0;
  E.hover = false;
  E.tok = false;
  E.tp = -1;
  E.reorder_at = E.page_at = 0;
  E.reordered = false;
  E.land = LAND_NONE;
  E.flying = false;
  shifts_clear ();
}

void
wedit_hold (ModelWidget *w, const float r[4], float x, float y)
{
  if (N.external)
    return;
  frame_close ();
  lift (w->id, w->kind, w->style, w->w, w->h, r, x, y, 1);
  E.phase = PHASE_HOLD;
  const WidgetInfo *info = widget_info (w->kind);
  float f[4], x0, y0, x1, y1;
  frame_rect (w->page, w->col, w->row, w->w, w->h, f);
  home_to_screen (f[0], f[1], &x0, &y0);
  home_to_screen (f[2], f[3], &x1, &y1);
  popup_open_widget (w->id, widget_n_styles (info) > 1, (x0 + x1) / 2, y0, y1);
  wl_schedule (N.wl);
}

static void
start (void)
{
  E.phase = PHASE_DRAG;
  E.t_hold = N.now;
  E.k0 = view_scale ();
  popup_close ();
  spring_to (1);
  bar_to (1);
  home_set_extra_page (true);
}

/* the page under the finger: the one on show, or a neighbour peeking in at a side; -1 off the pages */
static int
page_under (float fx, float fy)
{
  int p = home_page_at (fx);
  if (p < 0 || p >= home_n_pages ())
    return -1;
  float r[4];
  home_card (p, r);
  return fx >= r[0] && fx <= r[0] + r[2] && fy >= r[1] && fy <= r[1] + r[3] ? p : -1;
}

/* where the view's top left falls, as a span on the page under the finger */
static void
retarget (void)
{
  float v[4], fx, fy, tx, ty;
  view_rect (v);
  E.hover = E.path >= dp (BAR_MIN_PATH_DP) && drag_bar_hit (E.x, E.y, E.from_picker);
  home_from_screen (E.x, E.y, &fx, &fy);
  int p = E.hover || home_in_dock (E.x, E.y) ? -1 : page_under (fx, fy);
  /* the view's top left, at the workspace's scale: in the strip, half a cell's rounding */
  home_from_screen (v[0], v[1], &tx, &ty);
  int col = 0, row = 0;
  bool ok = false;
  int to[MAX_CELLS];
  if (p >= 0) {
    float r[4], cw, ch;
    home_span_box (p, 0, 0, 1, 1, r);
    home_cell_size (&cw, &ch);
    col = CLAMP ((int) lroundf ((tx - r[0]) / cw), 0, MAX (0, N.model->cols - E.sw));
    row = CLAMP ((int) lroundf ((ty - r[1]) / ch), 0, MAX (0, N.model->rows - E.sh));
    ok = room_for (find (E.drag_id), p, col, row, E.sw, E.sh, to);
  }
  if (p != E.tp || col != E.tc || row != E.tr || ok != E.tok) {
    E.tp = p;
    E.tc = col;
    E.tr = row;
    E.tok = ok;
    E.t_target = N.now;
    E.reordered = false;
    shift_back ();
    /* icons under it: they move aside after REORDER_MS held there */
    bool icons = false;
    for (int i = 0; ok && i < MIN (model_per_page (N.model), MAX_CELLS); i++)
      icons |= to[i] != i;
    E.reorder_at = icons ? N.now + REORDER_MS : 0;
    /* a neighbour under the finger scrolls in */
    E.page_to = p;
    E.page_at = p >= 0 && p != home_page () ? N.now + PAGE_ALARM_MS : 0;
  }
}

static void
reorder_now (void)
{
  int to[MAX_CELLS];
  if (E.tok && E.tp >= 0 && room_for (find (E.drag_id), E.tp, E.tc, E.tr, E.sw, E.sh, to)) {
    shift_to (E.tp, to);
    E.reordered = true;
  }
}

void
wedit_move (float x, float y)
{
  if (!wedit_holding ())
    return;
  E.path += hypotf (x - E.x, y - E.y);
  E.x = x;
  E.y = y;
  if (E.phase == PHASE_HOLD && E.path > dp (START_DP))
    start ();
  if (E.phase == PHASE_DRAG)
    retarget ();
  wl_schedule (N.wl);
}

static void
fly (Land land)
{
  float v[4];
  view_rect (v);
  memcpy (E.fly_from, v, sizeof v);
  E.fly_a = E.hover ? HOVER_ALPHA : 1;
  E.land = land;
  E.flying = true;
  E.fly_t0 = N.now;
  float d = 0;
  if (land != LAND_REMOVE) {
    float r[4];
    int page = land == LAND_CELL ? E.tp : -1;
    ModelWidget *w = find (E.drag_id);
    if (land == LAND_HOME && w)
      page = w->page;
    if (page >= 0 && home_span_box (page, land == LAND_CELL ? E.tc : w->col, land == LAND_CELL ? E.tr : w->row,
                                    E.sw, E.sh, r)) {
      float sx, sy;
      home_to_screen (r[0], r[1], &sx, &sy);
      d = hypotf (sx - v[0], sy - v[1]);
    }
  }
  E.fly_ms = land == LAND_REMOVE ? REMOVE_MS
                                 : MAX (100, 500 * spongy_curve (SPONGY_DECELERATE_CUBIC, MIN (d / dp (800), 1)));
}

/* where the flight ends, this frame (the workspace may be coming back under it): a rect on the screen */
static void
fly_dest (float r[4], float *alpha)
{
  *alpha = 1;
  if (E.land == LAND_REMOVE) {
    float gx, gy;
    drag_bar_glyph (E.from_picker, &gx, &gy);
    r[2] = E.fly_from[2] * REMOVE_SCALE;
    r[3] = E.fly_from[3] * REMOVE_SCALE;
    r[0] = gx - r[2] / 2;
    r[1] = gy - r[3] / 2;
    *alpha = REMOVE_ALPHA;
    return;
  }
  ModelWidget *w = find (E.landed_id ? E.landed_id : E.drag_id);
  float b[4];
  if (!w || !home_span_box (w->page, w->col, w->row, w->w, w->h, b)) {
    memcpy (r, E.fly_from, 4 * sizeof (float));
    *alpha = 0;
    return;
  }
  float x1, y1;
  home_to_screen (b[0], b[1], &r[0], &r[1]);
  home_to_screen (b[0] + b[2], b[1] + b[3], &x1, &y1);
  r[2] = x1 - r[0];
  r[3] = y1 - r[1];
}

/* the drop: Remove (Cancel), the target, or back where it was */
static void
drop (void)
{
  E.page_at = E.reorder_at = 0;
  if (E.hover) {
    fly (LAND_REMOVE);
    return;
  }
  bar_to (0);
  E.exit_at = N.now + EXIT_DELAY_MS;
  int to[MAX_CELLS];
  ModelWidget *w = find (E.drag_id);
  if (E.tok && E.tp >= 0 && room_for (w, E.tp, E.tc, E.tr, E.sw, E.sh, to)) {
    fly (LAND_CELL);
    if (w) {
      model_widget_move (N.model, w, E.tp, E.tc, E.tr, E.sw, E.sh);
    } else {
      w = model_widget_add (N.model, E.kind, E.style, E.tp, E.tc, E.tr, E.sw, E.sh);
      g_free (E.drag_id);
      E.drag_id = g_strdup (w->id);
      E.configure = widget_n_styles (widget_info (E.kind)) > 1;
      wdraw_added ();
    }
    model_save (N.model);
    shift_commit (E.tp, to);
    g_free (E.landed_id);
    E.landed_id = g_strdup (w->id);
    home_model_changed ();
    if (E.tp != home_page ())
      home_snap (E.tp, NEIGHBOUR_DROP_MS);
    return;
  }
  shift_back ();
  fly (LAND_HOME);
}

void
wedit_up (float x, float y)
{
  if (E.phase == PHASE_HOLD) {
    /* let go where it was: its frame, the menu staying */
    E.phase = PHASE_NONE;
    frame_open (E.drag_id);
    g_clear_pointer (&E.drag_id, g_free);
    wl_schedule (N.wl);
    return;
  }
  if (E.phase != PHASE_DRAG)
    return;
  E.x = x;
  E.y = y;
  retarget ();
  drop ();
  E.phase = PHASE_DONE;
  wl_schedule (N.wl);
}

static void chooser_open (const char *id, bool fresh);
static void snack_show (const ModelWidget *w);

static void
finish (void)
{
  bool sprung = E.sprung;
  E.phase = PHASE_NONE;
  E.sprung = false;
  E.flying = false;
  E.bar_from = E.bar_to = 0;
  E.bar_t0 = 0;
  g_clear_pointer (&E.drag_id, g_free);
  if (sprung)
    home_tidy_pages ();
  if (E.landed_id) {
    if (E.configure)
      chooser_open (E.landed_id, true);
    else
      frame_open (E.landed_id);
  }
  g_clear_pointer (&E.landed_id, g_free);
  E.configure = false;
  wl_schedule (N.wl);
}

void
wedit_cancel (bool now)
{
  if (E.phase == PHASE_NONE)
    return;
  if (E.phase == PHASE_HOLD) {
    popup_close ();
    E.phase = PHASE_NONE;
    g_clear_pointer (&E.drag_id, g_free);
    return;
  }
  if (now) {
    shift_back ();
    finish ();
    return;
  }
  if (E.phase == PHASE_DRAG) {
    E.hover = false;
    E.tok = false;
    drop ();
    E.phase = PHASE_DONE;
  }
}

/* the flight is over: Remove takes the widget off ("Item removed", Undo) and the workspace comes back at once */
static void
landed (void)
{
  E.flying = false;
  if (E.land == LAND_REMOVE) {
    ModelWidget *w = find (E.drag_id);
    if (w) {
      snack_show (w);
      model_widget_remove (N.model, w);
      model_save (N.model);
      home_model_changed ();
    }
    E.exit_at = N.now;
  }
}

static void
draw_view (void)
{
  float r[4], a;
  if (E.phase == PHASE_DRAG) {
    view_rect (r);
    a = E.hover ? HOVER_ALPHA : 1;
  } else if (E.phase == PHASE_DONE && E.flying) {
    float d[4], da, t = progress (E.fly_t0, E.fly_ms);
    float e = E.land == LAND_REMOVE ? 1 - powf (1 - t, 4) : spongy_curve (SPONGY_DECELERATE_CUBIC, t);
    fly_dest (d, &da);
    for (int i = 0; i < 4; i++)
      r[i] = E.fly_from[i] + (d[i] - E.fly_from[i]) * e;
    a = E.fly_a + (da - E.fly_a) * e;
  } else {
    return;
  }
  /* the widget as on the home, scaled to the view */
  float k = E.nat_w > 0 ? r[2] / E.nat_w : 1;
  gfx_save ();
  gfx_scale (k, k, r[0], r[1]);
  wdraw (E.drag_id, E.kind, E.style, r[0], r[1], E.nat_w, E.nat_h, a);
  gfx_restore ();
}

/* the target's outline, on its page */
static void
draw_outline (int page)
{
  if (E.phase != PHASE_DRAG || !E.tok || E.tp != page)
    return;
  float r[4];
  if (!home_span_box (page, E.tc, E.tr, E.sw, E.sh, r))
    return;
  float a = spongy_curve (SPONGY_DECELERATE, progress (E.t_target, OUTLINE_FADE_MS)), inset = dp (4);
  gfx_rect (r[0] + inset, r[1] + inset, r[2] - 2 * inset, r[3] - 2 * inset, dp (24), GFX_RGBA (ACCENT_RGB, 0.14f * a));
  gfx_ring (r[0] + inset, r[1] + inset, r[2] - 2 * inset, r[3] - 2 * inset, dp (24), dp (2), GFX_RGBA (ACCENT_RGB, a));
}

void
wedit_draw_page (int page)
{
  draw_outline (page);
  draw_frame (page);
}

/* ---- adding ------------------------------------------------------------------------------------------------------ */

/* a widget put on the first room from the page on show (a new page after the last without one), its frame round it
 * (and before that the chooser, with styles) */
static void
add_now (const WidgetInfo *info)
{
  int span[2], least[2], most[2], page, col, row;
  spans (info, span, least, most);
  model_widget_room (N.model, span[0], span[1], home_page (), &page, &col, &row);
  ModelWidget *w = model_widget_add (N.model, info->kind, widget_style (info, NULL), page, col, row, span[0],
                                     span[1]);
  model_save (N.model);
  wdraw_added ();
  home_model_changed ();
  if (page != home_page ())
    home_snap (page, 0);
  if (widget_n_styles (info) > 1)
    chooser_open (w->id, true);
  else
    frame_open (w->id);
}

/* ---- the picker -------------------------------------------------------------------------------------------------- */

static int
app_cmp (gconstpointer a, gconstpointer b)
{
  const PickApp *x = a, *y = b;
  return g_utf8_collate (g_app_info_get_display_name (x->tile->info), g_app_info_get_display_name (y->tile->info));
}

/* the apps that have widgets, installed, A→Z (a Business or Space widget only in its own look) */
static void
pick_apps (void)
{
  E.n_apps = 0;
  for (guint i = 0; i < widget_n_infos (); i++) {
    const WidgetInfo *info = widget_info_nth (i);
    Tile *t = tiles_get (info->app);
    if (!t || (info->look && g_strcmp0 (info->look, wdraw_look_name ())))
      continue;
    int a = 0;
    while (a < E.n_apps && E.apps[a].tile != t)
      a++;
    if (a == E.n_apps) {
      if (E.n_apps == MAX_APPS)
        continue;
      E.apps[E.n_apps++] = (PickApp) { t, { NULL }, 0 };
    }
    if (E.apps[a].n < MAX_KINDS)
      E.apps[a].kinds[E.apps[a].n++] = info;
  }
  qsort (E.apps, E.n_apps, sizeof (PickApp), app_cmp);
}

static float
pick_f (void)
{
  return E.pick_from + (E.pick_to - E.pick_from) * spongy_curve (E.pick_curve, progress (E.pick_t0, E.pick_ms));
}

static void
pick_animate (float to, double ms, SpongyCurve curve)
{
  E.pick_from = pick_f ();
  E.pick_to = to;
  E.pick_t0 = N.now;
  E.pick_ms = ms;
  E.pick_curve = curve;
}

static void
sheet_box (float r[4])
{
  float top = dp (N.status_dp) + dp (8);
  /* a tall tablet's sheet is capped at 5/6 of the screen (TitledBottomSheet) */
  if (N.tablet && N.H / N.dp > 1200 && (float) N.H / N.W > 1.5f)
    top = MAX (top, N.H / 6.0f);
  float w = N.tablet ? MIN (N.W - dp (48), dp (1000)) : N.W;
  r[0] = roundf ((N.W - w) / 2);
  r[1] = roundf (top);
  r[2] = w;
  r[3] = N.H - top;
}

/* the sheet's top on the screen now: sliding in or out, or pulled down */
static float
sheet_y (void)
{
  float r[4];
  sheet_box (r);
  return r[1] + (1 - pick_f ()) * r[3] + E.pick_dy;
}

static void
list_box (float r[4])
{
  float s[4];
  sheet_box (s);
  float top = s[1] + dp (CONTENT_TOP_DP);
  if (N.tablet) {
    float left = MIN (dp (300), s[2] * 0.36f);
    r[0] = s[0] + left + dp (SIDE_DP);
    r[2] = s[2] - left - 2 * dp (SIDE_DP);
  } else {
    r[0] = s[0];
    r[2] = s[2];
  }
  r[1] = top;
  r[3] = s[1] + s[3] - top;
}

/* a widget's preview: its size on the home scaled into the room, w × h */
static void
preview_size (const WidgetInfo *info, float room_w, float room_h, float *w, float *h, float *k)
{
  int span[2], least[2], most[2];
  spans (info, span, least, most);
  float nw, nh;
  nat_size (span[0], span[1], &nw, &nh);
  *k = MIN (1, MIN (room_w / nw, room_h / nh));
  *w = nw * *k;
  *h = nh * *k;
}

#define LABELS_DP 56              /* under a preview: its name, its cells */

static float
preview_box_h (const WidgetInfo *info, float box_w)
{
  float w, h, k;
  preview_size (info, box_w - 2 * dp (SIDE_DP), dp (PREVIEW_MAX_DP), &w, &h, &k);
  return dp (SIDE_DP) + h + dp (8) + dp (LABELS_DP);
}

/* the picker's rows and previews: in content coordinates (y from the list's top) */
static int
items (Item *out, float *content_h)
{
  int n = 0;
  float s[4], l[4];
  sheet_box (s);
  list_box (l);
  float y = 0;
  if (N.tablet) {
    /* the apps on the left, not scrolled */
    float left = MIN (dp (300), s[2] * 0.36f);
    for (int a = 0; a < E.n_apps; a++)
      out[n++] = (Item) { ITEM_ROW, a, -1, s[0] + dp (SIDE_DP), a * dp (TAB_ROW_H_DP), left - dp (SIDE_DP),
                          dp (TAB_ROW_H_DP), false };
    int a = CLAMP (E.pick_app, 0, MAX (0, E.n_apps - 1));
    for (int k = 0; E.n_apps && k < E.apps[a].n; k++) {
      float h = preview_box_h (E.apps[a].kinds[k], l[2]);
      out[n++] = (Item) { ITEM_PREVIEW, a, k, l[0], y, l[2], h, true };
      y += h + dp (8);
    }
  } else {
    for (int a = 0; a < E.n_apps; a++) {
      out[n++] = (Item) { ITEM_ROW, a, -1, l[0], y, l[2], dp (ROW_H_DP), true };
      y += dp (ROW_H_DP);
      if (a != E.pick_app)
        continue;
      for (int k = 0; k < E.apps[a].n; k++) {
        float h = preview_box_h (E.apps[a].kinds[k], l[2] - 2 * dp (SIDE_DP));
        out[n++] = (Item) { ITEM_PREVIEW, a, k, l[0] + dp (SIDE_DP), y, l[2] - 2 * dp (SIDE_DP), h, true };
        y += h + dp (8);
      }
    }
  }
  *content_h = y + dp (24);
  return n;
}

/* an item's rect on the screen now */
static void
item_rect (const Item *it, float r[4])
{
  float s[4], l[4];
  sheet_box (s);
  list_box (l);
  float dy = sheet_y () - s[1];
  r[0] = it->x;
  r[1] = l[1] + it->y + dy - (it->scrolls ? E.list.offset : 0);
  r[2] = it->w;
  r[3] = it->h;
}

static void
list_resize (void)
{
  Item it[MAX_ITEMS];
  float content, l[4];
  items (it, &content);
  list_box (l);
  spongy_list_set_size (&E.list, l[3], MAX (content, l[3]));
}

void
wedit_picker_open (void)
{
  if (N.external)
    return;
  frame_close ();
  pick_apps ();
  fonts ();
  E.pick_open = true;
  E.pick_from = E.pick_to = 0;
  E.pick_dy = 0;
  E.pick_app = E.n_apps ? 0 : -1;
  E.pick_add = -1;
  E.pick_down = false;
  float l[4];
  list_box (l);
  spongy_list_init (&E.list, l[3], l[3]);
  list_resize ();
  pick_animate (1, SHEET_MS, SPONGY_FAST_OUT_SLOW_IN);
  wl_schedule (N.wl);
}

static void
picker_close (double ms)
{
  if (!E.pick_open || E.pick_to == 0)
    return;
  E.pick_add = -1;
  pick_animate (0, ms, ms == SHEET_MS ? SPONGY_FAST_OUT_SLOW_IN : SPONGY_LINEAR_OUT_SLOW_IN);
  wl_schedule (N.wl);
}

static bool
picker_showing (void)
{
  return E.pick_open && (E.pick_to > 0 || pick_f () > 0);
}

/* "+ Add" on a preview's box: its pill */
static void
add_button (const float box[4], float r[4])
{
  fonts ();
  float w = dp (16 + 18 + 8 + 16) + say_width (E.button_font, _("Add"));
  r[2] = w;
  r[3] = dp (ADD_H_DP);
  r[0] = box[0] + (box[2] - w) / 2;
  r[1] = box[1] + box[3] - dp (LABELS_DP) / 2 - r[3] / 2 - dp (4);
}

static void
draw_preview_box (const Item *it, const float r[4])
{
  const WidgetInfo *info = E.apps[it->app].kinds[it->kind];
  gfx_rect (r[0], r[1], r[2], r[3], dp (BOX_RADIUS_DP), GFX_RGBA (BOX_RGB, 1));
  float w, h, k;
  preview_size (info, r[2] - 2 * dp (SIDE_DP), dp (PREVIEW_MAX_DP), &w, &h, &k);
  float px = r[0] + (r[2] - w) / 2, py = r[1] + dp (SIDE_DP);
  int span[2], least[2], most[2];
  spans (info, span, least, most);
  float nw, nh;
  nat_size (span[0], span[1], &nw, &nh);
  gfx_save ();
  gfx_scale (k, k, px, py);
  wdraw (NULL, info->kind, widget_style (info, NULL), px, py, nw, nh, 1);
  gfx_restore ();
  float ly = py + h + dp (8);
  say (E.name_font, _(info->name), r[0] + dp (8), ly + dp (20), r[2] - dp (16), TEXT_CENTER, GFX_RGBA (TEXT_RGB, 1));
  /* TRANSLATORS: a widget's size in the home screen's cells, across × down */
  g_autofree char *size = g_strdup_printf (_("%d × %d"), span[0], span[1]);
  say (E.small_font, size, r[0] + dp (8), ly + dp (40), r[2] - dp (16), TEXT_CENTER, GFX_RGBA (DIM_RGB, 1));
}

static void
draw_add (const float box[4])
{
  float b[4];
  add_button (box, b);
  gfx_rect (b[0], b[1], b[2], b[3], b[3] / 2, GFX_RGBA (ACCENT_RGB, 1));
  GfxColor ink = GFX_RGBA (ON_ACCENT_RGB, 1);
  /* the plus, two bars */
  float cx = b[0] + dp (16 + 9), cy = b[1] + b[3] / 2, len = dp (14), t = dp (2);
  gfx_rect (cx - len / 2, cy - t / 2, len, t, t / 2, ink);
  gfx_rect (cx - t / 2, cy - len / 2, t, len, t / 2, ink);
  say (E.button_font, _("Add"), b[0] + dp (16 + 18 + 8), cy + dp (14) * 0.711f / 2, 0, TEXT_LEFT, ink);
}

static void
draw_picker (void)
{
  if (!picker_showing ())
    return;
  float f = pick_f ();
  float s[4];
  sheet_box (s);
  gfx_rect (0, 0, N.W, N.H, 0, (GfxColor) { 0, 0, 0, SHEET_SCRIM * f });
  float y = sheet_y ();
  float corners[4] = { dp (SHEET_RADIUS_DP), dp (SHEET_RADIUS_DP), 0, 0 };
  gfx_rect_corners (s[0], y, s[2], N.H - y + dp (SHEET_RADIUS_DP), corners, GFX_RGBA (SHEET_RGB, 1));
  gfx_rect (s[0] + s[2] / 2 - dp (HANDLE_W_DP) / 2, y + dp (HANDLE_TOP_DP), dp (HANDLE_W_DP), dp (HANDLE_H_DP),
            dp (HANDLE_H_DP) / 2, GFX_RGBA (DIM_RGB, 0.6f));
  say (E.title_font, _("Widgets"), s[0], y + dp (60), s[2], TEXT_CENTER, GFX_RGBA (TEXT_RGB, 1));

  Item it[MAX_ITEMS];
  float content, l[4];
  int n = items (it, &content);
  list_box (l);
  float dy = y - s[1];
  if (E.n_apps == 0)
    say (E.small_font, _("No widgets"), s[0], l[1] + dy + dp (40), s[2], TEXT_CENTER, GFX_RGBA (DIM_RGB, 1));
  for (int pass = 0; pass < 2; pass++) {
    /* the scrolled pane under a clip, then a tablet's fixed one */
    gfx_save ();
    if (pass == 0)
      gfx_clip (N.tablet ? l[0] - dp (SIDE_DP) : s[0], l[1] + dy, s[0] + s[2], N.H);
    for (int i = 0; i < n; i++) {
      if ((pass == 0) != it[i].scrolls)
        continue;
      float r[4];
      item_rect (&it[i], r);
      if (r[1] > N.H || r[1] + r[3] < l[1] + dy - dp (200))
        continue;
      if (it[i].type == ITEM_ROW) {
        PickApp *a = &E.apps[it[i].app];
        bool picked = it[i].app == E.pick_app;
        if (N.tablet && picked)
          gfx_rect (r[0], r[1] + dp (4), r[2], r[3] - dp (8), (r[3] - dp (8)) / 2, GFX_RGBA (PICKED_RGB, 1));
        float isz = roundf (dp (N.tablet ? 32 : APP_ICON_DP)), ix = r[0] + dp (N.tablet ? 16 : 24);
        if (a->tile->icon)
          gfx_image (a->tile->icon, ix, roundf (r[1] + (r[3] - isz) / 2), isz, isz, 0, 1);
        float tx = ix + isz + dp (16), tw = r[0] + r[2] - tx - dp (48);
        const char *name = g_app_info_get_display_name (a->tile->info);
        g_autofree char *count = g_strdup_printf (ngettext ("%d widget", "%d widgets", a->n),
                                                  a->n);
        say (E.name_font, name, tx, r[1] + r[3] / 2 - dp (2), tw, TEXT_LEFT, GFX_RGBA (TEXT_RGB, 1));
        say (E.small_font, count, tx, r[1] + r[3] / 2 + dp (18), tw, TEXT_LEFT, GFX_RGBA (DIM_RGB, 1));
        if (!N.tablet) {
          /* the chevron: down closed, up open */
          float cx = r[0] + r[2] - dp (32), cy = r[1] + r[3] / 2, len = dp (8), t = dp (2);
          float dir = picked ? -1 : 1;
          gfx_save ();
          gfx_rotate (dir * (float) G_PI / 4, cx - len / 2 * 0.7f, cy);
          gfx_rect (cx - len, cy - t / 2, len, t, t / 2, GFX_RGBA (TEXT_RGB, 1));
          gfx_restore ();
          gfx_save ();
          gfx_rotate (-dir * (float) G_PI / 4, cx + len / 2 * 0.7f, cy);
          gfx_rect (cx, cy - t / 2, len, t, t / 2, GFX_RGBA (TEXT_RGB, 1));
          gfx_restore ();
        }
      } else {
        draw_preview_box (&it[i], r);
        if (E.pick_add == i)
          draw_add (r);
      }
    }
    gfx_restore ();
  }
}

static int
item_at (float x, float y, bool *on_add)
{
  Item it[MAX_ITEMS];
  float content, l[4], s[4];
  int n = items (it, &content);
  list_box (l);
  sheet_box (s);
  *on_add = false;
  for (int i = 0; i < n; i++) {
    float r[4];
    item_rect (&it[i], r);
    if (it[i].scrolls && y < l[1] + sheet_y () - s[1])
      continue;
    if (x >= r[0] && x < r[0] + r[2] && y >= r[1] && y < r[1] + r[3]) {
      if (E.pick_add == i) {
        float b[4];
        add_button (r, b);
        *on_add = x >= b[0] - dp (4) && x < b[0] + b[2] + dp (4) && y >= b[1] - dp (4) && y < b[1] + b[3] + dp (4);
      }
      return i;
    }
  }
  return -1;
}

static bool
picker_touch_down (float x, float y, double t)
{
  E.pick_down = true;
  E.pick_sheet_drag = false;
  E.pick_scrolled = false;
  E.down_x = x;
  E.down_y = y;
  float top = sheet_y ();
  if (y < top) {
    /* above the sheet: it closes */
    E.pick_down = false;
    picker_close (SHEET_MS);
    return true;
  }
  if (y < top + dp (CONTENT_TOP_DP)) {
    E.pick_sheet_drag = true;
    return true;
  }
  E.down_item = item_at (x, y, &E.down_add);
  float l[4];
  list_box (l);
  if (N.tablet && x < l[0] - dp (SIDE_DP))
    return true;               /* the apps' pane does not scroll */
  spongy_list_down (&E.list, y, t);
  return true;
}

static void
picker_touch_move (float x, float y, double t)
{
  if (!E.pick_down)
    return;
  if (E.pick_sheet_drag) {
    E.pick_dy = MAX (0, y - E.down_y);
    wl_schedule (N.wl);
    return;
  }
  float l[4];
  list_box (l);
  if (!(N.tablet && E.down_x < l[0] - dp (SIDE_DP)) && spongy_list_move (&E.list, y, t))
    E.pick_scrolled = true;
  if (hypotf (x - E.down_x, y - E.down_y) > dp (8))
    E.pick_scrolled = true;
  wl_schedule (N.wl);
}

static void
picker_tap (float x, float y)
{
  Item it[MAX_ITEMS];
  float content;
  int n = items (it, &content);
  bool on_add;
  int i = item_at (x, y, &on_add);
  if (i < 0 || i != E.down_item || i >= n) {
    E.pick_add = -1;
    return;
  }
  if (it[i].type == ITEM_ROW) {
    E.pick_app = N.tablet || E.pick_app != it[i].app ? it[i].app : -1;
    E.pick_add = -1;
    if (N.tablet)
      spongy_list_scroll_to (&E.list, 0);
    list_resize ();
  } else if (on_add && E.down_add) {
    const WidgetInfo *info = E.apps[it[i].app].kinds[it[i].kind];
    picker_close (SHEET_MS);
    add_now (info);
  } else {
    E.pick_add = E.pick_add == i ? -1 : i;
  }
}

static void
picker_touch_up (float x, float y, double t)
{
  if (!E.pick_down)
    return;
  E.pick_down = false;
  if (E.pick_sheet_drag) {
    if (E.pick_dy > dp (SHEET_DISMISS_DP)) {
      /* closed from where the finger left it */
      float s[4];
      sheet_box (s);
      float f = 1 - E.pick_dy / s[3];
      E.pick_dy = 0;
      E.pick_from = E.pick_to = CLAMP (f, 0, 1);
      picker_close (SHEET_CLOSE_MS);
    } else {
      E.pick_dy = 0;
    }
    wl_schedule (N.wl);
    return;
  }
  float l[4];
  list_box (l);
  if (!(N.tablet && E.down_x < l[0] - dp (SIDE_DP)))
    spongy_list_up (&E.list, t);
  if (!E.pick_scrolled)
    picker_tap (x, y);
  wl_schedule (N.wl);
}

/* a long press on a preview: the sheet goes in 100 ms and the widget comes out of it, dragged */
static void
picker_hold (float x, float y)
{
  if (E.pick_scrolled || E.pick_sheet_drag)
    return;
  Item it[MAX_ITEMS];
  float content;
  items (it, &content);
  bool on_add;
  int i = item_at (x, y, &on_add);
  if (i < 0 || it[i].type != ITEM_PREVIEW)
    return;
  const WidgetInfo *info = E.apps[it[i].app].kinds[it[i].kind];
  float r[4], w, h, k;
  item_rect (&it[i], r);
  preview_size (info, r[2] - 2 * dp (SIDE_DP), dp (PREVIEW_MAX_DP), &w, &h, &k);
  float pr[4] = { r[0] + (r[2] - w) / 2, r[1] + dp (SIDE_DP), w, h };
  int span[2], least[2], most[2];
  spans (info, span, least, most);
  haptic (HAPTIC_LONG_PRESS);
  spongy_list_cancel (&E.list, N.now);
  E.pick_down = false;
  picker_close (SHEET_DRAG_CLOSE_MS);
  frame_close ();
  lift (NULL, info->kind, widget_style (info, NULL), span[0], span[1], pr, x, y, k);
  start ();
  wl_schedule (N.wl);
}

/* ---- the chooser ------------------------------------------------------------------------------------------------- */

static void
chooser_open (const char *id, bool fresh)
{
  ModelWidget *w = find (id);
  if (!w || widget_n_styles (widget_info (w->kind)) < 2)
    return;
  fonts ();
  frame_close ();
  g_free (E.ch_id);
  E.ch_id = g_strdup (id);
  E.ch_new = fresh;
  E.ch_open = true;
  E.ch_closing = false;
  E.ch_t0 = N.now;
  E.ch_down = -1;
  wl_schedule (N.wl);
}

static void
chooser_close (bool picked)
{
  if (!E.ch_open || E.ch_closing)
    return;
  E.ch_closing = true;
  E.ch_t0 = N.now;
  ModelWidget *w = find (E.ch_id);
  if (w && !picked && E.ch_new) {
    /* backed out of: the new widget goes again */
    model_widget_remove (N.model, w);
    model_save (N.model);
    home_tidy_pages ();
  } else if (w) {
    frame_open (w->id);
  }
  wl_schedule (N.wl);
}

static float
chooser_alpha (void)
{
  if (!E.ch_open)
    return 0;
  float t = progress (E.ch_t0, CHOOSER_MS);
  return E.ch_closing ? 1 - t : spongy_curve (SPONGY_DECELERATE, t);
}

/* the card and each style's preview box in it */
static int
chooser_layout (float card[4], float boxes[][4], float *k_out)
{
  ModelWidget *w = find (E.ch_id);
  const WidgetInfo *info = w ? widget_info (w->kind) : NULL;
  int n = MIN (widget_n_styles (info), 4);
  float cw = MIN (N.W - dp (48), dp (CHOOSER_W_DP)), nw, nh;
  nat_size (w ? w->w : 1, w ? w->h : 1, &nw, &nh);
  float k = MIN (1, MIN ((cw - dp (48)) / nw, dp (CHOOSER_PREVIEW_DP) / nh));
  float bh = nh * k + dp (16), y = dp (72);
  for (int i = 0; i < n; i++) {
    y += dp (24);
    boxes[i][0] = dp (16);
    boxes[i][1] = y;
    boxes[i][2] = cw - dp (32);
    boxes[i][3] = bh;
    y += bh + dp (8);
  }
  float ch = y + dp (16);
  card[0] = roundf ((N.W - cw) / 2);
  card[1] = roundf ((N.H - ch) / 2);
  card[2] = cw;
  card[3] = ch;
  for (int i = 0; i < n; i++) {
    boxes[i][0] += card[0];
    boxes[i][1] += card[1];
  }
  *k_out = k;
  return n;
}

static void
draw_chooser (void)
{
  float a = chooser_alpha ();
  if (a <= 0)
    return;
  ModelWidget *w = find (E.ch_id);
  if (!w)
    return;
  const WidgetInfo *info = widget_info (w->kind);
  float card[4], boxes[4][4], k;
  int n = chooser_layout (card, boxes, &k);
  gfx_save ();
  gfx_opacity (a);
  gfx_rect (0, 0, N.W, N.H, 0, (GfxColor) { 0, 0, 0, CHOOSER_SCRIM });
  gfx_rect (card[0], card[1], card[2], card[3], dp (28), GFX_RGBA (SHEET_RGB, 1));
  say (E.title_font, _("Choose your style"), card[0], card[1] + dp (48), card[2], TEXT_CENTER,
       GFX_RGBA (TEXT_RGB, 1));
  float nw, nh;
  nat_size (w->w, w->h, &nw, &nh);
  for (int i = 0; i < n; i++) {
    float *b = boxes[i];
    bool chosen = !g_strcmp0 (widget_style (info, w->style), info->styles[i].id) && !E.ch_new;
    say (E.small_font, _(info->styles[i].name), b[0], b[1] - dp (8), b[2], TEXT_CENTER, GFX_RGBA (DIM_RGB, 1));
    gfx_rect (b[0], b[1], b[2], b[3], dp (BOX_RADIUS_DP), GFX_RGBA (BOX_RGB, 1));
    gfx_ring (b[0], b[1], b[2], b[3], dp (BOX_RADIUS_DP), dp (chosen ? 2 : 1),
              GFX_RGBA (chosen ? ACCENT_RGB : DIM_RGB, chosen ? 1 : 0.35f));
    if (E.ch_down == i)
      gfx_rect (b[0], b[1], b[2], b[3], dp (BOX_RADIUS_DP), (GfxColor) { 1, 1, 1, 0.08f });
    float px = b[0] + (b[2] - nw * k) / 2, py = b[1] + dp (8);
    gfx_save ();
    gfx_clip (b[0], b[1], b[0] + b[2], b[1] + b[3]);
    gfx_scale (k, k, px, py);
    wdraw (w->id, w->kind, info->styles[i].id, px, py, nw, nh, 1);
    gfx_restore ();
  }
  gfx_restore ();
}

static int
chooser_at (float x, float y)
{
  float card[4], boxes[4][4], k;
  int n = chooser_layout (card, boxes, &k);
  for (int i = 0; i < n; i++)
    if (x >= boxes[i][0] && x < boxes[i][0] + boxes[i][2] && y >= boxes[i][1] && y < boxes[i][1] + boxes[i][3])
      return i;
  return x >= card[0] && x < card[0] + card[2] && y >= card[1] && y < card[1] + card[3] ? -2 : -1;
}

void
wedit_settings (const char *id)
{
  chooser_open (id, false);
}

/* ---- removing, and the snackbar ---------------------------------------------------------------------------------- */

static void
snack_forget (void)
{
  g_clear_pointer (&E.removed.id, g_free);
  g_clear_pointer (&E.removed.kind, g_free);
  g_clear_pointer (&E.removed.style, g_free);
  g_clear_pointer (&E.icon_id, g_free);
}

static gboolean
snack_timeout (gpointer data)
{
  E.snack_timer = 0;
  E.snack_expired = true;
  wl_schedule (N.wl);
  return G_SOURCE_REMOVE;
}

/* the snackbar saying `text` (owned) for SNACK_TIMEOUT_MS, what it brings back forgotten */
static void
snack_open (char *text)
{
  snack_forget ();
  g_free (E.snack_text);
  E.snack_text = text;
  g_clear_handle_id (&E.snack_timer, g_source_remove);
  E.snack_timer = g_timeout_add ((guint) SNACK_TIMEOUT_MS, snack_timeout, NULL);
  E.snack_expired = false;
  fonts ();
  E.snack = true;
  E.snack_t0 = N.now;
  E.snack_hide_t0 = 0;
  wl_schedule (N.wl);
}

static void
snack_show (const ModelWidget *w)
{
  snack_open (g_strdup (_("Item removed")));
  E.removed = (ModelWidget) { g_strdup (w->id), g_strdup (w->kind), g_strdup (w->style), w->page, w->col, w->row,
                              w->w, w->h };
}

/* An icon's Remove (its menu's, or a drop on Remove): the snackbar names the app and says it has not gone, and Undo
 * puts the icon back where it was */
void
wedit_icon_removed (const char *id, ModelPos pos, bool hidden, bool page_dropped)
{
  Tile *t = tiles_get (id);
  if (!t)
    return;
  /* TRANSLATORS: %s is an app's name; Remove took its icon off the home screen, the app is still installed */
  snack_open (g_strdup_printf (_("%s removed from the home screen. It is still in the apps list."), app_name (t->info)));
  E.icon_id = g_strdup (id);
  E.icon_pos = pos;
  E.icon_hidden = hidden;
  E.icon_page_dropped = page_dropped;
}

static void
snack_hide (void)
{
  if (E.snack && !E.snack_hide_t0)
    E.snack_hide_t0 = N.now;
}

/* Where the snackbar's parts go: its text beside Undo on one line or two (a line's pill, or its whole width), else
 * above it on up to SNACK_LINES lines (Material's longer action: Undo under the text, at the right) */
typedef struct {
  float       r[4];      /* the snackbar */
  TextLayout *text;      /* its text laid out, at x, its first line's cap top at cap_top */
  float       x, cap_top;
  float       ux, ubase; /* Undo's start and baseline */
  float       u[4];      /* where a finger takes Undo (its pressed look too) */
} Snack;

static Snack
snack_geo (void)
{
  fonts ();
  Snack g = { 0 };
  float uw = say_width (E.button_font, _("Undo")), most = N.W - dp (32), cap = dp (14) * 0.711f;
  float lh = text_line_height (E.small_font);
  g.text = text_layout (E.small_font, E.snack_text, most - dp (24) - dp (24) - uw - dp (24), 3, TEXT_LEFT);
  int lines = MAX (1, text_layout_lines (g.text));
  bool stacked = lines > 2;
  if (stacked) {
    text_layout_free (g.text);
    g.text = text_layout (E.small_font, E.snack_text, most - dp (48), SNACK_LINES, TEXT_LEFT);
    lines = MAX (1, text_layout_lines (g.text));
    g.r[2] = most;
    g.r[3] = dp (20) + cap + (lines - 1) * lh + dp (16) + dp (SNACK_BUTTON_DP);
  } else {
    /* (on two lines the text takes its whole room, so that a right-to-left one, right-aligned there, keeps clear of
     * Undo) */
    g.r[2] = lines > 1 ? most : MIN (most, dp (24) + text_layout_width (g.text) + dp (24) + uw + dp (24));
    g.r[3] = dp (SNACK_H_DP) + (lines - 1) * lh;
  }
  g.r[0] = roundf ((N.W - g.r[2]) / 2);
  g.r[1] = roundf (home_dock_top () - dp (SNACK_ABOVE_DP) - g.r[3]);
  g.x = g.r[0] + dp (24);
  g.ux = g.r[0] + g.r[2] - dp (24) - uw;
  if (stacked) {
    g.cap_top = g.r[1] + dp (20);
    float row = g.r[1] + g.r[3] - dp (SNACK_BUTTON_DP) - dp (6);
    g.ubase = row + dp (SNACK_BUTTON_DP) / 2 + cap / 2;
    g.u[0] = g.ux - dp (12);
    g.u[1] = row;
    g.u[2] = g.r[0] + g.r[2] - dp (12) - g.u[0];
    g.u[3] = dp (SNACK_BUTTON_DP);
  } else {
    g.cap_top = g.r[1] + g.r[3] / 2 - (cap + (lines - 1) * lh) / 2;
    g.ubase = g.r[1] + g.r[3] / 2 + cap / 2;
    g.u[0] = g.ux - dp (12);
    g.u[1] = g.r[1];
    g.u[2] = g.r[0] + g.r[2] - g.u[0];
    g.u[3] = g.r[3];
  }
  return g;
}

static bool
in_box (const float b[4], float x, float y, float margin)
{
  return x >= b[0] - margin && x < b[0] + b[2] + margin && y >= b[1] - margin && y < b[1] + b[3] + margin;
}

static float
snack_alpha (void)
{
  if (!E.snack)
    return 0;
  if (E.snack_hide_t0)
    return 1 - progress (E.snack_hide_t0, SNACK_SHOW_MS);
  return progress (E.snack_t0, SNACK_SHOW_MS);
}

static void
draw_snack (void)
{
  float a = snack_alpha ();
  if (a <= 0)
    return;
  Snack g = snack_geo ();
  float *r = g.r, round = dp (SNACK_H_DP) / 2;
  gfx_save ();
  gfx_opacity (a);
  gfx_scale (0.9f + 0.1f * a, 0.9f + 0.1f * a, r[0] + r[2] / 2, r[1] + r[3] / 2);
  /* a pill on one line; on more, its corners as round as the pill's */
  gfx_rect (r[0], r[1], r[2], r[3], round, GFX_RGBA (SNACK_RGB, 1));
  if (E.snack_down)
    gfx_rect (g.u[0], g.u[1], g.u[2], g.u[3], MIN (round, g.u[3] / 2), (GfxColor) { 1, 1, 1, 0.1f });
  text_draw (g.text, g.x, g.cap_top + dp (14) * 0.711f - text_ascent (E.small_font), GFX_RGBA (TEXT_RGB, 1));
  text_layout_free (g.text);
  say (E.button_font, _("Undo"), g.ux, g.ubase, 0, TEXT_LEFT, GFX_RGBA (ACCENT_RGB, 1));
  gfx_restore ();
}

static void
undo (void)
{
  if (E.icon_id) {
    /* the icon in its cell first, then the app back on the home screen: there already, it is not put elsewhere */
    ModelPos at = model_restore (N.model, E.icon_id, E.icon_pos, E.icon_page_dropped);
    if (E.icon_hidden)
      home_unhide (E.icon_id);
    model_save (N.model);
    home_model_changed ();
    if (at.dock < 0 && at.page >= 0 && at.page != home_page ())
      home_snap (at.page, 0);
  } else if (E.removed.kind) {
    ModelWidget *w = model_widget_add (N.model, E.removed.kind, E.removed.style, E.removed.page, E.removed.col,
                                       E.removed.row, E.removed.w, E.removed.h);
    model_save (N.model);
    home_model_changed ();
    if (w->page != home_page ())
      home_snap (w->page, 0);
  } else
    return;
  snack_forget ();
  snack_hide ();
}

void
wedit_remove (const char *id)
{
  ModelWidget *w = find (id);
  if (!w)
    return;
  frame_close ();
  snack_show (w);
  model_widget_remove (N.model, w);
  model_save (N.model);
  home_tidy_pages ();
}

/* ---- touches ----------------------------------------------------------------------------------------------------- */

typedef enum { TOUCH_NONE, TOUCH_PICKER, TOUCH_CHOOSER, TOUCH_HANDLE, TOUCH_SNACK, TOUCH_DRAG } TouchTo;
static TouchTo touch_to;

bool
wedit_touch_down (float x, float y, double t)
{
  touch_to = TOUCH_NONE;
  if (N.external)
    return false;
  if (E.ch_open && !E.ch_closing) {
    touch_to = TOUCH_CHOOSER;
    E.ch_down = chooser_at (x, y);
    if (E.ch_down == -1)
      chooser_close (false);
    wl_schedule (N.wl);
    return true;
  }
  if (picker_showing () && E.pick_to > 0) {
    touch_to = TOUCH_PICKER;
    return picker_touch_down (x, y, t);
  }
  if (E.snack && !E.snack_hide_t0) {
    Snack g = snack_geo ();
    text_layout_free (g.text);
    if (in_box (g.r, x, y, 0)) {
      touch_to = TOUCH_SNACK;
      E.snack_down = in_box (g.u, x, y, 0);
      wl_schedule (N.wl);
      return true;
    }
    snack_hide ();
  }
  int k = handle_at (x, y);
  if (k >= 0) {
    ModelWidget *w = find (E.frame_id);
    popup_close ();
    touch_to = TOUCH_HANDLE;
    E.handle = k;
    E.snap_t0 = 0;
    E.grab_x = x;
    E.grab_y = y;
    E.c0 = E.col = w->col;
    E.r0 = E.row = w->row;
    E.w0 = E.w = w->w;
    E.h0 = E.h = w->h;
    frame_rect (w->page, w->col, w->row, w->w, w->h, E.live);
    wl_schedule (N.wl);
    return true;
  }
  /* anywhere else the frame goes, at once, and the touch goes on to what it touched */
  frame_close ();
  return false;
}

void
wedit_touch_move (float x, float y, double t)
{
  switch (touch_to) {
  case TOUCH_PICKER:
    if (E.phase == PHASE_DRAG)
      wedit_move (x, y);
    else
      picker_touch_move (x, y, t);
    break;
  case TOUCH_HANDLE:
    resize_move (x, y);
    break;
  case TOUCH_CHOOSER:
    if (E.ch_down >= 0 && chooser_at (x, y) != E.ch_down) {
      E.ch_down = -1;
      wl_schedule (N.wl);
    }
    break;
  case TOUCH_SNACK:
  default:
    break;
  }
}

void
wedit_touch_up (float x, float y, double t)
{
  switch (touch_to) {
  case TOUCH_PICKER:
    if (E.phase == PHASE_DRAG)
      wedit_up (x, y);
    else
      picker_touch_up (x, y, t);
    break;
  case TOUCH_HANDLE:
    resize_end ();
    break;
  case TOUCH_CHOOSER: {
    int i = E.ch_down;
    E.ch_down = -1;
    ModelWidget *w = find (E.ch_id);
    if (i >= 0 && chooser_at (x, y) == i && w) {
      const WidgetInfo *info = widget_info (w->kind);
      model_widget_set_style (N.model, w, info->styles[i].id);
      model_save (N.model);
      chooser_close (true);
    }
    wl_schedule (N.wl);
    break;
  }
  case TOUCH_SNACK: {
    Snack g = snack_geo ();
    text_layout_free (g.text);
    if (E.snack_down && in_box (g.u, x, y, dp (8)))
      undo ();
    E.snack_down = false;
    wl_schedule (N.wl);
    break;
  }
  default:
    break;
  }
  touch_to = TOUCH_NONE;
}

void
wedit_touch_cancel (double t)
{
  switch (touch_to) {
  case TOUCH_PICKER:
    if (E.phase == PHASE_DRAG)
      wedit_cancel (true);
    else if (E.pick_down) {
      E.pick_down = false;
      E.pick_dy = 0;
      spongy_list_cancel (&E.list, t);
    }
    break;
  case TOUCH_HANDLE:
    E.handle = -1;
    shift_back ();
    break;
  default:
    break;
  }
  E.ch_down = -1;
  E.snack_down = false;
  touch_to = TOUCH_NONE;
  wl_schedule (N.wl);
}

void
wedit_hold_timeout (float x, float y)
{
  if (touch_to == TOUCH_PICKER)
    picker_hold (x, y);
}

/* ---- the rest ---------------------------------------------------------------------------------------------------- */

bool
wedit_showing (void)
{
  return picker_showing () || chooser_alpha () > 0;
}

bool
wedit_back (void)
{
  if (E.ch_open && !E.ch_closing) {
    chooser_close (false);
    return true;
  }
  if (picker_showing () && E.pick_to > 0) {
    picker_close (SHEET_MS);
    return true;
  }
  if (wedit_holding ()) {
    wedit_cancel (false);
    return true;
  }
  if (E.frame_id) {
    frame_close ();
    return true;
  }
  return false;
}

void
wedit_close_all (void)
{
  wedit_cancel (true);
  if (E.ch_open && !E.ch_closing)
    chooser_close (false);
  E.ch_open = false;
  E.pick_open = false;
  E.pick_from = E.pick_to = 0;
  frame_close ();
  E.snack = false;
  snack_forget ();
  g_clear_pointer (&E.snack_text, g_free);
  g_clear_handle_id (&E.snack_timer, g_source_remove);
  shifts_clear ();
  touch_to = TOUCH_NONE;
  wl_schedule (N.wl);
}

void
wedit_draw (void)
{
  float ba = E.phase == PHASE_DRAG || E.phase == PHASE_DONE ? bar_alpha () : 0;
  if (ba > 0)
    drag_bar_draw (ba, E.hover && (E.phase == PHASE_DRAG || E.land == LAND_REMOVE), E.from_picker);
  draw_view ();
  draw_snack ();
  draw_picker ();
  draw_chooser ();
}

bool
wedit_frame (void)
{
  bool more = false;
  if (E.sp_t0) {
    if (N.now - E.sp_t0 >= SPRING_MS)
      E.sp_t0 = 0;
    else
      more = true;
  }
  if (E.bar_t0) {
    if (N.now - E.bar_t0 >= BAR_FADE_MS)
      E.bar_t0 = 0;
    else
      more = true;
  }
  if (E.phase == PHASE_DRAG) {
    more |= N.now - E.t_hold < SPRING_MS || N.now - E.t_target < OUTLINE_FADE_MS;
    if (E.reorder_at && N.now >= E.reorder_at) {
      E.reorder_at = 0;
      reorder_now ();
    }
    if (E.page_at && N.now >= E.page_at) {
      E.page_at = 0;
      if (E.page_to >= 0 && E.page_to != home_page () && E.path != E.snap_path) {
        E.snap_path = E.path;
        home_snap (E.page_to, PAGE_SCROLL_MS);
      }
    }
    more |= E.reorder_at || E.page_at;
  }
  if (E.phase == PHASE_DONE) {
    if (E.flying && N.now - E.fly_t0 >= E.fly_ms)
      landed ();
    if (E.exit_at && N.now >= E.exit_at) {
      E.exit_at = 0;
      spring_to (0);
      bar_to (0);
      more = true;
    }
    more |= E.flying || E.exit_at;
    if (!E.flying && !E.exit_at && (!E.sprung || (!E.sp_t0 && E.sp_to == 0)))
      finish ();
  }
  more |= shifts_moving ();
  if (E.snap_t0) {
    if (N.now - E.snap_t0 >= SNAP_MS)
      E.snap_t0 = 0;
    else
      more = true;
  }
  if (E.pick_open) {
    more |= N.now - E.pick_t0 < E.pick_ms;
    if (E.pick_to == 0 && N.now - E.pick_t0 >= E.pick_ms)
      E.pick_open = false;
    more |= spongy_list_frame (&E.list, N.now, &E.list_top_amount, &E.list_bottom_amount);
  }
  if (E.ch_open) {
    more |= N.now - E.ch_t0 < CHOOSER_MS;
    if (E.ch_closing && N.now - E.ch_t0 >= CHOOSER_MS) {
      E.ch_open = E.ch_closing = false;
      g_clear_pointer (&E.ch_id, g_free);
    }
  }
  if (E.snack) {
    if (E.snack_expired)
      snack_hide ();
    E.snack_expired = false;
    if (E.snack_hide_t0 && N.now - E.snack_hide_t0 >= SNACK_SHOW_MS) {
      E.snack = false;
      snack_forget ();
      g_clear_pointer (&E.snack_text, g_free);
    } else {
      /* (the timeout itself is a timer's, not a frame every vblank until then) */
      more |= E.snack_hide_t0 || N.now - E.snack_t0 < SNACK_SHOW_MS;
    }
  }
  return more;
}
