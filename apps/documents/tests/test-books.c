/* The engine (MuPDF) on the books, office documents and text files tests/make-books.py writes: EPUB 3 in Ukrainian
 * and EPUB 2 in English, FictionBook in Hebrew (right to left) and a zipped one in Windows-1251, Kindle's AZW3 (KF8),
 * MOBI 6 and both in one, one with DRM (not opened), plain text in Windows-1251 and UTF-8 (and a README with no
 * extension), Word, Excel and PowerPoint, XPS. A book is laid out to a phone's page: its pages, chapters, contents and
 * links, its text and the search over it, its title, author and cover, more pages in a larger text, its words broken at
 * the lines' ends (English, and Ukrainian by a hyphen package's patterns), and the Hebrew one read and laid out right
 * to left. The text files' encodings and kinds (pdf-txt.c). The folder with the files is the first argument. */
#include <glib/gstdio.h>
#include <string.h>

#include "../src/pdf-engine.h"
#include "../src/pdf-search.h"
#include "../src/pdf-style.h"
#include "../src/pdf-txt.h"

#define PAGE_WIDTH 360
#define PAGE_HEIGHT 600

static const char *dir;

static PdfEngine *
open_status (const char *name, PdfEngineStatus want)
{
  g_autofree char *path = g_build_filename (dir, name, NULL);
  PdfEngineStatus status = PDF_ENGINE_FAILED;
  PdfEngine *engine = pdf_engine_open (path, NULL, &status);

  if (status != want)
    g_error ("%s: status %d, not %d", name, status, want);
  return engine;
}

/* `name` opened and laid out to a phone's page in the reader's default style, the text `em` px */
static PdfEngine *
open_book (const char *name, int em)
{
  PdfEngine *engine = open_status (name, PDF_ENGINE_OK);
  PdfTextStyle style = { .size = em, .margins = PDF_MARGINS_NORMAL, .spacing = PDF_SPACING_NORMAL, .justify = TRUE,
                         .hyphenate = TRUE };
  g_autofree char *css = pdf_style_css (&style);
  PdfReflow reflow = { PAGE_WIDTH, PAGE_HEIGHT, em, css };

  g_assert_nonnull (engine);
  if (pdf_engine_is_reflowable (engine))
    pdf_engine_layout (engine, &reflow);
  return engine;
}

/* the text of `page` has `words` (the search's way: across line breaks, any case) */
static gboolean
page_has (PdfEngine *engine, int page, const char *words)
{
  g_autoptr (PdfQuery) query = pdf_query_new (words);
  gsize length = 0;
  g_autofree gunichar *chars = pdf_engine_page_chars (engine, page, &length);
  g_autoptr (GArray) found = chars ? pdf_search_find (query, chars, length) : NULL;

  return found && found->len > 0;
}

/* where on `page` its text's `from` (as typed: in the order it is read) to `to`'s end is: a rectangle a line */
static GArray *
text_lines (PdfEngine *engine, int page, const char *from, const char *to)
{
  gsize length = 0;
  g_autofree gunichar *chars = pdf_engine_page_chars (engine, page, &length);
  long at[2] = { -1, -1 };

  for (int w = 0; w < 2; w++)
    {
      glong n = 0;
      g_autofree gunichar *find = g_utf8_to_ucs4 (w == 0 ? from : to, -1, NULL, &n, NULL);

      for (gsize i = 0; chars && at[w] < 0 && i + n <= length; i++)
        if (memcmp (chars + i, find, n * sizeof (gunichar)) == 0)
          at[w] = w == 0 ? (long) i : (long) (i + n);
      if (at[w] < 0)
        g_error ("page %d has no \"%s\"", page, w == 0 ? from : to);
    }
  return pdf_engine_text_rects (engine, page, at[0], at[1] - at[0]);
}

/* the first page whose text has `words`, or -1 */
static int
find_page (PdfEngine *engine, const char *words)
{
  for (int page = 0; page < pdf_engine_n_pages (engine); page++)
    if (page_has (engine, page, words))
      return page;
  return -1;
}

