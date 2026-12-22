/* vg-warm: the GPU's programs and the fonts made ready before the screen needs them (vg-warm.h).
 * VIBEGRAM_WARM_TRACE=1 prints each step's time.
 *
 * GTK's renderers make a GPU program (GL) or pipeline (Vulkan) for each kind of drawing (a colour, a rounded one, a
 * border, a shadow, text, a picture, a mask, an offscreen's result; each under no clip, a rectangle's or a rounded
 * one, in the colour states it meets; and for Vulkan, for the format drawn into) the first time a frame has it. GL's
 * are made again in every process: Mesa keeps them compiled on disk, but loading and linking each still takes
 * milliseconds on a phone, so the frame that first showed the jump button's shadow as a chat's scroll began was late
 * (11-14 ms on the Mi Pad with GL). Vulkan's come from GTK's store on disk, but are made in the frame all the same.
 *
 * So, half a second after the first window is on screen, each kind of drawing VibeGram's own widgets, libvibeos's and
 * GTK's do (no blur or colour matrix: none of them uses one) is drawn once under each kind of clip, through the same
 * helpers as the bubbles' (vg-draw) and with pictures in the decoders' formats (vg-media), one kind under one clip a
 * step, each step making a program or two at most:
 *  - with GTK 4.22 or later, in the window's own frames, one step a frame, in a small widget in the middle of the
 *    window's content, drawn over and then pasted back over with what was under it (gtk_snapshot_push_copy and
 *    _append_paste: GSK draws the window's nodes under it there again; in two halves, so that GSK's occlusion pass
 *    does not leave the step out: vg_warm_area_snapshot), so nothing shows; drawn into the window
 *    itself, as the chat's drawing is, Vulkan's pipelines are those for the window's format (an offscreen's is
 *    another: the warm-up's were not the window's, and three were still made as a chat scrolled on the Mi Pad);
 *    with Vulkan, then each step again in an offscreen in the window, for the offscreen's format (a fade's);
 *  - before 4.22, off screen with the window's renderer, a step in each idle of the main loop at low priority (GL's
 *    programs are the same for any format).
 * The same for GL and Vulkan, whichever GTK chose; nothing with GTK's CPU renderer (cairo), which has none to make. */
#include "vg-warm.h"

#include "vg-app.h"
#include "vg-config.h"
#include "vg-draw.h"

#include <math.h>
#if VG_HAVE_VULKAN
#include <dlfcn.h>
#include <vulkan/vulkan_core.h>
#endif

#define SIZE  96        /* the frame, dp */
#define DELAY 500       /* ms after the window is mapped */

#if GTK_CHECK_VERSION (4, 22, 0)
#define IN_WINDOW 1
#endif

enum { CLIP_NONE, CLIP_RECT, CLIP_ROUNDED, N_CLIPS };
#define ALL_CLIPS (1 << CLIP_NONE | 1 << CLIP_RECT | 1 << CLIP_ROUNDED)

typedef struct _Warm Warm;
typedef void (*DrawFunc) (Warm *w, GtkSnapshot *s, GtkWidget *widget);

struct _Warm {
  GtkWidget  *window;   /* weak */
  GtkWidget  *area;     /* the widget drawn in, in the window (IN_WINDOW) */
  GdkFrameClock *clock;
  GdkTexture *pictures[3];
  guint       step, n_steps;
  gboolean    drawn;    /* the step drawn in this frame */
  gint64      began;    /* its drawing began */
  double      spent, longest;
  guint       id;
  gulong      before_id, layout_id, after_id;
};

static double      warm_ms;
static const char *warm_skipped;

#ifdef IN_WINDOW
/* the widget the steps are drawn in, over the window's content: below, with the steps in the window's frames */
#define VG_TYPE_WARM_AREA (vg_warm_area_get_type ())
G_DECLARE_FINAL_TYPE (VgWarmArea, vg_warm_area, VG, WARM_AREA, GtkWidget)

struct _VgWarmArea {
  GtkWidget parent;
  Warm     *warm;
};
#endif

double
vg_warm_up_ms (void)
{
  return warm_ms;
}

const char *
vg_warm_up_skipped (void)
{
  return warm_skipped;
}

/* a 32 px picture in each of the decoders' formats: JPEG's (no alpha), WebP's and cairo's (premultiplied) */
static void
make_pictures (Warm *w)
{
  static const GdkMemoryFormat formats[] = { GDK_MEMORY_R8G8B8X8, GDK_MEMORY_R8G8B8A8_PREMULTIPLIED,
                                             GDK_MEMORY_DEFAULT };

  for (guint f = 0; f < G_N_ELEMENTS (formats); f++)
    {
      guchar *data = g_malloc (32 * 32 * 4);
      g_autoptr (GBytes) bytes = NULL;

      for (int i = 0; i < 32 * 32; i++)
        {
          guchar a = f == 0 ? 255 : (guchar) (128 + (i % 128));

          data[4 * i] = (guchar) ((i * 7) % a);
          data[4 * i + 1] = (guchar) ((i * 3) % a);
          data[4 * i + 2] = (guchar) ((i / 32 * 8) % a);
          data[4 * i + 3] = a;
        }
      bytes = g_bytes_new_take (data, 32 * 32 * 4);
      w->pictures[f] = gdk_memory_texture_new (32, 32, formats[f], bytes, 32 * 4);
    }
}

/* ---- the kinds of drawing ---- */

