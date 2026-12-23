/* pod-net: see pod-net.h */
#include "pod-net.h"
#include "pod-settings.h"

#include <glib/gstdio.h>
#include <string.h>

#define MAX_REDIRECTS 10
#define DEFAULT_MAX (64 * 1024 * 1024)
#define IMAGE_MAX (16 * 1024 * 1024)
#define TIMEOUT 30

void
pod_fetch_free (PodFetch *fetch)
{
  if (!fetch)
    return;
  g_free (fetch->url);
  g_free (fetch->etag);
  g_free (fetch->last_modified);
  g_free (fetch->content_type);
  g_free (fetch->charset);
  g_clear_pointer (&fetch->body, g_bytes_unref);
  g_free (fetch);
}

const char *
pod_net_user_agent (void)
{
  /* no web address in it: with "(+https://...)" some firewalls (www.npr.org's) dropped the connection unanswered */
  return "VibeOS-Podcasts/" POD_VERSION;
}

SoupSession *
pod_net_session (void)
{
  static SoupSession *session;

  if (!session)
    {
      const char *env = g_getenv ("POD_NET_TIMEOUT");
      guint timeout = env && *env ? (guint) g_ascii_strtoull (env, NULL, 10) : 0;

      session = soup_session_new_with_options ("user-agent", pod_net_user_agent (), "timeout",
                                               timeout ? timeout : TIMEOUT, "idle-timeout", 30,
                                               "max-conns-per-host", 4, NULL);
      /* gzip, deflate (and brotli where libsoup has it): libsoup 3 has it from the start, made sure of here */
      if (!soup_session_has_feature (session, SOUP_TYPE_CONTENT_DECODER))
        soup_session_add_feature_by_type (session, SOUP_TYPE_CONTENT_DECODER);
    }
  return session;
}

/* ---- a fetch ---------------------------------------------------------------------------------------------------- */

typedef struct {
  char    *url, *etag, *last_modified;
  gsize    max;
  guint    hops;
  gboolean all_permanent;
  gboolean retried;             /* asked again once after a broken connection */
  gboolean upgraded;            /* asked again over https */
  GError  *http_error;          /* what the http:// address gave before that */
  PodFetchProgress progress;
  gpointer progress_data;
  SoupMessage *msg;
  GInputStream *stream;
  GByteArray *body;
  goffset  total;
} Fetch;

static void
fetch_free (gpointer data)
{
  Fetch *f = data;

  g_free (f->url);
  g_free (f->etag);
  g_free (f->last_modified);
  g_clear_error (&f->http_error);
  g_clear_object (&f->msg);
  g_clear_object (&f->stream);
  if (f->body)
    g_byte_array_unref (f->body);
  g_free (f);
}

static void send_one (GTask *task);

static PodFetch *
fetch_result (Fetch *f, guint status)
{
  PodFetch *r = g_new0 (PodFetch, 1);
  SoupMessageHeaders *h = soup_message_get_response_headers (f->msg);
  g_autoptr (GHashTable) params = NULL;
  const char *type = soup_message_headers_get_content_type (h, &params);
  const char *charset = params ? g_hash_table_lookup (params, "charset") : NULL;

  r->status = status;
  r->url = g_strdup (f->url);
  r->moved = f->hops > 0 && f->all_permanent;
  r->etag = g_strdup (soup_message_headers_get_one (h, "ETag"));
  r->last_modified = g_strdup (soup_message_headers_get_one (h, "Last-Modified"));
  r->content_type = g_strdup (type);
  r->charset = charset && *charset ? g_ascii_strdown (charset, -1) : NULL;
  return r;
}

static void
fetch_progress (GTask *task, Fetch *f)
{
  if (f->progress && !g_cancellable_is_cancelled (g_task_get_cancellable (task)))
    f->progress (f->body ? f->body->len : 0, f->total, f->progress_data);
}

/* `error` returned, or the http:// address's when https:// was only tried in its place */
static void
fetch_fail (GTask *task, GError *error)
{
  Fetch *f = g_task_get_task_data (task);

  if (f->http_error && !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    {
      g_error_free (error);
      error = g_steal_pointer (&f->http_error);
    }
  g_task_return_error (task, error);
  g_object_unref (task);
}

static gboolean
broken_connection (const GError *error)
{
  return g_error_matches (error, G_IO_ERROR, G_IO_ERROR_PARTIAL_INPUT)
         || g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CONNECTION_CLOSED)
         || g_error_matches (error, G_IO_ERROR, G_IO_ERROR_BROKEN_PIPE);
}

