/* vg-chat-page: a chat (vg-pages.h).
 *
 * Its messages are an VgMessageView of VgBubble over an VgMessageList, each day's under its pill: only the bubbles on
 * screen and near it are bound, however long the chat. A page of history is asked for at the start (around
 * the first unread message, or the newest), older pages as the top comes near, newer ones as the bottom does when the
 * chat was opened in the middle. Messages the local history kept after their deletion are put back in their places.
 *
 * Reading: the messages seen are marked read as they come into view (viewMessages), unless ghost mode keeps read
 * receipts off; typing is told (sendChatAction) unless ghost mode keeps that off too. The arrow at the bottom right
 * goes to the newest message, with the number of unread ones on it. */
#include "vg-pages.h"

#include "vg-avatar.h"
#include "vg-bubble.h"
#include "vg-format.h"
#include "vg-frames.h"
#include "vg-message-list.h"
#include "vg-message-view.h"
#include "vg-ui.h"
#include "vg-voice.h"

#include <glib/gi18n.h>
#include <spongy-gtk.h>
#include <vibeos.h>

#define PAGE_SIZE 50
/* A page of older or newer messages goes into the list this many a frame: a whole one, as the message view binds
 * bubbles only for the rows near the screen, a few a frame */
#define ROWS_A_FRAME PAGE_SIZE

typedef struct {
  VgBubbleHost   host;        /* first: the bubbles' host is the page */
  GtkWidget     *page, *header, *back, *avatar, *title, *status, *more;
  GtkWidget     *view, *scroll, *fab, *fab_badge, *loading;
  GtkWidget     *composer, *entry, *placeholder, *send, *reply_strip, *reply_name, *reply_text, *channel_bar;
  GtkWidget     *channel_button;
  VgChat        *chat;
  VgMessageList *messages;
  GHashTable    *replies;     /* MessageKey -> VgMessage, asked for */
  GHashTable    *asked;       /* MessageKey: replies asked for */
  gint64         target;      /* the message to show first, 0: the first unread or the end */
  gint64         reply_to;
  gboolean       loading_older, loading_newer, at_start, has_newest, positioned, stick;
  guint          read_id, status_id, highlight_id, fab_id;
  gint64         typing_sent;
  gulong         voice_id;
  guint          generation;  /* a jump clears the list: answers to older requests are dropped */
  GPtrArray     *queue;       /* VgMessage: a page on its way into the list, the next to go in first */
  guint          queue_tick;
} Page;

static Page *
page_of (GtkWidget *widget)
{
  return g_object_get_data (G_OBJECT (widget), "vg-chat-page");
}

static void load_older (Page *p);
static void load_newer (Page *p);
static void schedule_read (Page *p);
static void update_fab (Page *p);

/* ---- the header ---- */

static void
update_header (Page *p)
{
  g_autofree char *status = vg_format_chat_status (vg_app ()->store, p->chat);

  gtk_label_set_text (GTK_LABEL (p->title), p->chat->title);
  gtk_label_set_text (GTK_LABEL (p->status), status);
  if (p->chat->action)
    gtk_widget_add_css_class (p->status, "vg-status-action");
  else
    gtk_widget_remove_css_class (p->status, "vg-status-action");
  gtk_widget_set_visible (p->status, *status != '\0');
  vg_avatar_set_chat (VG_AVATAR (p->avatar), p->chat);
}

static void update_bottom (Page *p);

static void
on_chat_changed (VgChat *chat, Page *p)
{
  update_header (p);
  update_fab (p);
  if (p->chat->can_send != (p->composer && gtk_widget_get_visible (p->composer)))
    update_bottom (p);
  if (p->channel_button)
    gtk_button_set_label (GTK_BUTTON (p->channel_button), vg_chat_is_muted (chat) ? _("Unmute") : _("Mute"));
}

static void
on_user_changed (VgStore *store, gint64 id, Page *p)
{
  if (p->chat->kind == VG_CHAT_PRIVATE && id == p->chat->type_id)
    update_header (p);
}

static gboolean
status_tick (gpointer data)
{
  update_header (data);
  return G_SOURCE_CONTINUE;
}

/* ---- the list's position ---- */

static GtkAdjustment *
vadjustment (Page *p)
{
  return spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (p->scroll));
}

static gboolean
at_bottom (Page *p)
{
  GtkAdjustment *adj = vadjustment (p);

  return gtk_adjustment_get_value (adj) + gtk_adjustment_get_page_size (adj) >= gtk_adjustment_get_upper (adj) - 24;
}

static void
scroll_to_index (Page *p, guint index, gboolean top)
{
  vg_message_view_scroll_to (VG_MESSAGE_VIEW (p->view), index, top);
}

static void
scroll_to_end (Page *p)
{
  guint n = vg_message_list_length (p->messages);

  if (n)
    scroll_to_index (p, n - 1, FALSE);
  p->stick = TRUE;
}

static void
update_fab (Page *p)
{
  gboolean show = (!p->has_newest || !at_bottom (p)) && vg_message_list_length (p->messages) > 0;
  int unread = p->chat->unread_count;

  gtk_widget_set_visible (p->fab, show);
  if (unread > 0)
    {
      g_autofree char *count = vg_format_count (unread);

      gtk_label_set_text (GTK_LABEL (p->fab_badge), count);
    }
  gtk_widget_set_visible (p->fab_badge, show && unread > 0);   /* over the button, not in it */
}

/* the next page, when the list is within three screens of an end */
static void
check_ends (Page *p)
{
  GtkAdjustment *adj = vadjustment (p);
  double value = gtk_adjustment_get_value (adj), page = gtk_adjustment_get_page_size (adj);

  if (!p->positioned)
    return;
  if (value < page * 3)
    load_older (p);
  if (value + page * 4 > gtk_adjustment_get_upper (adj))
    load_newer (p);
}

static gboolean
fab_later (gpointer data)
{
  Page *p = data;

  p->fab_id = 0;
  update_fab (p);
  return G_SOURCE_REMOVE;
}

static void
on_value_changed (GtkAdjustment *adj, Page *p)
{
  if (!p->positioned)
    return;
  p->stick = at_bottom (p) && p->has_newest;
  check_ends (p);
  /* after the layout: the list's value changes while it is laid out, and the arrow shown then would be measured in
   * the middle of its overlay's allocation */
  if (!p->fab_id)
    p->fab_id = g_idle_add (fab_later, p);
  schedule_read (p);
}

static void
on_upper_changed (GtkAdjustment *adj, GParamSpec *pspec, Page *p)
{
  /* the pictures and the bubbles measured as they came in: kept at the end when it was there */
  if (p->stick && p->positioned)
    scroll_to_end (p);
}

/* ---- reading ---- */

static VgMessage *
message_at (Page *p, double y)
{
  GtkWidget *picked = gtk_widget_pick (p->view, gtk_widget_get_width (p->view) / 2.0, y, GTK_PICK_DEFAULT);
  GtkWidget *bubble = picked ? gtk_widget_get_ancestor (picked, VG_TYPE_BUBBLE) : NULL;

  return bubble ? vg_bubble_get_message (VG_BUBBLE (bubble)) : NULL;
}

