/* VgHistory: deleted messages and earlier versions, kept on the device (vg-history.h). */
#include "vg-history.h"

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <sqlite3.h>
#include <string.h>

struct _VgHistory {
  sqlite3 *db;
  GMutex   lock;
  gint     keep_deleted, keep_edits;   /* atomic */
};

static const char schema[] =
  "PRAGMA journal_mode=WAL;"
  "PRAGMA synchronous=NORMAL;"
  "CREATE TABLE IF NOT EXISTS seen (chat INTEGER NOT NULL, id INTEGER NOT NULL, sender INTEGER, sender_chat INTEGER,"
  "  date INTEGER, kind INTEGER, outgoing INTEGER, text TEXT, name TEXT, PRIMARY KEY (chat, id)) WITHOUT ROWID;"
  "CREATE INDEX IF NOT EXISTS seen_date ON seen (date);"
  "CREATE TABLE IF NOT EXISTS deleted (chat INTEGER NOT NULL, id INTEGER NOT NULL, sender INTEGER,"
  "  sender_chat INTEGER, date INTEGER, kind INTEGER, outgoing INTEGER, text TEXT, name TEXT, deleted_at INTEGER,"
  "  PRIMARY KEY (chat, id)) WITHOUT ROWID;"
  "CREATE TABLE IF NOT EXISTS edits (chat INTEGER NOT NULL, id INTEGER NOT NULL, text TEXT, edited_at INTEGER);"
  "CREATE INDEX IF NOT EXISTS edits_message ON edits (chat, id);";

VgHistory *
vg_history_open (const char *path, GError **error)
{
  VgHistory *self = g_new0 (VgHistory, 1);
  g_autofree char *dir = g_path_get_dirname (path);
  char *message = NULL;

  g_mutex_init (&self->lock);
  self->keep_deleted = self->keep_edits = TRUE;
  g_mkdir_with_parents (dir, 0700);
  if (sqlite3_open_v2 (path, &self->db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, NULL)
        != SQLITE_OK ||
      sqlite3_exec (self->db, schema, NULL, NULL, &message) != SQLITE_OK)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s: %s", path,
                   message ? message : sqlite3_errmsg (self->db));
      sqlite3_free (message);
      vg_history_close (self);
      return NULL;
    }
  g_chmod (path, 0600);
  return self;
}

void
vg_history_close (VgHistory *self)
{
  if (!self)
    return;
  sqlite3_close (self->db);
  g_mutex_clear (&self->lock);
  g_free (self);
}

void
vg_history_set_keep (VgHistory *self, gboolean deleted, gboolean edits)
{
  g_atomic_int_set (&self->keep_deleted, deleted);
  g_atomic_int_set (&self->keep_edits, edits);
}

/* ---- notes, on TDLib's thread ---- */

static const char *
name_of (VgMessage *m)
{
  return m->file_name ? m->file_name : m->emoji ? m->emoji : m->service_text ? m->service_text : "";
}

static void
note (sqlite3_stmt *st, VgMessage *m)
{
  /* what is meant to go (self-destructing, auto-deleted) is never kept: not noted, so neither kept when deleted nor
   * its earlier texts when edited */
  if (!m->id || m->pending || m->failed || m->ephemeral)
    return;
  sqlite3_reset (st);
  sqlite3_bind_int64 (st, 1, m->chat_id);
  sqlite3_bind_int64 (st, 2, m->id);
  sqlite3_bind_int64 (st, 3, m->sender_id);
  sqlite3_bind_int (st, 4, m->sender_is_chat);
  sqlite3_bind_int64 (st, 5, m->date);
  sqlite3_bind_int (st, 6, m->kind);
  sqlite3_bind_int (st, 7, m->outgoing);
  sqlite3_bind_text (st, 8, m->text.text ? m->text.text : "", -1, SQLITE_TRANSIENT);
  sqlite3_bind_text (st, 9, name_of (m), -1, SQLITE_TRANSIENT);
  sqlite3_step (st);
}

