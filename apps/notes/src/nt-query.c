/* Views and the search (nt-query.h). */
#include "nt-query.h"
#include "nt-remind.h"

#include <string.h>

/* lower case, without accents: "Élan" and "elan" are the same word */
static char *
fold (const char *s)
{
  g_autofree char *nfd = g_utf8_normalize (s ? s : "", -1, G_NORMALIZE_NFD);
  g_autofree char *lower = g_utf8_casefold (nfd ? nfd : "", -1);
  GString *out = g_string_new (NULL);

  for (const char *p = lower; *p; p = g_utf8_next_char (p))
    {
      gunichar c = g_utf8_get_char (p);
      GUnicodeType t = g_unichar_type (c);

      if (t != G_UNICODE_NON_SPACING_MARK && t != G_UNICODE_SPACING_MARK && t != G_UNICODE_ENCLOSING_MARK)
        g_string_append_unichar (out, c);
    }
  return g_string_free (out, FALSE);
}

gboolean
nt_text_matches (const char *haystack, const char *words)
{
  g_autofree char *h = fold (haystack);
  g_autofree char *w = fold (words);
  g_auto(GStrv) parts = g_strsplit_set (w, " \t\n", -1);

  for (guint i = 0; parts[i]; i++)
    if (*parts[i] && !strstr (h, parts[i]))
      return FALSE;
  return TRUE;
}

gboolean
nt_note_is_kind (const NtNote *note, NtKind kind)
{
  switch (kind)
    {
    case NT_KIND_ANY:
      return TRUE;
    case NT_KIND_REMINDERS:
      return note->reminder.time != 0;
    case NT_KIND_LISTS:
      return note->is_list;
    case NT_KIND_IMAGES:
      return nt_note_has_attachment (note, NT_ATTACHMENT_IMAGE);
    case NT_KIND_DRAWINGS:
      return nt_note_has_attachment (note, NT_ATTACHMENT_DRAWING);
    case NT_KIND_RECORDINGS:
      return nt_note_has_attachment (note, NT_ATTACHMENT_AUDIO);
    case NT_KIND_URLS:
      return nt_note_has_url (note);
    default:
      return FALSE;
    }
}

/* everything the search's words look in */
static char *
searchable (NtStore *store, const NtNote *note)
{
  GString *s = g_string_new (note->title);

  g_string_append_c (s, '\n');
  if (note->is_list)
    for (guint i = 0; i < note->items->len; i++)
      g_string_append_printf (s, "%s\n", ((NtItem *) note->items->pdata[i])->text);
  else
    g_string_append_printf (s, "%s\n", note->text);
  for (guint i = 0; i < note->labels->len; i++)
    {
      NtLabel *label = nt_store_find_label (store, note->labels->pdata[i]);

      if (label)
        g_string_append_printf (s, "%s\n", label->name);
    }
  return g_string_free (s, FALSE);
}

gboolean
nt_query_matches (const NtQuery *q, NtStore *store, const NtNote *note)
{
  if (q->view == NT_VIEW_TRASH)
    return note->trashed != 0;
  if (note->trashed)
    return FALSE;
  switch (q->view)
    {
    case NT_VIEW_NOTES:
      if (note->archived)
        return FALSE;
      break;
    case NT_VIEW_REMINDERS:
      if (!note->reminder.time)
        return FALSE;
      break;
    case NT_VIEW_LABEL:
      if (!q->label || !nt_note_has_label (note, q->label))
        return FALSE;
      break;
    case NT_VIEW_ARCHIVE:
      if (!note->archived)
        return FALSE;
      break;
    default:
      break;
    }
  if (q->view != NT_VIEW_SEARCH)
    return TRUE;
  if (q->label && !nt_note_has_label (note, q->label))
    return FALSE;
  if (q->color >= 0 && (int) note->color != q->color)
    return FALSE;
  if (!nt_note_is_kind (note, q->kind))
    return FALSE;
  if (q->text && *q->text)
    {
      g_autofree char *hay = searchable (store, note);

      return nt_text_matches (hay, q->text);
    }
  return TRUE;
}

static int
by_order (gconstpointer a, gconstpointer b)
{
  const NtNote *x = *(NtNote **) a, *y = *(NtNote **) b;

  if (x->order != y->order)
    return x->order > y->order ? -1 : 1;
  return g_strcmp0 (x->id, y->id);
}

/* pinned first; in a label's view the archived last */
static int
by_place (gconstpointer a, gconstpointer b)
{
  const NtNote *x = *(NtNote **) a, *y = *(NtNote **) b;

  if (x->archived != y->archived)
    return x->archived ? 1 : -1;
  if (x->pinned != y->pinned)
    return x->pinned ? -1 : 1;
  return by_order (a, b);
}

static gint64 sort_now;

/* the upcoming ones (a repeating one always is) by their next time, then the sent ones, the latest first */
static int
by_reminder (gconstpointer a, gconstpointer b)
{
  const NtNote *x = *(NtNote **) a, *y = *(NtNote **) b;
  gboolean x_past = nt_remind_is_past (&x->reminder, sort_now), y_past = nt_remind_is_past (&y->reminder, sort_now);
  gint64 xt = nt_remind_shown_time (&x->reminder, sort_now), yt = nt_remind_shown_time (&y->reminder, sort_now);

  if (x_past != y_past)
    return x_past ? 1 : -1;
  if (xt != yt)
    return (xt < yt) != x_past ? -1 : 1;
  return by_order (a, b);
}

static int
by_trashed (gconstpointer a, gconstpointer b)
{
  const NtNote *x = *(NtNote **) a, *y = *(NtNote **) b;

  if (x->trashed != y->trashed)
    return x->trashed > y->trashed ? -1 : 1;
  return by_order (a, b);
}

GPtrArray *
nt_query_run (const NtQuery *q, NtStore *store)
{
  g_autoptr(GPtrArray) all = nt_store_get_notes (store);
  GPtrArray *notes = g_ptr_array_new ();

  for (guint i = 0; i < all->len; i++)
    if (nt_query_matches (q, store, all->pdata[i]))
      g_ptr_array_add (notes, all->pdata[i]);
  switch (q->view)
    {
    case NT_VIEW_REMINDERS:
      sort_now = q->now ? q->now : g_get_real_time () / G_USEC_PER_SEC;
      g_ptr_array_sort (notes, by_reminder);
      break;
    case NT_VIEW_TRASH:
      g_ptr_array_sort (notes, by_trashed);
      break;
    case NT_VIEW_ARCHIVE:
    case NT_VIEW_SEARCH:
      g_ptr_array_sort (notes, q->view == NT_VIEW_SEARCH ? by_place : by_order);
      break;
    default:
      g_ptr_array_sort (notes, by_place);
      break;
    }
  return notes;
}

guint
nt_query_pinned (const NtQuery *q, GPtrArray *notes)
{
  guint n = 0;

  if (q->view != NT_VIEW_NOTES && q->view != NT_VIEW_LABEL && q->view != NT_VIEW_SEARCH)
    return 0;
  while (n < notes->len && ((NtNote *) notes->pdata[n])->pinned && !((NtNote *) notes->pdata[n])->archived)
    n++;
  return n;
}

guint
nt_query_upcoming (const NtQuery *q, GPtrArray *notes)
{
  gint64 now = q->now ? q->now : g_get_real_time () / G_USEC_PER_SEC;
  guint n = 0;

  while (n < notes->len && !nt_remind_is_past (&((NtNote *) notes->pdata[n])->reminder, now))
    n++;
  return n;
}
