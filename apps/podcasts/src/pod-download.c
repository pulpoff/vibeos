/* pod-download: see pod-download.h */
#include "pod-download.h"
#include "pod-inhibit.h"
#include "pod-net.h"
#include "pod-settings.h"

#include <errno.h>
#include <glib/gstdio.h>
#include <string.h>

#define PARALLEL 2
#define PROGRESS_US (250 * 1000)
#define CHUNK 65536

/* A download the network or the server broke off goes on from its part by itself: after these waits (seconds), or
 * at once when the network comes back. It fails after as many breaks in a row with not a byte between them. */
static const guint retry_after[] = { 1, 3, 10, 30, 60, 120, 300, 600 };
/* the phone is kept awake through a wait this short; through a longer one it may sleep (and the network coming back
 * after it wakes starts the download again) */
#define AWAKE_WAIT_S 10

struct _PodDownloader {
  GObject     parent_instance;
  GQueue      waiting;          /* Job */
  GList      *running;          /* Job */
  GList      *paused;           /* Job: broken off, to go on from its part after a wait or on a network it may use */
  PodInhibit *inhibit;          /* the phone kept awake while a download runs */
  gulong      network_id;
};

typedef struct {
  PodDownloader *owner;
  PodEpisode    *episode;
  gboolean       automatic, cancelled;
  gboolean       resumed;       /* started before: waits for a network it may use rather than asking */
  GCancellable  *cancellable;
  SoupMessage   *msg;
  GInputStream  *in;
  GOutputStream *out;
  GBytes        *chunk;         /* being written */
  char          *dir, *part, *validator;
  goffset        offset, got, total;
  gint64         last_progress;
  guint          breaks;        /* in a row, with nothing got between them */
  guint          retry_id;
  gboolean       counted;       /* this break counts: the network was there when it started */
} Job;

