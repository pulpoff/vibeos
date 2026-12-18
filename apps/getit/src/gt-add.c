/* gt-add: adding a torrent (gt-pages.h).
 *
 * A .torrent file (the file chooser, or opened with Getit), the web address of one (downloaded here, with libsoup), or
 * a magnet link: each opens the add page, where the name, the size and the files show, and the folder, the files
 * wanted and how to download are chosen before Add. A magnet's files show once its metadata comes from the swarm:
 * meanwhile it is a hidden torrent in the daemon that downloads nothing (AddMagnet with preview), dropped if the page
 * is left without adding it. */
#include "gt-pages.h"

#include "gt-client.h"
#include "gt-format.h"
#include "gt-ui.h"

#include <glib/gi18n.h>
#include <libsoup/soup.h>
#include <spongy-gtk.h>
#include <vibeos.h>

#define MAX_TORRENT_SIZE (16 * 1024 * 1024)

typedef struct {
  GtkWidget *page, *bar, *column, *name_row, *wait_row, *folder_row, *free_row, *files_group, *all_row, *comment_row;
  GtkWidget *sequential, *first_last, *paused;
  GBytes    *torrent;     /* a .torrent's bytes, or NULL for a magnet */
  char      *magnet_id;   /* the magnet's hidden torrent */
  char      *folder;
  GPtrArray *checks;      /* one check button per file */
  gboolean   added, has_files;
  gulong     metadata_handler;
  GSettings *settings;
} Add;

static void
add_free (Add *a)
{
  if (a->magnet_id && !a->added)
    gt_client_call ("Cancel", g_variant_new ("(s)", a->magnet_id), NULL, NULL);
  if (a->metadata_handler)
    g_signal_handler_disconnect (gt_client_get_default (), a->metadata_handler);
  g_clear_pointer (&a->torrent, g_bytes_unref);
  g_free (a->magnet_id);
  g_free (a->folder);
  g_ptr_array_unref (a->checks);
  g_clear_object (&a->settings);
  g_free (a);
}

static void
show_free_space (Add *a)
{
  g_autoptr (GFile) dir = g_file_new_for_path (a->folder);
  g_autoptr (GFileInfo) info = NULL;

  /* the folder may not be there yet: its nearest parent that is */
  g_object_ref (dir);
  while (dir && !(info = g_file_query_filesystem_info (dir, G_FILE_ATTRIBUTE_FILESYSTEM_FREE, NULL, NULL)))
    {
      GFile *parent = g_file_get_parent (dir);
      g_object_unref (dir);
      dir = parent;
      if (!dir)
        break;
    }
  if (info)
    {
      g_autofree char *free_text = gt_format_size (g_file_info_get_attribute_uint64 (info,
                                                                                    G_FILE_ATTRIBUTE_FILESYSTEM_FREE));
      gt_ui_value_row_set (a->free_row, free_text);
    }
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (a->folder_row), a->folder);
}

static void
on_folder_chosen (GObject *source, GAsyncResult *res, gpointer data)
{
  Add *a = data;
  g_autoptr (GFile) folder = gtk_file_dialog_select_folder_finish (GTK_FILE_DIALOG (source), res, NULL);

  if (folder && g_file_get_path (folder))
    {
      g_free (a->folder);
      a->folder = g_file_get_path (folder);
      show_free_space (a);
    }
  g_object_unref (a->page);
}

static void
on_folder (GtkWidget *row, Add *a)
{
  g_autoptr (GtkFileDialog) dialog = gtk_file_dialog_new ();
  g_autoptr (GFile) initial = g_file_new_for_path (a->folder);

  gtk_file_dialog_set_title (dialog, _("Save to"));
  gtk_file_dialog_set_initial_folder (dialog, initial);
  g_object_ref (a->page);
  gtk_file_dialog_select_folder (dialog, GTK_WINDOW (gtk_widget_get_root (row)), NULL, on_folder_chosen, a);
}

static void
on_all_toggled (GtkCheckButton *all, Add *a)
{
  gboolean on = gtk_check_button_get_active (all);

  for (guint i = 0; i < a->checks->len; i++)
    gtk_check_button_set_active (a->checks->pdata[i], on);
}

