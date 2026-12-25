/* vg-chat-info: a chat's info page (vg-pages.h), opened by a tap on the chat's header: Telegram Android 13.4.6's
 * ProfileActivity for another user, a bot, a group or a channel, in the frame the account's own profile has
 * (vg-profile.h):
 *
 *   the header: the chat's picture, its name and status (online, last seen, its members or subscribers), and
 *   ProfileActionsView's buttons for the chat's kind (applyVisibleActions):
 *     a user's      Message, Mute or Unmute, Call and Video where calls can be made;
 *     a bot's       Message, Mute or Unmute, Share;
 *     a group's     Join, Mute or Unmute until the account is in it; then Message, Mute or Unmute, Leave;
 *     a channel's   Join, Mute or Unmute, Share until the account is in it; then Mute or Unmute, Discuss (with a
 *                   discussion group), Share, Leave;
 *   the rows in a card 6 dp under it (updateRowsIds):
 *     a user's      the number (Mobile; Unknown when hidden and nothing else is known), the bio (userInfoRow, Bio),
 *                   the @username (Username);
 *     a chat's      the description (channelInfoRow, Description, blank lines run together) and the public link
 *                   (t.me/NAME, Invite Link);
 *   a bio or description of four lines or more shows three and "more" until it is tapped (AboutLinkCell's fold);
 *   a tap on the number or the text opens its menu (Telegram Call, Copy), on the username copies it, on the link
 *   copies the link (https://t.me/NAME);
 *   the shared media, files and links, in tabs under the rows: searchChatMessages with a filter, a page at a time as
 *   the list scrolls to its end; a photo or video opens in the viewer (vg-viewer.h), a file opens or downloads as
 *   in the chat (vg-files.h), a link opens in the browser.
 *
 * Mute mutes for good and Unmute unmutes, each with its bulletin (createMuteBulletin; Telegram's Mute opens the
 * mute-for choices first); Leave asks first (createClearOrDeleteDialogAlert) and the page stays, with Join; Share
 * copies the link with what the chat says about itself, as Telegram's share text (VibeOS has no share sheet).
 *
 * Left out, as the hidden features are: the stories, gifts, voice chats and streams, Report and Stop, the ⋮ menu,
 * the photo gallery a pull opens, the members' list, the business rows and the birthday.
 *
 * What TDLib does not keep in its updates is asked for as the page opens: getUserFullInfo (the bio, the calls),
 * getSupergroup or getBasicGroup (the username and whether the account is a member), getSupergroupFullInfo or
 * getBasicGroupFullInfo (the description, the discussion group). The status follows the store's. */
#include "vg-pages.h"
#include "vg-profile.h"

#include "call/vg-call-ui.h"
#include "vg-avatar.h"
#include "vg-draw.h"
#include "vg-files.h"
#include "vg-format.h"
#include "vg-td.h"
#include "vg-tg-cells.h"
#include "vg-tg-item-options.h"
#include "vg-ui.h"
#include "vg-viewer.h"

#include <glib/gi18n.h>
#include <spongy-gtk.h>
#include <string.h>
#include <vibeos.h>

#define SHARED_PAGE   30          /* messages a search asks for at once */
#define TILE_MIN      100         /* dp: the narrowest media tile (three to a phone's row) */
#define LOAD_AHEAD    600         /* px from the end at which the next page is asked for */

enum { SHARED_MEDIA, SHARED_FILES, SHARED_LINKS, N_SHARED };

static const char *const filters[N_SHARED] = {
  "searchMessagesFilterPhotoAndVideo", "searchMessagesFilterDocument", "searchMessagesFilterUrl",
};

/* ProfileActionsView's keys VibeGram has, and their names for the tests */
enum { KEY_MESSAGE, KEY_MUTE, KEY_CALL, KEY_VIDEO, KEY_JOIN, KEY_DISCUSS, KEY_SHARE, KEY_LEAVE, N_KEYS };

static const char *const key_names[N_KEYS] = {
  "message", "mute", "call", "video", "join", "discuss", "share", "leave",
};

/* the rows (a chat has no number), and their names for the tests */
enum { ROW_PHONE, ROW_ABOUT, ROW_USERNAME, N_ROWS };

typedef struct {
  GPtrArray *messages;          /* VgMessage, newest first */
  gint64     next;              /* the next page's from_message_id; 0 once complete */
  gboolean   started, loading, complete;
  GtkWidget *box;               /* the tab's page: the list and its empty text */
  GtkWidget *list, *empty;
} Shared;

typedef struct {
  GtkWidget *page, *content, *section, *shadow, *rows[N_ROWS];
  GtkWidget *tabs, *stack;
  VgChat    *chat;
  char      *username, *phone, *about;
  int        member;            /* -1: not a group, or not known yet; 0: not a member; 1: a member */
  gboolean   bot, calls, video_calls;
  gint64     linked_chat;       /* a channel's discussion group */
  int        keys[5];           /* the action row's keys, as shown */
  guint      n_keys;
  Shared     shared[N_SHARED];
  int        tab;
  gulong     chat_id, user_id;
} Info;

static Info *
info_of (GtkWidget *widget)
{
  return widget ? g_object_get_data (G_OBJECT (widget), "vg-chat-info") : NULL;
}

static void
info_free (gpointer data)
{
  Info *info = data;

  if (info->chat_id)
    g_signal_handler_disconnect (info->chat, info->chat_id);
  if (info->user_id)
    g_signal_handler_disconnect (vg_app ()->store, info->user_id);
  g_clear_object (&info->chat);
  g_free (info->username);
  g_free (info->phone);
  g_free (info->about);
  for (int i = 0; i < N_SHARED; i++)
    g_clear_pointer (&info->shared[i].messages, g_ptr_array_unref);
  g_free (info);
}

static gboolean
is_group (VgChat *chat)
{
  return chat->kind == VG_CHAT_GROUP || chat->kind == VG_CHAT_SUPERGROUP || chat->kind == VG_CHAT_CHANNEL;
}

