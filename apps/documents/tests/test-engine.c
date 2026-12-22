/* The engine on the files tests/make-pdfs.py writes. PDFs (MuPDF): pages, labels, metadata, drawing (whole
 * and in parts), the text and the search over it, the outline and the links; a password-protected file opened with no
 * password, a wrong one and the right one; a file that is not a PDF; a gzipped one. A comic book (libarchive) and a
 * TIFF of two pages (libtiff): their pages, in order, sized and drawn. The folder with the files is the first
 * argument. */
#include <math.h>
#include <string.h>

#include "../src/pdf-engine.h"
#include "../src/pdf-search.h"

static const char *dir;

static char *
fixture (const char *name)
{
  return g_build_filename (dir, name, NULL);
}

static PdfEngine *
open_sample (void)
{
  g_autofree char *path = fixture ("sample.pdf");
  PdfEngineStatus status = PDF_ENGINE_FAILED;
  PdfEngine *engine = pdf_engine_open (path, NULL, &status);

  g_assert_cmpint (status, ==, PDF_ENGINE_OK);
  g_assert_nonnull (engine);
  return engine;
}

static void
test_pages (void)
{
  PdfEngine *engine = open_sample ();
  double w, h;
  g_autofree char *first = NULL, *second = NULL, *title = NULL, *author = NULL, *keywords = NULL;
  g_autoptr (GDateTime) made = NULL;

  g_assert_cmpint (pdf_engine_n_pages (engine), ==, 5);
  pdf_engine_page_size (engine, 0, &w, &h);
  g_assert_cmpfloat_with_epsilon (w, 595, 0.5);
  g_assert_cmpfloat_with_epsilon (h, 842, 0.5);
  /* the labels: i, then 1, 2, ... */
  first = pdf_engine_page_label (engine, 0);
  second = pdf_engine_page_label (engine, 1);
  g_assert_cmpstr (first, ==, "i");
  g_assert_cmpstr (second, ==, "1");
  title = pdf_engine_metadata (engine, PDF_META_TITLE);
  author = pdf_engine_metadata (engine, PDF_META_AUTHOR);
  keywords = pdf_engine_metadata (engine, PDF_META_KEYWORDS);
  g_assert_cmpstr (title, ==, "A guide to the night sky");
  g_assert_cmpstr (author, ==, "VibeOS tests");
  g_assert_null (keywords);
  made = pdf_engine_date (engine, FALSE);
  g_assert_nonnull (made);
  g_assert_cmpint (g_date_time_get_year (made), ==, 2026);
  g_assert_cmpint (g_date_time_get_month (made), ==, 12);
  pdf_engine_free (engine);
}

/* the pixel at (x, y) of a B G R A picture */
static const guint8 *
pixel (GBytes *bytes, gsize stride, int x, int y)
{
  return (const guint8 *) g_bytes_get_data (bytes, NULL) + y * stride + x * 4;
}

static void
test_render (void)
{
  PdfEngine *engine = open_sample ();
  gsize stride = 0, part_stride = 0;
  /* page 2 (the figure: dark blue from 72 to 523 pt across, 282 to 542 pt down) at 1 px a point */
  g_autoptr (GBytes) page = pdf_engine_render (engine, 1, 595, 842, 0, 0, 595, 842, &stride);
  g_autoptr (GBytes) part = NULL;
  const guint8 *p;
  int dark = 0;

  g_assert_nonnull (page);
  g_assert_cmpuint (stride, >=, 595 * 4);
  g_assert_cmpuint (g_bytes_get_size (page), >=, stride * 842);
  /* the margin is white and opaque */
  p = pixel (page, stride, 20, 400);
  g_assert_cmpuint (p[0], ==, 255);
  g_assert_cmpuint (p[1], ==, 255);
  g_assert_cmpuint (p[2], ==, 255);
  g_assert_cmpuint (p[3], ==, 255);
  /* the figure's sky is dark blue: B much more than R */
  p = pixel (page, stride, 120, 400);
  g_assert_cmpuint (p[0], >, 60);
  g_assert_cmpuint (p[2], <, 40);
  /* the heading's text draws dark pixels */
  for (int x = 72; x < 300; x++)
    for (int y = 70; y < 90; y++)
      dark += pixel (page, stride, x, y)[1] < 128;
  g_assert_cmpint (dark, >, 100);

  /* a part of the page twice as large: the same picture there, where the whole page drawn at 2 px a point has it */
  part = pdf_engine_render (engine, 1, 1190, 1684, 200, 760, 100, 80, &part_stride);
  g_assert_nonnull (part);
  p = pixel (part, part_stride, 50, 40);           /* page (125, 400) pt */
  g_assert_cmpuint (p[0], >, 60);
  g_assert_cmpuint (p[2], <, 40);
  p = pixel (part, part_stride, 0, 0);             /* page (100, 380) pt: the sky still */
  g_assert_cmpuint (p[2], <, 40);
  pdf_engine_free (engine);
  g_assert_null (pdf_engine_render (NULL, 0, 0, 0, 0, 0, 0, 0, &stride));
}

