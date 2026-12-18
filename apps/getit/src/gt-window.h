/* gt-window: Getit's window: the torrent list (tabs All, Queued and Finished, as Flud has them) with the torrent
 * chosen beside it on a tablet or over it on a phone, and the pages opened from them over both. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

GtkWidget *gt_window_new          (GtkApplication *app);
/* a torrent's page (from its notification) */
void       gt_window_show_torrent (GtkWidget *window, const char *id);
/* a .torrent file, a magnet link or a web address given to the app (Open, a link tapped elsewhere) */
void       gt_window_open_uri     (GtkWidget *window, const char *uri);

G_END_DECLS
