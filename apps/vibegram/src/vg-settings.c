/* vg-settings: VibeGram's Settings as Telegram Android 13.4.6 lays them out (SPEC §1.7.9), on its sectioned lists
 * (vg-tg-cells.h):
 *
 *   Settings (SettingsActivity)   the account's picture, name, phone and username over the list (topView: 188 dp,
 *                                 the 90 dp picture at 26 dp with the 34 dp camera button at its bottom right, the name
 *                                 22 sp Medium at 126.33, "+phone • @username" 13 sp at 156), then SettingCells:
 *                                 Account, Chat Settings, Privacy and Security, Notifications, Data and Storage,
 *                                 Chat Folders, Devices; Help (Telegram FAQ, Privacy Policy); the version under
 *                                 them. The bar's
 *                                 title shows once the picture's block is under it (420 ms, EASE_OUT_QUINT); its ⋮
 *                                 has Log Out.
 *   Account (UserInfoActivity)    the name and the bio, saved as the page closes; the phone and the username;
 *                                 Log Out.
 *   Chat Settings (ThemeActivity) Message text size with the sample messages, Message corners, the chat list's swipe,
 *                                 and Night Mode (VibeGram's theme: the system's, light or dark).
 *   Privacy and Security          Passcode Lock (VibeGram's chat lock: PasscodeActivity's rows), and what is kept on
 *                                 this device (deleted messages, edit history).
 *   Notifications                 the notifications, their preview, running in the background.
 *   Data and Storage, Devices     vg-storage-page.c, vg-sessions.c.
 *   Log Out (LogoutActivity)      the alternatives (a passcode, clearing the cache), then Log Out.
 *
 *   Chat Folders                  vg-folders.c.
 *
 * Power Saving and Language have no page in VibeGram (it follows the system's language), and nothing
 * that is bought shows (Premium, Stars, Business, Gifts). Before signing in (Settings from the start screen's menu)
 * only what needs no account shows. */
#include "vg-pages.h"

#include "vg-avatar.h"
#include "vg-bubble.h"
#include "vg-config.h"
#include "vg-draw.h"
#include "vg-folders.h"
#include "vg-format.h"
#include "vg-sessions.h"
#include "vg-storage-page.h"
#include "vg-text-size.h"
#include "vg-tg-action-bar.h"
#include "vg-tg-cells.h"
#include "vg-tg-icon.h"
#include "vg-tg-item-options.h"
#include "vg-tg-motion.h"
#include "vg-tg-theme.h"
#include "vg-tg-wallpaper.h"
#include "vg-ui.h"

#include <glib/gi18n.h>
#include <json-glib/json-glib.h>
#include <math.h>
#include <spongy-gtk.h>
#include <vibeos.h>

/* IconBackgroundColors */
#define BLUE_TOP        0xFF1CA5ED
#define BLUE_BOTTOM     0xFF1488E1
#define BLUE_DEEP_TOP   0xFF4F85F6
#define BLUE_DEEP_BOTTOM 0xFF3568E8
#define BLUE_LIGHT_TOP  0xFF1BA4ED
#define BLUE_LIGHT_BOTTOM 0xFF1488E1
#define ORANGE_TOP      0xFFF09F1B
#define ORANGE_BOTTOM   0xFFE18A11
#define GREEN_TOP       0xFF55CA47
#define GREEN_BOTTOM    0xFF27B434
#define RED_TOP         0xFFF45255
#define RED_BOTTOM      0xFFDF3955
#define BLUE_ALT_TOP    0xFF1CA5ED
#define BLUE_ALT_BOTTOM 0xFF1387E1
#define CYAN_TOP        0xFF32C0CE
#define CYAN_BOTTOM     0xFF1D9CC6

#define TOP_H           188       /* topView: 200 - 12 */
#define AVATAR          90
#define AVATAR_Y        26        /* the 120 dp touch box at 11, the picture centred in it */
#define CAMERA          34
#define CAMERA_AT       60        /* from the picture's corner */
#define TITLE_Y         126.333
#define SUBTITLE_Y      156
#define TITLES_MS       420

static GSettings *
gs (void)
{
  return vg_app ()->settings;
}

static gboolean
signed_in (void)
{
  return g_strcmp0 (vg_store_get_auth (vg_app ()->store), "authorizationStateReady") == 0;
}

/* a page of Telegram's simple screens: SimpleActionBar's centred title over the list */
static GtkWidget *
sub_page (const char *title, GtkWidget **column)
{
  GtkWidget *bar, *page = vg_ui_page_new (title, TRUE, vg_tg_list_new (column), &bar);

  vg_tg_action_bar_set_simple (VG_TG_ACTION_BAR (bar), TRUE);
  gtk_widget_add_css_class (page, "tg-settings-page");
  return page;
}

