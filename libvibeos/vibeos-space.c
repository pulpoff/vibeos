/* vibeos-space: see vibeos-space-private.h. */
#include "vibeos-space-private.h"
#include "vibeos-style.h"
#include "vibeos-baked-private.h"

#include <math.h>

/* the textures' density: tools/iconpack-space/make-space-pack.py UI_DP */
#define TEX_DP          4.0
/* each texture's canvas round what it shows (make-space-pack.py: bezel, screw, switch_track, switch_knob margins) */
#define BEZEL_DP        40.0
#define BEZEL_MARGIN    4.0
#define SCREW_DP        5.0
#define SCREW_MARGIN    1.5
#define TRACK_W_DP      52.0
#define TRACK_MARGIN    6.0
#define KNOB_DP         26.0
#define KNOB_MARGIN     6.0

/* the frame (dp), as the mock-ups' at 2.1 px a dp: the corners cut 9 dp along each side, the frame RIM wide; along
 * the top and the bottom a dark hatched slot is let into it from TAB_A to TAB_B of the width in from each end, the
 * middle beyond them set back DIP, and on it a raised rail from RAIL_A of the width in, up to RAIL under the frame's
 * outside (the frame EXTRA wider along the top and the bottom than down the sides); down the sides, vents VENT long
 * stand OUT out of it, VENT_FROM from a plate's top or bottom (in the
 * middle of a plate of one row); a screw SCREW across in each corner, its centre SCREW_AT in from the frame's
 * outside both ways */
#define CUT             9.0
#define RIM             VIBEOS_SPACE_RIM
#define OUT             VIBEOS_SPACE_TAB_OUT
#define DIP             2.4
#define RAIL            0.6
#define TAB_A           0.11
#define TAB_B           0.27
#define RAIL_A          0.35
#define EXTRA           2.5             /* the frame's top and bottom that much wider than its sides */
#define VENT            22.0
#define VENT_FROM       22.0
#define SCREW           3.8
#define SCREW_AT        (RIM + 5.0)

gboolean
_vibeos_space (void)
{
  return vibeos_theme_get_ui (vibeos_theme_get_default ()) == VIBEOS_UI_SPACE;
}

GdkRGBA
_vibeos_space_rgba (guint32 rgb, float alpha)
{
  return (GdkRGBA) { ((rgb >> 16) & 0xff) / 255.f, ((rgb >> 8) & 0xff) / 255.f, (rgb & 0xff) / 255.f, alpha };
}

/* a texture of space/, loaded once */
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
      g_autofree char *path = g_strconcat ("/vibeos/libvibeos/space/", name, NULL);

      t = gdk_texture_new_from_resource (path);
      g_hash_table_insert (textures, g_strdup (name), t);
    }
  return t;
}

typedef struct {
  double x, y;
} Pt;

static GskPath *
polygon (const Pt *p, int n)
{
  GskPathBuilder *b = gsk_path_builder_new ();

  gsk_path_builder_move_to (b, p[0].x, p[0].y);
  for (int i = 1; i < n; i++)
    gsk_path_builder_line_to (b, p[i].x, p[i].y);
  gsk_path_builder_close (b);
  return gsk_path_builder_free_to_path (b);
}

static void
fill (GtkSnapshot *snapshot, GskPath *path, guint32 rgb, float alpha)
{
  GdkRGBA c = _vibeos_space_rgba (rgb, alpha);

  gtk_snapshot_append_fill (snapshot, path, GSK_FILL_RULE_WINDING, &c);
}

/* a vertical gradient over `area` inside `path`, from y0 to y1 */
static void
fill_gradient (GtkSnapshot *snapshot, GskPath *path, const graphene_rect_t *area, double y0, double y1,
               const GskColorStop *stops, gsize n)
{
  gtk_snapshot_push_fill (snapshot, path, GSK_FILL_RULE_WINDING);
  gtk_snapshot_append_linear_gradient (snapshot, area, &GRAPHENE_POINT_INIT (area->origin.x, y0),
                                       &GRAPHENE_POINT_INIT (area->origin.x, y1), stops, n);
  gtk_snapshot_pop (snapshot);
}

static void
stroke (GtkSnapshot *snapshot, GskPath *path, double width, guint32 rgb, float alpha)
{
  GskStroke *s = gsk_stroke_new (width);
  GdkRGBA c = _vibeos_space_rgba (rgb, alpha);

  gsk_stroke_set_line_join (s, GSK_LINE_JOIN_MITER);
  gtk_snapshot_append_stroke (snapshot, path, s, &c);
  gsk_stroke_free (s);
}

/* ---- the frame's outline ---------------------------------------------------------------------------------------- */

#define MAX_PTS 64

typedef struct {
  Pt  p[MAX_PTS];
  int n;
} Poly;

