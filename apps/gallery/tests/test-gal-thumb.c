/* Thumbnails (gal-thumb.h): made once into the freedesktop.org cache (~/.cache/thumbnails/x-large, as GNOME and Files
 * make and find them), found there the next time, made again when the photo changes; turned upright by EXIF; the
 * grid's squares. */
#include "gal-thumb.h"
#include "gal-test-images.h"

#include <glib/gstdio.h>

static gint64
mtime_of (const char *path)
{
  GStatBuf st;

  g_assert_cmpint (g_stat (path, &st), ==, 0);
  return st.st_mtime;
}

static void
test_cache (void)
{
  g_autofree char *path = g_build_filename (g_get_home_dir (), "big.jpg", NULL);
  g_autofree char *thumb = NULL;
  g_autoptr(GdkPixbuf) a = NULL, b = NULL, c = NULL;
  gboolean made = FALSE;

  gal_test_write_jpeg (path, 1600, 1000, 0xff0000, 0x0000ff, NULL);
  a = gal_thumb_get (path, mtime_of (path), FALSE, NULL, &made);
  g_assert_nonnull (a);
  g_assert_true (made);
  /* x-large: 512 on its long side, the photo's shape */
  g_assert_cmpint (gdk_pixbuf_get_width (a), ==, 512);
  g_assert_cmpint (gdk_pixbuf_get_height (a), ==, 320);
  thumb = gal_thumb_path (path);
  g_assert_true (g_str_has_prefix (thumb, g_get_user_cache_dir ()));
  g_assert_nonnull (strstr (thumb, "/thumbnails/x-large/"));
  g_assert_true (g_file_test (thumb, G_FILE_TEST_IS_REGULAR));
  /* the second time, from the cache */
  b = gal_thumb_get (path, mtime_of (path), FALSE, NULL, &made);
  g_assert_nonnull (b);
  g_assert_false (made);
  g_assert_nonnull (gal_thumb_lookup (path, mtime_of (path)));
  /* changed: made again */
  gal_test_write_jpeg (path, 800, 1600, 0x00ff00, 0x00ff00, NULL);
  gal_test_set_mtime (path, mtime_of (path) + 10);
  c = gal_thumb_get (path, mtime_of (path), FALSE, NULL, &made);
  g_assert_true (made);
  g_assert_cmpint (gdk_pixbuf_get_width (c), ==, 256);
  g_assert_cmpint (gdk_pixbuf_get_height (c), ==, 512);
}

static void
test_small_and_broken (void)
{
  g_autofree char *small = g_build_filename (g_get_home_dir (), "small.jpg", NULL);
  g_autofree char *broken = g_build_filename (g_get_home_dir (), "broken.jpg", NULL);
  g_autoptr(GdkPixbuf) a = NULL;
  gboolean made = FALSE;

  /* never larger than the photo */
  gal_test_write_jpeg (small, 120, 90, 0, 0, NULL);
  a = gal_thumb_get (small, mtime_of (small), FALSE, NULL, &made);
  g_assert_cmpint (gdk_pixbuf_get_width (a), ==, 120);
  /* not a picture: nothing, and remembered as failed (not tried at each scroll) */
  g_assert_true (g_file_set_contents (broken, "not a jpeg", -1, NULL));
  g_assert_null (gal_thumb_get (broken, mtime_of (broken), FALSE, NULL, &made));
  g_assert_false (made);
  g_assert_null (gal_thumb_get (broken, mtime_of (broken), FALSE, NULL, &made));
}

static void
test_upright (void)
{
  g_autofree char *path = g_build_filename (g_get_home_dir (), "turned.jpg", NULL);
  g_autoptr(GdkPixbuf) pixbuf = NULL;
  int w = 0, h = 0;

  /* stored 400×200 (the sensor's way), EXIF orientation 6: shown 200×400 */
  gal_test_write_jpeg (path, 400, 200, 0xff0000, 0x0000ff, &(GalTestExif) { .orientation = 6 });
  pixbuf = gal_thumb_load_image (path, 1000, &w, &h, NULL);
  g_assert_cmpint (w, ==, 200);
  g_assert_cmpint (h, ==, 400);
  g_assert_cmpint (gdk_pixbuf_get_width (pixbuf), ==, 200);
  g_assert_cmpint (gdk_pixbuf_get_height (pixbuf), ==, 400);
  /* turned clockwise: the left half (red) is now at the top */
  {
    const guchar *p = gdk_pixbuf_read_pixels (pixbuf);

    g_assert_cmpint (p[0], >, 200);
    g_assert_cmpint (p[2], <, 60);
  }
  g_clear_object (&pixbuf);
  /* at a smaller size, its full size still reported */
  pixbuf = gal_thumb_load_image (path, 100, &w, &h, NULL);
  g_assert_cmpint (w, ==, 200);
  g_assert_cmpint (h, ==, 400);
  g_assert_cmpint (gdk_pixbuf_get_height (pixbuf), ==, 100);
}

static void
test_square (void)
{
  g_autoptr(GdkPixbuf) wide = gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, 300, 100);
  g_autoptr(GdkPixbuf) square = NULL;

  gdk_pixbuf_fill (wide, 0x336699ff);
  square = gal_thumb_square (wide, 96);
  g_assert_cmpint (gdk_pixbuf_get_width (square), ==, 96);
  g_assert_cmpint (gdk_pixbuf_get_height (square), ==, 96);
}

int
main (int argc, char **argv)
{
  g_autofree char *dir = NULL;
  int result;

  /* a home and a cache of the test's own; not G_TEST_OPTION_ISOLATE_DIRS, which leaves out the system's data
   * directories, where gdk-pixbuf finds what kind of file a picture is (shared-mime-info) */
  dir = gal_test_mkdtemp ();
  for (guint i = 0; i < 4; i++)
    {
      const char *var[] = { "HOME", "XDG_CACHE_HOME", "XDG_CONFIG_HOME", "XDG_DATA_HOME" };
      g_autofree char *sub = g_build_filename (dir, var[i], NULL);

      g_setenv (var[i], sub, TRUE);
    }
  /* the thumbnail factory reads GNOME's thumbnailer settings: in memory */
  g_setenv ("GSETTINGS_BACKEND", "memory", TRUE);
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/thumb/cache", test_cache);
  g_test_add_func ("/thumb/small-and-broken", test_small_and_broken);
  g_test_add_func ("/thumb/upright", test_upright);
  g_test_add_func ("/thumb/square", test_square);
  result = g_test_run ();
  gal_test_rmdir (dir);
  return result;
}