static int
count (PdfEngine *engine, const char *what, int page)
{
  g_autoptr (PdfQuery) query = pdf_query_new (what);
  gsize n = 0;
  g_autofree gunichar *chars = pdf_engine_page_chars (engine, page, &n);
  g_autoptr (GArray) found = pdf_search_find (query, chars, n);

  return found->len;
}

static void
test_text (void)
{
  PdfEngine *engine = open_sample ();
  g_autofree char *text = pdf_engine_page_text (engine, 1);
  int total = 0;

  g_assert_nonnull (strstr (text, "Chapter 1: Finding your way"));
  g_assert_nonnull (strstr (text, "Café"));
  for (int i = 0; i < 5; i++)
    total += count (engine, "Polaris", i);
  g_assert_cmpint (total, ==, 3);
  g_assert_cmpint (count (engine, "polaris", 2), ==, 2);
  g_assert_cmpint (count (engine, "POLARIS", 0), ==, 1);
  /* over a line break, and without the accent */
  g_assert_cmpint (count (engine, "north star", 1), ==, 1);
  g_assert_cmpint (count (engine, "cafe", 1), ==, 1);
  g_assert_cmpint (count (engine, "telescope", 1), ==, 0);

  /* where a hit is: one rectangle on its line, inside the page, in the text's band */
  {
    g_autoptr (PdfQuery) query = pdf_query_new ("Polaris is not");
    gsize n = 0;
    g_autofree gunichar *chars = pdf_engine_page_chars (engine, 2, &n);
    g_autoptr (GArray) found = pdf_search_find (query, chars, n);
    PdfMatch *m;
    g_autoptr (GArray) rects = NULL;
    PdfRect *r;

    g_assert_cmpuint (found->len, ==, 1);
    m = &g_array_index (found, PdfMatch, 0);
    rects = pdf_engine_text_rects (engine, 2, m->start, m->length);
    g_assert_cmpuint (rects->len, ==, 1);
    r = &g_array_index (rects, PdfRect, 0);
    /* the first line of the body: baseline 712 pt up, so about 130 pt from the top */
    g_assert_cmpfloat (r->x, >, 70);
    g_assert_cmpfloat (r->x, <, 80);
    g_assert_cmpfloat (r->y, >, 115);
    g_assert_cmpfloat (r->y + r->height, <, 140);
    g_assert_cmpfloat (r->width, >, 50);
  }
  /* split over two lines: two rectangles */
  {
    g_autoptr (PdfQuery) query = pdf_query_new ("north star");
    gsize n = 0;
    g_autofree gunichar *chars = pdf_engine_page_chars (engine, 1, &n);
    g_autoptr (GArray) found = pdf_search_find (query, chars, n);
    PdfMatch *m = &g_array_index (found, PdfMatch, 0);
    g_autoptr (GArray) rects = pdf_engine_text_rects (engine, 1, m->start, m->length);

    g_assert_cmpuint (rects->len, ==, 2);
  }
  pdf_engine_free (engine);
}

static void
test_outline (void)
{
  PdfEngine *engine = open_sample ();
  g_autoptr (GPtrArray) items = pdf_engine_outline (engine);
  PdfOutlineItem *item;

  g_assert_cmpuint (items->len, ==, 6);
  item = items->pdata[0];
  g_assert_cmpstr (item->title, ==, "Introduction");
  g_assert_cmpint (item->level, ==, 0);
  g_assert_cmpint (item->page, ==, 0);
  item = items->pdata[3];
  g_assert_cmpstr (item->title, ==, "Section 2.1: Colours");
  g_assert_cmpint (item->level, ==, 1);
  g_assert_cmpint (item->page, ==, 2);
  /* lower on its page: 640 pt up, 202 pt down */
  g_assert_cmpfloat_with_epsilon (item->y, 842 - 640, 1);
  item = items->pdata[5];
  g_assert_cmpstr (item->title, ==, "Notes");
  g_assert_cmpint (item->page, ==, 4);
  pdf_engine_free (engine);
}