static void
assert_meta (PdfEngine *engine, const char *title, const char *author)
{
  g_autofree char *t = pdf_engine_metadata (engine, PDF_META_TITLE);
  g_autofree char *a = pdf_engine_metadata (engine, PDF_META_AUTHOR);

  g_assert_cmpstr (t, ==, title);
  g_assert_cmpstr (a, ==, author);
}

/* the cover, drawn `width` px wide, is `height` tall and of the colour (B, G, R) in its middle */
static void
assert_cover (PdfEngine *engine, int width, int height, int b, int g, int r)
{
  int h = 0;
  gsize stride = 0;
  g_autoptr (GBytes) cover = pdf_engine_render_cover (engine, width, &h, &stride);
  const guint8 *p;

  g_assert_nonnull (cover);
  g_assert_cmpint (h, ==, height);
  p = (const guint8 *) g_bytes_get_data (cover, NULL) + (h / 2) * stride + (width / 2) * 4;
  g_assert_cmpint (ABS (p[0] - b), <, 40);
  g_assert_cmpint (ABS (p[1] - g), <, 40);
  g_assert_cmpint (ABS (p[2] - r), <, 40);
}

/* the contents: `n` items titled `titles`, each going to the first page of its chapter, in order */
static void
assert_contents (PdfEngine *engine, const char *const *titles, guint n)
{
  g_autoptr (GPtrArray) outline = pdf_engine_outline (engine);
  g_autoptr (GArray) chapters = pdf_engine_chapters (engine);
  int last = -1;

  g_assert_nonnull (outline);
  g_assert_cmpuint (outline->len, ==, n);
  for (guint i = 0; i < n; i++)
    {
      PdfOutlineItem *item = outline->pdata[i];

      g_assert_cmpstr (item->title, ==, titles[i]);
      g_assert_cmpint (item->page, >, last);
      g_assert_cmpint (item->page, <, pdf_engine_n_pages (engine));
      /* the chapter's heading on it (a link to the chapter may name it earlier) */
      g_assert_true (page_has (engine, item->page, titles[i]));
      g_assert_cmpint (g_array_index (chapters, int, MIN (i, chapters->len - 1)), <=, item->page);
      last = item->page;
    }
  g_assert_cmpint (g_array_index (chapters, int, 0), ==, 0);
}

/* a link on the pages before `before` that goes to `page` */
static gboolean
has_link_to (PdfEngine *engine, int before, int page)
{
  for (int p = 0; p < before; p++)
    {
      g_autoptr (GPtrArray) links = pdf_engine_links (engine, p);

      for (guint i = 0; links && i < links->len; i++)
        {
          PdfLink *link = links->pdata[i];

          if (!link->uri && link->page == page)
            return TRUE;
        }
    }
  return FALSE;
}

static const char *const uk_chapters[] = { "Полярна зоря", "Велика Ведмедиця", "Чумацький Шлях" };
static const char *const en_chapters[] = { "The Pole Star", "The Great Bear", "The Milky Way" };

static void
test_epub (void)
{
  PdfEngine *engine = open_book ("book-uk.epub", 18), *larger;
  g_autoptr (GArray) chapters = NULL;
  g_autoptr (GArray) larger_chapters = NULL;
  double w, h;
  int milky;

  g_assert_true (pdf_engine_is_reflowable (engine));
  g_assert_false (pdf_engine_is_pictures (engine));
  g_assert_false (pdf_engine_is_right_to_left (engine));
  g_assert_cmpint (pdf_engine_n_pages (engine), >, 6);
  pdf_engine_page_size (engine, 0, &w, &h);
  g_assert_cmpfloat_with_epsilon (w, PAGE_WIDTH, 0.5);
  g_assert_cmpfloat_with_epsilon (h, PAGE_HEIGHT, 0.5);
  assert_meta (engine, "Зоряне небо", "Тести VibeOS");
  assert_cover (engine, 60, 90, 20, 20, 220);
  assert_contents (engine, uk_chapters, 3);
  chapters = pdf_engine_chapters (engine);
  g_assert_cmpuint (chapters->len, ==, 3);
  /* chapter 3 starts on its own page, with the Galaxy in its first line; chapter 1 links to it */
  milky = g_array_index (chapters, int, 2);
  g_assert_cmpint (find_page (engine, "Галактика"), ==, milky);
  g_assert_true (has_link_to (engine, g_array_index (chapters, int, 1), milky));
  /* Cyrillic found whatever the case, ґ and ї as they are */
  g_assert_cmpint (find_page (engine, "ҐАНОК СТАРОЇ ХАТИ"), ==, milky);
  /* no label: a book's pages are numbered as they are */
  g_assert_null (pdf_engine_page_label (engine, 1));

  /* a larger text: more pages, the same chapters */
  larger = open_book ("book-uk.epub", 30);
  g_assert_cmpint (pdf_engine_n_pages (larger), >, pdf_engine_n_pages (engine));
  larger_chapters = pdf_engine_chapters (larger);
  g_assert_cmpint (find_page (larger, "Галактика"), ==, g_array_index (larger_chapters, int, 2));
  pdf_engine_free (larger);
  pdf_engine_free (engine);
}

