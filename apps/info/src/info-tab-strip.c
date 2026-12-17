/* InfoTabStrip (info-tab-strip.h) */
#include "info-tab-strip.h"

#include <math.h>
#include <spongy-gtk.h>
#include <vibeos.h>

#define INDICATOR_H   3.0    /* dp: Material's primary tab indicator */
#define INDICATOR_PAD 2.0    /* past the label's ends */
#define SCROLL_MS     250

struct _InfoTabStrip {
  GtkWidget   parent_instance;
  GtkWidget  *scroll, *box;
  GPtrArray  *tabs;          /* VibeosPressable, each a box of an icon and a label */
  double      position;
  int         selected;
  VibeosAnim *scroll_anim;
};

G_DEFINE_FINAL_TYPE (InfoTabStrip, info_tab_strip, GTK_TYPE_WIDGET)

static guint signal_selected;

static GtkWidget *
tab_label (GtkWidget *tab)
{
  GtkWidget *box = vibeos_pressable_get_child (VIBEOS_PRESSABLE (tab));

  return gtk_widget_get_last_child (box);
}

/* the indicator's span under tab `index`, in the strip's coordinates */
static gboolean
span (InfoTabStrip *self, int index, double *x, double *w)
{
  graphene_rect_t b;

  if (index < 0 || index >= (int) self->tabs->len
      || !gtk_widget_compute_bounds (tab_label (self->tabs->pdata[index]), GTK_WIDGET (self), &b))
    return FALSE;
  *x = b.origin.x - INDICATOR_PAD;
  *w = b.size.width + 2 * INDICATOR_PAD;
  return TRUE;
}

static void
info_tab_strip_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  InfoTabStrip *self = INFO_TAB_STRIP (widget);
  int w = gtk_widget_get_width (widget), h = gtk_widget_get_height (widget);
  int lo = (int) floor (self->position), hi = lo + 1;
  double t = self->position - lo, x0, w0, x1, w1, x, iw;
  GdkRGBA line = vibeos_color (VIBEOS_SURFACE_CONTAINER_HIGHEST), primary = vibeos_color (VIBEOS_PRIMARY);
  GskRoundedRect r;

  gtk_widget_snapshot_child (widget, self->scroll, snapshot);
  gtk_snapshot_append_color (snapshot, &line, &GRAPHENE_RECT_INIT (0, h - 1, w, 1));
  if (!span (self, lo, &x0, &w0))
    return;
  if (t > 0 && span (self, hi, &x1, &w1))
    {
      x = x0 + (x1 - x0) * t;
      iw = w0 + (w1 - w0) * t;
    }
  else
    {
      x = x0;
      iw = w0;
    }
  gsk_rounded_rect_init (&r, &GRAPHENE_RECT_INIT (x, h - INDICATOR_H, iw, INDICATOR_H),
                         &GRAPHENE_SIZE_INIT (INDICATOR_H, INDICATOR_H), &GRAPHENE_SIZE_INIT (INDICATOR_H, INDICATOR_H),
                         &GRAPHENE_SIZE_INIT (0, 0), &GRAPHENE_SIZE_INIT (0, 0));
  gtk_snapshot_push_rounded_clip (snapshot, &r);
  gtk_snapshot_append_color (snapshot, &primary, &r.bounds);
  gtk_snapshot_pop (snapshot);
}

static void
on_scroll_anim (VibeosAnim *anim, double value, gpointer data)
{
  InfoTabStrip *self = data;

  spongy_scroll_view_scroll_to (SPONGY_SCROLL_VIEW (self->scroll), value);
}

/* the selected tab into view, with the next one's start showing where there is one: a hint that the strip goes on */
static void
reveal (InfoTabStrip *self, gboolean animate)
{
  GtkWidget *tab = self->selected >= 0 && self->selected < (int) self->tabs->len ? self->tabs->pdata[self->selected]
                                                                                  : NULL;
  double view = gtk_widget_get_width (self->scroll), offset = spongy_scroll_view_get_offset (SPONGY_SCROLL_VIEW (self->scroll));
  double content = gtk_widget_get_width (self->box), target = offset, peek = 48;
  graphene_rect_t b;

  if (!tab || view <= 0 || content <= view || !gtk_widget_compute_bounds (tab, self->box, &b))
    return;
  if (b.origin.x - peek < offset)
    target = b.origin.x - peek;
  else if (b.origin.x + b.size.width + peek > offset + view)
    target = b.origin.x + b.size.width + peek - view;
  target = CLAMP (target, 0, content - view);
  if (fabs (target - offset) < 0.5)
    return;
  if (animate && gtk_widget_get_mapped (GTK_WIDGET (self)))
    vibeos_anim_start (self->scroll_anim, offset, target, SCROLL_MS, 0, SPONGY_FAST_OUT_SLOW_IN);
  else
    spongy_scroll_view_scroll_to (SPONGY_SCROLL_VIEW (self->scroll), target);
}

