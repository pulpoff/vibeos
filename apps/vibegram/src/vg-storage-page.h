/* vg-storage-page: Settings' Data and Storage (DataSettingsActivity) and the pages it opens: Storage Usage
 * (CacheControlActivity: the use, Clear Cache, Keep Media, the cache's limit) and the automatic download on each
 * network (DataAutoDownloadActivity). vg-storage.h has what they mean to TDLib. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

GtkWidget *vg_storage_page_new      (void);
/* Clear Cache's alert, from any page (Log Out's alternatives too) */
void       vg_storage_confirm_clear (GtkWidget *from);
/* VIBEGRAM_START's settings:PAGE, over Settings' `page`: data, storage (Storage Usage), keep-media, clear-cache,
 * storage-limit:GB, download-mobile and download-wifi (their pages), and a key of theirs (download-photos-wifi ...:
 * its choice open); FALSE for another */
gboolean   vg_storage_page_open     (GtkWidget *page, const char *what);

G_END_DECLS
