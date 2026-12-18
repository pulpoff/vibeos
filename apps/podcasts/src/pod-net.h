/* pod-net: the app's HTTP, on one libsoup session: feeds, the directories' answers, chapters and pictures.
 *
 * A fetch follows up to ten redirects itself, so that it knows whether every one of them was permanent (301 or 308):
 * a feed moved for good is then kept under its new address, as podcast apps do. A feed is asked for conditionally
 * (If-None-Match, If-Modified-Since) when its last answer had validators; 304 comes back as such, with no body. */
#pragma once

#include <gio/gio.h>
#include <libsoup/soup.h>

G_BEGIN_DECLS

typedef struct {
  guint    status;            /* the last answer's: 200, 304, ... */
  char    *url;               /* where it ended */
  gboolean moved;             /* every redirect on the way was permanent (and there was one) */
  char    *etag, *last_modified, *content_type;
  GBytes  *body;              /* NULL for a 304 */
} PodFetch;

void        pod_fetch_free     (PodFetch *fetch);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (PodFetch, pod_fetch_free)

SoupSession *pod_net_session   (void);
/* the User-Agent the app sends */
const char  *pod_net_user_agent (void);

/* GET `url`, conditionally when `etag` or `last_modified` are given; at most `max_bytes` of body (0: 64 MiB).
 * An answer other than 2xx or 304 is an error (G_IO_ERROR, with the status in its message) */
void        pod_net_fetch      (const char *url, const char *etag, const char *last_modified, gsize max_bytes,
                                GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data);
PodFetch   *pod_net_fetch_finish (GAsyncResult *result, GError **error);

/* the file a picture is cached in (the cache's covers/, by a hash of its address), whether it is there yet or not */
char       *pod_net_image_path (const char *url);
/* the picture at `url` into its cache file (not again when it is there); the path, or NULL and `error` */
void        pod_net_cache_image (const char *url, GCancellable *cancellable, GAsyncReadyCallback callback,
                                 gpointer data);
char       *pod_net_cache_image_finish (GAsyncResult *result, GError **error);

G_END_DECLS
