/* The launcher's icon cache never has half a PNG under an icon's name. icons_render () draws an app's icon into
 * ~/.cache/vibeos-launcher/icons/<key>.png, and the shell reads that file (the splash's icon, the colour behind the
 * icon a window flies home into). Written in place, a reader could open it half-written: on 2026-12-18 gdk-pixbuf's
 * loader spun at 100 % CPU on the icon of an app installed a moment before, and the shell froze behind it. The file is
 * now written beside it and renamed over it. inotify tells how the name came to be: by a rename (IN_MOVED_TO) and
 * never opened for writing under its own name (IN_CREATE, IN_MODIFY, IN_CLOSE_WRITE); no file of the write is left
 * over; and where the cache cannot be written the icon is still drawn and nothing is left behind. */
#include "icons.h"
#include "image.h"

#include <cairo.h>
#define G_SETTINGS_ENABLE_BACKEND
#include <gio/gdesktopappinfo.h>
#include <gio/gsettingsbackend.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <sys/inotify.h>
#include <unistd.h>

/* image.c makes textures for the drawing code; not needed here */
GfxTex *
gfx_tex_from_bgra (int w, int h, const void *pixels, int stride)
{
  return NULL;
}

static char *srcdir;

/* the pack "testpack" in the user's data folder: one drawable, "art", for vibeos.Test */
static void
put_pack (void)
{
  g_autofree char *pack = g_build_filename (g_get_user_data_dir (), "vibeos-launcher", "iconpacks", "testpack", NULL);
  g_autofree char *icons = g_build_filename (pack, "icons", NULL);
  g_assert_cmpint (g_mkdir_with_parents (icons, 0755), ==, 0);
  g_autofree char *meta = g_build_filename (pack, "pack.json", NULL);
  g_assert_true (g_file_set_contents (meta, "{\"id\": \"testpack\", \"title\": \"Test\", \"scale\": 0.62, \"shape\": null, "
                                      "\"iconback\": [], \"iconmask\": [], \"iconupon\": []}", -1, NULL));
  g_autofree char *map = g_build_filename (pack, "gnome-map.json", NULL);
  g_assert_true (g_file_set_contents (map, "{\"vibeos.Test.desktop\": \"art\"}", -1, NULL));
  g_autofree char *art = g_build_filename (icons, "art.png", NULL);
  cairo_surface_t *s = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, 192, 192);
  cairo_t *cr = cairo_create (s);
  cairo_set_source_rgb (cr, 0.2, 0.4, 0.8);
  cairo_paint (cr);
  cairo_destroy (cr);
  g_assert_cmpint (cairo_surface_write_to_png (s, art), ==, CAIRO_STATUS_SUCCESS);
  cairo_surface_destroy (s);

  g_autofree char *apps = g_build_filename (g_get_user_data_dir (), "applications", NULL);
  g_assert_cmpint (g_mkdir_with_parents (apps, 0755), ==, 0);
  g_autofree char *desktop = g_build_filename (apps, "vibeos.Test.desktop", NULL);
  g_assert_true (g_file_set_contents (desktop, "[Desktop Entry]\nType=Application\nName=Test\nExec=true\nIcon=vibeos.Test\n",
                                      -1, NULL));
}

/* vibeos.Shell from the source tree, compiled into a folder of the test's own, in memory, its pack the test's */
static GSettings *
settings_new (void)
{
  g_autofree char *dir = g_build_filename (g_get_user_cache_dir (), "schemas", NULL);
  g_assert_cmpint (g_mkdir_with_parents (dir, 0755), ==, 0);
  g_autofree char *from = g_build_filename (srcdir, "data", "vibeos.Shell.gschema.xml", NULL);
  g_autofree char *to = g_build_filename (dir, "vibeos.Shell.gschema.xml", NULL);
  g_autofree char *xml = NULL;
  gsize len;
  g_assert_true (g_file_get_contents (from, &xml, &len, NULL));
  g_assert_true (g_file_set_contents (to, xml, len, NULL));
  const char *argv[] = { "glib-compile-schemas", dir, NULL };
  int status;
  g_assert_true (g_spawn_sync (NULL, (char **) argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL, &status, NULL));
  g_assert_true (g_spawn_check_wait_status (status, NULL));
  g_autoptr (GSettingsSchemaSource) source = g_settings_schema_source_new_from_directory (dir, NULL, FALSE, NULL);
  g_assert_nonnull (source);
  g_autoptr (GSettingsSchema) schema = g_settings_schema_source_lookup (source, "vibeos.Shell", FALSE);
  g_assert_nonnull (schema);
  g_autoptr (GSettingsBackend) backend = g_memory_settings_backend_new ();
  GSettings *settings = g_settings_new_full (schema, backend, NULL);
  g_settings_set_string (settings, "icon-pack", "testpack");
  g_settings_set_string (settings, "icon-shape", "squircle");
  return settings;
}

/* the files in the cache folder now */
static GPtrArray *
listing (const char *dir)
{
  GPtrArray *names = g_ptr_array_new_with_free_func (g_free);
  g_autoptr (GDir) d = g_dir_open (dir, 0, NULL);
  const char *name;
  while (d && (name = g_dir_read_name (d)))
    g_ptr_array_add (names, g_strdup (name));
  return names;
}

