/* VgChatRow: a chat list row that draws itself (vg-chat-row.h). */
#include "vg-chat-row.h"

#include "vg-app.h"
#include "vg-draw.h"
#include "vg-format.h"

#include <glib/gi18n.h>
#include <vibeos.h>

#define AVATAR    54
#define PAD_START 10
#define TEXT_X    (PAD_START + AVATAR + 12)
#define PAD_END   14
#define ICON      16

struct _VgChatRow {
  GtkWidget      parent;
  VgChat        *chat;
  VgMessage     *message;     /* a search's result: this message instead of the last one, and no badges */
  int            list;
  gulong         changed_id;
  PangoLayout   *title, *time, *prefix, *preview, *badge, *initials;
  GdkTexture    *avatar;
  VgMediaHandle *avatar_handle;
  int            avatar_file;
  gboolean       pressed;
};

G_DEFINE_FINAL_TYPE (VgChatRow, vg_chat_row, GTK_TYPE_WIDGET)

static GList *rows;           /* the rows alive, for the current chat's mark */
static gint64 current_chat;

static void
ensure_layouts (VgChatRow *self)
{
  if (self->title)
    return;
  self->title = vg_draw_layout (GTK_WIDGET (self), 16, 500);
  self->time = vg_draw_layout (GTK_WIDGET (self), 13, 400);
  self->prefix = vg_draw_layout (GTK_WIDGET (self), 15, 400);
  self->preview = vg_draw_layout (GTK_WIDGET (self), 15, 400);
  self->badge = vg_draw_layout (GTK_WIDGET (self), 12, 500);
  self->initials = vg_draw_layout (GTK_WIDGET (self), 19, 500);
  pango_layout_set_ellipsize (self->title, PANGO_ELLIPSIZE_END);
  pango_layout_set_single_paragraph_mode (self->title, TRUE);
  pango_layout_set_ellipsize (self->preview, PANGO_ELLIPSIZE_END);
  pango_layout_set_single_paragraph_mode (self->preview, TRUE);
  pango_layout_set_single_paragraph_mode (self->prefix, TRUE);
}

