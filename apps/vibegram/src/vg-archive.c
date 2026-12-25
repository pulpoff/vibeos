/* vg-archive: see vg-archive.h. The texts are Telegram's (strings.xml 6847-6864, 3691-3693). */
#include "vg-archive.h"

#include "vg-app.h"
#include "vg-json.h"
#include "vg-td.h"
#include "vg-tg-icon.h"
#include "vg-ui.h"

#include <glib/gi18n.h>
#include <vibeos.h>

/* ---- Archive Settings ---- */

typedef struct {
  GtkWidget *page, *unmuted, *folders, *unknown;   /* the switches */
  gboolean   loading;      /* the switches being set to what TDLib says */
  gboolean   can_unknown;  /* option can_archive_and_mute_new_chats_from_unknown_users */
} Settings;

static Settings *
settings_of (GtkWidget *page)
{
  return page ? g_object_get_data (G_OBJECT (page), "vg-archive-settings") : NULL;
}

static gboolean
active (GtkWidget *sw)
{
  return sw && vibeos_switch_get_active (VIBEOS_SWITCH (sw));
}

static void
set_active (Settings *s, GtkWidget *sw, gboolean on)
{
  if (!sw)
    return;
  s->loading = TRUE;
  vibeos_switch_set_active (VIBEOS_SWITCH (sw), on);
  s->loading = FALSE;
}

static void
on_settings (VgEvent *answer, gpointer owner)
{
  Settings *s = settings_of (owner);
  JsonObject *root = answer->json ? json_node_get_object (answer->json) : NULL;

  if (!s || !root || !g_str_equal (answer->type, "archiveChatListSettings"))
    return;
  set_active (s, s->unmuted, vg_json_bool (root, "keep_unmuted_chats_archived"));
  set_active (s, s->folders, vg_json_bool (root, "keep_chats_from_folders_archived"));
  set_active (s, s->unknown, vg_json_bool (root, "archive_and_mute_new_chats_from_unknown_users"));
}

static void
on_option (VgEvent *answer, gpointer owner)
{
  Settings *s = settings_of (owner);
  JsonObject *root = answer->json ? json_node_get_object (answer->json) : NULL;

  if (s && root && g_str_equal (answer->type, "optionValueBoolean"))
    s->can_unknown = vg_json_bool (root, "value");
}

static void
on_saved (VgEvent *answer, gpointer owner)
{
  if (g_str_equal (answer->type, "error"))
    {
      Settings *s = settings_of (owner);

      if (s)
        vg_ui_toast (s->page, _("The archive's settings could not be changed."));
      /* as the server has them */
      if (s)
        vg_td_send (vg_app ()->td, vg_req ("getArchiveChatListSettings"), on_settings, s->page);
    }
}

static void
save (Settings *s)
{
  JsonObject *req = vg_req ("setArchiveChatListSettings");
  JsonObject *settings = vg_req_child (req, "settings", "archiveChatListSettings");

  json_object_set_boolean_member (settings, "archive_and_mute_new_chats_from_unknown_users", active (s->unknown));
  json_object_set_boolean_member (settings, "keep_unmuted_chats_archived", active (s->unmuted));
  json_object_set_boolean_member (settings, "keep_chats_from_folders_archived", active (s->folders));
  vg_td_send (vg_app ()->td, req, on_saved, s->page);
}

static gboolean
premium (void)
{
  const VgUserData *me = vg_store_get_user (vg_app ()->store, vg_store_get_my_id (vg_app ()->store));

  return me && me->premium;
}

static void
on_switched (VibeosSwitch *sw, GParamSpec *pspec, Settings *s)
{
  if (s->loading)
    return;
  /* archiving new chats from unknown users: Premium's, or where the server allows it */
  if (GTK_WIDGET (sw) == s->unknown && vibeos_switch_get_active (sw) && !premium () && !s->can_unknown)
    {
      set_active (s, s->unknown, FALSE);
      vg_ui_toast (s->page, _("Subscribe to Telegram Premium to unlock this and many other features."));
      return;
    }
  save (s);
}

static GtkWidget *
check_row (Settings *s, GtkWidget *content, const char *header, const char *title, const char *info)
{
  GtkWidget *group = vibeos_settings_group (content, header);
  GtkWidget *row = vibeos_settings_row_switch (group, NULL, title, NULL, NULL, NULL);
  GtkWidget *sw = vibeos_settings_row_get_switch (row);

  vibeos_settings_note (content, info);
  g_signal_connect (sw, "notify::active", G_CALLBACK (on_switched), s);
  return sw;
}

