/* gal-test-images (gal-test-images.h). */
#include "gal-test-images.h"

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <libexif/exif-data.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <utime.h>
#include <jpeglib.h>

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

/* the picture as a JPEG, by libjpeg (free () it): gdk-pixbuf 2.44 saves through glycin, which finds its encoders in
 * XDG_DATA_DIRS, and G_TEST_OPTION_ISOLATE_DIRS points that at an empty directory */
static unsigned char *
encode (GdkPixbuf *pixbuf, gsize *size)
{
  struct jpeg_compress_struct c;
  struct jpeg_error_mgr err;
  unsigned char *out = NULL;
  unsigned long n = 0;
  int stride = gdk_pixbuf_get_rowstride (pixbuf);
  guchar *pixels = gdk_pixbuf_get_pixels (pixbuf);

  c.err = jpeg_std_error (&err);
  jpeg_create_compress (&c);
  jpeg_mem_dest (&c, &out, &n);
  c.image_width = gdk_pixbuf_get_width (pixbuf);
  c.image_height = gdk_pixbuf_get_height (pixbuf);
  c.input_components = 3;
  c.in_color_space = JCS_RGB;
  jpeg_set_defaults (&c);
  jpeg_set_quality (&c, 90, TRUE);
  jpeg_start_compress (&c, TRUE);
  while (c.next_scanline < c.image_height)
    {
      JSAMPROW row = pixels + (gsize) c.next_scanline * stride;

      jpeg_write_scanlines (&c, &row, 1);
    }
  jpeg_finish_compress (&c);
  jpeg_destroy_compress (&c);
  g_assert_nonnull (out);
  *size = n;
  return out;
}

void
gal_test_write_jpeg (const char *path, int width, int height, guint32 left, guint32 right, const GalTestExif *exif)
{
  g_autoptr(GdkPixbuf) pixbuf = picture (width, height, left, right);
  unsigned char *jpeg;
  gsize size = 0;
  g_autoptr(GError) error = NULL;
  g_autofree char *dir = g_path_get_dirname (path);

  g_mkdir_with_parents (dir, 0755);
  jpeg = encode (pixbuf, &size);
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
    g_assert_true (g_file_set_contents (path, (char *) jpeg, size, &error));
  g_assert_no_error (error);
  free (jpeg);
}

static guint32
crc32_of (const guint8 *p, gsize n, guint32 crc)
{
  crc = ~crc;
  while (n--)
    {
      crc ^= *p++;
      for (int k = 0; k < 8; k++)
        crc = crc & 1 ? (crc >> 1) ^ 0xedb88320u : crc >> 1;
    }
  return ~crc;
}

static void
put32 (GByteArray *out, guint32 v)
{
  guint8 b[4] = { v >> 24, v >> 16, v >> 8, v };

  g_byte_array_append (out, b, 4);
}

static void
chunk (GByteArray *out, const char *type, const guint8 *data, gsize n)
{
  guint32 crc = crc32_of ((const guint8 *) type, 4, 0);

  put32 (out, n);
  g_byte_array_append (out, (const guint8 *) type, 4);
  if (n)
    g_byte_array_append (out, data, n);
  put32 (out, crc32_of (data, n, crc));
}

/* a PNG (RGB, 8 bits, no filters) written here, its image data deflated by GIO's zlib compressor: gdk-pixbuf 2.44
 * saves through glycin, which G_TEST_OPTION_ISOLATE_DIRS leaves without its encoders */
void
gal_test_write_png (const char *path, int width, int height, guint32 colour)
{
  static const guint8 signature[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
  g_autoptr(GByteArray) raw = g_byte_array_new ();
  g_autoptr(GByteArray) out = g_byte_array_new ();
  g_autoptr(GByteArray) header = g_byte_array_new ();
  g_autoptr(GZlibCompressor) zlib = g_zlib_compressor_new (G_ZLIB_COMPRESSOR_FORMAT_ZLIB, -1);
  g_autoptr(GOutputStream) memory = g_memory_output_stream_new_resizable ();
  g_autoptr(GOutputStream) deflate = g_converter_output_stream_new (memory, G_CONVERTER (zlib));
  g_autoptr(GError) error = NULL;
  g_autofree char *dir = g_path_get_dirname (path);
  guint8 pixel[3] = { colour >> 16, colour >> 8, colour }, none = 0, tail[5] = { 8, 2, 0, 0, 0 };

  for (int y = 0; y < height; y++)
    {
      g_byte_array_append (raw, &none, 1);
      for (int x = 0; x < width; x++)
        g_byte_array_append (raw, pixel, 3);
    }
  g_assert_true (g_output_stream_write_all (deflate, raw->data, raw->len, NULL, NULL, &error));
  g_assert_true (g_output_stream_close (deflate, NULL, &error));

  put32 (header, width);
  put32 (header, height);
  g_byte_array_append (header, tail, 5);
  g_byte_array_append (out, signature, 8);
  chunk (out, "IHDR", header->data, header->len);
  chunk (out, "IDAT", g_memory_output_stream_get_data (G_MEMORY_OUTPUT_STREAM (memory)),
         g_memory_output_stream_get_data_size (G_MEMORY_OUTPUT_STREAM (memory)));
  chunk (out, "IEND", NULL, 0);
  g_mkdir_with_parents (dir, 0755);
  g_assert_true (g_file_set_contents (path, (char *) out->data, out->len, &error));
  g_assert_no_error (error);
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
