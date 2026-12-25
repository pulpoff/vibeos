/* VgChatRow: a chat list row that draws itself (vg-chat-row.h), as Telegram's DialogCell does in its default
 * two-line form (SPEC A1 §2, §3). Numbers from DialogCell.java (buildLayout 2326-2640, onDraw 4090-5420), in dp;
 * Telegram's text sizes as sp. */
#include "vg-chat-row.h"

#include "vg-app.h"
#include "vg-draw.h"
#include "vg-format.h"
#include "vg-tg-icon.h"
#include "vg-tg-lottie.h"
#include "vg-tg-motion.h"
#include "vg-tg-theme.h"

#include <glib/gi18n.h>
#include <math.h>
#include <string.h>
#include <vibeos.h>

#define AVATAR       52.0
#define AVATAR_X     11.0     /* avatarStart */
#define AVATAR_Y     9.0
#define NAME_X       76.0     /* messagePaddingStart + 4 */
#define NAME_TOP     14.0
#define TIME_END     15.0
#define TIME_TOP     16.0
#define CHECK_TOP    17.0
#define MESSAGE_X    76.0
#define MESSAGE_TOP  39.0
#define COUNT_TOP    38.0
#define BADGE_SIZE   20.666
#define BADGE_PAD    6.333    /* BADGE_TEXT_PADDING, each side */
#define BADGE_MIN    8.0      /* BADGE_TEXT_MIN_WIDTH */
#define BADGE_GAP    17.0
#define BADGE_MARGIN 15.666
#define MUTE_SLOT    18.0     /* 6 + list_mute's 12 */
#define CHECK_W      14.0     /* list_check, list_halfcheck: 14 x 12 */
#define REPLIES_ID   G_GINT64_CONSTANT (1271266957)

struct _VgChatRow {
  GtkWidget      parent;
  VgChat        *chat;
  VgMessage     *message;     /* a search's result: this message instead of the last one, and no badges */
  int            list;
  gulong         changed_id;
  PangoLayout   *title, *time, *preview, *badge, *initials;
  GdkTexture    *avatar;
  VgMediaHandle *avatar_handle;
  int            avatar_file;
  VibeosRipple   ripple;
  int            spacer;      /* a spacer's height (no chat), else 0 */
  gboolean       action_text; /* the preview is media, a service line or typing: chats_actionMessage */
  /* a swipe on it (vg_chat_row_set_swipe): the row's offset (<= 0) over what it does */
  double         swipe;
  VgChatRowSwipe look;
  char          *swipe_icon;
  VgTgLottie    *swipe_lottie;
  gboolean       swipe_played, past;
  double         reveal, corners, bounce;
  VgTgAnim      *reveal_anim, *corner_anim, *bounce_anim, *settle_anim;
  VgChatRowSettled settled;
  gpointer       settled_data;
  /* pulled out while hidden (vg_chat_row_set_pull): the dp showing (< 0: not), past the snap, the drawing's fade */
  double         pull, out;
  gboolean       release;
  double         swap, arrow, accent_in, accent_out;   /* PullForegroundDrawable's textSwapping, arrowRotate,
                                                        * accentReval(Out) progresses */
  VgTgAnim      *swap_anim, *arrow_anim, *accent_anim;
  PangoLayout   *pull_text, *release_text;
};

G_DEFINE_FINAL_TYPE (VgChatRow, vg_chat_row, GTK_TYPE_WIDGET)

static GList *rows;           /* the rows alive, for the current chat's mark and users' statuses */
static void swipe_clear (VgChatRow *self);
static gint64 current_chat;
static VgTgLottie *archive_icon;

static void
set_fonts (VgChatRow *self)
{
  /* 13.x draws the "three-line" paints in both forms: the name 16 Medium, the preview 15 */
  vg_draw_layout_font (self->title, 16, 500);
  vg_draw_layout_font (self->time, 12, 400);
  vg_draw_layout_font (self->preview, 15, 400);
  vg_draw_layout_font (self->badge, 13, 500);
  /* AvatarDrawable: 18 dp scaled by the size over 50 */
  vg_draw_layout_font (self->initials, 18 * AVATAR / 50, 500);
}

static void
ensure_layouts (VgChatRow *self)
{
  if (self->title)
    return;
  self->title = vg_draw_layout (GTK_WIDGET (self), 16, 500);
  self->time = vg_draw_layout (GTK_WIDGET (self), 12, 400);
  self->preview = vg_draw_layout (GTK_WIDGET (self), 15, 400);
  self->badge = vg_draw_layout (GTK_WIDGET (self), 13, 500);
  self->initials = vg_draw_layout (GTK_WIDGET (self), 18, 500);
  set_fonts (self);
  pango_layout_set_ellipsize (self->title, PANGO_ELLIPSIZE_END);
  pango_layout_set_single_paragraph_mode (self->title, TRUE);
  pango_layout_set_ellipsize (self->preview, PANGO_ELLIPSIZE_END);
  pango_layout_set_single_paragraph_mode (self->preview, TRUE);
}

