/* NtGrid: the notes in a staggered grid, as the main screen shows them. Each card goes into the column that ends
 * highest so far (the leftmost of those that end level), so cards of different heights pack without rows. A header
 * ("Pinned", "Others") spans every column, below the lowest card before it.
 *
 * The columns follow the width: two on a phone, more on a wider window, each at least NT_GRID_MIN_COLUMN wide. In
 * the list view there is one column, at most NT_GRID_LIST_WIDTH wide, in the middle. It lays out again as the
 * window is resized (a tablet's window mode included), never asking for more than a phone's width. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define NT_GRID_MIN_COLUMN 180
#define NT_GRID_TABLET_COLUMN 220
#define NT_GRID_LIST_WIDTH 640

#define NT_TYPE_GRID (nt_grid_get_type ())
G_DECLARE_FINAL_TYPE (NtGrid, nt_grid, NT, GRID, GtkWidget)

GtkWidget *nt_grid_new         (void);
/* the children in order: cards and headers (a header is any widget with the CSS class "nt-section") */
void       nt_grid_set_children (NtGrid *self, GPtrArray *children);
void       nt_grid_set_list     (NtGrid *self, gboolean list);
gboolean   nt_grid_get_list     (NtGrid *self);
/* how many columns the grid has at `width` */
guint      nt_grid_columns_for  (NtGrid *self, int width);
/* the child at (x, y), or NULL */
GtkWidget *nt_grid_pick_child   (NtGrid *self, double x, double y);

G_END_DECLS
