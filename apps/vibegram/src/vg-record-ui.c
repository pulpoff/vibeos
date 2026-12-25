/* vg-record-ui: Telegram's recording controls (vg-record-ui.h). */
#include "vg-record-ui.h"

#include "vg-tg-icon.h"
#include "vg-tg-motion.h"
#include "vg-tg-swap.h"
#include "vg-tg-theme.h"

#include <glib/gi18n.h>
#include <math.h>

#define CIRCLE      41       /* RecordCircle's radius */
#define WAVES_MIN   47
#define WAVES_MAX   55
#define LOCK_W      36
#define LOCK_H      72
#define LOCK_GAP    16       /* the lock's foot over the circle */
#define APPEAR_MS   200
#define ROUND_RING  4

/* ---- the button ---- */

struct _VgRecordButton {
  GtkWidget     parent;
  GtkWidget    *swap;       /* input_mic, input_video */
  VgRecordKind  kind;
  guint         hold_id;
  gboolean      holding, recording;
};

enum { SIG_HOLD, SIG_MOVED, SIG_RELEASED, SIG_TAPPED, N_BUTTON_SIGNALS };
static guint button_signals[N_BUTTON_SIGNALS];

G_DEFINE_FINAL_TYPE (VgRecordButton, vg_record_button, GTK_TYPE_WIDGET)

static void
describe (VgRecordButton *self)
{
  gtk_accessible_update_property (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  self->kind == VG_RECORD_VOICE ? _("Record voice message") : _("Record video message"),
                                  -1);
}

void
vg_record_button_set_kind (VgRecordButton *self, VgRecordKind kind, gboolean animate)
{
  g_return_if_fail (VG_IS_RECORD_BUTTON (self));
  self->kind = kind;
  vg_tg_swap_set (VG_TG_SWAP (self->swap), kind == VG_RECORD_ROUND, animate);
  describe (self);
}

VgRecordKind
vg_record_button_get_kind (VgRecordButton *self)
{
  g_return_val_if_fail (VG_IS_RECORD_BUTTON (self), VG_RECORD_VOICE);
  return self->kind;
}

static gboolean
on_hold (gpointer data)
{
  VgRecordButton *self = data;

  self->hold_id = 0;
  self->recording = TRUE;
  g_signal_emit (self, button_signals[SIG_HOLD], 0);
  return G_SOURCE_REMOVE;
}

static void
on_drag_begin (GtkGestureDrag *gesture, double x, double y, VgRecordButton *self)
{
  /* the press is the button's: a scroll view under it does not take it */
  gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
  self->holding = TRUE;
  self->recording = FALSE;
  g_clear_handle_id (&self->hold_id, g_source_remove);
  self->hold_id = g_timeout_add (VG_RECORD_HOLD_MS, on_hold, self);
}

static void
on_drag_update (GtkGestureDrag *gesture, double dx, double dy, VgRecordButton *self)
{
  if (self->recording)
    g_signal_emit (self, button_signals[SIG_MOVED], 0, dx, dy);
}

static void
lifted (VgRecordButton *self)
{
  if (!self->holding)
    return;
  self->holding = FALSE;
  if (self->hold_id)
    {
      /* a tap: the other kind */
      g_clear_handle_id (&self->hold_id, g_source_remove);
      g_signal_emit (self, button_signals[SIG_TAPPED], 0);
      return;
    }
  if (self->recording)
    {
      self->recording = FALSE;
      g_signal_emit (self, button_signals[SIG_RELEASED], 0);
    }
}

static void
on_drag_end (GtkGestureDrag *gesture, double dx, double dy, VgRecordButton *self)
{
  lifted (self);
}

static void
on_cancel (GtkGesture *gesture, GdkEventSequence *sequence, VgRecordButton *self)
{
  lifted (self);
}

static void
vg_record_button_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                          int *minimum_baseline, int *natural_baseline)
{
  gtk_widget_measure (VG_RECORD_BUTTON (widget)->swap, orientation, for_size, minimum, natural, NULL, NULL);
}

