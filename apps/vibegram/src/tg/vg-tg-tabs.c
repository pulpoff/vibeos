/* vg-tg-tabs: Telegram's bottom tab bar (vg-tg-tabs.h). Numbers from MainTabsActivity, MainTabsLayout and
 * GlassTabView (SPEC A1 §0). All in dp; the bar's pieces sit at Telegram's fractional places through transforms. */
#include "vg-tg-tabs.h"
#include "vg-tg-dump.h"
#include "vg-tg-lottie.h"
#include "vg-tg-motion.h"
#include "vg-tg-theme.h"
#include "vg-draw.h"

#include <math.h>
#include <string.h>
#include <vibeos.h>

#define BOX_HEIGHT     72.0     /* MAIN_TABS_HEIGHT_WITH_MARGINS */
#define BOX_MAX_WIDTH  344.0
#define BOX_PADDING    12.0
#define GLASS_PADDING  7.666
#define TABS_MIN       320.0
#define TAB_HEIGHT     48.0
#define FADE           60.0
#define ICON           24.0
#define ICON_TOP       4.0
#define LABEL_TOP      28.33
#define PICTURE        22.0
#define PICTURE_TOP    5.0
#define SELECT_MS      320
#define COUNTER_MS     380
#define REVEAL_MS      380
#define REVEAL_DROP    40.0

static const double pass_text[] = { 12, 12, 10 };
static const double pass_padding[] = { 16, 8, 4 };

/* ---- one tab ---- */

#define VG_TYPE_TG_TAB (vg_tg_tab_get_type ())
G_DECLARE_FINAL_TYPE (VgTgTab, vg_tg_tab, VG, TG_TAB, GtkWidget)

struct _VgTgTab {
  GtkWidget    parent;
  char        *label;
  VgTgLottie  *icon;
  PangoLayout *layout;
  double       text_sp;       /* the pass's: 12 or 10 */
  double       width;         /* the visual width in dp (the allocation is this rounded up) */
  gboolean     selected;
  VgTgAnim    *select;
  double       f;             /* how selected, 0..1, decelerated */
  guint        count;
  PangoLayout *count_layout;
  VgTgAnim    *counter;
  double       c;             /* how shown the counter is, 0..1 */
  gboolean     long_pressed;
  GtkWidget   *picture;       /* instead of the icon: the Profile tab's */
};

G_DEFINE_FINAL_TYPE (VgTgTab, vg_tg_tab, GTK_TYPE_WIDGET)

static void tabs_activated    (GtkWidget *tabs, VgTgTab *tab);
static void tabs_long_pressed (GtkWidget *tabs, VgTgTab *tab);

static GdkRGBA
blend (GdkRGBA a, GdkRGBA b, double f)
{
  return (GdkRGBA) { a.red + (b.red - a.red) * f, a.green + (b.green - a.green) * f, a.blue + (b.blue - a.blue) * f,
                     a.alpha + (b.alpha - a.alpha) * f };
}

static void
tab_font (VgTgTab *self)
{
  vg_draw_layout_font (self->layout, self->text_sp, self->selected ? 800 : 500);
}

static double
tab_text_width (VgTgTab *self)
{
  PangoRectangle logical;
  pango_layout_set_width (self->layout, -1);
  pango_layout_get_extents (self->layout, NULL, &logical);
  return logical.width / (double) PANGO_SCALE;
}

