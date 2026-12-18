/* pod-player-ui: see pod-player-ui.h */
#include "pod-player-ui.h"
#include "pod-actions.h"
#include "pod-parse.h"
#include "pod-player.h"
#include "pod-settings.h"
#include "pod-widgets.h"
#include "pod-window.h"

#include <glib/gi18n.h>
#include <math.h>
#include <string.h>
#include <vibeos.h>

/* how far a finger moves (dp) before a drag is a swipe one way or the other */
#define SLOP 10.0
/* the speeds the sheet goes between, and its step */
#define SPEED_MIN 0.5
#define SPEED_MAX 3.5
#define SPEED_STEP 0.05

/* ---- small things -------------------------------------------------------------------------------------------- */

static PodPlayer *
player (void)
{
  return pod_player_get_default ();
}

/* what a button is called, to a screen reader and as its tooltip */
static void
set_label (GtkWidget *widget, const char *label)
{
  gtk_widget_set_tooltip_text (widget, label);
  gtk_accessible_update_property (GTK_ACCESSIBLE (widget), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
}

static GtkWidget *
icon_button (const char *icon_name, const char *label)
{
  GtkWidget *button = vibeos_icon_button_new (icon_name);

  set_label (button, label);
  return button;
}

static void
set_class (GtkWidget *widget, const char *name, gboolean on)
{
  if (on)
    gtk_widget_add_css_class (widget, name);
  else
    gtk_widget_remove_css_class (widget, name);
}

static GtkWidget *
text_label (const char *css_class)
{
  GtkWidget *label = gtk_label_new (NULL);

  gtk_widget_add_css_class (label, css_class);
  return label;
}

/* a label's text, only when it differs: a position that ticks does not lay the label out again for nothing */
static void
label_set (GtkWidget *label, const char *text)
{
  if (g_strcmp0 (gtk_label_get_text (GTK_LABEL (label)), text))
    gtk_label_set_text (GTK_LABEL (label), text);
}

/* a button of text in a filled or tonal pill (the sheets' main actions) */
static GtkWidget *
pill_button (const char *label, const char *css_class)
{
  GtkWidget *button = vibeos_text_button_new (label);

  gtk_widget_add_css_class (button, "pod-player-pill");
  gtk_widget_add_css_class (button, css_class);
  return button;
}

static double
round_speed (double speed)
{
  return CLAMP (round (speed / SPEED_STEP) * SPEED_STEP, SPEED_MIN, SPEED_MAX);
}

/* "1.25x" */
static char *
format_speed (double speed)
{
  /* TRANSLATORS: a playback speed, as the player's button and the speed sheet show it: "1.25x" */
  return g_strdup_printf (_("%.2fx"), speed);
}

static char *
format_position (double ms)
{
  return pod_format_time ((gint64) ms);
}

/* the chapter playing; one loaded and not played yet, which the player has not placed, from where it would be */
static int
current_chapter (void)
{
  GPtrArray *chapters = pod_player_get_chapters (player ());
  int index = pod_player_get_chapter (player ());
  gint64 position;

  if (!chapters || index >= 0)
    return index;
  position = pod_player_get_position (player ());
  for (guint i = 0; i < chapters->len; i++)
    if (((PodChapter *) chapters->pdata[i])->start_ms <= position + 500)
      index = i;
  return index;
}

/* a drag's speed, from its last moves: px per second */
typedef struct {
  double t[8], v[8];
  int    n;
} Track;

static void
track_add (Track *track, GtkEventController *controller, double value)
{
  if (track->n == G_N_ELEMENTS (track->t))
    {
      memmove (track->t, track->t + 1, sizeof track->t - sizeof track->t[0]);
      memmove (track->v, track->v + 1, sizeof track->v - sizeof track->v[0]);
      track->n--;
    }
  track->t[track->n] = gtk_event_controller_get_current_event_time (controller);
  track->v[track->n] = value;
  track->n++;
}

static double
track_velocity (Track *track)
{
  int last = track->n - 1, first = last;

  if (track->n < 2)
    return 0;
  /* over the last 100 ms of moves, so that one late event does not decide it */
  while (first > 0 && track->t[last] - track->t[first - 1] <= 100)
    first--;
  if (first == last)
    first = last - 1;
  if (track->t[last] - track->t[first] <= 0)
    return 0;
  return (track->v[last] - track->v[first]) / (track->t[last] - track->t[first]) * 1000;
}

/* ---- PodSlider: the position (and the speed) as a track with a thumb ----------------------------------------- *
 *
 * Dragged, it shows the value it would go to over its thumb and emits "moved"; let go, "released" with the value.
 * The keys (Left, Right) emit "step" (-1 or 1). The owner sets its value as it changes: drawing it again is all a
 * tick costs. */

#define POD_TYPE_SLIDER (pod_slider_get_type ())
G_DECLARE_FINAL_TYPE (PodSlider, pod_slider, POD, SLIDER, GtkWidget)

typedef char *(*PodSliderFormat) (double value);

struct _PodSlider {
  GtkWidget       parent_instance;
  double          value, lower, upper, drag_value, drag_x;
  double          drawn;          /* the value last drawn */
  gboolean        dragging;
  PodSliderFormat format;
};

enum { SLIDER_MOVED, SLIDER_RELEASED, SLIDER_STEP, N_SLIDER_SIGNALS };
static guint slider_signals[N_SLIDER_SIGNALS];

G_DEFINE_FINAL_TYPE (PodSlider, pod_slider, GTK_TYPE_WIDGET)

/* the track's ends stand in from the widget's by the dragged thumb's radius */
#define SLIDER_PAD 10.0

static double
slider_value_at (PodSlider *self, double x)
{
  double span = gtk_widget_get_width (GTK_WIDGET (self)) - 2 * SLIDER_PAD;
  double f = span > 0 ? CLAMP ((x - SLIDER_PAD) / span, 0, 1) : 0;

  return self->lower + f * (self->upper - self->lower);
}

static void
fill_round (GtkSnapshot *snapshot, const graphene_rect_t *rect, float radius, const GdkRGBA *color)
{
  GskRoundedRect r;

  gsk_rounded_rect_init_from_rect (&r, rect, radius);
  gtk_snapshot_push_rounded_clip (snapshot, &r);
  gtk_snapshot_append_color (snapshot, color, rect);
  gtk_snapshot_pop (snapshot);
}

static void
pod_slider_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  PodSlider *self = POD_SLIDER (widget);
  float w = gtk_widget_get_width (widget), h = gtk_widget_get_height (widget);
  float x0 = SLIDER_PAD, span = w - 2 * SLIDER_PAD, y = h / 2;
  double v = self->dragging ? self->drag_value : self->value;
  float f;

  self->drawn = self->value;
  f = self->upper > self->lower ? CLAMP ((v - self->lower) / (self->upper - self->lower), 0, 1) : 0;
  float thumb = self->dragging ? 10 : 7;
  GdkRGBA track = vibeos_color (VIBEOS_SURFACE_CONTAINER_HIGHEST), fill = vibeos_color (VIBEOS_PRIMARY);

  if (span <= 0)
    return;
  fill_round (snapshot, &GRAPHENE_RECT_INIT (x0, y - 2, span, 4), 2, &track);
  if (self->upper <= self->lower)
    return;
  fill_round (snapshot, &GRAPHENE_RECT_INIT (x0, y - 2, span * f, 4), 2, &fill);
  fill_round (snapshot, &GRAPHENE_RECT_INIT (x0 + span * f - thumb, y - thumb, 2 * thumb, 2 * thumb), thumb, &fill);
  /* where it would go, over the thumb, while it is dragged */
  if (self->dragging && self->format)
    {
      g_autofree char *text = self->format (v);
      PangoLayout *layout = gtk_widget_create_pango_layout (widget, text);
      GdkRGBA bg = vibeos_color (VIBEOS_INVERSE_SURFACE), fg = vibeos_color (VIBEOS_INVERSE_ON_SURFACE);
      int lw, lh;
      float bw, bh, bx, by;

      pango_layout_get_pixel_size (layout, &lw, &lh);
      bw = lw + 20;
      bh = lh + 8;
      bx = CLAMP (x0 + span * f - bw / 2, 0, MAX (w - bw, 0));
      by = y - thumb - 6 - bh;
      fill_round (snapshot, &GRAPHENE_RECT_INIT (bx, by, bw, bh), bh / 2, &bg);
      gtk_snapshot_save (snapshot);
      gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (bx + 10, by + 4));
      gtk_snapshot_append_layout (snapshot, layout, &fg);
      gtk_snapshot_restore (snapshot);
      g_object_unref (layout);
    }
}

static void
pod_slider_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                    int *minimum_baseline, int *natural_baseline)
{
  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    {
      *minimum = 64;
      *natural = 240;
    }
  else
    *minimum = *natural = 40;
}

static void
slider_begin (GtkGestureDrag *drag, double x, double y, PodSlider *self)
{
  if (self->upper <= self->lower)
    {
      gtk_gesture_set_state (GTK_GESTURE (drag), GTK_EVENT_SEQUENCE_DENIED);
      return;
    }
  /* its own at once: neither the panes nor the swipe down take a drag that starts on it */
  gtk_gesture_set_state (GTK_GESTURE (drag), GTK_EVENT_SEQUENCE_CLAIMED);
  self->dragging = TRUE;
  self->drag_x = x;
  self->drag_value = slider_value_at (self, x);
  g_signal_emit (self, slider_signals[SLIDER_MOVED], 0, self->drag_value);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
slider_update (GtkGestureDrag *drag, double dx, double dy, PodSlider *self)
{
  if (!self->dragging)
    return;
  self->drag_value = slider_value_at (self, self->drag_x + dx);
  g_signal_emit (self, slider_signals[SLIDER_MOVED], 0, self->drag_value);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
slider_end (GtkGestureDrag *drag, double dx, double dy, PodSlider *self)
{
  if (!self->dragging)
    return;
  self->dragging = FALSE;
  self->value = self->drag_value;
  gtk_widget_queue_draw (GTK_WIDGET (self));
  g_signal_emit (self, slider_signals[SLIDER_RELEASED], 0, self->value);
}

static void
slider_cancel (GtkGesture *gesture, GdkEventSequence *sequence, PodSlider *self)
{
  slider_end (GTK_GESTURE_DRAG (gesture), 0, 0, self);
}

static gboolean
slider_key (GtkEventControllerKey *keys, guint keyval, guint keycode, GdkModifierType state, PodSlider *self)
{
  int step = 0;

  if (keyval == GDK_KEY_Left || keyval == GDK_KEY_KP_Left || keyval == GDK_KEY_Down || keyval == GDK_KEY_KP_Down)
    step = -1;
  else if (keyval == GDK_KEY_Right || keyval == GDK_KEY_KP_Right || keyval == GDK_KEY_Up || keyval == GDK_KEY_KP_Up)
    step = 1;
  if (!step || self->upper <= self->lower)
    return GDK_EVENT_PROPAGATE;
  g_signal_emit (self, slider_signals[SLIDER_STEP], 0, step);
  return GDK_EVENT_STOP;
}

static void
pod_slider_class_init (PodSliderClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  widget_class->snapshot = pod_slider_snapshot;
  widget_class->measure = pod_slider_measure;
  gtk_widget_class_set_css_name (widget_class, "podslider");
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_SLIDER);
  slider_signals[SLIDER_MOVED] = g_signal_new ("moved", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                               NULL, G_TYPE_NONE, 1, G_TYPE_DOUBLE);
  slider_signals[SLIDER_RELEASED] = g_signal_new ("released", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                                  NULL, NULL, G_TYPE_NONE, 1, G_TYPE_DOUBLE);
  slider_signals[SLIDER_STEP] = g_signal_new ("step", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                              NULL, G_TYPE_NONE, 1, G_TYPE_INT);
}

static void
pod_slider_init (PodSlider *self)
{
  GtkGesture *drag = gtk_gesture_drag_new ();
  GtkEventController *keys = gtk_event_controller_key_new ();

  gtk_widget_add_css_class (GTK_WIDGET (self), "pod-slider");
  gtk_widget_set_focusable (GTK_WIDGET (self), TRUE);
  g_signal_connect (drag, "drag-begin", G_CALLBACK (slider_begin), self);
  g_signal_connect (drag, "drag-update", G_CALLBACK (slider_update), self);
  g_signal_connect (drag, "drag-end", G_CALLBACK (slider_end), self);
  g_signal_connect (drag, "cancel", G_CALLBACK (slider_cancel), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (drag));
  g_signal_connect (keys, "key-pressed", G_CALLBACK (slider_key), self);
  gtk_widget_add_controller (GTK_WIDGET (self), keys);
}

static GtkWidget *
pod_slider_new (PodSliderFormat format)
{
  PodSlider *self = g_object_new (POD_TYPE_SLIDER, NULL);

  self->format = format;
  return GTK_WIDGET (self);
}

static void
pod_slider_set_range (PodSlider *self, double lower, double upper)
{
  if (self->lower == lower && self->upper == upper)
    return;
  self->lower = lower;
  self->upper = upper;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

/* the value shown (while it is dragged, kept for when it is let go) */
static void
pod_slider_set_value (PodSlider *self, double value)
{
  double span = gtk_widget_get_width (GTK_WIDGET (self)) - 2 * SLIDER_PAD;

  if (self->value == value)
    return;
  self->value = value;
  /* drawn again only when the thumb has moved, since it was last drawn, by a pixel's part that shows */
  if (!self->dragging && self->upper > self->lower
      && fabs (value - self->drawn) / (self->upper - self->lower) * span >= 0.25)
    gtk_widget_queue_draw (GTK_WIDGET (self));
}

/* ---- PodTickLabel: a time that changes every second, drawn again rather than laid out again ---------------------- *
 *
 * As wide as its text with every digit a 0 (its figures tabular), so that "9:41" becoming "9:42" only draws: it is
 * laid out again only when the shape of its text changes ("9:59" to "10:00"). Its font and colour are its CSS's. */

#define POD_TYPE_TICK_LABEL (pod_tick_label_get_type ())
G_DECLARE_FINAL_TYPE (PodTickLabel, pod_tick_label, POD, TICK_LABEL, GtkWidget)

struct _PodTickLabel {
  GtkWidget parent_instance;
  char     *text, *shape;
  float     xalign;
};

G_DEFINE_FINAL_TYPE (PodTickLabel, pod_tick_label, GTK_TYPE_WIDGET)

static PangoLayout *
tick_layout (PodTickLabel *self, const char *text)
{
  PangoLayout *layout = gtk_widget_create_pango_layout (GTK_WIDGET (self), text);
  PangoAttrList *attrs = pango_attr_list_new ();

  pango_attr_list_insert (attrs, pango_attr_font_features_new ("tnum=1"));
  pango_layout_set_attributes (layout, attrs);
  pango_attr_list_unref (attrs);
  return layout;
}

static void
pod_tick_label_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                        int *minimum_baseline, int *natural_baseline)
{
  PodTickLabel *self = POD_TICK_LABEL (widget);
  PangoLayout *layout = tick_layout (self, self->shape ? self->shape : "0");
  int w, h;

  pango_layout_get_pixel_size (layout, &w, &h);
  *minimum = *natural = orientation == GTK_ORIENTATION_HORIZONTAL ? (self->shape ? w : 0) : h;
  g_object_unref (layout);
}

static void
pod_tick_label_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  PodTickLabel *self = POD_TICK_LABEL (widget);
  PangoLayout *layout;
  GdkRGBA color;
  int w, h;

  if (!self->text || !*self->text)
    return;
  layout = tick_layout (self, self->text);
  pango_layout_get_pixel_size (layout, &w, &h);
  gtk_widget_get_color (widget, &color);
  gtk_snapshot_save (snapshot);
  gtk_snapshot_translate (snapshot,
                          &GRAPHENE_POINT_INIT (round ((gtk_widget_get_width (widget) - w) * self->xalign),
                                                round ((gtk_widget_get_height (widget) - h) / 2.0)));
  gtk_snapshot_append_layout (snapshot, layout, &color);
  gtk_snapshot_restore (snapshot);
  g_object_unref (layout);
}

