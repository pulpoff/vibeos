/* PdfReader: see pdf-reader.h */
#include "pdf-reader.h"

#include <glib/gi18n.h>
#include <spongy-gtk.h>
#include <string.h>

#include "pdf-style.h"
#include "pdf-text.h"
#include "pdf-textsheet.h"

#define BAR_HEIGHT     VIBEOS_TOP_BAR_HEIGHT
#define PANE_WIDTH     340
#define SEARCH_MS      300
#define PILL_MS        1500
#define SAVE_MS        800
#define FILTER_FROM    20        /* contents this long have a filter over them */
#define NOTICE_MS      6000      /* the full screen notice, as long as Vibe's */

struct _PdfReader {
  GtkWidget parent;
  PdfShell *shell;
  PdfDoc *doc;
  char *uri, *name;

  GtkWidget *overlay, *row, *pane, *area;
  PdfView *view;
  GtkWidget *bars, *bar_stack;
  VibeosTopBar *bar;
  GtkWidget *contents_button, *bookmark_button;
  GtkWidget *search_entry, *search_count, *search_spinner, *search_up, *search_down;
  GtkWidget *pill, *chip, *probe;
  GtkWidget *sheet;
  gboolean immersive, pane_open, searching;
  gboolean noticed;              /* the full screen notice was shown for this document */
  gboolean has_link_from;
  PdfPlace link_from;

  GCancellable *search_cancel;
  char *query;
  GPtrArray *results;            /* per page: its hits (GPtrArray), NULL until searched */
  int searched, total, hit_page, hit_index;
  gboolean jumped;               /* the search went to its first hit */

  guint search_timeout, save_timeout, pill_timeout;
  guint notice_timeout;          /* while the full screen notice shows */
  guint inhibit;
  gulong layout_changed, theme_changed, settings_changed;
};

/* a book: its pages are laid out to the reader's, and its places and bookmarks kept as positions (pdf-doc.h) */
static gboolean
is_book (PdfReader *self)
{
  return pdf_doc_is_reflowable (self->doc);
}

G_DEFINE_FINAL_TYPE (PdfReader, pdf_reader, GTK_TYPE_WIDGET)

static void update_colors (PdfReader *self);

/* ---- the place, the page ---------------------------------------------------------------------------------------- */

void
pdf_reader_keep_place (PdfReader *self)
{
  PdfPlace place;

  if (!self->view || !pdf_shell_remembers (self->shell) || !pdf_recent_find (self->shell->recent, self->uri))
    return;
  pdf_view_get_place (self->view, &place);
  /* the share of the page over the window's top, not the gap above it */
  pdf_recent_set_place (self->shell->recent, self->uri, place.page, MAX (place.y, 0));
  if (is_book (self))
    {
      pdf_recent_set_position (self->shell->recent, self->uri, pdf_doc_position (self->doc, place.page,
                                                                                  MAX (place.y, 0)));
      /* the number of pages the place's page is of: those of this layout */
      pdf_recent_set_info (self->shell->recent, self->uri, pdf_doc_get_metadata (self->doc, PDF_META_TITLE),
                           pdf_doc_get_n_pages (self->doc), pdf_doc_is_locked (self->doc));
    }
  pdf_shell_save_recent (self->shell);
}

static gboolean
on_save_timeout (gpointer data)
{
  PdfReader *self = data;

  self->save_timeout = 0;
  pdf_reader_keep_place (self);
  return G_SOURCE_REMOVE;
}

static gboolean
can_bookmark (PdfReader *self)
{
  return pdf_shell_remembers (self->shell) && pdf_recent_find (self->shell->recent, self->uri);
}

/* a book's page as positions: from its start up to (not with) the next page's */
static void
page_span (PdfReader *self, int page, double *from, double *to)
{
  *from = pdf_doc_position (self->doc, page, 0);
  *to = page + 1 < pdf_doc_get_n_pages (self->doc) ? pdf_doc_position (self->doc, page + 1, 0) : G_MAXDOUBLE;
}

static gboolean
page_marked (PdfReader *self, int page)
{
  PdfRecentItem *item = can_bookmark (self) ? pdf_recent_find (self->shell->recent, self->uri) : NULL;
  double from, to;

  if (!item)
    return FALSE;
  if (!is_book (self))
    return pdf_recent_has_bookmark (self->shell->recent, self->uri, page);
  page_span (self, page, &from, &to);
  for (guint i = 0; i < item->marks->len; i++)
    if (g_array_index (item->marks, double, i) >= from && g_array_index (item->marks, double, i) < to)
      return TRUE;
  return FALSE;
}

/* the bookmarked pages, ascending: a book's as its pages are now */
static GArray *
marked_pages (PdfReader *self)
{
  PdfRecentItem *item = can_bookmark (self) ? pdf_recent_find (self->shell->recent, self->uri) : NULL;
  GArray *pages = g_array_new (FALSE, FALSE, sizeof (int));

  if (!item)
    return pages;
  if (!is_book (self))
    {
      g_array_append_vals (pages, item->bookmarks->data, item->bookmarks->len);
      return pages;
    }
  for (guint i = 0; i < item->marks->len; i++)
    {
      int page;
      double y;

      pdf_doc_find_position (self->doc, g_array_index (item->marks, double, i), &page, &y);
      if (pages->len == 0 || g_array_index (pages, int, pages->len - 1) != page)
        g_array_append_val (pages, page);
    }
  return pages;
}

/* the page bookmarked, or its bookmark taken off: TRUE when it is bookmarked now */
static gboolean
toggle_mark (PdfReader *self, int page)
{
  double from, to;

  if (!is_book (self))
    return pdf_recent_toggle_bookmark (self->shell->recent, self->uri, page);
  page_span (self, page, &from, &to);
  if (page_marked (self, page))
    {
      pdf_recent_remove_marks (self->shell->recent, self->uri, from, to);
      return FALSE;
    }
  pdf_recent_add_mark (self->shell->recent, self->uri, from);
  return TRUE;
}

static gboolean
is_marked (PdfReader *self)
{
  return can_bookmark (self) && page_marked (self, pdf_view_get_page (self->view));
}

