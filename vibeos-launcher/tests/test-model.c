/* The home layout (model.c): the file from before widgets read with its clock row as a widget, the widgets kept
 * across a save and a load, icons moved aside for a widget and never under one, another grid and back, a Remove
 * undone. In a home directory of the test's own, with apps of its own (.desktop files in its data directory). */
#include <glib/gstdio.h>
#include <json-glib/json-glib.h>
#include <string.h>

#include "apps.h"
#include "model.h"
#include "widgets.h"

static char *root;

static char *
path (const char *rel)
{
  return g_build_filename (root, rel, NULL);
}

static void
write_file (const char *rel, const char *text)
{
  g_autofree char *p = path (rel), *dir = g_path_get_dirname (p);
  g_mkdir_with_parents (dir, 0700);
  g_assert_true (g_file_set_contents (p, text, -1, NULL));
}

static const char *const APPS[] = { "vibeos.A", "vibeos.B", "vibeos.C", "vibeos.D", "vibeos.E", "vibeos.F",
                                    "vibeos.G", "vibeos.H", "vibeos.I", "vibeos.J", "vibeos.K", "vibeos.L" };

static GHashTable *
apps (void)
{
  return apps_installed ();
}

static char *
layout_path (void)
{
  return path ("config/vibeos-launcher/layout.json");
}

static void
reset (void)
{
  g_autofree char *dir = path ("config/vibeos-launcher");
  g_autoptr (GDir) d = g_dir_open (dir, 0, NULL);
  const char *name;
  while (d && (name = g_dir_read_name (d))) {
    g_autofree char *f = g_build_filename (dir, name, NULL);
    g_unlink (f);
  }
  g_autofree char *dflt = path ("sysconfig/vibeos-launcher/layout.json");
  g_unlink (dflt);
}

/* the ids in a page's cells, "-" for an empty one, up to its last icon */
static char *
cells_of (Model *m, int page)
{
  GString *s = g_string_new (NULL);
  GPtrArray *cells = page < (int) m->pages->len ? m->pages->pdata[page] : NULL;
  for (guint i = 0; cells && i < cells->len; i++) {
    const char *id = cells->pdata[i];
    if (i)
      g_string_append_c (s, ' ');
    g_string_append (s, id ? id + strlen ("vibeos.") : "-");
  }
  /* ("vibeos.A.desktop" → "A.desktop": the suffix off too) */
  char *out = g_string_free (s, FALSE);
  for (char *p; (p = strstr (out, ".desktop"));)
    memmove (p, p + strlen (".desktop"), strlen (p + strlen (".desktop")) + 1);
  return out;
}

/* no icon under a widget, no two widgets over each other, every widget on its grid, every app on the home once */
static void
assert_sound (Model *m)
{
  for (guint i = 0; i < m->widgets->len; i++) {
    ModelWidget *w = m->widgets->pdata[i];
    g_assert_cmpint (w->col, >=, 0);
    g_assert_cmpint (w->row, >=, 0);
    g_assert_cmpint (w->col + w->w, <=, m->cols);
    g_assert_cmpint (w->row + w->h, <=, m->rows);
    g_assert_cmpint (w->page, <, (int) m->pages->len);
    for (guint j = i + 1; j < m->widgets->len; j++) {
      ModelWidget *o = m->widgets->pdata[j];
      gboolean meet = o->page == w->page && w->col < o->col + o->w && o->col < w->col + w->w &&
                      w->row < o->row + o->h && o->row < w->row + w->h;
      g_assert_false (meet);
    }
  }
  g_autoptr (GHashTable) seen = g_hash_table_new (g_str_hash, g_str_equal);
  for (guint p = 0; p < m->pages->len; p++) {
    GPtrArray *cells = m->pages->pdata[p];
    g_assert_cmpint ((int) cells->len, <=, model_per_page (m));
    for (guint i = 0; i < cells->len; i++) {
      if (!cells->pdata[i])
        continue;
      g_assert_false (model_covered (m, p, i));
      g_assert_false (g_hash_table_contains (seen, cells->pdata[i]));
      g_hash_table_add (seen, cells->pdata[i]);
    }
  }
  for (guint i = 0; i < m->dock->len; i++)
    if (m->dock->pdata[i])
      g_hash_table_add (seen, m->dock->pdata[i]);
  for (guint i = 0; i < G_N_ELEMENTS (APPS); i++) {
    g_autofree char *id = g_strconcat (APPS[i], ".desktop", NULL);
    g_assert_true (g_hash_table_contains (seen, id));
  }
}

