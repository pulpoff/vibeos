/* The store: notes written and read again, edits, checklists, labels, archive, the Trash and its seven days,
 * attachments, saves at once from many threads and two stores, and damaged files. */
#include "nt-query.h"
#include "nt-store.h"

#include <glib/gstdio.h>
#include <string.h>

static char *
tmp_dir (void)
{
  return g_dir_make_tmp ("nt-store-XXXXXX", NULL);
}

static void
rm_rf (const char *path)
{
  g_autoptr(GDir) d = g_dir_open (path, 0, NULL);
  const char *name;

  while (d && (name = g_dir_read_name (d)))
    {
      g_autofree char *child = g_build_filename (path, name, NULL);

      if (g_file_test (child, G_FILE_TEST_IS_DIR))
        rm_rf (child);
      else
        g_unlink (child);
    }
  g_rmdir (path);
}

static NtStore *
reopen (NtStore *store, const char *dir)
{
  if (store)
    {
      nt_store_flush (store);
      g_object_unref (store);
    }
  return nt_store_new (dir, NULL);
}

static char *
file_of (const char *dir, const char *id, const char *suffix)
{
  g_autofree char *name = g_strconcat (id, ".json", suffix, NULL);

  return g_build_filename (dir, "notes", name, NULL);
}

static guint
count_files (const char *dir)
{
  g_autoptr(GDir) d = g_dir_open (dir, 0, NULL);
  guint n = 0;

  while (d && g_dir_read_name (d))
    n++;
  return n;
}

static void
set_text (char **field, const char *text)
{
  g_free (*field);
  *field = g_strdup (text);
}

static void
test_create_edit (void)
{
  g_autofree char *dir = tmp_dir ();
  NtStore *store = nt_store_new (dir, NULL);
  g_autofree char *id = NULL;
  NtNote *note, *second;

  g_assert_nonnull (store);
  g_assert_cmpuint (nt_store_get_notes (store)->len, ==, 0);
  note = nt_store_create (store);
  id = g_strdup (note->id);
  set_text (&note->title, "Groceries");
  set_text (&note->text, "bread");
  nt_store_save (store, note);
  second = nt_store_create (store);
  g_assert_cmpfloat (second->order, >, note->order);   /* the newest on top */
  set_text (&second->text, "second");
  nt_store_save (store, second);

  store = reopen (store, dir);
  g_assert_cmpuint (nt_store_get_notes (store)->len, ==, 2);
  note = nt_store_lookup (store, id);
  g_assert_nonnull (note);
  g_assert_cmpstr (note->title, ==, "Groceries");
  g_assert_cmpstr (note->text, ==, "bread");

  /* an edit, its time */
  {
    gint64 before = note->edited;

    g_usleep (2000);
    set_text (&note->text, "bread\nbutter");
    nt_store_touch (store, note);
    g_assert_cmpint (note->edited, >, before);
  }
  /* the newest of many saves in a row wins */
  for (int i = 0; i < 50; i++)
    {
      g_autofree char *t = g_strdup_printf ("version %d", i);

      set_text (&note->text, t);
      nt_store_save (store, note);
    }
  store = reopen (store, dir);
  note = nt_store_lookup (store, id);
  g_assert_cmpstr (note->text, ==, "version 49");

  /* a checklist */
  nt_note_to_list (note);
  nt_note_insert_item (note, -1, "milk");
  nt_note_check_item (note, ((NtItem *) note->items->pdata[0])->id, TRUE);
  nt_store_save (store, note);
  store = reopen (store, dir);
  note = nt_store_lookup (store, id);
  g_assert_true (note->is_list);
  g_assert_cmpuint (note->items->len, ==, 2);
  g_assert_cmpstr (((NtItem *) note->items->pdata[0])->text, ==, "version 49");
  g_assert_true (((NtItem *) note->items->pdata[0])->checked);
  g_assert_cmpuint (nt_note_count_checked (note), ==, 1);

  /* a copy, at the top */
  {
    NtNote *copy = nt_store_copy (store, note);

    g_assert_cmpstr (copy->id, !=, note->id);
    g_assert_cmpuint (copy->items->len, ==, 2);
    store = reopen (store, dir);
    g_assert_cmpuint (nt_store_get_notes (store)->len, ==, 3);
  }
  g_object_unref (store);
  rm_rf (dir);
}