static void
on_file_row (GtkWidget *row, GtkWidget *check)
{
  gtk_check_button_set_active (GTK_CHECK_BUTTON (check), !gtk_check_button_get_active (GTK_CHECK_BUTTON (check)));
}

static GtkWidget *
check_new (gboolean active)
{
  GtkWidget *check = gtk_check_button_new ();

  gtk_check_button_set_active (GTK_CHECK_BUTTON (check), active);
  gtk_widget_add_css_class (check, "gt-check");
  gtk_widget_set_valign (check, GTK_ALIGN_CENTER);
  g_object_set_data (G_OBJECT (check), "vibeos-tappable", GINT_TO_POINTER (1));
  return check;
}

/* the metadata shown: name, size, files, comment */
static void
show_info (Add *a, GVariant *info)
{
  const char *name = "", *comment = "";
  guint64 size = 0;
  gboolean priv = FALSE;
  g_autoptr (GVariant) files = g_variant_lookup_value (info, "files", G_VARIANT_TYPE ("a(st)"));

  g_variant_lookup (info, "name", "&s", &name);
  g_variant_lookup (info, "size", "t", &size);
  g_variant_lookup (info, "comment", "&s", &comment);
  g_variant_lookup (info, "private", "b", &priv);
  vibeos_list_row_set_title (VIBEOS_LIST_ROW (a->name_row), name);
  g_autofree char *size_text = gt_format_size (size);
  gsize n = files ? g_variant_n_children (files) : 0;
  /* TRANSLATORS: a torrent's size and how many files: "27.0 MB · 5 files" */
  g_autofree char *summary = g_strdup_printf (ngettext ("%s · %zu file", "%s · %zu files", n), size_text, n);
  if (priv)
    {
      g_autofree char *with = g_strdup_printf (_("%s · Private"), summary);
      g_free (summary);
      summary = g_steal_pointer (&with);
    }
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (a->name_row), summary);
  gtk_widget_set_visible (a->wait_row, FALSE);
  if (*comment)
    {
      gt_ui_value_row_set (a->comment_row, comment);
      gtk_widget_set_visible (a->comment_row, TRUE);
    }
  if (!files || a->has_files)
    return;
  a->has_files = TRUE;

  /* Files: every one ticked, and a row that ticks or clears them all */
  GtkWidget *group = gt_ui_section (a->files_group, _("Files"));
  GtkWidget *all = check_new (TRUE);
  a->all_row = vibeos_list_row_new (_("All files"), NULL);
  vibeos_list_row_set_end_widget (VIBEOS_LIST_ROW (a->all_row), all);
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (a->all_row), TRUE);
  g_signal_connect (a->all_row, "clicked", G_CALLBACK (on_file_row), all);
  g_signal_connect (all, "toggled", G_CALLBACK (on_all_toggled), a);
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), a->all_row);
  GVariantIter iter;
  const char *path;
  guint64 fsize;
  g_variant_iter_init (&iter, files);
  while (g_variant_iter_next (&iter, "(&st)", &path, &fsize))
    {
      g_autofree char *base = g_path_get_basename (path);
      g_autofree char *dir = g_path_get_dirname (path);
      g_autofree char *sz = gt_format_size (fsize);
      g_autofree char *sub = g_str_equal (dir, ".") ? g_strdup (sz) : g_strdup_printf ("%s · %s", dir, sz);
      GtkWidget *check = check_new (TRUE);
      GtkWidget *row = vibeos_list_row_new (base, sub);
      gtk_accessible_update_property (GTK_ACCESSIBLE (check), GTK_ACCESSIBLE_PROPERTY_LABEL, base, -1);
      vibeos_list_row_set_end_widget (VIBEOS_LIST_ROW (row), check);
      vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (row), TRUE);
      g_signal_connect (row, "clicked", G_CALLBACK (on_file_row), check);
      vibeos_card_list_append (VIBEOS_CARD_LIST (group), row);
      g_ptr_array_add (a->checks, check);
    }
}