static gboolean
has (const char *text)
{
  return text && *text;
}

/* ---- a media tile: a photo's or video's picture, square ---- */

#define VG_TYPE_INFO_TILE (vg_info_tile_get_type ())
G_DECLARE_FINAL_TYPE (VgInfoTile, vg_info_tile, VG, INFO_TILE, GtkWidget)

struct _VgInfoTile {
  GtkWidget      parent;
  VgMessage     *message;
  GdkTexture    *texture;
  VgMediaHandle *handle;
  PangoLayout   *length;
};

G_DEFINE_FINAL_TYPE (VgInfoTile, vg_info_tile, GTK_TYPE_WIDGET)

static void
tile_ready (GdkTexture *texture, gpointer data)
{
  VgInfoTile *self = data;

  self->handle = NULL;
  g_set_object (&self->texture, texture);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
vg_info_tile_dispose (GObject *object)
{
  VgInfoTile *self = VG_INFO_TILE (object);

  vg_media_cancel (&self->handle);
  g_clear_object (&self->texture);
  g_clear_object (&self->message);
  g_clear_object (&self->length);
  G_OBJECT_CLASS (vg_info_tile_parent_class)->dispose (object);
}

static void
vg_info_tile_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                      int *minimum_baseline, int *natural_baseline)
{
  /* as tall as it is wide */
  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    *minimum = *natural = TILE_MIN;
  else
    *minimum = *natural = for_size > 0 ? for_size : TILE_MIN;
}

static void
vg_info_tile_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VgInfoTile *self = VG_INFO_TILE (widget);
  double w = gtk_widget_get_width (widget), h = gtk_widget_get_height (widget);
  GdkRGBA empty = vibeos_color (VIBEOS_SURFACE_CONTAINER_HIGHEST), white = vibeos_color (VIBEOS_WHITE);
  GdkRGBA scrim = { 0, 0, 0, 0.45 };
  GdkTexture *mini = !self->texture && self->message->minithumb ? vg_media_mini (vg_app ()->media,
                                                                                self->message->minithumb) : NULL;

  if (self->texture || mini)
    vg_draw_picture (snapshot, self->texture ? self->texture : mini, 0, 0, w, h, 0);
  else
    vg_draw_rect (snapshot, 0, 0, w, h, 0, &empty);
  if (self->length)
    {
      int lw, lh;

      vg_draw_size (self->length, &lw, &lh);
      vg_draw_rect (snapshot, w - lw - 18, h - lh - 10, lw + 12, lh + 4, (lh + 4) / 2.0, &scrim);
      vg_draw_text (snapshot, self->length, w - lw - 12, h - lh - 8, &white);
    }
}

static void
vg_info_tile_class_init (VgInfoTileClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = vg_info_tile_dispose;
  widget_class->measure = vg_info_tile_measure;
  widget_class->snapshot = vg_info_tile_snapshot;
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_IMG);
}

static void
vg_info_tile_init (VgInfoTile *self)
{
}

static GtkWidget *
tile_new (VgMessage *m, int scale)
{
  VgInfoTile *self = g_object_new (VG_TYPE_INFO_TILE, NULL);
  const VgFileInfo *file = m->kind == VG_CONTENT_PHOTO ? (m->preview.id ? &m->preview : &m->file) : &m->thumb;
  GdkTexture *texture;

  self->message = g_object_ref (m);
  if (m->kind == VG_CONTENT_VIDEO || m->kind == VG_CONTENT_ANIMATION)
    {
      g_autofree char *length = m->kind == VG_CONTENT_VIDEO ? vg_format_duration (m->duration) : g_strdup (_("GIF"));

      self->length = vg_draw_layout (GTK_WIDGET (self), 12, 500);
      pango_layout_set_text (self->length, length, -1);
    }
  texture = file->id ? vg_media_get (vg_app ()->media, file, TILE_MIN * 2 * MAX (scale, 1), VG_MEDIA_PICTURE,
                                     tile_ready, self, &self->handle)
                     : NULL;
  if (texture)
    self->texture = g_object_ref (texture);
  gtk_accessible_update_property (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  m->kind == VG_CONTENT_PHOTO ? _("Photo") : _("Video"), -1);
  return GTK_WIDGET (self);
}

/* ---- the header, the actions and the rows ---- */

static void update_actions (Info *info);

static void
update_header (Info *info)
{
  g_autofree char *status = vg_format_chat_status (vg_app ()->store, info->chat);

  vg_profile_frame_set_face (info->page, info->chat, info->chat->title, status);
  update_actions (info);
}

static void
on_chat_changed (VgChat *chat, Info *info)
{
  update_header (info);
}

static void
on_user_changed (VgStore *store, gint64 id, Info *info)
{
  const VgUserData *user;

  if (info->chat->kind != VG_CHAT_PRIVATE && info->chat->kind != VG_CHAT_SECRET)
    return;
  if (id != info->chat->type_id)
    return;
  user = vg_store_get_user (store, id);
  if (user)
    {
      g_free (info->username);
      info->username = g_strdup (user->username);
      g_free (info->phone);
      info->phone = g_strdup (user->phone);
      info->bot = user->bot;
    }
  update_header (info);
}

static void on_action (GtkWidget *button, int key, gpointer data);

