/* vg-tg-wallpaper: a chat's background (vg-tg-wallpaper.h). The gradient's places are MotionBackgroundDrawable's
 * (the native generateGradient's eight points); its colours are mixed by inverse distance, as ref-render.py does (the
 * native mixing is not in the checkout: the spec's GUESS). */
#include "vg-tg-wallpaper.h"
#include "vg-tg-motion.h"
#include "vg-tg-theme.h"

#include <math.h>
#include <vibeos.h>

#define GRAD_W        60
#define STEP_MS       500
#define PATTERN_ALPHA 0.34f
#define PATTERN_W     1440.0
#define PATTERN_H     2960.0
#define PATTERN       "/vibeos/VibeGram/tg/wallpaper/default_pattern.svg"

static const double places[8][2] = {
  { 0.80, 0.10 }, { 0.60, 0.20 }, { 0.35, 0.25 }, { 0.25, 0.60 },
  { 0.20, 0.90 }, { 0.40, 0.80 }, { 0.65, 0.75 }, { 0.75, 0.40 },
};
static const guint32 colours[4] = { 0xdbddbb, 0x6ba587, 0xd5d88d, 0x88b884 };

/* the pattern at one size, for every chat page: made once on a worker */
typedef struct {
  int         w, h;
  GdkTexture *texture;        /* NULL until made */
  GTask      *task;
  GSList     *waiting;        /* VgTgWallpaper (weak) */
} Pattern;

static Pattern pattern;

struct _VgTgWallpaper {
  GtkWidget   parent;
  int         phase;          /* the places the colours go to: colour i at (phase + 2 i) mod 8 */
  double      move;           /* 0..1 of the way there from phase - 1 (1: at rest) */
  VgTgAnim   *step;
  GdkTexture *gradient;
  int         gradient_h;
  double      gradient_at;    /* phase + move it was made for; -1: none */
  /* at rest, the gradient and the pattern over it made one picture once (a soft light blend of the whole screen is
   * dear on a CPU renderer, and needless on a GPU's every frame) */
  GdkTexture *composite;
  int         composite_w, composite_h;
  double      composite_at, composite_scale;
  GdkTexture *composite_pattern;     /* the pattern it was made with (not held) */
};

G_DEFINE_FINAL_TYPE (VgTgWallpaper, vg_tg_wallpaper, GTK_TYPE_WIDGET)

static gboolean
motion (void)
{
  return vg_tg_mode () == VG_TG_DAY;
}

/* ---- the gradient ---- */

static void
place_of (int colour, double at, double *x, double *y)
{
  int from = ((int) floor (at) + 2 * colour) % 8, to = (from + 1) % 8;
  double t = at - floor (at);

  *x = places[from][0] + (places[to][0] - places[from][0]) * t;
  *y = places[from][1] + (places[to][1] - places[from][1]) * t;
}

static GdkTexture *
make_gradient (double at, int h)
{
  g_autoptr (GBytes) bytes = NULL;
  guint8 *data = g_malloc (GRAD_W * h * 3);
  double px[4], py[4];

  for (int k = 0; k < 4; k++)
    place_of (k, at, &px[k], &py[k]);
  for (int y = 0; y < h; y++)
    for (int x = 0; x < GRAD_W; x++)
      {
        double u = x / (GRAD_W - 1.0), v = y / (h - 1.0), w[4], sum = 0, c[3] = { 0 };

        for (int k = 0; k < 4; k++)
          {
            double d = (u - px[k]) * (u - px[k]) + (v - py[k]) * (v - py[k]);

            w[k] = 1.0 / pow (MAX (d, 1e-4), 1.5);
            sum += w[k];
          }
        for (int k = 0; k < 4; k++)
          for (int ch = 0; ch < 3; ch++)
            c[ch] += ((colours[k] >> (16 - 8 * ch)) & 0xff) * w[k] / sum;
        for (int ch = 0; ch < 3; ch++)
          data[(y * GRAD_W + x) * 3 + ch] = (guint8) CLAMP (round (c[ch]), 0, 255);
      }
  bytes = g_bytes_new_take (data, GRAD_W * h * 3);
  return gdk_memory_texture_new (GRAD_W, h, GDK_MEMORY_R8G8B8, bytes, GRAD_W * 3);
}

/* ---- the pattern ---- */

static void
make_pattern (GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  int *size = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GdkPixbuf) pixbuf = gdk_pixbuf_new_from_resource_at_scale (PATTERN, size[0], size[1], FALSE, &error);

  if (!pixbuf)
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }
  G_GNUC_BEGIN_IGNORE_DEPRECATIONS
  g_task_return_pointer (task, gdk_texture_new_for_pixbuf (pixbuf), g_object_unref);
  G_GNUC_END_IGNORE_DEPRECATIONS
}