static void
test_written_whole (void)
{
  /* gdk-pixbuf knows a PNG by GIO's MIME database (shared-mime-info), which the isolated data folders lack: the
   * system's is added to them for that alone (GLib's own data folders, where the pack is looked for, stay isolated) */
  g_autofree char *data_dirs = g_strdup_printf ("%s:/usr/share", g_getenv ("XDG_DATA_DIRS"));
  g_setenv ("XDG_DATA_DIRS", data_dirs, TRUE);
  /* gdk-pixbuf 2.44 (Debian sid, as on the phone) reads PNGs through glycin, which finds its loaders in GLib's system
   * data folders (glycin-loaders/2+/conf.d), the isolated ones: the system's are linked into the first of them, else
   * no PNG is read at all. gdk-pixbuf 2.42 reads PNGs itself and has no such folder */
  const char *const *system_dirs = g_get_system_data_dirs ();
  if (system_dirs[0] && g_file_test ("/usr/share/glycin-loaders", G_FILE_TEST_IS_DIR))
    {
      g_autofree char *link = g_build_filename (system_dirs[0], "glycin-loaders", NULL);
      g_assert_cmpint (g_mkdir_with_parents (system_dirs[0], 0755), ==, 0);
      g_assert_cmpint (symlink ("/usr/share/glycin-loaders", link), ==, 0);
    }
  put_pack ();
  g_autoptr (GSettings) settings = settings_new ();
  Icons *icons = icons_new (settings);
  g_autoptr (GDesktopAppInfo) info = g_desktop_app_info_new ("vibeos.Test.desktop");
  g_assert_nonnull (info);
  g_autofree char *cache = g_build_filename (g_get_user_cache_dir (), "vibeos-launcher", "icons", NULL);
  g_assert_null (icons_cached_path (icons, G_APP_INFO (info), 96));

  int in = inotify_init1 (IN_NONBLOCK | IN_CLOEXEC);
  g_assert_cmpint (in, >=, 0);
  g_assert_cmpint (inotify_add_watch (in, cache, IN_CREATE | IN_MODIFY | IN_CLOSE_WRITE | IN_MOVED_TO), >=, 0);

  g_autoptr (GdkPixbuf) drawn = icons_render (icons, G_APP_INFO (info), 96);
  g_assert_nonnull (drawn);
  g_autofree char *path = icons_cached_path (icons, G_APP_INFO (info), 96);
  g_assert_nonnull (path);
  g_autofree char *name = g_path_get_basename (path);

  /* how the name came to be */
  char buf[16384] __attribute__ ((aligned (__alignof__ (struct inotify_event))));
  gboolean moved_in = FALSE, written_in_place = FALSE;
  ssize_t n;
  while ((n = read (in, buf, sizeof buf)) > 0) {
    for (char *p = buf; p < buf + n;) {
      struct inotify_event *e = (struct inotify_event *) p;
      if (e->len && !g_strcmp0 (e->name, name)) {
        if (e->mask & IN_MOVED_TO)
          moved_in = TRUE;
        if (e->mask & (IN_CREATE | IN_MODIFY | IN_CLOSE_WRITE)) {
          written_in_place = TRUE;
          g_test_message ("%s: %s%s%s", name, e->mask & IN_CREATE ? "IN_CREATE " : "",
                          e->mask & IN_MODIFY ? "IN_MODIFY " : "", e->mask & IN_CLOSE_WRITE ? "IN_CLOSE_WRITE" : "");
        }
      }
      p += sizeof (struct inotify_event) + e->len;
    }
  }
  close (in);
  g_assert_false (written_in_place);    /* never opened for writing under its own name */
  g_assert_true (moved_in);             /* it came whole, by a rename */

  /* the whole icon, and nothing else in the folder */
  g_autoptr (GError) error = NULL;
  g_autoptr (GdkPixbuf) read_back = gdk_pixbuf_new_from_file (path, &error);
  g_assert_no_error (error);
  g_assert_cmpint (gdk_pixbuf_get_width (read_back), ==, 96);
  g_autoptr (GPtrArray) files = listing (cache);
  g_assert_cmpuint (files->len, ==, 1);
  g_assert_cmpstr (files->pdata[0], ==, name);

  /* the cache cannot be written (a full disk, a read-only home): the icon is still drawn, and nothing is left */
  g_assert_cmpint (g_unlink (path), ==, 0);
  g_assert_cmpint (g_chmod (cache, 0500), ==, 0);
  if (access (cache, W_OK) == 0) {
    g_test_message ("running as root: the read-only cache is not checked");
  } else {
    g_test_expect_message (G_LOG_DOMAIN, G_LOG_LEVEL_WARNING, "icon cache: *");
    g_autoptr (GdkPixbuf) again = icons_render (icons, G_APP_INFO (info), 96);
    g_test_assert_expected_messages ();
    g_assert_nonnull (again);
    g_autoptr (GPtrArray) none = listing (cache);
    g_assert_cmpuint (none->len, ==, 0);
    g_assert_null (icons_cached_path (icons, G_APP_INFO (info), 96));
  }
  g_assert_cmpint (g_chmod (cache, 0755), ==, 0);
  icons_free (icons);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, G_TEST_OPTION_ISOLATE_DIRS, NULL);
  srcdir = g_strdup (SRCDIR);
  g_test_add_func ("/icon-cache/written-whole", test_written_whole);
  return g_test_run ();
}
