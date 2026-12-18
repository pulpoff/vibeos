/* gt-create: making a .torrent of a file or folder (gt-pages.h). The daemon hashes it (a thread of its own), saves the
 * .torrent in Downloads and, unless told not to, seeds it from where the files are; the page then shows where it was
 * saved and its magnet link, to copy or share. */
#include "gt-pages.h"

#include "gt-client.h"
#include "gt-ui.h"

#include <glib/gi18n.h>
#include <spongy-gtk.h>
#include <vibeos.h>

typedef struct {
  GtkWidget *page, *bar, *source_row, *trackers_row, *seeds_row, *comment_row, *kind_row, *priv, *seed;
  GtkWidget *progress_group, *progress, *result_group, *saved_row, *magnet_row;
  char      *source, *job, *saved, *magnet, *comment;
  char     **trackers, **web_seeds;
  int        kind;
  gulong     progress_handler, done_handler;
} Create;

static const char *const kind_ids[] = { "hybrid", "v1", "v2", NULL };
static const char *const kind_names[] = { N_("v1 and v2 (hybrid)"), N_("v1 only"), N_("v2 only"), NULL };

static void
create_free (Create *c)
{
  if (c->job)
    gt_client_call ("CancelCreate", g_variant_new ("(s)", c->job), NULL, NULL);
  g_signal_handler_disconnect (gt_client_get_default (), c->progress_handler);
  g_signal_handler_disconnect (gt_client_get_default (), c->done_handler);
  g_free (c->source);
  g_free (c->job);
  g_free (c->saved);
  g_free (c->magnet);
  g_free (c->comment);
  g_strfreev (c->trackers);
  g_strfreev (c->web_seeds);
  g_free (c);
}

static void
show_lists (Create *c)
{
  guint n = c->trackers ? g_strv_length (c->trackers) : 0, w = c->web_seeds ? g_strv_length (c->web_seeds) : 0;
  g_autofree char *t = n ? g_strdup_printf (ngettext ("%u tracker", "%u trackers", n), n) : g_strdup (_("None"));
  g_autofree char *s = w ? g_strdup_printf (ngettext ("%u web seed", "%u web seeds", w), w) : g_strdup (_("None"));

  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (c->trackers_row), t);
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (c->seeds_row), s);
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (c->comment_row), c->comment && *c->comment ? c->comment : _("None"));
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (c->kind_row), _(kind_names[c->kind]));
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (c->source_row), c->source ? c->source : _("Not chosen"));
}

static void
on_source_chosen (GObject *source, GAsyncResult *res, gpointer data)
{
  GtkWidget *page = data;
  Create *c = g_object_get_data (G_OBJECT (page), "gt-create");
  gboolean folder = GPOINTER_TO_INT (g_object_get_data (source, "gt-folder"));
  g_autoptr (GFile) file = folder ? gtk_file_dialog_select_folder_finish (GTK_FILE_DIALOG (source), res, NULL)
                                  : gtk_file_dialog_open_finish (GTK_FILE_DIALOG (source), res, NULL);

  if (c && file && g_file_get_path (file))
    {
      g_free (c->source);
      c->source = g_file_get_path (file);
      show_lists (c);
    }
  g_object_unref (page);
}

static void
choose (Create *c, GtkWidget *row, gboolean folder)
{
  GtkFileDialog *dialog = gtk_file_dialog_new ();

  g_object_set_data (G_OBJECT (dialog), "gt-folder", GINT_TO_POINTER (folder));
  gtk_file_dialog_set_title (dialog, folder ? _("Choose a folder") : _("Choose a file"));
  if (folder)
    gtk_file_dialog_select_folder (dialog, GTK_WINDOW (gtk_widget_get_root (row)), NULL, on_source_chosen,
                                   g_object_ref (c->page));
  else
    gtk_file_dialog_open (dialog, GTK_WINDOW (gtk_widget_get_root (row)), NULL, on_source_chosen,
                          g_object_ref (c->page));
  g_object_unref (dialog);
}

