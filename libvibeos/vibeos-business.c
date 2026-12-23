/* vibeos-business: see vibeos-business-private.h. */
#include "vibeos-business-private.h"
#include "vibeos-style.h"
#include "vibeos-baked-private.h"

#include <math.h>

/* the textures' density: tools/iconpack-business/make-business-pack.py UI_DP */
#define TEX_DP          4.0
/* each texture's canvas round what it shows (make-business-pack.py: row_coin, switch_track, switch_knob margins) */
#define COIN_DP         40.0
#define COIN_MARGIN     4.0
#define TRACK_W_DP      52.0
#define TRACK_MARGIN    6.0
#define KNOB_DP         26.0
#define KNOB_MARGIN     6.0

gboolean
_vibeos_business (void)
{
  return vibeos_theme_get_ui (vibeos_theme_get_default ()) == VIBEOS_UI_BUSINESS;
}

GdkRGBA
_vibeos_business_rgba (guint32 rgb, float alpha)
{
  return (GdkRGBA) { ((rgb >> 16) & 0xff) / 255.f, ((rgb >> 8) & 0xff) / 255.f, (rgb & 0xff) / 255.f, alpha };
}

/* a texture of business/, loaded once */
static GdkTexture *
texture (const char *name)
{
  static GHashTable *textures;
  GdkTexture *t;

  if (!textures)
    textures = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_object_unref);
  t = g_hash_table_lookup (textures, name);
  if (!t)
    {
      g_autofree char *path = g_strconcat ("/vibeos/libvibeos/business/", name, NULL);

      t = gdk_texture_new_from_resource (path);
      g_hash_table_insert (textures, g_strdup (name), t);
    }
  return t;
}

static void
fill_rounded (GtkSnapshot *snapshot, const GskRoundedRect *shape, guint32 rgb, float alpha)
{
  GdkRGBA c = _vibeos_business_rgba (rgb, alpha);

  gtk_snapshot_push_rounded_clip (snapshot, shape);
  gtk_snapshot_append_color (snapshot, &c, &shape->bounds);
  gtk_snapshot_pop (snapshot);
}

void
_vibeos_business_leather (GtkSnapshot *snapshot, GtkWidget *widget, const graphene_rect_t *rect, double ox,
                          double oy)
{
  GdkTexture *t = texture ("leather.png");

  _vibeos_snapshot_tiles (snapshot, t, rect, ox, oy, gdk_texture_get_width (t) / TEX_DP);
}

/* a card piece to bake: its corners, its edges */
typedef struct {
  GskRoundedRect      shape;      /* at (0, 0) */
  VibeosBusinessEdges edges;
} Rim;

/* the leather's two outlines in a piece: inside the rim (the dark line's outside), and inside that line */
static void
leather_outlines (const GskRoundedRect *shape, VibeosBusinessEdges edges, GskRoundedRect *seam, GskRoundedRect *inner)
{
  gboolean top = edges & VIBEOS_BUSINESS_TOP, bottom = edges & VIBEOS_BUSINESS_BOTTOM;
  const double W = VIBEOS_BUSINESS_RIM_W;

  *seam = *shape;
  gsk_rounded_rect_shrink (seam, top ? W - 0.67 : 0, W - 0.67, bottom ? W - 0.67 : 0, W - 0.67);
  *inner = *seam;
  gsk_rounded_rect_shrink (inner, top ? 0.67 : 0, 0.67, bottom ? 0.67 : 0, 0.67);
}

/* the rim and its shade on the leather, the leather's place clear: the same for every piece of its size, corners and
 * edges, so drawn once and kept (vibeos-baked), in its own coordinates */
