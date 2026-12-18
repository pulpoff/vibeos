/* gt-row: one torrent in the list, as Flud's list shows it: its name, a thin progress bar, the state and how much,
 * the speeds, the time left and the seeds and peers, and a round pause or resume button at the end. In selection
 * mode a check mark replaces the button. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

typedef struct {
  void (*activate)   (GtkWidget *row, const char *id, gpointer data);  /* a tap */
  void (*long_press) (GtkWidget *row, const char *id, gpointer data);
  void (*toggle)     (GtkWidget *row, const char *id, gboolean resume, gpointer data);  /* the button */
} GtRowFuncs;

GtkWidget  *gt_row_new           (const char *id, const GtRowFuncs *funcs, gpointer data);
/* `torrent` is one of the daemon's List entries (gt-engine.h) */
void        gt_row_update        (GtkWidget *row, GVariant *torrent);
const char *gt_row_get_id        (GtkWidget *row);
void        gt_row_set_selecting (GtkWidget *row, gboolean selecting, gboolean selected);
/* the summary the row is drawn from, for sorting and the tabs */
GVariant   *gt_row_get_torrent   (GtkWidget *row);
void        gt_row_set_current   (GtkWidget *row, gboolean current);

G_END_DECLS