static const GdkRGBA solid = { 0.2f, 0.4f, 0.6f, 1 }, clear = { 0.9f, 0.5f, 0.1f, 0.5f },
                     faint = { 0.7f, 0.9f, 0.95f, 0.72f }, white = { 1, 1, 1, 1 };

static void
draw_colors (Warm *w, GtkSnapshot *s, GtkWidget *widget)
{
  gtk_snapshot_append_color (s, &solid, &GRAPHENE_RECT_INIT (0, 0, 48, 48));
  gtk_snapshot_append_color (s, &clear, &GRAPHENE_RECT_INIT (24, 24, 48, 48));
}

static void
draw_rounded (Warm *w, GtkSnapshot *s, GtkWidget *widget)
{
  vg_draw_rect (s, 4, 4, 80, 40, 12, &solid);
  vg_draw_rect (s, 30, 30, 60, 30, 15, &clear);
}

static void
draw_border (Warm *w, GtkSnapshot *s, GtkWidget *widget)
{
  GskRoundedRect box;
  float widths[4] = { 1, 1, 1, 1 }, uneven[4] = { 1, 2, 3, 4 };
  GdkRGBA colors[4] = { solid, solid, solid, solid }, mixed[4] = { solid, clear, faint, solid };

  gsk_rounded_rect_init_from_rect (&box, &GRAPHENE_RECT_INIT (8, 8, 40, 40), 20);
  gtk_snapshot_append_border (s, &box, widths, colors);
  gsk_rounded_rect_init_from_rect (&box, &GRAPHENE_RECT_INIT (40, 40, 40, 30), 0);
  gtk_snapshot_append_border (s, &box, uneven, mixed);
}

/* the jump button's two (libvibeos's raised surfaces), a sharp one, and one inside */
static void
draw_shadows (Warm *w, GtkSnapshot *s, GtkWidget *widget)
{
  GskRoundedRect box;

  gsk_rounded_rect_init_from_rect (&box, &GRAPHENE_RECT_INIT (8, 8, 40, 40), 20);
  gtk_snapshot_append_outset_shadow (s, &box, &(GdkRGBA) { 0, 0, 0, 0.15f }, 0, 4, 3, 8);
  gtk_snapshot_append_outset_shadow (s, &box, &(GdkRGBA) { 0, 0, 0, 0.3f }, 0, 1, 0, 3);
}

static void
draw_shadows_sharp (Warm *w, GtkSnapshot *s, GtkWidget *widget)
{
  GskRoundedRect box;

  gsk_rounded_rect_init_from_rect (&box, &GRAPHENE_RECT_INIT (8, 8, 40, 40), 20);
  gtk_snapshot_append_outset_shadow (s, &box, &(GdkRGBA) { 0, 0, 0, 0.3f }, 0, 1, 0, 0);
  gtk_snapshot_append_inset_shadow (s, &box, &(GdkRGBA) { 0, 0, 0, 0.2f }, 0, 2, 0, 4);
}

/* in the frame whatever the text's size (in the window, the paste covers only the frame) */
static void
fit (PangoLayout *layout)
{
  pango_layout_set_width (layout, (SIZE - 8) * PANGO_SCALE);
  pango_layout_set_ellipsize (layout, PANGO_ELLIPSIZE_END);
}

/* a message's text; a name's, in bold, in a step of its own (text-bold): laying out and drawing the glyphs of a face
 * and a size the window has not shown yet is the CPU's work, 15.5 ms for both in one step on the S10e. Only what the
 * app's text has: a sign the UI's font lacks (a tick) would load another font in the step. */
static void
draw_text (Warm *w, GtkSnapshot *s, GtkWidget *widget)
{
  g_autoptr (PangoLayout) regular = vg_draw_layout (widget, 16, 400);

  fit (regular);
  pango_layout_set_text (regular, "VibeGram 12:34", -1);
  vg_draw_text (s, regular, 2, 2, &solid);
}

static void
draw_text_bold (Warm *w, GtkSnapshot *s, GtkWidget *widget)
{
  g_autoptr (PangoLayout) bold = vg_draw_layout (widget, 12, 700);

  fit (bold);
  pango_layout_set_text (bold, "Anna 09:41", -1);
  vg_draw_text (s, bold, 2.5, 30.25, &faint);
}

static void
draw_emoji (Warm *w, GtkSnapshot *s, GtkWidget *widget)
{
  g_autoptr (PangoLayout) layout = vg_draw_layout (widget, 16, 400);

  fit (layout);
  pango_layout_set_text (layout, "\xf0\x9f\x99\x82\xf0\x9f\x94\xa5", -1);
  vg_draw_text (s, layout, 2, 2, &white);
}

static void
draw_picture (Warm *w, GtkSnapshot *s, guint f)
{
  vg_draw_picture (s, w->pictures[f], 0, 0, 60, 60, 8);         /* the bubbles': rounded, larger */
  vg_draw_picture (s, w->pictures[f], 62, 0, 28, 28, 0);
}

static void
draw_picture_jpeg (Warm *w, GtkSnapshot *s, GtkWidget *widget)
{
  draw_picture (w, s, 0);
}

static void
draw_picture_webp (Warm *w, GtkSnapshot *s, GtkWidget *widget)
{
  draw_picture (w, s, 1);
}

static void
draw_picture_cairo (Warm *w, GtkSnapshot *s, GtkWidget *widget)
{
  draw_picture (w, s, 2);
}