/* the error of a request that may go better asked again: TRUE when it is asked again */
static gboolean
fetch_again (GTask *task, const GError *error, gboolean nowhere)
{
  Fetch *f = g_task_get_task_data (task);

  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return FALSE;
  /* a kept-alive connection the server had closed: once more, on a new one */
  if (!nowhere && broken_connection (error) && !f->retried && !(f->body && f->body->len))
    {
      f->retried = TRUE;
      send_one (task);
      return TRUE;
    }
  /* plain http that went nowhere: the same address over https */
  if (!f->upgraded && g_str_has_prefix (f->url, "http://")
      && (nowhere || broken_connection (error) || g_error_matches (error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT)
          || g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CONNECTION_REFUSED)))
    {
      char *https = g_strconcat ("https://", f->url + strlen ("http://"), NULL);

      g_debug ("%s: %s; asked over https", f->url, error->message);
      f->upgraded = TRUE;
      f->retried = FALSE;
      f->http_error = g_error_copy (error);
      g_free (f->url);
      f->url = https;
      /* found there: moved there, as a permanent redirect would have said */
      f->hops++;
      if (f->body)
        g_byte_array_set_size (f->body, 0);
      send_one (task);
      return TRUE;
    }
  return FALSE;
}

static void
on_read (GObject *source, GAsyncResult *result, gpointer data)
{
  GTask *task = data;
  Fetch *f = g_task_get_task_data (task);
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) chunk = g_input_stream_read_bytes_finish (G_INPUT_STREAM (source), result, &error);
  PodFetch *r;

  if (!chunk)
    {
      fetch_fail (task, g_steal_pointer (&error));
      return;
    }
  if (g_bytes_get_size (chunk))
    {
      if (f->body->len + g_bytes_get_size (chunk) > f->max)
        {
          fetch_fail (task, g_error_new (G_IO_ERROR, G_IO_ERROR_MESSAGE_TOO_LARGE, "%s is larger than %" G_GSIZE_FORMAT
                                         " MB", f->url, f->max / (1024 * 1024)));
          return;
        }
      g_byte_array_append (f->body, g_bytes_get_data (chunk, NULL), g_bytes_get_size (chunk));
      fetch_progress (task, f);
      g_input_stream_read_bytes_async (f->stream, 65536, G_PRIORITY_DEFAULT, g_task_get_cancellable (task), on_read,
                                       task);
      return;
    }
  r = fetch_result (f, soup_message_get_status (f->msg));
  r->body = g_byte_array_free_to_bytes (g_steal_pointer (&f->body));
  g_clear_error (&f->http_error);
  g_task_return_pointer (task, r, (GDestroyNotify) pod_fetch_free);
  g_object_unref (task);
}