static void
on_choose_file (GtkWidget *row, Create *c)
{
  choose (c, row, FALSE);
}

static void
on_choose_folder (GtkWidget *row, Create *c)
{
  choose (c, row, TRUE);
}

static char **
lines_of (const char *text)
{
  g_auto (GStrv) lines = g_strsplit_set (text, "\n ", -1);
  g_autoptr (GStrvBuilder) b = g_strv_builder_new ();

  for (char **l = lines; *l; l++)
    if (**l)
      g_strv_builder_add (b, *l);
  return g_strv_builder_end (b);
}

static void
on_trackers_set (const char *text, gpointer data)
{
  Create *c = data;
  g_strfreev (c->trackers);
  c->trackers = lines_of (text);
  show_lists (c);
}

static void
on_trackers (GtkWidget *row, Create *c)
{
  g_autofree char *now = c->trackers ? g_strjoinv ("\n", c->trackers) : NULL;
  gt_ui_ask_text (row, _("Trackers"), _("One tracker address a line. Without any, peers find it through the DHT."),
                  now, NULL, TRUE, on_trackers_set, c);
}

static void
on_seeds_set (const char *text, gpointer data)
{
  Create *c = data;
  g_strfreev (c->web_seeds);
  c->web_seeds = lines_of (text);
  show_lists (c);
}

static void
on_seeds (GtkWidget *row, Create *c)
{
  g_autofree char *now = c->web_seeds ? g_strjoinv ("\n", c->web_seeds) : NULL;
  gt_ui_ask_text (row, _("Web seeds"), _("Web addresses the same files can be downloaded from, one a line."), now,
                  NULL, TRUE, on_seeds_set, c);
}

static void
on_comment_set (const char *text, gpointer data)
{
  Create *c = data;
  g_free (c->comment);
  c->comment = g_strdup (text);
  show_lists (c);
}

static void
on_comment (GtkWidget *row, Create *c)
{
  gt_ui_ask_text (row, _("Comment"), NULL, c->comment, NULL, FALSE, on_comment_set, c);
}

static void
on_kind_picked (GtkWidget *picker, guint index, gpointer data)
{
  Create *c = data;
  c->kind = index;
  show_lists (c);
}

static void
on_pop (GtkWidget *bar, gpointer data)
{
  gt_ui_pop (bar);
}

static void
on_kind (GtkWidget *row, Create *c)
{
  g_autoptr (GStrvBuilder) b = g_strv_builder_new ();
  for (int i = 0; kind_names[i]; i++)
    g_strv_builder_add (b, _(kind_names[i]));
  g_auto (GStrv) labels = g_strv_builder_end (b);
  GtkWidget *picker = vibeos_settings_picker_new (_("Torrent version"), (const char *const *) labels, c->kind,
                                                  on_kind_picked, c);
  g_signal_connect (vibeos_settings_page_get_bar (picker), "back", G_CALLBACK (on_pop), NULL);
  gt_ui_push (row, picker);
}

static void
on_created (GVariant *result, const GError *error, gpointer data)
{
  Create *c = g_object_get_data (G_OBJECT (data), "gt-create");

  if (!c)
    return;
  if (!result)
    {
      g_autofree char *text = gt_client_error_text (error);
      gt_ui_toast (c->page, text);
      gtk_widget_set_visible (c->progress_group, FALSE);
      return;
    }
  g_free (c->job);
  c->job = g_variant_dup_string (result, NULL);
}

