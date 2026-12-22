/* vg-settings: VibeGram's settings (vg-pages.h): ghost mode, what is kept on the device, the chat lock,
 * notifications and running in the background, the theme and the text's size, and logging out. */
#include "vg-pages.h"

#include "vg-bubble.h"
#include "vg-text-size.h"
#include "vg-ui.h"

#include <glib/gi18n.h>
#include <json-glib/json-glib.h>
#include <math.h>
#include <spongy-gtk.h>
#include <vibeos.h>

typedef struct {
  GtkWidget *page, *content, *pin_row, *remove_row, *lock_after_row, *kept_row;
  GtkWidget *ghost_rows[3];
  GtkWidget *text_scale, *text_value, *text_minus, *text_plus;
  gboolean   text_syncing;
  VgBubbleHost preview;       /* the text size's sample messages' */
} Settings;

static Settings *
settings_of (GtkWidget *widget)
{
  return g_object_get_data (G_OBJECT (widget), "vg-settings");
}

static GSettings *
gs (void)
{
  return vg_app ()->settings;
}

static void
on_pop (GtkWidget *bar, gpointer data)
{
  vg_ui_pop (bar);
}

static GtkWidget *
switch_row (GtkWidget *group, const char *title, const char *summary, const char *key)
{
  return vibeos_settings_row_switch (group, NULL, title, summary, gs (), key);
}

static GtkWidget *
link_row (GtkWidget *group, const char *title, const char *summary, GCallback clicked, gpointer data)
{
  GtkWidget *row = vibeos_list_row_new (title, summary);

  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (row), TRUE);
  g_signal_connect (row, "clicked", clicked, data);
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), row);
  return row;
}

/* ---- ghost mode ---- */

static void
update_ghost (GSettings *settings, const char *key, Settings *s)
{
  gboolean on = g_settings_get_boolean (gs (), "ghost-mode");

  for (guint i = 0; i < G_N_ELEMENTS (s->ghost_rows); i++)
    {
      /* dimmed while ghost mode is off: what each would do then, not what is done */
      gtk_widget_add_css_class (s->ghost_rows[i], "vg-ghost-part");
      gtk_widget_set_sensitive (s->ghost_rows[i], on);
    }
}

/* ---- kept messages ---- */

static void
count_thread (GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  g_task_return_int (task, vg_app ()->history ? vg_history_count_deleted (vg_app ()->history) : 0);
}

static void
count_done (GObject *source, GAsyncResult *result, gpointer data)
{
  Settings *s = settings_of (GTK_WIDGET (source));
  gssize n = g_task_propagate_int (G_TASK (result), NULL);
  g_autofree char *summary = NULL;

  if (!s)
    return;
  summary = g_strdup_printf (ngettext ("%zd deleted message kept", "%zd deleted messages kept", n), n);
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (s->kept_row), summary);
}

static void
count_kept (Settings *s)
{
  g_autoptr (GTask) task = g_task_new (s->page, NULL, count_done, NULL);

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
  Settings *s = settings_of (GTK_WIDGET (source));

  if (s)
    {
      count_kept (s);
      vg_ui_toast (s->page, _("The kept messages were deleted"));
    }
}

static void
clear_confirmed (gpointer data)
{
  Settings *s = data;
  g_autoptr (GTask) task = g_task_new (s->page, NULL, clear_done, NULL);

  g_task_run_in_thread (task, clear_thread);
}

static void
on_clear (GtkWidget *row, Settings *s)
{
  vg_ui_confirm (s->page, _("Delete what was kept?"),
                 _("The deleted messages and the earlier versions of edited ones that VibeGram kept on this device "
                   "go for good."),
                 _("Delete"), clear_confirmed, s);
}

/* ---- the chat lock ---- */

static void
update_lock (VgLock *lock, Settings *s)
{
  gboolean pin = vg_lock_has_pin (lock);

  vibeos_list_row_set_title (VIBEOS_LIST_ROW (s->pin_row), pin ? _("Change PIN") : _("Set a PIN"));
  gtk_widget_set_visible (s->remove_row, pin);
  gtk_widget_set_visible (s->lock_after_row, pin);
}