static Model *
load (int cols, int rows)
{
  g_autoptr (GHashTable) a = apps ();
  Model *m = model_new (cols, rows, 5);
  model_load (m, a);
  assert_sound (m);
  return m;
}

static JsonObject *
read_json (const char *file, JsonParser *p)
{
  g_assert_true (json_parser_load_from_file (p, file, NULL));
  return json_node_get_object (json_parser_get_root (p));
}

/* A file from before widgets: its first page's cells began after the clock row */
static void
test_v1 (void)
{
  reset ();
  const char *v1 = "{ \"columns\": 5, \"rows\": 5, \"dock\": [\"vibeos.A.desktop\"],"
                   " \"pages\": [[\"vibeos.B.desktop\", null, \"vibeos.C.desktop\"], [\"vibeos.D.desktop\"]] }";
  write_file ("config/vibeos-launcher/layout.json", v1);
  Model *m = load (5, 5);
  g_autofree char *p0 = cells_of (m, 0), *p1 = cells_of (m, 1);
  /* the row back in the cells, the icons where they showed (B under the clock's first column); the apps the file
   * does not have in the first free cells, A→Z */
  g_assert_cmpstr (p0, ==, "- - - - - B E C F G H I J K L");
  g_assert_cmpstr (p1, ==, "D");
  g_assert_cmpuint (m->widgets->len, ==, 1);
  ModelWidget *w = m->widgets->pdata[0];
  g_assert_cmpstr (w->kind, ==, WIDGET_CLOCK_DIGITAL);
  g_assert_cmpstr (w->style, ==, WIDGET_STYLE_VIBEOS);
  g_assert_cmpint (w->page, ==, 0);
  g_assert_cmpint (w->col, ==, 0);
  g_assert_cmpint (w->row, ==, 0);
  g_assert_cmpint (w->w, ==, 5);
  g_assert_cmpint (w->h, ==, 1);
  model_free (m);

  /* written as version 2, the old file kept beside it */
  g_autoptr (JsonParser) jp = json_parser_new ();
  g_autofree char *file = layout_path ();
  JsonObject *o = read_json (file, jp);
  g_assert_cmpint (json_object_get_int_member (o, "version"), ==, MODEL_VERSION);
  g_assert_cmpuint (json_array_get_length (json_object_get_array_member (o, "widgets")), ==, 1);
  g_autofree char *aside = g_strconcat (file, ".v1", NULL), *kept = NULL;
  g_assert_true (g_file_get_contents (aside, &kept, NULL, NULL));
  g_assert_cmpstr (kept, ==, v1);

  /* read again: the same, the clock not added twice */
  m = load (5, 5);
  g_autofree char *again = cells_of (m, 0);
  g_assert_cmpstr (again, ==, "- - - - - B E C F G H I J K L");
  g_assert_cmpuint (m->widgets->len, ==, 1);
  model_free (m);
}

/* The shipped default layout is a version 1 file too */
static void
test_default (void)
{
  reset ();
  write_file ("sysconfig/vibeos-launcher/layout.json",
              "{ \"dock\": [\"vibeos.A.desktop\"], \"pages\": [[null, \"vibeos.B.desktop\"]] }");
  Model *m = load (5, 5);
  g_autofree char *p0 = cells_of (m, 0);
  g_assert_true (g_str_has_prefix (p0, "- - - - - C B D "));   /* (the first free cell, C's) */
  g_assert_cmpuint (m->widgets->len, ==, 1);
  g_assert_cmpint (((ModelWidget *) m->widgets->pdata[0])->w, ==, 5);
  model_free (m);
}