static gboolean
mark_read (gpointer data)
{
  Page *p = data;
  VgMessage *bottom;
  GtkRoot *root = gtk_widget_get_root (p->page);
  g_autoptr (GArray) ids = NULL;
  guint from;

  p->read_id = 0;
  if (vg_ghost_read () || !root || !gtk_window_is_active (GTK_WINDOW (root)) || !gtk_widget_get_mapped (p->view))
    return G_SOURCE_REMOVE;
  bottom = message_at (p, gtk_widget_get_height (p->view) - 8);
  if (!bottom && p->stick)
    bottom = vg_message_list_get (p->messages, vg_message_list_length (p->messages) - 1);
  if (!bottom || (bottom->id <= p->chat->last_read_inbox && !p->chat->marked_unread))
    return G_SOURCE_REMOVE;
  ids = g_array_new (FALSE, FALSE, sizeof (gint64));
  from = vg_message_list_lower (p->messages, p->chat->last_read_inbox + 1);
  for (guint i = from; i < vg_message_list_length (p->messages); i++)
    {
      VgMessage *m = vg_message_list_get (p->messages, i);

      if (m->id > bottom->id)
        break;
      if (!m->deleted && !m->pending)
        g_array_append_val (ids, m->id);
    }
  if (!ids->len)
    g_array_append_val (ids, bottom->id);
  {
    JsonObject *req = vg_req ("viewMessages");

    json_object_set_int_member (req, "chat_id", p->chat->id);
    vg_req_ids (req, "message_ids", (gint64 *) ids->data, ids->len);
    json_object_set_boolean_member (req, "force_read", TRUE);
    vg_td_send (vg_app ()->td, req, NULL, NULL);
  }
  return G_SOURCE_REMOVE;
}

static void
schedule_read (Page *p)
{
  if (!p->read_id && !vg_ghost_read ())
    p->read_id = g_timeout_add (250, mark_read, p);
}

/* ---- history ---- */

static void
merge_kept (GPtrArray *deleted, GHashTable *edits, gpointer owner)
{
  Page *p = page_of (owner);
  g_autoptr (GPtrArray) add = NULL;
  GHashTableIter iter;
  gpointer key, value;

  if (!p)
    return;
  /* edits counted: the messages with earlier versions kept */
  g_hash_table_iter_init (&iter, edits);
  while (g_hash_table_iter_next (&iter, &key, &value))
    {
      VgMessage *m = vg_message_list_lookup (p->messages, *(gint64 *) key);

      if (m && m->n_edits != (guint) GPOINTER_TO_INT (value))
        {
          m->n_edits = GPOINTER_TO_INT (value);
          vg_message_changed (m);
        }
    }
  /* the deleted ones kept, where they were */
  add = g_ptr_array_new ();
  for (guint i = 0; i < deleted->len; i++)
    {
      VgMessage *m = deleted->pdata[i];

      if (vg_message_list_find (p->messages, m->id) < 0)
        g_ptr_array_add (add, m);
    }
  if (add->len)
    vg_message_list_add (p->messages, add);
}

static void
load_kept (Page *p, GPtrArray *messages, gboolean newest)
{
  g_autoptr (GArray) ids = g_array_new (FALSE, FALSE, sizeof (gint64));
  gint64 lo = G_MAXINT64, hi = 0;

  if (!vg_app ()->history || !messages->len)
    return;
  for (guint i = 0; i < messages->len; i++)
    {
      VgMessage *m = messages->pdata[i];

      g_array_append_val (ids, m->id);
      lo = MIN (lo, m->id);
      hi = MAX (hi, m->id);
    }
  /* the deleted ones between the page's first and last, and after the newest */
  vg_history_load_async (vg_app ()->history, p->chat->id, lo, newest ? 0 : hi, ids, G_OBJECT (p->page), merge_kept);
}

static void
position (Page *p)
{
  guint n = vg_message_list_length (p->messages);
  gint64 target = p->target;

  if (!n)
    return;
  if (!target && p->chat->unread_count > 0 && p->chat->last_read_inbox)
    {
      guint i = vg_message_list_lower (p->messages, p->chat->last_read_inbox + 1);

      if (i < n)
        {
          scroll_to_index (p, i, TRUE);
          p->stick = FALSE;
          p->positioned = TRUE;
          return;
        }
    }
  if (target)
    {
      int i = vg_message_list_find (p->messages, target);

      if (i < 0)
        i = MIN (vg_message_list_lower (p->messages, target), n - 1);
      p->host.highlight = target;
      p->host.highlight_until = g_get_monotonic_time () + 1500 * 1000;
      scroll_to_index (p, i, TRUE);
      p->stick = FALSE;
      p->positioned = TRUE;
      p->target = 0;
      return;
    }
  scroll_to_end (p);
  p->positioned = TRUE;
}

/* ---- a page into the list, a few rows a frame ---- */

static void check_ends (Page *p);

static void
queue_clear (Page *p)
{
  if (p->queue_tick)
    gtk_widget_remove_tick_callback (p->view, p->queue_tick);
  p->queue_tick = 0;
  g_ptr_array_set_size (p->queue, 0);
}

static void
queue_gone (gpointer data)
{
  ((Page *) data)->queue_tick = 0;
}

static gboolean
queue_drain (GtkWidget *view, GdkFrameClock *clock, gpointer data)
{
  Page *p = data;
  g_autoptr (GPtrArray) chunk = g_ptr_array_new_with_free_func (g_object_unref);

  while (p->queue->len && chunk->len < ROWS_A_FRAME)
    g_ptr_array_add (chunk, g_ptr_array_steal_index (p->queue, 0));
  {
    gint64 since = g_get_monotonic_time ();

    vg_message_list_add (p->messages, chunk);
    vg_frames_cost (VG_FRAMES_INSERT, since);
  }
  if (p->queue->len)
    return G_SOURCE_CONTINUE;
  /* the whole page in: the next one, if the list is near its end still */
  check_ends (p);
  return G_SOURCE_REMOVE;
}

static int
newest_first (gconstpointer a, gconstpointer b)
{
  gint64 x = (*(VgMessage **) a)->id, y = (*(VgMessage **) b)->id;

  return x > y ? -1 : x < y;
}

static int
oldest_first (gconstpointer a, gconstpointer b)
{
  return -newest_first (a, b);
}

/* older ones (`older`) from the newest down, newer ones from the oldest up: each frame's rows next to the list's */
static void
queue_add (Page *p, GPtrArray *messages, gboolean older)
{
  for (guint i = 0; i < messages->len; i++)
    g_ptr_array_add (p->queue, g_object_ref (messages->pdata[i]));
  g_ptr_array_sort (p->queue, older ? newest_first : oldest_first);
  if (queue_drain (p->view, NULL, p) == G_SOURCE_CONTINUE && !p->queue_tick)
    p->queue_tick = gtk_widget_add_tick_callback (p->view, queue_drain, p, queue_gone);
}

/* each request's answer, with what it was for */
typedef struct {
  Page   *p;
  guint   generation;
  int     kind;
  gint64  from;
  int     limit;
} Pending;

