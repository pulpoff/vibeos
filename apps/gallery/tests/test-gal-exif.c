/* The details' EXIF (gal-exif.h): when, the camera, exposure, the place, the description; on generated JPEGs. */
#include "gal-exif.h"
#include "gal-test-images.h"

#include <math.h>

static void
test_full (void)
{
  g_autofree char *path = g_build_filename (g_get_home_dir (), "full.jpg", NULL);
  GalTestExif x = {
    .taken = "2026:12:09 14:05:30", .offset = "+01:00", .make = "Samsung", .model = "SM-G970F",
    .description = "A test picture", .orientation = 6, .gps = TRUE, .latitude = 52.52, .longitude = -13.405,
    .altitude = -12.5, .fnumber = 1.8, .exposure = 1.0 / 120, .focal = 4.3, .iso = 50,
  };
  g_autoptr(GalExif) exif = NULL;
  g_autoptr(GTimeZone) zone = g_time_zone_new_identifier ("+01:00");
  g_autoptr(GDateTime) dt = g_date_time_new (zone, 2026, 12, 9, 14, 5, 30);
  gint64 taken = 0;

  gal_test_write_jpeg (path, 80, 60, 0xff0000, 0x0000ff, &x);
  exif = gal_exif_read (path);
  g_assert_nonnull (exif);
  g_assert_true (exif->has_taken);
  g_assert_cmpint (exif->taken, ==, g_date_time_to_unix (dt));
  g_assert_cmpstr (exif->taken_text, ==, "2026:12:09 14:05:30");
  g_assert_cmpstr (exif->offset, ==, "+01:00");
  g_assert_cmpstr (exif->make, ==, "Samsung");
  g_assert_cmpstr (exif->model, ==, "SM-G970F");
  g_assert_cmpstr (exif->description, ==, "A test picture");
  g_assert_cmpint (exif->orientation, ==, 6);
  g_assert_cmpint (exif->iso, ==, 50);
  g_assert_cmpfloat_with_epsilon (exif->fnumber, 1.8, 1e-4);
  g_assert_cmpfloat_with_epsilon (exif->exposure, 1.0 / 120, 1e-4);
  g_assert_cmpfloat_with_epsilon (exif->focal_length, 4.3, 1e-4);
  g_assert_true (exif->has_location);
  g_assert_cmpfloat_with_epsilon (exif->latitude, 52.52, 1e-4);
  g_assert_cmpfloat_with_epsilon (exif->longitude, -13.405, 1e-4);
  g_assert_true (exif->has_altitude);
  g_assert_cmpfloat_with_epsilon (exif->altitude, -12.5, 1e-4);
  g_assert_true (gal_exif_read_taken (path, &taken));
  g_assert_cmpint (taken, ==, exif->taken);
}

static void
test_fallbacks (void)
{
  g_autofree char *dt_only = g_build_filename (g_get_home_dir (), "dt.jpg", NULL);
  g_autofree char *none = g_build_filename (g_get_home_dir (), "none.jpg", NULL);
  g_autofree char *zero = g_build_filename (g_get_home_dir (), "zero.jpg", NULL);
  g_autofree char *png = g_build_filename (g_get_home_dir (), "a.png", NULL);
  g_autoptr(GalExif) exif = NULL;
  gint64 taken = 0;

  /* IFD0's DateTime when there is no DateTimeOriginal; local time without an offset */
  gal_test_write_jpeg (dt_only, 16, 16, 0, 0, &(GalTestExif) { .date_time = "2025:01:02 03:04:05" });
  g_assert_true (gal_exif_read_taken (dt_only, &taken));
  {
    g_autoptr(GDateTime) dt = g_date_time_new_local (2025, 1, 2, 3, 4, 5);

    g_assert_cmpint (taken, ==, g_date_time_to_unix (dt));
  }
  exif = gal_exif_read (dt_only);
  g_assert_false (exif->has_location);
  g_assert_null (exif->make);
  g_assert_cmpfloat (exif->fnumber, ==, 0);
  /* no EXIF at all, a camera whose clock was never set, a PNG: no time */
  gal_test_write_jpeg (none, 16, 16, 0, 0, NULL);
  g_assert_false (gal_exif_read_taken (none, &taken));
  g_assert_null (gal_exif_read (none));
  gal_test_write_jpeg (zero, 16, 16, 0, 0, &(GalTestExif) { .taken = "0000:00:00 00:00:00" });
  g_assert_false (gal_exif_read_taken (zero, &taken));
  gal_test_write_png (png, 8, 8, 0);
  g_assert_false (gal_exif_read_taken (png, &taken));
  g_assert_false (gal_exif_read_taken ("/nonexistent/x.jpg", &taken));
}

static void
test_format (void)
{
  struct { char *(*f) (double); double v; const char *s; } cases[] = {
    { gal_exif_format_fnumber, 1.8, "ƒ/1.8" },
    { gal_exif_format_fnumber, 11, "ƒ/11" },
    { gal_exif_format_exposure, 1.0 / 120, "1/120 s" },
    { gal_exif_format_exposure, 0.5, "0.5 s" },
    { gal_exif_format_exposure, 2, "2 s" },
    { gal_exif_format_focal, 4.3, "4.3 mm" },
    { gal_exif_format_focal, 26, "26 mm" },
  };

  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      g_autofree char *s = cases[i].f (cases[i].v);

      g_assert_cmpstr (s, ==, cases[i].s);
    }
  {
    g_autofree char *s = gal_exif_format_location (-33.8568, 151.2153);

    g_assert_cmpstr (s, ==, "33.85680° S, 151.21530° E");
  }
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, G_TEST_OPTION_ISOLATE_DIRS, NULL);
  g_test_add_func ("/exif/full", test_full);
  g_test_add_func ("/exif/fallbacks", test_fallbacks);
  g_test_add_func ("/exif/format", test_format);
  return g_test_run ();
}
