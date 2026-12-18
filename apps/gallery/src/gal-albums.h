/* GalAlbums: the Albums tab's grid of folders, each a square cover (its newest photo), its name and how many items
 * it has. The Camera's folders are one album, first; the others follow by their newest item. The columns fill the
 * width as the photo grid's do, larger: three on a phone upright. A tap opens the album ("activate"). */
#pragma once

#include <gtk/gtk.h>
#include "gal-media.h"

G_BEGIN_DECLS

#define GAL_TYPE_ALBUMS (gal_albums_get_type ())
G_DECLARE_FINAL_TYPE (GalAlbums, gal_albums, GAL, ALBUMS, GtkWidget)

GtkWidget *gal_albums_new         (void);
/* the albums (GalAlbum, gal-media.h), in order */
void       gal_albums_set_albums  (GalAlbums *self, GPtrArray *albums);
void       gal_albums_set_target_size (GalAlbums *self, double target);
/* the name the app gives an album: the folder's, or "Camera" */
char      *gal_album_title        (GalAlbum *album);

/* Signals: "activate" (GalAlbum *album, GtkWidget *card) */

G_END_DECLS
