/* pdf-layout: pages fitting a phone's width and a tablet's, spreads, page by page, the zoom, a book read right to left,
 * and the place a reader was at kept through a rotation, a resize, spreads coming and going, and the bars hiding. */
#include <math.h>

#include "../src/pdf-layout.h"

static PdfLayout *
layout_new (int n, gboolean letter_last)
{
  PdfLayout *layout = pdf_layout_new ();
  g_autofree double *sizes = g_new (double, 2 * n);

  for (int i = 0; i < n; i++)
    {
      sizes[2 * i] = 595;
      sizes[2 * i + 1] = 842;
    }
  if (letter_last)
    {
      /* a landscape page at the end */
      sizes[2 * (n - 1)] = 842;
      sizes[2 * (n - 1) + 1] = 595;
    }
  pdf_layout_set_pages (layout, n, sizes);
  return layout;
}

static void
test_continuous (void)
{
  PdfLayout *layout = layout_new (5, TRUE);
  PdfBox b0, b1, b4;
  double w, h;
  int first, last;

  /* a phone upright: the pages as wide as the window, the bar's room over the first */
  pdf_layout_set_viewport (layout, 360, 760, 56, 0);
  pdf_layout_get_box (layout, 0, &b0);
  pdf_layout_get_box (layout, 1, &b1);
  pdf_layout_get_box (layout, 4, &b4);
  /* the widest page fits: the landscape one at the end is the widest, so the upright ones are narrower, centred */
  g_assert_cmpfloat_with_epsilon (b4.width, 360, 1e-6);
  g_assert_cmpfloat_with_epsilon (b0.width, 360 * 595.0 / 842, 1e-6);
  g_assert_cmpfloat_with_epsilon (b0.height, 360, 1e-6);
  g_assert_cmpfloat_with_epsilon (b0.x, (360 - b0.width) / 2, 1e-6);
  g_assert_cmpfloat_with_epsilon (b0.y, 56 + PDF_LAYOUT_GAP, 1e-6);
  g_assert_cmpfloat_with_epsilon (b1.y, b0.y + b0.height + PDF_LAYOUT_GAP, 1e-6);
  pdf_layout_get_size (layout, &w, &h);
  g_assert_cmpfloat (w, ==, 360);
  g_assert_cmpfloat_with_epsilon (h, b4.y + b4.height + PDF_LAYOUT_GAP, 1e-6);
  /* what the window shows at the top, and further down */
  g_assert_true (pdf_layout_get_visible (layout, 0, 0, &first, &last));
  g_assert_cmpint (first, ==, 0);
  g_assert_cmpint (last, ==, 1);
  g_assert_cmpint (pdf_layout_get_current (layout, 0, 0), ==, 0);
  g_assert_cmpint (pdf_layout_get_current (layout, 0, b1.y - 56), ==, 1);
  g_assert_cmpint (pdf_layout_page_at (layout, 100, b1.y + 10), ==, 1);
  g_assert_cmpint (pdf_layout_page_at (layout, 100, b1.y - 2), ==, -1);
  /* zoomed in twice: everything twice as large, the gaps too */
  pdf_layout_set_zoom (layout, 2);
  pdf_layout_get_box (layout, 1, &b1);
  g_assert_cmpfloat_with_epsilon (b1.y, 2 * (b0.y + b0.height + PDF_LAYOUT_GAP), 1e-6);
  pdf_layout_get_size (layout, &w, NULL);
  g_assert_cmpfloat (w, ==, 720);
  pdf_layout_set_zoom (layout, 100);
  g_assert_cmpfloat (pdf_layout_get_zoom (layout), ==, PDF_LAYOUT_MAX_ZOOM);
  pdf_layout_set_zoom (layout, 0.1);
  g_assert_cmpfloat (pdf_layout_get_zoom (layout), ==, PDF_LAYOUT_MIN_ZOOM);
  pdf_layout_free (layout);
}