static void
add (Poly *q, double x, double y)
{
  if (q->n < MAX_PTS)
    q->p[q->n++] = (Pt) { x, y };
}

/* the polygon q moved d in, its corners mitred: each side moved in along its normal (right of the way round,
 * clockwise on the screen), where the moved sides meet */
static GskPath *
inset (const Poly *q, double d, double dx, double dy)
{
  Pt out[MAX_PTS] = { { 0, 0 } };

  for (int i = 0; i < q->n; i++)
    {
      Pt a = q->p[(i + q->n - 1) % q->n], b = q->p[i], c = q->p[(i + 1) % q->n];
      double ux = b.x - a.x, uy = b.y - a.y, vx = c.x - b.x, vy = c.y - b.y;
      double lu = MAX (hypot (ux, uy), 1e-6), lv = MAX (hypot (vx, vy), 1e-6);
      double n1x = -uy / lu, n1y = ux / lu, n2x = -vy / lv, n2y = vx / lv;
      double k = d / MAX (1 + n1x * n2x + n1y * n2y, 0.2);

      out[i] = (Pt) { b.x + (n1x + n2x) * k + dx, b.y + (n1y + n2y) * k + dy };
    }
  return polygon (out, q->n);
}

/* where a piece's frame is: its outside OUT in from the bounds (the room the tabs and the vents stand out into); a
 * middle piece's runs on past its top and bottom, clipped */
typedef struct {
  double x0, x1, y0, y1, c;
  gboolean top, bottom;
  double ta0, ta1, tb0, tb1;   /* the tabs along the top and the bottom */
  double ra0, ra1;             /* the rail between them */
  double vent[2];              /* the vents' tops, or -1 */
} Frame;

static void
frame_init (Frame *f, const graphene_rect_t *b, VibeosSpaceEdges edges)
{
  double h = b->size.height, w;

  f->top = edges & VIBEOS_SPACE_TOP;
  f->bottom = edges & VIBEOS_SPACE_BOTTOM;
  f->x0 = b->origin.x + OUT;
  f->x1 = b->origin.x + b->size.width - OUT;
  f->y0 = f->top ? b->origin.y + OUT : b->origin.y - 40;
  f->y1 = f->bottom ? b->origin.y + h - OUT : b->origin.y + h + 40;
  f->c = CUT;
  w = f->x1 - f->x0;
  f->ta0 = f->x0 + w * TAB_A, f->ta1 = f->x0 + w * TAB_B;
  f->tb0 = f->x1 - w * TAB_B, f->tb1 = f->x1 - w * TAB_A;
  f->ra0 = f->x0 + w * RAIL_A, f->ra1 = f->x1 - w * RAIL_A;
  f->vent[0] = f->vent[1] = -1;
  if (f->top && f->bottom)
    {
      if (h >= VENT + 2 * CUT + 8)
        f->vent[0] = b->origin.y + (h - VENT) / 2;
    }
  else if (f->top)
    {
      if (h >= VENT_FROM + VENT + 4)
        f->vent[0] = f->y0 + VENT_FROM;
    }
  else if (f->bottom && h >= VENT_FROM + VENT + 4)
    f->vent[1] = f->y1 - VENT_FROM - VENT;
}

/* the outline: with its set-back middles, their rails and its vents (`profile`), or without (the groove and the plate
 * inside run straight) */
static void
frame_outline (const Frame *f, gboolean profile, Poly *q)
{
  double c = f->c, y0 = profile ? f->y0 : f->y0 + EXTRA, y1 = profile ? f->y1 : f->y1 - EXTRA;

  q->n = 0;
  if (f->top)
    {
      add (q, f->x0, y0 + c);
      add (q, f->x0 + c, y0);
      if (profile)
        {
          add (q, f->ta1, f->y0);
          add (q, f->ta1 + DIP, f->y0 + DIP);
          add (q, f->ra0 - (DIP - RAIL), f->y0 + DIP);
          add (q, f->ra0, f->y0 + RAIL);
          add (q, f->ra1, f->y0 + RAIL);
          add (q, f->ra1 + (DIP - RAIL), f->y0 + DIP);
          add (q, f->tb0 - DIP, f->y0 + DIP);
          add (q, f->tb0, f->y0);
        }
      add (q, f->x1 - c, y0);
      add (q, f->x1, y0 + c);
    }
  else
    {
      add (q, f->x0, f->y0);
      add (q, f->x1, f->y0);
    }
  if (profile)
    for (int i = 0; i < 2; i++)
      if (f->vent[i] >= 0)
        {
          add (q, f->x1, f->vent[i] - OUT);
          add (q, f->x1 + OUT, f->vent[i]);
          add (q, f->x1 + OUT, f->vent[i] + VENT);
          add (q, f->x1, f->vent[i] + VENT + OUT);
        }
  if (f->bottom)
    {
      add (q, f->x1, y1 - c);
      add (q, f->x1 - c, y1);
      if (profile)
        {
          add (q, f->tb0, f->y1);
          add (q, f->tb0 - DIP, f->y1 - DIP);
          add (q, f->ra1 + (DIP - RAIL), f->y1 - DIP);
          add (q, f->ra1, f->y1 - RAIL);
          add (q, f->ra0, f->y1 - RAIL);
          add (q, f->ra0 - (DIP - RAIL), f->y1 - DIP);
          add (q, f->ta1 + DIP, f->y1 - DIP);
          add (q, f->ta1, f->y1);
        }
      add (q, f->x0 + c, y1);
      add (q, f->x0, y1 - c);
    }
  else
    {
      add (q, f->x1, f->y1);
      add (q, f->x0, f->y1);
    }
  if (profile)
    for (int i = 1; i >= 0; i--)
      if (f->vent[i] >= 0)
        {
          add (q, f->x0, f->vent[i] + VENT + OUT);
          add (q, f->x0 - OUT, f->vent[i] + VENT);
          add (q, f->x0 - OUT, f->vent[i]);
          add (q, f->x0, f->vent[i] - OUT);
        }
}