static void
select_tab (InfoTabStrip *self, int index)
{
  for (guint i = 0; i < self->tabs->len; i++)
    {
      GtkWidget *tab = self->tabs->pdata[i];

      if ((int) i == index)
        gtk_widget_add_css_class (tab, "selected");
      else
        gtk_widget_remove_css_class (tab, "selected");
      gtk_accessible_update_state (GTK_ACCESSIBLE (tab), GTK_ACCESSIBLE_STATE_SELECTED, (int) i == index, -1);
    }
  self->selected = index;
}

static void
info_tab_strip_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  InfoTabStrip *self = INFO_TAB_STRIP (widget);

  gtk_widget_allocate (self->scroll, width, height, baseline, NULL);
}

static void
info_tab_strip_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *min, int *nat,
                        int *min_baseline, int *nat_baseline)
{
  InfoTabStrip *self = INFO_TAB_STRIP (widget);

  gtk_widget_measure (self->scroll, orientation, for_size, min, nat, NULL, NULL);
  /* it scrolls: as narrow as the window wants */
  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    *min = 0;
}

static void
on_offset (GObject *scroll, GParamSpec *pspec, InfoTabStrip *self)
{
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
info_tab_strip_dispose (GObject *object)
{
  InfoTabStrip *self = INFO_TAB_STRIP (object);

  g_clear_pointer (&self->scroll_anim, vibeos_anim_free);
  g_clear_pointer (&self->scroll, gtk_widget_unparent);
  g_clear_pointer (&self->tabs, g_ptr_array_unref);
  G_OBJECT_CLASS (info_tab_strip_parent_class)->dispose (object);
}

static void
info_tab_strip_class_init (InfoTabStripClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = info_tab_strip_dispose;
  widget_class->snapshot = info_tab_strip_snapshot;
  widget_class->measure = info_tab_strip_measure;
  widget_class->size_allocate = info_tab_strip_size_allocate;
  gtk_widget_class_set_css_name (widget_class, "info-tab-strip");
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_TAB_LIST);
  signal_selected = g_signal_new ("selected", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                  G_TYPE_NONE, 1, G_TYPE_INT);
}

static void
info_tab_strip_init (InfoTabStrip *self)
{
  self->tabs = g_ptr_array_new ();
  self->scroll = g_object_new (SPONGY_TYPE_SCROLL_VIEW, "orientation", GTK_ORIENTATION_HORIZONTAL, NULL);
  gtk_widget_set_parent (self->scroll, GTK_WIDGET (self));
  self->box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_add_css_class (self->box, "info-tabs");
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (self->scroll), self->box);
  g_signal_connect (self->scroll, "notify::offset", G_CALLBACK (on_offset), self);
  self->scroll_anim = vibeos_anim_new (GTK_WIDGET (self), on_scroll_anim, self);
  self->selected = -1;
}

GtkWidget *
info_tab_strip_new (void)
{
  return g_object_new (INFO_TYPE_TAB_STRIP, NULL);
}

static void
on_tab_clicked (GtkWidget *tab, InfoTabStrip *self)
{
  guint index;

  if (g_ptr_array_find (self->tabs, tab, &index))
    g_signal_emit (self, signal_selected, 0, (int) index);
}

int
info_tab_strip_append (InfoTabStrip *self, const char *icon_name, const char *label)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8), *image = gtk_image_new_from_icon_name (icon_name);
  GtkWidget *text = gtk_label_new (label), *tab;

  gtk_widget_add_css_class (box, "info-tab-content");
  gtk_widget_set_halign (box, GTK_ALIGN_CENTER);
  gtk_image_set_pixel_size (GTK_IMAGE (image), 18);
  gtk_widget_add_css_class (image, "info-tab-icon");
  gtk_widget_add_css_class (text, "info-tab-label");
  gtk_box_append (GTK_BOX (box), image);
  gtk_box_append (GTK_BOX (box), text);
  tab = vibeos_pressable_new (box);
  gtk_widget_add_css_class (tab, "info-tab");
  gtk_widget_set_hexpand (tab, TRUE);
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (tab), VIBEOS_RIPPLE_BOUNDED, 0);
  gtk_accessible_update_property (GTK_ACCESSIBLE (tab), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  g_signal_connect (tab, "clicked", G_CALLBACK (on_tab_clicked), self);
  g_ptr_array_add (self->tabs, tab);
  gtk_box_append (GTK_BOX (self->box), tab);
  if (self->selected < 0)
    select_tab (self, 0);
  return self->tabs->len - 1;
}

void
info_tab_strip_set_position (InfoTabStrip *self, double position)
{
  int nearest = (int) lround (position);

  g_return_if_fail (INFO_IS_TAB_STRIP (self));

  self->position = CLAMP (position, 0, MAX ((int) self->tabs->len - 1, 0));
  if (nearest != self->selected)
    {
      select_tab (self, nearest);
      reveal (self, TRUE);
    }
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

int
info_tab_strip_get_selected (InfoTabStrip *self)
{
  return self->selected;
}
