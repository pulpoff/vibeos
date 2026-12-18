/* An app installed while the launcher runs gets its own icon: the icon theme's folders are listed once and kept, and
 * image_theme_reset () (tiles.c, before the icons are drawn again) lists them anew. Before 12-18 the reset kept the
 * themes with their old lists, and the new app had the generic icon till the launcher restarted. */
#include "image.h"

#include <glib.h>
#include <glib/gstdio.h>

/* image.c makes textures for the drawing code; not needed here */
GfxTex *
gfx_tex_from_bgra (int w, int h, const void *pixels, int stride)
{
  return NULL;
}

static const char svg[] = "<svg xmlns='http://www.w3.org/2000/svg' width='48' height='48'>"
                          "<rect width='48' height='48' fill='#3584e4'/></svg>";

static char *
put_icon (const char *apps, const char *name)
{
  g_autofree char *file = g_strdup_printf ("%s.svg", name);
  char *path = g_build_filename (apps, file, NULL);
  g_assert_true (g_file_set_contents (path, svg, -1, NULL));
  return path;
}

static void
test_installed_later (void)
{
  /* hicolor under the user's data folder, as /usr/share/icons/hicolor is laid out */
  g_autofree char *theme = g_build_filename (g_get_user_data_dir (), "icons", "hicolor", NULL);
  g_autofree char *apps = g_build_filename (theme, "scalable", "apps", NULL);
  g_autofree char *index = g_build_filename (theme, "index.theme", NULL);
  g_assert_cmpint (g_mkdir_with_parents (apps, 0755), ==, 0);
  g_assert_true (g_file_set_contents (index,
                                      "[Icon Theme]\nName=Hicolor\nDirectories=scalable/apps\n\n"
                                      "[scalable/apps]\nSize=128\nMinSize=8\nMaxSize=512\nType=Scalable\n",
                                      -1, NULL));
  g_autofree char *old = put_icon (apps, "vibeos.Old");

  g_autofree char *found = image_icon_path ("vibeos.Old", 96);
  g_assert_cmpstr (found, ==, old);
  g_assert_null (image_icon_path ("vibeos.New", 96));     /* not installed yet: the folder is listed now */

  /* apt installs the app: its icon lands in the folder already listed */
  g_autofree char *new = put_icon (apps, "vibeos.New");
  image_theme_reset ();
  g_autofree char *after = image_icon_path ("vibeos.New", 96);
  g_assert_cmpstr (after, ==, new);
  g_autofree char *still = image_icon_path ("vibeos.Old", 96);
  g_assert_cmpstr (still, ==, old);

  /* and removed: it goes too, once the theme is read again */
  g_assert_cmpint (g_unlink (new), ==, 0);
  image_theme_reset ();
  g_assert_null (image_icon_path ("vibeos.New", 96));

  /* a reset before anything was looked up is harmless */
  image_theme_reset ();
  image_theme_reset ();
  g_autofree char *again = image_icon_path ("vibeos.Old", 96);
  g_assert_cmpstr (again, ==, old);
}

int
main (int argc, char **argv)
{
  g_setenv ("GSETTINGS_BACKEND", "memory", TRUE);
  g_test_init (&argc, &argv, G_TEST_OPTION_ISOLATE_DIRS, NULL);
  g_test_add_func ("/icon-theme/installed-later", test_installed_later);
  return g_test_run ();
}
