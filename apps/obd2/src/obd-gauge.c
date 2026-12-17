/* A sensor on the dashboard (obd-gauge.h) */
#include "obd-gauge.h"

#include "obd-ui.h"

#include <glib/gi18n.h>
#include <math.h>

struct _ObdGauge {
  GtkWidget   parent;
  guint32     id;
  ObdView     view;
  double      value;       /* in the user's unit */
  double      shown;       /* where the needle is, on its way to `value` */
  double      from;
  char       *text;        /* the value as shown */
  const char *unit;
  double      span;
  gboolean    card;
  VibeosAnim *anim;
};

G_DEFINE_FINAL_TYPE (ObdGauge, obd_gauge, GTK_TYPE_WIDGET)

static const struct {
  const char *key, *name, *icon;
} views[] = {
  [OBD_VIEW_DIGITAL] = { "digital", N_("Digital"), "obd-fa-gauge-high-symbolic" },
  [OBD_VIEW_INLINE] = { "inline", N_("Inline"), "obd-fa-list-symbolic" },
  [OBD_VIEW_CHART] = { "chart", N_("Line chart"), "obd-fa-chart-line-symbolic" },
  [OBD_VIEW_NEEDLE] = { "needle", N_("Needle gauge"), "obd-fa-gauge-high-symbolic" },
  [OBD_VIEW_HBAR] = { "hbar", N_("Horizontal bar"), "obd-fa-chart-column-symbolic" },
  [OBD_VIEW_VBAR] = { "vbar", N_("Vertical bar"), "obd-fa-chart-column-symbolic" },
  [OBD_VIEW_LABEL] = { "label", N_("Label only"), "obd-fa-list-symbolic" },
  [OBD_VIEW_ARC] = { "arc", N_("Arc gauge"), "obd-fa-gauge-high-symbolic" },
};

const char *obd_view_name (ObdView view) { return _(views[view].name); }
const char *obd_view_key (ObdView view) { return views[view].key; }
const char *obd_view_icon (ObdView view) { return views[view].icon; }

ObdView
obd_view_from_key (const char *key)
{
  for (int i = 0; key && i < OBD_N_VIEWS; i++)
    if (!g_strcmp0 (key, views[i].key))
      return i;
  return OBD_VIEW_DIGITAL;
}

/* ---- the range ---- */

static const ObdSensor *
sensor (ObdGauge *self)
{
  return obd_sensor_find (self->id);
}

static void
range (ObdGauge *self, double *lo, double *hi)
{
  const ObdSensor *s = sensor (self);
  ObdUnits *u = obd_units_get ();
  double a, b;

  if (!s) {
    *lo = 0;
    *hi = 100;
    return;
  }
  a = obd_units_convert (u, s->quantity, s->min);
  b = obd_units_convert (u, s->quantity, s->max);
  if (!isfinite (a) || !isfinite (b) || a == b) {
    /* a consumption in km/L or mpg: the other way round, and 0 L/100 km is no number */
    a = 0;
    b = s->quantity == OBD_Q_CONSUMPTION ? 50 : 100;
  }
  *lo = MIN (a, b);
  *hi = MAX (a, b);
}

/* where the scale turns red: the top of an engine's speed, a coolant that boils */
static double
red_from (ObdGauge *self, double lo, double hi)
{
  const ObdSensor *s = sensor (self);
  if (!s)
    return INFINITY;
  if (self->id == OBD_SENSOR_ID (1, 0x0c, 0))
    return lo + (hi - lo) * 0.8;
  if (self->id == OBD_SENSOR_ID (1, 0x05, 0) || self->id == OBD_SENSOR_ID (1, 0x5c, 0))
    return obd_units_convert (obd_units_get (), OBD_Q_TEMPERATURE, 110);
  return INFINITY;
}

/* a tick step of 1, 2 or 5 times a power of ten, for about `n` steps over the range */
static double
nice_step (double span, int n)
{
  double raw = span / n, p = pow (10, floor (log10 (raw))), f = raw / p;
  return (f < 1.5 ? 1 : f < 3.5 ? 2 : f < 7.5 ? 5 : 10) * p;
}

static void describe (ObdGauge *self);

/* ---- drawing ---- */

static void
set_color (cairo_t *cr, VibeosColor role, double alpha)
{
  GdkRGBA c = vibeos_color (role);
  cairo_set_source_rgba (cr, c.red, c.green, c.blue, c.alpha * alpha);
}