static void
on_launched (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;

  if (!gtk_uri_launcher_launch_finish (GTK_URI_LAUNCHER (source), result, &error) &&
      !g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
    g_warning ("Settings: the page could not be opened (%s)", error->message);
}

static void
open_uri (GtkWidget *from, const char *uri)
{
  g_autoptr (GtkUriLauncher) launcher = gtk_uri_launcher_new (uri);

  gtk_uri_launcher_launch (launcher, GTK_WINDOW (gtk_widget_get_root (from)), NULL, on_launched, NULL);
}

/* ======== Passcode Lock: VibeGram's chat lock, as PasscodeActivity's rows ======== */

typedef struct {
  GtkWidget *page, *pin, *lock_after, *remove;
} Passcode;

static const int lock_afters[] = { 0, 60, 300, 3600 };
static const char *const lock_after_names[] = { N_("At once"), N_("After a minute"), N_("After 5 minutes"),
                                                N_("After an hour") };

static guint
lock_after_index (void)
{
  int now = g_settings_get_int (gs (), "lock-after");

  for (guint i = 0; i < G_N_ELEMENTS (lock_afters); i++)
    if (lock_afters[i] == now)
      return i;
  return 0;
}

static void
update_passcode (VgLock *lock, Passcode *p)
{
  gboolean pin = vg_lock_has_pin (lock);

  vg_tg_cell_set_title (p->pin, pin ? _("Change PIN") : _("Set a PIN"));
  gtk_widget_set_visible (p->lock_after, pin);
  gtk_widget_set_visible (p->remove, pin);
  vg_tg_cell_set_value (p->lock_after, _(lock_after_names[lock_after_index ()]));
}

static void
on_lock_after_changed (GSettings *settings, const char *key, Passcode *p)
{
  update_passcode (vg_app ()->lock, p);
}

static void
pin_set (gboolean ok, gpointer data)
{
}

static void
pin_checked (gboolean ok, gpointer data)
{
  if (ok)
    vg_ui_push (data, vg_lock_page_new (FALSE, _("Choose a PIN"), pin_set, NULL, NULL));
}

static void
open_pin (GtkWidget *from)
{
  if (vg_lock_has_pin (vg_app ()->lock))
    vg_ui_push (from, vg_lock_page_new (TRUE, _("Your PIN"), pin_checked, from, NULL));
  else
    vg_ui_push (from, vg_lock_page_new (FALSE, _("Choose a PIN"), pin_set, NULL, NULL));
}

static void
on_pin (GtkWidget *cell, Passcode *p)
{
  open_pin (p->page);
}

static void
on_lock_after_picked (guint index, gpointer data)
{
  g_settings_set_int (gs (), "lock-after", lock_afters[index]);
}

static void
open_lock_after (GtkWidget *from)
{
  const char *labels[G_N_ELEMENTS (lock_afters) + 1] = { NULL };

  for (guint i = 0; i < G_N_ELEMENTS (lock_afters); i++)
    labels[i] = _(lock_after_names[i]);
  vg_tg_choice_new (from, _("Lock again"), labels, lock_after_index (), on_lock_after_picked, NULL);
}

static void
on_lock_after (GtkWidget *cell, Passcode *p)
{
  open_lock_after (p->page);
}

static void
remove_checked (gboolean ok, gpointer data)
{
  if (ok)
    vg_lock_remove (vg_app ()->lock);
}

static void
on_remove_pin (GtkWidget *cell, Passcode *p)
{
  vg_ui_push (p->page, vg_lock_page_new (TRUE, _("Your PIN"), remove_checked, NULL, NULL));
}

static void
passcode_free (gpointer data)
{
  Passcode *p = data;

  g_signal_handlers_disconnect_by_data (gs (), p);
  g_signal_handlers_disconnect_by_data (vg_app ()->lock, p);
  g_free (p);
}

static GtkWidget *
passcode_page_new (void)
{
  Passcode *p = g_new0 (Passcode, 1);
  GtkWidget *column, *section;

  p->page = sub_page (_("Passcode Lock"), &column);
  g_object_set_data_full (G_OBJECT (p->page), "vg-passcode", p, passcode_free);
  section = vg_tg_section_new (column);
  p->pin = vg_tg_cell_new (section, NULL, _("Set a PIN"));
  vg_tg_cell_set_color (p->pin, VG_TG_WINDOW_BACKGROUND_WHITE_BLUE_TEXT4);
  g_signal_connect (p->pin, "clicked", G_CALLBACK (on_pin), p);
  p->lock_after = vg_tg_cell_new (section, NULL, _("Lock again"));
  g_signal_connect (p->lock_after, "clicked", G_CALLBACK (on_lock_after), p);
  p->remove = vg_tg_cell_new (section, NULL, _("Remove the PIN"));
  vg_tg_cell_set_color (p->remove, VG_TG_TEXT_RED_REGULAR);
  g_signal_connect (p->remove, "clicked", G_CALLBACK (on_remove_pin), p);
  vg_tg_shadow_new (column, _("Locked chats open with the PIN; their messages are hidden in the list and in "
                              "notifications. Lock a chat from its ⋮ menu, or by a long press on it in the list."));
  g_signal_connect (vg_app ()->lock, "changed", G_CALLBACK (update_passcode), p);
  g_signal_connect (gs (), "changed::lock-after", G_CALLBACK (on_lock_after_changed), p);
  update_passcode (vg_app ()->lock, p);
  return p->page;
}

/* ======== Privacy and Security ======== */

typedef struct {
  GtkWidget *page, *passcode, *kept;
} Privacy;

static void
update_privacy_passcode (VgLock *lock, Privacy *p)
{
  vg_tg_cell_set_value (p->passcode, vg_lock_has_pin (lock) ? _("On") : _("Off"));
}

static void
count_thread (GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  g_task_return_int (task, vg_app ()->history ? vg_history_count_deleted (vg_app ()->history) : 0);
}

static void
count_done (GObject *source, GAsyncResult *result, gpointer data)
{
  Privacy *p = g_object_get_data (source, "vg-privacy");
  gssize n = g_task_propagate_int (G_TASK (result), NULL);
  g_autofree char *summary = NULL;

  if (!p)
    return;
  summary = g_strdup_printf (ngettext ("%zd deleted message kept", "%zd deleted messages kept", n), n);
  vg_tg_cell_set_subtitle (p->kept, summary);
}

static void
count_kept (Privacy *p)
{
  g_autoptr (GTask) task = g_task_new (p->page, NULL, count_done, NULL);

  g_task_run_in_thread (task, count_thread);
}

static void
clear_thread (GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  if (vg_app ()->history)
    vg_history_clear (vg_app ()->history);
  g_task_return_boolean (task, TRUE);
}

static void
clear_done (GObject *source, GAsyncResult *result, gpointer data)
{
  Privacy *p = g_object_get_data (source, "vg-privacy");

  if (p)
    {
      count_kept (p);
      vg_ui_toast (p->page, _("The kept messages were deleted"));
    }
}

static void
clear_confirmed (gpointer data)
{
  Privacy *p = data;
  g_autoptr (GTask) task = g_task_new (p->page, NULL, clear_done, NULL);

  g_task_run_in_thread (task, clear_thread);
}

static void
on_clear_kept (GtkWidget *cell, Privacy *p)
{
  vg_ui_confirm (p->page, _("Delete what was kept?"),
                 _("The deleted messages and the earlier versions of edited ones that VibeGram kept on this device "
                   "go for good."),
                 _("Delete"), clear_confirmed, p);
}

static void
on_passcode (GtkWidget *cell, Privacy *p)
{
  vg_ui_push (p->page, passcode_page_new ());
}

static void
privacy_free (gpointer data)
{
  Privacy *p = data;

  g_signal_handlers_disconnect_by_data (vg_app ()->lock, p);
  g_free (p);
}

static GtkWidget *
privacy_page_new (void)
{
  Privacy *p = g_new0 (Privacy, 1);
  GtkWidget *column, *section;

  p->page = sub_page (_("Privacy and Security"), &column);
  g_object_set_data_full (G_OBJECT (p->page), "vg-privacy", p, privacy_free);
  section = vg_tg_section_new (column);
  vg_tg_header_new (section, _("Security"));
  p->passcode = vg_tg_cell_new (section, "msg2_secret", _("Passcode Lock"));
  g_signal_connect (p->passcode, "clicked", G_CALLBACK (on_passcode), p);
  g_signal_connect (vg_app ()->lock, "changed", G_CALLBACK (update_privacy_passcode), p);
  update_privacy_passcode (vg_app ()->lock, p);
  vg_tg_shadow_new (column, NULL);

  section = vg_tg_section_new (column);
  vg_tg_header_new (section, _("Kept on this device"));
  vg_tg_check_cell_new (section, _("Keep deleted messages"), _("Messages their senders delete stay, marked deleted"),
                        gs (), "keep-deleted");
  vg_tg_check_cell_new (section, _("Keep edit history"),
                        _("Long-press an edited message to see what it said before"), gs (), "keep-edits");
  p->kept = vg_tg_cell_new (section, NULL, _("Delete what was kept"));
  vg_tg_cell_set_color (p->kept, VG_TG_TEXT_RED_REGULAR);
  g_signal_connect (p->kept, "clicked", G_CALLBACK (on_clear_kept), p);
  count_kept (p);
  vg_tg_shadow_new (column, _("What VibeGram keeps stays in its own folder on this device, and is never sent "
                              "anywhere. Messages set to disappear (self-destructing, or deleted by a timer) are never "
                              "kept."));
  return p->page;
}

/* ======== Notifications ======== */

static GtkWidget *
notifications_page_new (void)
{
  GtkWidget *column, *section, *page = sub_page (_("Notifications"), &column);

  section = vg_tg_section_new (column);
  vg_tg_header_new (section, _("Message notifications"));
  vg_tg_check_cell_new (section, _("Notifications"), _("For new messages in chats that are not muted"), gs (),
                        "notifications");
  vg_tg_check_cell_new (section, _("Message Preview"), _("The sender and the text in the notification"), gs (),
                        "notification-preview");
  vg_tg_shadow_new (column, NULL);
  section = vg_tg_section_new (column);
  vg_tg_header_new (section, _("Other"));
  vg_tg_check_cell_new (section, _("Run in the background"),
                        _("VibeGram stays running when its window is closed, and starts with the phone, so that new "
                          "messages are notified"), gs (), "background");
  vg_tg_shadow_new (column, NULL);
  return page;
}

/* ======== Chat Settings (ThemeActivity's basic page) ======== */

typedef struct {
  GtkWidget   *page, *text_scale, *text_value, *corner_scale, *corner_value, *night, *swipe;
  gboolean     syncing;
  VgBubbleHost preview;       /* the sample messages' */
  VgMessage   *reply_sample;  /* the message the incoming sample replies to */
} ChatSettings;

static const char *const theme_ids[] = { "system", "light", "dark" };
static const char *const theme_names[] = { N_("System default"), N_("Off"), N_("On") };

static guint
theme_index (void)
{
  g_autofree char *now = g_settings_get_string (gs (), "theme");

  for (guint i = 0; i < G_N_ELEMENTS (theme_ids); i++)
    if (g_str_equal (now, theme_ids[i]))
      return i;
  return 0;
}

static void
on_theme_picked (guint index, gpointer data)
{
  g_settings_set_string (gs (), "theme", theme_ids[index]);
}

static void
open_theme (GtkWidget *from)
{
  const char *labels[G_N_ELEMENTS (theme_ids) + 1] = { NULL };

  for (guint i = 0; i < G_N_ELEMENTS (theme_ids); i++)
    labels[i] = _(theme_names[i]);
  vg_tg_choice_new (from, _("Night Mode"), labels, theme_index (), on_theme_picked, NULL);
}

/* the chat list's swipe (SwipeGestureSettingsView), in its order */
static const char *const swipe_ids[] = { "pin", "read", "archive", "mute", "delete", "folders" };
static const char *const swipe_names[] = { N_("Pin"), N_("Read"), N_("Archive"), N_("Mute"), N_("Delete"),
                                           N_("Change Folder") };

/* the one in use: unset is Change Folder with folders, else Archive, and Change Folder without folders Archive */
static guint
swipe_now (void)
{
  g_autofree char *now = g_settings_get_string (gs (), "chat-swipe-action");
  GArray *folders = vg_app ()->store ? vg_store_get_folders (vg_app ()->store) : NULL;
  gboolean has_folders = folders && folders->len > 0;

  for (guint i = 0; i < G_N_ELEMENTS (swipe_ids); i++)
    if (g_str_equal (now, swipe_ids[i]))
      return g_str_equal (swipe_ids[i], "folders") && !has_folders ? 2 : i;
  return has_folders ? 5 : 2;
}

static void
on_swipe_picked (guint index, gpointer data)
{
  g_settings_set_string (gs (), "chat-swipe-action", swipe_ids[index]);
}

static void
open_swipe (GtkWidget *from)
{
  const char *labels[G_N_ELEMENTS (swipe_ids) + 1] = { NULL };

  for (guint i = 0; i < G_N_ELEMENTS (swipe_ids); i++)
    labels[i] = _(swipe_names[i]);
  vg_tg_choice_new (from, _("Chat list swipe gesture"), labels, swipe_now (), on_swipe_picked, NULL);
}

static void
update_chat_values (GSettings *settings, const char *key, ChatSettings *c)
{
  vg_tg_cell_set_value (c->night, _(theme_names[theme_index ()]));
  vg_tg_cell_set_value (c->swipe, _(swipe_names[swipe_now ()]));
}

static void
update_text_size (GSettings *settings, const char *key, ChatSettings *c)
{
  int size = vg_text_size_from_scale (g_settings_get_double (settings, "text-scale"));
  int corners = g_settings_get_int (settings, "message-corners");
  char value[16];

  c->syncing = TRUE;
  gtk_range_set_value (GTK_RANGE (c->text_scale), size);
  gtk_range_set_value (GTK_RANGE (c->corner_scale), corners);
  c->syncing = FALSE;
  g_snprintf (value, sizeof value, "%d", size);
  gtk_label_set_text (GTK_LABEL (c->text_value), value);
  g_snprintf (value, sizeof value, "%d", corners);
  gtk_label_set_text (GTK_LABEL (c->corner_value), value);
}

static void
on_text_size_moved (GtkRange *range, ChatSettings *c)
{
  int value = (int) round (gtk_range_get_value (range));

  if (c->syncing)
    return;
  if (range == GTK_RANGE (c->text_scale))
    {
      if (vg_text_size_from_scale (g_settings_get_double (gs (), "text-scale")) != value)
        g_settings_set_double (gs (), "text-scale", vg_text_size_scale (value));
    }
  else if (g_settings_get_int (gs (), "message-corners") != value)
    g_settings_set_int (gs (), "message-corners", value);
}

static VgMessage *
preview_reply (VgBubbleHost *host, VgMessage *message)
{
  ChatSettings *c = (ChatSettings *) (gpointer) ((char *) host - G_STRUCT_OFFSET (ChatSettings, preview));

  return message->reply_to_id ? c->reply_sample : NULL;
}

static void
preview_activate (VgBubbleHost *host, VgBubble *bubble, VgArea area, const char *url)
{
}

static int
preview_voice (VgBubbleHost *host, VgMessage *message, double *progress)
{
  return 0;
}

/* a sample message, as TDLib would send it: a minute or two ago, read */
static VgMessage *
sample_message (gint64 id, const char *text, gboolean outgoing)
{
  g_autoptr (JsonBuilder) b = json_builder_new ();
  g_autoptr (JsonNode) root = NULL;
  VgMessage *m;

  json_builder_begin_object (b);
  json_builder_set_member_name (b, "@type");
  json_builder_add_string_value (b, "message");
  json_builder_set_member_name (b, "id");
  json_builder_add_int_value (b, id);
  json_builder_set_member_name (b, "date");
  json_builder_add_int_value (b, g_get_real_time () / G_USEC_PER_SEC - 60 * (3 - id));
  json_builder_set_member_name (b, "is_outgoing");
  json_builder_add_boolean_value (b, outgoing);
  json_builder_set_member_name (b, "content");
  json_builder_begin_object (b);
  json_builder_set_member_name (b, "@type");
  json_builder_add_string_value (b, "messageText");
  json_builder_set_member_name (b, "text");
  json_builder_begin_object (b);
  json_builder_set_member_name (b, "@type");
  json_builder_add_string_value (b, "formattedText");
  json_builder_set_member_name (b, "text");
  json_builder_add_string_value (b, text);
  json_builder_end_object (b);
  json_builder_end_object (b);
  json_builder_end_object (b);
  root = json_builder_get_root (b);
  m = vg_message_new_from_json (json_node_get_object (root));
  m->series_first = m->series_last = TRUE;
  return m;
}

static GtkWidget *
preview_bubble (ChatSettings *c, VgMessage *m)
{
  GtkWidget *bubble = vg_bubble_new (&c->preview);

  vg_bubble_bind (VG_BUBBLE (bubble), m);
  gtk_widget_set_can_target (bubble, FALSE);
  g_object_unref (m);
  return bubble;
}

/* a slider of Telegram's (SeekBarView, 38 dp, 5 dp in) with its value 39 dp from the end */
static void
slider_row (GtkWidget *section, const char *name, int min, int max, GtkWidget **scale, GtkWidget **value,
            ChatSettings *c)
{
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);

  gtk_widget_add_css_class (row, "tg-slider-row");
  *scale = gtk_scale_new_with_range (GTK_ORIENTATION_HORIZONTAL, min, max, 1);
  gtk_scale_set_draw_value (GTK_SCALE (*scale), FALSE);
  gtk_range_set_round_digits (GTK_RANGE (*scale), 0);
  gtk_widget_set_hexpand (*scale, TRUE);
  gtk_widget_set_valign (*scale, GTK_ALIGN_CENTER);
  gtk_accessible_update_property (GTK_ACCESSIBLE (*scale), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
  gtk_box_append (GTK_BOX (row), *scale);
  *value = gtk_label_new (NULL);
  gtk_widget_add_css_class (*value, "tg-slider-value");
  gtk_label_set_xalign (GTK_LABEL (*value), 0.5f);
  gtk_box_append (GTK_BOX (row), *value);
  g_signal_connect (*scale, "value-changed", G_CALLBACK (on_text_size_moved), c);
  gtk_box_append (GTK_BOX (section), row);
}

static void
on_night (GtkWidget *cell, ChatSettings *c)
{
  open_theme (c->page);
}

static void
on_swipe (GtkWidget *cell, ChatSettings *c)
{
  open_swipe (c->page);
}

static void
chat_settings_free (gpointer data)
{
  ChatSettings *c = data;

  g_signal_handlers_disconnect_by_data (gs (), c);
  g_clear_object (&c->preview.chat);
  g_clear_object (&c->reply_sample);
  g_free (c);
}

static GtkWidget *
chat_settings_page_new (void)
{
  ChatSettings *c = g_new0 (ChatSettings, 1);
  GtkWidget *column, *section, *preview = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *overlay = gtk_overlay_new ();
  VgMessage *question;

  c->page = sub_page (_("Chat Settings"), &column);
  g_object_set_data_full (G_OBJECT (c->page), "vg-chat-settings", c, chat_settings_free);

  section = vg_tg_section_new (column);
  vg_tg_header_new (section, _("Message text size"));
  slider_row (section, _("Message text size"), VG_TEXT_SIZE_MIN, VG_TEXT_SIZE_MAX, &c->text_scale, &c->text_value, c);
  /* the messages on the wallpaper, at the size and corners picked as they change (every bubble follows them):
   * Telegram's, an incoming question replying to an outgoing greeting, then the answer */
  c->preview.chat = g_object_new (VG_TYPE_CHAT, NULL);
  c->preview.chat->last_read_outbox = G_MAXINT64;
  c->preview.reply = preview_reply;
  c->preview.activate = preview_activate;
  c->preview.voice = preview_voice;
  c->reply_sample = sample_message (1, _("Good morning! 👋"), TRUE);
  gtk_widget_add_css_class (preview, "vg-text-preview");
  question = sample_message (2, _("Do you know what time it is?"), FALSE);
  question->reply_to_id = c->reply_sample->id;
  gtk_box_append (GTK_BOX (preview), preview_bubble (c, question));
  gtk_box_append (GTK_BOX (preview), preview_bubble (c, sample_message (3, _("It's morning in Tokyo 😎"), TRUE)));
  gtk_overlay_set_child (GTK_OVERLAY (overlay), vg_tg_wallpaper_new ());
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), preview);
  gtk_overlay_set_measure_overlay (GTK_OVERLAY (overlay), preview, TRUE);
  gtk_widget_add_css_class (overlay, "tg-text-preview-card");
  gtk_widget_set_overflow (overlay, GTK_OVERFLOW_HIDDEN);
  gtk_box_append (GTK_BOX (section), overlay);
  vg_tg_shadow_new (column, _("The message text size changes the messages in chats. All of VibeGram's text also "
                              "follows the system's font size."));

  section = vg_tg_section_new (column);
  vg_tg_header_new (section, _("Message corners"));
  slider_row (section, _("Message corners"), 0, VG_CORNERS_MAX, &c->corner_scale, &c->corner_value, c);
  vg_tg_shadow_new (column, NULL);

  section = vg_tg_section_new (column);
  vg_tg_header_new (section, _("Chat list swipe gesture"));
  c->swipe = vg_tg_cell_new (section, NULL, _("Swipe to the left"));
  g_signal_connect (c->swipe, "clicked", G_CALLBACK (on_swipe), c);
  vg_tg_shadow_new (column, _("Set up which action you want to perform each time you swipe to left in the chat "
                              "list."));

  section = vg_tg_section_new (column);
  c->night = vg_tg_cell_new (section, NULL, _("Night Mode"));
  g_signal_connect (c->night, "clicked", G_CALLBACK (on_night), c);
  vg_tg_shadow_new (column, NULL);

  update_text_size (gs (), "text-scale", c);
  update_chat_values (gs (), "theme", c);
  g_signal_connect (gs (), "changed::text-scale", G_CALLBACK (update_text_size), c);
  g_signal_connect (gs (), "changed::message-corners", G_CALLBACK (update_text_size), c);
  g_signal_connect (gs (), "changed::theme", G_CALLBACK (update_chat_values), c);
  g_signal_connect (gs (), "changed::chat-swipe-action", G_CALLBACK (update_chat_values), c);
  return c->page;
}