/* an edge of the frame, for what is let into it: its outside line's origin, the direction along it and the one in
 * towards the plate */
typedef struct {
  double ox, oy, ux, uy, vx, vy;
} Edge;

static Pt
at (const Edge *e, double u, double v)
{
  return (Pt) { e->ox + e->ux * u + e->vx * v, e->oy + e->uy * u + e->vy * v };
}

/* a parallelogram in an edge's own space: from u along v0..v1, `width` along it, leaning `lean` */
static GskPath *
bar (const Edge *e, double u, double v0, double v1, double width, double lean)
{
  Pt p[4] = { at (e, u + lean, v0), at (e, u + lean + width, v0), at (e, u + width, v1), at (e, u, v1) };

  return polygon (p, 4);
}

/* a row of slanted slots pressed into the metal, from u0 to u1, v0..v1 in from the edge, the slots centred in it;
 * `raised`: bars of lit metal in a dark slot instead (a divider's) */
static void
hatch (GtkSnapshot *snapshot, const Edge *e, double u0, double u1, double v0, double v1, gboolean raised)
{
  const double pitch = 3.0, width = 1.35, lean = 1.5;
  int n = (int) floor ((u1 - u0 - lean - width) / pitch) + 1;
  double u = u0 + (u1 - u0 - lean - width - (n - 1) * pitch) / 2;

  for (int i = 0; i < n; i++, u += pitch)
    {
      g_autoptr (GskPath) slot = bar (e, u, v0, v1, width, lean);
      g_autoptr (GskPath) lit = bar (e, u + 0.35, v0 + 0.45, v1 + 0.2, width, lean);

      if (raised)
        {
          fill (snapshot, slot, 0x6a737a, 1);
          continue;
        }
      /* lit along its far side, where the light falls in */
      fill (snapshot, lit, VIBEOS_SPACE_BEVEL_HI, 0.30f);
      fill (snapshot, slot, VIBEOS_SPACE_SLOT, 0.95f);
    }
}

/* a cyan light let into the metal along an edge, from u0 to u1, v in from its outside */
static void
light (GtkSnapshot *snapshot, const Edge *e, double u0, double u1, double v)
{
  Pt a = at (e, u0, v), b = at (e, u1, v);
  graphene_rect_t r;
  GskRoundedRect slit;
  GdkRGBA glow = _vibeos_space_rgba (VIBEOS_SPACE_CYAN, 0.8f), core = _vibeos_space_rgba (VIBEOS_SPACE_PALE, 1);
  GdkRGBA well = _vibeos_space_rgba (VIBEOS_SPACE_SLOT, 1);
  double t = 1.3;
  GskRoundedRect hole;

  if (u1 <= u0)
    return;
  if (fabs (a.y - b.y) < 0.01)
    r = GRAPHENE_RECT_INIT (MIN (a.x, b.x), a.y - t / 2, fabs (b.x - a.x), t);
  else
    r = GRAPHENE_RECT_INIT (a.x - t / 2, MIN (a.y, b.y), t, fabs (b.y - a.y));
  /* its well, a little larger, dark; the glow round it; its core */
  gsk_rounded_rect_init_from_rect (&hole, &r, t / 2);
  gsk_rounded_rect_shrink (&hole, -0.6, -0.6, -0.6, -0.6);
  gtk_snapshot_push_rounded_clip (snapshot, &hole);
  gtk_snapshot_append_color (snapshot, &well, &hole.bounds);
  gtk_snapshot_pop (snapshot);
  gsk_rounded_rect_init_from_rect (&slit, &r, t / 2);
  gtk_snapshot_append_outset_shadow (snapshot, &slit, &glow, 0, 0, 0.3f, 3.2f);
  gtk_snapshot_push_rounded_clip (snapshot, &slit);
  gtk_snapshot_append_color (snapshot, &core, &r);
  gtk_snapshot_pop (snapshot);
}

