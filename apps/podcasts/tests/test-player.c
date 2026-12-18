/* The player on GStreamer, into a fakesink in real time: an episode played from its download and streamed from the
 * test server, paused where it was kept, sought, sped up; played to its end and the queue's next one after it (or
 * not, without continuous playback or with the sleep timer at the end of the episode); the sleep timer; chapters
 * from the feed, from a chapters file; the intro skipped; smart mark as played; streaming held back on a network that
 * counts the data; and the time listened counted. */
#include "pod-player.h"
#include "pod-refresh.h"
#include "pod-settings.h"
#include "pod-store.h"
#include "pod-test-server.h"

#include <glib/gstdio.h>

static PodTestServer *server;
static char *tmp;
static gint64 feed_id;
static PodEpisode *ep[4];       /* Episode 1 to 3, oldest first (ep[0] unused) */

static gboolean
wait_for (gboolean (*cond) (gpointer), gpointer data, guint ms)
{
  gint64 end = g_get_monotonic_time () + ms * 1000;

  while (!cond (data) && g_get_monotonic_time () < end)
    pod_test_spin (20);
  return cond (data);
}

static gboolean
is_playing (gpointer data)
{
  PodPlayer *p = pod_player_get_default ();

  return pod_player_get_state (p) == POD_PLAYER_PLAYING;
}

static gboolean
not_playing (gpointer data)
{
  return !pod_player_is_playing (pod_player_get_default ());
}

static gboolean
position_past (gpointer data)
{
  return pod_player_get_position (pod_player_get_default ()) >= GPOINTER_TO_INT (data);
}

static gboolean
episode_is (gpointer data)
{
  PodEpisode *e = pod_player_get_episode (pod_player_get_default ());

  return e && e == data;
}

static gboolean
has_chapters (gpointer data)
{
  GPtrArray *c = pod_player_get_chapters (pod_player_get_default ());

  return c && c->len == GPOINTER_TO_UINT (data);
}

static gboolean
is_flag (gpointer data)
{
  return *(gboolean *) data;
}

/* each episode's tone in a file, as if downloaded */
static void
download_all (void)
{
  PodStore *store = pod_store_get_default ();

  for (int n = 1; n <= 3; n++)
    {
      g_autoptr (GBytes) wav = pod_test_tone_wav (3, 220 * n);
      g_autofree char *name = g_strdup_printf ("tone-%d.wav", n);
      g_autofree char *path = g_build_filename (tmp, name, NULL);

      g_assert_true (g_file_set_contents (path, g_bytes_get_data (wav, NULL), g_bytes_get_size (wav), NULL));
      pod_store_set_download (store, ep[n], POD_DOWNLOAD_DONE, path, g_bytes_get_size (wav), NULL);
    }
}

static void
reset (void)
{
  PodPlayer *p = pod_player_get_default ();
  PodStore *store = pod_store_get_default ();

  pod_player_stop (p);
  pod_player_set_sleep (p, -1);
  pod_store_queue_clear (store);
  for (int n = 1; n <= 3; n++)
    {
      pod_store_set_state (store, ep[n], POD_STATE_UNPLAYED);
      pod_store_set_position (store, ep[n], 0, FALSE);
    }
  g_settings_reset (pod_settings (), "continuous");
  /* the tones are 3 s long: all of them within smart mark as played's 30 s of their end */
  g_settings_set_uint (pod_settings (), "smart-mark-played", 0);
  pod_player_set_speed (p, 1.0);
}

static void
queue (int a, int b)
{
  g_autoptr (GPtrArray) some = g_ptr_array_new ();

  g_ptr_array_add (some, ep[a]);
  if (b)
    g_ptr_array_add (some, ep[b]);
  pod_store_queue_add (pod_store_get_default (), some, POD_ENQUEUE_BACK, 0);
}

