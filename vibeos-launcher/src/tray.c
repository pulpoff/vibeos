/* The Space look's dock tray (tray.h). Its picture is drawn with cairo at the screen's pixels, the glow and the shadow
 * by blurring masks of their shapes; the measures go by the icons' size s and the top face's depth D. */
#include "tray.h"

#include <cairo.h>
#include <math.h>
#include <string.h>

#define MIRROR_COLS      40        /* an icon's reflection: its lower rows upside down, MIRROR_COLS across … */
#define MIRROR_ROWS      16        /* … MIRROR_ROWS of them fading away from it, its bottom MIRROR_PART of it … */
#define MIRROR_PART      0.35f
#define MIRROR_W         (MIRROR_COLS + 4)      /* … in a picture with 2 clear texels at its sides */
#define MIRROR_H         (MIRROR_ROWS + 2)      /* and 2 under them */
#define FRONT_CUT        0.14      /* the front corners' curves: from this much of the sides up */
#define SHADOW_W         48        /* the shadow where an icon stands, a soft ellipse */
#define SHADOW_H         12

#define TOP_RGB          0x131D27  /* the top face's smoked glass at the back … */
#define TOP_FRONT_RGB    0x34505F  /* … and at the front, lit by the edge */
#define FACE_RGB         0x172F40  /* the front face, darker than the top face: at its top, and at its bottom */
#define FACE_BOTTOM_RGB  0x16273A
#define RIM_RGB          0x4A5E6E  /* the glass's edges, the back and sides; brighter at the ends */
#define RIM_END_RGB      0x8AA6B4
#define EDGE_RGB         0x5F7D8C  /* the front edge's light along it, and over its middle */
#define EDGE_MID_RGB     0xACDAEB
#define HUD_RGB          0x6ED7FF  /* the HUD's lit marks (space.h's SPACE_LIGHT_RGB), its pale blue label, its grey */
#define HUD_PALE_RGB     0x6E96AF
#define HUD_DIM_RGB      0x7F94A0

static struct {
  GfxTex *slab;
  Tray    key;
  float   dp;
  int     x, y, w, h;          /* the picture's place, px */
  GfxTex *shadow;
} T;

static void
rgba (cairo_t *cr, guint rgb, double a)
{
  cairo_set_source_rgba (cr, (rgb >> 16 & 0xff) / 255.0, (rgb >> 8 & 0xff) / 255.0, (rgb & 0xff) / 255.0, a);
}

static void
stop (cairo_pattern_t *p, double at, guint rgb, double a)
{
  cairo_pattern_add_color_stop_rgba (p, at, (rgb >> 16 & 0xff) / 255.0, (rgb >> 8 & 0xff) / 255.0,
                                     (rgb & 0xff) / 255.0, a);
}

/* ---- the slab's picture --------------------------------------------------------------------------------------- */

/* the back edge's ends in from the front's: by the depth, and on a long tray by its length (its ends further from the
 * eye's line) */
static double
inset (const Tray *t)
{
  return MAX (0.36 * (t->front - t->back), 0.025 * (t->r - t->l));
}

/* the top face, dy px down: a trapezoid, its back edge in from the front's ends, its sides straight and its corners a
 * little rounded */
