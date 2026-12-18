/* A note's checklist, its file and its text. */
#include "nt-note.h"

#include <string.h>

static NtNote *
list_note (const char *const *texts)
{
  NtNote *note = nt_note_new ("n1");

  note->is_list = TRUE;
  for (guint i = 0; texts[i]; i++)
    nt_note_insert_item (note, -1, texts[i]);
  return note;
}

static const char *
text_at (NtNote *note, guint i)
{
  return ((NtItem *) note->items->pdata[i])->text;
}

static void
test_round_trip (void)
{
  g_autoptr(NtNote) note = nt_note_new ("abc");
  g_autoptr(NtNote) back = NULL;
  g_autofree char *json = NULL;
  NtAttachment *a;
  NtItem *item;

  g_free (note->title);
  note->title = g_strdup ("Shopping «list»\n\"quoted\"");
  note->is_list = TRUE;
  item = nt_note_insert_item (note, -1, "milk");
  nt_note_insert_item (note, -1, "eggs")->checked = TRUE;
  nt_note_insert_item (note, -1, "free range")->indent = 1;
  note->color = NT_COLOR_DARK_BLUE;
  note->background = NT_BACKGROUND_TRAVEL;
  nt_note_set_label (note, "L1", TRUE);
  nt_note_set_label (note, "L2", TRUE);
  nt_note_set_label (note, "L1", TRUE);
  note->pinned = TRUE;
  note->order = 12.5;
  note->reminder.time = 1800000000;
  note->reminder.repeat = NT_REPEAT_MONTHLY;
  a = nt_attachment_new (NT_ATTACHMENT_DRAWING, "drawing-1.png");
  a->strokes = g_strdup ("drawing-1.ink");
  a->width = 1080, a->height = 1920;
  g_ptr_array_add (note->attachments, a);
  a = nt_attachment_new (NT_ATTACHMENT_AUDIO, "audio-1.ogg");
  a->duration = 3.25;
  g_ptr_array_add (note->attachments, a);

  json = nt_note_to_json (note);
  back = nt_note_from_json (json, -1, NULL);
  g_assert_nonnull (back);
  g_assert_cmpstr (back->id, ==, "abc");
  g_assert_cmpstr (back->title, ==, note->title);
  g_assert_true (back->is_list);
  g_assert_cmpuint (back->items->len, ==, 3);
  g_assert_cmpstr (((NtItem *) back->items->pdata[0])->id, ==, item->id);
  g_assert_true (((NtItem *) back->items->pdata[1])->checked);
  g_assert_cmpint (((NtItem *) back->items->pdata[2])->indent, ==, 1);
  g_assert_cmpint (back->color, ==, NT_COLOR_DARK_BLUE);
  g_assert_cmpint (back->background, ==, NT_BACKGROUND_TRAVEL);
  g_assert_cmpuint (back->labels->len, ==, 2);
  g_assert_true (back->pinned);
  g_assert_false (back->archived);
  g_assert_cmpfloat (back->order, ==, 12.5);
  g_assert_cmpint (back->reminder.time, ==, 1800000000);
  g_assert_cmpint (back->reminder.repeat, ==, NT_REPEAT_MONTHLY);
  g_assert_cmpuint (back->attachments->len, ==, 2);
  a = back->attachments->pdata[0];
  g_assert_cmpint (a->kind, ==, NT_ATTACHMENT_DRAWING);
  g_assert_cmpstr (a->strokes, ==, "drawing-1.ink");
  g_assert_cmpint (a->width, ==, 1080);
  g_assert_cmpfloat (((NtAttachment *) back->attachments->pdata[1])->duration, ==, 3.25);
  g_assert_true (nt_note_has_attachment (back, NT_ATTACHMENT_AUDIO));
  g_assert_false (nt_note_has_attachment (back, NT_ATTACHMENT_IMAGE));
}

