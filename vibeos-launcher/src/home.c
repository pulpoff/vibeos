/* The home screen: the workspace (cols × rows cells, 5 × 5 unless Settings picked another grid; the widgets over the
 * cells they take, a fresh one's clock across the first page's top row), the dock (5 cells whatever the grid) and the
 * page dots, with paging: 1:1 drag after the paging slop, fling or snap with the quintic
 * scroller, and the edge stretch past the first and last page. Pages sit PAGE_SPACING_DP apart.
 *
 * While an icon is dragged (drag.c) the workspace is zoomed out to take the drop: every page, its cell area included,
 * shrinks to fit between the drop bar's room and the hotseat, about the workspace's centre, and each shows its card: a
 * translucent rounded fill, outlined on the page under the drag. The hotseat stays as it is. */
#include <math.h>

#include <xkbcommon/xkbcommon-keysyms.h>

#include "vibeos.h"
#include "tray.h"
#include "vibeos-locale.h"
#include "widgets.h"

#define PAGING_SLOP_DP        16          /* 2 × the touch slop */
#define TOUCH_SLOP_DP         8
#define FLING_PX_S_DP         500         /* logical px/s: a slower release is no fling */
#define MIN_FLING_DP          250
#define MIN_SNAP_DP           1500
#define SIGNIFICANT_MOVE      0.4f
#define SNAP_MS               750.0
#define MAX_ANGLE             (G_PI / 3)  /* 60°: never a page swipe */
#define DAMP_ANGLE            (G_PI / 6)  /* 30°: the slop grows from here */

#define PAGE_SPACING_DP       10.77         /* between pages */
#define CARD_PAD_TOP_DP       12.7          /* the card's room around its cells */
#define CARD_PAD_BOTTOM_DP    11.3
#define SPRING_TOP_DP         (32 + 56 + 16)  /* below the status bar: the drop bar and its margins */
#define SPRING_BOTTOM_DP      76            /* above the hotseat */
#define SPRING_SIDE_DP        48            /* the shrunk page leaves at least this at each side */
#define CARD_RADIUS_DP        28
#define CARD_STROKE_DP        2
#define CARD_FILL_ALPHA       0.35f
#define CARD_RGB              0xB8EBF3
#define DOTS_SPRING_DP        36            /* the page dots above the hotseat while shrunk */
/* the Space look's dock: its icons lowered onto its tray (tray.h), a phone's to just above the strip the shell's swipe
 * up starts in (NAV_GESTURE_DP), a tablet's to its landscape grid's height; a phone's tray across the width */
#define TRAY_ICON_BOTTOM_DP   34
#define TRAY_SIDE_DP          6

static struct {
  /* geometry */
  float cell_x0, cell_w, cell_y0, cell_h, icon, icon_top, dock_top, dock_icon_top, dots_y;
  float dock_x0, dock_w;           /* the dock's first cell's left, a dock cell's width */
  const TabletGrid *tab;           /* a tablet's grid for the way it is turned; NULL on a phone */
  float label_y;                   /* the label's baseline below the icon's top */
  /* the grid as it is shown: the model's (cols × rows), but on a TV the same cells in reading order at twice the
   * columns and half the rows, a landscape block across the screen (owner, 12-15: "layout is not landscape (its
   * centered); a widget shows where its cells make a rectangle there (a full row's: the left or right of a row) */
  int gcols, grows;

  /* paging */
  float       pitch;               /* px from one page to the next: W and the page spacing */
  float       scroll;              /* px: page × pitch at rest */
  int         page;
  bool        extra;               /* an empty page after the last, while a drag may drop on it */
  bool        down, dragging, vertical, gave_up;
  int         touch_page;
  float       down_x, down_y, last_x, scroll_down;
  SpongyVelocity vel;
  SpongyEdge  left, right;
  float       stretch;             /* this frame's edge stretch amount */
  bool        snapping;
  double      snap_t0, snap_ms;
  float       snap_from, snap_to;

  /* a TV's keyboard focus (home_focus_key): a cell of the current page or, in the dock, a slot */
  bool        focus, focus_dock;
  int         focus_index;
  char       *focus_widget;       /* … or a widget of the page (its id) */
} H;

#define FOCUS_PAD_DP          8
#define FOCUS_RING_DP         3
#define FOCUS_RGB             0xE0E0E0

static int
n_pages (void)
{
  return MAX (1, (int) N.model->pages->len) + H.extra;
}

/* a page's cells; NULL for the extra page */
static GPtrArray *
page_cells (int p)
{
  return p >= 0 && p < (int) N.model->pages->len ? N.model->pages->pdata[p] : NULL;
}

/* the label's room: LABEL_HOME_MAX_DP in a column of the 5-column grid, and what this grid's columns are wider; a
 * tablet's, its grid's */
float
home_label_width (void)
{
  if (N.tablet)
    return dp ((N.W > N.H ? &TABLET_LAND : &TABLET_PORT)->label_max);
  float span = N.W - 2 * dp (WS_SIDE_DP);
  return dp (LABEL_HOME_MAX_DP) + span / N.model->cols - span / LABEL_REF_COLS;
}

/* a label's room (labels.h): the width above, or its cell's less 3 dp a side for a name that does not fit it; down to
 * 6 dp above the icon under it, and in the last row to 3 dp above the page dots; nothing until the home has its cells */
