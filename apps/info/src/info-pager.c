/* InfoPager (info-pager.h) */
#include "info-pager.h"

#include <math.h>
#include <spongy-gtk.h>
#include <vibeos.h>

#define SLIDE_MS 300

/* ---- the row of pages, each as wide as the pager ------------------------------------------------------------- */

#define INFO_TYPE_PAGER_ROW (info_pager_row_get_type ())
G_DECLARE_FINAL_TYPE (InfoPagerRow, info_pager_row, INFO, PAGER_ROW, GtkWidget)

struct _InfoPagerRow {
  GtkWidget parent_instance;
  int       page_width;
};

G_DEFINE_FINAL_TYPE (InfoPagerRow, info_pager_row, GTK_TYPE_WIDGET)

static int
row_n_pages (GtkWidget *row)
{
  int n = 0;

  for (GtkWidget *c = gtk_widget_get_first_child (row); c; c = gtk_widget_get_next_sibling (c))
    n++;
  return n;
}

static void
info_pager_row_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *min, int *nat,
                        int *min_baseline, int *nat_baseline)
{
  InfoPagerRow *self = INFO_PAGER_ROW (widget);

  *min = *nat = 0;
  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    {
      *min = *nat = self->page_width * row_n_pages (widget);
      return;
    }
  /* the pages scroll themselves: any height will do */
  for (GtkWidget *c = gtk_widget_get_first_child (widget); c; c = gtk_widget_get_next_sibling (c))
    {
      int cmin, cnat;

      gtk_widget_measure (c, orientation, self->page_width > 0 ? self->page_width : -1, &cmin, &cnat, NULL, NULL);
      *min = MAX (*min, cmin);
      *nat = MAX (*nat, cnat);
    }
}

static void
info_pager_row_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  InfoPagerRow *self = INFO_PAGER_ROW (widget);
  gboolean rtl = gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL;
  int n = row_n_pages (widget), i = 0;

  /* the first page at the start: on the right in a right-to-left language, as the tabs are */
  for (GtkWidget *c = gtk_widget_get_first_child (widget); c; c = gtk_widget_get_next_sibling (c), i++)
    {
      int x = (rtl ? n - 1 - i : i) * self->page_width;

      gtk_widget_allocate (c, self->page_width, height, -1, gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (x, 0)));
    }
}

static void
info_pager_row_dispose (GObject *object)
{
  GtkWidget *child;

  while ((child = gtk_widget_get_first_child (GTK_WIDGET (object))))
    gtk_widget_unparent (child);
  G_OBJECT_CLASS (info_pager_row_parent_class)->dispose (object);
}

static void
info_pager_row_class_init (InfoPagerRowClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = info_pager_row_dispose;
  GTK_WIDGET_CLASS (klass)->measure = info_pager_row_measure;
  GTK_WIDGET_CLASS (klass)->size_allocate = info_pager_row_size_allocate;
}

static void
info_pager_row_init (InfoPagerRow *self)
{
}

/* ---- the pager ------------------------------------------------------------------------------------------------ */

struct _InfoPager {
  GtkWidget     parent_instance;
  GtkWidget    *scroll;
  InfoPagerRow *row;
  int           width;
  int           pending;      /* the page asked for before the pager had a width, or -1 */
  int           target;       /* a page jumped to and not reached yet, or -1 */
  int           tries;        /* the allocations it has been tried in */
  double        position;
  VibeosAnim   *slide;
};

enum { PROP_0, PROP_POSITION, N_PROPS };
static GParamSpec *props[N_PROPS];

G_DEFINE_FINAL_TYPE (InfoPager, info_pager, GTK_TYPE_WIDGET)

static gboolean
rtl (InfoPager *self)
{
  return gtk_widget_get_direction (GTK_WIDGET (self)) == GTK_TEXT_DIR_RTL;
}

/* a page's offset in the scroller, and back: the pages run the other way in a right-to-left language */
static double
page_offset (InfoPager *self, double page)
{
  int last = MAX (row_n_pages (GTK_WIDGET (self->row)) - 1, 0);

  return (rtl (self) ? last - page : page) * self->width;
}

static double
offset_page (InfoPager *self, double offset)
{
  int last = MAX (row_n_pages (GTK_WIDGET (self->row)) - 1, 0);
  double page = self->width > 0 ? offset / self->width : 0;

  return rtl (self) ? last - page : page;
}

static void
update_position (InfoPager *self)
{
  double offset = spongy_scroll_view_get_offset (SPONGY_SCROLL_VIEW (self->scroll));
  double position = self->width > 0 ? offset_page (self, offset) : 0;

  if (fabs (position - self->position) < 1e-6)
    return;
  self->position = position;
  g_object_notify_by_pspec (G_OBJECT (self), props[PROP_POSITION]);
}

static void
on_offset (GObject *scroll, GParamSpec *pspec, InfoPager *self)
{
  update_position (self);
}

static void
info_pager_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *min, int *nat,
                    int *min_baseline, int *nat_baseline)
{
  /* as small as the window wants: its pages scroll */
  *min = *nat = 0;
}