static GVariant *
options_of (Add *a)
{
  GVariantBuilder b, wanted;
  gboolean any = FALSE;

  g_variant_builder_init (&b, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add (&b, "{sv}", "save-path", g_variant_new_string (a->folder));
  g_variant_builder_add (&b, "{sv}", "sequential",
                         g_variant_new_boolean (vibeos_switch_get_active (VIBEOS_SWITCH (a->sequential))));
  g_variant_builder_add (&b, "{sv}", "first-last",
                         g_variant_new_boolean (vibeos_switch_get_active (VIBEOS_SWITCH (a->first_last))));
  g_variant_builder_add (&b, "{sv}", "paused", g_variant_new_boolean (vibeos_switch_get_active (VIBEOS_SWITCH (a->paused))));
  if (a->checks->len)
    {
      g_variant_builder_init (&wanted, G_VARIANT_TYPE ("ab"));
      for (guint i = 0; i < a->checks->len; i++)
        {
          gboolean on = gtk_check_button_get_active (a->checks->pdata[i]);
          any = any || on;
          g_variant_builder_add (&wanted, "b", on);
        }
      g_variant_builder_add (&b, "{sv}", "wanted", g_variant_builder_end (&wanted));
    }
  (void) any;
  return g_variant_builder_end (&b);
}

static void
on_added (GVariant *result, const GError *error, gpointer data)
{
  GtkWidget *page = data;
  Add *a = g_object_get_data (G_OBJECT (page), "gt-add");

  if (error)
    {
      g_autofree char *text = gt_client_error_text (error);
      gt_ui_toast (page, text);
      if (a)
        a->added = FALSE;
      return;
    }
  if (a)
    a->added = TRUE;
  gt_ui_toast (page, _("Torrent added"));
  gt_ui_pop (page);
}

static gboolean
nothing_chosen (Add *a)
{
  for (guint i = 0; i < a->checks->len; i++)
    if (gtk_check_button_get_active (a->checks->pdata[i]))
      return FALSE;
  return a->checks->len > 0;
}

static void
on_add (GtkWidget *button, Add *a)
{
  if (nothing_chosen (a))
    {
      gt_ui_toast (a->page, _("Choose at least one file"));
      return;
    }
  a->added = TRUE;
  if (a->torrent)
    gt_client_call_for (G_OBJECT (a->page), "Add",
                        g_variant_new ("(@ay@a{sv})",
                                       g_variant_new_from_bytes (G_VARIANT_TYPE ("ay"), a->torrent, TRUE),
                                       options_of (a)),
                        on_added);
  else if (a->magnet_id)
    gt_client_call_for (G_OBJECT (a->page), "Confirm", g_variant_new ("(s@a{sv})", a->magnet_id, options_of (a)),
                        on_added);
}

static GtkWidget *
switch_row (GtkWidget *group, const char *title, const char *summary, gboolean on, GtkWidget **sw)
{
  GtkWidget *row = vibeos_settings_row_switch (group, NULL, title, summary, NULL, NULL);

  *sw = vibeos_settings_row_get_switch (row);
  vibeos_switch_set_active (VIBEOS_SWITCH (*sw), on);
  return row;
}

static Add *
add_page_new (GtkWidget *from)
{
  Add *a = g_new0 (Add, 1);
  GtkWidget *scroll = spongy_scroll_view_new (), *group;

  a->settings = g_settings_new ("vibeos.Getit");
  a->checks = g_ptr_array_new ();
  a->folder = g_settings_get_string (a->settings, "download-folder");
  if (!*a->folder)
    {
      g_free (a->folder);
      const char *dl = g_get_user_special_dir (G_USER_DIRECTORY_DOWNLOAD);
      a->folder = dl ? g_strdup (dl) : g_build_filename (g_get_home_dir (), "Downloads", NULL);
    }
  a->column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (a->column, "gt-column");
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroll), vibeos_clamp_new (a->column, 720));
  a->page = gt_ui_page_new (_("Add torrent"), TRUE, scroll, &a->bar);
  g_object_set_data_full (G_OBJECT (a->page), "gt-add", a, (GDestroyNotify) add_free);
  GtkWidget *add = gt_ui_fa_glyph (vibeos_top_bar_add_action (VIBEOS_TOP_BAR (a->bar), "gt-download-symbolic"));
  gtk_accessible_update_property (GTK_ACCESSIBLE (add), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Add"), -1);
  gtk_widget_set_tooltip_text (add, _("Add"));
  g_signal_connect (add, "clicked", G_CALLBACK (on_add), a);

  group = gt_ui_section (a->column, NULL);
  a->name_row = vibeos_list_row_new ("", NULL);
  GdkRGBA fill = vibeos_color (VIBEOS_PRIMARY_CONTAINER), glyph = vibeos_color (VIBEOS_ON_PRIMARY_CONTAINER);
  vibeos_list_row_set_icon_circle (VIBEOS_LIST_ROW (a->name_row), "gt-magnet-symbolic", &fill, &glyph);
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), a->name_row);
  a->wait_row = vibeos_list_row_new (_("Getting the torrent's details"),
                                     _("Its name and files come from the peers sharing it. This can take a while."));
  GtkWidget *spinner = gtk_spinner_new ();
  gtk_spinner_start (GTK_SPINNER (spinner));
  vibeos_list_row_set_end_widget (VIBEOS_LIST_ROW (a->wait_row), spinner);
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), a->wait_row);
  a->comment_row = gt_ui_value_row (_("Comment"), "");
  gtk_widget_set_visible (a->comment_row, FALSE);
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), a->comment_row);

  group = gt_ui_section (a->column, _("Save to"));
  a->folder_row = vibeos_list_row_new (_("Folder"), a->folder);
  vibeos_list_row_set_chevron (VIBEOS_LIST_ROW (a->folder_row));
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (a->folder_row), TRUE);
  g_signal_connect (a->folder_row, "clicked", G_CALLBACK (on_folder), a);
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), a->folder_row);
  a->free_row = gt_ui_value_row (_("Free space"), "");
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), a->free_row);
  show_free_space (a);

  group = gt_ui_section (a->column, _("Downloading"));
  switch_row (group, _("Download in order"), _("Pieces in their order, so a video can play while it downloads"),
              g_settings_get_boolean (a->settings, "sequential"), &a->sequential);
  switch_row (group, _("First and last pieces first"), _("A file's start and end come first, for previews"),
              g_settings_get_boolean (a->settings, "first-last"), &a->first_last);
  switch_row (group, _("Don't start yet"), _("Added paused, to start later"), FALSE, &a->paused);

  a->files_group = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_append (GTK_BOX (a->column), a->files_group);
  return a;
}