static void
top_path (cairo_t *cr, const Tray *t, double dy)
{
  double D = t->front - t->back, k = inset (t), s = t->icon;
  double p[4][2] = { { t->l, t->front + dy }, { t->r, t->front + dy }, { t->r - k, t->back + dy },
                     { t->l + k, t->back + dy } };
  double side = hypot (k, D);
  /* each corner's cut along the edge before it and the one after it (front left, front right, back right, back left;
   * the edges in that order: front, right side, back, left side) */
  double cut[4][2] = { { FRONT_CUT * side, 0.07 * s }, { 0.07 * s, FRONT_CUT * side }, { 0.16 * side, 0.09 * s },
                       { 0.09 * s, 0.16 * side } };
  cairo_move_to (cr, (p[0][0] + p[1][0]) / 2, p[0][1]);
  for (int n = 1; n <= 4; n++) {
    int i = n % 4, prev = (i + 3) % 4, next = (i + 1) % 4;
    double ax = p[prev][0] - p[i][0], ay = p[prev][1] - p[i][1], al = hypot (ax, ay);
    double bx = p[next][0] - p[i][0], by = p[next][1] - p[i][1], bl = hypot (bx, by);
    double a0 = p[i][0] + ax / al * cut[i][0], a1 = p[i][1] + ay / al * cut[i][0];
    double b0 = p[i][0] + bx / bl * cut[i][1], b1 = p[i][1] + by / bl * cut[i][1];
    cairo_line_to (cr, a0, a1);
    /* a quarter ellipse's Bézier: the control points 0.552 of the way to the corner */
    cairo_curve_to (cr, a0 + (p[i][0] - a0) * 0.552, a1 + (p[i][1] - a1) * 0.552, b0 + (p[i][0] - b0) * 0.552,
                    b1 + (p[i][1] - b1) * 0.552, b0, b1);
  }
  cairo_close_path (cr);
}

/* a box blur of an A8 mask, three times over: about a Gaussian of σ ≈ r */
static void
blur (cairo_surface_t *m, int r)
{
  if (r < 1)
    return;
  cairo_surface_flush (m);
  int w = cairo_image_surface_get_width (m), h = cairo_image_surface_get_height (m);
  int stride = cairo_image_surface_get_stride (m);
  guint8 *p = cairo_image_surface_get_data (m);
  int n = MAX (w, h);
  guint8 *line = g_malloc (n);
  for (int pass = 0; pass < 6; pass++) {
    bool across = pass % 2 == 0;
    int len = across ? w : h, lines = across ? h : w;
    for (int j = 0; j < lines; j++) {
      guint8 *at = across ? p + (gsize) j * stride : p + j;
      gsize step = across ? 1 : (gsize) stride;
      for (int i = 0; i < len; i++)
        line[i] = at[i * step];
      int sum = 0;
      for (int i = -r; i <= r; i++)
        sum += i >= 0 && i < len ? line[i] : 0;
      for (int i = 0; i < len; i++) {
        at[i * step] = (guint8) (sum / (2 * r + 1));
        int out = i - r, in = i + r + 1;
        sum += (in < len ? line[in] : 0) - (out >= 0 ? line[out] : 0);
      }
    }
  }
  g_free (line);
  cairo_surface_mark_dirty (m);
}

static cairo_surface_t *
mask_new (int w, int h, cairo_t **cr)
{
  cairo_surface_t *m = cairo_image_surface_create (CAIRO_FORMAT_A8, w, h);
  *cr = cairo_create (m);
  cairo_translate (*cr, -T.x, -T.y);
  return m;
}

/* a run of tiny blocks that reads as a HUD's small print from arm's length: widths from the pattern (in tenths of the
 * height, 0 a space, negative a point at the baseline), from x one way or the other (dir); its far end returned */
static double
small_print (cairo_t *cr, const signed char *pattern, double x, double y, double hh, int dir)
{
  double gap = MAX (1, hh * 0.28);
  for (const signed char *c = pattern; *c; c++) {
    double cw = (*c > 0 ? *c : *c < 0 ? -*c : 4) * hh / 10;
    double cx = dir > 0 ? x : x - cw;
    if (*c > 0)
      cairo_rectangle (cr, cx, y, cw, hh);
    else if (*c < 0)
      cairo_rectangle (cr, cx, y + hh - cw, cw, cw);
    x += dir * (cw + gap);
  }
  cairo_fill (cr);
  return x;
}

