/* The app on a headless weston (run-ui.sh) of one size, PDF_TEST_NAME's: a phone or a tablet, upright or on its side.
 *
 * Files opened as Files opens them: one with a password (a wrong one first), two without. A document's first page
 * drawn, what screen readers are told of it, a page on with the keys' step; the search; dark pages, their colours
 * turned round; the contents (a sheet on a phone, a pane beside the pages on a tablet on its side); a link followed;
 * the view made narrower and wider again (the same page and line kept, as a turn keeps them); two pages side by side
 * where the window is wide; Settings; the library afterwards, with the files read, their covers and the PDF in
 * Download. A book (EPUB, in Ukrainian): laid out to the window, a larger text laying it out again on the same words,
 * the Text sheet, the place kept when it is opened again; a Hebrew FictionBook, right to left. With PDF_TEST_SHOTS=DIR,
 * a picture of each at the screen's size: NAME-library.png, NAME-page.png, NAME-search.png, NAME-dark.png,
 * NAME-contents.png, NAME-settings.png, NAME-book.png, NAME-book-larger.png, NAME-text-sheet.png,
 * NAME-book-hebrew.png, NAME-library-books.png. */
#include <glib/gstdio.h>
#include <gtk/gtk.h>
#include <math.h>
#include <vibeos.h>

#include "../src/pdf-library.h"
#include "../src/pdf-reader.h"
#include "../src/pdf-window.h"

static PdfShell *shell;
static const char *name, *dir;

static void
pump (guint ms)
{
  gint64 end = g_get_monotonic_time () + ms * 1000;

  while (g_get_monotonic_time () < end)
    {
      g_main_context_iteration (NULL, FALSE);
      g_usleep (2000);
    }
  while (g_main_context_iteration (NULL, FALSE))
    ;
}

static gboolean
wait_for (gboolean (*done) (gpointer), gpointer data, guint ms)
{
  gint64 end = g_get_monotonic_time () + ms * 1000;

  while (g_get_monotonic_time () < end)
    {
      if (done (data))
        return TRUE;
      g_main_context_iteration (NULL, FALSE);
      g_usleep (2000);
    }
  return done (data);
}

/* the window drawn as the screen would show it, at its scale */
static GdkTexture *
picture (void)
{
  GtkWidget *window = GTK_WIDGET (shell->window);
  int w = gtk_widget_get_width (window), h = gtk_widget_get_height (window);
  double scale = vibeos_device_scale (window);
  GdkPaintable *paintable = gtk_widget_paintable_new (window);
  GtkSnapshot *snapshot = gtk_snapshot_new ();
  GskRenderNode *node;
  GdkTexture *texture;

  gtk_snapshot_scale (snapshot, scale, scale);
  gdk_paintable_snapshot (paintable, snapshot, w, h);
  node = gtk_snapshot_free_to_node (snapshot);
  g_assert_nonnull (node);
  texture = gsk_renderer_render_texture (gtk_native_get_renderer (GTK_NATIVE (window)), node,
                                         &GRAPHENE_RECT_INIT (0, 0, round (w * scale), round (h * scale)));
  gsk_render_node_unref (node);
  g_object_unref (paintable);
  return texture;
}

static void
shot (const char *what)
{
  const char *shots = g_getenv ("PDF_TEST_SHOTS");
  g_autoptr (GdkTexture) texture = NULL;
  g_autofree char *file = NULL, *path = NULL;

  if (!shots || !*shots)
    return;
  pump (400);
  texture = picture ();
  file = g_strdup_printf ("%s-%s.png", name, what);
  path = g_build_filename (shots, file, NULL);
  g_assert_true (gdk_texture_save_to_png (texture, path));
  g_print ("# %s: %dx%d\n", path, gdk_texture_get_width (texture), gdk_texture_get_height (texture));
}

/* a pixel of the window's picture, at (x, y) dp: its brightness, 0 to 255 */
static int
brightness_at (double x, double y)
{
  g_autoptr (GdkTexture) texture = picture ();
  double scale = vibeos_device_scale (GTK_WIDGET (shell->window));
  int w = gdk_texture_get_width (texture), h = gdk_texture_get_height (texture);
  g_autofree guchar *data = g_malloc ((gsize) w * h * 4);
  guchar *p;

  gdk_texture_download (texture, data, (gsize) w * 4);
  p = data + ((gsize) (int) (y * scale) * w + (int) (x * scale)) * 4;
  return (p[0] + p[1] + p[2]) / 3;
}