static void
test_epub2 (void)
{
  PdfEngine *engine = open_book ("book-en.epub", 18);

  assert_meta (engine, "The night sky", "VibeOS tests");
  /* the cover named by <meta name="cover">, EPUB 2's way */
  assert_cover (engine, 60, 90, 20, 160, 20);
  assert_contents (engine, en_chapters, 3);
  g_assert_cmpint (find_page (engine, "lighthouse keeper"), >, 0);
  pdf_engine_free (engine);
}

static void
test_layout_again (void)
{
  PdfEngine *engine = open_book ("book-en.epub", 18);
  int n = pdf_engine_n_pages (engine);
  PdfReflow wide = { 2 * PAGE_WIDTH, PAGE_HEIGHT, 18, NULL };

  /* the same book laid out again on a page twice as wide: fewer pages, the text all there */
  pdf_engine_layout (engine, &wide);
  g_assert_cmpint (pdf_engine_n_pages (engine), <, n);
  g_assert_cmpint (find_page (engine, "Polaris stands almost still"), ==, 0);
  g_assert_cmpint (find_page (engine, "cast a shadow"), >, 0);
  pdf_engine_free (engine);
}

/* the soft hyphens in the book's text: words broken at a line's end */
static int
count_breaks_after (PdfEngine *engine, gunichar after)
{
  int n = 0;

  for (int page = 0; page < pdf_engine_n_pages (engine); page++)
    {
      gsize length = 0;
      g_autofree gunichar *chars = pdf_engine_page_chars (engine, page, &length);

      for (gsize i = 0; chars && i < length; i++)
        n += chars[i] == 0x00AD && (!after || (i > 0 && g_unichar_tolower (chars[i - 1]) == after));
    }
  return n;
}

static int
count_breaks (PdfEngine *engine)
{
  return count_breaks_after (engine, 0);
}

/* hyphenation off: a word is broken at a line's end only at a hyphen of its own, which MuPDF's text gives as a soft
 * hyphen there; the books' words with one (make-books.py's Ukrainian "Євшан-зілля") */
static void
assert_broken_at_own_hyphens (PdfEngine *engine, const char *name)
{
  static const char *const own[] = { "євшан-зілля" };

  for (int page = 0; page < pdf_engine_n_pages (engine); page++)
    {
      gsize length = 0;
      g_autofree gunichar *chars = pdf_engine_page_chars (engine, page, &length);

      for (gsize i = 0; chars && i < length; i++)
        {
          g_autoptr (GString) word = NULL;
          gsize start = i, end = i + 1;
          gboolean found = FALSE;

          if (chars[i] != 0x00AD)
            continue;
          while (start > 0 && g_unichar_isalpha (chars[start - 1]))
            start--;
          /* the word goes on after the line's end */
          while (end < length && !g_unichar_isalpha (chars[end]))
            end++;
          while (end < length && g_unichar_isalpha (chars[end]))
            end++;
          word = g_string_new (NULL);
          for (gsize k = start; k < end; k++)
            if (k == i)
              g_string_append_c (word, '-');
            else if (g_unichar_isalpha (chars[k]))
              g_string_append_unichar (word, g_unichar_tolower (chars[k]));
          for (gsize w = 0; w < G_N_ELEMENTS (own); w++)
            found = found || g_str_equal (word->str, own[w]);
          if (!found)
            g_error ("%s: \"%s\" broken with hyphenation off", name, word->str);
        }
    }
}