/* much smaller: mipmaps; and plain, unclipped */
static void
draw_picture_small (Warm *w, GtkSnapshot *s, GtkWidget *widget)
{
  for (guint f = 0; f < G_N_ELEMENTS (w->pictures); f++)
    {
      vg_draw_picture (s, w->pictures[f], f * 10, 0, 6, 6, 3);
      gtk_snapshot_append_texture (s, w->pictures[f], &GRAPHENE_RECT_INIT (f * 30, 20, 32, 32));
    }
}

/* GTK's own pictures (GtkPicture, GtkImage): scaled ones */
static void
draw_scaled (Warm *w, GtkSnapshot *s, GskScalingFilter filter)
{
  for (guint f = 0; f < G_N_ELEMENTS (w->pictures); f++)
    gtk_snapshot_append_scaled_texture (s, w->pictures[f], filter, &GRAPHENE_RECT_INIT (f * 30, 4, 20, 20));
  gtk_snapshot_append_scaled_texture (s, w->pictures[0], filter, &GRAPHENE_RECT_INIT (4, 30, 60, 60));
}

static void
draw_scaled_linear (Warm *w, GtkSnapshot *s, GtkWidget *widget)
{
  draw_scaled (w, s, GSK_SCALING_FILTER_LINEAR);
}

static void
draw_scaled_trilinear (Warm *w, GtkSnapshot *s, GtkWidget *widget)
{
  draw_scaled (w, s, GSK_SCALING_FILTER_TRILINEAR);
}

static void
draw_scaled_nearest (Warm *w, GtkSnapshot *s, GtkWidget *widget)
{
  draw_scaled (w, s, GSK_SCALING_FILTER_NEAREST);
}

static void
draw_icons (Warm *w, GtkSnapshot *s, GtkWidget *widget)
{
  vg_draw_icon (s, widget, "vg-check-double-symbolic", 2, 2, 16, &solid);
  vg_draw_icon (s, widget, "vg-arrow-down-symbolic", 20, 2, 24, &faint);
  vg_draw_icon (s, widget, "vg-clock-symbolic", 2.5, 40.5, 14, &clear);
}

static void
draw_mask (Warm *w, GtkSnapshot *s, GtkWidget *widget)
{
  gtk_snapshot_push_mask (s, GSK_MASK_MODE_ALPHA);
  gtk_snapshot_append_texture (s, w->pictures[1], &GRAPHENE_RECT_INIT (10, 10, 32, 32));
  gtk_snapshot_pop (s);
  gtk_snapshot_append_color (s, &solid, &GRAPHENE_RECT_INIT (10, 10, 32, 32));
  gtk_snapshot_pop (s);
}

/* a group's opacity (the scroll indicator; libvibeos's pages, dialogs, search and top bar) */
static void
draw_opacity (Warm *w, GtkSnapshot *s, GtkWidget *widget)
{
  gtk_snapshot_push_opacity (s, 0.6);
  gtk_snapshot_append_color (s, &solid, &GRAPHENE_RECT_INIT (0, 0, 30, 30));
  vg_draw_rect (s, 10, 10, 30, 30, 8, &clear);
  gtk_snapshot_append_texture (s, w->pictures[0], &GRAPHENE_RECT_INIT (20, 20, 30, 30));
  draw_text (w, s, widget);
  gtk_snapshot_pop (s);
}

/* GtkStack's */
static void
draw_cross_fade (Warm *w, GtkSnapshot *s, GtkWidget *widget)
{
  gtk_snapshot_push_cross_fade (s, 0.4);
  vg_draw_rect (s, 0, 0, 40, 30, 10, &solid);
  gtk_snapshot_pop (s);
  gtk_snapshot_append_texture (s, w->pictures[0], &GRAPHENE_RECT_INIT (0, 0, 40, 30));
  gtk_snapshot_pop (s);
}

/* libvibeos's theme's (flat ones) */
static void
draw_linear (Warm *w, GtkSnapshot *s, GtkWidget *widget)
{
  gtk_snapshot_append_linear_gradient (s, &GRAPHENE_RECT_INIT (0, 0, 90, 30), &GRAPHENE_POINT_INIT (0, 0),
                                       &GRAPHENE_POINT_INIT (0, 30),
                                       (GskColorStop[]) { { 0, solid }, { 1, clear } }, 2);
}

/* libvibeos's ripple */
static void
draw_radial (Warm *w, GtkSnapshot *s, GtkWidget *widget)
{
  gtk_snapshot_append_radial_gradient (s, &GRAPHENE_RECT_INIT (10, 10, 60, 60), &GRAPHENE_POINT_INIT (40, 40),
                                       30, 30, 0, 1.5f,
                                       (GskColorStop[]) { { 0, faint }, { 0.66f, faint }, { 1, clear } }, 3);
}

/* turned (the spinner) */
static void
draw_rotated (Warm *w, GtkSnapshot *s, GtkWidget *widget)
{
  gtk_snapshot_save (s);
  gtk_snapshot_translate (s, &GRAPHENE_POINT_INIT (48, 48));
  gtk_snapshot_rotate (s, 30);
  vg_draw_rect (s, -20, -20, 40, 40, 6, &solid);
  gtk_snapshot_append_texture (s, w->pictures[0], &GRAPHENE_RECT_INIT (-10, -10, 20, 20));
  gtk_snapshot_restore (s);
}

