/* vg-storage: what VibeGram keeps of Telegram's files, and what it downloads by itself (vg-storage.h). */
#include "vg-storage.h"

#include "vg-json.h"
#include "vg-td.h"

#include <stdlib.h>
#include <string.h>

/* ---- Settings > Storage ---- */

static const struct {
  const char *choice;
  int         seconds;
} keeps[] = {
  { "3-days", 3 * 86400 },
  { "1-week", 7 * 86400 },
  { "1-month", 30 * 86400 },
  { "3-months", 90 * 86400 },
  { "forever", G_MAXINT32 },
};

int
vg_storage_keep_seconds (const char *keep)
{
  for (guint i = 0; i < G_N_ELEMENTS (keeps); i++)
    if (keep && g_str_equal (keep, keeps[i].choice))
      return keeps[i].seconds;
  return 7 * 86400;
}

void
vg_storage_params (int limit_gb, const char *keep, VgStorageParams *params)
{
  params->size = CLAMP (limit_gb, VG_STORAGE_LIMIT_MIN, VG_STORAGE_LIMIT_MAX) * VG_STORAGE_GB;
  /* -1 would be TDLib's 23 hours, not never: forever is the largest int32 (68 years) */
  params->ttl = vg_storage_keep_seconds (keep);
  params->immunity_delay = VG_STORAGE_IMMUNITY;
}

void
vg_storage_clear_params (VgStorageParams *params)
{
  params->size = 0;
  params->ttl = 0;
  params->immunity_delay = 0;
}

/* TDLib's own exceptions, when file_types is empty (FileGcWorker): these go in a run of their own */
static const char *const small_types[] = { "fileTypeThumbnail", "fileTypeProfilePhoto", "fileTypeSticker" };

JsonObject *
vg_storage_optimize_request (const VgStorageParams *params, gboolean small, const gint64 *exclude, guint n_exclude,
                             gboolean return_deleted)
{
  JsonObject *req = vg_req ("optimizeStorage");
  JsonArray *types = json_array_new ();

  json_object_set_int_member (req, "size", small ? params->size / VG_STORAGE_SMALL_SHARE : params->size);
  json_object_set_int_member (req, "ttl", params->ttl);
  json_object_set_int_member (req, "count", -1);
  json_object_set_int_member (req, "immunity_delay", params->immunity_delay);
  for (guint i = 0; small && i < G_N_ELEMENTS (small_types); i++)
    {
      JsonObject *type = json_object_new ();

      json_object_set_string_member (type, "@type", small_types[i]);
      json_array_add_object_element (types, type);
    }
  json_object_set_array_member (req, "file_types", types);
  json_object_set_array_member (req, "chat_ids", json_array_new ());
  vg_req_ids (req, "exclude_chat_ids", exclude, n_exclude);
  json_object_set_boolean_member (req, "return_deleted_file_statistics", return_deleted);
  json_object_set_int_member (req, "chat_limit", 0);
  return req;
}

/* ---- Settings > Automatic download ---- */

const char *const vg_storage_auto_choices[VG_AUTO_N_LEVELS] = { "never", "private", "groups", "all" };

static const char *const auto_keys[VG_AUTO_N_MEDIA][2] = {
  { "download-photos-wifi", "download-photos-mobile" },
  { "download-videos-wifi", "download-videos-mobile" },
  { "download-files-wifi", "download-files-mobile" },
};

#define MB G_GINT64_CONSTANT (1000000)

/* on Wi-Fi, on mobile data */
static const gint64 auto_max[VG_AUTO_N_MEDIA][2] = {
  { G_MAXINT64, G_MAXINT64 },
  { 20 * MB, 5 * MB },
  { 10 * MB, 2 * MB },
};

const char *
vg_storage_auto_key (VgAutoMedia media, gboolean metered)
{
  g_return_val_if_fail (media < VG_AUTO_N_MEDIA, NULL);
  return auto_keys[media][metered ? 1 : 0];
}

VgAutoLevel
vg_storage_auto_level (const char *choice)
{
  for (guint i = 0; i < VG_AUTO_N_LEVELS; i++)
    if (choice && g_str_equal (choice, vg_storage_auto_choices[i]))
      return i;
  return VG_AUTO_NEVER;
}