static void
note_all (VgHistory *self, VgMessage **messages, guint n)
{
  sqlite3_stmt *st = NULL;

  if (!n)
    return;
  sqlite3_exec (self->db, "BEGIN", NULL, NULL, NULL);
  sqlite3_prepare_v2 (self->db, "INSERT OR REPLACE INTO seen (chat, id, sender, sender_chat, date, kind, outgoing, "
                                "text, name) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)", -1, &st, NULL);
  for (guint i = 0; i < n; i++)
    if (messages[i])
      note (st, messages[i]);
  sqlite3_finalize (st);
  sqlite3_exec (self->db, "COMMIT", NULL, NULL, NULL);
}

/* the content changed: the text it had becomes an earlier version when it is not the same */
static void
edited (VgHistory *self, gint64 chat, gint64 id, VgMessage *content)
{
  sqlite3_stmt *st = NULL;
  g_autofree char *old = NULL;

  sqlite3_prepare_v2 (self->db, "SELECT text FROM seen WHERE chat = ? AND id = ?", -1, &st, NULL);
  sqlite3_bind_int64 (st, 1, chat);
  sqlite3_bind_int64 (st, 2, id);
  if (sqlite3_step (st) == SQLITE_ROW)
    old = g_strdup ((const char *) sqlite3_column_text (st, 0));
  sqlite3_finalize (st);
  if (!old)
    return;
  if (g_strcmp0 (old, content->text.text) != 0 && g_atomic_int_get (&self->keep_edits))
    {
      sqlite3_prepare_v2 (self->db, "INSERT INTO edits (chat, id, text, edited_at) VALUES (?, ?, ?, ?)", -1, &st,
                          NULL);
      sqlite3_bind_int64 (st, 1, chat);
      sqlite3_bind_int64 (st, 2, id);
      sqlite3_bind_text (st, 3, old, -1, SQLITE_TRANSIENT);
      sqlite3_bind_int64 (st, 4, g_get_real_time () / G_USEC_PER_SEC);
      sqlite3_step (st);
      sqlite3_finalize (st);
    }
  sqlite3_prepare_v2 (self->db, "UPDATE seen SET text = ?, kind = ? WHERE chat = ? AND id = ?", -1, &st, NULL);
  sqlite3_bind_text (st, 1, content->text.text ? content->text.text : "", -1, SQLITE_TRANSIENT);
  sqlite3_bind_int (st, 2, content->kind);
  sqlite3_bind_int64 (st, 3, chat);
  sqlite3_bind_int64 (st, 4, id);
  sqlite3_step (st);
  sqlite3_finalize (st);
}

static void
deleted (VgHistory *self, gint64 chat, GArray *ids)
{
  sqlite3_stmt *st = NULL;

  if (!g_atomic_int_get (&self->keep_deleted))
    return;
  sqlite3_exec (self->db, "BEGIN", NULL, NULL, NULL);
  sqlite3_prepare_v2 (self->db, "INSERT OR IGNORE INTO deleted (chat, id, sender, sender_chat, date, kind, outgoing,"
                                " text, name, deleted_at) SELECT chat, id, sender, sender_chat, date, kind, outgoing,"
                                " text, name, ? FROM seen WHERE chat = ? AND id = ?", -1, &st, NULL);
  for (guint i = 0; i < ids->len; i++)
    {
      sqlite3_reset (st);
      sqlite3_bind_int64 (st, 1, g_get_real_time () / G_USEC_PER_SEC);
      sqlite3_bind_int64 (st, 2, chat);
      sqlite3_bind_int64 (st, 3, g_array_index (ids, gint64, i));
      sqlite3_step (st);
    }
  sqlite3_finalize (st);
  sqlite3_exec (self->db, "COMMIT", NULL, NULL, NULL);
}

