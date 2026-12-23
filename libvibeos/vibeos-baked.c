/* vibeos-baked: see vibeos-baked-private.h. */
#include "vibeos-baked-private.h"

#include <math.h>
#include <string.h>

/* the textures kept: a few for each size of row on the screen (each piece a strip along an edge); past this many
 * (sizes come and go: a rotation, another scale), all are let go and the ones in use made again */
#define MAX_KEPT 160

/* the pieces are drawn with cairo, once: GSK's cairo renderer, made for the display the first time */
static GskRenderer *
renderer_for (GdkDisplay *display)
{
  static GskRenderer *renderer;
  static GdkDisplay *its_display;

  if (renderer && its_display != display)
    {
      gsk_renderer_unrealize (renderer);
      g_clear_object (&renderer);
    }
  if (!renderer)
    {
      renderer = gsk_cairo_renderer_new ();
      if (!gsk_renderer_realize_for_display (renderer, display, NULL))
        {
          g_clear_object (&renderer);
          return NULL;
        }
      its_display = display;
    }
  return renderer;
}

/* the piece of the part from device pixel (x0, y0) to (x1, y1) of it, drawn at `scale` */
static GdkTexture *
bake (GtkWidget *widget, const char *key, double w, double h, double scale, int x0, int y0, int x1, int y1,
      VibeosBakeFunc draw, gconstpointer data)
{
  static GHashTable *kept;
  g_autofree char *name = g_strdup_printf ("%s %.3fx%.3f @%.4f %d,%d-%d,%d", key, w, h, scale, x0, y0, x1, y1);
  GskRenderer *renderer;
  GtkSnapshot *s;
  GskRenderNode *node;
  GdkTexture *t;

  if (!kept)
    kept = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_object_unref);
  if ((t = g_hash_table_lookup (kept, name)))
    return t;
  if (!(renderer = renderer_for (gtk_widget_get_display (widget))))
    return NULL;
  /* in device pixels from the piece's corner, clipped to it */
  s = gtk_snapshot_new ();
  gtk_snapshot_translate (s, &GRAPHENE_POINT_INIT (-x0, -y0));
  gtk_snapshot_push_clip (s, &GRAPHENE_RECT_INIT (x0, y0, x1 - x0, y1 - y0));
  gtk_snapshot_scale (s, scale, scale);
  draw (s, w, h, data);
  gtk_snapshot_pop (s);
  if (!(node = gtk_snapshot_free_to_node (s)))
    return NULL;
  t = gsk_renderer_render_texture (renderer, node, &GRAPHENE_RECT_INIT (0, 0, x1 - x0, y1 - y0));
  gsk_render_node_unref (node);
  if (!t)
    return NULL;
  if (g_hash_table_size (kept) >= MAX_KEPT)
    g_hash_table_remove_all (kept);
  g_hash_table_insert (kept, g_steal_pointer (&name), t);
  return t;
}

static double
screen_scale (GtkWidget *widget)
{
  GtkNative *native = gtk_widget_get_native (widget);
  GdkSurface *surface = native ? gtk_native_get_surface (native) : NULL;

  return surface ? gdk_surface_get_scale (surface) : gtk_widget_get_scale_factor (widget);
}

void
_vibeos_baked (GtkSnapshot *snapshot, GtkWidget *widget, const char *key, const graphene_rect_t *bounds,
               double left, double right, double top, double bottom, VibeosBakeFunc draw, gconstpointer data)
{
  double w = bounds->size.width, h = bounds->size.height, scale = screen_scale (widget);
  /* the pieces' edges, in device pixels from the part's corner: so they meet exactly, each drawn pixel for pixel */
  int W = (int) ceil (w * scale - 0.01), H = (int) ceil (h * scale - 0.01);
  int L = (int) ceil (left * scale), R = (int) ceil (right * scale);
  int T = (int) ceil (top * scale), B = (int) ceil (bottom * scale);
  int pieces[4][4];
  int n = 0;
  double ox, oy;

  if (W < 1 || H < 1 || scale <= 0)
    return;
  if ((L == 0 && R == 0 && T == 0 && B == 0) || L + R >= W || T + B >= H)
    {
      /* kept whole: asked so, or too small for pieces */
      memcpy (pieces[n++], (int[4]) { 0, 0, W, H }, sizeof pieces[0]);
    }
  else
    {
      if (T > 0)
        memcpy (pieces[n++], (int[4]) { 0, 0, W, T }, sizeof pieces[0]);
      if (B > 0)
        memcpy (pieces[n++], (int[4]) { 0, H - B, W, H }, sizeof pieces[0]);
      if (L > 0)
        memcpy (pieces[n++], (int[4]) { 0, T, L, H - B }, sizeof pieces[0]);
      if (R > 0)
        memcpy (pieces[n++], (int[4]) { W - R, T, W, H - B }, sizeof pieces[0]);
    }
  /* the pieces on the widget's own device pixels (the screen's, where the widget is on them), so drawn sharp */
  ox = round (bounds->origin.x * scale) / scale;
  oy = round (bounds->origin.y * scale) / scale;
  for (int i = 0; i < n; i++)
    {
      int *p = pieces[i];
      GdkTexture *t = bake (widget, key, w, h, scale, p[0], p[1], p[2], p[3], draw, data);
      graphene_rect_t at = GRAPHENE_RECT_INIT (ox + p[0] / scale, oy + p[1] / scale, (p[2] - p[0]) / scale,
                                               (p[3] - p[1]) / scale);

      if (t)
        gtk_snapshot_append_texture (snapshot, t, &at);
      else
        {
          /* no texture (no renderer): the piece drawn as it is */
          gtk_snapshot_push_clip (snapshot, &at);
          gtk_snapshot_save (snapshot);
          gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (ox, oy));
          draw (snapshot, w, h, data);
          gtk_snapshot_restore (snapshot);
          gtk_snapshot_pop (snapshot);
        }
    }
}

