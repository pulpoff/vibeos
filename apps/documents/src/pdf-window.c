/* The window: the library at the root of its pages, a document opened over it (asked for its password first if it
 * has one), the recent files kept, the covers made. */
#include "pdf-window.h"

#include <glib/gi18n.h>
#include <math.h>
#include <string.h>

#include "pdf-library.h"
#include "pdf-reader.h"
#include "pdf-settings.h"
#include "pdf-style.h"
#include "pdf-textsheet.h"

#define SAVE_MS      500
#define COVER_WIDTH  240

typedef struct {
  PdfShell pub;
  guint save_timeout;
} Shell;

static const VibeosAboutSection legal[] = {
  { N_("MuPDF"), N_("Documents and books are read and drawn by <a href=\"https://mupdf.com/\">MuPDF</a>, "
                    "© Artifex Software, under the GNU Affero General Public License version 3 or later.") },
  { N_("Text files"), N_("The encoding of a text file is found by "
                         "<a href=\"https://www.freedesktop.org/wiki/Software/uchardet/\">uchardet</a>, under the "
                         "Mozilla Public License 1.1.") },
  { N_("Comic books and TIFF"), N_("Comic book archives are read by <a href=\"https://libarchive.org/\">libarchive</a>, "
                                   "under the BSD 2-Clause License, and TIFF files by "
                                   "<a href=\"https://libtiff.gitlab.io/libtiff/\">LibTIFF</a>, under its own "
                                   "permissive licence.") },
  { NULL }
};

const VibeosAboutInfo pdf_about = {
  .name = N_("Documents"),
  .icon_name = "vibeos.Documents",
  .legal = legal,
};

/* ---- the shell -------------------------------------------------------------------------------------------------- */

gboolean
pdf_shell_get_boolean (PdfShell *shell, const char *key, gboolean fallback)
{
  return shell->settings ? g_settings_get_boolean (shell->settings, key) : fallback;
}

char *
pdf_shell_get_string (PdfShell *shell, const char *key, const char *fallback)
{
  return shell->settings ? g_settings_get_string (shell->settings, key) : g_strdup (fallback);
}

gboolean
pdf_shell_remembers (PdfShell *shell)
{
  return pdf_shell_get_boolean (shell, "remember-recent", TRUE);
}

static gboolean
on_save_timeout (gpointer data)
{
  Shell *s = data;
  g_autoptr (GError) error = NULL;

  s->save_timeout = 0;
  if (!pdf_recent_save (s->pub.recent, &error))
    g_warning ("pdf: the recent files were not saved: %s", error->message);
  return G_SOURCE_REMOVE;
}

void
pdf_shell_save_recent (PdfShell *shell)
{
  Shell *s = (Shell *) shell;

  if (!s->save_timeout)
    s->save_timeout = g_timeout_add (SAVE_MS, on_save_timeout, s);
}

void
pdf_shell_snackbar (PdfShell *shell, const char *text)
{
  vibeos_snackbar_show (VIBEOS_SNACKBAR (shell->snackbar), text, NULL, NULL, NULL, VIBEOS_SNACKBAR_LONG);
}

static char *
cover_file (PdfShell *shell, const char *uri)
{
  g_autofree char *hash = g_compute_checksum_for_string (G_CHECKSUM_SHA256, uri, -1);
  g_autofree char *name = g_strconcat (hash, ".png", NULL);

  return g_build_filename (shell->cover_dir, name, NULL);
}

char *
pdf_shell_cover_path (PdfShell *shell, const char *uri)
{
  char *path = cover_file (shell, uri);

  if (g_file_test (path, G_FILE_TEST_IS_REGULAR))
    return path;
  g_free (path);
  return NULL;
}

void
pdf_shell_open_settings (PdfShell *shell)
{
  pdf_settings_open (shell);
}

/* ---- opening a file --------------------------------------------------------------------------------------------- */

typedef struct {
  PdfShell *shell;
  PdfDoc *doc;
  char *uri, *name, *password;
  gboolean asked;                /* a password was asked for already: the one given was not right */
} Opening;

static void
opening_free (Opening *o)
{
  g_clear_object (&o->doc);
  g_free (o->uri);
  g_free (o->name);
  if (o->password)
    {
      memset (o->password, 0, strlen (o->password));
      g_free (o->password);
    }
  g_free (o);
}

static void
on_cover (GdkTexture *texture, gpointer data)
{
  char *path = data;

  if (texture)
    {
      g_autofree char *dir = g_path_get_dirname (path);

      if (g_mkdir_with_parents (dir, 0700) == 0)
        gdk_texture_save_to_png (texture, path);
    }
  g_free (path);
}