static void
update_bookmark (PdfReader *self)
{
  gboolean kept = can_bookmark (self), marked = is_marked (self);
  GtkWidget *child = vibeos_pressable_get_child (VIBEOS_PRESSABLE (self->bookmark_button));

  /* a narrow window has the title room it needs: the bookmark is in the menu there */
  gtk_widget_set_visible (self->bookmark_button,
                          kept && vibeos_layout_get_width_class (self->shell->layout) != VIBEOS_WIDTH_COMPACT);
  if (GTK_IS_IMAGE (child))
    gtk_image_set_from_icon_name (GTK_IMAGE (child),
                                  marked ? "pdf-bookmark-filled-symbolic" : "pdf-bookmark-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->bookmark_button), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  marked ? _("Remove bookmark") : _("Bookmark this page"), -1);
}

static void
update_pill (PdfReader *self)
{
  int page = pdf_view_get_page (self->view), n = pdf_doc_get_n_pages (self->doc);
  g_autofree char *name = pdf_doc_page_name (self->doc, page);
  g_autofree char *text = NULL;

  if (pdf_doc_get_page_label (self->doc, page))
    /* Translators: the page shown, with a label of its own (a book's "iv"), its number and how many there are */
    text = g_strdup_printf (_("%s (%d / %d)"), name, page + 1, n);
  else
    /* Translators: the page shown and how many there are: "3 / 12" */
    text = g_strdup_printf (_("%d / %d"), page + 1, n);
  gtk_label_set_text (GTK_LABEL (self->pill), text);
}

static gboolean
on_pill_timeout (gpointer data)
{
  PdfReader *self = data;

  self->pill_timeout = 0;
  if (self->immersive)
    gtk_widget_set_opacity (self->pill, 0);
  return G_SOURCE_REMOVE;
}

static void
show_pill (PdfReader *self)
{
  gtk_widget_set_opacity (self->pill, 1);
  g_clear_handle_id (&self->pill_timeout, g_source_remove);
  self->pill_timeout = g_timeout_add (PILL_MS, on_pill_timeout, self);
}

static void
on_page_changed (PdfView *view, int page, PdfReader *self)
{
  update_pill (self);
  update_bookmark (self);
  show_pill (self);
}

static void
on_settled (PdfView *view, PdfReader *self)
{
  g_clear_handle_id (&self->save_timeout, g_source_remove);
  self->save_timeout = g_timeout_add (SAVE_MS, on_save_timeout, self);
}

/* ---- full screen, the bars --------------------------------------------------------------------------------------- */

static void
update_insets (PdfReader *self)
{
  /* continuous, the pages stay where they are when the bar goes: its room is kept. Page by page, the page takes the
   * room it leaves */
  g_autofree char *mode = pdf_shell_get_string (self->shell, "reading-mode", "continuous");
  gboolean paged = g_str_equal (mode, "paged");
  /* a book's page keeps its size (laid out again otherwise): the bar's room is always kept */
  int top = self->immersive && paged && !is_book (self) ? 0 : BAR_HEIGHT;

  pdf_view_set_insets (self->view, top, 0);
}

/* the notice's Leave: the document being read leaves full screen (the shell's, which outlives a reader) */
static void
on_notice_leave (gpointer data)
{
  PdfShell *shell = data;
  GtkWidget *top = vibeos_page_stack_get_top (shell->pages);

  if (PDF_IS_READER (top))
    pdf_reader_set_immersive (PDF_READER (top), FALSE);
}

static gboolean
on_notice_timeout (gpointer data)
{
  PdfReader *self = data;

  self->notice_timeout = 0;
  return G_SOURCE_REMOVE;
}

/* The way out of full screen, said and at hand, as Vibe has it: the first time it comes for a document, not at each
 * tap (a tap brings it and takes it away, often, while reading). It goes when full screen does. */
static void
show_notice (PdfReader *self, gboolean immersive)
{
  if (immersive && !self->noticed)
    {
      self->noticed = TRUE;
      /* TRANSLATORS: a notice when a document goes full screen */
      vibeos_snackbar_show (VIBEOS_SNACKBAR (self->shell->snackbar), _("Full screen. Swipe in from the side to leave."),
                            /* TRANSLATORS: that notice's button: out of full screen */
                            C_("full screen", "Leave"), on_notice_leave, self->shell, NOTICE_MS);
      g_clear_handle_id (&self->notice_timeout, g_source_remove);
      self->notice_timeout = g_timeout_add (NOTICE_MS, on_notice_timeout, self);
    }
  else if (!immersive && self->notice_timeout)
    {
      g_clear_handle_id (&self->notice_timeout, g_source_remove);
      vibeos_snackbar_dismiss (VIBEOS_SNACKBAR (self->shell->snackbar));
    }
}

void
pdf_reader_set_immersive (PdfReader *self, gboolean immersive)
{
  if (self->immersive == immersive)
    return;
  self->immersive = immersive;
  gtk_revealer_set_reveal_child (GTK_REVEALER (self->bars), !immersive);
  gtk_widget_set_visible (self->probe, immersive);
  if (immersive)
    gtk_window_fullscreen (self->shell->window);
  else
    gtk_window_unfullscreen (self->shell->window);
  update_insets (self);
  if (immersive)
    show_pill (self);
  else
    gtk_widget_set_opacity (self->pill, 1);
  show_notice (self, immersive);
}

gboolean
pdf_reader_get_immersive (PdfReader *self)
{
  return self->immersive;
}

static void
on_tapped (PdfView *view, PdfReader *self)
{
  if (self->searching)
    return;
  pdf_reader_set_immersive (self, !self->immersive);
}

/* ---- links ------------------------------------------------------------------------------------------------------ */

static void
update_chip (PdfReader *self)
{
  g_autofree char *name = NULL, *text = NULL;

  gtk_widget_set_visible (self->chip, self->has_link_from);
  if (!self->has_link_from)
    return;
  name = pdf_doc_page_name (self->doc, self->link_from.page);
  /* Translators: a button after a link was followed: back to where it was */
  text = g_strdup_printf (_("Back to page %s"), name);
  gtk_label_set_text (GTK_LABEL (vibeos_pressable_get_child (VIBEOS_PRESSABLE (self->chip))), text);
}

static void
on_chip (GtkWidget *chip, PdfReader *self)
{
  if (!self->has_link_from)
    return;
  self->has_link_from = FALSE;
  pdf_view_set_place (self->view, &self->link_from);
  update_chip (self);
}

static void
on_uri_launched (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;

  if (!gtk_uri_launcher_launch_finish (GTK_URI_LAUNCHER (source), result, &error)
      && !g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
    g_warning ("pdf: a link did not open: %s", error->message);
}

static void
on_link_answer (VibeosDialog *dialog, int response, gpointer data)
{
  char *uri = g_object_get_data (G_OBJECT (dialog), "pdf-uri");
  GtkWidget *parent = g_object_get_data (G_OBJECT (dialog), "pdf-parent");

  if (response == VIBEOS_RESPONSE_OK && uri)
    {
      g_autoptr (GtkUriLauncher) launcher = gtk_uri_launcher_new (uri);

      gtk_uri_launcher_launch (launcher, GTK_WINDOW (gtk_widget_get_root (parent)), NULL, on_uri_launched, NULL);
    }
}

static void
on_link (PdfView *view, gpointer data, PdfReader *self)
{
  PdfLink *link = data;

  if (link->page >= 0)
    {
      /* a link within the document: where it was is kept, for Back to page N */
      pdf_view_get_place (self->view, &self->link_from);
      self->has_link_from = TRUE;
      pdf_view_go_to (self->view, link->page, link->dest_y);
      update_chip (self);
      return;
    }
  if (link->uri)
    {
      /* to the web (or anywhere else): asked first, with the address in full */
      VibeosDialog *dialog = vibeos_dialog_new (_("Open this link?"));

      vibeos_dialog_set_message (dialog, link->uri);
      vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
      vibeos_dialog_add_button (dialog, _("Open"), VIBEOS_RESPONSE_OK);
      g_object_set_data_full (G_OBJECT (dialog), "pdf-uri", g_strdup (link->uri), g_free);
      g_object_set_data (G_OBJECT (dialog), "pdf-parent", self);
      g_signal_connect (dialog, "response", G_CALLBACK (on_link_answer), NULL);
      vibeos_dialog_present (dialog, GTK_WIDGET (self));
    }
}

/* ---- the search ------------------------------------------------------------------------------------------------- */

static void
update_count (PdfReader *self)
{
  g_autofree char *text = NULL;
  gboolean done = self->results && self->searched >= (int) self->results->len;
  int position = 0;

  gtk_widget_set_visible (self->search_spinner, self->query && !done);
  if (self->query && !done)
    gtk_spinner_start (GTK_SPINNER (self->search_spinner));
  else
    gtk_spinner_stop (GTK_SPINNER (self->search_spinner));
  if (!self->query)
    text = g_strdup ("");
  else if (self->total == 0)
    text = g_strdup (done ? _("No results") : "");
  else
    {
      for (int p = 0; p < self->hit_page; p++)
        {
          GPtrArray *hits = self->results->pdata[p];

          position += hits ? (int) hits->len : 0;
        }
      position += self->hit_index + 1;
      /* Translators: the search's hit shown and how many there are: "3 of 15" */
      text = g_strdup_printf (_("%d of %d"), position, self->total);
    }
  gtk_label_set_text (GTK_LABEL (self->search_count), text);
  gtk_widget_set_sensitive (self->search_up, self->total > 0);
  gtk_widget_set_sensitive (self->search_down, self->total > 0);
  if (done && self->query)
    gtk_accessible_announce (GTK_ACCESSIBLE (self->search_entry), *text ? text : _("No results"),
                             GTK_ACCESSIBLE_ANNOUNCEMENT_PRIORITY_MEDIUM);
}

static void
show_hit (PdfReader *self, int page, int index)
{
  self->hit_page = page;
  self->hit_index = index;
  pdf_view_set_current_hit (self->view, page, index);
  update_count (self);
}

/* the next (or, -1, the one before) hit from the one shown, round the document */
static void
step_hit (PdfReader *self, int direction)
{
  int n = self->results ? (int) self->results->len : 0;
  int page = self->hit_page, index = self->hit_index + direction;

  if (self->total == 0 || n == 0)
    return;
  if (page < 0)
    {
      page = pdf_view_get_page (self->view);
      index = direction > 0 ? 0 : -1;
    }
  for (int tries = 0; tries <= n; tries++)
    {
      GPtrArray *hits = self->results->pdata[page];

      if (hits && index < 0)
        index = (int) hits->len - 1;
      if (hits && index >= 0 && index < (int) hits->len)
        {
          show_hit (self, page, index);
          return;
        }
      page = (page + direction + n) % n;
      index = direction > 0 ? 0 : -1;
    }
}

static void
on_found (PdfDoc *doc, int page, GPtrArray *hits, gpointer data)
{
  PdfReader *self = data;

  self->searched++;
  if (hits && hits->len > 0)
    {
      self->results->pdata[page] = g_ptr_array_ref (hits);
      self->total += hits->len;
      pdf_view_set_hits (self->view, page, hits);
      /* the first hit from where the reader is: shown */
      if (!self->jumped)
        {
          self->jumped = TRUE;
          show_hit (self, page, 0);
        }
    }
  update_count (self);
}

/* a page's hits; NULL for a page not searched yet, or without any */
static void
hits_free (gpointer hits)
{
  if (hits)
    g_ptr_array_unref (hits);
}

static void
stop_search (PdfReader *self)
{
  if (self->search_cancel)
    g_cancellable_cancel (self->search_cancel);
  g_clear_object (&self->search_cancel);
  g_clear_pointer (&self->results, g_ptr_array_unref);
  g_clear_pointer (&self->query, g_free);
  self->searched = self->total = 0;
  self->hit_page = self->hit_index = -1;
  self->jumped = FALSE;
  pdf_view_clear_hits (self->view);
}

static void
start_search (PdfReader *self, const char *text)
{
  int n = pdf_doc_get_n_pages (self->doc), from = pdf_view_get_page (self->view);
  g_autofree char *stripped = g_strstrip (g_strdup (text ? text : ""));

  stop_search (self);
  if (*stripped)
    {
      self->query = g_strdup (text);
      self->search_cancel = g_cancellable_new ();
      self->results = g_ptr_array_new_full (n, hits_free);
      g_ptr_array_set_size (self->results, n);
      /* from the page the reader is on, round to the one before it */
      for (int i = 0; i < n; i++)
        pdf_doc_search (self->doc, (from + i) % n, self->query, self->search_cancel, on_found, self);
    }
  update_count (self);
}

static gboolean
on_search_timeout (gpointer data)
{
  PdfReader *self = data;

  self->search_timeout = 0;
  start_search (self, gtk_editable_get_text (GTK_EDITABLE (self->search_entry)));
  return G_SOURCE_REMOVE;
}

static void
on_search_changed (GtkEditable *entry, PdfReader *self)
{
  g_clear_handle_id (&self->search_timeout, g_source_remove);
  self->search_timeout = g_timeout_add (SEARCH_MS, on_search_timeout, self);
}

static void
on_search_activate (GtkEntry *entry, PdfReader *self)
{
  /* Enter: what was typed searched now, or the next hit */
  if (self->search_timeout)
    {
      g_clear_handle_id (&self->search_timeout, g_source_remove);
      start_search (self, gtk_editable_get_text (GTK_EDITABLE (entry)));
      return;
    }
  step_hit (self, 1);
}

static void
open_search (PdfReader *self)
{
  /* pictures have no words to find */
  if (pdf_doc_is_pictures (self->doc))
    return;
  pdf_reader_set_immersive (self, FALSE);
  self->searching = TRUE;
  gtk_stack_set_visible_child_name (GTK_STACK (self->bar_stack), "search");
  gtk_widget_grab_focus (self->search_entry);
  gtk_editable_select_region (GTK_EDITABLE (self->search_entry), 0, -1);
}

static void
close_search (PdfReader *self)
{
  self->searching = FALSE;
  g_clear_handle_id (&self->search_timeout, g_source_remove);
  stop_search (self);
  gtk_editable_set_text (GTK_EDITABLE (self->search_entry), "");
  gtk_stack_set_visible_child_name (GTK_STACK (self->bar_stack), "bar");
  update_count (self);
  gtk_widget_grab_focus (GTK_WIDGET (self->view));
}

void
pdf_reader_search (PdfReader *self, const char *text)
{
  if (pdf_doc_is_pictures (self->doc))
    return;
  open_search (self);
  gtk_editable_set_text (GTK_EDITABLE (self->search_entry), text);
  g_clear_handle_id (&self->search_timeout, g_source_remove);
  start_search (self, text);
}

gboolean
pdf_reader_is_searching (PdfReader *self)
{
  return self->searching;
}

int
pdf_reader_count_hits (PdfReader *self)
{
  return self->total;
}

gboolean
pdf_reader_search_done (PdfReader *self)
{
  return self->results && self->searched >= (int) self->results->len;
}

/* ---- the contents and bookmarks --------------------------------------------------------------------------------- */

typedef struct {
  PdfReader *reader;
  int page;
  double y;
} Target;

static void
on_target (VibeosListRow *row, Target *target)
{
  PdfReader *self = target->reader;

  self->has_link_from = FALSE;
  update_chip (self);
  pdf_view_go_to (self->view, target->page, target->y);
  if (self->sheet)
    vibeos_sheet_close (VIBEOS_SHEET (self->sheet));
  gtk_widget_grab_focus (GTK_WIDGET (self->view));
}

static GtkWidget *
target_row (PdfReader *self, const char *title, int page, double y, int level)
{
  GtkWidget *row = vibeos_list_row_new (title, NULL);
  g_autofree char *name = pdf_doc_page_name (self->doc, page);
  g_autofree char *description = NULL;
  Target *target = g_new0 (Target, 1);

  target->reader = self;
  target->page = page;
  target->y = y;
  g_object_set_data_full (G_OBJECT (row), "pdf-target", target, g_free);
  vibeos_list_row_set_value (VIBEOS_LIST_ROW (row), name);
  if (level > 0)
    vibeos_list_row_set_text_inset (VIBEOS_LIST_ROW (row), 16 + 20 * MIN (level, 4));
  /* Translators: a row of the contents, for screen readers: "page 12" */
  description = g_strdup_printf (_("page %s"), name);
  vibeos_list_row_set_description (VIBEOS_LIST_ROW (row), description);
  g_signal_connect (row, "clicked", G_CALLBACK (on_target), target);
  return row;
}

static void
on_filter (GtkEditable *entry, GtkWidget *list)
{
  g_autofree char *needle = g_utf8_casefold (gtk_editable_get_text (entry), -1);
  GPtrArray *rows = g_object_get_data (G_OBJECT (list), "pdf-rows");

  for (guint i = 0; rows && i < rows->len; i++)
    {
      GtkWidget *row = rows->pdata[i];
      const char *title = g_object_get_data (G_OBJECT (row), "pdf-title");
      g_autofree char *hay = g_utf8_casefold (title ? title : "", -1);

      gtk_widget_set_visible (row, !*needle || strstr (hay, needle));
    }
}

static void
on_remove_bookmark (GtkWidget *button, PdfReader *self);

/* the bookmarks (when there are any), then the contents, the current chapter marked */
static GtkWidget *
contents_list (PdfReader *self, GtkWidget **focus)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *list = vibeos_card_list_new ();
  GPtrArray *outline = pdf_doc_get_outline (self->doc);
  g_autoptr (GArray) marks = marked_pages (self);
  GPtrArray *rows = g_ptr_array_new ();
  int page = pdf_view_get_page (self->view), current = -1;
  GtkWidget *scroller;

  *focus = NULL;
  gtk_widget_add_css_class (list, "pdf-contents");
  vibeos_card_list_set_margins (VIBEOS_CARD_LIST (list), 8, 24);
  g_object_set_data_full (G_OBJECT (list), "pdf-rows", rows, (GDestroyNotify) g_ptr_array_unref);
  if (marks->len > 0)
    {
      vibeos_card_list_add_group (VIBEOS_CARD_LIST (list), _("Bookmarks"));
      for (guint i = 0; i < marks->len; i++)
        {
          int marked = g_array_index (marks, int, i);
          g_autofree char *name = pdf_doc_page_name (self->doc, marked);
          g_autofree char *title = g_strdup_printf (_("Page %s"), name);
          GtkWidget *row = target_row (self, title, marked, -1, 0), *remove;

          remove = vibeos_icon_button_new ("pdf-close-symbolic");
          gtk_accessible_update_property (GTK_ACCESSIBLE (remove), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                          _("Remove bookmark"), -1);
          g_object_set_data (G_OBJECT (remove), "pdf-page", GINT_TO_POINTER (marked));
          g_signal_connect (remove, "clicked", G_CALLBACK (on_remove_bookmark), self);
          vibeos_list_row_clear_end (VIBEOS_LIST_ROW (row));
          vibeos_list_row_set_end_widget (VIBEOS_LIST_ROW (row), remove);
          vibeos_list_row_set_value (VIBEOS_LIST_ROW (row), NULL);
          vibeos_card_list_append (VIBEOS_CARD_LIST (list), row);
        }
    }
  /* a header only to tell the contents from the bookmarks over them */
  vibeos_card_list_add_group (VIBEOS_CARD_LIST (list), marks->len > 0 ? _("Contents") : NULL);
  if (!outline || outline->len == 0)
    {
      GtkWidget *row = vibeos_list_row_new (_("This document has no contents"),
                                            _("Go to page, in the menu, takes you to any page"));

      vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (row), FALSE);
      vibeos_card_list_append (VIBEOS_CARD_LIST (list), row);
    }
  for (guint i = 0; outline && i < outline->len; i++)
    {
      PdfOutlineItem *o = outline->pdata[i];

      if (o->page >= 0 && o->page <= page)
        current = i;
    }
  for (guint i = 0; outline && i < outline->len; i++)
    {
      PdfOutlineItem *o = outline->pdata[i];
      GtkWidget *row;

      if (o->page < 0)
        continue;
      row = target_row (self, o->title && *o->title ? o->title : _("Untitled"), o->page, o->y, o->level);
      g_object_set_data_full (G_OBJECT (row), "pdf-title", g_strdup (o->title), g_free);
      if ((int) i == current)
        {
          g_autofree char *name = pdf_doc_page_name (self->doc, o->page);
          /* Translators: the contents' row of the chapter the reader is in, for screen readers */
          g_autofree char *description = g_strdup_printf (_("page %s, the chapter you are in"), name);

          vibeos_list_row_set_selected (VIBEOS_LIST_ROW (row), TRUE);
          vibeos_list_row_set_description (VIBEOS_LIST_ROW (row), description);
          *focus = row;
        }
      g_ptr_array_add (rows, row);
      vibeos_card_list_append (VIBEOS_CARD_LIST (list), row);
    }
  if (outline && outline->len >= FILTER_FROM)
    {
      GtkWidget *filter = gtk_search_entry_new ();

      gtk_search_entry_set_placeholder_text (GTK_SEARCH_ENTRY (filter), _("Filter the contents"));
      gtk_widget_add_css_class (filter, "vibeos-search-field");
      gtk_widget_add_css_class (filter, "pdf-filter");
      g_signal_connect (filter, "search-changed", G_CALLBACK (on_filter), list);
      /* a search field with its room: on a wide window no wider than a phone's, in the middle (vibeos-search.h) */
      gtk_box_append (GTK_BOX (box), vibeos_search_clamp_new (filter));
    }
  scroller = spongy_scroll_view_new ();
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroller), list);
  gtk_widget_set_vexpand (scroller, TRUE);
  gtk_box_append (GTK_BOX (box), scroller);
  g_object_set_data (G_OBJECT (box), "pdf-scroller", scroller);
  return box;
}