/* ---- text shades ---- */

/* the text of a node (a label's), alone, in `color`: its glyph runs as they are placed, nothing else */
static GskRenderNode *
glyphs_only (GskRenderNode *node, const GdkRGBA *color)
{
  GskRenderNode *child, *out = NULL;

  switch (gsk_render_node_get_node_type (node))
    {
    case GSK_CONTAINER_NODE:
      {
        guint n = gsk_container_node_get_n_children (node), k = 0;
        GskRenderNode **kids = g_newa (GskRenderNode *, MAX (n, 1));

        for (guint i = 0; i < n; i++)
          if ((child = glyphs_only (gsk_container_node_get_child (node, i), color)))
            kids[k++] = child;
        if (k == 1)
          return kids[0];
        if (k > 1)
          out = gsk_container_node_new (kids, k);
        for (guint i = 0; i < k; i++)
          gsk_render_node_unref (kids[i]);
        return out;
      }
    case GSK_TRANSFORM_NODE:
      if (!(child = glyphs_only (gsk_transform_node_get_child (node), color)))
        return NULL;
      out = gsk_transform_node_new (child, gsk_transform_node_get_transform (node));
      break;
    case GSK_CLIP_NODE:
      if (!(child = glyphs_only (gsk_clip_node_get_child (node), color)))
        return NULL;
      out = gsk_clip_node_new (child, gsk_clip_node_get_clip (node));
      break;
    case GSK_ROUNDED_CLIP_NODE:
      if (!(child = glyphs_only (gsk_rounded_clip_node_get_child (node), color)))
        return NULL;
      out = gsk_rounded_clip_node_new (child, gsk_rounded_clip_node_get_clip (node));
      break;
    case GSK_OPACITY_NODE:
      if (!(child = glyphs_only (gsk_opacity_node_get_child (node), color)))
        return NULL;
      out = gsk_opacity_node_new (child, gsk_opacity_node_get_opacity (node));
      break;
    case GSK_SHADOW_NODE:
      return glyphs_only (gsk_shadow_node_get_child (node), color);
    case GSK_DEBUG_NODE:
      return glyphs_only (gsk_debug_node_get_child (node), color);
    case GSK_TEXT_NODE:
      {
        guint n;
        const PangoGlyphInfo *glyphs = gsk_text_node_get_glyphs (node, &n);
        PangoGlyphString *run;

        /* an emoji's own colours are no shade */
        if (gsk_text_node_has_color_glyphs (node) || !n)
          return NULL;
        run = pango_glyph_string_new ();
        pango_glyph_string_set_size (run, (int) n);
        memcpy (run->glyphs, glyphs, n * sizeof *glyphs);
        out = gsk_text_node_new (gsk_text_node_get_font (node), run, color, gsk_text_node_get_offset (node));
        pango_glyph_string_free (run);
        return out;
      }
    default:
      return NULL;
    }
  gsk_render_node_unref (child);
  return out;
}

void
_vibeos_snapshot_shaded (GtkWidget *widget, GtkWidget *child, GtkSnapshot *snapshot, double dy, double blur,
                         float alpha)
{
  /* the blur's spread (GSK's: a radius r is a Gaussian of sigma r/2), sampled at -sigma, 0 and sigma each way */
  static const float weight[3] = { 0.274f, 0.452f, 0.274f };
  double sigma = blur / 2;
  GtkSnapshot *s = gtk_snapshot_new ();
  GskRenderNode *node;

  gtk_widget_snapshot_child (widget, child, s);
  if (!(node = gtk_snapshot_free_to_node (s)))
    return;
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++)
      {
        /* each copy's share of the shade, so that where all of them cover it is `alpha` deep */
        float w = weight[i] * weight[j];
        GdkRGBA c = { 0, 0, 0, 1 - powf (1 - alpha, w) };
        GskRenderNode *copy;

        if (sigma <= 0 && (i != 1 || j != 1))
          continue;
        if (sigma <= 0)
          c.alpha = alpha;
        if (!(copy = glyphs_only (node, &c)))
          break;
        gtk_snapshot_save (snapshot);
        gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT ((i - 1) * sigma, dy + (j - 1) * sigma));
        gtk_snapshot_append_node (snapshot, copy);
        gtk_snapshot_restore (snapshot);
        gsk_render_node_unref (copy);
      }
  gtk_snapshot_append_node (snapshot, node);
  gsk_render_node_unref (node);
}

/* ---- tiled textures ---- */

void
_vibeos_snapshot_tiles (GtkSnapshot *snapshot, GdkTexture *texture, const graphene_rect_t *rect, double ox, double oy,
                        double tile)
{
  /* the tile that holds the rect's corner, on the grid laid from (ox, oy), then every tile the rect reaches */
  double x0 = ox + floor ((rect->origin.x - ox) / tile) * tile, y0 = oy + floor ((rect->origin.y - oy) / tile) * tile;
  double x1 = rect->origin.x + rect->size.width, y1 = rect->origin.y + rect->size.height;

  if (tile <= 0 || rect->size.width <= 0 || rect->size.height <= 0)
    return;
  gtk_snapshot_push_clip (snapshot, rect);
  for (int j = 0; y0 + j * tile < y1; j++)
    for (int i = 0; x0 + i * tile < x1; i++)
      gtk_snapshot_append_texture (snapshot, texture, &GRAPHENE_RECT_INIT (x0 + i * tile, y0 + j * tile, tile, tile));
  gtk_snapshot_pop (snapshot);
}