void
vg_history_hook (VgEvent *event, gpointer data)
{
  VgHistory *self = data;

  if (!self || (!g_atomic_int_get (&self->keep_deleted) && !g_atomic_int_get (&self->keep_edits)))
    return;
  g_mutex_lock (&self->lock);
  switch (event->kind)
    {
    case VG_EVENT_NEW_MESSAGE:
    case VG_EVENT_MESSAGE_SENT:
    case VG_EVENT_CHAT_LAST_MESSAGE:
      note_all (self, &event->message, event->message ? 1 : 0);
      break;
    case VG_EVENT_NEW_CHAT:
      note_all (self, &event->chat->last_message, event->chat->last_message ? 1 : 0);
      break;
    case VG_EVENT_ANSWER:
      if (event->messages)
        note_all (self, (VgMessage **) event->messages->pdata, event->messages->len);
      else if (event->message)
        note_all (self, &event->message, 1);
      break;
    case VG_EVENT_MESSAGE_CONTENT:
      edited (self, event->chat_id, event->id, event->message);
      break;
    case VG_EVENT_MESSAGES_DELETED:
      if (event->flag)
        deleted (self, event->chat_id, event->ids);
      break;
    default:
      break;
    }
  g_mutex_unlock (&self->lock);
}

/* ---- reading ---- */

GPtrArray *
vg_history_deleted_in (VgHistory *self, gint64 chat, gint64 from, gint64 to)
{
  GPtrArray *out = g_ptr_array_new_with_free_func (g_object_unref);
  sqlite3_stmt *st = NULL;

  g_mutex_lock (&self->lock);
  sqlite3_prepare_v2 (self->db, "SELECT id, sender, sender_chat, date, kind, outgoing, text, name FROM deleted "
                                "WHERE chat = ? AND id >= ? AND id <= ? ORDER BY id", -1, &st, NULL);
  sqlite3_bind_int64 (st, 1, chat);
  sqlite3_bind_int64 (st, 2, from);
  sqlite3_bind_int64 (st, 3, to ? to : G_MAXINT64);
  while (sqlite3_step (st) == SQLITE_ROW)
    {
      VgMessage *m = g_object_new (VG_TYPE_MESSAGE, NULL);
      const char *name = (const char *) sqlite3_column_text (st, 7);

      m->chat_id = chat;
      m->id = sqlite3_column_int64 (st, 0);
      m->sender_id = sqlite3_column_int64 (st, 1);
      m->sender_is_chat = sqlite3_column_int (st, 2);
      m->date = sqlite3_column_int64 (st, 3);
      m->kind = sqlite3_column_int (st, 4);
      m->outgoing = sqlite3_column_int (st, 5);
      m->text.text = g_strdup ((const char *) sqlite3_column_text (st, 6));
      vg_file_info_init_from_json (&m->file, NULL);
      vg_file_info_init_from_json (&m->thumb, NULL);
      /* the media is not kept: a kept photo is its caption and its kind */
      if (m->kind == VG_CONTENT_SERVICE)
        m->service = VG_SERVICE_OTHER;
      if (name && *name)
        {
          if (m->kind == VG_CONTENT_STICKER)
            m->emoji = g_strdup (name);
          else if (m->kind == VG_CONTENT_SERVICE || m->kind == VG_CONTENT_CONTACT || m->kind == VG_CONTENT_LOCATION)
            m->service_text = g_strdup (name);
          else
            m->file_name = g_strdup (name);
        }
      m->deleted = TRUE;
      g_ptr_array_add (out, m);
    }
  sqlite3_finalize (st);
  g_mutex_unlock (&self->lock);
  return out;
}

GHashTable *
vg_history_edit_counts (VgHistory *self, gint64 chat, const gint64 *ids, guint n)
{
  GHashTable *counts = g_hash_table_new_full (g_int64_hash, g_int64_equal, g_free, NULL);
  sqlite3_stmt *st = NULL;
  gint64 lo = G_MAXINT64, hi = 0;

  for (guint i = 0; i < n; i++)
    {
      lo = MIN (lo, ids[i]);
      hi = MAX (hi, ids[i]);
    }
  if (!n)
    return counts;
  g_mutex_lock (&self->lock);
  sqlite3_prepare_v2 (self->db, "SELECT id, count (*) FROM edits WHERE chat = ? AND id >= ? AND id <= ? GROUP BY id",
                      -1, &st, NULL);
  sqlite3_bind_int64 (st, 1, chat);
  sqlite3_bind_int64 (st, 2, lo);
  sqlite3_bind_int64 (st, 3, hi);
  while (sqlite3_step (st) == SQLITE_ROW)
    {
      gint64 id = sqlite3_column_int64 (st, 0);

      g_hash_table_insert (counts, g_memdup2 (&id, sizeof id), GINT_TO_POINTER (sqlite3_column_int (st, 1)));
    }
  sqlite3_finalize (st);
  g_mutex_unlock (&self->lock);
  return counts;
}

