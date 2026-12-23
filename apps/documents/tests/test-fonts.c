/* Text in fonts MuPDF has not: VibeOS's MuPDF has only the 14 standard PDF fonts built in, and pdf-mupdf.c finds the
 * rest among the system's. Every letter of it must be drawn:
 * - tests/make-pdfs.py's fonts.pdf, which embeds none of its fonts: the 14 standard ones and Arial (MuPDF's own,
 *   URW's), Russian in Times, Helvetica and Courier (theirs too), Hebrew in DejaVu Sans, Chinese, Japanese and Korean
 *   in Adobe's CJK fonts (a system font with the characters);
 * - a book's letters its font has not: tests/make-books.py's Hebrew FictionBook in the book's own font, and a text file
 *   of Chinese, Japanese, Korean, Hebrew, Arabic, Greek, symbols and an emoji.
 * A letter is drawn if its box on the page has ink. The fonts this needs are VibeOS's (fonts-dejavu-core,
 * fonts-droid-fallback): a test whose fonts the system has not is skipped. With PDF_TEST_SHOTS=DIR
 * the pages are kept there as PNGs (fonts-*.png). The folder with the files (make-pdfs.py's and make-books.py's): the
 * first argument. */
#include <fontconfig/fontconfig.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib/gstdio.h>
#include <math.h>
#include <string.h>

#include "../src/pdf-engine.h"
#include "../src/pdf-style.h"

#define SCALE 2.0                /* px a point (or a book's px) */
#define BOOK_WIDTH 360
#define BOOK_HEIGHT 600

static const char *dir;

/* the system has a font of `family` */
static gboolean
have_family (const char *family)
{
  FcPattern *pattern = FcPatternBuild (NULL, FC_FAMILY, FcTypeString, family, (char *) NULL);
  FcObjectSet *objects = FcObjectSetBuild (FC_FAMILY, (char *) NULL);
  FcFontSet *set = FcFontList (NULL, pattern, objects);
  gboolean found = set && set->nfont > 0;

  if (set)
    FcFontSetDestroy (set);
  FcObjectSetDestroy (objects);
  FcPatternDestroy (pattern);
  return found;
}

/* each of `families` (NULL-terminated) installed, or the test skipped */
static gboolean
need_fonts (const char *const *families)
{
  for (const char *const *f = families; *f; f++)
    if (!have_family (*f))
      {
        g_autofree char *why = g_strdup_printf ("the system has no %s", *f);

        g_test_skip (why);
        return FALSE;
      }
  return TRUE;
}

static void
save_shot (GBytes *pixels, int width, int height, gsize stride, const char *name)
{
  const char *shots = g_getenv ("PDF_TEST_SHOTS");
  const guint8 *src = g_bytes_get_data (pixels, NULL);
  g_autoptr (GdkPixbuf) pixbuf = NULL;
  g_autofree char *path = NULL;
  g_autoptr (GError) error = NULL;
  guint8 *dst;
  int dst_stride;

  if (!shots)
    return;
  g_mkdir_with_parents (shots, 0755);
  pixbuf = gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, width, height);
  dst = gdk_pixbuf_get_pixels (pixbuf);
  dst_stride = gdk_pixbuf_get_rowstride (pixbuf);
  /* B G R A on white: opaque, so the colours as they are */
  for (int y = 0; y < height; y++)
    for (int x = 0; x < width; x++)
      {
        const guint8 *s = src + y * stride + 4 * x;
        guint8 *d = dst + y * dst_stride + 3 * x;

        d[0] = s[2], d[1] = s[1], d[2] = s[0];
      }
  path = g_build_filename (shots, name, NULL);
  if (!gdk_pixbuf_save (pixbuf, path, "png", &error, NULL))
    g_printerr ("%s: %s\n", path, error->message);
}

/* a font of the system has `c` */
static gboolean
system_has (gunichar c)
{
  FcCharSet *chars = FcCharSetCreate ();
  FcPattern *pattern = FcPatternBuild (NULL, FC_SCALABLE, FcTypeBool, FcTrue, (char *) NULL);
  FcObjectSet *objects = FcObjectSetBuild (FC_FAMILY, (char *) NULL);
  FcFontSet *set;
  gboolean found;

  FcCharSetAddChar (chars, c);
  FcPatternAddCharSet (pattern, FC_CHARSET, chars);
  set = FcFontList (NULL, pattern, objects);
  found = set && set->nfont > 0;
  if (set)
    FcFontSetDestroy (set);
  FcObjectSetDestroy (objects);
  FcPatternDestroy (pattern);
  FcCharSetDestroy (chars);
  return found;
}

