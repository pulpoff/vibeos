/* gal-test-images (gal-test-images.h). */
#include "gal-test-images.h"

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <libexif/exif-data.h>
#include <math.h>
#include <string.h>
#include <utime.h>

static void
add (ExifData *data, ExifIfd ifd, ExifTag tag, ExifFormat format, unsigned long components, const void *bytes,
     unsigned int size)
{
  ExifMem *mem = exif_mem_new_default ();
  ExifEntry *e = exif_entry_new_mem (mem);

  e->tag = tag;
  e->format = format;
  e->components = components;
  e->size = size;
  e->data = exif_mem_alloc (mem, size);
  memcpy (e->data, bytes, size);
  exif_content_add_entry (data->ifd[ifd], e);
  exif_entry_unref (e);
  exif_mem_unref (mem);
}

static void
add_ascii (ExifData *data, ExifIfd ifd, ExifTag tag, const char *text)
{
  if (text)
    add (data, ifd, tag, EXIF_FORMAT_ASCII, strlen (text) + 1, text, strlen (text) + 1);
}

static void
add_short (ExifData *data, ExifIfd ifd, ExifTag tag, int value)
{
  unsigned char b[2];

  exif_set_short (b, exif_data_get_byte_order (data), value);
  add (data, ifd, tag, EXIF_FORMAT_SHORT, 1, b, 2);
}

static void
add_rationals (ExifData *data, ExifIfd ifd, ExifTag tag, const double *values, int n)
{
  unsigned char b[24];

  for (int i = 0; i < n; i++)
    {
      ExifRational r = { (ExifLong) llround (values[i] * 10000), 10000 };

      exif_set_rational (b + 8 * i, exif_data_get_byte_order (data), r);
    }
  add (data, ifd, tag, EXIF_FORMAT_RATIONAL, n, b, 8 * n);
}

static void
add_degrees (ExifData *data, ExifTag tag, ExifTag ref_tag, double value, const char *pos, const char *neg)
{
  double a = fabs (value), d = floor (a), m = floor ((a - d) * 60), s = ((a - d) * 60 - m) * 60;
  double dms[3] = { d, m, s };

  add_rationals (data, EXIF_IFD_GPS, tag, dms, 3);
  add_ascii (data, EXIF_IFD_GPS, ref_tag, value < 0 ? neg : pos);
}

static GBytes *
exif_block (const GalTestExif *x)
{
  ExifData *data = exif_data_new ();
  unsigned char *buf = NULL;
  unsigned int size = 0;

  exif_data_set_byte_order (data, EXIF_BYTE_ORDER_INTEL);
  exif_data_unset_option (data, EXIF_DATA_OPTION_FOLLOW_SPECIFICATION);
  add_ascii (data, EXIF_IFD_0, EXIF_TAG_MAKE, x->make);
  add_ascii (data, EXIF_IFD_0, EXIF_TAG_MODEL, x->model);
  add_ascii (data, EXIF_IFD_0, EXIF_TAG_IMAGE_DESCRIPTION, x->description);
  add_ascii (data, EXIF_IFD_0, EXIF_TAG_DATE_TIME, x->date_time);
  if (x->orientation)
    add_short (data, EXIF_IFD_0, EXIF_TAG_ORIENTATION, x->orientation);
  add_ascii (data, EXIF_IFD_EXIF, EXIF_TAG_DATE_TIME_ORIGINAL, x->taken);
  add_ascii (data, EXIF_IFD_EXIF, EXIF_TAG_OFFSET_TIME_ORIGINAL, x->offset);
  if (x->fnumber > 0)
    add_rationals (data, EXIF_IFD_EXIF, EXIF_TAG_FNUMBER, &x->fnumber, 1);
  if (x->exposure > 0)
    add_rationals (data, EXIF_IFD_EXIF, EXIF_TAG_EXPOSURE_TIME, &x->exposure, 1);
  if (x->focal > 0)
    add_rationals (data, EXIF_IFD_EXIF, EXIF_TAG_FOCAL_LENGTH, &x->focal, 1);
  if (x->iso > 0)
    add_short (data, EXIF_IFD_EXIF, EXIF_TAG_ISO_SPEED_RATINGS, x->iso);
  if (x->gps)
    {
      double alt = fabs (x->altitude);
      unsigned char below = x->altitude < 0;

      add_degrees (data, EXIF_TAG_GPS_LATITUDE, EXIF_TAG_GPS_LATITUDE_REF, x->latitude, "N", "S");
      add_degrees (data, EXIF_TAG_GPS_LONGITUDE, EXIF_TAG_GPS_LONGITUDE_REF, x->longitude, "E", "W");
      add_rationals (data, EXIF_IFD_GPS, EXIF_TAG_GPS_ALTITUDE, &alt, 1);
      add (data, EXIF_IFD_GPS, EXIF_TAG_GPS_ALTITUDE_REF, EXIF_FORMAT_BYTE, 1, &below, 1);
    }
  exif_data_save_data (data, &buf, &size);
  exif_data_unref (data);
  g_assert_nonnull (buf);
  return g_bytes_new_with_free_func (buf, size, free, buf);
}