/* scaled (a page's or a dialog's animation) */
static void
draw_scaled_group (Warm *w, GtkSnapshot *s, GtkWidget *widget)
{
  gtk_snapshot_save (s);
  gtk_snapshot_scale (s, 0.93f, 0.93f);
  draw_text (w, s, widget);
  vg_draw_rect (s, 4, 50, 60, 30, 10, &solid);
  gtk_snapshot_restore (s);
}

/* a colour cut by a rectangle in the program, not only cut to it: GSK 4.24 cuts a colour to its clip and then asks if
 * the clip holds it, in floats, after moving it to the clip's place and back, and the answer is no only when that
 * rounds it out by a hair. As a chat scrolls that happens (the S10e made the program then); here it happens for
 * every place the frame can be in a window up to 2048 dp (a clip at 0.07, 78.57 across, and the colour moved by
 * 3633.2 in a node of its own, as GSK's arithmetic gives it, tried for each place by 1/8 dp). See-through, as GSK
 * clears a large opaque one instead of drawing it. */
static void
draw_colors_cut (Warm *w, GtkSnapshot *s, GtkWidget *widget)
{
  const float d = 3633.2f;
  GskRenderNode *node = gsk_color_node_new (&clear, &GRAPHENE_RECT_INIT (-d - 5, -d - 5, 200 + d, 200 + d));

  gtk_snapshot_push_clip (s, &GRAPHENE_RECT_INIT (0.07f, 0.07f, 78.57f, 78.57f));
  gtk_snapshot_save (s);
  gtk_snapshot_translate (s, &GRAPHENE_POINT_INIT (d, d));
  gtk_snapshot_append_node (s, node);
  gtk_snapshot_restore (s);
  gtk_snapshot_pop (s);
  gsk_render_node_unref (node);
}

/* under a clip GSK cannot draw as one rounded rectangle (a rounded one in another, their corners crossing), it draws
 * through a mask of the clip: a program of its own for each kind of drawing. Drawn under the rounded clip only. */
static void
push_masked (GtkSnapshot *s)
{
  GskRoundedRect inner;

  gsk_rounded_rect_init_from_rect (&inner, &GRAPHENE_RECT_INIT (0, 0, 64, 64), 28);
  gtk_snapshot_push_rounded_clip (s, &inner);
}

static void
draw_masked_colors (Warm *w, GtkSnapshot *s, GtkWidget *widget)
{
  push_masked (s);
  gtk_snapshot_append_color (s, &clear, &GRAPHENE_RECT_INIT (0, 0, 80, 80));
  gtk_snapshot_pop (s);
}

static void
draw_masked_rounded (Warm *w, GtkSnapshot *s, GtkWidget *widget)
{
  push_masked (s);
  vg_draw_rect (s, 2, 2, 70, 50, 12, &clear);
  gtk_snapshot_pop (s);
}

static void
draw_masked_border (Warm *w, GtkSnapshot *s, GtkWidget *widget)
{
  push_masked (s);
  draw_border (w, s, widget);
  gtk_snapshot_pop (s);
}

static void
draw_masked_shadows (Warm *w, GtkSnapshot *s, GtkWidget *widget)
{
  push_masked (s);
  draw_shadows (w, s, widget);
  gtk_snapshot_pop (s);
}

static void
draw_masked_text (Warm *w, GtkSnapshot *s, GtkWidget *widget)
{
  push_masked (s);
  draw_text (w, s, widget);
  gtk_snapshot_pop (s);
}

static void
draw_masked_picture (Warm *w, GtkSnapshot *s, GtkWidget *widget)
{
  push_masked (s);
  for (guint f = 0; f < G_N_ELEMENTS (w->pictures); f++)
    gtk_snapshot_append_texture (s, w->pictures[f], &GRAPHENE_RECT_INIT (f * 20, f * 20, 40, 40));
  gtk_snapshot_pop (s);
}

/* the clips each is drawn under: all, but a fade's group under a rounded clip (rare, and the costliest: a mask for
 * the clip besides the group), and those that bring their own */
#define ROUNDED_ONLY (1 << CLIP_ROUNDED)
static const struct {
  const char *name;
  DrawFunc    draw;
  guint       clips;
} kinds[] = {
  { "colors", draw_colors, ALL_CLIPS },
  { "colors-cut", draw_colors_cut, 1 << CLIP_NONE },
  { "rounded", draw_rounded, ALL_CLIPS },
  { "border", draw_border, ALL_CLIPS },
  { "shadows", draw_shadows, ALL_CLIPS },
  { "shadows-sharp", draw_shadows_sharp, ALL_CLIPS },
  { "text", draw_text, ALL_CLIPS },
  { "text-bold", draw_text_bold, 1 << CLIP_NONE },
  { "emoji", draw_emoji, ALL_CLIPS },
  { "picture-jpeg", draw_picture_jpeg, ALL_CLIPS },
  { "picture-webp", draw_picture_webp, ALL_CLIPS },
  { "picture-cairo", draw_picture_cairo, ALL_CLIPS },
  { "picture-small", draw_picture_small, ALL_CLIPS },
  { "scaled-linear", draw_scaled_linear, ALL_CLIPS },
  { "scaled-trilinear", draw_scaled_trilinear, ALL_CLIPS },
  { "scaled-nearest", draw_scaled_nearest, ALL_CLIPS },
  { "icons", draw_icons, ALL_CLIPS },
  { "mask", draw_mask, ALL_CLIPS },
  { "opacity", draw_opacity, 1 << CLIP_NONE | 1 << CLIP_RECT },
  { "cross-fade", draw_cross_fade, 1 << CLIP_NONE | 1 << CLIP_RECT },
  { "linear", draw_linear, ALL_CLIPS },
  { "radial", draw_radial, ALL_CLIPS },
  { "rotated", draw_rotated, ALL_CLIPS },
  { "scaled", draw_scaled_group, ALL_CLIPS },
  { "masked-colors", draw_masked_colors, ROUNDED_ONLY },
  { "masked-rounded", draw_masked_rounded, ROUNDED_ONLY },
  { "masked-border", draw_masked_border, ROUNDED_ONLY },
  { "masked-shadows", draw_masked_shadows, ROUNDED_ONLY },
  { "masked-text", draw_masked_text, ROUNDED_ONLY },
  { "masked-picture", draw_masked_picture, ROUNDED_ONLY },
};
#define N_STEPS (G_N_ELEMENTS (kinds) * N_CLIPS)