static void
on_pop (GtkWidget *bar, gpointer data)
{
  vg_ui_pop (bar);
}

GtkWidget *
vg_archive_settings_new (void)
{
  Settings *s = g_new0 (Settings, 1);
  GtkWidget *content;
  GArray *folders = vg_store_get_folders (vg_app ()->store);
  JsonObject *req;

  s->page = vibeos_settings_page_new (_("Archive Settings"), &content);
  g_object_set_data_full (G_OBJECT (s->page), "vg-archive-settings", s, g_free);
  gtk_widget_add_css_class (s->page, "vg-archive-settings");
  g_signal_connect (vibeos_settings_page_get_bar (s->page), "back", G_CALLBACK (on_pop), NULL);
  s->unmuted = check_row (s, content, _("Unmuted chats"), _("Always keep archived"),
                          _("Keep archived chats in the Archive even if they are unmuted and get a new message."));
  /* with folders of the user's own (Telegram: more than All Chats) */
  if (folders && folders->len > 0)
    s->folders = check_row (s, content, _("Chats from folders"), _("Always keep archived"),
                            _("Keep archived chats from folders in the Archive even if they are unmuted and get a new "
                              "message."));
  s->unknown = check_row (s, content, _("New chats from unknown users"), _("Automatically archive"),
                          _("Automatically archive and mute new chats, groups and channels from non-contacts."));
  vg_td_send (vg_app ()->td, vg_req ("getArchiveChatListSettings"), on_settings, s->page);
  req = vg_req ("getOption");
  json_object_set_string_member (req, "name", "can_archive_and_mute_new_chats_from_unknown_users");
  vg_td_send (vg_app ()->td, req, on_option, s->page);
  return s->page;
}

/* ---- How does it work? (ArchiveHelp) ---- */

static void
push_settings (GtkWidget *from)
{
  vg_ui_push (from, vg_archive_settings_new ());
}

static gboolean
push_settings_later (gpointer data)
{
  push_settings (data);
  return G_SOURCE_REMOVE;
}

static gboolean
on_link (GtkLabel *label, const char *uri, gpointer data)
{
  GtkWidget *sheet = gtk_widget_get_ancestor (GTK_WIDGET (label), VIBEOS_TYPE_SHEET);
  GtkWidget *from = g_object_get_data (G_OBJECT (label), "vg-from");

  if (sheet && from)
    {
      /* the sheet closes, and Archive Settings opens 300 ms later, as the sheet has gone */
      vibeos_sheet_close (VIBEOS_SHEET (sheet));
      g_timeout_add_full (G_PRIORITY_DEFAULT, 300, push_settings_later, g_object_ref (from), g_object_unref);
    }
  else
    push_settings (GTK_WIDGET (label));
  return TRUE;
}

static char *
subtitle_markup (gboolean keep_unmuted)
{
  g_autofree char *text = g_markup_escape_text (keep_unmuted
                                                  ? _("Archived chats will remain in the Archive when you receive a "
                                                      "new message.")
                                                  : _("When you receive a new message, muted chats will remain in the "
                                                      "Archive, while unmuted chats will be moved to Chats."), -1);
  g_autofree char *link = g_markup_escape_text (_("Tap to change"), -1);

  return g_strdup_printf ("%s <a href=\"vibegram:archive-settings\"><b>%s ›</b></a>", text, link);
}

static void
on_help_settings (VgEvent *answer, gpointer owner)
{
  JsonObject *root = answer->json ? json_node_get_object (answer->json) : NULL;
  g_autofree char *markup = NULL;

  if (!root || !g_str_equal (answer->type, "archiveChatListSettings"))
    return;
  markup = subtitle_markup (vg_json_bool (root, "keep_unmuted_chats_archived"));
  gtk_label_set_markup (GTK_LABEL (owner), markup);
}