static GtkWidget *
find (GtkWidget *root, GType type)
{
  if (G_TYPE_CHECK_INSTANCE_TYPE (root, type) && gtk_widget_get_visible (root))
    return root;
  for (GtkWidget *child = gtk_widget_get_first_child (root); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = find (child, type);

      if (found)
        return found;
    }
  return NULL;
}

static gboolean
reader_shown (gpointer data)
{
  GtkWidget *top = vibeos_page_stack_get_top (shell->pages);

  return PDF_IS_READER (top) && !vibeos_page_stack_is_animating (shell->pages)
         && pdf_view_is_ready (pdf_reader_get_view (PDF_READER (top)));
}

static gboolean
dialog_shown (gpointer data)
{
  return find (GTK_WIDGET (shell->window), VIBEOS_TYPE_DIALOG) != NULL;
}

static gboolean
view_ready (gpointer data)
{
  return pdf_view_is_ready (data);
}

static gboolean
library_shown (gpointer data)
{
  gboolean done = FALSE;

  pdf_library_count_found (PDF_LIBRARY (shell->library), &done);
  return done && vibeos_page_stack_get_depth (shell->pages) == 1 && !vibeos_page_stack_is_animating (shell->pages);
}

static gboolean
search_done (gpointer data)
{
  return pdf_reader_search_done (data);
}

static PdfReader *
reader (void)
{
  GtkWidget *top = vibeos_page_stack_get_top (shell->pages);

  g_assert_true (PDF_IS_READER (top));
  return PDF_READER (top);
}

static void
open_path (const char *path)
{
  g_autoptr (GFile) file = g_file_new_for_path (path);

  pdf_shell_open (shell, file);
}

static char *
fixture (const char *file)
{
  return g_build_filename (dir, file, NULL);
}

static void
check_label (GtkWidget *widget, const char *expected)
{
  char *wrong = gtk_test_accessible_check_property (GTK_ACCESSIBLE (widget), GTK_ACCESSIBLE_PROPERTY_LABEL, expected);

  if (wrong)
    g_error ("the label is %s, not %s", wrong, expected);
}

static void
back_to_library (void)
{
  g_assert_true (pdf_reader_back (reader ()));
  g_assert_true (wait_for (library_shown, NULL, 8000));
}

static void
test_password (void)
{
  g_autofree char *locked = fixture ("locked.pdf");
  g_autofree char *copy = g_build_filename (g_get_home_dir (), "Documents", "Locked report.pdf", NULL);
  g_autofree char *bytes = NULL;
  gsize length;
  GtkWidget *dialog, *entry;

  g_assert_true (g_file_get_contents (locked, &bytes, &length, NULL));
  g_assert_true (g_file_set_contents (copy, bytes, length, NULL));
  open_path (copy);
  g_assert_true (wait_for (dialog_shown, NULL, 5000));
  /* a wrong one: asked again */
  dialog = find (GTK_WIDGET (shell->window), VIBEOS_TYPE_DIALOG);
  entry = g_object_get_data (G_OBJECT (dialog), "pdf-entry");
  gtk_editable_set_text (GTK_EDITABLE (entry), "nope");
  vibeos_dialog_respond (VIBEOS_DIALOG (dialog), VIBEOS_RESPONSE_OK);
  pump (600);
  g_assert_true (wait_for (dialog_shown, NULL, 5000));
  dialog = find (GTK_WIDGET (shell->window), VIBEOS_TYPE_DIALOG);
  entry = g_object_get_data (G_OBJECT (dialog), "pdf-entry");
  gtk_editable_set_text (GTK_EDITABLE (entry), "secret");
  vibeos_dialog_respond (VIBEOS_DIALOG (dialog), VIBEOS_RESPONSE_OK);
  g_assert_true (wait_for (reader_shown, NULL, 8000));
  g_assert_true (pdf_doc_is_locked (pdf_view_get_doc (pdf_reader_get_view (reader ()))));
  back_to_library ();
  /* listed, as protected, without a cover */
  {
    g_autoptr (GFile) file = g_file_new_for_path (copy);
    g_autofree char *uri = g_file_get_uri (file);
    PdfRecentItem *item = pdf_recent_find (shell->recent, uri);
    g_autofree char *cover = pdf_shell_cover_path (shell, uri);

    g_assert_nonnull (item);
    g_assert_true (item->locked);
    g_assert_null (cover);
  }
}

