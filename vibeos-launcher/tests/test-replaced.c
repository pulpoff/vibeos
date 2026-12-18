/* A phone's saved home screen when VibeOS's own app comes for GNOME's (apps.c's apps_replaced, model_reconcile): with
 * the Gallery and Documents installed, GNOME's Image Viewer and Papers are no longer among the launcher's apps, even
 * while they are still installed, and the Gallery and Documents take their places on the dock and the pages (their own
 * icons, put on free cells when they were installed, give way); the layout is saved so. Without the Gallery, the Image
 * Viewer keeps its place. And the shipped home screens (the launcher's and the image's) name neither of GNOME's viewers
 * and both of ours. */
#include "apps.h"
#include "model.h"

#include <json-glib/json-glib.h>

#include <string.h>

static void
write_app (const char *dir, const char *id, const char *name)
{
  g_autofree char *path = g_build_filename (dir, id, NULL);
  g_autofree char *text = g_strdup_printf ("[Desktop Entry]\nType=Application\nName=%s\nExec=true\n", name);

  g_assert_true (g_file_set_contents (path, text, -1, NULL));
}

static void
write_layout (const char *json)
{
  g_autofree char *dir = g_build_filename (g_get_user_config_dir (), "vibeos-launcher", NULL);
  g_autofree char *path = g_build_filename (dir, "layout.json", NULL);

  g_assert_cmpint (g_mkdir_with_parents (dir, 0700), ==, 0);
  g_assert_true (g_file_set_contents (path, json, -1, NULL));
}

static guint
count_on_home (Model *m, const char *id)
{
  guint n = 0;

  for (guint i = 0; i < m->dock->len; i++)
    n += !g_strcmp0 (m->dock->pdata[i], id);
  for (guint p = 0; p < m->pages->len; p++)
    {
      GPtrArray *page = m->pages->pdata[p];

      for (guint i = 0; i < page->len; i++)
        n += !g_strcmp0 (page->pdata[i], id);
    }
  return n;
}

static const char *
cell (GPtrArray *cells, guint i)
{
  return i < cells->len ? cells->pdata[i] : NULL;
}

#define LAYOUT                                                                                                        \
  "{\"columns\": 5, \"rows\": 5,"                                                                                     \
  " \"dock\": [\"vibeos.Dialer.desktop\", \"org.gnome.Loupe.desktop\"],"                                              \
  " \"pages\": [[\"org.gnome.Papers.desktop\", null, \"vibeos.Gallery.desktop\", \"vibeos.Documents.desktop\"]]}"

static void
test_replaced (void)
{
  g_autofree char *apps_dir = g_build_filename (g_get_user_data_dir (), "applications", NULL);
  g_autoptr (GHashTable) apps = NULL;
  g_autofree char *saved = NULL;
  g_autofree char *saved_path = g_build_filename (g_get_user_config_dir (), "vibeos-launcher", "layout.json", NULL);
  Model *m;

  g_assert_cmpint (g_mkdir_with_parents (apps_dir, 0700), ==, 0);
  write_app (apps_dir, "vibeos.Dialer.desktop", "Phone");
  write_app (apps_dir, "org.gnome.Loupe.desktop", "Image Viewer");
  write_app (apps_dir, "org.gnome.Papers.desktop", "Papers");
  write_app (apps_dir, "vibeos.Gallery.desktop", "Gallery");
  write_app (apps_dir, "vibeos.Documents.desktop", "Documents");
  write_layout (LAYOUT);

  /* GNOME's viewers, still installed, are not the launcher's apps once ours are */
  apps = apps_installed ();
  g_assert_true (g_hash_table_contains (apps, "vibeos.Gallery.desktop"));
  g_assert_true (g_hash_table_contains (apps, "vibeos.Documents.desktop"));
  g_assert_false (g_hash_table_contains (apps, "org.gnome.Loupe.desktop"));
  g_assert_false (g_hash_table_contains (apps, "org.gnome.Papers.desktop"));

  m = model_new (5, 5, 5);
  model_load (m, apps);
  /* the Image Viewer's dock slot is the Gallery's, Papers' cell Documents'; each of ours once */
  g_assert_cmpstr (cell (m->dock, 0), ==, "vibeos.Dialer.desktop");
  g_assert_cmpstr (cell (m->dock, 1), ==, "vibeos.Gallery.desktop");
  g_assert_cmpstr (cell (m->pages->pdata[0], 0), ==, "vibeos.Documents.desktop");
  g_assert_cmpuint (count_on_home (m, "vibeos.Gallery.desktop"), ==, 1);
  g_assert_cmpuint (count_on_home (m, "vibeos.Documents.desktop"), ==, 1);
  g_assert_false (model_on_home (m, "org.gnome.Loupe.desktop"));
  g_assert_false (model_on_home (m, "org.gnome.Papers.desktop"));
  model_free (m);
  /* and saved so */
  g_assert_true (g_file_get_contents (saved_path, &saved, NULL, NULL));
  g_assert_null (strstr (saved, "org.gnome.Loupe"));
  g_assert_null (strstr (saved, "org.gnome.Papers"));
  g_assert_nonnull (strstr (saved, "vibeos.Gallery.desktop"));
}

/* without the Gallery, the Image Viewer stays where it is (and Documents still takes Papers' place) */
static void
test_not_replaced (void)
{
  g_autofree char *apps_dir = g_build_filename (g_get_user_data_dir (), "applications", NULL);
  g_autoptr (GHashTable) apps = NULL;
  Model *m;

  g_assert_cmpint (g_mkdir_with_parents (apps_dir, 0700), ==, 0);
  write_app (apps_dir, "vibeos.Dialer.desktop", "Phone");
  write_app (apps_dir, "org.gnome.Loupe.desktop", "Image Viewer");
  write_app (apps_dir, "org.gnome.Papers.desktop", "Papers");
  write_app (apps_dir, "vibeos.Documents.desktop", "Documents");
  write_layout (LAYOUT);

  apps = apps_installed ();
  g_assert_true (g_hash_table_contains (apps, "org.gnome.Loupe.desktop"));
  m = model_new (5, 5, 5);
  model_load (m, apps);
  g_assert_cmpstr (cell (m->dock, 1), ==, "org.gnome.Loupe.desktop");
  g_assert_cmpstr (cell (m->pages->pdata[0], 0), ==, "vibeos.Documents.desktop");
  g_assert_false (model_on_home (m, "vibeos.Gallery.desktop"));
  model_free (m);
}

/* the shipped home screens: ours in GNOME's viewers' places */
static void
test_shipped (void)
{
  const char *files[] = { SRCDIR "/vibeos-launcher/data/layout.json", SRCDIR "/image/kit/home-layout.json" };

  for (guint f = 0; f < G_N_ELEMENTS (files); f++)
    {
      g_autofree char *text = NULL;

      g_assert_true (g_file_get_contents (files[f], &text, NULL, NULL));
      g_assert_null (strstr (text, "org.gnome.Loupe"));
      g_assert_null (strstr (text, "org.gnome.Papers"));
      g_assert_nonnull (strstr (text, "\"vibeos.Gallery.desktop\""));
      g_assert_nonnull (strstr (text, "\"vibeos.Documents.desktop\""));
    }
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, G_TEST_OPTION_ISOLATE_DIRS, NULL);
  /* the apps GIO finds are the test's own, in its data home (no system directory) */
  g_test_add_func ("/replaced/viewers", test_replaced);
  g_test_add_func ("/replaced/without-gallery", test_not_replaced);
  g_test_add_func ("/replaced/shipped-layouts", test_shipped);
  return g_test_run ();
}