static void
test_archive_pin_order (void)
{
  g_autofree char *dir = tmp_dir ();
  NtStore *store = nt_store_new (dir, NULL);
  NtNote *a = nt_store_create (store), *b = nt_store_create (store), *c = nt_store_create (store);
  NtQuery q = NT_QUERY_INIT;
  g_autoptr(GPtrArray) shown = NULL;

  set_text (&a->text, "a");
  set_text (&b->text, "b");
  set_text (&c->text, "c");
  a->pinned = TRUE;
  b->archived = TRUE;
  nt_store_save (store, a);
  nt_store_save (store, b);
  nt_store_save (store, c);
  shown = nt_query_run (&q, store);
  g_assert_cmpuint (shown->len, ==, 2);
  g_assert_true (shown->pdata[0] == a);          /* pinned first */
  g_assert_true (shown->pdata[1] == c);
  g_assert_cmpuint (nt_query_pinned (&q, shown), ==, 1);
  g_clear_pointer (&shown, g_ptr_array_unref);
  q.view = NT_VIEW_ARCHIVE;
  shown = nt_query_run (&q, store);
  g_assert_cmpuint (shown->len, ==, 1);
  g_assert_true (shown->pdata[0] == b);
  g_clear_pointer (&shown, g_ptr_array_unref);

  /* a moved above c, then below: the orders between */
  a->pinned = FALSE;
  nt_store_move_before (store, a, c);
  g_assert_cmpfloat (a->order, >, c->order);
  nt_store_move_before (store, c, a);
  q.view = NT_VIEW_NOTES;
  shown = nt_query_run (&q, store);
  g_assert_true (shown->pdata[0] == c);
  g_assert_true (shown->pdata[1] == a);
  g_clear_pointer (&shown, g_ptr_array_unref);

  store = reopen (store, dir);
  shown = nt_query_run (&q, store);
  g_assert_cmpstr (((NtNote *) shown->pdata[0])->text, ==, "c");
  g_assert_cmpstr (((NtNote *) shown->pdata[1])->text, ==, "a");
  g_object_unref (store);
  rm_rf (dir);
}

static void
test_labels (void)
{
  g_autofree char *dir = tmp_dir ();
  NtStore *store = nt_store_new (dir, NULL);
  NtLabel *work, *home;
  NtNote *note = nt_store_create (store);
  g_autofree char *note_id = g_strdup (note->id), *work_id = NULL;

  work = nt_store_add_label (store, "  Work ");
  g_assert_cmpstr (work->name, ==, "Work");
  g_assert_true (nt_store_add_label (store, "work") == work);       /* names are one label whatever their case */
  g_assert_null (nt_store_add_label (store, "   "));
  home = nt_store_add_label (store, "Home");
  g_assert_cmpstr (((NtLabel *) nt_store_get_labels (store)->pdata[0])->name, ==, "Home");   /* by name */
  g_assert_false (nt_store_rename_label (store, home, "WORK"));
  g_assert_true (nt_store_rename_label (store, home, "House"));
  work_id = g_strdup (work->id);
  set_text (&note->text, "x");
  nt_note_set_label (note, work->id, TRUE);
  nt_note_set_label (note, home->id, TRUE);
  nt_store_save (store, note);

  store = reopen (store, dir);
  g_assert_cmpuint (nt_store_get_labels (store)->len, ==, 2);
  home = nt_store_find_label_by_name (store, "house");
  g_assert_nonnull (home);
  note = nt_store_lookup (store, note_id);
  g_assert_true (nt_note_has_label (note, work_id));
  {
    NtQuery q = NT_QUERY_INIT;
    g_autoptr(GPtrArray) shown = NULL;

    q.view = NT_VIEW_LABEL;
    q.label = home->id;
    shown = nt_query_run (&q, store);
    g_assert_cmpuint (shown->len, ==, 1);
  }
  /* a label deleted goes from its notes */
  nt_store_delete_label (store, home);
  g_assert_cmpuint (note->labels->len, ==, 1);
  store = reopen (store, dir);
  note = nt_store_lookup (store, note_id);
  g_assert_cmpuint (note->labels->len, ==, 1);
  g_assert_cmpuint (nt_store_get_labels (store)->len, ==, 1);
  g_object_unref (store);
  rm_rf (dir);
}

