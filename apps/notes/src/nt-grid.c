/* The staggered grid (nt-grid.h). */
#include "nt-grid.h"

#include <math.h>

#define MARGIN 12       /* from the window's sides */
#define GAP 10          /* between cards, both ways */
#define HEADER_GAP 4

struct _NtGrid {
  GtkWidget parent;
  GPtrArray *children;  /* GtkWidget, in order */
  gboolean list;
  int laid_width;
};

G_DEFINE_FINAL_TYPE (NtGrid, nt_grid, GTK_TYPE_WIDGET)

static gboolean
is_header (GtkWidget *w)
{
  return gtk_widget_has_css_class (w, "nt-section");
}

guint
nt_grid_columns_for (NtGrid *self, int width)
{
  int inner = width - 2 * MARGIN;
  int column = width >= 600 ? NT_GRID_TABLET_COLUMN : NT_GRID_MIN_COLUMN;

  if (self->list)
    return 1;
  /* a phone's two columns down to its narrowest */
  if (width < 600)
    return 2;
  return MAX (2, (inner + GAP) / (column + GAP));
}

/* the content's span: the list view keeps to a column in the middle */
static void
span (NtGrid *self, int width, int *x, int *w)
{
  *w = width - 2 * MARGIN;
  if (self->list && *w > NT_GRID_LIST_WIDTH)
    *w = NT_GRID_LIST_WIDTH;
  *x = (width - *w) / 2;
}

/* lays the children out at `width`; with `allocate`, puts them there. The height it takes. */
static int
layout (NtGrid *self, int width, gboolean allocate)
{
  guint columns = nt_grid_columns_for (self, width);
  int x0, w, col_w, *ends, top = MARGIN / 2, bottom;

  span (self, width, &x0, &w);
  col_w = (w - (int) (columns - 1) * GAP) / (int) columns;
  ends = g_new0 (int, columns);
  for (guint c = 0; c < columns; c++)
    ends[c] = top;
  for (guint i = 0; i < self->children->len; i++)
    {
      GtkWidget *child = self->children->pdata[i];
      int min, nat, y;

      if (!gtk_widget_get_visible (child))
        continue;
      if (is_header (child))
        {
          int lowest = 0;

          for (guint c = 0; c < columns; c++)
            lowest = MAX (lowest, ends[c]);
          gtk_widget_measure (child, GTK_ORIENTATION_VERTICAL, w, &min, &nat, NULL, NULL);
          y = lowest + (i > 0 ? HEADER_GAP : 0);
          if (allocate)
            gtk_widget_size_allocate (child, &(GtkAllocation) { x0, y, w, nat }, -1);
          for (guint c = 0; c < columns; c++)
            ends[c] = y + nat + HEADER_GAP;
        }
      else
        {
          guint best = 0;

          for (guint c = 1; c < columns; c++)
            if (ends[c] < ends[best])
              best = c;
          gtk_widget_measure (child, GTK_ORIENTATION_VERTICAL, col_w, &min, &nat, NULL, NULL);
          if (allocate)
            gtk_widget_size_allocate (child, &(GtkAllocation) { x0 + (int) best * (col_w + GAP), ends[best], col_w,
                                                                nat }, -1);
          ends[best] += nat + GAP;
        }
    }
  bottom = 0;
  for (guint c = 0; c < columns; c++)
    bottom = MAX (bottom, ends[c]);
  g_free (ends);
  /* room under the last card for the bar that floats over the foot */
  return bottom + 96;
}

static void
nt_grid_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                 int *minimum_baseline, int *natural_baseline)
{
  NtGrid *self = NT_GRID (widget);

  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    {
      /* never wider than a phone asks */
      *minimum = 0;
      *natural = 360;
      return;
    }
  *minimum = *natural = layout (self, for_size > 0 ? for_size : 360, FALSE);
}

static GtkSizeRequestMode
nt_grid_request_mode (GtkWidget *widget)
{
  return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH;
}

static void
nt_grid_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  NtGrid *self = NT_GRID (widget);

  self->laid_width = width;
  layout (self, width, TRUE);
}

static void
clear (NtGrid *self)
{
  for (guint i = 0; i < self->children->len; i++)
    if (gtk_widget_get_parent (self->children->pdata[i]) == GTK_WIDGET (self))
      gtk_widget_unparent (self->children->pdata[i]);
  g_ptr_array_set_size (self->children, 0);
}

static void
nt_grid_dispose (GObject *object)
{
  NtGrid *self = NT_GRID (object);

  if (self->children)
    clear (self);
  g_clear_pointer (&self->children, g_ptr_array_unref);
  G_OBJECT_CLASS (nt_grid_parent_class)->dispose (object);
}

static void
nt_grid_class_init (NtGridClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = nt_grid_dispose;
  widget_class->measure = nt_grid_measure;
  widget_class->get_request_mode = nt_grid_request_mode;
  widget_class->size_allocate = nt_grid_size_allocate;
  gtk_widget_class_set_css_name (widget_class, "nt-grid");
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_LIST);
}

static void
nt_grid_init (NtGrid *self)
{
  self->children = g_ptr_array_new_with_free_func (g_object_unref);
}

GtkWidget *
nt_grid_new (void)
{
  return g_object_new (NT_TYPE_GRID, NULL);
}

void
nt_grid_set_children (NtGrid *self, GPtrArray *children)
{
  /* the cards kept by the caller come back in their new order; the ones left out go */
  g_autoptr(GPtrArray) old = g_ptr_array_new_with_free_func (g_object_unref);

  for (guint i = 0; i < self->children->len; i++)
    g_ptr_array_add (old, g_object_ref (self->children->pdata[i]));
  clear (self);
  for (guint i = 0; i < children->len; i++)
    {
      GtkWidget *child = children->pdata[i];

      g_ptr_array_add (self->children, g_object_ref (child));
      if (gtk_widget_get_parent (child) && gtk_widget_get_parent (child) != GTK_WIDGET (self))
        gtk_widget_unparent (child);
      gtk_widget_set_parent (child, GTK_WIDGET (self));
    }
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

void
nt_grid_set_list (NtGrid *self, gboolean list)
{
  if (self->list == list)
    return;
  self->list = list;
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

gboolean
nt_grid_get_list (NtGrid *self)
{
  return self->list;
}

GtkWidget *
nt_grid_pick_child (NtGrid *self, double x, double y)
{
  for (guint i = 0; i < self->children->len; i++)
    {
      GtkWidget *child = self->children->pdata[i];
      graphene_rect_t bounds;

      if (gtk_widget_get_visible (child) && gtk_widget_compute_bounds (child, GTK_WIDGET (self), &bounds)
          && graphene_rect_contains_point (&bounds, &GRAPHENE_POINT_INIT ((float) x, (float) y)))
        return child;
    }
  return NULL;
}
