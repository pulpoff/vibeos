/* The screens' notes and the search: words, colours, labels and kinds. */
#include "nt-query.h"

#include <glib/gstdio.h>

static NtNote *
add (NtStore *store, const char *title, const char *text)
{
  NtNote *note = nt_store_create (store);

  g_free (note->title);
  note->title = g_strdup (title);
  g_free (note->text);
  note->text = g_strdup (text);
  return note;
}

static guint
count (NtStore *store, NtQuery *q)
{
  g_autoptr(GPtrArray) notes = nt_query_run (q, store);

  return notes->len;
}

static void
test_search (void)
{
  g_autofree char *dir = g_dir_make_tmp ("nt-query-XXXXXX", NULL);
  g_autoptr(NtStore) store = nt_store_new (dir, NULL);
  NtNote *cafe = add (store, "Café list", ""), *trip = add (store, "Trip", "Passport, tickets https://example.org");
  NtNote *pic = add (store, "", ""), *old = add (store, "Old café", "");
  NtLabel *work = nt_store_add_label (store, "Wörk");
  NtQuery q = NT_QUERY_INIT;

  nt_note_to_list (cafe);
  g_free (((NtItem *) cafe->items->pdata[0])->text);
  ((NtItem *) cafe->items->pdata[0])->text = g_strdup ("Crème brûlée");
  cafe->color = NT_COLOR_YELLOW;
  nt_note_set_label (trip, work->id, TRUE);
  trip->reminder.time = 1800000000;
  g_ptr_array_add (pic->attachments, nt_attachment_new (NT_ATTACHMENT_IMAGE, "a.png"));
  g_ptr_array_add (pic->attachments, nt_attachment_new (NT_ATTACHMENT_AUDIO, "a.ogg"));
  old->archived = TRUE;

  q.view = NT_VIEW_SEARCH;
  q.text = "cafe";
  g_assert_cmpuint (count (store, &q), ==, 2);              /* accents and case aside, archived too */
  q.text = "CREME brulee";
  g_assert_cmpuint (count (store, &q), ==, 1);              /* in the items */
  q.text = "creme tickets";
  g_assert_cmpuint (count (store, &q), ==, 0);              /* every word */
  q.text = "work";
  g_assert_cmpuint (count (store, &q), ==, 1);              /* a label's name */
  q.text = NULL;
  q.color = NT_COLOR_YELLOW;
  g_assert_cmpuint (count (store, &q), ==, 1);
  q.color = -1;
  q.label = work->id;
  g_assert_cmpuint (count (store, &q), ==, 1);
  q.label = NULL;
  for (NtKind k = NT_KIND_REMINDERS; k < NT_N_KINDS; k++)
    {
      static const guint want[] = { 4, 1, 1, 1, 0, 1, 1 };

      q.kind = k;
      g_assert_cmpuint (count (store, &q), ==, want[k]);
    }
  q.kind = NT_KIND_ANY;
  g_assert_cmpuint (count (store, &q), ==, 4);

  /* the Trash is not searched, and has its own screen */
  nt_store_trash (store, trip, 1);
  q.kind = NT_KIND_URLS;
  g_assert_cmpuint (count (store, &q), ==, 0);
  q = (NtQuery) NT_QUERY_INIT;
  q.view = NT_VIEW_REMINDERS;
  g_assert_cmpuint (count (store, &q), ==, 0);
  q.view = NT_VIEW_TRASH;
  g_assert_cmpuint (count (store, &q), ==, 1);
  q.view = NT_VIEW_NOTES;
  g_assert_cmpuint (count (store, &q), ==, 2);

  g_assert_true (nt_text_matches ("anything", ""));
  g_assert_true (nt_text_matches ("ŁÓDŹ", "łódź"));
  g_assert_true (nt_text_matches ("Ёлка", "ёлка"));
  g_assert_false (nt_text_matches (NULL, "x"));

  nt_store_empty_trash (store);
  nt_store_delete (store, cafe);
  nt_store_delete (store, pic);
  nt_store_delete (store, old);
  nt_store_delete_label (store, work);
  nt_store_flush (store);
  {
    g_autofree char *notes = g_build_filename (dir, "notes", NULL);
    g_autofree char *labels = g_build_filename (dir, "labels.json", NULL);
    g_autofree char *labels_bak = g_build_filename (dir, "labels.json.bak", NULL);
    g_autofree char *att = g_build_filename (dir, "attachments", NULL);

    g_unlink (labels);
    g_unlink (labels_bak);
    g_rmdir (notes);
    g_rmdir (att);
    g_rmdir (dir);
  }
}

static void
test_reminders_order (void)
{
  g_autofree char *dir = g_dir_make_tmp ("nt-query-XXXXXX", NULL);
  g_autoptr(NtStore) store = nt_store_new (dir, NULL);
  NtNote *late = add (store, "late", ""), *soon = add (store, "soon", ""), *none = add (store, "none", "");
  NtNote *sent = add (store, "sent", ""), *older = add (store, "older", ""), *weekly = add (store, "weekly", "");
  NtQuery q = NT_QUERY_INIT;
  g_autoptr(GPtrArray) notes = NULL;

  q.now = 100000;
  late->reminder.time = 200000;
  soon->reminder.time = 150000;
  soon->archived = TRUE;               /* archived notes with reminders show there too */
  sent->reminder.time = 90000;         /* passed: sent, the latest first */
  older->reminder.time = 50000;
  weekly->reminder.time = 10000;       /* repeating: its next time, 10000 + 2 weeks, is upcoming */
  weekly->reminder.repeat = NT_REPEAT_WEEKLY;
  q.view = NT_VIEW_REMINDERS;
  notes = nt_query_run (&q, store);
  g_assert_cmpuint (notes->len, ==, 5);
  g_assert_true (notes->pdata[0] == soon);
  g_assert_true (notes->pdata[1] == late);
  g_assert_true (notes->pdata[2] == weekly);
  g_assert_true (notes->pdata[3] == sent);
  g_assert_true (notes->pdata[4] == older);
  g_assert_cmpuint (nt_query_upcoming (&q, notes), ==, 3);
  (void) none;
  nt_store_delete (store, late);
  nt_store_delete (store, soon);
  nt_store_delete (store, none);
  nt_store_delete (store, sent);
  nt_store_delete (store, older);
  nt_store_delete (store, weekly);
  {
    g_autofree char *notes_dir = g_build_filename (dir, "notes", NULL);

    g_rmdir (notes_dir);
    g_rmdir (dir);
  }
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/query/search", test_search);
  g_test_add_func ("/query/reminders-order", test_reminders_order);
  return g_test_run ();
}