/* applyVisibleActions, for the kinds VibeGram shows */
static void
update_actions (Info *info)
{
  gboolean muted = vg_chat_is_muted (info->chat), channel = info->chat->kind == VG_CHAT_CHANNEL;
  gboolean join = is_group (info->chat) && info->member == 0, shareable = has (info->username);
  VgProfileButton b[5];
  guint n = 0;
  const VgProfileButton message = { KEY_MESSAGE, "outline_profile_message_24", "filled_profile_message_24",
                                    C_("profile action", "Message") };
  const VgProfileButton unmute = { KEY_MUTE, "outline_profile_unmute_24", "filled_profile_unmute_24",
                                   C_("profile action", "Unmute") };
  const VgProfileButton mute_button = { KEY_MUTE, "outline_profile_mute_24", "filled_profile_mute_24",
                                        C_("profile action", "Mute") };
  /* updateNotification: Mute while notifications come, Unmute once muted */
  const VgProfileButton mute = muted ? unmute : mute_button;
  const VgProfileButton call = { KEY_CALL, "outline_profile_call_24", "filled_profile_call_24",
                                 C_("profile action", "Call") };
  const VgProfileButton video = { KEY_VIDEO, "outline_profile_video_24", "filled_profile_video_24",
                                  C_("profile action", "Video") };
  const VgProfileButton join_button = { KEY_JOIN, "outline_profile_member_24", "filled_profile_member_24",
                                        C_("profile action", "Join") };
  const VgProfileButton discuss = { KEY_DISCUSS, "outline_profile_message_24", "filled_profile_message_24",
                                    C_("profile action", "Discuss") };
  const VgProfileButton share = { KEY_SHARE, "msg_share", "action_share", C_("profile action", "Share") };
  const VgProfileButton leave = { KEY_LEAVE, "leave", "leave", C_("profile action", "Leave") };

  if (!is_group (info->chat))
    {
      b[n++] = message;
      b[n++] = mute;
      if (info->bot)
        {
          if (shareable)
            b[n++] = share;
        }
      else if (info->calls && vg_call_ui_can_call (info->chat))
        {
          b[n++] = call;
          if (info->video_calls)
            b[n++] = video;
        }
    }
  else if (channel)
    {
      if (join)
        b[n++] = join_button;
      b[n++] = mute;
      if (!join && info->linked_chat)
        b[n++] = discuss;
      if (shareable)
        b[n++] = share;
      if (info->member == 1)
        b[n++] = leave;
    }
  else
    {
      b[n++] = join ? join_button : message;
      b[n++] = mute;
      if (info->member == 1)
        b[n++] = leave;
    }
  info->n_keys = n;
  for (guint i = 0; i < n; i++)
    info->keys[i] = b[i].key;
  vg_profile_frame_set_actions (info->page, b, n, on_action, info);
}

/* a description's blank lines run together, as channelInfoRow binds it */
static char *
description_text (const char *about)
{
  GString *s = g_string_new (about);

  while (strstr (s->str, "\n\n\n"))
    g_string_replace (s, "\n\n\n", "\n\n", 0);
  return g_string_free (s, FALSE);
}

/* updateRowsIds: the rows of what is known */
static void
update_rows (Info *info)
{
  gboolean user = !is_group (info->chat), any = FALSE;

  if (user)
    {
      gboolean phone = has (info->phone), shown = !info->bot && (phone || !(has (info->about) || has (info->username)));

      if (phone)
        {
          g_autofree char *text = vg_format_phone (info->phone);

          vg_tg_cell_set_title (info->rows[ROW_PHONE], text);
        }
      else
        vg_tg_cell_set_title (info->rows[ROW_PHONE], _("Unknown"));
      gtk_widget_set_visible (info->rows[ROW_PHONE], shown);
      vg_tg_cell_set_title (info->rows[ROW_ABOUT], info->about);
      gtk_widget_set_visible (info->rows[ROW_ABOUT], has (info->about));
      if (has (info->username))
        {
          g_autofree char *text = g_strdup_printf ("@%s", info->username);

          vg_tg_cell_set_title (info->rows[ROW_USERNAME], text);
        }
      gtk_widget_set_visible (info->rows[ROW_USERNAME], has (info->username));
    }
  else
    {
      g_autofree char *about = description_text (info->about ? info->about : "");

      vg_tg_cell_set_title (info->rows[ROW_ABOUT], about);
      gtk_widget_set_visible (info->rows[ROW_ABOUT], has (about));
      if (has (info->username))
        {
          g_autofree char *text = g_strdup_printf ("t.me/%s", info->username);

          vg_tg_cell_set_title (info->rows[ROW_USERNAME], text);
        }
      gtk_widget_set_visible (info->rows[ROW_USERNAME], has (info->username));
    }
  for (int i = 0; i < N_ROWS; i++)
    any |= info->rows[i] && gtk_widget_get_visible (info->rows[i]);
  /* the card and the gap after it only with a row in it (infoSectionRow) */
  gtk_widget_set_visible (info->section, any);
  gtk_widget_set_visible (info->shadow, any);
  vg_profile_frame_relayout (info->page);
}

/* chatMemberStatus*: whether the account is in the group */
static int
member_of (JsonObject *status)
{
  const char *type = status ? vg_json_type (status) : NULL;

  if (!type)
    return -1;
  if (g_str_equal (type, "chatMemberStatusLeft") || g_str_equal (type, "chatMemberStatusBanned"))
    return 0;
  if ((g_str_equal (type, "chatMemberStatusRestricted") || g_str_equal (type, "chatMemberStatusCreator")) &&
      !vg_json_bool (status, "is_member"))
    return 0;
  return 1;
}

/* an answer's object, or NULL for an error */
static JsonObject *
answer_object (VgEvent *answer)
{
  if (g_str_equal (answer->type, "error") || !answer->json || !JSON_NODE_HOLDS_OBJECT (answer->json))
    return NULL;
  return json_node_get_object (answer->json);
}

static void
on_group (VgEvent *answer, gpointer owner)
{
  Info *info = info_of (owner);
  JsonObject *o = answer_object (answer), *usernames = o ? vg_json_object (o, "usernames") : NULL;
  JsonArray *names = usernames ? vg_json_array (usernames, "active_usernames") : NULL;

  if (!info || !o)
    return;
  g_free (info->username);
  info->username = names && json_array_get_length (names) ? g_strdup (json_array_get_string_element (names, 0))
                                                          : NULL;
  info->member = member_of (vg_json_object (o, "status"));
  update_rows (info);
  update_actions (info);
}

