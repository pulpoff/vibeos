/* The file chooser's bar and what a tap on a row means in it: see fm-picker.h. */
#include "fm-picker.h"

#include "fm-browser.h"
#include "fm-dialogs.h"
#include "fm-list.h"
#include "fm-ui.h"

#include <glib/gi18n.h>
#include <string.h>

struct _FmPicker {
  FmShell *shell;
  FmPickRequest *request;
  FmPickDone done;
  gpointer data;
  gboolean finished;
  GtkWidget *bar, *entry, *count, *filter, *accept;
  gulong close_handler;
};

FmPickRequest *
fm_pick_request_new (FmPickMode mode)
{
  FmPickRequest *request = g_new0 (FmPickRequest, 1);

  request->mode = mode;
  request->filters = g_ptr_array_new_with_free_func ((GDestroyNotify) fm_filter_free);
  request->filter = -1;
  return request;
}

void
fm_pick_request_free (FmPickRequest *request)
{
  if (!request)
    return;
  g_ptr_array_unref (request->filters);
  g_clear_pointer (&request->names, g_ptr_array_unref);
  g_free (request->accept_label);
  g_free (request->folder);
  g_free (request->name);
  g_free (request);
}

static gboolean
folders_only (FmPicker *picker)
{
  return picker->request->mode == FM_PICK_FOLDER || picker->request->mode == FM_PICK_SAVE_FILES;
}

/* the chosen type filter, or NULL for every file */
static const FmFilter *
current_filter (FmPicker *picker)
{
  FmPickRequest *r = picker->request;

  return r->filter >= 0 && (guint) r->filter < r->filters->len ? r->filters->pdata[r->filter] : NULL;
}

/* the list's rows: every folder (to go into), the files the filter takes, no file when a folder is asked for */
static gboolean
item_accepted (FmItem *item, gpointer data)
{
  FmPicker *picker = data;
  const FmFilter *filter;

  if (fm_item_is_folder (item))
    return TRUE;
  if (folders_only (picker))
    return FALSE;
  filter = current_filter (picker);
  return !filter || fm_filter_accepts (filter, item->name, item->content_type);
}

/* ---- the answer ---------------------------------------------------------------------------------------------------- */

static gboolean
close_window (gpointer data)
{
  GtkWidget *window = data;

  gtk_window_destroy (GTK_WINDOW (window));
  g_object_unref (window);
  return G_SOURCE_REMOVE;
}

/* answers once, then the window goes */
static void
finish (FmPicker *picker, GPtrArray *files)
{
  if (picker->finished)
    return;
  picker->finished = TRUE;
  picker->done (files, picker->request->filter, picker->data);
  if (picker->shell->window && gtk_widget_get_root (picker->shell->window))
    g_idle_add (close_window, g_object_ref (picker->shell->window));
}

void
fm_picker_cancel (FmPicker *picker)
{
  finish (picker, NULL);
}

static void
finish_with (FmPicker *picker, GFile *file)
{
  GPtrArray *files = g_ptr_array_new_with_free_func (g_object_unref);

  g_ptr_array_add (files, g_object_ref (file));
  finish (picker, files);
  g_ptr_array_unref (files);
}

/* the folder the window is in, when it is a real one (not Recent, the Recycle Bin or the network) */
static GFile *
here (FmPicker *picker)
{
  FmBrowser *browser = picker->shell->browser;

  if (picker->shell->page != FM_PAGE_BROWSER || fm_browser_is_virtual (browser))
    return NULL;
  return fm_browser_get_location (browser);
}

static void
on_overwrite (gboolean ok, gpointer data)
{
  FmPicker *picker = g_object_get_data (G_OBJECT (data), "fm-picker-pick");
  GFile *file = data;

  if (ok && picker)
    finish_with (picker, file);
  g_object_unref (file);
}

static void
accept_save (FmPicker *picker)
{
  GFile *folder = here (picker);
  const char *name = gtk_editable_get_text (GTK_EDITABLE (picker->entry));
  g_autofree char *clean = g_strstrip (g_strdup (name));
  GFile *file;

  if (!folder || !*clean)
    return;
  if (strchr (clean, '/'))
    {
      fm_shell_toast (picker->shell, _("A name has no slash in it"));
      return;
    }
  file = g_file_get_child (folder, clean);
  if (g_file_query_exists (file, NULL))
    {
      g_autofree char *message = g_strdup_printf (_("“%s” is there already. Replace it?"), clean);

      g_object_set_data (G_OBJECT (file), "fm-picker-pick", picker);
      fm_confirm_dialog (picker->shell->window, _("Replace the file?"), message, on_overwrite, file);
      return;
    }
  finish_with (picker, file);
  g_object_unref (file);
}

