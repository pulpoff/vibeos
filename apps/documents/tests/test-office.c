/* OpenDocument files (pdf-odf.c) and the old Word and Excel ones (pdf-msole.c, catdoc's tools) on the files
 * tests/make-books.py writes and copies: log.odt (a text: a title, a heading, bold and italic words, a centred
 * paragraph, lists, a table, a footnote, a picture, a link, a page break; a comment, a tracked deletion and hidden
 * words not shown), moons.ods (a sheet ended as LibreOffice ends one, an empty sheet, a sheet of notes), slides.odp (two
 * slides, speaker notes not shown), log.fodt (flat, in Ukrainian, its picture in it), notes.doc and moons.xls
 * (LibreOffice made them, tests/books/SOURCES). The page each becomes, then the engine on it: laid out, its text,
 * where its pages break, its picture drawn. Without catdoc installed, its tests are skipped but one: a .doc is then
 * not opened. */
#include <glib/gstdio.h>
#include <string.h>

#include "../src/pdf-engine.h"
#include "../src/pdf-msole.h"
#include "../src/pdf-odf.h"
#include "../src/pdf-search.h"
#include "../src/pdf-style.h"

#define PAGE_WIDTH 360
#define PAGE_HEIGHT 600

static const char *dir;

static char *
fixture (const char *name)
{
  return g_build_filename (dir, name, NULL);
}

static PdfEngine *
open_book (const char *name)
{
  g_autofree char *path = fixture (name);
  PdfEngineStatus status = PDF_ENGINE_FAILED;
  PdfEngine *engine = pdf_engine_open (path, NULL, &status);
  PdfTextStyle style = { .size = 18, .margins = PDF_MARGINS_NORMAL, .spacing = PDF_SPACING_NORMAL, .justify = TRUE,
                         .hyphenate = TRUE };
  g_autofree char *css = pdf_style_css (&style);
  PdfReflow reflow = { PAGE_WIDTH, PAGE_HEIGHT, 18, css };

  if (status != PDF_ENGINE_OK)
    g_error ("%s: status %d", name, status);
  g_assert_true (pdf_engine_is_reflowable (engine));
  pdf_engine_layout (engine, &reflow);
  return engine;
}

static int
find_page (PdfEngine *engine, const char *words)
{
  g_autoptr (PdfQuery) query = pdf_query_new (words);

  for (int page = 0; page < pdf_engine_n_pages (engine); page++)
    {
      gsize length = 0;
      g_autofree gunichar *chars = pdf_engine_page_chars (engine, page, &length);
      g_autoptr (GArray) found = chars ? pdf_search_find (query, chars, length) : NULL;

      if (found && found->len > 0)
        return page;
    }
  return -1;
}

static PdfOdf *
read_odf (const char *name)
{
  g_autofree char *path = fixture (name);
  g_autoptr (GError) error = NULL;
  PdfOdf *odf = pdf_odf_read (path, &error);

  g_assert_no_error (error);
  g_assert_nonnull (odf);
  return odf;
}

static const char *
html_of (PdfOdf *odf)
{
  return g_bytes_get_data (odf->html, NULL);
}

static guint
count (const char *text, const char *what)
{
  guint n = 0;

  for (const char *p = text; (p = strstr (p, what)); p += strlen (what))
    n++;
  return n;
}

/* pixels of `page` drawn 1:1 that are of (r, g, b), give or take 40 */
static guint
pixels_of (PdfEngine *engine, int page, int r, int g, int b)
{
  double width, height;
  gsize stride = 0;
  g_autoptr (GBytes) pixels = NULL;
  const guint8 *data;
  guint n = 0;

  pdf_engine_page_size (engine, page, &width, &height);
  pixels = pdf_engine_render (engine, page, (int) width, (int) height, 0, 0, (int) width, (int) height, &stride);
  g_assert_nonnull (pixels);
  data = g_bytes_get_data (pixels, NULL);
  for (int y = 0; y < (int) height; y++)
    for (int x = 0; x < (int) width; x++)
      {
        const guint8 *p = data + y * stride + 4 * x;

        n += ABS (p[2] - r) < 40 && ABS (p[1] - g) < 40 && ABS (p[0] - b) < 40;
      }
  return n;
}

/* ---- OpenDocument ------------------------------------------------------------------------------------------------ */