static void
on_full_info (VgEvent *answer, gpointer owner)
{
  Info *info = info_of (owner);
  JsonObject *o = answer_object (answer);
  const char *about;

  if (!info || !o)
    return;
  if (g_str_equal (answer->type, "userFullInfo"))
    {
      JsonObject *bot = vg_json_object (o, "bot_info");

      about = vg_json_string (vg_json_object (o, "bio"), "text");
      if ((!about || !*about) && bot)
        about = vg_json_string (bot, "description");
      /* phone_calls_available, video_calls_available */
      info->calls = !json_object_has_member (o, "can_be_called") || vg_json_bool (o, "can_be_called");
      info->video_calls = vg_json_bool (o, "supports_video_calls");
    }
  else
    {
      about = vg_json_string (o, "description");
      info->linked_chat = vg_json_int (o, "linked_chat_id");
    }
  g_free (info->about);
  info->about = g_strdup (about ? about : "");
  update_rows (info);
  update_actions (info);
}

static void
ask_group (Info *info)
{
  gboolean basic = info->chat->kind == VG_CHAT_GROUP;
  JsonObject *req = vg_req (basic ? "getBasicGroup" : "getSupergroup");

  json_object_set_int_member (req, basic ? "basic_group_id" : "supergroup_id", info->chat->type_id);
  vg_td_send (vg_app ()->td, req, on_group, info->page);
}

static void
ask_info (Info *info)
{
  JsonObject *req;

  if (!vg_app ()->td)
    return;
  if (is_group (info->chat))
    {
      gboolean basic = info->chat->kind == VG_CHAT_GROUP;

      ask_group (info);
      req = vg_req (basic ? "getBasicGroupFullInfo" : "getSupergroupFullInfo");
      json_object_set_int_member (req, basic ? "basic_group_id" : "supergroup_id", info->chat->type_id);
    }
  else
    {
      req = vg_req ("getUserFullInfo");
      json_object_set_int_member (req, "user_id", info->chat->type_id);
    }
  vg_td_send (vg_app ()->td, req, on_full_info, info->page);
}

/* ---- the rows' taps and the actions ---- */

typedef struct {
  GtkWidget  *from;
  char       *text;
  const char *copied;
} Copy;

static void
copy_free (gpointer data)
{
  Copy *c = data;

  g_object_unref (c->from);
  g_free (c->text);
  g_free (c);
}

static void
copy_text (GtkWidget *from, const char *text, const char *copied)
{
  gdk_clipboard_set_text (gtk_widget_get_clipboard (from), text);
  vg_ui_toast (from, copied);
}

static void
act_copy (gpointer data)
{
  Copy *c = data;

  copy_text (c->from, c->text, c->copied);
}

static void
act_call (gpointer data)
{
  Info *info = data;

  vg_call_ui_call (info->page, info->chat->type_id, FALSE);
}

static void
act_video_call (gpointer data)
{
  Info *info = data;

  vg_call_ui_call (info->page, info->chat->type_id, TRUE);
}

/* the public link: https://t.me/NAME */
static char *
public_link (Info *info)
{
  return has (info->username) ? g_strdup_printf ("https://t.me/%s", info->username) : NULL;
}

/* the number's and the text's menus (ItemOptions over the row, the row clear of the dim); the username copied, the
 * link copied (Telegram's ShareAlert for it has Copy Link) */
static void
row_tapped (Info *info, int row)
{
  VgTgItemOptions *menu;
  double top, bottom;
  Copy *c;

  if (!info->rows[row] || !gtk_widget_get_visible (info->rows[row]))
    return;
  if (row == ROW_USERNAME)
    {
      g_autofree char *text = is_group (info->chat) ? public_link (info) : g_strdup_printf ("@%s", info->username);

      if (is_group (info->chat))
        copy_text (info->page, text, _("Link copied to clipboard"));
      else
        copy_text (info->page, text, _("Username copied to clipboard."));
      return;
    }
  /* AboutLinkCell.onClick: a folded text opens first */
  if (row == ROW_ABOUT && vg_tg_about_cell_open (info->rows[row]))
    return;
  if (row == ROW_PHONE && !has (info->phone))
    return;
  c = g_new0 (Copy, 1);
  c->from = g_object_ref (info->page);
  c->text = row == ROW_PHONE ? g_strdup_printf ("+%s", info->phone) : g_strdup (info->about);
  c->copied = row == ROW_PHONE ? _("Phone copied to clipboard") : _("Text copied to clipboard");
  menu = vg_tg_item_options_new ();
  vg_tg_item_options_set_gravity_left (menu, TRUE);
  if (row == ROW_PHONE && info->calls && vg_call_ui_can_call (info->chat))
    {
      vg_tg_item_options_add (menu, "msg_calls", _("Telegram Call"), act_call, info);
      if (info->video_calls)
        vg_tg_item_options_add (menu, "msg_videocall", _("Telegram Video Call"), act_video_call, info);
    }
  vg_tg_item_options_add (menu, "msg_copy", _("Copy"), act_copy, c);
  g_object_set_data_full (G_OBJECT (menu), "vg-copy", c, copy_free);
  vg_tg_cell_get_corners (info->rows[row], &top, &bottom);
  vg_tg_item_options_set_scrim (menu, VG_TG_WINDOW_BACKGROUND_WHITE, top, bottom,
                                vg_profile_frame_get_top (info->page));
  vg_tg_item_options_present (menu, info->rows[row]);
}

static void
on_row (GtkWidget *cell, Info *info)
{
  for (int i = 0; i < N_ROWS; i++)
    if (info->rows[i] && info->rows[i] == cell)
      row_tapped (info, i);
}

