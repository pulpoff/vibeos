/* Subscribing and refreshing against the test server: the preview (a feed, a web page naming one, a feed in pages),
 * a refresh that finds nothing new (304) and one that finds an episode, a feed moved for good (301s,
 * itunes:new-feed-url), a feed that fails, and what follows a refresh: auto download within its limit and episode
 * cleanup. */
#include "pod-download.h"
#include "pod-refresh.h"
#include "pod-settings.h"
#include "pod-store.h"
#include "pod-test-server.h"

#include <string.h>

static PodTestServer *server;
static char *tmp;

typedef struct {
  gboolean   done;
  PodParsed *parsed;
  char      *final_url;
  GPtrArray *found;
  GError    *error;
} Preview;

static void
on_preview (GObject *source, GAsyncResult *result, gpointer data)
{
  Preview *p = data;

  p->parsed = pod_preview_finish (result, &p->final_url, &p->found, &p->error);
  p->done = TRUE;
}

static void
preview_clear (Preview *p)
{
  g_clear_pointer (&p->parsed, pod_parsed_free);
  g_clear_pointer (&p->final_url, g_free);
  g_clear_pointer (&p->found, g_ptr_array_unref);
  g_clear_error (&p->error);
  p->done = FALSE;
}

static Preview
preview (const char *path)
{
  g_autofree char *url = pod_test_server_url (server, path);
  Preview p = { 0 };

  pod_preview (url, NULL, on_preview, &p);
  g_assert_true (pod_test_wait (&p.done, 15));
  return p;
}

