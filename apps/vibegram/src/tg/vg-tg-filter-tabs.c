/* vg-tg-filter-tabs: Telegram's folder tabs (vg-tg-filter-tabs.h). Numbers from FilterTabsView.java (Tab.getWidth
 * 139-166, TabView.onDraw 390-545, the indicator 1588-1655, the spare width 1693-1712) and DialogsActivity.java
 * (the strip's padding and glass, 5080-5098), in dp. */
#include "vg-tg-filter-tabs.h"
#include "vg-tg-dump.h"
#include "vg-tg-motion.h"
#include "vg-tg-theme.h"
#include "vg-draw.h"

#include <math.h>
#include <vibeos.h>

#define PAD_Y          7.0      /* the strip's padding: 7 + 36 + 7 */
#define ROW_H          36.0     /* FILTER_TABS_HEIGHT */
#define ROW_X          11.5     /* the row's padding: 23.5 - 24 / 2 */
#define GLASS_INSET    6.666
#define TAB_PADDING    24.0     /* TAB_PADDING_WIDTH */
#define TAB_MIN        16.0
#define PILL_H         28.0
#define PILL_R         14.0
#define PILL_ALPHA     (31 / 255.0f)
#define INTERNAL       12.5     /* TAB_INTERNAL_PADDING: the pill's reach past the content */
#define COUNTER_H      17.333   /* TAB_COUNTER_HEIGHT */
#define COUNTER_GAP    5.0
#define SLIDE_MS       320
#define EDGE           21.0     /* a tab this near an edge scrolls in, 60 dp past it */
#define EDGE_EXTRA     60.0

typedef struct {
  char        *title, *short_title;
  PangoLayout *layout, *counter;
  guint        count;
  double       x, w;          /* in the row, before the scroll */
  double       content;       /* the title and the counter */
} Tab;

struct _VgTgFilterTabs {
  GtkWidget  parent;
  GtkWidget *glass;
  GPtrArray *tabs;            /* Tab */
  int        selected;
  double     position;        /* where the pill is: `selected` at rest */
  VgTgAnim  *slide;
  double     offset, max_offset;   /* the row scrolled sideways */
  VgTgAnim  *scroll;
  double     drag_from;
  gboolean   dragged, use_short;
  int        laid_width;
};

G_DEFINE_FINAL_TYPE (VgTgFilterTabs, vg_tg_filter_tabs, GTK_TYPE_WIDGET)

enum { SIG_SELECTED, SIG_RESELECTED, N_SIGNALS };
static guint signals[N_SIGNALS];

static void
tab_free (gpointer data)
{
  Tab *tab = data;

  g_free (tab->title);
  g_free (tab->short_title);
  g_clear_object (&tab->layout);
  g_clear_object (&tab->counter);
  g_free (tab);
}

static double
text_width (PangoLayout *layout)
{
  PangoRectangle logical;

  pango_layout_get_extents (layout, NULL, &logical);
  return ceil ((double) logical.width / PANGO_SCALE);
}

static double
counter_width (Tab *tab)
{
  /* max (TAB_COUNTER_HEIGHT - 10, the number) + 10 */
  return tab->count ? MAX (COUNTER_H - 10, text_width (tab->counter)) + 10 : 0;
}

/* the tabs' widths for `width`: the short titles when the full ones do not fit, the room left shared out when they do */
static void
layout_tabs (VgTgFilterTabs *self, int width)
{
  double avail = width - 2 * ROW_X, total = 0, extra = 0, x = 0;

  for (int pass = 0; pass < 2; pass++)
    {
      total = 0;
      self->use_short = pass == 1;
      for (guint i = 0; i < self->tabs->len; i++)
        {
          Tab *tab = self->tabs->pdata[i];
          const char *title = self->use_short && tab->short_title ? tab->short_title : tab->title;
          double c = counter_width (tab);

          pango_layout_set_text (tab->layout, title, -1);
          tab->content = text_width (tab->layout) + (c > 0 ? c - 2 : 0);
          tab->w = MAX (TAB_MIN, tab->content) + TAB_PADDING;
          total += tab->w;
        }
      if (total <= avail)
        break;
    }
  if (total < avail && self->tabs->len)
    extra = (avail - total) / self->tabs->len;
  for (guint i = 0; i < self->tabs->len; i++)
    {
      Tab *tab = self->tabs->pdata[i];

      tab->w += extra;
      tab->x = x;
      x += tab->w;
    }
  self->max_offset = MAX (0, x - avail);
  self->offset = CLAMP (self->offset, 0, self->max_offset);
  self->laid_width = width;
}

