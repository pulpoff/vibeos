/* What sits where on the home screen: the dock, the pages' icons and the widgets, kept in
 * ~/.config/vibeos-launcher/layout.json. */
#pragma once

#include <glib.h>

/* the grid a layout file without "columns" and "rows" was made for: 5 × 5, the only one before the
 * grid was a setting (and the one the shipped default layout is laid out on) */
#define MODEL_LEGACY_COLS 5
#define MODEL_LEGACY_ROWS 5
/* the layout file's version: 2 has the widgets; one without "version" is 1, whose first page's cells start after
 * the clock row (the clock was the launcher's own then, across the first page's top row) */
#define MODEL_VERSION     2

/* one icon's place: dock >= 0 for a dock slot, else page/index on the home pages */
typedef struct {
  int dock;
  int page;
  int index;
} ModelPos;

#define MODEL_POS_NONE ((ModelPos) { -1, -1, -1 })

/* a widget on a page: w × h cells from column col and row row */
typedef struct {
  char *id;               /* "w1", "w2"…: one of its own in the layout */
  char *kind;             /* widgets.h */
  char *style;            /* NULL: the kind's first */
  int   page, col, row, w, h;
} ModelWidget;

typedef struct {
  int        cols, rows, dock_size;   /* the pages' grid: a page's index i is row i / cols, column i % cols */
  GPtrArray *dock;        /* char* desktop ids, NULL for an empty slot; none empty at the end */
  GPtrArray *pages;       /* GPtrArray* of char* desktop ids, the same way; a cell under a widget is NULL */
  GPtrArray *widgets;     /* ModelWidget*, in the order they were added */
  int        next_widget; /* the next id's number */
  GHashTable *hidden;     /* ids taken off the home screen (still in the drawer) */
} Model;

Model *model_new        (int cols, int rows, int dock_size);
/* nothing is written from now on, by any model (a TV's launcher: the phone's is the layout's only editor) */
void      model_set_read_only (void);
void      model_free       (Model *self);
int       model_per_page   (Model *self);
int       model_capacity   (Model *self, int page);
/* Another grid (Settings' Home screen grid): the pages are laid out on it again (model.c) */
void      model_set_grid   (Model *self, int cols, int rows);
void      model_set_hidden (Model *self, char **hidden);
void      model_load       (Model *self, GHashTable *apps);
/* the user's layout file is there, from before the grid was a setting (no "columns" in it) */
gboolean  model_layout_predates_grid (void);
gboolean  model_reconcile  (Model *self, GHashTable *apps);
gboolean  model_on_home    (Model *self, const char *id);
gboolean  model_remove_one (Model *self, const char *id, ModelPos from);
/* Remove undone: `id` back at `pos` (a dock slot, or a page's cell), the page first put back where it was when
 * `page_dropped` (model_tidy took it out, the icon having left it empty), the widgets from there on one page further.
 * Where its place has been taken since (an icon in it, a widget over it), the page's first free cell, else the first
 * free one after it. Where it went. (Its app is not taken out of `hidden` here.) */
ModelPos  model_restore    (Model *self, const char *id, ModelPos pos, gboolean page_dropped);
void      model_add_shortcut (Model *self, const char *id);
GPtrArray *model_cells     (Model *self, ModelPos pos);     /* the dock's or pos.page's cells, NULL past the last */
const char *model_at       (Model *self, ModelPos pos);     /* the id in a cell, NULL when it is empty */
/* A drag's drop: `id` leaves `from` (unless it is a copy, from the drawer), and the dock (page < 0) or the page
 * gets these n cells (NULL = empty), the dropped icon among them. */
void      model_drop       (Model *self, const char *id, ModelPos from, gboolean copy, int page, char **cells, int n);
void      model_tidy       (Model *self);              /* the pages a drag left empty go (a drop keeps them) */
gboolean  model_page_empty (Model *self, int page);    /* no icon and no widget on it: model_tidy takes it away */
void      model_save       (Model *self);

/* ---- widgets ---------------------------------------------------------------------------------------------------- */

ModelWidget *model_widget_find (Model *self, const char *id);
/* the widget over a page's cell, or NULL */
ModelWidget *model_widget_at   (Model *self, int page, int col, int row);
gboolean     model_covered     (Model *self, int page, int index);     /* a page's cell under a widget */
/* w × h cells from col, row of the page: inside the grid and over no widget but `except` */
gboolean     model_widget_fits (Model *self, int page, int col, int row, int w, int h, const ModelWidget *except);
/* Room made there for a widget (`except`: the one moving, whose own cells count as free): to[i] is the cell the icon
 * in the page's cell i goes to, i itself when it stays (n = model_per_page cells). Each icon under it goes to the free
 * cell nearest it (no icon, no widget, outside the widget). FALSE: the page has too few free cells for them. */
gboolean     model_widget_displace (Model *self, int page, int col, int row, int w, int h, const ModelWidget *except,
                                    int *to);
/* A widget put there, the icons under it moved aside as model_widget_displace has them (those the page has no room
 * for: to the first free cells from the next page on); a page past the last is added */
ModelWidget *model_widget_add  (Model *self, const char *kind, const char *style, int page, int col, int row, int w,
                                int h);
void         model_widget_move (Model *self, ModelWidget *widget, int page, int col, int row, int w, int h);
void         model_widget_remove (Model *self, ModelWidget *widget);
void         model_widget_set_style (Model *self, ModelWidget *widget, const char *style);
/* the first place from page `from` on where w × h cells hold no icon and no widget, top to bottom, then left to right;
 * FALSE when there is none (the page after the last has room) */
gboolean     model_widget_room (Model *self, int w, int h, int from, int *page, int *col, int *row);