static void
pod_tick_label_finalize (GObject *object)
{
  PodTickLabel *self = POD_TICK_LABEL (object);

  g_free (self->text);
  g_free (self->shape);
  G_OBJECT_CLASS (pod_tick_label_parent_class)->finalize (object);
}

static void
pod_tick_label_class_init (PodTickLabelClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->finalize = pod_tick_label_finalize;
  widget_class->measure = pod_tick_label_measure;
  widget_class->snapshot = pod_tick_label_snapshot;
  gtk_widget_class_set_css_name (widget_class, "podticklabel");
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_LABEL);
}

static void
pod_tick_label_init (PodTickLabel *self)
{
}

static GtkWidget *
pod_tick_label_new (const char *css_class, float xalign)
{
  PodTickLabel *self = g_object_new (POD_TYPE_TICK_LABEL, NULL);

  gtk_widget_add_css_class (GTK_WIDGET (self), css_class);
  self->xalign = xalign;
  return GTK_WIDGET (self);
}

static void
pod_tick_label_set_text (PodTickLabel *self, const char *text)
{
  g_autofree char *shape = NULL;

  if (!g_strcmp0 (self->text, text))
    return;
  g_free (self->text);
  self->text = g_strdup (text);
  shape = g_strdup (text);
  for (char *p = shape; *p; p++)
    if (g_ascii_isdigit (*p))
      *p = '0';
  if (g_strcmp0 (shape, self->shape))
    {
      g_free (self->shape);
      self->shape = g_steal_pointer (&shape);
      gtk_widget_queue_resize (GTK_WIDGET (self));
    }
  gtk_widget_queue_draw (GTK_WIDGET (self));
  gtk_accessible_update_property (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_PROPERTY_LABEL, text, -1);
}

/* ---- PodFit: its child (a cover) as the largest square that fits, centred --------------------------------------- */

#define POD_TYPE_FIT (pod_fit_get_type ())
G_DECLARE_FINAL_TYPE (PodFit, pod_fit, POD, FIT, GtkWidget)

struct _PodFit {
  GtkWidget  parent_instance;
  GtkWidget *child;
};

G_DEFINE_FINAL_TYPE (PodFit, pod_fit, GTK_TYPE_WIDGET)

static GtkSizeRequestMode
pod_fit_get_request_mode (GtkWidget *widget)
{
  return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH;
}

static void
pod_fit_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                 int *minimum_baseline, int *natural_baseline)
{
  /* small at least, so that a short window shrinks the cover rather than the controls; square when it can be */
  *minimum = 48;
  *natural = orientation == GTK_ORIENTATION_VERTICAL && for_size > 0 ? for_size : 320;
}

static void
pod_fit_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  PodFit *self = POD_FIT (widget);
  int side = MIN (width, height), min;

  if (!self->child)
    return;
  gtk_widget_measure (self->child, GTK_ORIENTATION_HORIZONTAL, -1, &min, NULL, NULL, NULL);
  side = MAX (side, min);
  gtk_widget_measure (self->child, GTK_ORIENTATION_VERTICAL, side, &min, NULL, NULL, NULL);
  gtk_widget_allocate (self->child, side, MAX (side, min), -1,
                       gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT ((width - side) / 2, (height - side) / 2)));
}

static void
pod_fit_dispose (GObject *object)
{
  PodFit *self = POD_FIT (object);

  g_clear_pointer (&self->child, gtk_widget_unparent);
  G_OBJECT_CLASS (pod_fit_parent_class)->dispose (object);
}

static void
pod_fit_class_init (PodFitClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = pod_fit_dispose;
  widget_class->get_request_mode = pod_fit_get_request_mode;
  widget_class->measure = pod_fit_measure;
  widget_class->size_allocate = pod_fit_size_allocate;
}

static void
pod_fit_init (PodFit *self)
{
}

static GtkWidget *
pod_fit_new (GtkWidget *child)
{
  PodFit *self = g_object_new (POD_TYPE_FIT, NULL);

  self->child = child;
  gtk_widget_set_parent (child, GTK_WIDGET (self));
  return GTK_WIDGET (self);
}

/* ---- PodPager: panes side by side, one shown, swiped between ------------------------------------------------- *
 *
 * A sideways drag past the slop takes the touch (a scroll view in a pane gives up the ones that go sideways, and
 * this one the ones that go up or down); let go, it settles on the nearest pane, or the next one when flung. The
 * panes past `count` are left out (the chapters, for an episode that has none). */

#define POD_TYPE_PAGER (pod_pager_get_type ())
G_DECLARE_FINAL_TYPE (PodPager, pod_pager, POD, PAGER, GtkWidget)

#define PAGER_PANES 3

struct _PodPager {
  GtkWidget   parent_instance;
  GtkWidget  *panes[PAGER_PANES];
  int         n, count, page;
  double      offset, drag_offset;
  gboolean    dragging;
  Track       track;
  VibeosAnim *anim;
};

enum { PAGER_PAGE_CHANGED, N_PAGER_SIGNALS };
static guint pager_signals[N_PAGER_SIGNALS];

G_DEFINE_FINAL_TYPE (PodPager, pod_pager, GTK_TYPE_WIDGET)

static void
pod_pager_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                   int *minimum_baseline, int *natural_baseline)
{
  PodPager *self = POD_PAGER (widget);

  *minimum = *natural = 0;
  /* all of them, so that its size does not change with the pane shown */
  for (int i = 0; i < self->n; i++)
    {
      int min, nat;

      gtk_widget_measure (self->panes[i], orientation, for_size, &min, &nat, NULL, NULL);
      *minimum = MAX (*minimum, min);
      *natural = MAX (*natural, nat);
    }
}

static void
pod_pager_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  PodPager *self = POD_PAGER (widget);

  for (int i = 0; i < self->n; i++)
    {
      int min_w, min_h;

      gtk_widget_measure (self->panes[i], GTK_ORIENTATION_HORIZONTAL, -1, &min_w, NULL, NULL, NULL);
      gtk_widget_measure (self->panes[i], GTK_ORIENTATION_VERTICAL, MAX (width, min_w), &min_h, NULL, NULL, NULL);
      gtk_widget_allocate (self->panes[i], MAX (width, min_w), MAX (height, min_h), -1,
                           gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (round ((i - self->offset) * width),
                                                                                0)));
    }
}

static void
pod_pager_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  PodPager *self = POD_PAGER (widget);

  /* only what shows: the panes beside it are drawn only while it moves */
  for (int i = 0; i < self->count; i++)
    if (fabs (i - self->offset) < 1)
      gtk_widget_snapshot_child (widget, self->panes[i], snapshot);
}

static void
on_pager_anim (VibeosAnim *anim, double value, gpointer data)
{
  PodPager *self = data;

  self->offset = value;
  gtk_widget_queue_allocate (GTK_WIDGET (self));
}

static void
pod_pager_set_page (PodPager *self, int page, gboolean animate)
{
  page = CLAMP (page, 0, MAX (self->count - 1, 0));
  if (page != self->page)
    {
      self->page = page;
      g_signal_emit (self, pager_signals[PAGER_PAGE_CHANGED], 0);
    }
  if (animate && gtk_widget_get_mapped (GTK_WIDGET (self)))
    vibeos_anim_start (self->anim, self->offset, page, 280, 0, SPONGY_FAST_OUT_SLOW_IN);
  else
    {
      vibeos_anim_stop (self->anim);
      self->offset = page;
      gtk_widget_queue_allocate (GTK_WIDGET (self));
    }
}

static void
pod_pager_set_count (PodPager *self, int count)
{
  count = CLAMP (count, 1, self->n);
  if (count == self->count)
    return;
  self->count = count;
  if (self->page >= count)
    pod_pager_set_page (self, count - 1, FALSE);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
pager_begin (GtkGestureDrag *drag, double x, double y, PodPager *self)
{
  self->dragging = FALSE;
  self->track.n = 0;
}

static void
pager_update (GtkGestureDrag *drag, double dx, double dy, PodPager *self)
{
  double width = gtk_widget_get_width (GTK_WIDGET (self)), last = self->count - 1, o;

  if (!self->dragging)
    {
      if (fabs (dx) > SLOP && fabs (dx) > fabs (dy) && self->count > 1)
        {
          if (!gtk_gesture_set_state (GTK_GESTURE (drag), GTK_EVENT_SEQUENCE_CLAIMED))
            return;
          self->dragging = TRUE;
          /* caught as it settles: from where it is */
          vibeos_anim_stop (self->anim);
          self->drag_offset = self->offset + dx / MAX (width, 1);
        }
      else
        {
          if (fabs (dy) > SLOP)
            gtk_gesture_set_state (GTK_GESTURE (drag), GTK_EVENT_SEQUENCE_DENIED);
          return;
        }
    }
  o = self->drag_offset - dx / MAX (width, 1);
  /* past either end it gives, a quarter as far */
  if (o < 0)
    o *= 0.25;
  else if (o > last)
    o = last + (o - last) * 0.25;
  self->offset = o;
  track_add (&self->track, GTK_EVENT_CONTROLLER (drag), dx);
  gtk_widget_queue_allocate (GTK_WIDGET (self));
}

static void
pager_end (GtkGestureDrag *drag, double dx, double dy, PodPager *self)
{
  double velocity;
  int from, target;

  if (!self->dragging)
    return;
  self->dragging = FALSE;
  velocity = track_velocity (&self->track);
  from = (int) round (self->drag_offset);
  /* flung: the next pane that way; let go: the nearest */
  if (velocity < -300)
    target = from + 1;
  else if (velocity > 300)
    target = from - 1;
  else
    target = (int) round (self->offset);
  pod_pager_set_page (self, target, TRUE);
}

static void
pager_cancel (GtkGesture *gesture, GdkEventSequence *sequence, PodPager *self)
{
  if (!self->dragging)
    return;
  self->dragging = FALSE;
  pod_pager_set_page (self, (int) round (self->offset), TRUE);
}

static void
pod_pager_dispose (GObject *object)
{
  PodPager *self = POD_PAGER (object);

  g_clear_pointer (&self->anim, vibeos_anim_free);
  for (int i = 0; i < self->n; i++)
    g_clear_pointer (&self->panes[i], gtk_widget_unparent);
  self->n = 0;
  G_OBJECT_CLASS (pod_pager_parent_class)->dispose (object);
}

static void
pod_pager_class_init (PodPagerClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = pod_pager_dispose;
  widget_class->measure = pod_pager_measure;
  widget_class->size_allocate = pod_pager_size_allocate;
  widget_class->snapshot = pod_pager_snapshot;
  gtk_widget_class_set_css_name (widget_class, "podpager");
  pager_signals[PAGER_PAGE_CHANGED] = g_signal_new ("page-changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST,
                                                    0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void
pod_pager_init (PodPager *self)
{
  GtkGesture *drag = gtk_gesture_drag_new ();

  /* what is beside the pane shown neither shows nor takes a touch */
  gtk_widget_set_overflow (GTK_WIDGET (self), GTK_OVERFLOW_HIDDEN);
  self->anim = vibeos_anim_new (GTK_WIDGET (self), on_pager_anim, self);
  g_signal_connect (drag, "drag-begin", G_CALLBACK (pager_begin), self);
  g_signal_connect (drag, "drag-update", G_CALLBACK (pager_update), self);
  g_signal_connect (drag, "drag-end", G_CALLBACK (pager_end), self);
  g_signal_connect (drag, "cancel", G_CALLBACK (pager_cancel), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (drag));
}

static void
pod_pager_append (PodPager *self, GtkWidget *pane)
{
  g_return_if_fail (self->n < PAGER_PANES);
  self->panes[self->n++] = pane;
  gtk_widget_set_parent (pane, GTK_WIDGET (self));
  self->count = self->n;
}

/* ---- the mini player ----------------------------------------------------------------------------------------- */

struct _PodMiniPlayer {
  GtkWidget   parent_instance;
  GtkWidget  *press, *cover, *title, *podcast, *play;
  PodEpisode *episode;
  gulong      changed_id;
  double      fraction, drawn;   /* how far it is, and how far it was last drawn */
  gboolean    swiping;
};

enum { MINI_OPEN, N_MINI_SIGNALS };
static guint mini_signals[N_MINI_SIGNALS];

G_DEFINE_FINAL_TYPE (PodMiniPlayer, pod_mini_player, GTK_TYPE_WIDGET)

static void
mini_update_texts (PodMiniPlayer *self)
{
  PodEpisode *e = self->episode;
  g_autofree char *described = NULL;

  if (!e)
    return;
  label_set (self->title, e->title ? e->title : "");
  label_set (self->podcast, e->feed_title ? e->feed_title : "");
  pod_cover_set (POD_COVER (self->cover), pod_episode_get_image (e), e->feed_title);
  described = g_strdup_printf ("%s, %s", e->title ? e->title : "", e->feed_title ? e->feed_title : "");
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->press), GTK_ACCESSIBLE_PROPERTY_LABEL, described,
                                  GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, _("Opens the player"), -1);
}

static void
mini_update_position (PodMiniPlayer *self, gint64 position)
{
  gint64 duration = pod_player_get_duration (player ());
  double fraction = duration > 0 ? CLAMP ((double) position / duration, 0, 1) : 0;

  /* drawn again only when the line has grown, since it was last drawn, by a part of a pixel that shows */
  self->fraction = fraction;
  if (fabs (fraction - self->drawn) * gtk_widget_get_width (GTK_WIDGET (self)) >= 0.25)
    gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
mini_update_state (PodMiniPlayer *self)
{
  gboolean playing = pod_player_is_playing (player ());

  vibeos_fab_set_icon (VIBEOS_PRESSABLE (self->play), playing ? "pod-pause-symbolic" : "pod-play-symbolic");
  set_label (self->play, playing ? _("Pause") : _("Play"));
}

static void
on_mini_episode_changed (PodEpisode *episode, PodMiniPlayer *self)
{
  mini_update_texts (self);
}

static void
mini_update_episode (PodMiniPlayer *self)
{
  PodEpisode *e = pod_player_get_episode (player ());

  if (e != self->episode)
    {
      if (self->episode)
        g_signal_handler_disconnect (self->episode, self->changed_id);
      self->changed_id = 0;
      g_set_object (&self->episode, e);
      if (e)
        self->changed_id = g_signal_connect (e, "changed", G_CALLBACK (on_mini_episode_changed), self);
    }
  gtk_widget_set_visible (GTK_WIDGET (self), e != NULL);
  mini_update_texts (self);
  mini_update_state (self);
  mini_update_position (self, pod_player_get_position (player ()));
}

static void
on_mini_position (PodPlayer *p, gint64 position, PodMiniPlayer *self)
{
  mini_update_position (self, position);
}

static void
on_mini_play (GtkWidget *button, PodMiniPlayer *self)
{
  pod_player_toggle (player ());
}

static void
on_mini_clicked (GtkWidget *press, PodMiniPlayer *self)
{
  g_signal_emit (self, mini_signals[MINI_OPEN], 0);
}

static void
mini_drag_begin (GtkGestureDrag *drag, double x, double y, PodMiniPlayer *self)
{
  self->swiping = FALSE;
}

static void
mini_drag_update (GtkGestureDrag *drag, double dx, double dy, PodMiniPlayer *self)
{
  if (self->swiping)
    return;
  /* up: the player; sideways or down: not this one's */
  if (dy < -SLOP && fabs (dy) > fabs (dx))
    self->swiping = gtk_gesture_set_state (GTK_GESTURE (drag), GTK_EVENT_SEQUENCE_CLAIMED);
  else if (fabs (dx) > SLOP || dy > SLOP)
    gtk_gesture_set_state (GTK_GESTURE (drag), GTK_EVENT_SEQUENCE_DENIED);
}

static void
mini_drag_end (GtkGestureDrag *drag, double dx, double dy, PodMiniPlayer *self)
{
  if (self->swiping && dy < -2 * SLOP)
    g_signal_emit (self, mini_signals[MINI_OPEN], 0);
  self->swiping = FALSE;
}

static void
pod_mini_player_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  PodMiniPlayer *self = POD_MINI_PLAYER (widget);
  float w = gtk_widget_get_width (widget);
  GdkRGBA track = vibeos_color (VIBEOS_SURFACE_CONTAINER_HIGHEST), fill = vibeos_color (VIBEOS_PRIMARY);

  self->drawn = self->fraction;
  GTK_WIDGET_CLASS (pod_mini_player_parent_class)->snapshot (widget, snapshot);
  /* how far it is, a line along the top edge */
  gtk_snapshot_append_color (snapshot, &track, &GRAPHENE_RECT_INIT (0, 0, w, 2));
  gtk_snapshot_append_color (snapshot, &fill, &GRAPHENE_RECT_INIT (0, 0, w * self->fraction, 2));
}

static void
pod_mini_player_dispose (GObject *object)
{
  PodMiniPlayer *self = POD_MINI_PLAYER (object);

  g_signal_handlers_disconnect_by_data (player (), self);
  if (self->episode)
    g_signal_handler_disconnect (self->episode, self->changed_id);
  self->changed_id = 0;
  g_clear_object (&self->episode);
  g_clear_pointer (&self->press, gtk_widget_unparent);
  G_OBJECT_CLASS (pod_mini_player_parent_class)->dispose (object);
}

static void
pod_mini_player_class_init (PodMiniPlayerClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = pod_mini_player_dispose;
  widget_class->snapshot = pod_mini_player_snapshot;
  gtk_widget_class_set_layout_manager_type (widget_class, GTK_TYPE_BIN_LAYOUT);
  gtk_widget_class_set_css_name (widget_class, "podminiplayer");
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_GROUP);
  mini_signals[MINI_OPEN] = g_signal_new ("open", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                          G_TYPE_NONE, 0);
}

