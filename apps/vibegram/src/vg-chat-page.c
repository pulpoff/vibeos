/* vg-chat-page: a chat (vg-pages.h).
 *
 * Its messages are an VgMessageView of VgBubble over an VgMessageList, each day's under its pill: only the bubbles on
 * screen and near it are bound, however long the chat. A page of history is asked for at the start (around
 * the first unread message, or the newest), older pages as the top comes near, newer ones as the bottom does when the
 * chat was opened in the middle. Messages the local history kept after their deletion are put back in their places.
 *
 * Reading: the messages seen are marked read as they come into view (viewMessages); typing is told
 * (sendChatAction), as Telegram tells it. The arrow at the bottom right
 * goes to the newest message, with the number of unread ones on it. */
#include "vg-pages.h"

#include "vg-about.h"
#include "vg-attach.h"
#include "vg-emoji-panel.h"
#include "vg-avatar.h"
#include "vg-files.h"
#include "vg-forward.h"
#include "vg-bubble.h"
#include "vg-format.h"
#include "vg-frames.h"
#include "vg-message-list.h"
#include "vg-message-view.h"
#include "vg-ui.h"
#include "vg-viewer.h"
#include "vg-voice.h"
#include "vg-tg-action-bar.h"
#include "vg-tg-item-options.h"
#include "vg-media.h"
#include "vg-record-ui.h"
#include "vg-sponsored.h"
#include "vg-recorder.h"
#include "vg-tg-icon.h"
#include "vg-tg-lottie.h"
#include "vg-tg-swap.h"
#include "vg-tg-wallpaper.h"
#include "vg-tg-theme.h"
#include "call/vg-call-ui.h"

#include <glib/gi18n.h>
#include <spongy-gtk.h>
#include <vibeos.h>

#define PAGE_SIZE 50
/* the input island's room under the list (SPEC §4.4): 9 dp over the bottom, 44 tall, the newest bubble 16 over it */
#define LIST_TOP  (VG_TG_ACTION_BAR_HEIGHT + 4)   /* the list's top under the header's pills */
#define LIST_FOOT 12                             /* its last cell's foot over the island: the bubble 16 dp over it */
/* A page of older or newer messages goes into the list this many a frame: a whole one, as the message view binds
 * bubbles only for the rows near the screen, a few a frame */
#define ROWS_A_FRAME PAGE_SIZE

