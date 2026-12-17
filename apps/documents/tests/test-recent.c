/* pdf-recent: the files read lately, in a folder of the test's own: opened files first, their place and bookmarks,
 * the limit, taking one out and putting it back (Undo), clearing, and the file written and read again; a damaged or
 * odd file read as what can be made of it. */
#include <glib/gstdio.h>
#include <string.h>

#include "../src/pdf-recent.h"

static char *dir;

static char *
store_path (const char *name)
{
  return g_build_filename (dir, name, NULL);
}

static const char *
uri_at (PdfRecent *recent, guint i)
{
  return ((PdfRecentItem *) pdf_recent_items (recent)->pdata[i])->uri;
}

static void
test_order (void)
{
  g_autofree char *path = store_path ("order.json");
  PdfRecent *recent = pdf_recent_new (path);
  PdfRecentItem *item;

  g_assert_cmpuint (pdf_recent_items (recent)->len, ==, 0);
  pdf_recent_touch (recent, "file:///a.pdf", "a.pdf", 100);
  pdf_recent_touch (recent, "file:///b.pdf", "b.pdf", 200);
  pdf_recent_touch (recent, "file:///c.pdf", "c.pdf", 300);
  g_assert_cmpstr (uri_at (recent, 0), ==, "file:///c.pdf");
  g_assert_cmpstr (uri_at (recent, 2), ==, "file:///a.pdf");
  /* opened again: first again, once, with what was kept of it */
  pdf_recent_set_place (recent, "file:///a.pdf", 7, 0.5);
  item = pdf_recent_touch (recent, "file:///a.pdf", NULL, 400);
  g_assert_cmpuint (pdf_recent_items (recent)->len, ==, 3);
  g_assert_cmpstr (uri_at (recent, 0), ==, "file:///a.pdf");
  g_assert_cmpstr (item->name, ==, "a.pdf");
  g_assert_cmpint (item->page, ==, 7);
  g_assert_cmpfloat (item->offset, ==, 0.5);
  g_assert_cmpint (item->opened, ==, 400);
  /* a place out of range is brought in */
  pdf_recent_set_place (recent, "file:///a.pdf", -3, 7);
  g_assert_cmpint (item->page, ==, 0);
  g_assert_cmpfloat (item->offset, ==, 1);
  /* nothing for a file not in the list */
  pdf_recent_set_place (recent, "file:///nowhere.pdf", 1, 0);
  g_assert_null (pdf_recent_find (recent, "file:///nowhere.pdf"));
  pdf_recent_free (recent);
}

static void
test_limit (void)
{
  g_autofree char *path = store_path ("limit.json");
  PdfRecent *recent = pdf_recent_new (path);

  for (int i = 0; i < PDF_RECENT_MAX + 5; i++)
    {
      g_autofree char *uri = g_strdup_printf ("file:///%d.pdf", i);

      pdf_recent_touch (recent, uri, NULL, i);
    }
  g_assert_cmpuint (pdf_recent_items (recent)->len, ==, PDF_RECENT_MAX);
  /* the oldest went */
  g_assert_null (pdf_recent_find (recent, "file:///0.pdf"));
  g_assert_nonnull (pdf_recent_find (recent, "file:///5.pdf"));
  pdf_recent_free (recent);
}

static void
test_bookmarks (void)
{
  g_autofree char *path = store_path ("bookmarks.json");
  PdfRecent *recent = pdf_recent_new (path);
  PdfRecentItem *item = pdf_recent_touch (recent, "file:///a.pdf", "a.pdf", 1);

  g_assert_true (pdf_recent_toggle_bookmark (recent, "file:///a.pdf", 9));
  g_assert_true (pdf_recent_toggle_bookmark (recent, "file:///a.pdf", 2));
  g_assert_true (pdf_recent_toggle_bookmark (recent, "file:///a.pdf", 5));
  g_assert_cmpuint (item->bookmarks->len, ==, 3);
  /* in page order */
  g_assert_cmpint (g_array_index (item->bookmarks, int, 0), ==, 2);
  g_assert_cmpint (g_array_index (item->bookmarks, int, 2), ==, 9);
  g_assert_true (pdf_recent_has_bookmark (recent, "file:///a.pdf", 5));
  g_assert_false (pdf_recent_toggle_bookmark (recent, "file:///a.pdf", 5));
  g_assert_false (pdf_recent_has_bookmark (recent, "file:///a.pdf", 5));
  g_assert_cmpuint (item->bookmarks->len, ==, 2);
  g_assert_false (pdf_recent_toggle_bookmark (recent, "file:///b.pdf", 1));
  g_assert_false (pdf_recent_toggle_bookmark (recent, "file:///a.pdf", -1));
  pdf_recent_free (recent);
}

static void
test_undo (void)
{
  g_autofree char *path = store_path ("undo.json");
  PdfRecent *recent = pdf_recent_new (path);
  PdfRecentItem *taken;
  guint at = 99;

  pdf_recent_touch (recent, "file:///a.pdf", NULL, 1);
  pdf_recent_touch (recent, "file:///b.pdf", NULL, 2);
  pdf_recent_touch (recent, "file:///c.pdf", NULL, 3);
  taken = pdf_recent_take (recent, "file:///b.pdf", &at);
  g_assert_nonnull (taken);
  g_assert_cmpuint (at, ==, 1);
  g_assert_cmpuint (pdf_recent_items (recent)->len, ==, 2);
  pdf_recent_put_back (recent, taken, at);
  g_assert_cmpstr (uri_at (recent, 1), ==, "file:///b.pdf");
  g_assert_null (pdf_recent_take (recent, "file:///zzz.pdf", &at));
  /* opened again before the Undo: the newer one stays, the old one is dropped */
  taken = pdf_recent_take (recent, "file:///c.pdf", &at);
  pdf_recent_touch (recent, "file:///c.pdf", NULL, 50);
  pdf_recent_put_back (recent, taken, at);
  g_assert_cmpuint (pdf_recent_items (recent)->len, ==, 3);
  g_assert_cmpint (pdf_recent_find (recent, "file:///c.pdf")->opened, ==, 50);
  pdf_recent_clear (recent);
  g_assert_cmpuint (pdf_recent_items (recent)->len, ==, 0);
  pdf_recent_free (recent);
}