enum { BLOCKED, FINISHED, IDLE, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE (PodDownloader, pod_downloader, G_TYPE_OBJECT)

static void
pod_downloader_class_init (PodDownloaderClass *klass)
{
  signals[BLOCKED] = g_signal_new ("blocked", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                   G_TYPE_NONE, 1, POD_TYPE_EPISODE);
  signals[FINISHED] = g_signal_new ("finished", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                    G_TYPE_NONE, 2, POD_TYPE_EPISODE, G_TYPE_BOOLEAN);
  signals[IDLE] = g_signal_new ("idle", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                G_TYPE_NONE, 0);
}

static void
pod_downloader_init (PodDownloader *self)
{
  g_queue_init (&self->waiting);
}

PodDownloader *
pod_downloader_get_default (void)
{
  static PodDownloader *downloader;

  if (!downloader)
    downloader = g_object_new (POD_TYPE_DOWNLOADER, NULL);
  return downloader;
}

gboolean
pod_downloader_busy (PodDownloader *self)
{
  return self->running || self->waiting.length || self->paused;
}

gboolean
pod_downloader_holds_sleep (PodDownloader *self)
{
  return self->inhibit && pod_inhibit_wanted (self->inhibit);
}

/* what an attempt had: let go, for the next one or for good */
static void
job_reset (Job *job)
{
  g_clear_object (&job->cancellable);
  g_clear_object (&job->msg);
  g_clear_object (&job->in);
  g_clear_object (&job->out);
  g_clear_pointer (&job->chunk, g_bytes_unref);
  g_clear_pointer (&job->dir, g_free);
  g_clear_pointer (&job->part, g_free);
  g_clear_pointer (&job->validator, g_free);
  job->offset = job->got = job->total = 0;
}

static void
job_free (Job *job)
{
  g_clear_handle_id (&job->retry_id, g_source_remove);
  job_reset (job);
  g_clear_object (&job->episode);
  g_free (job);
}

/* ---- names ---------------------------------------------------------------------------------------------------- */

static char *
safe_name (const char *name, gsize max)
{
  GString *out = g_string_new (NULL);
  g_autofree char *valid = g_utf8_make_valid (name, -1);

  for (const char *p = valid; *p && out->len < max; p = g_utf8_next_char (p))
    {
      gunichar c = g_utf8_get_char (p);

      if (c < 0x20 || strchr ("/\\:*?\"<>|", c) || c == 0x7f)
        g_string_append_c (out, '_');
      else
        g_string_append_unichar (out, c);
    }
  g_strstrip (out->str);
  /* no hidden files, no "." or ".." */
  while (out->str[0] == '.')
    g_string_erase (out, 0, 1);
  if (!out->len)
    g_string_append (out, "episode");
  return g_string_free (out, FALSE);
}

static const char *
extension_for (const char *mime)
{
  static const char *const known[][2] = {
    { "audio/mpeg", ".mp3" }, { "audio/mp3", ".mp3" }, { "audio/x-m4a", ".m4a" }, { "audio/mp4", ".m4a" },
    { "audio/aac", ".aac" }, { "audio/ogg", ".ogg" }, { "audio/opus", ".opus" }, { "audio/x-wav", ".wav" },
    { "audio/wav", ".wav" }, { "audio/flac", ".flac" }, { "video/mp4", ".mp4" }, { "video/x-m4v", ".m4v" },
    { "video/webm", ".webm" }, { "audio/webm", ".webm" },
  };

  for (guint i = 0; mime && i < G_N_ELEMENTS (known); i++)
    if (!g_ascii_strcasecmp (mime, known[i][0]))
      return known[i][1];
  return NULL;
}

char *
pod_download_file_name (PodEpisode *episode)
{
  g_autofree char *base = NULL, *from_url = NULL;
  const char *ext = NULL;

  /* the address's extension, which says what the file is better than a feed's type does */
  if (episode->url)
    {
      g_autoptr (GUri) uri = g_uri_parse (episode->url, G_URI_FLAGS_NONE, NULL);
      const char *path = uri ? g_uri_get_path (uri) : NULL;
      const char *slash = path ? strrchr (path, '/') : NULL;

      if (slash && slash[1])
        {
          from_url = g_uri_unescape_string (slash + 1, NULL);
          if (from_url)
            {
              const char *dot = strrchr (from_url, '.');

              if (dot && strlen (dot) <= 6 && dot != from_url)
                ext = dot;
            }
        }
    }
  if (!ext)
    ext = extension_for (episode->mime);
  if (!ext)
    ext = pod_episode_is_video (episode) ? ".mp4" : ".mp3";
  if (episode->title && *episode->title)
    base = safe_name (episode->title, 100);
  else if (from_url)
    {
      char *dot = strrchr (from_url, '.');

      if (dot)
        *dot = '\0';
      base = safe_name (from_url, 100);
    }
  else
    base = g_strdup_printf ("episode-%" G_GINT64_FORMAT, episode->id);
  {
    g_autofree char *safe_ext = safe_name (ext + 1, 8);

    return g_strdup_printf ("%s.%s", base, safe_ext);
  }
}

/* a name not taken in `dir`: "name.mp3", "name (2).mp3", ... */
static char *
free_path (const char *dir, const char *name)
{
  g_autofree char *stem = g_strdup (name);
  char *dot = strrchr (stem, '.');
  const char *ext = "";
  char *path = g_build_filename (dir, name, NULL);

  if (dot)
    {
      ext = name + (dot - stem);
      *dot = '\0';
    }
  for (int i = 2; g_file_test (path, G_FILE_TEST_EXISTS) && i < 1000; i++)
    {
      g_autofree char *other = g_strdup_printf ("%s (%d)%s", stem, i, ext);

      g_free (path);
      path = g_build_filename (dir, other, NULL);
    }
  return path;
}

/* ---- running ------------------------------------------------------------------------------------------------- */

static void start_next (PodDownloader *self);

static gboolean
network_up (void)
{
  return g_network_monitor_get_network_available (g_network_monitor_get_default ());
}

static guint
retry_ms (Job *job)
{
  const char *forced = g_getenv ("POD_RETRY_MS");

  if (forced)
    return (guint) g_ascii_strtoull (forced, NULL, 10);
  return retry_after[CLAMP (job->breaks, 1, G_N_ELEMENTS (retry_after)) - 1] * 1000;
}

/* The phone kept awake (logind's inhibitor, which s10e-sleepd keeps to) while a download runs, or waits a few seconds
 * to go on with the network there: a phone asleep has its Wi-Fi off, and a download over it breaks. Let go as soon as
 * none runs: done, failed, cancelled, or waiting for a network it may use. */
static void
sync_inhibit (PodDownloader *self)
{
  gboolean want = self->running != NULL;

  for (GList *l = self->paused; l && !want; l = l->next)
    {
      Job *job = l->data;

      want = job->retry_id && retry_ms (job) <= AWAKE_WAIT_S * 1000 && network_up ();
    }
  if (!self->inhibit)
    {
      if (!want)
        return;
      self->inhibit = pod_inhibit_new ("Downloading episodes");
    }
  pod_inhibit_set (self->inhibit, want);
}

static void
finish (Job *job, gboolean ok, const char *error)
{
  PodDownloader *self = job->owner;
  PodStore *store = pod_store_get_default ();

  self->running = g_list_remove (self->running, job);
  self->paused = g_list_remove (self->paused, job);
  if (job->out)
    g_output_stream_close (job->out, NULL, NULL);
  if (ok)
    {
      g_autofree char *name = pod_download_file_name (job->episode);
      g_autofree char *path = free_path (job->dir, name);
      g_autofree char *validator = g_strconcat (job->part, ".validator", NULL);

      if (g_rename (job->part, path) != 0)
        {
          pod_store_set_download (store, job->episode, POD_DOWNLOAD_FAILED, NULL, 0, g_strerror (errno));
          ok = FALSE;
        }
      else
        {
          g_unlink (validator);
          pod_store_set_download (store, job->episode, POD_DOWNLOAD_DONE, path, job->got, NULL);
          if (g_settings_get_boolean (pod_settings (), "enqueue-downloaded") && !job->episode->in_queue
              && job->episode->state != POD_STATE_PLAYED)
            {
              g_autoptr (GPtrArray) one = g_ptr_array_new ();

              g_ptr_array_add (one, job->episode);
              pod_store_queue_add (store, one, g_settings_get_enum (pod_settings (), "enqueue-position"), 0);
            }
        }
    }
  else if (job->cancelled)
    {
      g_autofree char *root = pod_download_dir ();
      g_autofree char *feed_dir = safe_name (job->episode->feed_title ? job->episode->feed_title : "Podcast", 80);
      g_autofree char *name = g_strdup_printf (".%" G_GINT64_FORMAT ".part", job->episode->id);
      /* also a part waiting to go on, its attempt over */
      g_autofree char *part = job->part ? g_strdup (job->part) : g_build_filename (root, feed_dir, name, NULL);
      g_autofree char *validator = g_strconcat (part, ".validator", NULL);

      g_unlink (part);
      g_unlink (validator);
      pod_store_set_download (store, job->episode, POD_DOWNLOAD_NONE, NULL, 0, NULL);
    }
  else
    pod_store_set_download (store, job->episode, POD_DOWNLOAD_FAILED, NULL, 0, error);
  g_signal_emit (self, signals[FINISHED], 0, job->episode, ok);
  job_free (job);
  start_next (self);
}

static gboolean
on_retry (gpointer data)
{
  Job *job = data;
  PodDownloader *self = job->owner;

  job->retry_id = 0;
  self->paused = g_list_remove (self->paused, job);
  g_queue_push_head (&self->waiting, job);
  start_next (self);
  return G_SOURCE_REMOVE;
}

/* the network back (or another one): the downloads it broke go on now */
static void
on_network_changed (GNetworkMonitor *monitor, gboolean available, PodDownloader *self)
{
  g_autoptr (GList) paused = NULL;

  if (!available || !self->paused)
    return;
  paused = g_steal_pointer (&self->paused);
  for (GList *l = g_list_last (paused); l; l = l->prev)
    {
      Job *job = l->data;

      g_clear_handle_id (&job->retry_id, g_source_remove);
      g_queue_push_head (&self->waiting, job);
    }
  start_next (self);
}

static void
pause_job (PodDownloader *self, Job *job)
{
  self->paused = g_list_append (self->paused, job);
  if (!self->network_id)
    self->network_id = g_signal_connect (g_network_monitor_get_default (), "network-changed",
                                         G_CALLBACK (on_network_changed), self);
}

/* An error the network or the server may not have next time: the connection broke (the Wi-Fi went, the phone
 * slept), no answer, no network, no name server, a server busy or failing. Not: a file that cannot be written, a web
 * page instead of the episode, an address that is wrong. */
static gboolean
passing (const GError *error)
{
  if (!error)
    return FALSE;
  if (error->domain == G_IO_ERROR)
    switch (error->code)
      {
      case G_IO_ERROR_PARTIAL_INPUT:
      case G_IO_ERROR_CONNECTION_CLOSED:    /* G_IO_ERROR_BROKEN_PIPE */
      case G_IO_ERROR_TIMED_OUT:
      case G_IO_ERROR_NETWORK_UNREACHABLE:
      case G_IO_ERROR_HOST_UNREACHABLE:
      case G_IO_ERROR_CONNECTION_REFUSED:
      case G_IO_ERROR_NOT_CONNECTED:
      case G_IO_ERROR_PROXY_FAILED:
        return TRUE;
      default:
        return FALSE;
      }
  return error->domain == G_RESOLVER_ERROR || g_error_matches (error, G_TLS_ERROR, G_TLS_ERROR_EOF);
}

/* Broken off: when it may pass (`again`), the part kept and the download going on from it after a wait, the episode
 * still downloading (its progress where it was); failed after too many breaks with nothing got between them, or
 * when it may not pass. */
static void
broke (Job *job, gboolean again, const char *why)
{
  PodDownloader *self = job->owner;

  if (job->cancelled || !again)
    {
      finish (job, FALSE, job->cancelled ? NULL : why);
      return;
    }
  /* it got some since the last break: counted from the first wait again */
  if (job->got > 0)
    job->breaks = 0;
  /* a break with no network there does not count (the phone may be away from any for hours): it waits as long again */
  if (job->counted || job->breaks == 0)
    job->breaks++;
  if (job->breaks > G_N_ELEMENTS (retry_after))
    {
      finish (job, FALSE, why);
      return;
    }
  self->running = g_list_remove (self->running, job);
  if (job->out)
    g_output_stream_close (job->out, NULL, NULL);
  job_reset (job);
  job->resumed = TRUE;
  g_message ("download of episode %" G_GINT64_FORMAT " broke off (%s): on again in %u ms", job->episode->id, why,
             retry_ms (job));
  job->retry_id = g_timeout_add (retry_ms (job), on_retry, job);
  pause_job (self, job);
  start_next (self);
}

static void on_chunk (GObject *source, GAsyncResult *result, gpointer data);

static void
on_written (GObject *source, GAsyncResult *result, gpointer data)
{
  Job *job = data;
  g_autoptr (GError) error = NULL;

  g_clear_pointer (&job->chunk, g_bytes_unref);
  if (!g_output_stream_write_all_finish (G_OUTPUT_STREAM (source), result, NULL, &error))
    {
      finish (job, FALSE, job->cancelled ? NULL : error->message);
      return;
    }
  g_input_stream_read_bytes_async (job->in, CHUNK, G_PRIORITY_LOW, job->cancellable, on_chunk, job);
}

static void
on_chunk (GObject *source, GAsyncResult *result, gpointer data)
{
  Job *job = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) chunk = g_input_stream_read_bytes_finish (G_INPUT_STREAM (source), result, &error);
  gint64 now = g_get_monotonic_time ();