/* ======== Log Out (LogoutActivity) ======== */

static void
log_out_confirmed (gpointer data)
{
  vg_td_send (vg_app ()->td, vg_req ("logOut"), NULL, NULL);
}

static void
confirm_log_out (GtkWidget *from)
{
  vg_ui_confirm (from, _("Log out"),
                 _("Are you sure you want to log out?\n\nVibeGram forgets this account on this device: its chats and "
                   "its files. What was kept of deleted messages stays until you clear it."),
                 _("Log out"), log_out_confirmed, NULL);
}

static void
on_log_out_cell (GtkWidget *cell, gpointer page)
{
  confirm_log_out (page);
}

static void
on_alt_passcode (GtkWidget *cell, gpointer page)
{
  vg_ui_push (page, passcode_page_new ());
}

static void
on_alt_cache (GtkWidget *cell, gpointer page)
{
  vg_storage_confirm_clear (page);
}

static GtkWidget *
log_out_page_new (void)
{
  GtkWidget *column, *section, *cell, *page = sub_page (_("Log Out"), &column);

  section = vg_tg_section_new (column);
  vg_tg_header_new (section, _("Alternative options"));
  cell = vg_tg_cell_new (section, "msg_permissions", _("Set a Passcode"));
  vg_tg_cell_set_subtitle (cell, _("Lock chats with a PIN so that others can't open them."));
  g_signal_connect (cell, "clicked", G_CALLBACK (on_alt_passcode), page);
  cell = vg_tg_cell_new (section, "msg_clearcache", _("Clear Cache"));
  vg_tg_cell_set_subtitle (cell, _("Free up disk space on your device; your media will stay in the cloud."));
  g_signal_connect (cell, "clicked", G_CALLBACK (on_alt_cache), page);
  vg_tg_shadow_new (column, NULL);
  section = vg_tg_section_new (column);
  cell = vg_tg_cell_new (section, NULL, _("Log Out"));
  vg_tg_cell_set_color (cell, VG_TG_TEXT_RED_REGULAR);
  g_signal_connect (cell, "clicked", G_CALLBACK (on_log_out_cell), page);
  vg_tg_shadow_new (column, _("Logging out removes this account from VibeGram on this device. You stay signed in "
                              "on your other devices."));
  return page;
}