static void
vg_record_button_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  gtk_widget_allocate (VG_RECORD_BUTTON (widget)->swap, width, height, baseline, NULL);
}

static void
vg_record_button_dispose (GObject *object)
{
  VgRecordButton *self = VG_RECORD_BUTTON (object);

  g_clear_handle_id (&self->hold_id, g_source_remove);
  g_clear_pointer (&self->swap, gtk_widget_unparent);
  G_OBJECT_CLASS (vg_record_button_parent_class)->dispose (object);
}

static void
vg_record_button_class_init (VgRecordButtonClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = vg_record_button_dispose;
  widget_class->measure = vg_record_button_measure;
  widget_class->size_allocate = vg_record_button_size_allocate;
  gtk_widget_class_set_css_name (widget_class, "vg-record-button");
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_BUTTON);
  button_signals[SIG_HOLD] = g_signal_new ("hold", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                           G_TYPE_NONE, 0);
  button_signals[SIG_MOVED] = g_signal_new ("moved", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                            NULL, G_TYPE_NONE, 2, G_TYPE_DOUBLE, G_TYPE_DOUBLE);
  button_signals[SIG_RELEASED] = g_signal_new ("released", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                               NULL, NULL, G_TYPE_NONE, 0);
  button_signals[SIG_TAPPED] = g_signal_new ("tapped", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                             NULL, G_TYPE_NONE, 0);
}

static void
vg_record_button_init (VgRecordButton *self)
{
  GtkGesture *drag = gtk_gesture_drag_new ();

  self->swap = vg_tg_swap_new (vg_tg_icon_image ("input_mic", 24), vg_tg_icon_image ("input_video", 24));
  gtk_widget_set_parent (self->swap, GTK_WIDGET (self));
  gtk_gesture_single_set_button (GTK_GESTURE_SINGLE (drag), GDK_BUTTON_PRIMARY);
  g_signal_connect (drag, "drag-begin", G_CALLBACK (on_drag_begin), self);
  g_signal_connect (drag, "drag-update", G_CALLBACK (on_drag_update), self);
  g_signal_connect (drag, "drag-end", G_CALLBACK (on_drag_end), self);
  g_signal_connect (drag, "cancel", G_CALLBACK (on_cancel), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (drag));
  describe (self);
}

GtkWidget *
vg_record_button_new (void)
{
  return g_object_new (VG_TYPE_RECORD_BUTTON, NULL);
}

/* ---- the overlay ---- */

struct _VgRecordOverlay {
  GtkWidget     parent;
  GtkWidget    *anchor;
  VgRecordKind  kind;
  GdkPaintable *preview;
  VgTgAnim     *appear;
  double        shown, level, shown_level, dx, dy, progress;
  gboolean      active, locked;
  guint         tick;
};

enum { SIG_SEND, N_OVERLAY_SIGNALS };
static guint overlay_signals[N_OVERLAY_SIGNALS];

G_DEFINE_FINAL_TYPE (VgRecordOverlay, vg_record_overlay, GTK_TYPE_WIDGET)

/* the circle's centre in the overlay: the button's, moved by the finger (left until it cancels, up until it locks) */
static gboolean
circle_centre (VgRecordOverlay *self, graphene_point_t *at)
{
  graphene_point_t c;

  if (!self->anchor || !gtk_widget_get_mapped (self->anchor) ||
      !gtk_widget_compute_point (self->anchor, GTK_WIDGET (self),
                                 &GRAPHENE_POINT_INIT (gtk_widget_get_width (self->anchor) / 2.0,
                                                       gtk_widget_get_height (self->anchor) / 2.0), &c))
    return FALSE;
  if (!self->locked)
    {
      c.x += CLAMP (self->dx, -VG_RECORD_CANCEL_DIST, 0) * 0.5;
      c.y += CLAMP (self->dy, -VG_RECORD_LOCK_DIST, 0) * 0.3;
    }
  *at = c;
  return TRUE;
}

