/* The network against the test server: redirects (and whether a feed moved for good), conditional requests, errors,
 * the size limit, the ways real feeds failed (a redirect chain, gone, a server's trouble, a redirect to nowhere, a
 * firewall's User-Agent rules, gzip and deflate, a charset, a dropped connection, no answer), progress, pictures cached; downloads whole, resumed after a broken connection, restarted when the file
 * changed, refused when a web page comes instead, cancelled, held back on a network that counts the data, and
 * deleted. Downloads broken off going on by themselves from their part (after a wait, or at once when the network
 * comes back), waiting for Wi-Fi rather than going on over mobile data, failing after too many breaks; and the phone
 * kept awake (a logind of the test's own, on a bus of its own) while one runs, and only then. */
#include "pod-download.h"
#include "pod-feed.h"
#include "pod-net.h"
#include "pod-settings.h"
#include "pod-store.h"
#include "pod-test-server.h"

#include <fcntl.h>
#include <gio/gunixfdlist.h>
#include <glib-unix.h>
#include <glib/gstdio.h>
#include <poll.h>
#include <string.h>
#include <unistd.h>

static PodTestServer *server;
static char *tmp;

typedef struct {
  gboolean   done;
  PodFetch  *fetch;
  GError    *error;
  char      *path;
} Got;

static void
on_fetch (GObject *source, GAsyncResult *result, gpointer data)
{
  Got *got = data;

  got->fetch = pod_net_fetch_finish (result, &got->error);
  got->done = TRUE;
}

static Got
fetch (const char *path, const char *etag, const char *last_modified, gsize max)
{
  g_autofree char *url = pod_test_server_url (server, path);
  Got got = { 0 };

  pod_net_fetch (url, etag, last_modified, max, NULL, on_fetch, &got);
  g_assert_true (pod_test_wait (&got.done, 10));
  return got;
}

static void
got_clear (Got *got)
{
  g_clear_pointer (&got->fetch, pod_fetch_free);
  g_clear_error (&got->error);
  g_clear_pointer (&got->path, g_free);
  got->done = FALSE;
}

static void
test_fetch (void)
{
  Got got = fetch ("/feed.xml", NULL, NULL, 0);
  g_autofree char *final = pod_test_server_url (server, "/feed.xml");
  g_autofree char *etag = NULL;

  g_assert_no_error (got.error);
  g_assert_cmpuint (got.fetch->status, ==, 200);
  g_assert_cmpstr (got.fetch->url, ==, final);
  g_assert_false (got.fetch->moved);
  g_assert_cmpstr (got.fetch->etag, ==, "\"feed-v1\"");
  g_assert_nonnull (got.fetch->last_modified);
  g_assert_nonnull (strstr (g_bytes_get_data (got.fetch->body, NULL), "Tone Talk"));
  etag = g_strdup (got.fetch->etag);
  got_clear (&got);
  /* asked again with its validator: not modified, no body */
  got = fetch ("/feed.xml", etag, NULL, 0);
  g_assert_no_error (got.error);
  g_assert_cmpuint (got.fetch->status, ==, 304);
  g_assert_null (got.fetch->body);
  got_clear (&got);
  /* a new version: the whole of it */
  pod_test_server_set_version (server, 2);
  got = fetch ("/feed.xml", etag, NULL, 0);
  g_assert_cmpuint (got.fetch->status, ==, 200);
  g_assert_cmpstr (got.fetch->etag, ==, "\"feed-v2\"");
  got_clear (&got);
  pod_test_server_set_version (server, 1);
}

static void
test_redirects (void)
{
  g_autofree char *final = pod_test_server_url (server, "/feed.xml");
  Got got;

  /* every hop permanent: moved */
  got = fetch ("/permanent2", NULL, NULL, 0);
  g_assert_no_error (got.error);
  g_assert_cmpstr (got.fetch->url, ==, final);
  g_assert_true (got.fetch->moved);
  got_clear (&got);
  got = fetch ("/permanent", NULL, NULL, 0);
  g_assert_true (got.fetch->moved);
  got_clear (&got);
  /* a temporary one on the way: not moved */
  got = fetch ("/temporary", NULL, NULL, 0);
  g_assert_cmpstr (got.fetch->url, ==, final);
  g_assert_false (got.fetch->moved);
  got_clear (&got);
  got = fetch ("/mixed", NULL, NULL, 0);
  g_assert_cmpstr (got.fetch->url, ==, final);
  g_assert_false (got.fetch->moved);
  got_clear (&got);
  /* round and round: an error, not a hang */
  got = fetch ("/loop", NULL, NULL, 0);
  g_assert_error (got.error, G_IO_ERROR, G_IO_ERROR_TOO_MANY_LINKS);
  g_assert_cmpuint (pod_test_server_hits (server, "/loop"), ==, 11);
  got_clear (&got);
}