static void
pod_mini_player_init (PodMiniPlayer *self)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12), *text = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  GtkGesture *drag = gtk_gesture_drag_new ();

  gtk_widget_add_css_class (GTK_WIDGET (self), "pod-mini-player");
  self->cover = pod_cover_new (48);
  pod_cover_set_radius (POD_COVER (self->cover), 6);
  gtk_widget_set_valign (self->cover, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (box), self->cover);
  self->title = text_label ("pod-mini-title");
  self->podcast = text_label ("pod-mini-podcast");
  /* one line each, ellipsized: nothing in the bar moves as it plays */
  gtk_label_set_ellipsize (GTK_LABEL (self->title), PANGO_ELLIPSIZE_END);
  gtk_label_set_ellipsize (GTK_LABEL (self->podcast), PANGO_ELLIPSIZE_END);
  gtk_label_set_single_line_mode (GTK_LABEL (self->title), TRUE);
  gtk_label_set_single_line_mode (GTK_LABEL (self->podcast), TRUE);
  gtk_label_set_xalign (GTK_LABEL (self->title), 0);
  gtk_label_set_xalign (GTK_LABEL (self->podcast), 0);
  gtk_box_append (GTK_BOX (text), self->title);
  gtk_box_append (GTK_BOX (text), self->podcast);
  gtk_widget_set_hexpand (text, TRUE);
  gtk_widget_set_valign (text, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (box), text);
  self->play = icon_button ("pod-play-symbolic", _("Play"));
  gtk_widget_add_css_class (self->play, "pod-mini-play");
  gtk_widget_set_valign (self->play, GTK_ALIGN_CENTER);
  g_signal_connect (self->play, "clicked", G_CALLBACK (on_mini_play), self);
  gtk_box_append (GTK_BOX (box), self->play);
  gtk_widget_add_css_class (box, "pod-mini-box");

  self->press = vibeos_pressable_new (box);
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (self->press), VIBEOS_RIPPLE_BOUNDED, 0);
  g_signal_connect (self->press, "clicked", G_CALLBACK (on_mini_clicked), self);
  gtk_widget_set_parent (self->press, GTK_WIDGET (self));

  g_signal_connect (drag, "drag-begin", G_CALLBACK (mini_drag_begin), self);
  g_signal_connect (drag, "drag-update", G_CALLBACK (mini_drag_update), self);
  g_signal_connect (drag, "drag-end", G_CALLBACK (mini_drag_end), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (drag));

  g_signal_connect_swapped (player (), "episode-changed", G_CALLBACK (mini_update_episode), self);
  g_signal_connect_swapped (player (), "state-changed", G_CALLBACK (mini_update_state), self);
  g_signal_connect (player (), "position", G_CALLBACK (on_mini_position), self);
  mini_update_episode (self);
}

GtkWidget *
pod_mini_player_new (void)
{
  return g_object_new (POD_TYPE_MINI_PLAYER, NULL);
}

/* ---- the full player ------------------------------------------------------------------------------------------ */

enum { PANE_COVER, PANE_NOTES, PANE_CHAPTERS };

struct _PodFullPlayer {
  GtkWidget     parent_instance;
  /* everything, sliding up and down over the window */
  GtkWidget    *surface, *snackbar;
  GtkWidget    *sleep_button, *chapters_button, *more_button;
  GtkWidget    *clamp, *body, *pane_column, *controls_clamp, *controls;
  GtkWidget    *pager, *dots, *dot[PAGER_PANES];
  /* the cover pane, and what is under it upright (beside it, turned) */
  GtkWidget    *cover_pane, *fit, *cover, *info, *title, *podcast, *chapter_row, *chapter_label, *chapter_prev;
  GtkWidget    *chapter_next;
  GtkWidget    *notes_title, *notes_meta, *notes;
  GtkWidget    *chapters_box;
  GPtrArray    *chapter_rows;
  guint         chapters_hash;
  /* the controls */
  GtkWidget    *slider, *position_label, *right_label, *right_press;
  GtkWidget    *speed_button, *speed_label, *rewind_button, *rewind_label, *play_button, *play_image;
  GtkWidget    *forward_button, *forward_label, *skip_button;

  PodEpisode   *episode;
  gulong        episode_changed_id;
  gint64        shown_second;     /* the position's second the labels show */
  gint64        notes_loaded;     /* the episode whose notes were asked of the store */
  gboolean      open, laid_out, landscape, tablet;
  VibeosLayout *layout;

  /* how far down it has slid: 0 in place, 1 gone */
  double        slide, drag_slide;
  gboolean      dragging;
  Track         track;
  VibeosAnim   *slide_anim;

  /* the sheet open over it (speed or sleep timer), weak */
  GtkWidget    *sheet;
};

enum { FULL_CLOSE, N_FULL_SIGNALS };
static guint full_signals[N_FULL_SIGNALS];

G_DEFINE_FINAL_TYPE (PodFullPlayer, pod_full_player, GTK_TYPE_WIDGET)

/* time left rather than the whole length on the right; the original's tap on it changes it for every episode, and
 * it is kept (player-time-left) */
static int show_left = -1;

static void open_speed (PodFullPlayer *self);
static void open_sleep (PodFullPlayer *self);

/* ---- what it shows ---- */

static void
update_cover (PodFullPlayer *self)
{
  GPtrArray *chapters = pod_player_get_chapters (player ());
  int index = current_chapter ();
  const char *image = NULL;

  if (!self->episode)
    return;
  /* the chapter's own picture while it plays */
  if (chapters && index >= 0 && index < (int) chapters->len)
    image = ((PodChapter *) chapters->pdata[index])->image;
  pod_cover_set (POD_COVER (self->cover), image && *image ? image : pod_episode_get_image (self->episode),
                 self->episode->feed_title);
}

static void
update_texts (PodFullPlayer *self)
{
  PodEpisode *e = self->episode;
  g_autofree char *notes = NULL, *date = NULL, *length = NULL, *meta = NULL;

  if (!e)
    return;
  label_set (self->title, e->title ? e->title : "");
  label_set (self->podcast, e->feed_title ? e->feed_title : "");
  label_set (self->notes_title, e->title ? e->title : "");
  date = pod_format_date (e->pub_date);
  length = pod_format_duration (e->duration_ms);
  meta = *date && *length ? g_strdup_printf ("%s · %s", date, length) : g_strdup (*date ? date : length);
  label_set (self->notes_meta, meta);
  /* the lists load an episode without its notes: the store fills them in on the same episode, once */
  if (!e->description && self->notes_loaded != e->id)
    {
      PodEpisode *whole = pod_store_episode (pod_store_get_default (), e->id);

      g_clear_object (&whole);
      self->notes_loaded = e->id;
    }
  notes = pod_html_to_markup (e->description, TRUE);
  if (*notes)
    {
      pod_text_set_markup (GTK_LABEL (self->notes), notes);
      gtk_widget_remove_css_class (self->notes, "pod-caption");
    }
  else
    {
      g_autofree char *none = g_markup_escape_text (_("This episode has no show notes."), -1);

      pod_text_set_markup (GTK_LABEL (self->notes), none);
      gtk_widget_add_css_class (self->notes, "pod-caption");
    }
  update_cover (self);
}

static void
update_times (PodFullPlayer *self, gint64 position)
{
  gint64 duration = pod_player_get_duration (player ());
  PodSlider *slider = POD_SLIDER (self->slider);
  g_autofree char *played = NULL, *right = NULL, *value = NULL, *whole = NULL;

  pod_slider_set_range (slider, 0, MAX (duration, 0));
  if (!slider->dragging)
    pod_slider_set_value (slider, position);
  /* the labels only change with the second */
  if (position / 1000 == self->shown_second && !slider->dragging)
    return;
  self->shown_second = position / 1000;
  played = pod_format_time (slider->dragging ? slider->drag_value : position);
  whole = duration > 0 ? pod_format_time (duration) : g_strdup ("--:--");
  if (duration <= 0)
    right = g_strdup (whole);
  else if (show_left)
    {
      g_autofree char *left = pod_format_time (MAX (duration - position, 0));

      /* TRANSLATORS: the time left of an episode, under the player's slider: "−12:34" */
      right = g_strdup_printf (_("−%s"), left);
    }
  else
    right = g_strdup (whole);
  pod_tick_label_set_text (POD_TICK_LABEL (self->position_label), played);
  pod_tick_label_set_text (POD_TICK_LABEL (self->right_label), right);
  /* TRANSLATORS: the position slider's value to a screen reader: "12:34 of 45:00" */
  value = g_strdup_printf (_("%s of %s"), played, whole);
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->slider), GTK_ACCESSIBLE_PROPERTY_VALUE_MIN, 0.0,
                                  GTK_ACCESSIBLE_PROPERTY_VALUE_MAX, MAX (duration, 0) / 1000.0,
                                  GTK_ACCESSIBLE_PROPERTY_VALUE_NOW, position / 1000.0,
                                  GTK_ACCESSIBLE_PROPERTY_VALUE_TEXT, value, -1);
}

static void
update_state (PodFullPlayer *self)
{
  gboolean playing = pod_player_is_playing (player ());
  g_autofree char *speed = format_speed (pod_player_get_speed (player ()));
  g_autofree char *speed_label = NULL;

  gtk_image_set_from_icon_name (GTK_IMAGE (self->play_image), playing ? "pod-pause-symbolic" : "pod-play-symbolic");
  set_label (self->play_button, playing ? _("Pause") : _("Play"));
  label_set (self->speed_label, speed);
  /* TRANSLATORS: the speed button, to a screen reader: "Playback speed, 1.25x" */
  speed_label = g_strdup_printf (_("Playback speed, %s"), speed);
  set_label (self->speed_button, speed_label);
}