static void
edit_clear (gpointer data)
{
  g_free (((VgEdit *) data)->text);
}

GArray *
vg_history_edits (VgHistory *self, gint64 chat, gint64 id)
{
  GArray *edits = g_array_new (FALSE, TRUE, sizeof (VgEdit));
  sqlite3_stmt *st = NULL;

  g_array_set_clear_func (edits, edit_clear);
  g_mutex_lock (&self->lock);
  sqlite3_prepare_v2 (self->db, "SELECT text, edited_at FROM edits WHERE chat = ? AND id = ? ORDER BY rowid DESC",
                      -1, &st, NULL);
  sqlite3_bind_int64 (st, 1, chat);
  sqlite3_bind_int64 (st, 2, id);
  while (sqlite3_step (st) == SQLITE_ROW)
    {
      VgEdit edit = { g_strdup ((const char *) sqlite3_column_text (st, 0)), sqlite3_column_int64 (st, 1) };

      g_array_append_val (edits, edit);
    }
  sqlite3_finalize (st);
  g_mutex_unlock (&self->lock);
  return edits;
}

guint
vg_history_count_deleted (VgHistory *self)
{
  sqlite3_stmt *st = NULL;
  guint n = 0;

  g_mutex_lock (&self->lock);
  sqlite3_prepare_v2 (self->db, "SELECT count (*) FROM deleted", -1, &st, NULL);
  if (sqlite3_step (st) == SQLITE_ROW)
    n = sqlite3_column_int (st, 0);
  sqlite3_finalize (st);
  g_mutex_unlock (&self->lock);
  return n;
}

void
vg_history_clear (VgHistory *self)
{
  g_mutex_lock (&self->lock);
  sqlite3_exec (self->db, "DELETE FROM deleted; DELETE FROM edits; VACUUM", NULL, NULL, NULL);
  g_mutex_unlock (&self->lock);
}

void
vg_history_prune (VgHistory *self)
{
  sqlite3_stmt *st = NULL;

  g_mutex_lock (&self->lock);
  sqlite3_prepare_v2 (self->db, "DELETE FROM seen WHERE date < ?", -1, &st, NULL);
  sqlite3_bind_int64 (st, 1, g_get_real_time () / G_USEC_PER_SEC - VG_HISTORY_DAYS * 86400);
  sqlite3_step (st);
  sqlite3_finalize (st);
  g_mutex_unlock (&self->lock);
}

/* ---- on a worker ---- */

typedef struct {
  VgHistory      *history;
  gint64          chat, from, to;
  GArray         *ids;
  VgHistoryLoaded done;
  GPtrArray      *deleted;
  GHashTable     *edits;
} Load;

static void
load_free (gpointer data)
{
  Load *load = data;

  g_clear_pointer (&load->ids, g_array_unref);
  g_clear_pointer (&load->deleted, g_ptr_array_unref);
  g_clear_pointer (&load->edits, g_hash_table_unref);
  g_free (load);
}

static void
load_thread (GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  Load *load = data;

  load->deleted = vg_history_deleted_in (load->history, load->chat, load->from, load->to);
  load->edits = vg_history_edit_counts (load->history, load->chat, (gint64 *) load->ids->data, load->ids->len);
  g_task_return_boolean (task, TRUE);
}

static void
load_done (GObject *source, GAsyncResult *result, gpointer data)
{
  Load *load = g_task_get_task_data (G_TASK (result));

  if (source)
    load->done (load->deleted, load->edits, source);
}

void
vg_history_load_async (VgHistory *self, gint64 chat, gint64 from, gint64 to, GArray *ids, GObject *owner,
                       VgHistoryLoaded done)
{
  g_autoptr (GTask) task = g_task_new (owner, NULL, load_done, NULL);
  Load *load = g_new0 (Load, 1);

  load->history = self;
  load->chat = chat;
  load->from = from;
  load->to = to;
  load->ids = g_array_ref (ids);
  load->done = done;
  g_task_set_task_data (task, load, load_free);
  g_task_run_in_thread (task, load_thread);
}