static void
test_save (void)
{
  g_autofree char *path = g_build_filename (dir, "deeper", "store", "recent.json", NULL);
  PdfRecent *recent = pdf_recent_new (path);
  g_autoptr (GError) error = NULL;
  PdfRecentItem *item;
  GStatBuf st;

  pdf_recent_touch (recent, "file:///old.pdf", "old.pdf", 10);
  pdf_recent_touch (recent, "file:///new%20one.pdf", "new one.pdf", 20);
  pdf_recent_set_place (recent, "file:///new%20one.pdf", 4, 0.25);
  pdf_recent_set_info (recent, "file:///new%20one.pdf", "A title", 12, FALSE);
  pdf_recent_set_info (recent, "file:///old.pdf", "", 3, TRUE);
  pdf_recent_toggle_bookmark (recent, "file:///new%20one.pdf", 3);
  g_assert_true (pdf_recent_save (recent, &error));
  g_assert_no_error (error);
  pdf_recent_free (recent);
  /* only the user may read it */
  g_assert_cmpint (g_stat (path, &st), ==, 0);
  g_assert_cmpint (st.st_mode & 0777, ==, 0600);

  recent = pdf_recent_new (path);
  g_assert_cmpuint (pdf_recent_items (recent)->len, ==, 2);
  g_assert_cmpstr (uri_at (recent, 0), ==, "file:///new%20one.pdf");
  item = pdf_recent_find (recent, "file:///new%20one.pdf");
  g_assert_cmpstr (item->name, ==, "new one.pdf");
  g_assert_cmpstr (item->title, ==, "A title");
  g_assert_cmpint (item->page, ==, 4);
  g_assert_cmpfloat_with_epsilon (item->offset, 0.25, 1e-6);
  g_assert_cmpint (item->n_pages, ==, 12);
  g_assert_cmpint (item->opened, ==, 20);
  g_assert_false (item->locked);
  g_assert_cmpuint (item->bookmarks->len, ==, 1);
  g_assert_cmpint (g_array_index (item->bookmarks, int, 0), ==, 3);
  item = pdf_recent_find (recent, "file:///old.pdf");
  g_assert_null (item->title);
  g_assert_true (item->locked);
  {
    g_autoptr (PdfRecentItem) copy = pdf_recent_item_copy (item);

    g_assert_cmpstr (copy->uri, ==, item->uri);
    g_assert_true (copy->locked);
  }
  pdf_recent_free (recent);
}

static void
test_damaged (void)
{
  g_autofree char *junk = store_path ("junk.json");
  g_autofree char *odd = store_path ("odd.json");
  g_autofree char *missing = store_path ("missing.json");
  PdfRecent *recent;

  g_assert_true (g_file_set_contents (junk, "{ not json", -1, NULL));
  recent = pdf_recent_new (junk);
  g_assert_cmpuint (pdf_recent_items (recent)->len, ==, 0);
  pdf_recent_free (recent);
  recent = pdf_recent_new (missing);
  g_assert_cmpuint (pdf_recent_items (recent)->len, ==, 0);
  pdf_recent_free (recent);
  /* items without a URI, of the wrong kind, listed twice, with odd numbers: what can be read */
  g_assert_true (g_file_set_contents (odd,
    "{\"files\": [ {\"name\": \"no uri\"}, 3, {\"uri\": \"file:///x.pdf\", \"page\": -4, \"offset\": 9,"
    " \"bookmarks\": [5, \"a\", -1, 2]}, {\"uri\": \"file:///x.pdf\", \"page\": 8} ]}", -1, NULL));
  recent = pdf_recent_new (odd);
  g_assert_cmpuint (pdf_recent_items (recent)->len, ==, 1);
  {
    PdfRecentItem *item = pdf_recent_find (recent, "file:///x.pdf");

    g_assert_cmpint (item->page, ==, 0);
    g_assert_cmpfloat (item->offset, ==, 1);
    g_assert_cmpuint (item->bookmarks->len, ==, 2);
    g_assert_cmpint (g_array_index (item->bookmarks, int, 0), ==, 2);
  }
  pdf_recent_free (recent);
}

int
main (int argc, char **argv)
{
  int result;

  g_test_init (&argc, &argv, NULL);
  dir = g_dir_make_tmp ("pdf-recent-XXXXXX", NULL);
  g_assert_nonnull (dir);
  g_test_add_func ("/recent/order", test_order);
  g_test_add_func ("/recent/limit", test_limit);
  g_test_add_func ("/recent/bookmarks", test_bookmarks);
  g_test_add_func ("/recent/undo", test_undo);
  g_test_add_func ("/recent/save", test_save);
  g_test_add_func ("/recent/damaged", test_damaged);
  result = g_test_run ();
  /* the test's own folder, and what it wrote there */
  {
    const char *names[] = { "deeper/store/recent.json", "deeper/store", "deeper", "junk.json", "odd.json", NULL };

    for (guint i = 0; names[i]; i++)
      {
        g_autofree char *p = g_build_filename (dir, names[i], NULL);

        g_remove (p);
      }
    g_rmdir (dir);
  }
  return result;
}