static void
test_links (void)
{
  PdfEngine *engine = open_sample ();
  g_autoptr (GPtrArray) links = pdf_engine_links (engine, 0);
  g_autoptr (GPtrArray) none = pdf_engine_links (engine, 1);
  PdfLink *inside = NULL, *web = NULL;

  g_assert_cmpuint (links->len, ==, 2);
  g_assert_cmpuint (none->len, ==, 0);
  for (guint i = 0; i < links->len; i++)
    {
      PdfLink *link = links->pdata[i];

      if (link->uri)
        web = link;
      else
        inside = link;
    }
  g_assert_nonnull (inside);
  g_assert_nonnull (web);
  g_assert_cmpint (inside->page, ==, 3);
  g_assert_cmpstr (web->uri, ==, "https://vibeos.top/");
  /* the internal one is over "go to Chapter 3": 600 to 616 pt up, so 226 to 242 pt down */
  g_assert_cmpfloat_with_epsilon (inside->y, 842 - 616, 1);
  g_assert_cmpfloat_with_epsilon (inside->height, 16, 1);
  g_assert_cmpfloat_with_epsilon (inside->x, 72, 1);
  pdf_engine_free (engine);
}

static void
test_password (void)
{
  g_autofree char *path = fixture ("locked.pdf");
  PdfEngineStatus status = PDF_ENGINE_OK;
  PdfEngine *engine;
  g_autofree char *text = NULL, *title = NULL;

  g_assert_null (pdf_engine_open (path, NULL, &status));
  g_assert_cmpint (status, ==, PDF_ENGINE_PASSWORD);
  g_assert_null (pdf_engine_open (path, "Secret", &status));
  g_assert_cmpint (status, ==, PDF_ENGINE_PASSWORD);
  engine = pdf_engine_open (path, "secret", &status);
  g_assert_cmpint (status, ==, PDF_ENGINE_OK);
  g_assert_cmpint (pdf_engine_n_pages (engine), ==, 1);
  text = pdf_engine_page_text (engine, 0);
  g_assert_nonnull (strstr (text, "Locked text: the secret page."));
  title = pdf_engine_metadata (engine, PDF_META_TITLE);
  g_assert_cmpstr (title, ==, "Locked sample");
  pdf_engine_free (engine);
  /* the owner's password opens it too */
  engine = pdf_engine_open (path, "owner", &status);
  g_assert_cmpint (status, ==, PDF_ENGINE_OK);
  pdf_engine_free (engine);
}

static void
test_not_pdf (void)
{
  g_autofree char *broken = fixture ("broken.pdf");
  g_autofree char *missing = fixture ("missing.pdf");
  PdfEngineStatus status = PDF_ENGINE_OK;

  g_assert_null (pdf_engine_open (broken, NULL, &status));
  g_assert_cmpint (status, ==, PDF_ENGINE_NOT_PDF);
  g_assert_null (pdf_engine_open (missing, NULL, &status));
  g_assert_cmpint (status, ==, PDF_ENGINE_NOT_FOUND);
}

/* the colour at (x, y) of page drawn at its size in points */
static void
colour_at (PdfEngine *engine, int page, int x, int y, guint8 rgb[3])
{
  double w, h;
  gsize stride = 0;
  g_autoptr (GBytes) pixels = NULL;
  guint32 word;

  pdf_engine_page_size (engine, page, &w, &h);
  pixels = pdf_engine_render (engine, page, (int) w, (int) h, 0, 0, (int) w, (int) h, &stride);
  g_assert_nonnull (pixels);
  memcpy (&word, (const guint8 *) g_bytes_get_data (pixels, NULL) + y * stride + x * 4, 4);
  g_assert_cmpuint (word >> 24, ==, 255);
  rgb[0] = word >> 16 & 0xff;
  rgb[1] = word >> 8 & 0xff;
  rgb[2] = word & 0xff;
}

static void
test_packed (void)
{
  g_autofree char *path = fixture ("sample.pdf.gz");
  PdfEngineStatus status = PDF_ENGINE_FAILED;
  PdfEngine *engine = pdf_engine_open (path, NULL, &status);
  g_autofree char *label = NULL;

  g_assert_cmpint (status, ==, PDF_ENGINE_OK);
  g_assert_cmpint (pdf_engine_n_pages (engine), ==, 5);
  g_assert_false (pdf_engine_is_pictures (engine));
  g_assert_false (pdf_engine_is_right_to_left (engine));
  label = pdf_engine_page_label (engine, 0);
  g_assert_cmpstr (label, ==, "i");
  g_assert_cmpint (count (engine, "polaris", 2), ==, 2);
  pdf_engine_free (engine);
}

