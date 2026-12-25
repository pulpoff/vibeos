/* VgMessageList: a chat's loaded messages, by id, in days (vg-message-list.h). */
#include "vg-message-list.h"

/* a run from one sender breaks after this long between two messages */
#define SERIES_GAP (5 * 60)     /* ChatActivity: a run goes on within 300 s */

struct _VgMessageList {
  GObject    parent;
  gint64     chat_id;
  GPtrArray *messages;        /* VgMessage, by id */
};

static GType
item_type (GListModel *model)
{
  return VG_TYPE_MESSAGE;
}

static guint
n_items (GListModel *model)
{
  return VG_MESSAGE_LIST (model)->messages->len;
}

static gpointer
get_item (GListModel *model, guint position)
{
  VgMessageList *self = VG_MESSAGE_LIST (model);

  return position < self->messages->len ? g_object_ref (self->messages->pdata[position]) : NULL;
}

static void
list_model_init (GListModelInterface *iface)
{
  iface->get_item_type = item_type;
  iface->get_n_items = n_items;
  iface->get_item = get_item;
}

/* the section of `position`: the messages of its day, by binary search on each side */
static void
get_section (GtkSectionModel *model, guint position, guint *out_start, guint *out_end)
{
  VgMessageList *self = VG_MESSAGE_LIST (model);
  GPtrArray *m = self->messages;
  guint lo, hi;
  gint day;

  if (position >= m->len)
    {
      *out_start = m->len;
      *out_end = G_MAXUINT;
      return;
    }
  day = vg_message_day (m->pdata[position]);
  lo = 0;
  hi = position;
  while (lo < hi)
    {
      guint mid = (lo + hi) / 2;

      if (vg_message_day (m->pdata[mid]) < day)
        lo = mid + 1;
      else
        hi = mid;
    }
  *out_start = lo;
  lo = position + 1;
  hi = m->len;
  while (lo < hi)
    {
      guint mid = (lo + hi) / 2;

      if (vg_message_day (m->pdata[mid]) <= day)
        lo = mid + 1;
      else
        hi = mid;
    }
  *out_end = lo;
}

static void
section_model_init (GtkSectionModelInterface *iface)
{
  iface->get_section = get_section;
}

G_DEFINE_FINAL_TYPE_WITH_CODE (VgMessageList, vg_message_list, G_TYPE_OBJECT,
                               G_IMPLEMENT_INTERFACE (G_TYPE_LIST_MODEL, list_model_init)
                               G_IMPLEMENT_INTERFACE (GTK_TYPE_SECTION_MODEL, section_model_init))

static void
vg_message_list_finalize (GObject *object)
{
  g_ptr_array_unref (VG_MESSAGE_LIST (object)->messages);
  G_OBJECT_CLASS (vg_message_list_parent_class)->finalize (object);
}

static void
vg_message_list_class_init (VgMessageListClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = vg_message_list_finalize;
}

static void
vg_message_list_init (VgMessageList *self)
{
  self->messages = g_ptr_array_new_with_free_func (g_object_unref);
}

VgMessageList *
vg_message_list_new (gint64 chat_id)
{
  VgMessageList *self = g_object_new (VG_TYPE_MESSAGE_LIST, NULL);

  self->chat_id = chat_id;
  return self;
}

gint64
vg_message_list_get_chat (VgMessageList *self)
{
  return self->chat_id;
}

guint
vg_message_list_length (VgMessageList *self)
{
  return self->messages->len;
}

VgMessage *
vg_message_list_get (VgMessageList *self, guint index)
{
  return index < self->messages->len ? self->messages->pdata[index] : NULL;
}

guint
vg_message_list_lower (VgMessageList *self, gint64 id)
{
  guint lo = 0, hi = self->messages->len;

  while (lo < hi)
    {
      guint mid = (lo + hi) / 2;

      if (((VgMessage *) self->messages->pdata[mid])->id < id)
        lo = mid + 1;
      else
        hi = mid;
    }
  return lo;
}

int
vg_message_list_find (VgMessageList *self, gint64 id)
{
  guint i = vg_message_list_lower (self, id);

  return i < self->messages->len && ((VgMessage *) self->messages->pdata[i])->id == id ? (int) i : -1;
}

VgMessage *
vg_message_list_lookup (VgMessageList *self, gint64 id)
{
  int i = vg_message_list_find (self, id);

  return i >= 0 ? self->messages->pdata[i] : NULL;
}

gint64
vg_message_list_first_id (VgMessageList *self)
{
  return self->messages->len ? ((VgMessage *) self->messages->pdata[0])->id : 0;
}