/* the step at or after `step` that is drawn (a kind under one of its clips; with Vulkan in the window, then each again
 * in an offscreen, from N_STEPS on); w->n_steps when none is left */
static guint
next_step (Warm *w, guint step)
{
  while (step < w->n_steps && !(kinds[step % N_STEPS / N_CLIPS].clips & 1 << (step % N_CLIPS)))
    step++;
  return step;
}

/* a step: its kind under its clip, at 0, 0, SIZE across */
static void
draw_step (Warm *w, GtkSnapshot *s, GtkWidget *widget, guint step)
{
  int clip = step % N_CLIPS;

  /* in an offscreen: a group's opacity over drawing that overlaps itself, as a fade over a widget (the jump button
   * coming in) is drawn. Vulkan's pipelines there are for the offscreen's format, not the window's. */
  if (step >= N_STEPS)
    gtk_snapshot_push_opacity (s, 0.98);
  /* a rectangle off the device's pixels (a clip in the program, not the scissor), and a rounded one through it all */
  if (clip == CLIP_RECT)
    gtk_snapshot_push_clip (s, &GRAPHENE_RECT_INIT (0.3f, 0.3f, 61.2f, 70.4f));
  else if (clip == CLIP_ROUNDED)
    {
      GskRoundedRect rounded;

      gsk_rounded_rect_init_from_rect (&rounded, &GRAPHENE_RECT_INIT (3, 3, 70, 80), 16);
      gtk_snapshot_push_rounded_clip (s, &rounded);
    }
  kinds[step % N_STEPS / N_CLIPS].draw (w, s, widget);
  if (clip != CLIP_NONE)
    gtk_snapshot_pop (s);
  if (step >= N_STEPS)
    {
      gtk_snapshot_append_color (s, &clear, &GRAPHENE_RECT_INIT (0, 0, 4, 4));
      gtk_snapshot_append_color (s, &clear, &GRAPHENE_RECT_INIT (2, 2, 4, 4));
      gtk_snapshot_pop (s);
    }
}

static void
trace (Warm *w, guint step, double ms)
{
  static const char *const clip_names[] = { "no clip", "a rectangle's", "a rounded one" };

  w->spent += ms;
  w->longest = MAX (w->longest, ms);
  if (g_getenv ("VIBEGRAM_WARM_TRACE"))
    g_printerr ("vibegram-mark: warm-up step %u, %s under %s%s: %.1f ms\n", step, kinds[step % N_STEPS / N_CLIPS].name,
                clip_names[step % N_CLIPS], step >= N_STEPS ? " in an offscreen" : "", ms);
}

/* ---- the fonts ---- */

/* the sizes (sp), weights and styles of VibeGram's text, as vg_draw_layout's callers and the bubbles' entities have
 * them: the first layout of a size, a weight or a style has Pango and fontconfig find and load its fonts, some ms on a
 * phone (the first document's name in a chat, 15/500, made a 7 ms frame as it scrolled on the Mi Pad, 0.2 ms for the
 * next one); one in an idle, each next to nothing when it is loaded already (16/400 by the text steps) */
enum { PLAIN, ITALIC, CODE, EMOJI };
enum { LIST, CHAT };   /* CHAT: a message's, at Settings > Text size (vg-text-size.h) */
static const struct { double sp; int weight, style, where; } fonts[] = {
  { 16, 400, PLAIN, CHAT }, { 16, 700, PLAIN, CHAT }, { 16, 400, ITALIC, CHAT }, { 16, 400, CODE, CHAT },
  { 16, 400, EMOJI, CHAT }, { 14, 500, PLAIN, CHAT }, { 13, 500, PLAIN, CHAT }, { 13, 400, PLAIN, CHAT },
  { 12, 400, PLAIN, CHAT }, { 15, 500, PLAIN, CHAT }, { 12, 500, PLAIN, LIST }, { 72, 400, EMOJI, LIST },
  { 16, 500, PLAIN, LIST }, { 15, 400, PLAIN, LIST }, { 19, 500, PLAIN, LIST }, { 13, 400, PLAIN, LIST },
};

typedef struct {
  GtkWidget *window;    /* weak */
  guint      next;
} Fonts;

static void
fonts_free (gpointer data)
{
  Fonts *f = data;

  if (f->window)
    g_object_remove_weak_pointer (G_OBJECT (f->window), (gpointer *) &f->window);
  g_free (f);
}

