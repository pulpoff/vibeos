/* OPML: a list with folders nested two deep and attribute names in any case, read in order; written and read back
 * the same, titles with & < > " and letters beyond ASCII among them; what is not OPML. */
#include <string.h>

#include "pod-parse.h"

static void
test_parse (void)
{
  g_autofree char *path = g_build_filename (g_getenv ("POD_TEST_DATA"), "subscriptions.opml", NULL);
  g_autofree char *data = NULL;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) entries = NULL;
  PodOpmlEntry *e;
  gsize length;

  g_assert_true (g_file_get_contents (path, &data, &length, NULL));
  entries = pod_opml_parse (data, length, &error);
  g_assert_no_error (error);
  g_assert_cmpuint (entries->len, ==, 3);
  e = entries->pdata[0];
  g_assert_cmpstr (e->title, ==, "Loose Tones");
  g_assert_cmpstr (e->url, ==, "https://example.com/loose.xml");
  g_assert_cmpstr (e->html_url, ==, "https://example.com/loose/");
  e = entries->pdata[1];
  g_assert_cmpstr (e->title, ==, "Lab Tones");
  g_assert_cmpstr (e->url, ==, "https://example.org/lab.xml");
  g_assert_null (e->html_url);
  e = entries->pdata[2];
  g_assert_cmpstr (e->title, ==, "Deep Tones");
  g_assert_cmpstr (e->url, ==, "https://example.net/deep.xml");
}

static PodOpmlEntry *
entry (const char *title, const char *url, const char *html)
{
  PodOpmlEntry *e = g_new0 (PodOpmlEntry, 1);

  e->title = g_strdup (title);
  e->url = g_strdup (url);
  e->html_url = g_strdup (html);
  return e;
}

static void
test_round_trip (void)
{
  g_autoptr (GPtrArray) out = g_ptr_array_new_with_free_func ((GDestroyNotify) pod_opml_entry_free);
  g_autoptr (GPtrArray) back = NULL;
  g_autoptr (GError) error = NULL;
  g_autofree char *text = NULL;

  g_ptr_array_add (out, entry ("Tones & <Waves> \"live\"", "https://example.com/feed.xml?a=1&b=2", NULL));
  g_ptr_array_add (out, entry ("Звуки и волны — 音", "https://example.org/звук.xml", "https://example.org/"));
  g_ptr_array_add (out, entry ("It's 'quoted'", "http://example.net/x", "https://example.net/?q=a&r=b"));
  text = pod_opml_write (out, 1765800000);
  g_assert_true (g_str_has_prefix (text, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"));
  g_assert_nonnull (strstr (text, "<opml version=\"2.0\">"));
  g_assert_nonnull (strstr (text, "<title>Podcasts</title>"));
  g_assert_nonnull (strstr (text, "<dateCreated>Mon, 15 Dec 2025 12:00:00 +0000</dateCreated>"));
  g_assert_nonnull (strstr (text, "type=\"rss\""));
  g_assert_nonnull (strstr (text, "&amp;b=2"));
  back = pod_opml_parse (text, -1, &error);
  g_assert_no_error (error);
  g_assert_cmpuint (back->len, ==, out->len);
  for (guint i = 0; i < out->len; i++)
    {
      PodOpmlEntry *a = out->pdata[i], *b = back->pdata[i];

      g_assert_cmpstr (a->title, ==, b->title);
      g_assert_cmpstr (a->url, ==, b->url);
      g_assert_cmpstr (a->html_url, ==, b->html_url);
    }
}

static void
test_empty (void)
{
  g_autoptr (GPtrArray) none = g_ptr_array_new ();
  g_autofree char *text = pod_opml_write (none, 0);
  g_autoptr (GPtrArray) back = pod_opml_parse (text, -1, NULL);

  g_assert_nonnull (back);
  g_assert_cmpuint (back->len, ==, 0);
}

static void
test_errors (void)
{
  GError *error = NULL;

  g_assert_null (pod_opml_parse ("<?xml version=\"1.0\"?><rss><channel/></rss>", -1, &error));
  g_assert_error (error, POD_FEED_ERROR, POD_FEED_ERROR_NOT_FEED);
  g_clear_error (&error);
  g_assert_null (pod_opml_parse ("hello", -1, &error));
  g_assert_error (error, POD_FEED_ERROR, POD_FEED_ERROR_NOT_XML);
  g_clear_error (&error);
  g_assert_null (pod_opml_parse (NULL, 0, &error));
  g_assert_error (error, POD_FEED_ERROR, POD_FEED_ERROR_NOT_XML);
  g_clear_error (&error);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/opml/parse", test_parse);
  g_test_add_func ("/opml/round-trip", test_round_trip);
  g_test_add_func ("/opml/empty", test_empty);
  g_test_add_func ("/opml/errors", test_errors);
  return g_test_run ();
}