static void
rim_baked (GtkSnapshot *snapshot, double w, double h, gconstpointer data)
{
  const Rim *rim = data;
  const GskRoundedRect *shape = &rim->shape;
  const graphene_rect_t *b = &shape->bounds;
  gboolean top = rim->edges & VIBEOS_BUSINESS_TOP, bottom = rim->edges & VIBEOS_BUSINESS_BOTTOM;
  GskRoundedRect band = *shape, crest = *shape, foot = *shape, seam, inner;
  double r = MAX (shape->corner[GSK_CORNER_TOP_LEFT].width, shape->corner[GSK_CORNER_BOTTOM_LEFT].width);
  double span = MAX (r, 12), hgt = b->size.height;

  leather_outlines (shape, rim->edges, &seam, &inner);
  /* all of it but the leather inside the dark line */
  gtk_snapshot_push_mask (snapshot, GSK_MASK_MODE_INVERTED_ALPHA);
  fill_rounded (snapshot, &inner, 0x000000, 1);
  gtk_snapshot_pop (snapshot);
  /* The rim, a polished band with a broad flat crown (review 3: 6 px across at 1080 px, L 188-225), from the outside
   * in: its dark edge, the crown, the polish's brighter line along its middle, then a dark line 2 px wide (L 31-45)
   * where it meets the leather; lit from above, so brightest along the top and darkest along the bottom (the
   * gradients run over the corners, where a group's first and last rows turn) */
  fill_rounded (snapshot, shape, VIBEOS_BUSINESS_RIM_LO, 1);
  gsk_rounded_rect_shrink (&band, top ? 0.35 : 0, 0.35, bottom ? 0.35 : 0, 0.35);
  gtk_snapshot_push_rounded_clip (snapshot, &band);
  {
    GskColorStop stops[4] = {
      { 0, _vibeos_business_rgba (top ? VIBEOS_BUSINESS_RIM_HI : VIBEOS_BUSINESS_RIM, 1) },
      { top ? MIN (span / hgt, 0.5) : 0.0, _vibeos_business_rgba (VIBEOS_BUSINESS_RIM, 1) },
      { bottom ? MAX (1 - span / hgt, 0.5) : 1.0, _vibeos_business_rgba (VIBEOS_BUSINESS_RIM, 1) },
      { 1, _vibeos_business_rgba (bottom ? 0xb88e6e : VIBEOS_BUSINESS_RIM, 1) },
    };
    gtk_snapshot_append_linear_gradient (snapshot, b, &GRAPHENE_POINT_INIT (b->origin.x, b->origin.y),
                                         &GRAPHENE_POINT_INIT (b->origin.x, b->origin.y + hgt), stops, 4);
  }
  gtk_snapshot_pop (snapshot);
  /* the crest: a light line along the crown's middle */
  gsk_rounded_rect_shrink (&crest, top ? 0.95 : 0, 0.95, bottom ? 0.95 : 0, 0.95);
  gsk_rounded_rect_shrink (&foot, top ? 1.6 : 0, 1.6, bottom ? 1.6 : 0, 1.6);
  gtk_snapshot_push_rounded_clip (snapshot, &crest);
  {
    GskColorStop stops[3] = {
      { 0, _vibeos_business_rgba (top ? 0xfff4e4 : 0xf0d0b2, 1) },
      { top ? MIN (span / hgt, 0.5) : 0.0, _vibeos_business_rgba (0xf0d0b2, 1) },
      { 1, _vibeos_business_rgba (bottom ? 0xd0aa8a : 0xf0d0b2, 1) },
    };
    gtk_snapshot_append_linear_gradient (snapshot, b, &GRAPHENE_POINT_INIT (b->origin.x, b->origin.y),
                                         &GRAPHENE_POINT_INIT (b->origin.x, b->origin.y + hgt), stops, 3);
  }
  gtk_snapshot_pop (snapshot);
  /* the crown again inside the crest, so the crest is a line */
  gtk_snapshot_push_rounded_clip (snapshot, &foot);
  {
    GskColorStop stops[2] = {
      { 0, _vibeos_business_rgba (VIBEOS_BUSINESS_RIM, 1) },
      { 1, _vibeos_business_rgba (bottom ? 0xb88e6e : VIBEOS_BUSINESS_RIM, 1) },
    };
    gtk_snapshot_append_linear_gradient (snapshot, b, &GRAPHENE_POINT_INIT (b->origin.x, b->origin.y),
                                         &GRAPHENE_POINT_INIT (b->origin.x, b->origin.y + hgt), stops, 2);
  }
  gtk_snapshot_pop (snapshot);
  /* the dark line inside the crown */
  fill_rounded (snapshot, &seam, VIBEOS_BUSINESS_SEAM, 1);
  gtk_snapshot_pop (snapshot);
  gtk_snapshot_push_rounded_clip (snapshot, &inner);
  {
    /* the rim's shade on the leather: along the card's own edges only, so a row in the middle of a card shows none
     * where it meets the next (the shadow's outline runs on past those, clipped) */
    GdkRGBA shade = { 0, 0, 0, 0.40f }, bevel = _vibeos_business_rgba (0x5f5148, 0.45f);
    GskRoundedRect outline = inner;

    if (!top)
      {
        outline.bounds.origin.y -= 24;
        outline.bounds.size.height += 24;
      }
    if (!bottom)
      outline.bounds.size.height += 24;
    /* the leather's own bevel at the seam, catching the light, then the rim's shade beyond it */
    gtk_snapshot_append_inset_shadow (snapshot, &outline, &shade, 0, 1.2, 0, 3.0);
    gtk_snapshot_append_inset_shadow (snapshot, &outline, &bevel, 0, 0, 0.7, 0.6);
  }
  gtk_snapshot_pop (snapshot);
}