static void
pin_set (gboolean ok, gpointer data)
{
}

static void
pin_checked (gboolean ok, gpointer data)
{
  GtkWidget *page = data;

  if (ok)
    vg_ui_push (page, vg_lock_page_new (FALSE, _("Choose a PIN"), pin_set, NULL, NULL));
}

static void
on_pin (GtkWidget *row, Settings *s)
{
  if (vg_lock_has_pin (vg_app ()->lock))
    vg_ui_push (s->page, vg_lock_page_new (TRUE, _("Your PIN"), pin_checked, s->page, NULL));
  else
    vg_ui_push (s->page, vg_lock_page_new (FALSE, _("Choose a PIN"), pin_set, NULL, NULL));
}

static void
remove_checked (gboolean ok, gpointer data)
{
  if (ok)
    vg_lock_remove (vg_app ()->lock);
}

static void
on_remove_pin (GtkWidget *row, Settings *s)
{
  vg_ui_push (s->page, vg_lock_page_new (TRUE, _("Your PIN"), remove_checked, NULL, NULL));
}

static const int lock_afters[] = { 0, 60, 300, 3600 };
static const char *const lock_after_names[] = { N_("At once"), N_("After a minute"), N_("After 5 minutes"),
                                                N_("After an hour") };

static void
update_lock_after (GSettings *settings, const char *key, Settings *s)
{
  int now = g_settings_get_int (gs (), "lock-after");

  for (guint i = 0; i < G_N_ELEMENTS (lock_afters); i++)
    if (lock_afters[i] == now)
      vibeos_list_row_set_summary (VIBEOS_LIST_ROW (s->lock_after_row), _(lock_after_names[i]));
}

static void
on_lock_after_picked (GtkWidget *picker, guint index, gpointer data)
{
  g_settings_set_int (gs (), "lock-after", lock_afters[index]);
}

static void
on_lock_after (GtkWidget *row, Settings *s)
{
  const char *labels[G_N_ELEMENTS (lock_afters) + 1] = { NULL };
  int now = g_settings_get_int (gs (), "lock-after");
  guint selected = 0;
  GtkWidget *picker;

  for (guint i = 0; i < G_N_ELEMENTS (lock_afters); i++)
    {
      labels[i] = _(lock_after_names[i]);
      if (lock_afters[i] == now)
        selected = i;
    }
  picker = vibeos_settings_picker_new (_("Lock again"), labels, selected, on_lock_after_picked, NULL);
  g_signal_connect (vibeos_settings_page_get_bar (picker), "back", G_CALLBACK (on_pop), NULL);
  vg_ui_push (s->page, picker);
}

/* ---- the theme ---- */

static const char *const theme_ids[] = { "system", "light", "dark" };
static const char *const theme_names[] = { N_("System default"), N_("Light"), N_("Dark") };

static void
on_theme_picked (GtkWidget *picker, guint index, gpointer data)
{
  g_settings_set_string (gs (), "theme", theme_ids[index]);
}

static void
update_theme (GSettings *settings, const char *key, GtkWidget *row)
{
  g_autofree char *now = g_settings_get_string (gs (), "theme");

  for (guint i = 0; i < G_N_ELEMENTS (theme_ids); i++)
    if (g_str_equal (now, theme_ids[i]))
      vibeos_list_row_set_summary (VIBEOS_LIST_ROW (row), _(theme_names[i]));
}

static void
on_theme (GtkWidget *row, Settings *s)
{
  const char *labels[G_N_ELEMENTS (theme_ids) + 1] = { NULL };
  g_autofree char *now = g_settings_get_string (gs (), "theme");
  guint selected = 0;
  GtkWidget *picker;

  for (guint i = 0; i < G_N_ELEMENTS (theme_ids); i++)
    {
      labels[i] = _(theme_names[i]);
      if (g_str_equal (now, theme_ids[i]))
        selected = i;
    }
  picker = vibeos_settings_picker_new (_("Theme"), labels, selected, on_theme_picked, NULL);
  g_signal_connect (vibeos_settings_page_get_bar (picker), "back", G_CALLBACK (on_pop), NULL);
  vg_ui_push (s->page, picker);
}

/* ---- the account ---- */

