/* vg-tg-lottie: Lottie through rlottie (vg-tg-lottie.h) */
#include "vg-tg-lottie.h"

#include <math.h>
#include <rlottie_capi.h>
#include <string.h>

/* all frames kept up to this many of them at up to this many px a side; past it only the frame last drawn */
#define CACHE_ALL_FRAMES 120
#define CACHE_ALL_PX     160

struct _VgTgLottie {
  GObject           parent;
  Lottie_Animation *anim;
  guint             n_frames;
  double            fps;
  double            width, height;   /* dp */
  int               scale;
  gboolean          symbolic;
  guint             frame;
  GdkTexture      **frames;          /* n_frames of them, or one (the last drawn) */
  guint             last;            /* the frame in frames[0] when only one is kept */
  /* playing */
  GtkWidget        *widget;
  guint             tick;
  gulong            unmap;
  gint64            start;
  int               from, to;
  gboolean          loop;
};

static void vg_tg_lottie_paintable_init (GdkPaintableInterface *iface);
static void vg_tg_lottie_symbolic_init  (GtkSymbolicPaintableInterface *iface);

G_DEFINE_FINAL_TYPE_WITH_CODE (VgTgLottie, vg_tg_lottie, G_TYPE_OBJECT,
                               G_IMPLEMENT_INTERFACE (GDK_TYPE_PAINTABLE, vg_tg_lottie_paintable_init)
                               G_IMPLEMENT_INTERFACE (GTK_TYPE_SYMBOLIC_PAINTABLE, vg_tg_lottie_symbolic_init))

static gboolean
cache_all (VgTgLottie *self)
{
  return self->n_frames <= CACHE_ALL_FRAMES && MAX (self->width, self->height) * self->scale <= CACHE_ALL_PX;
}

static void
drop_frames (VgTgLottie *self)
{
  if (self->frames == NULL)
    return;
  for (guint i = 0; i < (cache_all (self) ? self->n_frames : 1); i++)
    g_clear_object (&self->frames[i]);
  g_clear_pointer (&self->frames, g_free);
}

static GdkTexture *
render (VgTgLottie *self, guint frame)
{
  int w = MAX (1, (int) ceil (self->width * self->scale)), h = MAX (1, (int) ceil (self->height * self->scale));
  gsize stride = (gsize) w * 4;
  guint32 *buffer = g_malloc0 (stride * h);
  g_autoptr (GBytes) bytes = NULL;
  /* rlottie draws premultiplied ARGB32 in the machine's byte order */
  lottie_animation_render (self->anim, frame, buffer, w, h, stride);
  bytes = g_bytes_new_take (buffer, stride * h);
  return gdk_memory_texture_new (w, h, G_BYTE_ORDER == G_LITTLE_ENDIAN ? GDK_MEMORY_B8G8R8A8_PREMULTIPLIED
                                                                         : GDK_MEMORY_A8R8G8B8_PREMULTIPLIED,
                                 bytes, stride);
}

static GdkTexture *
frame_texture (VgTgLottie *self)
{
  if (self->frames == NULL)
    self->frames = g_new0 (GdkTexture *, cache_all (self) ? self->n_frames : 1);
  if (cache_all (self))
    {
      if (self->frames[self->frame] == NULL)
        self->frames[self->frame] = render (self, self->frame);
      return self->frames[self->frame];
    }
  if (self->frames[0] == NULL || self->last != self->frame)
    {
      g_clear_object (&self->frames[0]);
      self->frames[0] = render (self, self->frame);
      self->last = self->frame;
    }
  return self->frames[0];
}

static void
lottie_snapshot_symbolic (GtkSymbolicPaintable *paintable, GdkSnapshot *snapshot, double width, double height,
                          const GdkRGBA *colors, gsize n_colors)
{
  VgTgLottie *self = VG_TG_LOTTIE (paintable);
  GdkTexture *texture = frame_texture (self);
  graphene_rect_t r = GRAPHENE_RECT_INIT (0, 0, width, height);
  if (!self->symbolic || n_colors == 0)
    {
      gtk_snapshot_append_scaled_texture (GTK_SNAPSHOT (snapshot), texture, GSK_SCALING_FILTER_LINEAR, &r);
      return;
    }
  gtk_snapshot_push_mask (GTK_SNAPSHOT (snapshot), GSK_MASK_MODE_ALPHA);
  gtk_snapshot_append_scaled_texture (GTK_SNAPSHOT (snapshot), texture, GSK_SCALING_FILTER_LINEAR, &r);
  gtk_snapshot_pop (GTK_SNAPSHOT (snapshot));
  gtk_snapshot_append_color (GTK_SNAPSHOT (snapshot), &colors[GTK_SYMBOLIC_COLOR_FOREGROUND], &r);
  gtk_snapshot_pop (GTK_SNAPSHOT (snapshot));
}