static void
on_pattern (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  GdkTexture *texture = g_task_propagate_pointer (G_TASK (result), &error);
  int *size = g_task_get_task_data (G_TASK (result));

  if (G_TASK (result) != pattern.task)
    {
      /* made for a size no longer wanted */
      g_clear_object (&texture);
      return;
    }
  g_clear_object (&pattern.task);
  if (!texture)
    {
      g_warning ("vg-tg-wallpaper: no pattern at %dx%d: %s", size[0], size[1], error->message);
      return;
    }
  g_clear_object (&pattern.texture);
  pattern.texture = texture;
  for (GSList *l = pattern.waiting; l; l = l->next)
    {
      g_autoptr (GtkWidget) widget = g_weak_ref_get (l->data);

      if (widget)
        gtk_widget_queue_draw (widget);
      g_weak_ref_clear (l->data);
      g_free (l->data);
    }
  g_clear_pointer (&pattern.waiting, g_slist_free);
}

/* the pattern covering w x h device pixels made, unless it is already (or is being made) */
static void
pattern_start (int w, int h)
{
  double scale = MAX (w / PATTERN_W, h / PATTERN_H);
  int pw = (int) ceil (PATTERN_W * scale), ph = (int) ceil (PATTERN_H * scale);

  if (pattern.w != pw || pattern.h != ph)
    {
      int *size = g_new (int, 2);

      pattern.w = size[0] = pw;
      pattern.h = size[1] = ph;
      g_clear_object (&pattern.texture);
      g_clear_object (&pattern.task);
      pattern.task = g_task_new (NULL, NULL, on_pattern, NULL);
      g_task_set_task_data (pattern.task, size, g_free);
      g_task_run_in_thread (pattern.task, make_pattern);
    }
}

/* the pattern covering w x h device pixels, or NULL while it is made (the widget drawn again once it is) */
static GdkTexture *
pattern_for (VgTgWallpaper *self, int w, int h)
{
  GWeakRef *ref;

  pattern_start (w, h);
  if (pattern.texture)
    return pattern.texture;
  ref = g_new0 (GWeakRef, 1);
  g_weak_ref_init (ref, self);
  pattern.waiting = g_slist_prepend (pattern.waiting, ref);
  return NULL;
}

/* ---- the widget ---- */

/* the gradient, the pattern in soft light over it, and the pattern again faintly */
static void
layers (VgTgWallpaper *self, GtkSnapshot *snapshot, GdkTexture *texture, int w, int h, double scale)
{
  graphene_rect_t bounds = GRAPHENE_RECT_INIT (0, 0, w, h);
  double pw = gdk_texture_get_width (texture) / scale, ph = gdk_texture_get_height (texture) / scale;

  gtk_snapshot_push_blend (snapshot, GSK_BLEND_MODE_SOFT_LIGHT);
  gtk_snapshot_append_scaled_texture (snapshot, self->gradient, GSK_SCALING_FILTER_LINEAR, &bounds);
  gtk_snapshot_pop (snapshot);
  gtk_snapshot_push_opacity (snapshot, PATTERN_ALPHA);
  gtk_snapshot_push_clip (snapshot, &bounds);
  gtk_snapshot_append_texture (snapshot, texture, &GRAPHENE_RECT_INIT ((w - pw) / 2, (h - ph) / 2, pw, ph));
  gtk_snapshot_pop (snapshot);
  gtk_snapshot_pop (snapshot);
  gtk_snapshot_pop (snapshot);
}

static void
vg_tg_wallpaper_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VgTgWallpaper *self = VG_TG_WALLPAPER (widget);
  int w = gtk_widget_get_width (widget), h = gtk_widget_get_height (widget);
  double scale = gtk_widget_get_scale_factor (widget);
  graphene_rect_t bounds = GRAPHENE_RECT_INIT (0, 0, w, h);
  GdkTexture *texture;

  if (w <= 0 || h <= 0)
    return;
  {
    GtkNative *native = gtk_widget_get_native (widget);
    GdkSurface *surface = native ? gtk_native_get_surface (native) : NULL;

    if (surface)
      scale = gdk_surface_get_scale (surface);
  }
  if (!motion ())
    {
      GdkRGBA plain = vg_tg_color (VG_TG_CHAT_WALLPAPER);

      gtk_snapshot_append_color (snapshot, &plain, &bounds);
      return;
    }
  {
    int gh = MAX (2, (int) round (GRAD_W * (double) h / w));
    double at = self->phase - 1 + self->move;

    if (!self->gradient || self->gradient_h != gh || self->gradient_at != at)
      {
        g_clear_object (&self->gradient);
        self->gradient = make_gradient (at < 0 ? at + 8 : at, gh);
        self->gradient_h = gh;
        self->gradient_at = at;
      }
  }
  texture = pattern_for (self, (int) ceil (w * scale), (int) ceil (h * scale));
  if (!texture)
    {
      gtk_snapshot_append_scaled_texture (snapshot, self->gradient, GSK_SCALING_FILTER_LINEAR, &bounds);
      return;
    }
  if (self->move >= 1)
    {
      GtkNative *native = gtk_widget_get_native (widget);
      GskRenderer *renderer = native ? gtk_native_get_renderer (native) : NULL;

      if (self->composite && (self->composite_w != w || self->composite_h != h || self->composite_scale != scale ||
                              self->composite_at != self->gradient_at || self->composite_pattern != texture))
        g_clear_object (&self->composite);
      if (!self->composite && renderer)
        {
          GtkSnapshot *s = gtk_snapshot_new ();
          GskRenderNode *node;

          gtk_snapshot_scale (s, scale, scale);
          layers (self, s, texture, w, h, scale);
          node = gtk_snapshot_free_to_node (s);
          if (node)
            {
              self->composite = gsk_renderer_render_texture (
                renderer, node, &GRAPHENE_RECT_INIT (0, 0, ceil (w * scale), ceil (h * scale)));
              gsk_render_node_unref (node);
            }
          self->composite_w = w;
          self->composite_h = h;
          self->composite_scale = scale;
          self->composite_at = self->gradient_at;
          self->composite_pattern = texture;
        }
      if (self->composite)
        {
          gtk_snapshot_append_texture (snapshot, self->composite,
                                       &GRAPHENE_RECT_INIT (0, 0, ceil (w * scale) / scale, ceil (h * scale) / scale));
          return;
        }
    }
  layers (self, snapshot, texture, w, h, scale);
}

