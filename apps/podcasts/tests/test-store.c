/* The store: podcasts added and merged, the inbox, played state and positions, the queue, the lists' filters and
 * sorts, the statistics, and the store kept across a restart. */
#include "pod-feed.h"
#include "pod-settings.h"
#include "pod-store.h"

#include <glib/gstdio.h>
#include <string.h>

static char *tmp;

#define FEED_HEAD "<?xml version=\"1.0\"?><rss version=\"2.0\" xmlns:itunes=\"http://www.itunes.com/dtds/podcast-1.0.dtd\">" \
                  "<channel><title>Store Test</title><itunes:author>Someone</itunes:author>"
#define FEED_TAIL "</channel></rss>"

static char *
item (int n, const char *date, gboolean with_guid)
{
  g_autofree char *guid = with_guid ? g_strdup_printf ("<guid>g-%d</guid>", n) : g_strdup ("");

  return g_strdup_printf ("<item><title>Episode %d</title>%s<pubDate>%s</pubDate>"
                          "<description>Notes %d</description><itunes:duration>%d:00</itunes:duration>"
                          "<enclosure url=\"https://example.org/%d.mp3\" length=\"%d000\" type=\"audio/mpeg\"/></item>",
                          n, guid, date, n, 10 * n, n, n);
}

static PodParsed *
parse (const char *body)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *xml = g_strconcat (FEED_HEAD, body, FEED_TAIL, NULL);
  PodParsed *parsed = pod_feed_parse (xml, -1, "https://example.org/feed.xml", &error);

  g_assert_no_error (error);
  return parsed;
}

static const char *const DATES[] = { "", "Mon, 01 Dec 2026 10:00:00 +0000", "Tue, 02 Dec 2026 10:00:00 +0000",
                                     "Wed, 03 Dec 2026 10:00:00 +0000", "Thu, 04 Dec 2026 10:00:00 +0000",
                                     "Fri, 05 Dec 2026 10:00:00 +0000" };

static PodParsed *
feed_of (int first, int last)
{
  GString *body = g_string_new (NULL);

  for (int n = last; n >= first; n--)
    {
      g_autofree char *it = item (n, DATES[n], TRUE);

      g_string_append (body, it);
    }
  {
    g_autofree char *b = g_string_free (body, FALSE);

    return parse (b);
  }
}

static PodStore *
fresh_store (void)
{
  g_autoptr (GError) error = NULL;
  PodStore *store = pod_store_new (":memory:", &error);

  g_assert_no_error (error);
  pod_store_set_default (store);
  return store;
}

static PodEpisode *
by_title (GPtrArray *episodes, const char *title)
{
  for (guint i = 0; i < episodes->len; i++)
    if (!g_strcmp0 (((PodEpisode *) episodes->pdata[i])->title, title))
      return episodes->pdata[i];
  return NULL;
}

static void
test_add_and_merge (void)
{
  g_autoptr (PodStore) store = fresh_store ();
  g_autoptr (PodParsed) first = feed_of (1, 3);
  g_autoptr (PodParsed) second = feed_of (1, 4);
  g_autoptr (GArray) new_ids = g_array_new (FALSE, FALSE, sizeof (gint64));
  PodQuery all = { 0 };
  PodQuery inbox = { .filter = POD_FILTER_NEW };
  gint64 id = pod_store_add_feed (store, "https://example.org/feed.xml", first);
  g_autoptr (PodFeed) feed = pod_store_feed (store, id);
  g_autoptr (GPtrArray) episodes = NULL;
  g_autoptr (GPtrArray) in = NULL;

  g_assert_cmpint (id, >, 0);
  g_assert_cmpstr (feed->title, ==, "Store Test");
  g_assert_cmpstr (feed->author, ==, "Someone");
  /* the same address again: the same podcast */
  g_assert_cmpint (pod_store_add_feed (store, "https://example.org/feed.xml", first), ==, id);
  all.feed_id = id;
  episodes = pod_store_episodes (store, &all);
  g_assert_cmpuint (episodes->len, ==, 3);
  /* newest first by default */
  g_assert_cmpstr (((PodEpisode *) episodes->pdata[0])->title, ==, "Episode 3");
  g_assert_cmpint (((PodEpisode *) episodes->pdata[0])->duration_ms, ==, 30 * 60000);
  /* only the newest in the inbox on a subscription */
  in = pod_store_episodes (store, &inbox);
  g_assert_cmpuint (in->len, ==, 1);
  g_assert_cmpstr (((PodEpisode *) in->pdata[0])->title, ==, "Episode 3");
  g_assert_cmpint (by_title (episodes, "Episode 1")->state, ==, POD_STATE_UNPLAYED);
  /* a refresh with one more: it alone is new, the inbox has it */
  pod_store_merge_feed (store, id, second, FALSE, new_ids);
  g_assert_cmpuint (new_ids->len, ==, 1);
  g_clear_pointer (&in, g_ptr_array_unref);
  in = pod_store_episodes (store, &inbox);
  g_assert_cmpuint (in->len, ==, 2);
  g_assert_cmpstr (((PodEpisode *) in->pdata[0])->title, ==, "Episode 4");
  /* the same again: nothing new */
  g_array_set_size (new_ids, 0);
  pod_store_merge_feed (store, id, second, FALSE, new_ids);
  g_assert_cmpuint (new_ids->len, ==, 0);
  g_assert_cmpuint (pod_store_count (store, &all), ==, 4);
  /* the inbox emptied: unplayed */
  pod_store_clear_inbox (store, 0);
  g_assert_cmpuint (pod_store_count (store, &inbox), ==, 0);
}