/* a straight light line along an edge (a crest's), from u0 to u1, v in */
static void
crest (GtkSnapshot *snapshot, const Edge *e, double u0, double u1, double v, double width, guint32 rgb, float alpha)
{
  GskPathBuilder *pb = gsk_path_builder_new ();
  g_autoptr (GskPath) line = NULL;
  Pt a = at (e, u0, v), b = at (e, u1, v);

  if (u1 <= u0)
    {
      gsk_path_builder_unref (pb);
      return;
    }
  gsk_path_builder_move_to (pb, a.x, a.y);
  gsk_path_builder_line_to (pb, b.x, b.y);
  line = gsk_path_builder_free_to_path (pb);
  stroke (snapshot, line, width, rgb, alpha);
}

/* a slot let into an edge from u0 to u1, v0..v1 in, its ends at 45 degrees (the wider side outside) */
static GskPath *
slot_path (const Edge *e, double u0, double u1, double v0, double v1)
{
  double d = v1 - v0;
  Pt p[4] = { at (e, u0, v0), at (e, u1, v0), at (e, u1 - d, v1), at (e, u0 + d, v1) };

  return polygon (p, 4);
}

/* what is let into a top or a bottom edge: the tabs' dark slots, hatched (lit: hatched at their outer ends, a light
 * at their inner), and the rail on the set-back middle, lit along its top, its shade under it */
static void
edge_details (GtkSnapshot *snapshot, const Frame *f, const Edge *e, gboolean lit, gboolean top)
{
  double v0 = 0.9, v1 = RIM + EXTRA - 2.0;

  for (int i = 0; i < 2; i++)
    {
      double u0 = i ? f->tb0 + 1.5 : f->ta0, u1 = i ? f->tb1 : f->ta1 - 1.5;
      g_autoptr (GskPath) well = slot_path (e, u0, u1, v0 - 0.3, v1 + 0.3);
      g_autoptr (GskPath) lip = slot_path (e, u0 + 0.6, u1 + 0.6, v0 + 0.5, v1 + 0.6);

      fill (snapshot, lip, VIBEOS_SPACE_BEVEL_HI, top ? 0.25f : 0.12f);
      fill (snapshot, well, 0x22282d, 1);
      if (lit)
        {
          double m = (u0 + u1) / 2;

          /* the hatching at the outer end, the light at the inner */
          if (i == 0)
            {
              hatch (snapshot, e, u0 + 1.5, m - 1.0, v0, v1, FALSE);
              light (snapshot, e, m + 1.5, u1 - 2.5, (v0 + v1) / 2);
            }
          else
            {
              light (snapshot, e, u0 + 2.5, m - 1.5, (v0 + v1) / 2);
              hatch (snapshot, e, m + 1.0, u1 - 1.5, v0, v1, FALSE);
            }
        }
      else
        hatch (snapshot, e, u0 + 1.5, u1 - 1.5, v0, v1, FALSE);
    }
  {
    /* the rail: a lighter bar, its top lit, a dark line under it */
    g_autoptr (GskPath) bar = slot_path (e, f->ra0 + 0.3, f->ra1 - 0.3, RAIL + 0.3, RAIL + 1.9);

    fill (snapshot, bar, VIBEOS_SPACE_BEVEL, top ? 0.85f : 0.55f);
    crest (snapshot, e, f->ra0 + 0.8, f->ra1 - 0.8, RAIL + 0.6, 0.5, VIBEOS_SPACE_BEVEL_HI, top ? 0.8f : 0.35f);
    crest (snapshot, e, f->ra0 + 1.9, f->ra1 - 1.9, RAIL + 2.15, 0.5, VIBEOS_SPACE_EDGE, 0.7f);
  }
  /* the set-back middles' crests, catching the light along the top */
  crest (snapshot, e, f->ta1 + DIP + 0.8, f->ra0 - (DIP - RAIL) - 0.4, DIP + 0.5, 0.5, VIBEOS_SPACE_BEVEL_HI,
         top ? 0.5f : 0.2f);
  crest (snapshot, e, f->ra1 + (DIP - RAIL) + 0.4, f->tb0 - DIP - 0.8, DIP + 0.5, 0.5, VIBEOS_SPACE_BEVEL_HI,
         top ? 0.5f : 0.2f);
}