static void
test_read (void)
{
  g_autofree char *sample = fixture ("sample.pdf");
  g_autofree char *notes = g_build_filename (g_get_home_dir (), "Documents", "Night sky notes.pdf", NULL);
  g_autofree char *bytes = NULL;
  gsize length;
  PdfView *view;
  PdfPlace place, after;

  /* one read and left on its third page */
  g_assert_true (g_file_get_contents (sample, &bytes, &length, NULL));
  g_assert_true (g_file_set_contents (notes, bytes, length, NULL));
  open_path (notes);
  g_assert_true (wait_for (reader_shown, NULL, 8000));
  pdf_view_go_to (pdf_reader_get_view (reader ()), 2, -1);
  pump (300);
  back_to_library ();

  /* the guide: its first page, what a screen reader hears of it */
  open_path (sample);
  g_assert_true (wait_for (reader_shown, NULL, 8000));
  view = pdf_reader_get_view (reader ());
  g_assert_true (gtk_widget_get_focusable (GTK_WIDGET (view)));
  g_assert_true (gtk_accessible_get_accessible_role (GTK_ACCESSIBLE (view)) == GTK_ACCESSIBLE_ROLE_DOCUMENT);
  check_label (GTK_WIDGET (view), "Page i (1 of 5)");
  g_assert_cmpint (pdf_view_get_page (view), ==, 0);
  shot ("page");

  /* a page on, as Page Down does it */
  pdf_view_step (view, 1);
  g_assert_true (wait_for (view_ready, view, 5000));
  pump (400);
  g_assert_cmpint (pdf_view_get_page (view), ==, 1);
  check_label (GTK_WIDGET (view), "Page 1 (2 of 5)");

  /* the search: Polaris three times, the first shown */
  pdf_reader_search (reader (), "polaris");
  g_assert_true (wait_for (search_done, reader (), 8000));
  g_assert_cmpint (pdf_reader_count_hits (reader ()), ==, 3);
  g_assert_true (wait_for (view_ready, view, 5000));
  shot ("search");
  g_assert_true (pdf_reader_back (reader ()));   /* the search closes first */
  g_assert_true (PDF_IS_READER (vibeos_page_stack_get_top (shell->pages)));

  /* full screen: the way out said the first time for a document, and gone when back ends full screen */
  pdf_reader_set_immersive (reader (), TRUE);
  pump (400);
  g_assert_true (gtk_widget_get_visible (shell->snackbar));
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (find (shell->snackbar, GTK_TYPE_LABEL))), ==,
                   "Full screen. Swipe in from the side to leave.");
  g_assert_true (pdf_reader_back (reader ()));   /* the first back leaves full screen, and only that */
  g_assert_true (PDF_IS_READER (vibeos_page_stack_get_top (shell->pages)));
  g_assert_false (pdf_reader_get_immersive (reader ()));
  pump (400);
  g_assert_false (gtk_widget_get_visible (shell->snackbar));
  pdf_reader_set_immersive (reader (), TRUE);
  pump (400);
  g_assert_false (gtk_widget_get_visible (shell->snackbar));
  pdf_reader_set_immersive (reader (), FALSE);
  pump (300);

  /* dark pages: a margin of the page white before, dark after */
  pdf_view_go_to (view, 1, -1);
  g_assert_true (wait_for (view_ready, view, 5000));
  pump (300);
  {
    graphene_point_t p;
    int before, now;

    pdf_view_get_place (view, &place);
    /* a point in the page's left margin, a third down the window */
    g_assert_true (gtk_widget_compute_point (GTK_WIDGET (view), GTK_WIDGET (shell->window),
                                             &GRAPHENE_POINT_INIT (6, gtk_widget_get_height (GTK_WIDGET (view)) / 3.0),
                                             &p));
    before = brightness_at (p.x, p.y);
    g_settings_set_string (shell->settings, "page-colors", "dark");
    pump (300);
    now = brightness_at (p.x, p.y);
    /* white paper, then a dark grey */
    g_assert_cmpint (before, >, 230);
    g_assert_cmpint (now, <, 60);
    shot ("dark");
    g_settings_set_string (shell->settings, "page-colors", "original");
  }

  /* the contents: a sheet on a phone, a pane beside the pages on a tablet on its side */
  pdf_reader_show_contents (reader ());
  pump (500);
  g_assert_cmpint (pdf_reader_contents_docked (reader ()), ==, g_str_equal (name, "tablet-sideways"));
  shot ("contents");
  if (pdf_reader_contents_docked (reader ()))
    pdf_reader_show_contents (reader ());
  else
    {
      GtkWidget *sheet = find (GTK_WIDGET (shell->window), VIBEOS_TYPE_SHEET);

      g_assert_nonnull (sheet);
      vibeos_sheet_close (VIBEOS_SHEET (sheet));
    }
  pump (500);

  /* a link within the document: its page */
  {
    PdfLink link = { 72, 600, 300, 16, 3, 226, NULL };

    pdf_view_go_to (view, 0, -1);
    pump (200);
    g_signal_emit_by_name (view, "link", &link);
    pump (300);
    g_assert_cmpint (pdf_view_get_page (view), ==, 3);
  }

  /* the view narrower (a turn, a pane opening), then as wide again: the same page and line */
  pdf_view_go_to (view, 2, 300);
  g_assert_true (wait_for (view_ready, view, 5000));
  pdf_view_get_place (view, &place);
  gtk_widget_set_margin_end (GTK_WIDGET (view), gtk_widget_get_width (GTK_WIDGET (view)) / 3);
  pump (300);
  pdf_view_get_place (view, &after);
  g_assert_cmpint (after.page, ==, place.page);
  g_assert_cmpfloat (fabs (after.y - place.y), <, 0.01);
  gtk_widget_set_margin_end (GTK_WIDGET (view), 0);
  pump (300);
  pdf_view_get_place (view, &after);
  g_assert_cmpint (after.page, ==, place.page);
  g_assert_cmpfloat (fabs (after.y - place.y), <, 0.01);

  /* two pages side by side where the window is wide and on its side */
  g_assert_cmpint (pdf_view_get_spreads (view), ==, g_str_equal (name, "tablet-sideways"));

  /* Settings */
  pdf_shell_open_settings (shell);
  pump (600);
  shot ("settings");
  g_assert_true (vibeos_page_stack_pop (shell->pages));
  pump (600);

  back_to_library ();
}