static void
on_page (VgEvent *answer, gpointer owner)
{
  Pending *pending = g_object_steal_data (owner, "vg-pending");
  Page *p = page_of (owner);
  GPtrArray *got = answer->messages;
  gboolean newest;

  if (!p || !pending)
    {
      g_free (pending);
      return;
    }
  if (pending->generation != p->generation)
    {
      g_free (pending);
      return;
    }
  gtk_widget_set_visible (p->loading, FALSE);
  if (pending->kind == 1)
    p->loading_older = FALSE;
  else if (pending->kind == 2)
    p->loading_newer = FALSE;
  if (g_str_equal (answer->type, "error") || !got)
    {
      g_free (pending);
      return;
    }
  /* the newest reached: its last message among them, or nothing newer than the page asked from (TDLib may give
   * fewer than the limit before the end) */
  newest = (pending->kind == 0 && pending->from == 0) ||
           (pending->kind != 1 && got->len && p->chat->last_message &&
            ((VgMessage *) got->pdata[0])->id >= p->chat->last_message->id) ||
           (pending->kind == 2 && (!got->len || ((VgMessage *) got->pdata[0])->id <= pending->from));
  if (newest)
    p->has_newest = TRUE;
  if (pending->kind == 1 && got->len == 0)
    p->at_start = TRUE;
  load_kept (p, got, newest);
  if (pending->kind == 0)
    vg_message_list_add (p->messages, got);
  else
    queue_add (p, got, pending->kind == 1);   /* busy until it is all in: the next page goes on from its end */
  if (pending->kind == 0)
    {
      position (p);
      /* TDLib's first answer can be a few messages from its cache: the rest after them */
      if (got->len < (guint) pending->limit / 2)
        load_older (p);
    }
  else if (pending->kind == 1 && got->len > 0 && got->len < 10)
    load_older (p);
  if (p->stick && newest)
    scroll_to_end (p);
  update_fab (p);
  schedule_read (p);
  g_free (pending);
}

static void
request_history (Page *p, int kind, gint64 from, int offset, int limit)
{
  JsonObject *req = vg_req ("getChatHistory");
  Pending *pending = g_new0 (Pending, 1);

  pending->p = p;
  pending->generation = p->generation;
  pending->kind = kind;
  pending->from = from;
  pending->limit = limit;
  /* one request at a time per page: the next waits for this one's answer */
  g_object_set_data_full (G_OBJECT (p->page), "vg-pending", pending, g_free);
  json_object_set_int_member (req, "chat_id", p->chat->id);
  json_object_set_int_member (req, "from_message_id", from);
  json_object_set_int_member (req, "offset", offset);
  json_object_set_int_member (req, "limit", limit);
  json_object_set_boolean_member (req, "only_local", FALSE);
  vg_td_send (vg_app ()->td, req, on_page, p->page);
}

static gboolean
busy (Page *p)
{
  return g_object_get_data (G_OBJECT (p->page), "vg-pending") != NULL || p->queue->len > 0;
}

static void
load_older (Page *p)
{
  if (p->at_start || p->loading_older || busy (p) || !vg_message_list_length (p->messages))
    return;
  p->loading_older = TRUE;
  request_history (p, 1, vg_message_list_first_id (p->messages), 0, PAGE_SIZE);
}

static void
load_newer (Page *p)
{
  if (p->has_newest || p->loading_newer || busy (p) || !vg_message_list_length (p->messages))
    return;
  p->loading_newer = TRUE;
  request_history (p, 2, vg_message_list_last_id (p->messages), -(PAGE_SIZE - 1), PAGE_SIZE);
}

/* the list emptied and loaded again around `target` (0: the newest) */
static void
load_around (Page *p, gint64 target)
{
  p->generation++;
  g_object_set_data (G_OBJECT (p->page), "vg-pending", NULL);
  queue_clear (p);
  vg_message_list_clear (p->messages);
  p->at_start = p->has_newest = p->positioned = FALSE;
  p->loading_older = p->loading_newer = FALSE;
  p->target = target;
  p->stick = target == 0;
  gtk_widget_set_visible (p->loading, TRUE);
  if (target)
    request_history (p, 0, target, -PAGE_SIZE / 2, PAGE_SIZE);
  else
    request_history (p, 0, 0, 0, PAGE_SIZE);
}

static void
first_load (Page *p)
{
  VgChat *chat = p->chat;

  if (p->target)
    load_around (p, p->target);
  else if (chat->unread_count > 0 && chat->last_read_inbox && chat->last_message &&
           chat->last_read_inbox < chat->last_message->id)
    {
      p->generation++;
      p->stick = FALSE;
      gtk_widget_set_visible (p->loading, TRUE);
      /* from the last one read, a page around it: the unread ones after it, a few read ones before */
      request_history (p, 0, chat->last_read_inbox, -(PAGE_SIZE - 10), PAGE_SIZE);
    }
  else
    load_around (p, 0);
}

/* ---- updates ---- */

static void
on_new_message (VgStore *store, VgMessage *message, Page *p)
{
  gboolean bottom = p->stick || at_bottom (p);

  if (message->chat_id != p->chat->id || !p->has_newest)
    {
      update_fab (p);
      return;
    }
  vg_message_list_add_one (p->messages, message);
  if (bottom || message->outgoing)
    scroll_to_end (p);
  update_fab (p);
  schedule_read (p);
}

static void
on_message_sent (VgStore *store, VgMessage *message, gint64 old_id, Page *p)
{
  if (message->chat_id != p->chat->id)
    return;
  vg_message_list_remove (p->messages, &old_id, 1);
  if (p->has_newest)
    vg_message_list_add_one (p->messages, message);
  if (p->stick)
    scroll_to_end (p);
}

static void
on_message_content (VgStore *store, gint64 chat, gint64 id, VgMessage *with, Page *p)
{
  VgMessage *m;

  if (chat != p->chat->id || !(m = vg_message_list_lookup (p->messages, id)))
    return;
  vg_message_take_content (m, with);
  vg_message_changed (m);
}

static void
on_message_edited (VgStore *store, gint64 chat, gint64 id, gint64 edit_date, Page *p)
{
  VgMessage *m;

  if (chat != p->chat->id || !(m = vg_message_list_lookup (p->messages, id)))
    return;
  m->edit_date = edit_date;
  if (g_settings_get_boolean (vg_app ()->settings, "keep-edits"))
    m->n_edits++;
  vg_message_changed (m);
}

static void
on_messages_deleted (VgStore *store, gint64 chat, GArray *ids, gboolean permanent, Page *p)
{
  gboolean keep = permanent && g_settings_get_boolean (vg_app ()->settings, "keep-deleted");

  if (chat != p->chat->id)
    return;
  if (!keep)
    {
      vg_message_list_remove (p->messages, (gint64 *) ids->data, ids->len);
      return;
    }
  for (guint i = 0; i < ids->len; i++)
    {
      VgMessage *m = vg_message_list_lookup (p->messages, g_array_index (ids, gint64, i));

      if (m && !m->deleted)
        {
          m->deleted = TRUE;
          vg_message_changed (m);
        }
    }
}

static void
on_voice (gint64 chat, gint64 message, gpointer data)
{
  Page *p = data;
  VgMessage *m;

  if (chat != p->chat->id)
    return;
  m = vg_message_list_lookup (p->messages, message);
  if (m)
    g_signal_emit_by_name (m, "changed");
}

/* ---- the bubbles' host ---- */