static PangoLayout *
text_layout (ObdGauge *self, const char *text, double size, gboolean bold)
{
  PangoLayout *layout = gtk_widget_create_pango_layout (GTK_WIDGET (self), text);
  PangoFontDescription *font = pango_font_description_new ();

  pango_font_description_set_family (font, vibeos_font_family ());
  pango_font_description_set_absolute_size (font, MAX (size, 6) * PANGO_SCALE);
  pango_font_description_set_weight (font, bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
  pango_layout_set_font_description (layout, font);
  pango_font_description_free (font);
  return layout;
}

/* `text` at (x, y): `ax` 0 its start there, 0.5 its middle, 1 its end; `ay` the same up and down; no wider than
 * `max_w` (ellipsized) when that is above 0 */
static void
draw_text (ObdGauge *self, cairo_t *cr, const char *text, double x, double y, double size, gboolean bold,
           VibeosColor role, double ax, double ay, double max_w)
{
  PangoLayout *layout = text_layout (self, text ? text : "", size, bold);
  int w, h;

  if (max_w > 0) {
    pango_layout_set_width (layout, (int) (max_w * PANGO_SCALE));
    pango_layout_set_ellipsize (layout, PANGO_ELLIPSIZE_END);
    pango_layout_set_alignment (layout, ax == 0.5 ? PANGO_ALIGN_CENTER
                                        : ax == 1 ? PANGO_ALIGN_RIGHT
                                                  : PANGO_ALIGN_LEFT);
  }
  pango_layout_get_pixel_size (layout, &w, &h);
  if (max_w > 0)
    w = (int) max_w;
  set_color (cr, role, 1);
  cairo_move_to (cr, x - w * ax, y - h * ay);
  pango_cairo_show_layout (cr, layout);
  g_object_unref (layout);
}

static const char *
title (ObdGauge *self)
{
  const ObdSensor *s = sensor (self);
  return s ? obd_sensor_short_name (s) : "";
}

static double
fraction (ObdGauge *self, double v)
{
  double lo, hi;
  range (self, &lo, &hi);
  return isfinite (v) ? CLAMP ((v - lo) / (hi - lo), 0, 1) : 0;
}

static void
draw_round (ObdGauge *self, cairo_t *cr, double w, double h, gboolean needle)
{
  double lo, hi, size = MIN (w, h * 1.08), r = size / 2 - size * 0.06, cx = w / 2, cy = h / 2 + size * 0.04;
  double a0 = M_PI * 0.75, sweep = M_PI * 1.5, red, f = fraction (self, self->shown);
  double band = MAX (r * 0.09, 3);
  double step, scale = 1;
  g_autofree char *mult = NULL;

  range (self, &lo, &hi);
  red = red_from (self, lo, hi);
  /* the track, its red end, and the value's arc */
  cairo_set_line_cap (cr, CAIRO_LINE_CAP_BUTT);
  cairo_set_line_width (cr, band);
  set_color (cr, VIBEOS_SURFACE_CONTAINER_HIGHEST, 1);
  cairo_arc (cr, cx, cy, r - band / 2, a0, a0 + sweep);
  cairo_stroke (cr);
  if (isfinite (red) && red < hi) {
    set_color (cr, VIBEOS_ERROR, 0.55);
    cairo_arc (cr, cx, cy, r - band / 2, a0 + sweep * fraction (self, red), a0 + sweep);
    cairo_stroke (cr);
  }
  /* the value's arc: dimmed under a needle, which shows it */
  set_color (cr, isfinite (red) && self->shown >= red ? VIBEOS_ERROR : VIBEOS_PRIMARY, needle ? 0.35 : 1);
  if (f > 0) {
    cairo_arc (cr, cx, cy, r - band / 2, a0, a0 + sweep * f);
    cairo_stroke (cr);
  }
  if (needle) {
    /* the ticks and their numbers: thousands of rpm shown as their count, "x1000" under */
    step = nice_step (hi - lo, size > 220 ? 8 : 5);
    if (hi >= 2000 && self->id == OBD_SENSOR_ID (1, 0x0c, 0)) {
      scale = 1000;
      step = MAX (step, 1000);
      mult = g_strdup ("×1000");
    }
    cairo_set_line_width (cr, MAX (size * 0.012, 1));
    for (double t = ceil (lo / step) * step; t <= hi + step * 1e-6; t += step) {
      double a = a0 + sweep * fraction (self, t), ca = cos (a), sa = sin (a);
      char num[32];
      set_color (cr, isfinite (red) && t >= red ? VIBEOS_ERROR : VIBEOS_ON_SURFACE_VARIANT, 1);
      cairo_move_to (cr, cx + ca * (r - band * 1.3), cy + sa * (r - band * 1.3));
      cairo_line_to (cr, cx + ca * (r - band * 2.4), cy + sa * (r - band * 2.4));
      cairo_stroke (cr);
      /* a sum of steps a hair off zero is no "-0" */
      g_snprintf (num, sizeof num, "%g", fabs (t) < step * 1e-6 ? 0.0 : t / scale);
      draw_text (self, cr, num, cx + ca * (r - band * 3.6), cy + sa * (r - band * 3.6), size * 0.075, FALSE,
                 VIBEOS_ON_SURFACE_VARIANT, 0.5, 0.5, 0);
    }
    /* the needle */
    {
      double a = a0 + sweep * f, len = r - band * 1.6;
      cairo_set_line_cap (cr, CAIRO_LINE_CAP_ROUND);
      cairo_set_line_width (cr, MAX (size * 0.022, 2));
      set_color (cr, isfinite (red) && self->shown >= red ? VIBEOS_ERROR : VIBEOS_PRIMARY, 1);
      cairo_move_to (cr, cx - cos (a) * size * 0.05, cy - sin (a) * size * 0.05);
      cairo_line_to (cr, cx + cos (a) * len, cy + sin (a) * len);
      cairo_stroke (cr);
      cairo_arc (cr, cx, cy, MAX (size * 0.035, 3), 0, 2 * M_PI);
      cairo_fill (cr);
    }
    if (mult)
      draw_text (self, cr, mult, cx, cy - r * 0.36, size * 0.06, FALSE, VIBEOS_ON_SURFACE_VARIANT, 0.5, 0.5, 0);
    draw_text (self, cr, self->text, cx, cy + r * 0.42, size * 0.13, TRUE, VIBEOS_ON_SURFACE, 0.5, 0.5, 0);
    draw_text (self, cr, self->unit, cx, cy + r * 0.62, size * 0.065, FALSE, VIBEOS_ON_SURFACE_VARIANT, 0.5, 0.5, 0);
    draw_text (self, cr, title (self), cx, cy + r * 0.86, size * 0.07, FALSE, VIBEOS_ON_SURFACE, 0.5, 0.5,
               r * 1.3);
  } else {
    draw_text (self, cr, self->text, cx, cy - size * 0.02, size * 0.2, TRUE, VIBEOS_ON_SURFACE, 0.5, 0.5, 0);
    draw_text (self, cr, self->unit, cx, cy + size * 0.15, size * 0.08, FALSE, VIBEOS_ON_SURFACE_VARIANT, 0.5,
               0.5, 0);
    draw_text (self, cr, title (self), cx, cy + r * 0.86, size * 0.075, FALSE, VIBEOS_ON_SURFACE, 0.5, 0.5,
               r * 1.3);
  }
}

static void
draw_chart (ObdGauge *self, cairo_t *cr, double w, double h)
{
  const float *ts, *vs;
  int start, size, n = obd_session_history (obd->session, self->id, &ts, &vs, &start, &size);
  double pad = MIN (w, h) * 0.06 + 6, head = MIN (h * 0.22, 40), now = obd_session_now (obd->session);
  double x0 = pad, x1 = w - pad, y0 = head + pad * 0.5, y1 = h - pad, lo = INFINITY, hi = -INFINITY;
  const ObdSensor *s = sensor (self);
  ObdUnits *u = obd_units_get ();
  int digits = s ? MIN (s->digits, 2) : 0;
  g_autofree char *top = NULL, *bottom = NULL;
  gboolean started = FALSE;

  draw_text (self, cr, title (self), pad, pad * 0.6, head * 0.5, FALSE, VIBEOS_ON_SURFACE, 0, 0, w * 0.55);
  {
    g_autofree char *v = g_strdup_printf ("%s %s", self->text, self->unit ? self->unit : "");
    draw_text (self, cr, v, w - pad, pad * 0.6, head * 0.55, TRUE, VIBEOS_PRIMARY, 1, 0, 0);
  }
  /* the values within the span: their range, a little room above and below */
  for (int i = 0; s && i < n; i++) {
    int k = (start + i) % size;
    double v = obd_units_convert (u, s->quantity, vs[k]);
    if (now - ts[k] > self->span || !isfinite (v))
      continue;
    lo = MIN (lo, v);
    hi = MAX (hi, v);
  }
  if (!isfinite (lo)) {
    range (self, &lo, &hi);
  } else if (hi - lo < 1e-6) {
    lo -= 1;
    hi += 1;
  } else {
    double m = (hi - lo) * 0.1;
    lo -= m;
    hi += m;
  }
  /* the grid: three lines, the top and bottom numbered */
  cairo_set_line_width (cr, 1);
  set_color (cr, VIBEOS_OUTLINE_VARIANT, 1);
  for (int i = 0; i <= 2; i++) {
    double y = y0 + (y1 - y0) * i / 2.0;
    cairo_move_to (cr, x0, floor (y) + 0.5);
    cairo_line_to (cr, x1, floor (y) + 0.5);
  }
  cairo_stroke (cr);
  /* the range is in the unit chosen already */
  top = g_strdup_printf ("%.*f", digits, hi);
  bottom = g_strdup_printf ("%.*f", digits, lo);
  draw_text (self, cr, top, x0 + 2, y0 + 2, head * 0.36, FALSE, VIBEOS_ON_SURFACE_VARIANT, 0, 0, 0);
  draw_text (self, cr, bottom, x0 + 2, y1 - 2, head * 0.36, FALSE, VIBEOS_ON_SURFACE_VARIANT, 0, 1, 0);
  /* the line */
  cairo_set_line_width (cr, MAX (MIN (w, h) * 0.012, 2));
  cairo_set_line_join (cr, CAIRO_LINE_JOIN_ROUND);
  set_color (cr, VIBEOS_PRIMARY, 1);
  for (int i = 0; s && i < n; i++) {
    int k = (start + i) % size;
    double v = obd_units_convert (u, s->quantity, vs[k]), age = now - ts[k];
    if (age > self->span || !isfinite (v))
      continue;
    double x = x1 - (x1 - x0) * age / self->span, y = y1 - (y1 - y0) * (v - lo) / (hi - lo);
    if (!started)
      cairo_move_to (cr, x, y);
    else
      cairo_line_to (cr, x, y);
    started = TRUE;
  }
  cairo_stroke (cr);
}

static void
draw (ObdGauge *self, cairo_t *cr, double w, double h)
{
  double m = MIN (w, h), lo, hi, red;
  double f = fraction (self, self->shown);

  range (self, &lo, &hi);
  red = red_from (self, lo, hi);
  switch (self->view) {
  case OBD_VIEW_NEEDLE:
    draw_round (self, cr, w, h, TRUE);
    break;
  case OBD_VIEW_ARC:
    draw_round (self, cr, w, h, FALSE);
    break;
  case OBD_VIEW_CHART:
    draw_chart (self, cr, w, h);
    break;
  case OBD_VIEW_INLINE: {
    double pad = 16, size = MIN (h * 0.42, 22);
    g_autofree char *v = g_strdup_printf ("%s %s", self->text, self->unit ? self->unit : "");
    PangoLayout *l = text_layout (self, v, size, TRUE);
    int vw, vh;
    pango_layout_get_pixel_size (l, &vw, &vh);
    g_object_unref (l);
    draw_text (self, cr, title (self), pad, h / 2, size * 0.8, FALSE, VIBEOS_ON_SURFACE, 0, 0.5,
               MAX (w - vw - pad * 3, 10));
    draw_text (self, cr, v, w - pad, h / 2, size, TRUE, VIBEOS_PRIMARY, 1, 0.5, 0);
    break;
  }
  case OBD_VIEW_LABEL: {
    double size = MIN (MIN (h * 0.3, w * 0.12), 26);
    g_autofree char *v = g_strdup_printf ("%s %s", self->text, self->unit ? self->unit : "");
    draw_text (self, cr, title (self), w / 2, h / 2 - size * 0.15, size * 0.62, FALSE, VIBEOS_ON_SURFACE_VARIANT, 0.5,
               1, w - 16);
    draw_text (self, cr, v, w / 2, h / 2 + size * 0.05, size, TRUE, VIBEOS_ON_SURFACE, 0.5, 0, w - 16);
    break;
  }
  case OBD_VIEW_HBAR: {
    double pad = 14, bar = MAX (h * 0.2, 8), size = MIN (h * 0.24, 24);
    g_autofree char *v = g_strdup_printf ("%s %s", self->text, self->unit ? self->unit : "");
    draw_text (self, cr, title (self), pad, pad, size * 0.75, FALSE, VIBEOS_ON_SURFACE, 0, 0, w * 0.6);
    draw_text (self, cr, v, w - pad, pad, size, TRUE, VIBEOS_ON_SURFACE, 1, 0, 0);
    set_color (cr, VIBEOS_SURFACE_CONTAINER_HIGHEST, 1);
    cairo_rectangle (cr, pad, h - pad - bar, w - 2 * pad, bar);
    cairo_fill (cr);
    set_color (cr, isfinite (red) && self->shown >= red ? VIBEOS_ERROR : VIBEOS_PRIMARY, 1);
    cairo_rectangle (cr, pad, h - pad - bar, (w - 2 * pad) * f, bar);
    cairo_fill (cr);
    break;
  }
  case OBD_VIEW_VBAR: {
    double size = MIN (w * 0.14, 22), top = size * 2.6, bottom = size * 1.8, bar = MIN (w * 0.32, 48);
    g_autofree char *v = g_strdup_printf ("%s %s", self->text, self->unit ? self->unit : "");
    draw_text (self, cr, v, w / 2, size * 0.6, size, TRUE, VIBEOS_ON_SURFACE, 0.5, 0, w - 8);
    set_color (cr, VIBEOS_SURFACE_CONTAINER_HIGHEST, 1);
    cairo_rectangle (cr, (w - bar) / 2, top, bar, h - top - bottom);
    cairo_fill (cr);
    set_color (cr, isfinite (red) && self->shown >= red ? VIBEOS_ERROR : VIBEOS_PRIMARY, 1);
    cairo_rectangle (cr, (w - bar) / 2, top + (h - top - bottom) * (1 - f), bar, (h - top - bottom) * f);
    cairo_fill (cr);
    draw_text (self, cr, title (self), w / 2, h - bottom * 0.5, size * 0.7, FALSE, VIBEOS_ON_SURFACE, 0.5, 0.5,
               w - 8);
    break;
  }
  default: {
    /* digital: the name, the number big, the unit */
    double size = MIN (m * 0.34, w * 0.2);
    draw_text (self, cr, title (self), w / 2, h * 0.1, MIN (size * 0.34, 20), FALSE, VIBEOS_ON_SURFACE_VARIANT,
               0.5, 0, w - 16);
    draw_text (self, cr, self->text, w / 2, h * 0.52, size, TRUE, VIBEOS_ON_SURFACE, 0.5, 0.5, w - 12);
    draw_text (self, cr, self->unit, w / 2, h * 0.9, MIN (size * 0.3, 18), FALSE, VIBEOS_ON_SURFACE_VARIANT, 0.5,
               1, 0);
    break;
  }
  }
}

static void
obd_gauge_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  ObdGauge *self = OBD_GAUGE (widget);
  double w = gtk_widget_get_width (widget), h = gtk_widget_get_height (widget);
  cairo_t *cr;

  if (w < 4 || h < 4)
    return;
  cr = gtk_snapshot_append_cairo (snapshot, &GRAPHENE_RECT_INIT (0, 0, w, h));
  draw (self, cr, w, h);
  cairo_destroy (cr);
}

