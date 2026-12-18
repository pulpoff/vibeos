/* Subscribing and refreshing against the test server: the preview (a feed, a web page naming one, a feed in pages),
 * a refresh that finds nothing new (304) and one that finds an episode, a feed moved for good (301s,
 * itunes:new-feed-url), a feed that fails, and what follows a refresh: auto download within its limit and episode
 * cleanup. The ways real feeds failed a subscription, each said in the log; a big podcast subscribed to a slice at a
 * time while the window goes on, one removed meanwhile, and one never finished. */
/* the window's drawing, below input and above the merge's slices (GDK_PRIORITY_REDRAW, without GDK here) */
#define GDK_PRIORITY_REDRAW_LIKE (G_PRIORITY_HIGH_IDLE + 20)
#include "pod-download.h"
#include "pod-net.h"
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
  /* (a big feed on a busy machine takes a while) */
  g_assert_true (pod_test_wait (&p.done, 90));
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
  /* a failure is said in the log too, with the address */
  g_test_expect_message ("vibeos-podcasts", G_LOG_LEVEL_WARNING, "The podcast at http://*/notfound could not be read: "
                         "HTTP 404*");
  p = preview ("/notfound");
  g_test_assert_expected_messages ();
  g_assert_error (p.error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
  preview_clear (&p);
}

/* what real feeds did that failed a subscription (a survey of ~500 from the directories, 2026-12-18), through the
 * app's own preview, the step before Subscribe */