/* ---- the text's size: Settings' Font size control (− steps +), the step's name, and two messages drawn at it ---- */

static void
update_text_size (GSettings *settings, const char *key, Settings *s)
{
  guint step = vg_text_size_step (g_settings_get_double (settings, "text-scale"));

  s->text_syncing = TRUE;
  gtk_range_set_value (GTK_RANGE (s->text_scale), step);
  s->text_syncing = FALSE;
  gtk_label_set_text (GTK_LABEL (s->text_value), vg_text_size_name (step));
  gtk_widget_set_sensitive (s->text_minus, step > 0);
  gtk_widget_set_sensitive (s->text_plus, step < VG_TEXT_SIZE_STEPS - 1);
}

static void
on_text_size_moved (GtkRange *range, Settings *s)
{
  guint step = MIN ((guint) round (gtk_range_get_value (range)), VG_TEXT_SIZE_STEPS - 1);

  if (s->text_syncing)
    return;
  if (fabs (g_settings_get_double (gs (), "text-scale") - vg_text_size_scale (step)) > 0.005)
    g_settings_set_double (gs (), "text-scale", vg_text_size_scale (step));
}

static void
on_text_size_step (GtkWidget *button, Settings *s)
{
  int by = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (button), "vg-by"));
  double value = gtk_range_get_value (GTK_RANGE (s->text_scale)) + by;

  gtk_range_set_value (GTK_RANGE (s->text_scale), CLAMP (value, 0, VG_TEXT_SIZE_STEPS - 1));
}

static VgMessage *
preview_reply (VgBubbleHost *host, VgMessage *message)
{
  return NULL;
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
static GtkWidget *
preview_bubble (Settings *s, gint64 id, const char *text, gboolean outgoing)
{
  g_autoptr (JsonBuilder) b = json_builder_new ();
  g_autoptr (JsonNode) root = NULL;
  g_autoptr (VgMessage) m = NULL;
  GtkWidget *bubble = vg_bubble_new (&s->preview);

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
  vg_bubble_bind (VG_BUBBLE (bubble), m);
  gtk_widget_set_can_target (bubble, FALSE);
  return bubble;
}

static void
text_size_rows (Settings *s, GtkWidget *group)
{
  GtkWidget *item = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8), *title = gtk_label_new (_("Text size"));
  GtkWidget *steps = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 4), *preview = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *names = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);

  gtk_widget_add_css_class (item, "vg-card-item");
  gtk_widget_add_css_class (item, "vg-text-size");
  gtk_label_set_xalign (GTK_LABEL (title), 0);
  gtk_label_set_wrap (GTK_LABEL (title), TRUE);
  gtk_widget_add_css_class (title, "vibeos-list-row-title");
  gtk_box_append (GTK_BOX (names), title);
  s->text_value = gtk_label_new (NULL);
  gtk_label_set_xalign (GTK_LABEL (s->text_value), 0);
  gtk_widget_add_css_class (s->text_value, "vibeos-list-row-summary");
  gtk_box_append (GTK_BOX (names), s->text_value);
  gtk_box_append (GTK_BOX (item), names);
  s->text_minus = vibeos_icon_button_new ("list-remove-symbolic");
  s->text_plus = vibeos_icon_button_new ("list-add-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (s->text_minus), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Smaller text"), -1);
  gtk_accessible_update_property (GTK_ACCESSIBLE (s->text_plus), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Larger text"), -1);
  s->text_scale = gtk_scale_new_with_range (GTK_ORIENTATION_HORIZONTAL, 0, VG_TEXT_SIZE_STEPS - 1, 1);
  gtk_scale_set_draw_value (GTK_SCALE (s->text_scale), FALSE);
  gtk_range_set_round_digits (GTK_RANGE (s->text_scale), 0);
  gtk_widget_set_hexpand (s->text_scale, TRUE);
  gtk_widget_set_valign (s->text_scale, GTK_ALIGN_CENTER);
  gtk_accessible_update_property (GTK_ACCESSIBLE (s->text_scale), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Text size"), -1);
  g_object_set_data (G_OBJECT (s->text_minus), "vg-by", GINT_TO_POINTER (-1));
  g_object_set_data (G_OBJECT (s->text_plus), "vg-by", GINT_TO_POINTER (1));
  for (GtkWidget **b = (GtkWidget *[]) { s->text_minus, s->text_plus, NULL }; *b; b++)
    {
      gtk_widget_add_css_class (*b, "vg-step");
      gtk_widget_set_valign (*b, GTK_ALIGN_CENTER);
      g_signal_connect (*b, "clicked", G_CALLBACK (on_text_size_step), s);
    }
  gtk_box_append (GTK_BOX (steps), s->text_minus);
  gtk_box_append (GTK_BOX (steps), s->text_scale);
  gtk_box_append (GTK_BOX (steps), s->text_plus);
  gtk_box_append (GTK_BOX (item), steps);
  update_text_size (gs (), "text-scale", s);
  g_signal_connect (s->text_scale, "value-changed", G_CALLBACK (on_text_size_moved), s);
  g_signal_connect (gs (), "changed::text-scale", G_CALLBACK (update_text_size), s);
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), item);

  /* the messages, at the size picked as it changes (every bubble follows it) */
  s->preview.chat = g_object_new (VG_TYPE_CHAT, NULL);
  s->preview.chat->last_read_outbox = G_MAXINT64;
  s->preview.reply = preview_reply;
  s->preview.activate = preview_activate;
  s->preview.voice = preview_voice;
  gtk_widget_add_css_class (preview, "vg-card-item");
  gtk_widget_add_css_class (preview, "vg-text-preview");
  gtk_box_append (GTK_BOX (preview), preview_bubble (s, 1, _("Are we still on for lunch tomorrow?"), FALSE));
  gtk_box_append (GTK_BOX (preview), preview_bubble (s, 2, _("Yes! See you at noon by the river."), TRUE));
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), preview);
}