/* a message replied to: its chat and id (a reply may be to a message in another chat, whose id says nothing here) */
typedef struct {
  gint64 chat_id, id;
} MessageKey;

static guint
key_hash (gconstpointer data)
{
  const MessageKey *k = data;

  return g_int64_hash (&k->id) ^ g_int64_hash (&k->chat_id);
}

static gboolean
key_equal (gconstpointer a, gconstpointer b)
{
  const MessageKey *ka = a, *kb = b;

  return ka->id == kb->id && ka->chat_id == kb->chat_id;
}

static MessageKey
replied_key (Page *p, VgMessage *m)
{
  return (MessageKey) { m->reply_chat_id ? m->reply_chat_id : p->chat->id, m->reply_to_id };
}

static void
on_reply (VgEvent *answer, gpointer owner)
{
  Page *p = page_of (owner);
  MessageKey key;

  if (!p || !answer->message)
    return;
  key = (MessageKey) { answer->message->chat_id, answer->message->id };
  g_hash_table_insert (p->replies, g_memdup2 (&key, sizeof key), g_object_ref (answer->message));
  /* the bubbles replying to it say who and what now */
  for (guint i = 0; i < vg_message_list_length (p->messages); i++)
    {
      VgMessage *m = vg_message_list_get (p->messages, i);
      MessageKey their = replied_key (p, m);

      if (m->reply_to_id && key_equal (&their, &key))
        g_signal_emit_by_name (m, "changed");
    }
}

static VgMessage *
host_reply (VgBubbleHost *host, VgMessage *message)
{
  Page *p = (Page *) host;
  MessageKey key = replied_key (p, message);
  VgMessage *m = message->reply_chat_id ? NULL : vg_message_list_lookup (p->messages, key.id);
  JsonObject *req;

  if (m)
    return m;
  m = g_hash_table_lookup (p->replies, &key);
  if (m || g_hash_table_contains (p->asked, &key))
    return m;
  g_hash_table_add (p->asked, g_memdup2 (&key, sizeof key));
  if (message->reply_chat_id)
    {
      /* in another chat: TDLib finds it from the reply */
      req = vg_req ("getRepliedMessage");
      json_object_set_int_member (req, "chat_id", message->chat_id);
      json_object_set_int_member (req, "message_id", message->id);
    }
  else
    {
      req = vg_req ("getMessage");
      json_object_set_int_member (req, "chat_id", key.chat_id);
      json_object_set_int_member (req, "message_id", key.id);
    }
  vg_td_send (vg_app ()->td, req, on_reply, p->page);
  return NULL;
}

static int
host_voice (VgBubbleHost *host, VgMessage *message, double *progress)
{
  return vg_voice_state (vg_app ()->voice, message->chat_id, message->id, progress);
}

static gboolean
highlight_done (gpointer data)
{
  Page *p = data;
  VgMessage *m = vg_message_list_lookup (p->messages, p->host.highlight);

  p->highlight_id = 0;
  p->host.highlight = 0;
  if (m)
    g_signal_emit_by_name (m, "changed");
  return G_SOURCE_REMOVE;
}

static void
go_to (Page *p, gint64 id)
{
  int i = vg_message_list_find (p->messages, id);

  if (i < 0)
    {
      load_around (p, id);
      return;
    }
  p->host.highlight = id;
  p->host.highlight_until = g_get_monotonic_time () + 1500 * 1000;
  g_signal_emit_by_name (vg_message_list_get (p->messages, i), "changed");
  g_clear_handle_id (&p->highlight_id, g_source_remove);
  p->highlight_id = g_timeout_add (1600, highlight_done, p);
  p->stick = FALSE;
  scroll_to_index (p, i, TRUE);
}

static void
on_launched (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;

  if (GTK_IS_URI_LAUNCHER (source))
    gtk_uri_launcher_launch_finish (GTK_URI_LAUNCHER (source), result, &error);
  else
    gtk_file_launcher_launch_finish (GTK_FILE_LAUNCHER (source), result, &error);
  /* not the error's text: it has the link or the file's name in it */
  if (error && !g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
    g_warning ("Could not open it (%s %d)", g_quark_to_string (error->domain), error->code);
}

static void
open_file (Page *p, VgMessage *m)
{
  const VgFileInfo *f = vg_store_get_file (vg_app ()->store, m->file.id);

  if (!f)
    f = &m->file;
  if (f->complete && *f->path)
    {
      g_autoptr (GFile) file = g_file_new_for_path (f->path);
      g_autoptr (GtkFileLauncher) launcher = gtk_file_launcher_new (file);

      gtk_file_launcher_launch (launcher, GTK_WINDOW (gtk_widget_get_root (p->page)), NULL, on_launched, NULL);
    }
  else
    {
      vg_media_download (vg_app ()->media, m->file.id, 32);
      vg_ui_toast (p->page, _("Downloading…"));
    }
}

static void
show_photo (Page *p, VgMessage *m)
{
  GtkWidget *picture = gtk_picture_new ();
  GtkWidget *page = vg_ui_page_new (p->chat->title, TRUE, picture, NULL);
  GdkTexture *texture = NULL;
  VgMediaHandle *handle = NULL;

  gtk_widget_add_css_class (page, "vg-photo-page");
  gtk_picture_set_content_fit (GTK_PICTURE (picture), GTK_CONTENT_FIT_CONTAIN);
  texture = vg_media_get (vg_app ()->media, &m->file, 2048, VG_MEDIA_PICTURE, (VgMediaReady) gtk_picture_set_paintable,
                          picture, &handle);
  if (texture)
    gtk_picture_set_paintable (GTK_PICTURE (picture), GDK_PAINTABLE (texture));
  else if (handle)
    /* dropped with the page */
    g_object_set_data_full (G_OBJECT (picture), "vg-handle", handle, (GDestroyNotify) vg_media_cancel);
  vg_ui_push (p->page, page);
}

static void
host_activate (VgBubbleHost *host, VgBubble *bubble, VgArea area, const char *url)
{
  Page *p = (Page *) host;
  VgMessage *m = vg_bubble_get_message (bubble);

  switch (area)
    {
    case VG_AREA_REPLY:
      if (m->reply_chat_id)
        vg_window_open_chat (p->page, m->reply_chat_id, m->reply_to_id, NULL);
      else
        go_to (p, m->reply_to_id);
      break;
    case VG_AREA_MEDIA:
      if (m->kind == VG_CONTENT_PHOTO)
        show_photo (p, m);
      else
        open_file (p, m);
      break;
    case VG_AREA_PLAY:
      vg_voice_toggle (vg_app ()->voice, m);
      break;
    case VG_AREA_FILE:
      open_file (p, m);
      break;
    case VG_AREA_LINK:
      if (url)
        {
          g_autoptr (GtkUriLauncher) launcher = gtk_uri_launcher_new (url);

          gtk_uri_launcher_launch (launcher, GTK_WINDOW (gtk_widget_get_root (p->page)), NULL, on_launched, NULL);
        }
      break;
    default:
      break;
    }
}

/* ---- a message's menu ---- */

typedef struct {
  Page   *p;
  gint64  id;
} MessageAction;

static VgMessage *
action_message (MessageAction *a)
{
  return vg_message_list_lookup (a->p->messages, a->id);
}

static void
set_reply (Page *p, VgMessage *m)
{
  p->reply_to = m ? m->id : 0;
  gtk_widget_set_visible (p->reply_strip, m != NULL);
  if (m)
    {
      g_autofree char *name = vg_store_sender_name (vg_app ()->store, m, TRUE);
      g_autofree char *text = vg_format_preview (vg_app ()->store, m);

      gtk_label_set_text (GTK_LABEL (p->reply_name), name);
      gtk_label_set_text (GTK_LABEL (p->reply_text), text);
      gtk_widget_grab_focus (p->entry);
    }
}

static void
act_reply (gpointer data)
{
  MessageAction *a = data;
  VgMessage *m = action_message (a);

  if (m)
    set_reply (a->p, m);
}

static void
act_copy (gpointer data)
{
  MessageAction *a = data;
  VgMessage *m = action_message (a);

  if (!m)
    return;
  gdk_clipboard_set_text (gtk_widget_get_clipboard (a->p->page), m->text.text ? m->text.text : "");
  vg_ui_toast (a->p->page, _("Copied"));
}

typedef struct {
  GtkWidget *page;
  gint64     chat, id;
  GArray    *edits;
} EditsLoad;

static void
edits_thread (GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  EditsLoad *load = data;

  load->edits = vg_history_edits (vg_app ()->history, load->chat, load->id);
  g_task_return_boolean (task, TRUE);
}

static void
edits_free (gpointer data)
{
  EditsLoad *load = data;

  g_clear_pointer (&load->edits, g_array_unref);
  g_free (load);
}

static void
edits_done (GObject *source, GAsyncResult *result, gpointer data)
{
  EditsLoad *load = g_task_get_task_data (G_TASK (result));
  Page *p = page_of (GTK_WIDGET (source));
  VibeosDialog *dialog;
  GtkWidget *box, *scroll;

  if (!p)
    return;
  dialog = vibeos_dialog_new (_("Edit history"));
  box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  for (guint i = 0; i < load->edits->len; i++)
    {
      VgEdit *edit = &g_array_index (load->edits, VgEdit, i);
      g_autoptr (GDateTime) when = g_date_time_new_from_unix_local (edit->time);
      g_autofree char *date = vibeos_format_date (when, "yMMMdjm");
      GtkWidget *label = gtk_label_new (date), *text = gtk_label_new (edit->text);

      gtk_label_set_xalign (GTK_LABEL (label), 0);
      gtk_widget_add_css_class (label, "vg-edit-time");
      gtk_label_set_xalign (GTK_LABEL (text), 0);
      gtk_label_set_wrap (GTK_LABEL (text), TRUE);
      gtk_label_set_wrap_mode (GTK_LABEL (text), PANGO_WRAP_WORD_CHAR);
      gtk_label_set_selectable (GTK_LABEL (text), TRUE);
      gtk_box_append (GTK_BOX (box), label);
      gtk_box_append (GTK_BOX (box), text);
    }
  if (!load->edits->len)
    gtk_box_append (GTK_BOX (box), gtk_label_new (_("No earlier versions were kept.")));
  scroll = gtk_scrolled_window_new ();
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_propagate_natural_height (GTK_SCROLLED_WINDOW (scroll), TRUE);
  gtk_scrolled_window_set_max_content_height (GTK_SCROLLED_WINDOW (scroll), 420);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroll), box);
  vibeos_dialog_set_content (dialog, scroll);
  vibeos_dialog_add_button (dialog, _("Close"), VIBEOS_RESPONSE_OK);
  vibeos_dialog_present (dialog, p->page);
}