static void
on_joined (VgEvent *answer, gpointer owner)
{
  Info *info = info_of (owner);

  if (!info)
    return;
  if (g_str_equal (answer->type, "error"))
    {
      vg_ui_toast (info->page, info->member ? _("Could not leave") : _("Could not join"));
      return;
    }
  /* the status as TDLib has it now */
  ask_group (info);
}

static void
join_or_leave (Info *info, gboolean join)
{
  JsonObject *req = vg_req (join ? "joinChat" : "leaveChat");

  json_object_set_int_member (req, "chat_id", info->chat->id);
  vg_td_send (vg_app ()->td, req, on_joined, info->page);
}

static void
on_leave_answer (VibeosDialog *dialog, int response, gpointer data)
{
  GWeakRef *ref = data;
  g_autoptr (GtkWidget) page = g_weak_ref_get (ref);
  Info *info = info_of (page);

  g_weak_ref_clear (ref);
  g_free (ref);
  if (info && response == VIBEOS_RESPONSE_OK && info->member == 1)
    join_or_leave (info, FALSE);
}

/* leaveChatPressed: createClearOrDeleteDialogAlert's, its button in text_RedBold */
static void
ask_leave (Info *info)
{
  gboolean channel = info->chat->kind == VG_CHAT_CHANNEL;
  VibeosDialog *dialog = vibeos_dialog_new (channel ? _("Leave Channel") : _("Leave Group"));
  g_autofree char *text = g_strdup_printf (_("Are you sure you want to leave %s?"), info->chat->title);
  GWeakRef *ref = g_new0 (GWeakRef, 1);
  GtkWidget *button;

  g_weak_ref_init (ref, info->page);
  vibeos_dialog_set_message (dialog, text);
  vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  button = vibeos_dialog_add_button (dialog, channel ? _("Leave channel") : _("Leave Group"), VIBEOS_RESPONSE_OK);
  gtk_widget_add_css_class (button, "tg-alert-red");
  g_signal_connect (dialog, "response", G_CALLBACK (on_leave_answer), ref);
  vibeos_dialog_present (dialog, info->page);
}

/* onNotificationsClicked from the actions: muted for good or unmuted, and its bulletin */
static void
toggle_mute (Info *info)
{
  gboolean mute = !vg_chat_is_muted (info->chat);

  vg_td_send (vg_app ()->td, vg_chat_mute_request (info->chat, mute), NULL, NULL);
  vg_ui_toast (info->page, mute ? _("Notifications muted") : _("Notifications unmuted"));
}

/* onShareClicked: the link, after the description when there is one */
static void
share (Info *info)
{
  g_autofree char *link = public_link (info), *text = NULL;

  if (!link)
    return;
  if (has (info->about))
    text = g_strdup_printf (is_group (info->chat) ? "%s\n%s" : "%s %s", info->about, link);
  copy_text (info->page, text ? text : link, _("Link copied to clipboard"));
}

static void
on_action (GtkWidget *button, int key, gpointer data)
{
  Info *info = data;

  switch (key)
    {
    case KEY_MESSAGE:
      /* openChat: back to the chat when it is the one under the page */
      if (vg_window_get_open_chat (info->page) == info->chat->id)
        vg_ui_pop (info->page);
      else
        vg_window_open_chat (info->page, info->chat->id, 0, NULL);
      break;
    case KEY_MUTE:
      toggle_mute (info);
      break;
    case KEY_CALL:
    case KEY_VIDEO:
      vg_call_ui_call (info->page, info->chat->type_id, key == KEY_VIDEO);
      break;
    case KEY_JOIN:
      if (info->member == 0)
        join_or_leave (info, TRUE);
      break;
    case KEY_DISCUSS:
      if (info->linked_chat)
        vg_window_open_chat (info->page, info->linked_chat, 0, NULL);
      break;
    case KEY_SHARE:
      share (info);
      break;
    case KEY_LEAVE:
      if (info->member == 1)
        ask_leave (info);
      break;
    default:
      break;
    }
}

/* ---- the shared media, files and links ---- */

/* the first link in a message's text: its address */
static char *
first_link (VgMessage *m)
{
  for (guint i = 0; i < m->text.n_entities; i++)
    {
      const VgEntity *e = &m->text.entities[i];

      if (e->kind == VG_ENTITY_TEXT_URL && e->url)
        return g_strdup (e->url);
      if (e->kind == VG_ENTITY_URL && m->text.text && e->end > e->start)
        return g_strndup (m->text.text + e->start, e->end - e->start);
    }
  return NULL;
}