/* No layout at all: the clock across the top row, the apps after it */
static void
test_fresh (void)
{
  reset ();
  Model *m = load (4, 6);
  g_assert_cmpuint (m->widgets->len, ==, 1);
  ModelWidget *w = m->widgets->pdata[0];
  g_assert_cmpint (w->w, ==, 4);
  g_assert_cmpint (w->h, ==, 1);
  g_autofree char *p0 = cells_of (m, 0);
  g_assert_true (g_str_has_prefix (p0, "- - - - A B C D "));
  model_free (m);
}

/* A widget put over icons: they go to the free cells nearest them; one the page has no room for, to the next */
static void
test_add (void)
{
  reset ();
  Model *m = load (5, 5);
  /* page 0: the clock's row, then A … L in the next 12 cells */
  g_autofree char *before = cells_of (m, 0);
  g_assert_cmpstr (before, ==, "- - - - - A B C D E F G H I J K L");
  int to[25];
  g_assert_true (model_widget_displace (m, 0, 0, 1, 2, 2, NULL, to));
  ModelWidget *w = model_widget_add (m, WIDGET_CLOCK_ANALOG, NULL, 0, 0, 1, 2, 2);
  g_assert_nonnull (w);
  g_assert_cmpstr (w->id, ==, "w2");
  assert_sound (m);
  /* A B (row 1) and F G (row 2) moved; the others stayed */
  GPtrArray *cells = m->pages->pdata[0];
  g_assert_cmpstr (cells->pdata[7], ==, "vibeos.C.desktop");
  g_assert_cmpstr (cells->pdata[12], ==, "vibeos.H.desktop");
  for (int i = 0; i < 25; i++)
    if (to[i] != i && i < (int) cells->len)
      g_assert_null (cells->pdata[i]);
  g_assert_true (model_covered (m, 0, 5));
  g_assert_true (model_covered (m, 0, 11));
  g_assert_false (model_covered (m, 0, 7));
  g_assert_true (model_widget_at (m, 0, 1, 2) == w);
  g_assert_null (model_widget_at (m, 0, 2, 2));
  /* over another widget: no */
  g_assert_false (model_widget_fits (m, 0, 1, 2, 2, 2, NULL));
  g_assert_true (model_widget_fits (m, 0, 0, 1, 2, 2, w));
  g_assert_false (model_widget_fits (m, 0, 4, 0, 2, 1, NULL));            /* off the grid */
  /* the first room for a 5 × 2: none on page 0 (its rows 3 and 4 hold icons), the page after */
  int page, col, row;
  g_assert_false (model_widget_room (m, 5, 2, 0, &page, &col, &row));
  g_assert_cmpint (page, ==, 1);
  g_assert_true (model_widget_room (m, 2, 1, 0, &page, &col, &row));
  g_assert_cmpint (page, ==, 0);
  model_free (m);
}

/* A full page: what has no room goes on to the next page */
static void
test_full (void)
{
  reset ();
  Model *m = load (3, 3);
  /* page 0: the clock's row, then six apps; page 1 the other six */
  g_autofree char *p0 = cells_of (m, 0);
  g_assert_cmpstr (p0, ==, "- - - A B C D E F");
  int to[9];
  g_assert_false (model_widget_displace (m, 0, 0, 1, 3, 2, NULL, to));     /* six icons, nowhere on the page */
  model_widget_add (m, WIDGET_WEATHER_FORECAST, NULL, 0, 0, 1, 3, 2);
  assert_sound (m);
  model_free (m);
}