/* every letter of `page` drawn (each but spaces has ink in its box); `name`: for the messages and the PNG. The page
 * has at least `min_letters` of them. A letter no font of the system has (VibeOS's Droid Sans Fallback has 3 of
 * Korean's 11,172 syllables) is not asked for, only noted. */
static void
assert_drawn (PdfEngine *engine, int page, const char *name, gsize min_letters)
{
  double page_width, page_height;
  int width, height;
  gsize stride = 0, n = 0, letters = 0;
  g_autoptr (GBytes) pixels = NULL;
  g_autofree gunichar *chars = NULL;
  g_autofree char *shot = NULL;
  const guint8 *data;
  GString *missing = g_string_new (NULL), *no_font = g_string_new (NULL);

  pdf_engine_page_size (engine, page, &page_width, &page_height);
  width = (int) ceil (page_width * SCALE);
  height = (int) ceil (page_height * SCALE);
  pixels = pdf_engine_render (engine, page, width, height, 0, 0, width, height, &stride);
  g_assert_nonnull (pixels);
  data = g_bytes_get_data (pixels, NULL);
  shot = g_strdup_printf ("fonts-%s-%d.png", name, page + 1);
  save_shot (pixels, width, height, stride, shot);
  chars = pdf_engine_page_chars (engine, page, &n);
  for (gsize i = 0; i < n; i++)
    {
      g_autoptr (GArray) rects = NULL;
      int ink = 0;

      if (!chars[i] || g_unichar_isspace (chars[i]) || chars[i] == 0x200B)
        continue;
      letters++;
      rects = pdf_engine_text_rects (engine, page, i, 1);
      for (guint r = 0; r < rects->len; r++)
        {
          PdfRect *rect = &g_array_index (rects, PdfRect, r);
          int x0 = MAX (0, (int) floor (rect->x * SCALE)), y0 = MAX (0, (int) floor (rect->y * SCALE));
          int x1 = MIN (width, (int) ceil ((rect->x + rect->width) * SCALE));
          int y1 = MIN (height, (int) ceil ((rect->y + rect->height) * SCALE));

          for (int y = y0; y < y1; y++)
            for (int x = x0; x < x1; x++)
              {
                const guint8 *p = data + y * stride + 4 * x;

                ink += (p[0] + p[1] + p[2]) < 3 * 160;
              }
        }
      if (ink < 2)
        g_string_append_printf (system_has (chars[i]) ? missing : no_font, " U+%04X", chars[i]);
    }
  if (missing->len)
    g_error ("%s, page %d: not drawn:%s", name, page + 1, missing->str);
  if (no_font->len)
    g_test_message ("%s, page %d: no font of the system has:%s", name, page + 1, no_font->str);
  g_string_free (missing, TRUE);
  g_string_free (no_font, TRUE);
  g_assert_cmpuint (letters, >=, min_letters);
}

static PdfEngine *
open_file (const char *path)
{
  PdfEngineStatus status = PDF_ENGINE_FAILED;
  PdfEngine *engine = pdf_engine_open (path, NULL, &status);

  g_assert_cmpint (status, ==, PDF_ENGINE_OK);
  g_assert_nonnull (engine);
  return engine;
}

static PdfEngine *
open_pdf (void)
{
  g_autofree char *path = g_build_filename (dir, "fonts.pdf", NULL);
  PdfEngine *engine = open_file (path);

  g_assert_cmpint (pdf_engine_n_pages (engine), ==, 4);
  return engine;
}

/* a book laid out in the reader's default style (the book's own font) */
static void
lay_out (PdfEngine *engine)
{
  PdfTextStyle style = { .size = 18, .margins = PDF_MARGINS_NORMAL, .spacing = PDF_SPACING_NORMAL, .justify = TRUE,
                         .hyphenate = FALSE };
  g_autofree char *css = pdf_style_css (&style);
  PdfReflow reflow = { BOOK_WIDTH, BOOK_HEIGHT, 18, css };

  g_assert_true (pdf_engine_is_reflowable (engine));
  pdf_engine_layout (engine, &reflow);
}

static void
test_standard (void)
{
  PdfEngine *engine = open_pdf ();
  g_autofree char *text = pdf_engine_page_text (engine, 0);

  /* Symbol's Greek as its letters; ZapfDingbats' ticks are drawn, but MuPDF gives them no characters (their glyph
   * names, a20 and so on, are not Unicode's) */
  g_assert_nonnull (strstr (text, "Courier-BoldOblique: Hamburgefonstiv"));
  g_assert_nonnull (strstr (text, "αβγδπΣ"));
  assert_drawn (engine, 0, "pdf", 13 * 30 + 11);
  pdf_engine_free (engine);
}