static void
circle (GtkSnapshot *snapshot, double cx, double cy, double r, const GdkRGBA *color)
{
  GskRoundedRect round;

  gsk_rounded_rect_init_from_rect (&round, &GRAPHENE_RECT_INIT (cx - r, cy - r, 2 * r, 2 * r), r);
  gtk_snapshot_push_rounded_clip (snapshot, &round);
  gtk_snapshot_append_color (snapshot, color, &round.bounds);
  gtk_snapshot_pop (snapshot);
}

static void
draw_round (VgRecordOverlay *self, GtkSnapshot *snapshot, int width, int height)
{
  double d = MIN (width - 64, 340) * (0.6 + 0.4 * self->shown), cx = width / 2.0, cy = height * 0.42;
  GdkRGBA dim = { 0, 0, 0, 0.6f * self->shown }, white = { 1, 1, 1, self->shown };
  GskRoundedRect round;

  gtk_snapshot_append_color (snapshot, &dim, &GRAPHENE_RECT_INIT (0, 0, width, height));
  gsk_rounded_rect_init_from_rect (&round, &GRAPHENE_RECT_INIT (cx - d / 2, cy - d / 2, d, d), d / 2);
  gtk_snapshot_push_rounded_clip (snapshot, &round);
  if (self->preview)
    {
      gtk_snapshot_push_opacity (snapshot, self->shown);
      gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (cx - d / 2, cy - d / 2));
      gdk_paintable_snapshot (self->preview, snapshot, d, d);
      gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (-(cx - d / 2), -(cy - d / 2)));
      gtk_snapshot_pop (snapshot);
    }
  else
    {
      GdkRGBA black = { 0, 0, 0, self->shown };

      gtk_snapshot_append_color (snapshot, &black, &round.bounds);
    }
  gtk_snapshot_pop (snapshot);
  /* the progress ring, from the top clockwise */
  if (self->progress > 0)
    {
      GskPathBuilder *b = gsk_path_builder_new ();
      GskStroke *stroke = gsk_stroke_new (ROUND_RING);
      double r = d / 2 + ROUND_RING + 2, a = 2 * G_PI * MIN (self->progress, 1);
      GskPath *path;

      gsk_stroke_set_line_cap (stroke, GSK_LINE_CAP_ROUND);
      gsk_path_builder_move_to (b, cx, cy - r);
      for (int i = 1; i <= 64; i++)
        {
          double t = -G_PI / 2 + a * i / 64;

          gsk_path_builder_line_to (b, cx + r * cos (t), cy + r * sin (t));
        }
      path = gsk_path_builder_free_to_path (b);
      gtk_snapshot_append_stroke (snapshot, path, stroke, &white);
      gsk_path_unref (path);
      gsk_stroke_free (stroke);
    }
}

static void
draw_lock (VgRecordOverlay *self, GtkSnapshot *snapshot, double cx, double cy)
{
  double h = LOCK_H, x = cx - LOCK_W / 2.0, y = cy - CIRCLE - LOCK_GAP - h + CLAMP (self->dy, -VG_RECORD_LOCK_DIST, 0) * 0.3;
  /* the glass design's pill (drawFloatPill): the island's own fill, a soft shadow 2 dp down */
  GdkRGBA back = vg_tg_color (VG_TG_CHAT_MESSAGE_PANEL_BACKGROUND);
  GdkRGBA shadow = { 0, 0, 0, vg_tg_dark () ? 0.40f : 0.16f };
  GdkRGBA icon = vg_tg_color (VG_TG_CHAT_MESSAGE_PANEL_VOICE_LOCK);
  GskRoundedRect round;
  GskPathBuilder *b;
  GskStroke *stroke;
  GskPath *path;

  back.alpha *= self->shown;
  shadow.alpha *= self->shown;
  icon.alpha *= self->shown;
  gsk_rounded_rect_init_from_rect (&round, &GRAPHENE_RECT_INIT (x, y, LOCK_W, h), LOCK_W / 2.0);
  gtk_snapshot_append_outset_shadow (snapshot, &round, &shadow, 0, 2, 0, 8);
  gtk_snapshot_push_rounded_clip (snapshot, &round);
  gtk_snapshot_append_color (snapshot, &back, &round.bounds);
  gtk_snapshot_pop (snapshot);
  vg_tg_icon_snapshot (snapshot, GTK_WIDGET (self), "outline_header_lock_24", cx - 10, y + 8, 20, &icon);
  /* the chevron under it: slide up */
  b = gsk_path_builder_new ();
  gsk_path_builder_move_to (b, cx - 5, y + h - 16);
  gsk_path_builder_line_to (b, cx, y + h - 21);
  gsk_path_builder_line_to (b, cx + 5, y + h - 16);
  path = gsk_path_builder_free_to_path (b);
  stroke = gsk_stroke_new (2);
  gsk_stroke_set_line_cap (stroke, GSK_LINE_CAP_ROUND);
  gsk_stroke_set_line_join (stroke, GSK_LINE_JOIN_ROUND);
  gtk_snapshot_append_stroke (snapshot, path, stroke, &icon);
  gsk_stroke_free (stroke);
  gsk_path_unref (path);
}

