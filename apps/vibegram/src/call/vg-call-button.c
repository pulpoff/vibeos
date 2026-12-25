/* A button of the call screen (vg-call-button.h). Telegram's numbers are the design spec's A5 §C.2 and §C.4:
 * VoIpSwitchLayout.java (the 53.5 dp view, the 26 dp circle, the label at 58 dp, the white circle with the icon cut
 * out and drawn again at 14 %, the 200 ms grow, the 0.8 press in 150 ms), VoIPToggleButton.java (End Call) and
 * AcceptDeclineView.java (the 60 dp boxes, the labels 4 dp under them, the 1.15 scale, Accept's rings). */
#include "vg-call-button.h"

#include <math.h>
#include <vibeos.h>

#define VIEW           53.5     /* the circle's view, at the top */
#define ANSWER_VIEW    60       /* Accept's and Decline's box */
#define RADIUS         26
#define LABEL_TOP      58       /* the label's top: in the view's terms, under it */
#define ANSWER_LABEL   64       /* 4 dp under the 60 dp box */
#define LABEL_SIZE     11       /* sp */
#define WIDTH          68
#define BOTTOM         2
#define ANSWER_SCALE   1.15
#define PRESSED_SCALE  0.8
#define PRESS_US       (150 * 1000)
#define GROW_US        (200 * 1000)
#define PULSE_US       (1500 * 1000)
#define CUT_ALPHA      0.14     /* the cut-out icon, drawn again over the background */
#define DISABLED_ALPHA 0.5

struct _VgCallButton
{
  GtkWidget parent;
  char *icon_name;
  PangoLayout *label;
  gboolean round;               /* a solid circle of `fill`, not a switch */
  GdkRGBA fill;
  double glass;                 /* the off circle's white */
  double view, label_top, scale, icon_size, turn;
  gboolean checked, pressed, pulse;
  /* the motion: the press's scale from `press_from` toward its end, the new look's circle growing */
  double press_scale, press_from;
  gint64 press_start, grow_start, pulse_start;
  guint tick;
};

G_DEFINE_FINAL_TYPE (VgCallButton, vg_call_button, GTK_TYPE_WIDGET)

enum { CLICKED, N_SIGNALS };
static guint signals[N_SIGNALS];

static void
update_label_font (VgCallButton *self)
{
  g_autoptr (PangoFontDescription) font = pango_font_description_from_string (vibeos_font_families ("VibeOS Roboto"));

  pango_font_description_set_absolute_size (font, vibeos_sp (LABEL_SIZE) * self->scale * PANGO_SCALE);
  pango_font_description_set_weight (font, vibeos_font_weight (400));
  pango_layout_set_font_description (self->label, font);
}

static double
label_height (VgCallButton *self)
{
  int width, height;

  update_label_font (self);
  pango_layout_get_size (self->label, &width, &height);
  return height / (double) PANGO_SCALE;
}

static void
vg_call_button_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                        int *minimum_baseline, int *natural_baseline)
{
  VgCallButton *self = VG_CALL_BUTTON (widget);

  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    *minimum = *natural = (int) ceil (MAX (WIDTH, self->view) * self->scale);
  else
    *minimum = *natural = (int) ceil (self->label_top * self->scale + label_height (self) + BOTTOM * self->scale);
}

static void
vg_call_button_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  VgCallButton *self = VG_CALL_BUTTON (widget);

  update_label_font (self);
  pango_layout_set_width (self->label, width * PANGO_SCALE);
}

static gboolean
animate (GtkWidget *widget, GdkFrameClock *clock, gpointer data);

