/* Data usage's charts: see ns-datachart.h.
 *
 * The colours are the theme's, read as the chart draws (a new theme or scheme redraws the window): the data in the
 * primary colour, the warning in the tertiary one (the error colour is a limit's, for when one cuts the data), the
 * text and the lines in the chart's own CSS colour (.ns-data-chart, style.css), so that a theme's stylesheet can
 * change them. In the Space UI (vibeos.Theme ui-theme "space") the chart is a screen of its own, as the mock-ups
 * Space was drawn from: a dark grid under the data, the area a glowing blue glass with its lines lit, the warning's
 * line glowing. */
#include "ns-datachart.h"

#include <math.h>
#include <vibeos.h>

typedef struct {
  gboolean bars;
  GArray  *values;              /* guint64 */
  guint    n_days;
  guint64  warning;
  char    *warning_text, *start, *end;
} Chart;

static void
chart_free (Chart *c)
{
  g_clear_pointer (&c->values, g_array_unref);
  g_free (c->warning_text);
  g_free (c->start);
  g_free (c->end);
  g_free (c);
}

static void
rgba (cairo_t *cr, const GdkRGBA *c, double alpha)
{
  cairo_set_source_rgba (cr, c->red, c->green, c->blue, c->alpha * alpha);
}

static void
text_at (cairo_t *cr, PangoLayout *l, const char *text, double x, double y, gboolean right)
{
  int tw, th;
  pango_layout_set_text (l, text, -1);
  pango_layout_get_pixel_size (l, &tw, &th);
  cairo_move_to (cr, right ? x - tw : x, y);
  pango_cairo_show_layout (cr, l);
}

/* a smooth line through the points (monotone: it never overshoots, so a running total never seems to fall), the
 * curve's path only */
static void
smooth_path (cairo_t *cr, const double *x, const double *y, guint n)
{
  cairo_line_to (cr, x[0], y[0]);
  for (guint i = 0; i + 1 < n; i++) {
    double dx = x[i + 1] - x[i];
    /* the slopes at both ends of this piece, flattened where the line turns (Fritsch-Carlson's way, in short) */
    double s0 = i > 0 ? (y[i + 1] - y[i - 1]) / (x[i + 1] - x[i - 1]) : (y[i + 1] - y[i]) / dx;
    double s1 = i + 2 < n ? (y[i + 2] - y[i]) / (x[i + 2] - x[i]) : (y[i + 1] - y[i]) / dx;
    double d = (y[i + 1] - y[i]) / dx;
    if (d == 0 || s0 * d <= 0)
      s0 = 0;
    if (d == 0 || s1 * d <= 0)
      s1 = 0;
    s0 = CLAMP (s0, -3 * fabs (d), 3 * fabs (d));
    s1 = CLAMP (s1, -3 * fabs (d), 3 * fabs (d));
    cairo_curve_to (cr, x[i] + dx / 3, y[i] + s0 * dx / 3, x[i + 1] - dx / 3, y[i + 1] - s1 * dx / 3, x[i + 1],
                    y[i + 1]);
  }
}

