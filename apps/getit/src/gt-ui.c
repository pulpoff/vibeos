/* gt-ui: what Getit's pages share (gt-ui.h). */
#include "gt-ui.h"

#include <gio/gunixfdlist.h>
#include <glib/gi18n.h>
#include <vibeos.h>

GtkWidget *
gt_ui_page_new (const char *title, gboolean back, GtkWidget *body, GtkWidget **bar_out)
{
  GtkWidget *page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *bar = vibeos_top_bar_new (title);

  gtk_widget_add_css_class (page, "gt-page");
  vibeos_top_bar_set_back (VIBEOS_TOP_BAR (bar), back);
  if (back)
    gt_ui_connect_back (bar);
  gtk_box_append (GTK_BOX (page), bar);
  if (body)
    {
      gtk_widget_set_vexpand (body, TRUE);
      gtk_box_append (GTK_BOX (page), body);
    }
  if (bar_out)
    *bar_out = bar;
  return page;
}

static void
on_back (GtkWidget *bar, gpointer data)
{
  gt_ui_pop (bar);
}

void
gt_ui_connect_back (GtkWidget *bar)
{
  g_signal_connect (bar, "back", G_CALLBACK (on_back), NULL);
}

typedef void (*PushFunc) (GtkWidget *window, GtkWidget *page);

void
gt_ui_push (GtkWidget *from, GtkWidget *page)
{
  GtkRoot *root = gtk_widget_get_root (from);
  PushFunc push = root ? g_object_get_data (G_OBJECT (root), "gt-push") : NULL;

  if (push)
    push (GTK_WIDGET (root), page);
}

void
gt_ui_pop (GtkWidget *from)
{
  GtkRoot *root = gtk_widget_get_root (from);
  PushFunc pop = root ? g_object_get_data (G_OBJECT (root), "gt-pop") : NULL;

  if (pop)
    pop (GTK_WIDGET (root), from);
}

void
gt_ui_toast (GtkWidget *from, const char *text)
{
  GtkRoot *root = from ? gtk_widget_get_root (from) : NULL;
  GtkWidget *snackbar = root ? g_object_get_data (G_OBJECT (root), "gt-snackbar") : NULL;

  if (snackbar)
    vibeos_snackbar_show (VIBEOS_SNACKBAR (snackbar), text, NULL, NULL, NULL, VIBEOS_SNACKBAR_SHORT);
  else
    g_message ("%s", text);
}

GtkWidget *
gt_ui_empty_state (const char *icon, const char *title, const char *text)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  GtkWidget *image = gtk_image_new_from_icon_name (icon);
  GtkWidget *heading = gtk_label_new (title), *body = gtk_label_new (text);

  gtk_image_set_pixel_size (GTK_IMAGE (image), 64);
  gtk_widget_add_css_class (image, "gt-empty-icon");
  gtk_widget_add_css_class (heading, "vibeos-title-large");
  gtk_widget_add_css_class (body, "gt-empty-text");
  gtk_label_set_wrap (GTK_LABEL (heading), TRUE);
  gtk_label_set_justify (GTK_LABEL (heading), GTK_JUSTIFY_CENTER);
  gtk_label_set_wrap (GTK_LABEL (body), TRUE);
  gtk_label_set_justify (GTK_LABEL (body), GTK_JUSTIFY_CENTER);
  gtk_label_set_max_width_chars (GTK_LABEL (body), 34);
  gtk_box_append (GTK_BOX (box), image);
  gtk_box_append (GTK_BOX (box), heading);
  gtk_box_append (GTK_BOX (box), body);
  gtk_widget_set_valign (box, GTK_ALIGN_CENTER);
  gtk_widget_set_halign (box, GTK_ALIGN_CENTER);
  gtk_widget_set_vexpand (box, TRUE);
  gtk_widget_set_margin_start (box, 32);
  gtk_widget_set_margin_end (box, 32);
  gtk_widget_set_margin_bottom (box, 72);
  return box;
}

static GtkWidget *
first_image (GtkWidget *widget)
{
  if (GTK_IS_IMAGE (widget))
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *image = first_image (child);
      if (image)
        return image;
    }
  return NULL;
}

GtkWidget *
gt_ui_fa_glyph (GtkWidget *button)
{
  GtkWidget *image = first_image (button);

  if (image)
    gtk_image_set_pixel_size (GTK_IMAGE (image), GT_UI_FA_SIZE);
  return button;
}

GtkWidget *
gt_ui_icon_button (const char *icon, const char *label)
{
  GtkWidget *button = gt_ui_fa_glyph (vibeos_icon_button_new (icon));

  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  gtk_widget_set_tooltip_text (button, label);
  return button;
}

GtkWidget *
gt_ui_value_row (const char *title, const char *value)
{
  GtkWidget *row = vibeos_list_row_new (title, value && *value ? value : "—");

  return row;
}

void
gt_ui_value_row_set (GtkWidget *row, const char *value)
{
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (row), value && *value ? value : "—");
}