static void
on_sent (GObject *source, GAsyncResult *result, gpointer data)
{
  GTask *task = data;
  Fetch *f = g_task_get_task_data (task);
  g_autoptr (GError) error = NULL;
  g_autoptr (GInputStream) stream = soup_session_send_finish (SOUP_SESSION (source), result, &error);
  SoupMessageHeaders *headers;
  guint status;

  if (!stream)
    {
      if (!fetch_again (task, error, FALSE))
        fetch_fail (task, g_steal_pointer (&error));
      return;
    }
  status = soup_message_get_status (f->msg);
  headers = soup_message_get_response_headers (f->msg);
  if (SOUP_STATUS_IS_REDIRECTION (status) && status != SOUP_STATUS_NOT_MODIFIED)
    {
      const char *location = soup_message_headers_get_one (headers, "Location");
      g_autoptr (GUri) base = g_uri_parse (f->url, G_URI_FLAGS_NONE, NULL);
      g_autoptr (GUri) next = base && location ? g_uri_parse_relative (base, location, G_URI_FLAGS_NONE, NULL) : NULL;

      g_input_stream_close (stream, NULL, NULL);
      if (!next || f->hops + 1 > MAX_REDIRECTS)
        {
          g_autoptr (GError) nowhere = g_error_new (G_IO_ERROR, next ? G_IO_ERROR_TOO_MANY_LINKS
                                                                     : G_IO_ERROR_INVALID_DATA, "%s: %s", f->url,
                                                    next ? "too many redirects" : "a redirect to nowhere");

          if (!next && fetch_again (task, nowhere, TRUE))
            return;
          fetch_fail (task, g_steal_pointer (&nowhere));
          return;
        }
      f->hops++;
      if (status != SOUP_STATUS_MOVED_PERMANENTLY && status != SOUP_STATUS_PERMANENT_REDIRECT)
        f->all_permanent = FALSE;
      g_free (f->url);
      f->url = g_uri_to_string (next);
      f->retried = FALSE;
      send_one (task);
      return;
    }
  if (status == SOUP_STATUS_NOT_MODIFIED)
    {
      g_clear_error (&f->http_error);
      g_task_return_pointer (task, fetch_result (f, status), (GDestroyNotify) pod_fetch_free);
      g_object_unref (task);
      return;
    }
  if (!SOUP_STATUS_IS_SUCCESSFUL (status))
    {
      const char *reason = soup_message_get_reason_phrase (f->msg);

      g_input_stream_close (stream, NULL, NULL);
      /* an answer from the server, which says more than the http:// address's silence */
      g_clear_error (&f->http_error);
      fetch_fail (task, g_error_new (G_IO_ERROR,
                                     status == SOUP_STATUS_NOT_FOUND || status == SOUP_STATUS_GONE
                                       ? G_IO_ERROR_NOT_FOUND
                                     : status == SOUP_STATUS_UNAUTHORIZED || status == SOUP_STATUS_FORBIDDEN
                                       ? G_IO_ERROR_PERMISSION_DENIED
                                       : G_IO_ERROR_FAILED,
                                     "HTTP %u %s", status, reason ? reason : ""));
      return;
    }
  /* the length when it is the body's own (a compressed answer's is not) */
  f->total = soup_message_headers_get_one (headers, "Content-Encoding")
               ? -1 : soup_message_headers_get_content_length (headers);
  if (f->total <= 0)
    f->total = -1;
  f->stream = g_steal_pointer (&stream);
  if (f->body)
    g_byte_array_unref (f->body);
  f->body = g_byte_array_new ();
  fetch_progress (task, f);
  g_input_stream_read_bytes_async (f->stream, 65536, G_PRIORITY_DEFAULT, g_task_get_cancellable (task), on_read, task);
}

static void
send_one (GTask *task)
{
  Fetch *f = g_task_get_task_data (task);
  SoupMessageHeaders *h;

  g_clear_object (&f->msg);
  f->msg = soup_message_new (SOUP_METHOD_GET, f->url);
  if (!f->msg)
    {
      fetch_fail (task, g_error_new (G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "%s is no web address", f->url));
      return;
    }
  soup_message_add_flags (f->msg, SOUP_MESSAGE_NO_REDIRECT);
  /* asked again after a broken connection: on a new one */
  if (f->retried)
    soup_message_add_flags (f->msg, SOUP_MESSAGE_NEW_CONNECTION);
  h = soup_message_get_request_headers (f->msg);
  /* the validators belong to the address asked for first: not sent on to another */
  if (!f->hops)
    {
      if (f->etag && *f->etag)
        soup_message_headers_replace (h, "If-None-Match", f->etag);
      if (f->last_modified && *f->last_modified)
        soup_message_headers_replace (h, "If-Modified-Since", f->last_modified);
    }
  soup_session_send_async (pod_net_session (), f->msg, G_PRIORITY_DEFAULT, g_task_get_cancellable (task), on_sent,
                           task);
}

void
pod_net_fetch_full (const char *url, const char *etag, const char *last_modified, gsize max_bytes,
                    PodFetchProgress progress, gpointer progress_data, GCancellable *cancellable,
                    GAsyncReadyCallback callback, gpointer data)
{
  GTask *task = g_task_new (NULL, cancellable, callback, data);
  Fetch *f = g_new0 (Fetch, 1);

  f->url = g_strdup (url);
  f->etag = g_strdup (etag);
  f->last_modified = g_strdup (last_modified);
  f->max = max_bytes ? max_bytes : DEFAULT_MAX;
  f->all_permanent = TRUE;
  f->total = -1;
  f->progress = progress;
  f->progress_data = progress_data;
  g_task_set_task_data (task, f, fetch_free);
  g_task_set_source_tag (task, pod_net_fetch);
  send_one (task);
}

guint
pod_net_error_status (const GError *error)
{
  guint64 status;
  char *end;

  if (!error || error->domain != G_IO_ERROR || !g_str_has_prefix (error->message, "HTTP "))
    return 0;
  status = g_ascii_strtoull (error->message + strlen ("HTTP "), &end, 10);
  return end != error->message + strlen ("HTTP ") && status >= 100 && status < 1000 ? (guint) status : 0;
}