static void
test_bad_files (void)
{
  const char *bad[] = {
    "", "{", "[]", "{\"title\":\"x\"}", "{\"id\":\"\"}", "{\"id\":\"../x\"}", "{\"id\":\".hidden\"}", "\xff\xfe",
  };

  for (guint i = 0; i < G_N_ELEMENTS (bad); i++)
    {
      g_autoptr(GError) error = NULL;
      NtNote *note = nt_note_from_json (bad[i], -1, &error);

      g_assert_null (note);
      g_assert_nonnull (error);
    }
  {
    /* what it does not know, or of the wrong type, is skipped; an attachment outside its folder too */
    g_autoptr(NtNote) note = nt_note_from_json ("{\"id\":\"x\",\"title\":5,\"list\":[1,{\"text\":\"a\",\"indent\":7}],"
                                                "\"color\":\"violet\",\"future\":{},\"attachments\":[{\"file\":"
                                                "\"../../etc/passwd\"},{\"file\":\"ok.png\"}]}", -1, NULL);

    g_assert_nonnull (note);
    g_assert_cmpstr (note->title, ==, "");
    g_assert_cmpuint (note->items->len, ==, 1);
    g_assert_cmpint (((NtItem *) note->items->pdata[0])->indent, ==, 0);
    g_assert_cmpint (note->color, ==, NT_COLOR_DEFAULT);
    g_assert_cmpuint (note->attachments->len, ==, 1);
    g_assert_cmpstr (((NtAttachment *) note->attachments->pdata[0])->file, ==, "ok.png");
  }
}

static void
test_empty (void)
{
  g_autoptr(NtNote) note = nt_note_new (NULL);

  g_assert_true (nt_note_is_empty (note));
  g_free (note->text);
  note->text = g_strdup (" \n\t ");
  g_assert_true (nt_note_is_empty (note));
  note->is_list = TRUE;
  nt_note_insert_item (note, -1, "  ");
  g_assert_true (nt_note_is_empty (note));
  nt_note_insert_item (note, -1, "x");
  g_assert_false (nt_note_is_empty (note));
}

static void
test_checklist (void)
{
  static const char *const texts[] = { "a", "b", "c", "d", "e", NULL };
  g_autoptr(NtNote) note = list_note (texts);
  g_autoptr(GPtrArray) view = NULL;
  NtItem *b = note->items->pdata[1], *c = note->items->pdata[2], *d = note->items->pdata[3];
  g_autofree char *c_id = g_strdup (c->id);

  /* c and d under b */
  nt_note_set_indent (note, c->id, 1);
  nt_note_set_indent (note, d->id, 1);
  nt_note_set_indent (note, ((NtItem *) note->items->pdata[0])->id, 1);
  g_assert_cmpint (((NtItem *) note->items->pdata[0])->indent, ==, 0);   /* never the first */
  /* checking b checks its children */
  nt_note_check_item (note, b->id, TRUE);
  g_assert_true (c->checked && d->checked);
  g_assert_cmpuint (nt_note_count_checked (note), ==, 3);
  /* unchecking a child unchecks its parent */
  nt_note_check_item (note, d->id, FALSE);
  g_assert_false (b->checked);
  g_assert_true (c->checked);
  /* the checked ones last, each part in order */
  nt_note_check_item (note, ((NtItem *) note->items->pdata[0])->id, TRUE);
  view = nt_note_items_in_view (note, TRUE);
  g_assert_cmpstr (((NtItem *) view->pdata[0])->text, ==, "b");
  g_assert_cmpstr (((NtItem *) view->pdata[1])->text, ==, "d");
  g_assert_cmpstr (((NtItem *) view->pdata[2])->text, ==, "e");
  g_assert_cmpstr (((NtItem *) view->pdata[3])->text, ==, "a");
  g_assert_cmpstr (((NtItem *) view->pdata[4])->text, ==, "c");
  g_clear_pointer (&view, g_ptr_array_unref);
  view = nt_note_items_in_view (note, FALSE);
  g_assert_cmpstr (((NtItem *) view->pdata[0])->text, ==, "a");

  /* b moves with its children, after e */
  nt_note_move_item (note, b->id, NULL);
  g_assert_cmpstr (text_at (note, 0), ==, "a");
  g_assert_cmpstr (text_at (note, 1), ==, "e");
  g_assert_cmpstr (text_at (note, 2), ==, "b");
  g_assert_cmpstr (text_at (note, 3), ==, "c");
  g_assert_cmpstr (text_at (note, 4), ==, "d");
  /* before one of its own children: nothing */
  nt_note_move_item (note, b->id, c->id);
  g_assert_cmpstr (text_at (note, 2), ==, "b");
  /* a child moved to the top stands alone */
  nt_note_move_item (note, d->id, ((NtItem *) note->items->pdata[0])->id);
  g_assert_cmpstr (text_at (note, 0), ==, "d");
  g_assert_cmpint (d->indent, ==, 0);

  nt_note_uncheck_all (note);
  g_assert_cmpuint (nt_note_count_checked (note), ==, 0);
  nt_note_check_item (note, b->id, TRUE);
  nt_note_delete_checked (note);
  g_assert_cmpuint (note->items->len, ==, 3);
  g_assert_null (nt_note_find_item (note, c_id));

  /* removing a parent leaves its children standing */
  {
    static const char *const t2[] = { "p", "q", "r", NULL };
    g_autoptr(NtNote) n2 = list_note (t2);

    nt_note_set_indent (n2, ((NtItem *) n2->items->pdata[1])->id, 1);
    nt_note_remove_item (n2, ((NtItem *) n2->items->pdata[0])->id);
    g_assert_cmpint (((NtItem *) n2->items->pdata[0])->indent, ==, 0);
  }
}