GtkWidget *
gt_ui_section (GtkWidget *column, const char *title)
{
  return vibeos_settings_group (column, title);
}

/* ---- dialogs ------------------------------------------------------------------------------------------------- */

typedef struct {
  GtUiText   text_done;
  GtUiYes    yes_done;
  gpointer   data;
  GtkWidget *field;
  gboolean   multiline;
} Ask;

static char *
field_text (Ask *ask)
{
  if (ask->multiline)
    {
      GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (ask->field));
      GtkTextIter start, end;
      gtk_text_buffer_get_bounds (buffer, &start, &end);
      return gtk_text_buffer_get_text (buffer, &start, &end, FALSE);
    }
  return g_strdup (gtk_editable_get_text (GTK_EDITABLE (ask->field)));
}

static void
on_ask_response (VibeosDialog *dialog, int response, gpointer data)
{
  Ask *ask = data;

  if (response == VIBEOS_RESPONSE_OK)
    {
      if (ask->text_done)
        {
          g_autofree char *text = field_text (ask);
          ask->text_done (g_strstrip (text), ask->data);
        }
      else if (ask->yes_done)
        ask->yes_done (ask->data);
    }
  g_clear_object (&ask->field);
  g_free (ask);
}

static void
on_entry_activate (GtkEntry *entry, VibeosDialog *dialog)
{
  vibeos_dialog_respond (dialog, VIBEOS_RESPONSE_OK);
}

static void
ask_field (GtkWidget *parent, const char *title, const char *message, const char *initial, const char *placeholder,
           gboolean multiline, gboolean number, GtUiText done, gpointer data)
{
  VibeosDialog *dialog = vibeos_dialog_new (title);
  Ask *ask = g_new0 (Ask, 1);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);

  ask->text_done = done;
  ask->data = data;
  ask->multiline = multiline;
  if (message)
    {
      GtkWidget *label = gtk_label_new (message);
      gtk_label_set_wrap (GTK_LABEL (label), TRUE);
      gtk_label_set_xalign (GTK_LABEL (label), 0);
      gtk_widget_add_css_class (label, "vibeos-dialog-message");
      gtk_box_append (GTK_BOX (box), label);
    }
  if (multiline)
    {
      GtkWidget *scroll = gtk_scrolled_window_new ();
      ask->field = g_object_ref (gtk_text_view_new ());
      gtk_text_view_set_wrap_mode (GTK_TEXT_VIEW (ask->field), GTK_WRAP_CHAR);
      gtk_text_view_set_accepts_tab (GTK_TEXT_VIEW (ask->field), FALSE);
      gtk_widget_add_css_class (ask->field, "gt-text-area");
      if (initial)
        gtk_text_buffer_set_text (gtk_text_view_get_buffer (GTK_TEXT_VIEW (ask->field)), initial, -1);
      gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroll), ask->field);
      gtk_scrolled_window_set_min_content_height (GTK_SCROLLED_WINDOW (scroll), 120);
      gtk_scrolled_window_set_max_content_height (GTK_SCROLLED_WINDOW (scroll), 240);
      gtk_scrolled_window_set_propagate_natural_height (GTK_SCROLLED_WINDOW (scroll), TRUE);
      gtk_accessible_update_property (GTK_ACCESSIBLE (ask->field), GTK_ACCESSIBLE_PROPERTY_LABEL, title, -1);
      gtk_box_append (GTK_BOX (box), scroll);
    }
  else
    {
      ask->field = g_object_ref (gtk_entry_new ());
      gtk_widget_add_css_class (ask->field, "vibeos-entry");
      gtk_editable_set_text (GTK_EDITABLE (ask->field), initial ? initial : "");
      if (placeholder)
        gtk_entry_set_placeholder_text (GTK_ENTRY (ask->field), placeholder);
      if (number)
        gtk_entry_set_input_purpose (GTK_ENTRY (ask->field), GTK_INPUT_PURPOSE_DIGITS);
      else
        gtk_entry_set_input_hints (GTK_ENTRY (ask->field), GTK_INPUT_HINT_NO_SPELLCHECK | GTK_INPUT_HINT_LOWERCASE);
      gtk_accessible_update_property (GTK_ACCESSIBLE (ask->field), GTK_ACCESSIBLE_PROPERTY_LABEL, title, -1);
      g_signal_connect (ask->field, "activate", G_CALLBACK (on_entry_activate), dialog);
      gtk_box_append (GTK_BOX (box), ask->field);
    }
  vibeos_dialog_set_content (dialog, box);
  vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (dialog, _("OK"), VIBEOS_RESPONSE_OK);
  g_signal_connect (dialog, "response", G_CALLBACK (on_ask_response), ask);
  vibeos_dialog_present (dialog, parent);
}