gint64
vg_storage_auto_max_size (VgAutoMedia media, gboolean metered)
{
  g_return_val_if_fail (media < VG_AUTO_N_MEDIA, 0);
  return auto_max[media][metered ? 1 : 0];
}

gboolean
vg_storage_auto_allows (VgAutoLevel level, VgChatKind chat, VgAutoMedia media, gint64 size, gboolean metered)
{
  VgAutoLevel needs;

  switch (chat)
    {
    case VG_CHAT_PRIVATE:
    case VG_CHAT_SECRET:
      needs = VG_AUTO_PRIVATE;
      break;
    case VG_CHAT_GROUP:
    case VG_CHAT_SUPERGROUP:
      needs = VG_AUTO_GROUPS;
      break;
    default:
      needs = VG_AUTO_ALL;
    }
  if (level == VG_AUTO_NEVER || level < needs || media >= VG_AUTO_N_MEDIA)
    return FALSE;
  /* a video or a file of a size not known waits for a tap */
  if (size <= 0)
    return media == VG_AUTO_PHOTOS;
  return size <= vg_storage_auto_max_size (media, metered);
}

gboolean
vg_storage_metered (void)
{
  const char *env = g_getenv ("VIBEGRAM_METERED");

  if (env && *env)
    return atoi (env) != 0;
  return g_network_monitor_get_network_metered (g_network_monitor_get_default ());
}

gboolean
vg_storage_auto_download (GSettings *settings, VgChatKind chat, VgAutoMedia media, gint64 size)
{
  gboolean metered = vg_storage_metered ();
  g_autofree char *choice = NULL;

  if (!settings || media >= VG_AUTO_N_MEDIA)
    return FALSE;
  choice = g_settings_get_string (settings, vg_storage_auto_key (media, metered));
  return vg_storage_auto_allows (vg_storage_auto_level (choice), chat, media, size, metered);
}

/* ---- usage ---- */

void
vg_storage_usage_add (VgStorageUsage *usage, const char *file_type, gint64 size)
{
  static const char *const photos[] = { "fileTypePhoto", "fileTypePhotoStory", "fileTypeSecure" };
  static const char *const videos[] = { "fileTypeVideo", "fileTypeVideoNote", "fileTypeAnimation",
                                        "fileTypeVideoStory" };
  static const char *const voice[] = { "fileTypeVoiceNote", "fileTypeAudio", "fileTypeNotificationSound" };
  static const char *const files[] = { "fileTypeDocument" };
  static const struct {
    const char *const *types;
    guint              n;
    gsize              offset;
  } kinds[] = {
    { photos, G_N_ELEMENTS (photos), G_STRUCT_OFFSET (VgStorageUsage, photos) },
    { videos, G_N_ELEMENTS (videos), G_STRUCT_OFFSET (VgStorageUsage, videos) },
    { voice, G_N_ELEMENTS (voice), G_STRUCT_OFFSET (VgStorageUsage, voice) },
    { files, G_N_ELEMENTS (files), G_STRUCT_OFFSET (VgStorageUsage, files) },
  };

  usage->total += size;
  for (guint k = 0; k < G_N_ELEMENTS (kinds); k++)
    for (guint i = 0; i < kinds[k].n; i++)
      if (file_type && g_str_equal (file_type, kinds[k].types[i]))
        {
          G_STRUCT_MEMBER (gint64, usage, kinds[k].offset) += size;
          return;
        }
  usage->other += size;
}

/* a storageStatistics' sizes, by kind */
static void
usage_from_statistics (JsonObject *stats, VgStorageUsage *usage)
{
  JsonArray *chats = vg_json_array (stats, "by_chat");

  memset (usage, 0, sizeof *usage);
  for (guint i = 0; chats && i < json_array_get_length (chats); i++)
    {
      JsonObject *chat = json_array_get_object_element (chats, i);
      JsonArray *types = vg_json_array (chat, "by_file_type");

      for (guint j = 0; types && j < json_array_get_length (types); j++)
        {
          JsonObject *type = json_array_get_object_element (types, j);

          vg_storage_usage_add (usage, vg_json_member_type (type, "file_type"), vg_json_int (type, "size"));
        }
    }
  /* the total as TDLib counted it, should a chat's types not add up to it */
  if (vg_json_int (stats, "size") > usage->total)
    {
      usage->other += vg_json_int (stats, "size") - usage->total;
      usage->total = vg_json_int (stats, "size");
    }
}