typedef struct {
  VgBubbleHost   host;        /* first: the bubbles' host is the page */
  GtkWidget     *page, *header, *back, *avatar, *title, *more, *who, *call;
  GtkWidget     *wallpaper, *bottom;     /* under the list; over it at the bottom: the composer or a bar */
  GtkWidget     *view, *scroll, *fab, *fab_badge, *loading;
  GtkWidget     *composer, *entry, *placeholder, *send, *attach, *send_slot, *reply_strip, *reply_name, *reply_text, *channel_bar;
  GtkWidget     *channel_button;
  VgChat        *chat;
  VgMessageList *messages;
  GHashTable    *replies;     /* MessageKey -> VgMessage, asked for */
  GHashTable    *asked;       /* MessageKey: replies asked for */
  gint64         target;      /* the message to show first, 0: the first unread or the end */
  gint64         reply_to;
  gboolean       loading_older, loading_newer, at_start, has_newest, positioned, stick;
  guint          read_id, status_id, highlight_id, fab_id, insets_id;
  GtkWidget     *fab_box;
  int            bottom_h;      /* the island's height, with its margin; the list's foot follows it */
  /* recording (vg-record-ui.h): the mic, the strip that takes the field's place, the circle over the chat */
  GtkWidget     *record_button, *record_overlay, *record_strip, *record_dot, *record_time, *record_slide;
  GtkWidget     *record_cancel, *field_box;
  GtkWidget     *emoji_button, *emoji_icon, *emoji_panel;
  VgTgLottie    *to_keyboard, *to_smile;   /* the emoji button's: smile_to_keyboard, keyboard_to_smile */
  VgRecorder    *recorder, *finishing;   /* recording; stopped, its file being completed to send */
  guint          record_tick;
  gboolean       record_locked, round_checked, round_ok;
  gint64         record_action_sent;
  gint64         typing_sent;
  /* a channel's sponsored message (D2): asked for once the newest is loaded, under it once its picture is here */
  GtkWidget     *sponsored;
  JsonNode      *sponsored_waiting;     /* the sponsoredMessage, while its picture downloads */
  VgMediaHandle *sponsored_media;
  gboolean       sponsored_asked, sponsored_viewed;
  guint          sponsored_clicks, sponsored_reports;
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
static void ask_sponsored (Page *p);
static void check_sponsored (Page *p);
static void reset_sponsored (Page *p);
static void schedule_read (Page *p);
static void update_fab (Page *p);

/* ---- the header ---- */

static void
update_header (Page *p)
{
  g_autofree char *status = vg_format_chat_status (vg_app ()->store, p->chat);

  const VgUserData *user = p->chat->kind == VG_CHAT_PRIVATE ? vg_store_get_user (vg_app ()->store, p->chat->type_id)
                                                               : NULL;
  /* chat_status when typing or online (ChatAvatarContainer's subtitle), else actionBarDefaultSubtitle */
  gboolean accent = p->chat->action || (user && !user->bot && user->status == VG_STATUS_ONLINE);

  vg_tg_avatar_title_set (p->title, p->chat->title, status, accent);
  vg_avatar_set_chat (VG_AVATAR (p->avatar), p->chat);
  /* the calls' own check (src/call): asked again as the user's details come; dimmed where calls cannot be made
   * (gstreamer1.0-plugins-bad not installed), a tap saying why */
  if (p->call)
    {
      gtk_widget_set_visible (p->call, vg_call_ui_can_call (p->chat));
      gtk_widget_set_opacity (p->call, vg_call_ui_available () ? 1.0 : 0.4);
    }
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
  check_sponsored (p);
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
  if (!root || !gtk_window_is_active (GTK_WINDOW (root)) || !gtk_widget_get_mapped (p->view))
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
  if (!p->read_id)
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
    {
      p->has_newest = TRUE;
      ask_sponsored (p);
    }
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
  reset_sponsored (p);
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
  if (message->failed)
    {
      g_autofree char *line = message->send_error ? g_strdup_printf (_("Not sent: %s"), message->send_error) : NULL;

      vg_ui_toast (p->page, line ? line : _("The message was not sent"));
    }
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

      /* one not sent (an upload cancelled, a failed one sent again): never anyone's to keep */
      if (m && (m->pending || m->failed))
        vg_message_list_remove (p->messages, &m->id, 1);
      else if (m && !m->deleted)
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
  g_autofree char *error = vg_voice_take_error (vg_app ()->voice, p->chat->id);

  if (error)
    vg_ui_toast (p->page, error);
  if (chat != p->chat->id)
    return;
  m = vg_message_list_lookup (p->messages, message);
  if (m)
    g_signal_emit_by_name (m, "changed");
}

/* a voice message played to its end: the next one after it not heard yet, as Telegram goes on */
static gboolean
on_voice_ended (gint64 chat, gint64 message, gpointer data)
{
  Page *p = data;
  guint n = vg_message_list_length (p->messages);
  gboolean after = FALSE;

  if (chat != p->chat->id)
    return FALSE;
  for (guint i = 0; i < n; i++)
    {
      VgMessage *m = vg_message_list_get (p->messages, i);

      if (m->id == message)
        after = TRUE;
      else if (after && m->kind == VG_CONTENT_VOICE && !m->listened && !m->outgoing && !m->deleted)
        {
          vg_voice_toggle (vg_app ()->voice, m);
          return TRUE;
        }
    }
  return FALSE;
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
  vg_files_activate (p->page, m);
}

/* the chat's photos and videos loaded now, full screen, at `m` */
static void
show_media (Page *p, VgMessage *m)
{
  g_autoptr (GPtrArray) shown = g_ptr_array_new_with_free_func (g_object_unref);
  guint n = vg_message_list_length (p->messages), at = 0;

  for (guint i = 0; i < n; i++)
    {
      VgMessage *item = vg_message_list_get (p->messages, i);

      if (item == m)
        at = shown->len;
      if (item == m || vg_viewer_can_show (item))
        g_ptr_array_add (shown, g_object_ref (item));
    }
  if (!shown->len)
    g_ptr_array_add (shown, g_object_ref (m));
  vg_viewer_open (p->page, p->chat->title, shown, at);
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
      if (vg_viewer_can_show (m))
        show_media (p, m);
      else
        open_file (p, m);
      break;
    case VG_AREA_PLAY:
      vg_voice_toggle (vg_app ()->voice, m);
      break;
    case VG_AREA_SEEK:
      vg_voice_seek (vg_app ()->voice, m, vg_bubble_get_seek (bubble));
      break;
    case VG_AREA_FILE:
      open_file (p, m);
      break;
    case VG_AREA_CANCEL:
      vg_attach_cancel (m->chat_id, m->id);
      break;
    case VG_AREA_RETRY:
      vg_attach_retry (p->page, m->chat_id, m->id);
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

/* ---- a message's file: open, download, pause, cancel, save; and the forward ---- */

static void
act_open (gpointer data)
{
  MessageAction *a = data;
  VgMessage *m = action_message (a);

  if (m)
    vg_files_open (a->p->page, m);
}

static void
act_download (gpointer data)
{
  MessageAction *a = data;
  VgMessage *m = action_message (a);

  if (m)
    vg_files_download (a->p->page, m);
}

static void
act_pause (gpointer data)
{
  MessageAction *a = data;
  VgMessage *m = action_message (a);

  if (m)
    vg_files_pause (m);
}

static void
act_cancel_download (gpointer data)
{
  MessageAction *a = data;
  VgMessage *m = action_message (a);

  if (m)
    vg_files_cancel (m);
}

static void
act_save (gpointer data)
{
  MessageAction *a = data;
  VgMessage *m = action_message (a);

  if (m)
    vg_files_save_to_downloads (a->p->page, m);
}

static void
act_save_as (gpointer data)
{
  MessageAction *a = data;
  VgMessage *m = action_message (a);

  if (m)
    vg_files_save_as (a->p->page, m);
}

static void
act_forward (gpointer data)
{
  MessageAction *a = data;
  VgMessage *m = action_message (a);

  if (m)
    vg_forward_open (a->p->page, m->chat_id, m->id);
}

/* a message received or sent whose file can be saved: a document, an audio file, a photo, a video */
static gboolean
has_file (VgMessage *m)
{
  return !m->pending && !m->failed && vg_files_of (m)->id &&
         (m->kind == VG_CONTENT_DOCUMENT || m->kind == VG_CONTENT_AUDIO || m->kind == VG_CONTENT_PHOTO ||
          m->kind == VG_CONTENT_VIDEO || m->kind == VG_CONTENT_ANIMATION || m->kind == VG_CONTENT_VOICE);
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
  if (has_file (m))
    {
      VgFileState state = vg_files_state (m, NULL);
      gboolean openable = m->kind == VG_CONTENT_DOCUMENT || m->kind == VG_CONTENT_AUDIO;

      if (openable && state == VG_FILE_DONE)
        vibeos_menu_append (menu, _("Open"), act_open, a);
      else if (state == VG_FILE_DOWNLOADING)
        vibeos_menu_append (menu, _("Pause download"), act_pause, a);
      else if (state == VG_FILE_PAUSED)
        vibeos_menu_append (menu, _("Resume download"), act_download, a);
      else if (openable && state == VG_FILE_REMOTE)
        vibeos_menu_append (menu, _("Download"), act_download, a);
      if (state == VG_FILE_DOWNLOADING || state == VG_FILE_PAUSED)
        vibeos_menu_append (menu, _("Cancel download"), act_cancel_download, a);
      vibeos_menu_append (menu, _("Save to Downloads"), act_save, a);
      vibeos_menu_append (menu, _("Save as…"), act_save_as, a);
    }
  if (!m->deleted && !m->pending && !m->failed && m->kind != VG_CONTENT_SERVICE && m->id > 0)
    vibeos_menu_append (menu, _("Forward"), act_forward, a);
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

  if (now - p->typing_sent < 5 * G_USEC_PER_SEC)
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
  vg_tg_swap_set (VG_TG_SWAP (p->send_slot), !empty, TRUE);
  /* attachLayout goes as Send comes (beside the mic it has its own place) */
  if (p->record_button)
    gtk_widget_set_visible (p->attach, empty);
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
  /* Telegram turns the wallpaper's colours one place on as a message goes */
  vg_tg_wallpaper_step (VG_TG_WALLPAPER (p->wallpaper));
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

/* sent from the paperclip: as a message is (send_message) */
static void
on_attach_sent (GtkWidget *page)
{
  Page *p = page_of (page);

  if (!p)
    return;
  set_reply (p, NULL);
  vg_tg_wallpaper_step (VG_TG_WALLPAPER (p->wallpaper));
  if (!p->has_newest)
    load_around (p, 0);
  else
    scroll_to_end (p);
}

static void
on_attach (GtkWidget *button, Page *p)
{
  vg_attach_menu (button, p->page, p->chat->id, p->reply_to, on_attach_sent);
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
      gtk_box_append (GTK_BOX (p->bottom), p->composer);
    }
  if (!send && !p->channel_bar)
    {
      p->channel_bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
      gtk_widget_add_css_class (p->channel_bar, "vg-channel-bar");
      gtk_widget_add_css_class (p->channel_bar, "tg-glass");
      gtk_widget_add_css_class (p->channel_bar, "vibeos-card");
      p->channel_button = gtk_button_new_with_label (vg_chat_is_muted (p->chat) ? _("Unmute") : _("Mute"));
      gtk_widget_add_css_class (p->channel_button, "flat");
      gtk_widget_set_hexpand (p->channel_button, TRUE);
      g_signal_connect (p->channel_button, "clicked", G_CALLBACK (on_channel_mute), p);
      gtk_box_append (GTK_BOX (p->channel_bar), p->channel_button);
      gtk_box_append (GTK_BOX (p->bottom), p->channel_bar);
    }
  if (p->composer)
    gtk_widget_set_visible (p->composer, send);
  if (p->channel_bar)
    gtk_widget_set_visible (p->channel_bar, !send);
}

/* ---- sponsored messages: a channel's, as the API's terms require (D2; SPEC §4.3, A2 §15, A3 §14) ---- */

static void
drop_sponsored (Page *p)
{
  if (!p->sponsored)
    return;
  vg_message_view_set_footer (VG_MESSAGE_VIEW (p->view), NULL);
  p->sponsored = NULL;
}

/* the list emptied for a jump: the ad goes, and is asked for again when the newest is loaded again */
static void
reset_sponsored (Page *p)
{
  if (p->sponsored_asked)
    g_message ("[sponsored] %" G_GINT64_FORMAT ": the list reloaded", p->chat->id);
  drop_sponsored (p);
  vg_media_cancel (&p->sponsored_media);
  g_clear_pointer (&p->sponsored_waiting, json_node_unref);
  p->sponsored_asked = p->sponsored_viewed = FALSE;
}

/* seen: once its top is 41 dp over the island (ChatActivity's markSponsoredAsRead), TDLib told (viewMessages) */
static void
check_sponsored (Page *p)
{
  double top, line;
  JsonObject *req;
  JsonArray *ids;

  if (!p->sponsored || p->sponsored_viewed)
    return;
  top = vg_message_view_get_footer_top (VG_MESSAGE_VIEW (p->view));
  line = gtk_widget_get_height (p->view) - p->bottom_h - (9 + 32);
  if (top == G_MAXDOUBLE || top > line)
    return;
  p->sponsored_viewed = TRUE;
  req = vg_req ("viewMessages");
  json_object_set_int_member (req, "chat_id", p->chat->id);
  ids = json_array_new ();
  json_array_add_int_element (ids, vg_sponsored_get_id (VG_SPONSORED (p->sponsored)));
  json_object_set_array_member (req, "message_ids", ids);
  vg_req_child (req, "source", "messageSourceChatHistory");
  json_object_set_boolean_member (req, "force_read", FALSE);
  vg_td_send (vg_app ()->td, req, NULL, NULL);
}

static gboolean
check_sponsored_later (gpointer data)
{
  Page *p = page_of (data);

  if (p)
    check_sponsored (p);
  return G_SOURCE_REMOVE;
}

/* ---- its link: a chat of Telegram's opened here, anything else in the browser ---- */

static void
on_link_launched (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;

  if (!gtk_uri_launcher_launch_finish (GTK_URI_LAUNCHER (source), result, &error))
    g_message ("Sponsored message: its link could not be opened (%s)", error->message);
}

static void
open_in_browser (Page *p, const char *url)
{
  g_autoptr (GtkUriLauncher) launcher = gtk_uri_launcher_new (url);

  gtk_uri_launcher_launch (launcher, GTK_WINDOW (gtk_widget_get_root (p->page)), NULL, on_link_launched, NULL);
}

static void
on_link_chat (VgEvent *answer, gpointer owner)
{
  JsonObject *root = answer->json ? json_node_get_object (answer->json) : NULL;
  Page *p = page_of (owner);

  if (!p)
    return;
  if (g_str_equal (answer->type, "chat") && root)
    vg_window_open_chat (p->page, vg_json_int (root, "id"), 0, NULL);
  else if (g_str_equal (answer->type, "messageLinkInfo") && root && vg_json_int (root, "chat_id"))
    {
      JsonObject *message = vg_json_object (root, "message");

      vg_window_open_chat (p->page, vg_json_int (root, "chat_id"), message ? vg_json_int (message, "id") : 0, NULL);
    }
  else
    vg_ui_toast (p->page, _("The link could not be opened."));
}

static void
on_link_type (VgEvent *answer, gpointer owner)
{
  JsonObject *root = answer->json ? json_node_get_object (answer->json) : NULL;
  const char *url = g_object_get_data (owner, "vg-link-open");
  Page *p = page_of (owner);
  JsonObject *req;

  if (!p || !url)
    return;
  if (g_str_equal (answer->type, "internalLinkTypePublicChat") ||
      g_str_equal (answer->type, "internalLinkTypeBotStart"))
    {
      req = vg_req ("searchPublicChat");
      json_object_set_string_member (req, "username",
                                     vg_json_string (root, g_str_equal (answer->type, "internalLinkTypeBotStart")
                                                           ? "bot_username" : "chat_username"));
      vg_td_send (vg_app ()->td, req, on_link_chat, p->page);
    }
  else if (g_str_equal (answer->type, "internalLinkTypeMessage"))
    {
      req = vg_req ("getMessageLinkInfo");
      json_object_set_string_member (req, "url", vg_json_string (root, "url"));
      vg_td_send (vg_app ()->td, req, on_link_chat, p->page);
    }
  else if (g_str_has_prefix (url, "http://") || g_str_has_prefix (url, "https://"))
    open_in_browser (p, url);
}

static void
open_link (Page *p, const char *url)
{
  JsonObject *req;

  if (!url || !*url)
    return;
  /* the link being opened: TDLib says what kind it is first */
  g_object_set_data_full (G_OBJECT (p->page), "vg-link-open", g_strdup (url), g_free);
  req = vg_req ("getInternalLinkType");
  json_object_set_string_member (req, "link", url);
  vg_td_send (vg_app ()->td, req, on_link_type, p->page);
}

static void
on_sponsored_open (VgSponsored *ad, gboolean media, Page *p)
{
  JsonObject *req = vg_req ("clickChatSponsoredMessage");

  json_object_set_int_member (req, "chat_id", p->chat->id);
  json_object_set_int_member (req, "message_id", vg_sponsored_get_id (ad));
  json_object_set_boolean_member (req, "is_media_click", media);
  json_object_set_boolean_member (req, "from_fullscreen", FALSE);
  vg_td_send (vg_app ()->td, req, NULL, NULL);
  p->sponsored_clicks++;
  open_link (p, vg_sponsored_get_url (ad));
}

/* ---- its sheets: what sponsored messages are, About These Ads, the sponsor's info ---- */

static GtkWidget *
info_text (const char *text, const char *css)
{
  GtkWidget *label = gtk_label_new (text);

  gtk_label_set_wrap (GTK_LABEL (label), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (label), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_label_set_max_width_chars (GTK_LABEL (label), 40);
  if (css)
    gtk_widget_add_css_class (label, css);
  return label;
}

static void
on_info_link (GtkButton *button, Page *p)
{
  open_in_browser (p, g_object_get_data (G_OBJECT (button), "vg-url"));
}

static GtkWidget *
info_link (Page *p, const char *label, const char *url)
{
  GtkWidget *button = gtk_button_new_with_label (label);

  gtk_widget_add_css_class (button, "flat");
  gtk_widget_add_css_class (button, "vg-info-link");
  gtk_widget_set_halign (button, GTK_ALIGN_START);
  g_object_set_data_full (G_OBJECT (button), "vg-url", g_strdup (url), g_free);
  g_signal_connect (button, "clicked", G_CALLBACK (on_info_link), p);
  return button;
}

static void
present_info (Page *p, const char *title, GtkWidget *box)
{
  VibeosDialog *dialog = vibeos_dialog_new (title);
  GtkWidget *scroll = gtk_scrolled_window_new ();

  gtk_widget_add_css_class (box, "vg-sponsored-info");
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_propagate_natural_height (GTK_SCROLLED_WINDOW (scroll), TRUE);
  gtk_scrolled_window_set_max_content_height (GTK_SCROLLED_WINDOW (scroll), 460);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroll), box);
  vibeos_dialog_set_content (dialog, scroll);
  vibeos_dialog_add_button (dialog, _("Understood"), VIBEOS_RESPONSE_OK);
  vibeos_dialog_present (dialog, p->page);
}

/* SponsoredMessageInfoView: what sponsored messages are (a non-reportable ad's "about" row) */
static void
show_about_sponsored (Page *p)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);

  gtk_box_append (GTK_BOX (box), info_text (_("Unlike other apps, Telegram never uses your private data to target "
                                              "ads."), NULL));
  gtk_box_append (GTK_BOX (box), info_link (p, _("Learn more in the Privacy Policy"),
                                            "https://telegram.org/privacy#5-6-no-ads-based-on-user-data"));
  gtk_box_append (GTK_BOX (box), info_text (_("Unlike other apps, Telegram doesn't track whether you tapped on a "
                                              "sponsored message and doesn't profile you based on your activity. We "
                                              "also prevent external links in sponsored messages to ensure that third "
                                              "parties can't spy on our users. We believe that everyone has the right "
                                              "to privacy, and technological platforms should respect that."), NULL));
  gtk_box_append (GTK_BOX (box), info_text (_("Telegram offers free and unlimited service to hundreds of millions of "
                                              "users, which involves significant server and traffic costs. In order "
                                              "to remain independent and stay true to its values, Telegram developed "
                                              "a paid tool to promote messages with user privacy in mind. We welcome "
                                              "responsible advertisers at:"), NULL));
  gtk_box_append (GTK_BOX (box), info_link (p, "ads.telegram.org", "https://ads.telegram.org"));
  gtk_box_append (GTK_BOX (box), info_text (_("Ads should no longer be synonymous with abuse of user privacy. Let us "
                                              "redefine how a tech company should operate – together."), NULL));
  present_info (p, _("What are sponsored messages?"), box);
}

