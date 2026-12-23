/* PdfLibrary: see pdf-library.h */
#include "pdf-library.h"

#include <glib/gi18n.h>
#include <spongy-gtk.h>

#define SCAN_DEPTH   3
#define SCAN_MAX     200
#define FOUND_SHOWN  50
#define TILE_WIDTH   150

typedef struct {
  char *path, *name, *folder;
  gint64 modified;
  goffset size;
} Found;

struct _PdfLibrary {
  GtkWidget parent;
  PdfShell *shell;
  GtkWidget *overlay, *scroller, *column, *content, *fab;
  VibeosTopBar *bar;
  GPtrArray *found;              /* of Found, newest first */
  gboolean scanned, scanning;
  GCancellable *scan_cancel;
  gulong layout_changed, settings_changed;
  gboolean wide;
};

G_DEFINE_FINAL_TYPE (PdfLibrary, pdf_library, GTK_TYPE_WIDGET)

static void
found_free (Found *f)
{
  g_free (f->path);
  g_free (f->name);
  g_free (f->folder);
  g_free (f);
}

/* ---- the documents on the phone, in a thread ------------------------------------------------------------------------- */

/* what the app opens (its desktop file's MimeType): PDFs (and compressed ones, and Illustrator's, which are PDFs),
 * XPS, books (EPUB, Kindle's MOBI, AZW and AZW3, FictionBook), Word, Excel and PowerPoint files (and their old
 * .doc and .xls), OpenDocument texts, spreadsheets and presentations, plain text and Markdown, comic book
 * archives and TIFF */
static const char *const document_types[] = {
  "application/pdf", "application/x-bzpdf", "application/x-gzpdf", "application/x-xzpdf", "application/x-ext-pdf",
  "application/illustrator", "application/oxps", "application/vnd.ms-xpsdocument", "application/epub+zip",
  "application/x-mobipocket-ebook", "application/x-mobi8-ebook", "application/vnd.amazon.mobi8-ebook",
  "application/x-fictionbook+xml", "application/x-fictionbook", "application/x-zip-compressed-fb2",
  "application/vnd.openxmlformats-officedocument.wordprocessingml.document",
  "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet",
  "application/vnd.openxmlformats-officedocument.presentationml.presentation",
  "application/vnd.oasis.opendocument.text", "application/vnd.oasis.opendocument.text-template",
  "application/vnd.oasis.opendocument.text-flat-xml", "application/vnd.oasis.opendocument.text-master",
  "application/vnd.oasis.opendocument.spreadsheet", "application/vnd.oasis.opendocument.spreadsheet-template",
  "application/vnd.oasis.opendocument.spreadsheet-flat-xml", "application/vnd.oasis.opendocument.presentation",
  "application/vnd.oasis.opendocument.presentation-template", "application/vnd.oasis.opendocument.presentation-flat-xml",
  "application/msword", "application/vnd.ms-word", "application/vnd.ms-excel",
  "text/plain", "text/markdown",
  "application/vnd.comicbook+zip", "application/vnd.comicbook-rar", "application/x-cbz", "application/x-cbr",
  "application/x-cb7", "application/x-cbt", "application/x-ext-cbz", "application/x-ext-cbr", "application/x-ext-cb7",
  "application/x-ext-cbt", "image/tiff", NULL,
};

/* a file the library lists among those on the phone, by its name: a PDF, a book, an office document, a comic book,
 * a text (a TIFF is more often a picture; a text file only by its name: a program's files are text too) */
static gboolean
is_document (const char *type, const char *name)
{
  static const char *const ends[] = { ".pdf", ".xps", ".oxps", ".epub", ".mobi", ".azw", ".azw3", ".prc", ".fb2",
                                      ".fbz", ".fb2.zip", ".docx", ".xlsx", ".pptx", ".odt", ".ods", ".odp", ".ott",
                                      ".ots", ".otp", ".fodt", ".fods", ".fodp", ".doc", ".xls", ".txt",
                                      ".cbz", ".cbr", ".cb7", ".cbt", NULL };
  g_autofree char *lower = g_ascii_strdown (name, -1);

  for (guint i = 0; ends[i]; i++)
    if (g_str_has_suffix (lower, ends[i]))
      return TRUE;
  for (guint i = 0; type && document_types[i]; i++)
    if (!g_str_equal (document_types[i], "image/tiff") && !g_str_has_prefix (document_types[i], "text/")
        && g_content_type_is_mime_type (type, document_types[i]))
      return TRUE;
  return FALSE;
}