static void
test_trash (void)
{
  g_autofree char *dir = tmp_dir ();
  NtStore *store = nt_store_new (dir, NULL);
  NtNote *old = nt_store_create (store), *recent = nt_store_create (store);
  g_autofree char *old_id = g_strdup (old->id), *recent_id = g_strdup (recent->id);
  gint64 now = 1800000000;
  NtQuery q = NT_QUERY_INIT;
  g_autoptr(GPtrArray) shown = NULL;

  set_text (&old->text, "old");
  set_text (&recent->text, "recent");
  old->pinned = TRUE;
  nt_store_trash (store, old, now - NT_TRASH_DAYS * 86400);
  g_assert_false (old->pinned);
  nt_store_trash (store, recent, now - NT_TRASH_DAYS * 86400 + 1);
  q.view = NT_VIEW_TRASH;
  shown = nt_query_run (&q, store);
  g_assert_cmpuint (shown->len, ==, 2);
  g_assert_true (shown->pdata[0] == recent);     /* the latest thrown away first */
  g_assert_cmpint (nt_store_next_expiry (store), ==, now);
  q.view = NT_VIEW_NOTES;
  g_clear_pointer (&shown, g_ptr_array_unref);
  shown = nt_query_run (&q, store);
  g_assert_cmpuint (shown->len, ==, 0);

  /* seven days: the older goes, with its attachments */
  {
    g_autofree char *att = nt_store_attachment_dir (store, old);
    g_autofree char *f = g_build_filename (att, "x.png", NULL);

    g_file_set_contents (f, "png", -1, NULL);
    g_assert_cmpuint (nt_store_expire_trash (store, now), ==, 1);
    g_assert_false (g_file_test (att, G_FILE_TEST_EXISTS));
  }
  g_assert_null (nt_store_lookup (store, old_id));
  store = reopen (store, dir);
  g_assert_null (nt_store_lookup (store, old_id));
  {
    g_autofree char *path = file_of (dir, old_id, "");
    g_autofree char *bak = file_of (dir, old_id, ".bak");

    g_assert_false (g_file_test (path, G_FILE_TEST_EXISTS));
    g_assert_false (g_file_test (bak, G_FILE_TEST_EXISTS));
  }
  /* restored, it is a note again */
  recent = nt_store_lookup (store, recent_id);
  nt_store_restore (store, recent);
  g_assert_cmpuint (nt_store_expire_trash (store, now + 30 * 86400), ==, 0);
  g_assert_cmpint (nt_store_next_expiry (store), ==, 0);
  store = reopen (store, dir);
  recent = nt_store_lookup (store, recent_id);
  g_assert_cmpint (recent->trashed, ==, 0);
  nt_store_trash (store, recent, now);
  nt_store_empty_trash (store);
  g_assert_cmpuint (nt_store_get_notes (store)->len, ==, 0);
  g_object_unref (store);
  rm_rf (dir);
}