void
home_label_room (LabelRoom *r)
{
  *r = (LabelRoom) { 0 };
  if (H.cell_w <= 0 || H.icon <= 0)
    return;
  float ink = H.label_y - LABEL_CAP_HEIGHT * dp (N.tablet ? TAB_LABEL_SP : LABEL_SP);
  float last_icon = H.cell_y0 + (H.grows - 1) * H.cell_h + H.icon_top;
  float dots = H.dots_y - dp (PAGE_DOT_DP) / 2 - dp (3) - last_icon;
  r->narrow = home_label_width ();
  r->wide = MAX (r->narrow, H.cell_w - dp (6));
  r->baseline = H.label_y;
  r->depth = MIN (H.cell_h - dp (6), dots) - ink;
}

/* A tablet's: the columns and the dock's cells a pitch apart and centred, the rows a pitch apart from the first one's
 * height, the dock and the dots above the bottom */
static void
tablet_layout (void)
{
  const TabletGrid *g = H.tab = N.W > N.H ? &TABLET_LAND : &TABLET_PORT;
  H.cell_w = dp (g->pitch_x);
  H.cell_h = dp (g->pitch_y);
  /* a TV's: the phone's own cells as a landscape block (H.gcols × H.grows), at the landscape grid's pitch where it
   * fits between the sides and above the page dots, closer where there are more cells */
  if (N.external) {
    float room_w = N.W - 2 * dp (TV_SIDE_DP);
    float room_h = N.H - dp (g->dots_above_bottom) - dp (g->first_icon_top) - dp (TAB_CONTENT_DP) - dp (TV_DOTS_GAP_DP);
    H.cell_w = MIN (H.cell_w, floorf (room_w / H.gcols));
    if (H.grows > 1)
      H.cell_h = MIN (H.cell_h, floorf (room_h / (H.grows - 1)));
  }
  H.cell_x0 = roundf ((N.W - H.gcols * H.cell_w) / 2);
  H.dock_w = H.cell_w;
  H.dock_x0 = roundf ((N.W - N.model->dock_size * H.dock_w) / 2);
  H.icon = roundf (dp (N.icon_dp));
  H.label_y = H.icon + dp (TAB_LABEL_BASELINE_DP - TAB_ICON_DP);
  H.icon_top = floorf ((H.cell_h - dp (TAB_CONTENT_DP)) / 2);
  if (!N.labels)
    H.icon_top = floorf ((H.cell_h - H.icon) / 2);
  H.cell_y0 = roundf (dp (g->first_icon_top)) - H.icon_top;
  H.dock_icon_top = N.H - roundf (dp (g->dock_above_bottom)) - H.icon;
  H.dock_top = H.dock_icon_top - floorf ((dp (HOTSEAT_CELL_DP) - H.icon) / 2);
  H.dots_y = N.H - dp (g->dots_above_bottom);
}

/* a phone's: the columns across the whole width, the rows between the status bar and the dock */
static void
phone_layout (void)
{
  H.tab = NULL;
  H.cell_x0 = dp (WS_SIDE_DP);
  H.cell_w = (N.W - 2 * H.cell_x0) / N.model->cols;
  H.dock_x0 = H.cell_x0;
  H.dock_w = (N.W - 2 * H.cell_x0) / N.model->dock_size;
  H.cell_y0 = roundf (dp (STATUS_BAR_DP + WS_TOP_DP));
  float bottom = N.H - dp (HOTSEAT_DP) - dp (PAGE_IND_DP);
  H.cell_h = floorf ((bottom - H.cell_y0) / N.model->rows);
  /* the icon at its set size, as long as it fits its cells (its label under it, the press's 1.1 at its sides) and
   * the dock's */
  float label = dp (WS_CONTENT_DP - ICON_DP);
  float fit = MIN (MIN (H.cell_w, H.dock_w) / 1.1f, H.cell_h - (N.labels ? label : 0));
  H.icon = roundf (MIN (dp (N.icon_dp), fit));
  H.label_y = H.icon + dp (LABEL_BASELINE_DP - ICON_DP);
  /* icon, gap and label centred in the cell; without labels, the icon alone */
  H.icon_top = floorf ((H.cell_h - H.icon - (N.labels ? label : 0)) / 2);
  H.dock_top = N.H - dp (HOTSEAT_DP);
  H.dock_icon_top = H.dock_top + floorf ((dp (HOTSEAT_CELL_DP) - H.icon) / 2);
  H.dots_y = bottom + dp (PAGE_IND_DP) / 2;
}

void
home_layout (void)
{
  H.gcols = N.model->cols;
  H.grows = N.model->rows;
  if (N.external) {
    H.gcols = 2 * N.model->cols;
    H.grows = (N.model->rows + 1) / 2;
  }
  if (N.tablet)
    tablet_layout ();
  else
    phone_layout ();
  spongy_edge_init (&H.left, N.W);
  spongy_edge_init (&H.right, N.W);
  H.pitch = N.W + dp (PAGE_SPACING_DP);
  H.page = CLAMP (H.page, 0, n_pages () - 1);
  H.scroll = H.page * H.pitch;
  wl_schedule (N.wl);
}

/* ---- where things are ----------------------------------------------------------------------------------------- */

/* the icon box of a page's slot (the strip of pages: page p starts at x = p·pitch) */
static void
slot_rect (int page, int slot, float *x, float *y)
{
  int col = slot % H.gcols, row = slot / H.gcols;
  *x = roundf (page * H.pitch + H.cell_x0 + col * H.cell_w + (H.cell_w - H.icon) / 2);
  *y = roundf (H.cell_y0 + row * H.cell_h + H.icon_top);
}