static void
on_select (VgTgAnim *anim, double value, gpointer data)
{
  VgTgTab *self = data;
  self->f = value;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
on_counter (VgTgAnim *anim, double value, gpointer data)
{
  VgTgTab *self = data;
  self->c = value;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
tab_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VgTgTab *self = VG_TG_TAB (widget);
  double w = self->width, cx = w / 2 + 11, cy = 10;
  GdkRGBA unselected = vg_tg_color (VG_TG_GLASS_TAB_UNSELECTED);
  GdkRGBA icon_color = blend (unselected, vg_tg_color (VG_TG_GLASS_TAB_SELECTED), self->f);
  GdkRGBA text_color = blend (unselected, vg_tg_color (VG_TG_GLASS_TAB_SELECTED_TEXT), self->f);
  double count_w = 0;

  /* the selected tab's pill: the whole cell, 9 % of glass_tabSelected, growing from 0.6 */
  if (self->f > 0)
    {
      GdkRGBA pill = vg_tg_color_alpha (VG_TG_GLASS_TAB_SELECTED, 0.09f * vg_tg_curve (VG_TG_DECELERATE, self->f));
      double s = 0.6 + 0.4 * self->f, r = MIN (w, TAB_HEIGHT) / 2;
      GskRoundedRect rr;
      gtk_snapshot_save (snapshot);
      gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (w / 2, TAB_HEIGHT / 2));
      gtk_snapshot_scale (snapshot, s, s);
      gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (-w / 2, -TAB_HEIGHT / 2));
      gsk_rounded_rect_init_from_rect (&rr, &GRAPHENE_RECT_INIT (0, 0, w, TAB_HEIGHT), r);
      gtk_snapshot_push_rounded_clip (snapshot, &rr);
      gtk_snapshot_append_color (snapshot, &pill, &rr.bounds);
      gtk_snapshot_pop (snapshot);
      gtk_snapshot_restore (snapshot);
    }

  if (self->c > 0)
    {
      int tw;
      vg_draw_size (self->count_layout, &tw, NULL);
      count_w = MAX (16, tw + 8);
    }

  /* the icon (or the picture), the counter's ring cut out of it */
  if (self->picture != NULL)
    gtk_widget_snapshot_child (widget, self->picture, snapshot);
  else if (self->icon != NULL)
    {
      if (self->c > 0)
        {
          double gap = 1.33;
          GskRoundedRect ring;
          gtk_snapshot_push_mask (snapshot, GSK_MASK_MODE_INVERTED_ALPHA);
          gtk_snapshot_save (snapshot);
          gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (cx, cy));
          gtk_snapshot_scale (snapshot, self->c, self->c);
          gsk_rounded_rect_init_from_rect (&ring, &GRAPHENE_RECT_INIT (-count_w / 2 - gap, -8 - gap, count_w + 2 * gap,
                                                                         16 + 2 * gap), 9.333);
          gtk_snapshot_push_rounded_clip (snapshot, &ring);
          gtk_snapshot_append_color (snapshot, &(GdkRGBA) { 0, 0, 0, 1 }, &ring.bounds);
          gtk_snapshot_pop (snapshot);
          gtk_snapshot_restore (snapshot);
          gtk_snapshot_pop (snapshot);
        }
      gtk_snapshot_save (snapshot);
      gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT ((w - ICON) / 2, ICON_TOP));
      gtk_symbolic_paintable_snapshot_symbolic (GTK_SYMBOLIC_PAINTABLE (self->icon), snapshot, ICON, ICON,
                                                &icon_color, 1);
      gtk_snapshot_restore (snapshot);
      if (self->c > 0)
        gtk_snapshot_pop (snapshot);
    }

  /* the label: the cell's width, centred, one line, ellipsized */
  pango_layout_set_width (self->layout, (int) (w * PANGO_SCALE));
  vg_draw_text (snapshot, self->layout, 0, LABEL_TOP, &text_color);
  if (vg_tg_dump_enabled ())
    {
      PangoRectangle ink;
      pango_layout_get_pixel_extents (self->layout, NULL, &ink);
      vg_tg_dump_rect (widget, "tab.cell", 0, 0, w, TAB_HEIGHT);
      vg_tg_dump_rect (widget, "tab.icon", (w - ICON) / 2, ICON_TOP, ICON, ICON);
      vg_tg_dump_rect (widget, "tab.label", ink.x, LABEL_TOP + ink.y, ink.width, ink.height);
      if (self->c > 0)
        vg_tg_dump_rect (widget, "tab.counter", cx - count_w / 2, cy - 8, count_w, 16);
    }

  /* the counter: 16 dp, telegram_color, 10 sp Medium white, growing from its centre */
  if (self->c > 0)
    {
      GdkRGBA fill = vg_tg_color (VG_TG_TELEGRAM_COLOR), white = { 1, 1, 1, 1 };
      int tw, th;
      vg_draw_size (self->count_layout, &tw, &th);
      gtk_snapshot_save (snapshot);
      gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (cx, cy));
      gtk_snapshot_scale (snapshot, self->c, self->c);
      vg_draw_rect (snapshot, -count_w / 2, -8, count_w, 16, 8, &fill);
      vg_draw_text (snapshot, self->count_layout, -tw / 2.0, -th / 2.0, &white);
      gtk_snapshot_restore (snapshot);
    }
}