/* the chapter the reader is in, in the middle of the list */
static gboolean
scroll_to_current (gpointer data)
{
  GtkWidget *row = data;
  GtkWidget *scroller = gtk_widget_get_ancestor (row, SPONGY_TYPE_SCROLL_VIEW);
  graphene_point_t p;

  if (scroller && gtk_widget_compute_point (row, scroller, &GRAPHENE_POINT_INIT (0, 0), &p))
    spongy_scroll_view_scroll_to (SPONGY_SCROLL_VIEW (scroller),
                                  MAX (0, spongy_scroll_view_get_offset (SPONGY_SCROLL_VIEW (scroller)) + p.y
                                              - gtk_widget_get_height (scroller) / 3.0));
  g_object_unref (row);
  return G_SOURCE_REMOVE;
}

static void
fill_pane (PdfReader *self)
{
  GtkWidget *child, *focus;

  while ((child = gtk_widget_get_first_child (self->pane)))
    gtk_box_remove (GTK_BOX (self->pane), child);
  child = contents_list (self, &focus);
  gtk_box_append (GTK_BOX (self->pane), child);
  if (focus)
    g_timeout_add (60, scroll_to_current, g_object_ref (focus));
}

static void
on_sheet_closed (GtkWidget *sheet, PdfReader *self)
{
  if (self->sheet == sheet)
    self->sheet = NULL;
}