static void
draw (GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
  Chart *c = data;
  GdkRGBA fg, primary = vibeos_color (VIBEOS_PRIMARY), warn = vibeos_color (VIBEOS_TERTIARY);
  gtk_widget_get_color (GTK_WIDGET (area), &fg);
  PangoLayout *l = gtk_widget_create_pango_layout (GTK_WIDGET (area), "0");
  int lh;
  pango_layout_get_pixel_size (l, NULL, &lh);
  /* the days' names under the chart, the warning's words over its line */
  double top = c->warning && c->warning_text ? lh * 2 + 8 : 4, bottom = height - lh - 10, left = 1, right = width - 1;
  if (bottom <= top + 10 || right <= left + 10) {
    g_object_unref (l);
    return;
  }
  guint n = c->values ? c->values->len : 0;
  guint64 most = c->warning;
  for (guint i = 0; i < n; i++)
    most = MAX (most, g_array_index (c->values, guint64, i));
  /* room above the highest: the warning sits under the chart's top, the data under it in the same scale */
  double scale = most ? (bottom - top) / ((double) most * (c->warning ? 1.0 : 1.08)) : 0;
#define Y(v) (bottom - (double) (v) * scale)

  gboolean space = vibeos_theme_get_ui (vibeos_theme_get_default ()) == VIBEOS_UI_SPACE;

  /* Space: the grid, six columns, four rows */
  if (space) {
    rgba (cr, &fg, 0.16);
    cairo_set_line_width (cr, 1);
    for (int i = 0; i <= 6; i++) {
      double x = round (left + (right - left) * i / 6) + 0.5;
      cairo_move_to (cr, x, top);
      cairo_line_to (cr, x, bottom);
    }
    for (int i = 0; i < 4; i++) {
      double y = round (top + (bottom - top) * i / 4) + 0.5;
      cairo_move_to (cr, left, y);
      cairo_line_to (cr, right, y);
    }
    cairo_stroke (cr);
  }

  /* the base line */
  rgba (cr, &fg, 0.4);
  cairo_set_line_width (cr, 1);
  cairo_move_to (cr, left, round (bottom) + 0.5);
  cairo_line_to (cr, right, round (bottom) + 0.5);
  cairo_stroke (cr);

  if (c->bars && n) {
    double slot = (right - left) / n, w = MAX (MIN (slot * 0.6, 24), 1);
    for (guint i = 0; i < n; i++) {
      guint64 v = g_array_index (c->values, guint64, i);
      if (!v)
        continue;
      double x = left + slot * i + (slot - w) / 2, y = MIN (Y (v), bottom - 2);
      double r = MIN (MIN (w / 2, 4), (bottom - y) / 2);
      /* rounded at the top only */
      cairo_new_sub_path (cr);
      cairo_move_to (cr, x, bottom);
      cairo_line_to (cr, x, y + r);
      cairo_arc (cr, x + r, y + r, r, G_PI, 1.5 * G_PI);
      cairo_line_to (cr, x + w - r, y);
      cairo_arc (cr, x + w - r, y + r, r, 1.5 * G_PI, 2 * G_PI);
      cairo_line_to (cr, x + w, bottom);
      cairo_close_path (cr);
      rgba (cr, &primary, 1);
      cairo_fill (cr);
    }
  } else if (n && c->n_days) {
    /* the area: 0 at the cycle's start, each day's total at its end */
    g_autofree double *xs = g_new (double, n + 1), *ys = g_new (double, n + 1);
    xs[0] = left;
    ys[0] = bottom;
    for (guint i = 0; i < n; i++) {
      xs[i + 1] = left + (right - left) * (i + 1) / c->n_days;
      ys[i + 1] = Y (g_array_index (c->values, guint64, i));
    }
    cairo_move_to (cr, left, bottom);
    smooth_path (cr, xs, ys, n + 1);
    cairo_line_to (cr, xs[n], bottom);
    cairo_close_path (cr);
    if (space) {
      /* blue glass: brighter towards the top, ruled with fine lines across, its outline lit and glowing */
      double hi = bottom;
      for (guint i = 0; i <= n; i++)
        hi = MIN (hi, ys[i]);
      cairo_pattern_t *glass = cairo_pattern_create_linear (0, hi, 0, bottom);
      cairo_pattern_add_color_stop_rgba (glass, 0, primary.red, primary.green, primary.blue, 0.62);
      cairo_pattern_add_color_stop_rgba (glass, 1, primary.red, primary.green, primary.blue, 0.14);
      cairo_set_source (cr, glass);
      cairo_fill_preserve (cr);
      cairo_pattern_destroy (glass);
      cairo_save (cr);
      cairo_clip (cr);
      cairo_set_source_rgba (cr, 1, 1, 1, 0.07);
      cairo_set_line_width (cr, 1);
      for (double y = floor (hi) + 0.5; y < bottom; y += 3) {
        cairo_move_to (cr, left, y);
        cairo_line_to (cr, right, y);
      }
      cairo_stroke (cr);
      cairo_restore (cr);
      cairo_new_path (cr);
      cairo_set_line_join (cr, CAIRO_LINE_JOIN_ROUND);
      cairo_set_line_cap (cr, CAIRO_LINE_CAP_ROUND);
      for (int pass = 0; pass < 2; pass++) {
        cairo_move_to (cr, xs[0], ys[0]);
        smooth_path (cr, xs, ys, n + 1);
        cairo_line_to (cr, xs[n], bottom);
        if (pass == 0) {
          rgba (cr, &primary, 0.28);
          cairo_set_line_width (cr, 7);
        } else {
          cairo_set_source_rgba (cr, 0.80, 0.93, 1.0, 1);
          cairo_set_line_width (cr, 2);
        }
        cairo_stroke (cr);
      }
    } else {
      rgba (cr, &primary, 0.85);
      cairo_fill (cr);
      cairo_move_to (cr, xs[0], ys[0]);
      smooth_path (cr, xs, ys, n + 1);
      rgba (cr, &primary, 1);
      cairo_set_line_width (cr, 2);
      cairo_set_line_join (cr, CAIRO_LINE_JOIN_ROUND);
      cairo_stroke (cr);
    }
  }

  if (c->warning && !c->bars) {
    double y = round (Y (c->warning)) + 0.5;
    if (space) {
      /* glowing */
      rgba (cr, &warn, 0.25);
      cairo_set_line_width (cr, 6);
      cairo_set_line_cap (cr, CAIRO_LINE_CAP_ROUND);
      cairo_move_to (cr, left + 3, y);
      cairo_line_to (cr, right - 3, y);
      cairo_stroke (cr);
    }
    rgba (cr, &warn, 1);
    cairo_set_line_width (cr, space ? 2.5 : 1.5);
    cairo_move_to (cr, left, y);
    cairo_line_to (cr, right, y);
    cairo_stroke (cr);
    cairo_set_line_cap (cr, CAIRO_LINE_CAP_BUTT);
    if (c->warning_text) {
      pango_layout_set_width (l, (int) ((right - left) * PANGO_SCALE));
      pango_layout_set_alignment (l, PANGO_ALIGN_RIGHT);
      pango_layout_set_text (l, c->warning_text, -1);
      int tw, th;
      pango_layout_get_pixel_size (l, &tw, &th);
      cairo_move_to (cr, left, y - th - 4);
      pango_cairo_show_layout (cr, l);
      pango_layout_set_width (l, -1);
      pango_layout_set_alignment (l, PANGO_ALIGN_LEFT);
    }
  }

  rgba (cr, &fg, 1);
  if (c->start)
    text_at (cr, l, c->start, left, height - lh, FALSE);
  if (c->end)
    text_at (cr, l, c->end, right, height - lh, TRUE);
  g_object_unref (l);
#undef Y
}

