/* pod-store: the podcasts, their episodes, the queue and what was played, in one SQLite database
 * (pod_data_dir ()/podcasts.db).
 *
 * Podcasts and episodes are objects, PodFeed and PodEpisode, one per row for as long as anything holds it: a list
 * and the player showing the same episode hold the same object, and a change made through the store (the position,
 * played, the queue, a download's state) emits its "changed" once, so every view of it follows; a download's
 * progress emits "progress-changed" alone. A change that can move episodes in or out of a list (something new,
 * played, queued, deleted) also emits the store's "episodes-changed", "feeds-changed" or "queue-changed", once per
 * turn of the main loop, for the lists to ask again.
 *
 * An episode's state is new (in the inbox), unplayed or played; one with a position and not played is in progress.
 * Played time is counted per day and episode (pod_store_add_played), for the statistics. */
#pragma once

#include <gio/gio.h>

#include "pod-feed.h"

G_BEGIN_DECLS

typedef enum {
  POD_STATE_NEW,          /* in the inbox */
  POD_STATE_UNPLAYED,
  POD_STATE_PLAYED,
} PodState;

typedef enum {
  POD_DOWNLOAD_NONE,
  POD_DOWNLOAD_QUEUED,
  POD_DOWNLOAD_RUNNING,
  POD_DOWNLOAD_DONE,
  POD_DOWNLOAD_FAILED,
} PodDownloadState;

/* ---- a podcast ---- */

#define POD_TYPE_FEED (pod_feed_get_type ())
G_DECLARE_FINAL_TYPE (PodFeed, pod_feed, POD, FEED, GObject)

struct _PodFeed {
  GObject parent_instance;
  gint64  id;
  char   *url, *title, *custom_title, *author, *description, *link, *image, *language, *type;
  char   *funding;              /* JSON: [{"url": ..., "text": ...}] */
  gint64  added, last_update;   /* Unix seconds */
  char   *error;                /* the last refresh's failure, NULL when it went well */
  char   *etag, *last_modified;
  /* its own settings: -1 the app's */
  int     auto_download, auto_delete;
  gboolean keep_updated, to_inbox, complete;
  int     skip_intro, skip_outro;       /* seconds */
  double  speed;                /* 0: the app's */
  int     episode_sort;         /* PodSort */
  guint   episode_filter;       /* PodFilter bits */
  /* counted when it is read */
  guint   n_episodes, n_new, n_unplayed, n_downloaded;
  gint64  newest;               /* the newest episode's date */
  gint64  played_ms;            /* time played of its episodes */
};

/* its title as shown: the user's own, or the feed's */
const char *pod_feed_get_title (PodFeed *feed);

/* ---- an episode ---- */

#define POD_TYPE_EPISODE (pod_episode_get_type ())
G_DECLARE_FINAL_TYPE (PodEpisode, pod_episode, POD, EPISODE, GObject)

struct _PodEpisode {
  GObject parent_instance;
  gint64  id, feed_id;
  char   *guid, *title, *link, *description, *url, *mime, *image;
  char   *chapters_url, *chapters_type, *transcript_url, *transcript_type, *episode_type;
  char   *chapters;             /* JSON of the chapters known (the feed's, or fetched), NULL */
  gint64  size, pub_date, duration_ms, added;
  int     season, number;
  PodState state;
  gint64  position_ms, last_played, completed, played_ms;
  gboolean favorite;
  char   *file;                 /* the download, when there is one */
  gint64  downloaded;           /* its bytes on disk */
  PodDownloadState download;
  char   *download_error;
  /* from its podcast */
  char   *feed_title, *feed_image;
  /* not kept: whether it is queued (the store keeps it current), how far its download is (0 to 1) */
  gboolean in_queue;
  double  progress;
};

/* the picture to show: its own, else its podcast's */
const char *pod_episode_get_image (PodEpisode *episode);
gboolean    pod_episode_is_downloaded (PodEpisode *episode);
gboolean    pod_episode_in_progress (PodEpisode *episode);
gboolean    pod_episode_is_video (PodEpisode *episode);

/* ---- the lists ---- */

typedef enum {
  POD_SORT_DATE_NEW,
  POD_SORT_DATE_OLD,
  POD_SORT_TITLE_AZ,
  POD_SORT_TITLE_ZA,
  POD_SORT_DURATION_SHORT,
  POD_SORT_DURATION_LONG,
  POD_SORT_PODCAST,             /* by podcast, then newest */
  POD_SORT_RANDOM,
  POD_SORT_SMART_SHUFFLE,       /* the queue's: podcasts taking turns, each newest first */
  POD_SORT_SIZE_LARGE,
} PodSort;