static gboolean
docks (PdfReader *self)
{
  return vibeos_layout_is_tablet (self->shell->layout) && vibeos_layout_is_landscape (self->shell->layout);
}

gboolean
pdf_reader_contents_docked (PdfReader *self)
{
  return gtk_widget_get_visible (self->pane);
}

static void
update_pane (PdfReader *self)
{
  gboolean shown = self->pane_open && docks (self);

  if (shown && !gtk_widget_get_visible (self->pane))
    fill_pane (self);
  gtk_widget_set_visible (self->pane, shown);
}

void
pdf_reader_show_contents (PdfReader *self)
{
  GtkWidget *content, *focus;

  /* a tablet on its side: the pane beside the pages, opened or closed */
  if (docks (self))
    {
      self->pane_open = !gtk_widget_get_visible (self->pane);
      update_pane (self);
      return;
    }
  self->pane_open = TRUE;
  content = contents_list (self, &focus);
  self->sheet = vibeos_sheet_new (_("Contents"));
  vibeos_sheet_set_full_height (VIBEOS_SHEET (self->sheet), TRUE);
  vibeos_sheet_set_content (VIBEOS_SHEET (self->sheet), content);
  g_signal_connect (self->sheet, "closed", G_CALLBACK (on_sheet_closed), self);
  vibeos_sheet_present (VIBEOS_SHEET (self->sheet), GTK_WIDGET (self));
  if (focus)
    g_timeout_add (350, scroll_to_current, g_object_ref (focus));
}

static void
on_remove_bookmark (GtkWidget *button, PdfReader *self)
{
  int page = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (button), "pdf-page"));

  if (page_marked (self, page))
    toggle_mark (self, page);
  pdf_shell_save_recent (self->shell);
  update_bookmark (self);
  if (self->sheet)
    {
      GtkWidget *focus;

      vibeos_sheet_set_content (VIBEOS_SHEET (self->sheet), contents_list (self, &focus));
    }
  if (gtk_widget_get_visible (self->pane))
    fill_pane (self);
}

static void
on_bookmark (GtkWidget *button, PdfReader *self)
{
  int page = pdf_view_get_page (self->view);
  g_autofree char *name = pdf_doc_page_name (self->doc, page);
  g_autofree char *text = NULL;
  gboolean marked = toggle_mark (self, page);

  pdf_shell_save_recent (self->shell);
  update_bookmark (self);
  if (marked)
    /* Translators: said when a page was bookmarked: "Page 4 bookmarked" */
    text = g_strdup_printf (_("Page %s bookmarked"), name);
  else
    text = g_strdup_printf (_("Bookmark on page %s removed"), name);
  pdf_shell_snackbar (self->shell, text);
  if (gtk_widget_get_visible (self->pane))
    fill_pane (self);
}

/* ---- Go to page, Text view, Properties --------------------------------------------------------------------------- */

static void
on_go_answer (VibeosDialog *dialog, int response, PdfReader *self)
{
  GtkWidget *entry = g_object_get_data (G_OBJECT (dialog), "pdf-entry");
  const char *text = gtk_editable_get_text (GTK_EDITABLE (entry));
  int page;

  if (response != VIBEOS_RESPONSE_OK || !*text)
    return;
  page = pdf_doc_find_page (self->doc, text);
  if (page < 0)
    {
      g_autofree char *message = g_strdup_printf (_("There is no page “%s”"), text);

      pdf_shell_snackbar (self->shell, message);
      return;
    }
  self->has_link_from = FALSE;
  update_chip (self);
  pdf_view_go_to (self->view, page, -1);
  gtk_widget_grab_focus (GTK_WIDGET (self->view));
}

static void
on_go_activate (GtkEntry *entry, VibeosDialog *dialog)
{
  vibeos_dialog_respond (dialog, VIBEOS_RESPONSE_OK);
}