static void
test_play_pause (void)
{
  PodPlayer *p = pod_player_get_default ();
  gint64 kept;

  reset ();
  pod_player_play_episode (p, ep[1]);
  g_assert_true (pod_player_get_episode (p) == ep[1]);
  g_assert_true (wait_for (is_playing, NULL, 5000));
  g_assert_true (wait_for (position_past, GINT_TO_POINTER (600), 5000));
  g_assert_cmpint (pod_player_get_duration (p), >=, 2900);
  g_assert_cmpint (pod_player_get_duration (p), <=, 3100);
  /* the duration the file has is kept */
  g_assert_cmpint (ep[1]->duration_ms, >=, 2900);
  pod_player_pause (p);
  g_assert_false (pod_player_is_playing (p));
  g_assert_cmpint (pod_player_get_state (p), ==, POD_PLAYER_PAUSED);
  /* its place kept */
  kept = ep[1]->position_ms;
  g_assert_cmpint (kept, >=, 600);
  g_assert_true (pod_episode_in_progress (ep[1]));
  /* again: on from there */
  pod_player_toggle (p);
  g_assert_true (wait_for (is_playing, NULL, 5000));
  g_assert_cmpint (pod_player_get_position (p), >=, kept - 100);
  pod_player_pause (p);
  /* stopped and played again: from where it was */
  pod_player_stop (p);
  g_assert_null (pod_player_get_episode (p));
  pod_player_play_episode (p, ep[1]);
  g_assert_true (wait_for (is_playing, NULL, 5000));
  g_assert_cmpint (pod_player_get_position (p), >=, kept - 100);
  pod_player_pause (p);
}

static void
on_seeked (PodPlayer *p, gint64 ms, gboolean *flag)
{
  *flag = TRUE;
}

static void
test_seek (void)
{
  PodPlayer *p = pod_player_get_default ();
  gboolean seeked = FALSE;
  gulong id;

  reset ();
  pod_player_play_episode (p, ep[2]);
  g_assert_true (wait_for (is_playing, NULL, 5000));
  id = g_signal_connect (p, "seeked", G_CALLBACK (on_seeked), &seeked);
  pod_player_seek (p, 2000);
  g_assert_true (wait_for (is_flag, &seeked, 3000));
  g_assert_cmpint (pod_player_get_position (p), >=, 1900);
  g_assert_cmpint (pod_player_get_position (p), <, 2600);
  g_signal_handler_disconnect (p, id);
  /* back by the seconds set, not before the start */
  pod_player_skip_back (p);
  g_assert_cmpint (pod_player_get_position (p), <, 500);
  pod_player_pause (p);
}

static void
test_end_and_next (void)
{
  PodPlayer *p = pod_player_get_default ();

  reset ();
  queue (1, 2);
  pod_store_set_position (pod_store_get_default (), ep[1], 2300, FALSE);
  pod_player_play_episode (p, ep[1]);
  /* to the end: played, out of the queue, the next one playing */
  g_assert_true (wait_for (episode_is, ep[2], 6000));
  g_assert_cmpint (ep[1]->state, ==, POD_STATE_PLAYED);
  g_assert_false (ep[1]->in_queue);
  g_assert_cmpint (ep[1]->position_ms, ==, 0);
  g_assert_true (wait_for (is_playing, NULL, 5000));
  pod_player_pause (p);
  /* without continuous playback: the next one waits, paused */
  reset ();
  g_settings_set_boolean (pod_settings (), "continuous", FALSE);
  queue (2, 3);
  pod_store_set_position (pod_store_get_default (), ep[2], 2300, FALSE);
  pod_player_play_episode (p, ep[2]);
  g_assert_true (wait_for (episode_is, ep[3], 6000));
  pod_test_spin (300);
  g_assert_false (pod_player_is_playing (p));
  g_assert_cmpint (ep[2]->state, ==, POD_STATE_PLAYED);
  /* the skip button: played, the next */
  reset ();
  queue (1, 3);
  pod_player_play_episode (p, ep[1]);
  g_assert_true (wait_for (is_playing, NULL, 5000));
  pod_player_next (p, TRUE);
  g_assert_true (pod_player_get_episode (p) == ep[3]);
  g_assert_cmpint (ep[1]->state, ==, POD_STATE_PLAYED);
  g_assert_false (ep[1]->in_queue);
  g_assert_true (wait_for (is_playing, NULL, 5000));
  pod_player_pause (p);
}

static void
test_sleep (void)
{
  PodPlayer *p = pod_player_get_default ();

  /* at the end of the episode: the next one is not played */
  reset ();
  queue (3, 1);
  pod_player_set_sleep (p, 0);
  g_assert_true (pod_player_sleep_active (p));
  pod_store_set_position (pod_store_get_default (), ep[3], 2300, FALSE);
  pod_player_play_episode (p, ep[3]);
  g_assert_true (wait_for (is_playing, NULL, 5000));
  g_assert_true (wait_for (not_playing, NULL, 6000));
  g_assert_cmpint (ep[3]->state, ==, POD_STATE_PLAYED);
  g_assert_false (pod_player_sleep_active (p));
  g_assert_true (pod_player_get_episode (p) == ep[1]);
  /* after a "minute" (half a second here): paused, its sound faded */
  reset ();
  pod_player_play_episode (p, ep[2]);
  g_assert_true (wait_for (is_playing, NULL, 5000));
  pod_player_set_sleep (p, 1);
  g_assert_cmpint (pod_player_sleep_left (p), >, 0);
  pod_player_sleep_extend (p, 1);
  g_assert_cmpint (pod_player_sleep_left (p), >, 500);
  g_assert_true (wait_for (not_playing, NULL, 3000));
  g_assert_false (pod_player_sleep_active (p));
  g_assert_true (pod_player_get_episode (p) == ep[2]);
}

