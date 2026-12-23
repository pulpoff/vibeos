/* pod-store: see pod-store.h */
#include "pod-store.h"
#include "pod-settings.h"

#include <json-glib/json-glib.h>
#include <sqlite3.h>
#include <string.h>

#define SCHEMA_VERSION 1

struct _PodStore {
  GObject     parent_instance;
  sqlite3    *db;
  GHashTable *stmts;          /* SQL -> sqlite3_stmt */
  GHashTable *feeds;          /* id -> PodFeed, weak */
  GHashTable *episodes;       /* id -> PodEpisode, weak */
  gboolean    pending_feeds, pending_episodes, pending_queue;
  guint       idle;
  GHashTable *merging;        /* feed id -> its Merge, while one goes on */
};

enum { FEEDS_CHANGED, EPISODES_CHANGED, QUEUE_CHANGED, N_STORE_SIGNALS };
static guint store_signals[N_STORE_SIGNALS];

G_DEFINE_FINAL_TYPE (PodStore, pod_store, G_TYPE_OBJECT)
G_DEFINE_FINAL_TYPE (PodFeed, pod_feed, G_TYPE_OBJECT)
G_DEFINE_FINAL_TYPE (PodEpisode, pod_episode, G_TYPE_OBJECT)

static guint feed_changed_signal, episode_changed_signal, episode_progress_signal;
static PodStore *default_store;

/* ---- the objects ---------------------------------------------------------------------------------------------- */

static void
pod_feed_finalize (GObject *object)
{
  PodFeed *f = POD_FEED (object);

  g_free (f->url);
  g_free (f->title);
  g_free (f->custom_title);
  g_free (f->author);
  g_free (f->description);
  g_free (f->link);
  g_free (f->image);
  g_free (f->language);
  g_free (f->type);
  g_free (f->funding);
  g_free (f->error);
  g_free (f->etag);
  g_free (f->last_modified);
  G_OBJECT_CLASS (pod_feed_parent_class)->finalize (object);
}