static void
vg_record_overlay_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VgRecordOverlay *self = VG_RECORD_OVERLAY (widget);
  graphene_point_t c;
  GdkRGBA voice = vg_tg_color (VG_TG_CHAT_MESSAGE_PANEL_VOICE_BACKGROUND), waves = voice;
  GdkRGBA pressed = vg_tg_color (VG_TG_CHAT_MESSAGE_PANEL_VOICE_PRESSED);
  double r = CIRCLE * self->shown;

  if (self->shown <= 0)
    return;
  if (self->kind == VG_RECORD_ROUND)
    draw_round (self, snapshot, gtk_widget_get_width (widget), gtk_widget_get_height (widget));
  if (!circle_centre (self, &c))
    return;
  if (!self->locked)
    draw_lock (self, snapshot, c.x, c.y);
  /* the waves with the sound, then the circle and its icon */
  waves.alpha *= 0.3f * self->shown;
  circle (snapshot, c.x, c.y, (WAVES_MIN + (WAVES_MAX - WAVES_MIN) * self->shown_level) * self->shown, &waves);
  voice.alpha *= self->shown;
  circle (snapshot, c.x, c.y, r, &voice);
  pressed.alpha *= self->shown;
  if (self->locked)
    vg_tg_icon_snapshot (snapshot, widget, "send_plane_24", c.x - 12, c.y - 12, 24, &pressed);
  else
    vg_tg_icon_snapshot (snapshot, widget, self->kind == VG_RECORD_VOICE ? "input_mic" : "input_video", c.x - 12,
                         c.y - 12, 24, &pressed);
}

static gboolean
vg_record_overlay_contains (GtkWidget *widget, double x, double y)
{
  VgRecordOverlay *self = VG_RECORD_OVERLAY (widget);
  graphene_point_t c;

  /* only the locked circle takes taps: the chat stays usable around it */
  return self->active && self->locked && circle_centre (self, &c) &&
         hypot (x - c.x, y - c.y) <= CIRCLE;
}

static void
on_click (GtkGestureClick *gesture, int n, double x, double y, VgRecordOverlay *self)
{
  if (self->active && self->locked)
    g_signal_emit (self, overlay_signals[SIG_SEND], 0);
}

static gboolean
on_tick (GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
  VgRecordOverlay *self = VG_RECORD_OVERLAY (widget);

  /* the waves follow the sound smoothly (RecordCircle's amplitude animation) */
  self->shown_level += (self->level - self->shown_level) * 0.25;
  gtk_widget_queue_draw (widget);
  if (!self->active && self->shown <= 0)
    {
      self->tick = 0;
      return G_SOURCE_REMOVE;
    }
  return G_SOURCE_CONTINUE;
}