/* the pill's place in the widget at `position`: from one tab to the next as it goes between them */
static void
pill_span (VgTgFilterTabs *self, double *x, double *w)
{
  int n = self->tabs->len, i;
  double f;
  Tab *a, *b;

  *x = *w = 0;
  if (!n)
    return;
  i = CLAMP ((int) floor (self->position), 0, n - 1);
  f = CLAMP (self->position - i, 0, 1);
  a = self->tabs->pdata[i];
  b = i + 1 < n ? self->tabs->pdata[i + 1] : a;
  /* the content, TAB_INTERNAL_PADDING past it each side, and half the tab's share of the spare room: about the
   * tab's own box, 0.5 dp wider each side */
  *x = ROW_X - self->offset + (a->x + (b->x - a->x) * f) - 0.5;
  *w = a->w + (b->w - a->w) * f + 1;
}

static void
vg_tg_filter_tabs_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                           int *minimum_baseline, int *natural_baseline)
{
  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    *minimum = *natural = (int) (2 * ROW_X + TAB_MIN + TAB_PADDING);
  else
    *minimum = *natural = VG_TG_FILTER_TABS_HEIGHT;
}

static void
vg_tg_filter_tabs_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  VgTgFilterTabs *self = VG_TG_FILTER_TABS (widget);
  double gw = MAX (0, width - 2 * GLASS_INSET), gh = MAX (0, height - 2 * GLASS_INSET);

  layout_tabs (self, width);
  /* the glass at its fractional place: allocated whole and scaled to it */
  gtk_widget_allocate (self->glass, (int) ceil (gw), (int) ceil (gh), -1,
                       gsk_transform_scale (gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (GLASS_INSET,
                                                                                                 GLASS_INSET)),
                                            gw / ceil (MAX (gw, 1)), gh / ceil (MAX (gh, 1))));
  if (vg_tg_dump_enabled ())
    {
      double px, pw;

      pill_span (self, &px, &pw);
      vg_tg_dump_rect (widget, "filter-tabs.glass", GLASS_INSET, GLASS_INSET, gw, gh);
      vg_tg_dump_rect (widget, "filter-tabs.pill", px, PAD_Y + ROW_H / 2 - PILL_H / 2, pw, PILL_H);
    }
}