static void
scan_dir (GFile *dir, int depth, GPtrArray *found, GCancellable *cancellable)
{
  g_autoptr (GFileEnumerator) e = NULL;

  if (depth > SCAN_DEPTH || found->len >= SCAN_MAX || g_cancellable_is_cancelled (cancellable))
    return;
  e = g_file_enumerate_children (dir,
                                 G_FILE_ATTRIBUTE_STANDARD_NAME "," G_FILE_ATTRIBUTE_STANDARD_DISPLAY_NAME ","
                                 G_FILE_ATTRIBUTE_STANDARD_TYPE "," G_FILE_ATTRIBUTE_STANDARD_IS_HIDDEN ","
                                 G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE "," G_FILE_ATTRIBUTE_STANDARD_SIZE ","
                                 G_FILE_ATTRIBUTE_TIME_MODIFIED,
                                 G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, cancellable, NULL);
  if (!e)
    return;
  for (;;)
    {
      GFileInfo *info = NULL;
      GFile *child = NULL;

      if (!g_file_enumerator_iterate (e, &info, &child, cancellable, NULL) || !info)
        break;
      if (g_file_info_get_is_hidden (info))
        continue;
      if (g_file_info_get_file_type (info) == G_FILE_TYPE_DIRECTORY)
        scan_dir (child, depth + 1, found, cancellable);
      else if (g_file_info_get_file_type (info) == G_FILE_TYPE_REGULAR)
        {
          const char *type = g_file_info_get_content_type (info);
          const char *name = g_file_info_get_name (info);
          Found *f;

          if (!is_document (type, name))
            continue;
          f = g_new0 (Found, 1);
          f->path = g_file_get_path (child);
          f->name = g_strdup (g_file_info_get_display_name (info));
          f->folder = g_file_get_basename (dir);
          f->size = g_file_info_get_size (info);
          f->modified = g_file_info_get_attribute_uint64 (info, G_FILE_ATTRIBUTE_TIME_MODIFIED);
          if (f->path)
            g_ptr_array_add (found, f);
          else
            found_free (f);
          if (found->len >= SCAN_MAX)
            break;
        }
    }
}

static int
by_newest (gconstpointer a, gconstpointer b)
{
  const Found *fa = *(Found *const *) a, *fb = *(Found *const *) b;

  return fa->modified < fb->modified ? 1 : fa->modified > fb->modified ? -1 : 0;
}

static void
scan_thread (GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  GPtrArray *found = g_ptr_array_new_with_free_func ((GDestroyNotify) found_free);
  const char *documents = g_get_user_special_dir (G_USER_DIRECTORY_DOCUMENTS);
  const char *download = g_get_user_special_dir (G_USER_DIRECTORY_DOWNLOAD);
  g_autofree char *docs_default = g_build_filename (g_get_home_dir (), "Documents", NULL);
  g_autofree char *down_default = g_build_filename (g_get_home_dir (), "Downloads", NULL);
  const char *dirs[] = { documents ? documents : docs_default, download ? download : down_default };

  for (guint i = 0; i < G_N_ELEMENTS (dirs); i++)
    {
      g_autoptr (GFile) dir = g_file_new_for_path (dirs[i]);

      /* the home folder itself is not searched through: Download set to it would be all of it */
      if (g_strcmp0 (dirs[i], g_get_home_dir ()) && (i == 0 || g_strcmp0 (dirs[0], dirs[i])))
        scan_dir (dir, 0, found, cancellable);
    }
  g_ptr_array_sort (found, by_newest);
  g_task_return_pointer (task, found, (GDestroyNotify) g_ptr_array_unref);
}

static void rebuild (PdfLibrary *self);

static void
on_scanned (GObject *source, GAsyncResult *result, gpointer data)
{
  GPtrArray *found = g_task_propagate_pointer (G_TASK (result), NULL);
  PdfLibrary *self;

  if (!found)
    return;
  self = PDF_LIBRARY (source);
  g_clear_pointer (&self->found, g_ptr_array_unref);
  self->found = found;
  self->scanned = TRUE;
  self->scanning = FALSE;
  rebuild (self);
}

static void
scan (PdfLibrary *self)
{
  g_autoptr (GTask) task = NULL;

  if (self->scanning)
    return;
  self->scanning = TRUE;
  g_clear_object (&self->scan_cancel);
  self->scan_cancel = g_cancellable_new ();
  task = g_task_new (self, self->scan_cancel, on_scanned, NULL);
  g_task_run_in_thread (task, scan_thread);
}

/* ---- the files ---------------------------------------------------------------------------------------------------- */