/* ======== Account (UserInfoActivity) ======== */

typedef struct {
  GtkWidget *page, *first, *last, *bio, *bio_left;
  int        bio_max;
  char      *was_first, *was_last, *was_bio;
  char      *now[3];          /* the fields' texts as they are typed: the widgets are gone when the page is freed */
} Account;

static GtkWidget *
edit_cell (GtkWidget *section, const char *hint, int max)
{
  GtkWidget *text = gtk_text_new ();

  gtk_text_set_placeholder_text (GTK_TEXT (text), hint);
  if (max > 0)
    gtk_text_set_max_length (GTK_TEXT (text), max);
  gtk_widget_add_css_class (text, "tg-edit-cell");
  gtk_accessible_update_property (GTK_ACCESSIBLE (text), GTK_ACCESSIBLE_PROPERTY_LABEL, hint, -1);
  gtk_box_append (GTK_BOX (section), text);
  return text;
}

/* EditTextCell's limit: what is left, 15.33 sp in dialogSearchHint (text_RedRegular at none), only once there is
 * text */
static void
update_bio_left (Account *a)
{
  const char *bio = a->now[2] ? a->now[2] : "";
  int left = a->bio_max - (int) g_utf8_strlen (bio, -1);
  g_autofree char *text = *bio ? g_strdup_printf ("%d", left) : g_strdup ("");

  gtk_label_set_text (GTK_LABEL (a->bio_left), text);
  if (left <= 0)
    gtk_widget_add_css_class (a->bio_left, "tg-limit-none");
  else
    gtk_widget_remove_css_class (a->bio_left, "tg-limit-none");
}

