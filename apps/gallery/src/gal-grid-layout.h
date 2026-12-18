/* gal-grid-layout: where the photo grid puts its day headers and its tiles, as plain arithmetic (no widgets), so that
 * the grid only makes the widgets on screen and knows every position exactly, scrolling far or not.
 *
 * The columns fill the width: as many tiles of at least the target size as fit, with the margins and gaps between
 * them, then each tile grown to share the leftover (LineageOS's gallery: 96 dp tiles, 8 dp gaps, 12 dp margins, so
 * 4 columns on a phone and more on a turned phone or a tablet). With headers, each day starts a new row under its
 * header. No GTK. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

typedef enum {
  GAL_LINE_HEADER,
  GAL_LINE_ROW,
} GalLineKind;

typedef struct {
  GalLineKind kind;
  double      y, height;
  int         first, count;   /* a row's items; a header's group's first item and the group's size */
} GalLine;

typedef struct {
  /* set before gal_grid_layout_build */
  double target;              /* the least tile size */
  double gap, margin;         /* between tiles, and at the sides */
  double header_height;
  double top, bottom;         /* space above the first line and under the last */
  int    min_columns, max_columns;
  /* the result */
  int    columns;
  double tile;
  double height;              /* everything */
  GArray *lines;              /* GalLine */
} GalGridLayout;

void gal_grid_layout_init  (GalGridLayout *l);
void gal_grid_layout_clear (GalGridLayout *l);
/* the columns and the tile size for a width */
void gal_grid_layout_columns (const GalGridLayout *l, double width, int *columns, double *tile);
/* lays out `n` items 'width' wide; `groups` (n day keys, the items in order) starts a header at each change, or with
 * NULL there are no headers */
void gal_grid_layout_build (GalGridLayout *l, double width, const int *groups, int n);
/* the first line that reaches below `y` (a binary search) */
guint gal_grid_layout_line_at (const GalGridLayout *l, double y);
/* an item's box; FALSE for an index out of range */
gboolean gal_grid_layout_item_rect (const GalGridLayout *l, int index, double *x, double *y, double *w, double *h);
/* the item at (x, y), or -1 (a header, a gap, the margins) */
int gal_grid_layout_item_at (const GalGridLayout *l, double x, double y);
/* the line an item is on */
guint gal_grid_layout_line_of (const GalGridLayout *l, int index);

G_END_DECLS