static void
test_spreads (void)
{
  PdfLayout *layout = layout_new (6, FALSE);
  PdfBox b0, b1, b2, b5;
  double column = (1280 - PDF_LAYOUT_GAP) / 2.0;
  int first, last;

  /* a tablet on its side: the cover alone, then pairs meeting in the middle, the last page alone */
  pdf_layout_set_spreads (layout, TRUE);
  pdf_layout_set_viewport (layout, 1280, 800, 56, 0);
  g_assert_cmpint (pdf_layout_get_n_slots (layout), ==, 4);
  pdf_layout_get_slot_pages (layout, 1, &first, &last);
  g_assert_cmpint (first, ==, 1);
  g_assert_cmpint (last, ==, 2);
  pdf_layout_get_slot_pages (layout, 3, &first, &last);
  g_assert_cmpint (first, ==, 5);
  g_assert_cmpint (last, ==, 5);
  pdf_layout_get_box (layout, 0, &b0);
  pdf_layout_get_box (layout, 1, &b1);
  pdf_layout_get_box (layout, 2, &b2);
  pdf_layout_get_box (layout, 5, &b5);
  g_assert_cmpfloat_with_epsilon (b0.width, column, 1e-6);
  g_assert_cmpfloat_with_epsilon (b0.x, (1280 - column) / 2, 1e-6);
  g_assert_cmpfloat_with_epsilon (b1.x + b1.width, column, 1e-6);
  g_assert_cmpfloat_with_epsilon (b2.x, column + PDF_LAYOUT_GAP, 1e-6);
  g_assert_cmpfloat (b1.y, ==, b2.y);
  g_assert_cmpint (pdf_layout_get_slot (layout, 2), ==, 1);
  g_assert_cmpint (pdf_layout_get_current (layout, 0, b2.y), ==, 1);
  /* two pages: no cover alone */
  {
    PdfLayout *two = layout_new (2, FALSE);

    pdf_layout_set_spreads (two, TRUE);
    pdf_layout_set_viewport (two, 1280, 800, 0, 0);
    g_assert_cmpint (pdf_layout_get_n_slots (two), ==, 1);
    pdf_layout_free (two);
  }
  /* a book laid out to the window: pairs from its first page */
  pdf_layout_set_natural (layout, TRUE);
  g_assert_cmpint (pdf_layout_get_n_slots (layout), ==, 3);
  pdf_layout_get_slot_pages (layout, 0, &first, &last);
  g_assert_cmpint (first, ==, 0);
  g_assert_cmpint (last, ==, 1);
  pdf_layout_free (layout);
}

static void
test_paged (void)
{
  PdfLayout *layout = layout_new (4, FALSE);
  PdfBox b0, b1;
  double x, y, w, h;

  pdf_layout_set_paged (layout, TRUE);
  pdf_layout_set_viewport (layout, 360, 760, 0, 0);
  pdf_layout_get_size (layout, &w, &h);
  g_assert_cmpfloat (w, ==, 4 * 360);
  g_assert_cmpfloat (h, ==, 760);
  pdf_layout_get_box (layout, 0, &b0);
  pdf_layout_get_box (layout, 1, &b1);
  /* each page whole in the window, in the middle of its screen */
  g_assert_cmpfloat_with_epsilon (b0.width, 360 - 2 * PDF_LAYOUT_GAP, 1e-6);
  g_assert_cmpfloat (b0.y + b0.height, <=, 760);
  g_assert_cmpfloat_with_epsilon (b1.x - b0.x, 360, 1e-6);
  g_assert_cmpfloat (pdf_layout_get_slot_x (layout, 2), ==, 720);
  g_assert_cmpint (pdf_layout_get_current (layout, 720, 0), ==, 2);
  g_assert_cmpint (pdf_layout_get_current (layout, 720 + 170, 0), ==, 2);
  g_assert_cmpint (pdf_layout_get_current (layout, 720 + 190, 0), ==, 3);
  /* turned sideways: the page fits the height */
  pdf_layout_set_viewport (layout, 760, 360, 0, 0);
  pdf_layout_get_box (layout, 0, &b0);
  g_assert_cmpfloat_with_epsilon (b0.height, 360 - 2 * PDF_LAYOUT_GAP, 1e-6);
  /* zoomed in: a screen is twice as wide, and the scroll can be kept within one */
  pdf_layout_set_zoom (layout, 2);
  x = 5000;
  y = 5000;
  pdf_layout_clamp_to_slot (layout, 1, &x, &y);
  g_assert_cmpfloat (x, ==, 2 * 760 + 2 * 760 - 760);
  g_assert_cmpfloat (y, ==, 360);
  x = -10;
  pdf_layout_clamp_to_slot (layout, 1, &x, NULL);
  g_assert_cmpfloat (x, ==, 2 * 760);
  pdf_layout_free (layout);
}

/* right to left (a book in Hebrew): a spread's first page on the right; page by page, the first screen the rightmost,
 * the next to its left, the place and the visible pages found there */