/* RevenueSharingAdsInfoBottomSheet: About These Ads (a reportable ad's "what's this?" and its menu's first row) */
static void
show_about_ads (Page *p)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  const char *const parts[][2] = {
    { N_("Respect Your Privacy"),
      N_("Ads on Telegram do not use your personal information and are based on the channel in which you see them.") },
    { N_("Help the Channel Creator"),
      /* xgettext:no-c-format */
      N_("50% of the revenue from Telegram Ads goes to the owner of the channel where they are displayed.") },
    { N_("Can Be Removed"),
      N_("You can turn off ads by subscribing to Telegram Premium, and channels of a high enough level can remove "
         "them for their subscribers.") },
    { N_("Can I Launch an Ad?"),
      N_("Anyone can create an ad to display in this channel — with minimal budgets. Check out the Telegram Ad "
         "Platform for details.") },
  };

  gtk_box_append (GTK_BOX (box), info_text (_("Telegram Ads are very different from ads on other platforms. Ads such "
                                              "as this one:"), NULL));
  for (guint i = 0; i < G_N_ELEMENTS (parts); i++)
    {
      GtkWidget *title = info_text (_(parts[i][0]), "vg-info-title");

      gtk_widget_set_margin_top (title, 10);
      gtk_box_append (GTK_BOX (box), title);
      gtk_box_append (GTK_BOX (box), info_text (_(parts[i][1]), NULL));
    }
  gtk_box_append (GTK_BOX (box), info_link (p, _("Learn More"), "https://ads.telegram.org"));
  present_info (p, _("About These Ads"), box);
}

/* the sponsor's info: its link's host, the sponsor's info and the ad's additional info, each to select and copy */
static void
show_sponsor_info (Page *p, VgSponsored *ad)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  const char *url = vg_sponsored_get_url (ad);
  g_autoptr (GUri) uri = *url ? g_uri_parse (url, G_URI_FLAGS_NONE, NULL) : NULL;

  if (uri && g_uri_get_host (uri))
    gtk_box_append (GTK_BOX (box), info_link (p, g_uri_get_host (uri), url));
  for (const char *const *t = (const char *[]) { vg_sponsored_get_info (ad), vg_sponsored_get_additional (ad), NULL };
       *t; t++)
    if (**t)
      {
        GtkWidget *label = info_text (*t, NULL);

        gtk_label_set_selectable (GTK_LABEL (label), TRUE);
        gtk_box_append (GTK_BOX (box), label);
      }
  present_info (p, vg_sponsored_can_report (ad) ? _("Sponsor Info") : _("Advertiser Info"), box);
}

/* ---- reporting it (reportChatSponsoredMessage: the reasons TDLib gives, one chosen, then sent again) ---- */

static void report_sponsored (Page *p, const char *option);

static void
on_report_option (GtkButton *button, Page *p)
{
  VibeosDialog *dialog = VIBEOS_DIALOG (gtk_widget_get_ancestor (GTK_WIDGET (button), VIBEOS_TYPE_DIALOG));

  report_sponsored (p, g_object_get_data (G_OBJECT (button), "vg-option"));
  if (dialog)
    vibeos_dialog_respond (dialog, VIBEOS_RESPONSE_OK);
}

static void
on_reported (VgEvent *answer, gpointer owner)
{
  JsonObject *root = answer->json ? json_node_get_object (answer->json) : NULL;
  Page *p = page_of (owner);

  if (!p)
    return;
  if (g_str_equal (answer->type, "reportSponsoredResultOptionRequired") && root)
    {
      VibeosDialog *dialog = vibeos_dialog_new (vg_json_string (root, "title"));
      GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
      JsonArray *options = vg_json_array (root, "options");

      for (guint i = 0; options && i < json_array_get_length (options); i++)
        {
          JsonObject *option = json_array_get_object_element (options, i);
          GtkWidget *row = gtk_button_new_with_label (vg_json_string (option, "text"));

          gtk_widget_add_css_class (row, "flat");
          gtk_widget_add_css_class (row, "vg-report-option");
          gtk_label_set_xalign (GTK_LABEL (gtk_button_get_child (GTK_BUTTON (row))), 0);
          g_object_set_data_full (G_OBJECT (row), "vg-option", g_strdup (vg_json_string (option, "id")), g_free);
          g_signal_connect (row, "clicked", G_CALLBACK (on_report_option), p);
          gtk_box_append (GTK_BOX (box), row);
        }
      vibeos_dialog_set_content (dialog, box);
      vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
      vibeos_dialog_present (dialog, p->page);
      return;
    }
  if (g_str_equal (answer->type, "reportSponsoredResultOk"))
    {
      /* Telegram takes a reported ad away */
      p->sponsored_reports++;
      drop_sponsored (p);
      vg_ui_toast (p->page, _("We will review this ad to ensure it matches our Ad Policies and Guidelines."));
    }
  else if (g_str_equal (answer->type, "reportSponsoredResultAdsHidden"))
    {
      drop_sponsored (p);
      vg_ui_toast (p->page, _("You will no longer see ads from Telegram."));
    }
  else if (g_str_equal (answer->type, "reportSponsoredResultPremiumRequired"))
    vg_ui_toast (p->page, _("Hiding ads needs Telegram Premium."));
  else
    vg_ui_toast (p->page, _("The ad could not be reported."));
}