static char *
when (gint64 seconds)
{
  g_autoptr (GDateTime) then = g_date_time_new_from_unix_local (seconds);
  g_autoptr (GDateTime) now = g_date_time_new_now_local ();
  int days;

  if (!then || seconds <= 0)
    return NULL;
  days = g_date_time_get_day_of_year (now) - g_date_time_get_day_of_year (then)
         + 365 * (g_date_time_get_year (now) - g_date_time_get_year (then));
  if (days == 0)
    return g_strdup (_("Today"));
  if (days == 1)
    return g_strdup (_("Yesterday"));
  if (g_date_time_get_year (now) == g_date_time_get_year (then))
    /* Translators: a day this year, as GDateTime formats it: "17 Dec" */
    return g_date_time_format (then, _("%e %b"));
  /* Translators: a day in another year: "17 Dec 2025" */
  return g_date_time_format (then, _("%e %b %Y"));
}

static char *
item_summary (PdfRecentItem *item)
{
  g_autofree char *day = when (item->opened);
  g_autofree char *where = NULL;

  if (item->locked)
    where = g_strdup (_("Protected"));
  else if (item->n_pages > 0)
    /* Translators: where a recent file was left: "Page 4 of 12" */
    where = g_strdup_printf (_("Page %d of %d"), item->page + 1, item->n_pages);
  if (where && day)
    /* Translators: a recent file's place and day: "Page 4 of 12 · Today" */
    return g_strdup_printf (_("%s · %s"), where, day);
  return g_strdup (where ? where : day ? day : "");
}

/* the file's name: a document's own title is often none, or the program's ("Microsoft Word - report.docx"); a book's
 * title (one with a place as a position), which its file's name often is not (a Kindle book's "B0D1XYZ.azw3") */
static const char *
item_title (PdfRecentItem *item)
{
  if (item->position >= 0 && item->title && *item->title)
    return item->title;
  return item->name && *item->name ? item->name : item->title && *item->title ? item->title : item->uri;
}

/* a cover: the picture drawn into the size it was given, filling it (a GtkPicture asks for the picture's own size) */
#define PDF_TYPE_COVER (pdf_cover_get_type ())
G_DECLARE_FINAL_TYPE (PdfCover, pdf_cover, PDF, COVER, GtkWidget)

struct _PdfCover {
  GtkWidget parent;
  GdkTexture *texture;
};

G_DEFINE_FINAL_TYPE (PdfCover, pdf_cover, GTK_TYPE_WIDGET)

static void
pdf_cover_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  PdfCover *self = PDF_COVER (widget);
  double w = gtk_widget_get_width (widget), h = gtk_widget_get_height (widget), tw, th, k;

  if (!self->texture)
    return;
  tw = gdk_texture_get_width (self->texture);
  th = gdk_texture_get_height (self->texture);
  /* filling the box, its top kept: a page's top is what tells it */
  k = MAX (w / tw, h / th);
  gtk_snapshot_push_clip (snapshot, &GRAPHENE_RECT_INIT (0, 0, w, h));
  gtk_snapshot_append_scaled_texture (snapshot, self->texture, GSK_SCALING_FILTER_TRILINEAR,
                                      &GRAPHENE_RECT_INIT ((w - tw * k) / 2, 0, tw * k, th * k));
  gtk_snapshot_pop (snapshot);
}

static void
pdf_cover_dispose (GObject *object)
{
  g_clear_object (&PDF_COVER (object)->texture);
  G_OBJECT_CLASS (pdf_cover_parent_class)->dispose (object);
}

static void
pdf_cover_class_init (PdfCoverClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = pdf_cover_dispose;
  GTK_WIDGET_CLASS (klass)->snapshot = pdf_cover_snapshot;
}

static void
pdf_cover_init (PdfCover *self)
{
  gtk_widget_set_hexpand (GTK_WIDGET (self), TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (self), TRUE);
}