static void
test_right_to_left (void)
{
  PdfLayout *layout = layout_new (5, FALSE);
  PdfBox b0, b1, b2, b4;
  PdfPlace place = { 2, 0, 0.5 }, now;
  double x, y, w;
  int first, last;

  /* a book on a tablet on its side, page by page: pages 0 and 1, 2 and 3, then 4 */
  pdf_layout_set_natural (layout, TRUE);
  pdf_layout_set_spreads (layout, TRUE);
  pdf_layout_set_paged (layout, TRUE);
  pdf_layout_set_viewport (layout, 1600, 1000, 0, 0);
  pdf_layout_set_right_to_left (layout, TRUE);
  g_assert_true (pdf_layout_get_right_to_left (layout));
  g_assert_cmpint (pdf_layout_get_n_slots (layout), ==, 3);
  pdf_layout_get_size (layout, &w, NULL);
  g_assert_cmpfloat (w, ==, 3 * 1600);
  pdf_layout_get_box (layout, 0, &b0);
  pdf_layout_get_box (layout, 1, &b1);
  pdf_layout_get_box (layout, 2, &b2);
  pdf_layout_get_box (layout, 4, &b4);
  /* the first spread on the rightmost screen, its first page on the right */
  g_assert_cmpfloat (b0.x, >=, 2 * 1600);
  g_assert_cmpfloat (b1.x + b1.width, <=, b0.x);
  g_assert_cmpfloat (b1.x, >=, 2 * 1600);
  /* the next spread to its left; the last page alone on the leftmost */
  g_assert_cmpfloat (b2.x, >=, 1600);
  g_assert_cmpfloat (b2.x + b2.width, <=, 2 * 1600);
  g_assert_cmpfloat (b4.x + b4.width, <=, 1600);
  g_assert_cmpint (pdf_layout_get_screen (layout, 0), ==, 2);
  g_assert_cmpint (pdf_layout_get_screen (layout, 2), ==, 0);
  g_assert_cmpfloat (pdf_layout_get_slot_x (layout, 0), ==, 2 * 1600);
  g_assert_cmpfloat (pdf_layout_get_slot_x (layout, 1), ==, 1600);
  g_assert_cmpint (pdf_layout_get_current (layout, 2 * 1600, 0), ==, 0);
  g_assert_cmpint (pdf_layout_get_current (layout, 1600, 0), ==, 2);
  g_assert_cmpint (pdf_layout_get_current (layout, 0, 0), ==, 4);
  g_assert_true (pdf_layout_get_visible (layout, 1600, 0, &first, &last));
  g_assert_cmpint (first, ==, 2);
  g_assert_cmpint (last, ==, 3);
  /* the place found where it is shown */
  pdf_layout_scroll_for (layout, &place, &x, &y);
  g_assert_cmpfloat (x, ==, 1600);
  pdf_layout_get_place (layout, x, y, &now);
  g_assert_cmpint (now.page, ==, 2);
  /* scrolled: a spread a row, its first page on the right */
  pdf_layout_set_paged (layout, FALSE);
  pdf_layout_get_box (layout, 0, &b0);
  pdf_layout_get_box (layout, 1, &b1);
  g_assert_cmpfloat (b1.x + b1.width, <=, b0.x);
  g_assert_cmpfloat (b0.y, ==, b1.y);
  /* left to right again */
  pdf_layout_set_right_to_left (layout, FALSE);
  pdf_layout_get_box (layout, 0, &b0);
  pdf_layout_get_box (layout, 1, &b1);
  g_assert_cmpfloat (b0.x + b0.width, <=, b1.x);
  pdf_layout_free (layout);
}

/* the reader at `place` in one window, then the window changes: the same page, and the same line at the top */
static void
check_kept (PdfLayout *layout, const PdfPlace *was)
{
  PdfPlace now;
  double x, y;

  pdf_layout_scroll_for (layout, was, &x, &y);
  pdf_layout_get_place (layout, x, y, &now);
  g_assert_cmpint (now.page, ==, was->page);
  g_assert_cmpfloat_with_epsilon (now.y, was->y, 1e-6);
}

