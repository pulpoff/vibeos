/* vg-tg-fab: Telegram's floating button (vg-tg-fab.h). FragmentFloatingButton.java:39-137, 193-237, 295-304. */
#include "vg-tg-fab.h"

#include "vg-draw.h"
#include "vg-tg-icon.h"
#include "vg-tg-lottie.h"
#include "vg-tg-motion.h"
#include "vg-tg-theme.h"

#include <vibeos.h>

#define SHOW_MS  380
#define RISE     40.0
#define PRESSED  0.92           /* ScaleStateListAnimator (not in the checkout): GUESS */

struct _VgTgFab {
  GtkWidget   parent;
  char       *icon;
  VgTgLottie *lottie;
  double      size;
  gboolean    shown, pressed;
  double      f;                /* shown: 0..1 */
  VgTgAnim   *anim;
};

G_DEFINE_FINAL_TYPE (VgTgFab, vg_tg_fab, GTK_TYPE_WIDGET)

enum { SIG_CLICKED, N_SIGNALS };
static guint signals[N_SIGNALS];

static void
vg_tg_fab_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                   int *minimum_baseline, int *natural_baseline)
{
  *minimum = *natural = VG_TG_FAB_SIZE;
}

static void
vg_tg_fab_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VgTgFab *self = VG_TG_FAB (widget);
  double half = VG_TG_FAB_SIZE / 2.0;
  double scale = (0.4 + 0.6 * self->f) * (self->pressed ? PRESSED : 1);
  GdkRGBA fill = vg_tg_color (self->pressed ? VG_TG_FEATURED_STICKERS_ADD_BUTTON_PRESSED
                                            : VG_TG_FEATURED_STICKERS_ADD_BUTTON);
  GdkRGBA icon = vg_tg_color (VG_TG_CHATS_ACTION_ICON), hairline = { 0, 0, 0, 0.12 };
  GskRoundedRect circle;

  if (self->f <= 0)
    return;
  gtk_snapshot_push_opacity (snapshot, self->f);
  gtk_snapshot_save (snapshot);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (half, half + RISE * (1 - self->f)));
  gtk_snapshot_scale (snapshot, scale, scale);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (-half, -half));
  /* the 0.5 dp elevation: a hairline under the circle */
  gsk_rounded_rect_init_from_rect (&circle, &GRAPHENE_RECT_INIT (0, 0, VG_TG_FAB_SIZE, VG_TG_FAB_SIZE), half);
  gtk_snapshot_append_outset_shadow (snapshot, &circle, &hairline, 0, 0.5, 0, 0.5);
  vg_draw_rect (snapshot, 0, 0, VG_TG_FAB_SIZE, VG_TG_FAB_SIZE, half, &fill);
  if (self->lottie)
    {
      double s = self->size;

      gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT ((VG_TG_FAB_SIZE - s) / 2, (VG_TG_FAB_SIZE - s) / 2));
      gtk_symbolic_paintable_snapshot_symbolic (GTK_SYMBOLIC_PAINTABLE (self->lottie), snapshot, s, s, &icon, 1);
    }
  else if (g_strcmp0 (self->icon, "tg-arrow-forward") == 0)
    {
      /* BackDrawable(false) with setArrowRotation (180): the arrow pointing on (GroupCreateActivity's Next) */
      GskPathBuilder *builder = gsk_path_builder_new ();
      GskStroke *stroke = gsk_stroke_new (2);
      GskPath *path;

      gtk_snapshot_save (snapshot);
      gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (half, half));
      gtk_snapshot_rotate (snapshot, 180);
      gsk_path_builder_move_to (builder, -6.75, 0);
      gsk_path_builder_line_to (builder, 7, 0);
      gsk_path_builder_move_to (builder, -7.25, 0.25);
      gsk_path_builder_line_to (builder, 0, -6.5);
      gsk_path_builder_move_to (builder, -7.25, -0.25);
      gsk_path_builder_line_to (builder, 0, 6.5);
      path = gsk_path_builder_free_to_path (builder);
      gsk_stroke_set_line_cap (stroke, GSK_LINE_CAP_ROUND);
      gtk_snapshot_append_stroke (snapshot, path, stroke, &icon);
      gtk_snapshot_restore (snapshot);
      gsk_path_unref (path);
      gsk_stroke_free (stroke);
    }
  else if (self->icon && vg_tg_icon_is_bitmap (self->icon))
    /* at its own size, centred (CENTER) */
    vg_tg_icon_snapshot (snapshot, widget, self->icon, 0, 0, VG_TG_FAB_SIZE, &icon);
  else if (self->icon)
    vg_tg_icon_snapshot (snapshot, widget, self->icon, (VG_TG_FAB_SIZE - self->size) / 2,
                         (VG_TG_FAB_SIZE - self->size) / 2, self->size, &icon);
  gtk_snapshot_restore (snapshot);
  gtk_snapshot_pop (snapshot);
}