/* the first page, kept when the file was read, or a PDF's sign */
static GtkWidget *
cover_new (PdfLibrary *self, const char *uri, int width, int height)
{
  g_autofree char *path = uri ? pdf_shell_cover_path (self->shell, uri) : NULL;
  GtkWidget *frame = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  g_autoptr (GdkTexture) texture = path ? gdk_texture_new_from_filename (path, NULL) : NULL;

  gtk_widget_add_css_class (frame, "pdf-cover");
  gtk_widget_set_size_request (frame, width, height);
  gtk_widget_set_overflow (frame, GTK_OVERFLOW_HIDDEN);
  gtk_widget_set_halign (frame, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (frame, GTK_ALIGN_CENTER);
  if (texture)
    {
      PdfCover *cover = g_object_new (PDF_TYPE_COVER, NULL);

      cover->texture = g_steal_pointer (&texture);
      gtk_box_append (GTK_BOX (frame), GTK_WIDGET (cover));
    }
  else
    {
      GtkWidget *icon = gtk_image_new_from_icon_name ("pdf-document-symbolic");

      gtk_widget_add_css_class (frame, "pdf-cover-empty");
      gtk_image_set_pixel_size (GTK_IMAGE (icon), MIN (width, height) / 2);
      gtk_widget_set_vexpand (icon, TRUE);
      gtk_box_append (GTK_BOX (frame), icon);
    }
  gtk_accessible_update_state (GTK_ACCESSIBLE (frame), GTK_ACCESSIBLE_STATE_HIDDEN, TRUE, -1);
  return frame;
}

static void
open_uri (PdfLibrary *self, const char *uri)
{
  g_autoptr (GFile) file = g_file_new_for_uri (uri);

  pdf_shell_open (self->shell, file);
}

static void
on_open_item (GtkWidget *widget, PdfLibrary *self)
{
  open_uri (self, g_object_get_data (G_OBJECT (widget), "pdf-uri"));
}

typedef struct {
  PdfLibrary *library;
  PdfRecentItem *item;
  guint position;
} Removed;

static void
undo_remove (gpointer data)
{
  Removed *r = data;

  if (!r->item)
    return;
  pdf_recent_put_back (r->library->shell->recent, g_steal_pointer (&r->item), r->position);
  pdf_shell_save_recent (r->library->shell);
  rebuild (r->library);
}

static void
removed_free (gpointer data)
{
  Removed *r = data;

  pdf_recent_item_free (r->item);
  g_free (r);
}

static void
on_remove_item (GtkWidget *button, PdfLibrary *self)
{
  const char *uri = g_object_get_data (G_OBJECT (button), "pdf-uri");
  Removed *r = g_new0 (Removed, 1);
  g_autofree char *text = NULL;

  r->library = self;
  r->item = pdf_recent_take (self->shell->recent, uri, &r->position);
  if (!r->item)
    {
      g_free (r);
      return;
    }
  /* Translators: a file taken off the recent files: "“Report.pdf” removed from recent files" */
  text = g_strdup_printf (_("“%s” removed from recent files"), item_title (r->item));
  pdf_shell_save_recent (self->shell);
  rebuild (self);
  /* the snackbar keeps the item for Undo while it shows */
  g_object_set_data_full (G_OBJECT (self->shell->snackbar), "pdf-removed", r, removed_free);
  vibeos_snackbar_show (VIBEOS_SNACKBAR (self->shell->snackbar), text, _("Undo"), undo_remove, r, VIBEOS_SNACKBAR_LONG);
}

static GtkWidget *
remove_button (const char *uri, const char *title, PdfLibrary *self)
{
  GtkWidget *button = vibeos_icon_button_new ("pdf-close-symbolic");
  g_autofree char *label = g_strdup_printf (_("Remove “%s” from recent files"), title);

  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  g_object_set_data_full (G_OBJECT (button), "pdf-uri", g_strdup (uri), g_free);
  g_signal_connect (button, "clicked", G_CALLBACK (on_remove_item), self);
  gtk_widget_set_valign (button, GTK_ALIGN_CENTER);
  return button;
}

/* "Continue reading": the file read last, its cover large, how far through it is */
static GtkWidget *
continue_card (PdfLibrary *self, PdfRecentItem *item)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 16), *text = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  GtkWidget *card, *label, *bar;
  g_autofree char *summary = item_summary (item);
  g_autofree char *description = NULL;

  gtk_box_append (GTK_BOX (box), cover_new (self, item->locked ? NULL : item->uri, 72, 100));
  label = gtk_label_new (_("Continue reading"));
  gtk_widget_add_css_class (label, "pdf-continue-header");
  gtk_widget_add_css_class (label, "vibeos-label-large");
  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_box_append (GTK_BOX (text), label);
  label = gtk_label_new (item_title (item));
  gtk_widget_add_css_class (label, "pdf-continue-title");
  gtk_widget_add_css_class (label, "vibeos-title-medium");
  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_label_set_wrap (GTK_LABEL (label), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (label), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_lines (GTK_LABEL (label), 2);
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  gtk_box_append (GTK_BOX (text), label);
  label = gtk_label_new (summary);
  gtk_widget_add_css_class (label, "pdf-continue-summary");
  gtk_widget_add_css_class (label, "vibeos-body-medium");
  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_box_append (GTK_BOX (text), label);
  if (item->n_pages > 1 && !item->locked)
    {
      bar = gtk_progress_bar_new ();
      gtk_progress_bar_set_fraction (GTK_PROGRESS_BAR (bar), (item->page + 1.0) / item->n_pages);
      gtk_widget_add_css_class (bar, "pdf-continue-progress");
      gtk_box_append (GTK_BOX (text), bar);
    }
  gtk_widget_set_valign (text, GTK_ALIGN_CENTER);
  gtk_widget_set_hexpand (text, TRUE);
  gtk_box_append (GTK_BOX (box), text);
  card = vibeos_pressable_new (box);
  gtk_widget_add_css_class (card, "pdf-continue");
  g_object_set_data_full (G_OBJECT (card), "pdf-uri", g_strdup (item->uri), g_free);
  g_signal_connect (card, "clicked", G_CALLBACK (on_open_item), self);
  description = g_strdup_printf ("%s, %s", item_title (item), summary);
  gtk_accessible_update_property (GTK_ACCESSIBLE (card), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Continue reading"),
                                  GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, description, -1);
  return card;
}