static void
on_edited (GtkEditable *text, Account *a)
{
  int i = text == GTK_EDITABLE (a->first) ? 0 : text == GTK_EDITABLE (a->last) ? 1 : 2;

  g_free (a->now[i]);
  a->now[i] = g_strdup (gtk_editable_get_text (text));
  if (i == 2)
    update_bio_left (a);
}

static void
on_full_info (VgEvent *answer, gpointer owner)
{
  Account *a = g_object_get_data (owner, "vg-account");
  JsonObject *o = answer->json ? json_node_get_object (answer->json) : NULL;
  JsonObject *bio = o && json_object_has_member (o, "bio") && JSON_NODE_HOLDS_OBJECT (json_object_get_member (o, "bio"))
                  ? json_object_get_object_member (o, "bio") : NULL;

  if (!a || g_strcmp0 (answer->type, "userFullInfo") != 0)
    return;
  g_free (a->was_bio);
  a->was_bio = g_strdup (bio ? json_object_get_string_member_with_default (bio, "text", "") : "");
  gtk_editable_set_text (GTK_EDITABLE (a->bio), a->was_bio);
}

/* a new bio is in no update the store follows: the account's user-changed tells the pages showing it (the Profile
 * tab's) */
static void
on_bio_set (VgEvent *answer, gpointer owner)
{
  if (g_strcmp0 (answer->type, "ok") == 0)
    g_signal_emit_by_name (owner, "user-changed", vg_store_get_my_id (VG_STORE (owner)));
}

/* the name and the bio saved as the page goes, as UserInfoActivity saves them */
static void
account_free (gpointer data)
{
  Account *a = data;
  g_autofree char *first = g_strstrip (g_strdup (a->now[0] ? a->now[0] : ""));
  g_autofree char *last = g_strstrip (g_strdup (a->now[1] ? a->now[1] : ""));

  if (*first && (g_strcmp0 (first, a->was_first) != 0 || g_strcmp0 (last, a->was_last) != 0))
    {
      JsonObject *req = vg_req ("setName");

      json_object_set_string_member (req, "first_name", first);
      json_object_set_string_member (req, "last_name", last);
      vg_td_send (vg_app ()->td, req, NULL, NULL);
    }
  if (a->was_bio && a->now[2] && g_strcmp0 (a->now[2], a->was_bio) != 0)
    {
      JsonObject *req = vg_req ("setBio");

      json_object_set_string_member (req, "bio", a->now[2]);
      vg_td_send (vg_app ()->td, req, on_bio_set, vg_app ()->store);
    }
  g_free (a->was_first);
  g_free (a->was_last);
  g_free (a->was_bio);
  for (int i = 0; i < 3; i++)
    g_free (a->now[i]);
  g_free (a);
}

static void
on_copy (GtkWidget *cell, gpointer data)
{
  const char *text = vg_tg_cell_get_title (cell);

  if (!text || !*text)
    return;
  gdk_clipboard_set_text (gtk_widget_get_clipboard (cell), text);
  vg_ui_toast (cell, _("Copied to clipboard"));
}

static void
on_account_log_out (GtkWidget *cell, gpointer page)
{
  vg_ui_push (page, log_out_page_new ());
}

static GtkWidget *
account_page_new (void)
{
  Account *a = g_new0 (Account, 1);
  gint64 me = vg_store_get_my_id (vg_app ()->store);
  const VgUserData *user = vg_store_get_user (vg_app ()->store, me);
  GtkWidget *column, *section, *cell;
  JsonObject *req;

  a->page = sub_page (_("Account"), &column);
  a->was_first = g_strdup (user && user->first_name ? user->first_name : "");
  a->was_last = g_strdup (user && user->last_name ? user->last_name : "");
  section = vg_tg_section_new (column);
  vg_tg_header_new (section, _("Your name"));
  a->first = edit_cell (section, _("First name"), 64);
  gtk_editable_set_text (GTK_EDITABLE (a->first), a->was_first);
  a->last = edit_cell (section, _("Last name"), 64);
  gtk_editable_set_text (GTK_EDITABLE (a->last), a->was_last);
  vg_tg_shadow_new (column, NULL);
  section = vg_tg_section_new (column);
  /* TDLib's bio_length_max: 70, 140 with Premium */
  a->bio_max = user && user->premium ? 140 : 70;
  {
    GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);

    gtk_widget_add_css_class (row, "tg-edit-row");
    /* the count stays at the end on the right in either direction, as EditTextCell's (gravity RIGHT) */
    gtk_widget_set_direction (row, GTK_TEXT_DIR_LTR);
    gtk_box_append (GTK_BOX (section), row);
    a->bio = edit_cell (row, _("Bio"), a->bio_max);
    gtk_widget_set_hexpand (a->bio, TRUE);
    a->bio_left = gtk_label_new (NULL);
    gtk_label_set_xalign (GTK_LABEL (a->bio_left), 1);
    gtk_widget_set_valign (a->bio_left, GTK_ALIGN_END);
    gtk_widget_add_css_class (a->bio_left, "tg-limit");
    gtk_box_append (GTK_BOX (row), a->bio_left);
  }
  vg_tg_shadow_new (column, _("You can add a few lines about yourself. Anyone who opens your profile will see this "
                              "text."));
  g_object_set_data_full (G_OBJECT (a->page), "vg-account", a, account_free);
  for (GtkWidget **f = (GtkWidget *[]) { a->first, a->last, a->bio, NULL }; *f; f++)
    {
      on_edited (GTK_EDITABLE (*f), a);
      g_signal_connect (*f, "changed", G_CALLBACK (on_edited), a);
    }

  section = vg_tg_section_new (column);
  vg_tg_header_new (section, _("Your Info"));
  if (user && user->phone && *user->phone)
    {
      g_autofree char *phone = vg_format_phone (user->phone);

      cell = vg_tg_setting_cell_new (section, "settings_calls", GREEN_TOP, GREEN_BOTTOM, phone, _("Phone number"));
      g_signal_connect (cell, "clicked", G_CALLBACK (on_copy), NULL);
    }
  if (user && user->username && *user->username)
    {
      g_autofree char *name = g_strdup_printf ("@%s", user->username);

      cell = vg_tg_setting_cell_new (section, "filled_chatlist_mention", ORANGE_TOP, ORANGE_BOTTOM, name,
                                     _("Username"));
      g_signal_connect (cell, "clicked", G_CALLBACK (on_copy), NULL);
    }
  vg_tg_shadow_new (column, NULL);
  section = vg_tg_section_new (column);
  cell = vg_tg_cell_new (section, "msg_leave", _("Log Out"));
  vg_tg_cell_set_color (cell, VG_TG_TEXT_RED_REGULAR);
  g_signal_connect (cell, "clicked", G_CALLBACK (on_account_log_out), a->page);
  vg_tg_shadow_new (column, NULL);

  req = vg_req ("getUserFullInfo");
  json_object_set_int_member (req, "user_id", me);
  vg_td_send (vg_app ()->td, req, on_full_info, a->page);
  return a->page;
}