void
gt_ui_ask_text (GtkWidget *parent, const char *title, const char *message, const char *initial,
                const char *placeholder, gboolean multiline, GtUiText done, gpointer data)
{
  ask_field (parent, title, message, initial, placeholder, multiline, FALSE, done, data);
}

void
gt_ui_ask_number (GtkWidget *parent, const char *title, const char *message, int value, GtUiText done, gpointer data)
{
  g_autofree char *initial = g_strdup_printf ("%d", value);
  ask_field (parent, title, message, initial, NULL, FALSE, TRUE, done, data);
}

void
gt_ui_confirm (GtkWidget *parent, const char *title, const char *message, const char *yes, GtUiYes done,
               gpointer data)
{
  VibeosDialog *dialog = vibeos_dialog_new (title);
  Ask *ask = g_new0 (Ask, 1);

  ask->yes_done = done;
  ask->data = data;
  if (message)
    vibeos_dialog_set_message (dialog, message);
  vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (dialog, yes, VIBEOS_RESPONSE_OK);
  g_signal_connect (dialog, "response", G_CALLBACK (on_ask_response), ask);
  vibeos_dialog_present (dialog, parent);
}

/* ---- the clipboard, sharing, opening -------------------------------------------------------------------------- */

void
gt_ui_copy (GtkWidget *from, const char *text, const char *toast)
{
  gdk_clipboard_set_text (gtk_widget_get_clipboard (from), text);
  gt_ui_toast (from, toast ? toast : _("Copied"));
}

#define PORTAL_NAME "org.freedesktop.portal.Desktop"
#define PORTAL_PATH "/org/freedesktop/portal/desktop"
#define EMAIL_IFACE "org.freedesktop.portal.Email"

static void
on_composed (GObject *source, GAsyncResult *result, gpointer data)
{
  GtkWidget *from = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, &error);

  if (!reply && (g_error_matches (error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD)
                 || g_error_matches (error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_INTERFACE)
                 || g_error_matches (error, G_DBUS_ERROR, G_DBUS_ERROR_SERVICE_UNKNOWN)))
    gt_ui_toast (from, _("Sharing is not available"));
  else if (!reply)
    {
      g_message ("The Email portal did not take the text: %s", error->message);
      gt_ui_toast (from, _("Could not share"));
    }
  g_object_unref (from);
}

void
gt_ui_share_text (GtkWidget *from, const char *subject, const char *text)
{
  g_autoptr (GDBusConnection) bus = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, NULL);
  GVariantBuilder options;

  if (!bus)
    return;
  g_variant_builder_init (&options, G_VARIANT_TYPE_VARDICT);
  if (subject)
    g_variant_builder_add (&options, "{sv}", "subject", g_variant_new_string (subject));
  g_variant_builder_add (&options, "{sv}", "body", g_variant_new_string (text));
  g_dbus_connection_call (bus, PORTAL_NAME, PORTAL_PATH, EMAIL_IFACE, "ComposeEmail",
                          g_variant_new ("(sa{sv})", "", &options), G_VARIANT_TYPE ("(o)"), G_DBUS_CALL_FLAGS_NONE,
                          -1, NULL, on_composed, g_object_ref (from));
}

static void
on_launched (GObject *source, GAsyncResult *result, gpointer data)
{
  GtkWidget *from = data;
  g_autoptr (GError) error = NULL;

  if (!gtk_file_launcher_launch_finish (GTK_FILE_LAUNCHER (source), result, &error)
      && !g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
    {
      g_message ("%s", error->message);
      gt_ui_toast (from, _("No app opens this file"));
    }
  g_object_unref (from);
}

void
gt_ui_open_path (GtkWidget *from, const char *path, gboolean folder)
{
  g_autoptr (GFile) file = g_file_new_for_path (path);
  g_autoptr (GtkFileLauncher) launcher = gtk_file_launcher_new (file);
  GtkRoot *root = gtk_widget_get_root (from);

  if (folder)
    gtk_file_launcher_open_containing_folder (launcher, GTK_IS_WINDOW (root) ? GTK_WINDOW (root) : NULL, NULL,
                                              on_launched, g_object_ref (from));
  else
    gtk_file_launcher_launch (launcher, GTK_IS_WINDOW (root) ? GTK_WINDOW (root) : NULL, NULL, on_launched,
                              g_object_ref (from));
}

const char *
gt_ui_state_text (const char *state)
{
  if (g_str_equal (state, "checking"))
    return _("Checking");
  if (g_str_equal (state, "metadata"))
    return _("Getting the torrent's details");
  if (g_str_equal (state, "downloading"))
    return _("Downloading");
  if (g_str_equal (state, "seeding"))
    return _("Seeding");
  if (g_str_equal (state, "finished"))
    return _("Finished");
  if (g_str_equal (state, "paused"))
    return _("Paused");
  if (g_str_equal (state, "queued"))
    return _("Queued");
  if (g_str_equal (state, "error"))
    return _("Error");
  if (g_str_equal (state, "moving"))
    return _("Moving");
  return state;
}
