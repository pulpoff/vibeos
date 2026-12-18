/* gal-thumb (gal-thumb.h). */
#include "gal-thumb.h"

#define GNOME_DESKTOP_USE_UNSTABLE_API
#include <libgnome-desktop/gnome-desktop-thumbnail.h>
#include <stdlib.h>
#include <string.h>

static GnomeDesktopThumbnailFactory *
factory (void)
{
  static GnomeDesktopThumbnailFactory *f;
  static gsize once;

  if (g_once_init_enter (&once))
    {
      f = gnome_desktop_thumbnail_factory_new (GNOME_DESKTOP_THUMBNAIL_SIZE_XLARGE);
      g_once_init_leave (&once, 1);
    }
  return f;
}

char *
gal_thumb_path (const char *path)
{
  g_autofree char *uri = g_filename_to_uri (path, NULL, NULL);

  return uri ? gnome_desktop_thumbnail_path_for_uri (uri, GNOME_DESKTOP_THUMBNAIL_SIZE_XLARGE) : NULL;
}

GdkPixbuf *
gal_thumb_lookup (const char *path, gint64 mtime)
{
  g_autofree char *uri = g_filename_to_uri (path, NULL, NULL);
  g_autofree char *cached = uri ? gnome_desktop_thumbnail_factory_lookup (factory (), uri, mtime) : NULL;

  return cached ? gdk_pixbuf_new_from_file (cached, NULL) : NULL;
}

GdkPixbuf *
gal_thumb_load_image (const char *path, int long_side, int *width, int *height, GError **error)
{
  g_autoptr(GdkPixbuf) loaded = NULL;
  GdkPixbuf *upright;
  const char *orientation;
  int w = 0, h = 0;

  if (!gdk_pixbuf_get_file_info (path, &w, &h) || w <= 0 || h <= 0)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Not a picture gdk-pixbuf can read: %s", path);
      return NULL;
    }
  /* decoded at the size it is shown (JPEG at a reduced scale straight away); never larger than it is */
  if (w <= long_side && h <= long_side)
    loaded = gdk_pixbuf_new_from_file (path, error);
  else
    loaded = gdk_pixbuf_new_from_file_at_scale (path, w >= h ? long_side : -1, w >= h ? -1 : long_side, TRUE, error);
  if (!loaded)
    return NULL;
  /* turned upright: EXIF orientations 5 to 8 are a quarter turn */
  orientation = gdk_pixbuf_get_option (loaded, "orientation");
  if (orientation && atoi (orientation) >= 5 && atoi (orientation) <= 8)
    {
      int t = w;

      w = h;
      h = t;
    }
  if (width)
    *width = w;
  if (height)
    *height = h;
  upright = gdk_pixbuf_apply_embedded_orientation (loaded);
  return upright ? upright : g_steal_pointer (&loaded);
}

GdkPixbuf *
gal_thumb_get (const char *path, gint64 mtime, gboolean video, GCancellable *cancellable, gboolean *made)
{
  GnomeDesktopThumbnailFactory *f = factory ();
  g_autofree char *uri = g_filename_to_uri (path, NULL, NULL);
  g_autofree char *cached = NULL;
  g_autoptr(GdkPixbuf) pixbuf = NULL;
  g_autoptr(GError) error = NULL;

  if (made)
    *made = FALSE;
  if (!uri)
    return NULL;
  if ((cached = gnome_desktop_thumbnail_factory_lookup (f, uri, mtime)))
    {
      GdkPixbuf *found = gdk_pixbuf_new_from_file (cached, NULL);

      if (found)
        return found;
    }
  if (gnome_desktop_thumbnail_factory_has_valid_failed_thumbnail (f, uri, mtime)
      || g_cancellable_is_cancelled (cancellable))
    return NULL;
  if (!video)
    pixbuf = gal_thumb_load_image (path, GAL_THUMB_SIZE, NULL, NULL, &error);
  else
    {
      g_autofree char *type = g_content_type_guess (path, NULL, 0, NULL);
      g_autofree char *mime = type ? g_content_type_get_mime_type (type) : NULL;

      if (mime && gnome_desktop_thumbnail_factory_can_thumbnail (f, uri, mime, mtime))
        pixbuf = gnome_desktop_thumbnail_factory_generate_thumbnail (f, uri, mime, cancellable, &error);
      else
        /* no thumbnailer for it here: nothing remembered, one may be installed later */
        return NULL;
    }
  if (!pixbuf)
    {
      if (!g_cancellable_is_cancelled (cancellable))
        gnome_desktop_thumbnail_factory_create_failed_thumbnail (f, uri, mtime, NULL, NULL);
      return NULL;
    }
  gnome_desktop_thumbnail_factory_save_thumbnail (f, pixbuf, uri, mtime, NULL, NULL);
  if (made)
    *made = TRUE;
  return g_steal_pointer (&pixbuf);
}

GdkPixbuf *
gal_thumb_square (GdkPixbuf *source, int size)
{
  int w = gdk_pixbuf_get_width (source), h = gdk_pixbuf_get_height (source);
  int side = MIN (w, h);
  g_autoptr(GdkPixbuf) middle = gdk_pixbuf_new_subpixbuf (source, (w - side) / 2, (h - side) / 2, side, side);

  /* the square, then scaled to the size (up, for a source smaller than it) */
  return gdk_pixbuf_scale_simple (middle, size, size, GDK_INTERP_BILINEAR);
}