static void
vg_tg_filter_tabs_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VgTgFilterTabs *self = VG_TG_FILTER_TABS (widget);
  int width = gtk_widget_get_width (widget);
  GdkRGBA active = vg_tg_color (VG_TG_ACTION_BAR_TAB_ACTIVE_TEXT);
  GdkRGBA inactive = vg_tg_color (VG_TG_ACTION_BAR_TAB_UNACTIVE_TEXT);
  GdkRGBA pill = vg_tg_color_alpha (VG_TG_ACTION_BAR_TAB_LINE, PILL_ALPHA);
  GdkRGBA on_counter = vg_tg_color (VG_TG_WINDOW_BACKGROUND_WHITE);
  GskRoundedRect clip;
  double px, pw;

  if (self->laid_width != width)
    layout_tabs (self, width);
  gtk_widget_snapshot_child (widget, self->glass, snapshot);
  /* the row clipped to the glass less 9 dp, radius 16 */
  gsk_rounded_rect_init_from_rect (&clip, &GRAPHENE_RECT_INIT (9, 9, MAX (0, width - 18), VG_TG_FILTER_TABS_HEIGHT - 18),
                                   16);
  gtk_snapshot_push_rounded_clip (snapshot, &clip);
  pill_span (self, &px, &pw);
  if (pw > 0)
    vg_draw_rect (snapshot, px, PAD_Y + ROW_H / 2 - PILL_H / 2, pw, PILL_H, PILL_R, &pill);
  for (guint i = 0; i < self->tabs->len; i++)
    {
      Tab *tab = self->tabs->pdata[i];
      double x = ROW_X - self->offset + tab->x, nearness = CLAMP (1 - fabs (self->position - i), 0, 1);
      double tx = x + (tab->w - tab->content) / 2, title_w = text_width (tab->layout);
      PangoRectangle logical;
      GdkRGBA color;

      if (x + tab->w < 0 || x > width)
        continue;
      color.red = inactive.red + (active.red - inactive.red) * nearness;
      color.green = inactive.green + (active.green - inactive.green) * nearness;
      color.blue = inactive.blue + (active.blue - inactive.blue) * nearness;
      color.alpha = inactive.alpha + (active.alpha - inactive.alpha) * nearness;
      pango_layout_get_extents (tab->layout, NULL, &logical);
      /* centred, a pixel down (+1 px: a third of a dp on a phone) */
      vg_draw_text (snapshot, tab->layout, tx, PAD_Y + (ROW_H - (double) logical.height / PANGO_SCALE) / 2 + 1.0 / 3,
                    &color);
      if (tab->count)
        {
          double cw = counter_width (tab), cx = tx + title_w + COUNTER_GAP, cy = PAD_Y + (ROW_H - COUNTER_H) / 2;
          PangoRectangle cl;

          /* Blue and Dark Blue have no chats_tabUnread* keys: the pill takes the tab's text colour */
          vg_draw_rect (snapshot, cx, cy, cw, COUNTER_H, COUNTER_H / 2, &color);
          pango_layout_get_extents (tab->counter, NULL, &cl);
          vg_draw_text (snapshot, tab->counter, cx + (cw - (double) cl.width / PANGO_SCALE) / 2,
                        cy + (COUNTER_H - (double) cl.height / PANGO_SCALE) / 2, &on_counter);
        }
    }
  gtk_snapshot_pop (snapshot);
}

/* ---- scrolling the row ---- */