static void
go_to_page (PdfReader *self)
{
  VibeosDialog *dialog = vibeos_dialog_new (_("Go to page"));
  GtkWidget *entry = gtk_entry_new ();
  int n = pdf_doc_get_n_pages (self->doc);
  g_autofree char *first = pdf_doc_page_name (self->doc, 0), *last = pdf_doc_page_name (self->doc, n - 1);
  g_autofree char *hint = NULL;

  /* Translators: under Go to page: the document's first page and its last, "1 to 12" (or "i to 240") */
  hint = g_strdup_printf (_("Pages %s to %s"), first, last);
  vibeos_dialog_set_message (dialog, hint);
  gtk_entry_set_activates_default (GTK_ENTRY (entry), TRUE);
  gtk_accessible_update_property (GTK_ACCESSIBLE (entry), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Page"), -1);
  /* a number; a book's labels ("iv") are letters, so the whole keyboard */
  gtk_entry_set_input_hints (GTK_ENTRY (entry), GTK_INPUT_HINT_NO_SPELLCHECK);
  gtk_widget_add_css_class (entry, "vibeos-entry");
  gtk_widget_add_css_class (entry, "pdf-dialog-entry");
  vibeos_dialog_set_content (dialog, entry);
  vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (dialog, _("Go"), VIBEOS_RESPONSE_OK);
  g_object_set_data (G_OBJECT (dialog), "pdf-entry", entry);
  g_signal_connect (entry, "activate", G_CALLBACK (on_go_activate), dialog);
  g_signal_connect (dialog, "response", G_CALLBACK (on_go_answer), self);
  vibeos_dialog_present (dialog, GTK_WIDGET (self));
}

typedef struct {
  PdfReader *reader;
  PdfDoc *doc;
  GtkWidget *label, *bar, *prev, *next;
  GCancellable *cancel;
  int page;
  gboolean has_text;             /* the label shows the page's text, not the note that it has none */
} TextPage;

static void
text_page_free (TextPage *t)
{
  g_cancellable_cancel (t->cancel);
  g_object_unref (t->cancel);
  g_object_unref (t->doc);
  g_free (t);
}

static void
on_page_text (PdfDoc *doc, int page, const char *text, gpointer data)
{
  TextPage *t = data;
  g_autofree char *flowed = pdf_text_reflow (text);
  g_auto (GStrv) paragraphs = g_strsplit (flowed, "\n", -1);
  g_autofree char *spaced = g_strjoinv ("\n\n", paragraphs);

  if (page != t->page)
    return;
  t->has_text = *spaced != '\0';
  gtk_label_set_text (GTK_LABEL (t->label), *spaced ? spaced : _("There is no text on this page. It may be a picture of one."));
}

/* A finger never selects the text: GTK's selectable label claims a touch as it lands, which cancels the scroll view's
 * drag, so a swipe on the text selected it instead of scrolling. The label is selectable only once a mouse presses on
 * it (made so before the label sees the press, from its parent in the capture phase), and a touch makes it plain
 * again; a long press copies the page's text. */
static gboolean
on_text_input (GtkEventControllerLegacy *legacy, GdkEvent *event, GtkWidget *label)
{
  GdkEventType type = gdk_event_get_event_type (event);

  if (type == GDK_TOUCH_BEGIN && gtk_label_get_selectable (GTK_LABEL (label)))
    gtk_label_set_selectable (GTK_LABEL (label), FALSE);
  else if (type == GDK_BUTTON_PRESS && !gtk_label_get_selectable (GTK_LABEL (label)))
    gtk_label_set_selectable (GTK_LABEL (label), TRUE);
  return GDK_EVENT_PROPAGATE;
}

static void
on_text_long_press (GtkGestureLongPress *press, double x, double y, TextPage *t)
{
  if (!t->has_text)
    return;
  gdk_clipboard_set_text (gtk_widget_get_clipboard (t->label), gtk_label_get_text (GTK_LABEL (t->label)));
  pdf_shell_snackbar (t->reader->shell, _("Copied"));
}

static void
text_show (TextPage *t, int page)
{
  g_autofree char *name = NULL, *title = NULL;
  int n = pdf_doc_get_n_pages (t->doc);

  t->page = CLAMP (page, 0, n - 1);
  name = pdf_doc_page_name (t->doc, t->page);
  title = g_strdup_printf (_("Page %s"), name);
  vibeos_top_bar_set_title (VIBEOS_TOP_BAR (t->bar), title);
  gtk_widget_set_sensitive (t->prev, t->page > 0);
  gtk_widget_set_sensitive (t->next, t->page < n - 1);
  gtk_label_set_text (GTK_LABEL (t->label), "");
  pdf_doc_text (t->doc, t->page, PDF_PRIORITY_VISIBLE, t->cancel, on_page_text, t);
}

static void
on_text_prev (GtkWidget *button, TextPage *t)
{
  text_show (t, t->page - 1);
}

static void
on_text_next (GtkWidget *button, TextPage *t)
{
  text_show (t, t->page + 1);
}

static void
on_text_back (VibeosTopBar *bar, TextPage *t)
{
  PdfReader *self = t->reader;

  /* the reader goes to the page last read here */
  if (t->page != pdf_view_get_page (self->view))
    pdf_view_go_to (self->view, t->page, -1);
  vibeos_page_stack_pop (self->shell->pages);
}

/* the page's text alone, in the system's font and size, wrapped to the screen, to read or to copy from */
static void
open_text_view (PdfReader *self)
{
  TextPage *t = g_new0 (TextPage, 1);
  GtkWidget *page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *scroller = spongy_scroll_view_new ();
  GtkWidget *clamp;
  GtkEventController *input;
  GtkGesture *press;

  t->reader = self;
  t->doc = g_object_ref (self->doc);
  t->cancel = g_cancellable_new ();
  gtk_widget_add_css_class (page, "pdf-text-page");
  t->bar = vibeos_top_bar_new (NULL);
  vibeos_top_bar_set_back (VIBEOS_TOP_BAR (t->bar), TRUE);
  g_signal_connect (t->bar, "back", G_CALLBACK (on_text_back), t);
  t->prev = vibeos_top_bar_add_action (VIBEOS_TOP_BAR (t->bar), "pdf-up-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (t->prev), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Previous page"), -1);
  g_signal_connect (t->prev, "clicked", G_CALLBACK (on_text_prev), t);
  t->next = vibeos_top_bar_add_action (VIBEOS_TOP_BAR (t->bar), "pdf-down-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (t->next), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Next page"), -1);
  g_signal_connect (t->next, "clicked", G_CALLBACK (on_text_next), t);
  gtk_box_append (GTK_BOX (page), t->bar);
  t->label = gtk_label_new (NULL);
  gtk_label_set_wrap (GTK_LABEL (t->label), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (t->label), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_xalign (GTK_LABEL (t->label), 0);
  gtk_label_set_yalign (GTK_LABEL (t->label), 0);
  gtk_widget_add_css_class (t->label, "pdf-text");
  clamp = vibeos_clamp_new (t->label, 720);
  input = gtk_event_controller_legacy_new ();
  gtk_event_controller_set_propagation_phase (input, GTK_PHASE_CAPTURE);
  g_signal_connect (input, "event", G_CALLBACK (on_text_input), t->label);
  gtk_widget_add_controller (clamp, input);
  press = gtk_gesture_long_press_new ();
  gtk_gesture_single_set_touch_only (GTK_GESTURE_SINGLE (press), TRUE);
  g_signal_connect (press, "pressed", G_CALLBACK (on_text_long_press), t);
  gtk_widget_add_controller (t->label, GTK_EVENT_CONTROLLER (press));
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroller), clamp);
  gtk_widget_set_vexpand (scroller, TRUE);
  gtk_box_append (GTK_BOX (page), scroller);
  g_object_set_data_full (G_OBJECT (page), "pdf-text-page", t, (GDestroyNotify) text_page_free);
  text_show (t, pdf_view_get_page (self->view));
  vibeos_page_stack_push (self->shell->pages, page);
}

static void
property_row (GtkWidget *list, const char *title, const char *value)
{
  GtkWidget *row;

  if (!value || !*value)
    return;
  row = vibeos_list_row_new (title, value);
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (row), FALSE);
  vibeos_card_list_append (VIBEOS_CARD_LIST (list), row);
}

static char *
format_date (GDateTime *date)
{
  g_autoptr (GDateTime) local = date ? g_date_time_to_local (date) : NULL;

  /* Translators: a date and time in a document's properties: see GDateTime's formats */
  return local ? g_date_time_format (local, _("%e %B %Y, %H:%M")) : NULL;
}