static void
test_merge_matching (void)
{
  g_autoptr (PodStore) store = fresh_store ();
  g_autofree char *a = item (1, DATES[1], FALSE);
  g_autoptr (PodParsed) first = parse (a);
  g_autoptr (GArray) new_ids = g_array_new (FALSE, FALSE, sizeof (gint64));
  gint64 id = pod_store_add_feed (store, "https://example.org/feed.xml", first);
  PodQuery all = { .feed_id = id };

  /* no guid: the enclosure's address finds it, and a new title is taken */
  {
    g_autofree char *renamed = g_strdup_printf ("<item><title>Renamed</title><pubDate>%s</pubDate>"
                                                "<enclosure url=\"https://example.org/1.mp3\" type=\"audio/mpeg\"/>"
                                                "</item>", DATES[1]);
    g_autoptr (PodParsed) again = parse (renamed);
    g_autoptr (GPtrArray) episodes = NULL;

    pod_store_merge_feed (store, id, again, FALSE, new_ids);
    g_assert_cmpuint (new_ids->len, ==, 0);
    episodes = pod_store_episodes (store, &all);
    g_assert_cmpuint (episodes->len, ==, 1);
    g_assert_cmpstr (((PodEpisode *) episodes->pdata[0])->title, ==, "Renamed");
    /* a duration the feed no longer gives is kept */
    g_assert_cmpint (((PodEpisode *) episodes->pdata[0])->duration_ms, ==, 10 * 60000);
  }
  /* a new address (a CDN's) but the same title and date: the same episode */
  {
    g_autofree char *moved = g_strdup_printf ("<item><title>Renamed</title><pubDate>%s</pubDate>"
                                              "<enclosure url=\"https://cdn.example.org/1.mp3\" type=\"audio/mpeg\"/>"
                                              "</item>", DATES[1]);
    g_autoptr (PodParsed) again = parse (moved);
    g_autoptr (GPtrArray) episodes = NULL;

    pod_store_merge_feed (store, id, again, FALSE, new_ids);
    g_assert_cmpuint (new_ids->len, ==, 0);
    episodes = pod_store_episodes (store, &all);
    g_assert_cmpuint (episodes->len, ==, 1);
    g_assert_cmpstr (((PodEpisode *) episodes->pdata[0])->url, ==, "https://cdn.example.org/1.mp3");
  }
  /* a post without an enclosure is no episode */
  {
    g_autoptr (PodParsed) post = parse ("<item><title>Just a post</title><guid>p</guid></item>");

    pod_store_merge_feed (store, id, post, FALSE, new_ids);
    g_assert_cmpuint (new_ids->len, ==, 0);
  }
}