static void
screw (GtkSnapshot *snapshot, double cx, double cy)
{
  double side = SCREW * (SCREW_DP + 2 * SCREW_MARGIN) / SCREW_DP;

  gtk_snapshot_append_texture (snapshot, texture ("screw.png"),
                               &GRAPHENE_RECT_INIT (cx - side / 2, cy - side / 2, side, side));
}

/* the plates' brushed gunmetal over `rect` (clipped to it), from (ox, oy) */
static void
plate (GtkSnapshot *snapshot, const graphene_rect_t *rect, double ox, double oy)
{
  GdkTexture *t = texture ("panel.png");

  _vibeos_snapshot_tiles (snapshot, t, rect, ox, oy, gdk_texture_get_width (t) / TEX_DP);
}

/* the plate's opening in the frame, and the rect the plate is drawn over (a little past the opening, under the lip) */
static void
plate_area (const Frame *f, const graphene_rect_t *b, Poly *plain, graphene_rect_t *in)
{
  double y = b->origin.y, h = b->size.height;

  frame_outline (f, FALSE, plain);
  *in = GRAPHENE_RECT_INIT (f->x0 + RIM, f->top ? f->y0 + RIM + EXTRA : y, f->x1 - f->x0 - 2 * RIM,
                            (f->bottom ? f->y1 - RIM - EXTRA : y + h) - (f->top ? f->y0 + RIM + EXTRA : y));
}

/* the frame round the plate, the plate's opening clear but for the frame's shade on it: the same for every piece of
 * its size and edges, so drawn once and kept (vibeos-baked), in its own coordinates */