static GtkWidget *
recent_row (PdfLibrary *self, PdfRecentItem *item)
{
  g_autofree char *summary = item_summary (item);
  GtkWidget *row = vibeos_list_row_new (item_title (item), summary);

  vibeos_list_row_set_start_widget (VIBEOS_LIST_ROW (row), cover_new (self, item->locked ? NULL : item->uri, 40, 52));
  vibeos_list_row_set_end_widget (VIBEOS_LIST_ROW (row), remove_button (item->uri, item_title (item), self));
  g_object_set_data_full (G_OBJECT (row), "pdf-uri", g_strdup (item->uri), g_free);
  g_signal_connect (row, "clicked", G_CALLBACK (on_open_item), self);
  return row;
}

/* a wide window: a cover, the title under it, its place; the ✕ over the cover's corner */
static GtkWidget *
recent_tile (PdfLibrary *self, PdfRecentItem *item)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6), *overlay = gtk_overlay_new ();
  GtkWidget *tile, *label, *remove;
  g_autofree char *summary = item_summary (item);

  gtk_overlay_set_child (GTK_OVERLAY (overlay), cover_new (self, item->locked ? NULL : item->uri, TILE_WIDTH - 16,
                                                           (TILE_WIDTH - 16) * 4 / 3));
  gtk_widget_set_halign (overlay, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (box), overlay);
  label = gtk_label_new (item_title (item));
  gtk_widget_add_css_class (label, "pdf-tile-title");
  gtk_label_set_wrap (GTK_LABEL (label), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (label), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_lines (GTK_LABEL (label), 2);
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  gtk_label_set_justify (GTK_LABEL (label), GTK_JUSTIFY_CENTER);
  gtk_label_set_max_width_chars (GTK_LABEL (label), 14);
  gtk_box_append (GTK_BOX (box), label);
  label = gtk_label_new (summary);
  gtk_widget_add_css_class (label, "pdf-tile-summary");
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars (GTK_LABEL (label), 14);
  gtk_box_append (GTK_BOX (box), label);
  tile = vibeos_pressable_new (box);
  gtk_widget_add_css_class (tile, "pdf-tile");
  gtk_widget_set_size_request (tile, TILE_WIDTH, -1);
  /* at the top of its row: a title on one line beside one on two keeps its cover in line with the others */
  gtk_widget_set_valign (tile, GTK_ALIGN_START);
  g_object_set_data_full (G_OBJECT (tile), "pdf-uri", g_strdup (item->uri), g_free);
  g_signal_connect (tile, "clicked", G_CALLBACK (on_open_item), self);
  gtk_accessible_update_property (GTK_ACCESSIBLE (tile), GTK_ACCESSIBLE_PROPERTY_LABEL, item_title (item),
                                  GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, summary, -1);
  remove = remove_button (item->uri, item_title (item), self);
  gtk_widget_add_css_class (remove, "pdf-tile-remove");
  gtk_widget_set_halign (remove, GTK_ALIGN_END);
  gtk_widget_set_valign (remove, GTK_ALIGN_START);
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), remove);
  return tile;
}