  if (!chunk)
    {
      broke (job, passing (error), error->message);
      return;
    }
  if (!g_bytes_get_size (chunk))
    {
      /* the whole of it, or the connection closed early */
      if (job->total > 0 && job->offset + job->got < job->total)
        {
          broke (job, TRUE, "the connection closed before the end");
          return;
        }
      job->got += job->offset;
      finish (job, TRUE, NULL);
      return;
    }
  job->got += g_bytes_get_size (chunk);
  if (job->total > 0 && now - job->last_progress > PROGRESS_US)
    {
      job->last_progress = now;
      pod_store_set_progress (pod_store_get_default (), job->episode,
                              (double) (job->offset + job->got) / (double) job->total);
    }
  /* all of it, or the file would have a hole */
  job->chunk = g_steal_pointer (&chunk);
  g_output_stream_write_all_async (job->out, g_bytes_get_data (job->chunk, NULL), g_bytes_get_size (job->chunk),
                                   G_PRIORITY_LOW, job->cancellable, on_written, job);
}

static void
on_response (GObject *source, GAsyncResult *result, gpointer data)
{
  Job *job = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GFile) file = NULL;
  SoupMessageHeaders *h;
  guint status;
  const char *type, *validator;
  g_autofree char *validator_path = NULL;

  job->in = soup_session_send_finish (SOUP_SESSION (source), result, &error);
  if (!job->in)
    {
      broke (job, passing (error), job->cancelled ? NULL : error->message);
      return;
    }
  status = soup_message_get_status (job->msg);
  h = soup_message_get_response_headers (job->msg);
  file = g_file_new_for_path (job->part);
  if (status == SOUP_STATUS_PARTIAL_CONTENT && job->offset > 0)
    {
      goffset start = -1, end = -1, total = -1;

      if (!soup_message_headers_get_content_range (h, &start, &end, &total) || start != job->offset)
        {
          /* not the part asked for: from the start again */
          g_unlink (job->part);
          broke (job, TRUE, "the server sent another part of the file");
          return;
        }
      job->total = total > 0 ? total : 0;
      job->out = G_OUTPUT_STREAM (g_file_append_to (file, G_FILE_CREATE_PRIVATE, NULL, &error));
    }
  else if (status == SOUP_STATUS_REQUESTED_RANGE_NOT_SATISFIABLE && job->offset > 0)
    {
      goffset start, end, total = -1;

      /* the part is the whole file already */
      if (soup_message_headers_get_content_range (h, &start, &end, &total) && total == job->offset)
        {
          job->got = job->offset;
          finish (job, TRUE, NULL);
          return;
        }
      /* from the start again */
      g_unlink (job->part);
      broke (job, TRUE, "the file on the server changed");
      return;
    }
  else if (SOUP_STATUS_IS_SUCCESSFUL (status))
    {
      /* the whole file (a server without ranges, or the file changed): from the start */
      job->offset = 0;
      job->total = soup_message_headers_get_content_length (h);
      job->out = G_OUTPUT_STREAM (g_file_replace (file, NULL, FALSE, G_FILE_CREATE_PRIVATE, NULL, &error));
    }
  else
    {
      g_autofree char *why = g_strdup_printf ("HTTP %u %s", status,
                                              soup_message_get_reason_phrase (job->msg) ?: "");

      /* busy, failing, or too many asked: later */
      broke (job, status == 408 || status == 429 || SOUP_STATUS_IS_SERVER_ERROR (status), why);
      return;
    }
  type = soup_message_headers_get_content_type (h, NULL);
  /* a hotel's or a train's sign-in page instead of the episode */
  if (type && g_str_has_prefix (type, "text/html"))
    {
      g_clear_object (&job->out);
      g_unlink (job->part);
      finish (job, FALSE, "a web page came instead of the episode");
      return;
    }
  if (!job->out)
    {
      finish (job, FALSE, error->message);
      return;
    }
  /* what makes a later resume safe: a strong ETag, else the date */
  validator = soup_message_headers_get_one (h, "ETag");
  if (!validator || g_str_has_prefix (validator, "W/"))
    validator = soup_message_headers_get_one (h, "Last-Modified");
  validator_path = g_strconcat (job->part, ".validator", NULL);
  if (validator)
    g_file_set_contents (validator_path, validator, -1, NULL);
  else
    g_unlink (validator_path);
  if (job->total > 0)
    pod_store_set_progress (pod_store_get_default (), job->episode, (double) job->offset / (double) job->total);
  g_input_stream_read_bytes_async (job->in, CHUNK, G_PRIORITY_LOW, job->cancellable, on_chunk, job);
}