static void
on_scroll (VgTgAnim *anim, double value, gpointer data)
{
  VgTgFilterTabs *self = data;

  self->offset = CLAMP (value, 0, self->max_offset);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

/* the tab at `position` brought into view when it is near an edge (LinearSmoothScroller, 60 dp past it) */
static void
scroll_to_position (VgTgFilterTabs *self, gboolean animate)
{
  double px, pw, to = self->offset, view = gtk_widget_get_width (GTK_WIDGET (self)) - 2 * ROW_X;

  if (self->max_offset <= 0 || view <= 0)
    return;
  pill_span (self, &px, &pw);
  px -= ROW_X;
  if (px < EDGE)
    to = self->offset + px - EDGE_EXTRA;
  else if (px + pw > view - EDGE)
    to = self->offset + px + pw - view + EDGE_EXTRA;
  to = CLAMP (to, 0, self->max_offset);
  if (to == self->offset)
    return;
  if (animate)
    vg_tg_anim_start (self->scroll, self->offset, to, 180, 0, VG_TG_DECELERATE);
  else
    {
      vg_tg_anim_stop (self->scroll);
      on_scroll (self->scroll, to, self);
    }
}

/* ---- the pill ---- */

static void
on_slide (VgTgAnim *anim, double value, gpointer data)
{
  VgTgFilterTabs *self = data;

  self->position = value;
  gtk_widget_queue_allocate (GTK_WIDGET (self));
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
vg_tg_filter_tabs_set_selected (VgTgFilterTabs *self, int index, gboolean animate)
{
  g_return_if_fail (VG_IS_TG_FILTER_TABS (self));
  if (!self->tabs->len)
    return;
  index = CLAMP (index, 0, (int) self->tabs->len - 1);
  self->selected = index;
  if (animate && gtk_widget_get_mapped (GTK_WIDGET (self)))
    vg_tg_anim_start (self->slide, self->position, index, SLIDE_MS, 0, VG_TG_EASE_OUT_QUINT);
  else
    {
      vg_tg_anim_stop (self->slide);
      on_slide (self->slide, index, self);
    }
  {
    double keep = self->position;

    /* scrolled for where the pill ends up */
    self->position = index;
    scroll_to_position (self, animate);
    self->position = keep;
  }
}

int
vg_tg_filter_tabs_get_selected (VgTgFilterTabs *self)
{
  g_return_val_if_fail (VG_IS_TG_FILTER_TABS (self), 0);
  return self->selected;
}

void
vg_tg_filter_tabs_set_position (VgTgFilterTabs *self, double position)
{
  g_return_if_fail (VG_IS_TG_FILTER_TABS (self));
  if (!self->tabs->len)
    return;
  vg_tg_anim_stop (self->slide);
  on_slide (self->slide, CLAMP (position, 0, self->tabs->len - 1), self);
  scroll_to_position (self, FALSE);
}

double
vg_tg_filter_tabs_get_pill (VgTgFilterTabs *self, double *width)
{
  double x, w;

  g_return_val_if_fail (VG_IS_TG_FILTER_TABS (self), 0);
  if (self->laid_width != gtk_widget_get_width (GTK_WIDGET (self)))
    layout_tabs (self, gtk_widget_get_width (GTK_WIDGET (self)));
  pill_span (self, &x, &w);
  if (width)
    *width = w;
  return x;
}

/* ---- the tabs ---- */

static void
refont (VgTgFilterTabs *self)
{
  for (guint i = 0; i < self->tabs->len; i++)
    {
      Tab *tab = self->tabs->pdata[i];

      vg_draw_layout_font (tab->layout, 14, 500);
      vg_draw_layout_font (tab->counter, 11, 500);
    }
  self->laid_width = -1;
  gtk_widget_queue_allocate (GTK_WIDGET (self));
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

int
vg_tg_filter_tabs_append (VgTgFilterTabs *self, const char *title, const char *short_title)
{
  Tab *tab = g_new0 (Tab, 1);

  g_return_val_if_fail (VG_IS_TG_FILTER_TABS (self), -1);
  tab->title = g_strdup (title);
  tab->short_title = g_strdup (short_title);
  tab->layout = vg_draw_layout (GTK_WIDGET (self), 14, 500);
  pango_layout_set_single_paragraph_mode (tab->layout, TRUE);
  tab->counter = vg_draw_layout (GTK_WIDGET (self), 11, 500);
  g_ptr_array_add (self->tabs, tab);
  self->laid_width = -1;
  gtk_widget_queue_allocate (GTK_WIDGET (self));
  gtk_widget_queue_draw (GTK_WIDGET (self));
  return self->tabs->len - 1;
}

void
vg_tg_filter_tabs_clear (VgTgFilterTabs *self)
{
  g_return_if_fail (VG_IS_TG_FILTER_TABS (self));
  g_ptr_array_set_size (self->tabs, 0);
  self->selected = 0;
  self->position = 0;
  self->offset = 0;
  self->laid_width = -1;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

guint
vg_tg_filter_tabs_get_count (VgTgFilterTabs *self)
{
  g_return_val_if_fail (VG_IS_TG_FILTER_TABS (self), 0);
  return self->tabs->len;
}

void
vg_tg_filter_tabs_set_counter (VgTgFilterTabs *self, int index, guint count)
{
  Tab *tab;
  g_autofree char *text = NULL;

  g_return_if_fail (VG_IS_TG_FILTER_TABS (self));
  if (index < 0 || index >= (int) self->tabs->len)
    return;
  tab = self->tabs->pdata[index];
  if (tab->count == count)
    return;
  tab->count = count;
  text = g_strdup_printf ("%u", count);
  pango_layout_set_text (tab->counter, text, -1);
  self->laid_width = -1;
  gtk_widget_queue_allocate (GTK_WIDGET (self));
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

/* ---- touch ---- */

static int
tab_at (VgTgFilterTabs *self, double x)
{
  double rx = x - ROW_X + self->offset;

  for (guint i = 0; i < self->tabs->len; i++)
    {
      Tab *tab = self->tabs->pdata[i];

      if (rx >= tab->x && rx < tab->x + tab->w)
        return i;
    }
  return -1;
}

static void
on_released (GtkGestureClick *gesture, int n, double x, double y, VgTgFilterTabs *self)
{
  int index;

  if (self->dragged)
    return;
  index = tab_at (self, x);
  if (index < 0)
    return;
  if (index == self->selected)
    g_signal_emit (self, signals[SIG_RESELECTED], 0, index);
  else
    {
      vg_tg_filter_tabs_set_selected (self, index, TRUE);
      g_signal_emit (self, signals[SIG_SELECTED], 0, index);
    }
}

static void
on_drag_begin (GtkGestureDrag *gesture, double x, double y, VgTgFilterTabs *self)
{
  self->drag_from = self->offset;
  self->dragged = FALSE;
}

static void
on_drag_update (GtkGestureDrag *gesture, double dx, double dy, VgTgFilterTabs *self)
{
  if (!self->dragged && fabs (dx) < 8)
    return;
  if (!self->dragged)
    gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
  self->dragged = TRUE;
  vg_tg_anim_stop (self->scroll);
  on_scroll (self->scroll, self->drag_from - dx, self);
}

static void
on_pressed (GtkGestureClick *gesture, int n, double x, double y, VgTgFilterTabs *self)
{
  self->dragged = FALSE;
}

static void
vg_tg_filter_tabs_dispose (GObject *object)
{
  VgTgFilterTabs *self = VG_TG_FILTER_TABS (object);

  g_signal_handlers_disconnect_by_data (vibeos_text_get_default (), self);
  g_clear_pointer (&self->slide, vg_tg_anim_free);
  g_clear_pointer (&self->scroll, vg_tg_anim_free);
  g_clear_pointer (&self->glass, gtk_widget_unparent);
  g_clear_pointer (&self->tabs, g_ptr_array_unref);
  G_OBJECT_CLASS (vg_tg_filter_tabs_parent_class)->dispose (object);
}

static void
vg_tg_filter_tabs_class_init (VgTgFilterTabsClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = vg_tg_filter_tabs_dispose;
  widget_class->measure = vg_tg_filter_tabs_measure;
  widget_class->size_allocate = vg_tg_filter_tabs_size_allocate;
  widget_class->snapshot = vg_tg_filter_tabs_snapshot;
  signals[SIG_SELECTED] = g_signal_new ("selected", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                        NULL, G_TYPE_NONE, 1, G_TYPE_INT);
  signals[SIG_RESELECTED] = g_signal_new ("reselected", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                          NULL, G_TYPE_NONE, 1, G_TYPE_INT);
  gtk_widget_class_set_css_name (widget_class, "vg-tg-filter-tabs");
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_TAB_LIST);
}

static void
vg_tg_filter_tabs_init (VgTgFilterTabs *self)
{
  GtkGesture *click = gtk_gesture_click_new ();
  GtkGesture *drag = gtk_gesture_drag_new ();

  self->tabs = g_ptr_array_new_with_free_func (tab_free);
  self->laid_width = -1;
  self->glass = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_add_css_class (self->glass, "tg-glass");
  gtk_widget_add_css_class (self->glass, "vibeos-card");
  gtk_widget_add_css_class (self->glass, "tg-filter-tabs");
  gtk_widget_set_can_target (self->glass, FALSE);
  gtk_widget_set_parent (self->glass, GTK_WIDGET (self));
  self->slide = vg_tg_anim_new (GTK_WIDGET (self), on_slide, self);
  self->scroll = vg_tg_anim_new (GTK_WIDGET (self), on_scroll, self);
  g_signal_connect (click, "pressed", G_CALLBACK (on_pressed), self);
  g_signal_connect (click, "released", G_CALLBACK (on_released), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (click));
  g_signal_connect (drag, "drag-begin", G_CALLBACK (on_drag_begin), self);
  g_signal_connect (drag, "drag-update", G_CALLBACK (on_drag_update), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (drag));
  g_signal_connect_swapped (vibeos_text_get_default (), "changed", G_CALLBACK (refont), self);
  g_signal_connect_object (vibeos_theme_get_default (), "changed", G_CALLBACK (gtk_widget_queue_draw), self,
                           G_CONNECT_SWAPPED);
}

GtkWidget *
vg_tg_filter_tabs_new (void)
{
  return g_object_new (VG_TYPE_TG_FILTER_TABS, NULL);
}
