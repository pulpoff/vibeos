/* pod-net: the app's HTTP, on one libsoup session: feeds, the directories' answers, chapters and pictures.
 *
 * A fetch follows up to ten redirects itself, so that it knows whether every one of them was permanent (301 or 308):
 * a feed moved for good is then kept under its new address, as podcast apps do. A feed is asked for conditionally
 * (If-None-Match, If-Modified-Since) when its last answer had validators; 304 comes back as such, with no body.
 *
 * A connection that broke before the answer came (a server closing a kept-alive connection as it was used again) is
 * asked again once. An http:// address whose server does not answer, refuses, breaks off or redirects to nowhere is
 * asked for again over https://, as many servers no longer answer plain http (the directories still list their old
 * addresses); when that works, the fetch counts as moved there for good. The error is then the http:// one.
 *
 * Every I/O step (connecting, each read) has 30 seconds (POD_NET_TIMEOUT, for the tests, sets other seconds). The
 * User-Agent is VibeOS-Podcasts/VERSION: with a web address in it, some servers' firewalls dropped the connection. */
#pragma once

#include <gio/gio.h>
#include <libsoup/soup.h>

G_BEGIN_DECLS

typedef struct {
  guint    status;            /* the last answer's: 200, 304, ... */
  char    *url;               /* where it ended */
  gboolean moved;             /* every redirect on the way was permanent (and there was one) */
  char    *etag, *last_modified, *content_type;
  char    *charset;           /* the Content-Type's charset, NULL when it names none */
  GBytes  *body;              /* NULL for a 304 */
} PodFetch;

/* the body so far (`received` bytes) of `total` (-1 unknown); 0 received when the answer's headers came */
typedef void (*PodFetchProgress) (gsize received, goffset total, gpointer data);

void        pod_fetch_free     (PodFetch *fetch);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (PodFetch, pod_fetch_free)

SoupSession *pod_net_session   (void);
/* the User-Agent the app sends */
const char  *pod_net_user_agent (void);

/* GET `url`, conditionally when `etag` or `last_modified` are given; at most `max_bytes` of body (0: 64 MiB).
 * An answer other than 2xx or 304 is an error (G_IO_ERROR, its message "HTTP <status> <reason>": NOT_FOUND for 404
 * and 410, PERMISSION_DENIED for 401 and 403, FAILED for the others); redirects that lead nowhere are
 * G_IO_ERROR_INVALID_DATA, too many of them TOO_MANY_LINKS, a body over `max_bytes` MESSAGE_TOO_LARGE */
void        pod_net_fetch      (const char *url, const char *etag, const char *last_modified, gsize max_bytes,
                                GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data);
PodFetch   *pod_net_fetch_finish (GAsyncResult *result, GError **error);
/* the HTTP status of a fetch's error that was the server's answer, 0 for another error */
guint       pod_net_error_status (const GError *error);
/* the same, `progress` called as the body comes (never once `cancellable` is cancelled) */
void        pod_net_fetch_full (const char *url, const char *etag, const char *last_modified, gsize max_bytes,
                                PodFetchProgress progress, gpointer progress_data, GCancellable *cancellable,
                                GAsyncReadyCallback callback, gpointer data);

/* the file a picture is cached in (the cache's covers/, by a hash of its address), whether it is there yet or not */
char       *pod_net_image_path (const char *url);
/* the picture at `url` into its cache file (not again when it is there); the path, or NULL and `error` */
void        pod_net_cache_image (const char *url, GCancellable *cancellable, GAsyncReadyCallback callback,
                                 gpointer data);
char       *pod_net_cache_image_finish (GAsyncResult *result, GError **error);

G_END_DECLS