/* `engine`'s book laid out again with hyphenation on or off, on a page half a phone's width: lines of a dozen letters,
 * that many a word does not fit at the end of */
static void
layout_hyphenated (PdfEngine *engine, gboolean hyphenate)
{
  PdfTextStyle style = { .size = 18, .margins = PDF_MARGINS_NORMAL, .spacing = PDF_SPACING_NORMAL, .justify = TRUE,
                         .hyphenate = hyphenate };
  g_autofree char *css = pdf_style_css (&style);
  PdfReflow reflow = { PAGE_WIDTH / 2, PAGE_HEIGHT, 18, css };

  pdf_engine_layout (engine, &reflow);
}

/* hyphenation: English by MuPDF's own patterns; Ukrainian, which MuPDF has none of, by a hyphen package's (main()'s,
 * found in the system data folders as hyphen-uk's are, in KOI8-U, their Cyrillic letters read whole, its second level
 * only: none after a "б", which only the first breaks after); with it off none but at a word's own hyphen */
static void
test_hyphenation (void)
{
  const char *const names[] = { "book-en.epub", "book-uk.epub" };

  for (guint i = 0; i < G_N_ELEMENTS (names); i++)
    {
      PdfEngine *engine = open_book (names[i], 18);

      layout_hyphenated (engine, TRUE);
      if (count_breaks (engine) == 0)
        g_error ("%s: no word broken at a line's end", names[i]);
      g_assert_cmpint (count_breaks_after (engine, 0x0431), ==, 0);
      layout_hyphenated (engine, FALSE);
      assert_broken_at_own_hyphens (engine, names[i]);
      pdf_engine_free (engine);
    }
}

static void
test_fb2_hebrew (void)
{
  PdfEngine *engine = open_book ("book-he.fb2", 18);
  gsize length = 0;
  int page;

  g_assert_true (pdf_engine_is_reflowable (engine));
  /* its pages turned right to left */
  g_assert_true (pdf_engine_is_right_to_left (engine));
  assert_meta (engine, "שמי הלילה", "צוות VibeOS");
  assert_cover (engine, 60, 90, 220, 20, 20);
  /* the words in the order they are read (right to left), so found as typed */
  page = find_page (engine, "כוכב הצפון עומד");
  g_assert_cmpint (page, >=, 0);
  g_assert_true (page_has (engine, page, "הדובה הקטנה"));
  g_assert_cmpint (find_page (engine, "שביל החלב"), >=, page);
  /* laid out right to left (MuPDF's way, the book's markup giving no direction, was left to right): the heading on
   * the right, and a paragraph's last line ends where its others do, on the right */
  {
    g_autoptr (GArray) heading = text_lines (engine, page, "שמי הלילה", "שמי הלילה");
    g_autoptr (GArray) lines = text_lines (engine, page, "כוכב הצפון עומד", "הביתה.");
    const PdfRect *title = &g_array_index (heading, PdfRect, 0);
    const PdfRect *first = &g_array_index (lines, PdfRect, 0), *last = &g_array_index (lines, PdfRect, lines->len - 1);

    g_assert_cmpuint (heading->len, ==, 1);
    g_assert_cmpuint (lines->len, >, 1);
    g_assert_cmpfloat (title->x, >, PAGE_WIDTH * 0.4);
    g_assert_cmpfloat (last->x + last->width, >, first->x + first->width - 2);
    g_assert_cmpfloat (last->x, >, first->x + 20);
  }
  g_free (pdf_engine_page_chars (engine, page, &length));
  g_assert_cmpuint (length, >, 0);
  pdf_engine_free (engine);
}

static void
test_fbz_1251 (void)
{
  PdfEngine *engine = open_book ("book-uk.fbz", 18);

  assert_meta (engine, "Осіння ніч", "Тести VibeOS");
  /* Windows-1251 read as such: ґ, ї and є are themselves */
  g_assert_cmpint (find_page (engine, "Ґанок старої хати"), >=, 0);
  g_assert_cmpint (find_page (engine, "Їжак шурхотить"), >=, 0);
  g_assert_cmpint (find_page (engine, "Євшан-зілля"), >=, 0);
  pdf_engine_free (engine);
}

