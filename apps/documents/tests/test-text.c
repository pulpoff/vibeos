/* pdf-text: a page's lines joined into paragraphs again (Text view) */
#include "../src/pdf-text.h"

#define REFLOW(in, expected) G_STMT_START { \
    g_autofree char *got = pdf_text_reflow (in); \
    g_assert_cmpstr (got, ==, expected); \
  } G_STMT_END

static void
test_paragraphs (void)
{
  /* a heading, a paragraph of three lines whose last is short, and the next paragraph */
  REFLOW ("Chapter 1: Finding your way\r\n"
          "Start with the Big Dipper. Its two end stars point the way to the north\r\n"
          "star, five times the distance between them. Once you have it, you know\r\n"
          "where north is.\r\n"
          "Sit somewhere comfortable and give your eyes twenty minutes to get used\r\n"
          "to the dark, as the guide said.",
          "Chapter 1: Finding your way\n"
          "Start with the Big Dipper. Its two end stars point the way to the north star, five times the distance "
          "between them. Once you have it, you know where north is.\n"
          "Sit somewhere comfortable and give your eyes twenty minutes to get used to the dark, as the guide said.");
  /* an empty line always ends one */
  REFLOW ("one long line of text that goes on and on\r\n\r\nand another", "one long line of text that goes on and on\nand another");
  REFLOW ("", "");
  REFLOW (NULL, "");
  REFLOW ("\r\n\r\n", "");
}

static void
test_hyphens (void)
{
  /* PDFium's mark for a broken word, and a soft hyphen: joined without them */
  REFLOW ("a long line about the history of astro\x02\r\nnomy and its instruments", "a long line about the history of astronomy and its instruments");
  REFLOW ("a long line about the history of astro\xc2\xad\r\nnomy and its instruments", "a long line about the history of astronomy and its instruments");
  /* a real hyphen stays, and the line goes on without a space */
  REFLOW ("a long line about one of the stars that are blue-\r\nwhite and hot", "a long line about one of the stars that are blue-white and hot");
  /* newer PDFium's mark (U+FFFE), which it also puts inside a line it joined itself (R's NEWS.pdf, 2025): nothing */
  REFLOW ("a long line about the history of astro\xef\xbf\xbe\r\nnomy and its instruments", "a long line about the history of astronomy and its instruments");
  REFLOW ("package metadata now also pro\xef\xbf\xbevide package DOIs", "package metadata now also provide package DOIs");
}

/* what a font without a Unicode map leaves (R's NEWS.pdf, TeX in T1 fonts): no character a font cannot draw */
static void
test_unmapped (void)
{
  /* a control character opening a line before a space: a bullet, and a list item */
  REFLOW ("NEW FEATURES:\r\n"
          "\xc2\x88 as.integer(rl) and hence as.raw(rl) now work for a list of raw(1) elements\r\n"
          "\xc2\x88 graphics' grid() gains optional argument nintLog.",
          "NEW FEATURES:\n"
          "\xe2\x80\xa2 as.integer(rl) and hence as.raw(rl) now work for a list of raw(1) elements\n"
          "\xe2\x80\xa2 graphics' grid() gains optional argument nintLog.");
  /* T1's quotes, dashes and ligatures */
  REFLOW ("a \x10" "bare bones\x11 interface, 1\x15" "2, \x1c" "ve e\x1b" "ects on the \x1d" "oor",
          "a \xe2\x80\x9c" "bare bones\xe2\x80\x9d interface, 1\xe2\x80\x93" "2, five effects on the floor");
  /* any other control character: nothing */
  REFLOW ("odd\x01 codes\xc2\x9f here", "odd codes here");
}

static void
test_items (void)
{
  REFLOW ("Things to bring along on the night out with the binoculars:\r\n"
          "\xe2\x80\xa2 a red torch\r\n"
          "\xe2\x80\xa2 a warm coat and something to sit on\r\n"
          "1. the guide\r\n"
          "- a notebook",
          "Things to bring along on the night out with the binoculars:\n"
          "\xe2\x80\xa2 a red torch\n"
          "\xe2\x80\xa2 a warm coat and something to sit on\n"
          "1. the guide\n"
          "- a notebook");
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/text/paragraphs", test_paragraphs);
  g_test_add_func ("/text/hyphens", test_hyphens);
  g_test_add_func ("/text/items", test_items);
  g_test_add_func ("/text/unmapped", test_unmapped);
  return g_test_run ();
}