static void
test_comics (void)
{
  g_autofree char *path = fixture ("comic.cbz");
  PdfEngineStatus status = PDF_ENGINE_FAILED;
  PdfEngine *engine = pdf_engine_open (path, NULL, &status);
  double w, h;
  guint8 rgb[3];
  gsize n = 1;
  g_autofree gunichar *chars = NULL;
  g_autoptr (GPtrArray) outline = NULL;

  g_assert_cmpint (status, ==, PDF_ENGINE_OK);
  g_assert_true (pdf_engine_is_pictures (engine));
  /* page1 (red, 30x50), page2 (green, 20x40), page10 (blue, 40x60): no text file, no resource fork */
  g_assert_cmpint (pdf_engine_n_pages (engine), ==, 3);
  pdf_engine_page_size (engine, 0, &w, &h);
  g_assert_cmpfloat (w, ==, 30);
  g_assert_cmpfloat (h, ==, 50);
  pdf_engine_page_size (engine, 1, &w, &h);
  g_assert_cmpfloat (w, ==, 20);
  pdf_engine_page_size (engine, 2, &w, &h);
  g_assert_cmpfloat (h, ==, 60);
  colour_at (engine, 0, 15, 25, rgb);
  g_assert_cmpuint (rgb[0], ==, 255);
  g_assert_cmpuint (rgb[1], ==, 0);
  colour_at (engine, 2, 20, 30, rgb);
  g_assert_cmpuint (rgb[2], ==, 255);
  g_assert_cmpuint (rgb[0], ==, 0);
  colour_at (engine, 1, 10, 20, rgb);
  g_assert_cmpuint (rgb[1], ==, 255);
  /* pictures: no text, no outline */
  chars = pdf_engine_page_chars (engine, 0, &n);
  g_assert_cmpuint (n, ==, 0);
  outline = pdf_engine_outline (engine);
  g_assert_cmpuint (outline->len, ==, 0);
  pdf_engine_free (engine);
}

static void
test_tiff (void)
{
  g_autofree char *path = fixture ("scan.tiff");
  PdfEngineStatus status = PDF_ENGINE_FAILED;
  PdfEngine *engine = pdf_engine_open (path, NULL, &status);
  double w, h;
  guint8 rgb[3];
  gsize stride = 0;
  g_autoptr (GBytes) part = NULL;
  guint32 word;

  g_assert_cmpint (status, ==, PDF_ENGINE_OK);
  g_assert_true (pdf_engine_is_pictures (engine));
  g_assert_cmpint (pdf_engine_n_pages (engine), ==, 2);
  /* 200x100 pixels at 100x50 dpi: two inches square */
  pdf_engine_page_size (engine, 0, &w, &h);
  g_assert_cmpfloat_with_epsilon (w, 144, 0.01);
  g_assert_cmpfloat_with_epsilon (h, 144, 0.01);
  pdf_engine_page_size (engine, 1, &w, &h);
  g_assert_cmpfloat (w, ==, 60);
  g_assert_cmpfloat (h, ==, 80);
  colour_at (engine, 0, 70, 70, rgb);
  g_assert_cmpuint (rgb[0], ==, 255);
  g_assert_cmpuint (rgb[2], ==, 0);
  colour_at (engine, 1, 30, 40, rgb);
  g_assert_cmpuint (rgb[2], ==, 255);
  g_assert_cmpuint (rgb[0], ==, 0);
  /* a part of the first page, larger: red still */
  part = pdf_engine_render (engine, 0, 600, 600, 100, 100, 50, 50, &stride);
  g_assert_nonnull (part);
  memcpy (&word, g_bytes_get_data (part, NULL), 4);
  g_assert_cmphex (word, ==, 0xffff0000);
  pdf_engine_free (engine);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  dir = argc > 1 ? argv[1] : ".";
  g_test_add_func ("/engine/pages", test_pages);
  g_test_add_func ("/engine/render", test_render);
  g_test_add_func ("/engine/text", test_text);
  g_test_add_func ("/engine/outline", test_outline);
  g_test_add_func ("/engine/links", test_links);
  g_test_add_func ("/engine/password", test_password);
  g_test_add_func ("/engine/not-pdf", test_not_pdf);
  g_test_add_func ("/engine/packed", test_packed);
  g_test_add_func ("/engine/comics", test_comics);
  g_test_add_func ("/engine/tiff", test_tiff);
  return g_test_run ();
}