static void
start (PodDownloader *self, Job *job)
{
  g_autofree char *root = pod_download_dir ();
  g_autofree char *feed_dir = safe_name (job->episode->feed_title ? job->episode->feed_title : "Podcast", 80);
  g_autofree char *name = NULL, *validator_path = NULL;
  SoupMessageHeaders *h;
  GStatBuf st;

  self->running = g_list_append (self->running, job);
  job->counted = network_up ();
  job->dir = g_build_filename (root, feed_dir, NULL);
  g_mkdir_with_parents (job->dir, 0700);
  name = g_strdup_printf (".%" G_GINT64_FORMAT ".part", job->episode->id);
  job->part = g_build_filename (job->dir, name, NULL);
  job->msg = soup_message_new (SOUP_METHOD_GET, job->episode->url);
  if (!job->msg)
    {
      finish (job, FALSE, "the episode has no web address");
      return;
    }
  h = soup_message_get_request_headers (job->msg);
  validator_path = g_strconcat (job->part, ".validator", NULL);
  if (g_stat (job->part, &st) == 0 && st.st_size > 0)
    {
      job->offset = st.st_size;
      soup_message_headers_set_range (h, job->offset, -1);
      if (g_file_get_contents (validator_path, &job->validator, NULL, NULL))
        soup_message_headers_replace (h, "If-Range", job->validator);
      else
        {
          /* nothing to tell the server what the part was part of: from the start */
          job->offset = 0;
          soup_message_headers_remove (h, "Range");
        }
    }
  /* the bytes as they are: a compressed answer would break the ranges */
  soup_message_headers_replace (h, "Accept-Encoding", "identity");
  job->cancellable = g_cancellable_new ();
  pod_store_set_download (pod_store_get_default (), job->episode, POD_DOWNLOAD_RUNNING, NULL, 0, NULL);
  soup_session_send_async (pod_net_session (), job->msg, G_PRIORITY_LOW, job->cancellable, on_response, job);
}

