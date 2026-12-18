/* The library (gal-media.h): the folders searched, what counts as a photo or a video, when each was taken (EXIF, else
 * the file's time), newest first, the cache of those times, and the albums. On generated pictures in a home of the
 * test's own (G_TEST_OPTION_ISOLATE_DIRS). */
#include "gal-media.h"
#include "gal-test-images.h"

#include <glib/gstdio.h>
#include <string.h>

static char *
make (const char *dir, const char *name)
{
  char *path = g_build_filename (dir, name, NULL);

  g_mkdir_with_parents (dir, 0755);
  return path;
}

/* the index of the item at `path`, or -1 */
static int
find (GPtrArray *media, const char *path)
{
  for (guint i = 0; i < media->len; i++)
    if (!strcmp (((GalMedia *) media->pdata[i])->path, path))
      return i;
  return -1;
}

static gint64
local_time (int y, int mo, int d, int h, int mi, int s)
{
  g_autoptr(GDateTime) dt = g_date_time_new_local (y, mo, d, h, mi, s);

  return g_date_time_to_unix (dt);
}

static void
test_names (void)
{
  g_assert_cmpstr (gal_media_type_for_name ("IMG_0001.JPG"), ==, "image/jpeg");
  g_assert_cmpstr (gal_media_type_for_name ("a.webp"), ==, "image/webp");
  g_assert_cmpstr (gal_media_type_for_name ("2026-12-09-14-05-00-123.mp4"), ==, "video/mp4");
  g_assert_null (gal_media_type_for_name ("notes.txt"));
  g_assert_null (gal_media_type_for_name ("jpg"));
  g_assert_true (gal_media_is_media_name ("b.heic"));
  /* the Camera's files while it writes them, and hidden ones, are not */
  g_assert_false (gal_media_is_media_name (".pending-2026-12-09.jpg"));
}

static void
test_roots (void)
{
  g_auto(GStrv) roots = gal_media_roots ();
  g_auto(GStrv) camera = gal_media_camera_dirs ();
  g_autofree char *pictures = g_build_filename (g_get_home_dir (), "Pictures", NULL);
  g_autofree char *videos = g_build_filename (g_get_home_dir (), "Videos", NULL);
  g_autofree char *downloads = g_build_filename (g_get_home_dir (), "Downloads", NULL);
  g_autofree char *camera_pictures = g_build_filename (pictures, "Camera", NULL);

  /* without user-dirs, the usual names in the home folder */
  g_assert_true (g_strv_contains ((const char *const *) roots, pictures));
  g_assert_true (g_strv_contains ((const char *const *) roots, videos));
  g_assert_true (g_strv_contains ((const char *const *) roots, downloads));
  g_assert_cmpstr (camera[0], ==, camera_pictures);
}