static void
fonts_changed (VgChatRow *self)
{
  if (!self->title)
    return;
  set_fonts (self);
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

static gboolean
is_locked (VgChat *chat)
{
  return chat->id && vg_lock_is_locked (vg_app ()->lock, chat->id) && vg_lock_has_pin (vg_app ()->lock);
}

static gboolean
is_saved (VgChat *chat)
{
  return chat->id && chat->kind == VG_CHAT_PRIVATE && chat->id == vg_store_get_my_id (vg_app ()->store);
}

static const VgUserData *
user_of (VgChat *chat)
{
  return chat->kind == VG_CHAT_PRIVATE || chat->kind == VG_CHAT_SECRET
         ? vg_store_get_user (vg_app ()->store, chat->type_id) : NULL;
}

/* the colour index of the peer: Telegram's id of the user, group or channel */
static gint64
peer_id (VgChat *chat)
{
  return chat->type_id ? chat->type_id : ABS (chat->id);
}

static PangoAttribute *
foreground (VgTgKey key, guint start, guint end)
{
  GdkRGBA c = vg_tg_color (key);
  PangoAttribute *fg = pango_attr_foreground_new (c.red * 65535, c.green * 65535, c.blue * 65535);

  fg->start_index = start;
  fg->end_index = end;
  return fg;
}

/* the preview with Telegram's prefix ("Name: ", "You: ") before it, in one layout: the prefix in chats_nameMessage */
static void
set_preview (VgChatRow *self, const char *prefix, const char *text, gboolean action)
{
  g_autofree char *line = NULL;
  char *p;

  /* cut to 150 characters, new lines as spaces (DialogCell: two-line) */
  line = g_strdup_printf ("%s%s", prefix ? prefix : "", text ? text : "");
  for (p = line; *p; p++)
    if (*p == '\n' || *p == '\r')
      *p = ' ';
  if (g_utf8_strlen (line, -1) > 150)
    *g_utf8_offset_to_pointer (line, 150) = '\0';
  self->action_text = action;
  pango_layout_set_text (self->preview, line, -1);
  if (prefix && *prefix)
    {
      PangoAttrList *attrs = pango_attr_list_new ();

      pango_attr_list_insert (attrs, foreground (VG_TG_CHATS_NAME_MESSAGE, 0, MIN (strlen (prefix), strlen (line))));
      pango_layout_set_attributes (self->preview, attrs);
      pango_attr_list_unref (attrs);
    }
}

/* the archive's row: the archived chats' names, the unread ones bold in chats_nameArchived (DialogCell 1165-1222) */
static void
set_archive_preview (VgChatRow *self, VgChat *chat)
{
  GPtrArray *names = g_object_get_data (G_OBJECT (chat), "vg-archive-names");
  GString *text = g_string_new (NULL);
  PangoAttrList *attrs = pango_attr_list_new ();

  for (guint i = 0; names && i < names->len && text->len < 150; i++)
    {
      const char *name = names->pdata[i];   /* '1' or '0' (unread), then the title */
      guint start;

      if (i)
        g_string_append (text, ", ");
      start = text->len;
      g_string_append (text, name + 1);
      if (name[0] == '1')
        {
          PangoAttribute *bold = pango_attr_weight_new (vibeos_font_weight (500));

          bold->start_index = start;
          bold->end_index = text->len;
          pango_attr_list_insert (attrs, bold);
          pango_attr_list_insert (attrs, foreground (VG_TG_CHATS_NAME_ARCHIVED, start, text->len));
        }
    }
  self->action_text = FALSE;
  pango_layout_set_text (self->preview, text->str, -1);
  pango_layout_set_attributes (self->preview, attrs);
  pango_attr_list_unref (attrs);
  g_string_free (text, TRUE);
}

/* the texts of the chat, set again */
static void
update (VgChatRow *self)
{
  VgChat *chat = self->chat;
  VgStore *store = vg_app ()->store;
  const VgUserData *user;
  g_autofree char *action = NULL, *prefix = NULL, *initials = NULL;
  gint64 today = g_get_real_time () / G_USEC_PER_SEC / 86400;
  const char *title;

  ensure_layouts (self);
  pango_layout_set_attributes (self->preview, NULL);
  if (!chat)
    return;
  user = user_of (chat);
  /* Telegram's names for the special chats */
  if (!chat->id)
    title = _("Archived Chats");
  else if (is_saved (chat))
    title = _("Saved Messages");
  else if (chat->kind == VG_CHAT_PRIVATE && chat->type_id == REPLIES_ID)
    title = _("Replies");
  else if (user && user->deleted)
    title = _("Deleted Account");
  else
    title = chat->title;
  pango_layout_set_text (self->title, title, -1);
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
    pango_layout_set_text (self->time, chat->id && chat->last_message && chat->time_text ? chat->time_text : "", -1);

  if (!chat->id)
    {
      set_archive_preview (self, chat);
      goto badge;
    }
  action = !self->message ? vg_format_action (store, chat) : NULL;
  if (action)
    set_preview (self, NULL, action, TRUE);
  else if (is_locked (chat))
    set_preview (self, NULL, _("Locked chat"), TRUE);
  else
    {
      VgMessage *m = self->message ? self->message : chat->last_message;
      g_autofree char *text = NULL;
      const char *shown;
      gboolean media;

      if (self->message)
        shown = text = vg_format_preview (store, m);
      else
        {
          if (!chat->preview_text)
            chat->preview_text = vg_format_preview (store, m);
          shown = chat->preview_text;
        }
      /* "You: " for what the user sent, a group's sender's first name (DialogCell 1857-1883, 5958) */
      if (m && m->kind != VG_CONTENT_SERVICE && !is_saved (chat))
        {
          if (m->outgoing && chat->kind != VG_CHAT_CHANNEL)
            prefix = g_strdup_printf ("%s: ", _("You"));
          else if (chat->kind == VG_CHAT_GROUP || chat->kind == VG_CHAT_SUPERGROUP)
            {
              g_autofree char *name = vg_store_sender_name (store, m, FALSE);

              if (*name)
                prefix = g_strdup_printf ("%s: ", name);
            }
        }
      /* media without a caption and service lines say what they are, in chats_actionMessage */
      media = m && (m->kind == VG_CONTENT_SERVICE || (m->kind != VG_CONTENT_TEXT && !(m->text.text && *m->text.text)));
      set_preview (self, prefix, shown, media);
    }

badge:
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
  if (!chat->photo.id || is_saved (chat))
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
  if (self->spacer)
    {
      self->spacer = 0;
      gtk_widget_queue_resize (GTK_WIDGET (self));
    }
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
vg_chat_row_bind_spacer (VgChatRow *self, int height)
{
  vg_chat_row_unbind (self);
  if (self->spacer != height)
    {
      self->spacer = height;
      gtk_widget_queue_resize (GTK_WIDGET (self));
    }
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
  /* recycled for another chat: no swipe on it */
  swipe_clear (self);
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

/* a user's status changed: the online dots of their rows */
static void
on_user_changed (VgStore *store, gint64 id, gpointer data)
{
  for (GList *l = rows; l; l = l->next)
    {
      VgChatRow *row = l->data;

      if (row->chat && (row->chat->kind == VG_CHAT_PRIVATE || row->chat->kind == VG_CHAT_SECRET) &&
          row->chat->type_id == id)
        {
          update (row);
          gtk_widget_queue_draw (l->data);
        }
    }
}

/* ---- drawing ---- */

static void
vg_chat_row_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                     int *minimum_baseline, int *natural_baseline)
{
  VgChatRow *self = VG_CHAT_ROW (widget);

  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    *minimum = *natural = self->spacer ? 0 : (int) NAME_X + 80;
  else if (self->pull >= 0)
    *minimum = *natural = (int) ceil (self->pull);
  else
    /* DialogCell's dp(70) + 1 px: the pixel is a third of a dp here and left out */
    *minimum = *natural = self->spacer ? self->spacer : VG_CHAT_ROW_HEIGHT;
}

static double
layout_height (PangoLayout *layout)
{
  PangoRectangle logical;

  pango_layout_get_extents (layout, NULL, &logical);
  return (double) logical.height / PANGO_SCALE;
}

static double
layout_width (PangoLayout *layout)
{
  PangoRectangle logical;

  pango_layout_get_extents (layout, NULL, &logical);
  return ceil ((double) logical.width / PANGO_SCALE);
}

/* AvatarDrawable: the picture, else the blurred mini one, else the initials on the peer's gradient (top to bottom) */
static void
draw_avatar (VgChatRow *self, GtkSnapshot *snapshot, GtkWidget *widget)
{
  VgChat *chat = self->chat;
  const VgUserData *user = user_of (chat);
  GdkTexture *mini = self->avatar ? NULL : vg_media_mini (vg_app ()->media, chat->photo_mini);
  graphene_rect_t box = GRAPHENE_RECT_INIT (AVATAR_X, AVATAR_Y, AVATAR, AVATAR);
  GdkRGBA top, bottom, text = vg_tg_color (VG_TG_AVATAR_TEXT);
  const char *icon = NULL;
  double icon_size = 28;
  GskRoundedRect circle;

  if (!chat->id)
    {
      /* the archive: its Lottie (chats_archiveavatar, 36 dp) on avatar_backgroundArchived */
      GdkRGBA fill = vg_tg_color (VG_TG_AVATAR_BACKGROUND_ARCHIVED);

      vg_draw_rect (snapshot, AVATAR_X, AVATAR_Y, AVATAR, AVATAR, AVATAR / 2, &fill);
      if (!archive_icon)
        {
          archive_icon = vg_tg_lottie_new_from_resource ("/vibeos/VibeGram/tg/lottie/chats_archiveavatar.json", 36);
          if (archive_icon)
            {
              vg_tg_lottie_set_symbolic (archive_icon, TRUE);
              vg_tg_lottie_set_frame (archive_icon, vg_tg_lottie_get_n_frames (archive_icon) - 1);
            }
        }
      if (archive_icon)
        {
          gtk_snapshot_save (snapshot);
          gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (AVATAR_X + (AVATAR - 36) / 2,
                                                                  AVATAR_Y + (AVATAR - 36) / 2));
          gtk_symbolic_paintable_snapshot_symbolic (GTK_SYMBOLIC_PAINTABLE (archive_icon), snapshot, 36, 36, &text, 1);
          gtk_snapshot_restore (snapshot);
        }
      return;
    }
  if (is_saved (chat) || (chat->kind == VG_CHAT_PRIVATE && chat->type_id == REPLIES_ID))
    {
      top = vg_tg_color (VG_TG_AVATAR_BACKGROUND_SAVED);
      bottom = vg_tg_color (VG_TG_AVATAR_BACKGROUND2_SAVED);
      icon = is_saved (chat) ? "chats_saved" : "chats_replies";
    }
  else if (self->avatar || mini)
    {
      vg_draw_picture (snapshot, self->avatar ? self->avatar : mini, AVATAR_X, AVATAR_Y, AVATAR, AVATAR, AVATAR / 2);
      return;
    }
  else
    {
      top = vg_tg_color (vg_tg_avatar_key (peer_id (chat), FALSE));
      bottom = vg_tg_color (vg_tg_avatar_key (peer_id (chat), TRUE));
      if (user && user->deleted)
        icon = "ghost", icon_size = 32;
    }
  gsk_rounded_rect_init_from_rect (&circle, &box, AVATAR / 2);
  gtk_snapshot_push_rounded_clip (snapshot, &circle);
  gtk_snapshot_append_linear_gradient (snapshot, &box, &GRAPHENE_POINT_INIT (0, AVATAR_Y),
                                       &GRAPHENE_POINT_INIT (0, AVATAR_Y + AVATAR),
                                       (GskColorStop[]) { { 0, top }, { 1, bottom } }, 2);
  gtk_snapshot_pop (snapshot);
  if (icon)
    vg_tg_icon_snapshot (snapshot, widget, icon, AVATAR_X + (AVATAR - icon_size) / 2,
                         AVATAR_Y + (AVATAR - icon_size) / 2, icon_size, &text);
  else
    vg_draw_text (snapshot, self->initials, AVATAR_X + (AVATAR - layout_width (self->initials)) / 2,
                  AVATAR_Y + (AVATAR - layout_height (self->initials)) / 2, &text);
}

/* MsgClockDrawable (not in the checkout): a 12 dp clock, its hands at twelve and three */
static void
draw_clock (GtkSnapshot *snapshot, double x, double y, const GdkRGBA *color)
{
  GskPathBuilder *builder = gsk_path_builder_new ();
  GskStroke *stroke = gsk_stroke_new (1);
  GskPath *path;

  gsk_path_builder_add_circle (builder, &GRAPHENE_POINT_INIT (x + 6, y + 6), 5.5);
  gsk_path_builder_move_to (builder, x + 6, y + 2.5);
  gsk_path_builder_line_to (builder, x + 6, y + 6);
  gsk_path_builder_line_to (builder, x + 8.5, y + 6);
  path = gsk_path_builder_free_to_path (builder);
  gsk_stroke_set_line_cap (stroke, GSK_LINE_CAP_ROUND);
  gtk_snapshot_append_stroke (snapshot, path, stroke, color);
  gsk_path_unref (path);
  gsk_stroke_free (stroke);
}

static void draw_row (GtkWidget *widget, GtkSnapshot *snapshot);

/* ---- a swipe (DialogCell 3911-4171): what it does on the right, under the row moved left ---- */

#define SWIPE_ICON_END   43.0   /* the icon's centre from the right */
#define SWIPE_ICON       36.0
#define SWIPE_THRESHOLD  0.45   /* of the width */
#define SWIPE_LOTTIE_AT  43.0   /* the icon plays once the row has gone this far */

static void
on_reveal (VgTgAnim *anim, double value, gpointer data)
{
  VG_CHAT_ROW (data)->reveal = value;
  gtk_widget_queue_draw (data);
}

static void
on_corners (VgTgAnim *anim, double value, gpointer data)
{
  VG_CHAT_ROW (data)->corners = value;
  gtk_widget_queue_draw (data);
}

static void
on_bounce (VgTgAnim *anim, double value, gpointer data)
{
  VG_CHAT_ROW (data)->bounce = value;
  gtk_widget_queue_draw (data);
}

static void
draw_swipe (VgChatRow *self, GtkSnapshot *snapshot, double width, double height)
{
  GtkWidget *widget = GTK_WIDGET (self);
  GdkRGBA back = vg_tg_color (self->look.back), reveal = vg_tg_color (self->look.reveal);
  GdkRGBA text = vg_tg_color (VG_TG_CHATS_ARCHIVE_TEXT);
  double left = width + self->swipe - 8, cx = width - SWIPE_ICON_END, top = (height - 52) / 2;
  double s = 1 + (self->bounce > 0 && self->bounce < 1 ? vg_tg_curve (VG_TG_BOUNCE, self->bounce) - self->bounce : 0);
  graphene_rect_t area = GRAPHENE_RECT_INIT (left, 0, width - left, height);
  PangoLayout *label;
  int lw, lh;

  gtk_snapshot_push_clip (snapshot, &area);
  gtk_snapshot_append_color (snapshot, &back, &area);
  /* past the threshold: the other colour grows from the icon (300 ms, accelerating) */
  if (self->reveal > 0)
    {
      double far = hypot (MAX (cx - left, width - cx), MAX (top + SWIPE_ICON / 2, height - top - SWIPE_ICON / 2));
      double r = far * vg_tg_curve (VG_TG_ACCELERATE, self->reveal);

      vg_draw_rect (snapshot, cx - r, top + SWIPE_ICON / 2 - r, 2 * r, 2 * r, r, &reveal);
    }
  if (self->swipe_lottie)
    {
      gtk_snapshot_save (snapshot);
      gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (cx, top + SWIPE_ICON / 2));
      gtk_snapshot_scale (snapshot, s, s);
      gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (-SWIPE_ICON / 2, -SWIPE_ICON / 2));
      gdk_paintable_snapshot (GDK_PAINTABLE (self->swipe_lottie), snapshot, SWIPE_ICON, SWIPE_ICON);
      gtk_snapshot_restore (snapshot);
    }
  /* the label under it: 13 bold, or 11 when it does not fit in 80 dp */
  label = vg_draw_layout (widget, 13, 700);
  pango_layout_set_text (label, self->look.label ? self->look.label : "", -1);
  vg_draw_size (label, &lw, &lh);
  if (lw > 80)
    {
      vg_draw_layout_font (label, 11, 700);
      vg_draw_size (label, &lw, &lh);
    }
  vg_draw_text (snapshot, label, cx - lw / 2.0, top + 36 + (lw > 82 ? -4 : 0), &text);
  g_object_unref (label);
  gtk_snapshot_pop (snapshot);
}