static void
hud (cairo_t *cr, cairo_t *glow, const Tray *t, double u)
{
  double s = t->icon, mid = t->front + t->face * 0.56, hh = roundf (t->face * 0.32);
  double y = roundf (mid - hh / 2);
  bool print = hh >= 3;                 /* (smaller, the small print would be specks: the dashes alone) */
  /* the left end: a lit label, a dotted rule, a grey one */
  static const signed char lit[] = { 6, 6, 5, 6, 0, 6, 6, 0 };
  static const signed char dim[] = { 6, 5, 6, -3, 6, 6, 5, 0 };
  static const signed char reading[] = { 6, 6, -3, 6, 6, -3, 6, 6, 0 };
  double x = t->l + inset (t) * 0.4 + 0.22 * s;
  if (print) {
    rgba (cr, HUD_PALE_RGB, 0.85);
    x = small_print (cr, lit, x, y, hh, 1);
    rgba (cr, HUD_DIM_RGB, 0.45);
    double dot = MAX (1, roundf (u * 0.5)), rule_end = x + 0.55 * s;
    for (x += 0.05 * s; x < rule_end; x += 2.5 * dot)
      cairo_rectangle (cr, roundf (x), y + hh - dot, dot, dot);
    cairo_fill (cr);
    rgba (cr, HUD_DIM_RGB, 0.6);
    small_print (cr, dim, x + 0.08 * s, y, hh, 1);
  }
  /* the right end, from the end in: a grey reading, a short lit dash, a long one, a point */
  x = t->r - inset (t) * 0.4 - 0.22 * s;
  if (print) {
    rgba (cr, HUD_DIM_RGB, 0.7);
    x = small_print (cr, reading, x, y, hh, -1) - 0.06 * s;
  }
  double dash = MAX (1.5, roundf (u * 0.6)), dy = roundf (mid - dash / 2);
  double shrt = 0.10 * s, lng = 0.42 * s;
  for (int pass = 0; pass < 2; pass++) {
    cairo_t *c = pass ? glow : cr;
    double at = x;
    rgba (c, HUD_RGB, 1);
    cairo_rectangle (c, at - shrt, dy, shrt, dash);
    at -= shrt + 0.04 * s;
    cairo_rectangle (c, at - lng, dy, lng, dash);
    at -= lng + 0.06 * s;
    cairo_fill (c);
    if (!pass) {
      rgba (cr, HUD_DIM_RGB, 0.7);
      cairo_rectangle (cr, at - dash, dy, dash, dash);
      cairo_fill (cr);
    }
  }
}