/* every shown widget under `root` with the class `css_class` */
static void
find_all_class (GtkWidget *root, const char *css_class, GPtrArray *found)
{
  if (!gtk_widget_get_mapped (root))
    return;
  if (gtk_widget_has_css_class (root, css_class))
    g_ptr_array_add (found, root);
  for (GtkWidget *child = gtk_widget_get_first_child (root); child; child = gtk_widget_get_next_sibling (child))
    find_all_class (child, css_class, found);
}

static void
test_library (void)
{
  GPtrArray *items = pdf_recent_items (shell->recent);
  gboolean done = FALSE;

  g_assert_true (wait_for (library_shown, NULL, 8000));
  g_assert_cmpuint (items->len, ==, 3);
  /* the last read first, the notes where they were left */
  g_assert_true (g_str_has_suffix (((PdfRecentItem *) items->pdata[0])->uri, "sample.pdf"));
  /* (side by side, the second and third pages are a spread: the place is its first) */
  g_assert_cmpint (((PdfRecentItem *) items->pdata[1])->page, ==, g_str_equal (name, "tablet-sideways") ? 1 : 2);
  /* the guide in Download */
  g_assert_cmpuint (pdf_library_count_found (PDF_LIBRARY (shell->library), &done), >=, 3);
  g_assert_true (done);
  /* a wide window's tiles (the two read before the last): each ✕ over its cover the standard 48 dp touch size,
   * and inside the cover */
  {
    g_autoptr (GPtrArray) removes = g_ptr_array_new ();
    gboolean wide = vibeos_layout_get_width_class (shell->layout) != VIBEOS_WIDTH_COMPACT;

    find_all_class (GTK_WIDGET (shell->window), "pdf-tile-remove", removes);
    g_assert_cmpuint (removes->len, ==, wide ? 2 : 0);
    for (guint i = 0; i < removes->len; i++)
      {
        GtkWidget *remove = removes->pdata[i], *cover = gtk_widget_get_parent (remove);
        graphene_rect_t r;

        g_assert_cmpint (gtk_widget_get_width (remove), >=, 48);
        g_assert_cmpint (gtk_widget_get_height (remove), >=, 48);
        g_assert_true (GTK_IS_OVERLAY (cover));
        g_assert_true (gtk_widget_compute_bounds (remove, cover, &r));
        g_assert_cmpfloat (r.origin.x, >=, 0);
        g_assert_cmpfloat (r.origin.y, >=, 0);
        g_assert_cmpfloat (r.origin.x + r.size.width, <=, gtk_widget_get_width (cover));
        g_assert_cmpfloat (r.origin.y + r.size.height, <=, gtk_widget_get_height (cover));
      }
  }
  shot ("library");
}

