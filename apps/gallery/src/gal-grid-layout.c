/* gal-grid-layout (gal-grid-layout.h). */
#include "gal-grid-layout.h"

#include <math.h>

void
gal_grid_layout_init (GalGridLayout *l)
{
  *l = (GalGridLayout) {
    .target = 76, .gap = 8, .margin = 12, .header_height = 52, .top = 0, .bottom = 16,
    .min_columns = 3, .max_columns = 24,
  };
  l->lines = g_array_new (FALSE, FALSE, sizeof (GalLine));
}

void
gal_grid_layout_clear (GalGridLayout *l)
{
  g_clear_pointer (&l->lines, g_array_unref);
}

void
gal_grid_layout_columns (const GalGridLayout *l, double width, int *columns, double *tile)
{
  double inner = width - 2 * l->margin;
  int n = (int) floor ((inner + l->gap) / (l->target + l->gap));

  n = CLAMP (n, l->min_columns, l->max_columns);
  *columns = n;
  *tile = fmax (1, (inner - (n - 1) * l->gap) / n);
}

void
gal_grid_layout_build (GalGridLayout *l, double width, const int *groups, int n)
{
  double y = l->top;
  int i = 0;

  g_array_set_size (l->lines, 0);
  gal_grid_layout_columns (l, width, &l->columns, &l->tile);
  while (i < n)
    {
      int end = i;

      /* a group: a day, or everything without headers */
      if (groups)
        while (end < n && groups[end] == groups[i])
          end++;
      else
        end = n;
      if (groups)
        {
          GalLine header = { GAL_LINE_HEADER, y, l->header_height, i, end - i };

          g_array_append_val (l->lines, header);
          y += l->header_height;
        }
      for (int first = i; first < end; first += l->columns)
        {
          GalLine row = { GAL_LINE_ROW, y, l->tile, first, MIN (l->columns, end - first) };

          if (first > i)
            row.y = y += l->gap;
          g_array_append_val (l->lines, row);
          y += l->tile;
        }
      /* without headers the groups' rows follow each other a gap apart */
      if (!groups && end < n)
        y += l->gap;
      i = end;
    }
  l->height = y + l->bottom;
}

guint
gal_grid_layout_line_at (const GalGridLayout *l, double y)
{
  guint lo = 0, hi = l->lines->len;

  /* the first line whose bottom is below y */
  while (lo < hi)
    {
      guint mid = (lo + hi) / 2;
      GalLine *line = &g_array_index (l->lines, GalLine, mid);

      if (line->y + line->height <= y)
        lo = mid + 1;
      else
        hi = mid;
    }
  return lo;
}

guint
gal_grid_layout_line_of (const GalGridLayout *l, int index)
{
  guint lo = 0, hi = l->lines->len;

  /* the last row whose first item is at or before index */
  while (lo < hi)
    {
      guint mid = (lo + hi) / 2;
      GalLine *line = &g_array_index (l->lines, GalLine, mid);

      if (line->first < index || (line->first == index && line->kind == GAL_LINE_HEADER))
        lo = mid + 1;
      else if (line->first > index)
        hi = mid;
      else
        return mid;
    }
  return lo > 0 ? lo - 1 : 0;
}

gboolean
gal_grid_layout_item_rect (const GalGridLayout *l, int index, double *x, double *y, double *w, double *h)
{
  guint i;
  GalLine *line;

  if (index < 0 || !l->lines->len)
    return FALSE;
  i = gal_grid_layout_line_of (l, index);
  line = &g_array_index (l->lines, GalLine, i);
  if (line->kind != GAL_LINE_ROW || index < line->first || index >= line->first + line->count)
    return FALSE;
  *x = l->margin + (index - line->first) * (l->tile + l->gap);
  *y = line->y;
  *w = *h = l->tile;
  return TRUE;
}

int
gal_grid_layout_item_at (const GalGridLayout *l, double x, double y)
{
  guint i = gal_grid_layout_line_at (l, y);
  GalLine *line;
  double col;
  int c;

  if (i >= l->lines->len)
    return -1;
  line = &g_array_index (l->lines, GalLine, i);
  if (line->kind != GAL_LINE_ROW || y < line->y)
    return -1;
  col = (x - l->margin) / (l->tile + l->gap);
  c = (int) floor (col);
  if (c < 0 || c >= line->count || (col - c) * (l->tile + l->gap) > l->tile)
    return -1;
  return line->first + c;
}