static void
test_kindle (void)
{
  PdfEngine *engine = open_book ("book.azw3", 18);
  g_autoptr (GArray) chapters = NULL;
  int milky;

  /* KF8 (AZW3): read as the EPUB it was made from */
  g_assert_true (pdf_engine_is_reflowable (engine));
  assert_meta (engine, "Зоряне небо", "Тести VibeOS");
  assert_cover (engine, 60, 90, 20, 20, 220);
  assert_contents (engine, uk_chapters, 3);
  chapters = pdf_engine_chapters (engine);
  milky = find_page (engine, "Галактика");
  g_assert_cmpint (milky, >, 0);
  g_assert_true (has_link_to (engine, milky, milky));
  pdf_engine_free (engine);

  /* MOBI 6, and the file with both: the English book */
  for (guint i = 0; i < 2; i++)
    {
      engine = open_book (i == 0 ? "book.mobi" : "book-both.mobi", 18);
      assert_meta (engine, "The night sky", "VibeOS tests");
      assert_cover (engine, 60, 90, 20, 160, 20);
      assert_contents (engine, en_chapters, 3);
      g_assert_cmpint (find_page (engine, "lighthouse keeper counted"), >, 0);
      pdf_engine_free (engine);
    }

  /* a book with DRM: not opened, said so */
  g_assert_null (open_status ("drm.mobi", PDF_ENGINE_UNSUPPORTED));
}

static void
test_text (void)
{
  PdfEngine *engine = open_book ("text-uk.txt", 18);
  g_autofree char *readme = g_build_filename (dir, "README", NULL), *en = g_build_filename (dir, "text-en.txt", NULL);
  g_autofree char *data = NULL;
  gsize length;

  /* Windows-1251, its wrapped lines joined: a sentence found across them */
  g_assert_true (pdf_engine_is_reflowable (engine));
  g_assert_cmpint (find_page (engine, "Їжак у тумані"), ==, 0);
  g_assert_cmpint (find_page (engine, "сідали на колоду й, попиваючи чай з малиновим варенням"), >=, 0);
  pdf_engine_free (engine);

  /* a file with no extension that is text: opened as text */
  g_assert_true (g_file_get_contents (en, &data, &length, NULL));
  g_assert_true (g_file_set_contents (readme, data, length, NULL));
  engine = open_book ("README", 18);
  g_assert_cmpint (find_page (engine, "counted the foghorns"), >=, 0);
  pdf_engine_free (engine);
  g_unlink (readme);
}

static void
test_office (void)
{
  PdfEngine *engine = open_book ("notes.docx", 18);

  g_assert_cmpint (find_page (engine, "Lighthouse notes"), ==, 0);
  g_assert_cmpint (find_page (engine, "counted the foghorns instead"), >=, 0);
  pdf_engine_free (engine);
  engine = open_book ("moons.xlsx", 18);
  g_assert_cmpint (find_page (engine, "Jupiter"), ==, 0);
  pdf_engine_free (engine);
  engine = open_book ("slides.pptx", 18);
  g_assert_cmpint (find_page (engine, "Night sky"), ==, 0);
  g_assert_cmpint (find_page (engine, "does not move"), >=, 0);
  pdf_engine_free (engine);
}