static void
test_attachments (void)
{
  g_autofree char *dir = tmp_dir ();
  g_autofree char *src = g_build_filename (dir, "photo.JPG", NULL);
  NtStore *store = nt_store_new (dir, NULL);
  NtNote *note = nt_store_create (store), *copy;
  g_autoptr(GError) error = NULL;
  g_autofree char *id = g_strdup (note->id), *path = NULL, *copy_path = NULL, *data = NULL;
  NtAttachment *a;

  g_assert_true (g_file_set_contents (src, "jpeg data", -1, NULL));
  a = nt_store_import (store, note, NT_ATTACHMENT_IMAGE, src, &error);
  g_assert_no_error (error);
  g_assert_true (g_str_has_suffix (a->file, ".jpg"));
  path = nt_store_attachment_path (store, note, a->file);
  g_assert_true (g_file_get_contents (path, &data, NULL, NULL));
  g_assert_cmpstr (data, ==, "jpeg data");
  g_assert_false (nt_note_is_empty (note));                     /* a picture alone is a note */
  nt_store_save (store, note);
  store = reopen (store, dir);
  note = nt_store_lookup (store, id);
  g_assert_cmpuint (note->attachments->len, ==, 1);
  g_assert_true (nt_note_has_attachment (note, NT_ATTACHMENT_IMAGE));

  /* a copy has its own copy of the files */
  copy = nt_store_copy (store, note);
  copy_path = nt_store_attachment_path (store, copy, ((NtAttachment *) copy->attachments->pdata[0])->file);
  g_assert_true (g_file_test (copy_path, G_FILE_TEST_EXISTS));
  g_assert_cmpstr (copy_path, !=, path);

  /* removed: the file goes, the copy's stays */
  nt_store_remove_attachment (store, note, note->attachments->pdata[0]);
  g_assert_cmpuint (note->attachments->len, ==, 0);
  g_assert_false (g_file_test (path, G_FILE_TEST_EXISTS));
  g_assert_true (g_file_test (copy_path, G_FILE_TEST_EXISTS));
  /* a missing file is an error, and nothing is added */
  g_assert_null (nt_store_import (store, note, NT_ATTACHMENT_IMAGE, "/nonexistent/x.png", NULL));
  g_assert_cmpuint (note->attachments->len, ==, 0);
  /* a note deleted takes its folder along */
  nt_store_delete (store, copy);
  g_assert_false (g_file_test (copy_path, G_FILE_TEST_EXISTS));
  g_object_unref (store);
  rm_rf (dir);
}

/* ---- many at once ---- */

typedef struct {
  const char *path;
  int thread;
} Writer;

static gpointer
write_many (gpointer data)
{
  Writer *w = data;

  for (int i = 0; i < 40; i++)
    {
      g_autofree char *json = g_strdup_printf ("{\"id\":\"same\",\"text\":\"thread %d write %d %s\"}", w->thread, i,
                                               "padding padding padding padding padding padding padding padding");

      g_assert_true (nt_store_write_file (w->path, json, NULL));
    }
  return NULL;
}