/* one laid out, an idle at low priority each */
static gboolean
lay_out_font (gpointer data)
{
  static const char *const names[] = { "", " italic", " code", " emoji" };
  Fonts *f = data;
  g_autoptr (PangoLayout) layout = NULL;
  PangoAttrList *attrs;
  gint64 began = g_get_monotonic_time ();

  if (!f->window || f->next >= G_N_ELEMENTS (fonts))
    return G_SOURCE_REMOVE;
  layout = vg_draw_layout_scaled (f->window, fonts[f->next].sp, fonts[f->next].weight,
                                  fonts[f->next].where == CHAT ? vg_app ()->text_scale : 1);
  /* the styles as the bubbles' entities set them */
  attrs = pango_attr_list_new ();
  if (fonts[f->next].style == ITALIC)
    pango_attr_list_insert (attrs, pango_attr_style_new (PANGO_STYLE_ITALIC));
  else if (fonts[f->next].style == CODE)
    pango_attr_list_insert (attrs, pango_attr_family_new ("monospace"));
  pango_layout_set_attributes (layout, attrs);
  pango_attr_list_unref (attrs);
  /* Latin and Cyrillic: the font picked and VibeOS Roboto, which has the letters a picked font may lack */
  pango_layout_set_text (layout, fonts[f->next].style == EMOJI ? "\xF0\x9F\x98\x80"
                                 : "VibeGram 0123456789:. \xD0\x96\xD0\xB4", -1);
  pango_layout_get_extents (layout, NULL, NULL);
  if (g_getenv ("VIBEGRAM_WARM_TRACE"))
    g_printerr ("vibegram-mark: warm-up font %g/%d%s: %.1f ms\n",
                fonts[f->next].sp * (fonts[f->next].where == CHAT ? vg_app ()->text_scale : 1), fonts[f->next].weight,
                names[fonts[f->next].style], (g_get_monotonic_time () - began) / 1000.0);
  return ++f->next < G_N_ELEMENTS (fonts) ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
}

static void
warm_fonts (GtkWidget *window)
{
  Fonts *f = g_new0 (Fonts, 1);

  f->window = window;
  g_object_add_weak_pointer (G_OBJECT (window), (gpointer *) &f->window);
  g_idle_add_full (G_PRIORITY_LOW, lay_out_font, f, fonts_free);
}

static void
finish (Warm *w, const char *skipped)
{
#ifdef IN_WINDOW
  if (w->clock)
    {
      g_clear_signal_handler (&w->before_id, w->clock);
      g_clear_signal_handler (&w->layout_id, w->clock);
      g_clear_signal_handler (&w->after_id, w->clock);
      g_clear_object (&w->clock);
    }
  if (w->area)
    {
      GtkWidget *parent = gtk_widget_get_parent (w->area);

      VG_WARM_AREA (w->area)->warm = NULL;
      if (GTK_IS_OVERLAY (parent))
        gtk_overlay_remove_overlay (GTK_OVERLAY (parent), w->area);
      g_clear_object (&w->area);
    }
#endif
  if (skipped)
    warm_skipped = skipped;
  else
    warm_ms = MAX (w->spent, 0.001);
  if (g_getenv ("VIBEGRAM_WARM_TRACE"))
    {
      if (skipped)
        g_printerr ("vibegram-mark: warm-up left out: %s\n", skipped);
      else
        g_printerr ("vibegram-mark: warm-up done: %.1f ms in all, the longest step %.1f ms\n", w->spent, w->longest);
    }
  g_clear_handle_id (&w->id, g_source_remove);
  /* the fonts after the programs, with GTK's CPU renderer too */
  if (w->window)
    {
      warm_fonts (w->window);
      g_object_remove_weak_pointer (G_OBJECT (w->window), (gpointer *) &w->window);
    }
  for (guint f = 0; f < G_N_ELEMENTS (w->pictures); f++)
    g_clear_object (&w->pictures[f]);
  g_free (w);
}

/* the renderer that would make the programs; NULL for none, or the CPU's */
static GskRenderer *
gpu_renderer (GtkWidget *widget)
{
  GtkNative *native = widget ? gtk_widget_get_native (widget) : NULL;
  GskRenderer *renderer = native ? gtk_native_get_renderer (native) : NULL;

  return renderer && !GSK_IS_CAIRO_RENDERER (renderer) ? renderer : NULL;
}

/* ---- in the window's frames (GTK 4.22 and later) ---- */

#ifdef IN_WINDOW

/* the veil over the square: faint, and not the same in two frames running (vg_warm_area_snapshot) */
static const GdkRGBA veil[2] = { { 0, 0, 0, 0.02f }, { 0, 0, 0, 0.03f } };

G_DEFINE_FINAL_TYPE (VgWarmArea, vg_warm_area, GTK_TYPE_WIDGET)

