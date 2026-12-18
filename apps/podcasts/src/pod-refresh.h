/* pod-refresh: podcasts asked for again, new ones subscribed to, and what follows a refresh.
 *
 * A refresh asks each podcast kept updated for its feed (conditionally: a 304 changes nothing), four at a time, reads
 * it on a worker thread and merges it into the store. A feed moved for good (every redirect permanent, or
 * itunes:new-feed-url) is kept under its new address. A paged feed's next pages are read when it is subscribed to
 * (up to POD_MAX_PAGES), not on later refreshes, which only ever add the newest.
 *
 * After a refresh, auto download: the new episodes of the podcasts that allow it (their own setting, else the app's
 * auto-download) are downloaded, newest first, while fewer than auto-download-limit episodes are downloaded,
 * deleting played ones (never favorites with keep-favorites) to make room. Then episode cleanup deletes played
 * episodes as episode-cleanup says. */
#pragma once

#include "pod-feed.h"
#include "pod-store.h"

G_BEGIN_DECLS

#define POD_MAX_PAGES 20

#define POD_TYPE_REFRESHER (pod_refresher_get_type ())
G_DECLARE_FINAL_TYPE (PodRefresher, pod_refresher, POD, REFRESHER, GObject)

PodRefresher *pod_refresher_get_default (void);

/* every podcast kept updated (`manual`: asked for by the user, which goes over mobile data whatever mobile-refresh
 * says) */
void      pod_refresher_refresh_all  (PodRefresher *self, gboolean manual);
void      pod_refresher_refresh_feed (PodRefresher *self, gint64 feed_id);
gboolean  pod_refresher_busy         (PodRefresher *self);
/* the update interval has passed since the last refresh (or there never was one), and there are podcasts */
gboolean  pod_refresher_due          (PodRefresher *self);

/* A feed read but not subscribed to: the preview before Subscribe. `url` is fetched, its pages followed; a web page
 * gives POD_FEED_ERROR_HTML and its feeds (pod_preview_finish's `found`, PodLink) for the user to choose from. A
 * feed that cannot be read is said in the log (a warning with its address and why). */
void       pod_preview        (const char *url, GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data);

typedef enum {
  POD_PREVIEW_CONNECTING,       /* a page of the feed asked for, no answer yet */
  POD_PREVIEW_LOADING,          /* it is coming: `bytes` of `total` (-1 unknown) */
  POD_PREVIEW_READING,          /* it came, and is being read */
} PodPreviewStage;

/* `page` counts from 1 (a feed in pages) */
typedef void (*PodPreviewProgress) (PodPreviewStage stage, guint page, gsize bytes, goffset total, gpointer data);
/* the same, `progress` called as it goes (never once `cancellable` is cancelled) */
void       pod_preview_full   (const char *url, GCancellable *cancellable, PodPreviewProgress progress,
                               gpointer progress_data, GAsyncReadyCallback callback, gpointer data);
/* the feed read, and the address it ended at (`final_url`, where a permanent redirect led) */
PodParsed *pod_preview_finish (GAsyncResult *result, char **final_url, GPtrArray **found, GError **error);
/* subscribes to what a preview read: the podcast's id (at once, the store's work on the main thread) */
gint64     pod_subscribe      (const char *url, PodParsed *parsed);
/* the same, its episodes put in a slice at a time (pod_store_merge_feed_async), the window going on meanwhile:
 * `progress` gets the episodes done of all. The podcast is in the library at once, with no last refresh until its
 * episodes are all in (a refresh after the app closed in between finishes it as a subscription). `parsed` is held
 * until then. A failure is said in the log too. */
void       pod_subscribe_async  (const char *url, PodParsed *parsed, PodMergeProgress progress,
                                 gpointer progress_data, GAsyncReadyCallback callback, gpointer data);
/* the podcast's id, or 0 and `error` */
gint64     pod_subscribe_finish (GAsyncResult *result, GError **error);

/* auto download and episode cleanup now, as after a refresh */
void       pod_auto_download  (void);
void       pod_cleanup        (void);

/* Signals: "started" (), "finished" (guint new_episodes), "feed-done" (gint64 feed_id, const char *error) */

G_END_DECLS