/* px the Space look lowers the dock's icons by, onto its tray (never up) */
static float
dock_drop (void)
{
  if (wdraw_look () != WDRAW_LOOK_SPACE)
    return 0;
  float bottom = H.tab ? dp (TABLET_LAND.dock_above_bottom) : dp (TRAY_ICON_BOTTOM_DP);
  return MAX (0, roundf (N.H - bottom - (H.dock_icon_top + H.icon)));
}

static void
dock_rect (int slot, float *x, float *y)
{
  *x = roundf (H.dock_x0 + slot * H.dock_w + (H.dock_w - H.icon) / 2);
  *y = roundf (H.dock_icon_top + dock_drop ());
}

/* ---- the widgets ----------------------------------------------------------------------------------------------- */

/* the box of w × h cells from col, row of a page (the strip's coordinates); false where they make no rectangle (a
 * TV's grid, whose rows are two of the model's side by side) */
bool
home_span_box (int page, int col, int row, int w, int h, float r[4])
{
  int gc0 = col, gr0 = row, gw = w, gh = h;
  if (N.external) {
    /* the model's cells in reading order on the TV's grid: their bounds, and whether they fill them */
    int x0 = G_MAXINT, y0 = G_MAXINT, x1 = -1, y1 = -1;
    for (int rr = row; rr < row + h; rr++)
      for (int cc = col; cc < col + w; cc++) {
        int i = rr * N.model->cols + cc, gx = i % H.gcols, gy = i / H.gcols;
        x0 = MIN (x0, gx);
        y0 = MIN (y0, gy);
        x1 = MAX (x1, gx);
        y1 = MAX (y1, gy);
      }
    if ((x1 - x0 + 1) * (y1 - y0 + 1) != w * h)
      return false;
    gc0 = x0;
    gr0 = y0;
    gw = x1 - x0 + 1;
    gh = y1 - y0 + 1;
  }
  r[0] = page * H.pitch + H.cell_x0 + gc0 * H.cell_w;
  r[1] = H.cell_y0 + gr0 * H.cell_h;
  r[2] = gw * H.cell_w;
  r[3] = gh * H.cell_h;
  return true;
}

void
home_cell_size (float *w, float *h)
{
  *w = H.cell_w;
  *h = H.cell_h;
}

/* the cell (column, row of the model's grid) at x, y of a page (the strip's coordinates); false off its cells */
bool
home_cell_at (int page, float x, float y, int *col, int *row)
{
  float fx = (x - page * H.pitch - H.cell_x0) / H.cell_w, fy = (y - H.cell_y0) / H.cell_h;
  if (fx < 0 || fy < 0 || fx >= H.gcols || fy >= H.grows)
    return false;
  int i = (int) fy * H.gcols + (int) fx;
  *col = i % N.model->cols;
  *row = i / N.model->cols;
  return *row < N.model->rows;
}

/* the widget at x, y on the screen (the pages at rest), and its box on the screen */
ModelWidget *
home_widget_at (float x, float y, float r[4])
{
  int page = (int) floorf ((x + H.scroll) / H.pitch), col, row;
  if (!home_cell_at (page, x + H.scroll, y, &col, &row))
    return NULL;
  ModelWidget *w = model_widget_at (N.model, page, col, row);
  if (!w || !home_span_box (page, w->col, w->row, w->w, w->h, r))
    return NULL;
  r[0] -= H.scroll;
  return w;
}

/* the widget's app, its window growing out of the widget */
void
home_open_widget (ModelWidget *w, const float r[4])
{
  const WidgetInfo *info = widget_info (w->kind);
  Tile *t = info ? tiles_get (info->app) : NULL;
  if (t)
    tile_launch_rect (t, r[0], r[1], r[2], r[3]);
}

static void
draw_widgets (int page)
{
  for (guint i = 0; i < N.model->widgets->len; i++) {
    ModelWidget *w = N.model->widgets->pdata[i];
    if (w->page != page || wedit_hides (w))
      continue;
    int col = w->col, row = w->row, ww = w->w, hh = w->h;
    float r[4];
    wedit_span (w, &col, &row, &ww, &hh);
    if (home_span_box (page, col, row, ww, hh, r))
      wdraw (w->id, w->kind, w->style, r[0], r[1], r[2], r[3], 1);
  }
}

Tile *
home_tile_at (float x, float y, float *ix, float *iy, ModelPos *pos)
{
  for (guint i = 0; i < N.model->dock->len; i++) {
    float rx, ry;
    dock_rect (i, &rx, &ry);
    float top = H.dock_top + dock_drop ();
    if (x >= rx - (H.dock_w - H.icon) / 2 && x < rx + H.icon + (H.dock_w - H.icon) / 2 && y >= top &&
        y < top + dp (HOTSEAT_CELL_DP)) {
      *ix = rx;
      *iy = ry;
      *pos = (ModelPos) { i, -1, -1 };
      return tiles_get (N.model->dock->pdata[i]);
    }
  }
  int page = (int) floorf ((x + H.scroll) / H.pitch);
  GPtrArray *items = page_cells (page);
  for (guint i = 0; items && i < items->len; i++) {
    float rx, ry;
    slot_rect (page, i, &rx, &ry);
    rx -= H.scroll;
    /* the icon and its label (its second line too), with a margin around them for the finger */
    Tile *t = tiles_get (items->pdata[i]);
    float h = N.labels ? H.label_y : H.icon;
    if (N.labels && t && t->label.layout)
      h = MAX (h, t->label.top + text_layout_height (t->label.layout) - dp (8));
    if (x >= rx - dp (8) && x < rx + H.icon + dp (8) && y >= ry - dp (8) && y < ry + h + dp (8)) {
      *ix = rx;
      *iy = ry;
      *pos = (ModelPos) { -1, page, i };
      return t;
    }
  }
  return NULL;
}

