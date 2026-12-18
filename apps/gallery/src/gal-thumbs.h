/* GalThumbs: the grid's thumbnails as textures, made in threads and kept in memory for what is on screen and near it.
 *
 * A tile asks for its item's thumbnail (gal_thumbs_request) and gets it at once if it is in memory; otherwise the
 * thumbnail is read from the freedesktop.org cache, or made (gal-thumb.h), in one of a few threads, and "ready" is
 * emitted for its path. The newest request is served first (the tiles a fling has just brought on screen), and a
 * request whose tile has gone off screen is dropped before it starts (gal_thumbs_cancel), so a fling never waits
 * for the tiles it flew past. The textures are the tiles' size, squared, so drawing them is cheap; the most recently
 * used few hundred are kept. */
#pragma once

#include <gtk/gtk.h>
#include "gal-media.h"

G_BEGIN_DECLS

#define GAL_TYPE_THUMBS (gal_thumbs_get_type ())
G_DECLARE_FINAL_TYPE (GalThumbs, gal_thumbs, GAL, THUMBS, GObject)

GalThumbs  *gal_thumbs_get_default (void);
/* the texture in memory for `media`, or NULL (borrowed) */
GdkTexture *gal_thumbs_lookup  (GalThumbs *self, GalMedia *media);
/* asks for `media`'s thumbnail, `size` px square, if it is not in memory at that size or larger */
void        gal_thumbs_request (GalThumbs *self, GalMedia *media, int size);
/* no longer wanted (its tile went off screen): dropped unless it has started */
void        gal_thumbs_cancel  (GalThumbs *self, GalMedia *media);
/* forgets a file's texture (it changed, or it is gone) */
void        gal_thumbs_forget  (GalThumbs *self, const char *path);
/* how many thumbnails were made (not found in the cache) since the start: for the tests */
guint       gal_thumbs_get_made (GalThumbs *self);

/* Signals: "ready" (const char *path) */

G_END_DECLS
