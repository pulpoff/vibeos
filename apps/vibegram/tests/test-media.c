/* The pictures (vg-media.c): JPEG, WebP (with its alpha) and PNG decoded at the size they are shown at, the
 * longer side brought down to it and never up; a broken file an error, not a crash. The files are made here, with
 * cairo, libjpeg and libwebp. */
#include "vg-media.h"

#include <cairo.h>
#include <glib/gstdio.h>
#include <jpeglib.h>
#include <stdio.h>
#include <webp/encode.h>

static char *dir;

static cairo_surface_t *
drawing (int w, int h)
{
  cairo_surface_t *s = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, w, h);
  cairo_t *cr = cairo_create (s);

  cairo_set_source_rgba (cr, 0.1, 0.5, 0.9, 1);
  cairo_paint (cr);
  cairo_set_source_rgba (cr, 1, 1, 1, 1);
  cairo_arc (cr, w / 2.0, h / 2.0, MIN (w, h) / 3.0, 0, 6.3);
  cairo_fill (cr);
  cairo_destroy (cr);
  cairo_surface_flush (s);
  return s;
}

static char *
write_png (int w, int h)
{
  char *path = g_build_filename (dir, "p.png", NULL);
  cairo_surface_t *s = drawing (w, h);

  g_assert_cmpint (cairo_surface_write_to_png (s, path), ==, CAIRO_STATUS_SUCCESS);
  cairo_surface_destroy (s);
  return path;
}

static char *
write_jpeg (int w, int h)
{
  char *path = g_build_filename (dir, "p.jpg", NULL);
  cairo_surface_t *s = drawing (w, h);
  struct jpeg_compress_struct c;
  struct jpeg_error_mgr err;
  FILE *f = fopen (path, "wb");
  guint8 *row = g_malloc (w * 3);
  const guint8 *data = cairo_image_surface_get_data (s);
  int stride = cairo_image_surface_get_stride (s);

  c.err = jpeg_std_error (&err);
  jpeg_create_compress (&c);
  jpeg_stdio_dest (&c, f);
  c.image_width = w;
  c.image_height = h;
  c.input_components = 3;
  c.in_color_space = JCS_RGB;
  jpeg_set_defaults (&c);
  jpeg_set_quality (&c, 85, TRUE);
  jpeg_start_compress (&c, TRUE);
  while (c.next_scanline < c.image_height)
    {
      const guint32 *px = (const guint32 *) (data + c.next_scanline * stride);

      for (int x = 0; x < w; x++)
        {
          row[3 * x] = px[x] >> 16;
          row[3 * x + 1] = px[x] >> 8;
          row[3 * x + 2] = px[x];
        }
      jpeg_write_scanlines (&c, &row, 1);
    }
  jpeg_finish_compress (&c);
  jpeg_destroy_compress (&c);
  fclose (f);
  g_free (row);
  cairo_surface_destroy (s);
  return path;
}

static char *
write_webp (int w, int h)
{
  char *path = g_build_filename (dir, "p.webp", NULL);
  guint8 *rgba = g_malloc (w * h * 4), *out = NULL;
  size_t size;

  /* a disc on a clear background, as a sticker */
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++)
      {
        guint8 *p = rgba + 4 * (y * w + x);
        double dx = x - w / 2.0, dy = y - h / 2.0;
        gboolean in = dx * dx + dy * dy < (w / 3.0) * (w / 3.0);

        p[0] = 200;
        p[1] = 40;
        p[2] = 90;
        p[3] = in ? 255 : 0;
      }
  size = WebPEncodeRGBA (rgba, w, h, w * 4, 80, &out);
  g_assert_cmpuint (size, >, 0);
  g_assert_true (g_file_set_contents (path, (const char *) out, size, NULL));
  WebPFree (out);
  g_free (rgba);
  return path;
}

static void
check (GdkTexture *texture, int w, int h)
{
  g_assert_nonnull (texture);
  g_assert_cmpint (gdk_texture_get_width (texture), ==, w);
  g_assert_cmpint (gdk_texture_get_height (texture), ==, h);
  g_object_unref (texture);
}

static void
test_decode (void)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *jpeg = write_jpeg (1600, 1200);
  g_autofree char *png = write_png (300, 600);
  g_autofree char *webp = write_webp (512, 512);
  g_autofree char *broken = g_build_filename (dir, "broken.jpg", NULL);
  gint64 t0;

  /* the longer side to 400: a JPEG's DCT scaling gets near it, the rest is scaled to it */
  t0 = g_get_monotonic_time ();
  check (vg_media_decode (jpeg, 400, &error), 400, 300);
  g_test_message ("a 1600 x 1200 JPEG at 400: %.1f ms", (g_get_monotonic_time () - t0) / 1000.0);
  g_assert_no_error (error);
  check (vg_media_decode (png, 300, &error), 150, 300);
  g_assert_no_error (error);
  check (vg_media_decode (webp, 256, &error), 256, 256);
  g_assert_no_error (error);
  /* never larger than it is */
  check (vg_media_decode (png, 2000, &error), 300, 600);
  g_assert_no_error (error);
  /* a broken one */
  g_assert_true (g_file_set_contents (broken, "\xff\xd8\xff\xe0 not a jpeg", -1, NULL));
  g_assert_null (vg_media_decode (broken, 400, &error));
  g_assert_nonnull (error);
  g_clear_error (&error);
  g_assert_null (vg_media_decode ("/nonexistent/x.png", 400, &error));
  g_assert_nonnull (error);
  g_unlink (jpeg);
  g_unlink (png);
  g_unlink (webp);
  g_unlink (broken);
}

int
main (int argc, char **argv)
{
  int result;

  g_test_init (&argc, &argv, NULL);
  dir = g_dir_make_tmp ("vg-media-XXXXXX", NULL);
  g_test_add_func ("/media/decode", test_decode);
  result = g_test_run ();
  g_rmdir (dir);
  g_free (dir);
  return result;
}
