/* pod-refresh: see pod-refresh.h */
#include "pod-refresh.h"
#include "pod-download.h"
#include "pod-net.h"
#include "pod-settings.h"

#include <string.h>

#define PARALLEL 4

struct _PodRefresher {
  GObject parent_instance;
  GQueue  waiting;              /* feed ids, as gint64 * */
  guint   running;
  guint   new_episodes;
  gboolean active;
};

enum { STARTED, FINISHED, FEED_DONE, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE (PodRefresher, pod_refresher, G_TYPE_OBJECT)

static void
pod_refresher_class_init (PodRefresherClass *klass)
{
  signals[STARTED] = g_signal_new ("started", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                   G_TYPE_NONE, 0);
  signals[FINISHED] = g_signal_new ("finished", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                    G_TYPE_NONE, 1, G_TYPE_UINT);
  signals[FEED_DONE] = g_signal_new ("feed-done", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                     G_TYPE_NONE, 2, G_TYPE_INT64, G_TYPE_STRING);
}

static void
pod_refresher_init (PodRefresher *self)
{
  g_queue_init (&self->waiting);
}

PodRefresher *
pod_refresher_get_default (void)
{
  static PodRefresher *refresher;

  if (!refresher)
    refresher = g_object_new (POD_TYPE_REFRESHER, NULL);
  return refresher;
}

gboolean
pod_refresher_busy (PodRefresher *self)
{
  return self->active;
}

gboolean
pod_refresher_due (PodRefresher *self)
{
  guint hours = g_settings_get_uint (pod_settings (), "update-interval");
  g_autofree char *last = pod_store_get_meta (pod_store_get_default (), "last-refresh");
  g_autoptr (GPtrArray) feeds = pod_store_feeds (pod_store_get_default (), 0);
  gint64 now = g_get_real_time () / G_USEC_PER_SEC;

  if (!hours || !feeds->len)
    return FALSE;
  /* a few minutes early is on time: the timer that asks runs on the hour */
  return !last || now - g_ascii_strtoll (last, NULL, 10) >= (gint64) hours * 3600 - 300;
}

/* ---- reading a feed off the main thread ----------------------------------------------------------------------- */

typedef struct {
  GBytes *body;
  char   *url;
} ParseJob;

static void
parse_job_free (gpointer data)
{
  ParseJob *job = data;

  g_bytes_unref (job->body);
  g_free (job->url);
  g_free (job);
}

static void
parse_in_thread (GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  ParseJob *job = data;
  GError *error = NULL;
  gsize size;
  const char *bytes = g_bytes_get_data (job->body, &size);
  PodParsed *parsed = pod_feed_parse (bytes, size, job->url, &error);

  if (parsed)
    g_task_return_pointer (task, parsed, (GDestroyNotify) pod_parsed_free);
  else
    g_task_return_error (task, error);
}

static void
parse_async (GBytes *body, const char *url, GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data)
{
  GTask *task = g_task_new (NULL, cancellable, callback, data);
  ParseJob *job = g_new0 (ParseJob, 1);

  job->body = g_bytes_ref (body);
  job->url = g_strdup (url);
  g_task_set_task_data (task, job, parse_job_free);
  g_task_run_in_thread (task, parse_in_thread);
  g_object_unref (task);
}

/* ---- refreshing ------------------------------------------------------------------------------------------------- */

typedef struct {
  PodRefresher *owner;
  gint64        feed_id;
  char         *url, *etag, *last_modified, *final_url;
  gboolean      moved;
} Refresh;

static void
refresh_free (Refresh *r)
{
  g_free (r->url);
  g_free (r->etag);
  g_free (r->last_modified);
  g_free (r->final_url);
  g_free (r);
}

static void run_next (PodRefresher *self);

static void
refresh_done (Refresh *r, const char *error)
{
  PodRefresher *self = r->owner;

  g_signal_emit (self, signals[FEED_DONE], 0, r->feed_id, error);
  refresh_free (r);
  self->running--;
  run_next (self);
}

static void
on_parsed (GObject *source, GAsyncResult *result, gpointer data)
{
  Refresh *r = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (PodParsed) parsed = g_task_propagate_pointer (G_TASK (result), &error);
  PodStore *store = pod_store_get_default ();
  g_autoptr (GArray) new_ids = g_array_new (FALSE, FALSE, sizeof (gint64));
  g_autoptr (PodFeed) feed = pod_store_feed (store, r->feed_id);

  if (!feed)
    {
      /* removed meanwhile */
      refresh_done (r, NULL);
      return;
    }
  if (!parsed)
    {
      pod_store_feed_refreshed (store, r->feed_id, error->message, NULL, NULL);
      refresh_done (r, error->message);
      return;
    }
  pod_store_merge_feed (store, r->feed_id, parsed, FALSE, new_ids);
  r->owner->new_episodes += new_ids->len;
  /* moved for good: kept under the new address (unless another subscription has it) */
  if (r->moved && r->final_url && g_strcmp0 (r->final_url, feed->url))
    pod_store_feed_set_url (store, r->feed_id, r->final_url);
  else if (parsed->new_url && g_str_has_prefix (parsed->new_url, "http") && g_strcmp0 (parsed->new_url, feed->url))
    pod_store_feed_set_url (store, r->feed_id, parsed->new_url);
  pod_store_feed_refreshed (store, r->feed_id, NULL, r->etag, r->last_modified);
  refresh_done (r, NULL);
}

static void
on_fetched (GObject *source, GAsyncResult *result, gpointer data)
{
  Refresh *r = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (PodFetch) fetch = pod_net_fetch_finish (result, &error);
  PodStore *store = pod_store_get_default ();

  if (!fetch)
    {
      pod_store_feed_refreshed (store, r->feed_id, error->message, NULL, NULL);
      refresh_done (r, error->message);
      return;
    }
  g_free (r->etag);
  r->etag = g_strdup (fetch->etag ? fetch->etag : r->etag);
  g_free (r->last_modified);
  r->last_modified = g_strdup (fetch->last_modified ? fetch->last_modified : r->last_modified);
  if (fetch->status == 304 || !fetch->body)
    {
      g_autoptr (PodFeed) feed = pod_store_feed (store, r->feed_id);

      if (feed && fetch->moved && g_strcmp0 (fetch->url, feed->url))
        pod_store_feed_set_url (store, r->feed_id, fetch->url);
      pod_store_feed_refreshed (store, r->feed_id, NULL, r->etag, r->last_modified);
      refresh_done (r, NULL);
      return;
    }
  r->final_url = g_strdup (fetch->url);
  r->moved = fetch->moved;
  parse_async (fetch->body, fetch->url, NULL, on_parsed, r);
}

static void
start_refresh (PodRefresher *self, gint64 feed_id)
{
  g_autoptr (PodFeed) feed = pod_store_feed (pod_store_get_default (), feed_id);
  Refresh *r;

  if (!feed)
    return;
  r = g_new0 (Refresh, 1);
  r->owner = self;
  r->feed_id = feed_id;
  r->url = g_strdup (feed->url);
  r->etag = g_strdup (feed->etag);
  r->last_modified = g_strdup (feed->last_modified);
  self->running++;
  /* a feed whose last refresh failed is asked for whole: its validators may be what is wrong */
  pod_net_fetch (r->url, feed->error ? NULL : r->etag, feed->error ? NULL : r->last_modified, 0, NULL, on_fetched,
                 r);
}

static void
run_next (PodRefresher *self)
{
  while (self->running < PARALLEL && self->waiting.length)
    {
      gint64 *id = g_queue_pop_head (&self->waiting);

      start_refresh (self, *id);
      g_free (id);
    }
  if (!self->running && !self->waiting.length && self->active)
    {
      g_autofree char *now = g_strdup_printf ("%" G_GINT64_FORMAT, g_get_real_time () / G_USEC_PER_SEC);
      guint found = self->new_episodes;

      self->active = FALSE;
      self->new_episodes = 0;
      pod_store_set_meta (pod_store_get_default (), "last-refresh", now);
      pod_auto_download ();
      pod_cleanup ();
      g_signal_emit (self, signals[FINISHED], 0, found);
      g_object_unref (self);
    }
}

static void
enqueue (PodRefresher *self, gint64 feed_id)
{
  for (GList *l = self->waiting.head; l; l = l->next)
    if (*(gint64 *) l->data == feed_id)
      return;
  if (!self->active)
    {
      self->active = TRUE;
      /* held while it runs: the app without a window stays for it */
      g_object_ref (self);
      g_signal_emit (self, signals[STARTED], 0);
    }
  g_queue_push_tail (&self->waiting, g_memdup2 (&feed_id, sizeof feed_id));
}

void
pod_refresher_refresh_all (PodRefresher *self, gboolean manual)
{
  g_autoptr (GPtrArray) feeds = pod_store_feeds (pod_store_get_default (), 0);
  gboolean any = FALSE;

  if (!manual && !pod_settings_net_allowed (POD_NET_REFRESH))
    return;
  for (guint i = 0; i < feeds->len; i++)
    {
      PodFeed *feed = g_ptr_array_index (feeds, i);

      if (feed->keep_updated || manual)
        {
          enqueue (self, feed->id);
          any = TRUE;
        }
    }
  if (!any)
    {
      /* nothing to ask: said at once */
      g_signal_emit (self, signals[STARTED], 0);
      g_signal_emit (self, signals[FINISHED], 0, 0u);
      return;
    }
  run_next (self);
}

void
pod_refresher_refresh_feed (PodRefresher *self, gint64 feed_id)
{
  enqueue (self, feed_id);
  run_next (self);
}

/* ---- the preview and subscribing ---------------------------------------------------------------------------- */

typedef struct {
  char      *url, *final_url;
  PodParsed *parsed;
  GPtrArray *found;
  guint      pages;
  GHashTable *seen;             /* guids and addresses of the items read */
} Preview;

static void
preview_free (gpointer data)
{
  Preview *p = data;

  g_free (p->url);
  g_free (p->final_url);
  g_clear_pointer (&p->parsed, pod_parsed_free);
  g_clear_pointer (&p->found, g_ptr_array_unref);
  g_clear_pointer (&p->seen, g_hash_table_unref);
  g_free (p);
}

typedef struct {
  PodParsed *parsed;
  char      *final_url;
  GPtrArray *found;
} PreviewResult;

static void
preview_result_free (gpointer data)
{
  PreviewResult *r = data;

  g_clear_pointer (&r->parsed, pod_parsed_free);
  g_free (r->final_url);
  g_clear_pointer (&r->found, g_ptr_array_unref);
  g_free (r);
}

static void
preview_return (GTask *task)
{
  Preview *p = g_task_get_task_data (task);
  PreviewResult *r = g_new0 (PreviewResult, 1);

  r->parsed = g_steal_pointer (&p->parsed);
  r->final_url = g_strdup (p->final_url ? p->final_url : p->url);
  g_task_return_pointer (task, r, preview_result_free);
  g_object_unref (task);
}

static void on_preview_fetched (GObject *source, GAsyncResult *result, gpointer data);

static const char *
item_key (PodItem *item)
{
  return item->guid && *item->guid ? item->guid : item->enclosure_url;
}

static void
on_preview_parsed (GObject *source, GAsyncResult *result, gpointer data)
{
  GTask *task = data;
  Preview *p = g_task_get_task_data (task);
  GError *error = NULL;
  PodParsed *page = g_task_propagate_pointer (G_TASK (result), &error);

  if (!page)
    {
      /* a later page that fails leaves the pages read */
      if (p->parsed)
        {
          g_error_free (error);
          preview_return (task);
          return;
        }
      g_task_return_error (task, error);
      g_object_unref (task);
      return;
    }
  if (!p->parsed)
    {
      p->parsed = page;
      for (guint i = 0; i < page->items->len; i++)
        {
          const char *key = item_key (g_ptr_array_index (page->items, i));

          if (key)
            g_hash_table_add (p->seen, g_strdup (key));
        }
    }
  else
    {
      /* the next page's items after the first's, those seen already left out (a feed whose pages overlap) */
      g_autoptr (GPtrArray) items = page->items;

      page->items = g_ptr_array_new_with_free_func ((GDestroyNotify) pod_item_free);
      g_ptr_array_set_free_func (items, NULL);
      for (guint i = 0; i < items->len; i++)
        {
          PodItem *item = g_ptr_array_index (items, i);
          const char *key = item_key (item);

          if (key && g_hash_table_contains (p->seen, key))
            {
              pod_item_free (item);
              continue;
            }
          if (key)
            g_hash_table_add (p->seen, g_strdup (key));
          g_ptr_array_add (p->parsed->items, item);
        }
      g_free (p->parsed->next_url);
      p->parsed->next_url = g_strdup (page->next_url);
      pod_parsed_free (page);
    }
  if (p->parsed->next_url && *p->parsed->next_url && ++p->pages < POD_MAX_PAGES)
    {
      g_autofree char *next = g_strdup (p->parsed->next_url);

      g_clear_pointer (&p->parsed->next_url, g_free);
      pod_net_fetch (next, NULL, NULL, 0, g_task_get_cancellable (task), on_preview_fetched, task);
      return;
    }
  preview_return (task);
}

static void
on_preview_fetched (GObject *source, GAsyncResult *result, gpointer data)
{
  GTask *task = data;
  Preview *p = g_task_get_task_data (task);
  GError *error = NULL;
  g_autoptr (PodFetch) fetch = pod_net_fetch_finish (result, &error);

  if (!fetch || !fetch->body)
    {
      if (p->parsed)
        {
          g_clear_error (&error);
          preview_return (task);
          return;
        }
      g_task_return_error (task, error ? error : g_error_new_literal (G_IO_ERROR, G_IO_ERROR_FAILED, "empty"));
      g_object_unref (task);
      return;
    }
  if (!p->parsed)
    {
      gsize size;
      const char *bytes = g_bytes_get_data (fetch->body, &size);

      g_free (p->final_url);
      /* the address subscribed to: the one redirects led to when they were all permanent */
      p->final_url = g_strdup (fetch->moved ? fetch->url : p->url);
      /* a web page: its feeds, for the user to choose */
      p->found = pod_feed_discover (bytes, size, fetch->url);
      parse_async (fetch->body, fetch->url, g_task_get_cancellable (task), on_preview_parsed, task);
      return;
    }
  parse_async (fetch->body, fetch->url, g_task_get_cancellable (task), on_preview_parsed, task);
}

void
pod_preview (const char *url, GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data)
{
  GTask *task = g_task_new (NULL, cancellable, callback, data);
  Preview *p = g_new0 (Preview, 1);

  p->url = g_strdup (url);
  p->seen = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  g_task_set_task_data (task, p, preview_free);
  pod_net_fetch (url, NULL, NULL, 0, cancellable, on_preview_fetched, task);
}

PodParsed *
pod_preview_finish (GAsyncResult *result, char **final_url, GPtrArray **found, GError **error)
{
  Preview *p = g_task_get_task_data (G_TASK (result));
  PreviewResult *r;
  PodParsed *parsed;

  if (found)
    *found = p->found && p->found->len ? g_ptr_array_ref (p->found) : NULL;
  r = g_task_propagate_pointer (G_TASK (result), error);
  if (!r)
    return NULL;
  parsed = g_steal_pointer (&r->parsed);
  if (final_url)
    *final_url = g_steal_pointer (&r->final_url);
  preview_result_free (r);
  return parsed;
}

gint64
pod_subscribe (const char *url, PodParsed *parsed)
{
  PodStore *store = pod_store_get_default ();
  gint64 id = pod_store_add_feed (store, url, parsed);

  pod_store_feed_refreshed (store, id, NULL, NULL, NULL);
  return id;
}

/* ---- auto download and cleanup ----------------------------------------------------------------------------- */

static gboolean
feed_auto_downloads (PodStore *store, GHashTable *cache, gint64 feed_id, gboolean global)
{
  gpointer known;
  g_autoptr (PodFeed) feed = NULL;
  gboolean on;

  if (g_hash_table_lookup_extended (cache, &feed_id, NULL, &known))
    return GPOINTER_TO_INT (known);
  feed = pod_store_feed (store, feed_id);
  on = feed && (feed->auto_download == 1 || (feed->auto_download < 0 && global));
  g_hash_table_insert (cache, g_memdup2 (&feed_id, sizeof feed_id), GINT_TO_POINTER (on));
  return on;
}

static gboolean
deletable (PodEpisode *e, gboolean keep_favorites)
{
  return e->state == POD_STATE_PLAYED && !(keep_favorites && e->favorite);
}

void
pod_auto_download (void)
{
  PodStore *store = pod_store_get_default ();
  GSettings *settings = pod_settings ();
  gboolean global = g_settings_get_boolean (settings, "auto-download");
  gboolean keep_favorites = g_settings_get_boolean (settings, "keep-favorites");
  guint limit = g_settings_get_uint (settings, "auto-download-limit");
  g_autoptr (GHashTable) cache = g_hash_table_new_full (g_int64_hash, g_int64_equal, g_free, NULL);
  PodQuery downloads_q = { .downloads = TRUE };
  PodQuery queue_q = { .queue = TRUE };
  PodQuery inbox_q = { .filter = POD_FILTER_NEW | POD_FILTER_NOT_DOWNLOADED, .sort = POD_SORT_DATE_NEW };
  g_autoptr (GPtrArray) downloads = pod_store_episodes (store, &downloads_q);
  g_autoptr (GPtrArray) queue = pod_store_episodes (store, &queue_q);
  g_autoptr (GPtrArray) inbox = pod_store_episodes (store, &inbox_q);
  g_autoptr (GPtrArray) wanted = g_ptr_array_new ();
  g_autoptr (GPtrArray) played = g_ptr_array_new ();
  guint have = 0, room;

  if (!pod_settings_net_allowed (POD_NET_AUTO_DOWNLOAD))
    return;
  /* the queue's episodes first, in its order, then the inbox's, newest first */
  for (int pass = 0; pass < 2; pass++)
    {
      GPtrArray *from = pass ? inbox : queue;

      for (guint i = 0; i < from->len; i++)
        {
          PodEpisode *e = g_ptr_array_index (from, i);

          if (e->download == POD_DOWNLOAD_NONE && e->state != POD_STATE_PLAYED
              && feed_auto_downloads (store, cache, e->feed_id, global) && !g_ptr_array_find (wanted, e, NULL))
            g_ptr_array_add (wanted, e);
        }
    }
  if (!wanted->len)
    return;
  for (guint i = 0; i < downloads->len; i++)
    {
      PodEpisode *e = g_ptr_array_index (downloads, i);

      if (e->download == POD_DOWNLOAD_FAILED)
        continue;
      have++;
      if (e->download == POD_DOWNLOAD_DONE && deletable (e, keep_favorites))
        g_ptr_array_add (played, e);
    }
  room = !limit ? wanted->len : have >= limit ? 0 : limit - have;
  /* room made by deleting played episodes, the oldest played first */
  for (guint i = played->len; limit && room < wanted->len && i > 0; i--)
    {
      pod_downloader_delete (pod_downloader_get_default (), g_ptr_array_index (played, i - 1));
      room++;
    }
  for (guint i = 0; i < wanted->len && i < room; i++)
    pod_downloader_add (pod_downloader_get_default (), g_ptr_array_index (wanted, i), TRUE);
}

void
pod_cleanup (void)
{
  PodStore *store = pod_store_get_default ();
  int cleanup = g_settings_get_int (pod_settings (), "episode-cleanup");
  gboolean keep_favorites = g_settings_get_boolean (pod_settings (), "keep-favorites");
  PodQuery query = { .downloads = TRUE, .filter = POD_FILTER_PLAYED | POD_FILTER_DOWNLOADED };
  g_autoptr (GPtrArray) done = pod_store_episodes (store, &query);
  g_autoptr (GHashTable) feeds = g_hash_table_new_full (g_int64_hash, g_int64_equal, g_free, NULL);
  gint64 now = g_get_real_time () / G_USEC_PER_SEC;

  for (guint i = 0; i < done->len; i++)
    {
      PodEpisode *e = g_ptr_array_index (done, i);
      gpointer known;
      int rule = cleanup;

      if (!deletable (e, keep_favorites))
        continue;
      /* the podcast's own rule: always (once played) or never */
      if (!g_hash_table_lookup_extended (feeds, &e->feed_id, NULL, &known))
        {
          g_autoptr (PodFeed) feed = pod_store_feed (store, e->feed_id);

          known = GINT_TO_POINTER (feed ? feed->auto_delete : -1);
          g_hash_table_insert (feeds, g_memdup2 (&e->feed_id, sizeof e->feed_id), known);
        }
      if (GPOINTER_TO_INT (known) == 1)
        rule = 0;
      else if (GPOINTER_TO_INT (known) == 0)
        continue;
      if (rule == -1)
        continue;
      if (rule == -2 && e->in_queue)
        continue;
      if (rule > 0 && (!e->completed || now - e->completed < (gint64) rule * 3600))
        continue;
      pod_downloader_delete (pod_downloader_get_default (), e);
    }
}