/* a comic book, with dark pages asked for: its pictures keep their colours, and there is no search */
static void
test_comic (void)
{
  g_autofree char *comic = fixture ("comic.cbz");
  PdfView *view;

  g_settings_set_string (shell->settings, "page-colors", "dark");
  open_path (comic);
  g_assert_true (wait_for (reader_shown, NULL, 8000));
  view = pdf_reader_get_view (reader ());
  g_assert_true (pdf_doc_is_pictures (pdf_view_get_doc (view)));
  g_assert_cmpint (pdf_doc_get_n_pages (pdf_view_get_doc (view)), ==, 3);
  g_assert_true (wait_for (view_ready, view, 5000));
  pump (300);
  {
    graphene_point_t p;

    /* the middle of the first page, which is red */
    g_assert_true (gtk_widget_compute_point (GTK_WIDGET (view), GTK_WIDGET (shell->window),
                                             &GRAPHENE_POINT_INIT (gtk_widget_get_width (GTK_WIDGET (view)) / 2.0,
                                                                   gtk_widget_get_height (GTK_WIDGET (view)) / 3.0),
                                             &p));
    g_assert_cmpint (brightness_at (p.x, p.y), >, 70);
  }
  pdf_reader_search (reader (), "anything");
  g_assert_false (pdf_reader_is_searching (reader ()));
  shot ("comic");
  g_settings_set_string (shell->settings, "page-colors", "original");
  back_to_library ();
}

static gboolean
sheet_shown (gpointer data)
{
  return find (GTK_WIDGET (shell->window), VIBEOS_TYPE_SHEET) != NULL && !vibeos_page_stack_is_animating (shell->pages);
}

/* the book laid out again: other pages, drawn */
static gboolean
relaid_out (gpointer data)
{
  PdfView *view = pdf_reader_get_view (reader ());

  return pdf_doc_get_n_pages (pdf_view_get_doc (view)) != GPOINTER_TO_INT (data) && pdf_view_is_ready (view);
}

/* the words at `position` are on the page shown at the top (or the spread) */
static void
assert_shown (PdfView *view, double position)
{
  PdfDoc *doc = pdf_view_get_doc (view);
  PdfPlace place;
  double from, to;
  /* two pages side by side: either of them */
  int shown = pdf_view_get_spreads (view) ? 2 : 1;

  pdf_view_get_place (view, &place);
  from = pdf_doc_position (doc, place.page, 0);
  to = place.page + shown < pdf_doc_get_n_pages (doc) ? pdf_doc_position (doc, place.page + shown, 0) : G_MAXDOUBLE;
  if (position < from - 1e-6 || position >= to)
    g_error ("position %f is not on the page shown, %d (%f to %f)", position, place.page, from, to);
}

static void choose (const char *item);

/* a book: laid out to the window's page; a larger text lays it out again, the same words at the top; the Text sheet;
 * opened again where it was left; a Hebrew book */