/* ---- pulled out while hidden (PullForegroundDrawable.draw, 230-430) ---- */

#define PULL_START   28.0     /* startPadding */
#define PULL_MARGIN  8.0      /* smallMargin */
#define PULL_RADIUS  9.0
#define PULL_DIAM    18.0

static void
on_swap (VgTgAnim *anim, double value, gpointer data)
{
  VG_CHAT_ROW (data)->swap = value;
  gtk_widget_queue_draw (data);
}

static void
on_arrow (VgTgAnim *anim, double value, gpointer data)
{
  VG_CHAT_ROW (data)->arrow = value;
  gtk_widget_queue_draw (data);
}

static void
on_accent (VgTgAnim *anim, double value, gpointer data)
{
  VgChatRow *self = data;

  if (self->release)
    self->accent_in = value;
  else
    self->accent_out = value;
  gtk_widget_queue_draw (data);
}

/* ArrowDrawable: an arrow up in an 18 dp square (its triangle and its shaft) */
static void
draw_pull_arrow (GtkSnapshot *snapshot, double cx, double cy, double turn, const GdkRGBA *color)
{
  GskPathBuilder *b = gsk_path_builder_new ();
  g_autoptr (GskPath) path = NULL;

  gtk_snapshot_save (snapshot);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (cx, cy));
  gtk_snapshot_rotate (snapshot, 180 * turn);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (-PULL_RADIUS, -PULL_RADIUS));
  gsk_path_builder_move_to (b, 9, 4.98);
  gsk_path_builder_line_to (b, 4.95, 9);
  gsk_path_builder_line_to (b, 18 - 4.95, 9);
  gsk_path_builder_close (b);
  gsk_path_builder_add_rect (b, &GRAPHENE_RECT_INIT (7.56, 8, 18 - 2 * 7.56, 3.1));
  path = gsk_path_builder_free_to_path (b);
  gtk_snapshot_append_fill (snapshot, path, GSK_FILL_RULE_WINDING, color);
  {
    /* FILL_AND_STROKE, 1 dp, round joins */
    GskStroke *stroke = gsk_stroke_new (1);

    gsk_stroke_set_line_join (stroke, GSK_LINE_JOIN_ROUND);
    gtk_snapshot_append_stroke (snapshot, path, stroke, color);
    gsk_stroke_free (stroke);
  }
  gtk_snapshot_restore (snapshot);
}