static void
test_errors (void)
{
  Got got = fetch ("/notfound", NULL, NULL, 0);

  g_assert_error (got.error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
  got_clear (&got);
  got = fetch ("/big", NULL, NULL, 1024 * 1024);
  g_assert_error (got.error, G_IO_ERROR, G_IO_ERROR_MESSAGE_TOO_LARGE);
  got_clear (&got);
  /* nobody listening */
  {
    Got none = { 0 };

    pod_net_fetch ("http://127.0.0.1:9/feed.xml", NULL, NULL, 0, NULL, on_fetch, &none);
    g_assert_true (pod_test_wait (&none.done, 10));
    g_assert_nonnull (none.error);
    got_clear (&none);
  }
}

/* the ways real feeds failed to subscribe (a survey of ~500 podcasts from the directories, 2026-12-18) */
static void
test_failures (void)
{
  g_autofree char *final = pod_test_server_url (server, "/feed.xml");
  Got got = fetch ("/chain", NULL, NULL, 0);
  gint64 start;

  /* a chain of permanent redirects: followed to its end, moved there */
  g_assert_no_error (got.error);
  g_assert_cmpstr (got.fetch->url, ==, final);
  g_assert_true (got.fetch->moved);
  got_clear (&got);
  /* gone (410) is not found; a server's trouble keeps its status */
  got = fetch ("/gone.xml", NULL, NULL, 0);
  g_assert_error (got.error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
  g_assert_cmpuint (pod_net_error_status (got.error), ==, 410);
  got_clear (&got);
  got = fetch ("/unavailable.xml", NULL, NULL, 0);
  g_assert_error (got.error, G_IO_ERROR, G_IO_ERROR_FAILED);
  g_assert_cmpuint (pod_net_error_status (got.error), ==, 503);
  got_clear (&got);
  /* a redirect to nowhere (asked over https too, which this server does not speak: the http error stays) */
  got = fetch ("/nowhere", NULL, NULL, 0);
  g_assert_error (got.error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
  g_assert_cmpuint (pod_net_error_status (got.error), ==, 0);
  got_clear (&got);
  /* a firewall that refuses a request without a User-Agent and drops one with a web address in it: the app's
   * passes */
  g_assert_null (strstr (pod_net_user_agent (), "http"));
  g_assert_true (g_str_has_prefix (pod_net_user_agent (), "VibeOS-Podcasts/"));
  got = fetch ("/ua.xml", NULL, NULL, 0);
  g_assert_no_error (got.error);
  g_assert_nonnull (strstr (g_bytes_get_data (got.fetch->body, NULL), "Tone Talk"));
  got_clear (&got);
  /* compressed: unpacked */
  got = fetch ("/gzip.xml", NULL, NULL, 0);
  g_assert_no_error (got.error);
  g_assert_nonnull (strstr (g_bytes_get_data (got.fetch->body, NULL), "Packed Tones"));
  got_clear (&got);
  got = fetch ("/deflate.xml", NULL, NULL, 0);
  g_assert_no_error (got.error);
  g_assert_nonnull (strstr (g_bytes_get_data (got.fetch->body, NULL), "Packed Tones"));
  got_clear (&got);
  /* the charset of the Content-Type, for the parser */
  got = fetch ("/cp1251.xml", NULL, NULL, 0);
  g_assert_no_error (got.error);
  g_assert_cmpstr (got.fetch->charset, ==, "windows-1251");
  got_clear (&got);
  /* a connection closed before the answer: asked again, once, on a new one */
  got = fetch ("/break-once.xml", NULL, NULL, 0);
  g_assert_no_error (got.error);
  g_assert_cmpuint (pod_test_server_hits (server, "/break-once.xml"), ==, 2);
  got_clear (&got);
  /* no answer: an error once the timeout passes (POD_NET_TIMEOUT, 2 s here), not a wait for ever */
  start = g_get_monotonic_time ();
  got = fetch ("/slow.xml", NULL, NULL, 0);
  g_assert_error (got.error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT);
  g_assert_cmpint (g_get_monotonic_time () - start, <, 9 * G_USEC_PER_SEC);
  got_clear (&got);
}

/* the body's progress as it comes, the whole of it at the end */
static void
on_progress (gsize received, goffset total, gpointer data)
{
  GArray *seen = data;
  gint64 pair[2] = { (gint64) received, total };

  g_array_append_vals (seen, pair, 2);
}

static void
test_progress (void)
{
  g_autofree char *url = pod_test_server_url (server, "/huge.xml");
  g_autoptr (GArray) seen = g_array_new (FALSE, FALSE, sizeof (gint64));
  Got got = { 0 };
  gsize size;

  pod_net_fetch_full (url, NULL, NULL, 0, on_progress, seen, NULL, on_fetch, &got);
  g_assert_true (pod_test_wait (&got.done, 30));
  g_assert_no_error (got.error);
  size = g_bytes_get_size (got.fetch->body);
  g_assert_cmpuint (seen->len, >=, 4);
  /* at the headers: nothing yet, of the whole length */
  g_assert_cmpint (g_array_index (seen, gint64, 0), ==, 0);
  g_assert_cmpint (g_array_index (seen, gint64, 1), ==, (gint64) size);
  /* at the end: all of it */
  g_assert_cmpint (g_array_index (seen, gint64, seen->len - 2), ==, (gint64) size);
  got_clear (&got);
}

static void
on_image (GObject *source, GAsyncResult *result, gpointer data)
{
  Got *got = data;

  got->path = pod_net_cache_image_finish (result, &got->error);
  got->done = TRUE;
}

static void
test_images (void)
{
  g_autofree char *url = pod_test_server_url (server, "/cover.png");
  Got got = { 0 };
  g_autofree char *expected = pod_net_image_path (url);

  pod_net_cache_image (url, NULL, on_image, &got);
  g_assert_true (pod_test_wait (&got.done, 10));
  g_assert_no_error (got.error);
  g_assert_cmpstr (got.path, ==, expected);
  g_assert_true (g_file_test (got.path, G_FILE_TEST_EXISTS));
  g_assert_cmpuint (pod_test_server_hits (server, "/cover.png"), ==, 1);
  got_clear (&got);
  /* from the cache the second time */
  pod_net_cache_image (url, NULL, on_image, &got);
  g_assert_true (pod_test_wait (&got.done, 10));
  g_assert_cmpstr (got.path, ==, expected);
  g_assert_cmpuint (pod_test_server_hits (server, "/cover.png"), ==, 1);
  got_clear (&got);
}

/* ---- downloads ---------------------------------------------------------------------------------------------------- */

static PodEpisode *
episode_for (const char *dir, int n)
{
  PodStore *store = pod_store_get_default ();
  g_autofree char *xml = NULL;
  g_autofree char *url = g_strdup_printf ("https://example.org/%s-%d.xml", dir, n);
  g_autoptr (PodParsed) parsed = NULL;
  g_autoptr (GError) error = NULL;
  g_autofree char *audio = g_strdup_printf ("/%s/%d.wav", dir, n);
  g_autofree char *enclosure = pod_test_server_url (server, audio);
  PodQuery query = { 0 };
  g_autoptr (GPtrArray) episodes = NULL;

  xml = g_strdup_printf ("<rss version=\"2.0\"><channel><title>Downloads %s %d</title><item><title>Tone %d</title>"
                         "<guid>%s-%d</guid><enclosure url=\"%s\" type=\"audio/x-wav\"/></item></channel></rss>",
                         dir, n, n, dir, n, enclosure);
  parsed = pod_feed_parse (xml, -1, url, &error);
  g_assert_no_error (error);
  query.feed_id = pod_store_add_feed (store, url, parsed);
  episodes = pod_store_episodes (store, &query);
  g_assert_cmpuint (episodes->len, ==, 1);
  return g_object_ref (episodes->pdata[0]);
}

typedef struct {
  gboolean finished, ok, blocked;
} Outcome;

static void
on_finished (PodDownloader *d, PodEpisode *e, gboolean ok, Outcome *o)
{
  o->finished = TRUE;
  o->ok = ok;
}

static void
on_blocked (PodDownloader *d, PodEpisode *e, Outcome *o)
{
  o->blocked = TRUE;
}

static Outcome
download (PodEpisode *episode)
{
  PodDownloader *d = pod_downloader_get_default ();
  Outcome o = { 0 };
  gulong a = g_signal_connect (d, "finished", G_CALLBACK (on_finished), &o);
  gulong b = g_signal_connect (d, "blocked", G_CALLBACK (on_blocked), &o);

  pod_downloader_add (d, episode, FALSE);
  if (!o.blocked)
    g_assert_true (pod_test_wait (&o.finished, 15));
  g_signal_handler_disconnect (d, a);
  g_signal_handler_disconnect (d, b);
  return o;
}

static void
assert_tone (const char *path, int n)
{
  g_autoptr (GBytes) want = pod_test_tone_wav (3, 220 * n);
  g_autofree char *data = NULL;
  gsize size;

  g_assert_true (g_file_get_contents (path, &data, &size, NULL));
  g_assert_cmpuint (size, ==, g_bytes_get_size (want));
  g_assert_true (memcmp (data, g_bytes_get_data (want, NULL), size) == 0);
}

static void
test_download (void)
{
  g_autoptr (PodEpisode) e = episode_for ("audio", 1);
  Outcome o = download (e);
  g_autofree char *dir = pod_download_dir ();

  g_assert_true (o.ok);
  g_assert_cmpint (e->download, ==, POD_DOWNLOAD_DONE);
  g_assert_true (pod_episode_is_downloaded (e));
  g_assert_true (g_str_has_prefix (e->file, dir));
  g_assert_true (g_str_has_suffix (e->file, "/Downloads audio 1/Tone 1.wav"));
  assert_tone (e->file, 1);
  g_assert_cmpint (e->downloaded, ==, 44 + 3 * 16000);
  /* enqueue-downloaded: in the queue */
  g_assert_true (e->in_queue);
  /* deleted: the file gone, out of the queue (delete-removes-from-queue) */
  {
    g_autofree char *file = g_strdup (e->file);

    pod_downloader_delete (pod_downloader_get_default (), e);
    g_assert_false (g_file_test (file, G_FILE_TEST_EXISTS));
    g_assert_cmpint (e->download, ==, POD_DOWNLOAD_NONE);
    g_assert_false (e->in_queue);
  }
}

typedef struct {
  gboolean failed, none;
} States;

static void
on_state (PodEpisode *e, States *seen)
{
  seen->failed |= e->download == POD_DOWNLOAD_FAILED;
  seen->none |= e->download == POD_DOWNLOAD_NONE;
}

static void
wait_hits (const char *path, guint hits)
{
  for (int i = 0; i < 500 && pod_test_server_hits (server, path) < hits; i++)
    pod_test_spin (10);
  g_assert_cmpuint (pod_test_server_hits (server, path), >=, hits);
}

static void
test_resume (void)
{
  g_autoptr (PodEpisode) e = episode_for ("broken", 2);
  States seen = { 0 };
  gulong id = g_signal_connect (e, "changed", G_CALLBACK (on_state), &seen);
  Outcome o;

  pod_test_server_set_breaks (server, 1);
  o = download (e);
  /* broke off half way, and went on by itself from where it broke: never failed meanwhile, one range asked for */
  g_assert_true (o.ok);
  g_assert_false (seen.failed);
  g_assert_false (seen.none);
  g_assert_cmpuint (pod_test_server_hits (server, "/broken/2.wav"), ==, 2);
  g_assert_cmpuint (pod_test_server_range_hits (server, "/broken/2.wav"), ==, 1);
  assert_tone (e->file, 2);
  g_signal_handler_disconnect (e, id);
}

static void
test_resume_changed (void)
{
  g_autoptr (PodEpisode) e = episode_for ("broken", 3);
  PodDownloader *d = pod_downloader_get_default ();
  Outcome o = { 0 };
  gulong a = g_signal_connect (d, "finished", G_CALLBACK (on_finished), &o);
  guint before = pod_test_server_range_hits (server, "/broken/3.wav");

  g_setenv ("POD_RETRY_MS", "1500", TRUE);
  pod_test_server_set_breaks (server, 1);
  pod_downloader_add (d, e, FALSE);
  wait_hits ("/broken/3.wav", 1);
  pod_test_spin (300);
  /* broken off, waiting to go on: still downloading */
  g_assert_false (o.finished);
  g_assert_true (pod_downloader_busy (d));
  g_assert_cmpint (e->download, ==, POD_DOWNLOAD_RUNNING);
  /* the file changed on the server meanwhile: If-Range does not match, the whole of it comes, nothing spliced */
  pod_test_server_touch_audio (server);
  g_assert_true (pod_test_wait (&o.finished, 15));
  g_assert_true (o.ok);
  g_assert_cmpuint (pod_test_server_range_hits (server, "/broken/3.wav"), ==, before + 1);
  assert_tone (e->file, 3);
  g_signal_handler_disconnect (d, a);
  g_setenv ("POD_RETRY_MS", "50", TRUE);
}

/* the network back while it waits a long while to go on: it goes on at once */
static void
test_network_back (void)
{
  g_autoptr (PodEpisode) e = episode_for ("broken", 4);
  PodDownloader *d = pod_downloader_get_default ();
  Outcome o = { 0 };
  gulong a = g_signal_connect (d, "finished", G_CALLBACK (on_finished), &o);

  g_setenv ("POD_RETRY_MS", "60000", TRUE);
  pod_test_server_set_breaks (server, 1);
  pod_downloader_add (d, e, FALSE);
  wait_hits ("/broken/4.wav", 1);
  pod_test_spin (300);
  g_assert_false (o.finished);
  g_assert_true (pod_downloader_busy (d));
  /* a minute's wait: the phone may sleep meanwhile */
  g_assert_false (pod_downloader_holds_sleep (d));
  g_signal_emit_by_name (g_network_monitor_get_default (), "network-changed", TRUE);
  g_assert_true (pod_test_wait (&o.finished, 5));
  g_assert_true (o.ok);
  g_assert_cmpuint (pod_test_server_range_hits (server, "/broken/4.wav"), ==, 1);
  assert_tone (e->file, 4);
  g_assert_false (pod_downloader_busy (d));
  g_signal_handler_disconnect (d, a);
  g_setenv ("POD_RETRY_MS", "50", TRUE);
}

/* broken off on Wi-Fi, on mobile data (mobile-download off) when it would go on: not asked about, it waits, and goes
 * on from its part once the network is one it may use */
static void
test_waits_for_wifi (void)
{
  g_autoptr (PodEpisode) e = episode_for ("broken", 1);
  PodDownloader *d = pod_downloader_get_default ();
  Outcome o = { 0 };
  gulong a = g_signal_connect (d, "finished", G_CALLBACK (on_finished), &o);
  gulong b = g_signal_connect (d, "blocked", G_CALLBACK (on_blocked), &o);

  g_setenv ("POD_RETRY_MS", "500", TRUE);
  pod_test_server_set_breaks (server, 1);
  pod_downloader_add (d, e, FALSE);
  wait_hits ("/broken/1.wav", 1);
  g_setenv ("POD_METERED", "1", TRUE);
  pod_test_spin (1500);
  g_assert_false (o.finished);
  g_assert_false (o.blocked);
  g_assert_true (pod_downloader_busy (d));
  g_assert_false (pod_downloader_holds_sleep (d));
  g_assert_cmpint (e->download, ==, POD_DOWNLOAD_RUNNING);
  g_assert_cmpuint (pod_test_server_hits (server, "/broken/1.wav"), ==, 1);
  /* Wi-Fi again */
  g_setenv ("POD_METERED", "0", TRUE);
  g_signal_emit_by_name (g_network_monitor_get_default (), "network-changed", TRUE);
  g_assert_true (pod_test_wait (&o.finished, 5));
  g_assert_true (o.ok);
  g_assert_cmpuint (pod_test_server_range_hits (server, "/broken/1.wav"), ==, 1);
  assert_tone (e->file, 1);
  g_unsetenv ("POD_METERED");
  g_signal_handler_disconnect (d, a);
  g_signal_handler_disconnect (d, b);
  g_setenv ("POD_RETRY_MS", "50", TRUE);
}

/* a server busy every time, the network there: failed after eight waits, the error kept */
static void
test_gives_up (void)
{
  g_autoptr (PodEpisode) e = NULL;
  Outcome o;

  if (!g_network_monitor_get_network_available (g_network_monitor_get_default ()))
    {
      g_test_skip ("no network here: breaks without one do not count");
      return;
    }
  e = episode_for ("busy", 1);
  o = download (e);
  g_assert_false (o.ok);
  g_assert_cmpint (e->download, ==, POD_DOWNLOAD_FAILED);
  g_assert_nonnull (strstr (e->download_error, "503"));
  g_assert_cmpuint (pod_test_server_hits (server, "/busy/1.wav"), ==, 9);
}

static void
test_html_instead (void)
{
  g_autoptr (PodEpisode) e = episode_for ("html", 1);
  Outcome o = download (e);

  g_assert_false (o.ok);
  g_assert_cmpint (e->download, ==, POD_DOWNLOAD_FAILED);
  g_assert_nonnull (e->download_error);
  g_assert_null (e->file);
}

static void
test_metered (void)
{
  g_autoptr (PodEpisode) e = episode_for ("audio", 4);
  Outcome o;

  g_setenv ("POD_METERED", "1", TRUE);
  o = download (e);
  g_assert_true (o.blocked);
  g_assert_cmpint (e->download, ==, POD_DOWNLOAD_NONE);
  /* allowed once: it goes */
  pod_settings_allow_once (POD_NET_DOWNLOAD);
  o = download (e);
  g_assert_true (o.ok);
  g_unsetenv ("POD_METERED");
  pod_downloader_delete (pod_downloader_get_default (), e);
}

static void
test_cancel (void)
{
  g_autoptr (PodEpisode) e = episode_for ("audio", 3);
  PodDownloader *d = pod_downloader_get_default ();
  Outcome o = { 0 };
  gulong a = g_signal_connect (d, "finished", G_CALLBACK (on_finished), &o);

  pod_test_server_set_seconds (server, 60);
  pod_downloader_add (d, e, FALSE);
  g_assert_true (pod_downloader_busy (d));
  pod_downloader_cancel (d, e);
  g_assert_true (pod_test_wait (&o.finished, 10));
  g_assert_false (o.ok);
  g_assert_cmpint (e->download, ==, POD_DOWNLOAD_NONE);
  g_assert_false (pod_downloader_busy (d));
  g_signal_handler_disconnect (d, a);
  pod_test_server_set_seconds (server, 3);
  /* nothing left behind in its folder */
  {
    g_autofree char *root = pod_download_dir ();
    g_autofree char *dir = g_build_filename (root, "Downloads audio 3", NULL);
    g_autoptr (GDir) listing = g_dir_open (dir, 0, NULL);

    if (listing)
      g_assert_null (g_dir_read_name (listing));
  }
}

static void
test_file_names (void)
{
  g_autoptr (PodEpisode) e = g_object_new (POD_TYPE_EPISODE, NULL);
  g_autofree char *a = NULL, *b = NULL, *c = NULL;

  e->title = g_strdup ("../What/is: this?");
  e->url = g_strdup ("https://example.org/path/file.m4a?token=1");
  a = pod_download_file_name (e);
  g_assert_cmpstr (a, ==, "_What_is_ this_.m4a");
  g_clear_pointer (&e->url, g_free);
  e->mime = g_strdup ("audio/ogg");
  b = pod_download_file_name (e);
  g_assert_cmpstr (b, ==, "_What_is_ this_.ogg");
  g_clear_pointer (&e->title, g_free);
  e->url = g_strdup ("https://example.org/a%20b.mp3");
  c = pod_download_file_name (e);
  g_assert_cmpstr (c, ==, "a b.mp3");
}

/* ---- the phone kept awake: a logind of the test's own ---- */

static const char logind_xml[] =
  "<node><interface name='org.freedesktop.login1.Manager'>"
  "<method name='Inhibit'><arg type='s' direction='in'/><arg type='s' direction='in'/>"
  "<arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='h' direction='out'/></method>"
  "</interface></node>";

typedef struct {
  GDBusConnection *bus;
  guint            calls;
  char            *what, *who, *why, *mode;
  int              reader;      /* the far end of the last descriptor given: EOF once it is let go */
} Logind;

static void
logind_call (GDBusConnection *bus, const char *sender, const char *path, const char *iface, const char *method,
             GVariant *params, GDBusMethodInvocation *invocation, gpointer data)
{
  Logind *l = data;
  g_autoptr (GUnixFDList) fds = NULL;
  int pipe[2];

  g_assert_cmpstr (method, ==, "Inhibit");
  g_clear_pointer (&l->what, g_free);
  g_clear_pointer (&l->who, g_free);
  g_clear_pointer (&l->why, g_free);
  g_clear_pointer (&l->mode, g_free);
  g_variant_get (params, "(ssss)", &l->what, &l->who, &l->why, &l->mode);
  g_assert_true (g_unix_open_pipe (pipe, FD_CLOEXEC, NULL));
  if (l->reader >= 0)
    close (l->reader);
  l->reader = pipe[0];
  fds = g_unix_fd_list_new_from_array (&pipe[1], 1);
  l->calls++;
  g_dbus_method_invocation_return_value_with_unix_fd_list (invocation, g_variant_new ("(h)", 0), fds);
}

/* the descriptor last given is let go (by every copy of it: logind's own is gone once sent) */
static gboolean
let_go (Logind *l)
{
  for (int i = 0; i < 300; i++)
    {
      struct pollfd p = { l->reader, POLLIN, 0 };
      char c;

      if (poll (&p, 1, 0) > 0 && read (l->reader, &c, 1) == 0)
        return TRUE;
      pod_test_spin (10);
    }
  return FALSE;
}

static gboolean
still_held (Logind *l)
{
  struct pollfd p = { l->reader, POLLIN, 0 };

  pod_test_spin (100);
  return poll (&p, 1, 0) == 0;
}

static void
wait_calls (Logind *l, guint calls)
{
  for (int i = 0; i < 500 && l->calls < calls; i++)
    pod_test_spin (10);
  g_assert_cmpuint (l->calls, ==, calls);
}

static void
on_named (GDBusConnection *bus, const char *name, gpointer data)
{
  *(gboolean *) data = TRUE;
}

static void
test_inhibit (void)
{
  g_autoptr (GTestDBus) dbus = NULL;
  g_autoptr (GDBusNodeInfo) info = g_dbus_node_info_new_for_xml (logind_xml, NULL);
  static const GDBusInterfaceVTable vtable = { logind_call, NULL, NULL, { 0 } };
  PodDownloader *d = pod_downloader_get_default ();
  Logind l = { .reader = -1 };
  Outcome o = { 0 };
  gulong a = g_signal_connect (d, "finished", G_CALLBACK (on_finished), &o);
  g_autoptr (PodEpisode) one = NULL, two = NULL, page = NULL, busy = NULL;
  g_autofree char *daemon = g_find_program_in_path ("dbus-daemon");
  guint registration, owner;
  gboolean named = FALSE;

  if (!daemon)
    {
      g_test_skip ("no dbus-daemon for a bus of the test's own");
      g_signal_handler_disconnect (d, a);
      return;
    }
  dbus = g_test_dbus_new (G_TEST_DBUS_NONE);
  g_test_dbus_up (dbus);
  l.bus = g_dbus_connection_new_for_address_sync (g_test_dbus_get_bus_address (dbus),
                                                  G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT
                                                    | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
                                                  NULL, NULL, NULL);
  g_assert_nonnull (l.bus);
  registration = g_dbus_connection_register_object (l.bus, "/org/freedesktop/login1", info->interfaces[0], &vtable,
                                                    &l, NULL, NULL);
  owner = g_bus_own_name_on_connection (l.bus, "org.freedesktop.login1", G_BUS_NAME_OWNER_FLAGS_NONE, on_named, NULL,
                                        &named, NULL);
  g_assert_true (pod_test_wait (&named, 5));
  g_unsetenv ("POD_NO_INHIBIT");
  g_setenv ("POD_LOGIND_BUS", "session", TRUE);

  /* nothing running: nothing held */
  g_assert_false (pod_downloader_holds_sleep (d));
  /* running: held, as the player holds it, until it is done */
  one = episode_for ("held", 1);
  pod_downloader_add (d, one, FALSE);
  wait_calls (&l, 1);
  g_assert_cmpstr (l.what, ==, "sleep");
  g_assert_cmpstr (l.who, ==, "Podcasts");
  g_assert_cmpstr (l.why, ==, "Downloading episodes");
  g_assert_cmpstr (l.mode, ==, "block");
  g_assert_true (pod_downloader_holds_sleep (d));
  g_assert_true (still_held (&l));
  g_assert_cmpuint (pod_test_server_held (server), ==, 1);
  pod_test_server_release_held (server);
  g_assert_true (pod_test_wait (&o.finished, 10));
  g_assert_true (o.ok);
  g_assert_false (pod_downloader_holds_sleep (d));
  g_assert_true (let_go (&l));

  /* cancelled: let go */
  o.finished = FALSE;
  two = episode_for ("held", 2);
  pod_downloader_add (d, two, FALSE);
  wait_calls (&l, 2);
  g_assert_true (still_held (&l));
  pod_downloader_cancel (d, two);
  g_assert_true (pod_test_wait (&o.finished, 10));
  g_assert_false (pod_downloader_holds_sleep (d));
  g_assert_true (let_go (&l));
  pod_test_server_release_held (server);

  /* failed: let go */
  o.finished = FALSE;
  page = episode_for ("html", 2);
  pod_downloader_add (d, page, FALSE);
  g_assert_true (pod_test_wait (&o.finished, 10));
  g_assert_false (o.ok);
  g_assert_false (pod_downloader_holds_sleep (d));
  wait_calls (&l, 3);
  g_assert_true (let_go (&l));

  /* broken off with a long wait ahead: let go meanwhile, still to be downloaded */
  g_setenv ("POD_RETRY_MS", "60000", TRUE);
  busy = episode_for ("busy", 2);
  pod_downloader_add (d, busy, FALSE);
  wait_hits ("/busy/2.wav", 1);
  pod_test_spin (200);
  g_assert_true (pod_downloader_busy (d));
  g_assert_false (pod_downloader_holds_sleep (d));
  wait_calls (&l, 4);
  g_assert_true (let_go (&l));
  /* a short one, the network there: kept awake through it */
  if (g_network_monitor_get_network_available (g_network_monitor_get_default ()))
    {
      g_setenv ("POD_RETRY_MS", "5000", TRUE);
      g_signal_emit_by_name (g_network_monitor_get_default (), "network-changed", TRUE);
      wait_hits ("/busy/2.wav", 2);
      pod_test_spin (200);
      g_assert_true (pod_downloader_holds_sleep (d));
    }
  pod_downloader_cancel (d, busy);
  g_assert_false (pod_downloader_busy (d));
  g_assert_false (pod_downloader_holds_sleep (d));
  pod_test_spin (200);
  g_setenv ("POD_RETRY_MS", "50", TRUE);

  g_signal_handler_disconnect (d, a);
  g_setenv ("POD_NO_INHIBIT", "1", TRUE);
  g_unsetenv ("POD_LOGIND_BUS");
  g_bus_unown_name (owner);
  g_dbus_connection_unregister_object (l.bus, registration);
  g_dbus_connection_close_sync (l.bus, NULL, NULL);
  g_object_unref (l.bus);
  if (l.reader >= 0)
    close (l.reader);
  g_free (l.what);
  g_free (l.who);
  g_free (l.why);
  g_free (l.mode);
  g_test_dbus_down (dbus);
}

int
main (int argc, char **argv)
{
  int status;

  /* GIO's own files, not GVfs's: GVfs would take the session bus (the desk's), which test_inhibit brings its own of */
  g_setenv ("GIO_USE_VFS", "local", TRUE);
  tmp = g_dir_make_tmp ("pod-net-XXXXXX", NULL);
  g_setenv ("POD_DATA_DIR", tmp, TRUE);
  g_setenv ("POD_CACHE_DIR", tmp, TRUE);
  g_unsetenv ("POD_METERED");
  /* a server that never answers fails in 2 s, not 30 */
  g_setenv ("POD_NET_TIMEOUT", "2", TRUE);
  /* the downloads' waits to go on after a break, short; logind not asked but by test_inhibit, on a bus of its own */
  g_setenv ("POD_RETRY_MS", "50", TRUE);
  g_setenv ("POD_NO_INHIBIT", "1", TRUE);
  g_test_init (&argc, &argv, NULL);
  pod_store_set_default (pod_store_new (":memory:", NULL));
  server = pod_test_server_new ();
  g_test_add_func ("/net/fetch", test_fetch);
  g_test_add_func ("/net/redirects", test_redirects);
  g_test_add_func ("/net/errors", test_errors);
  g_test_add_func ("/net/failures", test_failures);
  g_test_add_func ("/net/progress", test_progress);
  g_test_add_func ("/net/images", test_images);
  g_test_add_func ("/download/whole", test_download);
  g_test_add_func ("/download/resume", test_resume);
  g_test_add_func ("/download/resume-changed", test_resume_changed);
  g_test_add_func ("/download/network-back", test_network_back);
  g_test_add_func ("/download/waits-for-wifi", test_waits_for_wifi);
  g_test_add_func ("/download/gives-up", test_gives_up);
  g_test_add_func ("/download/html-instead", test_html_instead);
  g_test_add_func ("/download/metered", test_metered);
  g_test_add_func ("/download/cancel", test_cancel);
  g_test_add_func ("/download/file-names", test_file_names);
  g_test_add_func ("/download/inhibit", test_inhibit);
  status = g_test_run ();
  pod_test_server_free (server);
  pod_test_remove_tree (tmp);
  return status;
}