static void
test_list_text (void)
{
  g_autoptr(NtNote) note = nt_note_new (NULL);
  g_autofree char *plain = NULL;

  g_free (note->title);
  note->title = g_strdup ("Trip");
  g_free (note->text);
  note->text = g_strdup ("passport\ntickets\n");
  nt_note_to_list (note);
  g_assert_true (note->is_list);
  g_assert_cmpuint (note->items->len, ==, 2);
  g_assert_cmpstr (text_at (note, 1), ==, "tickets");
  nt_note_check_item (note, ((NtItem *) note->items->pdata[0])->id, TRUE);
  plain = nt_note_to_plain_text (note);
  g_assert_cmpstr (plain, ==, "Trip\n\n☑ passport\n☐ tickets");
  nt_note_to_text (note);
  g_assert_false (note->is_list);
  g_assert_cmpstr (note->text, ==, "passport\ntickets");
  g_assert_cmpuint (note->items->len, ==, 0);
  /* and back: an empty text is one empty item */
  g_free (note->text);
  note->text = g_strdup ("");
  nt_note_to_list (note);
  g_assert_cmpuint (note->items->len, ==, 1);
}

static void
test_snapshot (void)
{
  static const char *const texts[] = { "a", "b", NULL };
  g_autoptr(NtNote) note = list_note (texts);
  g_autofree char *snap = nt_note_content_snapshot (note);

  note->color = NT_COLOR_PINK;
  nt_note_check_item (note, ((NtItem *) note->items->pdata[0])->id, TRUE);
  note->pinned = TRUE;
  g_assert_true (nt_note_restore_snapshot (note, snap));
  g_assert_cmpint (note->color, ==, NT_COLOR_DEFAULT);
  g_assert_false (((NtItem *) note->items->pdata[0])->checked);
  g_assert_true (note->pinned);     /* not content */
  g_assert_false (nt_note_restore_snapshot (note, "{"));
}

static void
test_copy_and_urls (void)
{
  static const char *const texts[] = { "see https://vibeos.top", NULL };
  g_autoptr(NtNote) note = list_note (texts);
  g_autoptr(NtNote) copy = nt_note_copy (note, NULL);

  g_assert_cmpstr (copy->id, !=, note->id);
  g_assert_cmpstr (((NtItem *) copy->items->pdata[0])->id, !=, ((NtItem *) note->items->pdata[0])->id);
  g_assert_cmpstr (text_at (copy, 0), ==, text_at (note, 0));
  g_assert_true (nt_note_has_url (copy));
  nt_note_to_text (copy);
  g_free (copy->text);
  copy->text = g_strdup ("no links");
  g_assert_false (nt_note_has_url (copy));
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/note/round-trip", test_round_trip);
  g_test_add_func ("/note/bad-files", test_bad_files);
  g_test_add_func ("/note/empty", test_empty);
  g_test_add_func ("/note/checklist", test_checklist);
  g_test_add_func ("/note/list-text", test_list_text);
  g_test_add_func ("/note/snapshot", test_snapshot);
  g_test_add_func ("/note/copy-urls", test_copy_and_urls);
  return g_test_run ();
}