static void
test_concurrent (void)
{
  g_autofree char *dir = tmp_dir ();
  g_autofree char *notes = g_build_filename (dir, "notes", NULL);
  g_autofree char *path = NULL;
  NtStore *store = nt_store_new (dir, NULL), *other;
  GThread *threads[8];
  Writer writers[8];
  g_autoptr(GPtrArray) ids = g_ptr_array_new_with_free_func (g_free);

  /* eight threads writing one file: it is always one whole write */
  path = g_build_filename (notes, "same.json", NULL);
  for (int t = 0; t < 8; t++)
    {
      writers[t].path = path;
      writers[t].thread = t;
      threads[t] = g_thread_new ("writer", write_many, &writers[t]);
    }
  for (int t = 0; t < 8; t++)
    g_thread_join (threads[t]);
  {
    g_autofree char *data = NULL;
    g_autoptr(NtNote) note = NULL;

    g_assert_true (g_file_get_contents (path, &data, NULL, NULL));
    note = nt_note_from_json (data, -1, NULL);
    g_assert_nonnull (note);
    g_assert_true (g_str_has_prefix (note->text, "thread "));
    g_assert_true (g_str_has_suffix (note->text, " write 39 padding padding padding padding padding padding padding "
                                                 "padding"));
  }

  /* a hundred notes saved at once, each several times, while a second store on the folder saves its own */
  other = nt_store_new (dir, NULL);
  for (int i = 0; i < 100; i++)
    {
      NtNote *note = nt_store_create (i % 2 ? store : other);

      g_ptr_array_add (ids, g_strdup (note->id));
      for (int k = 0; k < 5; k++)
        {
          g_autofree char *t = g_strdup_printf ("note %d edit %d", i, k);

          set_text (&note->text, t);
          nt_store_save (i % 2 ? store : other, note);
        }
    }
  nt_store_flush (other);
  g_object_unref (other);
  store = reopen (store, dir);
  for (guint i = 0; i < ids->len; i++)
    {
      NtNote *note = nt_store_lookup (store, ids->pdata[i]);
      g_autofree char *want = g_strdup_printf ("note %u edit 4", i);

      g_assert_nonnull (note);
      g_assert_cmpstr (note->text, ==, want);
    }
  /* no write's temporary file left: each note, its backup, and "same" with its own */
  g_assert_cmpuint (count_files (notes), <=, 2 * ids->len + 2);
  {
    g_autoptr(GDir) d = g_dir_open (notes, 0, NULL);
    const char *name;

    while ((name = g_dir_read_name (d)))
      g_assert_true (g_str_has_suffix (name, ".json") || g_str_has_suffix (name, ".json.bak"));
  }
  g_object_unref (store);
  rm_rf (dir);
}

static void
on_changed (NtStore *store, NtNote *note, gpointer data)
{
  (*(int *) data)++;
}

/* a second program's change to a note is read again; the store's own writes are not */
static void
test_watch (void)
{
  g_autofree char *dir = tmp_dir ();
  NtStore *store = nt_store_new (dir, NULL), *other;
  NtNote *note = nt_store_create (store), *theirs;
  g_autofree char *id = g_strdup (note->id);
  int changed = 0;
  gint64 until;

  set_text (&note->text, "mine");
  nt_store_save (store, note);
  nt_store_flush (store);
  nt_store_watch (store);
  g_signal_connect (store, "note-changed", G_CALLBACK (on_changed), &changed);
  other = nt_store_new (dir, NULL);
  theirs = nt_store_lookup (other, id);
  set_text (&theirs->text, "theirs");
  nt_store_save (other, theirs);
  nt_store_flush (other);
  until = g_get_monotonic_time () + 5 * G_TIME_SPAN_SECOND;
  while (g_strcmp0 (note->text, "theirs") && g_get_monotonic_time () < until)
    g_main_context_iteration (NULL, FALSE);
  g_assert_cmpstr (note->text, ==, "theirs");
  g_assert_true (nt_store_lookup (store, id) == note);      /* the same note, its fields read again */
  g_assert_cmpint (changed, >=, 1);
  /* its own write does not come back as a change */
  changed = 0;
  set_text (&note->text, "mine again");
  nt_store_save (store, note);
  g_assert_cmpint (changed, ==, 1);                          /* the save's own */
  nt_store_flush (store);
  until = g_get_monotonic_time () + G_TIME_SPAN_SECOND;
  while (g_get_monotonic_time () < until)
    g_main_context_iteration (NULL, FALSE);
  g_assert_cmpint (changed, ==, 1);
  g_assert_cmpstr (note->text, ==, "mine again");
  g_object_unref (other);
  g_object_unref (store);
  rm_rf (dir);
}

