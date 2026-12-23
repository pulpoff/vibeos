/* A book's text style (pdf-style.c): the style sheet for each choice, the page a book is laid out to in a view, and
 * when a view's new size lays it out again */
#include <string.h>

#include "../src/pdf-layout.h"
#include "../src/pdf-style.h"

static gboolean
has (const char *css, const char *part)
{
  if (strstr (css, part))
    return TRUE;
  g_printerr ("no \"%s\" in %s\n", part, css);
  return FALSE;
}

static void
test_css (void)
{
  PdfTextStyle style = { .size = 18, .margins = PDF_MARGINS_NORMAL, .spacing = PDF_SPACING_NORMAL,
                         .justify = TRUE, .hyphenate = TRUE };
  g_autofree char *normal = pdf_style_css (&style), *narrow = NULL, *chosen = NULL, *bad = NULL;

  /* the reader's margins (the page's), the book's own dropped; its line spacing; justified and hyphenated; its font */
  g_assert_true (has (normal, "@page{margin:1.05em 1.40em !important}"));
  g_assert_true (has (normal, "body,FictionBook{margin:0 !important"));
  g_assert_true (has (normal, "line-height:1.40 !important"));
  g_assert_true (has (normal, "p{text-align:justify !important}"));
  g_assert_true (has (normal, "*{hyphens:auto !important}"));
  g_assert_null (strstr (normal, "font-family"));

  style.margins = PDF_MARGINS_NARROW;
  style.spacing = PDF_SPACING_LOOSE;
  style.justify = FALSE;
  style.hyphenate = FALSE;
  style.font = "DejaVu Serif";
  narrow = pdf_style_css (&style);
  g_assert_true (has (narrow, "@page{margin:0.50em 0.60em !important}"));
  g_assert_true (has (narrow, "line-height:1.85 !important"));
  g_assert_true (has (narrow, "p{text-align:left !important}"));
  g_assert_true (has (narrow, "*{hyphens:manual !important}"));
  g_assert_true (has (narrow, "font-family:\"DejaVu Serif\" !important"));
  /* code keeps a monospaced font */
  g_assert_true (has (narrow, "pre,pre *,code,kbd,samp,tt{font-family:monospace !important}"));

  /* a font's name never ends the rule it is in; numbers never with a decimal comma */
  style.font = "Evil\"}body{color:red";
  chosen = pdf_style_css (&style);
  g_assert_null (strstr (chosen, "}body{color"));
  style.margins = 99;
  style.spacing = -1;
  bad = pdf_style_css (&style);
  g_assert_true (has (bad, "@page{margin:1.95em 2.60em !important}"));
  g_assert_true (has (bad, "line-height:1.20 !important"));
}

static void
test_page (void)
{
  double w, h, g = PDF_LAYOUT_GAP;

  /* a phone upright: the width less the gaps, the height less the bar and the gaps */
  pdf_style_page (360, 760, 64, 0, FALSE, &w, &h);
  g_assert_cmpfloat (w, ==, 360 - 2 * g);
  g_assert_cmpfloat (h, ==, 760 - 64 - 2 * g);
  /* a tablet on its side, two pages */
  pdf_style_page (1280, 800, 64, 0, TRUE, &w, &h);
  g_assert_cmpfloat (w, ==, (1280 - 3 * g) / 2);
  /* never smaller than a page can be */
  pdf_style_page (50, 50, 64, 0, FALSE, &w, &h);
  g_assert_cmpfloat (w, ==, 120);
  g_assert_cmpfloat (h, ==, 160);
}

static void
test_changed (void)
{
  /* the same: nothing; another width (a rotation, the window's): again */
  g_assert_false (pdf_style_page_changed (344, 680, 344, 680));
  g_assert_true (pdf_style_page_changed (344, 680, 680, 344));
  /* less room (the keyboard): again, the page would not fit */
  g_assert_true (pdf_style_page_changed (344, 680, 344, 600));
  /* a little more (full screen): as it is; much more: again */
  g_assert_false (pdf_style_page_changed (344, 680, 344, 744));
  g_assert_true (pdf_style_page_changed (344, 400, 344, 680));
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/style/css", test_css);
  g_test_add_func ("/style/page", test_page);
  g_test_add_func ("/style/changed", test_changed);
  return g_test_run ();
}