static void
vg_warm_area_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  Warm *w = VG_WARM_AREA (widget)->warm;

  if (!w || w->step >= w->n_steps)
    return;
  /* what the window drew here kept, the step drawn over it, and that pasted back over the step.
   * GSK leaves out what a node that is opaque over all of the frame's redrawn area hides (its occlusion pass, for any
   * size of area when one node covers all of it), and a frame redraws only what changed: this square. A paste over
   * all of it would hide the step, which would then never be drawn (on the S10e, the 71 steps made 2 programs, it
   * seems in a frame that redrew more than the square). So a veil over the whole square that changes with each step
   * makes the frame redraw all of it, and the paste is two halves, overlapping, each less than all of it: no node
   * covers the square, the step is drawn, and the halves cover it all, past its edges by a dp for the pixels they
   * cut. */
  gtk_snapshot_push_copy (snapshot);
  gtk_snapshot_append_color (snapshot, w->step % 2 ? &veil[0] : &veil[1], &GRAPHENE_RECT_INIT (0, 0, SIZE, SIZE));
  draw_step (w, snapshot, widget, w->step);
  gtk_snapshot_append_paste (snapshot, &GRAPHENE_RECT_INIT (-1, -1, SIZE / 2 + 2, SIZE + 2), 0);
  gtk_snapshot_append_paste (snapshot, &GRAPHENE_RECT_INIT (SIZE / 2 - 1, -1, SIZE / 2 + 2, SIZE + 2), 0);
  gtk_snapshot_pop (snapshot);
  w->drawn = TRUE;
}

static void
vg_warm_area_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                      int *minimum_baseline, int *natural_baseline)
{
  *minimum = *natural = SIZE;
}

static void
vg_warm_area_class_init (VgWarmAreaClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  widget_class->snapshot = vg_warm_area_snapshot;
  widget_class->measure = vg_warm_area_measure;
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_PRESENTATION);
}

static void
vg_warm_area_init (VgWarmArea *self)
{
  gtk_widget_set_can_target (GTK_WIDGET (self), FALSE);
  gtk_widget_set_can_focus (GTK_WIDGET (self), FALSE);
  /* in the middle: clear of the window's corners (rounded when it is a window on a tablet), so a step drawn without a
   * clip is drawn without one */
  gtk_widget_set_halign (GTK_WIDGET (self), GTK_ALIGN_CENTER);
  gtk_widget_set_valign (GTK_WIDGET (self), GTK_ALIGN_CENTER);
}

/* after the last step's frame */
static void
finish_steps (Warm *w)
{
  w->id = 0;
  finish (w, NULL);
}

/* the frame's drawing is about to begin: its before-paint, and its layout when it has one (the window's done before
 * this handler) */
static void
on_layout (GdkFrameClock *clock, Warm *w)
{
  w->began = g_get_monotonic_time ();
}

/* the frame drawn: its time (with the programs the step made), and the next step for the next frame */
static void
on_after_paint (GdkFrameClock *clock, Warm *w)
{
  if (!w->drawn)
    return;
  w->drawn = FALSE;
  trace (w, w->step, w->began ? (g_get_monotonic_time () - w->began) / 1000.0 : 0);
  w->step = next_step (w, w->step + 1);
  if (w->step >= w->n_steps || !gpu_renderer (w->area))
    {
      w->step = w->n_steps;
      w->id = g_idle_add_once ((GSourceOnceFunc) finish_steps, w);
      return;
    }
  gtk_widget_queue_draw (w->area);
}

static void
start_in_window (Warm *w)
{
  GdkFrameClock *clock = gtk_widget_get_frame_clock (w->area);
  GskRenderer *renderer = gpu_renderer (w->area);

  if (!clock || !renderer)
    {
      finish (w, "the window is not shown");
      return;
    }
  w->clock = g_object_ref (clock);
  w->before_id = g_signal_connect (clock, "before-paint", G_CALLBACK (on_layout), w);
  w->layout_id = g_signal_connect (clock, "layout", G_CALLBACK (on_layout), w);
  w->after_id = g_signal_connect (clock, "after-paint", G_CALLBACK (on_after_paint), w);
  w->n_steps = g_str_equal (G_OBJECT_TYPE_NAME (renderer), "GskVulkanRenderer") ? 2 * N_STEPS : N_STEPS;
  w->step = next_step (w, 0);
  VG_WARM_AREA (w->area)->warm = w;
  gtk_widget_queue_draw (w->area);
}

#endif

/* ---- off screen (before GTK 4.22) ---- */

static gboolean
next_off_screen (gpointer data)
{
  Warm *w = data;
  GskRenderer *renderer = gpu_renderer (w->window);
  gint64 start = g_get_monotonic_time ();
  double scale;
  GtkSnapshot *s;
  GskRenderNode *node;

  if (!renderer || w->step >= w->n_steps)
    {
      w->id = 0;
      finish (w, NULL);
      return G_SOURCE_REMOVE;
    }
  scale = gdk_surface_get_scale (gtk_native_get_surface (gtk_widget_get_native (w->window)));
  s = gtk_snapshot_new ();
  gtk_snapshot_scale (s, (float) scale, (float) scale);
  draw_step (w, s, w->window, w->step);
  node = gtk_snapshot_free_to_node (s);
  if (node)
    {
      graphene_rect_t viewport = GRAPHENE_RECT_INIT (0, 0, ceil (SIZE * scale), ceil (SIZE * scale));
      g_autoptr (GdkTexture) texture = gsk_renderer_render_texture (renderer, node, &viewport);

      gsk_render_node_unref (node);
    }
  trace (w, w->step, (g_get_monotonic_time () - start) / 1000.0);
  w->step = next_step (w, w->step + 1);
  return G_SOURCE_CONTINUE;
}

/* ---- */

/* Vulkan on the CPU (lavapipe: where Mesa has no Vulkan for the GPU, as on the S10e's Mali-G76, with
 * GSK_RENDERER=vulkan): each pipeline takes a CPU long to make (the warm-up took 3-11 s there, a step up to 0.4 s), and
 * the frames are slow whatever it does, so it is left out. Asked on a worker, of the loader GTK has loaded (nothing
 * loaded or linked for it) through an instance of its own, made and gone at once: whether the devices GTK can take are
 * all the CPU's (GDK_VULKAN_DEVICE=N: whether that one is). VIBEGRAM_WARM=1 makes the warm-up all the same. */
