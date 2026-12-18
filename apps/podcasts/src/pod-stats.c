/* pod-stats: see pod-stats.h.
 *
 * The period counted is the store's meta "stats-period" (all, year, 12-months, 30-days, month: from that start to
 * now), and never from before a reset. The store keeps the time listened per day, so a reset cannot delete rows that
 * other pages read: it keeps its time ("stats-reset", Unix seconds) and what had been counted of its day per podcast
 * ("stats-reset-base", "ID:MS;…"), and the numbers here start from there. */
#include "pod-stats.h"
#include "pod-feed-page.h"
#include "pod-store.h"
#include "pod-widgets.h"
#include "pod-window.h"

#include <glib/gi18n.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <vibeos.h>

/* the podcasts with a colour of their own in the rings; the rest share one */
#define N_SLICES 7

/* the rings' and the dots' colours: the theme's, read when drawn */
static GdkRGBA
slice_color (int index)
{
  static const VibeosColor colors[N_SLICES] = {
    VIBEOS_PRIMARY, VIBEOS_TERTIARY, VIBEOS_SECONDARY, VIBEOS_INVERSE_PRIMARY, VIBEOS_TERTIARY_CONTAINER,
    VIBEOS_PRIMARY_CONTAINER, VIBEOS_SECONDARY_CONTAINER,
  };

  return index >= 0 && index < N_SLICES ? vibeos_color (colors[index]) : vibeos_color (VIBEOS_OUTLINE);
}

/* ---- the charts: a ring of shares, bars per month, a dot of a share's colour ------------------------------------- */

typedef enum {
  CHART_RING,
  CHART_BARS,
  CHART_DOT,
} ChartKind;

#define POD_TYPE_STATS_CHART (pod_stats_chart_get_type ())
G_DECLARE_FINAL_TYPE (PodStatsChart, pod_stats_chart, POD, STATS_CHART, GtkWidget)

struct _PodStatsChart {
  GtkWidget  parent_instance;
  ChartKind  kind;
  GArray    *values;            /* double */
  GPtrArray *labels;            /* the bars' (char *) */
  int        index;             /* a dot's share; the bar to stress */
};

G_DEFINE_FINAL_TYPE (PodStatsChart, pod_stats_chart, GTK_TYPE_WIDGET)

#define RING_SIZE  184
#define RING_WIDTH 18
#define BARS_HEIGHT 200
#define DOT_SIZE 12

static void
pod_stats_chart_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                         int *minimum_baseline, int *natural_baseline)
{
  PodStatsChart *self = POD_STATS_CHART (widget);

  switch (self->kind)
    {
    case CHART_RING:
      *minimum = *natural = RING_SIZE;
      break;
    case CHART_DOT:
      *minimum = *natural = DOT_SIZE;
      break;
    default:
      if (orientation == GTK_ORIENTATION_HORIZONTAL)
        {
          *minimum = 8 * MAX (1, (int) self->values->len);
          *natural = 40 * MAX (1, (int) self->values->len);
        }
      else
        *minimum = *natural = BARS_HEIGHT;
      break;
    }
}

static void
append_arc (GskPathBuilder *path, double cx, double cy, double r, double from, double to)
{
  double steps = MAX (2, ceil ((to - from) / (G_PI / 16)));

  gsk_path_builder_move_to (path, cx + r * cos (from), cy + r * sin (from));
  for (int i = 1; i <= steps; i++)
    {
      double a0 = from + (to - from) * (i - 1) / steps, a1 = from + (to - from) * i / steps;
      double k = 4.0 / 3.0 * tan ((a1 - a0) / 4);

      gsk_path_builder_cubic_to (path, cx + r * (cos (a0) - k * sin (a0)), cy + r * (sin (a0) + k * cos (a0)),
                                 cx + r * (cos (a1) + k * sin (a1)), cy + r * (sin (a1) - k * cos (a1)),
                                 cx + r * cos (a1), cy + r * sin (a1));
    }
}

static void
ring_snapshot (PodStatsChart *self, GtkSnapshot *snapshot, int width, int height)
{
  double size = MIN (width, height), r = (size - RING_WIDTH) / 2, cx = width / 2.0, cy = height / 2.0;
  double total = 0, at = -G_PI / 2;
  /* a gap between the shares, as wide at the ring's middle as 2 dp */
  double gap = 2.0 / r;
  guint n = 0;
  g_autoptr (GskStroke) stroke = gsk_stroke_new (RING_WIDTH);

  for (guint i = 0; i < self->values->len; i++)
    if (g_array_index (self->values, double, i) > 0)
      {
        total += g_array_index (self->values, double, i);
        n++;
      }
  if (total <= 0)
    {
      g_autoptr (GskPathBuilder) path = gsk_path_builder_new ();
      g_autoptr (GskPath) circle = NULL;
      GdkRGBA track = vibeos_color (VIBEOS_SURFACE_CONTAINER_HIGHEST);

      gsk_path_builder_add_circle (path, &GRAPHENE_POINT_INIT (cx, cy), r);
      circle = gsk_path_builder_free_to_path (g_steal_pointer (&path));
      gtk_snapshot_append_stroke (snapshot, circle, stroke, &track);
      return;
    }
  for (guint i = 0; i < self->values->len; i++)
    {
      double v = g_array_index (self->values, double, i), sweep = 2 * G_PI * v / total;
      g_autoptr (GskPathBuilder) path = NULL;
      g_autoptr (GskPath) arc = NULL;
      GdkRGBA color = slice_color (i);

      if (v <= 0)
        continue;
      path = gsk_path_builder_new ();
      if (n == 1)
        gsk_path_builder_add_circle (path, &GRAPHENE_POINT_INIT (cx, cy), r);
      else if (sweep > gap)
        append_arc (path, cx, cy, r, at + gap / 2, at + sweep - gap / 2);
      at += sweep;
      arc = gsk_path_builder_free_to_path (g_steal_pointer (&path));
      gtk_snapshot_append_stroke (snapshot, arc, stroke, &color);
    }
}