/* how deep the kept pieces of a rim reach in from its edges: the rim and its shade on the leather (about 6 dp at most),
 * and along the top and the bottom the corners' turn */
#define BAKED_SIDE      (VIBEOS_BUSINESS_RIM_W + 8.0)

void
_vibeos_business_card (GtkSnapshot *snapshot, GtkWidget *widget, const GskRoundedRect *shape,
                       VibeosBusinessEdges edges, double ox, double oy)
{
  const graphene_rect_t *b = &shape->bounds;
  gboolean top = edges & VIBEOS_BUSINESS_TOP, bottom = edges & VIBEOS_BUSINESS_BOTTOM;
  double rt = MAX (shape->corner[GSK_CORNER_TOP_LEFT].height, shape->corner[GSK_CORNER_TOP_RIGHT].height);
  double rb = MAX (shape->corner[GSK_CORNER_BOTTOM_LEFT].height, shape->corner[GSK_CORNER_BOTTOM_RIGHT].height);
  GskRoundedRect seam, inner;
  Rim rim = { *shape, edges };
  char key[160];

  /* the leather, laid from (ox, oy) as the rest of its card, inside the dark line (it runs on under the line, which
   * the rim drawn over it hides), and a soft sheen from the top left, as a lamp above the card gives */
  leather_outlines (shape, edges, &seam, &inner);
  gtk_snapshot_push_rounded_clip (snapshot, &seam);
  _vibeos_business_leather (snapshot, widget, &seam.bounds, ox, oy);
  {
    GskColorStop sheen[2] = {
      { 0, { 1, 0.9f, 0.8f, 0.04f } },
      { 1, { 0, 0, 0, 0.14f } },
    };
    gtk_snapshot_append_linear_gradient (snapshot, &seam.bounds, &GRAPHENE_POINT_INIT (inner.bounds.origin.x, oy),
                                         &GRAPHENE_POINT_INIT (inner.bounds.origin.x + inner.bounds.size.width,
                                                               oy + 600), sheen, 2);
  }
  gtk_snapshot_pop (snapshot);
  /* the rim over it, from its kept pieces */
  gsk_rounded_rect_offset (&rim.shape, -b->origin.x, -b->origin.y);
  g_snprintf (key, sizeof key, "business-rim %u %.2f,%.2f %.2f,%.2f %.2f,%.2f %.2f,%.2f", (guint) edges,
              shape->corner[0].width, shape->corner[0].height, shape->corner[1].width, shape->corner[1].height,
              shape->corner[2].width, shape->corner[2].height, shape->corner[3].width, shape->corner[3].height);
  _vibeos_baked (snapshot, widget, key, b, BAKED_SIDE, BAKED_SIDE, top ? MAX (rt, 0) + BAKED_SIDE : 0,
                 bottom ? MAX (rb, 0) + BAKED_SIDE : 0, rim_baked, &rim);
}