static void
update_skips (PodFullPlayer *self)
{
  guint back = g_settings_get_uint (pod_settings (), "skip-back");
  guint forward = g_settings_get_uint (pod_settings (), "skip-forward");
  g_autofree char *back_n = g_strdup_printf ("%u", back), *forward_n = g_strdup_printf ("%u", forward);
  g_autofree char *back_label = g_strdup_printf (ngettext ("Back %u second", "Back %u seconds", back), back);
  g_autofree char *forward_label = g_strdup_printf (ngettext ("Forward %u second", "Forward %u seconds", forward),
                                                    forward);

  label_set (self->rewind_label, back_n);
  label_set (self->forward_label, forward_n);
  set_label (self->rewind_button, back_label);
  set_label (self->forward_button, forward_label);
}

static void
update_sleep (PodFullPlayer *self)
{
  PodPlayer *p = player ();
  gboolean on = pod_player_sleep_active (p);

  set_class (self->sleep_button, "pod-active", on);
  if (!on)
    set_label (self->sleep_button, _("Sleep timer"));
  else if (pod_player_sleep_left (p) <= 0)
    set_label (self->sleep_button, _("Sleep timer: at the end of this episode"));
  else
    {
      g_autofree char *left = pod_format_duration (pod_player_sleep_left (p));
      /* TRANSLATORS: the sleep timer's button while it runs: "Sleep timer: 14 min left" */
      g_autofree char *text = g_strdup_printf (_("Sleep timer: %s left"), left);

      set_label (self->sleep_button, text);
    }
}

static void
on_chapter_clicked (GtkWidget *row, PodFullPlayer *self)
{
  int index = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (row), "pod-chapter"));

  pod_player_seek_chapter (player (), index);
  if (!pod_player_is_playing (player ()))
    pod_player_play (player ());
}

static GtkWidget *
chapter_row_new (PodFullPlayer *self, PodChapter *chapter, gint64 end_ms, int index, gboolean pictures)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 16), *text = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  GtkWidget *title = text_label ("pod-chapter-title"), *meta = text_label ("pod-chapter-meta"), *row;
  g_autofree char *start = pod_format_time (chapter->start_ms), *length = NULL, *line = NULL;

  /* when some chapters have a picture, each row has one (the episode's for the others), the titles in line */
  if (pictures)
    {
      GtkWidget *cover = pod_cover_new (48);
      gboolean own = chapter->image && *chapter->image;

      pod_cover_set_radius (POD_COVER (cover), 6);
      pod_cover_set (POD_COVER (cover), own ? chapter->image : pod_episode_get_image (self->episode),
                     own ? chapter->title : self->episode->feed_title);
      gtk_widget_set_valign (cover, GTK_ALIGN_CENTER);
      gtk_box_append (GTK_BOX (box), cover);
    }
  gtk_label_set_text (GTK_LABEL (title), chapter->title && *chapter->title ? chapter->title : _("Chapter"));
  gtk_label_set_wrap (GTK_LABEL (title), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (title), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_lines (GTK_LABEL (title), 2);
  gtk_label_set_ellipsize (GTK_LABEL (title), PANGO_ELLIPSIZE_END);
  gtk_label_set_xalign (GTK_LABEL (title), 0);
  length = end_ms > chapter->start_ms ? pod_format_duration (end_ms - chapter->start_ms) : g_strdup ("");
  line = *length ? g_strdup_printf ("%s · %s", start, length) : g_strdup (start);
  gtk_label_set_text (GTK_LABEL (meta), line);
  gtk_label_set_xalign (GTK_LABEL (meta), 0);
  gtk_box_append (GTK_BOX (text), title);
  gtk_box_append (GTK_BOX (text), meta);
  gtk_widget_set_hexpand (text, TRUE);
  gtk_widget_set_valign (text, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (box), text);
  row = vibeos_pressable_new (box);
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (row), VIBEOS_RIPPLE_BOUNDED, 0);
  gtk_widget_add_css_class (row, "pod-chapter-row");
  g_object_set_data (G_OBJECT (row), "pod-chapter", GINT_TO_POINTER (index));
  {
    /* TRANSLATORS: a chapter to a screen reader: its title, then where it starts: "The question, at 2:15" */
    g_autofree char *described = g_strdup_printf (_("%s, at %s"), gtk_label_get_text (GTK_LABEL (title)), start);

    gtk_accessible_update_property (GTK_ACCESSIBLE (row), GTK_ACCESSIBLE_PROPERTY_LABEL, described, -1);
  }
  g_signal_connect (row, "clicked", G_CALLBACK (on_chapter_clicked), self);
  return row;
}

static guint
chapters_hash (GPtrArray *chapters)
{
  guint hash = 17;

  for (guint i = 0; chapters && i < chapters->len; i++)
    {
      PodChapter *c = chapters->pdata[i];

      hash = hash * 31 + (guint) c->start_ms;
      hash = hash * 31 + g_str_hash (c->title ? c->title : "");
      hash = hash * 31 + g_str_hash (c->image ? c->image : "");
    }
  return chapters ? hash : 0;
}

static void
update_chapters (PodFullPlayer *self)
{
  GPtrArray *chapters = pod_player_get_chapters (player ());
  /* another episode's rows show its picture */
  guint hash = chapters_hash (chapters) ^ (self->episode ? (guint) self->episode->id * 2654435761u : 0);
  int index = current_chapter (), n = chapters ? (int) chapters->len : 0;

  /* a list of its own for new chapters; the one playing only marked for a chapter that changed */
  if (hash != self->chapters_hash)
    {
      GtkWidget *child;
      gboolean pictures = FALSE;

      for (int i = 0; i < n; i++)
        pictures |= ((PodChapter *) chapters->pdata[i])->image && *((PodChapter *) chapters->pdata[i])->image;
      self->chapters_hash = hash;
      while ((child = gtk_widget_get_first_child (self->chapters_box)))
        gtk_box_remove (GTK_BOX (self->chapters_box), child);
      g_ptr_array_set_size (self->chapter_rows, 0);
      for (int i = 0; i < n; i++)
        {
          gint64 end = i + 1 < n ? ((PodChapter *) chapters->pdata[i + 1])->start_ms
                                 : pod_player_get_duration (player ());
          GtkWidget *row = chapter_row_new (self, chapters->pdata[i], end, i, pictures && self->episode);

          gtk_box_append (GTK_BOX (self->chapters_box), row);
          g_ptr_array_add (self->chapter_rows, row);
        }
    }
  for (guint i = 0; i < self->chapter_rows->len; i++)
    set_class (self->chapter_rows->pdata[i], "pod-current", (int) i == index);

  gtk_widget_set_visible (self->chapters_button, n > 0);
  gtk_widget_set_visible (self->dot[PANE_CHAPTERS], n > 0);
  pod_pager_set_count (POD_PAGER (self->pager), n > 0 ? 3 : 2);
  gtk_widget_set_visible (self->chapter_row, n > 0);
  if (n > 0)
    {
      PodChapter *c = index >= 0 ? chapters->pdata[index] : NULL;

      label_set (self->chapter_label, c && c->title && *c->title ? c->title : _("Chapters"));
      gtk_widget_set_sensitive (self->chapter_next, index + 1 < n);
      gtk_widget_set_sensitive (self->chapter_prev, index >= 0);
    }
  update_cover (self);
}

static void
on_episode_changed (PodEpisode *episode, PodFullPlayer *self)
{
  update_texts (self);
  self->shown_second = -1;
  update_times (self, pod_player_get_position (player ()));
}

static void
update_episode (PodFullPlayer *self)
{
  PodEpisode *e = pod_player_get_episode (player ());

  if (e != self->episode)
    {
      if (self->episode)
        g_signal_handler_disconnect (self->episode, self->episode_changed_id);
      self->episode_changed_id = 0;
      g_set_object (&self->episode, e);
      if (e)
        self->episode_changed_id = g_signal_connect (e, "changed", G_CALLBACK (on_episode_changed), self);
    }
  if (!e)
    return;
  update_texts (self);
  update_chapters (self);
  update_state (self);
  update_sleep (self);
  self->shown_second = -1;
  update_times (self, pod_player_get_position (player ()));
}

static void
on_player_position (PodPlayer *p, gint64 position, PodFullPlayer *self)
{
  /* closed, nothing of it shows: brought up to date as it opens */
  if (self->open)
    update_times (self, position);
}

static void
on_player_state (PodFullPlayer *self)
{
  if (self->open)
    update_state (self);
}

static void
on_player_chapters (PodFullPlayer *self)
{
  if (self->open)
    update_chapters (self);
}

static void
on_player_episode (PodFullPlayer *self)
{
  if (self->open)
    update_episode (self);
}

/* ---- the controls ---- */

static void
on_slider_moved (PodSlider *slider, double value, PodFullPlayer *self)
{
  g_autofree char *text = pod_format_time ((gint64) value);

  gtk_widget_add_css_class (self->position_label, "pod-dragging");
  pod_tick_label_set_text (POD_TICK_LABEL (self->position_label), text);
}

static void
on_slider_released (PodSlider *slider, double value, PodFullPlayer *self)
{
  gtk_widget_remove_css_class (self->position_label, "pod-dragging");
  pod_player_seek (player (), (gint64) value);
  self->shown_second = -1;
  update_times (self, (gint64) value);
}

static void
on_slider_step (PodSlider *slider, int step, PodFullPlayer *self)
{
  if (step < 0)
    pod_player_skip_back (player ());
  else
    pod_player_skip_forward (player ());
}

static void
on_right_clicked (GtkWidget *press, PodFullPlayer *self)
{
  show_left = !show_left;
  g_settings_set_boolean (pod_settings (), "player-time-left", show_left);
  set_label (self->right_press, show_left ? _("Show the whole length") : _("Show the time left"));
  self->shown_second = -1;
  update_times (self, pod_player_get_position (player ()));
}

static void
on_play_clicked (GtkWidget *button, PodFullPlayer *self)
{
  pod_player_toggle (player ());
}

static void
on_rewind_clicked (GtkWidget *button, PodFullPlayer *self)
{
  pod_player_skip_back (player ());
}

static void
on_forward_clicked (GtkWidget *button, PodFullPlayer *self)
{
  pod_player_skip_forward (player ());
}

static void
on_skip_clicked (GtkWidget *button, PodFullPlayer *self)
{
  /* as the original's skip: this one played, the next in the queue */
  pod_player_next (player (), TRUE);
}

static void
on_speed_clicked (GtkWidget *button, PodFullPlayer *self)
{
  open_speed (self);
}

static void
on_sleep_clicked (GtkWidget *button, PodFullPlayer *self)
{
  open_sleep (self);
}

static void
on_collapse_clicked (GtkWidget *button, PodFullPlayer *self)
{
  g_signal_emit (self, full_signals[FULL_CLOSE], 0);
}

static void
on_chapters_clicked (GtkWidget *button, PodFullPlayer *self)
{
  pod_pager_set_page (POD_PAGER (self->pager), PANE_CHAPTERS, TRUE);
}

static void
on_chapter_prev (GtkWidget *button, PodFullPlayer *self)
{
  GPtrArray *chapters = pod_player_get_chapters (player ());
  int index = current_chapter ();
  PodChapter *c;

  if (!chapters || index < 0)
    return;
  c = chapters->pdata[index];
  /* a few seconds in: back to its start, as a CD player's previous; at its start, the chapter before */
  if (index == 0 || pod_player_get_position (player ()) - c->start_ms > 3000)
    pod_player_seek (player (), c->start_ms);
  else
    pod_player_seek_chapter (player (), index - 1);
}

static void
on_chapter_next (GtkWidget *button, PodFullPlayer *self)
{
  pod_player_seek_chapter (player (), current_chapter () + 1);
}

static void
on_podcast_clicked (GtkWidget *press, PodFullPlayer *self)
{
  if (self->episode)
    pod_window_open_feed (GTK_WIDGET (self), self->episode->feed_id);
}

static gboolean
on_notes_link (GtkLabel *label, const char *uri, PodFullPlayer *self)
{
  /* a time in the notes: there, playing */
  if (g_str_has_prefix (uri, POD_SEEK_SCHEME))
    {
      pod_player_seek (player (), g_ascii_strtoll (uri + strlen (POD_SEEK_SCHEME), NULL, 10));
      if (!pod_player_is_playing (player ()))
        pod_player_play (player ());
      return TRUE;
    }
  pod_action_open_url (GTK_WIDGET (self), uri);
  return TRUE;
}

static void
on_dot_clicked (GtkWidget *dot, PodFullPlayer *self)
{
  pod_pager_set_page (POD_PAGER (self->pager), GPOINTER_TO_INT (g_object_get_data (G_OBJECT (dot), "pod-pane")),
                      TRUE);
}

static void
on_page_changed (PodPager *pager, PodFullPlayer *self)
{
  for (int i = 0; i < PAGER_PANES; i++)
    set_class (self->dot[i], "pod-selected", i == pager->page);
  set_class (self->chapters_button, "pod-active", pager->page == PANE_CHAPTERS);
}

/* ---- ⋮ ---- */

static void
menu_favorite (gpointer data)
{
  PodFullPlayer *self = data;

  if (self->episode)
    pod_action_toggle_favorite (GTK_WIDGET (self), self->episode);
}

static void
menu_played (gpointer data)
{
  PodFullPlayer *self = data;

  if (self->episode)
    pod_action_toggle_played (GTK_WIDGET (self), self->episode);
}

static void
menu_episode (gpointer data)
{
  PodFullPlayer *self = data;
  g_autoptr (PodEpisode) e = self->episode ? g_object_ref (self->episode) : NULL;

  if (!e)
    return;
  g_signal_emit (self, full_signals[FULL_CLOSE], 0);
  pod_window_open_episode (GTK_WIDGET (self), e);
}

static void
menu_podcast (gpointer data)
{
  PodFullPlayer *self = data;

  if (!self->episode)
    return;
  g_signal_emit (self, full_signals[FULL_CLOSE], 0);
  pod_window_open_feed (GTK_WIDGET (self), self->episode->feed_id);
}

/* the show notes as text: the notes pane is not selectable (a drag on it scrolls) */
static void
menu_copy_notes (gpointer data)
{
  PodFullPlayer *self = data;
  g_autofree char *text = NULL;

  if (!self->episode || !self->episode->description)
    return;
  text = pod_html_to_text (self->episode->description);
  if (!*text)
    return;
  gdk_clipboard_set_text (gtk_widget_get_clipboard (GTK_WIDGET (self)), text);
  pod_window_toast (GTK_WIDGET (self), _("Show notes copied"));
}