/* a round number of hours (or minutes) at least `max` ms, for the bars' top line */
static double
bars_scale (double max)
{
  static const double steps[] = { 1, 2, 5, 10, 15, 20, 30, 60, 120, 180, 240, 300, 600, 900, 1200, 1800, 3000, 6000 };

  for (guint i = 0; i < G_N_ELEMENTS (steps); i++)
    if (steps[i] * 60000 >= max)
      return steps[i] * 60000;
  return ceil (max / 6000 / 60000) * 6000 * 60000;
}

static void
text_at (GtkWidget *widget, GtkSnapshot *snapshot, const char *text, double x, double y, double xalign,
         const GdkRGBA *color)
{
  g_autoptr (PangoLayout) layout = gtk_widget_create_pango_layout (widget, text);
  int w, h;

  pango_layout_get_pixel_size (layout, &w, &h);
  gtk_snapshot_save (snapshot);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (round (x - w * xalign), round (y)));
  gtk_snapshot_append_layout (snapshot, layout, color);
  gtk_snapshot_restore (snapshot);
}

static int
text_width (GtkWidget *widget, const char *text)
{
  g_autoptr (PangoLayout) layout = gtk_widget_create_pango_layout (widget, text);
  int w;

  pango_layout_get_pixel_size (layout, &w, NULL);
  return w;
}

static void
bars_snapshot (PodStatsChart *self, GtkSnapshot *snapshot, int width, int height)
{
  GtkWidget *widget = GTK_WIDGET (self);
  GdkRGBA line = vibeos_color (VIBEOS_OUTLINE_VARIANT), text = vibeos_color (VIBEOS_ON_SURFACE_VARIANT);
  GdkRGBA bar = vibeos_color (VIBEOS_PRIMARY), dim = vibeos_color_alpha (VIBEOS_PRIMARY, 0.55);
  guint n = self->values->len;
  double max = 0, scale, top = 24, bottom = height - 24, slot;
  g_autofree char *scale_text = NULL;
  gboolean letters = FALSE;
  int line_height;

  if (!n)
    return;
  {
    g_autoptr (PangoLayout) layout = gtk_widget_create_pango_layout (widget, "0");

    pango_layout_get_pixel_size (layout, NULL, &line_height);
  }
  for (guint i = 0; i < n; i++)
    max = MAX (max, g_array_index (self->values, double, i));
  scale = bars_scale (MAX (max, 1));
  scale_text = pod_format_duration ((gint64) scale);
  slot = (double) width / n;

  /* the lines: the top one's value over it, the middle one, the base */
  for (int i = 0; i <= 2; i++)
    {
      double y = round (top + (bottom - top) * i / 2.0);

      gtk_snapshot_append_color (snapshot, &line, &GRAPHENE_RECT_INIT (0, y, width, 1));
    }
  text_at (widget, snapshot, scale_text, 0, top - line_height - 2, 0, &text);

  /* the months' names under the bars: their first letters where the names do not fit */
  for (guint i = 0; i < n && self->labels; i++)
    letters |= text_width (widget, self->labels->pdata[i]) > slot - 2;
  for (guint i = 0; i < n; i++)
    {
      guint index = gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL ? n - 1 - i : i;
      double v = g_array_index (self->values, double, index), w = MIN (slot * 0.6, 32), x = slot * i + (slot - w) / 2;
      double h = (bottom - top) * MIN (v / scale, 1);
      if (h > 0)
        {
          GskRoundedRect rect;
          double radius = MIN (4, w / 2);

          h = MAX (h, 2);
          gsk_rounded_rect_init (&rect, &GRAPHENE_RECT_INIT (x, bottom - h, w, h), &GRAPHENE_SIZE_INIT (radius, radius),
                                 &GRAPHENE_SIZE_INIT (radius, radius), &GRAPHENE_SIZE_INIT (0, 0),
                                 &GRAPHENE_SIZE_INIT (0, 0));
          gtk_snapshot_push_rounded_clip (snapshot, &rect);
          gtk_snapshot_append_color (snapshot, (int) index == self->index ? &bar : &dim, &rect.bounds);
          gtk_snapshot_pop (snapshot);
        }
      if (self->labels)
        {
          const char *label = self->labels->pdata[index];
          g_autofree char *first = NULL;

          if (letters)
            first = g_utf8_substring (label, 0, 1);
          text_at (widget, snapshot, first ? first : label, slot * i + slot / 2, bottom + 4, 0.5, &text);
        }
    }
}

static void
pod_stats_chart_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  PodStatsChart *self = POD_STATS_CHART (widget);
  int width = gtk_widget_get_width (widget), height = gtk_widget_get_height (widget);

  switch (self->kind)
    {
    case CHART_RING:
      ring_snapshot (self, snapshot, width, height);
      break;
    case CHART_BARS:
      bars_snapshot (self, snapshot, width, height);
      break;
    default:
      {
        GskRoundedRect dot;
        GdkRGBA color = slice_color (self->index);
        double size = MIN (MIN (width, height), DOT_SIZE);

        gsk_rounded_rect_init_from_rect (&dot, &GRAPHENE_RECT_INIT ((width - size) / 2, (height - size) / 2, size, size),
                                         size / 2);
        gtk_snapshot_push_rounded_clip (snapshot, &dot);
        gtk_snapshot_append_color (snapshot, &color, &dot.bounds);
        gtk_snapshot_pop (snapshot);
      }
      break;
    }
}