/* the book's own cover, or its first page, small, kept as the file's cover in the library (never one of a protected
 * file) */
static void
make_cover (PdfShell *shell, PdfDoc *doc, const char *uri)
{
  g_autofree char *path = cover_file (shell, uri);

  if (pdf_doc_is_locked (doc) || !pdf_shell_remembers (shell) || g_file_test (path, G_FILE_TEST_EXISTS))
    return;
  pdf_doc_cover (doc, COVER_WIDTH, on_cover, g_steal_pointer (&path));
}

static void load (Opening *o);

static void
on_password (VibeosDialog *dialog, int response, Opening *o)
{
  GtkWidget *entry = g_object_get_data (G_OBJECT (dialog), "pdf-entry");

  if (response != VIBEOS_RESPONSE_OK)
    {
      opening_free (o);
      return;
    }
  g_free (o->password);
  o->password = g_strdup (gtk_editable_get_text (GTK_EDITABLE (entry)));
  gtk_editable_set_text (GTK_EDITABLE (entry), "");
  o->asked = TRUE;
  load (o);
}

static void
on_password_activate (GtkWidget *entry, VibeosDialog *dialog)
{
  vibeos_dialog_respond (dialog, VIBEOS_RESPONSE_OK);
}

static void
ask_password (Opening *o)
{
  VibeosDialog *dialog = vibeos_dialog_new (_("Password needed"));
  GtkWidget *entry = gtk_password_entry_new ();
  g_autofree char *message = NULL;

  if (o->asked)
    message = g_strdup (_("That password is not the right one. Try again."));
  else
    /* Translators: a protected file opened: "“Report.pdf” is protected. Its password opens it." */
    message = g_strdup_printf (_("“%s” is protected. Its password opens it."), o->name);
  vibeos_dialog_set_message (dialog, message);
  gtk_password_entry_set_show_peek_icon (GTK_PASSWORD_ENTRY (entry), TRUE);
  gtk_accessible_update_property (GTK_ACCESSIBLE (entry), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Password"), -1);
  gtk_widget_add_css_class (entry, "vibeos-entry");
  gtk_widget_add_css_class (entry, "pdf-dialog-entry");
  g_signal_connect (entry, "activate", G_CALLBACK (on_password_activate), dialog);
  vibeos_dialog_set_content (dialog, entry);
  vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (dialog, _("Open"), VIBEOS_RESPONSE_OK);
  g_object_set_data (G_OBJECT (dialog), "pdf-entry", entry);
  g_signal_connect (dialog, "response", G_CALLBACK (on_password), o);
  vibeos_dialog_present (dialog, GTK_WIDGET (o->shell->window));
}

typedef struct {
  PdfShell *shell;
  char *uri;
} Forget;

static void
on_cannot_open (VibeosDialog *dialog, int response, gpointer data)
{
  Forget *f = data;

  if (response == VIBEOS_RESPONSE_OK)
    {
      PdfRecentItem *item = pdf_recent_take (f->shell->recent, f->uri, NULL);

      pdf_recent_item_free (item);
      pdf_shell_save_recent (f->shell);
      pdf_library_refresh (PDF_LIBRARY (f->shell->library));
    }
  g_free (f->uri);
  g_free (f);
}

static void
cannot_open (Opening *o, PdfEngineStatus status)
{
  g_autofree char *title = g_strdup_printf (_("“%s” cannot be opened"), o->name);
  VibeosDialog *dialog = vibeos_dialog_new (title);
  gboolean listed = pdf_recent_find (o->shell->recent, o->uri) != NULL;
  Forget *f = g_new0 (Forget, 1);

  switch (status)
    {
    case PDF_ENGINE_NOT_FOUND:
      vibeos_dialog_set_message (dialog, _("It is no longer there, or it cannot be read."));
      break;
    case PDF_ENGINE_UNSUPPORTED:
      vibeos_dialog_set_message (dialog, _("It is protected in a way this app does not know."));
      break;
    default:
      vibeos_dialog_set_message (dialog, _("It is not a kind of document this app reads, or it is damaged."));
      break;
    }
  f->shell = o->shell;
  f->uri = g_strdup (o->uri);
  if (listed)
    {
      vibeos_dialog_add_button (dialog, _("Remove from recent files"), VIBEOS_RESPONSE_OK);
      vibeos_dialog_add_button (dialog, _("Close"), VIBEOS_RESPONSE_CANCEL);
    }
  else
    vibeos_dialog_add_button (dialog, _("Close"), VIBEOS_RESPONSE_CANCEL);
  g_signal_connect (dialog, "response", G_CALLBACK (on_cannot_open), f);
  vibeos_dialog_present (dialog, GTK_WIDGET (o->shell->window));
}

static void
show_reader (Opening *o)
{
  PdfShell *shell = o->shell;
  PdfRecentItem *item = NULL;
  PdfPlace place = { 0, -1, 0.5 }, *at = NULL;
  GtkWidget *reader;

  if (pdf_shell_remembers (shell))
    {
      item = pdf_recent_touch (shell->recent, o->uri, o->name, g_get_real_time () / G_USEC_PER_SEC);
      pdf_recent_set_info (shell->recent, o->uri, pdf_doc_get_metadata (o->doc, PDF_META_TITLE),
                           pdf_doc_get_n_pages (o->doc), pdf_doc_is_locked (o->doc));
      /* back where it was left (a page and the place on it; a book's position, its pages are others now); a
       * first time, at the start */
      if (pdf_doc_is_reflowable (o->doc) && item->position > 0)
        {
          pdf_doc_find_position (o->doc, item->position, &place.page, &place.y);
          at = &place;
        }
      else if (item->opened && (item->page > 0 || item->offset > 0))
        {
          place.page = MIN (item->page, pdf_doc_get_n_pages (o->doc) - 1);
          place.y = item->offset;
          at = &place;
        }
      pdf_shell_save_recent (shell);
      make_cover (shell, o->doc, o->uri);
    }
  reader = pdf_reader_new (shell, o->doc, o->uri, o->name, at);
  vibeos_page_stack_pop_to_root (shell->pages);
  vibeos_page_stack_push (shell->pages, reader);
  gtk_widget_grab_focus (GTK_WIDGET (pdf_reader_get_view (PDF_READER (reader))));
}

static void
on_loaded (PdfDoc *doc, PdfEngineStatus status, gpointer data)
{
  Opening *o = data;

  switch (status)
    {
    case PDF_ENGINE_OK:
      show_reader (o);
      opening_free (o);
      break;
    case PDF_ENGINE_PASSWORD:
      ask_password (o);
      break;
    default:
      cannot_open (o, status);
      opening_free (o);
      break;
    }
}

/* a book is laid out as it loads to the page the reader will have: the window's, under the bar, with the text the
 * settings say */
static void
set_reflow (Opening *o)
{
  PdfShell *shell = o->shell;
  VibeosLayout *layout = shell->layout;
  PdfTextStyle style;
  g_autofree char *font = NULL, *css = NULL;
  PdfReflow reflow = { 0 };
  int width = gtk_widget_get_width (GTK_WIDGET (shell->window)), height = gtk_widget_get_height (GTK_WIDGET (shell->window));
  gboolean spreads = pdf_shell_get_boolean (shell, "spreads", TRUE)
                     && vibeos_layout_get_width_class (layout) == VIBEOS_WIDTH_EXPANDED
                     && vibeos_layout_is_landscape (layout);

  if (width <= 0 || height <= 0)
    return;
  pdf_text_style_read (shell, &style, &font);
  css = pdf_style_css (&style);
  pdf_style_page (width, height, VIBEOS_TOP_BAR_HEIGHT, 0, spreads, &reflow.width, &reflow.height);
  reflow.em = style.size;
  reflow.css = css;
  pdf_doc_set_reflow (o->doc, &reflow);
}

static void
load (Opening *o)
{
  g_autoptr (GFile) file = g_file_new_for_uri (o->uri);
  g_autofree char *path = g_file_get_path (file);

  set_reflow (o);
  pdf_doc_load (o->doc, path, o->password, on_loaded, o);
}

void
pdf_shell_open (PdfShell *shell, GFile *file)
{
  g_autofree char *path = g_file_get_path (file);
  GtkWidget *top = vibeos_page_stack_get_top (shell->pages);
  g_autoptr (GFileInfo) info = NULL;
  Opening *o;

  if (!path)
    {
      /* Files gives local paths (its remote folders through FUSE); anything else is not opened */
      pdf_shell_snackbar (shell, _("Only files on this phone can be opened"));
      return;
    }
  o = g_new0 (Opening, 1);
  o->shell = shell;
  o->uri = g_file_get_uri (file);
  /* opened already: shown as it is */
  if (PDF_IS_READER (top) && !g_strcmp0 (pdf_reader_get_uri (PDF_READER (top)), o->uri))
    {
      opening_free (o);
      return;
    }
  info = g_file_query_info (file, G_FILE_ATTRIBUTE_STANDARD_DISPLAY_NAME, G_FILE_QUERY_INFO_NONE, NULL, NULL);
  o->name = info ? g_strdup (g_file_info_get_display_name (info)) : g_file_get_basename (file);
  o->doc = pdf_doc_new ();
  load (o);
}

/* ---- the window ----------------------------------------------------------------------------------------------- */

static void
shell_free (gpointer data)
{
  Shell *s = data;
  PdfShell *shell = &s->pub;

  if (s->save_timeout)
    {
      g_clear_handle_id (&s->save_timeout, g_source_remove);
      pdf_recent_save (shell->recent, NULL);
    }
  pdf_recent_free (shell->recent);
  g_clear_object (&shell->settings);
  g_clear_object (&shell->layout);
  g_free (shell->cover_dir);
  g_free (s);
}

static gboolean
on_close_request (GtkWindow *window, PdfShell *shell)
{
  GtkWidget *top = vibeos_page_stack_get_top (shell->pages);
  Shell *s = (Shell *) shell;

  if (PDF_IS_READER (top))
    pdf_reader_keep_place (PDF_READER (top));
  if (s->save_timeout)
    {
      g_clear_handle_id (&s->save_timeout, g_source_remove);
      pdf_recent_save (shell->recent, NULL);
    }
  return FALSE;
}

/* Escape, the Back key, Alt+Left: a page over the library closes (a document's reader closes its search and full
 * screen first, itself) */
static gboolean
on_back_key (GtkWidget *widget, GVariant *args, gpointer data)
{
  PdfShell *shell = data;
  GtkWidget *top = vibeos_page_stack_get_top (shell->pages);

  if (PDF_IS_READER (top))
    return pdf_reader_back (PDF_READER (top));
  return vibeos_page_stack_get_depth (shell->pages) > 1 && vibeos_page_stack_pop (shell->pages);
}

static void
on_top_changed (VibeosPageStack *pages, PdfShell *shell)
{
  GtkWidget *top = vibeos_page_stack_get_top (pages);

  /* out of a document: never left in full screen */
  if (!PDF_IS_READER (top) && gtk_window_is_fullscreen (shell->window))
    gtk_window_unfullscreen (shell->window);
}

static GSettings *
settings_new (void)
{
  GSettingsSchemaSource *source = g_settings_schema_source_get_default ();
  g_autoptr (GSettingsSchema) schema = source ? g_settings_schema_source_lookup (source, "vibeos.Documents", TRUE) : NULL;

  return schema ? g_settings_new ("vibeos.Documents") : NULL;
}

PdfShell *
pdf_window_new (GtkApplication *app)
{
  Shell *s = g_new0 (Shell, 1);
  PdfShell *shell = &s->pub;
  GtkWidget *window = vibeos_window_new (app);
  GtkEventController *keys = gtk_shortcut_controller_new ();
  g_autofree char *state = g_build_filename (g_get_user_state_dir (), "vibeos", "documents", "recent.json", NULL);
  GtkOverlay *overlay;

  shell->window = GTK_WINDOW (window);
  shell->app = app;
  shell->settings = settings_new ();
  shell->recent = pdf_recent_new (state);
  shell->cover_dir = g_build_filename (g_get_user_cache_dir (), "vibeos", "documents", "covers", NULL);
  g_object_set_data_full (G_OBJECT (window), "pdf-shell", s, shell_free);
  gtk_window_set_title (shell->window, _("Documents"));
  gtk_widget_add_css_class (window, "pdf-window");
  shell->layout = g_object_ref (vibeos_layout_get_for_window (shell->window));

  shell->pages = VIBEOS_PAGE_STACK (vibeos_page_stack_new ());
  g_signal_connect (shell->pages, "top-changed", G_CALLBACK (on_top_changed), shell);
  shell->library = pdf_library_new (shell);
  vibeos_page_stack_set_root (shell->pages, shell->library);
  vibeos_window_set_content (shell->window, GTK_WIDGET (shell->pages));
  overlay = vibeos_window_get_overlay (window);
  shell->snackbar = vibeos_snackbar_new ();
  gtk_overlay_add_overlay (overlay, shell->snackbar);

  gtk_event_controller_set_propagation_phase (keys, GTK_PHASE_BUBBLE);
  gtk_shortcut_controller_add_shortcut (GTK_SHORTCUT_CONTROLLER (keys),
    gtk_shortcut_new (gtk_alternative_trigger_new (gtk_keyval_trigger_new (GDK_KEY_Escape, 0),
                        gtk_alternative_trigger_new (gtk_keyval_trigger_new (GDK_KEY_Back, 0),
                                                     gtk_keyval_trigger_new (GDK_KEY_Left, GDK_ALT_MASK))),
                      gtk_callback_action_new (on_back_key, shell, NULL)));
  gtk_widget_add_controller (window, keys);
  g_signal_connect (window, "close-request", G_CALLBACK (on_close_request), shell);
  return shell;
}

PdfShell *
pdf_window_get_shell (GtkWindow *window)
{
  return g_object_get_data (G_OBJECT (window), "pdf-shell");
}