static GtkWidget *
label (const char *text, const char *css, gboolean centred)
{
  GtkWidget *l = gtk_label_new (text);

  gtk_label_set_wrap (GTK_LABEL (l), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (l), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_xalign (GTK_LABEL (l), centred ? 0.5 : 0);
  gtk_label_set_justify (GTK_LABEL (l), centred ? GTK_JUSTIFY_CENTER : GTK_JUSTIFY_LEFT);
  gtk_label_set_max_width_chars (GTK_LABEL (l), 1);   /* it wraps at its width, not at its text's */
  gtk_widget_set_hexpand (l, TRUE);
  gtk_widget_add_css_class (l, css);
  return l;
}

static GtkWidget *
section (const char *icon, const char *title, const char *text)
{
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *texts = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *image = vg_tg_icon_image (icon, 24);

  gtk_widget_add_css_class (row, "tg-archive-section");
  gtk_widget_add_css_class (image, "tg-archive-section-icon");
  gtk_widget_set_valign (image, GTK_ALIGN_START);
  gtk_box_append (GTK_BOX (row), image);
  gtk_box_append (GTK_BOX (texts), label (title, "tg-archive-section-title", FALSE));
  gtk_box_append (GTK_BOX (texts), label (text, "tg-archive-section-text", FALSE));
  gtk_widget_set_hexpand (texts, TRUE);
  gtk_box_append (GTK_BOX (row), texts);
  return row;
}

static void
on_got_it (GtkButton *button, gpointer data)
{
  GtkWidget *sheet = gtk_widget_get_ancestor (GTK_WIDGET (button), VIBEOS_TYPE_SHEET);

  if (sheet)
    vibeos_sheet_close (VIBEOS_SHEET (sheet));
}

static GtkWidget *
help_new (GtkWidget *from, gboolean button)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *circle = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *image = vg_tg_icon_image ("large_archive", 40);
  GtkWidget *subtitle;
  g_autofree char *markup = subtitle_markup (TRUE);

  gtk_widget_add_css_class (box, "tg-archive-help");
  if (!button)
    gtk_widget_add_css_class (box, "embedded");
  gtk_widget_set_halign (box, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (box, GTK_ALIGN_CENTER);
  /* an 80 dp circle of avatar_backgroundSaved with the archive's box */
  gtk_widget_add_css_class (circle, "tg-archive-help-circle");
  gtk_widget_set_halign (circle, GTK_ALIGN_CENTER);
  gtk_widget_set_halign (image, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (image, GTK_ALIGN_CENTER);
  gtk_widget_set_vexpand (image, TRUE);
  gtk_box_append (GTK_BOX (circle), image);
  gtk_box_append (GTK_BOX (box), circle);
  gtk_box_append (GTK_BOX (box), label (_("This is your Archive"), "tg-archive-help-title", TRUE));
  subtitle = label (NULL, "tg-archive-help-subtitle", TRUE);
  gtk_label_set_markup (GTK_LABEL (subtitle), markup);
  if (from)
    g_object_set_data_full (G_OBJECT (subtitle), "vg-from", g_object_ref (from), g_object_unref);
  g_signal_connect (subtitle, "activate-link", G_CALLBACK (on_link), NULL);
  gtk_box_append (GTK_BOX (box), subtitle);
  /* which subtitle: as the server keeps unmuted chats */
  vg_td_send (vg_app ()->td, vg_req ("getArchiveChatListSettings"), on_help_settings, subtitle);
  gtk_box_append (GTK_BOX (box), section ("msg_archive_archive", _("Archived Chats"),
                                          _("Move any chat into your Archive and back by swiping on it.")));
  gtk_box_append (GTK_BOX (box), section ("msg_archive_hide", _("Hiding Archive"),
                                          _("Hide the Archive from your Main screen by swiping on it.")));
  /* Telegram's third, Stories, is left out: VibeGram has no stories */
  if (button)
    {
      GtkWidget *got_it = gtk_button_new_with_label (_("Got it"));

      gtk_widget_add_css_class (got_it, "suggested-action");
      gtk_widget_add_css_class (got_it, "tg-archive-help-button");
      g_signal_connect (got_it, "clicked", G_CALLBACK (on_got_it), NULL);
      gtk_box_append (GTK_BOX (box), got_it);
    }
  return box;
}

void
vg_archive_help_present (GtkWidget *from)
{
  GtkWidget *sheet = vibeos_sheet_new (NULL);

  gtk_widget_add_css_class (sheet, "vg-archive-help-sheet");
  gtk_accessible_update_property (GTK_ACCESSIBLE (sheet), GTK_ACCESSIBLE_PROPERTY_LABEL, _("How does it work?"), -1);
  vibeos_sheet_set_content (VIBEOS_SHEET (sheet), help_new (from, TRUE));
  vibeos_sheet_present (VIBEOS_SHEET (sheet), from);
}

GtkWidget *
vg_archive_help_new (void)
{
  return help_new (NULL, FALSE);
}

void
vg_archive_opened (GtkWidget *page, gboolean empty)
{
  GSettings *settings = vg_app ()->settings;

  if (!settings || g_settings_get_boolean (settings, "archive-hint-shown"))
    return;
  /* an empty archive shows the help in its list: the sheet is not needed again */
  g_settings_set_boolean (settings, "archive-hint-shown", TRUE);
  if (!empty)
    vg_archive_help_present (page);
}
