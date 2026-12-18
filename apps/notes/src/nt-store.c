/* The notes' files (nt-store.h). */
#include "nt-store.h"

#include <errno.h>
#include <glib/gstdio.h>
#include <string.h>
#include <unistd.h>

#define G_LOG_DOMAIN_STORE "vibeos-notes"

struct _NtStore {
  GObject parent;
  char *dir, *notes_dir, *attachments_dir, *damaged_dir, *labels_path;
  GHashTable *notes;            /* id -> NtNote */
  GPtrArray *labels;            /* NtLabel, by name */
  char *labels_saved;
  guint recovered, lost;
  /* the writer: one thread, in order; a file's newest pending write replaces the older ones */
  GThreadPool *writer;
  GMutex lock;
  GCond idle;
  GHashTable *pending;          /* path -> Write */
  guint queued;                 /* writes pushed and not done */
  GFileMonitor *monitor;
  gboolean reader;              /* reads only: another program (the reminder service) beside the app */
};

typedef struct {
  char *data;                   /* NULL: delete the file (and its backup) */
} Write;

enum { NOTE_ADDED, NOTE_CHANGED, NOTE_REMOVED, LABELS_CHANGED, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE (NtStore, nt_store, G_TYPE_OBJECT)

static void
label_free (NtLabel *label)
{
  g_free (label->id);
  g_free (label->name);
  g_free (label);
}

static void
write_free (Write *w)
{
  g_free (w->data);
  g_free (w);
}

/* ---- writing ------------------------------------------------------------------------------------------------------- */

gboolean
nt_store_write_file (const char *path, const char *data, GError **error)
{
  g_autofree char *bak = g_strconcat (path, ".bak", NULL);
  g_autofree char *bak_tmp = g_strconcat (path, ".bak~", NULL);

  /* the old file stays as the backup: a second name for it, made under a temporary name and renamed, so a backup
   * is always whole */
  if (g_file_test (path, G_FILE_TEST_EXISTS))
    {
      g_unlink (bak_tmp);
      if (link (path, bak_tmp) == 0)
        g_rename (bak_tmp, bak);
      else
        {
          /* a file system without hard links: a copy */
          g_autofree char *old = NULL;
          gsize len;

          if (g_file_get_contents (path, &old, &len, NULL)
              && g_file_set_contents_full (bak_tmp, old, len, G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL))
            g_rename (bak_tmp, bak);
        }
    }
  return g_file_set_contents_full (path, data, -1, G_FILE_SET_CONTENTS_CONSISTENT | G_FILE_SET_CONTENTS_DURABLE,
                                   0600, error);
}

static void
delete_file (const char *path)
{
  g_autofree char *bak = g_strconcat (path, ".bak", NULL);

  /* the backup first: a crash between the two leaves the note, not a backup that would bring it back */
  g_unlink (bak);
  g_unlink (path);
}

static void
writer_run (gpointer data, gpointer user_data)
{
  g_autofree char *path = data;
  NtStore *self = user_data;
  Write *w;

  g_mutex_lock (&self->lock);
  w = g_hash_table_lookup (self->pending, path);
  if (w)
    g_hash_table_steal (self->pending, path);
  g_mutex_unlock (&self->lock);

  if (w)
    {
      g_autoptr(GError) error = NULL;

      if (!w->data)
        delete_file (path);
      else if (!nt_store_write_file (path, w->data, &error))
        g_warning ("%s: %s", path, error->message);
      write_free (w);
    }

  g_mutex_lock (&self->lock);
  if (--self->queued == 0)
    g_cond_broadcast (&self->idle);
  g_mutex_unlock (&self->lock);
}

/* `data` NULL deletes the file */
static void
queue_write (NtStore *self, const char *path, const char *data)
{
  Write *w;
  gboolean was_pending;

  if (self->reader)
    {
      g_critical ("A reader of the notes does not write them (%s)", path);
      return;
    }
  w = g_new0 (Write, 1);
  w->data = g_strdup (data);
  g_mutex_lock (&self->lock);
  was_pending = g_hash_table_contains (self->pending, path);
  g_hash_table_replace (self->pending, g_strdup (path), w);
  if (!was_pending)
    self->queued++;
  g_mutex_unlock (&self->lock);
  if (!was_pending)
    g_thread_pool_push (self->writer, g_strdup (path), NULL);
}

void
nt_store_flush (NtStore *self)
{
  g_mutex_lock (&self->lock);
  while (self->queued > 0)
    g_cond_wait (&self->idle, &self->lock);
  g_mutex_unlock (&self->lock);
}

static char *
note_path (NtStore *self, const char *id)
{
  g_autofree char *name = g_strconcat (id, ".json", NULL);

  return g_build_filename (self->notes_dir, name, NULL);
}

static void
write_note (NtStore *self, NtNote *note)
{
  g_autofree char *path = note_path (self, note->id);

  g_free (note->saved);
  note->saved = nt_note_to_json (note);
  queue_write (self, path, note->saved);
}

static void
write_labels (NtStore *self)
{
  g_autoptr(GString) s = g_string_new ("{\n  \"format\" : 1,\n  \"labels\" : [");
  g_autoptr(JsonGenerator) gen = json_generator_new ();

  for (guint i = 0; i < self->labels->len; i++)
    {
      NtLabel *label = self->labels->pdata[i];
      g_autoptr(JsonNode) id = json_node_init_string (json_node_alloc (), label->id);
      g_autoptr(JsonNode) name = json_node_init_string (json_node_alloc (), label->name);
      g_autofree char *id_s = NULL, *name_s = NULL;

      json_generator_set_root (gen, id);
      id_s = json_generator_to_data (gen, NULL);
      json_generator_set_root (gen, name);
      name_s = json_generator_to_data (gen, NULL);
      g_string_append_printf (s, "%s\n    { \"id\" : %s, \"name\" : %s }", i ? "," : "", id_s, name_s);
    }
  g_string_append (s, "\n  ]\n}\n");
  g_free (self->labels_saved);
  self->labels_saved = g_strdup (s->str);
  queue_write (self, self->labels_path, s->str);
}

/* ---- reading ------------------------------------------------------------------------------------------------------- */

/* a file that could not be read goes to damaged/, under a name of its own */
static void
set_aside (NtStore *self, const char *path)
{
  g_autofree char *base = g_path_get_basename (path);
  g_autoptr(GDateTime) now = g_date_time_new_now_local ();
  g_autofree char *stamp = g_date_time_format (now, "%Y%m%d-%H%M%S");
  g_autofree char *name = g_strdup_printf ("%s-%s-%04x", stamp, base, g_random_int () & 0xffff);
  g_autofree char *to = g_build_filename (self->damaged_dir, name, NULL);

  if (self->reader)
    return;
  g_mkdir_with_parents (self->damaged_dir, 0700);
  if (g_rename (path, to) != 0)
    g_warning ("%s: %s", path, g_strerror (errno));
  else
    g_message ("%s could not be read: kept as %s", path, to);
}

static NtNote *
read_note_file (const char *path, char **contents, GError **error)
{
  g_autofree char *data = NULL;
  gsize len;
  NtNote *note;

  if (!g_file_get_contents (path, &data, &len, error))
    return NULL;
  note = nt_note_from_json (data, len, error);
  if (note && contents)
    *contents = g_steal_pointer (&data);
  return note;
}

static void
load_note (NtStore *self, const char *name)
{
  g_autofree char *path = g_build_filename (self->notes_dir, name, NULL);
  g_autofree char *bak = g_strconcat (path, ".bak", NULL);
  g_autofree char *id = g_strndup (name, strlen (name) - strlen (".json"));
  g_autofree char *contents = NULL;
  g_autoptr(GError) error = NULL;
  NtNote *note = read_note_file (path, &contents, &error);

  if (!note)
    {
      /* damaged: the note as it was before its last write, and the damaged file kept aside */
      g_warning ("%s: %s", path, error->message);
      g_clear_pointer (&contents, g_free);
      note = read_note_file (bak, &contents, NULL);
      set_aside (self, path);
      if (!note)
        {
          self->lost++;
          return;
        }
      self->recovered++;
      g_free (note->id);
      note->id = g_strdup (id);
      g_hash_table_replace (self->notes, note->id, note);
      if (!self->reader)
        write_note (self, note);
      return;
    }
  if (g_strcmp0 (note->id, id))
    {
      /* the file's name is the note's id */
      g_free (note->id);
      note->id = g_strdup (id);
    }
  note->saved = g_steal_pointer (&contents);
  g_hash_table_replace (self->notes, note->id, note);
}

static gboolean
read_labels_file (NtStore *self, const char *path, char **contents)
{
  g_autoptr(JsonParser) parser = json_parser_new ();
  g_autofree char *data = NULL;
  JsonNode *root, *list;
  gsize len;

  if (!g_file_get_contents (path, &data, &len, NULL) || !json_parser_load_from_data (parser, data, len, NULL))
    return FALSE;
  root = json_parser_get_root (parser);
  if (!root || !JSON_NODE_HOLDS_OBJECT (root))
    return FALSE;
  list = json_object_get_member (json_node_get_object (root), "labels");
  g_ptr_array_set_size (self->labels, 0);
  for (guint i = 0; list && JSON_NODE_HOLDS_ARRAY (list) && i < json_array_get_length (json_node_get_array (list)); i++)
    {
      JsonNode *n = json_array_get_element (json_node_get_array (list), i);
      JsonObject *o;
      const char *id, *name;
      NtLabel *label;

      if (!JSON_NODE_HOLDS_OBJECT (n))
        continue;
      o = json_node_get_object (n);
      id = json_object_get_string_member_with_default (o, "id", NULL);
      name = json_object_get_string_member_with_default (o, "name", NULL);
      if (!id || !*id || !name || !*name)
        continue;
      label = g_new0 (NtLabel, 1);
      label->id = g_strdup (id);
      label->name = g_strdup (name);
      g_ptr_array_add (self->labels, label);
    }
  if (contents)
    *contents = g_steal_pointer (&data);
  return TRUE;
}

static int
label_cmp (gconstpointer a, gconstpointer b)
{
  const NtLabel *la = *(NtLabel **) a, *lb = *(NtLabel **) b;
  g_autofree char *ka = g_utf8_collate_key (la->name, -1);
  g_autofree char *kb = g_utf8_collate_key (lb->name, -1);

  return strcmp (ka, kb);
}

static void
load_labels (NtStore *self)
{
  g_autofree char *bak = g_strconcat (self->labels_path, ".bak", NULL);
  g_autofree char *contents = NULL;

  if (!g_file_test (self->labels_path, G_FILE_TEST_EXISTS))
    return;
  if (!read_labels_file (self, self->labels_path, &contents))
    {
      g_warning ("%s could not be read", self->labels_path);
      set_aside (self, self->labels_path);
      if (read_labels_file (self, bak, NULL))
        {
          self->recovered++;
          if (!self->reader)
            write_labels (self);
        }
      return;
    }
  g_ptr_array_sort (self->labels, label_cmp);
  self->labels_saved = g_steal_pointer (&contents);
}

static void
load (NtStore *self)
{
  g_autoptr(GDir) d = g_dir_open (self->notes_dir, 0, NULL);
  g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func (g_free);
  const char *name;

  while (d && (name = g_dir_read_name (d)))
    g_ptr_array_add (names, g_strdup (name));
  for (guint i = 0; i < names->len; i++)
    {
      const char *n = names->pdata[i];
      g_autofree char *path = g_build_filename (self->notes_dir, n, NULL);

      if (g_str_has_suffix (n, ".json") && n[0] != '.')
        load_note (self, n);
      else if (g_str_has_suffix (n, ".json.bak"))
        {
          /* a backup whose note is gone (deleted, the backup was to go first): a backup alone is not brought back,
           * unless its note is missing and nothing deleted it, which a write never does */
          g_autofree char *note = g_strndup (path, strlen (path) - strlen (".bak"));

          if (!g_file_test (note, G_FILE_TEST_EXISTS) && !self->reader)
            g_unlink (path);
        }
      else if ((strstr (n, ".json.") || strstr (n, ".json~")) && !self->reader)
        /* a write's temporary file, left by a crash before its rename: the note itself is whole (a reader leaves
         * them: one may be the app's write in progress) */
        g_unlink (path);
    }
  load_labels (self);
}

/* ---- the store ----------------------------------------------------------------------------------------------------- */

static void
nt_store_finalize (GObject *object)
{
  NtStore *self = NT_STORE (object);

  if (self->monitor)
    {
      g_file_monitor_cancel (self->monitor);
      g_object_unref (self->monitor);
    }
  g_thread_pool_free (self->writer, FALSE, TRUE);
  g_hash_table_unref (self->pending);
  g_mutex_clear (&self->lock);
  g_cond_clear (&self->idle);
  g_hash_table_unref (self->notes);
  g_ptr_array_unref (self->labels);
  g_free (self->labels_saved);
  g_free (self->dir);
  g_free (self->notes_dir);
  g_free (self->attachments_dir);
  g_free (self->damaged_dir);
  g_free (self->labels_path);
  G_OBJECT_CLASS (nt_store_parent_class)->finalize (object);
}

static void
nt_store_class_init (NtStoreClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = nt_store_finalize;
  signals[NOTE_ADDED] = g_signal_new ("note-added", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                      NULL, G_TYPE_NONE, 1, G_TYPE_POINTER);
  signals[NOTE_CHANGED] = g_signal_new ("note-changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                        NULL, G_TYPE_NONE, 1, G_TYPE_POINTER);
  signals[NOTE_REMOVED] = g_signal_new ("note-removed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                        NULL, G_TYPE_NONE, 1, G_TYPE_STRING);
  signals[LABELS_CHANGED] = g_signal_new ("labels-changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                          NULL, NULL, G_TYPE_NONE, 0);
}

static void
nt_store_init (NtStore *self)
{
  self->notes = g_hash_table_new_full (g_str_hash, g_str_equal, NULL, (GDestroyNotify) nt_note_unref);
  self->labels = g_ptr_array_new_with_free_func ((GDestroyNotify) label_free);
  g_mutex_init (&self->lock);
  g_cond_init (&self->idle);
  self->pending = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, (GDestroyNotify) write_free);
  /* one thread: the writes in the order they were queued */
  self->writer = g_thread_pool_new (writer_run, self, 1, FALSE, NULL);
}

char *
nt_store_default_dir (void)
{
  return g_build_filename (g_get_user_data_dir (), "vibeos-notes", NULL);
}

static NtStore *
store_new (const char *dir, gboolean reader, GError **error)
{
  NtStore *self = g_object_new (NT_TYPE_STORE, NULL);

  self->reader = reader;
  self->dir = g_strdup (dir);
  self->notes_dir = g_build_filename (dir, "notes", NULL);
  self->attachments_dir = g_build_filename (dir, "attachments", NULL);
  self->damaged_dir = g_build_filename (dir, "damaged", NULL);
  self->labels_path = g_build_filename (dir, "labels.json", NULL);
  if (g_mkdir_with_parents (self->notes_dir, 0700) != 0)
    {
      int e = errno;

      g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (e), "%s: %s", self->notes_dir, g_strerror (e));
      g_object_unref (self);
      return NULL;
    }
  load (self);
  return self;
}

NtStore *
nt_store_new (const char *dir, GError **error)
{
  return store_new (dir, FALSE, error);
}

NtStore *
nt_store_new_reader (const char *dir, GError **error)
{
  return store_new (dir, TRUE, error);
}

const char *
nt_store_get_dir (NtStore *self)
{
  return self->dir;
}

GPtrArray *
nt_store_get_notes (NtStore *self)
{
  GPtrArray *notes = g_ptr_array_new ();
  GHashTableIter iter;
  gpointer value;

  g_hash_table_iter_init (&iter, self->notes);
  while (g_hash_table_iter_next (&iter, NULL, &value))
    g_ptr_array_add (notes, value);
  return notes;
}

NtNote *
nt_store_lookup (NtStore *self, const char *id)
{
  return id ? g_hash_table_lookup (self->notes, id) : NULL;
}

guint
nt_store_get_recovered (NtStore *self)
{
  return self->recovered;
}

guint
nt_store_get_lost (NtStore *self)
{
  return self->lost;
}

static double
top_order (NtStore *self)
{
  GHashTableIter iter;
  gpointer value;
  double top = 0;

  g_hash_table_iter_init (&iter, self->notes);
  while (g_hash_table_iter_next (&iter, NULL, &value))
    top = MAX (top, ((NtNote *) value)->order);
  return top;
}

NtNote *
nt_store_create (NtStore *self)
{
  NtNote *note = nt_note_new (NULL);

  note->order = top_order (self) + 1;
  g_hash_table_replace (self->notes, note->id, note);
  g_signal_emit (self, signals[NOTE_ADDED], 0, note);
  return note;
}

void
nt_store_save (NtStore *self, NtNote *note)
{
  g_return_if_fail (g_hash_table_lookup (self->notes, note->id) == note);
  write_note (self, note);
  g_signal_emit (self, signals[NOTE_CHANGED], 0, note);
}

void
nt_store_touch (NtStore *self, NtNote *note)
{
  note->edited = g_get_real_time ();
  nt_store_save (self, note);
}

static void
remove_tree (const char *path)
{
  g_autoptr(GDir) d = g_dir_open (path, 0, NULL);
  const char *name;

  while (d && (name = g_dir_read_name (d)))
    {
      g_autofree char *child = g_build_filename (path, name, NULL);

      if (g_file_test (child, G_FILE_TEST_IS_DIR) && !g_file_test (child, G_FILE_TEST_IS_SYMLINK))
        remove_tree (child);
      else
        g_unlink (child);
    }
  g_rmdir (path);
}

void
nt_store_delete (NtStore *self, NtNote *note)
{
  g_autofree char *id = g_strdup (note->id);
  g_autofree char *path = note_path (self, id);
  g_autofree char *att = g_build_filename (self->attachments_dir, id, NULL);

  if (g_hash_table_lookup (self->notes, id) != note)
    return;
  queue_write (self, path, NULL);
  /* the attachments after the note's file is gone: wait for it, so a crash never leaves a note without them */
  nt_store_flush (self);
  remove_tree (att);
  g_hash_table_remove (self->notes, id);
  g_signal_emit (self, signals[NOTE_REMOVED], 0, id);
}

static void
copy_tree (const char *from, const char *to)
{
  g_autoptr(GDir) d = g_dir_open (from, 0, NULL);
  const char *name;

  if (!d)
    return;
  g_mkdir_with_parents (to, 0700);
  while ((name = g_dir_read_name (d)))
    {
      g_autofree char *src = g_build_filename (from, name, NULL);
      g_autofree char *dst = g_build_filename (to, name, NULL);
      g_autoptr(GFile) s = g_file_new_for_path (src);
      g_autoptr(GFile) t = g_file_new_for_path (dst);

      if (g_file_test (src, G_FILE_TEST_IS_REGULAR))
        g_file_copy (s, t, G_FILE_COPY_OVERWRITE, NULL, NULL, NULL, NULL);
    }
}

NtNote *
nt_store_copy (NtStore *self, NtNote *note)
{
  NtNote *copy = nt_note_copy (note, NULL);
  g_autofree char *from = g_build_filename (self->attachments_dir, note->id, NULL);
  g_autofree char *to = g_build_filename (self->attachments_dir, copy->id, NULL);

  copy_tree (from, to);
  copy->created = copy->edited = g_get_real_time ();
  copy->order = top_order (self) + 1;
  copy->pinned = FALSE;
  copy->reminder.fired = 0;
  g_hash_table_replace (self->notes, copy->id, copy);
  g_signal_emit (self, signals[NOTE_ADDED], 0, copy);
  nt_store_save (self, copy);
  return copy;
}

void
nt_store_trash (NtStore *self, NtNote *note, gint64 now)
{
  note->trashed = now;
  note->pinned = FALSE;
  nt_store_save (self, note);
}

void
nt_store_restore (NtStore *self, NtNote *note)
{
  note->trashed = 0;
  nt_store_save (self, note);
}

guint
nt_store_expire_trash (NtStore *self, gint64 now)
{
  g_autoptr(GPtrArray) notes = nt_store_get_notes (self);
  guint n = 0;

  for (guint i = 0; i < notes->len; i++)
    {
      NtNote *note = notes->pdata[i];

      if (note->trashed && now - note->trashed >= NT_TRASH_DAYS * 86400)
        {
          nt_store_delete (self, note);
          n++;
        }
    }
  return n;
}

gint64
nt_store_next_expiry (NtStore *self)
{
  GHashTableIter iter;
  gpointer value;
  gint64 next = 0;

  g_hash_table_iter_init (&iter, self->notes);
  while (g_hash_table_iter_next (&iter, NULL, &value))
    {
      NtNote *note = value;

      if (note->trashed && (!next || note->trashed + NT_TRASH_DAYS * 86400 < next))
        next = note->trashed + NT_TRASH_DAYS * 86400;
    }
  return next;
}

void
nt_store_empty_trash (NtStore *self)
{
  g_autoptr(GPtrArray) notes = nt_store_get_notes (self);

  for (guint i = 0; i < notes->len; i++)
    if (((NtNote *) notes->pdata[i])->trashed)
      nt_store_delete (self, notes->pdata[i]);
}

void
nt_store_move_to_top (NtStore *self, NtNote *note)
{
  note->order = top_order (self) + 1;
  nt_store_save (self, note);
}

void
nt_store_move_before (NtStore *self, NtNote *note, NtNote *before)
{
  GHashTableIter iter;
  gpointer value;
  gboolean found = FALSE;
  double above = 0;

  /* between `before` and the note just above it */
  g_hash_table_iter_init (&iter, self->notes);
  while (g_hash_table_iter_next (&iter, NULL, &value))
    {
      NtNote *n = value;

      if (n != note && n->order > before->order && (!found || n->order < above))
        above = n->order, found = TRUE;
    }
  note->order = found ? (before->order + above) / 2 : before->order + 1;
  nt_store_save (self, note);
}

/* ---- attachments --------------------------------------------------------------------------------------------------- */

char *
nt_store_attachment_dir (NtStore *self, NtNote *note)
{
  char *dir = g_build_filename (self->attachments_dir, note->id, NULL);

  g_mkdir_with_parents (dir, 0700);
  return dir;
}

char *
nt_store_attachment_path (NtStore *self, NtNote *note, const char *file)
{
  return g_build_filename (self->attachments_dir, note->id, file, NULL);
}

char *
nt_store_new_attachment_name (NtStore *self, NtNote *note, const char *prefix, const char *ext)
{
  g_autoptr(GDateTime) now = g_date_time_new_now_local ();
  g_autofree char *stamp = g_date_time_format (now, "%Y%m%d-%H%M%S");

  for (;;)
    {
      char *name = g_strdup_printf ("%s-%s-%04x.%s", prefix, stamp, g_random_int () & 0xffff, ext);
      g_autofree char *path = nt_store_attachment_path (self, note, name);

      if (!g_file_test (path, G_FILE_TEST_EXISTS))
        return name;
      g_free (name);
    }
}

NtAttachment *
nt_store_import (NtStore *self, NtNote *note, NtAttachmentKind kind, const char *source, GError **error)
{
  g_autofree char *dir = nt_store_attachment_dir (self, note);
  g_autofree char *base = g_path_get_basename (source);
  const char *dot = strrchr (base, '.');
  g_autofree char *ext = g_ascii_strdown (dot && dot[1] && strlen (dot) <= 6 ? dot + 1 : "bin", -1);
  g_autofree char *name = nt_store_new_attachment_name (self, note,
                                                        kind == NT_ATTACHMENT_AUDIO ? "audio" : "image", ext);
  g_autofree char *path = g_build_filename (dir, name, NULL);
  g_autoptr(GFile) from = g_file_new_for_path (source);
  g_autoptr(GFile) to = g_file_new_for_path (path);
  NtAttachment *a;

  if (!g_file_copy (from, to, G_FILE_COPY_NONE, NULL, NULL, NULL, error))
    return NULL;
  a = nt_attachment_new (kind, name);
  g_ptr_array_add (note->attachments, a);
  return a;
}

void
nt_store_remove_attachment (NtStore *self, NtNote *note, NtAttachment *a)
{
  g_autofree char *path = nt_store_attachment_path (self, note, a->file);

  g_unlink (path);
  if (a->strokes)
    {
      g_autofree char *strokes = nt_store_attachment_path (self, note, a->strokes);

      g_unlink (strokes);
    }
  g_ptr_array_remove (note->attachments, a);
}

/* ---- labels -------------------------------------------------------------------------------------------------------- */

GPtrArray *
nt_store_get_labels (NtStore *self)
{
  return self->labels;
}

NtLabel *
nt_store_find_label (NtStore *self, const char *id)
{
  for (guint i = 0; id && i < self->labels->len; i++)
    if (!strcmp (((NtLabel *) self->labels->pdata[i])->id, id))
      return self->labels->pdata[i];
  return NULL;
}

NtLabel *
nt_store_find_label_by_name (NtStore *self, const char *name)
{
  g_autofree char *key = name ? g_utf8_casefold (name, -1) : NULL;

  for (guint i = 0; key && i < self->labels->len; i++)
    {
      g_autofree char *k = g_utf8_casefold (((NtLabel *) self->labels->pdata[i])->name, -1);

      if (!strcmp (k, key))
        return self->labels->pdata[i];
    }
  return NULL;
}

static char *
clean_name (const char *name)
{
  return name ? g_strstrip (g_strdup (name)) : g_strdup ("");
}

NtLabel *
nt_store_add_label (NtStore *self, const char *name)
{
  g_autofree char *clean = clean_name (name);
  NtLabel *label;

  if (!*clean)
    return NULL;
  label = nt_store_find_label_by_name (self, clean);
  if (label)
    return label;
  label = g_new0 (NtLabel, 1);
  label->id = g_uuid_string_random ();
  label->name = g_steal_pointer (&clean);
  g_ptr_array_add (self->labels, label);
  g_ptr_array_sort (self->labels, label_cmp);
  write_labels (self);
  g_signal_emit (self, signals[LABELS_CHANGED], 0);
  return label;
}

gboolean
nt_store_rename_label (NtStore *self, NtLabel *label, const char *name)
{
  g_autofree char *clean = clean_name (name);
  NtLabel *other;

  if (!*clean)
    return FALSE;
  other = nt_store_find_label_by_name (self, clean);
  if (other && other != label)
    return FALSE;
  g_free (label->name);
  label->name = g_steal_pointer (&clean);
  g_ptr_array_sort (self->labels, label_cmp);
  write_labels (self);
  g_signal_emit (self, signals[LABELS_CHANGED], 0);
  return TRUE;
}

void
nt_store_delete_label (NtStore *self, NtLabel *label)
{
  g_autoptr(GPtrArray) notes = nt_store_get_notes (self);
  g_autofree char *id = g_strdup (label->id);

  for (guint i = 0; i < notes->len; i++)
    if (nt_note_has_label (notes->pdata[i], id))
      {
        nt_note_set_label (notes->pdata[i], id, FALSE);
        nt_store_save (self, notes->pdata[i]);
      }
  g_ptr_array_remove (self->labels, label);
  write_labels (self);
  g_signal_emit (self, signals[LABELS_CHANGED], 0);
}

/* ---- another program's changes ------------------------------------------------------------------------------------- */

static void
reload_note (NtStore *self, const char *path, const char *name)
{
  g_autofree char *id = g_strndup (name, strlen (name) - strlen (".json"));
  NtNote *note = g_hash_table_lookup (self->notes, id);
  g_autofree char *data = NULL;
  NtNote *fresh;

  if (!g_file_get_contents (path, &data, NULL, NULL))
    {
      /* deleted by the other program */
      if (note)
        {
          g_hash_table_steal (self->notes, id);
          g_signal_emit (self, signals[NOTE_REMOVED], 0, id);
          nt_note_unref (note);
        }
      return;
    }
  if (note && !g_strcmp0 (note->saved, data))
    return;                     /* the store's own write */
  fresh = nt_note_from_json (data, -1, NULL);
  if (!fresh)
    return;                     /* half seen, or damaged: read again on its next change, or at the next start */
  if (!note)
    {
      g_free (fresh->id);
      fresh->id = g_strdup (id);
      fresh->saved = g_steal_pointer (&data);
      g_hash_table_replace (self->notes, fresh->id, fresh);
      g_signal_emit (self, signals[NOTE_ADDED], 0, fresh);
      return;
    }
  /* the same NtNote, its fields from the file: whoever holds it keeps it */
  {
    NtNote tmp = *note;

    note->title = fresh->title, fresh->title = tmp.title;
    note->text = fresh->text, fresh->text = tmp.text;
    note->items = fresh->items, fresh->items = tmp.items;
    note->labels = fresh->labels, fresh->labels = tmp.labels;
    note->attachments = fresh->attachments, fresh->attachments = tmp.attachments;
    note->is_list = fresh->is_list;
    note->color = fresh->color;
    note->background = fresh->background;
    note->pinned = fresh->pinned;
    note->archived = fresh->archived;
    note->trashed = fresh->trashed;
    note->created = fresh->created;
    note->edited = fresh->edited;
    note->order = fresh->order;
    note->checked_collapsed = fresh->checked_collapsed;
    note->reminder = fresh->reminder;
    g_free (note->saved);
    note->saved = g_steal_pointer (&data);
  }
  nt_note_unref (fresh);
  g_signal_emit (self, signals[NOTE_CHANGED], 0, note);
}

static void
on_changed (GFileMonitor *monitor, GFile *file, GFile *other, GFileMonitorEvent event, gpointer data)
{
  NtStore *self = data;
  g_autofree char *name = g_file_get_basename (file);
  g_autofree char *path = g_file_get_path (file);

  if (event == G_FILE_MONITOR_EVENT_RENAMED || event == G_FILE_MONITOR_EVENT_MOVED_IN)
    {
      g_free (name);
      g_free (path);
      if (!other)
        return;
      name = g_file_get_basename (other);
      path = g_file_get_path (other);
    }
  else if (event != G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT && event != G_FILE_MONITOR_EVENT_DELETED
           && event != G_FILE_MONITOR_EVENT_CREATED)
    return;
  if (!g_str_has_suffix (name, ".json") || name[0] == '.')
    return;
  reload_note (self, path, name);
}

void
nt_store_watch (NtStore *self)
{
  g_autoptr(GFile) dir = g_file_new_for_path (self->notes_dir);

  if (self->monitor)
    return;
  self->monitor = g_file_monitor_directory (dir, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);
  if (self->monitor)
    g_signal_connect (self->monitor, "changed", G_CALLBACK (on_changed), self);
}