void
home_model_changed (void)
{
  H.page = CLAMP (H.page, 0, n_pages () - 1);
  if (!H.snapping && !H.dragging)
    H.scroll = H.page * H.pitch;
  nav_icons_changed ();
  wl_schedule (N.wl);
}

bool
home_icon_rect (const char *id, float r[4])
{
  for (guint i = 0; i < N.model->dock->len; i++)
    if (!g_strcmp0 (N.model->dock->pdata[i], id)) {
      dock_rect (i, &r[0], &r[1]);
      r[2] = r[3] = H.icon;
      return true;
    }
  GPtrArray *items = page_cells (H.page);
  for (guint i = 0; items && i < items->len; i++)
    if (!g_strcmp0 (items->pdata[i], id)) {
      /* where it rests once the page has settled: the shell reads this 100 ms after a swipe, mid-snap */
      slot_rect (H.page, i, &r[0], &r[1]);
      r[0] -= H.page * H.pitch;
      r[2] = r[3] = H.icon;
      return true;
    }
  return false;
}

/* ---- drawing -------------------------------------------------------------------------------------------------- */

static void draw_focus (void);
static Tile *focus_tile (void);

/* the box an icon at x, y takes with its label (a TV's hover and keyboard focus): as wide as its label's room, and as
 * deep as its lines where they go lower than one line's */
static void
cell_box (Tile *t, float x, float y, bool label, float r[4])
{
  bool l = label && N.labels;
  float w = l ? MAX (H.icon, t && t->label.layout ? t->label.room : home_label_width ()) : H.icon;
  r[0] = x + H.icon / 2 - w / 2;
  r[1] = y;
  r[2] = w;
  r[3] = l ? H.label_y + dp (6) : H.icon;
  if (l && t && t->label.layout)
    r[3] = MAX (r[3], t->label.top + text_layout_height (t->label.layout) + dp (2));
}

static void
draw_icon_and_label (Tile *t, float x, float y, bool label)
{
  if (!t)
    return;
  if (t == N.hover) {
    float r[4];
    cell_box (t, x, y, label, r);
    tile_hover_draw (r[0], r[1], r[2], r[3]);
  }
  tile_draw_icon (t, x, y, H.icon, 1);
  if (label && N.labels)
    label_draw (t->label.layout, x + H.icon / 2 - t->label.room / 2, y + t->label.top, (GfxColor) { 1, 1, 1, 1 },
                true);
}

static void
draw_dots (float spring)
{
  int n = n_pages ();
  if (n < 2)
    return;
  float d = dp (PAGE_DOT_DP), pitch = d + dp (PAGE_DOT_GAP_DP);
  float x0 = N.W / 2 - (n * pitch - dp (PAGE_DOT_GAP_DP)) / 2;
  float y = H.dots_y + (H.dock_top - dp (DOTS_SPRING_DP) - H.dots_y) * spring;
  for (int i = 0; i < n; i++)
    gfx_rect (x0 + i * pitch, y - d / 2, d, d, d / 2, (GfxColor) { 1, 1, 1, 0.5f });
  float at = CLAMP (H.scroll / H.pitch, 0, n - 1);
  gfx_rect (x0 + at * pitch, y - d / 2, d, d, d / 2, (GfxColor) { 1, 1, 1, 1 });
}

/* a page's cell area: its cells and its padding */
static void
card_rect (int page, float r[4])
{
  r[0] = page * H.pitch;
  r[1] = H.cell_y0 - dp (CARD_PAD_TOP_DP);
  r[2] = N.W;
  r[3] = H.grows * H.cell_h + dp (CARD_PAD_TOP_DP + CARD_PAD_BOTTOM_DP);
}

/* the spring-loaded transform now: the strip scaled by S about the workspace's centre, then moved TY down */
static void
spring (float *S, float *TY)
{
  float q = drag_spring ();
  *S = 1;
  *TY = 0;
  if (q <= 0)
    return;
  float card[4];
  card_rect (0, card);
  float to_top = roundf (dp (N.status_dp + SPRING_TOP_DP)), to_bottom = H.dock_top - dp (SPRING_BOTTOM_DP);
  float s = MIN (1, (to_bottom - to_top) / card[3]);
  if (s * N.W > N.W - 2 * dp (SPRING_SIDE_DP))
    s = (N.W - 2 * dp (SPRING_SIDE_DP)) / N.W;
  float P = N.H / 2.0f;
  *S = 1 + (s - 1) * q;
  *TY = (to_top - (P + (card[1] - P) * s)) * q;
}

/* where a cell's icon is drawn now, false where it is not (none, or dragged away) */
static bool
cell_place (int page, int i, const char *id, float *px, float *py)
{
  if (!id || drag_hides (page, i))
    return false;
  float x, y, dx = 0, dy = 0;
  if (page < 0)
    dock_rect (i, &x, &y);
  else
    slot_rect (page, i, &x, &y);
  drag_offset (page, i, &dx, &dy);
  if (page >= 0) {
    float wx, wy;
    wedit_offset (page, i, &wx, &wy);
    dx += wx;
    dy += wy;
  }
  *px = x + dx;
  *py = y + dy;
  return true;
}