static void
test_damaged (void)
{
  g_autofree char *dir = tmp_dir ();
  g_autofree char *damaged = g_build_filename (dir, "damaged", NULL);
  NtStore *store = nt_store_new (dir, NULL);
  NtNote *a = nt_store_create (store), *b = nt_store_create (store);
  g_autofree char *a_id = g_strdup (a->id), *b_id = g_strdup (b->id);
  g_autofree char *a_path = NULL, *b_path = NULL, *b_bak = NULL, *stray = NULL, *labels = NULL;

  set_text (&a->text, "first");
  nt_store_save (store, a);
  nt_store_flush (store);
  set_text (&a->text, "second");
  nt_store_save (store, a);
  set_text (&b->text, "only once");
  nt_store_save (store, b);
  nt_store_add_label (store, "Kept");
  nt_store_flush (store);           /* two writes, not one: the backup is the first */
  nt_store_add_label (store, "Twice");
  nt_store_flush (store);
  g_object_unref (store);

  a_path = file_of (dir, a_id, "");
  b_path = file_of (dir, b_id, "");
  b_bak = file_of (dir, b_id, ".bak");
  /* a: half written (a disk error, an editor); b: garbage, and no backup */
  g_assert_true (g_file_set_contents (a_path, "{\"id\":\"x\",\"text\":\"sec", -1, NULL));
  g_assert_true (g_file_set_contents (b_path, "\0\0\0\0", 4, NULL));
  g_unlink (b_bak);
  /* a crash's temporary file, and a damaged labels file */
  stray = g_build_filename (dir, "notes", "abc.json.XYZ123", NULL);
  g_assert_true (g_file_set_contents (stray, "partial", -1, NULL));
  labels = g_build_filename (dir, "labels.json", NULL);
  g_assert_true (g_file_set_contents (labels, "{\"labels\":[{", -1, NULL));

  store = nt_store_new (dir, NULL);
  g_assert_cmpuint (nt_store_get_recovered (store), ==, 2);     /* a, and the labels */
  g_assert_cmpuint (nt_store_get_lost (store), ==, 1);          /* b */
  a = nt_store_lookup (store, a_id);
  g_assert_nonnull (a);
  g_assert_cmpstr (a->text, ==, "first");                       /* as it was before the damaged write */
  g_assert_null (nt_store_lookup (store, b_id));
  g_assert_cmpuint (nt_store_get_labels (store)->len, ==, 1);   /* the labels file before its last write */
  g_assert_false (g_file_test (stray, G_FILE_TEST_EXISTS));
  /* the damaged files kept: a's, b's and the labels' */
  g_assert_cmpuint (count_files (damaged), ==, 3);
  /* a was written back whole */
  store = reopen (store, dir);
  g_assert_cmpuint (nt_store_get_recovered (store), ==, 0);
  g_assert_cmpstr (nt_store_lookup (store, a_id)->text, ==, "first");
  g_object_unref (store);
  rm_rf (dir);
}

/* the reminder service's reader: it reads the notes, damaged ones from their backups, and follows the app's changes,
 * but never writes, renames or deletes a file, a write in progress (a temporary file) included */
