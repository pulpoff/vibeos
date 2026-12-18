/* The directories searched without an account: their addresses, the terms in them escaped; their answers (an iTunes
 * search and lookup, Apple's top podcasts with many entries and with one, fyyd, gpodder.net), those without a feed
 * left out; answers of the wrong shape; and addresses typed into "Add podcast by address". */
#include <string.h>

#include "pod-parse.h"

static char *
fixture (const char *name, gsize *length)
{
  g_autofree char *path = g_build_filename (g_getenv ("POD_TEST_DATA"), name, NULL);
  char *data = NULL;

  g_assert_true (g_file_get_contents (path, &data, length, NULL));
  return data;
}

static void
test_urls (void)
{
  g_autofree char *a = pod_search_itunes_url ("  tones & waves/2 ");
  g_autofree char *b = pod_search_itunes_lookup_url ("123,456");
  g_autofree char *c = pod_search_itunes_top_url ("DE", 25);
  g_autofree char *d = pod_search_itunes_top_url ("xyz", 500);
  g_autofree char *e = pod_search_fyyd_url ("Töne");
  g_autofree char *f = pod_search_gpodder_url ("a+b c");

  g_assert_cmpstr (a, ==, "https://itunes.apple.com/search?media=podcast&term=tones%20%26%20waves%2F2");
  g_assert_cmpstr (b, ==, "https://itunes.apple.com/lookup?id=123,456");
  g_assert_cmpstr (c, ==, "https://itunes.apple.com/de/rss/toppodcasts/limit=25/explicit=true/json");
  g_assert_cmpstr (d, ==, "https://itunes.apple.com/us/rss/toppodcasts/limit=200/explicit=true/json");
  g_assert_cmpstr (e, ==, "https://api.fyyd.de/0.2/search/podcast?title=T%C3%B6ne&count=50");
  g_assert_cmpstr (f, ==, "https://gpodder.net/search.json?q=a%2Bb%20c");
}

static void
test_itunes (void)
{
  gsize length;
  g_autofree char *json = fixture ("itunes-search.json", &length);
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) results = pod_search_parse_itunes (json, length, &error);
  PodSearchResult *r;

  g_assert_no_error (error);
  g_assert_cmpuint (results->len, ==, 2);
  r = results->pdata[0];
  g_assert_cmpstr (r->title, ==, "The Tone Hour");
  g_assert_cmpstr (r->author, ==, "Ada Example");
  g_assert_cmpstr (r->feed_url, ==, "https://example.com/tone-hour/feed.xml");
  g_assert_cmpstr (r->image, ==, "https://example.com/600.jpg");
  g_assert_cmpstr (r->itunes_id, ==, "1000001");
  r = results->pdata[1];
  g_assert_cmpstr (r->title, ==, "Only Track Name");
  g_assert_null (r->author);
  g_assert_cmpstr (r->image, ==, "https://example.org/100.jpg");
}

static void
test_itunes_top (void)
{
  gsize length;
  g_autofree char *json = fixture ("itunes-top.json", &length);
  g_autofree char *one = NULL;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) results = pod_search_parse_itunes_top (json, length, &error);
  g_autoptr (GPtrArray) single = NULL;
  PodSearchResult *r;

  g_assert_no_error (error);
  g_assert_cmpuint (results->len, ==, 2);
  r = results->pdata[0];
  g_assert_cmpstr (r->title, ==, "Chart Tones");
  g_assert_cmpstr (r->author, ==, "Chart Maker");
  g_assert_cmpstr (r->itunes_id, ==, "2000001");
  g_assert_cmpstr (r->image, ==, "https://example.com/170.png");
  g_assert_null (r->feed_url);
  r = results->pdata[1];
  g_assert_cmpstr (r->itunes_id, ==, "2000002");
  g_assert_null (r->image);

  one = fixture ("itunes-top-one.json", &length);
  single = pod_search_parse_itunes_top (one, length, &error);
  g_assert_no_error (error);
  g_assert_cmpuint (single->len, ==, 1);
  g_assert_cmpstr (((PodSearchResult *) single->pdata[0])->title, ==, "Lonely Chart");
}

