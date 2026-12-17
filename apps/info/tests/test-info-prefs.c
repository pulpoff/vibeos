/* Info's settings (info-prefs.h): the defaults, a round trip through the file, a file from an older or newer Info */
#include "info-prefs.h"

#include <glib/gstdio.h>

static void
test_round_trip (void)
{
  g_autofree char *dir = g_dir_make_tmp ("info-XXXXXX", NULL);
  g_autofree char *path = g_build_filename (dir, "sub", "settings.ini", NULL);
  g_autofree char *sub = g_path_get_dirname (path);
  InfoPrefs prefs, back;
  g_autoptr(GError) error = NULL;

  g_assert_false (info_prefs_load (&back, path));
  g_assert_false (back.fahrenheit);
  g_assert_true (back.gpu && back.cpu_load && back.sensors);
  info_prefs_defaults (&prefs);
  prefs.fahrenheit = TRUE;
  prefs.sensors = FALSE;
  g_assert_true (info_prefs_save (&prefs, path, &error));
  g_assert_no_error (error);
  g_assert_true (info_prefs_load (&back, path));
  g_assert_true (back.fahrenheit);
  g_assert_false (back.sensors);
  g_assert_true (back.gpu && back.cpu_load);
  g_unlink (path);
  g_rmdir (sub);
  g_rmdir (dir);
}

static void
test_partial (void)
{
  g_autofree char *dir = g_dir_make_tmp ("info-XXXXXX", NULL);
  g_autofree char *path = g_build_filename (dir, "settings.ini", NULL);
  InfoPrefs prefs;

  /* a key this Info does not know, one it does, a value it cannot read */
  g_assert_true (g_file_set_contents (path, "[Info]\nfuture=3\ngpu=false\ncpu-load=perhaps\n", -1, NULL));
  g_assert_true (info_prefs_load (&prefs, path));
  g_assert_false (prefs.gpu);
  g_assert_true (prefs.cpu_load);
  g_assert_false (prefs.fahrenheit);
  g_unlink (path);
  g_rmdir (dir);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/prefs/round-trip", test_round_trip);
  g_test_add_func ("/prefs/partial", test_partial);
  return g_test_run ();
}