GtkWidget *
vg_settings_account_page_new (void)
{
  return account_page_new ();
}

/* ======== Settings (SettingsActivity) ======== */

/* the camera button: a 34 dp circle of windowBackgroundGray, the 30 dp one of featuredStickers_addButton in it, the
 * 22 dp filled_premium_camera */
#define VG_TYPE_SETTINGS_CAMERA (vg_settings_camera_get_type ())
G_DECLARE_FINAL_TYPE (VgSettingsCamera, vg_settings_camera, VG, SETTINGS_CAMERA, GtkWidget)

struct _VgSettingsCamera {
  GtkWidget parent;
};

G_DEFINE_FINAL_TYPE (VgSettingsCamera, vg_settings_camera, GTK_TYPE_WIDGET)

static void
vg_settings_camera_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  GdkRGBA ring = vg_tg_color (VG_TG_WINDOW_BACKGROUND_GRAY), fill = vg_tg_color (VG_TG_FEATURED_STICKERS_ADD_BUTTON);
  GdkRGBA white = vg_tg_color (VG_TG_AVATAR_TEXT);

  vg_draw_rect (snapshot, 0, 0, CAMERA, CAMERA, CAMERA / 2.0, &ring);
  vg_draw_rect (snapshot, 2, 2, CAMERA - 4, CAMERA - 4, (CAMERA - 4) / 2.0, &fill);
  vg_tg_icon_snapshot (snapshot, widget, "filled_premium_camera", (CAMERA - 22) / 2.0, (CAMERA - 22) / 2.0, 22, &white);
}

static void
vg_settings_camera_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *min, int *nat,
                            int *min_baseline, int *nat_baseline)
{
  *min = *nat = CAMERA;
}

static void
vg_settings_camera_class_init (VgSettingsCameraClass *klass)
{
  GTK_WIDGET_CLASS (klass)->snapshot = vg_settings_camera_snapshot;
  GTK_WIDGET_CLASS (klass)->measure = vg_settings_camera_measure;
}

static void
vg_settings_camera_init (VgSettingsCamera *self)
{
  gtk_widget_set_can_target (GTK_WIDGET (self), FALSE);
}

/* topView: the picture, the camera button, the name and the phone and username, where SettingsActivity puts them */
#define VG_TYPE_SETTINGS_TOP (vg_settings_top_get_type ())
G_DECLARE_FINAL_TYPE (VgSettingsTop, vg_settings_top, VG, SETTINGS_TOP, GtkWidget)

struct _VgSettingsTop {
  GtkWidget  parent;
  GtkWidget *avatar_button, *avatar, *camera, *title, *subtitle;   /* avatar: avatar_button's child */
};

G_DEFINE_FINAL_TYPE (VgSettingsTop, vg_settings_top, GTK_TYPE_WIDGET)

static void
vg_settings_top_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *min, int *nat,
                         int *min_baseline, int *nat_baseline)
{
  *min = *nat = orientation == GTK_ORIENTATION_VERTICAL ? TOP_H : 0;
}

static void
place (GtkWidget *child, double x, double y, int w)
{
  int h;

  gtk_widget_measure (child, GTK_ORIENTATION_VERTICAL, w, NULL, &h, NULL, NULL);
  gtk_widget_allocate (child, w, h, -1, gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (x, y)));
}

static void
vg_settings_top_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  VgSettingsTop *self = VG_SETTINGS_TOP (widget);
  double x = floor ((width - AVATAR) / 2.0);

  gtk_widget_allocate (self->avatar_button, AVATAR, AVATAR, -1,
                       gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (x, AVATAR_Y)));
  gtk_widget_allocate (self->camera, CAMERA, CAMERA, -1,
                       gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (x + CAMERA_AT, AVATAR_Y + CAMERA_AT)));
  place (self->title, 16, TITLE_Y, MAX (1, width - 32));
  place (self->subtitle, 16, SUBTITLE_Y, MAX (1, width - 32));
}

static void
vg_settings_top_dispose (GObject *object)
{
  VgSettingsTop *self = VG_SETTINGS_TOP (object);

  self->avatar = NULL;
  g_clear_pointer (&self->avatar_button, gtk_widget_unparent);
  g_clear_pointer (&self->camera, gtk_widget_unparent);
  g_clear_pointer (&self->title, gtk_widget_unparent);
  g_clear_pointer (&self->subtitle, gtk_widget_unparent);
  G_OBJECT_CLASS (vg_settings_top_parent_class)->dispose (object);
}

static void
vg_settings_top_class_init (VgSettingsTopClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = vg_settings_top_dispose;
  GTK_WIDGET_CLASS (klass)->measure = vg_settings_top_measure;
  GTK_WIDGET_CLASS (klass)->size_allocate = vg_settings_top_size_allocate;
}

static void
vg_settings_top_init (VgSettingsTop *self)
{
}

typedef struct {
  GtkWidget *page, *bar, *fade, *list, *top, *version, *more;
  GPtrArray *account_only;    /* GtkWidget: shown only when signed in */
  VgTgAnim  *titles;
  gboolean   titles_shown;
} Settings;

static Settings *
settings_of (GtkWidget *widget)
{
  return widget ? g_object_get_data (G_OBJECT (widget), "vg-settings") : NULL;
}

static void
update_me (Settings *s)
{
  VgSettingsTop *top = VG_SETTINGS_TOP (s->top);
  gint64 me = vg_store_get_my_id (vg_app ()->store);
  const VgUserData *user = me ? vg_store_get_user (vg_app ()->store, me) : NULL;
  g_autofree char *name = me ? vg_store_user_name (vg_app ()->store, me) : g_strdup ("");
  g_autoptr (GString) line = g_string_new (NULL);
  /* the account's picture as a user's (its own chat is Saved Messages): its photo or its initials */
  g_autoptr (VgChat) face = g_object_new (VG_TYPE_CHAT, NULL);

  face->id = me;
  face->title = g_strdup (name);
  if (user)
    {
      vg_file_info_copy (&face->photo, &user->photo);
      face->photo_mini = user->photo_mini ? g_bytes_ref (user->photo_mini) : NULL;
    }
  vg_avatar_set_chat (VG_AVATAR (top->avatar), face);
  gtk_label_set_text (GTK_LABEL (top->title), name);
  if (user && user->phone && *user->phone)
    {
      g_autofree char *phone = vg_format_phone (user->phone);

      g_string_append (line, phone);
    }
  if (user && user->username && *user->username)
    g_string_append_printf (line, "%s@%s", line->len ? " • " : "", user->username);
  gtk_label_set_text (GTK_LABEL (top->subtitle), line->str);
}

static void
on_user_changed (VgStore *store, gint64 id, Settings *s)
{
  if (id == vg_store_get_my_id (store))
    update_me (s);
}

/* the profile picture: one chosen from the files (ImageUpdater's gallery), sent as setProfilePhoto */
static void
on_photo_chosen (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GFile) file = gtk_file_dialog_open_finish (GTK_FILE_DIALOG (source), result, NULL);
  g_autofree char *path = file ? g_file_get_path (file) : NULL;
  JsonObject *req, *photo, *input;

  if (!path)
    return;
  req = vg_req ("setProfilePhoto");
  photo = json_object_new ();
  input = json_object_new ();
  json_object_set_string_member (input, "@type", "inputFileLocal");
  json_object_set_string_member (input, "path", path);
  json_object_set_string_member (photo, "@type", "inputChatPhotoStatic");
  json_object_set_object_member (photo, "photo", input);
  json_object_set_object_member (req, "photo", photo);
  json_object_set_boolean_member (req, "is_public", FALSE);
  vg_td_send (vg_app ()->td, req, NULL, NULL);
}