static void
draw_cell (int page, int i, const char *id, bool label)
{
  float x, y;
  if (cell_place (page, i, id, &x, &y))
    draw_icon_and_label (tiles_get (id), x, y, label);
}

/* the Space look's dock tray: a phone's nearly across the width, a tablet's under its apps, centred; the icons' feet on
 * its top face a little behind its middle, as the Space mock-ups' tray has them. False: no apps in the dock */
static bool
tray_place (Tray *t)
{
  int first = -1, last = -1;
  for (guint i = 0; i < N.model->dock->len; i++)
    if (N.model->dock->pdata[i]) {
      first = first < 0 ? (int) i : first;
      last = i;
    }
  if (first < 0)
    return false;
  float s = H.icon, foot = H.dock_icon_top + dock_drop () + s;
  t->icon = s;
  t->front = roundf (foot + 0.24f * s);
  t->back = roundf (t->front - 0.55f * s);
  t->face = MAX (roundf (dp (4)), roundf (0.1f * s));
  if (H.tab) {
    /* centred as the dock's cells are, as wide as its apps on the wider side need */
    float mid = H.dock_x0 + N.model->dock_size * H.dock_w / 2;
    float half = MAX (mid - (H.dock_x0 + first * H.dock_w + (H.dock_w - s) / 2),
                      H.dock_x0 + last * H.dock_w + (H.dock_w + s) / 2 - mid) + 0.3f * s;
    t->l = roundf (mid - half);
    t->r = roundf (mid + half);
  } else {
    t->l = roundf (dp (TRAY_SIDE_DP));
    t->r = N.W - t->l;
  }
  return true;
}

/* the Space look's dock tray, its icons' reflections and their shadows on it */
static void
draw_dock_tray (void)
{
  if (wdraw_look () != WDRAW_LOOK_SPACE || !N.model->dock->len) {
    tray_forget ();
    return;
  }
  Tray t;
  if (!tray_place (&t))
    return;
  tray_draw (&t);
  for (guint i = 0; i < N.model->dock->len; i++) {
    float x, y;
    if (cell_place (-1, i, N.model->dock->pdata[i], &x, &y))
      tray_draw_icon (&t, tiles_get (N.model->dock->pdata[i]), x, y);
  }
}

void
home_draw (float content_scale)
{
  float S, TY, q = drag_spring ();
  spring (&S, &TY);
  gfx_save ();
  if (content_scale != 1)
    gfx_scale (content_scale, content_scale, N.W / 2.0f, N.H / 2.0f);
  /* shrunk, the neighbours show at the sides */
  float at = H.scroll / H.pitch;
  int first = MAX (0, (int) floorf (at) - (q > 0)), last = MIN (n_pages () - 1, (int) ceilf (at) + (q > 0));
  gfx_save ();
  if (q > 0) {
    gfx_translate (0, TY);
    gfx_scale (S, S, N.W / 2.0f, N.H / 2.0f);
  }
  gfx_translate (-H.scroll, 0);
  int over = drag_over_page ();
  for (int p = first; p <= last; p++) {
    if (q > 0) {
      float r[4];
      card_rect (p, r);
      gfx_rect (r[0], r[1], r[2], r[3], dp (CARD_RADIUS_DP), GFX_RGBA (CARD_RGB, CARD_FILL_ALPHA * q));
      if (p == over)
        gfx_ring (r[0], r[1], r[2], r[3], dp (CARD_RADIUS_DP), dp (CARD_STROKE_DP), GFX_RGBA (CARD_RGB, q));
    }
    draw_widgets (p);
    GPtrArray *items = page_cells (p);
    for (guint i = 0; items && i < items->len; i++)
      draw_cell (p, i, items->pdata[i], true);
    drag_draw_cells (p);
    wedit_draw_page (p);
  }
  gfx_restore ();
  draw_dots (q);
  draw_dock_tray ();
  for (guint i = 0; i < N.model->dock->len; i++)
    draw_cell (-1, i, N.model->dock->pdata[i], false);
  drag_draw_cells (-1);
  gfx_restore ();
  draw_focus ();
}

/* ---- for a drag ----------------------------------------------------------------------------------------------- */

void
home_to_screen (float x, float y, float *sx, float *sy)
{
  float S, TY, P = N.H / 2.0f;
  spring (&S, &TY);
  *sx = N.W / 2.0f + (x - H.scroll - N.W / 2.0f) * S;
  *sy = P + (y - P) * S + TY;
}

void
home_from_screen (float sx, float sy, float *x, float *y)
{
  float S, TY, P = N.H / 2.0f;
  spring (&S, &TY);
  *x = N.W / 2.0f + (sx - N.W / 2.0f) / S + H.scroll;
  *y = P + (sy - TY - P) / S;
}

float
home_spring_scale (void)
{
  float S, TY;
  spring (&S, &TY);
  return S;
}

float
home_icon_size (void)
{
  return H.icon;
}

int
home_n_pages (void)
{
  return n_pages ();
}

int
home_page (void)
{
  return H.page;
}

bool
home_snapping (void)
{
  return H.snapping;
}

bool
home_dragging (void)
{
  return H.dragging;
}

void
home_set_extra_page (bool on)
{
  H.extra = on;
  wl_schedule (N.wl);
}

int
home_page_at (float x)
{
  return (int) floorf (x / H.pitch);
}

void
home_card (int page, float r[4])
{
  card_rect (page, r);
}

int
home_cells (int page)
{
  return page < 0 ? N.model->dock_size : model_capacity (N.model, page);
}

