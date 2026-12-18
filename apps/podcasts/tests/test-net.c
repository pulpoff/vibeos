/* The network against the test server: redirects (and whether a feed moved for good), conditional requests, errors,
 * the size limit, the ways real feeds failed (a redirect chain, gone, a server's trouble, a redirect to nowhere, a
 * firewall's User-Agent rules, gzip and deflate, a charset, a dropped connection, no answer), progress, pictures cached; downloads whole, resumed after a broken connection, restarted when the file
 * changed, refused when a web page comes instead, cancelled, held back on a network that counts the data, and
 * deleted. */
#include "pod-download.h"
#include "pod-feed.h"
#include "pod-net.h"
#include "pod-settings.h"
#include "pod-store.h"
#include "pod-test-server.h"

#include <glib/gstdio.h>
#include <string.h>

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

static void
test_resume (void)
{
  g_autoptr (PodEpisode) e = episode_for ("broken", 2);
  Outcome o;

  pod_test_server_set_breaks (server, 1);
  o = download (e);
  /* broke off half way: failed, the part kept */
  g_assert_false (o.ok);
  g_assert_cmpint (e->download, ==, POD_DOWNLOAD_FAILED);
  g_assert_cmpuint (pod_test_server_range_hits (server, "/broken/2.wav"), ==, 0);
  /* again: from where it broke */
  o = download (e);
  g_assert_true (o.ok);
  g_assert_cmpuint (pod_test_server_range_hits (server, "/broken/2.wav"), ==, 1);
  assert_tone (e->file, 2);
}

static void
test_resume_changed (void)
{
  g_autoptr (PodEpisode) e = episode_for ("broken", 3);
  Outcome o;
  guint before;

  pod_test_server_set_breaks (server, 1);
  o = download (e);
  g_assert_false (o.ok);
  /* the file changed on the server meanwhile: If-Range does not match, the whole of it comes, nothing spliced */
  pod_test_server_touch_audio (server);
  before = pod_test_server_range_hits (server, "/broken/3.wav");
  o = download (e);
  g_assert_true (o.ok);
  g_assert_cmpuint (pod_test_server_range_hits (server, "/broken/3.wav"), ==, before + 1);
  assert_tone (e->file, 3);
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

int
main (int argc, char **argv)
{
  int status;

  tmp = g_dir_make_tmp ("pod-net-XXXXXX", NULL);
  g_setenv ("POD_DATA_DIR", tmp, TRUE);
  g_setenv ("POD_CACHE_DIR", tmp, TRUE);
  g_unsetenv ("POD_METERED");
  /* a server that never answers fails in 2 s, not 30 */
  g_setenv ("POD_NET_TIMEOUT", "2", TRUE);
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
  g_test_add_func ("/download/html-instead", test_html_instead);
  g_test_add_func ("/download/metered", test_metered);
  g_test_add_func ("/download/cancel", test_cancel);
  g_test_add_func ("/download/file-names", test_file_names);
  status = g_test_run ();
  pod_test_server_free (server);
  pod_test_remove_tree (tmp);
  return status;
}