static void
tab_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
             int *minimum_baseline, int *natural_baseline)
{
  *minimum = *natural = orientation == GTK_ORIENTATION_VERTICAL ? (int) TAB_HEIGHT : 0;
}

static void
tab_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  VgTgTab *self = VG_TG_TAB (widget);
  if (self->picture != NULL)
    gtk_widget_allocate (self->picture, (int) PICTURE, (int) PICTURE, -1,
                         gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT ((self->width - PICTURE) / 2,
                                                                              PICTURE_TOP)));
}

static void
on_click_released (GtkGestureClick *gesture, int n_press, double x, double y, gpointer data)
{
  VgTgTab *self = data;
  GtkWidget *widget = GTK_WIDGET (self);
  if (self->long_pressed)
    {
      self->long_pressed = FALSE;
      return;
    }
  if (x < 0 || y < 0 || x > self->width || y > gtk_widget_get_height (widget))
    return;
  tabs_activated (gtk_widget_get_parent (widget), self);
}

static void
on_click_pressed (GtkGestureClick *gesture, int n_press, double x, double y, gpointer data)
{
  VG_TG_TAB (data)->long_pressed = FALSE;
}

static void
on_long_pressed (GtkGestureLongPress *gesture, double x, double y, gpointer data)
{
  VgTgTab *self = data;
  self->long_pressed = TRUE;
  tabs_long_pressed (gtk_widget_get_parent (GTK_WIDGET (self)), self);
}

static gboolean
on_key (GtkEventControllerKey *controller, guint keyval, guint keycode, GdkModifierType state, gpointer data)
{
  if (keyval != GDK_KEY_Return && keyval != GDK_KEY_KP_Enter && keyval != GDK_KEY_space)
    return FALSE;
  tabs_activated (gtk_widget_get_parent (GTK_WIDGET (data)), data);
  return TRUE;
}

static void
on_icon_invalidated (GdkPaintable *paintable, gpointer data)
{
  gtk_widget_queue_draw (data);
}

static void
tab_dispose (GObject *object)
{
  VgTgTab *self = VG_TG_TAB (object);
  g_clear_pointer (&self->select, vg_tg_anim_free);
  g_clear_pointer (&self->counter, vg_tg_anim_free);
  if (self->icon != NULL)
    {
      g_signal_handlers_disconnect_by_data (self->icon, self);
      vg_tg_lottie_stop (self->icon);
      g_clear_object (&self->icon);
    }
  g_clear_pointer (&self->picture, gtk_widget_unparent);
  g_clear_object (&self->layout);
  g_clear_object (&self->count_layout);
  G_OBJECT_CLASS (vg_tg_tab_parent_class)->dispose (object);
}

static void
tab_finalize (GObject *object)
{
  g_free (VG_TG_TAB (object)->label);
  G_OBJECT_CLASS (vg_tg_tab_parent_class)->finalize (object);
}

static void
vg_tg_tab_class_init (VgTgTabClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);
  G_OBJECT_CLASS (klass)->dispose = tab_dispose;
  G_OBJECT_CLASS (klass)->finalize = tab_finalize;
  widget_class->snapshot = tab_snapshot;
  widget_class->measure = tab_measure;
  widget_class->size_allocate = tab_size_allocate;
  gtk_widget_class_set_css_name (widget_class, "tg-main-tab");
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_TAB);
}

static void
vg_tg_tab_init (VgTgTab *self)
{
  GtkGesture *click = gtk_gesture_click_new ();
  GtkGesture *hold = gtk_gesture_long_press_new ();
  GtkEventController *keys = gtk_event_controller_key_new ();
  GtkWidget *widget = GTK_WIDGET (self);

  self->text_sp = 12;
  gtk_widget_set_focusable (widget, TRUE);
  g_signal_connect (click, "pressed", G_CALLBACK (on_click_pressed), self);
  g_signal_connect (click, "released", G_CALLBACK (on_click_released), self);
  gtk_widget_add_controller (widget, GTK_EVENT_CONTROLLER (click));
  /* Telegram's long press on the tabs: three quarters of the usual wait */
  gtk_gesture_long_press_set_delay_factor (GTK_GESTURE_LONG_PRESS (hold), 0.75);
  g_signal_connect (hold, "pressed", G_CALLBACK (on_long_pressed), self);
  gtk_widget_add_controller (widget, GTK_EVENT_CONTROLLER (hold));
  g_signal_connect (keys, "key-pressed", G_CALLBACK (on_key), self);
  gtk_widget_add_controller (widget, keys);
  self->select = vg_tg_anim_new (widget, on_select, self);
  self->counter = vg_tg_anim_new (widget, on_counter, self);
}