static void
on_link_launched (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;

  gtk_uri_launcher_launch_finish (GTK_URI_LAUNCHER (source), result, &error);
  /* not the error's text: it has the link in it */
  if (error && !g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
    g_warning ("Could not open the link (%s %d)", g_quark_to_string (error->domain), error->code);
}

static void
open_link (Info *info, VgMessage *m)
{
  g_autofree char *link = first_link (m), *uri = NULL;
  g_autoptr (GtkUriLauncher) launcher = NULL;

  if (!link)
    return;
  uri = strstr (link, "://") || g_str_has_prefix (link, "mailto:") || g_str_has_prefix (link, "tel:")
        ? g_strdup (link) : g_strdup_printf ("https://%s", link);
  launcher = gtk_uri_launcher_new (uri);
  gtk_uri_launcher_launch (launcher, GTK_WINDOW (gtk_widget_get_root (info->page)), NULL, on_link_launched, NULL);
}

static void
on_media_activated (GtkFlowBox *box, GtkFlowBoxChild *child, Info *info)
{
  Shared *sh = &info->shared[SHARED_MEDIA];
  g_autoptr (GPtrArray) shown = g_ptr_array_new_with_free_func (g_object_unref);
  int index = gtk_flow_box_child_get_index (child), at = -1;

  if (index < 0 || (guint) index >= sh->messages->len)
    return;
  /* the viewer goes from the oldest on the left to the newest on the right: the list (newest first) reversed */
  for (int i = (int) sh->messages->len - 1; i >= 0; i--)
    {
      VgMessage *m = sh->messages->pdata[i];

      if (!vg_viewer_can_show (m))
        continue;
      if (i == index)
        at = shown->len;
      g_ptr_array_add (shown, g_object_ref (m));
    }
  if (!shown->len || at < 0)
    return;
  vg_viewer_open (info->page, info->chat->title, shown, at);
}

static void
on_file_row (GtkWidget *row, Info *info)
{
  VgMessage *m = g_object_get_data (G_OBJECT (row), "vg-message");

  if (m)
    vg_files_activate (info->page, m);
}

static void
on_link_row (GtkWidget *row, Info *info)
{
  VgMessage *m = g_object_get_data (G_OBJECT (row), "vg-message");

  if (m)
    open_link (info, m);
}

static char *
row_date (VgMessage *m)
{
  g_autoptr (GDateTime) when = g_date_time_new_from_unix_local (m->date);

  return vibeos_format_date (when, "yMMMd");
}

static GtkWidget *
file_row_new (Info *info, VgMessage *m)
{
  g_autofree char *size = vg_format_size (m->file.size), *date = row_date (m);
  g_autofree char *summary = g_strdup_printf ("%s · %s", size, date);
  GtkWidget *row = vibeos_list_row_new (m->file_name && *m->file_name ? m->file_name : _("File"), summary);

  vibeos_list_row_set_icon (VIBEOS_LIST_ROW (row), vg_files_type_icon (m->file_name, m->mime_type));
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (row), TRUE);
  g_object_set_data_full (G_OBJECT (row), "vg-message", g_object_ref (m), g_object_unref);
  g_signal_connect (row, "clicked", G_CALLBACK (on_file_row), info);
  return row;
}

static GtkWidget *
link_row_new (Info *info, VgMessage *m)
{
  g_autofree char *link = first_link (m), *date = row_date (m);
  GtkWidget *row;

  if (!link)
    return NULL;
  row = vibeos_list_row_new (link, date);
  vibeos_list_row_set_icon (VIBEOS_LIST_ROW (row), "vg-link-symbolic");
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (row), TRUE);
  g_object_set_data_full (G_OBJECT (row), "vg-message", g_object_ref (m), g_object_unref);
  g_signal_connect (row, "clicked", G_CALLBACK (on_link_row), info);
  return row;
}

static void
show_found (Info *info, int which, GPtrArray *messages)
{
  Shared *sh = &info->shared[which];
  int scale = gtk_widget_get_scale_factor (info->page);

  for (guint i = 0; messages && i < messages->len; i++)
    {
      VgMessage *m = messages->pdata[i];
      GtkWidget *item = NULL;

      if (which == SHARED_MEDIA)
        {
          if (m->kind != VG_CONTENT_PHOTO && m->kind != VG_CONTENT_VIDEO && m->kind != VG_CONTENT_ANIMATION)
            continue;
          item = tile_new (m, scale);
          gtk_flow_box_append (GTK_FLOW_BOX (sh->list), item);
        }
      else
        {
          item = which == SHARED_FILES ? file_row_new (info, m) : link_row_new (info, m);
          if (!item)
            continue;
          vibeos_card_list_append (VIBEOS_CARD_LIST (sh->list), item);
        }
      g_ptr_array_add (sh->messages, g_object_ref (m));
    }
  gtk_widget_set_visible (sh->empty, sh->complete && sh->messages->len == 0);
  gtk_widget_set_visible (sh->list, sh->messages->len > 0);
  vg_profile_frame_relayout (info->page);
}

static void load_shared (Info *info, int which);

static void
found (VgEvent *answer, gpointer owner, int which)
{
  Info *info = info_of (owner);
  Shared *sh = info ? &info->shared[which] : NULL;

  if (!info)
    return;
  sh->loading = FALSE;
  if (!answer_object (answer))
    {
      sh->complete = TRUE;
      show_found (info, which, NULL);
      return;
    }
  sh->next = vg_json_int (answer_object (answer), "next_from_message_id");
  sh->complete = sh->next == 0 || !answer->messages || answer->messages->len == 0;
  show_found (info, which, answer->messages);
}

static void
found_media (VgEvent *answer, gpointer owner)
{
  found (answer, owner, SHARED_MEDIA);
}

static void
found_files (VgEvent *answer, gpointer owner)
{
  found (answer, owner, SHARED_FILES);
}

static void
found_links (VgEvent *answer, gpointer owner)
{
  found (answer, owner, SHARED_LINKS);
}

static void
load_shared (Info *info, int which)
{
  static const VgTdReply replies[N_SHARED] = { found_media, found_files, found_links };
  Shared *sh = &info->shared[which];
  JsonObject *req;

  if (sh->loading || sh->complete || !vg_app ()->td)
    return;
  sh->started = sh->loading = TRUE;
  req = vg_req ("searchChatMessages");
  json_object_set_int_member (req, "chat_id", info->chat->id);
  json_object_set_string_member (req, "query", "");
  json_object_set_int_member (req, "from_message_id", sh->next);
  json_object_set_int_member (req, "offset", 0);
  json_object_set_int_member (req, "limit", SHARED_PAGE);
  vg_req_child (req, "filter", filters[which]);
  vg_td_send (vg_app ()->td, req, replies[which], info->page);
}

static void
on_tab (GtkWidget *tabs, int index, gpointer data)
{
  Info *info = data;
  static const char *const names[N_SHARED] = { "media", "files", "links" };

  info->tab = CLAMP (index, 0, N_SHARED - 1);
  gtk_stack_set_visible_child_name (GTK_STACK (info->stack), names[info->tab]);
  if (!info->shared[info->tab].started)
    load_shared (info, info->tab);
}