/* the grid as it is shown: the model's, a TV's twice as wide and half as tall */
void
home_grid (int *cols, int *rows)
{
  *cols = H.gcols;
  *rows = H.grows;
}

void
home_cell_grid (int page, int index, int *col, int *row)
{
  *col = page < 0 ? index : index % H.gcols;
  *row = page < 0 ? 0 : index / H.gcols;
}

void
home_cell_box (int page, int index, float r[4])
{
  int col, row;
  home_cell_grid (page, index, &col, &row);
  if (page < 0) {
    r[0] = H.dock_x0 + col * H.dock_w;
    r[1] = H.dock_top + dock_drop ();
    r[2] = H.dock_w;
    r[3] = dp (HOTSEAT_CELL_DP);
    return;
  }
  r[0] = page * H.pitch + H.cell_x0 + col * H.cell_w;
  r[1] = H.cell_y0 + row * H.cell_h;
  r[2] = H.cell_w;
  r[3] = H.cell_h;
}

void
home_icon_pos (int page, int index, float *x, float *y)
{
  if (page < 0)
    dock_rect (index, x, y);
  else
    slot_rect (page, index, x, y);
}

int
home_cell_nearest (int page, float x, float y)
{
  int cols = H.gcols;
  int col = CLAMP ((int) floorf ((x - page * H.pitch - H.cell_x0) / H.cell_w), 0, cols - 1);
  int row = CLAMP ((int) floorf ((y - H.cell_y0) / H.cell_h), 0, H.grows - 1);
  return row * cols + col;
}

bool
home_in_dock (float sx, float sy)
{
  return sy >= H.dock_top && sy < N.H - dp (NAV_GESTURE_DP) && sx >= H.dock_x0 &&
         sx < H.dock_x0 + N.model->dock_size * H.dock_w;
}

/* page p's left edge in the strip */
float
home_page_left (int page)
{
  return page * H.pitch;
}

float
home_dock_top (void)
{
  return H.dock_top;
}

int
home_dock_nearest (float sx)
{
  return CLAMP ((int) floorf ((sx - H.dock_x0) / H.dock_w), 0, N.model->dock_size - 1);
}

/* the drag is over: the extra page goes, and so does any page it emptied, the one on show staying on show */
void
home_tidy_pages (void)
{
  int before = 0;
  for (int p = 1; p < H.page && p < (int) N.model->pages->len; p++)
    before += model_page_empty (N.model, p);
  H.extra = false;
  model_tidy (N.model);
  H.page -= before;
  H.scroll -= before * H.pitch;
  H.snap_from -= before * H.pitch;
  H.snap_to -= before * H.pitch;
  home_model_changed ();
}

/* ---- paging --------------------------------------------------------------------------------------------------- */

static void
snap_to (int page, float velocity)
{
  page = CLAMP (page, 0, n_pages () - 1);
  float to = page * H.pitch, delta = to - H.scroll;
  if (page != H.page)
    nav_icons_changed ();
  H.page = page;
  if (fabsf (delta) < 0.5f) {
    H.scroll = to;
    H.snapping = false;
    return;
  }
  double ms = SNAP_MS;
  float v = fabsf (velocity);
  if (v >= dp (MIN_FLING_DP)) {
    /* snapToPageWithVelocity: the distance through a sine so a short swipe isn't slow */
    float r = MIN (1, fabsf (delta) / N.W);
    float dist = N.W / 2.0f + N.W / 2.0f * sinf ((r - 0.5f) * 0.3f * (float) G_PI / 2);
    ms = 4 * lroundf (1000 * dist / MAX (dp (MIN_SNAP_DP), v));
  }
  H.snapping = true;
  H.snap_t0 = N.now;
  H.snap_ms = ms;
  H.snap_from = H.scroll;
  H.snap_to = to;
  wl_schedule (N.wl);
}

bool
home_frame (void)
{
  bool more = false;
  if (H.snapping) {
    float t = CLAMP ((N.now - H.snap_t0) / H.snap_ms, 0, 1);
    H.scroll = H.snap_from + (H.snap_to - H.snap_from) * spongy_curve (SPONGY_DECELERATE_QUINT, t);
    H.snapping = t < 1;
    more |= H.snapping;
  }
  bool a = false, b = false;
  H.stretch = spongy_edge_frame (&H.left, N.now, false, &a) + spongy_edge_frame (&H.right, N.now, true, &b);
  return more || a || b || press_animating ();
}

float
home_stretch (void)
{
  return H.stretch;
}

bool
home_touch_down (float x, float y, double t)
{
  H.down = true;
  H.dragging = H.vertical = H.gave_up = false;
  H.down_x = H.last_x = x;
  H.down_y = y;
  spongy_velocity_clear (&H.vel);
  spongy_velocity_add (&H.vel, t, x, y);
  /* a finger stops a snap where it is, and catches a receding stretch */
  if (H.snapping) {
    H.snapping = false;
    H.dragging = true;
  }
  H.scroll_down = H.scroll;
  if (!spongy_edge_is_finished (&H.left))
    spongy_edge_pull_distance (&H.left, 0, t);
  if (!spongy_edge_is_finished (&H.right))
    spongy_edge_pull_distance (&H.right, 0, t);
  return true;
}