void
vg_settings_choose_photo (GtkWidget *from)
{
  g_autoptr (GtkFileDialog) dialog = gtk_file_dialog_new ();
  g_autoptr (GtkFileFilter) filter = gtk_file_filter_new ();
  g_autoptr (GListStore) filters = g_list_store_new (GTK_TYPE_FILE_FILTER);

  gtk_file_filter_set_name (filter, _("Pictures"));
  gtk_file_filter_add_mime_type (filter, "image/jpeg");
  gtk_file_filter_add_mime_type (filter, "image/png");
  gtk_file_filter_add_mime_type (filter, "image/webp");
  g_list_store_append (filters, filter);
  gtk_file_dialog_set_filters (dialog, G_LIST_MODEL (filters));
  gtk_file_dialog_set_title (dialog, _("Set Profile Photo"));
  gtk_file_dialog_open (dialog, GTK_WINDOW (gtk_widget_get_root (from)), NULL, on_photo_chosen, NULL);
}

static void
on_avatar (GtkWidget *button, Settings *s)
{
  vg_settings_choose_photo (button);
}

static GtkWidget *
top_new (Settings *s)
{
  VgSettingsTop *top = g_object_new (VG_TYPE_SETTINGS_TOP, NULL);

  top->avatar = vg_avatar_new (AVATAR);
  top->avatar_button = vibeos_pressable_new (top->avatar);
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (top->avatar_button), VIBEOS_RIPPLE_BOUNDED, AVATAR / 2.0);
  gtk_accessible_update_property (GTK_ACCESSIBLE (top->avatar_button), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  _("Set Profile Photo"), -1);
  g_signal_connect (top->avatar_button, "clicked", G_CALLBACK (on_avatar), s);
  gtk_widget_set_parent (top->avatar_button, GTK_WIDGET (top));
  top->camera = vibeos_pressable_new (g_object_new (VG_TYPE_SETTINGS_CAMERA, NULL));
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (top->camera), VIBEOS_RIPPLE_BOUNDED, CAMERA / 2.0);
  gtk_accessible_update_property (GTK_ACCESSIBLE (top->camera), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Set Profile Photo"),
                                  -1);
  g_signal_connect (top->camera, "clicked", G_CALLBACK (on_avatar), s);
  gtk_widget_set_parent (top->camera, GTK_WIDGET (top));
  top->title = gtk_label_new (NULL);
  gtk_label_set_ellipsize (GTK_LABEL (top->title), PANGO_ELLIPSIZE_END);
  gtk_label_set_single_line_mode (GTK_LABEL (top->title), TRUE);
  gtk_widget_add_css_class (top->title, "tg-settings-name");
  gtk_widget_set_parent (top->title, GTK_WIDGET (top));
  top->subtitle = gtk_label_new (NULL);
  gtk_label_set_ellipsize (GTK_LABEL (top->subtitle), PANGO_ELLIPSIZE_END);
  gtk_label_set_single_line_mode (GTK_LABEL (top->subtitle), TRUE);
  gtk_widget_add_css_class (top->subtitle, "tg-settings-phone");
  gtk_widget_set_parent (top->subtitle, GTK_WIDGET (top));
  return GTK_WIDGET (top);
}

/* the bar's title and the fade under it, as SettingsActivity.updateActionBarVisible shows them */
static void
on_titles (VgTgAnim *anim, double value, gpointer data)
{
  Settings *s = data;

  vg_tg_action_bar_set_titles_alpha (VG_TG_ACTION_BAR (s->bar), value);
  gtk_widget_set_opacity (s->fade, value);
}

static void
update_titles (Settings *s, gboolean animate)
{
  GtkAdjustment *adj = spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (s->list));
  gboolean shown = !gtk_widget_get_visible (s->top) ||
                   12 + TOP_H - gtk_adjustment_get_value (adj) < VG_TG_ACTION_BAR_HEIGHT;

  if (shown == s->titles_shown && (animate || !vg_tg_anim_is_running (s->titles)))
    return;
  s->titles_shown = shown;
  if (animate)
    vg_tg_anim_start (s->titles, vg_tg_anim_get_value (s->titles), shown ? 1 : 0, TITLES_MS, 0, VG_TG_EASE_OUT_QUINT);
  else
    {
      vg_tg_anim_stop (s->titles);
      on_titles (s->titles, shown ? 1 : 0, s);
    }
}

static void
on_scrolled (GtkAdjustment *adj, Settings *s)
{
  update_titles (s, TRUE);
}

static void
update_signed_in (VgStore *store, Settings *s)
{
  gboolean in = signed_in ();

  for (guint i = 0; i < s->account_only->len; i++)
    gtk_widget_set_visible (s->account_only->pdata[i], in);
  if (in)
    update_me (s);
  update_titles (s, FALSE);
}

static void
on_account (GtkWidget *cell, Settings *s)
{
  vg_ui_push (s->page, account_page_new ());
}

static void
on_chat (GtkWidget *cell, Settings *s)
{
  vg_ui_push (s->page, chat_settings_page_new ());
}

static void
on_privacy (GtkWidget *cell, Settings *s)
{
  vg_ui_push (s->page, privacy_page_new ());
}

static void
on_notifications (GtkWidget *cell, Settings *s)
{
  vg_ui_push (s->page, notifications_page_new ());
}

static void
on_data (GtkWidget *cell, Settings *s)
{
  vg_ui_push (s->page, vg_storage_page_new ());
}

static void
on_folders (GtkWidget *cell, Settings *s)
{
  vg_ui_push (s->page, vg_folders_page_new ());
}

static void
on_devices (GtkWidget *cell, Settings *s)
{
  vg_ui_push (s->page, vg_sessions_page_new ());
}

static void
on_faq (GtkWidget *cell, Settings *s)
{
  open_uri (cell, "https://telegram.org/faq");
}

static void
on_policy (GtkWidget *cell, Settings *s)
{
  open_uri (cell, "https://telegram.org/privacy");
}

static void
act_log_out (gpointer data)
{
  Settings *s = data;

  vg_ui_push (s->page, log_out_page_new ());
}

static void
on_more (GtkWidget *button, Settings *s)
{
  VgTgItemOptions *menu = vg_tg_item_options_new ();

  vg_tg_item_options_add (menu, "msg_leave", _("Log Out"), act_log_out, s);
  vg_tg_item_options_present (menu, button);
}

static void
settings_free (gpointer data)
{
  Settings *s = data;

  g_signal_handlers_disconnect_by_data (vg_app ()->store, s);
  g_clear_pointer (&s->titles, vg_tg_anim_free);
  g_ptr_array_unref (s->account_only);
  g_free (s);
}

/* a SettingCell of the first section, shown only when signed in when `account` */
static GtkWidget *
setting (Settings *s, GtkWidget *section, const char *icon, guint32 top, guint32 bottom, const char *title,
         const char *subtitle, GCallback clicked, gboolean account)
{
  GtkWidget *cell = vg_tg_setting_cell_new (section, icon, top, bottom, title, subtitle);

  g_signal_connect (cell, "clicked", clicked, s);
  if (account)
    g_ptr_array_add (s->account_only, cell);
  return cell;
}

