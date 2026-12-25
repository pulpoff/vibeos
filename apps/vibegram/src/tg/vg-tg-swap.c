/* vg-tg-swap: two widgets in one place (vg-tg-swap.h); ChatActivityEnterView's checkSendButton animations. */
#include "vg-tg-swap.h"
#include "vg-tg-motion.h"

#define SWAP_MS   220
#define MIN_SCALE 0.1

struct _VgTgSwap {
  GtkWidget  parent;
  GtkWidget *child[2];
  gboolean   second;
  double     f;               /* 0: the first shown, 1: the second */
  VgTgAnim  *anim;
};

G_DEFINE_FINAL_TYPE (VgTgSwap, vg_tg_swap, GTK_TYPE_WIDGET)

static void
vg_tg_swap_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                    int *minimum_baseline, int *natural_baseline)
{
  VgTgSwap *self = VG_TG_SWAP (widget);

  *minimum = *natural = 0;
  for (int i = 0; i < 2; i++)
    if (self->child[i] && gtk_widget_get_visible (self->child[i]))
      {
        int min, nat;

        gtk_widget_measure (self->child[i], orientation, for_size, &min, &nat, NULL, NULL);
        *minimum = MAX (*minimum, min);
        *natural = MAX (*natural, nat);
      }
}

static void
vg_tg_swap_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  VgTgSwap *self = VG_TG_SWAP (widget);

  for (int i = 0; i < 2; i++)
    {
      GtkWidget *child = self->child[i];
      double shown = i ? self->f : 1 - self->f, scale = MIN_SCALE + (1 - MIN_SCALE) * shown;
      GskTransform *t;

      if (!child || !gtk_widget_get_visible (child))
        continue;
      t = gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (width / 2.0, height / 2.0));
      t = gsk_transform_scale (t, scale, scale);
      t = gsk_transform_translate (t, &GRAPHENE_POINT_INIT (-width / 2.0, -height / 2.0));
      gtk_widget_set_opacity (child, shown);
      gtk_widget_set_child_visible (child, shown > 0.001);
      gtk_widget_allocate (child, width, height, baseline, t);
    }
}

static void
on_anim (VgTgAnim *anim, double value, gpointer data)
{
  VgTgSwap *self = data;

  self->f = value;
  gtk_widget_queue_allocate (GTK_WIDGET (self));
}

void
vg_tg_swap_set (VgTgSwap *self, gboolean second, gboolean animate)
{
  gboolean animations = TRUE;

  g_return_if_fail (VG_IS_TG_SWAP (self));
  second = !!second;
  if (self->second == second)
    return;
  self->second = second;
  for (int i = 0; i < 2; i++)
    if (self->child[i])
      gtk_widget_set_can_target (self->child[i], i == second);
  g_object_get (gtk_widget_get_settings (GTK_WIDGET (self)), "gtk-enable-animations", &animations, NULL);
  if (animate && animations && gtk_widget_get_mapped (GTK_WIDGET (self)))
    vg_tg_anim_start (self->anim, self->f, second, SWAP_MS, 0, VG_TG_EASE_OUT_QUINT);
  else
    {
      vg_tg_anim_stop (self->anim);
      on_anim (self->anim, second, self);
    }
}

gboolean
vg_tg_swap_get (VgTgSwap *self)
{
  g_return_val_if_fail (VG_IS_TG_SWAP (self), FALSE);
  return self->second;
}

static void
vg_tg_swap_dispose (GObject *object)
{
  VgTgSwap *self = VG_TG_SWAP (object);

  g_clear_pointer (&self->anim, vg_tg_anim_free);
  for (int i = 0; i < 2; i++)
    g_clear_pointer (&self->child[i], gtk_widget_unparent);
  G_OBJECT_CLASS (vg_tg_swap_parent_class)->dispose (object);
}

static void
vg_tg_swap_class_init (VgTgSwapClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = vg_tg_swap_dispose;
  widget_class->measure = vg_tg_swap_measure;
  widget_class->size_allocate = vg_tg_swap_size_allocate;
  gtk_widget_class_set_css_name (widget_class, "vg-tg-swap");
}

static void
vg_tg_swap_init (VgTgSwap *self)
{
  self->anim = vg_tg_anim_new (GTK_WIDGET (self), on_anim, self);
}

GtkWidget *
vg_tg_swap_new (GtkWidget *first, GtkWidget *second)
{
  VgTgSwap *self = g_object_new (VG_TYPE_TG_SWAP, NULL);

  self->child[0] = first;
  self->child[1] = second;
  for (int i = 0; i < 2; i++)
    if (self->child[i])
      {
        gtk_widget_set_parent (self->child[i], GTK_WIDGET (self));
        gtk_widget_set_can_target (self->child[i], i == 0);
      }
  return GTK_WIDGET (self);
}