static void
pod_stats_chart_finalize (GObject *object)
{
  PodStatsChart *self = POD_STATS_CHART (object);

  g_array_unref (self->values);
  g_clear_pointer (&self->labels, g_ptr_array_unref);
  G_OBJECT_CLASS (pod_stats_chart_parent_class)->finalize (object);
}

static void
pod_stats_chart_class_init (PodStatsChartClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->finalize = pod_stats_chart_finalize;
  widget_class->measure = pod_stats_chart_measure;
  widget_class->snapshot = pod_stats_chart_snapshot;
  gtk_widget_class_set_css_name (widget_class, "podstatschart");
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_IMG);
}

static void
pod_stats_chart_init (PodStatsChart *self)
{
  self->values = g_array_new (FALSE, TRUE, sizeof (double));
  self->index = -1;
}

static GtkWidget *
chart_new (ChartKind kind, int index)
{
  PodStatsChart *self = g_object_new (POD_TYPE_STATS_CHART, NULL);

  self->kind = kind;
  self->index = index;
  if (kind == CHART_RING)
    gtk_widget_set_halign (GTK_WIDGET (self), GTK_ALIGN_CENTER);
  if (kind == CHART_DOT)
    {
      gtk_widget_set_valign (GTK_WIDGET (self), GTK_ALIGN_CENTER);
      gtk_accessible_update_state (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_STATE_HIDDEN, TRUE, -1);
    }
  return GTK_WIDGET (self);
}

static void
chart_add (GtkWidget *chart, double value, const char *label)
{
  PodStatsChart *self = POD_STATS_CHART (chart);

  g_array_append_val (self->values, value);
  if (label)
    {
      if (!self->labels)
        self->labels = g_ptr_array_new_with_free_func (g_free);
      g_ptr_array_add (self->labels, g_strdup (label));
    }
}

/* ---- the period counted ------------------------------------------------------------------------------------------ */

static const struct {
  const char *id, *name;
} periods[] = {
  { "all", N_("Everything") },
  { "year", N_("This year") },
  { "12-months", N_("The last 12 months") },
  { "30-days", N_("The last 30 days") },
  { "month", N_("This month") },
};

static guint
period_index (void)
{
  g_autofree char *period = pod_store_get_meta (pod_store_get_default (), "stats-period");

  for (guint i = 0; i < G_N_ELEMENTS (periods); i++)
    if (!g_strcmp0 (period, periods[i].id))
      return i;
  return 0;
}

/* where the period starts (Unix seconds), 0 for all */
static gint64
period_start (void)
{
  g_autoptr (GDateTime) now = g_date_time_new_now_local ();
  g_autoptr (GDateTime) start = NULL;
  int y, m, d;

  g_date_time_get_ymd (now, &y, &m, &d);
  switch (period_index ())
    {
    case 1:
      start = g_date_time_new_local (y, 1, 1, 0, 0, 0);
      break;
    case 2:
      {
        g_autoptr (GDateTime) first = g_date_time_new_local (y, m, 1, 0, 0, 0);

        start = g_date_time_add_months (first, -11);
      }
      break;
    case 3:
      {
        g_autoptr (GDateTime) today = g_date_time_new_local (y, m, d, 0, 0, 0);

        start = g_date_time_add_days (today, -29);
      }
      break;
    case 4:
      start = g_date_time_new_local (y, m, 1, 0, 0, 0);
      break;
    default:
      return 0;
    }
  return start ? g_date_time_to_unix (start) : 0;
}

static gint64
meta_int (const char *key)
{
  g_autofree char *value = pod_store_get_meta (pod_store_get_default (), key);

  return value ? g_ascii_strtoll (value, NULL, 10) : 0;
}

/* ---- the numbers ------------------------------------------------------------------------------------------------- */

typedef struct {
  gint64  since;                /* counted from (Unix seconds), 0 for all */
  GArray *feeds;                /* PodFeedStats, the most listened first */
  gint64  played_ms;
  guint   episodes_played;
  GArray *months;               /* (year * 100 + month, ms) pairs, from `since` */
} Numbers;

static void
numbers_clear (Numbers *n)
{
  g_clear_pointer (&n->feeds, g_array_unref);
  g_clear_pointer (&n->months, g_array_unref);
}

static int
by_played (gconstpointer a, gconstpointer b)
{
  const PodFeedStats *x = a, *y = b;

  return x->played_ms < y->played_ms ? 1 : x->played_ms > y->played_ms ? -1 : 0;
}