GtkWidget *
vg_settings_page_new (void)
{
  Settings *s = g_new0 (Settings, 1);
  GtkWidget *column, *section, *overlay = gtk_overlay_new ();
  g_autofree char *version = g_strdup_printf (_("VibeGram for VibeOS v%s\nTDLib %s"), VG_VERSION, VG_TDLIB_VERSION);

  s->account_only = g_ptr_array_new ();
  s->list = vg_tg_list_new (&column);
  gtk_widget_add_css_class (column, "tg-settings-list");
  s->top = top_new (s);
  gtk_box_append (GTK_BOX (column), s->top);
  g_ptr_array_add (s->account_only, s->top);

  section = vg_tg_section_new (column);
  setting (s, section, "settings_account", BLUE_TOP, BLUE_BOTTOM, _("Account"), _("Number, Username, Bio"),
           G_CALLBACK (on_account), TRUE);
  setting (s, section, "settings_chat", ORANGE_TOP, ORANGE_BOTTOM, _("Chat Settings"),
           _("Text Size, Night Mode, Swipe Gesture"), G_CALLBACK (on_chat), FALSE);
  setting (s, section, "settings_privacy", GREEN_TOP, GREEN_BOTTOM, _("Privacy and Security"),
           _("Passcode Lock, Kept Messages"), G_CALLBACK (on_privacy), FALSE);
  setting (s, section, "settings_sounds", RED_TOP, RED_BOTTOM, _("Notifications"),
           _("Message Preview, Background"), G_CALLBACK (on_notifications), FALSE);
  setting (s, section, "settings_data", BLUE_DEEP_TOP, BLUE_DEEP_BOTTOM, _("Data and Storage"),
           _("Media download settings"), G_CALLBACK (on_data), TRUE);
  setting (s, section, "settings_folders", BLUE_ALT_TOP, BLUE_ALT_BOTTOM, _("Chat Folders"),
           _("Sort chats into folders"), G_CALLBACK (on_folders), TRUE);
  setting (s, section, "settings_devices", CYAN_TOP, CYAN_BOTTOM, _("Devices"), _("Manage connected devices"),
           G_CALLBACK (on_devices), TRUE);
  vg_tg_shadow_new (column, NULL);

  section = vg_tg_section_new (column);
  vg_tg_header_new (section, _("Help"));
  setting (s, section, "settings_faq", BLUE_LIGHT_TOP, BLUE_LIGHT_BOTTOM, _("Telegram FAQ"), NULL,
           G_CALLBACK (on_faq), FALSE);
  setting (s, section, "settings_policy", GREEN_TOP, GREEN_BOTTOM, _("Privacy Policy"), NULL, G_CALLBACK (on_policy),
           FALSE);

  s->version = gtk_label_new (version);
  gtk_label_set_justify (GTK_LABEL (s->version), GTK_JUSTIFY_CENTER);
  gtk_label_set_wrap (GTK_LABEL (s->version), TRUE);
  gtk_widget_add_css_class (s->version, "tg-settings-version");
  gtk_box_append (GTK_BOX (column), s->version);

  /* the bar over the list: no fill of its own, its title and the fade under it once scrolled */
  gtk_overlay_set_child (GTK_OVERLAY (overlay), s->list);
  s->fade = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (s->fade, "tg-settings-fade");
  gtk_widget_set_valign (s->fade, GTK_ALIGN_START);
  gtk_widget_set_can_target (s->fade, FALSE);
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), s->fade);
  s->bar = vg_tg_action_bar_new (_("Settings"));
  gtk_widget_add_css_class (s->bar, "tg-settings-bar");
  vg_tg_action_bar_set_simple (VG_TG_ACTION_BAR (s->bar), TRUE);
  vg_tg_action_bar_set_back (VG_TG_ACTION_BAR (s->bar), TRUE);
  g_signal_connect_swapped (s->bar, "back", G_CALLBACK (vg_ui_pop), s->bar);
  gtk_widget_set_valign (s->bar, GTK_ALIGN_START);
  s->more = vg_tg_action_bar_add_item (VG_TG_ACTION_BAR (s->bar), "ic_ab_other", _("More options"));
  g_signal_connect (s->more, "clicked", G_CALLBACK (on_more), s);
  g_ptr_array_add (s->account_only, s->more);
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), s->bar);

  /* the page; the main tabs drop the bar's back arrow (vg-page-bar) */
  s->page = overlay;
  gtk_widget_add_css_class (s->page, "vg-page");
  gtk_widget_add_css_class (s->page, "tg-settings");
  g_object_set_data_full (G_OBJECT (s->page), "vg-settings", s, settings_free);
  g_object_set_data (G_OBJECT (s->page), "vg-page-bar", s->bar);
  s->titles = vg_tg_anim_new (s->page, on_titles, s);
  on_titles (s->titles, 0, s);
  g_signal_connect (spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (s->list)), "value-changed",
                    G_CALLBACK (on_scrolled), s);
  g_signal_connect (vg_app ()->store, "auth-changed", G_CALLBACK (update_signed_in), s);
  g_signal_connect (vg_app ()->store, "user-changed", G_CALLBACK (on_user_changed), s);
  update_signed_in (vg_app ()->store, s);
  return s->page;
}

/* VIBEGRAM_START's settings:PAGE: account, chat, privacy, passcode, notifications, data, devices, folders,
 * folders-new, logout (its page),
 * logout-confirm, theme, swipe, lock-after, clear (what was kept), pin (the PIN's page over Settings), text-size:STEP
 * (0 to 4; Chat Settings with the control moved there); the storage's (vg_storage_page_open) and the devices'
 * (vg_sessions_page_open) */
void
vg_settings_page_open (GtkWidget *page, const char *what)
{
  Settings *s = settings_of (page);
  GtkWidget *sub;

  if (!s)
    return;
  if (vg_storage_page_open (page, what) || vg_sessions_page_open (page, what) || vg_folders_page_open (page, what))
    return;
  if (g_str_equal (what, "account"))
    vg_ui_push (page, account_page_new ());
  else if (g_str_equal (what, "chat"))
    vg_ui_push (page, chat_settings_page_new ());
  else if (g_str_equal (what, "privacy"))
    vg_ui_push (page, privacy_page_new ());
  else if (g_str_equal (what, "passcode"))
    {
      vg_ui_push (page, privacy_page_new ());
      vg_ui_push (page, passcode_page_new ());
    }
  else if (g_str_equal (what, "notifications"))
    vg_ui_push (page, notifications_page_new ());
  else if (g_str_equal (what, "logout"))
    vg_ui_push (page, log_out_page_new ());
  else if (g_str_equal (what, "logout-confirm"))
    confirm_log_out (page);
  else if (g_str_equal (what, "theme") || g_str_equal (what, "swipe"))
    {
      sub = chat_settings_page_new ();
      vg_ui_push (page, sub);
      if (g_str_equal (what, "theme"))
        open_theme (sub);
      else
        open_swipe (sub);
    }
  else if (g_str_equal (what, "lock-after"))
    {
      sub = passcode_page_new ();
      vg_ui_push (page, sub);
      open_lock_after (sub);
    }
  else if (g_str_equal (what, "clear"))
    {
      sub = privacy_page_new ();
      vg_ui_push (page, sub);
      on_clear_kept (NULL, g_object_get_data (G_OBJECT (sub), "vg-privacy"));
    }
  else if (g_str_equal (what, "pin"))
    open_pin (page);
  else if (g_str_has_prefix (what, "text-size:"))
    {
      ChatSettings *c;

      sub = chat_settings_page_new ();
      c = g_object_get_data (G_OBJECT (sub), "vg-chat-settings");
      vg_ui_push (page, sub);
      gtk_range_set_value (GTK_RANGE (c->text_scale), g_ascii_strtod (what + 10, NULL));
    }
}