static void
test_russian (void)
{
  PdfEngine *engine = open_pdf ();
  g_autofree char *text = pdf_engine_page_text (engine, 1);

  g_assert_nonnull (strstr (text, "Съешь же этих мягких французских булок"));
  assert_drawn (engine, 1, "pdf", 3 * 40);
  pdf_engine_free (engine);
}

static void
test_hebrew (void)
{
  static const char *const fonts[] = { "DejaVu Sans", NULL };
  PdfEngine *engine;

  if (!need_fonts (fonts))
    return;
  engine = open_pdf ();
  assert_drawn (engine, 2, "pdf", 8);
  /* the file says it is read so */
  g_assert_true (pdf_engine_is_right_to_left (engine));
  pdf_engine_free (engine);
}

/* a system font with Chinese and Japanese (VibeOS's: Droid Sans Fallback, which has no Korean; a PC's: Noto CJK) */
static gboolean
need_cjk (void)
{
  if (system_has (0x4E2D) && system_has (0x3042))
    return TRUE;
  g_test_skip ("the system has no font with Chinese and Japanese");
  return FALSE;
}

static void
test_cjk (void)
{
  PdfEngine *engine;
  g_autofree char *text = NULL;

  if (!need_cjk ())
    return;
  engine = open_pdf ();
  text = pdf_engine_page_text (engine, 3);
  g_assert_nonnull (strstr (text, "中文简体字"));
  g_assert_nonnull (strstr (text, "繁體中文字"));
  g_assert_nonnull (strstr (text, "日本語のテキスト"));
  g_assert_nonnull (strstr (text, "한국어"));
  assert_drawn (engine, 3, "pdf", 5 + 5 + 8 + 6);
  pdf_engine_free (engine);
}

/* the Hebrew book: its letters, which the book's own font (MuPDF's serif) has not */
static void
test_book_hebrew (void)
{
  static const char *const fonts[] = { "DejaVu Sans", NULL };
  g_autofree char *path = g_build_filename (dir, "book-he.fb2", NULL);
  PdfEngine *engine;
  gsize letters = 0;

  if (!need_fonts (fonts))
    return;
  engine = open_file (path);
  lay_out (engine);
  for (int page = 0; page < MIN (3, pdf_engine_n_pages (engine)); page++)
    {
      gsize n = 0;
      g_autofree gunichar *chars = pdf_engine_page_chars (engine, page, &n);

      assert_drawn (engine, page, "book-he", 0);
      letters += n;
    }
  g_assert_cmpuint (letters, >, 100);
  pdf_engine_free (engine);
}

/* a text file of scripts and symbols the book's own font has not */
static void
test_text_scripts (void)
{
  static const char *const fonts[] = { "DejaVu Sans", NULL };
  static const char text[] = "Scripts and symbols\n\n"
                             "中文简体字 日本語のテキスト 한국어 텍스트\n\n"
                             "שלום עולם\n\n"
                             "مرحبا بالعالم\n\n"
                             "Ελληνικά → ∑ ∞ ✓ ★ 😀\n";
  g_autofree char *tmp = g_dir_make_tmp ("test-fonts-XXXXXX", NULL);
  g_autofree char *path = g_build_filename (tmp, "scripts.txt", NULL);
  g_autofree char *drawn = NULL;
  PdfEngine *engine;

  if (!need_fonts (fonts) || !need_cjk ())
    {
      g_rmdir (tmp);
      return;
    }
  g_assert_true (g_file_set_contents (path, text, -1, NULL));
  engine = open_file (path);
  lay_out (engine);
  drawn = pdf_engine_page_text (engine, 0);
  g_assert_nonnull (strstr (drawn, "😀"));
  assert_drawn (engine, 0, "text", 60);
  pdf_engine_free (engine);
  g_unlink (path);
  g_rmdir (tmp);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_assert_cmpint (argc, ==, 2);
  dir = argv[1];
  g_test_add_func ("/fonts/standard", test_standard);
  g_test_add_func ("/fonts/russian", test_russian);
  g_test_add_func ("/fonts/hebrew", test_hebrew);
  g_test_add_func ("/fonts/cjk", test_cjk);
  g_test_add_func ("/fonts/book-hebrew", test_book_hebrew);
  g_test_add_func ("/fonts/text-scripts", test_text_scripts);
  return g_test_run ();
}
