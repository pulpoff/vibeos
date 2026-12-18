/* The grid's layout (gal-grid-layout.h): columns that fill the width on a phone, a turned phone and a tablet, days
 * under their headers, and finding the item at a point. */
#include "gal-grid-layout.h"

#include <math.h>

static void
test_columns (void)
{
  GalGridLayout l;
  int columns;
  double tile;
  struct { double width; int columns; } phone[] = {
    { 360, 4 },     /* a phone upright (720×1520 at 2×) */
    { 393, 4 },
    { 412, 4 },
    { 760, 8 },     /* turned */
    { 800, 9 },     /* a tablet at 2×, upright (1600×2560) */
    { 1280, 15 },   /* and turned */
  };

  gal_grid_layout_init (&l);
  for (guint i = 0; i < G_N_ELEMENTS (phone); i++)
    {
      gal_grid_layout_columns (&l, phone[i].width, &columns, &tile);
      g_assert_cmpint (columns, ==, phone[i].columns);
      /* the tiles and the gaps fill the width between the margins exactly, each tile at least the target */
      g_assert_cmpfloat_with_epsilon (columns * tile + (columns - 1) * l.gap + 2 * l.margin, phone[i].width, 1e-9);
      g_assert_cmpfloat (tile, >=, l.target);
      g_assert_cmpfloat (tile, <, l.target + l.gap + l.target / columns + 1);
    }
  /* a tablet's larger tiles */
  l.target = 110;
  gal_grid_layout_columns (&l, 800, &columns, &tile);
  g_assert_cmpint (columns, ==, 6);
  gal_grid_layout_columns (&l, 1280, &columns, &tile);
  g_assert_cmpint (columns, ==, 10);
  /* never fewer than three, however narrow */
  gal_grid_layout_columns (&l, 200, &columns, &tile);
  g_assert_cmpint (columns, ==, 3);
  g_assert_cmpfloat (tile, >, 0);
  gal_grid_layout_clear (&l);
}

static void
test_days (void)
{
  GalGridLayout l;
  /* 6 items on one day, 1 the day before, 5 the day before that */
  int days[] = { 3, 3, 3, 3, 3, 3, 2, 1, 1, 1, 1, 1 };
  GalLine *line;
  double x, y, w, h;

  gal_grid_layout_init (&l);
  gal_grid_layout_build (&l, 360, days, G_N_ELEMENTS (days));
  g_assert_cmpint (l.columns, ==, 4);
  /* header, 4, 2; header, 1; header, 4, 1 */
  g_assert_cmpuint (l.lines->len, ==, 8);
  line = &g_array_index (l.lines, GalLine, 0);
  g_assert_cmpint (line->kind, ==, GAL_LINE_HEADER);
  g_assert_cmpint (line->first, ==, 0);
  g_assert_cmpint (line->count, ==, 6);
  line = &g_array_index (l.lines, GalLine, 2);
  g_assert_cmpint (line->kind, ==, GAL_LINE_ROW);
  g_assert_cmpint (line->first, ==, 4);
  g_assert_cmpint (line->count, ==, 2);
  line = &g_array_index (l.lines, GalLine, 3);
  g_assert_cmpint (line->kind, ==, GAL_LINE_HEADER);
  g_assert_cmpint (line->first, ==, 6);
  line = &g_array_index (l.lines, GalLine, 7);
  g_assert_cmpint (line->first, ==, 11);
  g_assert_cmpint (line->count, ==, 1);
  g_assert_cmpfloat_with_epsilon (l.height, line->y + l.tile + l.bottom, 1e-9);
  /* the lines go down without overlapping, a gap between a day's rows */
  for (guint i = 1; i < l.lines->len; i++)
    {
      GalLine *a = &g_array_index (l.lines, GalLine, i - 1), *b = &g_array_index (l.lines, GalLine, i);

      g_assert_cmpfloat (b->y, >=, a->y + a->height - 1e-9);
      if (a->kind == GAL_LINE_ROW && b->kind == GAL_LINE_ROW)
        g_assert_cmpfloat_with_epsilon (b->y - a->y - a->height, l.gap, 1e-9);
    }
  /* items' boxes, and back from a point */
  for (int i = 0; i < (int) G_N_ELEMENTS (days); i++)
    {
      g_assert_true (gal_grid_layout_item_rect (&l, i, &x, &y, &w, &h));
      g_assert_cmpint (gal_grid_layout_item_at (&l, x + 1, y + 1), ==, i);
      g_assert_cmpint (gal_grid_layout_item_at (&l, x + w - 1, y + h - 1), ==, i);
      /* the gap after it is nothing */
      g_assert_cmpint (gal_grid_layout_item_at (&l, x + w + l.gap / 2, y + 1), ==, -1);
    }
  g_assert_false (gal_grid_layout_item_rect (&l, 12, &x, &y, &w, &h));
  /* a header is nothing; the right of a short row is nothing */
  g_assert_cmpint (gal_grid_layout_item_at (&l, 100, 10), ==, -1);
  gal_grid_layout_item_rect (&l, 6, &x, &y, &w, &h);
  g_assert_cmpint (gal_grid_layout_item_at (&l, 300, y + 5), ==, -1);
  /* the line at a scroll offset */
  gal_grid_layout_item_rect (&l, 9, &x, &y, &w, &h);
  g_assert_cmpuint (gal_grid_layout_line_at (&l, y + 3), ==, 6);
  g_assert_cmpuint (gal_grid_layout_line_of (&l, 9), ==, 6);
  g_assert_cmpuint (gal_grid_layout_line_of (&l, 6), ==, 4);
  g_assert_cmpuint (gal_grid_layout_line_of (&l, 0), ==, 1);
  g_assert_cmpuint (gal_grid_layout_line_at (&l, 1e9), ==, l.lines->len);

  /* without headers: rows only */
  gal_grid_layout_build (&l, 360, NULL, G_N_ELEMENTS (days));
  g_assert_cmpuint (l.lines->len, ==, 3);
  g_assert_true (gal_grid_layout_item_rect (&l, 11, &x, &y, &w, &h));
  g_assert_cmpint (gal_grid_layout_item_at (&l, x + 2, y + 2), ==, 11);
  /* nothing at all */
  gal_grid_layout_build (&l, 360, NULL, 0);
  g_assert_cmpuint (l.lines->len, ==, 0);
  g_assert_cmpint (gal_grid_layout_item_at (&l, 10, 10), ==, -1);
  gal_grid_layout_clear (&l);
}

static void
test_many (void)
{
  GalGridLayout l;
  int n = 50000, *days = g_new (int, n);
  double x, y, w, h;

  /* fifty thousand photos, three a day: still exact, still found by a search */
  for (int i = 0; i < n; i++)
    days[i] = 100000 - i / 3;
  gal_grid_layout_init (&l);
  gal_grid_layout_build (&l, 412, days, n);
  for (int i = 0; i < n; i += 997)
    {
      g_assert_true (gal_grid_layout_item_rect (&l, i, &x, &y, &w, &h));
      g_assert_cmpint (gal_grid_layout_item_at (&l, x + w / 2, y + h / 2), ==, i);
    }
  gal_grid_layout_clear (&l);
  g_free (days);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/grid-layout/columns", test_columns);
  g_test_add_func ("/grid-layout/days", test_days);
  g_test_add_func ("/grid-layout/many", test_many);
  return g_test_run ();
}
