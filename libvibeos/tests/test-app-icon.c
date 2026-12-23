/* test-app-icon: an app's icon from the launcher's icon pack picked (vibeos-app-icon.h), in a data dir and a schema
 * dir of the test's own: the pack's picture of an app it maps, of an Android app by its package, none for an app it
 * does not map or a drawable it has no picture of, the pack read again when another is picked, and the app's own
 * icon without one. argv[1]: vibeos.Shell.gschema.xml. */
#include "vibeos-app-icon.h"

#include <gio/gdesktopappinfo.h>
#include <glib/gstdio.h>
#include <string.h>

static char *home;

static void
put (const char *path, const char *text)
{
  g_autofree char *full = g_build_filename (home, path, NULL);
  g_autofree char *dir = g_path_get_dirname (full);

  g_assert_cmpint (g_mkdir_with_parents (dir, 0700), ==, 0);
  g_assert_true (g_file_set_contents (full, text, -1, NULL));
}

static void
rm_tree (const char *path)
{
  g_autoptr (GDir) dir = g_file_test (path, G_FILE_TEST_IS_SYMLINK) ? NULL : g_dir_open (path, 0, NULL);
  const char *name;

  while (dir && (name = g_dir_read_name (dir)))
    {
      g_autofree char *child = g_build_filename (path, name, NULL);
      rm_tree (child);
    }
  g_remove (path);
}

/* the file the icon is, relative to the data dir, or NULL */
static char *
icon_path (GIcon *icon)
{
  g_autofree char *path = NULL;

  if (!icon)
    return NULL;
  g_assert_true (G_IS_FILE_ICON (icon));
  path = g_file_get_path (g_file_icon_get_file (G_FILE_ICON (icon)));
  g_assert_true (g_str_has_prefix (path, home));
  return g_strdup (path + strlen (home) + 1);
}

static char *
pack_path (const char *desktop_id)
{
  g_autoptr (GIcon) icon = vibeos_app_icon_from_pack (desktop_id);
  return icon_path (icon);
}

static void
test_pack (void)
{
  g_autoptr (GSettings) shell = g_settings_new ("vibeos.Shell");
  g_autofree char *p = NULL;

  /* no pack picked, then one that is not there */
  g_assert_null (vibeos_app_icon_from_pack ("org.example.Mapped.desktop"));
  g_settings_set_string (shell, "icon-pack", "nowhere");
  g_assert_null (vibeos_app_icon_from_pack ("org.example.Mapped.desktop"));

  g_settings_set_string (shell, "icon-pack", "test");
  g_assert_cmpstr ((p = pack_path ("org.example.Mapped.desktop")), ==, "vibeos-launcher/iconpacks/test/icons/mapped.png");
  g_clear_pointer (&p, g_free);
  g_assert_cmpstr ((p = pack_path ("waydroid.com.example.droid.desktop")), ==,
                   "vibeos-launcher/iconpacks/test/icons/droid.png");
  g_clear_pointer (&p, g_free);
  /* an app the pack does not map, a drawable without its picture, a name that is a path, and an Android app's package
   * that is mapped only as a desktop id */
  g_assert_null (vibeos_app_icon_from_pack ("org.example.Other.desktop"));
  g_assert_null (vibeos_app_icon_from_pack ("org.example.Missing.desktop"));
  g_assert_null (vibeos_app_icon_from_pack ("org.example.Escape.desktop"));
  g_assert_null (vibeos_app_icon_from_pack ("waydroid.org.example.Mapped.desktop"));
  g_assert_null (vibeos_app_icon_from_pack (NULL));

  /* another pack, and back: each read when it is picked */
  g_settings_set_string (shell, "icon-pack", "second");
  g_assert_cmpstr ((p = pack_path ("org.example.Mapped.desktop")), ==,
                   "vibeos-launcher/iconpacks/second/icons/other.png");
  g_clear_pointer (&p, g_free);
  g_assert_null (vibeos_app_icon_from_pack ("waydroid.com.example.droid.desktop"));
  g_settings_set_string (shell, "icon-pack", "../test");
  g_assert_null (vibeos_app_icon_from_pack ("org.example.Mapped.desktop"));
  g_settings_set_string (shell, "icon-pack", "test");
  g_assert_cmpstr ((p = pack_path ("org.example.Mapped.desktop")), ==, "vibeos-launcher/iconpacks/test/icons/mapped.png");
}