static void
start_next (PodDownloader *self)
{
  while (g_list_length (self->running) < PARALLEL && self->waiting.length)
    {
      Job *job = g_queue_pop_head (&self->waiting);

      if (!pod_settings_net_allowed (job->automatic ? POD_NET_AUTO_DOWNLOAD : POD_NET_DOWNLOAD))
        {
          /* one that ran (on Wi-Fi, gone meanwhile): it waits for a network it may use, as it was asked for */
          if (job->resumed)
            {
              g_message ("download of episode %" G_GINT64_FORMAT ": waiting for a network it may use",
                         job->episode->id);
              pause_job (self, job);
              continue;
            }
          pod_store_set_download (pod_store_get_default (), job->episode, POD_DOWNLOAD_NONE, NULL, 0, NULL);
          if (!job->automatic)
            g_signal_emit (self, signals[BLOCKED], 0, job->episode);
          job_free (job);
          continue;
        }
      start (self, job);
    }
  sync_inhibit (self);
  if (!pod_downloader_busy (self))
    g_signal_emit (self, signals[IDLE], 0);
}

static Job *
find (PodDownloader *self, PodEpisode *episode, gboolean *running)
{
  for (GList *l = self->running; l; l = l->next)
    if (((Job *) l->data)->episode->id == episode->id)
      {
        *running = TRUE;
        return l->data;
      }
  for (GList *l = self->waiting.head; l; l = l->next)
    if (((Job *) l->data)->episode->id == episode->id)
      {
        *running = FALSE;
        return l->data;
      }
  for (GList *l = self->paused; l; l = l->next)
    if (((Job *) l->data)->episode->id == episode->id)
      {
        *running = FALSE;
        return l->data;
      }
  return NULL;
}