static void
accept_files (FmPicker *picker)
{
  FmList *list = fm_browser_get_list (picker->shell->browser);
  g_autoptr(GPtrArray) items = fm_list_get_selected (list);
  GPtrArray *files = g_ptr_array_new_with_free_func (g_object_unref);

  for (guint i = 0; i < items->len; i++)
    g_ptr_array_add (files, fm_item_get_location (items->pdata[i]));
  if (files->len)
    finish (picker, files);
  g_ptr_array_unref (files);
}

static void
accept_folder (FmPicker *picker)
{
  GFile *folder = here (picker);

  if (!folder)
    return;
  if (picker->request->mode == FM_PICK_SAVE_FILES && picker->request->names)
    {
      GPtrArray *files = g_ptr_array_new_with_free_func (g_object_unref);

      for (guint i = 0; i < picker->request->names->len; i++)
        g_ptr_array_add (files, g_file_get_child (folder, picker->request->names->pdata[i]));
      finish (picker, files);
      g_ptr_array_unref (files);
      return;
    }
  finish_with (picker, folder);
}

static void
on_accept (GtkWidget *button, FmPicker *picker)
{
  switch (picker->request->mode)
    {
    case FM_PICK_SAVE:
      accept_save (picker);
      break;
    case FM_PICK_OPEN:
      accept_files (picker);
      break;
    case FM_PICK_FOLDER:
    case FM_PICK_SAVE_FILES:
      accept_folder (picker);
      break;
    }
}

static void
on_cancel (GtkWidget *button, FmPicker *picker)
{
  fm_picker_cancel (picker);
}

/* ---- the filter ---------------------------------------------------------------------------------------------------- */

static void
show_filter_name (FmPicker *picker)
{
  const FmFilter *filter = current_filter (picker);

  gtk_button_set_label (GTK_BUTTON (picker->filter), filter && filter->name && *filter->name ? filter->name
                                                                                                : _("All files"));
}

static void
on_filter_chosen (int index, gpointer data)
{
  FmPicker *picker = data;

  if (index < 0)
    return;
  /* the row after the app's filters is "All files" */
  picker->request->filter = (guint) index < picker->request->filters->len ? index : -1;
  show_filter_name (picker);
  fm_list_set_accept (fm_browser_get_list (picker->shell->browser), item_accepted, picker);
}

static void
on_filter_clicked (GtkWidget *button, FmPicker *picker)
{
  FmPickRequest *r = picker->request;
  g_autofree FmListRow *rows = g_new0 (FmListRow, r->filters->len + 1);

  for (guint i = 0; i < r->filters->len; i++)
    {
      const FmFilter *filter = r->filters->pdata[i];

      rows[i].glyph = FM_GLYPH_FILE;
      rows[i].label = filter->name && *filter->name ? filter->name : _("Files");
    }
  rows[r->filters->len].glyph = FM_GLYPH_FILE;
  rows[r->filters->len].label = _("All files");
  fm_list_dialog (picker->shell->window, _("Show"), rows, r->filters->len + 1, on_filter_chosen, picker);
}

/* ---- the bar ------------------------------------------------------------------------------------------------------- */

static const char *
accept_label (FmPicker *picker)
{
  if (picker->request->accept_label && *picker->request->accept_label)
    return picker->request->accept_label;
  switch (picker->request->mode)
    {
    case FM_PICK_SAVE:
      return _("Save");
    case FM_PICK_FOLDER:
    case FM_PICK_SAVE_FILES:
      return _("Select");
    case FM_PICK_OPEN:
    default:
      return _("Open");
    }
}

void
fm_picker_update (FmPicker *picker)
{
  FmPickRequest *r = picker->request;
  FmList *list = fm_browser_get_list (picker->shell->browser);
  gboolean selecting = picker->shell->page == FM_PAGE_BROWSER && fm_list_get_selecting (list);
  guint selected = selecting ? fm_list_count_selected (list) : 0;
  gboolean sensitive = TRUE;

  switch (r->mode)
    {
    case FM_PICK_OPEN:
      /* a single file is returned by the tap itself: nothing to confirm */
      gtk_widget_set_visible (picker->accept, r->multiple);
      sensitive = selected > 0;
      break;
    case FM_PICK_SAVE:
      sensitive = here (picker) && *gtk_editable_get_text (GTK_EDITABLE (picker->entry));
      break;
    case FM_PICK_FOLDER:
    case FM_PICK_SAVE_FILES:
      sensitive = here (picker) != NULL;
      break;
    }
  gtk_widget_set_sensitive (picker->accept, sensitive);
  if (r->mode == FM_PICK_OPEN && r->multiple)
    {
      g_autofree char *text = g_strdup_printf (ngettext ("%u selected", "%u selected", selected), selected);

      gtk_label_set_text (GTK_LABEL (picker->count), text);
    }
  gtk_widget_set_visible (picker->count, r->mode == FM_PICK_OPEN && r->multiple);
}

static void
on_entry_changed (GtkEditable *entry, FmPicker *picker)
{
  fm_picker_update (picker);
}

