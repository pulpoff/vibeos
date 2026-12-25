/* The call screen's moving gradient (vg-call-background.h). Telegram's numbers are the design spec's A5 §C.6
 * (VoIpGradientLayout.java): the layers' colours, the 12 s turn, the 12 s and 24 s colour cycles, the 400 ms green
 * reveal, the 500 ms orange-red, the pause 10 s after connecting at the next 0° or 180°.
 *
 * Each layer is Telegram's 4-colour wallpaper gradient (MotionBackgroundDrawable, not in the spec's checkout): the
 * colours at four points, blended by how near each is, with a slight swirl about the centre. It is made once, small
 * (60 by 80), and drawn scaled up with a linear filter: a soft gradient loses nothing by it. */
#include "vg-call-background.h"

#include <math.h>
#include <string.h>

#define LAYER_W        60
#define LAYER_H        80
#define TURN_US        (12 * G_USEC_PER_SEC)   /* one turn */
#define CALLING_US     (12 * G_USEC_PER_SEC)   /* blue-violet's pulse while connecting */
#define CONNECTED_US   (24 * G_USEC_PER_SEC)   /* blue-green and blue-violet in turn, connected */
#define REVEAL_US      (400 * 1000)
#define BAD_US         (500 * 1000)
#define PAUSE_US       (10 * G_USEC_PER_SEC)  /* still, so long after connecting (or the last touch) */
#define FRAME_US       (33 * 1000)            /* 30 frames a second at most */

enum { BLUE_VIOLET, BLUE_GREEN, GREEN, ORANGE_RED, N_LAYERS };

/* c1..c4 of each layer (VoIpGradientLayout.java:98-115, the main ones) */
static const guint32 colours[N_LAYERS][4] = {
  { 0xB456D8, 0x8148EC, 0x20A4D7, 0x3F8BEA },
  { 0x4576E9, 0x3B7AF1, 0x08B0A3, 0x17AAE4 },
  { 0x07A9AC, 0x07BA63, 0xA9CC66, 0x5AB147 },
  { 0xE86958, 0xE7618F, 0xDB904C, 0xDE7238 },
};

/* where the four colours sit (the wallpaper gradient's first phase) */
static const float points[4][2] = { { 0.80f, 0.10f }, { 0.35f, 0.25f }, { 0.20f, 0.90f }, { 0.65f, 0.75f } };

struct _VgCallBackground {
  GtkWidget parent;
  VgCallBackgroundState state, previous;
  gint64 changed;               /* when the state changed (µs, monotonic) */
  gint64 origin;                /* the clock's start */
  gint64 stopped;               /* when it stopped moving; 0 while it moves */
  gint64 still;                 /* the time it has stood still, taken off the clock */
  gint64 touched;               /* the last touch */
  gint64 drawn;                 /* the last frame asked for */
  guint tick;
  double reveal_x, reveal_y;
};

G_DEFINE_FINAL_TYPE (VgCallBackground, vg_call_background, GTK_TYPE_WIDGET)

static GdkTexture *layers[N_LAYERS];

static GdkTexture *
make_layer (const guint32 c[4])
{
  guint8 *pixels = g_malloc (LAYER_W * LAYER_H * 4);
  g_autoptr (GBytes) bytes = NULL;

  for (int y = 0; y < LAYER_H; y++)
    for (int x = 0; x < LAYER_W; x++)
      {
        float dx = (float) x / LAYER_W - 0.5f, dy = (float) y / LAYER_H - 0.5f;
        float swirl = 0.35f * sqrtf (dx * dx + dy * dy), theta = swirl * swirl * 6.4f;
        float px = CLAMP (0.5f + dx * cosf (theta) - dy * sinf (theta), 0, 1);
        float py = CLAMP (0.5f + dx * sinf (theta) + dy * cosf (theta), 0, 1);
        float sum = 0, r = 0, g = 0, b = 0;
        guint8 *p = pixels + (y * LAYER_W + x) * 4;

        for (int i = 0; i < 4; i++)
          {
            float ex = px - points[i][0], ey = py - points[i][1];
            float w = MAX (0.0f, 0.9f - sqrtf (ex * ex + ey * ey));

            w = w * w * w * w;
            sum += w;
            r += w * ((c[i] >> 16) & 0xff);
            g += w * ((c[i] >> 8) & 0xff);
            b += w * (c[i] & 0xff);
          }
        if (sum <= 0)
          sum = 1;
        p[0] = (guint8) CLAMP (r / sum, 0, 255);
        p[1] = (guint8) CLAMP (g / sum, 0, 255);
        p[2] = (guint8) CLAMP (b / sum, 0, 255);
        p[3] = 255;
      }
  bytes = g_bytes_new_take (pixels, LAYER_W * LAYER_H * 4);
  return gdk_memory_texture_new (LAYER_W, LAYER_H, GDK_MEMORY_R8G8B8A8, bytes, LAYER_W * 4);
}