/* ---- from a .torrent ------------------------------------------------------------------------------------------ */

typedef struct {
  GtkWidget *from;
  GBytes    *bytes;
} Inspecting;

static void
on_inspected (GVariant *info, const GError *error, gpointer data)
{
  Inspecting *in = data;

  if (!info)
    {
      g_autofree char *text = gt_client_error_text (error);
      gt_ui_toast (in->from, text);
    }
  else
    {
      Add *a = add_page_new (in->from);
      a->torrent = g_bytes_ref (in->bytes);
      gtk_widget_set_visible (a->wait_row, FALSE);
      show_info (a, info);
      gt_ui_push (in->from, a->page);
    }
  g_object_unref (in->from);
  g_bytes_unref (in->bytes);
  g_free (in);
}

static void
show_torrent_bytes (GtkWidget *from, GBytes *bytes)
{
  Inspecting *in = g_new0 (Inspecting, 1);

  if (g_bytes_get_size (bytes) > MAX_TORRENT_SIZE)
    {
      gt_ui_toast (from, _("This is not a torrent file"));
      return;
    }
  in->from = g_object_ref (from);
  in->bytes = g_bytes_ref (bytes);
  gt_client_call ("Inspect", g_variant_new ("(@ay)", g_variant_new_from_bytes (G_VARIANT_TYPE ("ay"), bytes, TRUE)),
                  on_inspected, in);
}

static void
on_loaded (GObject *source, GAsyncResult *res, gpointer data)
{
  GtkWidget *from = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) bytes = g_file_load_bytes_finish (G_FILE (source), res, NULL, &error);

  if (!bytes)
    {
      g_message ("%s", error->message);
      gt_ui_toast (from, _("Could not read the file"));
    }
  else
    show_torrent_bytes (from, bytes);
  g_object_unref (from);
}