static void
act_edits (gpointer data)
{
  MessageAction *a = data;
  g_autoptr (GTask) task = g_task_new (a->p->page, NULL, edits_done, NULL);
  EditsLoad *load = g_new0 (EditsLoad, 1);

  load->chat = a->p->chat->id;
  load->id = a->id;
  g_task_set_task_data (task, load, edits_free);
  g_task_run_in_thread (task, edits_thread);
}

static void
message_menu (Page *p, VgMessage *m, GtkWidget *anchor)
{
  VibeosMenu *menu = vibeos_menu_new ();
  MessageAction *a = g_new0 (MessageAction, 1);

  a->p = p;
  a->id = m->id;
  g_object_set_data_full (G_OBJECT (p->page), "vg-message-action", a, g_free);
  if (p->chat->can_send && !m->deleted && !m->pending && m->kind != VG_CONTENT_SERVICE)
    vibeos_menu_append (menu, _("Reply"), act_reply, a);
  if (m->text.text && *m->text.text)
    vibeos_menu_append (menu, _("Copy text"), act_copy, a);
  if (m->n_edits > 0 && vg_app ()->history)
    vibeos_menu_append (menu, _("Edit history"), act_edits, a);
  vibeos_menu_present (menu, anchor);
}

static void
on_long_press (GtkGestureLongPress *gesture, double x, double y, Page *p)
{
  GtkWidget *picked = gtk_widget_pick (p->view, x, y, GTK_PICK_DEFAULT);
  GtkWidget *bubble = picked ? gtk_widget_get_ancestor (picked, VG_TYPE_BUBBLE) : NULL;
  VgMessage *m = bubble ? vg_bubble_get_message (VG_BUBBLE (bubble)) : NULL;
  graphene_point_t point;

  if (!m)
    return;
  if (!gtk_widget_compute_point (p->view, bubble, &GRAPHENE_POINT_INIT (x, y), &point) ||
      vg_bubble_pick (VG_BUBBLE (bubble), point.x, point.y, NULL) == VG_AREA_NONE)
    return;
  gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
  message_menu (p, m, bubble);
}

/* ---- the composer ---- */

static char *
entry_text (Page *p)
{
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (p->entry));
  GtkTextIter start, end;

  gtk_text_buffer_get_bounds (buffer, &start, &end);
  return gtk_text_buffer_get_text (buffer, &start, &end, FALSE);
}

static void
send_typing (Page *p)
{
  gint64 now = g_get_monotonic_time ();
  JsonObject *req;

  if (vg_ghost_typing () || now - p->typing_sent < 5 * G_USEC_PER_SEC)
    return;
  p->typing_sent = now;
  req = vg_req ("sendChatAction");
  json_object_set_int_member (req, "chat_id", p->chat->id);
  vg_req_child (req, "action", "chatActionTyping");
  vg_td_send (vg_app ()->td, req, NULL, NULL);
}

static void
on_text_changed (GtkTextBuffer *buffer, Page *p)
{
  g_autofree char *text = entry_text (p);
  gboolean empty = g_strstrip (text)[0] == '\0';

  gtk_widget_set_visible (p->placeholder, gtk_text_buffer_get_char_count (buffer) == 0);
  gtk_widget_set_sensitive (p->send, !empty);
  if (!empty)
    send_typing (p);
}

static void
on_sent (VgEvent *answer, gpointer owner)
{
  if (g_str_equal (answer->type, "error"))
    vg_ui_toast (owner, answer->text && *answer->text ? answer->text : _("The message was not sent"));
}

