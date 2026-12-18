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
  /* one without a feed is kept by its id: Apple's alone */
  g_assert_cmpuint (results->len, ==, 3);
  r = results->pdata[0];
  g_assert_cmpstr (r->title, ==, "The Tone Hour");
  g_assert_cmpstr (r->author, ==, "Ada Example");
  g_assert_cmpstr (r->feed_url, ==, "https://example.com/tone-hour/feed.xml");
  g_assert_cmpstr (r->image, ==, "https://example.com/600.jpg");
  g_assert_cmpstr (r->itunes_id, ==, "1000001");
  r = results->pdata[1];
  g_assert_cmpstr (r->title, ==, "No Feed Here");
  g_assert_null (r->feed_url);
  g_assert_nonnull (r->itunes_id);
  r = results->pdata[2];
  g_assert_cmpstr (r->title, ==, "Only Track Name");
  g_assert_null (r->author);
  g_assert_cmpstr (r->image, ==, "https://example.org/100.jpg");
}

static PodSearchResult *
result (const char *title, const char *feed, const char *id)
{
  PodSearchResult *r = g_new0 (PodSearchResult, 1);

  r->title = g_strdup (title);
  r->feed_url = g_strdup (feed);
  r->itunes_id = g_strdup (id);
  return r;
}

static PodSearchResult *
result_by (const char *title, const char *author, const char *feed)
{
  PodSearchResult *r = result (title, feed, NULL);

  r->author = g_strdup (author);
  return r;
}

/* a podcast Apple lists without its feed, found in the other directories by its title and author */
static void
test_find (void)
{
  g_autoptr (GPtrArray) fyyd = g_ptr_array_new_with_free_func ((GDestroyNotify) pod_search_result_free);
  g_autoptr (GPtrArray) gpodder = g_ptr_array_new_with_free_func ((GDestroyNotify) pod_search_result_free);
  GPtrArray *lists[] = { fyyd, NULL, gpodder };
  g_autoptr (GPtrArray) found = NULL;

  g_ptr_array_add (fyyd, result_by ("Le Masque et la Plume", "France Inter",
                                    "https://radiofrance-podcast.net/podcast09/a/podcast_c266.xml"));
  /* not the same title */
  g_ptr_array_add (fyyd, result_by ("Le masque et la plume dans le cul", "France Inter", "https://example.com/1.xml"));
  /* the same title, someone else's */
  g_ptr_array_add (fyyd, result_by ("Le masque et la plume", "Marguerite", "https://example.com/2.xml"));
  /* without a feed */
  g_ptr_array_add (fyyd, result_by ("Le masque et la plume", "France Inter", NULL));
  /* the author as more words; the same feed again (another scheme); no author; a web address for one */
  g_ptr_array_add (gpodder, result_by ("le masque et la plume !", "France Inter (podcast@radiofrance.com)",
                                       "http://radiofrance-podcast.net/podcast09/rss_14007.xml"));
  g_ptr_array_add (gpodder, result_by ("Le masque et la plume", NULL,
                                       "https://radiofrance-podcast.net/podcast09/rss_14007.xml/"));
  g_ptr_array_add (gpodder, result_by ("Le masque et la plume", NULL, "https://example.com/3.xml"));
  g_ptr_array_add (gpodder, result_by ("Le masque et la plume", "https://www.radiofrance.fr/franceinter",
                                       "https://example.com/4.xml"));

  found = pod_search_find (lists, G_N_ELEMENTS (lists), "Le masque et la plume", "France Inter");
  g_assert_cmpuint (found->len, ==, 4);
  g_assert_true (found->pdata[0] == fyyd->pdata[0]);
  g_assert_true (found->pdata[1] == gpodder->pdata[0]);
  g_assert_true (found->pdata[2] == gpodder->pdata[2]);
  g_assert_true (found->pdata[3] == gpodder->pdata[3]);
  g_clear_pointer (&found, g_ptr_array_unref);
  /* no author to compare: every one of that title */
  found = pod_search_find (lists, G_N_ELEMENTS (lists), "LE MASQUE ET LA PLUME", NULL);
  g_assert_cmpuint (found->len, ==, 5);
  g_clear_pointer (&found, g_ptr_array_unref);
  /* none of that title; no title */
  found = pod_search_find (lists, G_N_ELEMENTS (lists), "Le journal de 08h00", "France Inter");
  g_assert_cmpuint (found->len, ==, 0);
  g_clear_pointer (&found, g_ptr_array_unref);
  found = pod_search_find (lists, G_N_ELEMENTS (lists), "", "France Inter");
  g_assert_cmpuint (found->len, ==, 0);
}

