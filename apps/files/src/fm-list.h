/* FmList: the file list: a GtkListView of FmItem rows, or a GtkGridView of tiles (the View dialog's
 * Grid), in a SpongyScrollView, the filter of the search bar, selection mode with its check column, thumbnails
 * decoded in a worker, and the message that takes the list's place ("Empty folder", "No results", an error).
 *
 * A row: the icon, the name (wrapping), under it the count or size (left) and the date (right), and for a search
 * result or a Recycle Bin item the folder it is (or was) in. A line under each.
 *
 * A tile: the icon and under it the name, centred, at most two lines; as many
 * columns as fit, stretched to the width. */
#pragma once

#include <gtk/gtk.h>

#include "fm-item.h"

G_BEGIN_DECLS

#define FM_TYPE_LIST (fm_list_get_type ())
G_DECLARE_FINAL_TYPE (FmList, fm_list, FM, LIST, GtkWidget)

GtkWidget  *fm_list_new                (void);
/* the rows (FmItem), replacing those there; the scroll position is kept when @keep_offset */
void        fm_list_set_items          (FmList *self, GPtrArray *items, gboolean keep_offset);
void        fm_list_append_items       (FmList *self, GPtrArray *items);
/* every row, filtered or not (FmItem) */
GListModel *fm_list_get_items          (FmList *self);
/* a file chooser's type filter: only the rows @accept says yes to show (with the search's text too); NULL for all */
typedef gboolean (*FmListAccept) (FmItem *item, gpointer data);
void        fm_list_set_accept         (FmList *self, FmListAccept accept, gpointer data);
/* the search bar's text: only the rows whose names hold it show; NULL or "" for all */
void        fm_list_set_filter         (FmList *self, const char *text);
/* a message in the list's place, or NULL for the list */
void        fm_list_set_message        (FmList *self, const char *message);
void        fm_list_set_show_thumbnails (FmList *self, gboolean show);
/* tiles (TRUE) or rows */
void        fm_list_set_grid           (FmList *self, gboolean grid);
gboolean    fm_list_get_grid           (FmList *self);

void        fm_list_set_selecting      (FmList *self, gboolean selecting);
gboolean    fm_list_get_selecting      (FmList *self);
void        fm_list_set_selected       (FmList *self, FmItem *item, gboolean selected);
/* selection mode with @item selected, in one change: "selection-changed" never sees the mode on with nothing selected
 * (which ends it) */
void        fm_list_start_selection    (FmList *self, FmItem *item);
/* the selected rows that show, in their order (FmItem, a new array) */
GPtrArray  *fm_list_get_selected       (FmList *self);
GtkWidget  *fm_list_get_activated_icon (FmList *self);
/* the items shown (those the search's filter keeps) */
guint       fm_list_count_items        (FmList *self);
guint       fm_list_count_selected     (FmList *self);
void        fm_list_select_all         (FmList *self);
/* every row between the first selected and the last (Select a range) */
void        fm_list_select_range       (FmList *self);

void        fm_list_scroll_to          (FmList *self, FmItem *item);

/* Signals: "activate" (FmItem), "long-press" (FmItem, with the press's x and y in the list),
 * "selection-changed" () */

G_END_DECLS