static void
send_message (Page *p)
{
  g_autofree char *raw = entry_text (p);
  char *text = g_strstrip (raw);
  JsonObject *req, *content, *formatted;

  if (!*text)
    return;
  req = vg_req ("sendMessage");
  json_object_set_int_member (req, "chat_id", p->chat->id);
  if (p->reply_to)
    {
      JsonObject *reply = vg_req_child (req, "reply_to", "inputMessageReplyToMessage");

      json_object_set_int_member (reply, "message_id", p->reply_to);
    }
  content = vg_req_child (req, "input_message_content", "inputMessageText");
  formatted = vg_req_child (content, "text", "formattedText");
  json_object_set_string_member (formatted, "text", text);
  json_object_set_array_member (formatted, "entities", json_array_new ());
  json_object_set_boolean_member (content, "clear_draft", TRUE);
  vg_td_send (vg_app ()->td, req, on_sent, p->page);
  gtk_text_buffer_set_text (gtk_text_view_get_buffer (GTK_TEXT_VIEW (p->entry)), "", -1);
  set_reply (p, NULL);
  if (!p->has_newest)
    load_around (p, 0);
  else
    scroll_to_end (p);
}

static gboolean
on_key (GtkEventControllerKey *controller, guint keyval, guint keycode, GdkModifierType state, Page *p)
{
  if ((keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) && (state & GDK_CONTROL_MASK))
    {
      send_message (p);
      return TRUE;
    }
  return FALSE;
}

static void
on_reply_close (GtkWidget *button, Page *p)
{
  set_reply (p, NULL);
}

static void
on_fab (GtkWidget *button, Page *p)
{
  if (p->has_newest)
    {
      scroll_to_end (p);
      schedule_read (p);
    }
  else
    load_around (p, 0);
}

static void
on_channel_mute (GtkWidget *button, Page *p)
{
  vg_td_send (vg_app ()->td, vg_chat_mute_request (p->chat, !vg_chat_is_muted (p->chat)), NULL, NULL);
}

static GtkWidget *composer_new (Page *p);

/* the composer when the user may write in the chat, else a bar to mute it: made when first needed, and swapped when
 * that changes (made an admin, restricted, gone from a group) */
static void
update_bottom (Page *p)
{
  gboolean send = p->chat->can_send;

  if (send && !p->composer)
    {
      p->composer = composer_new (p);
      gtk_box_append (GTK_BOX (p->page), p->composer);
    }
  if (!send && !p->channel_bar)
    {
      p->channel_bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
      gtk_widget_add_css_class (p->channel_bar, "vg-channel-bar");
      p->channel_button = gtk_button_new_with_label (vg_chat_is_muted (p->chat) ? _("Unmute") : _("Mute"));
      gtk_widget_add_css_class (p->channel_button, "flat");
      gtk_widget_set_hexpand (p->channel_button, TRUE);
      g_signal_connect (p->channel_button, "clicked", G_CALLBACK (on_channel_mute), p);
      gtk_box_append (GTK_BOX (p->channel_bar), p->channel_button);
      gtk_box_append (GTK_BOX (p->page), p->channel_bar);
    }
  if (p->composer)
    gtk_widget_set_visible (p->composer, send);
  if (p->channel_bar)
    gtk_widget_set_visible (p->channel_bar, !send);
}

static GtkWidget *
composer_new (Page *p)
{
  GtkWidget *bar = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 4);
  GtkWidget *field = gtk_overlay_new (), *scroll = gtk_scrolled_window_new ();
  GtkWidget *close, *texts, *icon;
  GtkEventController *keys = gtk_event_controller_key_new ();

  gtk_widget_add_css_class (bar, "vg-composer");
  /* the message replied to, over the field */
  p->reply_strip = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_add_css_class (p->reply_strip, "vg-reply-strip");
  icon = gtk_image_new_from_icon_name ("vg-reply-symbolic");
  gtk_widget_add_css_class (icon, "vg-reply-icon");
  gtk_box_append (GTK_BOX (p->reply_strip), icon);
  texts = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_hexpand (texts, TRUE);
  p->reply_name = gtk_label_new (NULL);
  p->reply_text = gtk_label_new (NULL);
  for (GtkWidget **l = (GtkWidget *[]) { p->reply_name, p->reply_text, NULL }; *l; l++)
    {
      gtk_label_set_xalign (GTK_LABEL (*l), 0);
      gtk_label_set_ellipsize (GTK_LABEL (*l), PANGO_ELLIPSIZE_END);
      gtk_label_set_single_line_mode (GTK_LABEL (*l), TRUE);
      gtk_box_append (GTK_BOX (texts), *l);
    }
  gtk_widget_add_css_class (p->reply_name, "vg-reply-name");
  gtk_box_append (GTK_BOX (p->reply_strip), texts);
  close = vg_ui_icon_button ("vg-close-symbolic", _("Cancel reply"));
  g_signal_connect (close, "clicked", G_CALLBACK (on_reply_close), p);
  gtk_box_append (GTK_BOX (p->reply_strip), close);
  gtk_widget_set_visible (p->reply_strip, FALSE);
  gtk_box_append (GTK_BOX (bar), p->reply_strip);

  /* the field and Send beside it: above the keyboard, where a thumb is */
  p->entry = gtk_text_view_new ();
  gtk_text_view_set_wrap_mode (GTK_TEXT_VIEW (p->entry), GTK_WRAP_WORD_CHAR);
  gtk_text_view_set_accepts_tab (GTK_TEXT_VIEW (p->entry), FALSE);
  gtk_widget_add_css_class (p->entry, "vg-entry");
  gtk_accessible_update_property (GTK_ACCESSIBLE (p->entry), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Message"), -1);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroll), p->entry);
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_propagate_natural_height (GTK_SCROLLED_WINDOW (scroll), TRUE);
  gtk_scrolled_window_set_max_content_height (GTK_SCROLLED_WINDOW (scroll), 140);
  gtk_overlay_set_child (GTK_OVERLAY (field), scroll);
  p->placeholder = gtk_label_new (_("Message"));
  gtk_widget_add_css_class (p->placeholder, "vg-placeholder");
  gtk_widget_set_halign (p->placeholder, GTK_ALIGN_START);
  gtk_widget_set_valign (p->placeholder, GTK_ALIGN_CENTER);
  gtk_widget_set_can_target (p->placeholder, FALSE);
  gtk_overlay_add_overlay (GTK_OVERLAY (field), p->placeholder);
  gtk_widget_add_css_class (field, "vg-field");
  gtk_widget_set_hexpand (field, TRUE);
  gtk_box_append (GTK_BOX (row), field);
  p->send = vg_ui_icon_button ("vg-send-symbolic", _("Send"));
  gtk_widget_add_css_class (p->send, "vg-send");
  gtk_widget_set_valign (p->send, GTK_ALIGN_END);
  gtk_widget_set_sensitive (p->send, FALSE);
  g_signal_connect_swapped (p->send, "clicked", G_CALLBACK (send_message), p);
  gtk_box_append (GTK_BOX (row), p->send);
  gtk_widget_add_css_class (row, "vg-composer-row");
  gtk_box_append (GTK_BOX (bar), row);
  g_signal_connect (gtk_text_view_get_buffer (GTK_TEXT_VIEW (p->entry)), "changed", G_CALLBACK (on_text_changed), p);
  g_signal_connect (keys, "key-pressed", G_CALLBACK (on_key), p);
  gtk_widget_add_controller (p->entry, keys);
  return bar;
}