static void
load_file (GtkWidget *from, GFile *file)
{
  g_file_load_bytes_async (file, NULL, on_loaded, g_object_ref (from));
}

static void
on_file_chosen (GObject *source, GAsyncResult *res, gpointer data)
{
  GtkWidget *from = data;
  g_autoptr (GFile) file = gtk_file_dialog_open_finish (GTK_FILE_DIALOG (source), res, NULL);

  if (file)
    load_file (from, file);
  g_object_unref (from);
}

void
gt_add_choose_file (GtkWidget *from)
{
  g_autoptr (GtkFileDialog) dialog = gtk_file_dialog_new ();
  g_autoptr (GtkFileFilter) filter = gtk_file_filter_new ();
  g_autoptr (GListStore) filters = g_list_store_new (GTK_TYPE_FILE_FILTER);
  const char *dl = g_get_user_special_dir (G_USER_DIRECTORY_DOWNLOAD);

  gtk_file_filter_set_name (filter, _("Torrent files"));
  gtk_file_filter_add_mime_type (filter, "application/x-bittorrent");
  gtk_file_filter_add_suffix (filter, "torrent");
  g_list_store_append (filters, filter);
  gtk_file_dialog_set_filters (dialog, G_LIST_MODEL (filters));
  gtk_file_dialog_set_default_filter (dialog, filter);
  gtk_file_dialog_set_title (dialog, _("Open a torrent file"));
  if (dl)
    {
      g_autoptr (GFile) folder = g_file_new_for_path (dl);
      gtk_file_dialog_set_initial_folder (dialog, folder);
    }
  gtk_file_dialog_open (dialog, GTK_WINDOW (gtk_widget_get_root (from)), NULL, on_file_chosen, g_object_ref (from));
}

/* ---- from a web address --------------------------------------------------------------------------------------- */

static void
on_downloaded (GObject *source, GAsyncResult *res, gpointer data)
{
  GtkWidget *from = data;
  SoupMessage *msg = soup_session_get_async_result_message (SOUP_SESSION (source), res);
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) bytes = soup_session_send_and_read_finish (SOUP_SESSION (source), res, &error);

  if (!bytes || !SOUP_STATUS_IS_SUCCESSFUL (soup_message_get_status (msg)))
    {
      g_message ("%s", error ? error->message : soup_message_get_reason_phrase (msg));
      gt_ui_toast (from, _("Could not download the torrent file"));
    }
  else
    show_torrent_bytes (from, bytes);
  g_object_unref (from);
}

static void
download_torrent (GtkWidget *from, const char *uri)
{
  static SoupSession *session;
  g_autoptr (SoupMessage) msg = soup_message_new (SOUP_METHOD_GET, uri);

  if (!msg)
    {
      gt_ui_toast (from, _("This is not a magnet link or a web address"));
      return;
    }
  if (!session)
    session = soup_session_new_with_options ("user-agent", "Getit/" GT_VERSION, "timeout", 30, NULL);
  gt_ui_toast (from, _("Downloading the torrent file…"));
  soup_session_send_and_read_async (session, msg, G_PRIORITY_DEFAULT, NULL, on_downloaded, g_object_ref (from));
}

/* ---- from a magnet link --------------------------------------------------------------------------------------- */

static void
on_info (GVariant *info, const GError *error, gpointer data)
{
  GtkWidget *page = data;
  Add *a = g_object_get_data (G_OBJECT (page), "gt-add");
  gboolean has = FALSE;

  if (!info || !a)
    return;
  g_variant_lookup (info, "has-metadata", "b", &has);
  if (has)
    show_info (a, info);
  else
    {
      const char *name = NULL;
      if (g_variant_lookup (info, "name", "&s", &name))
        vibeos_list_row_set_title (VIBEOS_LIST_ROW (a->name_row), name);
    }
}

static void
on_metadata (GtClient *client, const char *id, gpointer data)
{
  Add *a = data;

  if (a->magnet_id && g_str_equal (id, a->magnet_id))
    gt_client_call_for (G_OBJECT (a->page), "Info", g_variant_new ("(s)", id), on_info);
}

typedef struct {
  GtkWidget *from;
  char      *uri;
} Magnet;