/* near the end of the page: the tab's next page */
static void
on_scrolled (GtkAdjustment *adjustment, Info *info)
{
  if (gtk_adjustment_get_value (adjustment) + gtk_adjustment_get_page_size (adjustment) >=
      gtk_adjustment_get_upper (adjustment) - LOAD_AHEAD)
    load_shared (info, info->tab);
}

/* swapped: the page, then the adjustment */
static void
on_scrolled_page (GtkWidget *page, GtkAdjustment *adjustment)
{
  Info *info = info_of (page);

  if (info)
    on_scrolled (adjustment, info);
}


static GtkWidget *
shared_page (Info *info, int which)
{
  static const char *const empty_texts[N_SHARED] = {
    N_("No photos or videos here yet"), N_("No files here yet"), N_("No links here yet"),
  };
  Shared *sh = &info->shared[which];

  sh->messages = g_ptr_array_new_with_free_func (g_object_unref);
  sh->box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  if (which == SHARED_MEDIA)
    {
      sh->list = gtk_flow_box_new ();
      gtk_flow_box_set_homogeneous (GTK_FLOW_BOX (sh->list), TRUE);
      gtk_flow_box_set_min_children_per_line (GTK_FLOW_BOX (sh->list), 3);
      gtk_flow_box_set_max_children_per_line (GTK_FLOW_BOX (sh->list), 8);
      gtk_flow_box_set_selection_mode (GTK_FLOW_BOX (sh->list), GTK_SELECTION_NONE);
      gtk_flow_box_set_activate_on_single_click (GTK_FLOW_BOX (sh->list), TRUE);
      gtk_flow_box_set_row_spacing (GTK_FLOW_BOX (sh->list), 2);
      gtk_flow_box_set_column_spacing (GTK_FLOW_BOX (sh->list), 2);
      gtk_widget_add_css_class (sh->list, "vg-info-media");
      g_signal_connect (sh->list, "child-activated", G_CALLBACK (on_media_activated), info);
    }
  else
    {
      sh->list = vibeos_card_list_new ();
      vibeos_card_list_set_margins (VIBEOS_CARD_LIST (sh->list), 8, 8);
    }
  gtk_widget_set_visible (sh->list, FALSE);
  gtk_box_append (GTK_BOX (sh->box), sh->list);
  sh->empty = gtk_label_new (_(empty_texts[which]));
  gtk_widget_add_css_class (sh->empty, "vg-info-empty");
  gtk_label_set_wrap (GTK_LABEL (sh->empty), TRUE);
  gtk_label_set_justify (GTK_LABEL (sh->empty), GTK_JUSTIFY_CENTER);
  gtk_widget_set_visible (sh->empty, FALSE);
  gtk_box_append (GTK_BOX (sh->box), sh->empty);
  return sh->box;
}

/* ---- the page ---- */

GtkWidget *
vg_chat_info_page_new (gint64 chat_id)
{
  VgStore *store = vg_app ()->store;
  VgChat *chat = vg_store_get_chat (store, chat_id);
  Info *info;
  GtkWidget *column, *stack_box, *list;

  if (!chat)
    return NULL;
  info = g_new0 (Info, 1);
  info->chat = g_object_ref (chat);
  info->member = -1;
  info->calls = TRUE;
  info->page = vg_profile_frame_new (&column);
  info->content = column;
  gtk_widget_add_css_class (info->page, "vg-chat-info");
  g_object_set_data_full (G_OBJECT (info->page), "vg-chat-info", info, info_free);

  /* the card of rows and the gap after it */
  info->section = vg_tg_section_new (column);
  if (is_group (chat))
    {
      info->rows[ROW_ABOUT] = vg_tg_about_cell_new (info->section, NULL, _("Description"));
      info->rows[ROW_USERNAME] = vg_tg_detail_cell_new (info->section, NULL, _("Invite Link"));
    }
  else
    {
      info->rows[ROW_PHONE] = vg_tg_detail_cell_new (info->section, NULL, _("Mobile"));
      info->rows[ROW_ABOUT] = vg_tg_about_cell_new (info->section, NULL, _("Bio"));
      info->rows[ROW_USERNAME] = vg_tg_detail_cell_new (info->section, NULL, _("Username"));
    }
  vg_tg_about_cell_set_foldable (info->rows[ROW_ABOUT], TRUE);
  for (int i = 0; i < N_ROWS; i++)
    if (info->rows[i])
      g_signal_connect (info->rows[i], "clicked", G_CALLBACK (on_row), info);
  info->shadow = vg_tg_shadow_new (column, NULL);
  {
    const VgUserData *user = !is_group (chat) ? vg_store_get_user (store, chat->type_id) : NULL;

    if (user)
      {
        info->username = g_strdup (user->username);
        info->phone = g_strdup (user->phone);
        info->bot = user->bot;
      }
  }

  /* the shared media, files and links */
  stack_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (stack_box, "vg-info-shared");
  info->tabs = vg_tabs_new (on_tab, info);
  gtk_widget_add_css_class (info->tabs, "vg-info-tabs");
  vg_tabs_append (info->tabs, _("Media"));
  vg_tabs_append (info->tabs, _("Files"));
  vg_tabs_append (info->tabs, _("Links"));
  gtk_box_append (GTK_BOX (stack_box), info->tabs);
  info->stack = gtk_stack_new ();
  gtk_stack_set_vhomogeneous (GTK_STACK (info->stack), FALSE);
  gtk_stack_set_interpolate_size (GTK_STACK (info->stack), FALSE);
  gtk_stack_add_named (GTK_STACK (info->stack), shared_page (info, SHARED_MEDIA), "media");
  gtk_stack_add_named (GTK_STACK (info->stack), shared_page (info, SHARED_FILES), "files");
  gtk_stack_add_named (GTK_STACK (info->stack), shared_page (info, SHARED_LINKS), "links");
  gtk_box_append (GTK_BOX (stack_box), info->stack);
  gtk_box_append (GTK_BOX (column), stack_box);
  vg_profile_frame_finish (info->page);
  list = vg_profile_frame_get_list (info->page);
  g_signal_connect_object (spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (list)), "value-changed",
                           G_CALLBACK (on_scrolled_page), info->page, G_CONNECT_SWAPPED);

  info->chat_id = g_signal_connect (chat, "changed", G_CALLBACK (on_chat_changed), info);
  info->user_id = g_signal_connect (store, "user-changed", G_CALLBACK (on_user_changed), info);
  update_header (info);
  update_rows (info);
  ask_info (info);
  on_tab (info->tabs, 0, info);
  return info->page;
}