static void
frame_baked (GtkSnapshot *snapshot, double w, double h, gconstpointer data)
{
  VibeosSpaceEdges edges = GPOINTER_TO_UINT (data);
  gboolean lit = edges & VIBEOS_SPACE_LIT;
  graphene_rect_t box = GRAPHENE_RECT_INIT (0, 0, w, h), in;
  const graphene_rect_t *b = &box;
  double x = 0, y = 0;
  Frame f;
  Poly outer, plain;

  frame_init (&f, b, edges);
  frame_outline (&f, TRUE, &outer);
  plate_area (&f, b, &plain, &in);
  gtk_snapshot_push_clip (snapshot, b);
  {
    g_autoptr (GskPath) inside = inset (&plain, RIM + 0.35, 0, 0);

    /* all of the frame but the opening, where the plate shows */
    gtk_snapshot_push_mask (snapshot, GSK_MASK_MODE_INVERTED_ALPHA);
    fill (snapshot, inside, 0x000000, 1);
    gtk_snapshot_pop (snapshot);
    {
      g_autoptr (GskPath) edge = inset (&outer, 0, 0, 0);
      g_autoptr (GskPath) bevel = inset (&outer, 0.6, 0, 0);
      g_autoptr (GskPath) body = inset (&outer, 1.3, 0.25, 0.35);
      double g0 = f.top ? f.y0 - OUT : y, g1 = f.bottom ? f.y1 + OUT : y + h;

      /* the frame: a dark line round it, its bevel lit along the top, its body lit from above, brighter down the
       * left than the right */
      fill (snapshot, edge, VIBEOS_SPACE_EDGE, 1);
      {
        GskColorStop stops[3] = {
          { 0, _vibeos_space_rgba (f.top ? VIBEOS_SPACE_BEVEL_HI : VIBEOS_SPACE_BEVEL, 1) },
          { f.top ? MIN (12 / h, 0.5) : 0, _vibeos_space_rgba (VIBEOS_SPACE_BEVEL, 1) },
          { 1, _vibeos_space_rgba (f.bottom ? VIBEOS_SPACE_BEVEL_LO : VIBEOS_SPACE_BEVEL, 1) },
        };

        fill_gradient (snapshot, bevel, b, g0, g1, stops, 3);
      }
      {
        GskColorStop stops[3] = {
          { 0, _vibeos_space_rgba (f.top ? VIBEOS_SPACE_FRAME_HI : VIBEOS_SPACE_FRAME, 1) },
          { f.top ? MIN (16 / h, 0.5) : 0, _vibeos_space_rgba (VIBEOS_SPACE_FRAME, 1) },
          { 1, _vibeos_space_rgba (f.bottom ? VIBEOS_SPACE_FRAME_LO : VIBEOS_SPACE_FRAME, 1) },
        };

        fill_gradient (snapshot, body, b, g0, g1, stops, 3);
      }
      {
        GskColorStop across[2] = {
          { 0, { 1, 1, 1, 0.06f } },
          { 1, { 0, 0, 0, 0.12f } },
        };

        gtk_snapshot_push_fill (snapshot, body, GSK_FILL_RULE_WINDING);
        gtk_snapshot_append_linear_gradient (snapshot, b, &GRAPHENE_POINT_INIT (x, y),
                                             &GRAPHENE_POINT_INIT (x + w, y), across, 2);
        gtk_snapshot_pop (snapshot);
      }
      {
        /* the groove inside it and the plate's lit edge; a channel down the frame's middle, so it reads as two
         * rails: its dark line, lit under it */
        g_autoptr (GskPath) groove = inset (&plain, RIM - 1.4, 0, 0);
        g_autoptr (GskPath) lip = inset (&plain, RIM - 0.45, 0, 0);
        g_autoptr (GskPath) channel = inset (&plain, 2.5, 0, 0);
        g_autoptr (GskPath) under = inset (&plain, 3.0, 0, 0);

        stroke (snapshot, under, 0.45, VIBEOS_SPACE_BEVEL, 0.45f);
        stroke (snapshot, channel, 0.55, VIBEOS_SPACE_EDGE, 0.55f);
        fill (snapshot, groove, VIBEOS_SPACE_GROOVE, 1);
        fill (snapshot, lip, VIBEOS_SPACE_LIP, 1);
      }
    }
    gtk_snapshot_pop (snapshot);
    /* the frame's shade on the plate: along its top and its sides */
    gtk_snapshot_push_fill (snapshot, inside, GSK_FILL_RULE_WINDING);
    {
      GskColorStop shade[2] = {
        { 0, { 0, 0, 0, 0.34f } },
        { 1, { 0, 0, 0, 0 } },
      };
      double sx = in.origin.x, sw = in.size.width;

      if (f.top)
        gtk_snapshot_append_linear_gradient (snapshot, &GRAPHENE_RECT_INIT (sx, in.origin.y, sw, 4.5),
                                             &GRAPHENE_POINT_INIT (0, in.origin.y),
                                             &GRAPHENE_POINT_INIT (0, in.origin.y + 4.5), shade, 2);
      gtk_snapshot_append_linear_gradient (snapshot, &GRAPHENE_RECT_INIT (sx, in.origin.y, 3, in.size.height),
                                           &GRAPHENE_POINT_INIT (sx, 0), &GRAPHENE_POINT_INIT (sx + 3, 0), shade, 2);
      gtk_snapshot_append_linear_gradient (snapshot, &GRAPHENE_RECT_INIT (sx + sw - 3, in.origin.y, 3, in.size.height),
                                           &GRAPHENE_POINT_INIT (sx + sw, 0), &GRAPHENE_POINT_INIT (sx + sw - 3, 0),
                                           shade, 2);
    }
    gtk_snapshot_pop (snapshot);
  }

  /* what is let into the frame: the tabs' hatching, the vents (lights on a plate of controls), the screws */
  {
    Edge te = { 0, f.y0, 1, 0, 0, 1 }, be = { 0, f.y1, 1, 0, 0, -1 };
    Edge le = { f.x0, 0, 0, 1, 1, 0 }, re = { f.x1, 0, 0, 1, -1, 0 };

    if (f.top)
      edge_details (snapshot, &f, &te, lit, TRUE);
    if (f.bottom)
      edge_details (snapshot, &f, &be, lit, FALSE);
    for (int i = 0; i < 2; i++)
      {
        double v = f.vent[i];

        if (v < 0)
          continue;
        if (lit)
          {
            light (snapshot, &le, v + 3.5, v + VENT - 3.5, (RIM - OUT) / 2);
            light (snapshot, &re, v + 3.5, v + VENT - 3.5, (RIM - OUT) / 2);
          }
        else
          {
            hatch (snapshot, &le, v + 1.0, v + VENT - 1.0, -OUT + 0.7, RIM - 2.3, FALSE);
            hatch (snapshot, &re, v + 1.0, v + VENT - 1.0, -OUT + 0.7, RIM - 2.3, FALSE);
          }
      }
  }
  if (f.top)
    {
      screw (snapshot, f.x0 + SCREW_AT, f.y0 + EXTRA + SCREW_AT);
      screw (snapshot, f.x1 - SCREW_AT, f.y0 + EXTRA + SCREW_AT);
    }
  if (f.bottom)
    {
      screw (snapshot, f.x0 + SCREW_AT, f.y1 - EXTRA - SCREW_AT);
      screw (snapshot, f.x1 - SCREW_AT, f.y1 - EXTRA - SCREW_AT);
    }
  gtk_snapshot_pop (snapshot);
}

/* how deep the kept pieces of a frame reach in from its edges: its sides (the frame, the vents and their lights, its
 * shade on the plate), its top and its bottom (the frame, the corners' cut and the plate's opening cut after it, the
 * tabs, the screws, the shade) */
#define BAKED_SIDE      (OUT + RIM + 5.0)
#define BAKED_END       (OUT + EXTRA + RIM + 10.0)