/* ---- the runner ---- */

typedef enum {
  JOB_AUTO,           /* the media, then the thumbnails, avatars and stickers */
  JOB_CLEAR,
  JOB_STATS,
} JobKind;

typedef struct {
  JobKind             kind;
  int                 step;
  VgStorageUsageReady ready;
  VgStorageCleared    done;
  GWeakRef            owner;
  gint64              freed;
  GObject            *token;    /* the owner of its request on its way: gone with the job, its answer goes nowhere */
} Job;

struct _VgStorage {
  GObject     parent;
  VgStore    *store;
  GSettings  *settings;
  GHashTable *held;           /* gint64 *chat id -> its holds */
  GHashTable *parts;          /* file id -> the bytes of a part file TDLib's running count does not have yet */
  GQueue      jobs;
  Job        *running;
  GQueue      fast_asks;      /* FastAsk */
  gboolean    ready;          /* signed in */
  gint64      last_run;       /* real time (µs) the last automatic run ended, 0: none yet */
  gint64      last_over;      /* monotonic (µs) the last run for being over the limit was asked */
  guint       start_id, hourly_id, check_id, settings_id;
  guint       runs;
};

G_DEFINE_FINAL_TYPE (VgStorage, vg_storage, G_TYPE_OBJECT)

static VgStorage *default_storage;

/* the start's run waits for the chat list to come; a check after downloads waits for them to settle */
#define START_DELAY    10
#define CHECK_DELAY    5
#define SETTINGS_DELAY 3
/* between runs for being over the limit: the newest files stay an hour (VG_STORAGE_IMMUNITY), and a run that could
 * not get under it is not asked again at each download */
#define OVER_INTERVAL  (5 * 60 * G_USEC_PER_SEC)

static void run_next (VgStorage *self);

static VgTd *
td (VgStorage *self)
{
  return vg_store_get_td (self->store);
}

static void
job_free (Job *job)
{
  g_clear_object (&job->token);
  g_weak_ref_clear (&job->owner);
  g_free (job);
}

static Job *
job_new (JobKind kind, gpointer owner)
{
  Job *job = g_new0 (Job, 1);

  job->kind = kind;
  g_weak_ref_init (&job->owner, owner);
  return job;
}

/* the chats held, for exclude_chat_ids */
static GArray *
held_ids (VgStorage *self)
{
  GArray *ids = g_array_new (FALSE, FALSE, sizeof (gint64));
  GHashTableIter iter;
  gpointer key;

  g_hash_table_iter_init (&iter, self->held);
  while (g_hash_table_iter_next (&iter, &key, NULL))
    g_array_append_val (ids, *(gint64 *) key);
  return ids;
}

static gboolean
queued (VgStorage *self, JobKind kind)
{
  if (self->running && self->running->kind == kind)
    return TRUE;
  for (GList *l = self->jobs.head; l; l = l->next)
    if (((Job *) l->data)->kind == kind)
      return TRUE;
  return FALSE;
}

static void
finish (VgStorage *self, VgEvent *answer)
{
  Job *job = g_steal_pointer (&self->running);
  g_autoptr (GObject) owner = g_weak_ref_get (&job->owner);
  JsonObject *o = answer && answer->json && JSON_NODE_HOLDS_OBJECT (answer->json)
                  ? json_node_get_object (answer->json) : NULL;
  gboolean ok = answer && !g_str_equal (answer->type, "error");

  switch (job->kind)
    {
    case JOB_AUTO:
      if (!answer)
        break;
      self->last_run = g_get_real_time ();
      self->runs++;
      /* TDLib counted the part files in its scan */
      g_hash_table_remove_all (self->parts);
      break;
    case JOB_CLEAR:
      g_hash_table_remove_all (self->parts);
      if (owner && job->done)
        job->done (ok ? job->freed : -1, owner);
      break;
    case JOB_STATS:
      if (owner && job->ready)
        {
          VgStorageUsage usage;

          if (ok && o)
            usage_from_statistics (o, &usage);
          job->ready (ok && o ? &usage : NULL, owner);
        }
      break;
    }
  job_free (job);
  run_next (self);
}

static void
send_step (VgStorage *self);