static void
pod_feed_class_init (PodFeedClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = pod_feed_finalize;
  feed_changed_signal = g_signal_new ("changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                      G_TYPE_NONE, 0);
}

static void
pod_feed_init (PodFeed *feed)
{
  feed->auto_download = feed->auto_delete = -1;
  feed->keep_updated = feed->to_inbox = TRUE;
}

const char *
pod_feed_get_title (PodFeed *feed)
{
  if (feed->custom_title && *feed->custom_title)
    return feed->custom_title;
  return feed->title && *feed->title ? feed->title : feed->url;
}

static void
pod_episode_finalize (GObject *object)
{
  PodEpisode *e = POD_EPISODE (object);

  g_free (e->guid);
  g_free (e->title);
  g_free (e->link);
  g_free (e->description);
  g_free (e->url);
  g_free (e->mime);
  g_free (e->image);
  g_free (e->chapters_url);
  g_free (e->chapters_type);
  g_free (e->transcript_url);
  g_free (e->transcript_type);
  g_free (e->episode_type);
  g_free (e->chapters);
  g_free (e->file);
  g_free (e->download_error);
  g_free (e->feed_title);
  g_free (e->feed_image);
  G_OBJECT_CLASS (pod_episode_parent_class)->finalize (object);
}

static void
pod_episode_class_init (PodEpisodeClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = pod_episode_finalize;
  episode_changed_signal = g_signal_new ("changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                         NULL, G_TYPE_NONE, 0);
  /* a running download's progress alone: a row redraws its ring, nothing else of it is touched */
  episode_progress_signal = g_signal_new ("progress-changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                          NULL, NULL, G_TYPE_NONE, 0);
}

static void
pod_episode_init (PodEpisode *episode)
{
}

const char *
pod_episode_get_image (PodEpisode *episode)
{
  return episode->image && *episode->image ? episode->image : episode->feed_image;
}

gboolean
pod_episode_is_downloaded (PodEpisode *episode)
{
  return episode->download == POD_DOWNLOAD_DONE && episode->file;
}

gboolean
pod_episode_in_progress (PodEpisode *episode)
{
  return episode->position_ms > 0 && episode->state != POD_STATE_PLAYED;
}

gboolean
pod_episode_is_video (PodEpisode *episode)
{
  return episode->mime && g_str_has_prefix (episode->mime, "video/");
}

/* ---- signals, coalesced ----------------------------------------------------------------------------------------- */

static gboolean
emit_pending (gpointer data)
{
  PodStore *self = data;
  gboolean feeds = self->pending_feeds, episodes = self->pending_episodes, queue = self->pending_queue;

  self->idle = 0;
  self->pending_feeds = self->pending_episodes = self->pending_queue = FALSE;
  if (feeds)
    g_signal_emit (self, store_signals[FEEDS_CHANGED], 0);
  if (episodes)
    g_signal_emit (self, store_signals[EPISODES_CHANGED], 0);
  if (queue)
    g_signal_emit (self, store_signals[QUEUE_CHANGED], 0);
  return G_SOURCE_REMOVE;
}

static void
pending (PodStore *self, gboolean feeds, gboolean episodes, gboolean queue)
{
  self->pending_feeds |= feeds;
  self->pending_episodes |= episodes;
  self->pending_queue |= queue;
  if (!self->idle)
    self->idle = g_idle_add (emit_pending, self);
}

/* ---- SQL ------------------------------------------------------------------------------------------------------- */

static sqlite3_stmt *
stmt (PodStore *self, const char *sql)
{
  sqlite3_stmt *s = g_hash_table_lookup (self->stmts, sql);

  if (!s)
    {
      if (sqlite3_prepare_v2 (self->db, sql, -1, &s, NULL) != SQLITE_OK)
        {
          g_critical ("SQL %s: %s", sql, sqlite3_errmsg (self->db));
          return NULL;
        }
      g_hash_table_insert (self->stmts, (gpointer) sql, s);
    }
  sqlite3_reset (s);
  sqlite3_clear_bindings (s);
  return s;
}

static void
bind_text (sqlite3_stmt *s, int i, const char *text)
{
  if (text)
    sqlite3_bind_text (s, i, text, -1, SQLITE_TRANSIENT);
  else
    sqlite3_bind_null (s, i);
}

static void
exec (PodStore *self, const char *sql)
{
  char *error = NULL;

  if (sqlite3_exec (self->db, sql, NULL, NULL, &error) != SQLITE_OK)
    {
      g_critical ("SQL %s: %s", sql, error);
      sqlite3_free (error);
    }
}

static void
step_done (PodStore *self, sqlite3_stmt *s)
{
  int rc = sqlite3_step (s);

  if (rc != SQLITE_DONE && rc != SQLITE_ROW)
    g_critical ("SQL %s: %s", sqlite3_sql (s), sqlite3_errmsg (self->db));
  sqlite3_reset (s);
}

static char *
col_text (sqlite3_stmt *s, int i)
{
  const unsigned char *text = sqlite3_column_text (s, i);

  return text ? g_strdup ((const char *) text) : NULL;
}

static void
set_text (char **field, sqlite3_stmt *s, int i)
{
  g_free (*field);
  *field = col_text (s, i);
}

static const char *const schema_sql =
  "CREATE TABLE IF NOT EXISTS meta (key TEXT PRIMARY KEY, value TEXT);"
  "CREATE TABLE IF NOT EXISTS feeds ("
  " id INTEGER PRIMARY KEY, url TEXT NOT NULL UNIQUE, title TEXT, custom_title TEXT, author TEXT, description TEXT,"
  " link TEXT, image TEXT, language TEXT, type TEXT, funding TEXT, added INTEGER DEFAULT 0,"
  " last_update INTEGER DEFAULT 0, error TEXT, etag TEXT, last_modified TEXT,"
  " auto_download INTEGER DEFAULT -1, auto_delete INTEGER DEFAULT -1, keep_updated INTEGER DEFAULT 1,"
  " to_inbox INTEGER DEFAULT 1, complete INTEGER DEFAULT 0, skip_intro INTEGER DEFAULT 0,"
  " skip_outro INTEGER DEFAULT 0, speed REAL DEFAULT 0, episode_sort INTEGER DEFAULT 0,"
  " episode_filter INTEGER DEFAULT 0);"
  "CREATE TABLE IF NOT EXISTS episodes ("
  " id INTEGER PRIMARY KEY, feed_id INTEGER NOT NULL REFERENCES feeds(id) ON DELETE CASCADE,"
  " guid TEXT, title TEXT, link TEXT, description TEXT, url TEXT, mime TEXT, image TEXT, chapters_url TEXT,"
  " chapters_type TEXT, transcript_url TEXT, transcript_type TEXT, episode_type TEXT, chapters TEXT,"
  " size INTEGER DEFAULT 0, pub_date INTEGER DEFAULT 0, duration INTEGER DEFAULT 0, added INTEGER DEFAULT 0,"
  " season INTEGER DEFAULT 0, number INTEGER DEFAULT 0, state INTEGER DEFAULT 1, position INTEGER DEFAULT 0,"
  " last_played INTEGER DEFAULT 0, completed INTEGER DEFAULT 0, played_ms INTEGER DEFAULT 0,"
  " favorite INTEGER DEFAULT 0, file TEXT, downloaded INTEGER DEFAULT 0, download INTEGER DEFAULT 0,"
  " download_error TEXT);"
  "CREATE INDEX IF NOT EXISTS episodes_feed ON episodes (feed_id, pub_date);"
  "CREATE INDEX IF NOT EXISTS episodes_guid ON episodes (feed_id, guid);"
  "CREATE INDEX IF NOT EXISTS episodes_url ON episodes (feed_id, url);"
  "CREATE INDEX IF NOT EXISTS episodes_state ON episodes (state);"
  "CREATE INDEX IF NOT EXISTS episodes_played ON episodes (last_played);"
  "CREATE TABLE IF NOT EXISTS queue (episode_id INTEGER PRIMARY KEY REFERENCES episodes(id) ON DELETE CASCADE,"
  " pos INTEGER NOT NULL);"
  "CREATE TABLE IF NOT EXISTS plays (day INTEGER NOT NULL, episode_id INTEGER NOT NULL REFERENCES episodes(id)"
  " ON DELETE CASCADE, feed_id INTEGER NOT NULL, ms INTEGER NOT NULL, PRIMARY KEY (day, episode_id));";

static void
pod_store_finalize (GObject *object)
{
  PodStore *self = POD_STORE (object);
  GHashTableIter iter;
  gpointer value;

  g_clear_handle_id (&self->idle, g_source_remove);
  g_hash_table_iter_init (&iter, self->stmts);
  while (g_hash_table_iter_next (&iter, NULL, &value))
    sqlite3_finalize (value);
  g_hash_table_destroy (self->stmts);
  g_hash_table_destroy (self->feeds);
  g_hash_table_destroy (self->episodes);
  g_hash_table_destroy (self->merging);
  if (self->db)
    sqlite3_close (self->db);
  if (default_store == self)
    default_store = NULL;
  G_OBJECT_CLASS (pod_store_parent_class)->finalize (object);
}

static void
pod_store_class_init (PodStoreClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = pod_store_finalize;
  store_signals[FEEDS_CHANGED] = g_signal_new ("feeds-changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                                               NULL, NULL, NULL, G_TYPE_NONE, 0);
  store_signals[EPISODES_CHANGED] = g_signal_new ("episodes-changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST,
                                                  0, NULL, NULL, NULL, G_TYPE_NONE, 0);
  store_signals[QUEUE_CHANGED] = g_signal_new ("queue-changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                                               NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void
pod_store_init (PodStore *self)
{
  self->stmts = g_hash_table_new (g_str_hash, g_str_equal);
  self->feeds = g_hash_table_new (g_int64_hash, g_int64_equal);
  self->episodes = g_hash_table_new (g_int64_hash, g_int64_equal);
  self->merging = g_hash_table_new_full (g_int64_hash, g_int64_equal, g_free, NULL);
}

PodStore *
pod_store_new (const char *path, GError **error)
{
  g_autoptr (PodStore) self = g_object_new (POD_TYPE_STORE, NULL);

  if (sqlite3_open (path, &self->db) != SQLITE_OK)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s: %s", path, sqlite3_errmsg (self->db));
      return NULL;
    }
  sqlite3_busy_timeout (self->db, 5000);
  exec (self, "PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL; PRAGMA foreign_keys=ON;");
  exec (self, schema_sql);
  pod_store_set_meta (self, "schema", G_STRINGIFY (SCHEMA_VERSION));
  return g_steal_pointer (&self);
}

PodStore *
pod_store_get_default (void)
{
  if (!default_store)
    {
      g_autofree char *path = g_build_filename (pod_data_dir (), "podcasts.db", NULL);
      g_autoptr (GError) error = NULL;

      default_store = pod_store_new (path, &error);
      if (!default_store)
        {
          g_warning ("%s; the podcasts are kept in memory only", error->message);
          default_store = pod_store_new (":memory:", NULL);
        }
    }
  return default_store;
}

void
pod_store_set_default (PodStore *store)
{
  default_store = store;
}

char *
pod_store_get_meta (PodStore *self, const char *key)
{
  sqlite3_stmt *s = stmt (self, "SELECT value FROM meta WHERE key = ?");
  char *value = NULL;

  bind_text (s, 1, key);
  if (sqlite3_step (s) == SQLITE_ROW)
    value = col_text (s, 0);
  sqlite3_reset (s);
  return value;
}

void
pod_store_set_meta (PodStore *self, const char *key, const char *value)
{
  sqlite3_stmt *s = stmt (self, "INSERT OR REPLACE INTO meta (key, value) VALUES (?, ?)");

  bind_text (s, 1, key);
  bind_text (s, 2, value);
  step_done (self, s);
}

/* ---- the identity maps ------------------------------------------------------------------------------------------ */

typedef struct {
  GHashTable *map;
  gint64      id;
} WeakEntry;

static void
forget (gpointer data, GObject *where_the_object_was)
{
  WeakEntry *entry = data;

  if (g_hash_table_lookup (entry->map, &entry->id) == where_the_object_was)
    g_hash_table_remove (entry->map, &entry->id);
  g_free (entry);
}

static gpointer
remember (GHashTable *map, GObject *object, gint64 *id_field)
{
  WeakEntry *entry = g_new (WeakEntry, 1);

  entry->map = map;
  entry->id = *id_field;
  g_hash_table_insert (map, id_field, object);
  g_object_weak_ref (object, forget, entry);
  return object;
}

/* ---- podcasts ---------------------------------------------------------------------------------------------------- */

#define FEED_COLUMNS \
  "f.id, f.url, f.title, f.custom_title, f.author, f.description, f.link, f.image, f.language, f.type, f.funding," \
  " f.added, f.last_update, f.error, f.etag, f.last_modified, f.auto_download, f.auto_delete, f.keep_updated," \
  " f.to_inbox, f.complete, f.skip_intro, f.skip_outro, f.speed, f.episode_sort, f.episode_filter," \
  " (SELECT COUNT(*) FROM episodes e WHERE e.feed_id = f.id)," \
  " (SELECT COUNT(*) FROM episodes e WHERE e.feed_id = f.id AND e.state = 0)," \
  " (SELECT COUNT(*) FROM episodes e WHERE e.feed_id = f.id AND e.state != 2)," \
  " (SELECT COUNT(*) FROM episodes e WHERE e.feed_id = f.id AND e.download = 3)," \
  " (SELECT MAX(pub_date) FROM episodes e WHERE e.feed_id = f.id)," \
  " (SELECT COALESCE(SUM(ms), 0) FROM plays p WHERE p.feed_id = f.id)"

static PodFeed *
feed_from_row (PodStore *self, sqlite3_stmt *s)
{
  gint64 id = sqlite3_column_int64 (s, 0);
  PodFeed *f = g_hash_table_lookup (self->feeds, &id);

  if (f)
    g_object_ref (f);
  else
    {
      f = g_object_new (POD_TYPE_FEED, NULL);
      f->id = id;
      remember (self->feeds, G_OBJECT (f), &f->id);
    }
  set_text (&f->url, s, 1);
  set_text (&f->title, s, 2);
  set_text (&f->custom_title, s, 3);
  set_text (&f->author, s, 4);
  set_text (&f->description, s, 5);
  set_text (&f->link, s, 6);
  set_text (&f->image, s, 7);
  set_text (&f->language, s, 8);
  set_text (&f->type, s, 9);
  set_text (&f->funding, s, 10);
  f->added = sqlite3_column_int64 (s, 11);
  f->last_update = sqlite3_column_int64 (s, 12);
  set_text (&f->error, s, 13);
  set_text (&f->etag, s, 14);
  set_text (&f->last_modified, s, 15);
  f->auto_download = sqlite3_column_int (s, 16);
  f->auto_delete = sqlite3_column_int (s, 17);
  f->keep_updated = sqlite3_column_int (s, 18);
  f->to_inbox = sqlite3_column_int (s, 19);
  f->complete = sqlite3_column_int (s, 20);
  f->skip_intro = sqlite3_column_int (s, 21);
  f->skip_outro = sqlite3_column_int (s, 22);
  f->speed = sqlite3_column_double (s, 23);
  f->episode_sort = sqlite3_column_int (s, 24);
  f->episode_filter = sqlite3_column_int (s, 25);
  f->n_episodes = sqlite3_column_int (s, 26);
  f->n_new = sqlite3_column_int (s, 27);
  f->n_unplayed = sqlite3_column_int (s, 28);
  f->n_downloaded = sqlite3_column_int (s, 29);
  f->newest = sqlite3_column_int64 (s, 30);
  f->played_ms = sqlite3_column_int64 (s, 31);
  return f;
}

GPtrArray *
pod_store_feeds (PodStore *self, int sort)
{
  static const char *const orders[] = {
    "SELECT " FEED_COLUMNS " FROM feeds f ORDER BY COALESCE(NULLIF(f.custom_title, ''), f.title, f.url) COLLATE NOCASE",
    "SELECT " FEED_COLUMNS " FROM feeds f ORDER BY 31 DESC, f.title COLLATE NOCASE",
    "SELECT " FEED_COLUMNS " FROM feeds f ORDER BY 29 DESC, f.title COLLATE NOCASE",
    "SELECT " FEED_COLUMNS " FROM feeds f ORDER BY 32 DESC, f.title COLLATE NOCASE",
    "SELECT " FEED_COLUMNS " FROM feeds f ORDER BY COALESCE(NULLIF(f.custom_title, ''), f.title, f.url) COLLATE NOCASE"
    " DESC",
  };
  GPtrArray *feeds = g_ptr_array_new_with_free_func (g_object_unref);
  sqlite3_stmt *s = stmt (self, orders[CLAMP (sort, 0, (int) G_N_ELEMENTS (orders) - 1)]);

  while (s && sqlite3_step (s) == SQLITE_ROW)
    g_ptr_array_add (feeds, feed_from_row (self, s));
  if (s)
    sqlite3_reset (s);
  return feeds;
}

PodFeed *
pod_store_feed (PodStore *self, gint64 id)
{
  sqlite3_stmt *s = stmt (self, "SELECT " FEED_COLUMNS " FROM feeds f WHERE f.id = ?");
  PodFeed *feed = NULL;

  sqlite3_bind_int64 (s, 1, id);
  if (sqlite3_step (s) == SQLITE_ROW)
    feed = feed_from_row (self, s);
  sqlite3_reset (s);
  return feed;
}

PodFeed *
pod_store_feed_by_url (PodStore *self, const char *url)
{
  sqlite3_stmt *s = stmt (self, "SELECT " FEED_COLUMNS " FROM feeds f WHERE f.url = ?");
  PodFeed *feed = NULL;

  bind_text (s, 1, url);
  if (sqlite3_step (s) == SQLITE_ROW)
    feed = feed_from_row (self, s);
  sqlite3_reset (s);
  return feed;
}

static char *
funding_json (PodParsed *parsed)
{
  g_autoptr (JsonBuilder) b = NULL;
  g_autoptr (JsonNode) root = NULL;

  if (!parsed->funding || !parsed->funding->len)
    return NULL;
  b = json_builder_new ();
  json_builder_begin_array (b);
  for (guint i = 0; i < parsed->funding->len; i++)
    {
      PodLink *link = g_ptr_array_index (parsed->funding, i);

      json_builder_begin_object (b);
      json_builder_set_member_name (b, "url");
      json_builder_add_string_value (b, link->url ? link->url : "");
      json_builder_set_member_name (b, "text");
      json_builder_add_string_value (b, link->text ? link->text : "");
      json_builder_end_object (b);
    }
  json_builder_end_array (b);
  root = json_builder_get_root (b);
  return json_to_string (root, FALSE);
}

/* the feed's chapters (psc) as the store keeps chapters: [{"start": ms, "title", "url", "image"}] */
static char *
chapters_json (GPtrArray *chapters)
{
  g_autoptr (JsonBuilder) b = NULL;
  g_autoptr (JsonNode) root = NULL;

  if (!chapters || !chapters->len)
    return NULL;
  b = json_builder_new ();
  json_builder_begin_array (b);
  for (guint i = 0; i < chapters->len; i++)
    {
      PodChapter *c = g_ptr_array_index (chapters, i);

      json_builder_begin_object (b);
      json_builder_set_member_name (b, "start");
      json_builder_add_int_value (b, c->start_ms);
      json_builder_set_member_name (b, "title");
      json_builder_add_string_value (b, c->title ? c->title : "");
      if (c->url)
        {
          json_builder_set_member_name (b, "url");
          json_builder_add_string_value (b, c->url);
        }
      if (c->image)
        {
          json_builder_set_member_name (b, "image");
          json_builder_add_string_value (b, c->image);
        }
      json_builder_end_object (b);
    }
  json_builder_end_array (b);
  root = json_builder_get_root (b);
  return json_to_string (root, FALSE);
}

static void
update_feed_details (PodStore *self, gint64 feed_id, PodParsed *parsed)
{
  sqlite3_stmt *s = stmt (self, "UPDATE feeds SET title = COALESCE(?, title), author = COALESCE(?, author),"
                                " description = COALESCE(?, description), link = COALESCE(?, link),"
                                " image = COALESCE(?, image), language = COALESCE(?, language), type = ?,"
                                " funding = ?, complete = ? WHERE id = ?");
  g_autofree char *funding = funding_json (parsed);

  bind_text (s, 1, parsed->title);
  bind_text (s, 2, parsed->author);
  bind_text (s, 3, parsed->description);
  bind_text (s, 4, parsed->link);
  bind_text (s, 5, parsed->image);
  bind_text (s, 6, parsed->language);
  bind_text (s, 7, parsed->type);
  bind_text (s, 8, funding);
  sqlite3_bind_int (s, 9, parsed->complete);
  sqlite3_bind_int64 (s, 10, feed_id);
  step_done (self, s);
}

gint64
pod_store_add_feed_row (PodStore *self, const char *url)
{
  g_autoptr (PodFeed) known = pod_store_feed_by_url (self, url);
  sqlite3_stmt *s;

  if (known)
    return known->id;
  s = stmt (self, "INSERT INTO feeds (url, added) VALUES (?, ?)");
  bind_text (s, 1, url);
  sqlite3_bind_int64 (s, 2, g_get_real_time () / G_USEC_PER_SEC);
  if (sqlite3_step (s) != SQLITE_DONE)
    {
      g_critical ("SQL %s: %s", sqlite3_sql (s), sqlite3_errmsg (self->db));
      sqlite3_reset (s);
      return 0;
    }
  sqlite3_reset (s);
  pending (self, TRUE, FALSE, FALSE);
  return sqlite3_last_insert_rowid (self->db);
}

gint64
pod_store_add_feed (PodStore *self, const char *url, PodParsed *parsed)
{
  g_autoptr (PodFeed) known = pod_store_feed_by_url (self, url);
  gint64 id;

  if (known)
    return known->id;
  id = pod_store_add_feed_row (self, url);
  if (id)
    pod_store_merge_feed (self, id, parsed, TRUE, NULL);
  return id;
}

/* the row of `item` among the podcast's episodes, or 0 */
static gint64
find_episode (PodStore *self, gint64 feed_id, PodItem *item)
{
  sqlite3_stmt *s;
  gint64 id = 0;

  if (item->guid && *item->guid)
    {
      s = stmt (self, "SELECT id FROM episodes WHERE feed_id = ? AND guid = ?");
      sqlite3_bind_int64 (s, 1, feed_id);
      bind_text (s, 2, item->guid);
      if (sqlite3_step (s) == SQLITE_ROW)
        id = sqlite3_column_int64 (s, 0);
      sqlite3_reset (s);
      if (id)
        return id;
    }
  if (item->enclosure_url && *item->enclosure_url)
    {
      /* a guid that changed, or none: the same file is the same episode */
      s = stmt (self, "SELECT id FROM episodes WHERE feed_id = ? AND url = ?");
      sqlite3_bind_int64 (s, 1, feed_id);
      bind_text (s, 2, item->enclosure_url);
      if (sqlite3_step (s) == SQLITE_ROW)
        id = sqlite3_column_int64 (s, 0);
      sqlite3_reset (s);
      if (id)
        return id;
    }
  if (item->title && item->pub_date)
    {
      s = stmt (self, "SELECT id FROM episodes WHERE feed_id = ? AND title = ? AND pub_date = ?");
      sqlite3_bind_int64 (s, 1, feed_id);
      bind_text (s, 2, item->title);
      sqlite3_bind_int64 (s, 3, item->pub_date);
      if (sqlite3_step (s) == SQLITE_ROW)
        id = sqlite3_column_int64 (s, 0);
      sqlite3_reset (s);
    }
  return id;
}

static void
bind_item (sqlite3_stmt *s, PodItem *item, const char *chapters)
{
  bind_text (s, 1, item->guid && *item->guid ? item->guid : NULL);
  bind_text (s, 2, item->title);
  bind_text (s, 3, item->link);
  bind_text (s, 4, item->description);
  bind_text (s, 5, item->enclosure_url);
  bind_text (s, 6, item->mime);
  bind_text (s, 7, item->image);
  bind_text (s, 8, item->chapters_url);
  bind_text (s, 9, item->chapters_type);
  bind_text (s, 10, item->transcript_url);
  bind_text (s, 11, item->transcript_type);
  bind_text (s, 12, item->episode_type);
  bind_text (s, 13, chapters);
  sqlite3_bind_int64 (s, 14, MAX (item->size, 0));
  sqlite3_bind_int64 (s, 15, item->pub_date);
  sqlite3_bind_int64 (s, 16, MAX (item->duration_ms, 0));
  sqlite3_bind_int (s, 17, item->season);
  sqlite3_bind_int (s, 18, item->number);
}

/* ---- merging a feed's episodes: at once, or a slice at a time between the window's frames ---- */

typedef struct {
  PodStore  *store;
  gint64     feed_id;
  PodParsed *parsed;
  gboolean   first, to_inbox, added, removed, fresh;
  PodItem   *newest;
  guint      next;              /* the next item */
  GArray    *new_ids;
  GHashTable *seen;             /* a new podcast's: the keys of the episodes added, against an item repeated */
  PodMergeProgress progress;
  gpointer   progress_data;
  gint64     last_slice;        /* monotonic µs */
  GSource   *idle, *nudge;      /* the slices' sources, while it goes on */
} Merge;

/* no longer going on: another merge of the podcast may start */
static void
merge_end (Merge *m)
{
  if (g_hash_table_lookup (m->store->merging, &m->feed_id) == m)
    g_hash_table_remove (m->store->merging, &m->feed_id);
}

static void
merge_free (gpointer data)
{
  Merge *m = data;

  merge_end (m);
  g_object_unref (m->store);
  pod_parsed_free (m->parsed);
  g_clear_pointer (&m->new_ids, g_array_unref);
  g_clear_pointer (&m->seen, g_hash_table_unref);
  g_free (m);
}

static Merge *
merge_new (PodStore *self, gint64 feed_id, PodParsed *parsed, gboolean first)
{
  g_autoptr (PodFeed) feed = pod_store_feed (self, feed_id);
  Merge *m;
  gint64 newest_date = G_MININT64;
  sqlite3_stmt *s;

  if (!feed || !parsed)
    return NULL;
  m = g_new0 (Merge, 1);
  m->store = g_object_ref (self);
  m->feed_id = feed_id;
  m->parsed = pod_parsed_ref (parsed);
  m->first = first;
  m->to_inbox = feed->to_inbox;
  m->new_ids = g_array_new (FALSE, FALSE, sizeof (gint64));
  /* the subscription's newest episode is the one put in the inbox */
  if (first)
    for (guint i = 0; i < parsed->items->len; i++)
      {
        PodItem *item = g_ptr_array_index (parsed->items, i);

        if (item->enclosure_url && item->pub_date > newest_date)
          {
            m->newest = item;
            newest_date = item->pub_date;
          }
      }
  /* a podcast without episodes yet: each item looked for among those added here, not in the database */
  s = stmt (self, "SELECT EXISTS (SELECT 1 FROM episodes WHERE feed_id = ?)");
  sqlite3_bind_int64 (s, 1, feed_id);
  m->fresh = sqlite3_step (s) == SQLITE_ROW && !sqlite3_column_int (s, 0);
  sqlite3_reset (s);
  if (m->fresh)
    m->seen = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  exec (self, "BEGIN");
  update_feed_details (self, feed_id, parsed);
  exec (self, "COMMIT");
  return m;
}

/* whether `item` may be one added already: its guid, its file, or its title and date seen before */
static gboolean
merge_seen (Merge *m, PodItem *item)
{
  g_autofree char *guid = item->guid && *item->guid ? g_strconcat ("g:", item->guid, NULL) : NULL;
  g_autofree char *url = g_strconcat ("u:", item->enclosure_url, NULL);
  g_autofree char *dated = item->title && item->pub_date
                             ? g_strdup_printf ("t:%" G_GINT64_FORMAT ":%s", item->pub_date, item->title) : NULL;
  gboolean seen = (guid && g_hash_table_contains (m->seen, guid)) || g_hash_table_contains (m->seen, url)
                  || (dated && g_hash_table_contains (m->seen, dated));

  if (guid)
    g_hash_table_add (m->seen, g_steal_pointer (&guid));
  g_hash_table_add (m->seen, g_steal_pointer (&url));
  if (dated)
    g_hash_table_add (m->seen, g_steal_pointer (&dated));
  return seen;
}

static void
merge_item (Merge *m, PodItem *item, gint64 now)
{
  PodStore *self = m->store;
  g_autofree char *chapters = NULL;
  gint64 id = 0;
  sqlite3_stmt *s;

  /* a post without a sound or a film is not an episode */
  if (!item->enclosure_url || !*item->enclosure_url)
    return;
  chapters = chapters_json (item->chapters);
  if (!m->fresh || merge_seen (m, item))
    id = find_episode (self, m->feed_id, item);
  if (id)
    {
      PodEpisode *live;

      /* what the feed says now; a duration or size the feed does not give keeps the one known (the player's) */
      s = stmt (self, "UPDATE episodes SET guid = COALESCE(?1, guid), title = ?2, link = ?3,"
                      " description = ?4, url = ?5, mime = ?6, image = ?7, chapters_url = ?8,"
                      " chapters_type = ?9, transcript_url = ?10, transcript_type = ?11, episode_type = ?12,"
                      " chapters = COALESCE(?13, chapters), size = CASE WHEN ?14 > 0 THEN ?14 ELSE size END,"
                      " pub_date = CASE WHEN ?15 > 0 THEN ?15 ELSE pub_date END,"
                      " duration = CASE WHEN duration > 0 THEN duration ELSE ?16 END, season = ?17,"
                      " number = ?18 WHERE id = ?19");
      bind_item (s, item, chapters);
      sqlite3_bind_int64 (s, 19, id);
      step_done (self, s);
      live = g_hash_table_lookup (self->episodes, &id);
      if (live)
        {
          g_autoptr (PodEpisode) again = pod_store_episode (self, id);

          g_signal_emit (again, episode_changed_signal, 0);
        }
    }
  else
    {
      PodState state = m->first ? (item == m->newest ? POD_STATE_NEW : POD_STATE_UNPLAYED)
                                : (m->to_inbox ? POD_STATE_NEW : POD_STATE_UNPLAYED);

      s = stmt (self, "INSERT INTO episodes (guid, title, link, description, url, mime, image, chapters_url,"
                      " chapters_type, transcript_url, transcript_type, episode_type, chapters, size, pub_date,"
                      " duration, season, number, feed_id, added, state)"
                      " VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");
      bind_item (s, item, chapters);
      sqlite3_bind_int64 (s, 19, m->feed_id);
      sqlite3_bind_int64 (s, 20, now);
      sqlite3_bind_int (s, 21, state);
      step_done (self, s);
      id = sqlite3_last_insert_rowid (self->db);
      g_array_append_val (m->new_ids, id);
      m->added = TRUE;
    }
}

/* the next items, for `budget` µs at most (at least one), in one transaction: TRUE once all are in */
static gboolean
merge_some (Merge *m, gint64 budget)
{
  gint64 start = g_get_monotonic_time (), now = g_get_real_time () / G_USEC_PER_SEC;
  GPtrArray *items = m->parsed->items;

  exec (m->store, "BEGIN");
  while (m->next < items->len)
    {
      merge_item (m, g_ptr_array_index (items, m->next++), now);
      if (!(m->next % 16) && g_get_monotonic_time () - start > budget)
        break;
    }
  exec (m->store, "COMMIT");
  m->last_slice = g_get_monotonic_time ();
  if (m->progress)
    m->progress (m->next, items->len, m->progress_data);
  return m->next >= items->len;
}

static void
merge_done (Merge *m)
{
  g_autoptr (PodFeed) again = pod_store_feed (m->store, m->feed_id);

  pending (m->store, TRUE, m->added || m->first, FALSE);
  if (again)
    g_signal_emit (again, feed_changed_signal, 0);
}

void
pod_store_merge_feed (PodStore *self, gint64 feed_id, PodParsed *parsed, gboolean first, GArray *new_ids)
{
  Merge *m = merge_new (self, feed_id, parsed, first);

  if (!m)
    return;
  merge_some (m, G_MAXINT64);
  merge_done (m);
  if (new_ids)
    g_array_append_vals (new_ids, m->new_ids->data, m->new_ids->len);
  merge_free (m);
}

/* a slice of the merge between two of the window's frames: about 30 ms of work */
#define MERGE_SLICE_US 30000
/* a slice at least this often, however busy the main loop is with what comes before idle (many feeds downloading) */
#define MERGE_NUDGE_MS 100

/* its sources but `current` (the one running, which ends by returning G_SOURCE_REMOVE) gone */
static void
merge_stop (Merge *m, GSource *current)
{
  GSource **sources[] = { &m->idle, &m->nudge };

  for (guint i = 0; i < G_N_ELEMENTS (sources); i++)
    if (*sources[i])
      {
        if (*sources[i] != current)
          g_source_destroy (*sources[i]);
        g_clear_pointer (sources[i], g_source_unref);
      }
}

static gboolean
merge_slice (gpointer data)
{
  GTask *task = data;
  Merge *m = g_task_get_task_data (task);
  GSource *current = g_main_current_source ();

  if (m->removed)
    {
      merge_end (m);
      g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "The podcast was removed meanwhile");
      merge_stop (m, current);
      return G_SOURCE_REMOVE;
    }
  if (!merge_some (m, MERGE_SLICE_US))
    return G_SOURCE_CONTINUE;
  merge_end (m);
  merge_done (m);
  g_task_return_boolean (task, TRUE);
  merge_stop (m, current);
  return G_SOURCE_REMOVE;
}

/* the idle slices starved (the loop never idle): one now */
static gboolean
merge_nudge (gpointer data)
{
  Merge *m = g_task_get_task_data (G_TASK (data));

  if (g_get_monotonic_time () - m->last_slice < MERGE_NUDGE_MS * 1000)
    return G_SOURCE_CONTINUE;
  return merge_slice (data);
}

static GSource *
merge_source (GSource *source, int priority, GSourceFunc func, GTask *task, const char *name)
{
  g_source_set_priority (source, priority);
  g_source_set_callback (source, func, g_object_ref (task), g_object_unref);
  g_source_set_static_name (source, name);
  g_source_attach (source, g_main_context_get_thread_default ());
  return source;
}

void
pod_store_merge_feed_async (PodStore *self, gint64 feed_id, PodParsed *parsed, gboolean first,
                            PodMergeProgress progress, gpointer progress_data, GAsyncReadyCallback callback,
                            gpointer data)
{
  GTask *task = g_task_new (self, NULL, callback, data);
  Merge *m;

  g_task_set_source_tag (task, pod_store_merge_feed_async);
  if (g_hash_table_contains (self->merging, &feed_id))
    {
      g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_BUSY, "The podcast's episodes are being added already");
      g_object_unref (task);
      return;
    }
  m = merge_new (self, feed_id, parsed, first);
  if (!m)
    {
      g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "No such podcast");
      g_object_unref (task);
      return;
    }
  m->progress = progress;
  m->progress_data = progress_data;
  g_hash_table_insert (self->merging, g_memdup2 (&feed_id, sizeof feed_id), m);
  g_task_set_task_data (task, m, merge_free);
  m->last_slice = g_get_monotonic_time ();
  /* below the window's redrawing (and input), so that it goes on between frames; and now and then whatever else is
   * waiting, so that a refresh's downloads do not hold it up till they end */
  m->idle = merge_source (g_idle_source_new (), G_PRIORITY_DEFAULT_IDLE, merge_slice, task, "[podcasts] merge");
  m->nudge = merge_source (g_timeout_source_new (MERGE_NUDGE_MS), G_PRIORITY_DEFAULT, merge_nudge, task,
                           "[podcasts] merge nudge");
  g_object_unref (task);
}

gboolean
pod_store_merge_feed_finish (PodStore *self, GAsyncResult *result, GArray **new_ids, GError **error)
{
  Merge *m = g_task_get_task_data (G_TASK (result));

  if (!g_task_propagate_boolean (G_TASK (result), error))
    return FALSE;
  if (new_ids)
    *new_ids = g_array_ref (m->new_ids);
  return TRUE;
}

gboolean
pod_store_feed_merging (PodStore *self, gint64 feed_id)
{
  return g_hash_table_contains (self->merging, &feed_id);
}

void
pod_store_feed_refreshed (PodStore *self, gint64 feed_id, const char *error, const char *etag,
                          const char *last_modified)
{
  sqlite3_stmt *s;
  g_autoptr (PodFeed) feed = NULL;

  if (error)
    {
      s = stmt (self, "UPDATE feeds SET error = ? WHERE id = ?");
      bind_text (s, 1, error);
      sqlite3_bind_int64 (s, 2, feed_id);
    }
  else
    {
      s = stmt (self, "UPDATE feeds SET error = NULL, last_update = ?, etag = ?, last_modified = ? WHERE id = ?");
      sqlite3_bind_int64 (s, 1, g_get_real_time () / G_USEC_PER_SEC);
      bind_text (s, 2, etag);
      bind_text (s, 3, last_modified);
      sqlite3_bind_int64 (s, 4, feed_id);
    }
  step_done (self, s);
  feed = pod_store_feed (self, feed_id);
  if (feed)
    g_signal_emit (feed, feed_changed_signal, 0);
  pending (self, TRUE, FALSE, FALSE);
}

void
pod_store_feed_set_url (PodStore *self, gint64 feed_id, const char *url)
{
  sqlite3_stmt *s = stmt (self, "UPDATE OR IGNORE feeds SET url = ? WHERE id = ?");

  bind_text (s, 1, url);
  sqlite3_bind_int64 (s, 2, feed_id);
  step_done (self, s);
  pending (self, TRUE, FALSE, FALSE);
}

void
pod_store_remove_feed (PodStore *self, gint64 feed_id)
{
  Merge *merging = g_hash_table_lookup (self->merging, &feed_id);
  sqlite3_stmt *s;

  /* episodes still being added stop */
  if (merging)
    merging->removed = TRUE;

  exec (self, "BEGIN");
  s = stmt (self, "DELETE FROM queue WHERE episode_id IN (SELECT id FROM episodes WHERE feed_id = ?)");
  sqlite3_bind_int64 (s, 1, feed_id);
  step_done (self, s);
  s = stmt (self, "DELETE FROM plays WHERE feed_id = ?");
  sqlite3_bind_int64 (s, 1, feed_id);
  step_done (self, s);
  s = stmt (self, "DELETE FROM episodes WHERE feed_id = ?");
  sqlite3_bind_int64 (s, 1, feed_id);
  step_done (self, s);
  s = stmt (self, "DELETE FROM feeds WHERE id = ?");
  sqlite3_bind_int64 (s, 1, feed_id);
  step_done (self, s);
  exec (self, "COMMIT");
  pending (self, TRUE, TRUE, TRUE);
}

void
pod_store_save_feed_settings (PodStore *self, PodFeed *feed)
{
  sqlite3_stmt *s = stmt (self, "UPDATE feeds SET custom_title = ?, auto_download = ?, auto_delete = ?,"
                                " keep_updated = ?, to_inbox = ?, skip_intro = ?, skip_outro = ?, speed = ?,"
                                " episode_sort = ?, episode_filter = ? WHERE id = ?");

  bind_text (s, 1, feed->custom_title && *feed->custom_title ? feed->custom_title : NULL);
  sqlite3_bind_int (s, 2, feed->auto_download);
  sqlite3_bind_int (s, 3, feed->auto_delete);
  sqlite3_bind_int (s, 4, feed->keep_updated);
  sqlite3_bind_int (s, 5, feed->to_inbox);
  sqlite3_bind_int (s, 6, feed->skip_intro);
  sqlite3_bind_int (s, 7, feed->skip_outro);
  sqlite3_bind_double (s, 8, feed->speed);
  sqlite3_bind_int (s, 9, feed->episode_sort);
  sqlite3_bind_int (s, 10, (int) feed->episode_filter);
  sqlite3_bind_int64 (s, 11, feed->id);
  step_done (self, s);
  g_signal_emit (feed, feed_changed_signal, 0);
  /* a new title shows in every episode's line */
  pending (self, TRUE, TRUE, TRUE);
}

/* ---- episodes ---------------------------------------------------------------------------------------------------- */

/* the lists leave the show notes out (they can be long, and a list never shows them): a list's episode keeps the
 * ones read before, a single episode read has them */
#define EPISODE_COLUMNS(DESCRIPTION) \
  "e.id, e.feed_id, e.guid, e.title, e.link, " DESCRIPTION ", e.url, e.mime, e.image, e.chapters_url," \
  " e.chapters_type, e.transcript_url, e.transcript_type, e.episode_type, e.chapters, e.size, e.pub_date," \
  " e.duration, e.added, e.season, e.number, e.state, e.position, e.last_played, e.completed, e.played_ms," \
  " e.favorite, e.file, e.downloaded, e.download, e.download_error," \
  " COALESCE(NULLIF(f.custom_title, ''), f.title, f.url), f.image, (q.episode_id IS NOT NULL)"
#define EPISODE_FROM \
  " FROM episodes e JOIN feeds f ON f.id = e.feed_id LEFT JOIN queue q ON q.episode_id = e.id"

static PodEpisode *
episode_from_row (PodStore *self, sqlite3_stmt *s)
{
  gint64 id = sqlite3_column_int64 (s, 0);
  PodEpisode *e = g_hash_table_lookup (self->episodes, &id);

  if (e)
    g_object_ref (e);
  else
    {
      e = g_object_new (POD_TYPE_EPISODE, NULL);
      e->id = id;
      remember (self->episodes, G_OBJECT (e), &e->id);
    }
  e->feed_id = sqlite3_column_int64 (s, 1);
  set_text (&e->guid, s, 2);
  set_text (&e->title, s, 3);
  set_text (&e->link, s, 4);
  if (sqlite3_column_type (s, 5) != SQLITE_NULL)
    set_text (&e->description, s, 5);
  set_text (&e->url, s, 6);
  set_text (&e->mime, s, 7);
  set_text (&e->image, s, 8);
  set_text (&e->chapters_url, s, 9);
  set_text (&e->chapters_type, s, 10);
  set_text (&e->transcript_url, s, 11);
  set_text (&e->transcript_type, s, 12);
  set_text (&e->episode_type, s, 13);
  set_text (&e->chapters, s, 14);
  e->size = sqlite3_column_int64 (s, 15);
  e->pub_date = sqlite3_column_int64 (s, 16);
  e->duration_ms = sqlite3_column_int64 (s, 17);
  e->added = sqlite3_column_int64 (s, 18);
  e->season = sqlite3_column_int (s, 19);
  e->number = sqlite3_column_int (s, 20);
  e->state = sqlite3_column_int (s, 21);
  e->position_ms = sqlite3_column_int64 (s, 22);
  e->last_played = sqlite3_column_int64 (s, 23);
  e->completed = sqlite3_column_int64 (s, 24);
  e->played_ms = sqlite3_column_int64 (s, 25);
  e->favorite = sqlite3_column_int (s, 26);
  set_text (&e->file, s, 27);
  e->downloaded = sqlite3_column_int64 (s, 28);
  /* a download that was running when the app stopped is waiting again */
  e->download = sqlite3_column_int (s, 29);
  set_text (&e->download_error, s, 30);
  set_text (&e->feed_title, s, 31);
  set_text (&e->feed_image, s, 32);
  e->in_queue = sqlite3_column_int (s, 33);
  return e;
}

PodEpisode *
pod_store_episode (PodStore *self, gint64 id)
{
  sqlite3_stmt *s = stmt (self, "SELECT " EPISODE_COLUMNS ("e.description") EPISODE_FROM " WHERE e.id = ?");
  PodEpisode *episode = NULL;

  sqlite3_bind_int64 (s, 1, id);
  if (sqlite3_step (s) == SQLITE_ROW)
    episode = episode_from_row (self, s);
  sqlite3_reset (s);
  return episode;
}

static void
add_filter (GString *where, guint filter)
{
  /* each pair of opposites: one of them narrows, both cancel out */
  if ((filter & POD_FILTER_UNPLAYED) && !(filter & POD_FILTER_PLAYED))
    g_string_append (where, " AND e.state != 2");
  if ((filter & POD_FILTER_PLAYED) && !(filter & POD_FILTER_UNPLAYED))
    g_string_append (where, " AND e.state = 2");
  if (filter & POD_FILTER_PAUSED)
    g_string_append (where, " AND e.position > 0 AND e.state != 2");
  if ((filter & POD_FILTER_DOWNLOADED) && !(filter & POD_FILTER_NOT_DOWNLOADED))
    g_string_append (where, " AND e.download = 3");
  if ((filter & POD_FILTER_NOT_DOWNLOADED) && !(filter & POD_FILTER_DOWNLOADED))
    g_string_append (where, " AND e.download != 3");
  if ((filter & POD_FILTER_QUEUED) && !(filter & POD_FILTER_NOT_QUEUED))
    g_string_append (where, " AND q.episode_id IS NOT NULL");
  if ((filter & POD_FILTER_NOT_QUEUED) && !(filter & POD_FILTER_QUEUED))
    g_string_append (where, " AND q.episode_id IS NULL");
  if (filter & POD_FILTER_FAVORITE)
    g_string_append (where, " AND e.favorite = 1");
  if (filter & POD_FILTER_NEW)
    g_string_append (where, " AND e.state = 0");
}

static const char *
order_of (PodSort sort)
{
  switch (sort)
    {
    case POD_SORT_DATE_OLD:
      return " ORDER BY e.pub_date ASC, e.id ASC";
    case POD_SORT_TITLE_AZ:
      return " ORDER BY e.title COLLATE NOCASE ASC";
    case POD_SORT_TITLE_ZA:
      return " ORDER BY e.title COLLATE NOCASE DESC";
    case POD_SORT_DURATION_SHORT:
      return " ORDER BY e.duration ASC, e.pub_date DESC";
    case POD_SORT_DURATION_LONG:
      return " ORDER BY e.duration DESC, e.pub_date DESC";
    case POD_SORT_PODCAST:
      return " ORDER BY COALESCE(NULLIF(f.custom_title, ''), f.title) COLLATE NOCASE, e.pub_date DESC";
    case POD_SORT_RANDOM:
      return " ORDER BY random()";
    case POD_SORT_SIZE_LARGE:
      return " ORDER BY e.size DESC";
    case POD_SORT_DATE_NEW:
    case POD_SORT_SMART_SHUFFLE:
    default:
      return " ORDER BY e.pub_date DESC, e.id DESC";
    }
}

/* podcasts taking turns, each one's newest first: the queue's smart shuffle */
static void
smart_shuffle (GPtrArray *episodes)
{
  g_autoptr (GHashTable) by_feed = g_hash_table_new_full (g_int64_hash, g_int64_equal, NULL,
                                                          (GDestroyNotify) g_queue_free);
  g_autoptr (GPtrArray) feeds = g_ptr_array_new ();
  g_autoptr (GPtrArray) out = g_ptr_array_new ();
  gboolean more = TRUE;

  for (guint i = 0; i < episodes->len; i++)
    {
      PodEpisode *e = g_ptr_array_index (episodes, i);
      GQueue *q = g_hash_table_lookup (by_feed, &e->feed_id);

      if (!q)
        {
          q = g_queue_new ();
          g_hash_table_insert (by_feed, &e->feed_id, q);
          g_ptr_array_add (feeds, q);
        }
      g_queue_push_tail (q, e);
    }
  while (more)
    {
      more = FALSE;
      for (guint i = 0; i < feeds->len; i++)
        {
          PodEpisode *e = g_queue_pop_head (g_ptr_array_index (feeds, i));

          if (e)
            {
              g_ptr_array_add (out, e);
              more = TRUE;
            }
        }
    }
  for (guint i = 0; i < out->len; i++)
    episodes->pdata[i] = out->pdata[i];
}

GPtrArray *
pod_store_episodes (PodStore *self, const PodQuery *query)
{
  g_autoptr (GString) sql = g_string_new ("SELECT " EPISODE_COLUMNS ("NULL") EPISODE_FROM " WHERE 1");
  GPtrArray *episodes = g_ptr_array_new_with_free_func (g_object_unref);
  sqlite3_stmt *s = NULL;
  int n = 0;

  if (query->feed_id)
    g_string_append (sql, " AND e.feed_id = ?1");
  if (query->search && *query->search)
    g_string_append (sql, " AND (e.title LIKE ?2 ESCAPE '\\' OR e.description LIKE ?2 ESCAPE '\\')");
  if (query->queue)
    g_string_append (sql, " AND q.episode_id IS NOT NULL ORDER BY q.pos");
  else if (query->history)
    {
      add_filter (sql, query->filter);
      g_string_append (sql, " AND e.last_played > 0 ORDER BY e.last_played DESC");
    }
  else if (query->downloads)
    {
      add_filter (sql, query->filter);
      g_string_append (sql, " AND e.download != 0 ORDER BY e.download = 3, e.id DESC");
    }
  else
    {
      add_filter (sql, query->filter);
      g_string_append (sql, order_of (query->sort));
    }
  if (query->limit)
    g_string_append_printf (sql, " LIMIT %u", query->limit);
  if (sqlite3_prepare_v2 (self->db, sql->str, -1, &s, NULL) != SQLITE_OK)
    {
      g_critical ("SQL %s: %s", sql->str, sqlite3_errmsg (self->db));
      return episodes;
    }
  if (query->feed_id)
    sqlite3_bind_int64 (s, 1, query->feed_id);
  if (query->search && *query->search)
    {
      g_autoptr (GString) like = g_string_new ("%");

      for (const char *c = query->search; *c; c++)
        {
          if (*c == '%' || *c == '_' || *c == '\\')
            g_string_append_c (like, '\\');
          g_string_append_c (like, *c);
        }
      g_string_append_c (like, '%');
      sqlite3_bind_text (s, 2, like->str, -1, SQLITE_TRANSIENT);
    }
  while (sqlite3_step (s) == SQLITE_ROW)
    {
      g_ptr_array_add (episodes, episode_from_row (self, s));
      n++;
    }
  sqlite3_finalize (s);
  if (!query->queue && !query->history && !query->downloads && query->sort == POD_SORT_SMART_SHUFFLE)
    smart_shuffle (episodes);
  return episodes;
}

guint
pod_store_count (PodStore *self, const PodQuery *query)
{
  g_autoptr (GPtrArray) all = pod_store_episodes (self, query);

  return all->len;
}

GPtrArray *
pod_store_random (PodStore *self, guint n, guint32 seed)
{
  g_autoptr (GPtrArray) all = NULL;
  PodQuery query = { .filter = POD_FILTER_UNPLAYED | POD_FILTER_NOT_QUEUED, .sort = POD_SORT_DATE_NEW,
                     .limit = 500 };
  GPtrArray *picked = g_ptr_array_new_with_free_func (g_object_unref);
  g_autoptr (GRand) rand = g_rand_new_with_seed (seed);

  all = pod_store_episodes (self, &query);
  while (all->len && picked->len < n)
    {
      guint i = g_rand_int_range (rand, 0, all->len);

      g_ptr_array_add (picked, g_object_ref (g_ptr_array_index (all, i)));
      g_ptr_array_remove_index_fast (all, i);
    }
  return picked;
}

GPtrArray *
pod_store_classics (PodStore *self, guint n)
{
  GPtrArray *feeds = pod_store_feeds (self, 3);

  /* never played podcasts are no classics */
  while (feeds->len && POD_FEED (g_ptr_array_index (feeds, feeds->len - 1))->played_ms <= 0)
    g_ptr_array_remove_index (feeds, feeds->len - 1);
  if (feeds->len > n)
    g_ptr_array_set_size (feeds, n);
  return feeds;
}

static void
changed (PodStore *self, PodEpisode *episode, gboolean lists, gboolean queue)
{
  g_signal_emit (episode, episode_changed_signal, 0);
  pending (self, lists, lists, queue);
}

static void
set_int (PodStore *self, const char *sql, gint64 value, gint64 id)
{
  sqlite3_stmt *s = stmt (self, sql);

  sqlite3_bind_int64 (s, 1, value);
  sqlite3_bind_int64 (s, 2, id);
  step_done (self, s);
}

void
pod_store_set_state (PodStore *self, PodEpisode *episode, PodState state)
{
  g_autoptr (GPtrArray) one = g_ptr_array_new ();

  g_ptr_array_add (one, episode);
  pod_store_set_states (self, one, state);
}

void
pod_store_set_states (PodStore *self, GPtrArray *episodes, PodState state)
{
  exec (self, "BEGIN");
  for (guint i = 0; i < episodes->len; i++)
    {
      PodEpisode *e = g_ptr_array_index (episodes, i);

      e->state = state;
      /* played or unplayed again: from the start */
      if (state == POD_STATE_PLAYED || state == POD_STATE_UNPLAYED)
        {
          if (state == POD_STATE_PLAYED)
            e->position_ms = 0;
          set_int (self, "UPDATE episodes SET position = ?1 WHERE id = ?2", e->position_ms, e->id);
        }
      set_int (self, "UPDATE episodes SET state = ? WHERE id = ?", state, e->id);
    }
  exec (self, "COMMIT");
  for (guint i = 0; i < episodes->len; i++)
    g_signal_emit (g_ptr_array_index (episodes, i), episode_changed_signal, 0);
  pending (self, TRUE, TRUE, FALSE);
}

static void
refresh_live (PodStore *self, const char *where, gint64 id)
{
  g_autofree char *sql = g_strdup_printf ("SELECT e.id FROM episodes e WHERE %s", where);
  sqlite3_stmt *s = NULL;
  g_autoptr (GArray) ids = g_array_new (FALSE, FALSE, sizeof (gint64));

  if (sqlite3_prepare_v2 (self->db, sql, -1, &s, NULL) != SQLITE_OK)
    return;
  if (strchr (where, '?'))
    sqlite3_bind_int64 (s, 1, id);
  while (sqlite3_step (s) == SQLITE_ROW)
    {
      gint64 e = sqlite3_column_int64 (s, 0);

      if (g_hash_table_contains (self->episodes, &e))
        g_array_append_val (ids, e);
    }
  sqlite3_finalize (s);
  for (guint i = 0; i < ids->len; i++)
    {
      g_autoptr (PodEpisode) e = pod_store_episode (self, g_array_index (ids, gint64, i));

      if (e)
        g_signal_emit (e, episode_changed_signal, 0);
    }
}

void
pod_store_clear_inbox (PodStore *self, gint64 feed_id)
{
  if (feed_id)
    {
      set_int (self, "UPDATE episodes SET state = ?1 WHERE state = 0 AND feed_id = ?2", POD_STATE_UNPLAYED, feed_id);
      refresh_live (self, "e.feed_id = ?", feed_id);
    }
  else
    {
      set_int (self, "UPDATE episodes SET state = ?1 WHERE state = 0 AND ?2 = 0", POD_STATE_UNPLAYED, 0);
      refresh_live (self, "1", 0);
    }
  pending (self, TRUE, TRUE, FALSE);
}

void
pod_store_mark_all_played (PodStore *self, gint64 feed_id)
{
  set_int (self, "UPDATE episodes SET state = ?1, position = 0 WHERE feed_id = ?2", POD_STATE_PLAYED, feed_id);
  refresh_live (self, "e.feed_id = ?", feed_id);
  pending (self, TRUE, TRUE, FALSE);
}

void
pod_store_set_position (PodStore *self, PodEpisode *episode, gint64 position_ms, gboolean played_now)
{
  sqlite3_stmt *s = stmt (self, "UPDATE episodes SET position = ?1,"
                                " last_played = CASE WHEN ?2 > 0 THEN ?2 ELSE last_played END,"
                                " state = CASE WHEN state = 0 THEN 1 ELSE state END WHERE id = ?3");
  gint64 now = played_now ? g_get_real_time () / G_USEC_PER_SEC : 0;
  gboolean lists = episode->state == POD_STATE_NEW || (played_now && episode->last_played == 0)
                   || (episode->position_ms == 0) != (position_ms == 0);

  sqlite3_bind_int64 (s, 1, MAX (position_ms, 0));
  sqlite3_bind_int64 (s, 2, now);
  sqlite3_bind_int64 (s, 3, episode->id);
  step_done (self, s);
  episode->position_ms = MAX (position_ms, 0);
  if (now)
    episode->last_played = now;
  /* started: out of the inbox */
  if (episode->state == POD_STATE_NEW)
    episode->state = POD_STATE_UNPLAYED;
  changed (self, episode, lists, FALSE);
}

void
pod_store_set_duration (PodStore *self, PodEpisode *episode, gint64 duration_ms)
{
  if (duration_ms <= 0 || ABS (duration_ms - episode->duration_ms) < 1000)
    return;
  set_int (self, "UPDATE episodes SET duration = ? WHERE id = ?", duration_ms, episode->id);
  episode->duration_ms = duration_ms;
  changed (self, episode, FALSE, FALSE);
}

void
pod_store_set_favorite (PodStore *self, PodEpisode *episode, gboolean favorite)
{
  set_int (self, "UPDATE episodes SET favorite = ? WHERE id = ?", favorite, episode->id);
  episode->favorite = favorite;
  changed (self, episode, TRUE, FALSE);
}

void
pod_store_set_chapters (PodStore *self, PodEpisode *episode, const char *json)
{
  sqlite3_stmt *s = stmt (self, "UPDATE episodes SET chapters = ? WHERE id = ?");

  bind_text (s, 1, json);
  sqlite3_bind_int64 (s, 2, episode->id);
  step_done (self, s);
  g_free (episode->chapters);
  episode->chapters = g_strdup (json);
  changed (self, episode, FALSE, FALSE);
}

void
pod_store_set_completed (PodStore *self, PodEpisode *episode)
{
  gint64 now = g_get_real_time () / G_USEC_PER_SEC;
  sqlite3_stmt *s = stmt (self, "UPDATE episodes SET state = 2, position = 0, completed = ?1, last_played = ?1"
                                " WHERE id = ?2");

  sqlite3_bind_int64 (s, 1, now);
  sqlite3_bind_int64 (s, 2, episode->id);
  step_done (self, s);
  episode->state = POD_STATE_PLAYED;
  episode->position_ms = 0;
  episode->completed = episode->last_played = now;
  changed (self, episode, TRUE, FALSE);
}

void
pod_store_set_download (PodStore *self, PodEpisode *episode, PodDownloadState state, const char *file, gint64 bytes,
                        const char *error)
{
  sqlite3_stmt *s;
  gboolean lists = (episode->download == POD_DOWNLOAD_NONE) != (state == POD_DOWNLOAD_NONE)
                   || (episode->download == POD_DOWNLOAD_DONE) != (state == POD_DOWNLOAD_DONE);

  /* as it was (a download going on again after a break): nothing written, nothing told */
  if (episode->download == state && !g_strcmp0 (episode->file, file) && episode->downloaded == bytes
      && !g_strcmp0 (episode->download_error, error))
    return;
  s = stmt (self, "UPDATE episodes SET download = ?, file = ?, downloaded = ?, download_error = ? WHERE id = ?");
  sqlite3_bind_int (s, 1, state);
  bind_text (s, 2, file);
  sqlite3_bind_int64 (s, 3, bytes);
  bind_text (s, 4, error);
  sqlite3_bind_int64 (s, 5, episode->id);
  step_done (self, s);
  episode->download = state;
  g_free (episode->file);
  episode->file = g_strdup (file);
  episode->downloaded = bytes;
  g_free (episode->download_error);
  episode->download_error = g_strdup (error);
  if (state != POD_DOWNLOAD_RUNNING)
    episode->progress = state == POD_DOWNLOAD_DONE ? 1 : 0;
  changed (self, episode, lists, FALSE);
}

void
pod_store_set_progress (PodStore *self, PodEpisode *episode, double progress)
{
  progress = CLAMP (progress, 0, 1);
  /* told when it shows: a percent more (the episode page's "Cancel · 40%", a step of the row's ring); every telling
   * draws the window again */
  if ((int) (episode->progress * 100) == (int) (progress * 100))
    {
      episode->progress = progress;
      return;
    }
  episode->progress = progress;
  g_signal_emit (episode, episode_progress_signal, 0);
}

static gint64
today (void)
{
  g_autoptr (GDateTime) now = g_date_time_new_now_local ();

  return g_date_time_get_year (now) * 10000 + g_date_time_get_month (now) * 100 + g_date_time_get_day_of_month (now);
}

void
pod_store_add_played (PodStore *self, PodEpisode *episode, gint64 ms)
{
  sqlite3_stmt *s;

  if (ms <= 0)
    return;
  s = stmt (self, "INSERT INTO plays (day, episode_id, feed_id, ms) VALUES (?1, ?2, ?3, ?4)"
                  " ON CONFLICT (day, episode_id) DO UPDATE SET ms = ms + ?4");
  sqlite3_bind_int64 (s, 1, today ());
  sqlite3_bind_int64 (s, 2, episode->id);
  sqlite3_bind_int64 (s, 3, episode->feed_id);
  sqlite3_bind_int64 (s, 4, ms);
  step_done (self, s);
  set_int (self, "UPDATE episodes SET played_ms = played_ms + ? WHERE id = ?", ms, episode->id);
  episode->played_ms += ms;
}

void
pod_store_clear_history (PodStore *self)
{
  exec (self, "UPDATE episodes SET last_played = 0");
  refresh_live (self, "1", 0);
  pending (self, FALSE, TRUE, FALSE);
}

/* ---- the queue ------------------------------------------------------------------------------------------------- */

static GArray *
queue_ids (PodStore *self)
{
  GArray *ids = g_array_new (FALSE, FALSE, sizeof (gint64));
  sqlite3_stmt *s = stmt (self, "SELECT episode_id FROM queue ORDER BY pos");

  while (sqlite3_step (s) == SQLITE_ROW)
    {
      gint64 id = sqlite3_column_int64 (s, 0);

      g_array_append_val (ids, id);
    }
  sqlite3_reset (s);
  return ids;
}

/* the queue written as `ids`, in that order; the episodes whose membership changed told */
static void
write_queue (PodStore *self, GArray *ids)
{
  g_autoptr (GArray) before = queue_ids (self);
  g_autoptr (GHashTable) was = g_hash_table_new (g_int64_hash, g_int64_equal);
  g_autoptr (GHashTable) now = g_hash_table_new (g_int64_hash, g_int64_equal);
  GHashTableIter iter;
  gpointer key;

  for (guint i = 0; i < before->len; i++)
    g_hash_table_add (was, &g_array_index (before, gint64, i));
  exec (self, "BEGIN");
  exec (self, "DELETE FROM queue");
  for (guint i = 0; i < ids->len; i++)
    {
      sqlite3_stmt *s = stmt (self, "INSERT OR IGNORE INTO queue (episode_id, pos) VALUES (?, ?)");

      sqlite3_bind_int64 (s, 1, g_array_index (ids, gint64, i));
      sqlite3_bind_int (s, 2, i);
      step_done (self, s);
      g_hash_table_add (now, &g_array_index (ids, gint64, i));
    }
  exec (self, "COMMIT");
  /* in or out: the live episodes' in_queue */
  for (int pass = 0; pass < 2; pass++)
    {
      g_hash_table_iter_init (&iter, pass ? was : now);
      while (g_hash_table_iter_next (&iter, &key, NULL))
        {
          PodEpisode *e;

          if (g_hash_table_contains (pass ? now : was, key))
            continue;
          e = g_hash_table_lookup (self->episodes, key);
          if (e)
            {
              e->in_queue = !pass;
              g_signal_emit (e, episode_changed_signal, 0);
            }
        }
    }
  pending (self, FALSE, TRUE, TRUE);
}

GPtrArray *
pod_store_queue (PodStore *self)
{
  PodQuery query = { .queue = TRUE };

  return pod_store_episodes (self, &query);
}

static void
keep_sorted (PodStore *self)
{
  int sort = g_settings_get_int (pod_settings (), "queue-keep-sorted");

  if (sort >= 0)
    pod_store_queue_sort (self, sort);
}

void
pod_store_queue_add (PodStore *self, GPtrArray *episodes, int position, gint64 current)
{
  g_autoptr (GArray) ids = queue_ids (self);
  g_autoptr (GArray) adding = g_array_new (FALSE, FALSE, sizeof (gint64));
  guint at = ids->len;

  for (guint i = 0; i < episodes->len; i++)
    {
      PodEpisode *e = g_ptr_array_index (episodes, i);
      gboolean queued = FALSE;

      for (guint j = 0; j < ids->len && !queued; j++)
        queued = g_array_index (ids, gint64, j) == e->id;
      if (!queued)
        g_array_append_val (adding, e->id);
    }
  if (!adding->len)
    return;
  if (position == 1)
    at = 0;
  else if (position == 2)
    for (guint j = 0; j < ids->len; j++)
      if (g_array_index (ids, gint64, j) == current)
        at = j + 1;
  g_array_insert_vals (ids, at, adding->data, adding->len);
  write_queue (self, ids);
  keep_sorted (self);
}

void
pod_store_queue_remove (PodStore *self, GPtrArray *episodes)
{
  g_autoptr (GArray) ids = queue_ids (self);
  guint before = ids->len;

  for (guint i = 0; i < episodes->len; i++)
    {
      PodEpisode *e = g_ptr_array_index (episodes, i);

      for (guint j = 0; j < ids->len; j++)
        if (g_array_index (ids, gint64, j) == e->id)
          {
            g_array_remove_index (ids, j);
            break;
          }
    }
  if (ids->len != before)
    write_queue (self, ids);
}

void
pod_store_queue_move (PodStore *self, PodEpisode *episode, guint index)
{
  g_autoptr (GArray) ids = queue_ids (self);

  for (guint j = 0; j < ids->len; j++)
    if (g_array_index (ids, gint64, j) == episode->id)
      {
        g_array_remove_index (ids, j);
        g_array_insert_val (ids, MIN (index, ids->len), episode->id);
        write_queue (self, ids);
        return;
      }
}

void
pod_store_queue_clear (PodStore *self)
{
  g_autoptr (GArray) none = g_array_new (FALSE, FALSE, sizeof (gint64));

  write_queue (self, none);
}

void
pod_store_queue_sort (PodStore *self, PodSort sort)
{
  g_autoptr (GPtrArray) queue = pod_store_queue (self);
  g_autoptr (GString) sql = g_string_new ("SELECT e.id" EPISODE_FROM " WHERE q.episode_id IS NOT NULL");
  g_autoptr (GArray) ids = g_array_new (FALSE, FALSE, sizeof (gint64));
  sqlite3_stmt *s = NULL;

  if (sort == POD_SORT_SMART_SHUFFLE)
    {
      PodQuery query = { .filter = POD_FILTER_QUEUED, .sort = POD_SORT_SMART_SHUFFLE };
      g_autoptr (GPtrArray) shuffled = pod_store_episodes (self, &query);

      for (guint i = 0; i < shuffled->len; i++)
        g_array_append_val (ids, POD_EPISODE (g_ptr_array_index (shuffled, i))->id);
      write_queue (self, ids);
      return;
    }
  g_string_append (sql, order_of (sort));
  if (sqlite3_prepare_v2 (self->db, sql->str, -1, &s, NULL) != SQLITE_OK)
    return;
  while (sqlite3_step (s) == SQLITE_ROW)
    {
      gint64 id = sqlite3_column_int64 (s, 0);

      g_array_append_val (ids, id);
    }
  sqlite3_finalize (s);
  write_queue (self, ids);
}

PodEpisode *
pod_store_queue_next (PodStore *self, PodEpisode *episode)
{
  g_autoptr (GArray) ids = queue_ids (self);

  if (!episode)
    return ids->len ? pod_store_episode (self, g_array_index (ids, gint64, 0)) : NULL;
  for (guint j = 0; j + 1 < ids->len; j++)
    if (g_array_index (ids, gint64, j) == episode->id)
      return pod_store_episode (self, g_array_index (ids, gint64, j + 1));
  return NULL;
}

/* ---- statistics ------------------------------------------------------------------------------------------------- */

static gint64
day_of (gint64 unix_seconds)
{
  g_autoptr (GDateTime) t = g_date_time_new_from_unix_local (unix_seconds);

  return g_date_time_get_year (t) * 10000 + g_date_time_get_month (t) * 100 + g_date_time_get_day_of_month (t);
}

GArray *
pod_store_feed_stats (PodStore *self, gint64 since)
{
  GArray *stats = g_array_new (FALSE, TRUE, sizeof (PodFeedStats));
  sqlite3_stmt *s = stmt (self,
    "SELECT f.id,"
    " (SELECT COALESCE(SUM(ms), 0) FROM plays p WHERE p.feed_id = f.id AND p.day >= ?1),"
    " (SELECT COUNT(*) FROM episodes e WHERE e.feed_id = f.id AND e.completed > 0 AND e.completed >= ?2),"
    " (SELECT COUNT(*) FROM episodes e WHERE e.feed_id = f.id AND e.played_ms > 0),"
    " (SELECT COALESCE(SUM(downloaded), 0) FROM episodes e WHERE e.feed_id = f.id AND e.download = 3),"
    " (SELECT COUNT(*) FROM episodes e WHERE e.feed_id = f.id AND e.download = 3)"
    " FROM feeds f ORDER BY 2 DESC, f.title COLLATE NOCASE");

  sqlite3_bind_int64 (s, 1, since ? day_of (since) : 0);
  sqlite3_bind_int64 (s, 2, since);
  while (sqlite3_step (s) == SQLITE_ROW)
    {
      PodFeedStats st = {
        .feed_id = sqlite3_column_int64 (s, 0),
        .played_ms = sqlite3_column_int64 (s, 1),
        .episodes_played = sqlite3_column_int (s, 2),
        .episodes_started = sqlite3_column_int (s, 3),
        .downloaded_bytes = sqlite3_column_int64 (s, 4),
        .downloaded = sqlite3_column_int (s, 5),
      };

      g_array_append_val (stats, st);
    }
  sqlite3_reset (s);
  return stats;
}

GArray *
pod_store_month_stats (PodStore *self)
{
  GArray *months = g_array_new (FALSE, TRUE, sizeof (gint64) * 2);
  sqlite3_stmt *s = stmt (self, "SELECT day / 100, SUM(ms) FROM plays GROUP BY day / 100 ORDER BY 1");

  while (sqlite3_step (s) == SQLITE_ROW)
    {
      gint64 pair[2] = { sqlite3_column_int64 (s, 0), sqlite3_column_int64 (s, 1) };

      g_array_append_vals (months, pair, 1);
    }
  sqlite3_reset (s);
  return months;
}

gint64
pod_store_stats_since (PodStore *self)
{
  sqlite3_stmt *s = stmt (self, "SELECT MIN(day) FROM plays");
  gint64 day = 0;

  if (sqlite3_step (s) == SQLITE_ROW)
    day = sqlite3_column_int64 (s, 0);
  sqlite3_reset (s);
  if (!day)
    return 0;
  {
    g_autoptr (GDateTime) t = g_date_time_new_local (day / 10000, day / 100 % 100, day % 100, 0, 0, 0);

    return t ? g_date_time_to_unix (t) : 0;
  }
}