static GdkPixbuf *
picture (int width, int height, guint32 left, guint32 right)
{
  GdkPixbuf *pixbuf = gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, width, height);
  int stride = gdk_pixbuf_get_rowstride (pixbuf);
  guchar *pixels = gdk_pixbuf_get_pixels (pixbuf);

  for (int y = 0; y < height; y++)
    for (int x = 0; x < width; x++)
      {
        guint32 c = x < width / 2 ? left : right;
        guchar *p = pixels + y * stride + x * 3;

        p[0] = c >> 16;
        p[1] = c >> 8;
        p[2] = c;
      }
  return pixbuf;
}

void
gal_test_write_jpeg (const char *path, int width, int height, guint32 left, guint32 right, const GalTestExif *exif)
{
  g_autoptr(GdkPixbuf) pixbuf = picture (width, height, left, right);
  g_autofree char *jpeg = NULL;
  gsize size = 0;
  g_autoptr(GError) error = NULL;
  g_autofree char *dir = g_path_get_dirname (path);

  g_mkdir_with_parents (dir, 0755);
  g_assert_true (gdk_pixbuf_save_to_buffer (pixbuf, &jpeg, &size, "jpeg", &error, "quality", "90", NULL));
  if (exif)
    {
      /* the EXIF block as an APP1 segment right after the JPEG's start */
      g_autoptr(GBytes) block = exif_block (exif);
      gsize n = g_bytes_get_size (block);
      g_autoptr(GByteArray) out = g_byte_array_new ();
      guint8 marker[4] = { 0xff, 0xe1, (n + 2) >> 8, (n + 2) & 0xff };

      g_assert_cmpuint (n + 2, <, 65536);
      g_byte_array_append (out, (guint8 *) jpeg, 2);
      g_byte_array_append (out, marker, 4);
      g_byte_array_append (out, g_bytes_get_data (block, NULL), n);
      g_byte_array_append (out, (guint8 *) jpeg + 2, size - 2);
      g_assert_true (g_file_set_contents (path, (char *) out->data, out->len, &error));
    }
  else
    g_assert_true (g_file_set_contents (path, jpeg, size, &error));
  g_assert_no_error (error);
}

void
gal_test_write_png (const char *path, int width, int height, guint32 colour)
{
  g_autoptr(GdkPixbuf) pixbuf = picture (width, height, colour, colour);
  g_autoptr(GError) error = NULL;
  g_autofree char *dir = g_path_get_dirname (path);

  g_mkdir_with_parents (dir, 0755);
  g_assert_true (gdk_pixbuf_save (pixbuf, path, "png", &error, NULL));
}

void
gal_test_set_mtime (const char *path, gint64 mtime)
{
  struct utimbuf times = { mtime, mtime };

  g_assert_cmpint (utime (path, &times), ==, 0);
}

char *
gal_test_mkdtemp (void)
{
  g_autoptr(GError) error = NULL;
  char *dir = g_dir_make_tmp ("gallery-test-XXXXXX", &error);

  g_assert_no_error (error);
  return dir;
}

static void
remove_tree (GFile *file)
{
  g_autoptr(GFileEnumerator) children = g_file_enumerate_children (file, G_FILE_ATTRIBUTE_STANDARD_NAME ","
                                                                   G_FILE_ATTRIBUTE_STANDARD_TYPE,
                                                                   G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, NULL);
  GFileInfo *info;

  while (children && (info = g_file_enumerator_next_file (children, NULL, NULL)))
    {
      g_autoptr(GFile) child = g_file_get_child (file, g_file_info_get_name (info));

      if (g_file_info_get_file_type (info) == G_FILE_TYPE_DIRECTORY)
        remove_tree (child);
      else
        g_file_delete (child, NULL, NULL);
      g_object_unref (info);
    }
  g_file_delete (file, NULL, NULL);
}

void
gal_test_rmdir (const char *dir)
{
  g_autoptr(GFile) file = NULL;

  /* only what a test made: a directory under the temporary directory */
  g_assert_true (g_str_has_prefix (dir, g_get_tmp_dir ()));
  g_assert_nonnull (strstr (dir, "gallery-test-"));
  file = g_file_new_for_path (dir);
  remove_tree (file);
}