static void
on_answer (VgEvent *answer, gpointer owner)
{
  VgStorage *self = g_object_get_data (owner, "vg-storage");
  Job *job = self ? self->running : NULL;
  gboolean ok = !g_str_equal (answer->type, "error");

  if (!job || job->token != owner)
    return;
  if (!ok)
    g_message ("Storage: %s failed: %s", job->kind == JOB_STATS ? "getStorageStatistics" : "optimizeStorage",
               answer->text ? answer->text : "");
  if (ok && job->kind == JOB_CLEAR && answer->json && JSON_NODE_HOLDS_OBJECT (answer->json))
    job->freed += vg_json_int (json_node_get_object (answer->json), "size");
  if (ok && job->kind == JOB_AUTO && job->step == 0)
    {
      job->step = 1;
      send_step (self);
      return;
    }
  finish (self, answer);
}

static void
send_step (VgStorage *self)
{
  Job *job = self->running;
  VgStorageParams params;
  g_autoptr (GArray) held = held_ids (self);
  g_autofree char *keep = NULL;
  JsonObject *req;

  switch (job->kind)
    {
    case JOB_AUTO:
      keep = g_settings_get_string (self->settings, "keep-media");
      vg_storage_params (g_settings_get_int (self->settings, "storage-limit-gb"), keep, &params);
      req = vg_storage_optimize_request (&params, job->step == 1, (gint64 *) held->data, held->len, FALSE);
      break;
    case JOB_CLEAR:
      vg_storage_clear_params (&params);
      req = vg_storage_optimize_request (&params, FALSE, (gint64 *) held->data, held->len, TRUE);
      break;
    default:
      req = vg_req ("getStorageStatistics");
      json_object_set_int_member (req, "chat_limit", 0);
    }
  g_clear_object (&job->token);
  job->token = g_object_new (G_TYPE_OBJECT, NULL);
  g_object_set_data (job->token, "vg-storage", self);
  vg_td_send (td (self), req, on_answer, job->token);
}

/* one at a time: a getStorageStatistics or a second optimizeStorage cancels the one under way (StorageManager) */
static void
run_next (VgStorage *self)
{
  if (self->running || !td (self))
    return;
  self->running = g_queue_pop_head (&self->jobs);
  if (self->running)
    send_step (self);
}

static void
push_job (VgStorage *self, Job *job)
{
  g_queue_push_tail (&self->jobs, job);
  run_next (self);
}

static void
run_auto (VgStorage *self)
{
  if (!self->ready || queued (self, JOB_AUTO))
    return;
  push_job (self, job_new (JOB_AUTO, NULL));
}

void
vg_storage_optimize (VgStorage *self)
{
  g_return_if_fail (VG_IS_STORAGE (self));
  run_auto (self);
}

static void
on_start (gpointer data)
{
  VgStorage *self = data;

  self->start_id = 0;
  run_auto (self);
}

static gboolean
on_hour (gpointer data)
{
  VgStorage *self = data;

  /* by the clock: a phone asleep does not count its night in a monotonic timer */
  if (self->ready && (!self->last_run || g_get_real_time () - self->last_run >= (gint64) VG_STORAGE_PERIOD * G_USEC_PER_SEC))
    run_auto (self);
  return G_SOURCE_CONTINUE;
}

static void
on_auth (VgStore *store, VgStorage *self)
{
  gboolean ready = g_str_equal (vg_store_get_auth (store), "authorizationStateReady");

  if (ready == self->ready)
    return;
  self->ready = ready;
  g_clear_handle_id (&self->start_id, g_source_remove);
  if (ready)
    self->start_id = g_timeout_add_seconds_once (START_DELAY, on_start, self);
  else
    {
      /* signed out: the next account's files are another folder's, and TDLib's client is a new one: what was asked
       * of the old one is not answered */
      g_hash_table_remove_all (self->parts);
      self->last_run = 0;
      if (self->running)
        finish (self, NULL);
    }
}

/* ---- over the limit after downloads ---- */