static void
test_scan (void)
{
  const char *home = g_get_home_dir ();
  g_autofree char *pictures = g_build_filename (home, "Pictures", NULL);
  g_autofree char *camera = g_build_filename (pictures, "Camera", NULL);
  g_autofree char *trip = g_build_filename (pictures, "Trip", NULL);
  g_autofree char *videos = g_build_filename (home, "Videos", NULL);
  g_autofree char *a = make (camera, "2026-12-09-14-05-00-123.jpg");
  g_autofree char *b = make (trip, "b.jpg");
  g_autofree char *c = make (trip, "c.png");
  g_autofree char *hidden = make (pictures, ".thumbs/d.jpg");
  g_autofree char *empty = make (pictures, "empty.jpg");
  g_autofree char *text = make (pictures, "notes.txt");
  g_autofree char *video = make (videos, "clip.mp4");
  g_autofree char *loop = g_build_filename (trip, "loop", NULL);
  g_autofree char *deep = g_build_filename (pictures, "1/2/3/4/5/6/7", NULL);
  g_autofree char *too_deep = make (deep, "deep.jpg");
  g_autofree char *cache_file = g_build_filename (home, "media.tsv", NULL);
  const char *roots[] = { pictures, videos, NULL };
  g_autoptr(GPtrArray) media = NULL, dirs = g_ptr_array_new_with_free_func (g_free);
  g_autoptr(GPtrArray) albums = NULL, only = NULL;
  g_autoptr(GalCache) cache = NULL;
  GalTestExif ea = { .taken = "2026:12:09 14:05:00" }, eb = { .taken = "2026:12:08 09:00:00", .offset = "+05:00" };
  gint64 c_time = local_time (2026, 12, 7, 18, 30, 0), v_time = local_time (2026, 12, 10, 8, 0, 0);

  gal_test_write_jpeg (a, 64, 48, 0xff0000, 0x00ff00, &ea);
  gal_test_write_jpeg (b, 64, 48, 0x0000ff, 0xffffff, &eb);
  gal_test_write_png (c, 32, 32, 0x808080);
  gal_test_set_mtime (c, c_time);
  g_mkdir_with_parents (pictures, 0755);
  g_mkdir_with_parents (g_path_get_dirname (hidden), 0755);
  gal_test_write_jpeg (hidden, 8, 8, 0, 0, NULL);
  g_assert_true (g_file_set_contents (empty, "", 0, NULL));
  g_assert_true (g_file_set_contents (text, "x", 1, NULL));
  g_assert_true (g_file_set_contents (video, "not really a video", -1, NULL));
  gal_test_set_mtime (video, v_time);
  g_assert_cmpint (symlink (pictures, loop), ==, 0);
  gal_test_write_jpeg (too_deep, 8, 8, 0, 0, NULL);

  cache = gal_cache_new (cache_file);
  media = gal_scan (roots, cache, dirs, NULL);
  /* the photos, the PNG and the video; not the hidden, the empty, the text, nor what is more than six folders deep;
   * the link back up is not followed into a second copy */
  g_assert_cmpuint (media->len, ==, 4);
  /* newest first: the video (its file's time), the Camera photo, then the two by EXIF and file time */
  g_assert_cmpint (find (media, video), ==, 0);
  g_assert_cmpint (find (media, a), ==, 1);
  g_assert_cmpint (find (media, b), ==, 2);
  g_assert_cmpint (find (media, c), ==, 3);
  g_assert_cmpint (((GalMedia *) media->pdata[1])->taken, ==, local_time (2026, 12, 9, 14, 5, 0));
  /* an EXIF time with its offset is that moment */
  {
    g_autoptr(GTimeZone) zone = g_time_zone_new_identifier ("+05:00");
    g_autoptr(GDateTime) dt = g_date_time_new (zone, 2026, 12, 8, 9, 0, 0);

    g_assert_cmpint (((GalMedia *) media->pdata[2])->taken, ==, g_date_time_to_unix (dt));
  }
  g_assert_cmpint (((GalMedia *) media->pdata[3])->taken, ==, c_time);
  g_assert_true (((GalMedia *) media->pdata[0])->video);
  g_assert_false (((GalMedia *) media->pdata[1])->video);
  /* the Camera's folder is the Camera album */
  g_assert_cmpstr (((GalMedia *) media->pdata[1])->album, ==, GAL_ALBUM_CAMERA);
  g_assert_cmpstr (((GalMedia *) media->pdata[2])->album, ==, trip);
  /* every folder searched is listed, for watching */
  g_assert_true (g_ptr_array_find_with_equal_func (dirs, trip, g_str_equal, NULL));
  g_assert_true (g_ptr_array_find_with_equal_func (dirs, camera, g_str_equal, NULL));
  g_assert_cmpuint (gal_cache_get_reads (cache), ==, 4);

  /* albums: the Camera first, then by their newest item */
  albums = gal_albums (media);
  g_assert_cmpuint (albums->len, ==, 3);
  g_assert_cmpstr (((GalAlbum *) albums->pdata[0])->id, ==, GAL_ALBUM_CAMERA);
  g_assert_null (((GalAlbum *) albums->pdata[0])->name);
  g_assert_cmpstr (((GalAlbum *) albums->pdata[1])->name, ==, "Videos");
  g_assert_cmpstr (((GalAlbum *) albums->pdata[2])->name, ==, "Trip");
  g_assert_cmpuint (((GalAlbum *) albums->pdata[2])->items->len, ==, 2);
  only = gal_media_filter_album (media, trip);
  g_assert_cmpuint (only->len, ==, 2);
  g_clear_pointer (&only, g_ptr_array_unref);
  only = gal_media_filter_videos (media, TRUE);
  g_assert_cmpuint (only->len, ==, 1);
  g_clear_pointer (&only, g_ptr_array_unref);
  /* the pick mode's kinds: pictures by default, newest first as the library has them */
  only = gal_media_filter_types (media, NULL);
  g_assert_cmpuint (only->len, ==, 3);
  g_assert_cmpstr (((GalMedia *) only->pdata[0])->path, ==, a);
  g_assert_cmpstr (((GalMedia *) only->pdata[2])->path, ==, c);
  g_clear_pointer (&only, g_ptr_array_unref);
  only = gal_media_filter_types (media, (const char *[]) { "image/png", NULL });
  g_assert_cmpuint (only->len, ==, 1);
  g_assert_cmpstr (((GalMedia *) only->pdata[0])->path, ==, c);
  g_clear_pointer (&only, g_ptr_array_unref);
  only = gal_media_filter_types (media, (const char *[]) { "image/*", "video/*", NULL });
  g_assert_cmpuint (only->len, ==, 4);
  g_clear_pointer (&only, g_ptr_array_unref);
  only = gal_media_filter_types (media, (const char *[]) { "application/pdf", NULL });
  g_assert_cmpuint (only->len, ==, 0);

  /* the cache: saved, then a new scan reads no file's EXIF again */
  g_assert_true (gal_cache_save (cache));
  g_clear_pointer (&cache, gal_cache_free);
  g_clear_pointer (&media, g_ptr_array_unref);
  cache = gal_cache_new (cache_file);
  media = gal_scan (roots, cache, NULL, NULL);
  g_assert_cmpuint (media->len, ==, 4);
  g_assert_cmpuint (gal_cache_get_reads (cache), ==, 0);
  g_assert_cmpint (find (media, b), ==, 2);
  /* a file changed is read again; one removed leaves the cache at the next save */
  gal_test_write_jpeg (b, 64, 48, 0, 0, &(GalTestExif) { .taken = "2026:12:11 10:00:00" });
  g_unlink (c);
  g_clear_pointer (&media, g_ptr_array_unref);
  media = gal_scan (roots, cache, NULL, NULL);
  g_assert_cmpuint (gal_cache_get_reads (cache), ==, 1);
  g_assert_cmpuint (media->len, ==, 3);
  g_assert_cmpint (find (media, b), ==, 0);
  g_assert_true (gal_cache_save (cache));
  {
    g_autofree char *saved = NULL;

    g_assert_true (g_file_get_contents (cache_file, &saved, NULL, NULL));
    g_assert_true (g_str_has_prefix (saved, "vibeos-gallery-media 1\n"));
    g_assert_null (strstr (saved, c));
    g_assert_nonnull (strstr (saved, b));
  }

  /* one folder alone (a file opened from Files: its folder's photos) */
  g_clear_pointer (&media, g_ptr_array_unref);
  media = gal_scan_folder (trip, cache);
  g_assert_cmpuint (media->len, ==, 1);
  {
    g_autoptr(GalMedia) one = gal_media_new_for_path (a, cache);

    g_assert_nonnull (one);
    g_assert_cmpstr (one->album, ==, GAL_ALBUM_CAMERA);
    g_assert_null (gal_media_new_for_path (text, cache));
  }
  g_unlink (loop);
}