static void
test_preview_failures (void)
{
  static const struct {
    const char *path, *title;
  } good[] = {
    { "/chain", "Tone Talk" },                  /* permanent redirects, three of them */
    { "/ua.xml", "Tone Talk" },                 /* a firewall that dropped the old User-Agent */
    { "/gzip.xml", "Packed Tones" },
    { "/deflate.xml", "Packed Tones" },
    { "/break-once.xml", "Tone Talk" },         /* a connection closed under the request */
    { "/cp1251.xml", "Подкаст о звуках" },      /* only the Content-Type names the encoding */
    { "/cp1255.xml", "פודקאסט של צלילים" },
  };
  static const struct {
    const char *path;
    GQuark (*domain) (void);
    int code;
    guint status;
  } bad[] = {
    { "/gone.xml", g_io_error_quark, G_IO_ERROR_NOT_FOUND, 410 },
    { "/unavailable.xml", g_io_error_quark, G_IO_ERROR_FAILED, 503 },
    { "/nowhere", g_io_error_quark, G_IO_ERROR_INVALID_DATA, 0 },
    { "/empty.xml", pod_feed_error_quark, POD_FEED_ERROR_EMPTY, 0 },
    { "/slow.xml", g_io_error_quark, G_IO_ERROR_TIMED_OUT, 0 },
  };

  for (guint i = 0; i < G_N_ELEMENTS (good); i++)
    {
      Preview p = preview (good[i].path);

      g_assert_no_error (p.error);
      g_assert_cmpstr (p.parsed->title, ==, good[i].title);
      g_assert_cmpuint (p.parsed->items->len, >=, 1);
      if (g_str_has_prefix (good[i].path, "/cp"))
        {
          g_autofree char *episode = g_strconcat (good[i].title, " 1", NULL);

          g_assert_cmpstr (((PodItem *) p.parsed->items->pdata[0])->title, ==, episode);
        }
      if (!strcmp (good[i].path, "/chain"))
        {
          g_autofree char *final = pod_test_server_url (server, "/feed.xml");

          g_assert_cmpstr (p.final_url, ==, final);
        }
      preview_clear (&p);
    }
  for (guint i = 0; i < G_N_ELEMENTS (bad); i++)
    {
      g_autofree char *pattern = g_strdup_printf ("The podcast at http://*%s could not be read: *", bad[i].path);
      Preview p;

      g_test_expect_message ("vibeos-podcasts", G_LOG_LEVEL_WARNING, pattern);
      p = preview (bad[i].path);
      g_test_assert_expected_messages ();
      g_assert_error (p.error, bad[i].domain (), bad[i].code);
      g_assert_cmpuint (pod_net_error_status (p.error), ==, bad[i].status);
      g_assert_null (p.parsed);
      preview_clear (&p);
    }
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

typedef struct {
  gboolean done;
  gint64   id;
  GError  *error;
  guint    calls, last_done, total;
  gint64   last_tick, worst_gap;  /* the window's frames meanwhile: the longest wait between two */
} Subscribing;

static void
on_subscribe_progress (guint done, guint total, gpointer data)
{
  Subscribing *s = data;

  g_assert_cmpuint (done, >=, s->last_done);
  s->calls++;
  s->last_done = done;
  s->total = total;
}

static void
on_subscribed (GObject *source, GAsyncResult *result, gpointer data)
{
  Subscribing *s = data;

  s->id = pod_subscribe_finish (result, &s->error);
  s->done = TRUE;
}

/* a frame of the window, at its priority */
static gboolean
on_tick (gpointer data)
{
  Subscribing *s = data;
  gint64 now = g_get_monotonic_time ();

  if (s->last_tick)
    s->worst_gap = MAX (s->worst_gap, now - s->last_tick);
  s->last_tick = now;
  return G_SOURCE_CONTINUE;
}

/* a big podcast subscribed to: its episodes go in a slice at a time, the window drawing meanwhile, the progress told */
static void
test_subscribe_async (void)
{
  PodStore *store = pod_store_get_default ();
  Preview p;
  Subscribing s = { 0 };
  PodQuery all = { 0 }, inbox = { .filter = POD_FILTER_NEW };
  g_autoptr (PodFeed) feed = NULL;
  gint64 id, start, took;
  guint tick;

  /* enough for many slices, even in a store in memory */
  pod_test_server_set_many (server, 10000);
  p = preview ("/huge.xml");
  pod_test_server_set_many (server, 2000);
  g_assert_no_error (p.error);
  g_assert_cmpuint (p.parsed->items->len, ==, 10000);
  tick = g_timeout_add_full (GDK_PRIORITY_REDRAW_LIKE, 16, on_tick, &s, NULL);
  start = g_get_monotonic_time ();
  pod_subscribe_async (p.final_url, p.parsed, on_subscribe_progress, &s, on_subscribed, &s);
  /* the podcast is there at once, its details too, but not refreshed until its episodes are all in */
  feed = pod_store_feed_by_url (store, p.final_url);
  g_assert_nonnull (feed);
  id = feed->id;
  g_assert_cmpstr (feed->title, ==, "Many Tones");
  g_assert_cmpint (feed->last_update, ==, 0);
  g_assert_true (pod_store_feed_merging (store, id));
  /* subscribed again meanwhile (a second tap): the same podcast */
  {
    Subscribing again = { 0 };

    pod_subscribe_async (p.final_url, p.parsed, NULL, NULL, on_subscribed, &again);
    g_assert_true (pod_test_wait (&again.done, 5));
    g_assert_cmpint (again.id, ==, id);
  }
  g_assert_true (pod_test_wait (&s.done, 120));
  took = g_get_monotonic_time () - start;
  g_source_remove (tick);
  g_assert_no_error (s.error);
  g_assert_cmpint (s.id, ==, id);
  g_assert_false (pod_store_feed_merging (store, id));
  g_assert_cmpuint (s.calls, >, 2);
  g_assert_cmpuint (s.last_done, ==, 10000);
  g_assert_cmpuint (s.total, ==, 10000);
  /* the window went on: no frame waited for long (a slice is ~30 ms; all at once, it waited for the whole merge),
   * however busy the machine is */
  g_test_message ("the longest wait between two frames: %" G_GINT64_FORMAT " ms of %" G_GINT64_FORMAT " ms",
                  s.worst_gap / 1000, took / 1000);
  g_assert_cmpint (s.worst_gap, <, MAX (100 * 1000, took / 2));
  all.feed_id = inbox.feed_id = id;
  g_assert_cmpint (pod_store_count (store, &all), ==, 10000);
  /* a new subscription's newest episode alone in the inbox */
  g_assert_cmpint (pod_store_count (store, &inbox), ==, 1);
  g_clear_object (&feed);
  feed = pod_store_feed (store, id);
  g_assert_cmpint (feed->last_update, >, 0);
  preview_clear (&p);
  remove_all ();
}

/* a podcast removed while its episodes go in: the subscription stops, nothing of it is left, and the log says so */
static void
test_subscribe_removed (void)
{
  PodStore *store = pod_store_get_default ();
  Preview p = preview ("/huge.xml");
  Subscribing s = { 0 };
  PodQuery all = { 0 };
  g_autoptr (PodFeed) feed = NULL;

  g_assert_no_error (p.error);
  pod_subscribe_async (p.final_url, p.parsed, NULL, NULL, on_subscribed, &s);
  feed = pod_store_feed_by_url (store, p.final_url);
  g_assert_nonnull (feed);
  /* (before its first slice: a store in memory adds the episodes too fast to catch it later) */
  g_assert_true (pod_store_feed_merging (store, feed->id));
  g_test_expect_message ("vibeos-podcasts", G_LOG_LEVEL_MESSAGE, "Subscribing to http://*/huge.xml stopped: *");
  pod_store_remove_feed (store, feed->id);
  g_assert_true (pod_test_wait (&s.done, 20));
  g_test_assert_expected_messages ();
  g_assert_error (s.error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
  g_assert_cmpint (s.id, ==, 0);
  g_assert_cmpint (pod_store_count (store, &all), ==, 0);
  g_clear_error (&s.error);
  preview_clear (&p);
}

/* a subscription the app never finished (it closed while the episodes went in): the next refresh finishes it as a
 * subscription, its newest episode alone in the inbox, not all of them */
static void
test_subscribe_unfinished (void)
{
  PodStore *store = pod_store_get_default ();
  g_autofree char *url = pod_test_server_url (server, "/feed.xml");
  gint64 id = pod_store_add_feed_row (store, url);
  PodQuery all = { .feed_id = id }, inbox = { .feed_id = id, .filter = POD_FILTER_NEW };

  g_assert_cmpint (id, >, 0);
  g_assert_cmpint (pod_store_count (store, &all), ==, 0);
  refresh_all ();
  g_assert_cmpint (pod_store_count (store, &all), ==, 3);
  g_assert_cmpint (pod_store_count (store, &inbox), ==, 1);
  remove_all ();
}

/* Subscribe again (Try again) on a podcast whose subscribe failed: its episodes go in now, not at the next refresh */
static void
test_subscribe_again (void)
{
  PodStore *store = pod_store_get_default ();
  Preview p = preview ("/feed.xml");
  Subscribing s = { 0 };
  gint64 id = pod_store_add_feed_row (store, p.final_url);
  PodQuery all = { .feed_id = id }, inbox = { .feed_id = id, .filter = POD_FILTER_NEW };
  g_autoptr (PodFeed) feed = NULL;

  g_assert_no_error (p.error);
  g_assert_cmpint (id, >, 0);
  pod_subscribe_async (p.final_url, p.parsed, NULL, NULL, on_subscribed, &s);
  g_assert_true (pod_test_wait (&s.done, 20));
  g_assert_no_error (s.error);
  g_assert_cmpint (s.id, ==, id);
  g_assert_cmpint (pod_store_count (store, &all), ==, 3);
  g_assert_cmpint (pod_store_count (store, &inbox), ==, 1);
  feed = pod_store_feed (store, id);
  g_assert_cmpint (feed->last_update, >, 0);
  preview_clear (&p);
  remove_all ();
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
  /* a server that never answers fails in 2 s, not 30 */
  g_setenv ("POD_NET_TIMEOUT", "2", TRUE);
  g_test_init (&argc, &argv, NULL);
  pod_store_set_default (pod_store_new (":memory:", NULL));
  server = pod_test_server_new ();
  g_test_add_func ("/refresh/preview", test_preview);
  g_test_add_func ("/refresh/preview-failures", test_preview_failures);
  g_test_add_func ("/refresh/subscribe-async", test_subscribe_async);
  g_test_add_func ("/refresh/subscribe-removed", test_subscribe_removed);
  g_test_add_func ("/refresh/refresh", test_refresh);
  g_test_add_func ("/refresh/moved", test_moved);
  g_test_add_func ("/refresh/failing", test_failing);
  g_test_add_func ("/refresh/auto-download", test_auto_download);
  g_test_add_func ("/refresh/cleanup", test_cleanup);
  g_test_add_func ("/refresh/due", test_due);
  /* (after the tests that want no refresh run before them) */
  g_test_add_func ("/refresh/subscribe-unfinished", test_subscribe_unfinished);
  g_test_add_func ("/refresh/subscribe-again", test_subscribe_again);
  status = g_test_run ();
  pod_test_server_free (server);
  pod_test_remove_tree (tmp);
  return status;
}