static GtkWidget *
found_row (PdfLibrary *self, Found *f)
{
  g_autofree char *size = g_format_size (f->size);
  g_autofree char *day = when (f->modified);
  g_autofree char *summary = g_strdup_printf ("%s · %s%s%s", f->folder ? f->folder : "", size, day ? " · " : "",
                                              day ? day : "");
  GtkWidget *row = vibeos_list_row_new (f->name, summary);
  g_autoptr (GFile) file = g_file_new_for_path (f->path);

  vibeos_list_row_set_icon (VIBEOS_LIST_ROW (row), "pdf-document-symbolic");
  g_object_set_data_full (G_OBJECT (row), "pdf-uri", g_file_get_uri (file), g_free);
  g_signal_connect (row, "clicked", G_CALLBACK (on_open_item), self);
  return row;
}

static GtkWidget *
header (const char *text)
{
  GtkWidget *label = gtk_label_new (text);

  gtk_widget_add_css_class (label, "pdf-section");
  gtk_widget_add_css_class (label, "vibeos-card-list-header");
  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_accessible_update_property (GTK_ACCESSIBLE (label), GTK_ACCESSIBLE_PROPERTY_LEVEL, 2, -1);
  return label;
}

static GtkWidget *
empty_state (void)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12), *icon, *label;

  gtk_widget_add_css_class (box, "pdf-empty");
  icon = gtk_image_new_from_icon_name ("pdf-document-symbolic");
  gtk_image_set_pixel_size (GTK_IMAGE (icon), 64);
  gtk_box_append (GTK_BOX (box), icon);
  label = gtk_label_new (_("No documents yet"));
  gtk_widget_add_css_class (label, "pdf-empty-title");
  gtk_widget_add_css_class (label, "vibeos-title-large");
  gtk_box_append (GTK_BOX (box), label);
  label = gtk_label_new (_("Open one in Files, or with Open below. The ones you read come here."));
  gtk_label_set_wrap (GTK_LABEL (label), TRUE);
  gtk_label_set_justify (GTK_LABEL (label), GTK_JUSTIFY_CENTER);
  gtk_widget_add_css_class (label, "pdf-empty-text");
  gtk_widget_add_css_class (label, "vibeos-body-medium");
  gtk_box_append (GTK_BOX (box), label);
  return box;
}

static gboolean
in_recent (PdfLibrary *self, const char *path)
{
  g_autoptr (GFile) file = g_file_new_for_path (path);
  g_autofree char *uri = g_file_get_uri (file);

  return pdf_shell_remembers (self->shell) && pdf_recent_find (self->shell->recent, uri);
}

static void
rebuild (PdfLibrary *self)
{
  GPtrArray *items = pdf_recent_items (self->shell->recent);
  gboolean remember = pdf_shell_remembers (self->shell);
  gboolean phone = pdf_shell_get_boolean (self->shell, "show-phone-pdfs", TRUE);
  GtkWidget *content = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  guint shown = 0;

  self->wide = vibeos_layout_get_width_class (self->shell->layout) != VIBEOS_WIDTH_COMPACT;
  if (remember && items->len > 0)
    {
      gtk_box_append (GTK_BOX (content), continue_card (self, items->pdata[0]));
      if (items->len > 1)
        {
          gtk_box_append (GTK_BOX (content), header (_("Recent")));
          if (self->wide)
            {
              GtkWidget *grid = gtk_flow_box_new ();

              gtk_flow_box_set_selection_mode (GTK_FLOW_BOX (grid), GTK_SELECTION_NONE);
              gtk_flow_box_set_homogeneous (GTK_FLOW_BOX (grid), TRUE);
              gtk_flow_box_set_min_children_per_line (GTK_FLOW_BOX (grid), 2);
              gtk_flow_box_set_max_children_per_line (GTK_FLOW_BOX (grid), 12);
              gtk_flow_box_set_column_spacing (GTK_FLOW_BOX (grid), 8);
              gtk_flow_box_set_row_spacing (GTK_FLOW_BOX (grid), 16);
              gtk_widget_add_css_class (grid, "pdf-grid");
              /* as many across as fit, from the start, each tile its own width */
              gtk_widget_set_halign (grid, GTK_ALIGN_START);
              for (guint i = 1; i < items->len; i++)
                {
                  GtkWidget *tile = recent_tile (self, items->pdata[i]);

                  gtk_flow_box_append (GTK_FLOW_BOX (grid), tile);
                  /* the flow box's own child takes no focus: the tile in it does */
                  gtk_widget_set_focusable (gtk_widget_get_parent (tile), FALSE);
                }
              gtk_box_append (GTK_BOX (content), grid);
            }
          else
            {
              GtkWidget *list = vibeos_card_list_new ();

              for (guint i = 1; i < items->len; i++)
                vibeos_card_list_append (VIBEOS_CARD_LIST (list), recent_row (self, items->pdata[i]));
              gtk_box_append (GTK_BOX (content), list);
            }
        }
    }
  if (phone && self->found)
    {
      GtkWidget *list = vibeos_card_list_new ();

      for (guint i = 0; i < self->found->len && shown < FOUND_SHOWN; i++)
        {
          Found *f = self->found->pdata[i];

          if (in_recent (self, f->path))
            continue;
          if (shown++ == 0)
            gtk_box_append (GTK_BOX (content), header (_("On this phone")));
          vibeos_card_list_append (VIBEOS_CARD_LIST (list), found_row (self, f));
        }
      if (shown > 0)
        gtk_box_append (GTK_BOX (content), list);
    }
  if ((!remember || items->len == 0) && shown == 0 && (self->scanned || !phone))
    gtk_box_append (GTK_BOX (content), empty_state ());
  gtk_widget_add_css_class (content, "pdf-library-content");
  vibeos_clamp_set_maximum (VIBEOS_CLAMP (self->column), self->wide ? 1080 : -1);
  gtk_box_remove (GTK_BOX (gtk_widget_get_parent (self->content)), self->content);
  self->content = content;
  gtk_box_append (GTK_BOX (vibeos_clamp_get_child (VIBEOS_CLAMP (self->column))), content);
}