static void
test_speed (void)
{
  PodPlayer *p = pod_player_get_default ();
  gint64 start, began;

  reset ();
  pod_player_play_episode (p, ep[1]);
  g_assert_true (wait_for (is_playing, NULL, 5000));
  pod_player_set_speed (p, 2.0);
  g_assert_cmpfloat (pod_player_get_speed (p), ==, 2.0);
  pod_test_spin (200);
  start = pod_player_get_position (p);
  began = g_get_monotonic_time ();
  pod_test_spin (800);
  /* twice as far as the time that passed, give or take */
  {
    gint64 moved = pod_player_get_position (p) - start;
    gint64 passed = (g_get_monotonic_time () - began) / 1000;

    g_assert_cmpint (moved, >, passed * 3 / 2);
  }
  pod_player_pause (p);
  pod_player_set_speed (p, 1.0);
}

static void
test_chapters (void)
{
  PodPlayer *p = pod_player_get_default ();

  reset ();
  /* the feed's (psc:chapters) */
  pod_player_load_episode (p, ep[2]);
  g_assert_true (wait_for (has_chapters, GUINT_TO_POINTER (2), 3000));
  g_assert_cmpstr (((PodChapter *) pod_player_get_chapters (p)->pdata[1])->title, ==, "Second half");
  g_assert_cmpint (((PodChapter *) pod_player_get_chapters (p)->pdata[1])->start_ms, ==, 1500);
  pod_player_play (p);
  g_assert_true (wait_for (is_playing, NULL, 5000));
  pod_player_seek_chapter (p, 1);
  pod_test_spin (400);
  g_assert_cmpint (pod_player_get_chapter (p), ==, 1);
  g_assert_cmpint (pod_player_get_position (p), >=, 1400);
  pod_player_pause (p);
  /* a chapters file (podcast:chapters): fetched and kept */
  pod_player_stop (p);
  pod_player_load_episode (p, ep[1]);
  g_assert_true (wait_for (has_chapters, GUINT_TO_POINTER (3), 5000));
  g_assert_cmpstr (((PodChapter *) pod_player_get_chapters (p)->pdata[2])->title, ==, "End");
  g_assert_cmpint (((PodChapter *) pod_player_get_chapters (p)->pdata[2])->start_ms, ==, 2500);
  g_assert_nonnull (ep[1]->chapters);
  /* JSON both ways */
  {
    g_autofree char *json = pod_chapters_to_json (pod_player_get_chapters (p));
    g_autoptr (GPtrArray) again = pod_chapters_from_json (json);

    g_assert_cmpuint (again->len, ==, 3);
    g_assert_cmpstr (((PodChapter *) again->pdata[1])->title, ==, "Middle");
  }
}

static void
on_blocked (PodPlayer *p, PodEpisode *e, gboolean *flag)
{
  *flag = TRUE;
}

static void
test_stream (void)
{
  PodPlayer *p = pod_player_get_default ();
  PodStore *store = pod_store_get_default ();
  g_autofree char *file = g_strdup (ep[3]->file);
  gboolean blocked = FALSE;
  gulong id;

  reset ();
  pod_store_set_download (store, ep[3], POD_DOWNLOAD_NONE, NULL, 0, NULL);
  /* on a network that counts the data, with streaming over it off: held back, said */
  g_setenv ("POD_METERED", "1", TRUE);
  id = g_signal_connect (p, "blocked", G_CALLBACK (on_blocked), &blocked);
  pod_player_play_episode (p, ep[3]);
  g_assert_true (blocked);
  g_assert_false (pod_player_is_playing (p));
  g_signal_handler_disconnect (p, id);
  g_unsetenv ("POD_METERED");
  /* streamed from the server */
  pod_player_play_episode (p, ep[3]);
  g_assert_true (wait_for (is_playing, NULL, 8000));
  g_assert_true (wait_for (position_past, GINT_TO_POINTER (500), 5000));
  g_assert_cmpuint (pod_test_server_hits (server, "/audio/3.wav"), >=, 1);
  pod_player_pause (p);
  pod_player_stop (p);
  pod_store_set_download (store, ep[3], POD_DOWNLOAD_DONE, file, 48044, NULL);
}