static void
test_text_page (void)
{
  g_autoptr (PdfOdf) odf = read_odf ("log.odt");
  const char *html = html_of (odf);

  g_assert_cmpstr (odf->title, ==, "Lighthouse log");
  g_assert_cmpstr (odf->author, ==, "VibeOS tests");
  g_assert_cmpstr (odf->language, ==, "en");
  g_assert_nonnull (strstr (html, "<html lang=\"en\">"));
  /* the title (a paragraph of the style Title) and the heading: headings, the title's centred and larger */
  g_assert_nonnull (strstr (html, "<h1 style=\"font-weight:bold;font-size:2.33em;text-align:center !important;\">Lighthouse log"));
  g_assert_nonnull (strstr (html, "<h1 style=\"font-weight:bold;font-size:1.52em;\">The first night</h1>"));
  g_assert_nonnull (strstr (html, "<span style=\"font-weight:bold;\">lamp</span>"));
  g_assert_nonnull (strstr (html, "<span style=\"font-style:italic;\">dusk</span>"));
  g_assert_nonnull (strstr (html, "keeper&#160;&#160;wrote"));
  g_assert_nonnull (strstr (html, "<p style=\"text-align:center !important;\">Night one</p>"));
  /* the list numbered at its first level, not at its second */
  g_assert_nonnull (strstr (html, "<ol><li><p>Wind</p>"));
  g_assert_nonnull (strstr (html, "<p>Fog</p>\n<ul><li><p>Thick fog</p>"));
  /* the table, its numbers to the right; the footnote's mark, the note at the end */
  g_assert_nonnull (strstr (html, "<table><tr><td><div>Hour</div>"));
  g_assert_nonnull (strstr (html, "<td style=\"text-align:right;\"><div>5</div>\n</td>"));
  g_assert_nonnull (strstr (html, "<sup><a href=\"#odf-note-1\">1</a></sup>"));
  g_assert_nonnull (strstr (html, "<hr/>\n<div class=\"note\" id=\"odf-note-1\"><p><sup>1</sup>&#160;Every night"));
  /* the picture half the text's width (8.5 of 17 cm), its title no text; the link; the page break */
  g_assert_nonnull (strstr (html, "<img src=\"Pictures/red.png\" style=\"width:50%\"/>"));
  g_assert_true (g_hash_table_contains (odf->files, "Pictures/red.png"));
  g_assert_false (g_hash_table_contains (odf->files, "Thumbnails/thumbnail.png"));
  g_assert_null (strstr (html, "red.png</"));
  g_assert_nonnull (strstr (html, "<a href=\"https://vibeos.top/\">the VibeOS site</a>"));
  g_assert_nonnull (strstr (html, "<div style=\"page-break-after:always\"></div><p>Second page starts here.</p>"));
  /* not shown: the comment, the tracked deletion, the hidden words */
  g_assert_null (strstr (html, "A COMMENT"));
  g_assert_null (strstr (html, "DELETED"));
  g_assert_null (strstr (html, "HIDDEN"));
}

static void
test_text (void)
{
  PdfEngine *engine = open_book ("log.odt");
  g_autofree char *title = pdf_engine_metadata (engine, PDF_META_TITLE);
  g_autoptr (GPtrArray) outline = pdf_engine_outline (engine);
  int lamp = find_page (engine, "the keeper wrote it down"), picture = find_page (engine, "The lamp from the shore");

  g_assert_cmpstr (title, ==, "Lighthouse log");
  g_assert_cmpint (find_page (engine, "Lighthouse log"), ==, 0);
  g_assert_cmpint (lamp, ==, 0);
  g_assert_cmpint (find_page (engine, "Thick fog"), >=, 0);
  g_assert_cmpint (find_page (engine, "23:00"), >=, 0);
  g_assert_cmpint (find_page (engine, "Every night, in ink"), >, lamp);
  /* after the page break, a page of its own */
  g_assert_cmpint (find_page (engine, "Second page starts here"), >, find_page (engine, "the VibeOS site"));
  g_assert_cmpint (find_page (engine, "the VibeOS site"), >=, picture);
  g_assert_cmpint (find_page (engine, "A COMMENT"), ==, -1);
  g_assert_cmpint (find_page (engine, "DELETED"), ==, -1);
  /* the red picture drawn (after its words, on their page or the next): 50% of 360 px less the margins, half as
   * high as wide */
  g_assert_cmpuint (pixels_of (engine, picture, 230, 20, 20)
                    + (picture + 1 < pdf_engine_n_pages (engine) ? pixels_of (engine, picture + 1, 230, 20, 20) : 0),
                    >, 3000);
  /* the headings are the contents */
  g_assert_nonnull (outline);
  g_assert_cmpuint (outline->len, >=, 1);
  pdf_engine_free (engine);
}