static gboolean
animations_on (GtkWidget *widget)
{
  gboolean on = TRUE;
  g_object_get (gtk_widget_get_settings (widget), "gtk-enable-animations", &on, NULL);
  return on && gtk_widget_get_mapped (widget);
}

static void
tab_set_selected (VgTgTab *self, gboolean selected, gboolean animate)
{
  GtkWidget *widget = GTK_WIDGET (self);
  self->selected = selected;
  tab_font (self);
  gtk_accessible_update_state (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_STATE_SELECTED, selected, -1);
  animate = animate && animations_on (widget);
  if (animate)
    vg_tg_anim_start (self->select, self->f, selected ? 1 : 0, SELECT_MS, 0, VG_TG_DECELERATE);
  else
    {
      vg_tg_anim_stop (self->select);
      self->f = selected ? 1 : 0;
    }
  if (self->icon != NULL)
    {
      /* the Lottie forward as the tab is chosen, back as it is left; at rest on its last frame when chosen */
      if (animate)
        vg_tg_lottie_play (self->icon, widget, selected ? 0 : -1, selected ? -1 : 0, FALSE);
      else
        {
          vg_tg_lottie_stop (self->icon);
          vg_tg_lottie_set_frame (self->icon, selected ? vg_tg_lottie_get_n_frames (self->icon) - 1 : 0);
        }
    }
  gtk_widget_queue_resize (gtk_widget_get_parent (widget));
  gtk_widget_queue_draw (widget);
}

static char *
grouped (guint n)
{
  g_autofree char *digits = g_strdup_printf ("%u", n);
  GString *out = g_string_new (NULL);
  int len = strlen (digits);
  for (int i = 0; i < len; i++)
    {
      if (i > 0 && (len - i) % 3 == 0)
        g_string_append_c (out, ',');
      g_string_append_c (out, digits[i]);
    }
  return g_string_free (out, FALSE);
}

static void
tab_set_count (VgTgTab *self, guint count)
{
  GtkWidget *widget = GTK_WIDGET (self);
  gboolean was = self->count > 0;
  self->count = count;
  if (count > 0)
    {
      g_autofree char *text = grouped (count);
      pango_layout_set_text (self->count_layout, text, -1);
    }
  if ((count > 0) != was)
    {
      if (animations_on (widget))
        vg_tg_anim_start (self->counter, self->c, count > 0 ? 1 : 0, COUNTER_MS, 0, VG_TG_EASE_OUT_QUINT);
      else
        {
          vg_tg_anim_stop (self->counter);
          self->c = count > 0 ? 1 : 0;
        }
    }
  gtk_widget_queue_draw (widget);
}

/* ---- the bar ---- */

struct _VgTgTabs {
  GtkWidget  parent;
  GtkWidget *bar;
  GPtrArray *tabs;
  int        selected;
  VgTgAnim  *reveal;
  double     shown;
  gboolean   revealed;
};