/* Saved and read again: the widgets, their styles and places, the cells around them */
static void
test_round_trip (void)
{
  reset ();
  Model *m = load (5, 5);
  ModelWidget *w = model_widget_add (m, WIDGET_WEATHER, NULL, 1, 3, 2, 2, 1);
  model_widget_set_style (m, m->widgets->pdata[0], WIDGET_STYLE_PILL);
  model_widget_move (m, m->widgets->pdata[0], 0, 0, 0, 4, 1);
  model_save (m);
  g_autofree char *p0 = cells_of (m, 0), *p1 = cells_of (m, 1), *id = g_strdup (w->id);
  model_free (m);
  m = load (5, 5);
  g_autofree char *q0 = cells_of (m, 0), *q1 = cells_of (m, 1);
  g_assert_cmpstr (q0, ==, p0);
  g_assert_cmpstr (q1, ==, p1);
  g_assert_cmpuint (m->widgets->len, ==, 2);
  ModelWidget *clock = m->widgets->pdata[0], *wx = model_widget_find (m, id);
  g_assert_cmpstr (clock->style, ==, WIDGET_STYLE_PILL);
  g_assert_cmpint (clock->w, ==, 4);
  g_assert_nonnull (wx);
  g_assert_cmpint (wx->page, ==, 1);
  g_assert_cmpint (wx->col, ==, 3);
  g_assert_cmpint (wx->row, ==, 2);
  /* a page holding only a widget stays; a new widget's id is a new one */
  model_tidy (m);
  g_assert_cmpuint (m->pages->len, >=, 2);
  ModelWidget *n = model_widget_add (m, WIDGET_CLOCK_ANALOG, NULL, 0, 0, 3, 2, 2);
  g_assert_cmpstr (n->id, !=, clock->id);
  g_assert_cmpstr (n->id, !=, id);
  model_widget_remove (m, n);
  model_free (m);
}

/* What a hand-made or broken file has: a kind this launcher has not, widgets over each other or off the grid */
static void
test_broken (void)
{
  reset ();
  write_file ("config/vibeos-launcher/layout.json",
              "{ \"version\": 2, \"columns\": 4, \"rows\": 4, \"dock\": [], \"pages\": [[\"vibeos.A.desktop\"]],"
              " \"widgets\": [ {\"id\": \"w1\", \"kind\": \"clock-analog\", \"page\": 0, \"column\": 0, \"row\": 0,"
              "   \"width\": 2, \"height\": 2},"
              "  {\"id\": \"w2\", \"kind\": \"clock-analog\", \"page\": 0, \"column\": 1, \"row\": 1, \"width\": 2,"
              "   \"height\": 2},"
              "  {\"id\": \"w3\", \"kind\": \"toaster\", \"page\": 0, \"column\": 3, \"row\": 3, \"width\": 1,"
              "   \"height\": 1},"
              "  {\"id\": \"w9\", \"kind\": \"weather\", \"page\": 0, \"column\": 3, \"row\": 2, \"width\": 9,"
              "   \"height\": 1},"
              "  {\"id\": \"w1\", \"kind\": \"weather\", \"page\": 0, \"column\": 0, \"row\": 3, \"width\": 1,"
              "   \"height\": 1} ] }");
  Model *m = load (4, 4);
  /* the toaster and the second w1 gone; w2 moved off w1; w9 within the grid */
  g_assert_cmpuint (m->widgets->len, ==, 3);
  g_assert_null (model_widget_find (m, "w3"));
  ModelWidget *w9 = model_widget_find (m, "w9");
  g_assert_cmpint (w9->w, ==, 4);
  g_assert_cmpint (w9->col, ==, 0);
  /* A was under w1: it moved */
  GPtrArray *cells = m->pages->pdata[0];
  g_assert_true (cells->len == 0 || !cells->pdata[0]);
  /* the next new id after the largest */
  ModelWidget *n = model_widget_add (m, WIDGET_WEATHER, NULL, 1, 0, 0, 1, 1);
  g_assert_cmpstr (n->id, ==, "w10");
  model_free (m);
}

/* Another grid: the widgets kept (within it, moved where they no longer fit), nothing lost, and the grid's own layout
 * back when it comes back */