static void
start_motion (VgCallButton *self)
{
  if (!self->tick)
    self->tick = gtk_widget_add_tick_callback (GTK_WIDGET (self), animate, NULL, NULL);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static gboolean
animations_on (VgCallButton *self)
{
  gboolean on = TRUE;

  g_object_get (gtk_widget_get_settings (GTK_WIDGET (self)), "gtk-enable-animations", &on, NULL);
  return on;
}

/* the press's scale now */
static double
press_scale (VgCallButton *self, gint64 now)
{
  double end = self->pressed ? PRESSED_SCALE : 1;
  double t = animations_on (self) ? MIN (1, (double) (now - self->press_start) / PRESS_US) : 1;

  return self->press_from + (end - self->press_from) * t;
}

/* Accept's rings: two quick pulses, then a pause (amplitudes 0 60 0 0 60 0 0 0 0, of 80) */
static double
pulse_amplitude (VgCallButton *self, gint64 now)
{
  static const double v[] = { 0, 60, 0, 0, 60, 0, 0, 0, 0 };
  double f = (double) ((now - self->pulse_start) % PULSE_US) / PULSE_US * (G_N_ELEMENTS (v) - 1);
  int i = MIN ((int) f, (int) G_N_ELEMENTS (v) - 2);

  return (v[i] + (v[i + 1] - v[i]) * (f - i)) / 80;
}

static gboolean
animate (GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
  VgCallButton *self = VG_CALL_BUTTON (widget);
  gint64 now = g_get_monotonic_time ();
  gboolean pressing = now - self->press_start < PRESS_US, growing = now - self->grow_start < GROW_US;

  gtk_widget_queue_draw (widget);
  if (pressing || growing || (self->pulse && animations_on (self)))
    return G_SOURCE_CONTINUE;
  self->tick = 0;
  return G_SOURCE_REMOVE;
}

static void
circle_rect (VgCallButton *self, double radius, graphene_rect_t *rect, GskRoundedRect *oval)
{
  double cx, cy;

  vg_call_button_get_center (self, &cx, &cy);
  *rect = GRAPHENE_RECT_INIT (cx - radius, cy - radius, 2 * radius, 2 * radius);
  gsk_rounded_rect_init_from_rect (oval, rect, radius);
}

static void
draw_icon (VgCallButton *self, GtkSnapshot *snapshot, const GdkRGBA *color)
{
  double cx, cy, size = self->icon_size * self->scale;

  vg_call_button_get_center (self, &cx, &cy);
  gtk_snapshot_save (snapshot);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (cx, cy));
  if (self->turn != 0)
    gtk_snapshot_rotate (snapshot, self->turn);
  vibeos_snapshot_icon (snapshot, GTK_WIDGET (self), self->icon_name, -size / 2, -size / 2, size, color);
  gtk_snapshot_restore (snapshot);
}

/* a switch's look, on or off, in a circle of `radius` */
static void
draw_switch (VgCallButton *self, GtkSnapshot *snapshot, gboolean on, double radius)
{
  graphene_rect_t rect;
  GskRoundedRect oval;
  GdkRGBA white = { 1, 1, 1, 1 }, glass = { 1, 1, 1, self->glass }, dim = { 0, 0, 0, CUT_ALPHA };

  circle_rect (self, radius, &rect, &oval);
  if (!on)
    {
      gtk_snapshot_push_rounded_clip (snapshot, &oval);
      gtk_snapshot_append_color (snapshot, &glass, &rect);
      gtk_snapshot_pop (snapshot);
      draw_icon (self, snapshot, &white);
      return;
    }
  /* the white circle with the icon cut out of it (the mask first, then what it masks), and the icon again, faint */
  gtk_snapshot_push_rounded_clip (snapshot, &oval);
  gtk_snapshot_push_mask (snapshot, GSK_MASK_MODE_INVERTED_ALPHA);
  draw_icon (self, snapshot, &white);
  gtk_snapshot_pop (snapshot);
  gtk_snapshot_append_color (snapshot, &white, &rect);
  gtk_snapshot_pop (snapshot);
  draw_icon (self, snapshot, &dim);
  gtk_snapshot_pop (snapshot);
}