static void
test_xps (void)
{
  PdfEngine *engine = open_book ("pages.xps", 18);
  gsize stride = 0;
  double w, h;
  g_autoptr (GBytes) page = NULL;
  const guint8 *p;

  /* fixed pages: their own sizes (1/96 in: 300 px are 225 pt), not laid out */
  g_assert_false (pdf_engine_is_reflowable (engine));
  g_assert_cmpint (pdf_engine_n_pages (engine), ==, 2);
  pdf_engine_page_size (engine, 0, &w, &h);
  g_assert_cmpfloat_with_epsilon (w, 225, 0.5);
  g_assert_cmpfloat_with_epsilon (h, 300, 0.5);
  pdf_engine_page_size (engine, 1, &w, &h);
  g_assert_cmpfloat_with_epsilon (w, 300, 0.5);
  g_assert_cmpfloat_with_epsilon (h, 225, 0.5);
  /* the first page's square red in its middle, white at its corner */
  page = pdf_engine_render (engine, 0, 225, 300, 0, 0, 225, 300, &stride);
  g_assert_nonnull (page);
  p = (const guint8 *) g_bytes_get_data (page, NULL) + 150 * stride + 112 * 4;
  g_assert_cmpint (p[2], >, 200);
  g_assert_cmpint (p[1], <, 50);
  p = (const guint8 *) g_bytes_get_data (page, NULL) + 5 * stride + 5 * 4;
  g_assert_cmpint (p[0], ==, 255);
  pdf_engine_free (engine);
}

/* ---- pdf-txt ----------------------------------------------------------------------------------------------------- */

static void
test_txt_decode (void)
{
  /* "Ґанок, їжак і євшан" in Windows-1251, KOI8-U, UTF-8 with and without a mark, UTF-16 */
  static const char uk[] = "Ґанок, їжак і євшан-зілля пахнуть серпнем. Ґанок старої хати світиться ліхтарем.";
  const char *encoding = NULL;
  g_autofree char *cp1251 = g_convert (uk, -1, "WINDOWS-1251", "UTF-8", NULL, NULL, NULL);
  g_autofree char *utf16 = NULL;
  g_autofree char *a = NULL, *b = NULL, *c = NULL, *d = NULL;
  gsize utf16_length = 0;
  g_autofree char *with_bom = g_strconcat ("\xef\xbb\xbf", uk, NULL);

  a = pdf_txt_decode ((const guint8 *) cp1251, strlen (cp1251), &encoding);
  g_assert_cmpstr (a, ==, uk);
  g_assert_cmpstr (encoding, ==, "WINDOWS-1251");
  b = pdf_txt_decode ((const guint8 *) uk, strlen (uk), &encoding);
  g_assert_cmpstr (b, ==, uk);
  c = pdf_txt_decode ((const guint8 *) with_bom, strlen (with_bom), &encoding);
  g_assert_cmpstr (c, ==, uk);
  utf16 = g_convert ("\xef\xbb\xbfPolaris", -1, "UTF-16LE", "UTF-8", NULL, &utf16_length, NULL);
  d = pdf_txt_decode ((const guint8 *) utf16, utf16_length, &encoding);
  g_assert_cmpstr (d, ==, "Polaris");
}

static void
test_txt_html (void)
{
  static const char prose[] = "Short title\n\nA line wrapped at the width of the old\nterminal, which goes on here.\n";
  static const char he[] = "כוכב הצפון עומד מעל האופק\n";
  static const char table[] = "name      moons\n--------  -----\nEarth         1\nMars          2\nJupiter      95\n";
  g_autoptr (GBytes) a = pdf_txt_to_html ((const guint8 *) prose, strlen (prose), "a.txt", NULL);
  g_autoptr (GBytes) b = pdf_txt_to_html ((const guint8 *) he, strlen (he), "b.txt", NULL);
  g_autoptr (GBytes) c = pdf_txt_to_html ((const guint8 *) table, strlen (table), "c.txt", NULL);
  g_autoptr (GBytes) d = pdf_txt_to_html ((const guint8 *) prose, strlen (prose), "build.log", NULL);
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) binary = pdf_txt_to_html ((const guint8 *) "PK\3\4\0\0\0\0", 8, "x.txt", &error);
  gboolean mono = FALSE;

  /* prose: paragraphs, the wrapped line joined; Hebrew right to left; a table and a log monospaced, as they are */
  g_assert_nonnull (strstr (g_bytes_get_data (a, NULL), "old terminal"));
  g_assert_null (strstr (g_bytes_get_data (a, NULL), "<pre"));
  g_assert_nonnull (strstr (g_bytes_get_data (b, NULL), "dir=\"rtl\""));
  g_assert_nonnull (strstr (g_bytes_get_data (b, NULL), "lang=\"he\""));
  g_assert_nonnull (strstr (g_bytes_get_data (c, NULL), "<pre"));
  g_assert_nonnull (strstr (g_bytes_get_data (d, NULL), "<pre"));
  /* not text */
  g_assert_null (binary);
  g_assert_nonnull (error);
  g_assert_true (pdf_txt_is_text_name ("Notes.TXT", &mono));
  g_assert_false (mono);
  g_assert_true (pdf_txt_is_text_name ("data.csv", &mono));
  g_assert_true (mono);
  g_assert_false (pdf_txt_is_text_name ("book.epub", &mono));
  g_assert_true (pdf_txt_looks_like_text ((const guint8 *) prose, strlen (prose)));
  g_assert_false (pdf_txt_looks_like_text ((const guint8 *) "\x89PNG\r\n\x1a\n\0\0\0\rIHDR", 16));
}

