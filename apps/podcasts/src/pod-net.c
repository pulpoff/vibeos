/* pod-net: see pod-net.h */
#include "pod-net.h"
#include "pod-settings.h"

#include <glib/gstdio.h>
#include <string.h>

#define MAX_REDIRECTS 10
#define DEFAULT_MAX (64 * 1024 * 1024)
#define IMAGE_MAX (16 * 1024 * 1024)

void
pod_fetch_free (PodFetch *fetch)
{
  if (!fetch)
    return;
  g_free (fetch->url);
  g_free (fetch->etag);
  g_free (fetch->last_modified);
  g_free (fetch->content_type);
  g_clear_pointer (&fetch->body, g_bytes_unref);
  g_free (fetch);
}

const char *
pod_net_user_agent (void)
{
  return "VibeOS-Podcasts/" POD_VERSION " (+https://vibeos.top)";
}

SoupSession *
pod_net_session (void)
{
  static SoupSession *session;

  if (!session)
    session = soup_session_new_with_options ("user-agent", pod_net_user_agent (), "timeout", 60,
                                             "idle-timeout", 30, "max-conns-per-host", 4, NULL);
  return session;
}

/* ---- a fetch ---------------------------------------------------------------------------------------------------- */

typedef struct {
  char    *url, *etag, *last_modified;
  gsize    max;
  guint    hops;
  gboolean all_permanent;
  SoupMessage *msg;
  GInputStream *stream;
  GByteArray *body;
} Fetch;

static void
fetch_free (gpointer data)
{
  Fetch *f = data;

  g_free (f->url);
  g_free (f->etag);
  g_free (f->last_modified);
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
  const char *type = soup_message_headers_get_content_type (h, NULL);

  r->status = status;
  r->url = g_strdup (f->url);
  r->moved = f->hops > 0 && f->all_permanent;
  r->etag = g_strdup (soup_message_headers_get_one (h, "ETag"));
  r->last_modified = g_strdup (soup_message_headers_get_one (h, "Last-Modified"));
  r->content_type = g_strdup (type);
  return r;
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
      g_task_return_error (task, g_steal_pointer (&error));
      g_object_unref (task);
      return;
    }
  if (g_bytes_get_size (chunk))
    {
      if (f->body->len + g_bytes_get_size (chunk) > f->max)
        {
          g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_MESSAGE_TOO_LARGE, "%s is too large", f->url);
          g_object_unref (task);
          return;
        }
      g_byte_array_append (f->body, g_bytes_get_data (chunk, NULL), g_bytes_get_size (chunk));
      g_input_stream_read_bytes_async (f->stream, 65536, G_PRIORITY_DEFAULT, g_task_get_cancellable (task), on_read,
                                       task);
      return;
    }
  r = fetch_result (f, soup_message_get_status (f->msg));
  r->body = g_byte_array_free_to_bytes (g_steal_pointer (&f->body));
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
  guint status;

  if (!stream)
    {
      g_task_return_error (task, g_steal_pointer (&error));
      g_object_unref (task);
      return;
    }
  status = soup_message_get_status (f->msg);
  if (SOUP_STATUS_IS_REDIRECTION (status) && status != SOUP_STATUS_NOT_MODIFIED)
    {
      const char *location = soup_message_headers_get_one (soup_message_get_response_headers (f->msg), "Location");
      g_autoptr (GUri) base = g_uri_parse (f->url, G_URI_FLAGS_NONE, NULL);
      g_autoptr (GUri) next = base && location ? g_uri_parse_relative (base, location, G_URI_FLAGS_NONE, NULL) : NULL;

      if (!next || ++f->hops > MAX_REDIRECTS)
        {
          g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_FAILED, "%s: %s", f->url,
                                   next ? "too many redirects" : "a redirect to nowhere");
          g_object_unref (task);
          return;
        }
      if (status != SOUP_STATUS_MOVED_PERMANENTLY && status != SOUP_STATUS_PERMANENT_REDIRECT)
        f->all_permanent = FALSE;
      g_free (f->url);
      f->url = g_uri_to_string (next);
      g_input_stream_close (stream, NULL, NULL);
      send_one (task);
      return;
    }
  if (status == SOUP_STATUS_NOT_MODIFIED)
    {
      g_task_return_pointer (task, fetch_result (f, status), (GDestroyNotify) pod_fetch_free);
      g_object_unref (task);
      return;
    }
  if (!SOUP_STATUS_IS_SUCCESSFUL (status))
    {
      const char *reason = soup_message_get_reason_phrase (f->msg);

      g_task_return_new_error (task, G_IO_ERROR,
                               status == SOUP_STATUS_NOT_FOUND ? G_IO_ERROR_NOT_FOUND
                               : status == SOUP_STATUS_UNAUTHORIZED || status == SOUP_STATUS_FORBIDDEN
                                 ? G_IO_ERROR_PERMISSION_DENIED : G_IO_ERROR_FAILED,
                               "HTTP %u %s", status, reason ? reason : "");
      g_object_unref (task);
      return;
    }
  f->stream = g_steal_pointer (&stream);
  f->body = g_byte_array_new ();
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
      g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "%s is no web address", f->url);
      g_object_unref (task);
      return;
    }
  soup_message_add_flags (f->msg, SOUP_MESSAGE_NO_REDIRECT);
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
pod_net_fetch (const char *url, const char *etag, const char *last_modified, gsize max_bytes,
               GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data)
{
  GTask *task = g_task_new (NULL, cancellable, callback, data);
  Fetch *f = g_new0 (Fetch, 1);

  f->url = g_strdup (url);
  f->etag = g_strdup (etag);
  f->last_modified = g_strdup (last_modified);
  f->max = max_bytes ? max_bytes : DEFAULT_MAX;
  f->all_permanent = TRUE;
  g_task_set_task_data (task, f, fetch_free);
  g_task_set_source_tag (task, pod_net_fetch);
  send_one (task);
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
  g_autofree char *hash = g_compute_checksum_for_string (G_CHECKSUM_SHA1, url, -1);
  g_autofree char *dir = g_build_filename (pod_cache_dir (), "covers", NULL);

  g_mkdir_with_parents (dir, 0700);
  return g_build_filename (dir, hash, NULL);
}

static void
on_image (GObject *source, GAsyncResult *result, gpointer data)
{
  GTask *task = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (PodFetch) fetch = pod_net_fetch_finish (result, &error);
  const char *path = g_task_get_task_data (task);
  g_autofree char *part = NULL;

  if (!fetch || !fetch->body)
    {
      g_task_return_error (task, error ? g_steal_pointer (&error)
                                       : g_error_new_literal (G_IO_ERROR, G_IO_ERROR_FAILED, "no picture"));
      g_object_unref (task);
      return;
    }
  part = g_strconcat (path, ".part", NULL);
  if (!g_file_set_contents (part, g_bytes_get_data (fetch->body, NULL), g_bytes_get_size (fetch->body), &error)
      || g_rename (part, path) != 0)
    {
      g_unlink (part);
      g_task_return_error (task, error ? g_steal_pointer (&error)
                                       : g_error_new_literal (G_IO_ERROR, G_IO_ERROR_FAILED, "not written"));
    }
  else
    g_task_return_pointer (task, g_strdup (path), g_free);
  g_object_unref (task);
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