static void
report_sponsored (Page *p, const char *option)
{
  JsonObject *req;

  if (!p->sponsored)
    return;
  req = vg_req ("reportChatSponsoredMessage");
  json_object_set_int_member (req, "chat_id", p->chat->id);
  json_object_set_int_member (req, "message_id", vg_sponsored_get_id (VG_SPONSORED (p->sponsored)));
  json_object_set_string_member (req, "option_id", option ? option : "");
  vg_td_send (vg_app ()->td, req, on_reported, p->page);
}

/* ---- its menu (✕, ⋯ or a long press: ChatActivity's createMenu for a sponsored message, A3 §14) ---- */

static void
menu_sponsor_info (gpointer data)
{
  Page *p = data;

  if (p->sponsored)
    show_sponsor_info (p, VG_SPONSORED (p->sponsored));
}

static void
menu_about_sponsored (gpointer data)
{
  show_about_sponsored (data);
}

static void
menu_about_ads (gpointer data)
{
  show_about_ads (data);
}

static void
menu_report_ad (gpointer data)
{
  report_sponsored (data, "");
}

static void
on_ads_off (VgEvent *answer, gpointer owner)
{
  Page *p = page_of (owner);

  if (!p)
    return;
  if (g_str_equal (answer->type, "ok"))
    {
      drop_sponsored (p);
      vg_ui_toast (p->page, _("You will no longer see ads from Telegram."));
    }
  else
    vg_ui_toast (p->page, _("Hiding ads needs Telegram Premium."));
}

static void
menu_remove_ads (gpointer data)
{
  Page *p = data;
  JsonObject *req = vg_req ("toggleHasSponsoredMessagesEnabled");

  json_object_set_boolean_member (req, "has_sponsored_messages_enabled", FALSE);
  vg_td_send (vg_app ()->td, req, on_ads_off, p->page);
}

static gboolean
is_premium (void)
{
  const VgUserData *me = vg_store_get_user (vg_app ()->store, vg_store_get_my_id (vg_app ()->store));

  return me && me->premium;
}

static void
on_sponsored_menu (VgSponsored *ad, Page *p)
{
  VgTgItemOptions *io = vg_tg_item_options_new ();
  const char *url = vg_sponsored_get_url (ad);
  gboolean outside = *url && !g_str_has_prefix (url, "https://t.me/") && !g_str_has_prefix (url, "http://t.me/") &&
                     !g_str_has_prefix (url, "tg://");

  /* the sponsor's info, when there is any; then what these are, or About These Ads and Report Ad; Remove Ads for
   * Premium (Hide and Remove Ads lead to Telegram Premium's sheet otherwise, which VibeGram has not: left out) */
  if (*vg_sponsored_get_info (ad) || *vg_sponsored_get_additional (ad) || outside)
    {
      vg_tg_item_options_add (io, "msg_channel", vg_sponsored_can_report (ad) ? _("Sponsor Info")
                                                                              : _("Advertiser Info"),
                              menu_sponsor_info, p);
      vg_tg_item_options_add_gap (io);
    }
  if (!vg_sponsored_can_report (ad))
    vg_tg_item_options_add (io, "msg_info", _("What are sponsored messages?"), menu_about_sponsored, p);
  else
    {
      vg_tg_item_options_add (io, "msg_report", _("About These Ads"), menu_about_ads, p);
      vg_tg_item_options_add (io, "msg_block2", _("Report Ad"), menu_report_ad, p);
    }
  if (is_premium ())
    {
      vg_tg_item_options_add_gap (io);
      vg_tg_item_options_add (io, "msg_cancel", _("Remove Ads"), menu_remove_ads, p);
    }
  vg_tg_item_options_present (io, GTK_WIDGET (ad));
}

static void
on_sponsored_about (VgSponsored *ad, Page *p)
{
  show_about_ads (p);
}

/* ---- asking for it ---- */

static void
show_sponsored (Page *p, JsonObject *message, GdkTexture *picture)
{
  /* under the newest only: not while a jump is loading */
  if (!p->has_newest)
    return;
  drop_sponsored (p);
  g_message ("[sponsored] %" G_GINT64_FORMAT ": ad %" G_GINT64_FORMAT " shown", p->chat->id,
             vg_json_int (message, "message_id"));
  p->sponsored = vg_sponsored_new (message, picture);
  g_signal_connect (p->sponsored, "open", G_CALLBACK (on_sponsored_open), p);
  g_signal_connect (p->sponsored, "menu", G_CALLBACK (on_sponsored_menu), p);
  g_signal_connect (p->sponsored, "about", G_CALLBACK (on_sponsored_about), p);
  vg_message_view_set_footer (VG_MESSAGE_VIEW (p->view), p->sponsored);
  /* at the end, the list keeps the end in sight, and the ad comes into it */
  if (p->stick)
    scroll_to_end (p);
  g_idle_add_full (G_PRIORITY_LOW, check_sponsored_later, g_object_ref (p->page), g_object_unref);
}

static void
on_sponsored_picture (GdkTexture *texture, gpointer data)
{
  Page *p = data;
  g_autoptr (JsonNode) waiting = g_steal_pointer (&p->sponsored_waiting);

  p->sponsored_media = NULL;
  /* TDLib: the content downloaded before the ad shows */
  if (texture && waiting)
    show_sponsored (p, json_node_get_object (waiting), texture);
}

static void
on_sponsored (VgEvent *answer, gpointer owner)
{
  JsonObject *root = answer->json ? json_node_get_object (answer->json) : NULL;
  JsonArray *messages = root ? vg_json_array (root, "messages") : NULL;
  Page *p = page_of (owner);
  JsonObject *message, *content, *wrap;
  g_autoptr (VgMessage) m = NULL;
  const VgFileInfo *file;
  GdkTexture *texture;
  const char *type;

  if (!p || !g_str_equal (answer->type, "sponsoredMessages") || !messages || !json_array_get_length (messages))
    return;
  /* the first, under the newest message (later ones every messages_between posts up the history: not yet) */
  message = json_array_get_object_element (messages, 0);
  content = vg_json_object (message, "content");
  type = content ? vg_json_type (content) : "";
  if (g_str_equal (type, "messageText"))
    {
      show_sponsored (p, message, NULL);
      return;
    }
  if (!g_str_equal (type, "messagePhoto") && !g_str_equal (type, "messageVideo") &&
      !g_str_equal (type, "messageAnimation"))
    return;
  /* a photo's picture, or a video's or animation's still, read as a message's */
  wrap = json_object_new ();
  json_object_set_string_member (wrap, "@type", "message");
  json_object_set_int_member (wrap, "id", vg_json_int (message, "message_id"));
  json_object_set_int_member (wrap, "chat_id", p->chat->id);
  json_object_set_member (wrap, "content", json_node_copy (json_object_get_member (message, "content")));
  m = vg_message_new_from_json (wrap);
  json_object_unref (wrap);
  file = m->kind == VG_CONTENT_PHOTO ? &m->file : &m->thumb;
  if (!file->id)
    return;
  g_clear_pointer (&p->sponsored_waiting, json_node_unref);
  vg_media_cancel (&p->sponsored_media);
  texture = vg_media_get (vg_app ()->media, file, 640, VG_MEDIA_PICTURE, on_sponsored_picture, p,
                          &p->sponsored_media);
  if (texture)
    show_sponsored (p, message, texture);
  else
    p->sponsored_waiting = json_node_copy (json_array_get_element (messages, 0));
}

static void
ask_sponsored (Page *p)
{
  JsonObject *req;

  if (p->sponsored_asked || p->chat->kind != VG_CHAT_CHANNEL)
    return;
  p->sponsored_asked = TRUE;
  req = vg_req ("getChatSponsoredMessages");
  json_object_set_int_member (req, "chat_id", p->chat->id);
  vg_td_send (vg_app ()->td, req, on_sponsored, p->page);
}

/* ---- recording: Telegram's voice and round video messages (D9) ---- */

static void record_end (Page *p, gboolean send);

/* the time as RecordTimerView shows it: 0:03,4 */
static void
update_record_time (Page *p)
{
  double t = p->recorder ? vg_recorder_get_seconds (p->recorder) : 0;
  int tenths = (int) (t * 10);
  char text[32];

  g_snprintf (text, sizeof text, "%d:%02d,%d", tenths / 600, tenths / 10 % 60, tenths % 10);
  gtk_label_set_text (GTK_LABEL (p->record_time), text);
}

/* sendChatAction every 4 s while recording (TDLib's actions last 5 s) */
static void
send_record_action (Page *p, VgRecordKind kind)
{
  gint64 now = g_get_monotonic_time ();
  JsonObject *req;

  if (now - p->record_action_sent < 4 * G_USEC_PER_SEC)
    return;
  p->record_action_sent = now;
  req = vg_req ("sendChatAction");
  json_object_set_int_member (req, "chat_id", p->chat->id);
  vg_req_child (req, "action", kind == VG_RECORD_VOICE ? "chatActionRecordingVoiceNote"
                                                       : "chatActionRecordingVideoNote");
  vg_td_send (vg_app ()->td, req, NULL, NULL);
}

static gboolean
record_tick (gpointer data)
{
  Page *p = data;
  double t;

  if (!p->recorder)
    {
      p->record_tick = 0;
      return G_SOURCE_REMOVE;
    }
  t = vg_recorder_get_seconds (p->recorder);
  update_record_time (p);
  /* RecordDot: on and off each half second */
  gtk_widget_set_opacity (p->record_dot, fmod (t, 1.0) < 0.5 ? 1 : 0.25);
  send_record_action (p, vg_recorder_get_kind (p->recorder));
  if (vg_recorder_get_kind (p->recorder) == VG_RECORD_ROUND)
    {
      vg_record_overlay_set_progress (VG_RECORD_OVERLAY (p->record_overlay), t / VG_RECORD_MAX_ROUND);
      if (t >= VG_RECORD_MAX_ROUND)
        record_end (p, TRUE);
    }
  return G_SOURCE_CONTINUE;
}

