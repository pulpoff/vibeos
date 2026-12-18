/* A phone's saved home screen when VibeOS's own app comes for GNOME's (apps.c's apps_replaced, model_reconcile): with
 * the Gallery and Documents installed, GNOME's Image Viewer and Papers are no longer among the launcher's apps, even
 * while they are still installed, and the Gallery and Documents take their places on the dock and the pages (their own
 * icons, put on free cells when they were installed, give way); the layout is saved so. Without the Gallery, the Image
 * Viewer keeps its place. And the shipped home screens (the launcher's and the image's) name neither of GNOME's viewers
 * and both of ours. Each on a file from before widgets (version 1, read with its clock row as a widget, its first
 * page's cells after it) and on one with a widget (version 2), which stays. */
#include "apps.h"
#include "model.h"
#include "widgets.h"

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

/* the same home with widgets: a Plain digital clock at the first page's top left, Papers and ours in the second row */
#define LAYOUT_V2                                                                                                     \
  "{\"version\": 2, \"columns\": 5, \"rows\": 5,"                                                                     \
  " \"dock\": [\"vibeos.Dialer.desktop\", \"org.gnome.Loupe.desktop\"],"                                              \
  " \"pages\": [[null, null, null, null, null,"                                                                       \
  "             \"org.gnome.Papers.desktop\", null, \"vibeos.Gallery.desktop\", \"vibeos.Documents.desktop\"]],"      \
  " \"widgets\": [{\"id\": \"w1\", \"kind\": \"clock-digital\", \"style\": \"plain\", \"page\": 0, \"column\": 0,"    \
  "               \"row\": 0, \"width\": 3, \"height\": 1}]}"

/* a layout file, the page cell Papers has once it is read (a version 1 file's first page began after the clock
 * row), and the widget it has then */
typedef struct {
  const char *layout;
  guint       papers;
  const char *style;
  int         widget_w;
} Case;

/* (the clock row: the digital clock in the VibeOS style, across the grid) */
static const Case v1 = { LAYOUT, MODEL_LEGACY_COLS, WIDGET_STYLE_VIBEOS, MODEL_LEGACY_COLS };
static const Case v2 = { LAYOUT_V2, 5, WIDGET_STYLE_PLAIN, 3 };

static void
assert_widget (Model *m, const Case *c)
{
  g_assert_cmpuint (m->widgets->len, ==, 1);
  ModelWidget *w = m->widgets->pdata[0];
  g_assert_cmpstr (w->kind, ==, WIDGET_CLOCK_DIGITAL);
  g_assert_cmpstr (w->style, ==, c->style);
  g_assert_cmpint (w->page, ==, 0);
  g_assert_cmpint (w->col, ==, 0);
  g_assert_cmpint (w->row, ==, 0);
  g_assert_cmpint (w->w, ==, c->widget_w);
  g_assert_cmpint (w->h, ==, 1);
}

static void
test_replaced (gconstpointer data)
{
  const Case *c = data;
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
  write_layout (c->layout);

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
  g_assert_cmpstr (cell (m->pages->pdata[0], c->papers), ==, "vibeos.Documents.desktop");
  g_assert_cmpuint (count_on_home (m, "vibeos.Gallery.desktop"), ==, 1);
  g_assert_cmpuint (count_on_home (m, "vibeos.Documents.desktop"), ==, 1);
  g_assert_false (model_on_home (m, "org.gnome.Loupe.desktop"));
  g_assert_false (model_on_home (m, "org.gnome.Papers.desktop"));
  /* the widget where it was */
  assert_widget (m, c);
  model_free (m);
  /* and saved so, with the widget */
  g_assert_true (g_file_get_contents (saved_path, &saved, NULL, NULL));
  g_assert_null (strstr (saved, "org.gnome.Loupe"));
  g_assert_null (strstr (saved, "org.gnome.Papers"));
  g_assert_nonnull (strstr (saved, "vibeos.Gallery.desktop"));
  g_assert_nonnull (strstr (saved, WIDGET_CLOCK_DIGITAL));
}

/* without the Gallery, the Image Viewer stays where it is (and Documents still takes Papers' place) */
static void
test_not_replaced (gconstpointer data)
{
  const Case *c = data;
  g_autofree char *apps_dir = g_build_filename (g_get_user_data_dir (), "applications", NULL);
  g_autoptr (GHashTable) apps = NULL;
  Model *m;

  g_assert_cmpint (g_mkdir_with_parents (apps_dir, 0700), ==, 0);
  write_app (apps_dir, "vibeos.Dialer.desktop", "Phone");
  write_app (apps_dir, "org.gnome.Loupe.desktop", "Image Viewer");
  write_app (apps_dir, "org.gnome.Papers.desktop", "Papers");
  write_app (apps_dir, "vibeos.Documents.desktop", "Documents");
  write_layout (c->layout);

  apps = apps_installed ();
  g_assert_true (g_hash_table_contains (apps, "org.gnome.Loupe.desktop"));
  m = model_new (5, 5, 5);
  model_load (m, apps);
  g_assert_cmpstr (cell (m->dock, 1), ==, "org.gnome.Loupe.desktop");
  g_assert_cmpstr (cell (m->pages->pdata[0], c->papers), ==, "vibeos.Documents.desktop");
  g_assert_false (model_on_home (m, "vibeos.Gallery.desktop"));
  assert_widget (m, c);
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
  g_test_add_data_func ("/replaced/viewers", &v1, test_replaced);
  g_test_add_data_func ("/replaced/without-gallery", &v1, test_not_replaced);
  g_test_add_data_func ("/replaced/viewers-widgets", &v2, test_replaced);
  g_test_add_data_func ("/replaced/without-gallery-widgets", &v2, test_not_replaced);
  g_test_add_func ("/replaced/shipped-layouts", test_shipped);
  return g_test_run ();
}