static void
numbers_read (Numbers *n)
{
  PodStore *store = pod_store_get_default ();
  gint64 start = period_start (), reset = meta_int ("stats-reset"), later = 0;
  gint64 since_month = 0;

  n->since = MAX (start, reset);
  n->feeds = pod_store_feed_stats (store, n->since);
  /* from a reset: less what its day had counted before it */
  if (reset && reset >= start)
    {
      g_autofree char *base = pod_store_get_meta (store, "stats-reset-base");
      g_auto (GStrv) parts = base ? g_strsplit (base, ";", -1) : NULL;

      for (guint i = 0; parts && parts[i]; i++)
        {
          gint64 id = g_ascii_strtoll (parts[i], NULL, 10);
          const char *colon = strchr (parts[i], ':');
          gint64 ms = colon ? g_ascii_strtoll (colon + 1, NULL, 10) : 0;

          for (guint j = 0; j < n->feeds->len; j++)
            {
              PodFeedStats *st = &g_array_index (n->feeds, PodFeedStats, j);

              if (st->feed_id == id)
                st->played_ms = MAX (0, st->played_ms - ms);
            }
        }
      g_array_sort (n->feeds, by_played);
    }
  n->played_ms = 0;
  n->episodes_played = 0;
  for (guint i = 0; i < n->feeds->len; i++)
    {
      n->played_ms += g_array_index (n->feeds, PodFeedStats, i).played_ms;
      n->episodes_played += g_array_index (n->feeds, PodFeedStats, i).episodes_played;
    }

  /* the months from the period's: the first of them only partly, what the podcasts counted less the later months */
  n->months = pod_store_month_stats (store);
  if (n->since)
    {
      g_autoptr (GDateTime) since = g_date_time_new_from_unix_local (n->since);
      guint i = 0;

      since_month = g_date_time_get_year (since) * 100 + g_date_time_get_month (since);
      while (i < n->months->len && ((gint64 *) n->months->data)[2 * i] < since_month)
        i++;
      g_array_remove_range (n->months, 0, i);
      for (i = 1; i < n->months->len; i++)
        later += ((gint64 *) n->months->data)[2 * i + 1];
      if (n->months->len && ((gint64 *) n->months->data)[0] == since_month)
        {
          gint64 *first = (gint64 *) n->months->data + 1;

          *first = CLAMP (n->played_ms - later, 0, *first);
        }
    }
}

/* ---- the page ---------------------------------------------------------------------------------------------------- */

typedef enum {
  TAB_SUBSCRIPTIONS,
  TAB_YEARS,
  TAB_DOWNLOADS,
  N_TABS
} Tab;

static const char *const tab_ids[N_TABS] = { "subscriptions", "years", "downloads" };

#define POD_TYPE_STATS_PAGE (pod_stats_page_get_type ())
G_DECLARE_FINAL_TYPE (PodStatsPage, pod_stats_page, POD, STATS_PAGE, GtkWidget)

struct _PodStatsPage {
  GtkWidget  parent_instance;
  GtkWidget *bar, *tabs[N_TABS], *stack, *columns[N_TABS];
  Tab        tab;
  guint      reload_id;
  gboolean   dirty;
};

G_DEFINE_FINAL_TYPE (PodStatsPage, pod_stats_page, GTK_TYPE_WIDGET)

static GtkWidget *
label_new (const char *text, const char *css_class)
{
  GtkWidget *label = gtk_label_new (text);

  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_label_set_wrap (GTK_LABEL (label), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (label), PANGO_WRAP_WORD_CHAR);
  if (css_class)
    gtk_widget_add_css_class (label, css_class);
  return label;
}

static void
column_clear (GtkWidget *column)
{
  GtkWidget *child;

  while ((child = gtk_widget_get_first_child (column)))
    gtk_box_remove (GTK_BOX (column), child);
}

/* the ring with its total in the middle, and a line under it */
static GtkWidget *
ring_head (GtkWidget *ring, const char *total, const char *what, const char *under)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *overlay = gtk_overlay_new ();
  GtkWidget *middle = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2), *label;

  gtk_overlay_set_child (GTK_OVERLAY (overlay), ring);
  label = label_new (total, "pod-stats-total");
  gtk_label_set_xalign (GTK_LABEL (label), 0.5);
  gtk_label_set_justify (GTK_LABEL (label), GTK_JUSTIFY_CENTER);
  gtk_label_set_max_width_chars (GTK_LABEL (label), 8);
  gtk_box_append (GTK_BOX (middle), label);
  label = label_new (what, "pod-stats-what");
  gtk_label_set_xalign (GTK_LABEL (label), 0.5);
  gtk_label_set_justify (GTK_LABEL (label), GTK_JUSTIFY_CENTER);
  gtk_label_set_max_width_chars (GTK_LABEL (label), 12);
  gtk_box_append (GTK_BOX (middle), label);
  gtk_widget_set_halign (middle, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (middle, GTK_ALIGN_CENTER);
  gtk_widget_set_size_request (middle, RING_SIZE - 2 * RING_WIDTH - 16, -1);
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), middle);
  gtk_widget_set_halign (overlay, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (box), overlay);
  if (under)
    {
      label = label_new (under, "pod-stats-under");
      gtk_label_set_xalign (GTK_LABEL (label), 0.5);
      gtk_label_set_justify (GTK_LABEL (label), GTK_JUSTIFY_CENTER);
      gtk_box_append (GTK_BOX (box), label);
    }
  gtk_widget_add_css_class (box, "pod-stats-head");
  return box;
}

static void
on_feed_row (GtkWidget *row, PodStatsPage *self)
{
  gint64 id = *(gint64 *) g_object_get_data (G_OBJECT (row), "pod-feed-id");

  pod_window_push_from (GTK_WIDGET (self), pod_feed_page_new (id), row);
}