enum { SELECTED, RESELECTED, LONG_PRESSED, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE (VgTgTabs, vg_tg_tabs, GTK_TYPE_WIDGET)

static int
tab_index (VgTgTabs *self, VgTgTab *tab)
{
  for (guint i = 0; i < self->tabs->len; i++)
    if (g_ptr_array_index (self->tabs, i) == tab)
      return (int) i;
  return -1;
}

static void
tabs_activated (GtkWidget *widget, VgTgTab *tab)
{
  VgTgTabs *self = VG_TG_TABS (widget);
  int index = tab_index (self, tab);
  if (index < 0)
    return;
  if (index == self->selected)
    {
      g_signal_emit (self, signals[RESELECTED], 0, index);
      return;
    }
  vg_tg_tabs_set_selected (self, index, TRUE);
  g_signal_emit (self, signals[SELECTED], 0, index);
}

static void
tabs_long_pressed (GtkWidget *widget, VgTgTab *tab)
{
  VgTgTabs *self = VG_TG_TABS (widget);
  int index = tab_index (self, tab);
  if (index >= 0)
    g_signal_emit (self, signals[LONG_PRESSED], 0, index);
}

static double
px_round (double dp, int scale)
{
  return round (dp * scale) / scale;
}

/* MainTabsLayout.onMeasure: the widths of the tabs in dp for a bar at most `max_tabs` wide; their sum */
static double
lay_out (VgTgTabs *self, double max_tabs, int scale, double *widths)
{
  guint n = self->tabs->len;
  double min_tabs = MIN (TABS_MIN, max_tabs), padding, eq, total = 0, sum = 0;
  int pass, weight_total = 0;
  g_autofree double *text = g_new0 (double, n);
  g_autofree int *weight = g_new0 (int, n);

  for (pass = 0; pass < (int) G_N_ELEMENTS (pass_text); pass++)
    {
      double needed = 0;
      for (guint i = 0; i < n; i++)
        {
          VgTgTab *tab = g_ptr_array_index (self->tabs, i);
          if (tab->text_sp != pass_text[pass])
            {
              tab->text_sp = pass_text[pass];
              tab_font (tab);
            }
          text[i] = tab_text_width (tab);
          needed += text[i] + pass_padding[pass] * 2;
        }
      if (needed <= max_tabs || pass == (int) G_N_ELEMENTS (pass_text) - 1)
        break;
    }
  padding = pass_padding[pass];
  eq = max_tabs / MAX (1, n) - padding * 2;
  for (guint i = 0; i < n; i++)
    {
      widths[i] = text[i] + padding * 2;
      weight[i] = widths[i] > eq + padding * 2 ? 0 : 1;
      total += widths[i];
      weight_total += weight[i];
    }
  if (weight_total == 0)
    {
      for (guint i = 0; i < n; i++)
        weight[i] = 1;
      weight_total = n;
    }
  if (total > max_tabs)
    for (guint i = 0; i < n; i++)
      widths[i] *= max_tabs / total;
  else if (total < min_tabs)
    for (guint i = 0; i < n; i++)
      widths[i] += (min_tabs - total) / weight_total * weight[i];
  for (guint i = 0; i < n; i++)
    {
      widths[i] = px_round (widths[i], scale);
      sum += widths[i];
    }
  return sum;
}

static void
tabs_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
              int *minimum_baseline, int *natural_baseline)
{
  *minimum = *natural = orientation == GTK_ORIENTATION_VERTICAL ? (int) BOX_HEIGHT : 0;
}

static void
allocate_at (GtkWidget *child, double x, double y, double w, double h)
{
  int iw = MAX (1, (int) ceil (w - 0.001)), ih = MAX (1, (int) ceil (h - 0.001));
  GskTransform *t = gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (x, y));
  if (iw != w || ih != h)
    t = gsk_transform_scale (t, w / iw, h / ih);
  gtk_widget_allocate (child, iw, ih, -1, t);
}

static void
tabs_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  VgTgTabs *self = VG_TG_TABS (widget);
  int scale = gtk_widget_get_scale_factor (widget);
  guint n = self->tabs->len;
  g_autofree double *widths = g_new0 (double, MAX (1, n));
  double box_w = MIN (width, BOX_MAX_WIDTH), tabs_w, box_x, x;

  tabs_w = lay_out (self, box_w - 2 * BOX_PADDING, scale, widths);
  box_w = tabs_w + 2 * BOX_PADDING;
  box_x = px_round ((width - box_w) / 2, scale);
  allocate_at (self->bar, box_x + GLASS_PADDING, GLASS_PADDING, box_w - 2 * GLASS_PADDING,
               BOX_HEIGHT - 2 * GLASS_PADDING);
  vg_tg_dump_rect (widget, "tabs.glass", box_x + GLASS_PADDING, GLASS_PADDING, box_w - 2 * GLASS_PADDING,
                   BOX_HEIGHT - 2 * GLASS_PADDING);
  x = box_x + BOX_PADDING;
  for (guint i = 0; i < n; i++)
    {
      VgTgTab *tab = g_ptr_array_index (self->tabs, i);
      GskTransform *t = gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (x, BOX_PADDING));
      tab->width = widths[i];
      gtk_widget_allocate (GTK_WIDGET (tab), (int) ceil (widths[i] - 0.001), (int) TAB_HEIGHT, -1, t);
      x += widths[i];
    }
}