static void
draw_pull_circle (GtkSnapshot *snapshot, double cx, double cy, double r, const GdkRGBA *color,
                  const graphene_rect_t *area)
{
  GskRoundedRect circle;

  if (r <= 0)
    return;
  gsk_rounded_rect_init_from_rect (&circle, &GRAPHENE_RECT_INIT (cx - r, cy - r, 2 * r, 2 * r), r);
  gtk_snapshot_push_clip (snapshot, area);
  gtk_snapshot_push_rounded_clip (snapshot, &circle);
  gtk_snapshot_append_color (snapshot, color, &circle.bounds);
  gtk_snapshot_pop (snapshot);
  gtk_snapshot_pop (snapshot);
}

static void
draw_pull_text (GtkSnapshot *snapshot, PangoLayout *layout, double cx, double bottom, double scale, double sy,
                double alpha, const GdkRGBA *white)
{
  int lw, lh;
  GdkRGBA c = *white;

  if (alpha <= 0.004)
    return;
  pango_layout_get_pixel_size (layout, &lw, &lh);
  c.alpha *= alpha;
  gtk_snapshot_save (snapshot);
  if (scale != 1)
    {
      gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (cx, sy));
      gtk_snapshot_scale (snapshot, scale, scale);
      gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (-cx, -sy));
    }
  vg_draw_text (snapshot, layout, cx - lw / 2.0, bottom - lh, &c);
  gtk_snapshot_restore (snapshot);
}