/* a podcast's row: its cover, title and numbers, the dot of its share */
static GtkWidget *
feed_row (PodStatsPage *self, PodFeed *feed, const char *detail, int slice)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 16), *text = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  GtkWidget *cover = pod_cover_new (48), *title, *press;
  gint64 *id = g_new (gint64, 1);

  pod_cover_set_radius (POD_COVER (cover), 6);
  pod_cover_set (POD_COVER (cover), feed->image, pod_feed_get_title (feed));
  gtk_widget_set_valign (cover, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (box), cover);
  title = label_new (pod_feed_get_title (feed), "pod-stats-row-title");
  gtk_label_set_lines (GTK_LABEL (title), 2);
  gtk_label_set_ellipsize (GTK_LABEL (title), PANGO_ELLIPSIZE_END);
  gtk_box_append (GTK_BOX (text), title);
  gtk_box_append (GTK_BOX (text), label_new (detail, "pod-stats-row-detail"));
  gtk_widget_set_hexpand (text, TRUE);
  gtk_widget_set_valign (text, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (box), text);
  gtk_box_append (GTK_BOX (box), chart_new (CHART_DOT, slice));
  gtk_widget_add_css_class (box, "pod-stats-row");
  press = vibeos_pressable_new (box);
  *id = feed->id;
  g_object_set_data_full (G_OBJECT (press), "pod-feed-id", id, g_free);
  gtk_accessible_update_property (GTK_ACCESSIBLE (press), GTK_ACCESSIBLE_PROPERTY_LABEL, pod_feed_get_title (feed),
                                  GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, detail, -1);
  g_signal_connect (press, "clicked", G_CALLBACK (on_feed_row), self);
  return press;
}

static char *
since_text (gint64 since)
{
  g_autoptr (GDateTime) when = NULL, now = g_date_time_new_now_local ();
  g_autofree char *date = NULL;
  int days;

  if (!since)
    since = pod_store_stats_since (pod_store_get_default ());
  if (!since)
    return NULL;
  when = g_date_time_new_from_unix_local (since);
  days = g_date_time_get_year (now) == g_date_time_get_year (when)
           ? g_date_time_get_day_of_year (now) - g_date_time_get_day_of_year (when) : 2;
  if (days == 0)
    return g_strdup (_("Since today"));
  if (days == 1)
    return g_strdup (_("Since yesterday"));
  date = pod_format_date (since);
  /* TRANSLATORS: the statistics' period: "Since 3 Dec", "Since 3 Dec 2025" */
  return g_strdup_printf (_("Since %s"), date);
}

static void
build_subscriptions (PodStatsPage *self, Numbers *n)
{
  GtkWidget *column = self->columns[TAB_SUBSCRIPTIONS], *ring, *list;
  PodStore *store = pod_store_get_default ();
  g_autofree char *total = NULL, *under = NULL, *since = NULL;
  int shown = 0;

  column_clear (column);
  if (n->played_ms <= 0)
    {
      gtk_box_append (GTK_BOX (column), pod_empty_new ("pod-stats-symbolic", _("Nothing listened to yet"),
                                                       _("The time you listen to each podcast is counted here.")));
      return;
    }
  ring = chart_new (CHART_RING, -1);
  for (guint i = 0; i < n->feeds->len; i++)
    {
      const PodFeedStats *st = &g_array_index (n->feeds, PodFeedStats, i);

      if (st->played_ms <= 0)
        continue;
      /* the first podcasts a share each, the others one together */
      if (shown <= N_SLICES)
        chart_add (ring, st->played_ms, NULL);
      else
        g_array_index (POD_STATS_CHART (ring)->values, double, N_SLICES) += st->played_ms;
      shown++;
    }
  total = pod_format_duration (n->played_ms);
  since = since_text (n->since);
  {
    g_autofree char *played = g_strdup_printf (ngettext ("%u episode played", "%u episodes played",
                                                         n->episodes_played), n->episodes_played);

    under = since ? g_strdup_printf ("%s · %s", since, played) : g_strdup (played);
  }
  gtk_box_append (GTK_BOX (column), ring_head (ring, total, _("listened"), under));

  list = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  shown = 0;
  for (guint i = 0; i < n->feeds->len; i++)
    {
      const PodFeedStats *st = &g_array_index (n->feeds, PodFeedStats, i);
      g_autoptr (PodFeed) feed = NULL;
      g_autofree char *time = NULL, *detail = NULL;

      if (st->played_ms <= 0)
        continue;
      feed = pod_store_feed (store, st->feed_id);
      if (!feed)
        continue;
      time = pod_format_duration (st->played_ms);
      /* TRANSLATORS: a podcast's statistics: "3 h 20 min · 4 episodes played" */
      detail = st->episodes_played
        ? g_strdup_printf (ngettext ("%s · %u episode played", "%s · %u episodes played", st->episodes_played), time,
                           st->episodes_played)
        : g_strdup (time);
      gtk_box_append (GTK_BOX (list), feed_row (self, feed, detail, MIN (shown, N_SLICES)));
      shown++;
    }
  gtk_widget_add_css_class (list, "pod-stats-list");
  gtk_box_append (GTK_BOX (column), list);
}