static void
open_properties (PdfReader *self)
{
  GtkWidget *sheet = vibeos_sheet_new (_("Properties"));
  GtkWidget *list = vibeos_card_list_new (), *scroller = spongy_scroll_view_new ();
  g_autoptr (GFile) file = g_file_new_for_uri (self->uri);
  g_autoptr (GFile) parent = g_file_get_parent (file);
  g_autoptr (GFileInfo) info = g_file_query_info (file, G_FILE_ATTRIBUTE_STANDARD_SIZE, G_FILE_QUERY_INFO_NONE, NULL,
                                                   NULL);
  g_autofree char *where = parent ? g_file_get_parse_name (parent) : NULL;
  g_autofree char *size = info ? g_format_size (g_file_info_get_size (info)) : NULL;
  g_autofree char *pages = g_strdup_printf ("%d", pdf_doc_get_n_pages (self->doc));
  g_autofree char *created = format_date (pdf_doc_get_date (self->doc, FALSE));
  g_autofree char *modified = format_date (pdf_doc_get_date (self->doc, TRUE));
  g_autofree char *page_size = NULL;
  double w, h;

  pdf_doc_get_page_size (self->doc, pdf_view_get_page (self->view), &w, &h);
  /* Translators: a page's size in millimetres, width by height */
  page_size = g_strdup_printf (_("%.0f × %.0f mm"), w / 72 * 25.4, h / 72 * 25.4);
  vibeos_card_list_set_margins (VIBEOS_CARD_LIST (list), 8, 24);
  vibeos_card_list_add_group (VIBEOS_CARD_LIST (list), _("File"));
  property_row (list, _("Name"), self->name);
  property_row (list, _("Folder"), where);
  property_row (list, _("Size"), size);
  property_row (list, _("Password"), pdf_doc_is_locked (self->doc) ? _("Protected with a password") : NULL);
  vibeos_card_list_add_group (VIBEOS_CARD_LIST (list), _("Document"));
  property_row (list, _("Title"), pdf_doc_get_metadata (self->doc, PDF_META_TITLE));
  property_row (list, _("Author"), pdf_doc_get_metadata (self->doc, PDF_META_AUTHOR));
  property_row (list, _("Subject"), pdf_doc_get_metadata (self->doc, PDF_META_SUBJECT));
  property_row (list, _("Keywords"), pdf_doc_get_metadata (self->doc, PDF_META_KEYWORDS));
  property_row (list, _("Pages"), pages);
  property_row (list, _("Page size"), page_size);
  property_row (list, _("Created"), created);
  property_row (list, _("Modified"), modified);
  property_row (list, _("Made with"), pdf_doc_get_metadata (self->doc, PDF_META_CREATOR));
  property_row (list, _("PDF made by"), pdf_doc_get_metadata (self->doc, PDF_META_PRODUCER));
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroller), list);
  vibeos_sheet_set_content (VIBEOS_SHEET (sheet), scroller);
  vibeos_sheet_present (VIBEOS_SHEET (sheet), GTK_WIDGET (self));
}

/* ---- the menu --------------------------------------------------------------------------------------------------- */

static void menu_go (gpointer data) { go_to_page (data); }
static void menu_contents (gpointer data) { pdf_reader_show_contents (data); }
static void menu_text (gpointer data) { open_text_view (data); }
static void menu_properties (gpointer data) { open_properties (data); }
static void on_bookmark (GtkWidget *button, PdfReader *self);
static void menu_bookmark (gpointer data) { on_bookmark (NULL, data); }

static void
menu_text_style (gpointer data)
{
  PdfReader *self = data;

  pdf_text_sheet_present (self->shell, GTK_WIDGET (self));
}

static void
menu_settings (gpointer data)
{
  PdfReader *self = data;

  pdf_shell_open_settings (self->shell);
}

static gboolean
pages_dark (PdfReader *self)
{
  g_autofree char *colors = pdf_shell_get_string (self->shell, "page-colors", "system");

  /* photos and drawings inverted are negatives: pictures keep their colours */
  if (pdf_doc_is_pictures (self->doc))
    return FALSE;
  return g_str_equal (colors, "dark")
         || (g_str_equal (colors, "system") && vibeos_theme_get_dark (vibeos_theme_get_default ()));
}

static void
menu_dark (gpointer data)
{
  PdfReader *self = data;

  if (self->shell->settings)
    g_settings_set_string (self->shell->settings, "page-colors", pages_dark (self) ? "original" : "dark");
}

static void
menu_mode (gpointer data)
{
  PdfReader *self = data;
  g_autofree char *mode = pdf_shell_get_string (self->shell, "reading-mode", "continuous");

  if (self->shell->settings)
    g_settings_set_string (self->shell->settings, "reading-mode",
                           g_str_equal (mode, "paged") ? "continuous" : "paged");
}

static void
on_more (GtkWidget *button, PdfReader *self)
{
  VibeosMenu *menu = vibeos_menu_new ();
  g_autofree char *mode = pdf_shell_get_string (self->shell, "reading-mode", "continuous");

  vibeos_menu_append (menu, _("Go to page"), menu_go, self);
  if (can_bookmark (self) && !gtk_widget_get_visible (self->bookmark_button))
    vibeos_menu_append (menu, is_marked (self) ? _("Remove bookmark") : _("Bookmark this page"), menu_bookmark, self);
  vibeos_menu_append (menu, _("Contents and bookmarks"), menu_contents, self);
  if (is_book (self) && self->shell->settings)
    vibeos_menu_append (menu, _("Text size and font"), menu_text_style, self);
  if (!pdf_doc_is_pictures (self->doc))
    vibeos_menu_append (menu, _("Text view"), menu_text, self);
  if (self->shell->settings)
    {
      if (!pdf_doc_is_pictures (self->doc))
        vibeos_menu_append (menu, pages_dark (self) ? _("Original page colours") : _("Dark pages"), menu_dark,
                            self);
      vibeos_menu_append (menu, g_str_equal (mode, "paged") ? _("Scroll continuously") : _("Page by page"),
                          menu_mode, self);
    }
  vibeos_menu_append (menu, _("Properties"), menu_properties, self);
  if (self->shell->settings)
    vibeos_menu_append (menu, _("Settings"), menu_settings, self);
  vibeos_menu_append_about (menu, &pdf_about);
  vibeos_menu_present (menu, button);
}

/* ---- settings and the layout -------------------------------------------------------------------------------------- */

static void
update_colors (PdfReader *self)
{
  g_autofree char *colors = pdf_shell_get_string (self->shell, "page-colors", "system");

  if (pages_dark (self))
    pdf_view_set_colors (self->view, PDF_COLORS_DARK);
  else if (g_str_equal (colors, "sepia") && !pdf_doc_is_pictures (self->doc))
    pdf_view_set_colors (self->view, PDF_COLORS_SEPIA);
  else
    pdf_view_set_colors (self->view, PDF_COLORS_ORIGINAL);
}

static void
update_layout (PdfReader *self)
{
  VibeosLayout *layout = self->shell->layout;
  g_autofree char *mode = pdf_shell_get_string (self->shell, "reading-mode", "continuous");
  /* two pages side by side on a wide window on its side: a tablet's, not a phone's */
  gboolean spreads = pdf_shell_get_boolean (self->shell, "spreads", TRUE)
                     && vibeos_layout_get_width_class (layout) == VIBEOS_WIDTH_EXPANDED
                     && vibeos_layout_is_landscape (layout);

  pdf_view_set_paged (self->view, g_str_equal (mode, "paged"));
  pdf_view_set_spreads (self->view, spreads);
  update_insets (self);
  update_pane (self);
}

/* a book's text as the settings say */
static void
update_text (PdfReader *self)
{
  PdfTextStyle style;
  g_autofree char *font = NULL, *css = NULL;

  if (!is_book (self))
    return;
  pdf_text_style_read (self->shell, &style, &font);
  css = pdf_style_css (&style);
  pdf_view_set_text (self->view, style.size, css);
}

static void
update_inhibit (PdfReader *self)
{
  gboolean keep = pdf_shell_get_boolean (self->shell, "keep-screen-on", TRUE) && gtk_widget_get_mapped (GTK_WIDGET (self));

  if (keep && !self->inhibit && self->shell->app)
    self->inhibit = gtk_application_inhibit (self->shell->app, self->shell->window, GTK_APPLICATION_INHIBIT_IDLE,
                                             _("Reading a document"));
  else if (!keep && self->inhibit)
    {
      gtk_application_uninhibit (self->shell->app, self->inhibit);
      self->inhibit = 0;
    }
}

static void
on_settings (GSettings *settings, const char *key, PdfReader *self)
{
  update_colors (self);
  update_layout (self);
  update_text (self);
  update_inhibit (self);
  update_bookmark (self);
}