static void
test_spreadsheet (void)
{
  g_autoptr (PdfOdf) odf = read_odf ("moons.ods");
  const char *html = html_of (odf);
  PdfEngine *engine;

  /* each sheet with something in it, its name a heading; the repeated rows and columns not spelled out */
  g_assert_nonnull (strstr (html, "<h2>Moons</h2>\n<table><tr><td><div>Planet</div>\n</td><td><div>Moons</div>\n</td></tr>"));
  g_assert_nonnull (strstr (html, "<td style=\"text-align:right;\"><div>95</div>\n</td>"));
  g_assert_null (strstr (html, "<h2>Empty</h2>"));
  g_assert_nonnull (strstr (html, "<h2>Notes</h2>\n<table><tr><td><div>Counted by hand</div>\n</td></tr></table>"));
  g_assert_cmpuint (count (html, "<td"), ==, 9);
  g_assert_cmpuint (strlen (html), <, 4000);
  engine = open_book ("moons.ods");
  g_assert_cmpint (find_page (engine, "Jupiter"), ==, 0);
  g_assert_cmpint (find_page (engine, "Counted by hand"), >=, 0);
  pdf_engine_free (engine);
}

static void
test_presentation (void)
{
  g_autoptr (PdfOdf) odf = read_odf ("slides.odp");
  const char *html = html_of (odf);
  PdfEngine *engine;
  int first, second;

  /* a page each slide, the title a heading; the picture 7 cm of the slide's 24 */
  g_assert_nonnull (strstr (html, "<div class=\"slide\"><h2>Night sky</h2>"));
  g_assert_nonnull (strstr (html, "</div>\n<div style=\"page-break-after:always\"></div><div class=\"slide\"><h2>Polaris</h2>"));
  g_assert_nonnull (strstr (html, "<img src=\"Pictures/blue.png\" style=\"width:29%\"/>"));
  g_assert_null (strstr (html, "SPEAKER NOTE"));
  engine = open_book ("slides.odp");
  first = find_page (engine, "Night sky");
  second = find_page (engine, "Polaris");
  g_assert_cmpint (first, ==, 0);
  g_assert_cmpint (second, >, first);
  g_assert_cmpint (find_page (engine, "SPEAKER NOTE"), ==, -1);
  g_assert_cmpuint (pixels_of (engine, 0, 20, 20, 230), >, 1000);
  pdf_engine_free (engine);
}

static void
test_flat (void)
{
  g_autoptr (PdfOdf) odf = read_odf ("log.fodt");
  const char *html = html_of (odf);
  PdfEngine *engine;

  g_assert_cmpstr (odf->title, ==, "Журнал маяка");
  g_assert_nonnull (strstr (html, "<html lang=\"uk\">"));
  g_assert_nonnull (strstr (html, "<h1>Перша ніч</h1>"));
  g_assert_nonnull (strstr (html, "<span style=\"font-weight:bold;\">ввечері</span>"));
  /* its picture, base64 in the file, a file of the page's */
  g_assert_nonnull (strstr (html, "<img src=\"odf-picture-1\" style=\"width:24%\"/>"));
  g_assert_true (g_hash_table_contains (odf->files, "odf-picture-1"));
  engine = open_book ("log.fodt");
  g_assert_cmpint (find_page (engine, "Ліхтар засвітили"), ==, 0);
  g_assert_cmpuint (pixels_of (engine, 0, 20, 160, 20), >, 500);
  pdf_engine_free (engine);
}

static void
test_damaged (void)
{
  static const char half[] = "<office:document-content><office:body><office:text><text:p>Half a page</text:p><text:p>Cut";
  static const char none[] = "<office:document-content><office:body><<<";
  g_autoptr (GBytes) a = g_bytes_new_static (half, sizeof half - 1), b = g_bytes_new_static (none, sizeof none - 1);
  g_autoptr (GError) error = NULL;
  g_autoptr (PdfOdf) partly = pdf_odf_convert (a, NULL, NULL, NULL, NULL);
  PdfOdf *nothing = pdf_odf_convert (b, NULL, NULL, NULL, &error);

  /* cut short: what was read; nothing read: no page */
  g_assert_nonnull (partly);
  g_assert_nonnull (strstr (html_of (partly), "<p>Half a page</p>"));
  g_assert_null (nothing);
  g_assert_nonnull (error);
  g_assert_true (pdf_odf_is_readable_type ("application/vnd.oasis.opendocument.spreadsheet"));
  g_assert_false (pdf_odf_is_readable_type ("application/vnd.oasis.opendocument.graphics"));
}