void
home_touch_move (float x, float y, double t, bool *vertical)
{
  *vertical = false;
  if (!H.down || H.gave_up)
    return;
  spongy_velocity_add (&H.vel, t, x, y);
  float dx = x - H.down_x, dy = y - H.down_y;
  if (!H.dragging) {
    float adx = fabsf (dx), ady = fabsf (dy);
    if (ady > dp (TOUCH_SLOP_DP) && ady > adx) {
      /* up: the drawer; down: the shade (the shell's) */
      H.gave_up = true;
      *vertical = true;
      return;
    }
    double angle = atan2 (ady, adx);
    if (angle > MAX_ANGLE)
      return;
    float slop = dp (PAGING_SLOP_DP);
    if (angle > DAMP_ANGLE)
      slop *= 1 + 4 * sqrtf ((angle - DAMP_ANGLE) / DAMP_ANGLE);
    if (adx <= slop)
      return;
    H.dragging = true;
    H.last_x = x;
    press_up ();
    return;
  }
  float delta = H.last_x - x;
  H.last_x = x;
  float max = (n_pages () - 1) * H.pitch;
  float next = H.scroll + delta;
  /* a stretch showing shrinks first when the finger goes back */
  if (!spongy_edge_is_finished (&H.left) && delta > 0) {
    float took = spongy_edge_pull_distance (&H.left, -delta / N.W, t);
    next = H.scroll + delta + took * N.W;
  } else if (!spongy_edge_is_finished (&H.right) && delta < 0) {
    float took = spongy_edge_pull_distance (&H.right, delta / N.W, t);
    next = H.scroll + delta - took * N.W;
  }
  if (next < 0) {
    spongy_edge_pull_distance (&H.left, -next / N.W, t);
    next = 0;
  } else if (next > max) {
    spongy_edge_pull_distance (&H.right, (next - max) / N.W, t);
    next = max;
  }
  H.scroll = next;
  wl_schedule (N.wl);
}

void
home_touch_up (float x, float y, double t)
{
  if (!H.down)
    return;
  H.down = false;
  spongy_edge_release (&H.left, t);
  spongy_edge_release (&H.right, t);
  if (!H.dragging) {
    if (H.scroll != H.page * H.pitch)
      snap_to (lroundf (H.scroll / H.pitch), 0);
    return;
  }
  H.dragging = false;
  float vx, vy;
  spongy_velocity_get (&H.vel, t, &vx, &vy);
  vx = CLAMP (vx, -dp (8000), dp (8000));
  float delta = x - H.down_x;
  int page = (int) floorf (H.scroll_down / H.pitch + 0.5f);
  bool fling = fabsf (delta) > dp (PAGING_SLOP_DP) && fabsf (vx) > dp (FLING_PX_S_DP);
  bool significant = fabsf (delta) > N.W * SIGNIFICANT_MOVE;
  if ((significant && !fling && delta > 0) || (fling && vx > 0))
    snap_to (page - 1, vx);
  else if ((significant && !fling && delta < 0) || (fling && vx < 0))
    snap_to (page + 1, vx);
  else
    snap_to (lroundf (H.scroll / H.pitch), 0);
  wl_schedule (N.wl);
}

void
home_touch_cancel (double t)
{
  H.down = false;
  H.dragging = false;
  spongy_edge_release (&H.left, t);
  spongy_edge_release (&H.right, t);
  snap_to (lroundf (H.scroll / H.pitch), 0);
}

/* a drag waiting at a neighbouring page: there, on the scroller's 750 ms (or `ms`) */
void
home_snap (int page, double ms)
{
  snap_to (page, 0);
  if (H.snapping && ms > 0)
    H.snap_ms = ms;
}

/* ---- a TV's keyboard ------------------------------------------------------------------------------------------- */

/* the apps the arrows go over: a page's icons and widgets and the dock's icons, at their icons' (or the widgets')
 * centres on screen (the page at rest) */
typedef struct {
  bool  dock;
  int   index;
  const char *widget;
  float x, y;
} Cell;

#define MAX_CELLS (16 * 16 + 16)

static int
focus_cells (int page, bool dock, Cell *out)
{
  int n = 0;
  GPtrArray *cells = page_cells (page);
  for (guint i = 0; cells && i < cells->len && n < MAX_CELLS; i++)
    if (cells->pdata[i] && tiles_get (cells->pdata[i])) {
      float x, y;
      slot_rect (page, i, &x, &y);
      out[n++] = (Cell) { false, i, NULL, x - page * H.pitch + H.icon / 2, y + H.icon / 2 };
    }
  for (guint i = 0; i < N.model->widgets->len && n < MAX_CELLS; i++) {
    ModelWidget *w = N.model->widgets->pdata[i];
    float r[4];
    if (w->page == page && home_span_box (page, w->col, w->row, w->w, w->h, r))
      out[n++] = (Cell) { false, -1, w->id, r[0] - page * H.pitch + r[2] / 2, r[1] + r[3] / 2 };
  }
  for (guint i = 0; dock && i < N.model->dock->len && n < MAX_CELLS; i++)
    if (N.model->dock->pdata[i] && tiles_get (N.model->dock->pdata[i])) {
      float x, y;
      dock_rect (i, &x, &y);
      out[n++] = (Cell) { true, i, NULL, x + H.icon / 2, y + H.icon / 2 };
    }
  return n;
}

static ModelWidget *
focus_widget (void)
{
  ModelWidget *w = H.focus_widget ? model_widget_find (N.model, H.focus_widget) : NULL;
  return w && w->page == H.page ? w : NULL;
}

static void
focus_set (const Cell *c)
{
  H.focus_dock = c->dock;
  H.focus_index = c->index;
  g_free (H.focus_widget);
  H.focus_widget = g_strdup (c->widget);
}

