/* GalGrid: the photo grid, days under their headers, for the Photos tab, an album and a category.
 *
 * It scrolls inside libspongy's SpongyScrollView (a GtkScrollable: the scroll view drives its adjustment with
 * Android's fling and stretch) and makes widgets only for the tiles and headers on screen, reusing them as they
 * scroll off, at places gal-grid-layout.h works out exactly. A tile shows its item's thumbnail from GalThumbs as soon
 * as it is in memory, and asks for it otherwise; one scrolled past before it came is no longer asked for.
 *
 * A tap opens an item ("activate"); a long press starts selecting, where a tap selects or unselects. The tiles take
 * the keyboard's focus (Tab, the arrows), Space and Enter open the one focused, and Ctrl+Space selects it; a screen
 * reader hears each as a photo or a video and when it was taken. */
#pragma once

#include <gtk/gtk.h>
#include "gal-media.h"

G_BEGIN_DECLS

#define GAL_TYPE_GRID (gal_grid_get_type ())
G_DECLARE_FINAL_TYPE (GalGrid, gal_grid, GAL, GRID, GtkWidget)

GtkWidget *gal_grid_new             (void);
/* the items (GalMedia, newest first), with day headers or without; the one at the top stays there */
void       gal_grid_set_media       (GalGrid *self, GPtrArray *media, gboolean headers);
GPtrArray *gal_grid_get_media       (GalGrid *self);
/* the least tile size, dp (76 on a phone: four columns; larger on a tablet) */
void       gal_grid_set_target_size (GalGrid *self, double target);
/* space under the last row, dp (over a floating bar) */
void       gal_grid_set_bottom_space (GalGrid *self, double space);

void       gal_grid_set_selection_mode (GalGrid *self, gboolean selecting);
gboolean   gal_grid_get_selection_mode (GalGrid *self);
/* the selected items, newest first (a new array) */
GPtrArray *gal_grid_get_selected     (GalGrid *self);
guint      gal_grid_get_n_selected   (GalGrid *self);
void       gal_grid_select_all       (GalGrid *self);
void       gal_grid_set_selected     (GalGrid *self, int index, gboolean selected);

/* scrolls so that the item shows (the one the viewer was left on) */
void       gal_grid_scroll_to_item   (GalGrid *self, int index);
/* the item's tile in `widget`'s coordinates, when it is on screen (the viewer opens from it) */
gboolean   gal_grid_get_item_bounds  (GalGrid *self, int index, GtkWidget *widget, graphene_rect_t *bounds);

/* Signals: "activate" (int index), "selection-changed" () (and selection mode started or ended) */

G_END_DECLS