/* the directories' results as one list: each podcast once, as the first directory lists it */
static void
test_merge (void)
{
  g_autoptr (GPtrArray) apple = g_ptr_array_new_with_free_func ((GDestroyNotify) pod_search_result_free);
  g_autoptr (GPtrArray) fyyd = g_ptr_array_new_with_free_func ((GDestroyNotify) pod_search_result_free);
  g_autoptr (GPtrArray) gpodder = g_ptr_array_new_with_free_func ((GDestroyNotify) pod_search_result_free);
  GPtrArray *lists[] = { apple, NULL, fyyd, gpodder };
  g_autoptr (GArray) picks = NULL;
  static const guint want[][2] = { { 0, 0 }, { 0, 1 }, { 0, 2 }, { 0, 4 }, { 2, 0 }, { 2, 3 }, { 3, 2 } };

  g_ptr_array_add (apple, result ("Radiolab", "https://feeds.example.com/radiolab", "1"));
  /* two podcasts of one title in one directory: both */
  g_ptr_array_add (apple, result ("The Daily", "https://feeds.example.com/daily", "2"));
  g_ptr_array_add (apple, result ("The Daily", "https://other.example.com/daily.xml", "3"));
  /* Apple's alone, which another directory has with a feed: that one */
  g_ptr_array_add (apple, result ("Only Apple? No", NULL, "4"));
  /* Apple's alone, and nobody else has it: kept, once */
  g_ptr_array_add (apple, result ("Only Apple", NULL, "5"));
  g_ptr_array_add (apple, result ("Only Apple", NULL, "5"));
  g_ptr_array_add (fyyd, result ("Only Apple? No!", "https://fyyd.example.de/no.xml", NULL));
  /* the same feed again, its scheme and case and slash aside */
  g_ptr_array_add (fyyd, result ("Radiolab (fyyd)", "HTTP://feeds.example.com/radiolab/", NULL));
  /* an older listing of an Apple podcast, its title in another case and punctuation */
  g_ptr_array_add (fyyd, result ("radiolab!", "http://www.radiolab.example.org/feed", NULL));
  g_ptr_array_add (fyyd, result ("Garden Talk", "https://garden.example.org/rss", NULL));
  /* fyyd's listing of it comes before gpodder.net's */
  g_ptr_array_add (gpodder, result ("Garden talk", "http://garden.example.org/old", NULL));
  g_ptr_array_add (gpodder, result ("RADIOLAB", "http://radiolab.example.org/old.xml", NULL));
  g_ptr_array_add (gpodder, result ("Night Sky", "http://sky.example.org/feed", NULL));
  picks = pod_search_merge (lists, G_N_ELEMENTS (lists));
  for (guint i = 0; i < picks->len; i++)
    {
      PodSearchPick *p = &g_array_index (picks, PodSearchPick, i);

      g_test_message ("%u: %u %u", i, p->list, p->index);
    }
  g_assert_cmpuint (picks->len, ==, G_N_ELEMENTS (want));
  for (guint i = 0; i < picks->len; i++)
    {
      PodSearchPick *p = &g_array_index (picks, PodSearchPick, i);

      g_assert_cmpuint (p->list, ==, want[i][0]);
      g_assert_cmpuint (p->index, ==, want[i][1]);
    }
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
  g_test_add_func ("/search/merge", test_merge);
  g_test_add_func ("/search/find", test_find);
  g_test_add_func ("/search/fyyd", test_fyyd);
  g_test_add_func ("/search/gpodder", test_gpodder);
  g_test_add_func ("/search/wrong", test_wrong);
  g_test_add_func ("/search/normalize", test_normalize);
  return g_test_run ();
}
