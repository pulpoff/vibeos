/* gal-thumb: a photo's or a video's thumbnail, the freedesktop.org way: kept in ~/.cache/thumbnails/x-large (512 px,
 * valid while the file's time is the same, with Thumb::URI and Thumb::MTime), where Files and every other app find
 * it too, and made once.
 *
 * A photo is decoded here, at the reduced size straight away (gdk-pixbuf's JPEG loader decodes at 1/2, 1/4 or 1/8),
 * turned upright by its EXIF orientation, and saved: no thumbnailer process to start for each one. A video's is made
 * by its thumbnailer through GNOME's thumbnail factory (ffmpegthumbnailer, in its sandbox). A file that cannot be
 * read is remembered as a failed thumbnail and not tried again until it changes.
 *
 * Thread-safe; no GTK (the tests link it alone). */
#pragma once

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gio/gio.h>

G_BEGIN_DECLS

#define GAL_THUMB_SIZE 512    /* x-large */

/* The thumbnail of `path` (whose modification time is `mtime`): the cached one, or one made now and cached. Its long
 * side is GAL_THUMB_SIZE or the picture's own when smaller. NULL when none can be made. `made`, when given, is set to
 * TRUE when it was made rather than found. */
GdkPixbuf *gal_thumb_get    (const char *path, gint64 mtime, gboolean video, GCancellable *cancellable,
                             gboolean *made);
/* the cached thumbnail only, or NULL (quick: the viewer's first picture of a photo) */
GdkPixbuf *gal_thumb_lookup (const char *path, gint64 mtime);
/* the file the thumbnail of `path` is kept in */
char      *gal_thumb_path   (const char *path);

/* the middle square of `source`, `size` px on a side (cropped to fill, as the grid shows it) */
GdkPixbuf *gal_thumb_square (GdkPixbuf *source, int size);

/* a photo whose long side is at most `long_side` px (keeping its shape, never larger than it is), upright: the
 * viewer's picture. `width` and `height`, when given, get the photo's own size, upright. */
GdkPixbuf *gal_thumb_load_image (const char *path, int long_side, int *width, int *height, GError **error);

G_END_DECLS