static void
tabs_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VgTgTabs *self = VG_TG_TABS (widget);
  double w = gtk_widget_get_width (widget), h = gtk_widget_get_height (widget);
  GdkRGBA bg = vg_tg_color (VG_TG_WINDOW_BACKGROUND_WHITE), clear = bg;
  GskColorStop stops[2];
  GtkWidget *child;

  if (self->shown <= 0)
    return;
  gtk_snapshot_save (snapshot);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (0, REVEAL_DROP * (1 - self->shown)));
  if (self->shown < 1)
    gtk_snapshot_push_opacity (snapshot, self->shown);
  /* the window's colour fading in under the bar, so what scrolls behind it fades out */
  clear.alpha = 0;
  stops[0] = (GskColorStop) { 0, clear };
  stops[1] = (GskColorStop) { 1, bg };
  gtk_snapshot_append_linear_gradient (snapshot, &GRAPHENE_RECT_INIT (0, 0, w, FADE), &GRAPHENE_POINT_INIT (0, 0),
                                       &GRAPHENE_POINT_INIT (0, FADE), stops, 2);
  if (h > FADE)
    gtk_snapshot_append_color (snapshot, &bg, &GRAPHENE_RECT_INIT (0, FADE, w, h - FADE));
  for (child = gtk_widget_get_first_child (widget); child != NULL; child = gtk_widget_get_next_sibling (child))
    gtk_widget_snapshot_child (widget, child, snapshot);
  if (self->shown < 1)
    gtk_snapshot_pop (snapshot);
  gtk_snapshot_restore (snapshot);
}