static void
on_fast_for_check (VgEvent *answer, gpointer owner)
{
  VgStorage *self = owner;
  JsonObject *o = answer->json && JSON_NODE_HOLDS_OBJECT (answer->json) ? json_node_get_object (answer->json) : NULL;
  gint64 used = 0;
  GHashTableIter iter;
  gpointer bytes;

  if (!o || g_str_equal (answer->type, "error"))
    return;
  used = vg_json_int (o, "files_size");
  g_hash_table_iter_init (&iter, self->parts);
  while (g_hash_table_iter_next (&iter, NULL, &bytes))
    used += GPOINTER_TO_SIZE (bytes);
  if (used > vg_storage_get_limit (self))
    {
      self->last_over = g_get_monotonic_time ();
      run_auto (self);
    }
}

static void
on_check (gpointer data)
{
  VgStorage *self = data;

  self->check_id = 0;
  if (!self->ready || queued (self, JOB_AUTO) ||
      (self->last_over && g_get_monotonic_time () - self->last_over < OVER_INTERVAL))
    return;
  vg_td_send (td (self), vg_req ("getStorageStatisticsFast"), on_fast_for_check, self);
}

static void
schedule_check (VgStorage *self)
{
  if (!self->check_id)
    self->check_id = g_timeout_add_seconds_once (CHECK_DELAY, on_check, self);
}

static void
on_file_changed (VgStore *store, int id, VgStorage *self)
{
  const VgFileInfo *file = vg_store_get_file (store, id);

  if (!file)
    return;
  if (file->complete)
    {
      /* TDLib's running count has a downloaded file from its end on */
      g_hash_table_remove (self->parts, GINT_TO_POINTER (id));
      if (file->size > 0)
        schedule_check (self);
    }
  else if (file->downloaded > 0)
    {
      /* a part (a stream's): not in the running count until TDLib scans the files */
      g_hash_table_insert (self->parts, GINT_TO_POINTER (id), GSIZE_TO_POINTER ((gsize) file->downloaded));
      schedule_check (self);
    }
  else
    g_hash_table_remove (self->parts, GINT_TO_POINTER (id));
}

/* ---- the settings ---- */

static void
on_settings_settled (gpointer data)
{
  VgStorage *self = data;

  self->settings_id = 0;
  run_auto (self);
}

static void
on_settings_changed (GSettings *settings, const char *key, VgStorage *self)
{
  /* a slider moved settles first */
  g_clear_handle_id (&self->settings_id, g_source_remove);
  self->settings_id = g_timeout_add_seconds_once (SETTINGS_DELAY, on_settings_settled, self);
}

/* ---- usage and Clear cache ---- */

typedef struct {
  VgStorageUsageReady ready;
  GWeakRef            owner;
} FastAsk;

static void
fast_ask_free (FastAsk *ask)
{
  g_weak_ref_clear (&ask->owner);
  g_free (ask);
}

/* TDLib answers a client's requests in turn: the oldest ask's */
static void
on_fast (VgEvent *answer, gpointer owner)
{
  VgStorage *self = owner;
  FastAsk *ask = g_queue_pop_head (&self->fast_asks);
  g_autoptr (GObject) asker = ask ? g_weak_ref_get (&ask->owner) : NULL;
  JsonObject *o = answer->json && JSON_NODE_HOLDS_OBJECT (answer->json) ? json_node_get_object (answer->json) : NULL;

  if (!ask)
    return;
  if (asker && o && !g_str_equal (answer->type, "error"))
    {
      VgStorageUsage usage = { 0 };
      GHashTableIter iter;
      gpointer bytes;

      usage.total = vg_json_int (o, "files_size");
      g_hash_table_iter_init (&iter, self->parts);
      while (g_hash_table_iter_next (&iter, NULL, &bytes))
        usage.total += GPOINTER_TO_SIZE (bytes);
      ask->ready (&usage, asker);
    }
  else if (asker)
    ask->ready (NULL, asker);
  fast_ask_free (ask);
}

void
vg_storage_get_usage (VgStorage *self, gboolean exact, VgStorageUsageReady ready, gpointer owner)
{
  g_return_if_fail (VG_IS_STORAGE (self));
  if (exact)
    {
      Job *job = job_new (JOB_STATS, owner);

      job->ready = ready;
      push_job (self, job);
    }
  else
    {
      /* getStorageStatisticsFast answers at once and cancels nothing: not queued behind the runs */
      FastAsk *ask = g_new0 (FastAsk, 1);

      ask->ready = ready;
      g_weak_ref_init (&ask->owner, owner);
      g_queue_push_tail (&self->fast_asks, ask);
      vg_td_send (td (self), vg_req ("getStorageStatisticsFast"), on_fast, self);
    }
}