static gboolean
vg_tg_fab_contains (GtkWidget *widget, double x, double y)
{
  double dx = x - VG_TG_FAB_SIZE / 2.0, dy = y - VG_TG_FAB_SIZE / 2.0;

  return dx * dx + dy * dy <= VG_TG_FAB_SIZE * VG_TG_FAB_SIZE / 4.0;
}

static void
on_anim (VgTgAnim *anim, double value, gpointer data)
{
  VgTgFab *self = data;

  self->f = value;
  /* clickable once it is all but there (f >= 0.99), gone at 0 */
  gtk_widget_set_can_target (GTK_WIDGET (self), value >= 0.99);
  gtk_widget_set_child_visible (GTK_WIDGET (self), value > 0);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
vg_tg_fab_set_shown (VgTgFab *self, gboolean shown, gboolean animate)
{
  g_return_if_fail (VG_IS_TG_FAB (self));
  if (self->shown == shown && (!vg_tg_anim_is_running (self->anim) || vg_tg_anim_get_to (self->anim) == shown))
    return;
  self->shown = shown;
  if (animate && gtk_widget_get_mapped (GTK_WIDGET (self)))
    vg_tg_anim_start (self->anim, self->f, shown ? 1 : 0, SHOW_MS, 0, VG_TG_EASE_OUT_QUINT);
  else
    {
      vg_tg_anim_stop (self->anim);
      on_anim (self->anim, shown ? 1 : 0, self);
    }
}

gboolean
vg_tg_fab_get_shown (VgTgFab *self)
{
  g_return_val_if_fail (VG_IS_TG_FAB (self), FALSE);
  return self->shown;
}

static void
on_pressed (GtkGestureClick *gesture, int n, double x, double y, VgTgFab *self)
{
  self->pressed = TRUE;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
on_released (GtkGestureClick *gesture, int n, double x, double y, VgTgFab *self)
{
  self->pressed = FALSE;
  gtk_widget_queue_draw (GTK_WIDGET (self));
  if (self->f >= 0.99 && vg_tg_fab_contains (GTK_WIDGET (self), x, y))
    g_signal_emit (self, signals[SIG_CLICKED], 0);
}

static void
on_cancelled (VgTgFab *self)
{
  self->pressed = FALSE;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
vg_tg_fab_dispose (GObject *object)
{
  VgTgFab *self = VG_TG_FAB (object);

  g_clear_pointer (&self->anim, vg_tg_anim_free);
  g_clear_object (&self->lottie);
  g_clear_pointer (&self->icon, g_free);
  G_OBJECT_CLASS (vg_tg_fab_parent_class)->dispose (object);
}

static void
vg_tg_fab_class_init (VgTgFabClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = vg_tg_fab_dispose;
  widget_class->measure = vg_tg_fab_measure;
  widget_class->snapshot = vg_tg_fab_snapshot;
  widget_class->contains = vg_tg_fab_contains;
  gtk_widget_class_set_css_name (widget_class, "vg-tg-fab");
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_BUTTON);
  signals[SIG_CLICKED] = g_signal_new ("clicked", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                       G_TYPE_NONE, 0);
}

static void
vg_tg_fab_init (VgTgFab *self)
{
  GtkGesture *click = gtk_gesture_click_new ();

  self->anim = vg_tg_anim_new (GTK_WIDGET (self), on_anim, self);
  self->shown = TRUE;
  self->f = 1;
  g_signal_connect (click, "pressed", G_CALLBACK (on_pressed), self);
  g_signal_connect (click, "released", G_CALLBACK (on_released), self);
  g_signal_connect_swapped (click, "stopped", G_CALLBACK (on_cancelled), self);
  g_signal_connect_swapped (click, "cancel", G_CALLBACK (on_cancelled), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (click));
  gtk_widget_set_focusable (GTK_WIDGET (self), TRUE);
  gtk_widget_set_halign (GTK_WIDGET (self), GTK_ALIGN_END);
  gtk_widget_set_valign (GTK_WIDGET (self), GTK_ALIGN_END);
  g_signal_connect_object (vibeos_theme_get_default (), "changed", G_CALLBACK (gtk_widget_queue_draw), self,
                           G_CONNECT_SWAPPED);
}

GtkWidget *
vg_tg_fab_new (const char *icon, const char *lottie, double size, const char *label)
{
  VgTgFab *self = g_object_new (VG_TYPE_TG_FAB, NULL);

  self->icon = g_strdup (icon);
  self->size = size;
  if (lottie)
    {
      g_autofree char *path = g_strdup_printf ("/vibeos/VibeGram/tg/lottie/%s.json", lottie);

      self->lottie = vg_tg_lottie_new_from_resource (path, size);
      if (self->lottie)
        {
          vg_tg_lottie_set_symbolic (self->lottie, TRUE);
          vg_tg_lottie_set_frame (self->lottie, vg_tg_lottie_get_n_frames (self->lottie) - 1);
          g_signal_connect_object (self->lottie, "invalidate-contents", G_CALLBACK (gtk_widget_queue_draw), self,
                                   G_CONNECT_SWAPPED);
        }
    }
  if (label)
    gtk_accessible_update_property (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  return GTK_WIDGET (self);
}