static void
test_book (void)
{
  g_autofree char *book = fixture ("book-uk.epub"), *hebrew = fixture ("book-he.fb2");
  PdfView *view;
  PdfDoc *doc;
  PdfPlace place;
  double position, w, h;
  int n;

  open_path (book);
  g_assert_true (wait_for (reader_shown, NULL, 8000));
  view = pdf_reader_get_view (reader ());
  doc = pdf_view_get_doc (view);
  g_assert_true (pdf_doc_is_reflowable (doc));
  n = pdf_doc_get_n_pages (doc);
  g_assert_cmpint (n, >, 3);
  /* a page as wide as the view less its gaps (two side by side on a tablet on its side) */
  pdf_doc_get_page_size (doc, 0, &w, &h);
  g_assert_cmpint (pdf_view_get_spreads (view), ==, g_str_equal (name, "tablet-sideways"));
  if (!pdf_view_get_spreads (view))
    g_assert_cmpfloat (fabs (w - (gtk_widget_get_width (GTK_WIDGET (view)) - 16)), <, 1);
  shot ("book");

  /* the fourth page; then a larger text: more pages, the same words at the top */
  pdf_view_go_to (view, 3, -1);
  g_assert_true (wait_for (view_ready, view, 5000));
  pump (300);
  pdf_view_get_place (view, &place);
  position = pdf_doc_position (doc, place.page, MAX (place.y, 0));
  g_settings_set_int (shell->settings, "text-size", 26);
  g_assert_true (wait_for (relaid_out, GINT_TO_POINTER (n), 15000));
  pump (300);
  g_assert_cmpint (pdf_doc_get_n_pages (doc), >, n);
  assert_shown (view, position);
  shot ("book-larger");

  /* the Text sheet, from the menu */
  choose ("Text size and font");
  g_assert_true (wait_for (sheet_shown, NULL, 3000));
  shot ("text-sheet");
  vibeos_sheet_close (VIBEOS_SHEET (find (GTK_WIDGET (shell->window), VIBEOS_TYPE_SHEET)));
  pump (500);

  /* opened again: where it was left */
  pdf_view_get_place (view, &place);
  position = pdf_doc_position (doc, place.page, MAX (place.y, 0));
  back_to_library ();
  open_path (book);
  g_assert_true (wait_for (reader_shown, NULL, 8000));
  view = pdf_reader_get_view (reader ());
  assert_shown (view, position);
  back_to_library ();
  g_settings_reset (shell->settings, "text-size");

  /* Hebrew, right to left */
  open_path (hebrew);
  g_assert_true (wait_for (reader_shown, NULL, 8000));
  view = pdf_reader_get_view (reader ());
  g_assert_true (pdf_doc_is_reflowable (pdf_view_get_doc (view)));
  /* past its cover, the text */
  pdf_view_go_to (view, 1, -1);
  g_assert_true (wait_for (view_ready, view, 5000));
  shot ("book-hebrew");
  back_to_library ();
  shot ("library-books");
}

/* the pressable (a VibeosPressable, shown) under `root` that holds a label reading `what` or an icon named `what` */
static GtkWidget *
find_pressable (GtkWidget *root, const char *what)
{
  if (VIBEOS_IS_PRESSABLE (root) && gtk_widget_get_mapped (root))
    for (GtkWidget *c = gtk_widget_get_first_child (root); c; c = gtk_widget_get_next_sibling (c))
      if ((GTK_IS_LABEL (c) && !g_strcmp0 (gtk_label_get_text (GTK_LABEL (c)), what))
          || (GTK_IS_IMAGE (c) && !g_strcmp0 (gtk_image_get_icon_name (GTK_IMAGE (c)), what)))
        return root;
  for (GtkWidget *child = gtk_widget_get_first_child (root); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = find_pressable (child, what);

      if (found)
        return found;
    }
  return NULL;
}

static GtkWidget *
find_class (GtkWidget *root, const char *css_class)
{
  if (gtk_widget_has_css_class (root, css_class) && gtk_widget_get_mapped (root))
    return root;
  for (GtkWidget *child = gtk_widget_get_first_child (root); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = find_class (child, css_class);

      if (found)
        return found;
    }
  return NULL;
}

static gboolean
menu_shown (gpointer data)
{
  return find (GTK_WIDGET (shell->window), VIBEOS_TYPE_MENU) != NULL;
}

static gboolean
menu_gone (gpointer data)
{
  return !menu_shown (data) && !vibeos_page_stack_is_animating (shell->pages);
}

static gboolean
pushed (gpointer data)
{
  return vibeos_page_stack_get_depth (shell->pages) == GPOINTER_TO_UINT (data)
         && !vibeos_page_stack_is_animating (shell->pages);
}

static gboolean
text_shown (gpointer data)
{
  GtkWidget *label = find_class (vibeos_page_stack_get_top (shell->pages), "pdf-text");

  return label && *gtk_label_get_text (GTK_LABEL (label));
}