void
pod_net_fetch (const char *url, const char *etag, const char *last_modified, gsize max_bytes,
               GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data)
{
  pod_net_fetch_full (url, etag, last_modified, max_bytes, NULL, NULL, cancellable, callback, data);
}

PodFetch *
pod_net_fetch_finish (GAsyncResult *result, GError **error)
{
  return g_task_propagate_pointer (G_TASK (result), error);
}

/* ---- pictures --------------------------------------------------------------------------------------------------- */

char *
pod_net_image_path (const char *url)
{
  static char *dir;
  g_autofree char *hash = g_compute_checksum_for_string (G_CHECKSUM_SHA1, url, -1);

  if (!dir || !g_file_test (dir, G_FILE_TEST_IS_DIR))
    {
      g_free (dir);
      dir = g_build_filename (pod_cache_dir (), "covers", NULL);
      g_mkdir_with_parents (dir, 0700);
    }
  return g_build_filename (dir, hash, NULL);
}

typedef struct {
  char   *path;
  GBytes *body;
} ImageWrite;

static void
image_write_free (gpointer data)
{
  ImageWrite *w = data;

  g_free (w->path);
  g_bytes_unref (w->body);
  g_free (w);
}

/* written (a picture may be megabytes) off the window's thread */
static void
image_write_in_thread (GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  ImageWrite *w = data;
  g_autofree char *part = g_strconcat (w->path, ".part", NULL);
  GError *error = NULL;

  if (!g_file_set_contents (part, g_bytes_get_data (w->body, NULL), g_bytes_get_size (w->body), &error)
      || g_rename (part, w->path) != 0)
    {
      g_unlink (part);
      g_task_return_error (task, error ? error : g_error_new_literal (G_IO_ERROR, G_IO_ERROR_FAILED, "not written"));
    }
  else
    g_task_return_pointer (task, g_strdup (w->path), g_free);
}

static void
on_image_written (GObject *source, GAsyncResult *result, gpointer data)
{
  GTask *task = data;
  GError *error = NULL;
  char *path = g_task_propagate_pointer (G_TASK (result), &error);

  if (path)
    g_task_return_pointer (task, path, g_free);
  else
    g_task_return_error (task, error);
  g_object_unref (task);
}

static void
on_image (GObject *source, GAsyncResult *result, gpointer data)
{
  GTask *task = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (PodFetch) fetch = pod_net_fetch_finish (result, &error);
  ImageWrite *w;
  GTask *write;

  if (!fetch || !fetch->body)
    {
      g_task_return_error (task, error ? g_steal_pointer (&error)
                                       : g_error_new_literal (G_IO_ERROR, G_IO_ERROR_FAILED, "no picture"));
      g_object_unref (task);
      return;
    }
  w = g_new0 (ImageWrite, 1);
  w->path = g_strdup (g_task_get_task_data (task));
  w->body = g_bytes_ref (fetch->body);
  /* not cancelled: a picture fetched is kept */
  write = g_task_new (NULL, NULL, on_image_written, task);
  g_task_set_task_data (write, w, image_write_free);
  g_task_run_in_thread (write, image_write_in_thread);
  g_object_unref (write);
}

void
pod_net_cache_image (const char *url, GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data)
{
  GTask *task = g_task_new (NULL, cancellable, callback, data);
  char *path;

  if (!url || !*url)
    {
      g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "no picture");
      g_object_unref (task);
      return;
    }
  path = pod_net_image_path (url);
  g_task_set_task_data (task, path, g_free);
  if (g_file_test (path, G_FILE_TEST_EXISTS))
    {
      g_task_return_pointer (task, g_strdup (path), g_free);
      g_object_unref (task);
      return;
    }
  /* a local file (a test's, a folder's cover) is its own cache */
  if (g_str_has_prefix (url, "file://"))
    {
      g_autofree char *local = g_filename_from_uri (url, NULL, NULL);

      g_task_return_pointer (task, g_steal_pointer (&local), g_free);
      g_object_unref (task);
      return;
    }
  if (!pod_settings_net_allowed (POD_NET_IMAGES))
    {
      g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_NETWORK_UNREACHABLE, "not over mobile data");
      g_object_unref (task);
      return;
    }
  pod_net_fetch (url, NULL, NULL, IMAGE_MAX, cancellable, on_image, task);
}

char *
pod_net_cache_image_finish (GAsyncResult *result, GError **error)
{
  return g_task_propagate_pointer (G_TASK (result), error);
}