static void
build_years (PodStatsPage *self, Numbers *n)
{
  GtkWidget *column = self->columns[TAB_YEARS], *chart, *list;
  g_autoptr (GDateTime) now = g_date_time_new_now_local ();
  g_autoptr (GDateTime) first = g_date_time_new_local (g_date_time_get_year (now), g_date_time_get_month (now), 1,
                                                       12, 0, 0);
  g_autoptr (GArray) years = g_array_new (FALSE, TRUE, sizeof (gint64) * 2);
  const gint64 *months = (const gint64 *) n->months->data;
  gint64 sum = 0;

  column_clear (column);
  for (guint i = 0; i < n->months->len; i++)
    sum += months[2 * i + 1];
  if (sum <= 0)
    {
      gtk_box_append (GTK_BOX (column), pod_empty_new ("pod-stats-symbolic", _("Nothing listened to yet"),
                                                       _("The time you listen is counted here, month by month.")));
      return;
    }

  /* the last 12 months, this one last */
  gtk_box_append (GTK_BOX (column), label_new (_("The last 12 months"), "pod-stats-header"));
  chart = chart_new (CHART_BARS, 11);
  for (int k = 11; k >= 0; k--)
    {
      g_autoptr (GDateTime) month = g_date_time_add_months (first, -k);
      gint64 key = g_date_time_get_year (month) * 100 + g_date_time_get_month (month), ms = 0;
      g_autofree char *name = g_date_time_format (month, "%b");

      for (guint i = 0; i < n->months->len; i++)
        if (months[2 * i] == key)
          ms = months[2 * i + 1];
      chart_add (chart, ms, name);
    }
  gtk_widget_add_css_class (chart, "pod-stats-bars");
  gtk_box_append (GTK_BOX (column), chart);

  /* every year counted, the newest first */
  for (guint i = 0; i < n->months->len; i++)
    {
      gint64 year = months[2 * i] / 100;
      gint64 *last = years->len ? (gint64 *) years->data + 2 * (years->len - 1) : NULL;

      if (last && last[0] == year)
        last[1] += months[2 * i + 1];
      else
        {
          gint64 pair[2] = { year, months[2 * i + 1] };

          g_array_append_vals (years, pair, 1);
        }
    }
  gtk_box_append (GTK_BOX (column), label_new (_("Years"), "pod-stats-header"));
  list = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  for (int i = years->len - 1; i >= 0; i--)
    {
      const gint64 *pair = (const gint64 *) years->data + 2 * i;
      GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 16), *label;
      g_autofree char *year = g_strdup_printf ("%" G_GINT64_FORMAT, pair[0]), *time = pod_format_duration (pair[1]);

      label = label_new (year, "pod-stats-row-title");
      gtk_widget_set_hexpand (label, TRUE);
      gtk_box_append (GTK_BOX (row), label);
      label = label_new (time, "pod-stats-row-value");
      gtk_label_set_wrap (GTK_LABEL (label), FALSE);
      gtk_widget_add_css_class (label, "vibeos-tabular");
      gtk_box_append (GTK_BOX (row), label);
      gtk_widget_add_css_class (row, "pod-stats-year");
      gtk_box_append (GTK_BOX (list), row);
    }
  gtk_widget_add_css_class (list, "pod-stats-list");
  gtk_box_append (GTK_BOX (column), list);
  {
    g_autofree char *since = since_text (n->since);

    if (since)
      gtk_box_append (GTK_BOX (column), label_new (since, "pod-stats-note"));
  }
}

static void
build_downloads (PodStatsPage *self, Numbers *n)
{
  GtkWidget *column = self->columns[TAB_DOWNLOADS], *ring, *list;
  PodStore *store = pod_store_get_default ();
  g_autoptr (GArray) feeds = g_array_copy (n->feeds);
  g_autofree char *total = NULL, *under = NULL;
  gint64 bytes = 0;
  guint episodes = 0;
  int shown = 0;

  column_clear (column);
  for (guint i = 0; i < feeds->len; i++)
    {
      bytes += g_array_index (feeds, PodFeedStats, i).downloaded_bytes;
      episodes += g_array_index (feeds, PodFeedStats, i).downloaded;
    }
  if (!episodes)
    {
      gtk_box_append (GTK_BOX (column), pod_empty_new ("pod-download-symbolic", _("Nothing downloaded"),
                                                       _("The space the episodes you download take is shown here.")));
      return;
    }
  /* the largest first */
  for (guint i = 0; i < feeds->len; i++)
    g_array_index (feeds, PodFeedStats, i).played_ms = g_array_index (feeds, PodFeedStats, i).downloaded_bytes;
  g_array_sort (feeds, by_played);

  ring = chart_new (CHART_RING, -1);
  for (guint i = 0; i < feeds->len; i++)
    {
      const PodFeedStats *st = &g_array_index (feeds, PodFeedStats, i);

      if (!st->downloaded)
        continue;
      if (shown <= N_SLICES)
        chart_add (ring, MAX (st->downloaded_bytes, 1), NULL);
      else
        g_array_index (POD_STATS_CHART (ring)->values, double, N_SLICES) += MAX (st->downloaded_bytes, 1);
      shown++;
    }
  total = pod_format_size (bytes);
  under = g_strdup_printf (ngettext ("%u episode downloaded", "%u episodes downloaded", episodes), episodes);
  gtk_box_append (GTK_BOX (column), ring_head (ring, total, _("on this device"), under));

  list = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  shown = 0;
  for (guint i = 0; i < feeds->len; i++)
    {
      const PodFeedStats *st = &g_array_index (feeds, PodFeedStats, i);
      g_autoptr (PodFeed) feed = NULL;
      g_autofree char *size = NULL, *detail = NULL;

      if (!st->downloaded)
        continue;
      feed = pod_store_feed (store, st->feed_id);
      if (!feed)
        continue;
      size = pod_format_size (st->downloaded_bytes);
      /* TRANSLATORS: a podcast's downloads: "21.5 MB · 2 episodes" */
      detail = g_strdup_printf (ngettext ("%s · %u episode", "%s · %u episodes", st->downloaded), size,
                                st->downloaded);
      gtk_box_append (GTK_BOX (list), feed_row (self, feed, detail, MIN (shown, N_SLICES)));
      shown++;
    }
  gtk_widget_add_css_class (list, "pod-stats-list");
  gtk_box_append (GTK_BOX (column), list);
}

static void
stats_reload (PodStatsPage *self)
{
  Numbers n = { 0 };

  numbers_read (&n);
  build_subscriptions (self, &n);
  build_years (self, &n);
  build_downloads (self, &n);
  numbers_clear (&n);
  self->dirty = FALSE;
}