gint64
vg_message_list_last_id (VgMessageList *self)
{
  return self->messages->len ? ((VgMessage *) self->messages->pdata[self->messages->len - 1])->id : 0;
}

/* whether b goes on a run a began */
static gboolean
same_series (VgMessage *a, VgMessage *b)
{
  return a->sender_id == b->sender_id && a->sender_is_chat == b->sender_is_chat &&
         a->kind != VG_CONTENT_SERVICE && b->kind != VG_CONTENT_SERVICE && b->date - a->date <= SERIES_GAP &&
         vg_message_day (a) == vg_message_day (b);
}

/* the flags of the messages from `from` to `to` (inclusive) set again; those that change and were already there
 * (not in [fresh_from, fresh_to)) are told */
static void
update_series (VgMessageList *self, int from, int to, guint fresh_from, guint fresh_to)
{
  GPtrArray *m = self->messages;

  from = MAX (from, 0);
  to = MIN (to, (int) m->len - 1);
  for (int i = from; i <= to; i++)
    {
      VgMessage *msg = m->pdata[i];
      gboolean first = i == 0 || !same_series (m->pdata[i - 1], msg);
      gboolean last = i == (int) m->len - 1 || !same_series (msg, m->pdata[i + 1]);

      if (first == msg->series_first && last == msg->series_last)
        continue;
      msg->series_first = first;
      msg->series_last = last;
      if ((guint) i < fresh_from || (guint) i >= fresh_to)
        vg_message_changed (msg);
    }
}

static int
by_id (gconstpointer a, gconstpointer b)
{
  gint64 x = (*(VgMessage **) a)->id, y = (*(VgMessage **) b)->id;

  return x < y ? -1 : x > y;
}

guint
vg_message_list_add (VgMessageList *self, GPtrArray *messages)
{
  /* the pointers alone: g_ptr_array_copy would take the array's free function along */
  g_autoptr (GPtrArray) sorted = g_ptr_array_new_full (messages->len, NULL);
  GPtrArray *m = self->messages;
  guint added = 0, i = 0;

  g_ptr_array_extend (sorted, messages, NULL, NULL);
  g_ptr_array_sort (sorted, by_id);
  while (i < sorted->len)
    {
      VgMessage *msg = sorted->pdata[i];
      guint at = vg_message_list_lower (self, msg->id), run = 0;

      if (msg->chat_id != self->chat_id && self->chat_id)
        {
          i++;
          continue;
        }
      if (at < m->len && ((VgMessage *) m->pdata[at])->id == msg->id)
        {
          VgMessage *had = m->pdata[at];

          /* the same message again: the one shown stays (its bubble is not made again), with the newer content
           * when it was edited or sent since */
          if (had != msg && (had->edit_date != msg->edit_date || had->pending != msg->pending))
            {
              vg_message_take_content (had, msg);
              had->edit_date = msg->edit_date;
              had->pending = msg->pending;
              had->failed = msg->failed;
              vg_message_changed (had);
            }
          i++;
          continue;
        }
      /* a run: every message after this one that lands before the same neighbour */
      while (i + run < sorted->len)
        {
          VgMessage *next = sorted->pdata[i + run];

          if (run > 0 && at + run < m->len && next->id >= ((VgMessage *) m->pdata[at + run])->id)
            break;
          if (run > 0 && next->id == ((VgMessage *) sorted->pdata[i + run - 1])->id)
            break;
          g_ptr_array_insert (m, at + run, g_object_ref (next));
          run++;
        }
      update_series (self, (int) at - 1, at + run, at, at + run);
      g_list_model_items_changed (G_LIST_MODEL (self), at, 0, run);
      added += run;
      i += run;
    }
  return added;
}

void
vg_message_list_add_one (VgMessageList *self, VgMessage *message)
{
  g_autoptr (GPtrArray) one = g_ptr_array_new ();

  g_ptr_array_add (one, message);
  vg_message_list_add (self, one);
}

void
vg_message_list_remove (VgMessageList *self, const gint64 *ids, guint n)
{
  for (guint k = 0; k < n; k++)
    {
      int i = vg_message_list_find (self, ids[k]);

      if (i < 0)
        continue;
      g_ptr_array_remove_index (self->messages, i);
      update_series (self, i - 1, i, 0, 0);
      g_list_model_items_changed (G_LIST_MODEL (self), i, 1, 0);
    }
}

void
vg_message_list_clear (VgMessageList *self)
{
  guint n = self->messages->len;

  if (!n)
    return;
  g_ptr_array_set_size (self->messages, 0);
  g_list_model_items_changed (G_LIST_MODEL (self), 0, n, 0);
}
