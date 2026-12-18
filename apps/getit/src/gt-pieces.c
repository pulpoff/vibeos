/* gt-pieces: a torrent's pieces as a grid of small squares (gt-pages.h): had in the accent, being downloaded in the
 * tertiary colour, missing in the surface's outline. As many squares a row as fit; past a few thousand pieces each
 * square stands for several, coloured by the least done of them, so the grid stays a screenful. */
#include "gt-pages.h"

#include <glib/gi18n.h>
#include <vibeos.h>

#define CELL 10   /* a square and its gap, dp */
#define GAP 2
#define MAX_CELLS 4000

typedef struct {
  GBytes *states;
} Pieces;

static void
pieces_free (Pieces *p)
{
  g_clear_pointer (&p->states, g_bytes_unref);
  g_free (p);
}

static void
cells (Pieces *p, int *count, int *per)
{
  gsize n = p->states ? g_bytes_get_size (p->states) : 0;

  *per = MAX (1, (int) ((n + MAX_CELLS - 1) / MAX_CELLS));
  *count = (int) ((n + *per - 1) / *per);
}

static void
draw (GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
  Pieces *p = data;
  int count, per;
  gsize n;
  const guint8 *s;

  if (!p->states)
    return;
  s = g_bytes_get_data (p->states, &n);
  cells (p, &count, &per);
  int columns = MAX (1, width / CELL);
  GdkRGBA have = vibeos_color (VIBEOS_PRIMARY), getting = vibeos_color (VIBEOS_TERTIARY),
          missing = vibeos_color (VIBEOS_SURFACE_CONTAINER_HIGHEST);
  for (int c = 0; c < count; c++)
    {
      guint8 least = 2;
      for (int k = c * per; k < (c + 1) * per && k < (int) n; k++)
        least = MIN (least, s[k]);
      const GdkRGBA *col = least == 2 ? &have : least == 1 ? &getting : &missing;
      gdk_cairo_set_source_rgba (cr, col);
      cairo_rectangle (cr, (c % columns) * CELL, (c / columns) * CELL, CELL - GAP, CELL - GAP);
      cairo_fill (cr);
    }
}

static void
on_resize (GtkDrawingArea *area, int width, int height, gpointer data)
{
  Pieces *p = data;
  int count, per;

  if (width <= 0)
    return;   /* not laid out yet: the height comes with the first real width */
  cells (p, &count, &per);
  int columns = MAX (1, width / CELL);
  int rows = (count + columns - 1) / columns;
  if (gtk_drawing_area_get_content_height (area) != rows * CELL)
    gtk_drawing_area_set_content_height (area, rows * CELL);
}

GtkWidget *
gt_pieces_new (void)
{
  GtkWidget *area = gtk_drawing_area_new ();
  Pieces *p = g_new0 (Pieces, 1);

  g_object_set_data_full (G_OBJECT (area), "gt-pieces", p, (GDestroyNotify) pieces_free);
  gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (area), draw, p, NULL);
  g_signal_connect (area, "resize", G_CALLBACK (on_resize), p);
  gtk_widget_set_hexpand (area, TRUE);
  gtk_accessible_update_property (GTK_ACCESSIBLE (area), GTK_ACCESSIBLE_PROPERTY_LABEL, _("The pieces"), -1);
  return area;
}

void
gt_pieces_set (GtkWidget *area, GBytes *states)
{
  Pieces *p = g_object_get_data (G_OBJECT (area), "gt-pieces");

  g_clear_pointer (&p->states, g_bytes_unref);
  p->states = g_bytes_ref (states);
  on_resize (GTK_DRAWING_AREA (area), gtk_widget_get_width (area), 0, p);
  gtk_widget_queue_draw (area);
}