void
_vibeos_space_card (GtkSnapshot *snapshot, GtkWidget *widget, const graphene_rect_t *bounds,
                    VibeosSpaceEdges edges, double ox, double oy)
{
  const graphene_rect_t *b = bounds;
  double w = b->size.width, h = b->size.height;
  char key[32];
  Frame f;
  Poly plain;
  graphene_rect_t in;

  if (w < 4 * CUT || h < 1)
    return;
  frame_init (&f, b, edges);
  plate_area (&f, b, &plain, &in);
  /* the plate, laid from (ox, oy) as the rest of its plate, and a lamp above: a little lighter at the top of the list
   * than further down; then the frame over it, from its kept pieces */
  gtk_snapshot_push_clip (snapshot, b);
  plate (snapshot, &in, ox, oy);
  {
    GskColorStop sheen[2] = {
      { 0, { 1, 1, 1, 0.02f } },
      { 1, { 0, 0, 0, 0.18f } },
    };

    gtk_snapshot_append_linear_gradient (snapshot, &in, &GRAPHENE_POINT_INIT (in.origin.x, oy),
                                         &GRAPHENE_POINT_INIT (in.origin.x, oy + 900), sheen, 2);
  }
  gtk_snapshot_pop (snapshot);
  g_snprintf (key, sizeof key, "space-frame %u", (guint) edges);
  _vibeos_baked (snapshot, widget, key, b, BAKED_SIDE, BAKED_SIDE, f.top ? BAKED_END : 0, f.bottom ? BAKED_END : 0,
                 frame_baked, GUINT_TO_POINTER ((guint) edges));
}

int
_vibeos_space_side (int side, double width)
{
  return _vibeos_space () && width < VIBEOS_SPACE_PHONE_MAX ? MIN (side, VIBEOS_SPACE_SIDE) : side;
}

void
_vibeos_space_upright (GtkSnapshot *snapshot, double x, double y, double h)
{
  /* a dark line beside a lit one, as the dividers' groove stood on end */
  GdkRGBA dark = _vibeos_space_rgba (VIBEOS_SPACE_GROOVE, 0.9f), lit = _vibeos_space_rgba (VIBEOS_SPACE_BEVEL, 0.7f);

  gtk_snapshot_append_color (snapshot, &dark, &GRAPHENE_RECT_INIT (x - 0.55, y - h / 2, 0.8, h));
  gtk_snapshot_append_color (snapshot, &lit, &GRAPHENE_RECT_INIT (x + 0.25, y - h / 2, 0.6, h));
}

typedef struct {
  double x0, x1, w;
} Divider;

/* half the height a divider is kept in: its slot (2.6 each way) and its lines, a whole number of device pixels */
#define DIVIDER_HALF    4.0

/* a divider, drawn once for its place across its plate and kept (vibeos-baked), in its own coordinates: its line
 * DIVIDER_HALF down */
static void
separator_baked (GtkSnapshot *snapshot, double bw, double bh, gconstpointer data)
{
  const Divider *d = data;
  double x0 = d->x0, x1 = d->x1, w = d->w, y = DIVIDER_HALF;

  /* the groove across the plate: a dark line over a lit one */
  GdkRGBA dark = _vibeos_space_rgba (VIBEOS_SPACE_GROOVE, 0.95f), lit = _vibeos_space_rgba (VIBEOS_SPACE_LIP, 0.85f);
  double s0 = w * 0.20, s1 = w * 0.80, hh = 2.6, ends = (s1 - s0) * 0.18;
  Edge e = { 0, y, 1, 0, 0, 1 };

  if (x1 <= x0)
    return;
  gtk_snapshot_append_color (snapshot, &dark, &GRAPHENE_RECT_INIT (x0, y - 0.55, x1 - x0, 0.8));
  gtk_snapshot_append_color (snapshot, &lit, &GRAPHENE_RECT_INIT (x0, y + 0.25, x1 - x0, 0.55));
  if (s1 - s0 < 60)
    return;
  /* the slot across its middle, its ends pointed: a rim of metal round a dark inside */
  {
    Pt rim[6] = {
      { s0, y }, { s0 + hh, y - hh }, { s1 - hh, y - hh }, { s1, y }, { s1 - hh, y + hh }, { s0 + hh, y + hh },
    };
    double k = hh - 0.7;
    Pt in[6] = {
      { s0 + 1.0, y }, { s0 + 1.0 + k, y - k }, { s1 - 1.0 - k, y - k }, { s1 - 1.0, y }, { s1 - 1.0 - k, y + k },
      { s0 + 1.0 + k, y + k },
    };
    g_autoptr (GskPath) outer = polygon (rim, 6);
    g_autoptr (GskPath) inner = polygon (in, 6);
    GskColorStop stops[2] = {
      { 0, _vibeos_space_rgba (0x6f777d, 1) },
      { 1, _vibeos_space_rgba (0x3b4248, 1) },
    };

    fill_gradient (snapshot, outer, &GRAPHENE_RECT_INIT (s0, y - hh, s1 - s0, 2 * hh), y - hh, y + hh, stops, 2);
    fill (snapshot, inner, VIBEOS_SPACE_SLOT, 1);
  }
  /* hatching at both ends; between them a raised rail, its ends at 45 degrees, lit along its top */
  {
    double k = hh - 1.25, r0 = s0 + ends + 3.0, r1 = s1 - ends - 3.0;

    hatch (snapshot, &e, s0 + 3.5, s0 + ends + 1.0, -hh + 1.2, hh - 1.2, TRUE);
    hatch (snapshot, &e, s1 - ends - 1.0, s1 - 3.5, -hh + 1.2, hh - 1.2, TRUE);
    if (r1 - r0 > 4 * k)
      {
        Pt rail[6] = {
          { r0, y }, { r0 + k, y - k }, { r1 - k, y - k }, { r1, y }, { r1 - k, y + k }, { r0 + k, y + k },
        };
        g_autoptr (GskPath) path = polygon (rail, 6);
        GskColorStop stops[2] = {
          { 0, _vibeos_space_rgba (0x858d93, 1) },
          { 1, _vibeos_space_rgba (0x485056, 1) },
        };

        fill_gradient (snapshot, path, &GRAPHENE_RECT_INIT (r0, y - k, r1 - r0, 2 * k), y - k, y + k, stops, 2);
        crest (snapshot, &e, r0 + k + 0.5, r1 - k - 0.5, -k + 0.35, 0.45, 0xc4cbd0, 0.7f);
      }
  }
}