static void
test_reader (void)
{
  g_autofree char *dir = tmp_dir ();
  g_autofree char *damaged = g_build_filename (dir, "damaged", NULL);
  g_autofree char *notes = g_build_filename (dir, "notes", NULL);
  NtStore *store = nt_store_new (dir, NULL), *reader;
  NtNote *a = nt_store_create (store), *b = nt_store_create (store), *seen;
  g_autofree char *a_id = g_strdup (a->id), *b_id = g_strdup (b->id);
  g_autofree char *a_path = NULL, *stray = NULL, *orphan = NULL, *before = NULL, *after = NULL;
  guint files;
  gint64 until;

  set_text (&a->text, "first");
  nt_store_save (store, a);
  nt_store_flush (store);
  set_text (&a->text, "second");
  nt_store_save (store, a);
  set_text (&b->text, "b");
  nt_store_save (store, b);
  nt_store_flush (store);
  a_path = file_of (dir, a_id, "");
  g_assert_true (g_file_set_contents (a_path, "{\"id\":\"x\",\"text\":\"sec", -1, NULL));
  stray = g_build_filename (notes, "abc.json.XYZ123", NULL);
  g_assert_true (g_file_set_contents (stray, "partial", -1, NULL));
  orphan = file_of (dir, "gone", ".bak");
  g_assert_true (g_file_set_contents (orphan, "{}", -1, NULL));
  g_file_get_contents (a_path, &before, NULL, NULL);
  files = count_files (notes);

  reader = nt_store_new_reader (dir, NULL);
  g_assert_cmpuint (nt_store_get_recovered (reader), ==, 1);
  g_assert_cmpstr (nt_store_lookup (reader, a_id)->text, ==, "first");     /* from its backup, in memory */
  g_assert_cmpstr (nt_store_lookup (reader, b_id)->text, ==, "b");
  /* nothing touched: the damaged file, the temporary one, the lone backup */
  g_assert_cmpuint (count_files (notes), ==, files);
  g_assert_true (g_file_test (stray, G_FILE_TEST_EXISTS));
  g_assert_true (g_file_test (orphan, G_FILE_TEST_EXISTS));
  g_assert_false (g_file_test (damaged, G_FILE_TEST_EXISTS));
  g_file_get_contents (a_path, &after, NULL, NULL);
  g_assert_cmpstr (after, ==, before);

  /* the app's change is seen */
  nt_store_watch (reader);
  b = nt_store_lookup (store, b_id);
  set_text (&b->text, "changed by the app");
  nt_store_save (store, b);
  nt_store_flush (store);
  seen = nt_store_lookup (reader, b_id);
  until = g_get_monotonic_time () + 5 * G_TIME_SPAN_SECOND;
  while (g_strcmp0 (seen->text, "changed by the app") && g_get_monotonic_time () < until)
    g_main_context_iteration (NULL, FALSE);
  g_assert_cmpstr (seen->text, ==, "changed by the app");

  g_object_unref (reader);
  g_object_unref (store);
  rm_rf (dir);
}

/* a write asked of the reader is refused, loudly */
static void
test_reader_refuses (void)
{
  g_autofree char *dir = NULL;

  if (g_test_subprocess ())
    {
      NtStore *reader = nt_store_new_reader (g_getenv ("NT_TEST_DIR"), NULL);
      NtNote *note = nt_store_create (reader);

      nt_store_save (reader, note);
      return;
    }
  dir = tmp_dir ();
  g_setenv ("NT_TEST_DIR", dir, TRUE);
  g_test_trap_subprocess (NULL, 0, G_TEST_SUBPROCESS_DEFAULT);
  g_test_trap_assert_failed ();
  g_test_trap_assert_stderr ("*does not write*");
  g_assert_cmpuint (count_files (dir), ==, 1);                   /* its notes folder, empty */
  rm_rf (dir);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_log_set_always_fatal (G_LOG_LEVEL_CRITICAL);
  /* the damaged files' warnings are expected */
  g_log_set_fatal_mask (NULL, G_LOG_LEVEL_ERROR | G_LOG_LEVEL_CRITICAL);
  g_test_add_func ("/store/create-edit", test_create_edit);
  g_test_add_func ("/store/archive-pin-order", test_archive_pin_order);
  g_test_add_func ("/store/labels", test_labels);
  g_test_add_func ("/store/trash", test_trash);
  g_test_add_func ("/store/attachments", test_attachments);
  g_test_add_func ("/store/concurrent", test_concurrent);
  g_test_add_func ("/store/watch", test_watch);
  g_test_add_func ("/store/damaged", test_damaged);
  g_test_add_func ("/store/reader", test_reader);
  g_test_add_func ("/store/reader-refuses", test_reader_refuses);
  return g_test_run ();
}