void
_vibeos_business_separator (GtkSnapshot *snapshot, GtkWidget *widget, double x0, double x1, double y)
{
  /* a fine bead of rose gold (lit along its top) over a dark line, as the mock-ups' (review 1: 2 px #F6DDC4 / #DAC0A5
   * over 1 px #2A1B0E at 1080 px across) */
  GskColorStop bead[2] = {
    { 0, _vibeos_business_rgba (0xf6ddc4, 1) },
    { 1, _vibeos_business_rgba (0xdac0a5, 1) },
  };
  GdkRGBA shade = _vibeos_business_rgba (0x2a1b0e, 0.9f);

  if (x1 <= x0)
    return;
  gtk_snapshot_append_color (snapshot, &shade, &GRAPHENE_RECT_INIT (x0, y + 0.67, x1 - x0, 0.4));
  gtk_snapshot_append_linear_gradient (snapshot, &GRAPHENE_RECT_INIT (x0, y, x1 - x0, 0.67),
                                       &GRAPHENE_POINT_INIT (x0, y), &GRAPHENE_POINT_INIT (x0, y + 0.67), bead, 2);
}

void
_vibeos_business_coin (GtkSnapshot *snapshot, GtkWidget *widget, const graphene_rect_t *circle,
                       const char *icon_name, double icon_size)
{
  double k = circle->size.width / COIN_DP, m = COIN_MARGIN * k;
  graphene_rect_t canvas = GRAPHENE_RECT_INIT (circle->origin.x - m, circle->origin.y - m, circle->size.width + 2 * m,
                                               circle->size.height + 2 * m);

  gtk_snapshot_append_texture (snapshot, texture ("coin.png"), &canvas);
  if (icon_name)
    {
      /* pressed into the metal: its lit lower edge, then the glyph, dark */
      double x = circle->origin.x + (circle->size.width - icon_size) / 2;
      double y = circle->origin.y + (circle->size.height - icon_size) / 2;
      GdkRGBA lit = _vibeos_business_rgba (0xffe2c8, 0.55f);
      GdkRGBA dark = _vibeos_business_rgba (VIBEOS_BUSINESS_GLYPH_DARK, 1);

      vibeos_snapshot_icon (snapshot, widget, icon_name, x, y + 0.8, icon_size, &lit);
      vibeos_snapshot_icon (snapshot, widget, icon_name, x, y, icon_size, &dark);
    }
}

void
_vibeos_business_switch (GtkSnapshot *snapshot, GtkWidget *widget, double x, double y, double w, double h,
                         double knob, double inset, double position)
{
  double k = w / TRACK_W_DP, side = (TRACK_W_DP + 2 * TRACK_MARGIN) * k;
  double cx = x + w / 2, cy = y + h / 2;
  graphene_rect_t track = GRAPHENE_RECT_INIT (cx - side / 2, cy - side / 2, side, side);
  double kside = knob * (KNOB_DP + 2 * KNOB_MARGIN) / KNOB_DP;
  double kx = x + inset + knob / 2 + (w - 2 * inset - knob) * position;
  graphene_rect_t kr = GRAPHENE_RECT_INIT (kx - kside / 2, cy - kside / 2, kside, kside);

  /* the tracks crossfade and the knob turns from dark metal to bronze as it slides */
  gtk_snapshot_append_texture (snapshot, texture ("switch-track-off.png"), &track);
  if (position > 0)
    {
      gtk_snapshot_push_opacity (snapshot, position);
      gtk_snapshot_append_texture (snapshot, texture ("switch-track-on.png"), &track);
      gtk_snapshot_pop (snapshot);
    }
  if (position < 1)
    {
      gtk_snapshot_push_opacity (snapshot, 1 - position);
      gtk_snapshot_append_texture (snapshot, texture ("switch-knob-off.png"), &kr);
      gtk_snapshot_pop (snapshot);
    }
  if (position > 0)
    {
      gtk_snapshot_push_opacity (snapshot, position);
      gtk_snapshot_append_texture (snapshot, texture ("switch-knob-on.png"), &kr);
      gtk_snapshot_pop (snapshot);
    }
}