static void
vg_tg_wallpaper_unmap (GtkWidget *widget)
{
  /* a page under another keeps no full screen picture */
  g_clear_object (&VG_TG_WALLPAPER (widget)->composite);
  GTK_WIDGET_CLASS (vg_tg_wallpaper_parent_class)->unmap (widget);
}

static void
on_restyle (VgTgWallpaper *self)
{
  g_clear_object (&self->composite);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
on_step (VgTgAnim *anim, double value, gpointer data)
{
  VgTgWallpaper *self = data;

  self->move = value;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
vg_tg_wallpaper_step (VgTgWallpaper *self)
{
  gboolean animations;

  g_return_if_fail (VG_IS_TG_WALLPAPER (self));
  if (!motion ())
    return;
  g_object_get (gtk_widget_get_settings (GTK_WIDGET (self)), "gtk-enable-animations", &animations, NULL);
  self->phase = (self->phase + 1) % 8;
  if (animations)
    vg_tg_anim_start (self->step, 0, 1, STEP_MS, 0, VG_TG_DEFAULT);
  else
    on_step (self->step, 1, self);
}

static void
vg_tg_wallpaper_dispose (GObject *object)
{
  VgTgWallpaper *self = VG_TG_WALLPAPER (object);

  g_clear_pointer (&self->step, vg_tg_anim_free);
  g_clear_object (&self->gradient);
  g_clear_object (&self->composite);
  G_OBJECT_CLASS (vg_tg_wallpaper_parent_class)->dispose (object);
}

static void
vg_tg_wallpaper_class_init (VgTgWallpaperClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  object_class->dispose = vg_tg_wallpaper_dispose;
  widget_class->snapshot = vg_tg_wallpaper_snapshot;
  widget_class->unmap = vg_tg_wallpaper_unmap;
  gtk_widget_class_set_css_name (widget_class, "tg-wallpaper");
}

static void
vg_tg_wallpaper_init (VgTgWallpaper *self)
{
  /* at rest on phase 0: the colours on places 0, 2, 4 and 6 (ref-render.py's) */
  self->phase = 0;
  self->move = 1;
  self->gradient_at = -1;
  self->step = vg_tg_anim_new (GTK_WIDGET (self), on_step, self);
  gtk_widget_set_can_target (GTK_WIDGET (self), FALSE);
  g_signal_connect_object (vibeos_theme_get_default (), "changed", G_CALLBACK (on_restyle), self, G_CONNECT_SWAPPED);
}

static gboolean
warm_tick (GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
  int w = gtk_widget_get_width (widget), h = gtk_widget_get_height (widget);
  GtkNative *native = gtk_widget_get_native (widget);
  GdkSurface *surface = native ? gtk_native_get_surface (native) : NULL;
  double scale = surface ? gdk_surface_get_scale (surface) : gtk_widget_get_scale_factor (widget);

  if (w <= 0 || h <= 0)
    return G_SOURCE_CONTINUE;
  if (motion ())
    pattern_start ((int) ceil (w * scale), (int) ceil (h * scale));
  return G_SOURCE_REMOVE;
}

void
vg_tg_wallpaper_warm (GtkWidget *window)
{
  g_return_if_fail (GTK_IS_WIDGET (window));
  gtk_widget_add_tick_callback (window, warm_tick, NULL, NULL);
}

GtkWidget *
vg_tg_wallpaper_new (void)
{
  return g_object_new (VG_TYPE_TG_WALLPAPER, NULL);
}

gboolean
vg_tg_wallpaper_ready (void)
{
  return pattern.texture != NULL && pattern.task == NULL;
}