/* the ⋮ of the page on top pressed (as Space or Enter presses it), and its menu's row `item` */
static void
choose (const char *item)
{
  GtkWidget *more = find_pressable (vibeos_page_stack_get_top (shell->pages), "vibeos-more-symbolic"), *row;

  g_assert_nonnull (more);
  g_assert_true (gtk_widget_activate (more));
  g_assert_true (wait_for (menu_shown, NULL, 3000));
  row = find_pressable (find (GTK_WIDGET (shell->window), VIBEOS_TYPE_MENU), item);
  if (!row)
    g_error ("no row \"%s\" in the menu", item);
  g_assert_true (gtk_widget_activate (row));
  g_assert_true (wait_for (menu_gone, NULL, 3000));
}

/* the menus as a finger uses them: the library's ⋮ and Settings; a document's ⋮, Go to page, and Text view, its text
 * there (no character a font cannot draw) and not selectable, so that a swipe on it scrolls (a selectable label takes
 * a touch from the scroll view as it lands); back to the library */
static void
test_menus (void)
{
  g_autofree char *sample = fixture ("sample.pdf");
  GtkWidget *dialog, *label;
  guint depth = vibeos_page_stack_get_depth (shell->pages);

  choose ("Settings");
  g_assert_true (wait_for (pushed, GUINT_TO_POINTER (depth + 1), 3000));
  vibeos_page_stack_pop (shell->pages);
  g_assert_true (wait_for (library_shown, NULL, 3000));
  open_path (sample);
  g_assert_true (wait_for (reader_shown, NULL, 8000));
  depth = vibeos_page_stack_get_depth (shell->pages);
  choose ("Go to page");
  g_assert_true (wait_for (dialog_shown, NULL, 3000));
  dialog = find (GTK_WIDGET (shell->window), VIBEOS_TYPE_DIALOG);
  vibeos_dialog_respond (VIBEOS_DIALOG (dialog), VIBEOS_RESPONSE_CANCEL);
  pump (600);
  choose ("Text view");
  g_assert_true (wait_for (pushed, GUINT_TO_POINTER (depth + 1), 3000));
  g_assert_true (wait_for (text_shown, NULL, 8000));
  label = find_class (vibeos_page_stack_get_top (shell->pages), "pdf-text");
  g_assert_false (gtk_label_get_selectable (GTK_LABEL (label)));
  for (const char *p = gtk_label_get_text (GTK_LABEL (label)); *p; p = g_utf8_next_char (p))
    {
      gunichar c = g_utf8_get_char (p);

      g_assert_true (c == '\n' || c == '\t' || (c >= 0x20 && !(c >= 0x7F && c <= 0x9F) && c != 0xFFFE));
    }
  shot ("text");
  vibeos_page_stack_pop (shell->pages);
  g_assert_true (wait_for (reader_shown, NULL, 3000));
  back_to_library ();
}

int
main (int argc, char **argv)
{
  GtkApplication *app;

  name = g_getenv ("PDF_TEST_NAME");
  dir = g_getenv ("PDF_TEST_DIR");
  if (!name || !dir)
    {
      g_printerr ("test-ui runs from run-ui.sh\n");
      return 77;
    }
  if (!gtk_init_check ())
    {
      g_printerr ("test-ui: no display\n");
      return 77;
    }
  g_test_init (&argc, &argv, NULL);
#if !GTK_CHECK_VERSION (4, 20, 0)
  /* GTK before 4.20 has no @media rules: libvibeos's High contrast ones are a warning there, not the test's failure */
  g_log_set_always_fatal (G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL);
#endif
  vibeos_init_full (VIBEOS_INIT_SCALED_TEXT);
  vibeos_css_load_resource ("/vibeos/Documents/style.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  gtk_icon_theme_add_resource_path (gtk_icon_theme_get_for_display (gdk_display_get_default ()), "/vibeos/Documents/icons");
  app = gtk_application_new ("vibeos.DocumentsTest", G_APPLICATION_NON_UNIQUE);
  g_assert_true (g_application_register (G_APPLICATION (app), NULL, NULL));
  shell = pdf_window_new (app);
  g_assert_nonnull (shell->settings);
  /* the pages as they are, whatever the test display's theme */
  g_settings_set_string (shell->settings, "page-colors", "original");
  gtk_window_present (shell->window);
  pump (800);
  g_test_add_func ("/ui/password", test_password);
  g_test_add_func ("/ui/read", test_read);
  g_test_add_func ("/ui/library", test_library);
  g_test_add_func ("/ui/comic", test_comic);
  g_test_add_func ("/ui/menus", test_menus);
  g_test_add_func ("/ui/book", test_book);
  return g_test_run ();
}