static int
row_named (const char *name)
{
  static const char *const names[N_ROWS] = { "phone", "about", "username" };

  for (int i = 0; i < N_ROWS; i++)
    if (g_str_equal (name, names[i]))
      return i;
  return -1;
}

gboolean
vg_chat_info_page_start (GtkWidget *page, const char *what)
{
  Info *info = info_of (page);
  g_auto (GStrv) parts = g_strsplit (what, ":", 2);
  const char *arg = parts[1] ? parts[1] : "";

  if (!info)
    return FALSE;
  if (g_str_equal (parts[0], "tab"))
    {
      vg_tabs_set_selected (info->tabs, atoi (arg));
      on_tab (info->tabs, atoi (arg), info);
    }
  else if (g_str_equal (parts[0], "mute"))
    toggle_mute (info);
  else if (g_str_equal (parts[0], "leave"))
    {
      /* as the alert's Leave does */
      if (info->member != 1)
        return FALSE;
      join_or_leave (info, FALSE);
    }
  else if (g_str_equal (parts[0], "join"))
    {
      if (info->member != 0)
        return FALSE;
      on_action (vg_profile_frame_get_action (info->page, KEY_JOIN), KEY_JOIN, info);
    }
  else if (g_str_equal (parts[0], "action"))
    {
      /* a tap on the action row's button of that name */
      for (guint i = 0; i < info->n_keys; i++)
        if (g_str_equal (arg, key_names[info->keys[i]]))
          {
            on_action (vg_profile_frame_get_action (info->page, info->keys[i]), info->keys[i], info);
            return TRUE;
          }
      return FALSE;
    }
  else if (g_str_equal (parts[0], "row"))
    {
      int row = row_named (arg);

      if (row < 0 || !info->rows[row] || !gtk_widget_get_visible (info->rows[row]) ||
          !gtk_widget_get_mapped (info->rows[row]))
        return FALSE;
      row_tapped (info, row);
    }
  else if (g_str_equal (parts[0], "scroll"))
    return vg_profile_frame_scroll (info->page, g_ascii_strtod (arg, NULL));
  else if (g_str_equal (parts[0], "more"))
    load_shared (info, info->tab);
  else if (g_str_equal (parts[0], "media"))
    {
      GtkFlowBoxChild *child = gtk_flow_box_get_child_at_index (GTK_FLOW_BOX (info->shared[SHARED_MEDIA].list),
                                                                atoi (arg));

      if (!child)
        return FALSE;
      on_media_activated (GTK_FLOW_BOX (info->shared[SHARED_MEDIA].list), child, info);
    }
  else if (g_str_equal (parts[0], "file"))
    {
      guint index = atoi (arg);

      if (index >= info->shared[SHARED_FILES].messages->len)
        return FALSE;
      vg_files_activate (info->page, info->shared[SHARED_FILES].messages->pdata[index]);
    }
  else if (g_str_equal (parts[0], "copy"))
    {
      if (!gtk_widget_get_visible (info->rows[ROW_USERNAME]))
        return FALSE;
      row_tapped (info, ROW_USERNAME);
    }
  else
    return FALSE;
  return TRUE;
}

gboolean
vg_chat_info_get_state (GtkWidget *page, VgChatInfoState *state)
{
  Info *info = info_of (page);
  GString *actions, *rows;
  const char *name, *status;
  double extra;

  memset (state, 0, sizeof *state);
  if (!info)
    return FALSE;
  vg_profile_frame_get_state (info->page, &name, &status, &extra);
  state->chat_id = info->chat->id;
  state->title = g_strdup (name);
  state->status = g_strdup (status);
  state->username = g_strdup (info->username ? info->username : "");
  state->about = g_strdup (info->about ? info->about : "");
  state->notifications = !vg_chat_is_muted (info->chat);
  state->member = info->member;
  state->tab = info->tab;
  for (int i = 0; i < N_SHARED; i++)
    {
      state->shared[i] = info->shared[i].messages->len;
      state->complete[i] = info->shared[i].complete;
      state->loading |= info->shared[i].loading;
    }
  actions = g_string_new (NULL);
  for (guint i = 0; i < info->n_keys; i++)
    g_string_append_printf (actions, "%s%s", i ? "," : "", key_names[info->keys[i]]);
  state->actions = g_string_free (actions, FALSE);
  rows = g_string_new (NULL);
  for (int i = 0; i < N_ROWS; i++)
    if (info->rows[i] && gtk_widget_get_visible (info->rows[i]))
      {
        const char *label = vg_tg_cell_get_title (info->rows[i]);

        g_string_append_printf (rows, "%s%s", rows->len ? "|" : "", label ? label : "");
      }
  state->rows = g_string_free (rows, FALSE);
  state->folded = gtk_widget_get_visible (info->rows[ROW_ABOUT]) && vg_tg_about_cell_is_folded (info->rows[ROW_ABOUT]);
  state->extra = extra;
  return TRUE;
}

void
vg_chat_info_state_clear (VgChatInfoState *state)
{
  g_clear_pointer (&state->title, g_free);
  g_clear_pointer (&state->status, g_free);
  g_clear_pointer (&state->username, g_free);
  g_clear_pointer (&state->about, g_free);
  g_clear_pointer (&state->actions, g_free);
  g_clear_pointer (&state->rows, g_free);
}