static void
test_states (void)
{
  g_autoptr (PodStore) store = fresh_store ();
  g_autoptr (PodParsed) parsed = feed_of (1, 3);
  gint64 id = pod_store_add_feed (store, "https://example.org/feed.xml", parsed);
  PodQuery all = { .feed_id = id, .sort = POD_SORT_DATE_OLD };
  g_autoptr (GPtrArray) episodes = pod_store_episodes (store, &all);
  PodEpisode *one = episodes->pdata[0], *two = episodes->pdata[1], *three = episodes->pdata[2];
  PodQuery paused = { .filter = POD_FILTER_PAUSED };
  PodQuery played = { .filter = POD_FILTER_PLAYED };
  PodQuery unplayed = { .filter = POD_FILTER_UNPLAYED };
  PodQuery history = { .history = TRUE };
  PodQuery favorites = { .filter = POD_FILTER_FAVORITE };
  g_autoptr (GPtrArray) h = NULL;

  g_assert_cmpstr (one->title, ==, "Episode 1");
  g_assert_cmpstr (three->title, ==, "Episode 3");
  /* a position: in progress, out of the inbox */
  pod_store_set_position (store, three, 65000, TRUE);
  g_assert_cmpint (three->position_ms, ==, 65000);
  g_assert_cmpint (three->state, ==, POD_STATE_UNPLAYED);
  g_assert_true (pod_episode_in_progress (three));
  g_assert_cmpuint (pod_store_count (store, &paused), ==, 1);
  /* played to the end */
  pod_store_set_completed (store, two);
  g_assert_cmpint (two->state, ==, POD_STATE_PLAYED);
  g_assert_cmpint (two->position_ms, ==, 0);
  g_assert_cmpint (two->completed, >, 0);
  g_assert_cmpuint (pod_store_count (store, &played), ==, 1);
  g_assert_cmpuint (pod_store_count (store, &unplayed), ==, 2);
  /* played lately, the latest first */
  h = pod_store_episodes (store, &history);
  g_assert_cmpuint (h->len, ==, 2);
  /* favorites */
  pod_store_set_favorite (store, one, TRUE);
  g_assert_true (one->favorite);
  g_assert_cmpuint (pod_store_count (store, &favorites), ==, 1);
  /* many at once */
  pod_store_set_states (store, episodes, POD_STATE_PLAYED);
  g_assert_cmpuint (pod_store_count (store, &played), ==, 3);
  pod_store_set_state (store, one, POD_STATE_UNPLAYED);
  g_assert_cmpuint (pod_store_count (store, &unplayed), ==, 1);
  pod_store_mark_all_played (store, id);
  g_assert_cmpuint (pod_store_count (store, &unplayed), ==, 0);
  pod_store_clear_history (store);
  g_clear_pointer (&h, g_ptr_array_unref);
  h = pod_store_episodes (store, &history);
  g_assert_cmpuint (h->len, ==, 0);
  /* a search */
  {
    PodQuery search = { .search = "episode 2" };

    g_assert_cmpuint (pod_store_count (store, &search), ==, 1);
  }
}

static void
check_queue (PodStore *store, const char *expected)
{
  g_autoptr (GPtrArray) q = pod_store_queue (store);
  g_autoptr (GString) got = g_string_new (NULL);

  for (guint i = 0; i < q->len; i++)
    {
      PodEpisode *e = q->pdata[i];

      g_string_append_printf (got, "%s%c", i ? " " : "", e->title[strlen (e->title) - 1]);
      g_assert_true (e->in_queue);
    }
  g_assert_cmpstr (got->str, ==, expected);
}