static void
on_record_level (VgRecorder *recorder, double level, Page *p)
{
  vg_record_overlay_set_level (VG_RECORD_OVERLAY (p->record_overlay), level);
}

/* the file complete: sent as TDLib's voice note or video note, replying as a text would */
static void
on_recorded (VgRecorder *recorder, Page *p)
{
  JsonObject *req = vg_req ("sendMessage"), *content, *media, *file;
  int duration = MAX (1, (int) round (vg_recorder_get_seconds (recorder)));

  json_object_set_int_member (req, "chat_id", p->chat->id);
  if (p->reply_to)
    {
      JsonObject *reply = vg_req_child (req, "reply_to", "inputMessageReplyToMessage");

      json_object_set_int_member (reply, "message_id", p->reply_to);
    }
  if (vg_recorder_get_kind (recorder) == VG_RECORD_VOICE)
    {
      GBytes *waveform = vg_recorder_get_waveform (recorder);
      g_autofree char *wave = waveform ? g_base64_encode (g_bytes_get_data (waveform, NULL), g_bytes_get_size (waveform))
                                       : g_strdup ("");

      content = vg_req_child (req, "input_message_content", "inputMessageVoiceNote");
      media = vg_req_child (content, "voice_note", "inputVoiceNote");
      json_object_set_string_member (media, "waveform", wave);
    }
  else
    {
      content = vg_req_child (req, "input_message_content", "inputMessageVideoNote");
      media = vg_req_child (content, "video_note", "inputVideoNote");
      json_object_set_int_member (media, "length", VG_RECORD_ROUND_SIZE);
    }
  /* TDLib's input media: the file in an object of its own, under the content's name again (vg-attach.c) */
  file = vg_req_child (media, vg_recorder_get_kind (recorder) == VG_RECORD_VOICE ? "voice_note" : "video_note",
                       "inputFileLocal");
  json_object_set_string_member (file, "path", vg_recorder_get_path (recorder));
  json_object_set_int_member (media, "duration", duration);
  vg_td_send (vg_app ()->td, req, on_sent, p->page);
  set_reply (p, NULL);
  vg_tg_wallpaper_step (VG_TG_WALLPAPER (p->wallpaper));
  if (!p->has_newest)
    load_around (p, 0);
  else
    scroll_to_end (p);
  g_signal_handlers_disconnect_by_data (recorder, p);
  if (recorder == p->finishing)
    p->finishing = NULL;
  g_object_unref (recorder);
}

static void
on_record_failed (VgRecorder *recorder, const char *why, Page *p)
{
  vg_ui_toast (p->page, why);
  g_signal_handlers_disconnect_by_data (recorder, p);
  if (recorder == p->recorder)
    {
      record_end (p, FALSE);          /* drops both references */
      return;
    }
  if (recorder == p->finishing)
    p->finishing = NULL;
  g_object_unref (recorder);
}

static void emoji_close (Page *p);

static void
show_recording (Page *p, gboolean recording)
{
  gtk_widget_set_visible (p->record_strip, recording);
  gtk_widget_set_visible (p->field_box, !recording);
  if (p->emoji_button)
    gtk_widget_set_visible (p->emoji_button, !recording);
  if (recording)
    emoji_close (p);
  gtk_widget_set_visible (p->attach, !recording && gtk_text_buffer_get_char_count (
                                       gtk_text_view_get_buffer (GTK_TEXT_VIEW (p->entry))) == 0);
  gtk_widget_set_visible (p->record_slide, TRUE);
  gtk_widget_set_visible (p->record_cancel, FALSE);
  gtk_widget_set_margin_end (p->record_slide, 0);
}

static void
record_start (Page *p)
{
  VgRecordKind kind = vg_record_button_get_kind (VG_RECORD_BUTTON (p->record_button));
  g_autofree char *dir = g_build_filename (vg_app ()->cache_dir, "recordings", NULL);
  g_autoptr (GError) error = NULL;

  if (p->recorder)
    return;
  p->recorder = vg_recorder_new (kind, dir);
  /* the recorder's own reference is the page's until it stops; "finished" and "failed" take it over */
  g_signal_connect (p->recorder, "level", G_CALLBACK (on_record_level), p);
  g_signal_connect (p->recorder, "failed", G_CALLBACK (on_record_failed), p);
  g_object_ref (p->recorder);
  if (!vg_recorder_start (p->recorder, &error))
    {
      g_signal_handlers_disconnect_by_data (p->recorder, p);
      g_object_unref (p->recorder);
      g_clear_object (&p->recorder);
      vg_ui_toast (p->page, _("The recording could not be made."));
      return;
    }
  p->record_locked = FALSE;
  p->record_action_sent = 0;
  show_recording (p, TRUE);
  update_record_time (p);
  vg_record_overlay_begin (VG_RECORD_OVERLAY (p->record_overlay), kind, vg_recorder_get_preview (p->recorder));
  p->record_tick = g_timeout_add (100, record_tick, p);
  send_record_action (p, kind);
}

/* stopped: sent once its file is complete, or thrown away; one shorter than a second is not sent (Telegram's) */
static void
record_end (Page *p, gboolean send)
{
  VgRecorder *recorder = p->recorder;

  if (!recorder)
    return;
  p->recorder = NULL;
  g_clear_handle_id (&p->record_tick, g_source_remove);
  show_recording (p, FALSE);
  vg_record_overlay_end (VG_RECORD_OVERLAY (p->record_overlay));
  if (send && vg_recorder_get_seconds (recorder) < 1)
    {
      send = FALSE;
      vg_ui_toast (p->page, vg_record_button_get_kind (VG_RECORD_BUTTON (p->record_button)) == VG_RECORD_VOICE
                            ? _("Hold to record audio.") : _("Hold to record video."));
    }
  if (send)
    {
      g_signal_connect (recorder, "finished", G_CALLBACK (on_recorded), p);
      p->finishing = recorder;
      vg_recorder_stop (recorder, TRUE);
    }
  else
    {
      g_signal_handlers_disconnect_by_data (recorder, p);
      vg_recorder_stop (recorder, FALSE);
      g_object_unref (recorder);        /* the "failed" handler's reference */
    }
  g_object_unref (recorder);            /* the page's */
}

static void
on_record_hold (GtkWidget *button, Page *p)
{
  record_start (p);
}

static void
on_record_moved (GtkWidget *button, double dx, double dy, Page *p)
{
  if (!p->recorder || p->record_locked)
    return;
  vg_record_overlay_set_drag (VG_RECORD_OVERLAY (p->record_overlay), dx, dy);
  /* SlideTextView follows the finger to the left */
  gtk_widget_set_margin_end (p->record_slide, (int) CLAMP (-dx, 0, VG_RECORD_CANCEL_DIST) * 2);
  if (dx <= -VG_RECORD_CANCEL_DIST)
    record_end (p, FALSE);
  else if (dy <= -VG_RECORD_LOCK_DIST)
    {
      /* locked: the finger may go; "Cancel" takes the slide's place, and the circle sends */
      p->record_locked = TRUE;
      vg_record_overlay_set_locked (VG_RECORD_OVERLAY (p->record_overlay), TRUE);
      gtk_widget_set_visible (p->record_slide, FALSE);
      gtk_widget_set_visible (p->record_cancel, TRUE);
    }
}

static void
on_record_released (GtkWidget *button, Page *p)
{
  if (p->recorder && !p->record_locked)
    record_end (p, TRUE);
}

/* a tap: the other kind, when this device can record round videos (a camera and the encoders) */
static void
on_record_tapped (GtkWidget *button, Page *p)
{
  VgRecordButton *record = VG_RECORD_BUTTON (button);

  if (!p->round_checked)
    {
      p->round_checked = TRUE;
      p->round_ok = vg_recorder_can (VG_RECORD_ROUND);
    }
  if (!p->round_ok)
    {
      vg_ui_toast (p->page, _("Hold to record audio."));
      return;
    }
  if (vg_record_button_get_kind (record) == VG_RECORD_VOICE)
    {
      vg_record_button_set_kind (record, VG_RECORD_ROUND, TRUE);
      vg_ui_toast (p->page, _("Hold to record video. Tap to switch to audio."));
    }
  else
    {
      vg_record_button_set_kind (record, VG_RECORD_VOICE, TRUE);
      vg_ui_toast (p->page, _("Hold to record audio. Tap to switch to video."));
    }
}

static void
on_record_send (GtkWidget *overlay, Page *p)
{
  record_end (p, TRUE);
}

static void
on_record_cancel (GtkWidget *button, Page *p)
{
  record_end (p, FALSE);
}