static void
add (PodDownloader *self, PodEpisode *episode, gboolean automatic, gboolean resumed)
{
  gboolean running;
  Job *job;

  if (!episode->url || pod_episode_is_downloaded (episode) || find (self, episode, &running))
    return;
  job = g_new0 (Job, 1);
  job->owner = self;
  job->episode = g_object_ref (episode);
  job->automatic = automatic;
  job->resumed = resumed;
  g_queue_push_tail (&self->waiting, job);
  pod_store_set_download (pod_store_get_default (), episode, POD_DOWNLOAD_QUEUED, NULL, 0, NULL);
  start_next (self);
}

void
pod_downloader_add (PodDownloader *self, PodEpisode *episode, gboolean automatic)
{
  add (self, episode, automatic, FALSE);
}

void
pod_downloader_cancel (PodDownloader *self, PodEpisode *episode)
{
  gboolean running = FALSE;
  Job *job = find (self, episode, &running);

  if (job && running)
    {
      job->cancelled = TRUE;
      g_cancellable_cancel (job->cancellable);
      return;
    }
  if (job && g_list_find (self->paused, job))
    {
      /* broken off and waiting to go on: its part deleted as a running one's is */
      job->cancelled = TRUE;
      finish (job, FALSE, NULL);
      return;
    }
  if (job)
    {
      g_queue_remove (&self->waiting, job);
      job_free (job);
    }
  pod_store_set_download (pod_store_get_default (), episode, POD_DOWNLOAD_NONE, NULL, 0, NULL);
  sync_inhibit (self);
  if (!pod_downloader_busy (self))
    g_signal_emit (self, signals[IDLE], 0);
}