static void
on_entry_activate (GtkEntry *entry, FmPicker *picker)
{
  on_accept (NULL, picker);
}

/* a tap on a row: TRUE when the picker took it (a folder is opened as ever) */
gboolean
fm_picker_activate (FmPicker *picker, FmItem *item)
{
  FmPickRequest *r = picker->request;
  FmList *list = fm_browser_get_list (picker->shell->browser);
  g_autoptr(GFile) location = NULL;

  if (fm_item_is_folder (item))
    return FALSE;
  switch (r->mode)
    {
    case FM_PICK_OPEN:
      if (r->multiple)
        {
          fm_list_start_selection (list, item);
          fm_shell_update_bars (picker->shell);
          return TRUE;
        }
      location = fm_item_get_location (item);
      finish_with (picker, location);
      return TRUE;
    case FM_PICK_SAVE:
      gtk_editable_set_text (GTK_EDITABLE (picker->entry), item->name);
      return TRUE;
    case FM_PICK_FOLDER:
    case FM_PICK_SAVE_FILES:
    default:
      return TRUE;
    }
}

static gboolean
on_close_request (GtkWindow *window, FmPicker *picker)
{
  fm_picker_cancel (picker);
  return FALSE;
}

FmPicker *
fm_picker_attach (FmShell *shell, FmPickRequest *request, FmPickDone done, gpointer data)
{
  FmPicker *picker = g_new0 (FmPicker, 1);
  GtkWidget *main = gtk_widget_get_parent (shell->bottom);
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *cancel = fm_text_button (_("Cancel"));
  g_autoptr(GFile) start = NULL;

  picker->shell = shell;
  picker->request = request;
  picker->done = done;
  picker->data = data;
  shell->picker = picker;

  picker->bar = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (picker->bar, "fm-picker-bar");
  gtk_widget_add_css_class (row, "fm-picker-row");
  if (request->mode == FM_PICK_SAVE)
    {
      picker->entry = fm_entry_new (request->name);
      gtk_accessible_update_property (GTK_ACCESSIBLE (picker->entry), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Name"), -1);
      g_signal_connect (picker->entry, "changed", G_CALLBACK (on_entry_changed), picker);
      g_signal_connect (picker->entry, "activate", G_CALLBACK (on_entry_activate), picker);
      gtk_box_append (GTK_BOX (picker->bar), picker->entry);
    }
  picker->count = fm_label (NULL, "fm-picker-count", 14, FALSE);
  gtk_widget_set_hexpand (picker->count, TRUE);
  gtk_widget_set_halign (picker->count, GTK_ALIGN_START);
  gtk_box_append (GTK_BOX (row), picker->count);
  picker->filter = gtk_button_new ();
  gtk_widget_add_css_class (picker->filter, "flat");
  gtk_widget_add_css_class (picker->filter, "fm-picker-filter");
  g_signal_connect (picker->filter, "clicked", G_CALLBACK (on_filter_clicked), picker);
  gtk_widget_set_hexpand (picker->filter, TRUE);
  gtk_widget_set_halign (picker->filter, GTK_ALIGN_START);
  gtk_widget_set_visible (picker->filter, request->filters->len > 0 && !folders_only (picker));
  show_filter_name (picker);
  gtk_box_append (GTK_BOX (row), picker->filter);
  g_signal_connect (cancel, "clicked", G_CALLBACK (on_cancel), picker);
  gtk_box_append (GTK_BOX (row), cancel);
  picker->accept = fm_text_button (accept_label (picker));
  g_signal_connect (picker->accept, "clicked", G_CALLBACK (on_accept), picker);
  gtk_box_append (GTK_BOX (row), picker->accept);
  gtk_box_append (GTK_BOX (picker->bar), row);
  gtk_box_insert_child_after (GTK_BOX (main), picker->bar, shell->bottom);

  gtk_window_set_title (GTK_WINDOW (shell->window), accept_label (picker));
  fm_list_set_accept (fm_browser_get_list (shell->browser), item_accepted, picker);
  picker->close_handler = g_signal_connect (shell->window, "close-request", G_CALLBACK (on_close_request), picker);

  /* where it starts: the folder the app asked for, else the home folder */
  start = g_file_new_for_path (request->folder && *request->folder ? request->folder : g_get_home_dir ());
  fm_shell_open_location (shell, start);
  fm_picker_update (picker);
  return picker;
}

void
fm_picker_free (FmPicker *picker)
{
  if (!picker)
    return;
  if (picker->close_handler && picker->shell->window)
    g_signal_handler_disconnect (picker->shell->window, picker->close_handler);
  /* the window is going: an answer still owed is "cancelled" */
  if (!picker->finished)
    {
      picker->finished = TRUE;
      picker->done (NULL, picker->request->filter, picker->data);
    }
  fm_pick_request_free (picker->request);
  g_free (picker);
}