typedef enum {
  POD_FILTER_UNPLAYED    = 1 << 0,
  POD_FILTER_PLAYED      = 1 << 1,
  POD_FILTER_PAUSED      = 1 << 2,      /* in progress */
  POD_FILTER_DOWNLOADED  = 1 << 3,
  POD_FILTER_NOT_DOWNLOADED = 1 << 4,
  POD_FILTER_QUEUED      = 1 << 5,
  POD_FILTER_NOT_QUEUED  = 1 << 6,
  POD_FILTER_FAVORITE    = 1 << 7,
  POD_FILTER_NEW         = 1 << 8,
  POD_FILTER_HAS_MEDIA   = 1 << 9,
} PodFilter;

/* what pod_store_episodes lists */
typedef struct {
  gint64    feed_id;            /* one podcast's, or 0 for all */
  guint     filter;             /* PodFilter bits: each set bit narrows the list (unplayed with played: both) */
  PodSort   sort;
  gboolean  history;            /* played lately, the latest first (sort ignored) */
  gboolean  downloads;          /* downloaded, or being or failing to be (sort ignored: the latest first) */
  gboolean  queue;              /* the queue, in its order (filter and sort ignored) */
  const char *search;           /* titles and show notes containing it */
  guint     limit;              /* 0: all */
} PodQuery;

#define POD_TYPE_STORE (pod_store_get_type ())
G_DECLARE_FINAL_TYPE (PodStore, pod_store, POD, STORE, GObject)

/* the app's store, opened on first use (pod_data_dir ()/podcasts.db) */
PodStore   *pod_store_get_default  (void);
/* a store on `path` (":memory:" for one that is not kept): the tests' */
PodStore   *pod_store_new          (const char *path, GError **error);
void        pod_store_set_default  (PodStore *store);

/* ---- podcasts ---- */

/* the subscriptions, ordered by `sort` (vibeos.Podcasts.SubscriptionsSort's value) */
GPtrArray  *pod_store_feeds        (PodStore *self, int sort);
PodFeed    *pod_store_feed         (PodStore *self, gint64 id);
PodFeed    *pod_store_feed_by_url  (PodStore *self, const char *url);
/* a podcast added from what its feed gave at `url`, its episodes with it: the newest in the inbox, the others
 * unplayed. Returns its id (the one there was, when the address is subscribed to already) */
gint64      pod_store_add_feed     (PodStore *self, const char *url, PodParsed *parsed);
/* the podcast at `url` alone, without its details or episodes (pod_store_merge_feed_async's first merge adds them):
 * its id, the one there was when the address is subscribed to already, 0 when it could not be added */
gint64      pod_store_add_feed_row (PodStore *self, const char *url);
/* a refresh's result merged in: the podcast's details, the episodes known updated (found by guid, else by their
 * enclosure's address, else by title and date) and the new ones added, in the inbox when the podcast sends them
 * there. Episodes no longer in the feed stay. `new_ids` (may be NULL) gets the new episodes' ids. */
void        pod_store_merge_feed   (PodStore *self, gint64 feed_id, PodParsed *parsed, gboolean first,
                                    GArray *new_ids);
/* the same a slice at a time (about 30 ms each, below the window's redrawing in the main loop but one at least
 * every 100 ms, each slice its own transaction), for a feed of thousands of episodes: the window goes on meanwhile. The podcast's details are in at
 * once; its "changed" and the store's signals come at the end. `parsed` is held (pod_parsed_ref) until then.
 * `progress` (may be NULL) gets the items done after each slice. It fails with G_IO_ERROR_BUSY while another merge
 * of the podcast goes on, and with G_IO_ERROR_NOT_FOUND when the podcast is removed meanwhile (it stops there). */
typedef void (*PodMergeProgress) (guint done, guint total, gpointer data);
void        pod_store_merge_feed_async (PodStore *self, gint64 feed_id, PodParsed *parsed, gboolean first,
                                        PodMergeProgress progress, gpointer progress_data,
                                        GAsyncReadyCallback callback, gpointer data);
/* `new_ids` (may be NULL): the new episodes' ids */
gboolean    pod_store_merge_feed_finish (PodStore *self, GAsyncResult *result, GArray **new_ids, GError **error);
/* a merge of the podcast's episodes goes on */
gboolean    pod_store_feed_merging (PodStore *self, gint64 feed_id);
/* the refresh's bookkeeping: when, how (an error, or NULL), the validators for the next conditional request */
void        pod_store_feed_refreshed (PodStore *self, gint64 feed_id, const char *error, const char *etag,
                                      const char *last_modified);