void
_vibeos_space_separator (GtkSnapshot *snapshot, GtkWidget *widget, double x0, double x1, double y, double w)
{
  Divider d = { x0, x1, w };
  char key[96];

  if (x1 <= x0)
    return;
  g_snprintf (key, sizeof key, "space-divider %.2f %.2f", x0, x1);
  _vibeos_baked (snapshot, widget, key, &GRAPHENE_RECT_INIT (0, y - DIVIDER_HALF, w, 2 * DIVIDER_HALF), 0, 0, 0, 0,
                 separator_baked, &d);
}

void
_vibeos_space_bezel (GtkSnapshot *snapshot, GtkWidget *widget, const graphene_rect_t *circle, const char *icon_name,
                     double icon_size)
{
  double k = circle->size.width / BEZEL_DP, m = BEZEL_MARGIN * k;
  graphene_rect_t canvas = GRAPHENE_RECT_INIT (circle->origin.x - m, circle->origin.y - m, circle->size.width + 2 * m,
                                               circle->size.height + 2 * m);

  gtk_snapshot_append_texture (snapshot, texture ("bezel.png"), &canvas);
  if (icon_name)
    {
      /* raised off the face: its shadow under it, the glyph pale */
      double s = icon_size * 0.75;
      double x = circle->origin.x + (circle->size.width - s) / 2;
      double y = circle->origin.y + (circle->size.height - s) / 2;
      GdkRGBA shade = { 0, 0, 0, 0.55f };
      GdkRGBA pale = _vibeos_space_rgba (VIBEOS_SPACE_GLYPH, 1);

      vibeos_snapshot_icon (snapshot, widget, icon_name, x + 0.3, y + 0.9, s, &shade);
      vibeos_snapshot_icon (snapshot, widget, icon_name, x, y, s, &pale);
    }
}

void
_vibeos_space_switch (GtkSnapshot *snapshot, GtkWidget *widget, double x, double y, double w, double h, double knob,
                      double inset, double position)
{
  double k = w / TRACK_W_DP, side = (TRACK_W_DP + 2 * TRACK_MARGIN) * k;
  double cx = x + w / 2, cy = y + h / 2;
  graphene_rect_t track = GRAPHENE_RECT_INIT (cx - side / 2, cy - side / 2, side, side);
  double kside = knob * (KNOB_DP + 2 * KNOB_MARGIN) / KNOB_DP;
  double kx = x + inset + knob / 2 + (w - 2 * inset - knob) * position;
  graphene_rect_t kr = GRAPHENE_RECT_INIT (kx - kside / 2, cy - kside / 2, kside, kside);

  /* the dark track and the lit one crossfade as the knob slides */
  gtk_snapshot_append_texture (snapshot, texture ("switch-track-off.png"), &track);
  if (position > 0)
    {
      gtk_snapshot_push_opacity (snapshot, position);
      gtk_snapshot_append_texture (snapshot, texture ("switch-track-on.png"), &track);
      gtk_snapshot_pop (snapshot);
    }
  gtk_snapshot_append_texture (snapshot, texture ("switch-knob.png"), &kr);
}