static void
draw_pull (VgChatRow *self, GtkSnapshot *snapshot, double width, double height)
{
  GdkRGBA back = vg_tg_color (VG_TG_CHATS_ARCHIVE_PULL_DOWN_BACKGROUND);
  GdkRGBA accent = vg_tg_color (VG_TG_AVATAR_BACKGROUND_ARCHIVED_HIDDEN);
  GdkRGBA white = { 1, 1, 1, 1 }, track = { 1, 1, 1, 0.4 };
  graphene_rect_t area = GRAPHENE_RECT_INIT (0, 0, width, height);
  double cx = PULL_START + PULL_RADIUS, cy = height - PULL_MARGIN - PULL_RADIUS;
  double room = PULL_DIAM + 2 * PULL_MARGIN, start = height > room ? 1 : height / room;
  double text_y = height - room / 2 + 6, text_cx = width / 2;
  double turn = 1 - MAX (0, 1 - self->arrow);

  /* the colours: the one going over the other grows from the arrow's circle */
  if (self->release)
    {
      draw_pull_circle (snapshot, cx, cy, width * self->accent_out, &back, &area);
      draw_pull_circle (snapshot, cx, cy, width * self->accent_in, &accent, &area);
    }
  else
    {
      if (self->accent_in > self->accent_out)
        draw_pull_circle (snapshot, cx, cy, width * self->accent_in, &accent, &area);
      draw_pull_circle (snapshot, cx, cy, width * self->accent_out, &back, &area);
    }
  /* the track the circle came down */
  if (height > room)
    {
      GskRoundedRect r;

      gsk_rounded_rect_init_from_rect (&r, &GRAPHENE_RECT_INIT (PULL_START, PULL_MARGIN, PULL_DIAM,
                                                                height - 2 * PULL_MARGIN), PULL_RADIUS);
      gtk_snapshot_push_rounded_clip (snapshot, &r);
      gtk_snapshot_append_color (snapshot, &track, &r.bounds);
      gtk_snapshot_pop (snapshot);
    }
  {
    GdkRGBA c = white;

    c.alpha = start;
    draw_pull_circle (snapshot, cx, cy, PULL_RADIUS, &c, &area);
    draw_pull_arrow (snapshot, cx, cy, turn, self->release ? &accent : &back);
  }
  /* the two texts swapping: the pull one rises in as it shrinks out, the release one drops in */
  if (self->swap > 0 && self->swap < 1)
    {
      draw_pull_text (snapshot, self->pull_text, text_cx, text_y + 8 * (1 - self->swap), 0.8 + 0.2 * self->swap,
                      text_y + 16 * (1 - self->swap), self->swap * start, &white);
      draw_pull_text (snapshot, self->release_text, text_cx, text_y + 8 * self->swap, 0.9 + 0.1 * (1 - self->swap),
                      text_y - 8 * self->swap, (1 - self->swap) * start, &white);
    }
  else if (self->swap >= 1)
    draw_pull_text (snapshot, self->pull_text, text_cx, text_y, 1, 0, start, &white);
  else
    draw_pull_text (snapshot, self->release_text, text_cx, text_y + 0, 1, 0, start, &white);
}

static void
ensure_pull_layouts (VgChatRow *self, double width)
{
  if (!self->pull_text)
    {
      self->pull_text = vg_draw_layout (GTK_WIDGET (self), 16, 500);
      self->release_text = vg_draw_layout (GTK_WIDGET (self), 16, 500);
      pango_layout_set_text (self->pull_text, _("Swipe down for archive"), -1);
      pango_layout_set_text (self->release_text, _("Release for archive"), -1);
      pango_layout_set_ellipsize (self->pull_text, PANGO_ELLIPSIZE_END);
      pango_layout_set_ellipsize (self->release_text, PANGO_ELLIPSIZE_END);
    }
  /* checkTextLayouts: the width less four starts and 16 dp */
  pango_layout_set_width (self->pull_text, (int) (MAX (40, width - 4 * PULL_START - 16) * PANGO_SCALE));
  pango_layout_set_width (self->release_text, (int) (MAX (40, width - 4 * PULL_START - 16) * PANGO_SCALE));
}

static void
snapshot_pulled (VgChatRow *self, GtkSnapshot *snapshot, double width, double height)
{
  /* the row under it, its foot showing */
  if (self->out > 0)
    {
      gtk_snapshot_push_clip (snapshot, &GRAPHENE_RECT_INIT (0, 0, width, height));
      gtk_snapshot_save (snapshot);
      gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (0, height - VG_CHAT_ROW_HEIGHT));
      draw_row (GTK_WIDGET (self), snapshot);
      gtk_snapshot_restore (snapshot);
      gtk_snapshot_pop (snapshot);
    }
  if (self->out < 1 && height > 0)
    {
      ensure_pull_layouts (self, width);
      gtk_snapshot_push_clip (snapshot, &GRAPHENE_RECT_INIT (0, 0, width, height));
      gtk_snapshot_push_opacity (snapshot, 1 - self->out);
      draw_pull (self, snapshot, width, height);
      gtk_snapshot_pop (snapshot);
      gtk_snapshot_pop (snapshot);
    }
}

void
vg_chat_row_set_pull (VgChatRow *self, double shown, gboolean release, double out)
{
  gboolean was = self->pull >= 0;

  g_return_if_fail (VG_IS_CHAT_ROW (self));
  if (shown < 0)
    {
      if (!was)
        return;
      self->pull = -1;
      self->release = FALSE;
      gtk_widget_queue_resize (GTK_WIDGET (self));
      return;
    }
  if (!self->swap_anim)
    {
      self->swap_anim = vg_tg_anim_new (GTK_WIDGET (self), on_swap, self);
      self->arrow_anim = vg_tg_anim_new (GTK_WIDGET (self), on_arrow, self);
      self->accent_anim = vg_tg_anim_new (GTK_WIDGET (self), on_accent, self);
    }
  if (!was)
    {
      /* a fresh pull: the pull text, the arrow down, the background's colour (the fields' first values) */
      self->release = FALSE;
      self->swap = self->arrow = self->accent_in = self->accent_out = 1;
      vg_tg_anim_stop (self->swap_anim);
      vg_tg_anim_stop (self->arrow_anim);
      vg_tg_anim_stop (self->accent_anim);
    }
  if (release != self->release)
    {
      self->release = release;
      /* updateTextProgress: the texts swap over 170 ms (linear), the arrow turns over 250 ms (EASE_BOTH); colorize:
       * the other colour grows over 230 ms (accelerate) */
      vg_tg_anim_start (self->swap_anim, self->swap, release ? 0 : 1, 170, 0, VG_TG_LINEAR);
      vg_tg_anim_start (self->arrow_anim, self->arrow, release ? 0 : 1, 250, 0, VG_TG_EASE_BOTH);
      if (release)
        self->accent_in = 0;
      else
        self->accent_out = 0;
      vg_tg_anim_start (self->accent_anim, 0, 1, 230, 0, VG_TG_ACCELERATE);
    }
  if (shown != self->pull || out != self->out)
    {
      gboolean resize = ceil (shown) != ceil (self->pull);

      self->pull = shown;
      self->out = out;
      if (resize)
        gtk_widget_queue_resize (GTK_WIDGET (self));
      gtk_widget_queue_draw (GTK_WIDGET (self));
    }
}