void        pod_store_feed_set_url (PodStore *self, gint64 feed_id, const char *url);
/* a podcast and its episodes gone (their downloads are the caller's to delete first) */
void        pod_store_remove_feed  (PodStore *self, gint64 feed_id);
/* its own settings and title, as in `feed` (the caller changed them on the object) */
void        pod_store_save_feed_settings (PodStore *self, PodFeed *feed);

/* ---- episodes ---- */

GPtrArray  *pod_store_episodes     (PodStore *self, const PodQuery *query);
PodEpisode *pod_store_episode      (PodStore *self, gint64 id);
/* `n` episodes picked at random among the unplayed ones (the home screen's surprise) */
GPtrArray  *pod_store_random       (PodStore *self, guint n, guint32 seed);
/* the podcasts played most, most first */
GPtrArray  *pod_store_classics     (PodStore *self, guint n);
guint       pod_store_count        (PodStore *self, const PodQuery *query);

void        pod_store_set_state    (PodStore *self, PodEpisode *episode, PodState state);
/* many at once: one change of the lists */
void        pod_store_set_states   (PodStore *self, GPtrArray *episodes, PodState state);
/* the inbox emptied: its episodes unplayed (of one podcast, or 0 for all) */
void        pod_store_clear_inbox  (PodStore *self, gint64 feed_id);
/* every episode of a podcast played */
void        pod_store_mark_all_played (PodStore *self, gint64 feed_id);
void        pod_store_set_position (PodStore *self, PodEpisode *episode, gint64 position_ms, gboolean played_now);
void        pod_store_set_duration (PodStore *self, PodEpisode *episode, gint64 duration_ms);
void        pod_store_set_favorite (PodStore *self, PodEpisode *episode, gboolean favorite);
void        pod_store_set_chapters (PodStore *self, PodEpisode *episode, const char *json);
/* played to its end: played, position 0, when */
void        pod_store_set_completed (PodStore *self, PodEpisode *episode);
/* the download's state; `file` and `bytes` once there is one, `error` when it failed */
void        pod_store_set_download (PodStore *self, PodEpisode *episode, PodDownloadState state, const char *file,
                                    gint64 bytes, const char *error);
/* how far a running download is, 0 to 1: the episode's "progress-changed" (not "changed": nothing else of it is
 * new), nothing written */
void        pod_store_set_progress (PodStore *self, PodEpisode *episode, double progress);
/* time listened, added to today's for the statistics */
void        pod_store_add_played   (PodStore *self, PodEpisode *episode, gint64 ms);
void        pod_store_clear_history (PodStore *self);

/* ---- the queue ---- */

GPtrArray  *pod_store_queue        (PodStore *self);
/* the episodes added where `position` says (`current`: the episode playing, for after-current), those queued already
 * staying where they are, then sorted if the queue keeps a sort (vibeos.Podcasts queue-keep-sorted) */
void        pod_store_queue_add    (PodStore *self, GPtrArray *episodes, int position, gint64 current);
void        pod_store_queue_remove (PodStore *self, GPtrArray *episodes);
/* the episode moved to `index` (0 the first) */
void        pod_store_queue_move   (PodStore *self, PodEpisode *episode, guint index);
void        pod_store_queue_clear  (PodStore *self);
void        pod_store_queue_sort   (PodStore *self, PodSort sort);
/* the one after `episode` (or the first, for NULL); NULL when none */
PodEpisode *pod_store_queue_next   (PodStore *self, PodEpisode *episode);

/* ---- statistics ---- */

typedef struct {
  gint64 feed_id;
  gint64 played_ms;             /* listened, from the days counted */
  guint  episodes_played;       /* of its episodes, played to the end */
  guint  episodes_started;
  gint64 downloaded_bytes;
  guint  downloaded;
} PodFeedStats;

/* per podcast, since `since` (Unix seconds; 0 all), the most listened first */
GArray     *pod_store_feed_stats   (PodStore *self, gint64 since);
/* listened per month, as (year * 100 + month, ms) pairs, oldest first */
GArray     *pod_store_month_stats  (PodStore *self);
/* the first day anything was counted (Unix seconds), 0 for none */
gint64      pod_store_stats_since  (PodStore *self);

/* ---- what the app keeps besides: the last refresh, a home section's seed ---- */

char       *pod_store_get_meta     (PodStore *self, const char *key);
void        pod_store_set_meta     (PodStore *self, const char *key, const char *value);

/* Signals: "feeds-changed" (), "episodes-changed" (), "queue-changed" (): once per main loop turn after changes.
 * PodFeed and PodEpisode: "changed" (); PodEpisode: "progress-changed" (), its download's progress alone */

G_END_DECLS