/* keyframes evenly over a cycle, straight between them (Android's ValueAnimator.ofFloat, linear) */
static double
keyframes (const double *v, int n, gint64 t, gint64 cycle)
{
  double f = (double) (t % cycle) / cycle * (n - 1);
  int i = MIN ((int) f, n - 2);

  return v[i] + (v[i + 1] - v[i]) * (f - i);
}

static gboolean
animations_on (VgCallBackground *self)
{
  gboolean on = TRUE;

  g_object_get (gtk_widget_get_settings (GTK_WIDGET (self)), "gtk-enable-animations", &on, NULL);
  return on;
}

static gint64
now_of (VgCallBackground *self)
{
  return self->stopped ? self->stopped : g_get_monotonic_time ();
}

/* the clock that turns the gradient: the time it moved */
static gint64
running (VgCallBackground *self)
{
  return animations_on (self) ? MAX (0, now_of (self) - self->origin - self->still) : 0;
}

static void
alphas (VgCallBackgroundState state, gint64 since, gint64 clock, double a[N_LAYERS])
{
  static const double pulse[] = { 1, 0, 1 }, blue_green[] = { 0, 1, 1, 1, 0 }, blue_violet[] = { 0, 0, 1, 0, 0 };

  memset (a, 0, sizeof (double) * N_LAYERS);
  if (state == VG_CALL_BACKGROUND_CALLING)
    {
      a[BLUE_GREEN] = 1;
      a[BLUE_VIOLET] = keyframes (pulse, G_N_ELEMENTS (pulse), clock, CALLING_US);
      return;
    }
  a[GREEN] = 1;
  a[BLUE_GREEN] = keyframes (blue_green, G_N_ELEMENTS (blue_green), MAX (0, since), CONNECTED_US);
  a[BLUE_VIOLET] = keyframes (blue_violet, G_N_ELEMENTS (blue_violet), MAX (0, since), CONNECTED_US);
}

static void
draw_layers (GtkSnapshot *snapshot, const double a[N_LAYERS], double orange, const graphene_rect_t *rect)
{
  for (int i = 0; i < N_LAYERS; i++)
    {
      double alpha = i == ORANGE_RED ? orange : a[i];

      /* orange-red, all there, hides the rest */
      if (alpha <= 0.001 || (orange >= 0.999 && i != ORANGE_RED))
        continue;
      if (alpha < 0.999)
        gtk_snapshot_push_opacity (snapshot, alpha);
      gtk_snapshot_append_scaled_texture (snapshot, layers[i], GSK_SCALING_FILTER_LINEAR, rect);
      if (alpha < 0.999)
        gtk_snapshot_pop (snapshot);
    }
}

static void
vg_call_background_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VgCallBackground *self = VG_CALL_BACKGROUND (widget);
  double w = gtk_widget_get_width (widget), h = gtk_widget_get_height (widget);
  double k = sqrt (w * w + h * h) / MAX (1, MIN (w, h));   /* turned any way, it still covers the screen */
  gint64 clock = running (self), now = now_of (self), since = now - self->changed;
  double a[N_LAYERS], orange = 0, angle = fmod ((double) clock / TURN_US * 360, 360);
  graphene_rect_t rect = GRAPHENE_RECT_INIT (-w * k / 2, -h * k / 2, w * k, h * k);
  gboolean reveal = self->state != VG_CALL_BACKGROUND_CALLING && self->previous == VG_CALL_BACKGROUND_CALLING &&
                    since < REVEAL_US && animations_on (self);

  if (w <= 0 || h <= 0)
    return;
  if (self->state == VG_CALL_BACKGROUND_BAD)
    orange = animations_on (self) ? MIN (1, (double) since / BAD_US) : 1;
  else if (self->previous == VG_CALL_BACKGROUND_BAD && animations_on (self))
    orange = MAX (0, 1 - (double) since / BAD_US);
  gtk_snapshot_push_clip (snapshot, &GRAPHENE_RECT_INIT (0, 0, w, h));
  gtk_snapshot_save (snapshot);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (w / 2, h / 2));
  gtk_snapshot_rotate (snapshot, angle);
  if (reveal)
    {
      /* the calling colours, and the connected ones in a circle growing out of the picture to the farthest corner */
      double far = hypot (MAX (self->reveal_x, w - self->reveal_x), MAX (self->reveal_y, h - self->reveal_y));
      double r = far * since / REVEAL_US;
      GskRoundedRect circle;

      alphas (VG_CALL_BACKGROUND_CALLING, 0, clock, a);
      draw_layers (snapshot, a, 0, &rect);
      gtk_snapshot_restore (snapshot);
      gtk_snapshot_save (snapshot);
      gsk_rounded_rect_init_from_rect (&circle,
                                       &GRAPHENE_RECT_INIT (self->reveal_x - r, self->reveal_y - r, 2 * r, 2 * r), r);
      gtk_snapshot_push_rounded_clip (snapshot, &circle);
      gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (w / 2, h / 2));
      gtk_snapshot_rotate (snapshot, angle);
      alphas (self->state, since, clock, a);
      draw_layers (snapshot, a, orange, &rect);
      gtk_snapshot_pop (snapshot);
    }
  else
    {
      alphas (self->state, since, clock, a);
      draw_layers (snapshot, a, orange, &rect);
    }
  gtk_snapshot_restore (snapshot);
  gtk_snapshot_pop (snapshot);
}