void
pdf_library_refresh (PdfLibrary *self)
{
  rebuild (self);
}

guint
pdf_library_count_found (PdfLibrary *self, gboolean *done)
{
  if (done)
    *done = self->scanned;
  return self->found ? self->found->len : 0;
}

/* ---- Open, the menu --------------------------------------------------------------------------------------------- */

static void
on_chosen (GObject *source, GAsyncResult *result, gpointer data)
{
  PdfShell *shell = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GFile) file = gtk_file_dialog_open_finish (GTK_FILE_DIALOG (source), result, &error);

  if (file)
    pdf_shell_open (shell, file);
}

void
pdf_library_choose (PdfLibrary *self)
{
  g_autoptr (GtkFileDialog) dialog = gtk_file_dialog_new ();
  g_autoptr (GtkFileFilter) filter = gtk_file_filter_new ();
  g_autoptr (GListStore) filters = g_list_store_new (GTK_TYPE_FILE_FILTER);

  /* Translators: the file chooser's filter: the kinds of file the app opens */
  gtk_file_filter_set_name (filter, _("Documents, books and comic books"));
  for (guint i = 0; document_types[i]; i++)
    gtk_file_filter_add_mime_type (filter, document_types[i]);
  g_list_store_append (filters, filter);
  gtk_file_dialog_set_filters (dialog, G_LIST_MODEL (filters));
  gtk_file_dialog_set_default_filter (dialog, filter);
  gtk_file_dialog_set_title (dialog, _("Open a document"));
  gtk_file_dialog_open (dialog, self->shell->window, NULL, on_chosen, self->shell);
}

static void
on_open (GtkWidget *fab, PdfLibrary *self)
{
  pdf_library_choose (self);
}

static void
on_clear_answer (VibeosDialog *dialog, int response, PdfLibrary *self)
{
  if (response != VIBEOS_RESPONSE_OK)
    return;
  pdf_recent_clear (self->shell->recent);
  pdf_shell_save_recent (self->shell);
  rebuild (self);
}

static void
menu_clear (gpointer data)
{
  PdfLibrary *self = data;
  VibeosDialog *dialog = vibeos_dialog_new (_("Clear recent files?"));

  vibeos_dialog_set_message (dialog, _("The list is emptied, with where you were in each file and its bookmarks. "
                                       "The files themselves stay where they are."));
  vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (dialog, _("Clear"), VIBEOS_RESPONSE_OK);
  g_signal_connect (dialog, "response", G_CALLBACK (on_clear_answer), self);
  vibeos_dialog_present (dialog, GTK_WIDGET (self));
}

static void
menu_settings (gpointer data)
{
  PdfLibrary *self = data;

  pdf_shell_open_settings (self->shell);
}

static void
on_more (GtkWidget *button, PdfLibrary *self)
{
  VibeosMenu *menu = vibeos_menu_new ();

  vibeos_menu_append (menu, _("Open a document"), (VibeosMenuAction) pdf_library_choose, self);
  if (pdf_recent_items (self->shell->recent)->len > 0)
    vibeos_menu_append (menu, _("Clear recent files"), menu_clear, self);
  if (self->shell->settings)
    vibeos_menu_append (menu, _("Settings"), menu_settings, self);
  vibeos_menu_append_about (menu, &pdf_about);
  vibeos_menu_present (menu, button);
}