static GfxTex *
slab_new (const Tray *t)
{
  double u = N.dp, s = t->icon, D = t->front - t->back;
  double pad = ceil (MAX (4 * u, 0.12 * s)), drop = 0.17 * s;
  T.x = (int) floor (t->l - pad);
  T.y = (int) floor (t->back - pad);
  T.w = (int) ceil (t->r + pad) - T.x;
  T.h = (int) ceil (t->front + t->face + drop + pad) - T.y;
  cairo_surface_t *surf = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, T.w, T.h);
  cairo_t *cr = cairo_create (surf);
  cairo_translate (cr, -T.x, -T.y);

  /* its shadow on the wallpaper: the slab's foot, lower, blurred */
  cairo_t *mc;
  cairo_surface_t *m = mask_new (T.w, T.h, &mc);
  for (double dy = t->face; dy <= t->face + 0.07 * s; dy += 1) {
    top_path (mc, t, dy);
    cairo_fill (mc);
  }
  cairo_destroy (mc);
  blur (m, (int) roundf (0.05 * s));
  /* (not under the glass, which shows the wallpaper through it) */
  cairo_save (cr);
  cairo_rectangle (cr, T.x, T.y, T.w, T.h);
  top_path (cr, t, 0);
  cairo_set_fill_rule (cr, CAIRO_FILL_RULE_EVEN_ODD);
  cairo_clip (cr);
  cairo_set_source_rgba (cr, 0, 0.02, 0.04, 0.82);
  cairo_mask_surface (cr, m, T.x, T.y);
  cairo_restore (cr);
  cairo_surface_destroy (m);

  /* the front face: the top face's shape pushed down its height, all the way, where the top face does not cover it */
  cairo_save (cr);
  cairo_rectangle (cr, T.x, T.y, T.w, T.h);
  top_path (cr, t, 0);
  cairo_set_fill_rule (cr, CAIRO_FILL_RULE_EVEN_ODD);
  cairo_clip (cr);
  cairo_set_fill_rule (cr, CAIRO_FILL_RULE_WINDING);
  m = mask_new (T.w, T.h, &mc);
  for (double dy = 1; dy <= t->face; dy += 1) {
    top_path (mc, t, dy);
    cairo_fill (mc);
  }
  cairo_destroy (mc);
  cairo_pattern_t *g = cairo_pattern_create_linear (0, t->front, 0, t->front + t->face);
  stop (g, 0, FACE_RGB, 0.96);
  stop (g, 1, FACE_BOTTOM_RGB, 0.96);
  cairo_set_source (cr, g);
  cairo_mask_surface (cr, m, T.x, T.y);
  cairo_pattern_destroy (g);
  cairo_surface_destroy (m);
  /* its bottom edge, catching a little light */
  top_path (cr, t, t->face - 0.5);
  cairo_set_line_width (cr, 1);
  rgba (cr, RIM_RGB, 0.55);
  cairo_stroke (cr);
  cairo_restore (cr);

  /* the top face: smoked glass, darker at the back, lit towards the front edge */
  top_path (cr, t, 0);
  g = cairo_pattern_create_linear (0, t->back, 0, t->front);
  stop (g, 0, TOP_RGB, 0.5);
  stop (g, 0.55, 0x1C2A35, 0.6);
  stop (g, 1, TOP_FRONT_RGB, 0.76);
  cairo_set_source (cr, g);
  cairo_fill_preserve (cr);
  cairo_pattern_destroy (g);
  /* a faint sheen across its back */
  g = cairo_pattern_create_linear (0, t->back, 0, t->back + 0.45 * D);
  cairo_pattern_add_color_stop_rgba (g, 0, 1, 1, 1, 0.05);
  cairo_pattern_add_color_stop_rgba (g, 1, 1, 1, 1, 0);
  cairo_set_source (cr, g);
  cairo_fill_preserve (cr);
  cairo_pattern_destroy (g);
  /* its edges: grey glass at the back and the sides, brighter at the ends (the line's inner half, within the face) */
  cairo_save (cr);
  cairo_clip_preserve (cr);
  g = cairo_pattern_create_linear (t->l, 0, t->r, 0);
  stop (g, 0, RIM_END_RGB, 0.9);
  stop (g, 0.06, RIM_RGB, 0.8);
  stop (g, 0.94, RIM_RGB, 0.8);
  stop (g, 1, RIM_END_RGB, 0.9);
  cairo_set_source (cr, g);
  cairo_set_line_width (cr, 2 * MAX (1, roundf (u * 0.5)));
  cairo_stroke (cr);
  cairo_pattern_destroy (g);
  cairo_restore (cr);

  /* the front edge: a line of light along its bevel, brightest in the middle, and its glow */
  cairo_t *gc;
  cairo_surface_t *glow = mask_new (T.w, T.h, &gc);
  /* (from where the front corners' curves begin, the line's inner half as the rim's: one line round the face) */
  cairo_save (cr);
  cairo_rectangle (cr, T.x, t->front - FRONT_CUT * D, T.w, T.h);
  cairo_clip (cr);
  top_path (cr, t, 0);
  cairo_clip_preserve (cr);
  g = cairo_pattern_create_linear (t->l, 0, t->r, 0);
  stop (g, 0, EDGE_RGB, 0.95);
  stop (g, 0.3, EDGE_RGB, 0.95);
  stop (g, 0.4, 0x84ACBE, 1);
  stop (g, 0.5, EDGE_MID_RGB, 1);
  stop (g, 0.6, 0x84ACBE, 1);
  stop (g, 0.7, EDGE_RGB, 0.95);
  stop (g, 1, EDGE_RGB, 0.95);
  cairo_set_source (cr, g);
  cairo_set_line_width (cr, 2 * MAX (1, roundf (u * 0.5)));
  cairo_stroke (cr);
  cairo_pattern_destroy (g);
  cairo_restore (cr);
  cairo_set_line_width (gc, MAX (2, u * 1.2));
  cairo_move_to (gc, t->l + 0.1 * s, t->front);
  cairo_line_to (gc, t->r - 0.1 * s, t->front);
  cairo_stroke (gc);

  cairo_destroy (gc);
  blur (glow, (int) roundf (MAX (2, u * 1.6)));
  g = cairo_pattern_create_linear (t->l, 0, t->r, 0);
  stop (g, 0, HUD_RGB, 0);
  stop (g, 0.3, HUD_RGB, 0.04);
  stop (g, 0.4, HUD_RGB, 0.3);
  stop (g, 0.5, HUD_RGB, 0.65);
  stop (g, 0.6, HUD_RGB, 0.3);
  stop (g, 0.7, HUD_RGB, 0.04);
  stop (g, 1, HUD_RGB, 0);
  cairo_set_source (cr, g);
  cairo_mask_surface (cr, glow, T.x, T.y);
  cairo_pattern_destroy (g);
  cairo_surface_destroy (glow);

  /* the HUD's marks on the front face, its lit dashes glowing too */
  glow = mask_new (T.w, T.h, &gc);
  hud (cr, gc, t, u);
  cairo_destroy (gc);
  blur (glow, (int) roundf (MAX (1, u * 0.9)));
  rgba (cr, HUD_RGB, 0.6);
  cairo_mask_surface (cr, glow, T.x, T.y);
  cairo_surface_destroy (glow);

  cairo_destroy (cr);
  cairo_surface_flush (surf);
  GfxTex *tex = gfx_tex_from_bgra (T.w, T.h, cairo_image_surface_get_data (surf), cairo_image_surface_get_stride (surf));
  cairo_surface_destroy (surf);
  return tex;
}