static void
test_rotate (void)
{
  PdfLayout *layout = layout_new (40, FALSE);
  PdfPlace place, after;
  PdfBox b;
  double x, y;

  /* a phone upright, scrolled to 40% down page 17 */
  pdf_layout_set_viewport (layout, 360, 760, 56, 0);
  pdf_layout_get_box (layout, 17, &b);
  pdf_layout_get_place (layout, 0, b.y + 0.4 * b.height - 56, &place);
  g_assert_cmpint (place.page, ==, 17);
  g_assert_cmpfloat_with_epsilon (place.y, 0.4, 1e-6);
  g_assert_cmpfloat_with_epsilon (place.x, 0.5, 1e-6);
  /* turned sideways, and back */
  pdf_layout_set_viewport (layout, 760, 360, 56, 0);
  check_kept (layout, &place);
  pdf_layout_set_viewport (layout, 360, 760, 56, 0);
  check_kept (layout, &place);
  /* on a tablet, upright, then on its side with spreads (the row page 17 is in starts with it: 1-2, 3-4, ...,
   * 17-18) */
  pdf_layout_set_viewport (layout, 800, 1280, 56, 0);
  check_kept (layout, &place);
  pdf_layout_set_spreads (layout, TRUE);
  pdf_layout_set_viewport (layout, 1280, 800, 56, 0);
  check_kept (layout, &place);
  pdf_layout_set_spreads (layout, FALSE);
  /* zoomed in, to the right side of the page: kept across too */
  pdf_layout_set_viewport (layout, 360, 760, 56, 0);
  pdf_layout_set_zoom (layout, 3);
  pdf_layout_get_box (layout, 17, &b);
  pdf_layout_get_place (layout, b.x + 0.8 * b.width - 180, b.y + 0.25 * b.height - 56, &place);
  g_assert_cmpint (place.page, ==, 17);
  pdf_layout_set_viewport (layout, 760, 360, 56, 0);
  pdf_layout_scroll_for (layout, &place, &x, &y);
  pdf_layout_get_place (layout, x, y, &after);
  g_assert_cmpint (after.page, ==, 17);
  g_assert_cmpfloat_with_epsilon (after.y, 0.25, 1e-6);
  g_assert_cmpfloat_with_epsilon (after.x, 0.8, 1e-6);
  pdf_layout_set_zoom (layout, 1);
  /* the bars hidden (no room kept at the top): the same line stays at the window's top */
  pdf_layout_set_viewport (layout, 360, 760, 0, 0);
  check_kept (layout, &place);
  /* page by page: the same page */
  pdf_layout_set_paged (layout, TRUE);
  pdf_layout_scroll_for (layout, &place, &x, &y);
  g_assert_cmpfloat (x, ==, pdf_layout_get_slot_x (layout, 17));
  g_assert_cmpint (pdf_layout_get_current (layout, x, y), ==, 17);
  pdf_layout_get_place (layout, x, y, &place);
  g_assert_cmpint (place.page, ==, 17);
  pdf_layout_set_viewport (layout, 760, 360, 0, 0);
  pdf_layout_scroll_for (layout, &place, &x, &y);
  g_assert_cmpint (pdf_layout_get_current (layout, x, y), ==, 17);
  /* the ends: the place of the top of the document and of its very end */
  pdf_layout_set_paged (layout, FALSE);
  pdf_layout_get_place (layout, 0, 0, &place);
  g_assert_cmpint (place.page, ==, 0);
  pdf_layout_scroll_for (layout, &place, &x, &y);
  g_assert_cmpfloat (y, ==, 0);
  pdf_layout_free (layout);
}

static void
test_empty (void)
{
  PdfLayout *layout = pdf_layout_new ();
  PdfPlace place;
  double x = 3, y = 4, w, h;

  pdf_layout_set_viewport (layout, 360, 760, 0, 0);
  pdf_layout_get_size (layout, &w, &h);
  g_assert_false (pdf_layout_get_visible (layout, 0, 0, NULL, NULL));
  g_assert_cmpint (pdf_layout_page_at (layout, 1, 1), ==, -1);
  pdf_layout_get_place (layout, 0, 0, &place);
  g_assert_cmpint (place.page, ==, 0);
  pdf_layout_scroll_for (layout, &place, &x, &y);
  g_assert_cmpfloat (x, ==, 0);
  g_assert_cmpfloat (y, ==, 0);
  pdf_layout_free (layout);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/layout/continuous", test_continuous);
  g_test_add_func ("/layout/spreads", test_spreads);
  g_test_add_func ("/layout/paged", test_paged);
  g_test_add_func ("/layout/right-to-left", test_right_to_left);
  g_test_add_func ("/layout/rotate", test_rotate);
  g_test_add_func ("/layout/empty", test_empty);
  return g_test_run ();
}