static void
test_order_same_time (void)
{
  /* two Camera photos in the same second: the later name (its milliseconds) first */
  GalMedia x = { .path = "/p/2026-12-09-14-05-00-100.jpg", .taken = 100 };
  GalMedia y = { .path = "/p/2026-12-09-14-05-00-900.jpg", .taken = 100 };
  GalMedia *px = &x, *py = &y;

  g_assert_cmpint (gal_media_compare (&px, &py), >, 0);
  g_assert_cmpint (gal_media_compare (&py, &px), <, 0);
}

/* the pick mode's kinds (gal_media_type_matches) */
static void
test_types (void)
{
  const char *pictures[] = { "image/*", NULL }, *videos[] = { "video/*", NULL }, *any[] = { "*/*", NULL };
  const char *jpeg[] = { "IMAGE/JPEG", NULL }, *both[] = { "image/png", "video/mp4", NULL };

  /* no kinds asked for: pictures */
  g_assert_true (gal_media_type_matches ("image/jpeg", NULL));
  g_assert_true (gal_media_type_matches ("image/png", (const char *[]) { NULL }));
  g_assert_false (gal_media_type_matches ("video/mp4", NULL));
  g_assert_true (gal_media_type_matches ("image/webp", pictures));
  g_assert_false (gal_media_type_matches ("video/webm", pictures));
  g_assert_true (gal_media_type_matches ("video/webm", videos));
  g_assert_true (gal_media_type_matches ("video/webm", any));
  /* a whole type, its case aside */
  g_assert_true (gal_media_type_matches ("image/jpeg", jpeg));
  g_assert_false (gal_media_type_matches ("image/jpegx", jpeg));
  g_assert_true (gal_media_type_matches ("video/mp4", both));
  g_assert_false (gal_media_type_matches ("image/jpeg", both));
  /* every type of a kind, not a longer kind: "imagery/x" is no picture */
  g_assert_false (gal_media_type_matches ("imagery/x", pictures));
  g_assert_false (gal_media_type_matches (NULL, pictures));
  /* by the files' names */
  g_assert_cmpstr (gal_media_type_for_name ("/p/IMG_1.JPG"), ==, "image/jpeg");
  g_assert_true (gal_media_type_matches (gal_media_type_for_name ("/p/clip.mp4"), both));
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, G_TEST_OPTION_ISOLATE_DIRS, NULL);
  g_test_add_func ("/media/names", test_names);
  g_test_add_func ("/media/roots", test_roots);
  g_test_add_func ("/media/scan", test_scan);
  g_test_add_func ("/media/order-same-time", test_order_same_time);
  g_test_add_func ("/media/types", test_types);
  return g_test_run ();
}