static gboolean
on_reload_timeout (gpointer data)
{
  PodStatsPage *self = data;

  self->reload_id = 0;
  stats_reload (self);
  return G_SOURCE_REMOVE;
}

/* the store changed: counted again a moment later (once for many changes), or when the page shows again */
static void
on_store_changed (PodStatsPage *self)
{
  if (!gtk_widget_get_mapped (GTK_WIDGET (self)))
    {
      self->dirty = TRUE;
      return;
    }
  if (!self->reload_id)
    self->reload_id = g_timeout_add (1000, on_reload_timeout, self);
}

static void
on_map (PodStatsPage *self)
{
  if (self->dirty)
    stats_reload (self);
}

static void
stats_show_tab (PodStatsPage *self, Tab tab)
{
  self->tab = tab;
  for (int i = 0; i < N_TABS; i++)
    {
      if (i == (int) tab)
        gtk_widget_add_css_class (self->tabs[i], "selected");
      else
        gtk_widget_remove_css_class (self->tabs[i], "selected");
      gtk_accessible_update_state (GTK_ACCESSIBLE (self->tabs[i]), GTK_ACCESSIBLE_STATE_SELECTED, i == (int) tab, -1);
    }
  gtk_stack_set_visible_child_name (GTK_STACK (self->stack), tab_ids[tab]);
}

static void
on_tab (GtkWidget *tab, PodStatsPage *self)
{
  stats_show_tab (self, GPOINTER_TO_INT (g_object_get_data (G_OBJECT (tab), "pod-tab")));
}

/* ---- ⋮: the period, and reset ------------------------------------------------------------------------------------ */

static void
on_period_response (VibeosDialog *dialog, int response, PodStatsPage *self)
{
  GtkWidget *box = g_object_get_data (G_OBJECT (dialog), "pod-choices");
  guint i = 0;

  if (response != VIBEOS_RESPONSE_OK)
    return;
  for (GtkWidget *child = gtk_widget_get_first_child (box); child; child = gtk_widget_get_next_sibling (child), i++)
    if (gtk_check_button_get_active (GTK_CHECK_BUTTON (child)) && i < G_N_ELEMENTS (periods))
      pod_store_set_meta (pod_store_get_default (), "stats-period", periods[i].id);
  stats_reload (self);
}

static void
stats_period (gpointer data)
{
  PodStatsPage *self = data;
  VibeosDialog *dialog = vibeos_dialog_new (_("Count from"));
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *group = NULL;
  guint current = period_index ();

  for (guint i = 0; i < G_N_ELEMENTS (periods); i++)
    {
      GtkWidget *check = gtk_check_button_new_with_label (_(periods[i].name));

      if (group)
        gtk_check_button_set_group (GTK_CHECK_BUTTON (check), GTK_CHECK_BUTTON (group));
      else
        group = check;
      gtk_check_button_set_active (GTK_CHECK_BUTTON (check), i == current);
      gtk_widget_add_css_class (check, "pod-period");
      gtk_box_append (GTK_BOX (box), check);
    }
  g_object_set_data (G_OBJECT (dialog), "pod-choices", box);
  /* scrolled when the window is short (a phone on its side) */
  vibeos_dialog_set_content (dialog, pod_scroll_new (box));
  vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (dialog, _("OK"), VIBEOS_RESPONSE_OK);
  g_signal_connect_object (dialog, "response", G_CALLBACK (on_period_response), self, 0);
  vibeos_dialog_present (dialog, GTK_WIDGET (self));
}

static void
on_reset_response (VibeosDialog *dialog, int response, PodStatsPage *self)
{
  PodStore *store = pod_store_get_default ();
  gint64 now = g_get_real_time () / G_USEC_PER_SEC;
  g_autoptr (GArray) today = NULL;
  g_autoptr (GString) base = g_string_new (NULL);
  g_autofree char *when = g_strdup_printf ("%" G_GINT64_FORMAT, now);

  if (response != VIBEOS_RESPONSE_OK)
    return;
  /* what today counted so far, per podcast: the store counts by the day */
  today = pod_store_feed_stats (store, now);
  for (guint i = 0; i < today->len; i++)
    {
      const PodFeedStats *st = &g_array_index (today, PodFeedStats, i);

      if (st->played_ms > 0)
        g_string_append_printf (base, "%s%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT, base->len ? ";" : "", st->feed_id,
                                st->played_ms);
    }
  pod_store_set_meta (store, "stats-reset-base", base->str);
  pod_store_set_meta (store, "stats-reset", when);
  stats_reload (self);
  pod_window_toast (GTK_WIDGET (self), _("Statistics reset"));
}

static void
stats_reset (gpointer data)
{
  PodStatsPage *self = data;
  VibeosDialog *dialog = vibeos_dialog_new (_("Reset statistics?"));

  vibeos_dialog_set_message (dialog, _("The time listened and the episodes played are counted again from now. "
                                       "Your podcasts and episodes stay as they are."));
  vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (dialog, _("Reset"), VIBEOS_RESPONSE_OK);
  g_signal_connect_object (dialog, "response", G_CALLBACK (on_reset_response), self, 0);
  vibeos_dialog_present (dialog, GTK_WIDGET (self));
}

static void
on_more (GtkWidget *button, PodStatsPage *self)
{
  VibeosMenu *menu = vibeos_menu_new ();

  vibeos_menu_append (menu, _("Count from…"), stats_period, self);
  vibeos_menu_append (menu, _("Reset statistics"), stats_reset, self);
  vibeos_menu_present (menu, button);
}

