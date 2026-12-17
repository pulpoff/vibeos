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
  return g_test_run ();
}