static void
test_preview (void)
{
  Preview p = preview ("/feed.xml");
  g_autofree char *url = pod_test_server_url (server, "/feed.xml");

  g_assert_no_error (p.error);
  g_assert_cmpstr (p.parsed->title, ==, "Tone Talk");
  g_assert_cmpuint (p.parsed->items->len, ==, 3);
  g_assert_cmpstr (p.final_url, ==, url);
  preview_clear (&p);
  /* a web page: not a feed, the feeds it names */
  p = preview ("/page.html");
  g_assert_error (p.error, POD_FEED_ERROR, POD_FEED_ERROR_HTML);
  g_assert_nonnull (p.found);
  g_assert_cmpuint (p.found->len, ==, 1);
  g_assert_cmpstr (((PodLink *) p.found->pdata[0])->url, ==, url);
  preview_clear (&p);
  /* moved for good: the address it ended at */
  p = preview ("/permanent2");
  g_assert_cmpstr (p.final_url, ==, url);
  preview_clear (&p);
  /* moved for now: the address given */
  p = preview ("/temporary");
  {
    g_autofree char *temporary = pod_test_server_url (server, "/temporary");

    g_assert_cmpstr (p.final_url, ==, temporary);
  }
  preview_clear (&p);
  /* in pages: both read, the repeated episode once */
  p = preview ("/paged.xml");
  g_assert_no_error (p.error);
  g_assert_cmpuint (p.parsed->items->len, ==, 3);
  g_assert_cmpstr (((PodItem *) p.parsed->items->pdata[0])->title, ==, "Episode 3");
  g_assert_cmpstr (((PodItem *) p.parsed->items->pdata[2])->title, ==, "Episode 1");
  g_assert_cmpuint (pod_test_server_hits (server, "/paged2.xml"), ==, 1);
  preview_clear (&p);
  p = preview ("/notfound");
  g_assert_error (p.error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
  preview_clear (&p);
}

static gint64
subscribe (const char *path)
{
  Preview p = preview (path);
  gint64 id;

  g_assert_no_error (p.error);
  id = pod_subscribe (p.final_url, p.parsed);
  preview_clear (&p);
  return id;
}

typedef struct {
  gboolean finished;
  guint    found;
} Refreshed;

static void
on_finished (PodRefresher *r, guint found, Refreshed *out)
{
  out->finished = TRUE;
  out->found = found;
}

static Refreshed
refresh_all (void)
{
  PodRefresher *r = pod_refresher_get_default ();
  Refreshed out = { 0 };
  gulong id = g_signal_connect (r, "finished", G_CALLBACK (on_finished), &out);

  pod_refresher_refresh_all (r, TRUE);
  g_assert_true (pod_test_wait (&out.finished, 20));
  g_signal_handler_disconnect (r, id);
  g_assert_false (pod_refresher_busy (r));
  return out;
}

static void
remove_all (void)
{
  PodStore *store = pod_store_get_default ();
  g_autoptr (GPtrArray) feeds = pod_store_feeds (store, 0);

  for (guint i = 0; i < feeds->len; i++)
    pod_store_remove_feed (store, ((PodFeed *) feeds->pdata[i])->id);
}

static void
test_refresh (void)
{
  PodStore *store = pod_store_get_default ();
  gint64 id = subscribe ("/feed.xml");
  g_autoptr (PodFeed) feed = pod_store_feed (store, id);
  PodQuery all = { .feed_id = id };
  PodQuery inbox = { .feed_id = id, .filter = POD_FILTER_NEW };
  guint hits;
  Refreshed r;

  g_assert_cmpint (pod_store_count (store, &all), ==, 3);
  g_assert_cmpint (pod_store_count (store, &inbox), ==, 1);
  g_assert_true (pod_refresher_due (pod_refresher_get_default ()));
  /* the first refresh learns the validators */
  r = refresh_all ();
  g_assert_cmpuint (r.found, ==, 0);
  g_clear_object (&feed);
  feed = pod_store_feed (store, id);
  g_assert_cmpstr (feed->etag, ==, "\"feed-v1\"");
  g_assert_null (feed->error);
  g_assert_false (pod_refresher_due (pod_refresher_get_default ()));
  /* nothing new: 304, nothing read */
  hits = pod_test_server_hits (server, "/feed.xml");
  r = refresh_all ();
  g_assert_cmpuint (r.found, ==, 0);
  g_assert_cmpuint (pod_test_server_hits (server, "/feed.xml"), ==, hits + 1);
  /* a new episode: in the inbox */
  pod_test_server_set_version (server, 2);
  r = refresh_all ();
  g_assert_cmpuint (r.found, ==, 1);
  g_assert_cmpint (pod_store_count (store, &all), ==, 4);
  g_assert_cmpint (pod_store_count (store, &inbox), ==, 2);
  pod_test_server_set_version (server, 1);
  /* its counts: the two new ones */
  g_clear_object (&feed);
  feed = pod_store_feed (store, id);
  g_assert_cmpint (feed->n_new, ==, 2);
  remove_all ();
}

static void
test_moved (void)
{
  PodStore *store = pod_store_get_default ();
  g_autofree char *old = pod_test_server_url (server, "/old.xml");
  g_autofree char *now = pod_test_server_url (server, "/feed.xml");
  g_autofree char *other = pod_test_server_url (server, "/new-url.xml");
  gint64 id = subscribe ("/old.xml");
  g_autoptr (PodFeed) feed = pod_store_feed (store, id);

  g_assert_cmpstr (feed->url, ==, old);
  /* the old address now redirects for good: the podcast follows */
  pod_test_server_move_old (server);
  refresh_all ();
  g_clear_object (&feed);
  feed = pod_store_feed (store, id);
  g_assert_cmpstr (feed->url, ==, now);
  remove_all ();
  /* itunes:new-feed-url */
  id = subscribe ("/new-url.xml");
  g_clear_object (&feed);
  feed = pod_store_feed (store, id);
  g_assert_cmpstr (feed->url, ==, other);
  refresh_all ();
  g_clear_object (&feed);
  feed = pod_store_feed (store, id);
  g_assert_cmpstr (feed->url, ==, now);
  remove_all ();
}

static void
test_failing (void)
{
  PodStore *store = pod_store_get_default ();
  gint64 id = subscribe ("/feed.xml");
  g_autoptr (PodFeed) feed = NULL;

  /* the feed went (its address now gives 404) */
  {
    g_autofree char *gone = pod_test_server_url (server, "/notfound");

    pod_store_feed_set_url (store, id, gone);
  }
  refresh_all ();
  feed = pod_store_feed (store, id);
  g_assert_nonnull (feed->error);
  g_assert_cmpint (feed->n_episodes, ==, 3);
  remove_all ();
}

static void
on_idle (PodDownloader *d, gboolean *flag)
{
  *flag = TRUE;
}

static void
wait_downloads (void)
{
  PodDownloader *d = pod_downloader_get_default ();
  gboolean idle = !pod_downloader_busy (d);
  gulong id = g_signal_connect (d, "idle", G_CALLBACK (on_idle), &idle);

  g_assert_true (pod_test_wait (&idle, 20));
  g_signal_handler_disconnect (d, id);
}

static void
test_auto_download (void)
{
  PodStore *store = pod_store_get_default ();
  GSettings *settings = pod_settings ();
  gint64 id = subscribe ("/feed.xml");
  PodQuery downloaded = { .filter = POD_FILTER_DOWNLOADED };
  PodQuery all = { .feed_id = id, .sort = POD_SORT_DATE_OLD };
  g_autoptr (GPtrArray) episodes = pod_store_episodes (store, &all);

  g_settings_set_boolean (settings, "enqueue-downloaded", FALSE);
  /* off: nothing */
  pod_auto_download ();
  wait_downloads ();
  g_assert_cmpuint (pod_store_count (store, &downloaded), ==, 0);
  /* on, with room for two: the inbox's newest first, then nothing more */
  g_settings_set_boolean (settings, "auto-download", TRUE);
  g_settings_set_uint (settings, "auto-download-limit", 2);
  pod_auto_download ();
  wait_downloads ();
  g_assert_cmpuint (pod_store_count (store, &downloaded), ==, 1);
  g_assert_true (pod_episode_is_downloaded (episodes->pdata[2]));
  /* the queue's come first, in the queue's order */
  pod_store_queue_add (store, episodes, POD_ENQUEUE_BACK, 0);
  pod_auto_download ();
  wait_downloads ();
  g_assert_cmpuint (pod_store_count (store, &downloaded), ==, 2);
  g_assert_true (pod_episode_is_downloaded (episodes->pdata[0]));
  g_assert_false (pod_episode_is_downloaded (episodes->pdata[1]));
  /* full: a played one makes room */
  pod_store_set_completed (store, episodes->pdata[0]);
  pod_store_queue_remove (store, episodes);
  pod_store_queue_add (store, episodes, POD_ENQUEUE_BACK, 0);
  g_settings_set_int (settings, "episode-cleanup", -1);
  pod_auto_download ();
  wait_downloads ();
  g_assert_false (pod_episode_is_downloaded (episodes->pdata[0]));
  g_assert_true (pod_episode_is_downloaded (episodes->pdata[1]));
  g_assert_cmpuint (pod_store_count (store, &downloaded), ==, 2);
  /* the podcast's own setting overrides the app's */
  {
    g_autoptr (PodFeed) feed = pod_store_feed (store, id);

    feed->auto_download = 0;
    pod_store_save_feed_settings (store, feed);
  }
  g_settings_set_uint (settings, "auto-download-limit", 0);
  pod_auto_download ();
  wait_downloads ();
  g_assert_cmpuint (pod_store_count (store, &downloaded), ==, 2);
  g_settings_reset (settings, "auto-download");
  g_settings_reset (settings, "auto-download-limit");
  g_settings_reset (settings, "enqueue-downloaded");
  g_settings_reset (settings, "episode-cleanup");
  for (guint i = 0; i < episodes->len; i++)
    pod_downloader_delete (pod_downloader_get_default (), episodes->pdata[i]);
  remove_all ();
}

static void
test_cleanup (void)
{
  PodStore *store = pod_store_get_default ();
  GSettings *settings = pod_settings ();
  gint64 id = subscribe ("/feed.xml");
  PodQuery all = { .feed_id = id, .sort = POD_SORT_DATE_OLD };
  PodQuery downloaded = { .filter = POD_FILTER_DOWNLOADED };
  g_autoptr (GPtrArray) episodes = pod_store_episodes (store, &all);

  g_settings_set_boolean (settings, "enqueue-downloaded", FALSE);
  for (guint i = 0; i < episodes->len; i++)
    pod_downloader_add (pod_downloader_get_default (), episodes->pdata[i], FALSE);
  wait_downloads ();
  g_assert_cmpuint (pod_store_count (store, &downloaded), ==, 3);
  pod_store_set_completed (store, episodes->pdata[0]);
  pod_store_set_completed (store, episodes->pdata[1]);
  pod_store_set_favorite (store, episodes->pdata[1], TRUE);
  /* never */
  pod_cleanup ();
  g_assert_cmpuint (pod_store_count (store, &downloaded), ==, 3);
  /* a day after: not yet */
  g_settings_set_int (settings, "episode-cleanup", 24);
  pod_cleanup ();
  g_assert_cmpuint (pod_store_count (store, &downloaded), ==, 3);
  /* once played: the played one, not the favorite */
  g_settings_set_int (settings, "episode-cleanup", 0);
  pod_cleanup ();
  g_assert_cmpuint (pod_store_count (store, &downloaded), ==, 2);
  g_assert_false (pod_episode_is_downloaded (episodes->pdata[0]));
  g_assert_true (pod_episode_is_downloaded (episodes->pdata[1]));
  /* favorites too, when they are not kept */
  g_settings_set_boolean (settings, "keep-favorites", FALSE);
  pod_cleanup ();
  g_assert_cmpuint (pod_store_count (store, &downloaded), ==, 1);
  /* when not in the queue: one played but queued stays */
  g_settings_set_int (settings, "episode-cleanup", -2);
  pod_store_set_completed (store, episodes->pdata[2]);
  {
    g_autoptr (GPtrArray) one = g_ptr_array_new ();

    g_ptr_array_add (one, episodes->pdata[2]);
    pod_store_queue_add (store, one, POD_ENQUEUE_BACK, 0);
    pod_cleanup ();
    g_assert_cmpuint (pod_store_count (store, &downloaded), ==, 1);
    pod_store_queue_remove (store, one);
    pod_cleanup ();
    g_assert_cmpuint (pod_store_count (store, &downloaded), ==, 0);
  }
  g_settings_reset (settings, "episode-cleanup");
  g_settings_reset (settings, "keep-favorites");
  g_settings_reset (settings, "enqueue-downloaded");
  remove_all ();
}

static void
test_due (void)
{
  PodStore *store = pod_store_get_default ();
  PodRefresher *r = pod_refresher_get_default ();
  g_autofree char *long_ago = g_strdup_printf ("%" G_GINT64_FORMAT, g_get_real_time () / G_USEC_PER_SEC - 13 * 3600);

  /* no podcasts: never */
  g_assert_false (pod_refresher_due (r));
  subscribe ("/feed.xml");
  pod_store_set_meta (store, "last-refresh", long_ago);
  g_assert_true (pod_refresher_due (r));
  g_settings_set_uint (pod_settings (), "update-interval", 24);
  g_assert_false (pod_refresher_due (r));
  /* manual only */
  g_settings_set_uint (pod_settings (), "update-interval", 0);
  g_assert_false (pod_refresher_due (r));
  g_settings_reset (pod_settings (), "update-interval");
  remove_all ();
}

int
main (int argc, char **argv)
{
  int status;

  tmp = g_dir_make_tmp ("pod-refresh-XXXXXX", NULL);
  g_setenv ("POD_DATA_DIR", tmp, TRUE);
  g_setenv ("POD_CACHE_DIR", tmp, TRUE);
  g_unsetenv ("POD_METERED");
  g_test_init (&argc, &argv, NULL);
  pod_store_set_default (pod_store_new (":memory:", NULL));
  server = pod_test_server_new ();
  g_test_add_func ("/refresh/preview", test_preview);
  g_test_add_func ("/refresh/refresh", test_refresh);
  g_test_add_func ("/refresh/moved", test_moved);
  g_test_add_func ("/refresh/failing", test_failing);
  g_test_add_func ("/refresh/auto-download", test_auto_download);
  g_test_add_func ("/refresh/cleanup", test_cleanup);
  g_test_add_func ("/refresh/due", test_due);
  status = g_test_run ();
  pod_test_server_free (server);
  pod_test_remove_tree (tmp);
  return status;
}