static void
on_magnet_added (GVariant *result, const GError *error, gpointer data)
{
  Magnet *m = data;

  if (!result)
    {
      g_autofree char *text = gt_client_error_text (error);
      gt_ui_toast (m->from, text);
    }
  else
    {
      Add *a = add_page_new (m->from);
      g_autoptr (GUri) parsed = NULL;
      a->magnet_id = g_variant_dup_string (result, NULL);
      vibeos_list_row_set_title (VIBEOS_LIST_ROW (a->name_row), _("Magnet link"));
      vibeos_list_row_set_summary (VIBEOS_LIST_ROW (a->name_row), a->magnet_id);
      a->metadata_handler = g_signal_connect (gt_client_get_default (), "metadata", G_CALLBACK (on_metadata), a);
      gt_ui_push (m->from, a->page);
      gt_client_call_for (G_OBJECT (a->page), "Info", g_variant_new ("(s)", a->magnet_id), on_info);
    }
  g_object_unref (m->from);
  g_free (m->uri);
  g_free (m);
}

static void
add_magnet (GtkWidget *from, const char *uri)
{
  Magnet *m = g_new0 (Magnet, 1);
  g_autoptr (GSettings) settings = g_settings_new ("vibeos.Getit");
  g_autofree char *folder = g_settings_get_string (settings, "download-folder");
  GVariantBuilder b;

  m->from = g_object_ref (from);
  m->uri = g_strdup (uri);
  g_variant_builder_init (&b, G_VARIANT_TYPE_VARDICT);
  if (*folder)
    g_variant_builder_add (&b, "{sv}", "save-path", g_variant_new_string (folder));
  gt_client_call ("AddMagnet", g_variant_new ("(sa{sv}b)", uri, &b, TRUE), on_magnet_added, m);
}

/* ---- the ways in ---------------------------------------------------------------------------------------------- */

void
gt_add_open_uri (GtkWidget *from, const char *uri)
{
  g_autofree char *text = g_strstrip (g_strdup (uri));

  if (g_ascii_strncasecmp (text, "magnet:", 7) == 0)
    add_magnet (from, text);
  else if (g_ascii_strncasecmp (text, "http://", 7) == 0 || g_ascii_strncasecmp (text, "https://", 8) == 0)
    download_torrent (from, text);
  else if (g_ascii_strncasecmp (text, "file:", 5) == 0 || text[0] == '/')
    {
      g_autoptr (GFile) file = text[0] == '/' ? g_file_new_for_path (text) : g_file_new_for_uri (text);
      load_file (from, file);
    }
  else if (strlen (text) == 40 || strlen (text) == 64)
    {
      /* a bare info-hash, as Flud takes it */
      g_autofree char *magnet = g_strdup_printf (strlen (text) == 40 ? "magnet:?xt=urn:btih:%s"
                                                                     : "magnet:?xt=urn:btmh:1220%s", text);
      add_magnet (from, magnet);
    }
  else
    gt_ui_toast (from, _("This is not a magnet link or a web address"));
}

static void
on_link (const char *text, gpointer data)
{
  GtkWidget *from = data;

  if (*text)
    gt_add_open_uri (from, text);
  g_object_unref (from);
}

static void
ask_link (GtkWidget *from, const char *initial)
{
  gt_ui_ask_text (from, _("Add a magnet link"), _("A magnet link, or the web address of a .torrent file."), initial,
                  "magnet:?xt=urn:btih:…", FALSE, on_link, g_object_ref (from));
}

static void
on_clipboard (GObject *source, GAsyncResult *res, gpointer data)
{
  GtkWidget *from = data;
  g_autofree char *text = gdk_clipboard_read_text_finish (GDK_CLIPBOARD (source), res, NULL);

  /* a link copied a moment ago is there already, as Flud does */
  if (text)
    g_strstrip (text);
  ask_link (from, text && (g_str_has_prefix (text, "magnet:") || g_str_has_prefix (text, "http://")
                           || g_str_has_prefix (text, "https://")) && !strchr (text, '\n') ? text : "");
  g_object_unref (from);
}

void
gt_add_ask_link (GtkWidget *from)
{
  gdk_clipboard_read_text_async (gtk_widget_get_clipboard (from), NULL, on_clipboard, g_object_ref (from));
}