/* a book laid out again: its pages are others, the place the same */
static void
on_relaid_out (PdfView *view, PdfReader *self)
{
  /* the way back from a link was to a page that is no more */
  self->has_link_from = FALSE;
  update_chip (self);
  update_pill (self);
  update_bookmark (self);
  if (self->query)
    {
      g_autofree char *query = g_strdup (self->query);

      start_search (self, query);
    }
  if (gtk_widget_get_visible (self->pane))
    fill_pane (self);
  if (self->sheet)
    {
      GtkWidget *focus;

      vibeos_sheet_set_content (VIBEOS_SHEET (self->sheet), contents_list (self, &focus));
    }
}

static void
on_layout_changed (VibeosLayout *layout, PdfReader *self)
{
  update_layout (self);
  update_bookmark (self);
}

static void
on_theme (VibeosTheme *theme, PdfReader *self)
{
  update_colors (self);
}

/* ---- keys, Back ----------------------------------------------------------------------------------------------------- */

gboolean
pdf_reader_back (PdfReader *self)
{
  if (self->searching)
    {
      close_search (self);
      return TRUE;
    }
  if (self->immersive)
    {
      pdf_reader_set_immersive (self, FALSE);
      return TRUE;
    }
  pdf_reader_keep_place (self);
  return vibeos_page_stack_pop (self->shell->pages);
}

static void
on_bar_back (VibeosTopBar *bar, PdfReader *self)
{
  /* the bar's arrow closes the document whatever is open */
  if (self->searching)
    close_search (self);
  pdf_reader_keep_place (self);
  vibeos_page_stack_pop (self->shell->pages);
}

static void
on_probe (GtkButton *button, PdfReader *self)
{
  pdf_reader_back (self);
}

static gboolean
shortcut (GtkWidget *widget, GVariant *args, gpointer data)
{
  PdfReader *self = PDF_READER (widget);
  const char *what = g_variant_get_string (args, NULL);

  if (g_str_equal (what, "search"))
    open_search (self);
  else if (g_str_equal (what, "next"))
    {
      if (!self->searching)
        open_search (self);
      else
        step_hit (self, 1);
    }
  else if (g_str_equal (what, "previous"))
    step_hit (self, -1);
  else if (g_str_equal (what, "go"))
    go_to_page (self);
  else if (g_str_equal (what, "bookmark"))
    {
      if (can_bookmark (self))
        on_bookmark (NULL, self);
    }
  else if (g_str_equal (what, "full"))
    pdf_reader_set_immersive (self, !self->immersive);
  else if (g_str_equal (what, "contents"))
    pdf_reader_show_contents (self);
  else if (g_str_equal (what, "back"))
    return pdf_reader_back (self);
  return TRUE;
}

static void
on_search_up (GtkWidget *button, PdfReader *self)
{
  step_hit (self, -1);
}

static void
on_search_down (GtkWidget *button, PdfReader *self)
{
  step_hit (self, 1);
}

static void
on_search_close (GtkWidget *button, PdfReader *self)
{
  close_search (self);
}

static GtkWidget *
icon_button (const char *icon, const char *label, GCallback callback, gpointer data)
{
  GtkWidget *button = vibeos_icon_button_new (icon);

  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  gtk_widget_set_valign (button, GTK_ALIGN_CENTER);
  g_signal_connect (button, "clicked", callback, data);
  return button;
}

static GtkWidget *
search_bar_new (PdfReader *self)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *field = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);

  gtk_widget_add_css_class (box, "pdf-search-bar");
  /* libvibeos's search view's back (vibeos-search.c), where it has it: 4 dp from the start */
  gtk_box_append (GTK_BOX (box), icon_button ("vibeos-back-symbolic", _("Close the search"),
                                              G_CALLBACK (on_search_close), self));
  self->search_entry = gtk_entry_new ();
  gtk_entry_set_placeholder_text (GTK_ENTRY (self->search_entry), _("Search in the document"));
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->search_entry), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  _("Search in the document"), -1);
  gtk_widget_add_css_class (self->search_entry, "vibeos-search-field");
  gtk_widget_add_css_class (self->search_entry, "pdf-search-entry");
  gtk_widget_set_hexpand (self->search_entry, TRUE);
  gtk_widget_set_valign (self->search_entry, GTK_ALIGN_CENTER);
  g_signal_connect (self->search_entry, "changed", G_CALLBACK (on_search_changed), self);
  g_signal_connect (self->search_entry, "activate", G_CALLBACK (on_search_activate), self);
  gtk_box_append (GTK_BOX (field), self->search_entry);
  self->search_spinner = gtk_spinner_new ();
  gtk_widget_set_visible (self->search_spinner, FALSE);
  gtk_widget_set_valign (self->search_spinner, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (self->search_spinner, "pdf-search-spinner");
  gtk_box_append (GTK_BOX (field), self->search_spinner);
  self->search_count = gtk_label_new (NULL);
  gtk_widget_add_css_class (self->search_count, "pdf-search-count");
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->search_count), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  _("Results"), -1);
  gtk_box_append (GTK_BOX (field), self->search_count);
  /* the field with its count: on a wide window no wider than a phone's, in the middle between ← and the arrows,
   * which stay where they are (vibeos-search.h) */
  gtk_box_append (GTK_BOX (box), vibeos_search_clamp_new (field));
  self->search_up = icon_button ("pdf-up-symbolic", _("Previous result"), G_CALLBACK (on_search_up), self);
  self->search_down = icon_button ("pdf-down-symbolic", _("Next result"), G_CALLBACK (on_search_down), self);
  gtk_widget_add_css_class (self->search_down, "vibeos-top-bar-end");
  gtk_box_append (GTK_BOX (box), self->search_up);
  gtk_box_append (GTK_BOX (box), self->search_down);
  return box;
}

static void
pdf_reader_map (GtkWidget *widget)
{
  GTK_WIDGET_CLASS (pdf_reader_parent_class)->map (widget);
  update_inhibit (PDF_READER (widget));
}

static void
pdf_reader_unmap (GtkWidget *widget)
{
  PdfReader *self = PDF_READER (widget);

  GTK_WIDGET_CLASS (pdf_reader_parent_class)->unmap (widget);
  update_inhibit (self);
}

static void
pdf_reader_dispose (GObject *object)
{
  PdfReader *self = PDF_READER (object);

  if (self->doc)
    {
      pdf_reader_keep_place (self);
      if (self->immersive && self->shell->window)
        gtk_window_unfullscreen (self->shell->window);
    }
  if (self->inhibit && self->shell->app)
    gtk_application_uninhibit (self->shell->app, self->inhibit);
  self->inhibit = 0;
  if (self->search_cancel)
    g_cancellable_cancel (self->search_cancel);
  g_clear_object (&self->search_cancel);
  g_clear_pointer (&self->results, g_ptr_array_unref);
  g_clear_handle_id (&self->search_timeout, g_source_remove);
  g_clear_handle_id (&self->save_timeout, g_source_remove);
  g_clear_handle_id (&self->pill_timeout, g_source_remove);
  /* (a notice still showing goes by itself: its Leave asks the shell for the document read then) */
  g_clear_handle_id (&self->notice_timeout, g_source_remove);
  g_clear_signal_handler (&self->layout_changed, self->shell->layout);
  g_clear_signal_handler (&self->theme_changed, vibeos_theme_get_default ());
  if (self->shell->settings)
    g_clear_signal_handler (&self->settings_changed, self->shell->settings);
  /* the probe is the overlay's */
  self->probe = NULL;
  g_clear_pointer (&self->overlay, gtk_widget_unparent);
  g_clear_object (&self->doc);
  G_OBJECT_CLASS (pdf_reader_parent_class)->dispose (object);
}

static void
pdf_reader_finalize (GObject *object)
{
  PdfReader *self = PDF_READER (object);

  g_free (self->uri);
  g_free (self->name);
  g_free (self->query);
  G_OBJECT_CLASS (pdf_reader_parent_class)->finalize (object);
}