static void
info_pager_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  InfoPager *self = INFO_PAGER (widget);

  if (width != self->width)
    {
      /* the pages the new width, laid out in this same pass, and the pager kept on its page */
      double page = self->pending >= 0 ? self->pending : self->width > 0 ? round (self->position) : 0;

      if (vibeos_anim_is_running (self->slide))
        {
          page = round (offset_page (self, vibeos_anim_get_to (self->slide)));
          vibeos_anim_stop (self->slide);
        }
      self->pending = -1;
      self->width = width;
      self->row->page_width = width;
      gtk_widget_queue_resize (GTK_WIDGET (self->row));
      gtk_widget_allocate (self->scroll, width, height, baseline, NULL);
      self->target = page;
      self->tries = 0;
    }
  else
    gtk_widget_allocate (self->scroll, width, height, baseline, NULL);
  /* a page jumped to, until the scroller has the room to get there (its first allocations may not have it yet) */
  if (self->target >= 0)
    {
      double to = page_offset (self, self->target);

      spongy_scroll_view_scroll_to (SPONGY_SCROLL_VIEW (self->scroll), to);
      if (fabs (spongy_scroll_view_get_offset (SPONGY_SCROLL_VIEW (self->scroll)) - to) < 1 || ++self->tries > 8)
        self->target = -1;
      else
        gtk_widget_queue_allocate (widget);
    }
  update_position (self);
}

static void
on_slide (VibeosAnim *anim, double value, gpointer data)
{
  InfoPager *self = data;

  spongy_scroll_view_scroll_to (SPONGY_SCROLL_VIEW (self->scroll), value);
}

static void
info_pager_get_property (GObject *object, guint id, GValue *value, GParamSpec *pspec)
{
  InfoPager *self = INFO_PAGER (object);

  if (id == PROP_POSITION)
    g_value_set_double (value, self->position);
  else
    G_OBJECT_WARN_INVALID_PROPERTY_ID (object, id, pspec);
}

static void
info_pager_dispose (GObject *object)
{
  InfoPager *self = INFO_PAGER (object);

  g_clear_pointer (&self->slide, vibeos_anim_free);
  g_clear_pointer (&self->scroll, gtk_widget_unparent);
  G_OBJECT_CLASS (info_pager_parent_class)->dispose (object);
}

static void
info_pager_class_init (InfoPagerClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  object_class->dispose = info_pager_dispose;
  object_class->get_property = info_pager_get_property;
  widget_class->measure = info_pager_measure;
  widget_class->size_allocate = info_pager_size_allocate;
  gtk_widget_class_set_css_name (widget_class, "info-pager");
  props[PROP_POSITION] = g_param_spec_double ("position", NULL, NULL, 0, G_MAXDOUBLE, 0,
                                              G_PARAM_READABLE | G_PARAM_STATIC_STRINGS | G_PARAM_EXPLICIT_NOTIFY);
  g_object_class_install_properties (object_class, N_PROPS, props);
}

static void
info_pager_init (InfoPager *self)
{
  self->scroll = g_object_new (SPONGY_TYPE_SCROLL_VIEW, "orientation", GTK_ORIENTATION_HORIZONTAL, NULL);
  spongy_scroll_view_set_snap (SPONGY_SCROLL_VIEW (self->scroll), 0, TRUE);
  gtk_widget_set_parent (self->scroll, GTK_WIDGET (self));
  self->row = g_object_new (INFO_TYPE_PAGER_ROW, NULL);
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (self->scroll), GTK_WIDGET (self->row));
  g_signal_connect (self->scroll, "notify::offset", G_CALLBACK (on_offset), self);
  self->slide = vibeos_anim_new (GTK_WIDGET (self), on_slide, self);
  self->pending = -1;
  self->target = -1;
  gtk_widget_set_overflow (GTK_WIDGET (self), GTK_OVERFLOW_HIDDEN);
}

GtkWidget *
info_pager_new (void)
{
  return g_object_new (INFO_TYPE_PAGER, NULL);
}

void
info_pager_append (InfoPager *self, GtkWidget *page)
{
  gtk_widget_set_parent (page, GTK_WIDGET (self->row));
  gtk_widget_queue_resize (GTK_WIDGET (self->row));
}

double
info_pager_get_position (InfoPager *self)
{
  return self->position;
}

int
info_pager_get_n_pages (InfoPager *self)
{
  return row_n_pages (GTK_WIDGET (self->row));
}

void
info_pager_set_page (InfoPager *self, int index, gboolean animate)
{
  double from = spongy_scroll_view_get_offset (SPONGY_SCROLL_VIEW (self->scroll));
  double to = page_offset (self, CLAMP (index, 0, MAX (info_pager_get_n_pages (self) - 1, 0)));

  vibeos_anim_stop (self->slide);
  self->target = -1;
  if (self->width <= 0)
    {
      self->pending = CLAMP (index, 0, MAX (info_pager_get_n_pages (self) - 1, 0));
      return;
    }
  if (animate && self->width > 0 && gtk_widget_get_mapped (GTK_WIDGET (self)) && fabs (to - from) >= 1)
    vibeos_anim_start (self->slide, from, to, SLIDE_MS, 0, SPONGY_FAST_OUT_SLOW_IN);
  else
    {
      spongy_scroll_view_scroll_to (SPONGY_SCROLL_VIEW (self->scroll), to);
      if (fabs (spongy_scroll_view_get_offset (SPONGY_SCROLL_VIEW (self->scroll)) - to) >= 1)
        {
          self->target = CLAMP (index, 0, MAX (info_pager_get_n_pages (self) - 1, 0));
          self->tries = 0;
          gtk_widget_queue_allocate (GTK_WIDGET (self));
        }
      update_position (self);
    }
}