static void
lottie_snapshot (GdkPaintable *paintable, GdkSnapshot *snapshot, double width, double height)
{
  GdkRGBA black = { 0, 0, 0, 1 };
  lottie_snapshot_symbolic (GTK_SYMBOLIC_PAINTABLE (paintable), snapshot, width, height, &black, 1);
}

static int
lottie_width (GdkPaintable *paintable)
{
  return (int) ceil (VG_TG_LOTTIE (paintable)->width);
}

static int
lottie_height (GdkPaintable *paintable)
{
  return (int) ceil (VG_TG_LOTTIE (paintable)->height);
}

static GdkPaintableFlags
lottie_flags (GdkPaintable *paintable)
{
  return GDK_PAINTABLE_STATIC_SIZE;
}

static void
vg_tg_lottie_paintable_init (GdkPaintableInterface *iface)
{
  iface->snapshot = lottie_snapshot;
  iface->get_intrinsic_width = lottie_width;
  iface->get_intrinsic_height = lottie_height;
  iface->get_flags = lottie_flags;
}

static void
vg_tg_lottie_symbolic_init (GtkSymbolicPaintableInterface *iface)
{
  iface->snapshot_symbolic = lottie_snapshot_symbolic;
}

static void
vg_tg_lottie_dispose (GObject *object)
{
  VgTgLottie *self = VG_TG_LOTTIE (object);
  vg_tg_lottie_stop (self);
  drop_frames (self);
  G_OBJECT_CLASS (vg_tg_lottie_parent_class)->dispose (object);
}

static void
vg_tg_lottie_finalize (GObject *object)
{
  VgTgLottie *self = VG_TG_LOTTIE (object);
  if (self->anim != NULL)
    lottie_animation_destroy (self->anim);
  G_OBJECT_CLASS (vg_tg_lottie_parent_class)->finalize (object);
}

static void
vg_tg_lottie_class_init (VgTgLottieClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = vg_tg_lottie_dispose;
  G_OBJECT_CLASS (klass)->finalize = vg_tg_lottie_finalize;
}

static void
vg_tg_lottie_init (VgTgLottie *self)
{
  self->scale = 3;
}

/* gunzip a .tgs; NULL if it is not one */
static GBytes *
gunzip (GBytes *bytes)
{
  g_autoptr (GZlibDecompressor) z = g_zlib_decompressor_new (G_ZLIB_COMPRESSOR_FORMAT_GZIP);
  g_autoptr (GInputStream) raw = g_memory_input_stream_new_from_bytes (bytes);
  g_autoptr (GInputStream) in = g_converter_input_stream_new (raw, G_CONVERTER (z));
  g_autoptr (GOutputStream) out = g_memory_output_stream_new_resizable ();
  if (g_output_stream_splice (out, in, G_OUTPUT_STREAM_SPLICE_CLOSE_SOURCE | G_OUTPUT_STREAM_SPLICE_CLOSE_TARGET,
                              NULL, NULL) < 0)
    return NULL;
  return g_memory_output_stream_steal_as_bytes (G_MEMORY_OUTPUT_STREAM (out));
}

VgTgLottie *
vg_tg_lottie_new_from_bytes (GBytes *bytes, const char *key, double size)
{
  gsize len;
  const guint8 *data = g_bytes_get_data (bytes, &len);
  g_autoptr (GBytes) json = NULL;
  g_autofree char *text = NULL;
  Lottie_Animation *anim;
  VgTgLottie *self;
  size_t w = 0, h = 0;
  if (len >= 2 && data[0] == 0x1f && data[1] == 0x8b)
    {
      json = gunzip (bytes);
      if (json == NULL)
        return NULL;
      data = g_bytes_get_data (json, &len);
    }
  text = g_strndup ((const char *) data, len);   /* rlottie wants a C string */
  anim = lottie_animation_from_data (text, key, "");
  if (anim == NULL)
    return NULL;
  self = g_object_new (VG_TYPE_TG_LOTTIE, NULL);
  self->anim = anim;
  self->n_frames = MAX (1, lottie_animation_get_totalframe (anim));
  self->fps = lottie_animation_get_framerate (anim);
  if (self->fps <= 0)
    self->fps = 60;
  lottie_animation_get_size (anim, &w, &h);
  self->width = size;
  self->height = (w > 0 && h > 0) ? size * h / w : size;
  return self;
}