/* Ukrainian hyphenation patterns as a hyphen package has them (a break after a vowel, none before a soft sign or an
 * apostrophe; the charset, a setting, a comment, a non-standard pattern and a second level, all left out), in a data
 * folder of their own, put before the system's: these, not hyphen-uk's if it is installed */
static char *patterns_data;

/* made-up Ukrainian patterns as a hyphen package has them: in KOI8-U, of two levels (the first: a break after each
 * "б"; the second: after each vowel, none before a soft sign or an apostrophe), with settings, a comment and one
 * pattern that changes letters */
static void
add_patterns (void)
{
  static const char patterns[] = "LEFTHYPHENMIN 2\n% for the tests\nб1\n\nNEXTLEVEL\nа1\nе1\nи1\nі1\nо1\nу1\nя1\n"
                                 "ю1\nє1\nї1\n2ь\n2'\nа1б/а=б,1,2\n";
  const char *data = patterns_data = g_dir_make_tmp ("test-books-XXXXXX", NULL);
  g_autofree char *folder = g_build_filename (data, "hyphen", NULL);
  g_autofree char *path = g_build_filename (folder, "hyph_uk_UA.dic", NULL);
  g_autofree char *dirs = NULL, *koi8 = NULL, *contents = NULL;
  const char *system = g_getenv ("XDG_DATA_DIRS");
  gsize length = 0;

  g_assert_nonnull (data);
  g_assert_cmpint (g_mkdir (folder, 0700), ==, 0);
  koi8 = g_convert (patterns, -1, "KOI8-U", "UTF-8", NULL, &length, NULL);
  g_assert_nonnull (koi8);
  contents = g_strconcat ("KOI8-U\n", koi8, NULL);
  g_assert_true (g_file_set_contents (path, contents, -1, NULL));
  dirs = g_strconcat (data, ":", system && *system ? system : "/usr/local/share/:/usr/share/", NULL);
  g_setenv ("XDG_DATA_DIRS", dirs, TRUE);
}

int
main (int argc, char **argv)
{
  /* before GLib reads the data folders */
  add_patterns ();
  g_test_init (&argc, &argv, NULL);
  g_assert_cmpint (argc, >=, 2);
  dir = argv[1];
  g_test_add_func ("/books/epub", test_epub);
  g_test_add_func ("/books/epub2", test_epub2);
  g_test_add_func ("/books/layout-again", test_layout_again);
  g_test_add_func ("/books/hyphenation", test_hyphenation);
  g_test_add_func ("/books/fb2-hebrew", test_fb2_hebrew);
  g_test_add_func ("/books/fbz-1251", test_fbz_1251);
  g_test_add_func ("/books/kindle", test_kindle);
  g_test_add_func ("/books/text", test_text);
  g_test_add_func ("/books/office", test_office);
  g_test_add_func ("/books/xps", test_xps);
  g_test_add_func ("/txt/decode", test_txt_decode);
  g_test_add_func ("/txt/html", test_txt_html);
  {
    int status = g_test_run ();
    g_autofree char *folder = g_build_filename (patterns_data, "hyphen", NULL);
    g_autofree char *path = g_build_filename (folder, "hyph_uk_UA.dic", NULL);

    g_unlink (path);
    g_rmdir (folder);
    g_rmdir (patterns_data);
    return status;
  }
}