void
vg_storage_clear (VgStorage *self, VgStorageCleared done, gpointer owner)
{
  Job *job;

  g_return_if_fail (VG_IS_STORAGE (self));
  job = job_new (JOB_CLEAR, owner);
  job->done = done;
  push_job (self, job);
}

gint64
vg_storage_get_limit (VgStorage *self)
{
  VgStorageParams params;

  vg_storage_params (g_settings_get_int (self->settings, "storage-limit-gb"), NULL, &params);
  return params.size;
}

guint
vg_storage_get_runs (VgStorage *self)
{
  return self->runs;
}

void
vg_storage_hold (VgStorage *self, gint64 chat_id)
{
  gpointer holds;
  gint64 *key;

  g_return_if_fail (VG_IS_STORAGE (self));
  if (!chat_id)
    return;
  holds = g_hash_table_lookup (self->held, &chat_id);
  key = g_new (gint64, 1);
  *key = chat_id;
  g_hash_table_replace (self->held, key, GINT_TO_POINTER (GPOINTER_TO_INT (holds) + 1));
}

void
vg_storage_release (VgStorage *self, gint64 chat_id)
{
  int holds;

  g_return_if_fail (VG_IS_STORAGE (self));
  if (!chat_id)
    return;
  holds = GPOINTER_TO_INT (g_hash_table_lookup (self->held, &chat_id));
  if (holds <= 1)
    g_hash_table_remove (self->held, &chat_id);
  else
    {
      gint64 *key = g_new (gint64, 1);

      *key = chat_id;
      g_hash_table_replace (self->held, key, GINT_TO_POINTER (holds - 1));
    }
}

/* ---- the object ---- */

static void
vg_storage_finalize (GObject *object)
{
  VgStorage *self = VG_STORAGE (object);

  if (default_storage == self)
    default_storage = NULL;
  g_clear_handle_id (&self->start_id, g_source_remove);
  g_clear_handle_id (&self->hourly_id, g_source_remove);
  g_clear_handle_id (&self->check_id, g_source_remove);
  g_clear_handle_id (&self->settings_id, g_source_remove);
  if (self->store)
    g_signal_handlers_disconnect_by_data (self->store, self);
  if (self->settings)
    g_signal_handlers_disconnect_by_data (self->settings, self);
  g_queue_clear_full (&self->jobs, (GDestroyNotify) job_free);
  g_queue_clear_full (&self->fast_asks, (GDestroyNotify) fast_ask_free);
  g_clear_pointer (&self->running, job_free);
  g_clear_pointer (&self->held, g_hash_table_unref);
  g_clear_pointer (&self->parts, g_hash_table_unref);
  g_clear_object (&self->store);
  g_clear_object (&self->settings);
  G_OBJECT_CLASS (vg_storage_parent_class)->finalize (object);
}

static void
vg_storage_class_init (VgStorageClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = vg_storage_finalize;
}

static void
vg_storage_init (VgStorage *self)
{
  self->held = g_hash_table_new_full (g_int64_hash, g_int64_equal, g_free, NULL);
  self->parts = g_hash_table_new (g_direct_hash, g_direct_equal);
  g_queue_init (&self->jobs);
  g_queue_init (&self->fast_asks);
}

VgStorage *
vg_storage_new (VgStore *store, GSettings *settings)
{
  VgStorage *self = g_object_new (VG_TYPE_STORAGE, NULL);

  self->store = g_object_ref (store);
  self->settings = g_object_ref (settings);
  if (!default_storage)
    default_storage = self;
  g_signal_connect (store, "auth-changed", G_CALLBACK (on_auth), self);
  g_signal_connect (store, "file-changed", G_CALLBACK (on_file_changed), self);
  g_signal_connect (settings, "changed::storage-limit-gb", G_CALLBACK (on_settings_changed), self);
  g_signal_connect (settings, "changed::keep-media", G_CALLBACK (on_settings_changed), self);
  self->hourly_id = g_timeout_add_seconds (3600, on_hour, self);
  on_auth (store, self);
  return self;
}

VgStorage *
vg_storage_get_default (void)
{
  return default_storage;
}