static void
vg_chat_row_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VgChatRow *self = VG_CHAT_ROW (widget);
  double width = gtk_widget_get_width (widget), height = gtk_widget_get_height (widget);
  GdkRGBA white;
  GskRoundedRect round;

  if (self->pull >= 0 && self->swipe >= 0)
    {
      snapshot_pulled (self, snapshot, width, height);
      return;
    }
  if (self->swipe >= 0 && self->corners <= 0)
    {
      draw_row (widget, snapshot);
      return;
    }
  draw_swipe (self, snapshot, width, height);
  /* the row over it, moved, its corners rounding (8 dp, 150 ms) on its own background */
  white = vg_tg_color (VG_TG_WINDOW_BACKGROUND_WHITE);
  gtk_snapshot_save (snapshot);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (self->swipe, 0));
  gsk_rounded_rect_init_from_rect (&round, &GRAPHENE_RECT_INIT (0, 0, width, height), 8 * self->corners);
  gtk_snapshot_push_rounded_clip (snapshot, &round);
  gtk_snapshot_append_color (snapshot, &white, &round.bounds);
  draw_row (widget, snapshot);
  gtk_snapshot_pop (snapshot);
  gtk_snapshot_restore (snapshot);
}

static void
swipe_clear (VgChatRow *self)
{
  if (self->settle_anim)
    vg_tg_anim_stop (self->settle_anim);
  if (self->reveal_anim)
    vg_tg_anim_stop (self->reveal_anim);
  if (self->corner_anim)
    vg_tg_anim_stop (self->corner_anim);
  if (self->bounce_anim)
    vg_tg_anim_stop (self->bounce_anim);
  if (self->swipe_lottie)
    {
      vg_tg_lottie_stop (self->swipe_lottie);
      g_signal_handlers_disconnect_by_data (self->swipe_lottie, self);
    }
  g_clear_object (&self->swipe_lottie);
  g_clear_pointer (&self->swipe_icon, g_free);
  self->swipe = self->reveal = self->corners = self->bounce = 0;
  self->swipe_played = self->past = FALSE;
  /* a swipe that was going out: what it does is done all the same */
  if (self->settled)
    {
      VgChatRowSettled settled = self->settled;

      self->settled = NULL;
      settled (self, self->settled_data);
    }
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
vg_chat_row_set_swipe (VgChatRow *self, double offset, const VgChatRowSwipe *look)
{
  double width = gtk_widget_get_width (GTK_WIDGET (self));
  gboolean past;

  g_return_if_fail (VG_IS_CHAT_ROW (self));
  offset = CLAMP (offset, -width, 0);
  if (look)
    {
      self->look = *look;
      if (!self->swipe_icon || g_strcmp0 (self->swipe_icon, look->icon) != 0)
        {
          g_autofree char *path = g_strdup_printf ("/vibeos/VibeGram/tg/lottie/%s.json", look->icon);

          if (self->swipe_lottie)
            g_signal_handlers_disconnect_by_data (self->swipe_lottie, self);
          g_clear_object (&self->swipe_lottie);
          g_free (self->swipe_icon);
          self->swipe_icon = g_strdup (look->icon);
          self->swipe_lottie = vg_tg_lottie_new_from_resource (path, SWIPE_ICON);
          if (self->swipe_lottie)
            g_signal_connect_object (self->swipe_lottie, "invalidate-contents", G_CALLBACK (gtk_widget_queue_draw),
                                     self, G_CONNECT_SWAPPED);
          self->swipe_played = FALSE;
        }
    }
  if (!self->corner_anim)
    {
      self->corner_anim = vg_tg_anim_new (GTK_WIDGET (self), on_corners, self);
      self->reveal_anim = vg_tg_anim_new (GTK_WIDGET (self), on_reveal, self);
      self->bounce_anim = vg_tg_anim_new (GTK_WIDGET (self), on_bounce, self);
    }
  if (offset < 0 && self->swipe >= 0)
    vg_tg_anim_start (self->corner_anim, self->corners, 1, 150, 0, VG_TG_LINEAR);
  else if (offset >= 0 && self->swipe < 0)
    vg_tg_anim_start (self->corner_anim, self->corners, 0, 150, 0, VG_TG_LINEAR);
  self->swipe = offset;
  /* the icon plays once it shows */
  if (self->swipe_lottie && !self->swipe_played && -offset > SWIPE_LOTTIE_AT)
    {
      self->swipe_played = TRUE;
      vg_tg_lottie_play (self->swipe_lottie, GTK_WIDGET (self), 0, (int) vg_tg_lottie_get_n_frames (self->swipe_lottie) - 1,
                         FALSE);
    }
  past = width > 0 && -offset >= width * SWIPE_THRESHOLD;
  if (past != self->past)
    {
      self->past = past;
      vg_tg_anim_start (self->reveal_anim, self->reveal, past ? 1 : 0, (guint) (300 * (past ? 1 - self->reveal
                                                                                       : self->reveal)), 0,
                        VG_TG_LINEAR);
      if (past)
        vg_tg_anim_start (self->bounce_anim, 0, 1, 170, 0, VG_TG_LINEAR);
    }
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

double
vg_chat_row_get_swipe (VgChatRow *self)
{
  g_return_val_if_fail (VG_IS_CHAT_ROW (self), 0);
  return self->swipe;
}

gboolean
vg_chat_row_is_swiped_past (VgChatRow *self)
{
  g_return_val_if_fail (VG_IS_CHAT_ROW (self), FALSE);
  return self->past;
}

static void
on_settle (VgTgAnim *anim, double value, gpointer data)
{
  VgChatRow *self = data;

  vg_chat_row_set_swipe (self, value, NULL);
  if (fabs (value - vg_tg_anim_get_to (anim)) < 0.01 && self->settled)
    {
      VgChatRowSettled settled = self->settled;

      self->settled = NULL;
      settled (self, self->settled_data);
    }
}

void
vg_chat_row_settle_swipe (VgChatRow *self, double to, VgChatRowSettled settled, gpointer data)
{
  g_return_if_fail (VG_IS_CHAT_ROW (self));
  if (!self->settle_anim)
    self->settle_anim = vg_tg_anim_new (GTK_WIDGET (self), on_settle, self);
  self->settled = settled;
  self->settled_data = data;
  /* ItemTouchHelper's recover and swipe-out: 200 ms */
  vg_tg_anim_start (self->settle_anim, self->swipe, to, 200, 0, VG_TG_DECELERATE);
}

static void
draw_row (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VgChatRow *self = VG_CHAT_ROW (widget);
  VgChat *chat = self->chat;
  double width = gtk_widget_get_width (widget), height = gtk_widget_get_height (widget);
  gboolean archive, muted, locked, unread, pinned, sent, read, clock, error, secret, mention, show_badges;
  double time_w, time_left, name_left = NAME_X, name_w, message_w, count_w = 0, x;
  const VgUserData *user;
  GdkRGBA color;

  if (!chat)
    return;
  ensure_layouts (self);
  archive = !chat->id;
  show_badges = !self->message;
  muted = archive || vg_chat_is_muted (chat);
  locked = is_locked (chat);
  unread = show_badges && (chat->unread_count > 0 || chat->marked_unread);
  mention = show_badges && !archive && chat->unread_mentions > 0;
  {
    const VgPosition *pos = archive || !show_badges ? NULL : vg_chat_get_position (chat, self->list);

    pinned = pos && pos->pinned;
  }
  secret = chat->kind == VG_CHAT_SECRET;
  user = user_of (chat);
  {
    VgMessage *m = self->message ? self->message : chat->last_message;

    /* the ticks: only on what the user sent, not in Saved Messages or the archive's row */
    sent = !archive && !locked && m && m->outgoing && !is_saved (chat) && m->kind != VG_CONTENT_SERVICE;
    clock = sent && m->pending;
    error = sent && m->failed;
    read = sent && !clock && !error && m->id <= chat->last_read_outbox;
    sent = sent && !clock && !error;
  }

  /* the press (listSelector) and the chat open beside the list on a tablet */
  if (chat->id && chat->id == current_chat)
    {
      color = vg_tg_color (VG_TG_CHATS_TABLET_SELECTED_OVERLAY);
      gtk_snapshot_append_color (snapshot, &color, &GRAPHENE_RECT_INIT (0, 0, width, height));
    }
  if (vibeos_ripple_is_active (&self->ripple))
    {
      color = vg_tg_color (VG_TG_LIST_SELECTOR);
      gtk_snapshot_push_clip (snapshot, &GRAPHENE_RECT_INIT (0, 0, width, height));
      vibeos_ripple_snapshot (&self->ripple, snapshot, &GRAPHENE_RECT_INIT (0, 0, width, height), &color);
      gtk_snapshot_pop (snapshot);
    }

  draw_avatar (self, snapshot, widget);
  /* the online dot: users (not bots), r 5 in a r 7 ring of the background, at (avatar's right - 6, bottom - 8) */
  if (user && !user->bot && user->status == VG_STATUS_ONLINE && !is_saved (chat))
    {
      GdkRGBA ring = vg_tg_color (VG_TG_WINDOW_BACKGROUND_WHITE), dot = vg_tg_color (VG_TG_CHATS_ONLINE_CIRCLE);
      double cx = AVATAR_X + AVATAR - 6, cy = AVATAR_Y + AVATAR - 8;

      vg_draw_rect (snapshot, cx - 7, cy - 7, 14, 14, 7, &ring);
      vg_draw_rect (snapshot, cx - 5, cy - 5, 10, 10, 5, &dot);
    }

  /* the time, right-aligned at W - 15; 24 dp more for the pinned pill */
  time_w = pango_layout_get_text (self->time)[0] ? layout_width (self->time) : 0;
  {
    double tw = time_w + (pinned && time_w ? 24 : 0);

    time_left = width - TIME_END - tw;
    if (time_w)
      {
        VgTgKey key = !unread ? VG_TG_CHATS_DATE : muted ? VG_TG_CHATS_DATE_BOLD : VG_TG_TELEGRAM_COLOR_TEXT;
        double tx = time_left + (pinned ? 20 : 0), th = layout_height (self->time);

        vg_draw_layout_font (self->time, 12, unread ? 500 : 400);
        color = vg_tg_color (key);
        if (pinned)
          {
            GdkRGBA pill = color, pin = vg_tg_color (unread && !muted ? VG_TG_TELEGRAM_COLOR_TEXT
                                                                        : VG_TG_CHATS_PINNED_ICON);
            double py = TIME_TOP + th / 2 - 17 / 2.0;

            pill.alpha *= 27 / 255.0f;
            vg_draw_rect (snapshot, tx - 20, py, time_w + 26, 17, 17 / 2.0, &pill);
            vg_tg_icon_snapshot (snapshot, widget, "msg_pin_mini", tx - 16, py + (17 - 14) / 2.0, 14, &pin);
          }
        vg_draw_text (snapshot, self->time, tx, TIME_TOP, &color);
      }
    name_w = width - name_left - 22 - tw;
  }
  /* the ticks left of the time */
  if (clock)
    {
      color = vg_tg_color (VG_TG_CHATS_SENT_CLOCK);
      draw_clock (snapshot, time_left - 17, CHECK_TOP, &color);
      name_w -= 12 + 5;
    }
  else if (sent)
    {
      color = vg_tg_color (read ? VG_TG_CHATS_SENT_READ_CHECK : VG_TG_CHATS_SENT_CHECK);
      if (read)
        {
          vg_tg_icon_snapshot (snapshot, widget, "list_halfcheck", time_left - CHECK_W - 5, CHECK_TOP, 0, &color);
          vg_tg_icon_snapshot (snapshot, widget, "list_check", time_left - CHECK_W - 5 - 5.5, CHECK_TOP, 0, &color);
          name_w -= CHECK_W + 5 + CHECK_W - 8;
        }
      else
        {
          vg_tg_icon_snapshot (snapshot, widget, "list_check", time_left - CHECK_W - 5, CHECK_TOP, 0, &color);
          name_w -= CHECK_W + 5;
        }
    }

  /* the name, after a secret chat's lock; the mute (or VibeGram's own lock) after it */
  if (secret)
    {
      color = vg_tg_color (VG_TG_CHATS_SECRET_ICON);
      vg_tg_icon_snapshot (snapshot, widget, "list_secret", NAME_X, 16.5, 0, &color);
      name_left = NAME_X + 14;
      name_w -= 14;
    }
  if (muted && !archive)
    name_w -= MUTE_SLOT;
  if (locked)
    name_w -= MUTE_SLOT;
  pango_layout_set_width (self->title, MAX (1, (int) (name_w - 12)) * PANGO_SCALE);
  color = vg_tg_color (archive ? VG_TG_CHATS_NAME_ARCHIVED : secret ? VG_TG_CHATS_SECRET_NAME : VG_TG_CHATS_NAME);
  vg_draw_text (snapshot, self->title, name_left, NAME_TOP, &color);
  {
    double mute_x = name_left + layout_width (self->title) + 6;
    GdkRGBA icon = vg_tg_color (VG_TG_CHATS_MUTE_ICON);

    if (muted && !archive)
      {
        vg_tg_icon_snapshot (snapshot, widget, "list_mute", mute_x - 1, 17.5, 0, &icon);
        mute_x += MUTE_SLOT;
      }
    if (locked)
      vg_tg_icon_snapshot (snapshot, widget, "outline_header_lock_24", mute_x - 1, 16.5, 14, &icon);
  }

  /* the badges on the preview's line, right to left: the counter, the mention, (the error instead) */
  message_w = width - (72 + 20 - 12);
  x = width;
  if (error && show_badges)
    {
      GdkRGBA fill = vg_tg_color (VG_TG_CHATS_SENT_ERROR), on = vg_tg_color (VG_TG_CHATS_SENT_ERROR_ICON);
      double ex = width - 36.333;

      vg_draw_rect (snapshot, ex, COUNT_TOP, 20.666, 20.666, 10.5, &fill);
      vg_tg_icon_snapshot (snapshot, widget, "list_warning_sign", ex + 4.5, COUNT_TOP + 5, 0, &on);
      message_w -= 21 + 8;
    }
  else
    {
      if (unread)
        {
          double pill_w;
          GdkRGBA fill = vg_tg_color (muted ? VG_TG_CHATS_UNREAD_COUNTER_MUTED : VG_TG_CHATS_UNREAD_COUNTER);
          GdkRGBA on = vg_tg_color (VG_TG_CHATS_UNREAD_COUNTER_TEXT);

          count_w = MAX (BADGE_MIN, layout_width (self->badge));
          pill_w = count_w + 2 * BADGE_PAD;
          x = width - BADGE_MARGIN - pill_w;
          vg_draw_rect (snapshot, x, COUNT_TOP, pill_w, BADGE_SIZE, MIN (11.5, BADGE_SIZE / 2), &fill);
          vg_draw_text (snapshot, self->badge, x + BADGE_PAD + (count_w - layout_width (self->badge)) / 2,
                        COUNT_TOP + 3, &on);
          message_w -= count_w + BADGE_GAP;
        }
      if (mention)
        {
          double left = width - (BADGE_MIN + 2 * BADGE_PAD) - BADGE_MARGIN - (count_w ? count_w + BADGE_GAP : 0);

          color = vg_tg_color (VG_TG_CHATS_UNREAD_COUNTER);
          vg_tg_icon_snapshot (snapshot, widget, "filled_chatlist_mention", left + 10.333 - 12,
                               COUNT_TOP + 10.333 - 12, 24, &color);
          message_w -= BADGE_MIN + BADGE_GAP;
        }
    }

  /* the preview in chats_message (media and service lines, typing in chats_actionMessage; the archive's names in
   * chats_messageArchived); its prefix and the archive's unread names have their own colours (set_preview) */
  color = vg_tg_color (archive ? VG_TG_CHATS_MESSAGE_ARCHIVED
                       : self->action_text ? VG_TG_CHATS_ACTION_MESSAGE : VG_TG_CHATS_MESSAGE);
  pango_layout_set_width (self->preview, MAX (1, (int) (message_w - 12)) * PANGO_SCALE);
  vg_draw_text (snapshot, self->preview, MESSAGE_X, MESSAGE_TOP, &color);
}

/* ---- the object ---- */

/* the theme changed: the colours set in the preview's attributes too */
static void
restyle (VgChatRow *self)
{
  if (self->chat)
    update (self);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
on_pressed (GtkGestureClick *gesture, int n, double x, double y, VgChatRow *self)
{
  if (self->chat)
    vibeos_ripple_press (&self->ripple, x, y);
}

static void
on_released (VgChatRow *self)
{
  vibeos_ripple_release (&self->ripple);
}

static void
vg_chat_row_dispose (GObject *object)
{
  VgChatRow *self = VG_CHAT_ROW (object);

  vg_chat_row_unbind (self);
  swipe_clear (self);
  g_clear_pointer (&self->reveal_anim, vg_tg_anim_free);
  g_clear_pointer (&self->corner_anim, vg_tg_anim_free);
  g_clear_pointer (&self->bounce_anim, vg_tg_anim_free);
  g_clear_pointer (&self->settle_anim, vg_tg_anim_free);
  g_clear_pointer (&self->swap_anim, vg_tg_anim_free);
  g_clear_pointer (&self->arrow_anim, vg_tg_anim_free);
  g_clear_pointer (&self->accent_anim, vg_tg_anim_free);
  g_clear_object (&self->pull_text);
  g_clear_object (&self->release_text);
  vibeos_ripple_clear (&self->ripple);
  rows = g_list_remove (rows, self);
  g_signal_handlers_disconnect_by_data (vibeos_text_get_default (), self);
  g_clear_object (&self->title);
  g_clear_object (&self->time);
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
  static gboolean users_watched;

  if (!users_watched && vg_app ()->store)
    {
      users_watched = TRUE;
      g_signal_connect (vg_app ()->store, "user-changed", G_CALLBACK (on_user_changed), NULL);
    }
  rows = g_list_prepend (rows, self);
  self->pull = -1;
  vibeos_ripple_init (&self->ripple, GTK_WIDGET (self));
  g_signal_connect (click, "pressed", G_CALLBACK (on_pressed), self);
  g_signal_connect_swapped (click, "released", G_CALLBACK (on_released), self);
  g_signal_connect_swapped (click, "stopped", G_CALLBACK (on_released), self);
  g_signal_connect_swapped (click, "cancel", G_CALLBACK (on_released), self);
  gtk_event_controller_set_propagation_phase (GTK_EVENT_CONTROLLER (click), GTK_PHASE_CAPTURE);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (click));
  g_signal_connect_swapped (vibeos_text_get_default (), "changed", G_CALLBACK (fonts_changed), self);
  g_signal_connect_object (vibeos_theme_get_default (), "changed", G_CALLBACK (restyle), self, G_CONNECT_SWAPPED);
}

GtkWidget *
vg_chat_row_new (void)
{
  return g_object_new (VG_TYPE_CHAT_ROW, NULL);
}