static void
menu_copy (gpointer data)
{
  PodFullPlayer *self = data;
  const char *link;

  if (!self->episode)
    return;
  link = self->episode->link && *self->episode->link ? self->episode->link : self->episode->url;
  if (!link)
    return;
  gdk_clipboard_set_text (gtk_widget_get_clipboard (GTK_WIDGET (self)), link);
  pod_window_toast (GTK_WIDGET (self), _("Link copied"));
}

static void
menu_website (gpointer data)
{
  PodFullPlayer *self = data;

  if (self->episode)
    pod_action_open_url (GTK_WIDGET (self), self->episode->link);
}

static void
menu_settings (gpointer data)
{
  PodFullPlayer *self = data;

  g_signal_emit (self, full_signals[FULL_CLOSE], 0);
  pod_window_open_settings (GTK_WIDGET (self));
}

static void
open_menu (PodFullPlayer *self)
{
  PodEpisode *e = self->episode;
  VibeosMenu *menu;

  if (!e)
    return;
  menu = vibeos_menu_new ();
  vibeos_menu_append (menu, e->favorite ? _("Remove from favorites") : _("Add to favorites"), menu_favorite, self);
  vibeos_menu_append (menu, e->state == POD_STATE_PLAYED ? _("Mark as unplayed") : _("Mark as played"), menu_played,
                      self);
  vibeos_menu_append (menu, _("Go to episode"), menu_episode, self);
  vibeos_menu_append (menu, _("Go to podcast"), menu_podcast, self);
  if ((e->link && *e->link) || (e->url && *e->url))
    vibeos_menu_append (menu, _("Copy link"), menu_copy, self);
  if (e->description && *e->description)
    vibeos_menu_append (menu, _("Copy show notes"), menu_copy_notes, self);
  if (e->link && *e->link)
    vibeos_menu_append (menu, _("Open website"), menu_website, self);
  vibeos_menu_append (menu, _("Playback settings"), menu_settings, self);
  vibeos_menu_present (menu, self->more_button);
}

static void
on_more_clicked (GtkWidget *button, PodFullPlayer *self)
{
  open_menu (self);
}

/* ---- the speed sheet ---------------------------------------------------------------------------------------- */

typedef struct {
  PodFullPlayer *self;
  GtkWidget     *value, *slider, *chips;
  double         chips_for;     /* the speed the chips were made for */
} SpeedUi;

static void speed_fill_chips (SpeedUi *ui);

/* the speeds offered, from the slowest */
static GArray *
speeds_get (void)
{
  g_autoptr (GVariant) value = g_settings_get_value (pod_settings (), "speeds");
  gsize n = 0;
  const double *speeds = g_variant_get_fixed_array (value, &n, sizeof (double));
  GArray *array = g_array_new (FALSE, FALSE, sizeof (double));

  g_array_append_vals (array, speeds, n);
  return array;
}

static int
compare_doubles (gconstpointer a, gconstpointer b)
{
  double x = *(const double *) a, y = *(const double *) b;

  return x < y ? -1 : x > y;
}

static void
speeds_set (GArray *array)
{
  g_array_sort (array, compare_doubles);
  g_settings_set_value (pod_settings (), "speeds",
                        g_variant_new_fixed_array (G_VARIANT_TYPE_DOUBLE, array->data, array->len, sizeof (double)));
}

static gboolean
same_speed (double a, double b)
{
  return fabs (a - b) < SPEED_STEP / 2;
}

/* the speed now, for this episode at once; `keep`: kept as the app's too, unless its podcast has a speed of its own
 * (a slider dragged keeps it once, let go) */
static void
apply_speed (double speed, gboolean keep)
{
  PodEpisode *e = pod_player_get_episode (player ());
  g_autoptr (PodFeed) feed = keep && e ? pod_store_feed (pod_store_get_default (), e->feed_id) : NULL;

  speed = round_speed (speed);
  pod_player_set_speed (player (), speed);
  if (keep && (!feed || feed->speed <= 0))
    g_settings_set_double (pod_settings (), "speed", speed);
}

static void
speed_update (SpeedUi *ui)
{
  double speed = pod_player_get_speed (player ());
  g_autofree char *text = format_speed (speed);

  label_set (ui->value, text);
  if (!POD_SLIDER (ui->slider)->dragging)
    {
      pod_slider_set_value (POD_SLIDER (ui->slider), speed);
      gtk_widget_queue_draw (ui->slider);
    }
  gtk_accessible_update_property (GTK_ACCESSIBLE (ui->slider), GTK_ACCESSIBLE_PROPERTY_VALUE_NOW, speed,
                                  GTK_ACCESSIBLE_PROPERTY_VALUE_TEXT, text, -1);
  /* the chips made again only for another speed (a play or a pause changes nothing of them) */
  if (!same_speed (speed, ui->chips_for))
    speed_fill_chips (ui);
}

static void
on_speed_moved (PodSlider *slider, double value, SpeedUi *ui)
{
  apply_speed (value, FALSE);
}

static void
on_speed_released (PodSlider *slider, double value, SpeedUi *ui)
{
  apply_speed (value, TRUE);
  speed_update (ui);
}

static void
on_speed_step (PodSlider *slider, int step, SpeedUi *ui)
{
  apply_speed (pod_player_get_speed (player ()) + step * SPEED_STEP, TRUE);
}

static void
on_speed_minus (GtkWidget *button, SpeedUi *ui)
{
  apply_speed (pod_player_get_speed (player ()) - SPEED_STEP, TRUE);
}

static void
on_speed_plus (GtkWidget *button, SpeedUi *ui)
{
  apply_speed (pod_player_get_speed (player ()) + SPEED_STEP, TRUE);
}

static void
on_chip_clicked (GtkWidget *chip, SpeedUi *ui)
{
  apply_speed (*(double *) g_object_get_data (G_OBJECT (chip), "pod-speed"), TRUE);
}

static void
on_chip_held (GtkWidget *chip, SpeedUi *ui)
{
  double speed = *(double *) g_object_get_data (G_OBJECT (chip), "pod-speed");
  g_autoptr (GArray) speeds = speeds_get ();

  /* one at least stays */
  if (speeds->len <= 1)
    return;
  for (guint i = 0; i < speeds->len; i++)
    if (same_speed (g_array_index (speeds, double, i), speed))
      {
        g_array_remove_index (speeds, i);
        break;
      }
  speeds_set (speeds);
}

static void
on_chip_add (GtkWidget *chip, SpeedUi *ui)
{
  g_autoptr (GArray) speeds = speeds_get ();
  double speed = round_speed (pod_player_get_speed (player ()));

  g_array_append_val (speeds, speed);
  speeds_set (speeds);
}

static GtkWidget *
speed_chip (const char *text, const char *icon_name)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6), *label = gtk_label_new (text), *chip;

  if (icon_name)
    {
      GtkWidget *icon = gtk_image_new_from_icon_name (icon_name);

      gtk_image_set_pixel_size (GTK_IMAGE (icon), 14);
      gtk_box_append (GTK_BOX (box), icon);
    }
  gtk_box_append (GTK_BOX (box), label);
  gtk_widget_set_halign (box, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (box, GTK_ALIGN_CENTER);
  chip = vibeos_pressable_new (box);
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (chip), VIBEOS_RIPPLE_BOUNDED, 8);
  gtk_widget_add_css_class (chip, "pod-chip");
  gtk_widget_add_css_class (chip, "pod-speed-chip");
  return chip;
}

static void
speed_fill_chips (SpeedUi *ui)
{
  g_autoptr (GArray) speeds = speeds_get ();
  double now = pod_player_get_speed (player ());
  gboolean known = FALSE;
  GtkWidget *child;

  ui->chips_for = now;
  while ((child = gtk_widget_get_first_child (ui->chips)))
    gtk_flow_box_remove (GTK_FLOW_BOX (ui->chips), child);
  for (guint i = 0; i < speeds->len; i++)
    {
      double speed = g_array_index (speeds, double, i);
      g_autofree char *text = format_speed (speed);
      GtkWidget *chip = speed_chip (text, NULL);
      double *value = g_new (double, 1);

      *value = speed;
      g_object_set_data_full (G_OBJECT (chip), "pod-speed", value, g_free);
      if (same_speed (speed, now))
        {
          known = TRUE;
          gtk_widget_add_css_class (chip, "pod-selected");
        }
      {
        /* TRANSLATORS: a speed chip to a screen reader; touching and holding it takes it out of the list */
        g_autofree char *described = g_strdup_printf (_("Play at %s"), text);

        gtk_accessible_update_property (GTK_ACCESSIBLE (chip), GTK_ACCESSIBLE_PROPERTY_LABEL, described,
                                        GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, _("Touch and hold to remove it"), -1);
      }
      g_signal_connect (chip, "clicked", G_CALLBACK (on_chip_clicked), ui);
      g_signal_connect (chip, "long-pressed", G_CALLBACK (on_chip_held), ui);
      gtk_flow_box_append (GTK_FLOW_BOX (ui->chips), chip);
    }
  /* the speed set with + and - kept among them */
  if (!known)
    {
      g_autofree char *text = format_speed (round_speed (now));
      /* TRANSLATORS: the chip that adds the speed set now to the speeds offered: "Add 1.30x" */
      g_autofree char *add = g_strdup_printf (_("Add %s"), text);
      GtkWidget *chip = speed_chip (add, "pod-add-symbolic");

      gtk_widget_add_css_class (chip, "pod-chip-add");
      g_signal_connect (chip, "clicked", G_CALLBACK (on_chip_add), ui);
      gtk_flow_box_append (GTK_FLOW_BOX (ui->chips), chip);
    }
  /* the flow box's children take no focus of their own: the chips do */
  for (child = gtk_widget_get_first_child (ui->chips); child; child = gtk_widget_get_next_sibling (child))
    gtk_widget_set_focusable (child, FALSE);
}

static void
speed_ui_free (gpointer data)
{
  SpeedUi *ui = data;

  g_signal_handlers_disconnect_by_data (player (), ui);
  g_signal_handlers_disconnect_by_data (pod_settings (), ui);
  g_free (ui);
}

static char *
format_speed_value (double value)
{
  return format_speed (round_speed (value));
}

static GtkWidget *
speed_content (PodFullPlayer *self)
{
  SpeedUi *ui = g_new0 (SpeedUi, 1);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12), *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *minus = icon_button ("pod-remove-symbolic", _("Slower")), *plus = icon_button ("pod-add-symbolic",
                                                                                           _("Faster"));
  GtkWidget *header = text_label ("pod-sheet-caption"), *hint = text_label ("pod-sheet-hint");

  ui->self = self;
  ui->chips_for = -1;
  gtk_widget_add_css_class (box, "pod-sheet-box");
  ui->value = text_label ("pod-speed-value");
  gtk_widget_add_css_class (ui->value, "vibeos-tabular");
  gtk_box_append (GTK_BOX (box), ui->value);

  gtk_widget_add_css_class (minus, "pod-round-tonal");
  gtk_widget_add_css_class (plus, "pod-round-tonal");
  vibeos_pressable_set_fill_role (VIBEOS_PRESSABLE (minus), VIBEOS_SECONDARY_CONTAINER, FALSE);
  vibeos_pressable_set_fill_role (VIBEOS_PRESSABLE (plus), VIBEOS_SECONDARY_CONTAINER, FALSE);
  ui->slider = pod_slider_new (format_speed_value);
  pod_slider_set_range (POD_SLIDER (ui->slider), SPEED_MIN, SPEED_MAX);
  gtk_widget_set_hexpand (ui->slider, TRUE);
  gtk_widget_set_valign (ui->slider, GTK_ALIGN_CENTER);
  gtk_accessible_update_property (GTK_ACCESSIBLE (ui->slider), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Playback speed"),
                                  GTK_ACCESSIBLE_PROPERTY_VALUE_MIN, SPEED_MIN, GTK_ACCESSIBLE_PROPERTY_VALUE_MAX,
                                  SPEED_MAX, -1);
  g_signal_connect (ui->slider, "moved", G_CALLBACK (on_speed_moved), ui);
  g_signal_connect (ui->slider, "released", G_CALLBACK (on_speed_released), ui);
  g_signal_connect (ui->slider, "step", G_CALLBACK (on_speed_step), ui);
  g_signal_connect (minus, "clicked", G_CALLBACK (on_speed_minus), ui);
  g_signal_connect (plus, "clicked", G_CALLBACK (on_speed_plus), ui);
  gtk_box_append (GTK_BOX (row), minus);
  gtk_box_append (GTK_BOX (row), ui->slider);
  gtk_box_append (GTK_BOX (row), plus);
  gtk_box_append (GTK_BOX (box), row);

  gtk_label_set_text (GTK_LABEL (header), _("Speeds"));
  gtk_label_set_xalign (GTK_LABEL (header), 0);
  gtk_box_append (GTK_BOX (box), header);
  ui->chips = gtk_flow_box_new ();
  gtk_flow_box_set_selection_mode (GTK_FLOW_BOX (ui->chips), GTK_SELECTION_NONE);
  gtk_flow_box_set_homogeneous (GTK_FLOW_BOX (ui->chips), FALSE);
  gtk_flow_box_set_column_spacing (GTK_FLOW_BOX (ui->chips), 8);
  gtk_flow_box_set_row_spacing (GTK_FLOW_BOX (ui->chips), 8);
  gtk_flow_box_set_max_children_per_line (GTK_FLOW_BOX (ui->chips), 8);
  gtk_flow_box_set_activate_on_single_click (GTK_FLOW_BOX (ui->chips), FALSE);
  gtk_widget_add_css_class (ui->chips, "pod-speed-chips");
  gtk_box_append (GTK_BOX (box), ui->chips);
  gtk_label_set_text (GTK_LABEL (hint), _("Touch and hold a speed to remove it."));
  gtk_label_set_wrap (GTK_LABEL (hint), TRUE);
  gtk_label_set_xalign (GTK_LABEL (hint), 0);
  gtk_box_append (GTK_BOX (box), hint);

  g_object_set_data_full (G_OBJECT (box), "pod-speed-ui", ui, speed_ui_free);
  g_signal_connect_swapped (player (), "state-changed", G_CALLBACK (speed_update), ui);
  g_signal_connect_swapped (pod_settings (), "changed::speeds", G_CALLBACK (speed_fill_chips), ui);
  speed_update (ui);
  return box;
}