static void
test_grid (void)
{
  reset ();
  Model *m = load (5, 5);
  ModelWidget *a = model_widget_add (m, WIDGET_CLOCK_ANALOG, NULL, 0, 3, 3, 2, 2);
  g_autofree char *id = g_strdup (a->id), *p0 = cells_of (m, 0);
  model_save (m);
  model_set_grid (m, 4, 4);
  assert_sound (m);
  ModelWidget *clock = m->widgets->pdata[0];
  g_assert_cmpint (clock->w, ==, 4);
  a = model_widget_find (m, id);
  g_assert_nonnull (a);
  g_assert_cmpint (a->col + a->w, <=, 4);
  g_assert_cmpint (a->row + a->h, <=, 4);
  model_set_grid (m, 3, 3);
  assert_sound (m);
  /* a grid it has not had: the clock across the whole of it still */
  model_set_grid (m, 6, 4);
  assert_sound (m);
  g_assert_cmpint (((ModelWidget *) m->widgets->pdata[0])->w, ==, 6);
  model_set_grid (m, 5, 5);
  assert_sound (m);
  a = model_widget_find (m, id);
  g_assert_cmpint (a->col, ==, 3);
  g_assert_cmpint (a->row, ==, 3);
  g_autofree char *back = cells_of (m, 0);
  g_assert_cmpstr (back, ==, p0);
  model_free (m);
}

/* An icon dropped on the home (drag.c's model_drop) leaves the widgets as they are */
static void
test_drop (void)
{
  reset ();
  Model *m = load (5, 5);
  char *cells[25] = { NULL };
  cells[5] = "vibeos.L.desktop";
  model_drop (m, "vibeos.L.desktop", (ModelPos) { -1, 0, 16 }, FALSE, 1, cells, 25);
  g_assert_cmpuint (m->widgets->len, ==, 1);
  assert_sound (m);
  g_assert_true (model_page_empty (m, 2) == FALSE);
  model_free (m);
}

/* popup.c's Remove of the last copy: the app into hidden-from-home, its cells emptied, an emptied page taken out */
static gboolean
remove_last (Model *m, const char *id, ModelPos pos)
{
  g_autoptr (GHashTable) a = apps ();
  char *hidden[] = { (char *) id, NULL };
  g_assert_false (model_remove_one (m, id, pos));
  model_set_hidden (m, hidden);
  model_reconcile (m, a);
  gboolean dropped = pos.dock < 0 && model_page_empty (m, pos.page);
  model_tidy (m);
  return dropped;
}

/* and its Undo (wedit.c): the icon back, then the app off hidden-from-home, where it is already */
static ModelPos
undo (Model *m, const char *id, ModelPos pos, gboolean dropped)
{
  g_autoptr (GHashTable) a = apps ();
  ModelPos at = model_restore (m, id, pos, dropped);
  model_set_hidden (m, NULL);
  model_reconcile (m, a);
  assert_sound (m);
  return at;
}

/* Remove undone: the icon back in its cell; on its page, put back when the icon had left it empty, the widgets after
 * it a page further again; where its cell was taken since, the page's first free one; in its dock slot */