static void
on_create (GtkWidget *button, Create *c)
{
  GVariantBuilder b;

  if (!c->source)
    {
      gt_ui_toast (c->page, _("Choose a file or a folder first"));
      return;
    }
  if (c->job)
    return;
  g_variant_builder_init (&b, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add (&b, "{sv}", "kind", g_variant_new_string (kind_ids[c->kind]));
  if (c->trackers)
    g_variant_builder_add (&b, "{sv}", "trackers", g_variant_new_strv ((const char *const *) c->trackers, -1));
  if (c->web_seeds)
    g_variant_builder_add (&b, "{sv}", "web-seeds", g_variant_new_strv ((const char *const *) c->web_seeds, -1));
  if (c->comment && *c->comment)
    g_variant_builder_add (&b, "{sv}", "comment", g_variant_new_string (c->comment));
  g_variant_builder_add (&b, "{sv}", "private",
                         g_variant_new_boolean (vibeos_switch_get_active (VIBEOS_SWITCH (c->priv))));
  g_variant_builder_add (&b, "{sv}", "seed", g_variant_new_boolean (vibeos_switch_get_active (VIBEOS_SWITCH (c->seed))));
  gtk_progress_bar_set_fraction (GTK_PROGRESS_BAR (c->progress), 0);
  gtk_widget_set_visible (c->progress_group, TRUE);
  gtk_widget_set_visible (c->result_group, FALSE);
  gt_client_call_for (G_OBJECT (c->page), "Create", g_variant_new ("(sa{sv})", c->source, &b), on_created);
}

static void
on_progress (GtClient *client, const char *job, double fraction, Create *c)
{
  if (c->job && g_str_equal (job, c->job))
    gtk_progress_bar_set_fraction (GTK_PROGRESS_BAR (c->progress), fraction);
}

static void
on_done (GtClient *client, const char *job, const char *path, const char *magnet, const char *error, Create *c)
{
  if (!c->job || !g_str_equal (job, c->job))
    return;
  g_clear_pointer (&c->job, g_free);
  gtk_widget_set_visible (c->progress_group, FALSE);
  if (*error || !*path)
    {
      gt_ui_toast (c->page, *error ? error : _("Could not create the torrent"));
      return;
    }
  g_free (c->saved);
  g_free (c->magnet);
  c->saved = g_strdup (path);
  c->magnet = g_strdup (magnet);
  gt_ui_value_row_set (c->saved_row, path);
  gt_ui_value_row_set (c->magnet_row, magnet);
  gtk_widget_set_visible (c->result_group, TRUE);
  gt_ui_toast (c->page, _("Torrent created"));
}

static void
on_open_saved (GtkWidget *row, Create *c)
{
  if (c->saved)
    gt_ui_open_path (row, c->saved, TRUE);
}

static void
on_copy (GtkWidget *row, Create *c)
{
  if (c->magnet)
    gt_ui_copy (row, c->magnet, _("Magnet link copied"));
}

static void
on_share (GtkWidget *row, Create *c)
{
  g_autofree char *name = c->source ? g_path_get_basename (c->source) : NULL;

  if (c->magnet)
    gt_ui_share_text (row, name, c->magnet);
}

static void
on_cancel (GtkWidget *row, Create *c)
{
  if (c->job)
    gt_client_call ("CancelCreate", g_variant_new ("(s)", c->job), NULL, NULL);
}

static GtkWidget *
add_link (GtkWidget *group, const char *icon, const char *title, const char *summary, GCallback clicked, Create *c)
{
  GtkWidget *row = vibeos_list_row_new (title, summary);

  if (icon)
    vibeos_list_row_set_icon (VIBEOS_LIST_ROW (row), icon);
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (row), TRUE);
  g_signal_connect (row, "clicked", clicked, c);
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), row);
  return row;
}