static void
present_sheet (PodFullPlayer *self, GtkWidget *sheet)
{
  if (self->sheet)
    vibeos_sheet_close (VIBEOS_SHEET (self->sheet));
  g_set_weak_pointer (&self->sheet, sheet);
  vibeos_sheet_present (VIBEOS_SHEET (sheet), GTK_WIDGET (self));
}

static void
open_speed (PodFullPlayer *self)
{
  GtkWidget *sheet;

  if (!self->episode)
    return;
  sheet = vibeos_sheet_new (_("Playback speed"));
  /* scrolled when the window is too short for it (a phone on its side) */
  vibeos_sheet_set_content (VIBEOS_SHEET (sheet), pod_scroll_new (speed_content (self)));
  present_sheet (self, sheet);
}

/* ---- the sleep timer sheet ----------------------------------------------------------------------------------- */

typedef struct {
  PodFullPlayer *self;
  GtkWidget     *stack, *minutes, *unit, *minus, *chips, *left, *left_caption, *extend;
  guint          minutes_set, tick;
} SleepUi;

static void
sleep_show_minutes (SleepUi *ui)
{
  g_autofree char *text = g_strdup_printf ("%u", ui->minutes_set);
  g_autofree char *described = g_strdup_printf (ngettext ("%u minute", "%u minutes", ui->minutes_set),
                                                ui->minutes_set);

  label_set (ui->minutes, text);
  /* TRANSLATORS: what the number of the sleep timer's minutes is, beside it */
  label_set (ui->unit, ngettext ("minute", "minutes", ui->minutes_set));
  gtk_accessible_update_property (GTK_ACCESSIBLE (ui->minutes), GTK_ACCESSIBLE_PROPERTY_LABEL, described, -1);
  gtk_widget_set_sensitive (ui->minus, ui->minutes_set > 1);
  /* the choice that is the number, marked */
  for (GtkWidget *c = ui->chips ? gtk_widget_get_first_child (ui->chips) : NULL; c; c = gtk_widget_get_next_sibling (c))
    {
      GtkWidget *chip = gtk_flow_box_child_get_child (GTK_FLOW_BOX_CHILD (c));

      set_class (chip, "pod-selected",
                 GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (chip), "pod-minutes")) == ui->minutes_set);
    }
}

static gboolean
sleep_tick (gpointer data)
{
  SleepUi *ui = data;
  gint64 left = pod_player_sleep_left (player ());
  g_autofree char *text = NULL;

  /* rounded up: "0:01" until it is over, not "0:00" a second early */
  text = pod_format_time ((left + 999) / 1000 * 1000);
  label_set (ui->left, text);
  return G_SOURCE_CONTINUE;
}

static void
sleep_update (SleepUi *ui)
{
  PodPlayer *p = player ();
  gboolean on = pod_player_sleep_active (p), end_of_episode = on && pod_player_sleep_left (p) <= 0;

  gtk_stack_set_visible_child_name (GTK_STACK (ui->stack), on ? "on" : "off");
  g_clear_handle_id (&ui->tick, g_source_remove);
  gtk_widget_set_visible (ui->extend, on && !end_of_episode);
  if (!on)
    return;
  if (end_of_episode)
    {
      gtk_widget_remove_css_class (ui->left, "pod-sleep-left");
      gtk_widget_add_css_class (ui->left, "pod-sleep-end");
      label_set (ui->left, _("At the end of this episode"));
      label_set (ui->left_caption, _("Playing pauses when this episode ends."));
      return;
    }
  gtk_widget_remove_css_class (ui->left, "pod-sleep-end");
  gtk_widget_add_css_class (ui->left, "pod-sleep-left");
  label_set (ui->left_caption, g_settings_get_boolean (pod_settings (), "sleep-timer-fade")
                               ? _("Left until playing fades out and pauses")
                               : _("Left until playing pauses"));
  sleep_tick (ui);
  ui->tick = g_timeout_add (250, sleep_tick, ui);
}

static void
on_sleep_minus (GtkWidget *button, SleepUi *ui)
{
  /* by fives, one at a time under five */
  ui->minutes_set = ui->minutes_set > 5 ? (ui->minutes_set - 1) / 5 * 5 : MAX (ui->minutes_set - 1, 1);
  sleep_show_minutes (ui);
}

static void
on_sleep_plus (GtkWidget *button, SleepUi *ui)
{
  ui->minutes_set = ui->minutes_set < 5 ? ui->minutes_set + 1 : MIN ((ui->minutes_set / 5 + 1) * 5, 600);
  sleep_show_minutes (ui);
}

static void
on_sleep_preset (GtkWidget *chip, SleepUi *ui)
{
  ui->minutes_set = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (chip), "pod-minutes"));
  sleep_show_minutes (ui);
}

static void
on_sleep_set (GtkWidget *button, SleepUi *ui)
{
  pod_player_set_sleep (player (), (int) ui->minutes_set);
}

static void
on_sleep_episode_end (GtkWidget *button, SleepUi *ui)
{
  pod_player_set_sleep (player (), 0);
}

static void
on_sleep_extend (GtkWidget *button, SleepUi *ui)
{
  pod_player_sleep_extend (player (), 10);
}

static void
on_sleep_off (GtkWidget *button, SleepUi *ui)
{
  pod_player_set_sleep (player (), -1);
}

static void
on_fade_changed (SleepUi *ui)
{
  sleep_update (ui);
}

static void
sleep_ui_free (gpointer data)
{
  SleepUi *ui = data;

  g_clear_handle_id (&ui->tick, g_source_remove);
  g_signal_handlers_disconnect_by_data (player (), ui);
  g_signal_handlers_disconnect_by_data (pod_settings (), ui);
  g_free (ui);
}

static GtkWidget *
sleep_off_page (SleepUi *ui)
{
  static const guint presets[] = { 5, 10, 15, 30, 45, 60 };
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12), *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 16);
  GtkWidget *number = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *plus, *chips, *set, *end;

  ui->minus = icon_button ("pod-remove-symbolic", _("Fewer minutes"));
  plus = icon_button ("pod-add-symbolic", _("More minutes"));
  gtk_widget_add_css_class (ui->minus, "pod-round-tonal");
  gtk_widget_add_css_class (plus, "pod-round-tonal");
  vibeos_pressable_set_fill_role (VIBEOS_PRESSABLE (ui->minus), VIBEOS_SECONDARY_CONTAINER, FALSE);
  vibeos_pressable_set_fill_role (VIBEOS_PRESSABLE (plus), VIBEOS_SECONDARY_CONTAINER, FALSE);
  g_signal_connect (ui->minus, "clicked", G_CALLBACK (on_sleep_minus), ui);
  g_signal_connect (plus, "clicked", G_CALLBACK (on_sleep_plus), ui);
  ui->minutes = text_label ("pod-sleep-minutes");
  gtk_widget_add_css_class (ui->minutes, "vibeos-tabular");
  gtk_label_set_width_chars (GTK_LABEL (ui->minutes), 3);
  ui->unit = text_label ("pod-sheet-caption");
  gtk_box_append (GTK_BOX (number), ui->minutes);
  gtk_box_append (GTK_BOX (number), ui->unit);
  gtk_widget_set_valign (number, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (ui->minus, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (plus, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (row), ui->minus);
  gtk_box_append (GTK_BOX (row), number);
  gtk_box_append (GTK_BOX (row), plus);
  gtk_widget_set_halign (row, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (box), row);

  /* the usual ones at a tap */
  ui->chips = chips = gtk_flow_box_new ();
  gtk_flow_box_set_selection_mode (GTK_FLOW_BOX (chips), GTK_SELECTION_NONE);
  gtk_flow_box_set_column_spacing (GTK_FLOW_BOX (chips), 8);
  gtk_flow_box_set_row_spacing (GTK_FLOW_BOX (chips), 8);
  gtk_flow_box_set_max_children_per_line (GTK_FLOW_BOX (chips), G_N_ELEMENTS (presets));
  gtk_flow_box_set_min_children_per_line (GTK_FLOW_BOX (chips), 3);
  gtk_flow_box_set_homogeneous (GTK_FLOW_BOX (chips), TRUE);
  for (guint i = 0; i < G_N_ELEMENTS (presets); i++)
    {
      /* TRANSLATORS: a sleep timer's choice, short: "15 min" */
      g_autofree char *text = g_strdup_printf (_("%u min"), presets[i]);
      GtkWidget *chip = speed_chip (text, NULL);

      g_object_set_data (G_OBJECT (chip), "pod-minutes", GUINT_TO_POINTER (presets[i]));
      g_signal_connect (chip, "clicked", G_CALLBACK (on_sleep_preset), ui);
      gtk_flow_box_append (GTK_FLOW_BOX (chips), chip);
    }
  for (GtkWidget *c = gtk_widget_get_first_child (chips); c; c = gtk_widget_get_next_sibling (c))
    gtk_widget_set_focusable (c, FALSE);
  gtk_box_append (GTK_BOX (box), chips);

  set = pill_button (_("Set timer"), "pod-filled");
  g_signal_connect (set, "clicked", G_CALLBACK (on_sleep_set), ui);
  gtk_box_append (GTK_BOX (box), set);
  end = pill_button (_("At the end of this episode"), "pod-tonal");
  g_signal_connect (end, "clicked", G_CALLBACK (on_sleep_episode_end), ui);
  gtk_box_append (GTK_BOX (box), end);
  sleep_show_minutes (ui);
  return box;
}

static GtkWidget *
sleep_on_page (SleepUi *ui)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12), *buttons = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *off;

  ui->left = text_label ("pod-sleep-left");
  gtk_widget_add_css_class (ui->left, "vibeos-tabular");
  gtk_label_set_wrap (GTK_LABEL (ui->left), TRUE);
  gtk_label_set_justify (GTK_LABEL (ui->left), GTK_JUSTIFY_CENTER);
  gtk_box_append (GTK_BOX (box), ui->left);
  ui->left_caption = text_label ("pod-sheet-caption");
  gtk_label_set_wrap (GTK_LABEL (ui->left_caption), TRUE);
  gtk_label_set_justify (GTK_LABEL (ui->left_caption), GTK_JUSTIFY_CENTER);
  gtk_box_append (GTK_BOX (box), ui->left_caption);
  /* TRANSLATORS: adds ten minutes to the sleep timer */
  ui->extend = pill_button (_("+10 min"), "pod-tonal");
  set_label (ui->extend, _("Ten minutes more"));
  g_signal_connect (ui->extend, "clicked", G_CALLBACK (on_sleep_extend), ui);
  off = pill_button (_("Turn off"), "pod-filled");
  g_signal_connect (off, "clicked", G_CALLBACK (on_sleep_off), ui);
  gtk_widget_set_hexpand (ui->extend, TRUE);
  gtk_widget_set_hexpand (off, TRUE);
  gtk_box_set_homogeneous (GTK_BOX (buttons), TRUE);
  gtk_box_append (GTK_BOX (buttons), ui->extend);
  gtk_box_append (GTK_BOX (buttons), off);
  gtk_widget_set_margin_top (buttons, 12);
  gtk_box_append (GTK_BOX (box), buttons);
  gtk_widget_set_valign (box, GTK_ALIGN_CENTER);
  return box;
}