void
pod_downloader_delete (PodDownloader *self, PodEpisode *episode)
{
  PodStore *store = pod_store_get_default ();

  if (episode->download == POD_DOWNLOAD_QUEUED || episode->download == POD_DOWNLOAD_RUNNING)
    {
      pod_downloader_cancel (self, episode);
      return;
    }
  if (episode->file)
    g_unlink (episode->file);
  /* a failed one's part */
  {
    g_autofree char *root = pod_download_dir ();
    g_autofree char *feed_dir = safe_name (episode->feed_title ? episode->feed_title : "Podcast", 80);
    g_autofree char *name = g_strdup_printf (".%" G_GINT64_FORMAT ".part", episode->id);
    g_autofree char *part = g_build_filename (root, feed_dir, name, NULL);
    g_autofree char *validator = g_strconcat (part, ".validator", NULL);

    g_unlink (part);
    g_unlink (validator);
  }
  pod_store_set_download (store, episode, POD_DOWNLOAD_NONE, NULL, 0, NULL);
  if (episode->in_queue && g_settings_get_boolean (pod_settings (), "delete-removes-from-queue"))
    {
      g_autoptr (GPtrArray) one = g_ptr_array_new ();

      g_ptr_array_add (one, episode);
      pod_store_queue_remove (store, one);
    }
}

void
pod_downloader_resume_all (PodDownloader *self)
{
  PodQuery query = { .downloads = TRUE };
  g_autoptr (GPtrArray) all = pod_store_episodes (pod_store_get_default (), &query);

  for (guint i = 0; i < all->len; i++)
    {
      PodEpisode *e = g_ptr_array_index (all, i);

      if (e->download == POD_DOWNLOAD_QUEUED || e->download == POD_DOWNLOAD_RUNNING)
        {
          /* as it was asked for: auto downloads too keep to the user's network rules for downloads; not asked about
           * again, it waits for a network it may use */
          e->download = POD_DOWNLOAD_NONE;
          add (self, e, FALSE, TRUE);
        }
    }
}