static void
log_out_confirmed (gpointer data)
{
  vg_td_send (vg_app ()->td, vg_req ("logOut"), NULL, NULL);
}

static void
on_log_out (GtkWidget *row, Settings *s)
{
  vg_ui_confirm (s->page, _("Log out?"),
                 _("VibeGram forgets this account on this device: its chats, its files, and what was kept of "
                   "deleted messages stay until you clear them."),
                 _("Log out"), log_out_confirmed, s);
}

/* ---- the page ---- */

static void
settings_free (gpointer data)
{
  Settings *s = data;

  g_signal_handlers_disconnect_by_data (gs (), s);
  g_signal_handlers_disconnect_by_data (vg_app ()->lock, s);
  g_clear_object (&s->preview.chat);
  g_free (s);
}

GtkWidget *
vg_settings_page_new (void)
{
  Settings *s = g_new0 (Settings, 1);
  GtkWidget *group, *row;
  g_autofree char *me = vg_store_user_name (vg_app ()->store, vg_store_get_my_id (vg_app ()->store));

  s->page = vibeos_settings_page_new (_("Settings"), &s->content);
  g_object_set_data_full (G_OBJECT (s->page), "vg-settings", s, settings_free);
  g_signal_connect (vibeos_settings_page_get_bar (s->page), "back", G_CALLBACK (on_pop), NULL);

  group = vibeos_settings_group (s->content, _("Ghost mode"));
  switch_row (group, _("Ghost mode"), _("Read, write and be here without others being told"), "ghost-mode");
  s->ghost_rows[0] = switch_row (group, _("No read receipts"), _("Messages you read stay unread for their senders"),
                                 "ghost-read");
  s->ghost_rows[1] = switch_row (group, _("No typing status"), _("Others do not see you typing"), "ghost-typing");
  s->ghost_rows[2] = switch_row (group, _("Stay offline"), _("You do not show as online"), "ghost-online");
  g_signal_connect (gs (), "changed::ghost-mode", G_CALLBACK (update_ghost), s);
  update_ghost (gs (), "ghost-mode", s);
  vibeos_settings_note (s->content, _("A chat's ⋮ menu has Mark as read, for when you want a sender to know. "
                                      "VibeGram does not open stories, so it never marks one as seen."));

  group = vibeos_settings_group (s->content, _("Kept on this device"));
  switch_row (group, _("Keep deleted messages"), _("Messages their senders delete stay, marked deleted"),
              "keep-deleted");
  switch_row (group, _("Keep edit history"), _("Long-press an edited message to see what it said before"),
              "keep-edits");
  s->kept_row = link_row (group, _("Delete what was kept"), NULL, G_CALLBACK (on_clear), s);
  count_kept (s);
  vibeos_settings_note (s->content, _("What VibeGram keeps stays in its own folder on this device, and is never sent "
                                      "anywhere."));

  group = vibeos_settings_group (s->content, _("Chat lock"));
  s->pin_row = link_row (group, _("Set a PIN"), _("Locked chats open with it; their messages are hidden in the "
                                                  "list and in notifications"), G_CALLBACK (on_pin), s);
  s->lock_after_row = link_row (group, _("Lock again"), NULL, G_CALLBACK (on_lock_after), s);
  g_signal_connect (gs (), "changed::lock-after", G_CALLBACK (update_lock_after), s);
  update_lock_after (gs (), "lock-after", s);
  s->remove_row = link_row (group, _("Remove the PIN"), _("Every locked chat opens without it again"),
                            G_CALLBACK (on_remove_pin), s);
  g_signal_connect (vg_app ()->lock, "changed", G_CALLBACK (update_lock), s);
  update_lock (vg_app ()->lock, s);
  vibeos_settings_note (s->content, _("Lock a chat from its ⋮ menu, or by a long press on it in the list."));

  group = vibeos_settings_group (s->content, _("Notifications"));
  switch_row (group, _("Notifications"), _("For new messages in chats that are not muted"), "notifications");
  switch_row (group, _("Show the message"), _("The sender and the text in the notification"), "notification-preview");
  switch_row (group, _("Run in the background"),
              _("VibeGram stays running when its window is closed, and starts with the phone, so that new messages "
                "are notified"),
              "background");

  group = vibeos_settings_group (s->content, _("Appearance"));
  row = link_row (group, _("Theme"), NULL, G_CALLBACK (on_theme), s);
  g_signal_connect_object (gs (), "changed::theme", G_CALLBACK (update_theme), row, 0);
  update_theme (gs (), "theme", row);
  text_size_rows (s, group);
  vibeos_settings_note (s->content, _("Text size changes the messages in chats. All of VibeGram's text also follows "
                                      "the system's font size."));

  group = vibeos_settings_group (s->content, _("Account"));
  link_row (group, _("Log out"), *me ? me : NULL, G_CALLBACK (on_log_out), s);
  return s->page;
}

