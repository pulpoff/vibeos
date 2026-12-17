/* The Gallery's window: two tabs, Photos (every photo and video, newest first, under their days) and Albums (by
 * folder), a bottom bar on a phone and a rail at the side on a tablet; an album opens as a page over the tabs; a
 * photo opens in the viewer over everything. A long press selects (Share, Delete, all); Delete moves to the Recycle
 * Bin, with Undo.
 *
 * GAL_START, for pictures of it in the tests (once the first scan has ended): "albums", "album:N", "viewer:N"
 * (the N-th photo), "details:N", "select:N,M,…", "bars:N" (the viewer, its bars hidden), "delete:N" (the N-th photo
 * deleted from the viewer: the Recycle Bin, and the snackbar's Undo). */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* when the process started (g_get_monotonic_time), for the time to the first grid (G_MESSAGES_DEBUG=vibeos-gallery) */
extern gint64 gal_started;

GtkWidget *gal_window_new       (GtkApplication *app);
/* shows `file` in the viewer, with the other photos of its folder a swipe away; `only` when the window was made
 * for it (closing the viewer then closes the window: back to the app that opened it) */
void       gal_window_open_file (GtkWidget *window, GFile *file, gboolean only);

G_END_DECLS