VgTgLottie *
vg_tg_lottie_new_from_resource (const char *path, double size)
{
  g_autoptr (GBytes) bytes = g_resources_lookup_data (path, G_RESOURCE_LOOKUP_FLAGS_NONE, NULL);
  if (bytes == NULL)
    return NULL;
  return vg_tg_lottie_new_from_bytes (bytes, path, size);
}

void
vg_tg_lottie_set_symbolic (VgTgLottie *self, gboolean symbolic)
{
  if (self->symbolic == !!symbolic)
    return;
  self->symbolic = !!symbolic;
  gdk_paintable_invalidate_contents (GDK_PAINTABLE (self));
}

void
vg_tg_lottie_set_scale (VgTgLottie *self, int scale)
{
  scale = MAX (1, scale);
  if (scale == self->scale)
    return;
  drop_frames (self);
  self->scale = scale;
  gdk_paintable_invalidate_contents (GDK_PAINTABLE (self));
}

guint
vg_tg_lottie_get_n_frames (VgTgLottie *self)
{
  return self->n_frames;
}

double
vg_tg_lottie_get_fps (VgTgLottie *self)
{
  return self->fps;
}

guint
vg_tg_lottie_get_frame (VgTgLottie *self)
{
  return self->frame;
}

void
vg_tg_lottie_set_frame (VgTgLottie *self, guint frame)
{
  frame = MIN (frame, self->n_frames - 1);
  if (frame == self->frame)
    return;
  self->frame = frame;
  gdk_paintable_invalidate_contents (GDK_PAINTABLE (self));
}

GdkTexture *
vg_tg_lottie_get_texture (VgTgLottie *self)
{
  return frame_texture (self);
}

static gboolean
on_tick (GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
  VgTgLottie *self = data;
  gint64 now = gdk_frame_clock_get_frame_time (clock);
  int span = ABS (self->to - self->from);
  int step;
  if (self->start == 0)
    self->start = now;
  step = (int) floor ((now - self->start) / 1e6 * self->fps);
  if (step > span)
    {
      if (!self->loop)
        {
          vg_tg_lottie_set_frame (self, self->to);
          self->tick = 0;
          vg_tg_lottie_stop (self);
          return G_SOURCE_REMOVE;
        }
      self->start = now;
      step = 0;
    }
  vg_tg_lottie_set_frame (self, self->from + (self->to >= self->from ? step : -step));
  return G_SOURCE_CONTINUE;
}

static void
on_unmap (GtkWidget *widget, gpointer data)
{
  vg_tg_lottie_stop (data);
}

void
vg_tg_lottie_play (VgTgLottie *self, GtkWidget *widget, int from, int to, gboolean loop)
{
  vg_tg_lottie_stop (self);
  self->from = from < 0 ? (int) self->n_frames - 1 : MIN (from, (int) self->n_frames - 1);
  self->to = to < 0 ? (int) self->n_frames - 1 : MIN (to, (int) self->n_frames - 1);
  self->loop = loop;
  self->start = 0;
  vg_tg_lottie_set_scale (self, gtk_widget_get_scale_factor (widget));
  vg_tg_lottie_set_frame (self, self->from);
  if (!gtk_widget_get_mapped (widget) || self->from == self->to)
    {
      vg_tg_lottie_set_frame (self, self->to);
      return;
    }
  self->widget = widget;
  g_object_add_weak_pointer (G_OBJECT (widget), (gpointer *) &self->widget);
  self->unmap = g_signal_connect (widget, "unmap", G_CALLBACK (on_unmap), self);
  self->tick = gtk_widget_add_tick_callback (widget, on_tick, self, NULL);
}

void
vg_tg_lottie_stop (VgTgLottie *self)
{
  if (self->widget != NULL)
    {
      if (self->tick != 0)
        gtk_widget_remove_tick_callback (self->widget, self->tick);
      g_clear_signal_handler (&self->unmap, self->widget);
      g_object_remove_weak_pointer (G_OBJECT (self->widget), (gpointer *) &self->widget);
      self->widget = NULL;
    }
  self->tick = 0;
  self->unmap = 0;
}

gboolean
vg_tg_lottie_is_playing (VgTgLottie *self)
{
  return self->widget != NULL && self->tick != 0;
}