static void
test_intro_and_smart (void)
{
  PodPlayer *p = pod_player_get_default ();
  PodStore *store = pod_store_get_default ();
  g_autoptr (PodFeed) feed = pod_store_feed (store, feed_id);

  reset ();
  feed->skip_intro = 1;
  pod_store_save_feed_settings (store, feed);
  pod_player_play_episode (p, ep[1]);
  g_assert_true (wait_for (is_playing, NULL, 5000));
  g_assert_cmpint (pod_player_get_position (p), >=, 950);
  pod_player_pause (p);
  feed->skip_intro = 0;
  pod_store_save_feed_settings (store, feed);
  /* stopped a second before the end, with smart mark as played at 1 s: played */
  g_settings_set_uint (pod_settings (), "smart-mark-played", 1);
  pod_player_seek (p, 2300);
  pod_test_spin (200);
  pod_player_stop (p);
  g_assert_cmpint (ep[1]->state, ==, POD_STATE_PLAYED);
  /* without it: in progress */
  reset ();
  g_settings_set_uint (pod_settings (), "smart-mark-played", 0);
  pod_player_play_episode (p, ep[2]);
  g_assert_true (wait_for (is_playing, NULL, 5000));
  pod_player_seek (p, 2300);
  pod_test_spin (200);
  pod_player_stop (p);
  g_assert_cmpint (ep[2]->state, !=, POD_STATE_PLAYED);
  g_assert_cmpint (ep[2]->position_ms, >=, 2200);
}

static void
test_listened (void)
{
  g_autoptr (GArray) stats = pod_store_feed_stats (pod_store_get_default (), 0);

  g_assert_cmpuint (stats->len, ==, 1);
  /* the tests above played several seconds */
  g_assert_cmpint (g_array_index (stats, PodFeedStats, 0).played_ms, >, 2000);
}

static void
on_subscribed (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autofree char *final = NULL;
  g_autoptr (PodParsed) parsed = pod_preview_finish (result, &final, NULL, NULL);

  g_assert_nonnull (parsed);
  feed_id = pod_subscribe (final, parsed);
  *(gboolean *) data = TRUE;
}

int
main (int argc, char **argv)
{
  int status;
  gboolean done = FALSE;
  g_autofree char *url = NULL;

  tmp = g_dir_make_tmp ("pod-player-XXXXXX", NULL);
  g_setenv ("POD_DATA_DIR", tmp, TRUE);
  g_setenv ("POD_CACHE_DIR", tmp, TRUE);
  g_setenv ("POD_AUDIO_SINK", "fakesink", TRUE);
  g_setenv ("POD_NO_INHIBIT", "1", TRUE);
  g_setenv ("POD_TEST_MINUTE_MS", "500", TRUE);
  g_unsetenv ("POD_METERED");
  g_test_init (&argc, &argv, NULL);
  pod_store_set_default (pod_store_new (":memory:", NULL));
  server = pod_test_server_new ();
  url = pod_test_server_url (server, "/feed.xml");
  pod_preview (url, NULL, on_subscribed, &done);
  g_assert_true (pod_test_wait (&done, 10));
  {
    PodQuery all = { .feed_id = feed_id, .sort = POD_SORT_DATE_OLD };
    g_autoptr (GPtrArray) episodes = pod_store_episodes (pod_store_get_default (), &all);

    g_assert_cmpuint (episodes->len, ==, 3);
    for (int n = 1; n <= 3; n++)
      ep[n] = g_object_ref (episodes->pdata[n - 1]);
  }
  download_all ();
  g_test_add_func ("/player/play-pause", test_play_pause);
  g_test_add_func ("/player/seek", test_seek);
  g_test_add_func ("/player/end-and-next", test_end_and_next);
  g_test_add_func ("/player/sleep", test_sleep);
  g_test_add_func ("/player/speed", test_speed);
  g_test_add_func ("/player/chapters", test_chapters);
  g_test_add_func ("/player/stream", test_stream);
  g_test_add_func ("/player/intro-and-smart", test_intro_and_smart);
  g_test_add_func ("/player/listened", test_listened);
  status = g_test_run ();
  pod_player_stop (pod_player_get_default ());
  for (int n = 1; n <= 3; n++)
    g_object_unref (ep[n]);
  pod_test_server_free (server);
  pod_test_remove_tree (tmp);
  return status;
}
