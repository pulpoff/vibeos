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

/* The pick mode (gal-picker.h): a window of its own, over the app that asked, with the same tabs, grid and albums,
 * only the items whose type is one of `types` (gal_media_type_matches: NULL for pictures). Its bar says what to do,
 * with ✕ to cancel. Picking one, a tap picks; picking several, a tap selects or unselects, across the albums too, and
 * Done (a check) picks what is selected. `done` gets the items picked (GalMedia, newest first), or NULL when the pick
 * was cancelled (✕, Back, the window closed), once; the window then closes.
 *
 * GAL_PICK_AUTO, for the tests, once the first scan has ended: steps with ";" between them, "select:N,M,…" (the
 * page on top's N-th item tapped, and so on), "albums" (the Albums tab), "album:N" (the N-th album opened), "done",
 * "cancel". */
typedef void (*GalPickFunc) (GPtrArray *picked, gpointer data);
GtkWidget *gal_window_new_pick     (GtkApplication *app, gboolean multiple, const char *const *types,
                                    const char *title, GalPickFunc done, gpointer data);
/* whether `window` is a pick window, which is the caller's alone */
gboolean   gal_window_is_pick      (GtkWidget *window);
/* the pick ended without an answer (the app that asked has gone): the window closes, `done` is not called */
void       gal_window_abandon_pick (GtkWidget *window);

G_END_DECLS