static void
test_queue (void)
{
  g_autoptr (PodStore) store = fresh_store ();
  g_autoptr (PodParsed) parsed = feed_of (1, 5);
  gint64 id = pod_store_add_feed (store, "https://example.org/feed.xml", parsed);
  PodQuery all = { .feed_id = id, .sort = POD_SORT_DATE_OLD };
  g_autoptr (GPtrArray) e = pod_store_episodes (store, &all);
  g_autoptr (GPtrArray) some = g_ptr_array_new ();
  g_autoptr (PodEpisode) next = NULL;

  g_ptr_array_add (some, e->pdata[0]);
  g_ptr_array_add (some, e->pdata[1]);
  pod_store_queue_add (store, some, POD_ENQUEUE_BACK, 0);
  check_queue (store, "1 2");
  g_ptr_array_set_size (some, 0);
  g_ptr_array_add (some, e->pdata[2]);
  pod_store_queue_add (store, some, POD_ENQUEUE_FRONT, 0);
  check_queue (store, "3 1 2");
  /* after the one playing (1) */
  g_ptr_array_set_size (some, 0);
  g_ptr_array_add (some, e->pdata[3]);
  pod_store_queue_add (store, some, POD_ENQUEUE_AFTER_CURRENT, ((PodEpisode *) e->pdata[0])->id);
  check_queue (store, "3 1 4 2");
  /* those queued already stay where they are */
  g_ptr_array_add (some, e->pdata[2]);
  pod_store_queue_add (store, some, POD_ENQUEUE_BACK, 0);
  check_queue (store, "3 1 4 2");
  pod_store_queue_move (store, e->pdata[1], 0);
  check_queue (store, "2 3 1 4");
  next = pod_store_queue_next (store, e->pdata[2]);
  g_assert_cmpstr (next->title, ==, "Episode 1");
  g_clear_object (&next);
  next = pod_store_queue_next (store, e->pdata[3]);
  g_assert_null (next);
  next = pod_store_queue_next (store, NULL);
  g_assert_cmpstr (next->title, ==, "Episode 2");
  g_ptr_array_set_size (some, 0);
  g_ptr_array_add (some, e->pdata[2]);
  pod_store_queue_remove (store, some);
  check_queue (store, "2 1 4");
  g_assert_false (((PodEpisode *) e->pdata[2])->in_queue);
  pod_store_queue_sort (store, POD_SORT_DATE_NEW);
  check_queue (store, "4 2 1");
  pod_store_queue_sort (store, POD_SORT_DURATION_SHORT);
  check_queue (store, "1 2 4");
  /* kept sorted: a new one goes where the sort puts it */
  g_settings_set_int (pod_settings (), "queue-keep-sorted", POD_SORT_DATE_NEW);
  g_ptr_array_set_size (some, 0);
  g_ptr_array_add (some, e->pdata[4]);
  g_ptr_array_add (some, e->pdata[2]);
  pod_store_queue_add (store, some, POD_ENQUEUE_BACK, 0);
  check_queue (store, "5 4 3 2 1");
  g_settings_reset (pod_settings (), "queue-keep-sorted");
  /* the queue filter */
  {
    PodQuery queued = { .filter = POD_FILTER_QUEUED };

    g_assert_cmpuint (pod_store_count (store, &queued), ==, 5);
  }
  pod_store_queue_clear (store);
  check_queue (store, "");
  /* a podcast removed takes its episodes out of the queue */
  pod_store_queue_add (store, e, POD_ENQUEUE_BACK, 0);
  pod_store_remove_feed (store, id);
  check_queue (store, "");
  g_assert_null (pod_store_feed (store, id));
}

static void
test_stats (void)
{
  g_autoptr (PodStore) store = fresh_store ();
  g_autoptr (PodParsed) parsed = feed_of (1, 2);
  gint64 id = pod_store_add_feed (store, "https://example.org/feed.xml", parsed);
  PodQuery all = { .feed_id = id, .sort = POD_SORT_DATE_OLD };
  g_autoptr (GPtrArray) e = pod_store_episodes (store, &all);
  g_autoptr (GArray) stats = NULL;
  g_autoptr (GArray) months = NULL;
  g_autoptr (PodFeed) feed = NULL;

  pod_store_add_played (store, e->pdata[0], 60000);
  pod_store_add_played (store, e->pdata[0], 30000);
  pod_store_add_played (store, e->pdata[1], 15000);
  pod_store_set_completed (store, e->pdata[0]);
  stats = pod_store_feed_stats (store, 0);
  g_assert_cmpuint (stats->len, ==, 1);
  g_assert_cmpint (g_array_index (stats, PodFeedStats, 0).feed_id, ==, id);
  g_assert_cmpint (g_array_index (stats, PodFeedStats, 0).played_ms, ==, 105000);
  g_assert_cmpuint (g_array_index (stats, PodFeedStats, 0).episodes_played, ==, 1);
  g_assert_cmpuint (g_array_index (stats, PodFeedStats, 0).episodes_started, ==, 2);
  months = pod_store_month_stats (store);
  g_assert_cmpuint (months->len, ==, 1);
  g_assert_cmpint (g_array_index (months, gint64, 1), ==, 105000);
  g_assert_cmpint (pod_store_stats_since (store), >, 0);
  feed = pod_store_feed (store, id);
  g_assert_cmpint (feed->played_ms, ==, 105000);
  /* the classics: the podcasts played most */
  {
    g_autoptr (GPtrArray) classics = pod_store_classics (store, 3);

    g_assert_cmpuint (classics->len, ==, 1);
  }
}