static void
pdf_reader_class_init (PdfReaderClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);
  const struct {
    guint key;
    GdkModifierType mods;
    const char *what;
  } keys[] = {
    { GDK_KEY_f, GDK_CONTROL_MASK, "search" },
    { GDK_KEY_F3, 0, "next" },
    { GDK_KEY_g, GDK_CONTROL_MASK, "next" },
    { GDK_KEY_F3, GDK_SHIFT_MASK, "previous" },
    { GDK_KEY_g, GDK_CONTROL_MASK | GDK_SHIFT_MASK, "previous" },
    { GDK_KEY_l, GDK_CONTROL_MASK, "go" },
    { GDK_KEY_d, GDK_CONTROL_MASK, "bookmark" },
    { GDK_KEY_F11, 0, "full" },
    { GDK_KEY_t, GDK_CONTROL_MASK, "contents" },
    { GDK_KEY_Escape, 0, "back" },
    { GDK_KEY_Back, 0, "back" },
    { GDK_KEY_Left, GDK_ALT_MASK, "back" },
  };

  object_class->dispose = pdf_reader_dispose;
  object_class->finalize = pdf_reader_finalize;
  widget_class->map = pdf_reader_map;
  widget_class->unmap = pdf_reader_unmap;
  gtk_widget_class_set_layout_manager_type (widget_class, GTK_TYPE_BIN_LAYOUT);
  gtk_widget_class_set_css_name (widget_class, "pdf-reader");
  for (guint i = 0; i < G_N_ELEMENTS (keys); i++)
    gtk_widget_class_add_binding (widget_class, keys[i].key, keys[i].mods, shortcut, "s", keys[i].what);
}

static void
pdf_reader_init (PdfReader *self)
{
  self->hit_page = self->hit_index = -1;
}

GtkWidget *
pdf_reader_new (PdfShell *shell, PdfDoc *doc, const char *uri, const char *name, const PdfPlace *place)
{
  PdfReader *self = g_object_new (PDF_TYPE_READER, NULL);
  GtkWidget *bar_box, *chip_label, *search;
  g_autofree char *title = NULL;
  const char *doc_title = pdf_doc_get_metadata (doc, PDF_META_TITLE);

  self->shell = shell;
  self->doc = g_object_ref (doc);
  self->uri = g_strdup (uri);
  self->name = g_strdup (name);

  self->overlay = gtk_overlay_new ();
  gtk_widget_set_parent (self->overlay, GTK_WIDGET (self));
  self->row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_overlay_set_child (GTK_OVERLAY (self->overlay), self->row);

  /* a tablet on its side: the contents beside the pages */
  self->pane = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (self->pane, "pdf-pane");
  gtk_widget_set_size_request (self->pane, PANE_WIDTH, -1);
  gtk_widget_set_visible (self->pane, FALSE);
  gtk_box_append (GTK_BOX (self->row), self->pane);

  self->area = gtk_overlay_new ();
  gtk_widget_set_hexpand (self->area, TRUE);
  gtk_box_append (GTK_BOX (self->row), self->area);
  self->view = PDF_VIEW (pdf_view_new ());
  gtk_overlay_set_child (GTK_OVERLAY (self->area), GTK_WIDGET (self->view));
  g_signal_connect (self->view, "page-changed", G_CALLBACK (on_page_changed), self);
  g_signal_connect (self->view, "settled", G_CALLBACK (on_settled), self);
  g_signal_connect (self->view, "tapped", G_CALLBACK (on_tapped), self);
  g_signal_connect (self->view, "link", G_CALLBACK (on_link), self);
  g_signal_connect (self->view, "relaid-out", G_CALLBACK (on_relaid_out), self);

  /* the bar over the pages, and the search in its place */
  title = g_strdup (doc_title && *doc_title ? doc_title : name);
  self->bar = VIBEOS_TOP_BAR (vibeos_top_bar_new (title));
  vibeos_top_bar_set_back (self->bar, TRUE);
  g_signal_connect (self->bar, "back", G_CALLBACK (on_bar_back), self);
  {
    GtkWidget *button = vibeos_top_bar_add_action (self->bar, "pdf-search-symbolic");

    gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Search"), -1);
    g_signal_connect_swapped (button, "clicked", G_CALLBACK (open_search), self);
    gtk_widget_set_visible (button, !pdf_doc_is_pictures (doc));
    self->contents_button = vibeos_top_bar_add_action (self->bar, "pdf-contents-symbolic");
    gtk_accessible_update_property (GTK_ACCESSIBLE (self->contents_button), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                    _("Contents and bookmarks"), -1);
    g_signal_connect_swapped (self->contents_button, "clicked", G_CALLBACK (pdf_reader_show_contents), self);
    self->bookmark_button = vibeos_top_bar_add_action (self->bar, "pdf-bookmark-symbolic");
    g_signal_connect (self->bookmark_button, "clicked", G_CALLBACK (on_bookmark), self);
    button = vibeos_top_bar_add_action (self->bar, "vibeos-more-symbolic");
    gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("More options"), -1);
    g_signal_connect (button, "clicked", G_CALLBACK (on_more), self);
  }
  self->bar_stack = gtk_stack_new ();
  gtk_stack_set_transition_type (GTK_STACK (self->bar_stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
  gtk_stack_add_named (GTK_STACK (self->bar_stack), GTK_WIDGET (self->bar), "bar");
  search = search_bar_new (self);
  gtk_stack_add_named (GTK_STACK (self->bar_stack), search, "search");
  bar_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (bar_box, "pdf-bar");
  gtk_box_append (GTK_BOX (bar_box), self->bar_stack);
  self->bars = gtk_revealer_new ();
  gtk_revealer_set_transition_type (GTK_REVEALER (self->bars), GTK_REVEALER_TRANSITION_TYPE_SLIDE_DOWN);
  gtk_revealer_set_transition_duration (GTK_REVEALER (self->bars), 180);
  gtk_revealer_set_reveal_child (GTK_REVEALER (self->bars), TRUE);
  gtk_revealer_set_child (GTK_REVEALER (self->bars), bar_box);
  gtk_widget_set_valign (self->bars, GTK_ALIGN_START);
  gtk_overlay_add_overlay (GTK_OVERLAY (self->area), self->bars);

  /* the page, at the bottom */
  self->pill = gtk_label_new (NULL);
  gtk_widget_add_css_class (self->pill, "pdf-pill");
  gtk_widget_set_halign (self->pill, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (self->pill, GTK_ALIGN_END);
  gtk_widget_set_can_target (self->pill, FALSE);
  gtk_accessible_update_state (GTK_ACCESSIBLE (self->pill), GTK_ACCESSIBLE_STATE_HIDDEN, TRUE, -1);
  gtk_overlay_add_overlay (GTK_OVERLAY (self->area), self->pill);

  /* after a link: back to where it was */
  chip_label = gtk_label_new (NULL);
  self->chip = vibeos_pressable_new (chip_label);
  gtk_widget_add_css_class (self->chip, "vibeos-chip");
  gtk_widget_add_css_class (self->chip, "pdf-chip");
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (self->chip), VIBEOS_RIPPLE_BOUNDED, 8);
  gtk_widget_set_halign (self->chip, GTK_ALIGN_START);
  gtk_widget_set_valign (self->chip, GTK_ALIGN_END);
  gtk_widget_set_visible (self->chip, FALSE);
  g_signal_connect (self->chip, "clicked", G_CALLBACK (on_chip), self);
  gtk_overlay_add_overlay (GTK_OVERLAY (self->area), self->chip);

  /* full screen has no bar: a Back button no one sees, for the shell's back gesture (as the Terminal has) */
  self->probe = gtk_button_new ();
  gtk_widget_add_css_class (self->probe, "pdf-back-probe");
  gtk_widget_set_focusable (self->probe, FALSE);
  gtk_widget_set_can_target (self->probe, FALSE);
  gtk_widget_set_halign (self->probe, GTK_ALIGN_START);
  gtk_widget_set_valign (self->probe, GTK_ALIGN_START);
  /* TRANSLATORS: the shell's back gesture clicks the showing button named "Back" */
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->probe), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Back"), -1);
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->probe), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
                                  _("Exit full screen"), -1);
  gtk_widget_set_visible (self->probe, FALSE);
  g_signal_connect (self->probe, "clicked", G_CALLBACK (on_probe), self);
  gtk_overlay_add_overlay (GTK_OVERLAY (self->overlay), self->probe);

  if (shell->settings)
    self->settings_changed = g_signal_connect (shell->settings, "changed", G_CALLBACK (on_settings), self);
  self->layout_changed = g_signal_connect (shell->layout, "changed", G_CALLBACK (on_layout_changed), self);
  self->theme_changed = g_signal_connect (vibeos_theme_get_default (), "changed", G_CALLBACK (on_theme), self);
  update_colors (self);
  update_layout (self);
  update_text (self);
  pdf_view_set_doc (self->view, doc, place);
  update_pill (self);
  update_bookmark (self);
  update_count (self);
  return GTK_WIDGET (self);
}

PdfView *
pdf_reader_get_view (PdfReader *self)
{
  return self->view;
}

const char *
pdf_reader_get_uri (PdfReader *self)
{
  return self->uri;
}