/* ---- the header and its menu ---- */

static void
menu_mute (gpointer data)
{
  on_channel_mute (NULL, data);
}

static void
menu_read (gpointer data)
{
  Page *p = data;
  JsonObject *req;
  gint64 id;

  if (!p->chat->last_message)
    return;
  id = p->chat->last_message->id;
  /* asked for: so even in ghost mode */
  req = vg_req ("viewMessages");
  json_object_set_int_member (req, "chat_id", p->chat->id);
  vg_req_ids (req, "message_ids", &id, 1);
  json_object_set_boolean_member (req, "force_read", TRUE);
  vg_td_send (vg_app ()->td, req, NULL, NULL);
}

static void
lock_chosen (gboolean ok, gpointer data)
{
  if (ok)
    vg_lock_set_locked (vg_app ()->lock, *(gint64 *) data, TRUE);
}

static void
menu_lock (gpointer data)
{
  Page *p = data;
  VgLock *lock = vg_app ()->lock;
  gboolean locked = vg_lock_is_locked (lock, p->chat->id) && vg_lock_has_pin (lock);

  if (locked)
    vg_lock_set_locked (lock, p->chat->id, FALSE);
  else if (vg_lock_has_pin (lock))
    vg_lock_set_locked (lock, p->chat->id, TRUE);
  else
    vg_ui_push (p->page, vg_lock_page_new (FALSE, _("Choose a PIN"), lock_chosen,
                                           g_memdup2 (&p->chat->id, sizeof (gint64)), g_free));
}

static void
on_more (GtkWidget *button, Page *p)
{
  VibeosMenu *menu = vibeos_menu_new ();
  VgLock *lock = vg_app ()->lock;

  vibeos_menu_append (menu, vg_chat_is_muted (p->chat) ? _("Unmute") : _("Mute"), menu_mute, p);
  if (p->chat->unread_count > 0 && vg_ghost_read ())
    vibeos_menu_append (menu, _("Mark as read"), menu_read, p);
  vibeos_menu_append (menu, vg_lock_is_locked (lock, p->chat->id) && vg_lock_has_pin (lock) ? _("Unlock chat")
                                                                                          : _("Lock chat"),
                      menu_lock, p);
  vg_window_menu_common (p->page, menu);
  vibeos_menu_present (menu, button);
}

static void
on_back (GtkWidget *button, Page *p)
{
  vg_ui_pop (p->page);
}

static void
on_split (GObject *list_detail, GParamSpec *pspec, GtkWidget *page)
{
  Page *p = page_of (page);
  gboolean split = FALSE;

  if (!p)
    return;
  g_object_get (list_detail, "split", &split, NULL);
  gtk_widget_set_visible (p->back, !split);
}

static void
on_map (GtkWidget *widget, Page *p)
{
  GtkWidget *ld = gtk_widget_get_ancestor (widget, VIBEOS_TYPE_LIST_DETAIL);

  if (ld && !g_object_get_data (G_OBJECT (widget), "vg-split-watched"))
    {
      g_signal_connect_object (ld, "notify::split", G_CALLBACK (on_split), widget, 0);
      g_object_set_data (G_OBJECT (widget), "vg-split-watched", GINT_TO_POINTER (1));
    }
  if (ld)
    on_split (G_OBJECT (ld), NULL, widget);
  schedule_read (p);
}

static GtkWidget *
header_new (Page *p)
{
  GtkWidget *bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *texts = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *end = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);

  gtk_widget_add_css_class (bar, "vg-chat-header");
  gtk_widget_set_size_request (bar, -1, 64);
  p->back = vg_ui_icon_button ("vibeos-back-symbolic", _("Back"));
  gtk_accessible_update_property (GTK_ACCESSIBLE (p->back), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, _("Navigate up"),
                                  -1);
  gtk_widget_set_valign (p->back, GTK_ALIGN_CENTER);
  gtk_widget_set_margin_start (p->back, 4);
  g_signal_connect (p->back, "clicked", G_CALLBACK (on_back), p);
  gtk_box_append (GTK_BOX (bar), p->back);
  p->avatar = vg_avatar_new (40);
  gtk_widget_set_valign (p->avatar, GTK_ALIGN_CENTER);
  gtk_widget_set_margin_start (p->avatar, 8);
  gtk_widget_set_margin_end (p->avatar, 12);
  gtk_box_append (GTK_BOX (bar), p->avatar);
  p->title = gtk_label_new (NULL);
  p->status = gtk_label_new (NULL);
  for (GtkWidget **l = (GtkWidget *[]) { p->title, p->status, NULL }; *l; l++)
    {
      gtk_label_set_xalign (GTK_LABEL (*l), 0);
      gtk_label_set_ellipsize (GTK_LABEL (*l), PANGO_ELLIPSIZE_END);
      gtk_label_set_single_line_mode (GTK_LABEL (*l), TRUE);
      gtk_box_append (GTK_BOX (texts), *l);
    }
  gtk_widget_add_css_class (p->title, "vg-chat-title");
  gtk_widget_add_css_class (p->status, "vg-chat-status");
  gtk_widget_set_valign (texts, GTK_ALIGN_CENTER);
  gtk_widget_set_hexpand (texts, TRUE);
  gtk_box_append (GTK_BOX (bar), texts);
  gtk_widget_add_css_class (end, "vibeos-header-end");
  p->more = vg_ui_icon_button ("vibeos-more-symbolic", _("More options"));
  gtk_widget_add_css_class (p->more, "vibeos-top-bar-end");
  gtk_widget_set_valign (p->more, GTK_ALIGN_CENTER);
  g_signal_connect (p->more, "clicked", G_CALLBACK (on_more), p);
  gtk_box_append (GTK_BOX (end), p->more);
  gtk_box_append (GTK_BOX (bar), end);
  vg_ui_window_header (bar);
  return bar;
}

/* ---- the page ---- */

static void
page_free (gpointer data)
{
  Page *p = data;
  JsonObject *req;

  g_clear_handle_id (&p->read_id, g_source_remove);
  g_clear_handle_id (&p->fab_id, g_source_remove);
  g_clear_handle_id (&p->status_id, g_source_remove);
  g_clear_handle_id (&p->highlight_id, g_source_remove);
  if (p->voice_id)
    vg_voice_disconnect (vg_app ()->voice, p->voice_id);
  g_signal_handlers_disconnect_by_data (vg_app ()->store, p);
  g_signal_handlers_disconnect_by_data (p->chat, p);
  req = vg_req ("closeChat");
  json_object_set_int_member (req, "chat_id", p->chat->id);
  vg_td_send (vg_app ()->td, req, NULL, NULL);
  g_hash_table_unref (p->replies);
  g_hash_table_unref (p->asked);
  if (p->queue_tick)
    gtk_widget_remove_tick_callback (p->view, p->queue_tick);   /* 0 when it went with the list view */
  g_ptr_array_unref (p->queue);
  g_clear_object (&p->messages);
  g_clear_object (&p->chat);
  g_free (p);
}