static void
test_persist (void)
{
  g_autofree char *path = g_build_filename (tmp, "persist.db", NULL);
  gint64 id, episode_id;

  {
    g_autoptr (GError) error = NULL;
    g_autoptr (PodStore) store = pod_store_new (path, &error);
    g_autoptr (PodParsed) parsed = feed_of (1, 2);
    PodQuery all = { .sort = POD_SORT_DATE_OLD };
    g_autoptr (GPtrArray) e = NULL;

    g_assert_no_error (error);
    id = pod_store_add_feed (store, "https://example.org/feed.xml", parsed);
    e = pod_store_episodes (store, &all);
    episode_id = ((PodEpisode *) e->pdata[0])->id;
    pod_store_set_position (store, e->pdata[0], 4242, TRUE);
    pod_store_queue_add (store, e, POD_ENQUEUE_BACK, 0);
    pod_store_set_meta (store, "last-refresh", "123");
    pod_store_feed_refreshed (store, id, NULL, "\"etag\"", "Thu, 04 Dec 2026 10:00:00 GMT");
  }
  {
    g_autoptr (GError) error = NULL;
    g_autoptr (PodStore) store = pod_store_new (path, &error);
    g_autoptr (PodEpisode) e = NULL;
    g_autoptr (PodFeed) feed = NULL;
    g_autoptr (GPtrArray) q = NULL;
    g_autofree char *meta = NULL;

    g_assert_no_error (error);
    e = pod_store_episode (store, episode_id);
    g_assert_nonnull (e);
    g_assert_cmpint (e->position_ms, ==, 4242);
    g_assert_cmpstr (e->description, ==, "Notes 1");
    q = pod_store_queue (store);
    g_assert_cmpuint (q->len, ==, 2);
    meta = pod_store_get_meta (store, "last-refresh");
    g_assert_cmpstr (meta, ==, "123");
    feed = pod_store_feed (store, id);
    g_assert_cmpstr (feed->etag, ==, "\"etag\"");
    g_assert_cmpstr (feed->last_modified, ==, "Thu, 04 Dec 2026 10:00:00 GMT");
    g_assert_null (feed->error);
    g_assert_cmpint (feed->n_episodes, ==, 2);
  }
  g_unlink (path);
}

static void
bump (guint *n)
{
  (*n)++;
}

static gboolean
set_flag (gpointer data)
{
  *(gboolean *) data = TRUE;
  return G_SOURCE_REMOVE;
}

static void
test_signals (void)
{
  g_autoptr (PodStore) store = fresh_store ();
  g_autoptr (PodParsed) parsed = feed_of (1, 2);
  guint feeds = 0, episodes = 0, queue = 0;
  gint64 id;
  PodQuery all = { 0 };
  g_autoptr (GPtrArray) e = NULL;
  gboolean done = FALSE;

  g_signal_connect_swapped (store, "feeds-changed", G_CALLBACK (bump), &feeds);
  g_signal_connect_swapped (store, "episodes-changed", G_CALLBACK (bump), &episodes);
  g_signal_connect_swapped (store, "queue-changed", G_CALLBACK (bump), &queue);
  id = pod_store_add_feed (store, "https://example.org/feed.xml", parsed);
  all.feed_id = id;
  e = pod_store_episodes (store, &all);
  pod_store_queue_add (store, e, POD_ENQUEUE_BACK, 0);
  pod_store_set_state (store, e->pdata[0], POD_STATE_PLAYED);
  /* coalesced: once each after the main loop turns */
  g_assert_cmpuint (feeds + episodes + queue, ==, 0);
  g_idle_add_full (G_PRIORITY_LOW, set_flag, &done, NULL);
  while (!done)
    g_main_context_iteration (NULL, TRUE);
  g_assert_cmpuint (feeds, ==, 1);
  g_assert_cmpuint (episodes, ==, 1);
  g_assert_cmpuint (queue, ==, 1);
}

typedef struct {
  gboolean done, ok;
  GArray  *new_ids;
  GError  *error;
} Merged;

static void
on_merged (GObject *source, GAsyncResult *result, gpointer data)
{
  Merged *m = data;

  m->ok = pod_store_merge_feed_finish (POD_STORE (source), result, &m->new_ids, &m->error);
  m->done = TRUE;
}

static void
wait_merged (Merged *m)
{
  while (!m->done)
    g_main_context_iteration (NULL, TRUE);
}