static void
on_layout_changed (VibeosLayout *layout, PdfLibrary *self)
{
  gboolean wide = vibeos_layout_get_width_class (layout) != VIBEOS_WIDTH_COMPACT;

  if (wide != self->wide)
    rebuild (self);
}

static void
on_settings (GSettings *settings, const char *key, PdfLibrary *self)
{
  if (g_str_equal (key, "show-phone-pdfs") || g_str_equal (key, "remember-recent"))
    {
      if (g_str_equal (key, "show-phone-pdfs") && !self->scanned)
        scan (self);
      rebuild (self);
    }
}

static void
pdf_library_map (GtkWidget *widget)
{
  PdfLibrary *self = PDF_LIBRARY (widget);

  GTK_WIDGET_CLASS (pdf_library_parent_class)->map (widget);
  /* back from a document: its place and cover are new; and a file may have come since */
  rebuild (self);
  if (self->scanned && pdf_shell_get_boolean (self->shell, "show-phone-pdfs", TRUE))
    {
      self->scanned = FALSE;
      scan (self);
    }
}

static void
pdf_library_dispose (GObject *object)
{
  PdfLibrary *self = PDF_LIBRARY (object);

  if (self->scan_cancel)
    g_cancellable_cancel (self->scan_cancel);
  g_clear_object (&self->scan_cancel);
  if (self->shell)
    {
      g_clear_signal_handler (&self->layout_changed, self->shell->layout);
      if (self->shell->settings)
        g_clear_signal_handler (&self->settings_changed, self->shell->settings);
    }
  g_clear_pointer (&self->overlay, gtk_widget_unparent);
  g_clear_pointer (&self->found, g_ptr_array_unref);
  G_OBJECT_CLASS (pdf_library_parent_class)->dispose (object);
}

static void
pdf_library_class_init (PdfLibraryClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = pdf_library_dispose;
  widget_class->map = pdf_library_map;
  gtk_widget_class_set_layout_manager_type (widget_class, GTK_TYPE_BIN_LAYOUT);
  gtk_widget_class_set_css_name (widget_class, "pdf-library");
}

static void
pdf_library_init (PdfLibrary *self)
{
}

GtkWidget *
pdf_library_new (PdfShell *shell)
{
  PdfLibrary *self = g_object_new (PDF_TYPE_LIBRARY, NULL);
  GtkWidget *page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *more, *inner;

  self->shell = shell;
  self->overlay = gtk_overlay_new ();
  gtk_widget_set_parent (self->overlay, GTK_WIDGET (self));
  gtk_overlay_set_child (GTK_OVERLAY (self->overlay), page);

  self->bar = VIBEOS_TOP_BAR (vibeos_top_bar_new (_("Documents")));
  more = vibeos_top_bar_add_action (self->bar, "vibeos-more-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (more), GTK_ACCESSIBLE_PROPERTY_LABEL, _("More options"), -1);
  g_signal_connect (more, "clicked", G_CALLBACK (on_more), self);
  gtk_box_append (GTK_BOX (page), GTK_WIDGET (self->bar));

  inner = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  self->content = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_append (GTK_BOX (inner), self->content);
  self->column = vibeos_clamp_new (inner, -1);
  self->scroller = spongy_scroll_view_new ();
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (self->scroller), self->column);
  gtk_widget_set_vexpand (self->scroller, TRUE);
  gtk_box_append (GTK_BOX (page), self->scroller);

  self->fab = vibeos_extended_fab_new ("pdf-folder-symbolic", _("Open"));
  gtk_widget_add_css_class (self->fab, "pdf-fab");
  gtk_widget_set_halign (self->fab, GTK_ALIGN_END);
  gtk_widget_set_valign (self->fab, GTK_ALIGN_END);
  g_signal_connect (self->fab, "clicked", G_CALLBACK (on_open), self);
  gtk_overlay_add_overlay (GTK_OVERLAY (self->overlay), self->fab);

  self->layout_changed = g_signal_connect (shell->layout, "changed", G_CALLBACK (on_layout_changed), self);
  if (shell->settings)
    self->settings_changed = g_signal_connect (shell->settings, "changed", G_CALLBACK (on_settings), self);
  if (pdf_shell_get_boolean (shell, "show-phone-pdfs", TRUE))
    scan (self);
  rebuild (self);
  return GTK_WIDGET (self);
}