/* the page scrolled to have the text size's control near its top, once it is laid out */
static void
show_text_size (gpointer data)
{
  GtkWidget *control = data, *view = gtk_widget_get_ancestor (control, SPONGY_TYPE_SCROLL_VIEW);
  graphene_point_t at;

  if (view && gtk_widget_compute_point (control, view, &GRAPHENE_POINT_INIT (0, 0), &at))
    {
      GtkAdjustment *adjustment = spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (view));

      spongy_scroll_view_scroll_to (SPONGY_SCROLL_VIEW (view), gtk_adjustment_get_value (adjustment) + at.y - 160);
    }
  g_object_unref (control);
}

/* VIBEGRAM_START's settings:PAGE: theme, lock-after, clear, logout, pin; text-size:STEP (0 to 4) moves the control
 * there, and into view */
void
vg_settings_page_open (GtkWidget *page, const char *what)
{
  Settings *s = settings_of (page);

  if (g_str_equal (what, "theme"))
    on_theme (NULL, s);
  else if (g_str_equal (what, "lock-after"))
    on_lock_after (NULL, s);
  else if (g_str_equal (what, "clear"))
    on_clear (NULL, s);
  else if (g_str_equal (what, "logout"))
    on_log_out (NULL, s);
  else if (g_str_equal (what, "pin"))
    on_pin (NULL, s);
  else if (g_str_has_prefix (what, "text-size:"))
    {
      gtk_range_set_value (GTK_RANGE (s->text_scale), g_ascii_strtod (what + 10, NULL));
      g_timeout_add_once (300, show_text_size, g_object_ref (s->text_scale));
    }
}