void
tray_draw (const Tray *t)
{
  if (!T.slab || memcmp (&T.key, t, sizeof *t) || T.dp != (float) N.dp) {
    gfx_tex_free (T.slab);
    T.slab = slab_new (t);
    T.key = *t;
    T.dp = (float) N.dp;
  }
  if (T.slab)
    gfx_image (T.slab, T.x, T.y, T.w, T.h, 0, 1);
}

/* ---- the icons on it ------------------------------------------------------------------------------------------ */

/* the icon's bottom MIRROR_PART upside down, its rows fading away from its foot, softened a little, with clear texels
 * round it for the sampler to fade into: premultiplied BGRA, MIRROR_W × MIRROR_H */
guint8 *
tray_mirror_new (GdkPixbuf *pb)
{
  int w = gdk_pixbuf_get_width (pb), h = gdk_pixbuf_get_height (pb);
  int n = gdk_pixbuf_get_n_channels (pb), stride = gdk_pixbuf_get_rowstride (pb);
  gboolean alpha = gdk_pixbuf_get_has_alpha (pb);
  if (w < MIRROR_COLS || h < MIRROR_ROWS * 3 || n < 3)
    return NULL;
  const guint8 *src = gdk_pixbuf_read_pixels (pb);
  float px[MIRROR_ROWS][MIRROR_COLS][4];
  /* each texel the average of a 3 × 3 grid of samples in its part of the icon (row 0 its bottom) */
  for (int j = 0; j < MIRROR_ROWS; j++)
    for (int i = 0; i < MIRROR_COLS; i++) {
      float sum[4] = { 0 };
      for (int b = 0; b < 3; b++) {
        int y = h - 1 - (int) ((j + (b + 0.5f) / 3) * MIRROR_PART * h / MIRROR_ROWS);
        for (int a = 0; a < 3; a++) {
          int x = (int) ((i + (a + 0.5f) / 3) * w / MIRROR_COLS);
          const guint8 *p = src + (gsize) CLAMP (y, 0, h - 1) * stride + (gsize) CLAMP (x, 0, w - 1) * n;
          float al = alpha ? p[3] : 255;
          sum[0] += p[2] * al / 255;
          sum[1] += p[1] * al / 255;
          sum[2] += p[0] * al / 255;
          sum[3] += al;
        }
      }
      float f = powf (1 - (j + 0.5f) / MIRROR_ROWS, 1.4f);
      for (int c = 0; c < 4; c++)
        px[j][i][c] = sum[c] / 9 * f;
    }
  guint8 *out = g_malloc0 (MIRROR_W * MIRROR_H * 4);
  for (int j = 0; j < MIRROR_ROWS; j++)
    for (int i = 0; i < MIRROR_COLS; i++)
      for (int c = 0; c < 4; c++) {
        /* softened across: a 1-2-1 average */
        float v = (px[j][MAX (i - 1, 0)][c] + 2 * px[j][i][c] + px[j][MIN (i + 1, MIRROR_COLS - 1)][c]) / 4;
        out[(j * MIRROR_W + i + 2) * 4 + c] = (guint8) lroundf (CLAMP (v, 0, 255));
      }
  return out;
}