/* episodes merged a slice at a time: one merge of a podcast at a time, a podcast that is not there, and a new
 * podcast's episodes repeated within its feed added once (they are matched among those added, not the database's) */
static void
test_merge_async (void)
{
  g_autoptr (PodStore) store = fresh_store ();
  g_autoptr (PodParsed) first = feed_of (1, 3);
  g_autoptr (PodParsed) second = feed_of (1, 5);
  g_autoptr (PodParsed) repeated = NULL;
  gint64 id = pod_store_add_feed_row (store, "https://example.org/feed.xml");
  PodQuery all = { .feed_id = id }, inbox = { .feed_id = id, .filter = POD_FILTER_NEW };
  Merged a = { 0 }, b = { 0 }, c = { 0 }, d = { 0 };
  g_autoptr (PodFeed) feed = NULL;

  g_assert_cmpint (id, >, 0);
  g_assert_cmpint (pod_store_add_feed_row (store, "https://example.org/feed.xml"), ==, id);
  pod_store_merge_feed_async (store, id, first, TRUE, NULL, NULL, on_merged, &a);
  /* its details at once */
  feed = pod_store_feed (store, id);
  g_assert_cmpstr (feed->title, ==, "Store Test");
  g_assert_true (pod_store_feed_merging (store, id));
  pod_store_merge_feed_async (store, id, second, FALSE, NULL, NULL, on_merged, &b);
  wait_merged (&b);
  g_assert_false (b.ok);
  g_assert_error (b.error, G_IO_ERROR, G_IO_ERROR_BUSY);
  wait_merged (&a);
  g_assert_true (a.ok);
  g_assert_no_error (a.error);
  g_assert_cmpuint (a.new_ids->len, ==, 3);
  g_assert_false (pod_store_feed_merging (store, id));
  g_assert_cmpint (pod_store_count (store, &all), ==, 3);
  g_assert_cmpint (pod_store_count (store, &inbox), ==, 1);
  /* then a refresh's merge: the two new ones */
  pod_store_merge_feed_async (store, id, second, FALSE, NULL, NULL, on_merged, &c);
  wait_merged (&c);
  g_assert_true (c.ok);
  g_assert_cmpuint (c.new_ids->len, ==, 2);
  g_assert_cmpint (pod_store_count (store, &all), ==, 5);
  /* not there */
  pod_store_merge_feed_async (store, id + 100, second, FALSE, NULL, NULL, on_merged, &d);
  wait_merged (&d);
  g_assert_error (d.error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
  /* a new podcast whose feed lists an episode twice (by guid, by file, by title and date): once each */
  {
    g_autofree char *one = item (1, DATES[1], TRUE), *two = item (2, DATES[2], FALSE);
    g_autofree char *body = g_strconcat (one, one, two, two, NULL);
    Merged e = { 0 };
    gint64 other = pod_store_add_feed_row (store, "https://example.org/other.xml");
    PodQuery theirs = { .feed_id = other };

    repeated = parse (body);
    g_assert_cmpuint (repeated->items->len, ==, 4);
    pod_store_merge_feed_async (store, other, repeated, TRUE, NULL, NULL, on_merged, &e);
    wait_merged (&e);
    g_assert_true (e.ok);
    g_assert_cmpint (pod_store_count (store, &theirs), ==, 2);
    g_clear_pointer (&e.new_ids, g_array_unref);
  }
  g_clear_pointer (&a.new_ids, g_array_unref);
  g_clear_pointer (&c.new_ids, g_array_unref);
  g_clear_error (&b.error);
  g_clear_error (&d.error);
}

int
main (int argc, char **argv)
{
  int status;

  tmp = g_dir_make_tmp ("pod-store-XXXXXX", NULL);
  g_setenv ("POD_DATA_DIR", tmp, TRUE);
  g_setenv ("POD_CACHE_DIR", tmp, TRUE);
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/store/add-and-merge", test_add_and_merge);
  g_test_add_func ("/store/merge-matching", test_merge_matching);
  g_test_add_func ("/store/merge-async", test_merge_async);
  g_test_add_func ("/store/states", test_states);
  g_test_add_func ("/store/queue", test_queue);
  g_test_add_func ("/store/stats", test_stats);
  g_test_add_func ("/store/persist", test_persist);
  g_test_add_func ("/store/signals", test_signals);
  status = g_test_run ();
  g_rmdir (tmp);
  return status;
}