static void
test_undo (void)
{
  reset ();
  Model *m = load (5, 5);
  const char *L = "vibeos.L.desktop", *C = "vibeos.C.desktop", *K = "vibeos.K.desktop";
  /* L alone on page 1, a widget on page 2 */
  char *cells[25] = { NULL };
  cells[5] = (char *) L;
  model_drop (m, L, (ModelPos) { -1, 0, 16 }, FALSE, 1, cells, 25);
  ModelWidget *w = model_widget_add (m, WIDGET_WEATHER, NULL, 2, 0, 0, 2, 1);
  g_autofree char *wid = g_strdup (w->id);
  g_autofree char *p0 = cells_of (m, 0);
  g_assert_cmpuint (m->pages->len, ==, 3);

  gboolean dropped = remove_last (m, L, (ModelPos) { -1, 1, 5 });
  g_assert_true (dropped);
  g_assert_cmpuint (m->pages->len, ==, 2);
  g_assert_cmpint (model_widget_find (m, wid)->page, ==, 1);
  ModelPos at = undo (m, L, (ModelPos) { -1, 1, 5 }, dropped);
  g_assert_cmpint (at.page, ==, 1);
  g_assert_cmpint (at.index, ==, 5);
  g_assert_cmpuint (m->pages->len, ==, 3);
  g_autofree char *p1 = cells_of (m, 1);
  g_assert_cmpstr (p1, ==, "- - - - - L");
  g_assert_cmpint (model_widget_find (m, wid)->page, ==, 2);
  g_autofree char *q0 = cells_of (m, 0);
  g_assert_cmpstr (q0, ==, p0);

  /* C off page 0, K dropped in its cell meanwhile: C in the page's first free cell */
  g_assert_false (remove_last (m, C, (ModelPos) { -1, 0, 7 }));
  memset (cells, 0, sizeof cells);
  cells[7] = (char *) K;
  model_drop (m, K, (ModelPos) { -1, 0, 15 }, FALSE, 0, cells, 25);
  at = undo (m, C, (ModelPos) { -1, 0, 7 }, FALSE);
  g_assert_cmpint (at.page, ==, 0);
  g_assert_cmpint (at.index, !=, 7);
  g_assert_cmpstr (model_at (m, at), ==, C);
  g_assert_cmpstr (model_at (m, ((ModelPos) { -1, 0, 7 })), ==, K);

  /* a dock slot */
  g_assert_false (remove_last (m, C, at));
  at = undo (m, C, (ModelPos) { 2, -1, -1 }, FALSE);
  g_assert_cmpint (at.dock, ==, 2);
  g_assert_cmpstr (model_at (m, at), ==, C);
  model_free (m);
}

int
main (int argc, char **argv)
{
  root = g_dir_make_tmp ("vibeos-launcher-test-model-XXXXXX", NULL);
  g_assert_nonnull (root);
  g_autofree char *config = path ("config"), *data = path ("data"), *sysconfig = path ("sysconfig");
  g_autofree char *cache = path ("cache"), *sysdata = path ("sysdata");
  g_setenv ("XDG_CONFIG_HOME", config, TRUE);
  g_setenv ("XDG_DATA_HOME", data, TRUE);
  g_setenv ("XDG_CONFIG_DIRS", sysconfig, TRUE);
  g_setenv ("XDG_DATA_DIRS", sysdata, TRUE);
  g_setenv ("XDG_CACHE_HOME", cache, TRUE);
  g_setenv ("GSETTINGS_BACKEND", "memory", TRUE);
  g_setenv ("GSETTINGS_SCHEMA_DIR", root, TRUE);
  g_setenv ("XDG_CURRENT_DESKTOP", "GNOME", TRUE);
  for (guint i = 0; i < G_N_ELEMENTS (APPS); i++) {
    g_autofree char *rel = g_strdup_printf ("sysdata/applications/%s.desktop", APPS[i]);
    g_autofree char *text = g_strdup_printf ("[Desktop Entry]\nType=Application\nName=%s\nExec=true\n",
                                             APPS[i] + strlen ("vibeos."));
    write_file (rel, text);
  }
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/model/v1", test_v1);
  g_test_add_func ("/model/default", test_default);
  g_test_add_func ("/model/fresh", test_fresh);
  g_test_add_func ("/model/add", test_add);
  g_test_add_func ("/model/full", test_full);
  g_test_add_func ("/model/round-trip", test_round_trip);
  g_test_add_func ("/model/broken", test_broken);
  g_test_add_func ("/model/grid", test_grid);
  g_test_add_func ("/model/drop", test_drop);
  g_test_add_func ("/model/undo", test_undo);
  int ret = g_test_run ();
  g_autofree char *cmd = g_strdup_printf ("rm -rf '%s'", root);
  if (g_str_has_prefix (root, g_get_tmp_dir ()) && strstr (root, "vibeos-launcher-test-model-"))
    (void) !system (cmd);
  return ret;
}