static void
test_app (void)
{
  g_autoptr (GSettings) shell = g_settings_new ("vibeos.Shell");
  g_autoptr (GDesktopAppInfo) mapped = g_desktop_app_info_new ("org.example.Mapped.desktop");
  g_autoptr (GDesktopAppInfo) other = g_desktop_app_info_new ("org.example.Other.desktop");
  g_autoptr (GIcon) a = NULL, b = NULL, c = NULL, d = NULL;
  g_autofree char *p = NULL;

  g_assert_nonnull (mapped);
  g_assert_nonnull (other);
  g_settings_set_string (shell, "icon-pack", "test");
  a = vibeos_app_icon (G_APP_INFO (mapped));
  g_assert_cmpstr ((p = icon_path (a)), ==, "vibeos-launcher/iconpacks/test/icons/mapped.png");
  /* its own icon, where the pack has none, and with no pack */
  b = vibeos_app_icon (G_APP_INFO (other));
  g_assert_true (g_icon_equal (b, g_app_info_get_icon (G_APP_INFO (other))));
  g_settings_set_string (shell, "icon-pack", "");
  c = vibeos_app_icon (G_APP_INFO (mapped));
  g_assert_true (g_icon_equal (c, g_app_info_get_icon (G_APP_INFO (mapped))));
  /* no app: a generic application's */
  d = vibeos_app_icon (NULL);
  g_assert_true (G_IS_THEMED_ICON (d));
}

int
main (int argc, char **argv)
{
  g_autofree char *schema = NULL;
  g_autofree char *compiler = NULL;
  int status = 0;

  g_test_init (&argc, &argv, NULL);
  g_assert_cmpint (argc, >=, 2);
  home = g_dir_make_tmp ("test-app-icon-XXXXXX", NULL);
  g_assert_nonnull (home);

  /* the launcher's schema, compiled in the test's own dir, before anything asks for a schema */
  g_assert_true (g_file_get_contents (argv[1], &schema, NULL, NULL));
  put ("schemas/vibeos.Shell.gschema.xml", schema);
  {
    g_autofree char *dir = g_build_filename (home, "schemas", NULL);
    const char *cmd[] = { "glib-compile-schemas", dir, NULL };

    g_assert_true (g_spawn_sync (NULL, (char **) cmd, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL, &status,
                                 NULL));
    g_assert_true (g_spawn_check_wait_status (status, NULL));
    g_setenv ("GSETTINGS_SCHEMA_DIR", dir, TRUE);
  }
  g_setenv ("GSETTINGS_BACKEND", "memory", TRUE);
  g_setenv ("XDG_DATA_HOME", home, TRUE);
  g_setenv ("XDG_DATA_DIRS", "/nonexistent", TRUE);

  /* two packs; the pictures need only be there */
  put ("vibeos-launcher/iconpacks/test/pack.json", "{ \"title\": \"Test\" }");
  put ("vibeos-launcher/iconpacks/test/gnome-map.json",
       "{ \"org.example.Mapped.desktop\": \"mapped\", \"org.example.Missing.desktop\": \"missing\",\n"
       "  \"org.example.Escape.desktop\": \"../../test/icons/mapped\" }");
  put ("vibeos-launcher/iconpacks/test/appfilter.json", "{ \"com.example.droid\": \"droid\" }");
  put ("vibeos-launcher/iconpacks/test/icons/mapped.png", "png");
  put ("vibeos-launcher/iconpacks/test/icons/droid.png", "png");
  put ("vibeos-launcher/iconpacks/second/gnome-map.json", "{ \"org.example.Mapped.desktop\": \"other\" }");
  put ("vibeos-launcher/iconpacks/second/icons/other.png", "png");
  /* two apps, with icons of their own */
  put ("applications/org.example.Mapped.desktop",
       "[Desktop Entry]\nType=Application\nName=Mapped\nExec=true\nIcon=org.example.Mapped\n");
  put ("applications/org.example.Other.desktop",
       "[Desktop Entry]\nType=Application\nName=Other\nExec=true\nIcon=org.example.Other\n");

  g_test_add_func ("/app-icon/pack", test_pack);
  g_test_add_func ("/app-icon/app", test_app);
  status = g_test_run ();
  rm_tree (home);
  return status;
}