GtkWidget *
gt_create_new (void)
{
  Create *c = g_new0 (Create, 1);
  GtkWidget *column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *scroll = spongy_scroll_view_new (), *g, *row;

  gtk_widget_add_css_class (column, "gt-column");
  g = gt_ui_section (column, _("What to share"));
  c->source_row = vibeos_list_row_new (_("Chosen"), NULL);
  vibeos_card_list_append (VIBEOS_CARD_LIST (g), c->source_row);
  add_link (g, "gt-file-symbolic", _("Choose a file"), NULL, G_CALLBACK (on_choose_file), c);
  add_link (g, "gt-folder-symbolic", _("Choose a folder"), NULL, G_CALLBACK (on_choose_folder), c);

  g = gt_ui_section (column, _("Torrent"));
  c->trackers_row = add_link (g, NULL, _("Trackers"), NULL, G_CALLBACK (on_trackers), c);
  c->seeds_row = add_link (g, NULL, _("Web seeds"), NULL, G_CALLBACK (on_seeds), c);
  c->comment_row = add_link (g, NULL, _("Comment"), NULL, G_CALLBACK (on_comment), c);
  c->kind_row = add_link (g, NULL, _("Torrent version"), NULL, G_CALLBACK (on_kind), c);
  row = vibeos_settings_row_switch (g, NULL, _("Private"), _("Peers come from its trackers only"), NULL, NULL);
  c->priv = vibeos_settings_row_get_switch (row);
  row = vibeos_settings_row_switch (g, NULL, _("Start seeding"), _("Others can download it from you at once"), NULL,
                                    NULL);
  c->seed = vibeos_settings_row_get_switch (row);
  vibeos_switch_set_active (VIBEOS_SWITCH (c->seed), TRUE);

  c->progress_group = gt_ui_section (column, _("Creating"));
  c->progress = gtk_progress_bar_new ();
  gtk_widget_add_css_class (c->progress, "gt-create-bar");
  row = vibeos_list_row_new (_("Reading the files"), NULL);
  GtkWidget *cancel = vibeos_text_button_new (_("Cancel"));
  g_signal_connect (cancel, "clicked", G_CALLBACK (on_cancel), c);
  vibeos_list_row_set_end_widget (VIBEOS_LIST_ROW (row), cancel);
  vibeos_card_list_append (VIBEOS_CARD_LIST (c->progress_group), row);
  vibeos_card_list_append (VIBEOS_CARD_LIST (c->progress_group), c->progress);
  gtk_widget_set_visible (c->progress_group, FALSE);

  c->result_group = gt_ui_section (column, _("Created"));
  c->saved_row = gt_ui_value_row (_("Saved as"), "");
  vibeos_list_row_set_end_icon (VIBEOS_LIST_ROW (c->saved_row), "gt-folder-symbolic");
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (c->saved_row), TRUE);
  g_signal_connect (c->saved_row, "clicked", G_CALLBACK (on_open_saved), c);
  vibeos_card_list_append (VIBEOS_CARD_LIST (c->result_group), c->saved_row);
  c->magnet_row = gt_ui_value_row (_("Magnet link"), "");
  vibeos_list_row_set_end_icon (VIBEOS_LIST_ROW (c->magnet_row), "gt-copy-symbolic");
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (c->magnet_row), TRUE);
  g_signal_connect (c->magnet_row, "clicked", G_CALLBACK (on_copy), c);
  vibeos_card_list_append (VIBEOS_CARD_LIST (c->result_group), c->magnet_row);
  add_link (c->result_group, "gt-share-symbolic", _("Share magnet link"), NULL, G_CALLBACK (on_share), c);
  gtk_widget_set_visible (c->result_group, FALSE);

  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroll), vibeos_clamp_new (column, 720));
  c->page = gt_ui_page_new (_("Create torrent"), TRUE, scroll, &c->bar);
  g_object_set_data_full (G_OBJECT (c->page), "gt-create", c, (GDestroyNotify) create_free);
  GtkWidget *create = gt_ui_fa_glyph (vibeos_top_bar_add_action (VIBEOS_TOP_BAR (c->bar), "gt-check-symbolic"));
  gtk_accessible_update_property (GTK_ACCESSIBLE (create), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Create"), -1);
  gtk_widget_set_tooltip_text (create, _("Create"));
  g_signal_connect (create, "clicked", G_CALLBACK (on_create), c);
  c->progress_handler = g_signal_connect (gt_client_get_default (), "create-progress", G_CALLBACK (on_progress), c);
  c->done_handler = g_signal_connect (gt_client_get_default (), "create-done", G_CALLBACK (on_done), c);
  show_lists (c);
  return c->page;
}
