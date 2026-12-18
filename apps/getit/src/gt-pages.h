/* gt-pages: Getit's pages other than the list, each a widget for gt_ui_push.
 *
 *   gt-add.c       adding a torrent: from a .torrent file (the file chooser), a magnet link or a web address (a
 *                  dialog, as Flud's top bar has it); the add page with the name, the size, the folder, the files
 *   gt-detail.c    a torrent: Details, Status, Files, Trackers, Peers and Pieces, as Flud's tabs
 *   gt-settings.c  Settings: Storage, Bandwidth, Torrents, Network, Power, Interface
 *   gt-status.c    the session's status
 *   gt-create.c    making a .torrent of a file or folder, and sharing its magnet link */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

void       gt_add_choose_file  (GtkWidget *from);
void       gt_add_ask_link     (GtkWidget *from);
/* a .torrent file's (file:// or a path), a magnet: or an http(s):// address of a .torrent */
void       gt_add_open_uri     (GtkWidget *from, const char *uri);

GtkWidget *gt_detail_new       (const char *id);
const char *gt_detail_get_id   (GtkWidget *page);

/* one of Settings' pages pushed over `anchor`'s window: storage, bandwidth, torrents, network, power, interface */
void       gt_settings_open_page (GtkWidget *anchor, const char *name);
GtkWidget *gt_settings_new     (void);
GtkWidget *gt_status_new       (void);
GtkWidget *gt_create_new       (void);

/* the pieces drawn as a grid of small squares: missing, downloading, had */
GtkWidget *gt_pieces_new       (void);
void       gt_pieces_set       (GtkWidget *pieces, GBytes *states);

G_END_DECLS