/* the steps: "tab:subscriptions|years|downloads", "period" (the period's dialog), "reset" (its question) */
static gboolean
stats_step (GtkWidget *page, const char *step, const char *arg)
{
  PodStatsPage *self = POD_STATS_PAGE (page);

  if (!strcmp (step, "tab"))
    {
      for (int i = 0; i < N_TABS; i++)
        if (!g_strcmp0 (arg, tab_ids[i]))
          {
            stats_show_tab (self, i);
            return TRUE;
          }
      return FALSE;
    }
  if (!strcmp (step, "period"))
    stats_period (self);
  else if (!strcmp (step, "reset"))
    stats_reset (self);
  else
    return FALSE;
  return TRUE;
}

static void
pod_stats_page_dispose (GObject *object)
{
  PodStatsPage *self = POD_STATS_PAGE (object);
  GtkWidget *child;

  g_clear_handle_id (&self->reload_id, g_source_remove);
  while ((child = gtk_widget_get_first_child (GTK_WIDGET (self))))
    gtk_widget_unparent (child);
  G_OBJECT_CLASS (pod_stats_page_parent_class)->dispose (object);
}

static void
pod_stats_page_class_init (PodStatsPageClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = pod_stats_page_dispose;
  gtk_widget_class_set_layout_manager_type (widget_class, GTK_TYPE_BOX_LAYOUT);
  gtk_widget_class_set_css_name (widget_class, "podstats");
}

static void
pod_stats_page_init (PodStatsPage *self)
{
  gtk_orientable_set_orientation (GTK_ORIENTABLE (gtk_widget_get_layout_manager (GTK_WIDGET (self))),
                                  GTK_ORIENTATION_VERTICAL);
  gtk_widget_add_css_class (GTK_WIDGET (self), "pod-page");
  gtk_widget_set_hexpand (GTK_WIDGET (self), TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (self), TRUE);
}

GtkWidget *
pod_stats_page_new (void)
{
  static const char *const names[N_TABS] = { N_("Subscriptions"), N_("Years"), N_("Downloads") };
  PodStatsPage *self = g_object_new (POD_TYPE_STATS_PAGE, NULL);
  GtkWidget *strip = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0), *more;
  PodStore *store = pod_store_get_default ();

  self->bar = vibeos_top_bar_new (_("Statistics"));
  vibeos_top_bar_set_back (VIBEOS_TOP_BAR (self->bar), TRUE);
  g_signal_connect_swapped (self->bar, "back", G_CALLBACK (pod_window_pop), self);
  more = vibeos_top_bar_add_action (VIBEOS_TOP_BAR (self->bar), "vibeos-more-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (more), GTK_ACCESSIBLE_PROPERTY_LABEL, _("More options"), -1);
  g_signal_connect (more, "clicked", G_CALLBACK (on_more), self);
  gtk_widget_set_parent (self->bar, GTK_WIDGET (self));

  /* the tabs, each as wide as the others, the line under the one shown as wide as its name */
  gtk_box_set_homogeneous (GTK_BOX (strip), TRUE);
  self->stack = gtk_stack_new ();
  for (int i = 0; i < N_TABS; i++)
    {
      GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *label = gtk_label_new (_(names[i]));
      GtkWidget *line = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
      g_autoptr (GtkSizeGroup) group = gtk_size_group_new (GTK_SIZE_GROUP_HORIZONTAL);

      gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
      gtk_widget_set_vexpand (label, TRUE);
      gtk_widget_add_css_class (label, "pod-tab-label");
      gtk_box_append (GTK_BOX (box), label);
      gtk_widget_set_halign (line, GTK_ALIGN_CENTER);
      gtk_widget_add_css_class (line, "pod-tab-line");
      gtk_box_append (GTK_BOX (box), line);
      gtk_size_group_add_widget (group, label);
      gtk_size_group_add_widget (group, line);
      self->tabs[i] = vibeos_pressable_new (box);
      gtk_widget_add_css_class (self->tabs[i], "pod-tab");
      gtk_accessible_update_property (GTK_ACCESSIBLE (self->tabs[i]), GTK_ACCESSIBLE_PROPERTY_LABEL, _(names[i]), -1);
      g_object_set_data (G_OBJECT (self->tabs[i]), "pod-tab", GINT_TO_POINTER (i));
      g_signal_connect (self->tabs[i], "clicked", G_CALLBACK (on_tab), self);
      gtk_box_append (GTK_BOX (strip), self->tabs[i]);

      self->columns[i] = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
      gtk_widget_add_css_class (self->columns[i], "pod-stats-column");
      gtk_stack_add_named (GTK_STACK (self->stack), pod_scroll_new (pod_clamp (self->columns[i])), tab_ids[i]);
    }
  gtk_widget_add_css_class (strip, "pod-tabs");
  gtk_widget_set_parent (strip, GTK_WIDGET (self));
  gtk_widget_set_vexpand (self->stack, TRUE);
  gtk_widget_set_parent (self->stack, GTK_WIDGET (self));

  stats_reload (self);
  stats_show_tab (self, TAB_SUBSCRIPTIONS);
  g_signal_connect_object (store, "feeds-changed", G_CALLBACK (on_store_changed), self, G_CONNECT_SWAPPED);
  g_signal_connect_object (store, "episodes-changed", G_CALLBACK (on_store_changed), self, G_CONNECT_SWAPPED);
  g_signal_connect (self, "map", G_CALLBACK (on_map), NULL);
  g_object_set_data (G_OBJECT (self), "pod-step", (gpointer) stats_step);
  return GTK_WIDGET (self);
}