static void
fonts_changed (VgChatRow *self)
{
  if (!self->title)
    return;
  vg_draw_layout_font (self->title, 16, 500);
  vg_draw_layout_font (self->time, 13, 400);
  vg_draw_layout_font (self->prefix, 15, 400);
  vg_draw_layout_font (self->preview, 15, 400);
  vg_draw_layout_font (self->badge, 12, 500);
  vg_draw_layout_font (self->initials, 19, 500);
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

static gboolean
is_locked (VgChat *chat)
{
  return chat->id && vg_lock_is_locked (vg_app ()->lock, chat->id) && vg_lock_has_pin (vg_app ()->lock);
}

/* the texts of the chat, set again */
static void
update (VgChatRow *self)
{
  VgChat *chat = self->chat;
  VgStore *store = vg_app ()->store;
  g_autofree char *action = NULL, *prefix = NULL;
  g_autofree char *initials = NULL;
  gint64 today = g_get_real_time () / G_USEC_PER_SEC / 86400;

  ensure_layouts (self);
  if (!chat)
    return;
  pango_layout_set_text (self->title, chat->id ? chat->title : _("Archived chats"), -1);
  initials = vg_format_initials (chat->title);
  pango_layout_set_text (self->initials, initials, -1);
  if (chat->last_message && (!chat->time_text || chat->time_text_day != today))
    {
      g_free (chat->time_text);
      chat->time_text = vg_format_list_time (chat->last_message->date);
      chat->time_text_day = today;
    }
  if (self->message)
    {
      g_autofree char *when = vg_format_list_time (self->message->date);

      pango_layout_set_text (self->time, when, -1);
    }
  else
    pango_layout_set_text (self->time, chat->last_message && chat->time_text ? chat->time_text : "", -1);
  action = chat->id && !self->message ? vg_format_action (store, chat) : NULL;
  if (action)
    pango_layout_set_text (self->preview, action, -1);
  else if (is_locked (chat))
    pango_layout_set_text (self->preview, _("Locked chat"), -1);
  else
    {
      VgMessage *m = self->message ? self->message : chat->last_message;

      if (self->message)
        {
          g_autofree char *text = vg_format_preview (store, m);

          pango_layout_set_text (self->preview, text, -1);
        }
      else
        {
          if (chat->id && !chat->preview_text)
            chat->preview_text = vg_format_preview (store, m);
          pango_layout_set_text (self->preview, chat->preview_text ? chat->preview_text : "", -1);
        }
      if (m && chat->kind != VG_CHAT_PRIVATE && chat->kind != VG_CHAT_CHANNEL && m->kind != VG_CONTENT_SERVICE)
        {
          g_autofree char *name = m->outgoing ? g_strdup (_("You")) : vg_store_sender_name (store, m, FALSE);

          if (*name)
            prefix = g_strdup_printf ("%s: ", name);
        }
      else if (m && chat->kind == VG_CHAT_PRIVATE && m->outgoing && m->kind != VG_CONTENT_SERVICE)
        prefix = g_strdup_printf ("%s: ", _("You"));
    }
  pango_layout_set_text (self->prefix, prefix ? prefix : "", -1);
  if (!self->message && (chat->unread_count > 0 || chat->marked_unread))
    {
      g_autofree char *count = chat->unread_count ? vg_format_count (chat->unread_count) : g_strdup ("");

      pango_layout_set_text (self->badge, count, -1);
    }
  else
    pango_layout_set_text (self->badge, "", -1);
}

static void
on_avatar (GdkTexture *texture, gpointer data)
{
  VgChatRow *self = data;

  self->avatar_handle = NULL;
  g_set_object (&self->avatar, texture);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
fetch_avatar (VgChatRow *self)
{
  VgChat *chat = self->chat;
  GdkTexture *texture;

  if (chat->photo.id == self->avatar_file && (self->avatar || self->avatar_handle))
    return;
  vg_media_cancel (&self->avatar_handle);
  g_clear_object (&self->avatar);
  self->avatar_file = chat->photo.id;
  if (!chat->photo.id)
    return;
  texture = vg_media_get (vg_app ()->media, &chat->photo, 0, VG_MEDIA_AVATAR, on_avatar, self, &self->avatar_handle);
  if (texture)
    self->avatar = g_object_ref (texture);
}

static void
on_chat_changed (VgChat *chat, VgChatRow *self)
{
  update (self);
  fetch_avatar (self);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
bind (VgChatRow *self, VgChat *chat, int list, VgMessage *message)
{
  vg_chat_row_unbind (self);
  self->message = message ? g_object_ref (message) : NULL;
  self->chat = g_object_ref (chat);
  self->list = list;
  self->changed_id = g_signal_connect (chat, "changed", G_CALLBACK (on_chat_changed), self);
  update (self);
  fetch_avatar (self);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
vg_chat_row_bind (VgChatRow *self, VgChat *chat, int list)
{
  bind (self, chat, list, NULL);
}

void
vg_chat_row_bind_message (VgChatRow *self, VgChat *chat, VgMessage *message)
{
  bind (self, chat, VG_LIST_MAIN, message);
}

void
vg_chat_row_unbind (VgChatRow *self)
{
  if (!self->chat)
    {
      g_clear_object (&self->message);
      return;
    }
  g_clear_object (&self->message);
  g_clear_signal_handler (&self->changed_id, self->chat);
  vg_media_cancel (&self->avatar_handle);
  g_clear_object (&self->avatar);
  self->avatar_file = 0;
  g_clear_object (&self->chat);
}

VgChat *
vg_chat_row_get_chat (VgChatRow *self)
{
  return self->chat;
}

void
vg_chat_row_set_current (gint64 chat_id)
{
  gint64 before = current_chat;

  current_chat = chat_id;
  for (GList *l = rows; l; l = l->next)
    {
      VgChatRow *row = l->data;

      if (row->chat && row->chat->id && (row->chat->id == before || row->chat->id == chat_id))
        gtk_widget_queue_draw (l->data);
    }
}

/* ---- drawing ---- */

static int
row_height (VgChatRow *self)
{
  int th, ph;

  ensure_layouts (self);
  vg_draw_size (self->title, NULL, &th);
  vg_draw_size (self->preview, NULL, &ph);
  return MAX (VG_CHAT_ROW_HEIGHT, 12 + th + 4 + ph + 13);
}

static void
vg_chat_row_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                     int *minimum_baseline, int *natural_baseline)
{
  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    *minimum = *natural = TEXT_X + 80;
  else
    *minimum = *natural = row_height (VG_CHAT_ROW (widget));
}

static void
vg_chat_row_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VgChatRow *self = VG_CHAT_ROW (widget);
  VgChat *chat = self->chat;
  int width = gtk_widget_get_width (widget), height = gtk_widget_get_height (widget);
  GdkRGBA on_surface = vibeos_color (VIBEOS_ON_SURFACE), variant = vibeos_color (VIBEOS_ON_SURFACE_VARIANT);
  GdkRGBA primary = vibeos_color (VIBEOS_PRIMARY);
  gboolean muted, locked, unread;
  int tw, th, timew, timeh, pw, ph, prefw, bw, bh;
  double right = width - PAD_END, title_y, preview_y, marks = 0, x;

  if (!chat)
    return;
  ensure_layouts (self);
  muted = chat->id ? vg_chat_is_muted (chat) : TRUE;
  locked = is_locked (chat);
  unread = !self->message && (chat->unread_count > 0 || chat->marked_unread);
  if (chat->id && chat->id == current_chat)
    {
      GdkRGBA current = vibeos_color (VIBEOS_SECONDARY_CONTAINER);
      gtk_snapshot_append_color (snapshot, &current, &GRAPHENE_RECT_INIT (0, 0, width, height));
    }
  else if (self->pressed)
    {
      GdkRGBA pressed = vibeos_color_alpha (VIBEOS_ON_SURFACE, 0.08);
      gtk_snapshot_append_color (snapshot, &pressed, &GRAPHENE_RECT_INIT (0, 0, width, height));
    }

  /* the avatar */
  if (chat->id)
    vg_draw_avatar (snapshot, PAD_START, (height - AVATAR) / 2.0, AVATAR, self->avatar,
                    self->avatar ? NULL : vg_media_mini (vg_app ()->media, chat->photo_mini), self->initials, chat->id);
  else
    {
      GdkRGBA fill = vibeos_color (VIBEOS_SURFACE_CONTAINER_HIGHEST);

      vg_draw_rect (snapshot, PAD_START, (height - AVATAR) / 2.0, AVATAR, AVATAR, AVATAR / 2.0, &fill);
      vg_draw_icon (snapshot, widget, "vg-archive-symbolic", PAD_START + (AVATAR - 22) / 2.0,
                    (height - 22) / 2.0, 22, &variant);
    }

  vg_draw_size (self->title, NULL, &th);
  vg_draw_size (self->preview, NULL, &ph);
  title_y = (height - (th + 4 + ph)) / 2.0;
  preview_y = title_y + th + 4;

  /* the time, and the ticks of a message sent */
  vg_draw_size (self->time, &timew, &timeh);
  x = right - timew;
  vg_draw_text (snapshot, self->time, x, title_y + (th - timeh) / 2.0, unread && !muted ? &primary : &variant);
  if (!self->message && chat->last_message && chat->last_message->outgoing && chat->id && !locked)
    {
      VgMessage *m = chat->last_message;
      const char *tick = m->pending ? "vg-clock-symbolic"
                         : m->id <= chat->last_read_outbox ? "vg-check-double-symbolic" : "vg-check-symbolic";

      x -= ICON + 4;
      vg_draw_icon (snapshot, widget, tick, x, title_y + (th - ICON) / 2.0, ICON, &primary);
    }

  /* the title and its marks */
  if (locked)
    marks += ICON + 4;
  if (muted && chat->id)
    marks += ICON + 4;
  pango_layout_set_width (self->title, MAX (1, (int) (x - 8 - TEXT_X - marks)) * PANGO_SCALE);
  vg_draw_size (self->title, &tw, NULL);
  vg_draw_text (snapshot, self->title, TEXT_X, title_y, &on_surface);
  {
    double mx = TEXT_X + tw + 4;

    if (locked)
      {
        vg_draw_icon (snapshot, widget, "vg-lock-symbolic", mx, title_y + (th - ICON + 2) / 2.0, ICON - 2, &variant);
        mx += ICON + 4;
      }
    if (muted && chat->id)
      vg_draw_icon (snapshot, widget, "vg-muted-symbolic", mx, title_y + (th - ICON + 2) / 2.0, ICON - 2, &variant);
  }

  /* the badges at the end of the preview's line */
  vg_draw_size (self->badge, &bw, &bh);
  x = right;
  if (unread)
    {
      double h = MAX (22, bh + 4), w = MAX (h, bw + 14);
      GdkRGBA fill = muted ? vibeos_color (VIBEOS_OUTLINE) : primary;
      GdkRGBA on = muted ? vibeos_color (VIBEOS_SURFACE) : vibeos_color (VIBEOS_ON_PRIMARY);

      x -= w;
      vg_draw_rect (snapshot, x, preview_y + (ph - h) / 2.0, w, h, h / 2, &fill);
      vg_draw_text (snapshot, self->badge, x + (w - bw) / 2.0, preview_y + (ph - bh) / 2.0, &on);
      x -= 6;
    }
  if (chat->unread_mentions > 0 && !self->message)
    {
      double h = 22;
      GdkRGBA on = vibeos_color (VIBEOS_ON_PRIMARY);

      x -= h;
      vg_draw_rect (snapshot, x, preview_y + (ph - h) / 2.0, h, h, h / 2, &primary);
      vg_draw_icon (snapshot, widget, "vg-at-symbolic", x + 4, preview_y + (ph - 14) / 2.0, 14, &on);
      x -= 6;
    }
  if (!unread && chat->unread_mentions == 0 && chat->id && !self->message)
    {
      const VgPosition *pos = vg_chat_get_position (chat, self->list);

      if (pos && pos->pinned)
        {
          x -= ICON;
          vg_draw_icon (snapshot, widget, "vg-pin-symbolic", x, preview_y + (ph - ICON) / 2.0, ICON, &variant);
          x -= 6;
        }
    }

  /* the preview, after who sent it */
  vg_draw_size (self->prefix, &prefw, NULL);
  if (prefw > (x - TEXT_X) / 2)
    prefw = 0;
  if (prefw)
    vg_draw_text (snapshot, self->prefix, TEXT_X, preview_y, &on_surface);
  pango_layout_set_width (self->preview, MAX (1, (int) (x - 4 - TEXT_X - prefw)) * PANGO_SCALE);
  vg_draw_size (self->preview, &pw, NULL);
  vg_draw_text (snapshot, self->preview, TEXT_X + prefw, preview_y,
                chat->action && chat->id ? &primary : &variant);
}

/* ---- the object ---- */

static void
on_pressed (GtkGestureClick *gesture, int n, double x, double y, VgChatRow *self)
{
  self->pressed = TRUE;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
on_released (VgChatRow *self)
{
  if (!self->pressed)
    return;
  self->pressed = FALSE;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
vg_chat_row_dispose (GObject *object)
{
  VgChatRow *self = VG_CHAT_ROW (object);

  vg_chat_row_unbind (self);
  rows = g_list_remove (rows, self);
  g_signal_handlers_disconnect_by_data (vibeos_text_get_default (), self);
  g_clear_object (&self->title);
  g_clear_object (&self->time);
  g_clear_object (&self->prefix);
  g_clear_object (&self->preview);
  g_clear_object (&self->badge);
  g_clear_object (&self->initials);
  G_OBJECT_CLASS (vg_chat_row_parent_class)->dispose (object);
}

static void
vg_chat_row_class_init (VgChatRowClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = vg_chat_row_dispose;
  widget_class->measure = vg_chat_row_measure;
  widget_class->snapshot = vg_chat_row_snapshot;
  gtk_widget_class_set_css_name (widget_class, "vg-chat-row");
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_GENERIC);
}

static void
vg_chat_row_init (VgChatRow *self)
{
  GtkGesture *click = gtk_gesture_click_new ();

  rows = g_list_prepend (rows, self);
  g_signal_connect (click, "pressed", G_CALLBACK (on_pressed), self);
  g_signal_connect_swapped (click, "released", G_CALLBACK (on_released), self);
  g_signal_connect_swapped (click, "stopped", G_CALLBACK (on_released), self);
  g_signal_connect_swapped (click, "cancel", G_CALLBACK (on_released), self);
  gtk_event_controller_set_propagation_phase (GTK_EVENT_CONTROLLER (click), GTK_PHASE_CAPTURE);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (click));
  g_signal_connect_swapped (vibeos_text_get_default (), "changed", G_CALLBACK (fonts_changed), self);
}

GtkWidget *
vg_chat_row_new (void)
{
  return g_object_new (VG_TYPE_CHAT_ROW, NULL);
}