static void
focus_box (float r[4])
{
  float x, y;
  ModelWidget *w = focus_widget ();
  if (w && home_span_box (H.page, w->col, w->row, w->w, w->h, r)) {
    r[0] -= H.page * H.pitch;
    return;
  }
  if (H.focus_dock) {
    dock_rect (H.focus_index, &x, &y);
  } else {
    slot_rect (H.page, H.focus_index, &x, &y);
    x -= H.page * H.pitch;
  }
  cell_box (focus_tile (), x, y, !H.focus_dock, r);
}

static Tile *
focus_tile (void)
{
  if (H.focus_widget)
    return NULL;
  GPtrArray *cells = H.focus_dock ? N.model->dock : page_cells (H.page);
  if (!cells || H.focus_index < 0 || H.focus_index >= (int) cells->len || !cells->pdata[H.focus_index])
    return NULL;
  return tiles_get (cells->pdata[H.focus_index]);
}

/* the focus is on something: an app, or a widget */
static bool
focus_valid (void)
{
  return focus_tile () || focus_widget ();
}

static void
draw_focus (void)
{
  if (!H.focus || H.snapping || H.dragging || drawer_progress () > 0 || !focus_valid ())
    return;
  float r[4], pad = dp (FOCUS_PAD_DP);
  focus_box (r);
  gfx_ring (r[0] - pad, r[1] - pad, r[2] + 2 * pad, r[3] + 2 * pad, dp (16), dp (FOCUS_RING_DP),
            GFX_RGBA (FOCUS_RGB, 0.9f));
}

void
home_focus_off (void)
{
  if (!H.focus)
    return;
  H.focus = false;
  wl_schedule (N.wl);
}

/* the focus on the app nearest to x, y on a page (and the dock with it), weighing the distance across y twice: false
 * when there is none */
static bool
focus_nearest (int page, bool dock, float x, float y)
{
  Cell cells[MAX_CELLS];
  int n = focus_cells (page, dock, cells), best = -1;
  float best_score = 0;
  for (int i = 0; i < n; i++) {
    float score = fabsf (cells[i].x - x) + 2 * fabsf (cells[i].y - y);
    if (best < 0 || score < best_score) {
      best = i;
      best_score = score;
    }
  }
  if (best < 0)
    return false;
  H.focus = true;
  focus_set (&cells[best]);
  return true;
}

/* the next app from the focus in a direction (dx, dy one of ±1, 0): along it, the nearest, a step across counting
 * twice; past a page's side, the next page's nearest app at that side */
static void
focus_move (int dx, int dy)
{
  float r[4];
  focus_box (r);
  float cx = r[0] + r[2] / 2, cy = focus_widget () ? r[1] + r[3] / 2 : r[1] + H.icon / 2;
  Cell cells[MAX_CELLS];
  int n = focus_cells (H.page, true, cells), best = -1;
  float best_score = 0;
  for (int i = 0; i < n; i++) {
    float along = (cells[i].x - cx) * dx + (cells[i].y - cy) * dy;
    float across = fabsf ((cells[i].x - cx) * dy) + fabsf ((cells[i].y - cy) * dx);
    if (along < 1)
      continue;
    float score = along + 2 * across;
    if (best < 0 || score < best_score) {
      best = i;
      best_score = score;
    }
  }
  if (best >= 0) {
    focus_set (&cells[best]);
    return;
  }
  /* (the dock is the same on every page: its ends turn none) */
  int to = H.page + dx;
  if (!dx || H.focus_dock || to < 0 || to >= n_pages ())
    return;
  /* into the next page from its side, at the same height */
  if (focus_nearest (to, false, dx > 0 ? 0 : N.W, cy))
    snap_to (to, 0);
}

bool
home_focus_key (guint32 keysym)
{
  switch (keysym) {
  case XKB_KEY_Page_Up:
  case XKB_KEY_Page_Down: {
    int page = CLAMP (H.page + (keysym == XKB_KEY_Page_Down ? 1 : -1), 0, n_pages () - 1);
    if (page != H.page) {
      snap_to (page, 0);
      if (H.focus && !H.focus_dock && !focus_nearest (page, false, 0, 0))
        focus_nearest (page, true, 0, 0);
    }
    wl_schedule (N.wl);
    return true;
  }
  case XKB_KEY_Return:
  case XKB_KEY_KP_Enter:
  case XKB_KEY_space: {
    Tile *t = H.focus ? focus_tile () : NULL;
    ModelWidget *w = H.focus ? focus_widget () : NULL;
    float r[4];
    if (t || w)
      focus_box (r);
    if (t)
      tile_launch (t, r[0] + r[2] / 2 - H.icon / 2, r[1], H.icon, false);
    else if (w)
      home_open_widget (w, r);             /* a widget: its app, as a tap on it */
    return t || w;
  }
  case XKB_KEY_Left:
    if (H.focus && focus_valid ())
      focus_move (-1, 0);
    break;
  case XKB_KEY_Right:
    if (H.focus && focus_valid ())
      focus_move (1, 0);
    break;
  case XKB_KEY_Up:
    if (H.focus && focus_valid ())
      focus_move (0, -1);
    break;
  case XKB_KEY_Down:
    if (H.focus && focus_valid ())
      focus_move (0, 1);
    break;
  default:
    return false;
  }
  /* the first arrow shows the focus, on the page's first app or widget (the dock's without one) */
  if (!H.focus || !focus_valid ()) {
    H.focus = focus_nearest (H.page, false, 0, 0) || focus_nearest (H.page, true, 0, 0);
  }
  wl_schedule (N.wl);
  return true;
}