static void
vg_call_button_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VgCallButton *self = VG_CALL_BUTTON (widget);
  gint64 now = g_get_monotonic_time ();
  double cx, cy, scale = press_scale (self, now), radius = RADIUS * self->scale;
  double grow = animations_on (self) ? MIN (1, (double) (now - self->grow_start) / GROW_US) : 1;
  GdkRGBA white = { 1, 1, 1, 1 };
  PangoRectangle logical;

  vg_call_button_get_center (self, &cx, &cy);
  if (!gtk_widget_is_sensitive (widget))
    gtk_snapshot_push_opacity (snapshot, DISABLED_ALPHA);
  if (self->pulse)
    {
      /* two faint rings, 45-50 dp and 37-42 dp out, grown by the pulse */
      double amp = animations_on (self) ? pulse_amplitude (self, now) : 0, k = (0.8 + 0.4 * amp) * self->scale;
      GdkRGBA ring = { 1, 1, 1, 20 / 255.0 };

      for (int i = 0; i < 2; i++)
        {
          double r = (i ? 39.5 : 47.5) * k;
          graphene_rect_t rect = GRAPHENE_RECT_INIT (cx - r, cy - r, 2 * r, 2 * r);
          GskRoundedRect oval;

          gsk_rounded_rect_init_from_rect (&oval, &rect, r);
          gtk_snapshot_push_rounded_clip (snapshot, &oval);
          gtk_snapshot_append_color (snapshot, &ring, &rect);
          gtk_snapshot_pop (snapshot);
        }
    }
  gtk_snapshot_save (snapshot);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (cx, cy));
  gtk_snapshot_scale (snapshot, scale, scale);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (-cx, -cy));
  if (self->round)
    {
      graphene_rect_t rect;
      GskRoundedRect oval;

      circle_rect (self, radius, &rect, &oval);
      gtk_snapshot_push_rounded_clip (snapshot, &oval);
      gtk_snapshot_append_color (snapshot, &self->fill, &rect);
      gtk_snapshot_pop (snapshot);
      draw_icon (self, snapshot, &white);
    }
  else if (grow < 1)
    {
      /* the old look, and the new one growing out of the centre over it */
      draw_switch (self, snapshot, !self->checked, radius);
      draw_switch (self, snapshot, self->checked, radius * grow);
    }
  else
    draw_switch (self, snapshot, self->checked, radius);
  gtk_snapshot_restore (snapshot);

  pango_layout_get_pixel_extents (self->label, NULL, &logical);
  gtk_snapshot_save (snapshot);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (0, round (self->label_top * self->scale)));
  gtk_snapshot_append_layout (snapshot, self->label, &white);
  gtk_snapshot_restore (snapshot);
  if (!gtk_widget_is_sensitive (widget))
    gtk_snapshot_pop (snapshot);
}

/* ---- touch ---- */

static void
set_pressed (VgCallButton *self, gboolean pressed)
{
  gint64 now = g_get_monotonic_time ();

  if (self->pressed == pressed)
    return;
  self->press_from = press_scale (self, now);
  self->pressed = pressed;
  self->press_start = now;
  start_motion (self);
}

static void
on_pressed (GtkGestureClick *gesture, int n_press, double x, double y, VgCallButton *self)
{
  set_pressed (self, TRUE);
}

static void
on_released (GtkGestureClick *gesture, int n_press, double x, double y, VgCallButton *self)
{
  gboolean inside = x >= 0 && y >= 0 && x < gtk_widget_get_width (GTK_WIDGET (self)) &&
                    y < gtk_widget_get_height (GTK_WIDGET (self));

  set_pressed (self, FALSE);
  if (inside)
    g_signal_emit (self, signals[CLICKED], 0);
}

static void
on_stopped (GtkGestureClick *gesture, VgCallButton *self)
{
  set_pressed (self, FALSE);
}

/* ---- GObject ---- */

static void
vg_call_button_dispose (GObject *object)
{
  VgCallButton *self = VG_CALL_BUTTON (object);

  if (self->tick)
    gtk_widget_remove_tick_callback (GTK_WIDGET (self), self->tick);
  self->tick = 0;
  g_clear_object (&self->label);
  g_clear_pointer (&self->icon_name, g_free);
  G_OBJECT_CLASS (vg_call_button_parent_class)->dispose (object);
}

/* on or off, drawn so at once: GTK draws a widget again on a change of its state only when its CSS changes with it */
static void
vg_call_button_state_flags_changed (GtkWidget *widget, GtkStateFlags previous)
{
  GTK_WIDGET_CLASS (vg_call_button_parent_class)->state_flags_changed (widget, previous);
  if ((previous ^ gtk_widget_get_state_flags (widget)) & GTK_STATE_FLAG_INSENSITIVE)
    gtk_widget_queue_draw (widget);
}

static void
vg_call_button_class_init (VgCallButtonClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = vg_call_button_dispose;
  widget_class->measure = vg_call_button_measure;
  widget_class->size_allocate = vg_call_button_size_allocate;
  widget_class->snapshot = vg_call_button_snapshot;
  widget_class->state_flags_changed = vg_call_button_state_flags_changed;
  gtk_widget_class_set_css_name (widget_class, "vg-call-button");
  signals[CLICKED] = g_signal_new ("clicked", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                   G_TYPE_NONE, 0);
}

static void
vg_call_button_init (VgCallButton *self)
{
  GtkGesture *click = gtk_gesture_click_new ();

  self->view = VIEW;
  self->label_top = LABEL_TOP;
  self->scale = 1;
  self->icon_size = 24;
  self->glass = 0.2;
  self->press_scale = self->press_from = 1;
  self->label = gtk_widget_create_pango_layout (GTK_WIDGET (self), NULL);
  update_label_font (self);
  pango_layout_set_ellipsize (self->label, PANGO_ELLIPSIZE_END);
  pango_layout_set_alignment (self->label, PANGO_ALIGN_CENTER);
  gtk_gesture_single_set_button (GTK_GESTURE_SINGLE (click), 0);
  g_signal_connect (click, "pressed", G_CALLBACK (on_pressed), self);
  g_signal_connect (click, "released", G_CALLBACK (on_released), self);
  g_signal_connect (click, "stopped", G_CALLBACK (on_stopped), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (click));
}