static GtkWidget *
sleep_content (PodFullPlayer *self)
{
  SleepUi *ui = g_new0 (SleepUi, 1);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8), *fade_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 16);
  GtkWidget *fade_label = text_label ("pod-sheet-row"), *fade = vibeos_switch_new ();

  ui->self = self;
  ui->minutes_set = CLAMP (g_settings_get_uint (pod_settings (), "sleep-timer-minutes"), 1, 600);
  gtk_widget_add_css_class (box, "pod-sheet-box");
  ui->stack = gtk_stack_new ();
  gtk_stack_set_transition_type (GTK_STACK (ui->stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
  /* each as tall as it needs: the countdown's is the shorter */
  gtk_stack_set_vhomogeneous (GTK_STACK (ui->stack), FALSE);
  gtk_stack_set_interpolate_size (GTK_STACK (ui->stack), TRUE);
  gtk_stack_add_named (GTK_STACK (ui->stack), sleep_off_page (ui), "off");
  gtk_stack_add_named (GTK_STACK (ui->stack), sleep_on_page (ui), "on");
  gtk_box_append (GTK_BOX (box), ui->stack);

  gtk_label_set_text (GTK_LABEL (fade_label), _("Fade out at the end"));
  gtk_label_set_xalign (GTK_LABEL (fade_label), 0);
  gtk_label_set_wrap (GTK_LABEL (fade_label), TRUE);
  gtk_widget_set_hexpand (fade_label, TRUE);
  gtk_accessible_update_property (GTK_ACCESSIBLE (fade), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Fade out at the end"), -1);
  g_settings_bind (pod_settings (), "sleep-timer-fade", fade, "active", G_SETTINGS_BIND_DEFAULT);
  gtk_widget_set_valign (fade, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (fade_row), fade_label);
  gtk_box_append (GTK_BOX (fade_row), fade);
  gtk_widget_add_css_class (fade_row, "pod-sheet-switch-row");
  gtk_box_append (GTK_BOX (box), fade_row);

  g_object_set_data_full (G_OBJECT (box), "pod-sleep-ui", ui, sleep_ui_free);
  g_signal_connect_swapped (player (), "sleep-changed", G_CALLBACK (sleep_update), ui);
  g_signal_connect_swapped (pod_settings (), "changed::sleep-timer-fade", G_CALLBACK (on_fade_changed), ui);
  sleep_update (ui);
  return box;
}

static void
open_sleep (PodFullPlayer *self)
{
  GtkWidget *sheet;

  if (!self->episode)
    return;
  sheet = vibeos_sheet_new (_("Sleep timer"));
  /* scrolled when the window is too short for it (a phone on its side) */
  vibeos_sheet_set_content (VIBEOS_SHEET (sheet), pod_scroll_new (sleep_content (self)));
  present_sheet (self, sheet);
}

static void
on_player_sleep (PodFullPlayer *self)
{
  update_sleep (self);
}

/* ---- laid out for the window's shape ---- */

static void
set_margins (GtkWidget *widget, int top, int end, int bottom, int start)
{
  gtk_widget_set_margin_top (widget, top);
  gtk_widget_set_margin_end (widget, end);
  gtk_widget_set_margin_bottom (widget, bottom);
  gtk_widget_set_margin_start (widget, start);
}

static void
move_info (PodFullPlayer *self, GtkWidget *to)
{
  GtkWidget *from = gtk_widget_get_parent (self->info);

  if (from == to)
    return;
  g_object_ref (self->info);
  if (from)
    gtk_box_remove (GTK_BOX (from), self->info);
  if (to == self->controls)
    gtk_box_prepend (GTK_BOX (to), self->info);
  else
    gtk_box_append (GTK_BOX (to), self->info);
  g_object_unref (self->info);
}

static void
apply_layout (PodFullPlayer *self)
{
  gboolean landscape = self->layout && vibeos_layout_is_landscape (self->layout);
  gboolean tablet = self->layout && vibeos_layout_is_tablet (self->layout);

  if (self->laid_out && landscape == self->landscape && tablet == self->tablet)
    return;
  self->laid_out = TRUE;
  self->landscape = landscape;
  self->tablet = tablet;
  /* upright: one column, the title under the cover in its pane; turned: the panes on the left, the title over the
   * controls on the right */
  gtk_orientable_set_orientation (GTK_ORIENTABLE (self->body),
                                  landscape ? GTK_ORIENTATION_HORIZONTAL : GTK_ORIENTATION_VERTICAL);
  gtk_box_set_homogeneous (GTK_BOX (self->body), landscape);
  move_info (self, landscape ? self->controls : self->cover_pane);
  /* the spacing that differs with the shape set here, not by style classes: a class changed while the window is
   * being laid out (where the layout's "changed" comes) takes effect half-way through it */
  set_margins (self->cover_pane, landscape ? 4 : 8, 24, landscape ? 8 : 0, landscape ? 32 : 24);
  set_margins (self->controls, landscape ? 8 : 4, landscape ? 24 : 16, 16, 16);
  set_margins (self->info, landscape ? 0 : 4, landscape ? 8 : 0, landscape ? 8 : 0, landscape ? 8 : 0);
  /* a tablet's title and play button larger */
  {
    PangoAttrList *attrs = pango_attr_list_new ();

    pango_attr_list_insert (attrs, pango_attr_scale_new (tablet ? 1.2 : 1));
    gtk_label_set_attributes (GTK_LABEL (self->title), attrs);
    pango_attr_list_unref (attrs);
  }
  gtk_widget_set_size_request (self->play_button, tablet ? 80 : -1, tablet ? 80 : -1);
  gtk_widget_set_vexpand (self->fit, landscape);
  gtk_widget_set_valign (self->cover_pane, landscape ? GTK_ALIGN_FILL : GTK_ALIGN_CENTER);
  gtk_widget_set_valign (self->controls_clamp, landscape ? GTK_ALIGN_CENTER : GTK_ALIGN_END);
  /* a tablet upright: a larger cover, the whole a readable column */
  vibeos_clamp_set_maximum (VIBEOS_CLAMP (self->clamp), landscape ? 4096 : 640);
  pod_cover_set_radius (POD_COVER (self->cover), tablet ? 20 : 12);
}

static void
pod_full_player_root (GtkWidget *widget)
{
  PodFullPlayer *self = POD_FULL_PLAYER (widget);
  GtkRoot *root;

  GTK_WIDGET_CLASS (pod_full_player_parent_class)->root (widget);
  root = gtk_widget_get_root (widget);
  if (GTK_IS_WINDOW (root))
    {
      self->layout = g_object_ref (vibeos_layout_get_for_window (GTK_WINDOW (root)));
      g_signal_connect_swapped (self->layout, "changed", G_CALLBACK (apply_layout), self);
    }
  apply_layout (self);
}

static void
pod_full_player_unroot (GtkWidget *widget)
{
  PodFullPlayer *self = POD_FULL_PLAYER (widget);

  if (self->layout)
    {
      g_signal_handlers_disconnect_by_data (self->layout, self);
      g_clear_object (&self->layout);
    }
  GTK_WIDGET_CLASS (pod_full_player_parent_class)->unroot (widget);
}

/* ---- sliding: open, closed, and swiped down ---- */

static void
pod_full_player_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                         int *minimum_baseline, int *natural_baseline)
{
  /* over the window, whatever its size: it asks for nothing (its content is laid out at its least when the window is
   * smaller still) */
  *minimum = *natural = 0;
}

static void
pod_full_player_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  PodFullPlayer *self = POD_FULL_PLAYER (widget);
  int min_w, min_h;

  gtk_widget_measure (self->surface, GTK_ORIENTATION_HORIZONTAL, -1, &min_w, NULL, NULL, NULL);
  min_w = MAX (min_w, width);
  gtk_widget_measure (self->surface, GTK_ORIENTATION_VERTICAL, min_w, &min_h, NULL, NULL, NULL);
  gtk_widget_allocate (self->surface, min_w, MAX (min_h, height), -1,
                       gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (0, round (self->slide * height))));
}

static void
pod_full_player_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  PodFullPlayer *self = POD_FULL_PLAYER (widget);
  float w = gtk_widget_get_width (widget), h = gtk_widget_get_height (widget);

  if (self->slide >= 1)
    return;
  /* the window under it dimmed while it slides, less the further down it is */
  if (self->slide > 0)
    {
      GdkRGBA dim = vibeos_color_alpha (VIBEOS_SCRIM, 0.32 * (1 - self->slide));

      gtk_snapshot_append_color (snapshot, &dim, &GRAPHENE_RECT_INIT (0, 0, w, h));
    }
  gtk_widget_snapshot_child (widget, self->surface, snapshot);
}

static void
on_slide (VibeosAnim *anim, double value, gpointer data)
{
  PodFullPlayer *self = data;

  self->slide = value;
  gtk_widget_queue_allocate (GTK_WIDGET (self));
  gtk_widget_queue_draw (GTK_WIDGET (self));
  if (!vibeos_anim_is_running (anim) && !self->open && value >= 1)
    gtk_widget_set_visible (GTK_WIDGET (self), FALSE);
}

static void
close_drag_begin (GtkGestureDrag *drag, double x, double y, PodFullPlayer *self)
{
  self->dragging = FALSE;
  self->track.n = 0;
}

static void
close_drag_update (GtkGestureDrag *drag, double dx, double dy, PodFullPlayer *self)
{
  double height = MAX (gtk_widget_get_height (GTK_WIDGET (self)), 1);

  if (!self->dragging)
    {
      /* down: it follows the finger; sideways (the panes) or up: not this one's */
      if (dy > SLOP && dy > fabs (dx))
        {
          if (!gtk_gesture_set_state (GTK_GESTURE (drag), GTK_EVENT_SEQUENCE_CLAIMED))
            return;
          self->dragging = TRUE;
          vibeos_anim_stop (self->slide_anim);
          self->drag_slide = self->slide - dy / height;
        }
      else
        {
          if (fabs (dx) > SLOP || dy < -SLOP)
            gtk_gesture_set_state (GTK_GESTURE (drag), GTK_EVENT_SEQUENCE_DENIED);
          return;
        }
    }
  self->slide = CLAMP (self->drag_slide + dy / height, 0, 1);
  track_add (&self->track, GTK_EVENT_CONTROLLER (drag), dy);
  gtk_widget_queue_allocate (GTK_WIDGET (self));
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
close_drag_end (GtkGestureDrag *drag, double dx, double dy, PodFullPlayer *self)
{
  double velocity;

  if (!self->dragging)
    return;
  self->dragging = FALSE;
  velocity = track_velocity (&self->track);
  /* a quarter of the way down, or flung down: closed; else back up */
  if ((self->slide > 0.25 && velocity > -300) || velocity > 800)
    g_signal_emit (self, full_signals[FULL_CLOSE], 0);
  else
    vibeos_anim_start (self->slide_anim, self->slide, 0, 220, 0, SPONGY_FAST_OUT_SLOW_IN);
}

static void
close_drag_cancel (GtkGesture *gesture, GdkEventSequence *sequence, PodFullPlayer *self)
{
  if (!self->dragging)
    return;
  self->dragging = FALSE;
  vibeos_anim_start (self->slide_anim, self->slide, 0, 220, 0, SPONGY_FAST_OUT_SLOW_IN);
}

static void
add_close_drag (PodFullPlayer *self, GtkWidget *widget)
{
  GtkGesture *drag = gtk_gesture_drag_new ();

  g_signal_connect (drag, "drag-begin", G_CALLBACK (close_drag_begin), self);
  g_signal_connect (drag, "drag-update", G_CALLBACK (close_drag_update), self);
  g_signal_connect (drag, "drag-end", G_CALLBACK (close_drag_end), self);
  g_signal_connect (drag, "cancel", G_CALLBACK (close_drag_cancel), self);
  gtk_widget_add_controller (widget, GTK_EVENT_CONTROLLER (drag));
}

void
pod_full_player_set_open (GtkWidget *widget, gboolean open, gboolean animate)
{
  PodFullPlayer *self = POD_FULL_PLAYER (widget);

  self->open = open;
  vibeos_anim_stop (self->slide_anim);
  if (open)
    {
      /* up to date as it shows, its cover first */
      update_episode (self);
      update_skips (self);
      pod_pager_set_page (POD_PAGER (self->pager), PANE_COVER, FALSE);
      gtk_widget_set_visible (widget, TRUE);
      if (animate)
        {
          if (self->slide <= 0)
            self->slide = 1;
          vibeos_anim_start (self->slide_anim, self->slide, 0, 340, 0, SPONGY_EMPHASIZED_DECELERATE);
        }
      else
        {
          self->slide = 0;
          gtk_widget_queue_allocate (widget);
        }
      return;
    }
  /* its sheets go with it */
  if (self->sheet)
    vibeos_sheet_close (VIBEOS_SHEET (self->sheet));
  if (animate && gtk_widget_get_visible (widget) && self->slide < 1)
    vibeos_anim_start (self->slide_anim, self->slide, 1, 240, 0, SPONGY_EMPHASIZED_ACCELERATE);
  else
    {
      self->slide = 1;
      gtk_widget_set_visible (widget, FALSE);
    }
}

/* ---- steps ---- */

static gboolean
full_step (GtkWidget *widget, const char *step, const char *arg)
{
  PodFullPlayer *self = POD_FULL_PLAYER (widget);
  PodPager *pager = POD_PAGER (self->pager);

  if (!strcmp (step, "cover") || !strcmp (step, "notes") || !strcmp (step, "chapters"))
    {
      int pane = !strcmp (step, "cover") ? PANE_COVER : !strcmp (step, "notes") ? PANE_NOTES : PANE_CHAPTERS;

      if (pane >= pager->count)
        return FALSE;
      pod_pager_set_page (pager, pane, TRUE);
      return TRUE;
    }
  if (!strcmp (step, "speed"))
    {
      open_speed (self);
      return TRUE;
    }
  if (!strcmp (step, "sleep-on"))
    {
      pod_player_set_sleep (player (), (int) g_settings_get_uint (pod_settings (), "sleep-timer-minutes"));
      open_sleep (self);
      return TRUE;
    }
  if (!strcmp (step, "sleep"))
    {
      open_sleep (self);
      return TRUE;
    }
  if (!strcmp (step, "menu"))
    {
      open_menu (self);
      return TRUE;
    }
  return FALSE;
}

/* ---- built ---- */

static GtkWidget *
control_button (const char *icon_name, GtkWidget **label)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *image = gtk_image_new_from_icon_name (icon_name);
  GtkWidget *button;

  gtk_image_set_pixel_size (GTK_IMAGE (image), 26);
  gtk_box_append (GTK_BOX (box), image);
  *label = text_label ("pod-control-label");
  gtk_widget_add_css_class (*label, "vibeos-tabular");
  gtk_box_append (GTK_BOX (box), *label);
  gtk_widget_set_valign (box, GTK_ALIGN_CENTER);
  gtk_widget_set_halign (box, GTK_ALIGN_CENTER);
  button = vibeos_pressable_new (box);
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (button), VIBEOS_RIPPLE_CIRCLE, 28);
  gtk_widget_add_css_class (button, "pod-control");
  gtk_widget_set_halign (button, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (button, GTK_ALIGN_CENTER);
  gtk_widget_set_hexpand (button, TRUE);
  return button;
}

static GtkWidget *
build_top (PodFullPlayer *self)
{
  GtkWidget *top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0), *collapse, *space = gtk_box_new (0, 0);

  gtk_widget_add_css_class (top, "pod-player-bar");
  collapse = icon_button ("pod-collapse-symbolic", _("Minimize the player"));
  gtk_widget_set_valign (collapse, GTK_ALIGN_CENTER);
  g_signal_connect (collapse, "clicked", G_CALLBACK (on_collapse_clicked), self);
  gtk_box_append (GTK_BOX (top), collapse);
  gtk_widget_set_hexpand (space, TRUE);
  gtk_box_append (GTK_BOX (top), space);
  self->sleep_button = icon_button ("pod-sleep-symbolic", _("Sleep timer"));
  g_signal_connect (self->sleep_button, "clicked", G_CALLBACK (on_sleep_clicked), self);
  gtk_box_append (GTK_BOX (top), self->sleep_button);
  self->chapters_button = icon_button ("pod-chapters-symbolic", _("Chapters"));
  g_signal_connect (self->chapters_button, "clicked", G_CALLBACK (on_chapters_clicked), self);
  gtk_box_append (GTK_BOX (top), self->chapters_button);
  self->more_button = icon_button ("vibeos-more-symbolic", _("More options"));
  gtk_widget_add_css_class (self->more_button, "vibeos-top-bar-end");
  g_signal_connect (self->more_button, "clicked", G_CALLBACK (on_more_clicked), self);
  gtk_box_append (GTK_BOX (top), self->more_button);
  for (GtkWidget *c = gtk_widget_get_first_child (top); c; c = gtk_widget_get_next_sibling (c))
    gtk_widget_set_valign (c, GTK_ALIGN_CENTER);
  /* swiped down from the bar too */
  add_close_drag (self, top);
  return top;
}