/* the strip in the field's place while recording: RecordDot and the time, "Slide to cancel" (or, locked, Cancel) */
static GtkWidget *
record_strip_new (Page *p)
{
  GtkWidget *strip = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0), *centre = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *arrow;

  gtk_widget_add_css_class (strip, "tg-record-strip");
  gtk_widget_set_hexpand (strip, TRUE);
  p->record_dot = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);   /* 10 dp round: no text's height */
  gtk_widget_add_css_class (p->record_dot, "tg-record-dot");
  gtk_widget_set_valign (p->record_dot, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (strip), p->record_dot);
  p->record_time = gtk_label_new (NULL);
  gtk_widget_add_css_class (p->record_time, "tg-record-time");
  gtk_label_set_width_chars (GTK_LABEL (p->record_time), 6);
  gtk_label_set_xalign (GTK_LABEL (p->record_time), 0);
  gtk_box_append (GTK_BOX (strip), p->record_time);
  gtk_widget_set_hexpand (centre, TRUE);
  gtk_widget_set_halign (centre, GTK_ALIGN_CENTER);
  p->record_slide = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 4);
  arrow = gtk_label_new ("‹");
  gtk_widget_add_css_class (arrow, "tg-record-arrow");
  gtk_box_append (GTK_BOX (p->record_slide), arrow);
  gtk_box_append (GTK_BOX (p->record_slide), gtk_label_new (_("Slide to cancel")));
  gtk_widget_add_css_class (p->record_slide, "tg-record-slide");
  gtk_box_append (GTK_BOX (centre), p->record_slide);
  p->record_cancel = gtk_button_new_with_label (_("Cancel"));
  gtk_widget_add_css_class (p->record_cancel, "flat");
  gtk_widget_add_css_class (p->record_cancel, "tg-record-cancel");
  g_signal_connect (p->record_cancel, "clicked", G_CALLBACK (on_record_cancel), p);
  gtk_widget_set_visible (p->record_cancel, FALSE);
  gtk_box_append (GTK_BOX (centre), p->record_cancel);
  gtk_box_append (GTK_BOX (strip), centre);
  gtk_widget_set_visible (strip, FALSE);
  p->record_strip = strip;
  return strip;
}

/* ---- the emoji panel (EmojiView) in the keyboard's place: ChatActivityEnterView's emojiButton toggles the two ---- */

/* ChatActivityEnterViewAnimatedIconView: SMILE (smile_to_keyboard's first frame) or KEYBOARD (keyboard_to_smile's),
 * the transition played when `animate` */
static void
emoji_button_state (Page *p, gboolean keyboard, gboolean animate)
{
  VgTgLottie *lottie = keyboard ? p->to_keyboard : p->to_smile, *other = keyboard ? p->to_smile : p->to_keyboard;

  if (!lottie)
    return;
  vg_tg_lottie_stop (other);
  vg_tg_lottie_set_frame (other, 0);
  gtk_image_set_from_paintable (GTK_IMAGE (p->emoji_icon), GDK_PAINTABLE (animate ? lottie : other));
  if (animate)
    vg_tg_lottie_play (lottie, p->emoji_icon, 0, -1, FALSE);
}

static void
emoji_close (Page *p)
{
  if (!p->emoji_panel || !vg_emoji_panel_is_open (VG_EMOJI_PANEL (p->emoji_panel)))
    return;
  vg_emoji_panel_close (VG_EMOJI_PANEL (p->emoji_panel));
  emoji_button_state (p, FALSE, TRUE);
}

static void
on_emoji_picked (VgEmojiPanel *panel, const char *emoji, Page *p)
{
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (p->entry));

  gtk_text_buffer_insert_at_cursor (buffer, emoji, -1);
  gtk_text_view_scroll_mark_onscreen (GTK_TEXT_VIEW (p->entry), gtk_text_buffer_get_insert (buffer));
}

/* onBackspace: one character before the cursor (an emoji's whole sequence: one cursor position) */
static void
on_emoji_backspace (VgEmojiPanel *panel, Page *p)
{
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (p->entry));
  GtkTextIter at;

  if (gtk_text_buffer_get_has_selection (buffer))
    {
      gtk_text_buffer_delete_selection (buffer, TRUE, TRUE);
      return;
    }
  gtk_text_buffer_get_iter_at_mark (buffer, &at, gtk_text_buffer_get_insert (buffer));
  gtk_text_buffer_backspace (buffer, &at, TRUE, TRUE);
}

static void
on_emoji_closed (VgEmojiPanel *panel, Page *p)
{
  emoji_button_state (p, FALSE, TRUE);
}

/* the emoji button: the panel in the keyboard's place (the field gives up the focus, so the keyboard goes; the panel
 * takes its height), or back to the keyboard (the field focused again) */
static void
on_emoji_button (GtkWidget *button, Page *p)
{
  gboolean keyboard_up = gtk_widget_is_focus (p->entry);

  if (!p->emoji_panel)
    {
      p->emoji_panel = vg_emoji_panel_new ();
      g_signal_connect (p->emoji_panel, "picked", G_CALLBACK (on_emoji_picked), p);
      g_signal_connect (p->emoji_panel, "backspace", G_CALLBACK (on_emoji_backspace), p);
      g_signal_connect (p->emoji_panel, "closed", G_CALLBACK (on_emoji_closed), p);
      gtk_box_append (GTK_BOX (p->page), p->emoji_panel);
    }
  if (vg_emoji_panel_is_open (VG_EMOJI_PANEL (p->emoji_panel)))
    {
      emoji_close (p);
      gtk_widget_grab_focus (p->entry);
      return;
    }
  vg_emoji_panel_open (VG_EMOJI_PANEL (p->emoji_panel), keyboard_up);
  emoji_button_state (p, TRUE, TRUE);
  if (!gtk_widget_grab_focus (p->emoji_panel))
    gtk_root_set_focus (gtk_widget_get_root (p->entry), NULL);
}

/* the field focused (tapped, or by the app): the keyboard comes back, the panel goes */
static void
on_entry_focus (GtkEventControllerFocus *focus, Page *p)
{
  emoji_close (p);
}

static GtkWidget *
emoji_button_new (Page *p)
{
  GtkWidget *button;

  p->to_keyboard = vg_tg_lottie_new_from_resource ("/vibeos/VibeGram/tg/lottie/smile_to_keyboard.json", 29);
  p->to_smile = vg_tg_lottie_new_from_resource ("/vibeos/VibeGram/tg/lottie/keyboard_to_smile.json", 29);
  if (p->to_keyboard && p->to_smile)
    {
      vg_tg_lottie_set_symbolic (p->to_keyboard, TRUE);
      vg_tg_lottie_set_symbolic (p->to_smile, TRUE);
      p->emoji_icon = gtk_image_new_from_paintable (GDK_PAINTABLE (p->to_keyboard));
    }
  else
    {
      g_clear_object (&p->to_keyboard);
      g_clear_object (&p->to_smile);
      p->emoji_icon = vg_tg_icon_image ("input_smile", 0);
    }
  gtk_image_set_pixel_size (GTK_IMAGE (p->emoji_icon), 29);
  button = vibeos_pressable_new (p->emoji_icon);
  gtk_widget_add_css_class (button, "vg-emoji-button");
  gtk_widget_add_css_class (button, "tg-island-button");
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (button), VIBEOS_RIPPLE_CIRCLE, 19);
  gtk_widget_set_valign (button, GTK_ALIGN_END);
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Emoji"), -1);
  g_signal_connect (button, "clicked", G_CALLBACK (on_emoji_button), p);
  return button;
}

static GtkWidget *
composer_new (Page *p)
{
  GtkWidget *bar = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 4);
  GtkWidget *field = gtk_overlay_new (), *scroll = gtk_scrolled_window_new ();
  GtkWidget *close, *texts, *icon;
  GtkEventController *keys = gtk_event_controller_key_new ();

  /* Telegram's input island: one glass pill (SPEC §4.4), the reply over the field inside it */
  gtk_widget_add_css_class (bar, "vg-composer");
  gtk_widget_add_css_class (bar, "tg-glass");
  gtk_widget_add_css_class (bar, "vibeos-card");
  gtk_widget_add_css_class (bar, "tg-input-island");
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

  /* the emoji button (44 dp, 2 in), the field (52 dp in), msg_input_attach2, then the mic or the camera in the place
   * Send takes once there is text (attachLayout goes as the send button comes); without a microphone the attach
   * button takes that place */
  p->emoji_button = emoji_button_new (p);
  gtk_box_append (GTK_BOX (row), p->emoji_button);
  p->attach = vibeos_pressable_new (vg_tg_icon_image ("msg_input_attach2", 24));
  gtk_widget_add_css_class (p->attach, "vg-attach");
  gtk_widget_add_css_class (p->attach, "tg-island-button");
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (p->attach), VIBEOS_RIPPLE_CIRCLE, 20);
  gtk_accessible_update_property (GTK_ACCESSIBLE (p->attach), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Attach"), -1);
  g_signal_connect (p->attach, "clicked", G_CALLBACK (on_attach), p);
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
  p->field_box = field;
  gtk_box_append (GTK_BOX (row), record_strip_new (p));
  /* Send: a 38 dp circle of chat_messagePanelSend with a white send_plane_24, in a 44 dp place */
  {
    GtkWidget *circle = gtk_image_new_from_icon_name ("tg-send_plane_24-symbolic");

    gtk_widget_add_css_class (circle, "tg-send-circle");
    gtk_widget_set_halign (circle, GTK_ALIGN_CENTER);
    gtk_widget_set_valign (circle, GTK_ALIGN_CENTER);
    p->send = vibeos_pressable_new (circle);
  }
  gtk_widget_add_css_class (p->send, "vg-send");
  gtk_widget_add_css_class (p->send, "tg-island-button");
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (p->send), VIBEOS_RIPPLE_CIRCLE, 20);
  gtk_accessible_update_property (GTK_ACCESSIBLE (p->send), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Send"), -1);
  gtk_widget_set_sensitive (p->send, FALSE);
  g_signal_connect_swapped (p->send, "clicked", G_CALLBACK (send_message), p);
  if (vg_recorder_can (VG_RECORD_VOICE))
    {
      p->record_button = vg_record_button_new ();
      gtk_widget_add_css_class (p->record_button, "tg-island-button");
      g_signal_connect (p->record_button, "hold", G_CALLBACK (on_record_hold), p);
      g_signal_connect (p->record_button, "moved", G_CALLBACK (on_record_moved), p);
      g_signal_connect (p->record_button, "released", G_CALLBACK (on_record_released), p);
      g_signal_connect (p->record_button, "tapped", G_CALLBACK (on_record_tapped), p);
      gtk_widget_set_valign (p->attach, GTK_ALIGN_END);
      gtk_box_append (GTK_BOX (row), p->attach);
      p->send_slot = vg_tg_swap_new (p->record_button, p->send);
      if (p->record_overlay)
        vg_record_overlay_set_anchor (VG_RECORD_OVERLAY (p->record_overlay), p->record_button);
    }
  else
    p->send_slot = vg_tg_swap_new (p->attach, p->send);
  gtk_widget_set_valign (p->send_slot, GTK_ALIGN_END);
  gtk_box_append (GTK_BOX (row), p->send_slot);
  gtk_widget_add_css_class (row, "vg-composer-row");
  gtk_box_append (GTK_BOX (bar), row);
  g_signal_connect (gtk_text_view_get_buffer (GTK_TEXT_VIEW (p->entry)), "changed", G_CALLBACK (on_text_changed), p);
  g_signal_connect (keys, "key-pressed", G_CALLBACK (on_key), p);
  gtk_widget_add_controller (p->entry, keys);
  {
    GtkEventController *focus = gtk_event_controller_focus_new ();

    g_signal_connect (focus, "enter", G_CALLBACK (on_entry_focus), p);
    gtk_widget_add_controller (p->entry, focus);
  }
  return bar;
}