GtkWidget *
vg_chat_page_new (gint64 chat_id, gint64 message)
{
  VgChat *chat = vg_store_get_chat (vg_app ()->store, chat_id);
  Page *p;
  GtkWidget *overlay, *fab_box, *spinner;
  GtkGesture *long_press;
  GtkAdjustment *adj;
  JsonObject *req;

  if (!chat)
    return NULL;
  p = g_new0 (Page, 1);
  p->chat = g_object_ref (chat);
  p->target = message;
  p->host.chat = chat;
  p->host.show_senders = chat->kind == VG_CHAT_GROUP || chat->kind == VG_CHAT_SUPERGROUP;
  p->host.reply = host_reply;
  p->host.activate = host_activate;
  p->host.voice = host_voice;
  p->replies = g_hash_table_new_full (key_hash, key_equal, g_free, g_object_unref);
  p->asked = g_hash_table_new_full (key_hash, key_equal, g_free, NULL);
  p->queue = g_ptr_array_new_with_free_func (g_object_unref);
  p->messages = vg_message_list_new (chat_id);

  p->page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (p->page, "vg-page");
  gtk_widget_add_css_class (p->page, "vg-chat-page");
  g_object_set_data_full (G_OBJECT (p->page), "vg-chat-page", p, page_free);
  p->header = header_new (p);
  gtk_box_append (GTK_BOX (p->page), p->header);

  p->view = vg_message_view_new (p->messages, &p->host);
  long_press = gtk_gesture_long_press_new ();
  g_signal_connect (long_press, "pressed", G_CALLBACK (on_long_press), p);
  gtk_widget_add_controller (p->view, GTK_EVENT_CONTROLLER (long_press));
  p->scroll = spongy_scroll_view_new ();
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (p->scroll), p->view);
  gtk_widget_set_vexpand (p->scroll, TRUE);
  adj = vadjustment (p);
  g_signal_connect (adj, "value-changed", G_CALLBACK (on_value_changed), p);
  g_signal_connect (adj, "notify::upper", G_CALLBACK (on_upper_changed), p);

  overlay = gtk_overlay_new ();
  gtk_overlay_set_child (GTK_OVERLAY (overlay), p->scroll);
  /* to the newest, with the unread count over it */
  fab_box = gtk_overlay_new ();
  p->fab = vg_ui_icon_button ("vg-arrow-down-symbolic", _("Go to the newest message"));
  gtk_widget_add_css_class (p->fab, "vg-jump");
  vibeos_pressable_set_fill_role (VIBEOS_PRESSABLE (p->fab), VIBEOS_SURFACE_CONTAINER_HIGH, TRUE);
  g_signal_connect (p->fab, "clicked", G_CALLBACK (on_fab), p);
  gtk_overlay_set_child (GTK_OVERLAY (fab_box), p->fab);
  p->fab_badge = gtk_label_new (NULL);
  gtk_widget_add_css_class (p->fab_badge, "vg-jump-badge");
  gtk_widget_set_halign (p->fab_badge, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (p->fab_badge, GTK_ALIGN_START);
  gtk_widget_set_can_target (p->fab_badge, FALSE);
  gtk_overlay_add_overlay (GTK_OVERLAY (fab_box), p->fab_badge);
  gtk_widget_set_halign (fab_box, GTK_ALIGN_END);
  gtk_widget_set_valign (fab_box, GTK_ALIGN_END);
  gtk_widget_add_css_class (fab_box, "vg-jump-box");
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), fab_box);
  gtk_widget_set_visible (p->fab, FALSE);
  spinner = gtk_spinner_new ();
  gtk_spinner_set_spinning (GTK_SPINNER (spinner), TRUE);
  gtk_widget_set_size_request (spinner, 32, 32);
  gtk_widget_set_halign (spinner, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (spinner, GTK_ALIGN_CENTER);
  p->loading = spinner;
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), spinner);
  gtk_widget_set_vexpand (overlay, TRUE);
  gtk_box_append (GTK_BOX (p->page), overlay);

  update_bottom (p);
  update_header (p);
  g_signal_connect (chat, "changed", G_CALLBACK (on_chat_changed), p);
  g_signal_connect (vg_app ()->store, "user-changed", G_CALLBACK (on_user_changed), p);
  g_signal_connect (vg_app ()->store, "new-message", G_CALLBACK (on_new_message), p);
  g_signal_connect (vg_app ()->store, "message-sent", G_CALLBACK (on_message_sent), p);
  g_signal_connect (vg_app ()->store, "message-content", G_CALLBACK (on_message_content), p);
  g_signal_connect (vg_app ()->store, "message-edited", G_CALLBACK (on_message_edited), p);
  g_signal_connect (vg_app ()->store, "messages-deleted", G_CALLBACK (on_messages_deleted), p);
  p->voice_id = vg_voice_connect (vg_app ()->voice, on_voice, p);
  p->status_id = g_timeout_add_seconds (30, status_tick, p);
  g_signal_connect (p->page, "map", G_CALLBACK (on_map), p);

  req = vg_req ("openChat");
  json_object_set_int_member (req, "chat_id", chat_id);
  vg_td_send (vg_app ()->td, req, NULL, NULL);
  first_load (p);
  return p->page;
}

gint64
vg_chat_page_get_chat (GtkWidget *page)
{
  Page *p = page_of (page);

  return p ? p->chat->id : 0;
}

GtkWidget *
vg_chat_page_get_scroller (GtkWidget *page)
{
  return page_of (page)->scroll;
}

/* VIBEGRAM_START's: reply (the newest message replied to), menu, msgmenu:N (the Nth newest message's), edits:N, top
 * (the oldest loaded), goto:ID (a message, as a tap on a reply to it goes), text:TEXT (typed, not sent), send:TEXT */
void
vg_chat_page_start (GtkWidget *page, const char *what)
{
  Page *p = page_of (page);
  g_auto (GStrv) parts = g_strsplit (what, ":", 2);
  const char *arg = parts[1] ? parts[1] : "";
  guint n = vg_message_list_length (p->messages);

  if (g_str_equal (parts[0], "reply") && n && p->composer)
    set_reply (p, vg_message_list_get (p->messages, n - 1));
  else if (g_str_equal (parts[0], "menu"))
    on_more (p->more, p);
  else if (g_str_equal (parts[0], "msgmenu") && (guint) atoi (arg) < n)
    message_menu (p, vg_message_list_get (p->messages, n - 1 - atoi (arg)), p->view);
  else if (g_str_equal (parts[0], "edits") && (guint) atoi (arg) < n)
    {
      MessageAction *a = g_new0 (MessageAction, 1);

      a->p = p;
      a->id = vg_message_list_get (p->messages, n - 1 - atoi (arg))->id;
      g_object_set_data_full (G_OBJECT (p->page), "vg-message-action", a, g_free);
      act_edits (a);
    }
  else if (g_str_equal (parts[0], "top") && n)
    {
      p->stick = FALSE;
      scroll_to_index (p, 0, TRUE);
    }
  else if (g_str_equal (parts[0], "goto"))
    go_to (p, g_ascii_strtoll (arg, NULL, 10));
  else if ((g_str_equal (parts[0], "text") || g_str_equal (parts[0], "send")) && p->composer)
    {
      gtk_text_buffer_set_text (gtk_text_view_get_buffer (GTK_TEXT_VIEW (p->entry)), arg, -1);
      if (g_str_equal (parts[0], "send"))
        send_message (p);
    }
}