GtkWidget *
ns_data_chart_new (void)
{
  GtkWidget *area = gtk_drawing_area_new ();
  gtk_widget_add_css_class (area, "ns-data-chart");
  gtk_widget_set_hexpand (area, TRUE);
  Chart *c = g_new0 (Chart, 1);
  g_object_set_data_full (G_OBJECT (area), "ns-chart", c, (GDestroyNotify) chart_free);
  gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (area), draw, c, NULL);
  return area;
}

static Chart *
chart_reset (GtkWidget *chart, GArray *values, const char *start, const char *end)
{
  Chart *c = g_object_get_data (G_OBJECT (chart), "ns-chart");
  g_clear_pointer (&c->values, g_array_unref);
  c->values = g_array_copy (values);
  g_free (c->start);
  g_free (c->end);
  g_clear_pointer (&c->warning_text, g_free);
  c->start = g_strdup (start);
  c->end = g_strdup (end);
  c->warning = 0;
  return c;
}

void
ns_data_chart_set_total (GtkWidget *chart, GArray *running, guint n_days, guint64 warning, const char *warning_text,
                         const char *start, const char *end)
{
  Chart *c = chart_reset (chart, running, start, end);
  c->bars = FALSE;
  c->n_days = n_days;
  c->warning = warning;
  c->warning_text = g_strdup (warning_text);
  gtk_widget_queue_draw (chart);
}

void
ns_data_chart_set_bars (GtkWidget *chart, GArray *days, const char *start, const char *end)
{
  Chart *c = chart_reset (chart, days, start, end);
  c->bars = TRUE;
  c->n_days = days->len;
  gtk_widget_queue_draw (chart);
}