/* ---- the header and its menu ---- */

static void
menu_mute (gpointer data)
{
  on_channel_mute (NULL, data);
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
start_call (Page *p, gboolean video)
{
  if (vg_call_ui_can_call (p->chat))
    vg_call_ui_call (p->page, p->chat->type_id, video);
}

static void
on_call (GtkWidget *button, Page *p)
{
  start_call (p, FALSE);
}

static void
menu_call (gpointer data)
{
  start_call (data, FALSE);
}

static void
menu_video_call (gpointer data)
{
  start_call (data, TRUE);
}

static void
menu_settings (gpointer data)
{
  vg_window_open_settings (((Page *) data)->page);
}

static void
menu_about (gpointer data)
{
  vg_about_present (((Page *) data)->page);
}

/* ChatActivity's ⋮ (SPEC A1 §2, the chat's header items): Mute or Unmute and a gap, Call when the header has no call
 * icon, Video Call, then VibeGram's own (the chat's lock), and VibeOS's Settings and About (the chat's info is a tap
 * on the header, as in Telegram) */
static void
on_more (GtkWidget *button, Page *p)
{
  VgTgItemOptions *io = vg_tg_item_options_new ();
  VgLock *lock = vg_app ()->lock;
  gboolean muted = vg_chat_is_muted (p->chat);

  vg_tg_item_options_set_colors (io, VG_TG_ACTION_BAR_DEFAULT_SUBMENU_ITEM, VG_TG_ACTION_BAR_DEFAULT_SUBMENU_ITEM_ICON);
  /* muted: "Unmute" with msg_mute; else "Mute" with msg_unmute (the sound on) */
  vg_tg_item_options_add (io, muted ? "msg_mute" : "msg_unmute", muted ? _("Unmute") : _("Mute"), menu_mute, p);
  vg_tg_item_options_add_gap (io);
  if (vg_call_ui_can_call (p->chat))
    {
      if (!p->call || !gtk_widget_get_visible (p->call))
        vg_tg_item_options_add (io, "msg_callback", _("Call"), menu_call, p);
      vg_tg_item_options_add (io, "msg_videocall", _("Video Call"), menu_video_call, p);
    }
  vg_tg_item_options_add (io, "outline_header_lock_24",
                          vg_lock_is_locked (lock, p->chat->id) && vg_lock_has_pin (lock) ? _("Unlock chat")
                                                                                         : _("Lock chat"),
                          menu_lock, p);
  vg_tg_item_options_add_gap (io);
  vg_tg_item_options_add (io, "msg_settings_old", _("Settings"), menu_settings, p);
  vg_tg_item_options_add (io, "msg_info", _("About"), menu_about, p);
  vg_tg_item_options_present (io, button);
  vg_tg_item_options_set_translation_y (io, -64);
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
  vg_tg_action_bar_set_back (VG_TG_ACTION_BAR (p->header), !split);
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
  /* the keyboard's height, for the emoji panel to open at */
  vg_emoji_panel_watch (widget);
  schedule_read (p);
}

/* the header's avatar and name: the chat's info */
static void
on_header_clicked (GtkWidget *pressable, Page *p)
{
  if (p->chat)
    vg_ui_push (p->page, vg_chat_info_page_new (p->chat->id));
}

static void
on_bar_back (VgTgActionBar *bar, Page *p)
{
  on_back (NULL, p);
}

/* ChatActivity's header in 13.x: Telegram's ActionBar in glass (three pills over the list: back, the avatar and the
 * name, and the menu with the call icon before the ⋮) */
static GtkWidget *
header_new (Page *p)
{
  GtkWidget *bar = vg_tg_action_bar_new (NULL), *info;

  gtk_widget_add_css_class (bar, "vg-chat-header");
  p->avatar = vg_avatar_new (42);
  p->title = vg_tg_avatar_title_new (p->avatar);
  /* the avatar and the name are one button: the info */
  info = vibeos_pressable_new (p->title);
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (info), VIBEOS_RIPPLE_BOUNDED, 23);
  gtk_widget_add_css_class (info, "vg-chat-header-who");
  gtk_accessible_update_property (GTK_ACCESSIBLE (info), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, _("Chat info"), -1);
  g_signal_connect (info, "clicked", G_CALLBACK (on_header_clicked), p);
  p->who = info;
  vg_tg_action_bar_set_glass (VG_TG_ACTION_BAR (bar), info);
  vg_tg_action_bar_set_back (VG_TG_ACTION_BAR (bar), TRUE);
  p->back = vg_tg_action_bar_get_back (VG_TG_ACTION_BAR (bar));
  gtk_accessible_update_property (GTK_ACCESSIBLE (p->back), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, _("Navigate up"),
                                  -1);
  g_signal_connect (bar, "back", G_CALLBACK (on_bar_back), p);
  /* Telegram's call icon (R.drawable.call), before the ⋮, in private chats once calls can start (update_header) */
  p->call = vg_tg_action_bar_add_item (VG_TG_ACTION_BAR (bar), "call", _("Call"));
  gtk_widget_set_visible (p->call, FALSE);
  g_signal_connect (p->call, "clicked", G_CALLBACK (on_call), p);
  p->more = vg_tg_action_bar_add_item (VG_TG_ACTION_BAR (bar), "ic_ab_other", _("More options"));
  g_signal_connect (p->more, "clicked", G_CALLBACK (on_more), p);
  vg_ui_window_header (bar);
  return bar;
}

/* ---- the page ---- */

static gboolean
set_insets (gpointer data)
{
  Page *p = data;

  p->insets_id = 0;
  vg_message_view_set_insets (VG_MESSAGE_VIEW (p->view), LIST_TOP - 8, p->bottom_h + LIST_FOOT - 12);
  return G_SOURCE_REMOVE;
}

/* the jump button over the island, and the list's foot with it, as the island grows (a reply over the field, more
 * lines in it) */
static gboolean
on_child_position (GtkOverlay *overlay, GtkWidget *child, GdkRectangle *alloc, Page *p)
{
  int w = gtk_widget_get_width (GTK_WIDGET (overlay)), h = gtk_widget_get_height (GTK_WIDGET (overlay));
  int bottom_h = 0, min, fw, fh;

  if (child != p->fab_box)
    return FALSE;
  if (gtk_widget_get_visible (p->bottom))
    gtk_widget_measure (p->bottom, GTK_ORIENTATION_VERTICAL, w, &min, &bottom_h, NULL, NULL);
  gtk_widget_measure (child, GTK_ORIENTATION_HORIZONTAL, -1, &min, &fw, NULL, NULL);
  gtk_widget_measure (child, GTK_ORIENTATION_VERTICAL, fw, &min, &fh, NULL, NULL);
  *alloc = (GdkRectangle) { w - fw, MAX (0, h - bottom_h - fh), fw, fh };
  if (bottom_h != p->bottom_h)
    {
      p->bottom_h = bottom_h;
      if (!p->insets_id)
        p->insets_id = g_idle_add (set_insets, p);
    }
  return TRUE;
}