static void
test_fyyd (void)
{
  gsize length;
  g_autofree char *json = fixture ("fyyd.json", &length);
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) results = pod_search_parse_fyyd (json, length, &error);
  PodSearchResult *r;

  g_assert_no_error (error);
  g_assert_cmpuint (results->len, ==, 2);
  r = results->pdata[0];
  g_assert_cmpstr (r->title, ==, "Fyyd Tones");
  g_assert_cmpstr (r->feed_url, ==, "https://example.com/fyyd.xml");
  g_assert_cmpstr (r->image, ==, "https://example.com/fyyd.png");
  g_assert_cmpstr (r->author, ==, "Fy Example");
  r = results->pdata[1];
  g_assert_null (r->author);
  g_assert_null (r->image);
}

static void
test_gpodder (void)
{
  gsize length;
  g_autofree char *json = fixture ("gpodder.json", &length);
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) results = pod_search_parse_gpodder (json, length, &error);
  PodSearchResult *r;

  g_assert_no_error (error);
  g_assert_cmpuint (results->len, ==, 2);
  r = results->pdata[0];
  g_assert_cmpstr (r->title, ==, "Gpodder Tones");
  g_assert_cmpstr (r->feed_url, ==, "https://example.com/gpo.xml");
  g_assert_cmpstr (r->author, ==, "Gee Example");
  g_assert_cmpstr (r->image, ==, "https://example.com/gpo.png");
  r = results->pdata[1];
  g_assert_cmpstr (r->author, ==, "https://example.org/web/");
  g_assert_cmpstr (r->image, ==, "https://example.org/scaled.png");
}

static void
test_wrong (void)
{
  GError *error = NULL;

  g_assert_null (pod_search_parse_itunes ("[]", -1, &error));
  g_assert_nonnull (error);
  g_clear_error (&error);
  g_assert_null (pod_search_parse_itunes ("<html>", -1, &error));
  g_assert_nonnull (error);
  g_clear_error (&error);
  g_assert_null (pod_search_parse_itunes_top ("{\"results\": []}", -1, &error));
  g_assert_nonnull (error);
  g_clear_error (&error);
  g_assert_null (pod_search_parse_fyyd ("{\"status\": 0, \"msg\": \"error\"}", -1, &error));
  g_assert_nonnull (error);
  g_clear_error (&error);
  g_assert_null (pod_search_parse_gpodder ("{\"error\": 1}", -1, &error));
  g_assert_nonnull (error);
  g_clear_error (&error);
  g_assert_null (pod_search_parse_gpodder ("", 0, &error));
  g_assert_nonnull (error);
  g_clear_error (&error);
}

static void
test_normalize (void)
{
  static const struct {
    const char *in, *out;
  } cases[] = {
    { "example.com/feed.xml", "https://example.com/feed.xml" },
    { "  https://example.com/feed.xml  ", "https://example.com/feed.xml" },
    { "HTTP://Example.com/rss", "http://Example.com/rss" },
    { "feed://example.com/rss", "https://example.com/rss" },
    { "feed:https://example.com/rss", "https://example.com/rss" },
    { "feed:http://example.com/rss", "http://example.com/rss" },
    { "itpc://example.com/rss", "https://example.com/rss" },
    { "pcast://example.com/rss", "https://example.com/rss" },
    { "example.com:8080/rss?x=1", "https://example.com:8080/rss?x=1" },
    { "", NULL },
    { "   ", NULL },
    { "https://example.com/a feed", NULL },
    { "ftp://example.com/rss", NULL },
    { "file:///home/user/feed.xml", NULL },
    { "mailto:someone@example.com", NULL },
    { "javascript:alert(1)", NULL },
    { "https://", NULL },
    { NULL, NULL },
  };

  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      g_autofree char *out = pod_normalize_feed_url (cases[i].in);

      g_assert_cmpstr (out, ==, cases[i].out);
    }
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/search/urls", test_urls);
  g_test_add_func ("/search/itunes", test_itunes);
  g_test_add_func ("/search/itunes-top", test_itunes_top);
  g_test_add_func ("/search/fyyd", test_fyyd);
  g_test_add_func ("/search/gpodder", test_gpodder);
  g_test_add_func ("/search/wrong", test_wrong);
  g_test_add_func ("/search/normalize", test_normalize);
  return g_test_run ();
}