static void
on_appear (VgTgAnim *anim, double value, gpointer data)
{
  VgRecordOverlay *self = data;

  self->shown = value;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
animate (VgRecordOverlay *self, double to)
{
  gboolean animations = TRUE;

  g_object_get (gtk_widget_get_settings (GTK_WIDGET (self)), "gtk-enable-animations", &animations, NULL);
  if (animations && gtk_widget_get_mapped (GTK_WIDGET (self)))
    vg_tg_anim_start (self->appear, self->shown, to, APPEAR_MS, 0, VG_TG_EASE_OUT_QUINT);
  else
    {
      vg_tg_anim_stop (self->appear);
      on_appear (self->appear, to, self);
    }
  if (!self->tick)
    self->tick = gtk_widget_add_tick_callback (GTK_WIDGET (self), on_tick, NULL, NULL);
}

void
vg_record_overlay_begin (VgRecordOverlay *self, VgRecordKind kind, GdkPaintable *preview)
{
  g_return_if_fail (VG_IS_RECORD_OVERLAY (self));
  self->kind = kind;
  g_set_object (&self->preview, preview);
  if (self->preview)
    g_signal_connect_object (self->preview, "invalidate-contents", G_CALLBACK (gtk_widget_queue_draw), self,
                             G_CONNECT_SWAPPED);
  self->active = TRUE;
  self->locked = FALSE;
  self->level = self->shown_level = self->dx = self->dy = self->progress = 0;
  animate (self, 1);
}

void
vg_record_overlay_end (VgRecordOverlay *self)
{
  g_return_if_fail (VG_IS_RECORD_OVERLAY (self));
  if (self->preview)
    g_signal_handlers_disconnect_by_data (self->preview, self);
  g_clear_object (&self->preview);
  self->active = FALSE;
  self->locked = FALSE;
  animate (self, 0);
}

void
vg_record_overlay_set_level (VgRecordOverlay *self, double level)
{
  g_return_if_fail (VG_IS_RECORD_OVERLAY (self));
  self->level = CLAMP (level, 0, 1);
}

void
vg_record_overlay_set_drag (VgRecordOverlay *self, double dx, double dy)
{
  g_return_if_fail (VG_IS_RECORD_OVERLAY (self));
  self->dx = dx;
  self->dy = dy;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
vg_record_overlay_set_locked (VgRecordOverlay *self, gboolean locked)
{
  g_return_if_fail (VG_IS_RECORD_OVERLAY (self));
  self->locked = locked;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
vg_record_overlay_set_progress (VgRecordOverlay *self, double progress)
{
  g_return_if_fail (VG_IS_RECORD_OVERLAY (self));
  self->progress = progress;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
vg_record_overlay_dispose (GObject *object)
{
  VgRecordOverlay *self = VG_RECORD_OVERLAY (object);

  if (self->tick)
    gtk_widget_remove_tick_callback (GTK_WIDGET (self), self->tick);
  self->tick = 0;
  g_clear_pointer (&self->appear, vg_tg_anim_free);
  if (self->preview)
    g_signal_handlers_disconnect_by_data (self->preview, self);
  g_clear_object (&self->preview);
  g_clear_weak_pointer (&self->anchor);
  G_OBJECT_CLASS (vg_record_overlay_parent_class)->dispose (object);
}

static void
vg_record_overlay_class_init (VgRecordOverlayClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = vg_record_overlay_dispose;
  widget_class->snapshot = vg_record_overlay_snapshot;
  widget_class->contains = vg_record_overlay_contains;
  gtk_widget_class_set_css_name (widget_class, "vg-record-overlay");
  overlay_signals[SIG_SEND] = g_signal_new ("send", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                            NULL, G_TYPE_NONE, 0);
}

static void
vg_record_overlay_init (VgRecordOverlay *self)
{
  GtkGesture *click = gtk_gesture_click_new ();

  self->appear = vg_tg_anim_new (GTK_WIDGET (self), on_appear, self);
  g_signal_connect (click, "released", G_CALLBACK (on_click), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (click));
}

void
vg_record_overlay_set_anchor (VgRecordOverlay *self, GtkWidget *anchor)
{
  g_return_if_fail (VG_IS_RECORD_OVERLAY (self));
  g_set_weak_pointer (&self->anchor, anchor);
}

GtkWidget *
vg_record_overlay_new (GtkWidget *anchor)
{
  VgRecordOverlay *self = g_object_new (VG_TYPE_RECORD_OVERLAY, NULL);

  g_set_weak_pointer (&self->anchor, anchor);
  return GTK_WIDGET (self);
}