static void
page_free (gpointer data)
{
  Page *p = data;
  JsonObject *req;

  g_clear_handle_id (&p->read_id, g_source_remove);
  g_clear_handle_id (&p->fab_id, g_source_remove);
  g_clear_handle_id (&p->status_id, g_source_remove);
  g_clear_handle_id (&p->insets_id, g_source_remove);
  g_clear_object (&p->to_keyboard);
  g_clear_object (&p->to_smile);
  /* a recording when the chat closes goes (its widgets are going too: only the recorder is stopped); one being
   * completed to send is lost with it */
  vg_media_cancel (&p->sponsored_media);
  g_clear_pointer (&p->sponsored_waiting, json_node_unref);
  g_clear_handle_id (&p->record_tick, g_source_remove);
  if (p->recorder)
    {
      g_signal_handlers_disconnect_by_data (p->recorder, p);
      vg_recorder_stop (p->recorder, FALSE);
      g_object_unref (p->recorder);
      g_clear_object (&p->recorder);
    }
  if (p->finishing)
    {
      g_signal_handlers_disconnect_by_data (p->finishing, p);
      g_clear_object (&p->finishing);
    }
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

  /* Telegram's chat: the wallpaper, the list over it scrolling under the header's pills and the input island, which
   * float (SPEC §4.2: the list's top = the header + 4 dp, its bottom 16 dp over the island) */
  overlay = gtk_overlay_new ();
  p->wallpaper = vg_tg_wallpaper_new ();
  gtk_overlay_set_child (GTK_OVERLAY (overlay), p->wallpaper);
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), p->scroll);
  gtk_overlay_set_clip_overlay (GTK_OVERLAY (overlay), p->scroll, TRUE);
  vg_message_view_set_insets (VG_MESSAGE_VIEW (p->view), LIST_TOP - 8, LIST_FOOT - 12);
  g_signal_connect (overlay, "get-child-position", G_CALLBACK (on_child_position), p);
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
  p->fab_box = fab_box;
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), fab_box);
  gtk_widget_set_visible (p->fab, FALSE);
  spinner = gtk_spinner_new ();
  gtk_spinner_set_spinning (GTK_SPINNER (spinner), TRUE);
  gtk_widget_set_size_request (spinner, 32, 32);
  gtk_widget_set_halign (spinner, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (spinner, GTK_ALIGN_CENTER);
  p->loading = spinner;
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), spinner);
  gtk_widget_set_valign (p->header, GTK_ALIGN_START);
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), p->header);
  p->bottom = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (p->bottom, "vg-chat-bottom");
  gtk_widget_set_valign (p->bottom, GTK_ALIGN_END);
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), p->bottom);
  /* recording's circle and round preview, over everything (it takes taps only on the locked circle) */
  p->record_overlay = vg_record_overlay_new (NULL);
  g_signal_connect (p->record_overlay, "send", G_CALLBACK (on_record_send), p);
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), p->record_overlay);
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
  p->voice_id = vg_voice_connect (vg_app ()->voice, on_voice, on_voice_ended, p);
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
 * (the oldest loaded), goto:ID (a message, as a tap on a reply to it goes), text:TEXT (typed, not sent), send:TEXT,
 * media:N (the Nth newest photo or video, in the viewer), voice:N (the Nth newest voice message or audio file played) */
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
  else if (g_str_equal (parts[0], "media") || g_str_equal (parts[0], "voice"))
    {
      /* the Nth newest photo or video, full screen; or the Nth newest voice message played (or paused) */
      gboolean media = g_str_equal (parts[0], "media");
      int want = atoi (arg);

      for (int i = (int) n - 1; i >= 0; i--)
        {
          VgMessage *m = vg_message_list_get (p->messages, i);

          if (media ? vg_viewer_can_show (m) : m->kind == VG_CONTENT_VOICE || m->kind == VG_CONTENT_AUDIO)
            if (want-- == 0)
              {
                if (media)
                  show_media (p, m);
                else
                  vg_voice_toggle (vg_app ()->voice, m);
                break;
              }
        }
    }
  else if (g_str_equal (parts[0], "attach") && p->composer && gtk_widget_get_visible (p->composer))
    {
      /* attach: its menu; attach:gallery|file|audio: an entry of it */
      if (*arg)
        vg_attach_open (p->page, arg, p->chat->id, p->reply_to, on_attach_sent);
      else
        on_attach (p->attach, p);
    }
  else if (g_str_equal (parts[0], "record") && p->record_button)
    {
      /* record:voice|round starts one, record:lock locks it, record:send and record:cancel end it */
      if (g_str_equal (arg, "voice") || g_str_equal (arg, "round"))
        {
          vg_record_button_set_kind (VG_RECORD_BUTTON (p->record_button),
                                     g_str_equal (arg, "voice") ? VG_RECORD_VOICE : VG_RECORD_ROUND, FALSE);
          record_start (p);
        }
      else if (g_str_equal (arg, "lock"))
        on_record_moved (p->record_button, 0, -VG_RECORD_LOCK_DIST, p);
      else if (g_str_equal (arg, "send") || g_str_equal (arg, "cancel"))
        record_end (p, g_str_equal (arg, "send"));
    }
  else if (g_str_equal (parts[0], "sponsored") && p->sponsored)
    {
      /* sponsored:open|menu|about, sponsored:report[:OPTION] */
      VgSponsored *ad = VG_SPONSORED (p->sponsored);

      if (g_str_equal (arg, "open"))
        on_sponsored_open (ad, FALSE, p);
      else if (g_str_equal (arg, "menu"))
        on_sponsored_menu (ad, p);
      else if (g_str_equal (arg, "about"))
        on_sponsored_about (ad, p);
      else if (g_str_has_prefix (arg, "report"))
        report_sponsored (p, arg[6] == ':' ? arg + 7 : "");
    }
  else if (g_str_equal (parts[0], "pick") && p->composer)
    {
      /* pick:media|file|audio:PATH[,PATH...]: as the file dialog would give them */
      g_auto (GStrv) pick = g_strsplit (arg, ":", 2);
      g_auto (GStrv) paths = pick[1] ? g_strsplit (pick[1], ",", -1) : g_new0 (char *, 1);
      VgAttachKind kind = g_str_equal (pick[0], "file") ? VG_ATTACH_FILE
                          : g_str_equal (pick[0], "audio") ? VG_ATTACH_AUDIO : VG_ATTACH_MEDIA;

      vg_attach_picked (p->page, kind, (const char *const *) paths, p->chat->id, p->reply_to, on_attach_sent);
    }
  else if (g_str_equal (parts[0], "cancel") || g_str_equal (parts[0], "retry"))
    {
      /* the Nth newest message being sent (cancel:N) or not sent (retry:N), as its bubble's ring or button does */
      gboolean cancel = g_str_equal (parts[0], "cancel");
      int want = atoi (arg);

      for (int i = (int) n - 1; i >= 0; i--)
        {
          VgMessage *m = vg_message_list_get (p->messages, i);

          if (m->outgoing && (cancel ? m->pending : m->failed) && want-- == 0)
            {
              if (cancel)
                vg_attach_cancel (m->chat_id, m->id);
              else
                vg_attach_retry (p->page, m->chat_id, m->id);
              break;
            }
        }
    }
  else if (g_str_equal (parts[0], "info"))
    /* the header's avatar and name, pressed */
    on_header_clicked (p->who, p);
  else if (g_str_equal (parts[0], "file") || g_str_equal (parts[0], "download") || g_str_equal (parts[0], "pause") ||
           g_str_equal (parts[0], "cancelfile") || g_str_equal (parts[0], "save") ||
           g_str_equal (parts[0], "saveas") || g_str_equal (parts[0], "forward"))
    {
      /* file:N (a tap on the Nth newest file), download:N, pause:N, cancelfile:N, save:N (to Downloads),
       * saveas:N:PATH (as the file dialog would give it), forward:N (the sheet): the Nth newest file's, as its menu
       * does */
      g_auto (GStrv) args = g_strsplit (arg, ":", 2);
      int want = atoi (args[0]);

      for (int i = (int) n - 1; i >= 0; i--)
        {
          VgMessage *m = vg_message_list_get (p->messages, i);

          if (m->kind != VG_CONTENT_DOCUMENT || m->pending || want-- != 0)
            continue;
          if (g_str_equal (parts[0], "file"))
            vg_files_activate (p->page, m);
          else if (g_str_equal (parts[0], "download"))
            vg_files_download (p->page, m);
          else if (g_str_equal (parts[0], "pause"))
            vg_files_pause (m);
          else if (g_str_equal (parts[0], "cancelfile"))
            vg_files_cancel (m);
          else if (g_str_equal (parts[0], "save"))
            vg_files_save_to_downloads (p->page, m);
          else if (g_str_equal (parts[0], "saveas") && args[1])
            {
              g_autoptr (GFile) dest = g_file_new_for_path (args[1]);

              vg_files_save_to (p->page, m, dest);
            }
          else if (g_str_equal (parts[0], "forward"))
            vg_forward_open (p->page, m->chat_id, m->id);
          break;
        }
    }
  else if ((g_str_equal (parts[0], "text") || g_str_equal (parts[0], "send")) && p->composer)
    {
      gtk_text_buffer_set_text (gtk_text_view_get_buffer (GTK_TEXT_VIEW (p->entry)), arg, -1);
      if (g_str_equal (parts[0], "send"))
        send_message (p);
    }
}

VgMessage *
vg_chat_page_get_file (GtkWidget *page, int n)
{
  Page *p = page_of (page);
  guint count = p ? vg_message_list_length (p->messages) : 0;

  for (int i = (int) count - 1; i >= 0; i--)
    {
      VgMessage *m = vg_message_list_get (p->messages, i);

      if (m->kind == VG_CONTENT_DOCUMENT && !m->pending && n-- == 0)
        return m;
    }
  return NULL;
}

gboolean
vg_chat_page_can_attach (GtkWidget *page)
{
  Page *p = page_of (page);

  return p && p->attach && p->composer && gtk_widget_get_visible (p->composer) && gtk_widget_get_visible (p->attach);
}

gboolean
vg_chat_page_get_sponsored (GtkWidget *page, VgSponsoredState *state)
{
  Page *p = page_of (page);

  g_return_val_if_fail (p != NULL, FALSE);
  *state = (VgSponsoredState) { p->sponsored != NULL, p->sponsored_viewed, 0, "", p->sponsored_clicks,
                                p->sponsored_reports };
  if (p->sponsored)
    {
      state->id = vg_sponsored_get_id (VG_SPONSORED (p->sponsored));
      state->label = vg_sponsored_get_label (VG_SPONSORED (p->sponsored));
    }
  return p->sponsored != NULL;
}