static GtkWidget *
build_info (PodFullPlayer *self)
{
  GtkWidget *info = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4), *podcast_press, *chapter_press;

  gtk_widget_add_css_class (info, "pod-player-info");
  self->title = text_label ("pod-player-title");
  gtk_label_set_wrap (GTK_LABEL (self->title), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (self->title), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_lines (GTK_LABEL (self->title), 2);
  gtk_label_set_ellipsize (GTK_LABEL (self->title), PANGO_ELLIPSIZE_END);
  gtk_label_set_justify (GTK_LABEL (self->title), GTK_JUSTIFY_CENTER);
  gtk_box_append (GTK_BOX (info), self->title);

  /* the podcast's name opens its page */
  self->podcast = text_label ("pod-player-podcast");
  gtk_label_set_ellipsize (GTK_LABEL (self->podcast), PANGO_ELLIPSIZE_END);
  gtk_label_set_single_line_mode (GTK_LABEL (self->podcast), TRUE);
  podcast_press = vibeos_pressable_new (self->podcast);
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (podcast_press), VIBEOS_RIPPLE_BOUNDED, 8);
  gtk_widget_add_css_class (podcast_press, "pod-player-podcast-press");
  gtk_widget_set_halign (podcast_press, GTK_ALIGN_CENTER);
  gtk_accessible_update_property (GTK_ACCESSIBLE (podcast_press), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
                                  _("Opens the podcast"), -1);
  g_signal_connect (podcast_press, "clicked", G_CALLBACK (on_podcast_clicked), self);
  gtk_box_append (GTK_BOX (info), podcast_press);

  /* the chapter playing, between the chapter before and the next; tapped, the list of them */
  self->chapter_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 4);
  gtk_widget_add_css_class (self->chapter_row, "pod-player-chapter");
  self->chapter_prev = icon_button ("pod-skip-back-symbolic", _("Previous chapter"));
  g_signal_connect (self->chapter_prev, "clicked", G_CALLBACK (on_chapter_prev), self);
  self->chapter_next = icon_button ("pod-skip-symbolic", _("Next chapter"));
  g_signal_connect (self->chapter_next, "clicked", G_CALLBACK (on_chapter_next), self);
  self->chapter_label = text_label ("pod-player-chapter-title");
  gtk_label_set_ellipsize (GTK_LABEL (self->chapter_label), PANGO_ELLIPSIZE_END);
  gtk_label_set_single_line_mode (GTK_LABEL (self->chapter_label), TRUE);
  chapter_press = vibeos_pressable_new (self->chapter_label);
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (chapter_press), VIBEOS_RIPPLE_BOUNDED, 8);
  gtk_widget_add_css_class (chapter_press, "pod-player-chapter-press");
  gtk_widget_set_hexpand (chapter_press, TRUE);
  gtk_accessible_update_property (GTK_ACCESSIBLE (chapter_press), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
                                  _("Shows the chapters"), -1);
  g_signal_connect (chapter_press, "clicked", G_CALLBACK (on_chapters_clicked), self);
  gtk_box_append (GTK_BOX (self->chapter_row), self->chapter_prev);
  gtk_box_append (GTK_BOX (self->chapter_row), chapter_press);
  gtk_box_append (GTK_BOX (self->chapter_row), self->chapter_next);
  gtk_box_append (GTK_BOX (info), self->chapter_row);
  return info;
}

static GtkWidget *
build_panes (PodFullPlayer *self)
{
  GtkWidget *column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *notes_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  static const char *const names[PAGER_PANES] = { N_("Cover"), N_("Show notes"), N_("Chapters") };

  self->pager = g_object_new (POD_TYPE_PAGER, NULL);
  gtk_widget_set_vexpand (self->pager, TRUE);
  g_signal_connect (self->pager, "page-changed", G_CALLBACK (on_page_changed), self);

  /* the cover, as large as fits, swiped down to close */
  self->cover_pane = gtk_box_new (GTK_ORIENTATION_VERTICAL, 16);
  gtk_widget_add_css_class (self->cover_pane, "pod-cover-pane");
  self->cover = pod_cover_new (0);
  self->fit = pod_fit_new (self->cover);
  gtk_box_append (GTK_BOX (self->cover_pane), self->fit);
  self->info = build_info (self);
  gtk_box_append (GTK_BOX (self->cover_pane), self->info);
  add_close_drag (self, self->cover_pane);
  pod_pager_append (POD_PAGER (self->pager), self->cover_pane);

  /* the show notes, scrolled */
  gtk_widget_add_css_class (notes_box, "pod-notes-pane");
  self->notes_title = text_label ("pod-notes-title");
  gtk_label_set_wrap (GTK_LABEL (self->notes_title), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (self->notes_title), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_xalign (GTK_LABEL (self->notes_title), 0);
  gtk_box_append (GTK_BOX (notes_box), self->notes_title);
  self->notes_meta = text_label ("pod-caption");
  gtk_label_set_xalign (GTK_LABEL (self->notes_meta), 0);
  gtk_box_append (GTK_BOX (notes_box), self->notes_meta);
  self->notes = text_label ("pod-notes");
  gtk_label_set_wrap (GTK_LABEL (self->notes), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (self->notes), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_xalign (GTK_LABEL (self->notes), 0);
  gtk_widget_set_margin_top (self->notes, 8);
  g_signal_connect (self->notes, "activate-link", G_CALLBACK (on_notes_link), self);
  gtk_box_append (GTK_BOX (notes_box), self->notes);
  pod_pager_append (POD_PAGER (self->pager), pod_scroll_new (notes_box));

  /* the chapters */
  self->chapters_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (self->chapters_box, "pod-chapters-pane");
  pod_pager_append (POD_PAGER (self->pager), pod_scroll_new (self->chapters_box));
  gtk_box_append (GTK_BOX (column), self->pager);

  /* which pane shows: a dot each, tapped to go there */
  self->dots = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_add_css_class (self->dots, "pod-dots");
  gtk_widget_set_halign (self->dots, GTK_ALIGN_CENTER);
  for (int i = 0; i < PAGER_PANES; i++)
    {
      GtkWidget *dot = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);

      gtk_widget_add_css_class (dot, "pod-dot");
      gtk_widget_set_halign (dot, GTK_ALIGN_CENTER);
      gtk_widget_set_valign (dot, GTK_ALIGN_CENTER);
      self->dot[i] = vibeos_pressable_new (dot);
      vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (self->dot[i]), VIBEOS_RIPPLE_CIRCLE, 12);
      gtk_widget_add_css_class (self->dot[i], "pod-dot-press");
      g_object_set_data (G_OBJECT (self->dot[i]), "pod-pane", GINT_TO_POINTER (i));
      set_label (self->dot[i], _(names[i]));
      g_signal_connect (self->dot[i], "clicked", G_CALLBACK (on_dot_clicked), self);
      gtk_box_append (GTK_BOX (self->dots), self->dot[i]);
    }
  gtk_box_append (GTK_BOX (column), self->dots);
  return column;
}

static GtkWidget *
build_controls (PodFullPlayer *self)
{
  GtkWidget *controls = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *times = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);

  gtk_widget_add_css_class (controls, "pod-player-controls");
  self->slider = pod_slider_new (format_position);
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->slider), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Position"), -1);
  g_signal_connect (self->slider, "moved", G_CALLBACK (on_slider_moved), self);
  g_signal_connect (self->slider, "released", G_CALLBACK (on_slider_released), self);
  g_signal_connect (self->slider, "step", G_CALLBACK (on_slider_step), self);
  gtk_box_append (GTK_BOX (controls), self->slider);

  /* the time played, and left (or the whole, tapped) */
  gtk_widget_add_css_class (times, "pod-player-times");
  self->position_label = pod_tick_label_new ("pod-player-time", 0);
  gtk_widget_set_hexpand (self->position_label, TRUE);
  gtk_widget_set_halign (self->position_label, GTK_ALIGN_START);
  gtk_widget_set_valign (self->position_label, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (times), self->position_label);
  self->right_label = pod_tick_label_new ("pod-player-time", 1);
  if (show_left < 0)
    show_left = g_settings_get_boolean (pod_settings (), "player-time-left");
  self->right_press = vibeos_pressable_new (self->right_label);
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (self->right_press), VIBEOS_RIPPLE_BOUNDED, 8);
  gtk_widget_add_css_class (self->right_press, "pod-player-time-press");
  set_label (self->right_press, show_left ? _("Show the whole length") : _("Show the time left"));
  g_signal_connect (self->right_press, "clicked", G_CALLBACK (on_right_clicked), self);
  gtk_box_append (GTK_BOX (times), self->right_press);
  gtk_box_append (GTK_BOX (controls), times);

  /* speed, back, play, forward, next */
  gtk_widget_add_css_class (row, "pod-player-buttons");
  self->speed_button = control_button ("pod-speed-symbolic", &self->speed_label);
  g_signal_connect (self->speed_button, "clicked", G_CALLBACK (on_speed_clicked), self);
  gtk_box_append (GTK_BOX (row), self->speed_button);
  self->rewind_button = control_button ("pod-rewind-symbolic", &self->rewind_label);
  g_signal_connect (self->rewind_button, "clicked", G_CALLBACK (on_rewind_clicked), self);
  gtk_box_append (GTK_BOX (row), self->rewind_button);
  self->play_image = gtk_image_new_from_icon_name ("pod-play-symbolic");
  gtk_image_set_pixel_size (GTK_IMAGE (self->play_image), 30);
  self->play_button = vibeos_pressable_new (self->play_image);
  gtk_widget_add_css_class (self->play_button, "pod-play-button");
  vibeos_pressable_set_fill_role (VIBEOS_PRESSABLE (self->play_button), VIBEOS_PRIMARY, FALSE);
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (self->play_button), VIBEOS_RIPPLE_CIRCLE, 36);
  gtk_widget_set_halign (self->play_button, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (self->play_button, GTK_ALIGN_CENTER);
  gtk_widget_set_hexpand (self->play_button, TRUE);
  g_signal_connect (self->play_button, "clicked", G_CALLBACK (on_play_clicked), self);
  gtk_box_append (GTK_BOX (row), self->play_button);
  self->forward_button = control_button ("pod-forward-symbolic", &self->forward_label);
  g_signal_connect (self->forward_button, "clicked", G_CALLBACK (on_forward_clicked), self);
  gtk_box_append (GTK_BOX (row), self->forward_button);
  self->skip_button = icon_button ("pod-skip-symbolic", _("Skip to the next episode"));
  gtk_widget_add_css_class (self->skip_button, "pod-control");
  gtk_widget_set_halign (self->skip_button, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (self->skip_button, GTK_ALIGN_CENTER);
  gtk_widget_set_hexpand (self->skip_button, TRUE);
  g_signal_connect (self->skip_button, "clicked", G_CALLBACK (on_skip_clicked), self);
  gtk_box_append (GTK_BOX (row), self->skip_button);
  gtk_box_append (GTK_BOX (controls), row);
  return controls;
}

static void
pod_full_player_dispose (GObject *object)
{
  PodFullPlayer *self = POD_FULL_PLAYER (object);

  g_signal_handlers_disconnect_by_data (player (), self);
  g_signal_handlers_disconnect_by_data (pod_settings (), self);
  if (self->episode)
    g_signal_handler_disconnect (self->episode, self->episode_changed_id);
  self->episode_changed_id = 0;
  g_clear_object (&self->episode);
  if (self->layout)
    g_signal_handlers_disconnect_by_data (self->layout, self);
  g_clear_object (&self->layout);
  g_clear_weak_pointer (&self->sheet);
  g_clear_pointer (&self->slide_anim, vibeos_anim_free);
  g_clear_pointer (&self->chapter_rows, g_ptr_array_unref);
  g_clear_pointer (&self->surface, gtk_widget_unparent);
  G_OBJECT_CLASS (pod_full_player_parent_class)->dispose (object);
}

static void
pod_full_player_class_init (PodFullPlayerClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = pod_full_player_dispose;
  widget_class->measure = pod_full_player_measure;
  widget_class->size_allocate = pod_full_player_size_allocate;
  widget_class->snapshot = pod_full_player_snapshot;
  widget_class->root = pod_full_player_root;
  widget_class->unroot = pod_full_player_unroot;
  gtk_widget_class_set_css_name (widget_class, "podfullplayer");
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_GROUP);
  full_signals[FULL_CLOSE] = g_signal_new ("close", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                           NULL, G_TYPE_NONE, 0);
}

static void
pod_full_player_init (PodFullPlayer *self)
{
  GtkWidget *overlay = gtk_overlay_new (), *column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);

  self->slide = 1;
  self->shown_second = -1;
  self->chapter_rows = g_ptr_array_new ();
  gtk_widget_set_overflow (GTK_WIDGET (self), GTK_OVERFLOW_HIDDEN);
  gtk_accessible_update_property (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Player"), -1);
  self->slide_anim = vibeos_anim_new (GTK_WIDGET (self), on_slide, self);

  gtk_box_append (GTK_BOX (column), build_top (self));
  self->body = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  self->pane_column = build_panes (self);
  gtk_widget_set_vexpand (self->pane_column, TRUE);
  gtk_widget_set_hexpand (self->pane_column, TRUE);
  gtk_box_append (GTK_BOX (self->body), self->pane_column);
  self->controls = build_controls (self);
  self->controls_clamp = vibeos_clamp_new (self->controls, 560);
  gtk_widget_set_hexpand (self->controls_clamp, TRUE);
  gtk_box_append (GTK_BOX (self->body), self->controls_clamp);
  self->clamp = vibeos_clamp_new (self->body, 640);
  gtk_widget_set_vexpand (self->clamp, TRUE);
  gtk_box_append (GTK_BOX (column), self->clamp);

  /* the snackbar over it: what the window would say under it (pod-window.c) shows here while it is open */
  gtk_overlay_set_child (GTK_OVERLAY (overlay), column);
  self->snackbar = vibeos_snackbar_new ();
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), self->snackbar);
  g_object_set_data (G_OBJECT (self), "pod-snackbar", self->snackbar);
  self->surface = overlay;
  gtk_widget_add_css_class (self->surface, "pod-full-player");
  gtk_widget_set_parent (self->surface, GTK_WIDGET (self));

  g_object_set_data (G_OBJECT (self), "pod-step", (gpointer) full_step);
  g_signal_connect_swapped (player (), "episode-changed", G_CALLBACK (on_player_episode), self);
  g_signal_connect_swapped (player (), "state-changed", G_CALLBACK (on_player_state), self);
  g_signal_connect (player (), "position", G_CALLBACK (on_player_position), self);
  g_signal_connect_swapped (player (), "chapters-changed", G_CALLBACK (on_player_chapters), self);
  g_signal_connect_swapped (player (), "sleep-changed", G_CALLBACK (on_player_sleep), self);
  g_signal_connect_swapped (pod_settings (), "changed::skip-forward", G_CALLBACK (update_skips), self);
  g_signal_connect_swapped (pod_settings (), "changed::skip-back", G_CALLBACK (update_skips), self);
  update_skips (self);
  on_page_changed (POD_PAGER (self->pager), self);
  apply_layout (self);
}

GtkWidget *
pod_full_player_new (void)
{
  return g_object_new (POD_TYPE_FULL_PLAYER, NULL);
}