static void
on_anim (VibeosAnim *anim, double value, gpointer data)
{
  ObdGauge *self = data;
  self->shown = self->from + (self->value - self->from) * value;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
obd_gauge_update (ObdGauge *self)
{
  const ObdSensor *s = sensor (self);
  double v = NAN;
  char *text;

  if (s && s->quantity == OBD_Q_TEXT) {
    text = obd_format_now (self->id, &self->unit);
  } else {
    double base = obd_session_value (obd->session, self->id);
    text = obd_format (s, base, &self->unit);
    v = s ? obd_units_convert (obd_units_get (), s->quantity, base) : NAN;
  }
  if (!g_strcmp0 (text, self->text) && self->view != OBD_VIEW_CHART
      && (v == self->value || (isnan (v) && isnan (self->value)))) {
    g_free (text);
    return;
  }
  g_free (self->text);
  self->text = text;
  describe (self);
  if (isfinite (v) && isfinite (self->shown) && (self->view == OBD_VIEW_NEEDLE || self->view == OBD_VIEW_ARC
                                                 || self->view == OBD_VIEW_HBAR || self->view == OBD_VIEW_VBAR)
      && obd_store_get ()->animate_gauges && gtk_widget_get_mapped (GTK_WIDGET (self))) {
    self->from = self->shown;
    self->value = v;
    vibeos_anim_start (self->anim, 0, 1, 250, 0, SPONGY_FAST_OUT_SLOW_IN);
    return;
  }
  self->value = self->shown = isfinite (v) ? v : 0;
  if (!isfinite (v))
    self->value = NAN;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
obd_gauge_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *min, int *nat, int *min_base,
                   int *nat_base)
{
  ObdGauge *self = OBD_GAUGE (widget);
  *min = orientation == GTK_ORIENTATION_HORIZONTAL ? 80 : self->view == OBD_VIEW_INLINE ? 48 : 64;
  *nat = *min;
}

static void
obd_gauge_dispose (GObject *object)
{
  ObdGauge *self = OBD_GAUGE (object);
  g_clear_pointer (&self->anim, vibeos_anim_free);
  G_OBJECT_CLASS (obd_gauge_parent_class)->dispose (object);
}

static void
obd_gauge_finalize (GObject *object)
{
  g_free (OBD_GAUGE (object)->text);
  G_OBJECT_CLASS (obd_gauge_parent_class)->finalize (object);
}

/* a screen reader says the sensor and its value: "Engine speed, 2400 rpm" */
static void
describe (ObdGauge *self)
{
  const ObdSensor *s = sensor (self);
  g_autofree char *label = g_strdup_printf ("%s, %s %s", s ? obd_sensor_name (s) : "", self->text ? self->text : "",
                                            self->unit ? self->unit : "");

  gtk_accessible_update_property (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_PROPERTY_LABEL, g_strstrip (label), -1);
}

static void
on_theme (VibeosTheme *theme, ObdGauge *self)
{
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
obd_gauge_class_init (ObdGaugeClass *klass)
{
  GTK_WIDGET_CLASS (klass)->snapshot = obd_gauge_snapshot;
  GTK_WIDGET_CLASS (klass)->measure = obd_gauge_measure;
  G_OBJECT_CLASS (klass)->dispose = obd_gauge_dispose;
  G_OBJECT_CLASS (klass)->finalize = obd_gauge_finalize;
  gtk_widget_class_set_css_name (GTK_WIDGET_CLASS (klass), "obd-gauge");
  gtk_widget_class_set_accessible_role (GTK_WIDGET_CLASS (klass), GTK_ACCESSIBLE_ROLE_IMG);
}

static void
obd_gauge_init (ObdGauge *self)
{
  self->span = 60;
  self->card = TRUE;
  self->value = NAN;
  self->text = g_strdup ("—");
  self->anim = vibeos_anim_new (GTK_WIDGET (self), on_anim, self);
  gtk_widget_add_css_class (GTK_WIDGET (self), "obd-card");
  g_signal_connect_object (vibeos_theme_get_default (), "changed", G_CALLBACK (on_theme), self, 0);
}

GtkWidget *
obd_gauge_new (guint32 id, ObdView view)
{
  ObdGauge *self = g_object_new (OBD_TYPE_GAUGE, NULL);

  self->id = id;
  self->view = view;
  obd_gauge_update (self);
  describe (self);
  return GTK_WIDGET (self);
}

guint32 obd_gauge_get_id (ObdGauge *self) { return self->id; }
ObdView obd_gauge_get_view (ObdGauge *self) { return self->view; }

void
obd_gauge_set_id (ObdGauge *self, guint32 id)
{
  self->id = id;
  g_clear_pointer (&self->text, g_free);
  obd_gauge_update (self);
  describe (self);
}

void
obd_gauge_set_view (ObdGauge *self, ObdView view)
{
  self->view = view;
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

void
obd_gauge_set_span (ObdGauge *self, double seconds)
{
  self->span = seconds;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
obd_gauge_set_card (ObdGauge *self, gboolean card)
{
  self->card = card;
  if (card)
    gtk_widget_add_css_class (GTK_WIDGET (self), "obd-card");
  else
    gtk_widget_remove_css_class (GTK_WIDGET (self), "obd-card");
}