static void
on_reveal (VgTgAnim *anim, double value, gpointer data)
{
  VgTgTabs *self = data;
  self->shown = value;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
on_restyle (gpointer data)
{
  VgTgTabs *self = data;
  /* colours are read as the tabs draw: redraw them; text sizes: lay out again */
  for (guint i = 0; i < self->tabs->len; i++)
    {
      VgTgTab *tab = g_ptr_array_index (self->tabs, i);
      tab_font (tab);
      vg_draw_layout_font (tab->count_layout, 10, 500);
      gtk_widget_queue_draw (GTK_WIDGET (tab));
    }
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

static void
tabs_dispose (GObject *object)
{
  VgTgTabs *self = VG_TG_TABS (object);
  GtkWidget *child;
  g_clear_pointer (&self->reveal, vg_tg_anim_free);
  while ((child = gtk_widget_get_first_child (GTK_WIDGET (self))) != NULL)
    gtk_widget_unparent (child);
  self->bar = NULL;
  g_clear_pointer (&self->tabs, g_ptr_array_unref);
  G_OBJECT_CLASS (vg_tg_tabs_parent_class)->dispose (object);
}

static void
vg_tg_tabs_class_init (VgTgTabsClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);
  G_OBJECT_CLASS (klass)->dispose = tabs_dispose;
  widget_class->measure = tabs_measure;
  widget_class->size_allocate = tabs_size_allocate;
  widget_class->snapshot = tabs_snapshot;
  gtk_widget_class_set_css_name (widget_class, "tg-main-tabs");
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_TAB_LIST);
  signals[SELECTED] = g_signal_new ("selected", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                    G_TYPE_NONE, 1, G_TYPE_INT);
  signals[RESELECTED] = g_signal_new ("reselected", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                      NULL, G_TYPE_NONE, 1, G_TYPE_INT);
  signals[LONG_PRESSED] = g_signal_new ("long-pressed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                        NULL, G_TYPE_NONE, 1, G_TYPE_INT);
}

static void
vg_tg_tabs_init (VgTgTabs *self)
{
  self->tabs = g_ptr_array_new ();
  self->selected = -1;
  self->shown = 1;
  self->revealed = TRUE;
  self->bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_css_classes (self->bar, (const char *[]) { "tg-glass", "vibeos-card", "tg-main-tabs", NULL });
  gtk_widget_set_can_target (self->bar, FALSE);
  gtk_widget_set_parent (self->bar, GTK_WIDGET (self));
  gtk_widget_set_valign (GTK_WIDGET (self), GTK_ALIGN_END);
  gtk_widget_set_hexpand (GTK_WIDGET (self), TRUE);
  self->reveal = vg_tg_anim_new (GTK_WIDGET (self), on_reveal, self);
  g_signal_connect_object (vibeos_theme_get_default (), "changed", G_CALLBACK (on_restyle), self,
                           G_CONNECT_SWAPPED);
  g_signal_connect_object (vibeos_text_get_default (), "changed", G_CALLBACK (on_restyle), self, G_CONNECT_SWAPPED);
}

GtkWidget *
vg_tg_tabs_new (void)
{
  return g_object_new (VG_TYPE_TG_TABS, NULL);
}

int
vg_tg_tabs_append (VgTgTabs *self, const char *label, const char *lottie)
{
  VgTgTab *tab = g_object_new (VG_TYPE_TG_TAB, NULL);
  tab->label = g_strdup (label);
  tab->layout = vg_draw_layout (GTK_WIDGET (tab), 12, 500);
  pango_layout_set_text (tab->layout, label, -1);
  pango_layout_set_alignment (tab->layout, PANGO_ALIGN_CENTER);
  pango_layout_set_ellipsize (tab->layout, PANGO_ELLIPSIZE_END);
  pango_layout_set_single_paragraph_mode (tab->layout, TRUE);
  tab->count_layout = vg_draw_layout (GTK_WIDGET (tab), 10, 500);
  if (lottie != NULL)
    {
      tab->icon = vg_tg_lottie_new_from_resource (lottie, ICON);
      if (tab->icon != NULL)
        {
          vg_tg_lottie_set_symbolic (tab->icon, TRUE);
          g_signal_connect (tab->icon, "invalidate-contents", G_CALLBACK (on_icon_invalidated), tab);
        }
      else
        g_warning ("vg-tg-tabs: no Lottie at %s", lottie);
    }
  gtk_accessible_update_property (GTK_ACCESSIBLE (tab), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  gtk_accessible_update_state (GTK_ACCESSIBLE (tab), GTK_ACCESSIBLE_STATE_SELECTED, FALSE, -1);
  gtk_widget_set_parent (GTK_WIDGET (tab), GTK_WIDGET (self));
  g_ptr_array_add (self->tabs, tab);
  if (self->selected < 0)
    vg_tg_tabs_set_selected (self, 0, FALSE);
  gtk_widget_queue_resize (GTK_WIDGET (self));
  return (int) self->tabs->len - 1;
}

void
vg_tg_tabs_set_selected (VgTgTabs *self, int index, gboolean animate)
{
  g_return_if_fail (VG_IS_TG_TABS (self));
  g_return_if_fail (index >= 0 && index < (int) self->tabs->len);
  if (index == self->selected)
    return;
  if (self->selected >= 0)
    tab_set_selected (g_ptr_array_index (self->tabs, self->selected), FALSE, animate);
  self->selected = index;
  tab_set_selected (g_ptr_array_index (self->tabs, index), TRUE, animate);
}

int
vg_tg_tabs_get_selected (VgTgTabs *self)
{
  return self->selected;
}

void
vg_tg_tabs_set_count (VgTgTabs *self, int index, guint count)
{
  g_return_if_fail (index >= 0 && index < (int) self->tabs->len);
  tab_set_count (g_ptr_array_index (self->tabs, index), count);
}

void
vg_tg_tabs_set_picture (VgTgTabs *self, int index, GtkWidget *picture)
{
  VgTgTab *tab;
  g_return_if_fail (index >= 0 && index < (int) self->tabs->len);
  tab = g_ptr_array_index (self->tabs, index);
  g_clear_pointer (&tab->picture, gtk_widget_unparent);
  if (picture != NULL)
    {
      tab->picture = picture;
      gtk_widget_set_can_target (picture, FALSE);
      gtk_widget_set_parent (picture, GTK_WIDGET (tab));
    }
  gtk_widget_queue_allocate (GTK_WIDGET (tab));
}

guint
vg_tg_tabs_get_n_tabs (VgTgTabs *self)
{
  return self->tabs->len;
}

void
vg_tg_tabs_set_revealed (VgTgTabs *self, gboolean revealed, gboolean animate)
{
  revealed = !!revealed;
  if (revealed == self->revealed)
    return;
  self->revealed = revealed;
  gtk_widget_set_can_target (GTK_WIDGET (self), revealed);
  if (animate && animations_on (GTK_WIDGET (self)))
    vg_tg_anim_start (self->reveal, self->shown, revealed ? 1 : 0, REVEAL_MS, 0, VG_TG_EASE_OUT_QUINT);
  else
    {
      vg_tg_anim_stop (self->reveal);
      self->shown = revealed ? 1 : 0;
      gtk_widget_queue_draw (GTK_WIDGET (self));
    }
}