/* ---- the old Office files ----------------------------------------------------------------------------------------- */

static gboolean
need_catdoc (void)
{
  g_autofree char *found = g_find_program_in_path ("catdoc");

  if (!found)
    g_test_skip ("catdoc is not installed");
  return found != NULL;
}

static void
test_word (void)
{
  g_autofree char *path = fixture ("notes.doc");
  g_autofree char *tmp = NULL, *copy = NULL, *contents = NULL;
  gsize length;
  PdfEngine *engine;

  if (!need_catdoc ())
    return;
  g_assert_cmpint (pdf_msole_kind (path), ==, PDF_MSOLE_WORD);
  /* by its streams, without a name that says */
  tmp = g_dir_make_tmp ("test-office-XXXXXX", NULL);
  copy = g_build_filename (tmp, "notes", NULL);
  g_assert_true (g_file_get_contents (path, &contents, &length, NULL));
  g_assert_true (g_file_set_contents (copy, contents, length, NULL));
  g_assert_cmpint (pdf_msole_kind (copy), ==, PDF_MSOLE_WORD);
  g_unlink (copy);
  g_rmdir (tmp);
  engine = open_book ("notes.doc");
  g_assert_cmpint (find_page (engine, "Lighthouse notes"), ==, 0);
  g_assert_cmpint (find_page (engine, "counted the foghorns instead"), ==, 0);
  pdf_engine_free (engine);
}

static void
test_excel (void)
{
  g_autofree char *path = fixture ("moons.xls");
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) html = NULL;
  PdfEngine *engine;

  if (!need_catdoc ())
    return;
  g_assert_cmpint (pdf_msole_kind (path), ==, PDF_MSOLE_EXCEL);
  html = pdf_msole_to_html (path, &error);
  g_assert_no_error (error);
  g_assert_nonnull (strstr (g_bytes_get_data (html, NULL), "<td>Jupiter</td><td style=\"text-align:right\">95</td>"));
  engine = open_book ("moons.xls");
  g_assert_cmpint (find_page (engine, "Jupiter"), ==, 0);
  pdf_engine_free (engine);
}

static void
test_csv (void)
{
  static const char csv[] = "\"a,b\",2\n\"say \"\"hi\"\"\",,\n,,\n\"<x>\"\n,\n\fone\n";
  g_autoptr (GBytes) html = pdf_msole_csv_to_html (csv, sizeof csv - 1, "t.xls");
  const char *page = g_bytes_get_data (html, NULL);

  g_assert_nonnull (strstr (page, "<h2>1</h2>\n<table><tr><td>a,b</td><td style=\"text-align:right\">2</td></tr>\n"
                                  "<tr><td>say \"hi\"</td></tr>\n<tr><td></td></tr><tr><td>&lt;x&gt;</td></tr>\n"
                                  "</table>\n<h2>2</h2>\n<table><tr><td>one</td></tr>\n</table>"));
}

static void
test_no_catdoc (void)
{
  g_autofree char *path = fixture ("notes.doc");
  g_autofree char *saved = g_strdup (g_getenv ("PATH"));
  PdfEngineStatus status = PDF_ENGINE_OK;
  PdfEngine *engine;

  g_setenv ("PATH", "/nonexistent", TRUE);
  engine = pdf_engine_open (path, NULL, &status);
  g_setenv ("PATH", saved, TRUE);
  g_assert_null (engine);
  g_assert_cmpint (status, ==, PDF_ENGINE_UNSUPPORTED);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_assert_cmpint (argc, >=, 2);
  dir = argv[1];
  g_test_add_func ("/odf/text-page", test_text_page);
  g_test_add_func ("/odf/text", test_text);
  g_test_add_func ("/odf/spreadsheet", test_spreadsheet);
  g_test_add_func ("/odf/presentation", test_presentation);
  g_test_add_func ("/odf/flat", test_flat);
  g_test_add_func ("/odf/damaged", test_damaged);
  g_test_add_func ("/msole/word", test_word);
  g_test_add_func ("/msole/excel", test_excel);
  g_test_add_func ("/msole/csv", test_csv);
  g_test_add_func ("/msole/no-catdoc", test_no_catdoc);
  return g_test_run ();
}