GtkWidget *
vg_call_button_new (const char *icon_name, const char *label)
{
  VgCallButton *self = g_object_new (VG_TYPE_CALL_BUTTON, "accessible-role", GTK_ACCESSIBLE_ROLE_TOGGLE_BUTTON, NULL);

  vg_call_button_set_icon (self, icon_name);
  vg_call_button_set_label (self, label);
  gtk_accessible_update_state (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_STATE_PRESSED, GTK_ACCESSIBLE_TRISTATE_FALSE,
                               -1);
  return GTK_WIDGET (self);
}

GtkWidget *
vg_call_button_new_round (const char *icon_name, const char *label, const GdkRGBA *fill)
{
  VgCallButton *self = g_object_new (VG_TYPE_CALL_BUTTON, "accessible-role", GTK_ACCESSIBLE_ROLE_BUTTON, NULL);

  self->round = TRUE;
  self->fill = *fill;
  self->icon_size = 28;
  vg_call_button_set_icon (self, icon_name);
  vg_call_button_set_label (self, label);
  return GTK_WIDGET (self);
}

void
vg_call_button_set_checked (VgCallButton *self, gboolean checked)
{
  g_return_if_fail (VG_IS_CALL_BUTTON (self));
  if (self->checked == checked)
    return;
  self->checked = checked;
  gtk_accessible_update_state (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_STATE_PRESSED,
                               checked ? GTK_ACCESSIBLE_TRISTATE_TRUE : GTK_ACCESSIBLE_TRISTATE_FALSE, -1);
  /* grown only when it shows: a change made before the screen is up just shows */
  self->grow_start = gtk_widget_get_mapped (GTK_WIDGET (self)) ? g_get_monotonic_time () : 0;
  start_motion (self);
}

gboolean
vg_call_button_get_checked (VgCallButton *self)
{
  g_return_val_if_fail (VG_IS_CALL_BUTTON (self), FALSE);
  return self->checked;
}

void
vg_call_button_set_icon (VgCallButton *self, const char *icon_name)
{
  g_return_if_fail (VG_IS_CALL_BUTTON (self));
  if (g_strcmp0 (self->icon_name, icon_name) == 0)
    return;
  g_free (self->icon_name);
  self->icon_name = g_strdup (icon_name);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
vg_call_button_set_label (VgCallButton *self, const char *label)
{
  g_return_if_fail (VG_IS_CALL_BUTTON (self));
  if (g_strcmp0 (pango_layout_get_text (self->label), label) == 0)
    return;
  pango_layout_set_text (self->label, label, -1);
  gtk_accessible_update_property (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

void
vg_call_button_set_glass (VgCallButton *self, double alpha)
{
  g_return_if_fail (VG_IS_CALL_BUTTON (self));
  if (self->glass == alpha)
    return;
  self->glass = alpha;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
vg_call_button_set_answer_style (VgCallButton *self)
{
  g_return_if_fail (VG_IS_CALL_BUTTON (self));
  self->view = ANSWER_VIEW;
  self->label_top = ANSWER_LABEL;
  self->scale = ANSWER_SCALE;
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

void
vg_call_button_set_icon_turn (VgCallButton *self, double degrees)
{
  g_return_if_fail (VG_IS_CALL_BUTTON (self));
  self->turn = degrees;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
vg_call_button_set_icon_size (VgCallButton *self, double size)
{
  g_return_if_fail (VG_IS_CALL_BUTTON (self));
  self->icon_size = size;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
vg_call_button_set_pulse (VgCallButton *self, gboolean pulse)
{
  g_return_if_fail (VG_IS_CALL_BUTTON (self));
  if (self->pulse == pulse)
    return;
  self->pulse = pulse;
  self->pulse_start = g_get_monotonic_time ();
  start_motion (self);
}

void
vg_call_button_get_center (VgCallButton *self, double *x, double *y)
{
  g_return_if_fail (VG_IS_CALL_BUTTON (self));
  *x = gtk_widget_get_width (GTK_WIDGET (self)) / 2.0;
  *y = self->view / 2 * self->scale;
}