static GfxTex *
shadow_new (void)
{
  int w = SHADOW_W * 4, h = SHADOW_H * 4;
  cairo_surface_t *surf = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, w, h);
  cairo_t *cr = cairo_create (surf);
  cairo_scale (cr, w / 2.0, h / 2.0);
  cairo_translate (cr, 1, 1);
  cairo_pattern_t *g = cairo_pattern_create_radial (0, 0, 0, 0, 0, 1);
  cairo_pattern_add_color_stop_rgba (g, 0, 0, 0, 0, 0.9);
  cairo_pattern_add_color_stop_rgba (g, 0.5, 0, 0, 0, 0.55);
  cairo_pattern_add_color_stop_rgba (g, 1, 0, 0, 0, 0);
  cairo_set_source (cr, g);
  cairo_paint (cr);
  cairo_pattern_destroy (g);
  cairo_destroy (cr);
  cairo_surface_flush (surf);
  GfxTex *t = gfx_tex_from_bgra (w, h, cairo_image_surface_get_data (surf), cairo_image_surface_get_stride (surf));
  cairo_surface_destroy (surf);
  return t;
}

void
tray_draw_icon (const Tray *t, Tile *tile, float x, float y)
{
  if (!tile || tile->hidden)
    return;
  float s = t->icon, foot = y + s;
  /* its reflection from its foot to the front edge, the icon's width over MIRROR_COLS */
  if (!tile->mirror_tex && tile->mirror)
    tile->mirror_tex = gfx_tex_from_bgra (MIRROR_W, MIRROR_H, tile->mirror, MIRROR_W * 4);
  float h = (t->front - dp (0.5) - foot) * MIRROR_H / MIRROR_ROWS;
  if (tile->mirror_tex && h > 0) {
    float w = s * MIRROR_W / MIRROR_COLS;
    gfx_image (tile->mirror_tex, x + s / 2 - w / 2, foot, w, h, 0, 0.34f);
  }
  /* and a tight shadow at its foot */
  if (!T.shadow)
    T.shadow = shadow_new ();
  if (T.shadow)
    gfx_image (T.shadow, x + 0.02f * s, foot - 0.035f * s, 0.96f * s, 0.06f * s, 0, 0.55f);
}

void
tray_forget (void)
{
  gfx_tex_free (T.slab);
  gfx_tex_free (T.shadow);
  T.slab = T.shadow = NULL;
}