/* ---- moving and standing still ---- */

static gboolean
on_tick (GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
  VgCallBackground *self = VG_CALL_BACKGROUND (widget);
  gint64 now = g_get_monotonic_time ();

  /* connected and untouched for 10 s: still, the next time it is upright or upside down */
  if (self->state != VG_CALL_BACKGROUND_CALLING && now - MAX (self->touched, self->changed) > PAUSE_US)
    {
      double angle = fmod ((double) running (self) / TURN_US * 360, 360);

      if ((angle >= 0 && angle <= 2) || (angle >= 180 && angle <= 182))
        {
          self->stopped = now;
          self->tick = 0;
          gtk_widget_queue_draw (widget);
          return G_SOURCE_REMOVE;
        }
    }
  if (now - self->drawn >= FRAME_US)
    {
      self->drawn = now;
      gtk_widget_queue_draw (widget);
    }
  return G_SOURCE_CONTINUE;
}

static void
move (VgCallBackground *self)
{
  gint64 now = g_get_monotonic_time ();

  if (self->stopped)
    {
      self->still += now - self->stopped;
      self->stopped = 0;
    }
  if (!self->tick && animations_on (self))
    self->tick = gtk_widget_add_tick_callback (GTK_WIDGET (self), on_tick, NULL, NULL);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
vg_call_background_dispose (GObject *object)
{
  VgCallBackground *self = VG_CALL_BACKGROUND (object);

  if (self->tick)
    gtk_widget_remove_tick_callback (GTK_WIDGET (self), self->tick);
  self->tick = 0;
  G_OBJECT_CLASS (vg_call_background_parent_class)->dispose (object);
}

static void
vg_call_background_class_init (VgCallBackgroundClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = vg_call_background_dispose;
  GTK_WIDGET_CLASS (klass)->snapshot = vg_call_background_snapshot;
  gtk_widget_class_set_css_name (GTK_WIDGET_CLASS (klass), "vg-call-background");
  for (int i = 0; i < N_LAYERS; i++)
    layers[i] = make_layer (colours[i]);
}

static void
vg_call_background_init (VgCallBackground *self)
{
  self->origin = self->changed = self->touched = g_get_monotonic_time ();
  self->state = self->previous = VG_CALL_BACKGROUND_CALLING;
  gtk_widget_set_can_target (GTK_WIDGET (self), FALSE);
  move (self);
}

GtkWidget *
vg_call_background_new (void)
{
  return g_object_new (VG_TYPE_CALL_BACKGROUND, NULL);
}

void
vg_call_background_set_state (VgCallBackground *self, VgCallBackgroundState state)
{
  g_return_if_fail (VG_IS_CALL_BACKGROUND (self));
  if (self->state == state)
    return;
  self->previous = self->state;
  self->state = state;
  self->changed = g_get_monotonic_time ();
  move (self);
}

void
vg_call_background_set_reveal_center (VgCallBackground *self, double x, double y)
{
  g_return_if_fail (VG_IS_CALL_BACKGROUND (self));
  self->reveal_x = x;
  self->reveal_y = y;
}

void
vg_call_background_poke (VgCallBackground *self)
{
  g_return_if_fail (VG_IS_CALL_BACKGROUND (self));
  self->touched = g_get_monotonic_time ();
  if (self->stopped || !self->tick)
    move (self);
}

gboolean
vg_call_background_moving (VgCallBackground *self)
{
  g_return_val_if_fail (VG_IS_CALL_BACKGROUND (self), FALSE);
  return self->tick != 0;
}