#if VG_HAVE_VULKAN
static void
check_device (GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  void *lib = dlopen ("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL | RTLD_NOLOAD);
  PFN_vkGetInstanceProcAddr get = lib ? (PFN_vkGetInstanceProcAddr) dlsym (lib, "vkGetInstanceProcAddr") : NULL;
  PFN_vkCreateInstance create = get ? (PFN_vkCreateInstance) get (NULL, "vkCreateInstance") : NULL;
  VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "VibeGram",
                            .apiVersion = VK_API_VERSION_1_0 };
  VkInstanceCreateInfo info = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
  VkInstance instance = VK_NULL_HANDLE;
  const char *chosen = g_getenv ("GDK_VULKAN_DEVICE");
  gboolean any = FALSE, cpu = TRUE;

  if (create && create (&info, NULL, &instance) == VK_SUCCESS)
    {
      PFN_vkEnumeratePhysicalDevices enumerate =
        (PFN_vkEnumeratePhysicalDevices) get (instance, "vkEnumeratePhysicalDevices");
      PFN_vkGetPhysicalDeviceProperties properties =
        (PFN_vkGetPhysicalDeviceProperties) get (instance, "vkGetPhysicalDeviceProperties");
      PFN_vkDestroyInstance destroy = (PFN_vkDestroyInstance) get (instance, "vkDestroyInstance");
      uint32_t n = 0;

      if (enumerate && properties && enumerate (instance, &n, NULL) == VK_SUCCESS && n > 0)
        {
          g_autofree VkPhysicalDevice *devices = g_new0 (VkPhysicalDevice, n);
          VkResult r = enumerate (instance, &n, devices);

          for (uint32_t i = 0; (r == VK_SUCCESS || r == VK_INCOMPLETE) && i < n; i++)
            {
              VkPhysicalDeviceProperties p;

              if (chosen && *chosen && i != (uint32_t) g_ascii_strtoull (chosen, NULL, 10))
                continue;
              properties (devices[i], &p);
              any = TRUE;
              if (p.deviceType != VK_PHYSICAL_DEVICE_TYPE_CPU)
                cpu = FALSE;
            }
        }
      if (destroy)
        destroy (instance, NULL);
    }
  if (lib)
    dlclose (lib);
  g_task_return_boolean (task, any && cpu);
}
#endif

static void
begin (Warm *w)
{
#ifdef IN_WINDOW
  if (w->area)
    {
      start_in_window (w);
      return;
    }
#endif
  /* render_texture draws into a texture: Vulkan's pipelines are for its format, whatever the step */
  w->n_steps = N_STEPS;
  w->step = next_step (w, 0);
  w->id = g_idle_add_full (G_PRIORITY_LOW, next_off_screen, w, NULL);
}

#if VG_HAVE_VULKAN
static void
on_device_checked (GObject *source, GAsyncResult *result, gpointer data)
{
  Warm *w = data;

  if (g_task_propagate_boolean (G_TASK (result), NULL))
    finish (w, "Vulkan on the CPU");
  else if (!gpu_renderer (w->window))
    finish (w, "no renderer for the GPU");
  else
    begin (w);
}
#endif

static gboolean
start (gpointer data)
{
  Warm *w = data;
  GskRenderer *renderer = gpu_renderer (w->window);

  w->id = 0;
  if (!renderer)
    {
      finish (w, "no renderer for the GPU (GTK's CPU one)");
      return G_SOURCE_REMOVE;
    }
#if VG_HAVE_VULKAN
  if (g_str_equal (G_OBJECT_TYPE_NAME (renderer), "GskVulkanRenderer") && g_strcmp0 (g_getenv ("VIBEGRAM_WARM"), "1"))
    {
      g_autoptr (GTask) task = g_task_new (NULL, NULL, on_device_checked, w);

      g_task_run_in_thread (task, check_device);
      return G_SOURCE_REMOVE;
    }
#endif
  begin (w);
  return G_SOURCE_REMOVE;
}

static void
on_map (GtkWidget *window, Warm *w)
{
  g_signal_handlers_disconnect_by_func (window, on_map, w);
  w->id = g_timeout_add (DELAY, start, w);
}

void
vg_warm_up (GtkWidget *window, GtkWidget *overlay)
{
  static gboolean done;
  const char *env = g_getenv ("VIBEGRAM_WARM");
  Warm *w;

  if (done)
    return;
  done = TRUE;
  if (env && g_str_equal (env, "0"))
    {
      warm_skipped = "VIBEGRAM_WARM=0";
      return;
    }
  w = g_new0 (Warm, 1);
  w->window = window;
  g_object_add_weak_pointer (G_OBJECT (window), (gpointer *) &w->window);
  make_pictures (w);
#ifdef IN_WINDOW
  /* GTK may be older at run time than it was at build time */
  if (GTK_IS_OVERLAY (overlay) && !gtk_check_version (4, 22, 0))
    {
      w->area = g_object_ref_sink (g_object_new (VG_TYPE_WARM_AREA, NULL));
      gtk_overlay_add_overlay (GTK_OVERLAY (overlay), w->area);
    }
#endif
  g_signal_connect (window, "map", G_CALLBACK (on_map), w);
}
