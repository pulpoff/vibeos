/* Delete to the Recycle Bin, and Undo (gal-trash.h): the file goes to the freedesktop.org trash GNOME and Files use,
 * with its info file, and comes back to where it was; the latest of two deletions of the same name comes back. */
#include "gal-trash.h"
#include "gal-test-images.h"

#include <glib/gstdio.h>

static void
test_trash_and_restore (void)
{
  g_autofree char *dir = g_build_filename (g_get_home_dir (), "Pictures", "Trip", NULL);
  g_autofree char *path = g_build_filename (dir, "photo #1.jpg", NULL);
  g_autofree char *trash = g_build_filename (g_get_user_data_dir (), "Trash", NULL);
  g_autofree char *info_dir = g_build_filename (trash, "info", NULL);
  g_autoptr(GError) error = NULL;
  g_autofree char *second = NULL;
  gsize n = 0, second_len = 0;

  g_mkdir_with_parents (dir, 0755);
  gal_test_write_jpeg (path, 16, 16, 0xff0000, 0xff0000, NULL);
  g_assert_true (gal_trash_file (path, NULL, &error));
  g_assert_no_error (error);
  g_assert_false (g_file_test (path, G_FILE_TEST_EXISTS));
  /* in the home trash, with an info file naming where it was */
  {
    g_autoptr(GDir) d = g_dir_open (info_dir, 0, NULL);
    const char *name;

    g_assert_nonnull (d);
    while ((name = g_dir_read_name (d)))
      n++;
    g_assert_cmpuint (n, ==, 1);
  }
  /* the same name deleted again (a new photo there): the latest deletion comes back */
  gal_test_write_jpeg (path, 16, 16, 0x0000ff, 0x0000ff, NULL);
  g_assert_true (g_file_get_contents (path, &second, &second_len, NULL));
  g_usleep (1100 * 1000);   /* DeletionDate is to the second */
  g_assert_true (gal_trash_file (path, NULL, &error));
  g_assert_true (gal_trash_restore (path, &error));
  g_assert_no_error (error);
  {
    g_autofree char *back = NULL;
    gsize len = 0;

    g_assert_true (g_file_get_contents (path, &back, &len, NULL));
    g_assert_cmpmem (back, len, second, second_len);
  }
  /* with a file there again, nothing is overwritten */
  g_assert_false (gal_trash_restore (path, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS);
  g_clear_error (&error);
  /* the first one, once the place is free */
  g_unlink (path);
  g_assert_true (gal_trash_restore (path, &error));
  g_assert_no_error (error);
  g_assert_true (g_file_test (path, G_FILE_TEST_EXISTS));
  /* nothing more in the trash for it */
  g_unlink (path);
  g_assert_false (gal_trash_restore (path, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
  g_clear_error (&error);
  /* its folder gone meanwhile: made again */
  gal_test_write_jpeg (path, 16, 16, 0, 0, NULL);
  g_assert_true (gal_trash_file (path, NULL, &error));
  g_assert_cmpint (g_rmdir (dir), ==, 0);
  g_assert_true (gal_trash_restore (path, &error));
  g_assert_no_error (error);
  g_assert_true (g_file_test (path, G_FILE_TEST_EXISTS));
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, G_TEST_OPTION_ISOLATE_DIRS, NULL);
  g_test_add_func ("/trash/trash-and-restore", test_trash_and_restore);
  return g_test_run ();
}
