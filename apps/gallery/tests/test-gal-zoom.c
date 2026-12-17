/* The viewer's touch as numbers (gal-zoom.h): the swipe between photos that follows the finger and snaps, the rubber
 * band at the ends, the pinch around the fingers' midpoint, the double tap, the pan until the edge then the next
 * photo, the pull down to close, and a turn of the screen. Touches are fed as GTK's gestures would feed them. */
#include "gal-zoom.h"

#include <glib.h>
#include <math.h>

#define W 360.0
#define H 760.0

static double now;

/* the frames until everything is at rest; what they asked for, together */
static GalZoomResult
settle (GalZoom *z)
{
  GalZoomResult all = 0;

  for (int i = 0; i < 400; i++)
    {
      now += 16;
      all |= gal_zoom_tick (z, now);
      if (!gal_zoom_is_animating (z))
        return all;
    }
  g_assert_not_reached ();
}

/* a finger from (x, y) moved by (dx, dy) in `steps` events 16 ms apart, then lifted at (vx, vy) px/s */
static GalZoomResult
swipe (GalZoom *z, double x, double y, double dx, double dy, double vx, double vy)
{
  GalZoomResult r;

  gal_zoom_drag_begin (z, x, y, now);
  for (int i = 1; i <= 10; i++)
    {
      now += 16;
      gal_zoom_drag_update (z, dx * i / 10, dy * i / 10, now);
    }
  r = gal_zoom_drag_end (z, vx, vy, now);
  return r | settle (z);
}

static void
setup (GalZoom *z, int count, int index)
{
  gal_zoom_init (z);
  gal_zoom_set_viewport (z, W, H);
  gal_zoom_set_count (z, count);
  gal_zoom_set_index (z, index);
  /* a landscape photo, 4000×3000: it fits the width, 270 px tall */
  gal_zoom_set_image_size (z, 4000, 3000);
}

/* where on the photo (0…1 across, 0…1 down) the point (x, y) of the viewer is */
static void
photo_point (GalZoom *z, double x, double y, double *u, double *v)
{
  double rx, ry, rw, rh;

  gal_zoom_page_rect (z, 0, z->image_w, z->image_h, &rx, &ry, &rw, &rh);
  *u = (x - rx) / rw;
  *v = (y - ry) / rh;
}

static void
test_rubber (void)
{
  double last = 0;

  g_assert_cmpfloat (gal_zoom_rubber (0, W), ==, 0);
  for (double pull = 10; pull < 3000; pull += 10)
    {
      double shown = gal_zoom_rubber (pull, W);

      /* it always gives, less and less, never past the size; the other way the same */
      g_assert_cmpfloat (shown, >, last);
      g_assert_cmpfloat (shown, <, pull);
      g_assert_cmpfloat (shown, <, W);
      g_assert_cmpfloat_with_epsilon (gal_zoom_rubber (-pull, W), -shown, 1e-9);
      last = shown;
    }
}

static void
test_follow_and_snap_back (void)
{
  GalZoom z;

  setup (&z, 5, 2);
  gal_zoom_drag_begin (&z, 200, 400, now);
  /* under the slop nothing moves */
  gal_zoom_drag_update (&z, -5, 0, now += 16);
  g_assert_cmpfloat (z.slide, ==, 0);
  /* then the strip follows the finger, px for px, from where the slop ended */
  gal_zoom_drag_update (&z, -60, 0, now += 16);
  g_assert_cmpint (z.mode, ==, GAL_DRAG_PAGE);
  g_assert_cmpfloat_with_epsilon (z.slide, -(60 - GAL_ZOOM_SLOP), 1e-9);
  gal_zoom_drag_update (&z, -100, 4, now += 16);
  g_assert_cmpfloat_with_epsilon (z.slide, -(100 - GAL_ZOOM_SLOP), 1e-9);
  /* the next photo comes on from the right, a gap after the current one */
  {
    double x, y, w, h, x1, y1, w1, h1;

    gal_zoom_page_rect (&z, 0, 4000, 3000, &x, &y, &w, &h);
    gal_zoom_page_rect (&z, 1, 4000, 3000, &x1, &y1, &w1, &h1);
    g_assert_cmpfloat_with_epsilon (x1 - x, W + GAL_ZOOM_GAP, 1e-6);
  }
  /* let go short of half a page, slowly: back to the same photo */
  g_assert_false (gal_zoom_drag_end (&z, -50, 0, now) & GAL_ZOOM_INDEX_CHANGED);
  g_assert_true (gal_zoom_is_animating (&z));
  g_assert_false (settle (&z) & GAL_ZOOM_INDEX_CHANGED);
  g_assert_cmpint (z.index, ==, 2);
  g_assert_cmpfloat (z.slide, ==, 0);
}

static void
test_past_half_and_fling (void)
{
  GalZoom z;
  GalZoomResult r;

  setup (&z, 5, 2);
  /* dragged past half a page, let go still: on to the next photo (the older one, on the left of the finger) */
  r = swipe (&z, 300, 400, -220, 0, 0, 0);
  g_assert_true (r & GAL_ZOOM_INDEX_CHANGED);
  g_assert_cmpint (z.index, ==, 3);
  g_assert_cmpfloat (z.slide, ==, 0);
  /* a short quick flick to the right: back to the previous one */
  r = swipe (&z, 100, 400, 40, 0, 1200, 0);
  g_assert_true (r & GAL_ZOOM_INDEX_CHANGED);
  g_assert_cmpint (z.index, ==, 2);
  /* a flick against the way the finger went does not change the photo */
  r = swipe (&z, 100, 400, 60, 0, -800, 0);
  g_assert_false (r & GAL_ZOOM_INDEX_CHANGED);
  g_assert_cmpint (z.index, ==, 2);
  /* a tiny movement, however fast, does not either */
  r = swipe (&z, 100, 400, -12, 0, -2000, 0);
  g_assert_false (r & GAL_ZOOM_INDEX_CHANGED);
  g_assert_cmpint (z.index, ==, 2);
}

static void
test_rubber_band_at_the_ends (void)
{
  GalZoom z;

  setup (&z, 3, 0);
  /* the first photo, pulled right: it gives less than the finger, and springs back */
  gal_zoom_drag_begin (&z, 100, 400, now);
  gal_zoom_drag_update (&z, 200, 0, now += 16);
  g_assert_cmpfloat (z.slide, >, 0);
  g_assert_cmpfloat (z.slide, <, 200 - GAL_ZOOM_SLOP);
  g_assert_false ((gal_zoom_drag_end (&z, 900, 0, now) | settle (&z)) & GAL_ZOOM_INDEX_CHANGED);
  g_assert_cmpint (z.index, ==, 0);
  g_assert_cmpfloat (z.slide, ==, 0);
  /* the last one, pulled left and flung: the same */
  gal_zoom_set_index (&z, 2);
  gal_zoom_set_image_size (&z, 4000, 3000);
  g_assert_false (swipe (&z, 300, 400, -300, 0, -3000, 0) & GAL_ZOOM_INDEX_CHANGED);
  g_assert_cmpint (z.index, ==, 2);
  /* gal_zoom_go stops at the ends too */
  g_assert_false (gal_zoom_go (&z, 1, now));
  g_assert_true (gal_zoom_go (&z, -1, now));
  g_assert_true (settle (&z) & GAL_ZOOM_INDEX_CHANGED);
  g_assert_cmpint (z.index, ==, 1);
}

static void
test_pinch_around_midpoint (void)
{
  GalZoom z;
  double u0, v0, u, v;

  setup (&z, 3, 1);
  photo_point (&z, 120, 330, &u0, &v0);
  gal_zoom_pinch_begin (&z, 120, 330, now);
  /* fingers apart, their midpoint still: the photo's point under it stays under it */
  gal_zoom_pinch_update (&z, 1.5, 120, 330, now += 16);
  gal_zoom_pinch_update (&z, 2.0, 120, 330, now += 16);
  g_assert_cmpfloat_with_epsilon (z.zoom, 2.0, 1e-9);
  photo_point (&z, 120, 330, &u, &v);
  g_assert_cmpfloat_with_epsilon (u, u0, 1e-9);
  g_assert_cmpfloat_with_epsilon (v, v0, 1e-9);
  /* the midpoint moving carries the photo with it */
  gal_zoom_pinch_update (&z, 2.0, 160, 380, now += 16);
  photo_point (&z, 160, 380, &u, &v);
  g_assert_cmpfloat_with_epsilon (u, u0, 1e-9);
  g_assert_cmpfloat_with_epsilon (v, v0, 1e-9);
  /* let go: it stays zoomed, the photo's edges brought back to the screen's where they had left them */
  gal_zoom_pinch_end (&z, now);
  settle (&z);
  g_assert_cmpfloat_with_epsilon (z.zoom, 2.0, 1e-9);
  {
    double mx, my;

    gal_zoom_pan_limits (&z, z.zoom, &mx, &my);
    g_assert_cmpfloat (fabs (z.pan_x), <=, mx + 1e-9);
    g_assert_cmpfloat (fabs (z.pan_y), <=, my + 1e-9);
  }
  /* the finger left after a pinch pans from where it is: no jump */
  {
    double px = z.pan_x, py = z.pan_y;

    gal_zoom_drag_update (&z, 300, 0, now += 16);
    g_assert_cmpfloat (z.pan_x, ==, px);
    g_assert_cmpfloat (z.pan_y, ==, py);
    /* and then pans */
    settle (&z);
    gal_zoom_drag_update (&z, 280, 0, now += 16);
    g_assert_cmpint (z.mode, ==, GAL_DRAG_PAN);
    {
      double mx, my;

      gal_zoom_pan_limits (&z, z.zoom, &mx, &my);
      g_assert_cmpfloat_with_epsilon (z.pan_x, CLAMP (z.zoom_pan_tx - 20, -mx, mx), 1e-9);
    }
    gal_zoom_drag_end (&z, 0, 0, now);
  }
  /* pinched in under the fitted size: it gives way, and springs back to fit, centred */
  gal_zoom_pinch_begin (&z, 180, 380, now);
  gal_zoom_pinch_update (&z, 0.2, 180, 380, now += 16);
  g_assert_cmpfloat (z.zoom, <, 1);
  g_assert_cmpfloat (z.zoom, >, 0.4);
  gal_zoom_pinch_end (&z, now);
  settle (&z);
  g_assert_cmpfloat (z.zoom, ==, 1);
  g_assert_cmpfloat (z.pan_x, ==, 0);
  g_assert_cmpfloat (z.pan_y, ==, 0);
  /* past the largest zoom: it gives less, and comes back to the largest */
  gal_zoom_pinch_begin (&z, 180, 380, now);
  gal_zoom_pinch_update (&z, 100, 180, 380, now += 16);
  g_assert_cmpfloat (z.zoom, >, gal_zoom_max (&z));
  g_assert_cmpfloat (z.zoom, <, 100);
  gal_zoom_pinch_end (&z, now);
  settle (&z);
  g_assert_cmpfloat_with_epsilon (z.zoom, gal_zoom_max (&z), 1e-9);
}

static void
test_double_tap (void)
{
  GalZoom z;
  double fill = H / (W * 3000 / 4000), u0, v0, u, v;

  setup (&z, 3, 1);
  /* a wide photo on a tall screen: a double tap fills the screen with it, around the tap */
  photo_point (&z, 250, 380, &u0, &v0);
  gal_zoom_double_tap (&z, 250, 380, now);
  g_assert_true (gal_zoom_is_animating (&z));
  settle (&z);
  g_assert_cmpfloat_with_epsilon (z.zoom, fill, 1e-9);
  photo_point (&z, 250, 380, &u, &v);
  /* the tapped point stays under the finger, as far as the edges let it (here across, on the middle line) */
  g_assert_cmpfloat_with_epsilon (u, u0, 1e-9);
  g_assert_cmpfloat_with_epsilon (v, v0, 1e-9);
  /* again: back to fit, centred */
  gal_zoom_double_tap (&z, 40, 100, now);
  settle (&z);
  g_assert_cmpfloat (z.zoom, ==, 1);
  g_assert_cmpfloat (z.pan_x, ==, 0);
  g_assert_cmpfloat (z.pan_y, ==, 0);
  /* a photo that nearly fills the screen already: 2.5 times */
  gal_zoom_set_image_size (&z, 1080, 2280);
  gal_zoom_double_tap (&z, 180, 380, now);
  settle (&z);
  g_assert_cmpfloat_with_epsilon (z.zoom, GAL_ZOOM_DOUBLE_TAP, 1e-9);
  /* near an edge, the photo stays on the screen: its edge stops at the screen's */
  gal_zoom_double_tap (&z, 180, 380, now);
  settle (&z);
  gal_zoom_double_tap (&z, 2, 2, now);
  settle (&z);
  {
    double x, y, w, h;

    gal_zoom_page_rect (&z, 0, 1080, 2280, &x, &y, &w, &h);
    g_assert_cmpfloat (x, <=, 1e-9);
    g_assert_cmpfloat (x + w, >=, W - 1e-9);
  }
}

static void
test_pan_then_page (void)
{
  GalZoom z;
  double mx, my, pan;
  GalZoomResult r;

  setup (&z, 3, 1);
  gal_zoom_double_tap (&z, 180, 380, now);
  settle (&z);
  gal_zoom_pan_limits (&z, z.zoom, &mx, &my);
  g_assert_cmpfloat (mx, >, 100);
  /* zoomed, a swipe pans: the strip does not move */
  gal_zoom_drag_begin (&z, 200, 400, now);
  gal_zoom_drag_update (&z, -60, 0, now += 16);
  g_assert_cmpint (z.mode, ==, GAL_DRAG_PAN);
  g_assert_cmpfloat_with_epsilon (z.pan_x, -(60 - GAL_ZOOM_SLOP), 1e-9);
  g_assert_cmpfloat (z.slide, ==, 0);
  /* and up and down, inside the photo's edges */
  gal_zoom_drag_update (&z, -60, -5000, now += 16);
  g_assert_cmpfloat_with_epsilon (z.pan_y, -my, 1e-9);
  pan = z.pan_x;
  /* on past the photo's right edge: the rest of the move pulls the strip toward the next photo */
  gal_zoom_drag_update (&z, -60 - (mx + pan) - 50, -5000, now += 16);
  g_assert_cmpfloat_with_epsilon (z.pan_x, -mx, 1e-9);
  g_assert_cmpfloat_with_epsilon (z.slide, -50, 1e-9);
  /* back the other way: the strip first, then the pan again */
  gal_zoom_drag_update (&z, -60 - (mx + pan) + 30, -5000, now += 16);
  g_assert_cmpfloat (z.slide, ==, 0);
  g_assert_cmpfloat_with_epsilon (z.pan_x, -mx + 30, 1e-9);
  gal_zoom_drag_end (&z, 0, 0, now);
  settle (&z);
  g_assert_cmpint (z.index, ==, 1);
  /* a long swipe from the edge: the next photo, at its fitted size */
  r = swipe (&z, 300, 400, -(mx * 2) - 260, 0, -400, 0);
  g_assert_true (r & GAL_ZOOM_INDEX_CHANGED);
  g_assert_cmpint (z.index, ==, 2);
  g_assert_cmpfloat (z.zoom, ==, 1);
  g_assert_cmpfloat (z.pan_x, ==, 0);
}

static void
test_pan_fling (void)
{
  GalZoom z;
  double mx, my;

  setup (&z, 1, 0);
  gal_zoom_double_tap (&z, 180, 380, now);
  settle (&z);
  gal_zoom_pan_limits (&z, z.zoom, &mx, &my);
  /* let go moving: it coasts on, and stops inside the edges */
  gal_zoom_drag_begin (&z, 200, 400, now);
  gal_zoom_drag_update (&z, 20, 0, now += 16);
  gal_zoom_drag_update (&z, 40, 0, now += 16);
  g_assert_true (gal_zoom_drag_end (&z, 900, 0, now) & GAL_ZOOM_ANIMATING);
  {
    double before = z.pan_x;

    now += 50;
    gal_zoom_tick (&z, now);
    g_assert_cmpfloat (z.pan_x, >, before);
  }
  settle (&z);
  g_assert_cmpfloat (z.pan_x, <=, mx);
  g_assert_cmpfloat (z.pan_x, >, 40);
}

static void
test_pull_down_to_close (void)
{
  GalZoom z;
  GalZoomResult r;

  setup (&z, 3, 1);
  /* a short pull down: the photo follows, shrinking, and comes back */
  gal_zoom_drag_begin (&z, 180, 300, now);
  gal_zoom_drag_update (&z, 4, 80, now += 16);
  g_assert_cmpint (z.mode, ==, GAL_DRAG_DISMISS);
  g_assert_cmpfloat (z.dismiss_y, >, 60);
  g_assert_cmpfloat (gal_zoom_dismiss_progress (&z), >, 0);
  {
    double x, y, w, h;

    gal_zoom_page_rect (&z, 0, 4000, 3000, &x, &y, &w, &h);
    g_assert_cmpfloat (w, <, W);
  }
  r = gal_zoom_drag_end (&z, 0, 100, now) | settle (&z);
  g_assert_false (r & GAL_ZOOM_CLOSE);
  g_assert_cmpfloat (z.dismiss_y, ==, 0);
  /* pulled far enough: it closes */
  r = swipe (&z, 180, 300, 0, H * 0.3, 0, 200);
  g_assert_true (r & GAL_ZOOM_CLOSE);
  /* flung down from a short pull: it closes too */
  gal_zoom_set_index (&z, 1);
  r = swipe (&z, 180, 300, 0, 60, 0, 2500);
  g_assert_true (r & GAL_ZOOM_CLOSE);
  /* zoomed, a pull down pans instead */
  gal_zoom_set_index (&z, 1);
  gal_zoom_set_image_size (&z, 4000, 3000);
  gal_zoom_double_tap (&z, 180, 380, now);
  settle (&z);
  r = swipe (&z, 180, 300, 0, 300, 0, 0);
  g_assert_false (r & GAL_ZOOM_CLOSE);
  g_assert_cmpfloat (z.dismiss_y, ==, 0);
  /* up: the details */
  gal_zoom_set_index (&z, 1);
  r = swipe (&z, 180, 600, 0, -200, 0, -100);
  g_assert_true (r & GAL_ZOOM_DETAILS);
}

static void
test_turn (void)
{
  GalZoom z;
  double mx, my;

  setup (&z, 5, 3);
  gal_zoom_double_tap (&z, 300, 380, now);
  settle (&z);
  /* the screen turns: the same photo, the zoom kept, the pan inside the new edges */
  gal_zoom_set_viewport (&z, H, W);
  g_assert_cmpint (z.index, ==, 3);
  g_assert_cmpfloat (z.zoom, >, 1);
  gal_zoom_pan_limits (&z, z.zoom, &mx, &my);
  g_assert_cmpfloat (fabs (z.pan_x), <=, mx);
  g_assert_cmpfloat (fabs (z.pan_y), <=, my);
  /* turned in the middle of a slide to the next photo: on that photo, at rest */
  gal_zoom_double_tap (&z, 300, 200, now);
  settle (&z);
  g_assert_true (gal_zoom_go (&z, 1, now));
  now += 32;
  gal_zoom_tick (&z, now);
  gal_zoom_set_viewport (&z, W, H);
  g_assert_cmpint (z.index, ==, 4);
  g_assert_cmpfloat (z.slide, ==, 0);
  g_assert_true (gal_zoom_tick (&z, now += 16) & GAL_ZOOM_INDEX_CHANGED);
  /* a tablet's sizes, both ways */
  gal_zoom_set_viewport (&z, 1600, 2560);
  gal_zoom_set_image_size (&z, 3000, 4000);
  g_assert_cmpfloat_with_epsilon (gal_zoom_fit_scale (&z), 1600.0 / 3000, 1e-9);
  gal_zoom_set_viewport (&z, 2560, 1600);
  g_assert_cmpfloat_with_epsilon (gal_zoom_fit_scale (&z), 1600.0 / 4000, 1e-9);
}

static void
test_catch_a_moving_strip (void)
{
  GalZoom z;
  double x1, y1, w1, h1, x, y, w, h;

  setup (&z, 5, 1);
  g_assert_true (gal_zoom_go (&z, 1, now));
  /* most of the way there */
  now += 150;
  gal_zoom_tick (&z, now);
  g_assert_cmpfloat (z.slide, <, -(W + GAL_ZOOM_GAP) / 2);
  /* where the next photo is drawn the moment a finger catches the strip … */
  gal_zoom_page_rect (&z, 1, 4000, 3000, &x1, &y1, &w1, &h1);
  gal_zoom_drag_begin (&z, 200, 400, now);
  /* … is where it is drawn after, now that it is the current photo: nothing jumps */
  g_assert_cmpint (z.index, ==, 2);
  g_assert_true (gal_zoom_tick (&z, now) & GAL_ZOOM_INDEX_CHANGED);
  gal_zoom_page_rect (&z, 0, 4000, 3000, &x, &y, &w, &h);
  g_assert_cmpfloat_with_epsilon (x, x1, 1e-6);
  /* and the finger carries it on, to its place */
  g_assert_cmpfloat (z.slide, >, 0);
  gal_zoom_drag_update (&z, -50, 0, now += 16);
  g_assert_cmpint (z.mode, ==, GAL_DRAG_PAGE);
  gal_zoom_drag_end (&z, 0, 0, now);
  settle (&z);
  g_assert_cmpint (z.index, ==, 2);
  /* caught early, and let go: the nearer photo, the one it was leaving */
  g_assert_true (gal_zoom_go (&z, 1, now));
  now += 40;
  gal_zoom_tick (&z, now);
  gal_zoom_drag_begin (&z, 200, 400, now);
  gal_zoom_drag_end (&z, 0, 0, now);
  settle (&z);
  g_assert_cmpint (z.index, ==, 2);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/zoom/rubber", test_rubber);
  g_test_add_func ("/zoom/follow-and-snap-back", test_follow_and_snap_back);
  g_test_add_func ("/zoom/past-half-and-fling", test_past_half_and_fling);
  g_test_add_func ("/zoom/rubber-band-at-the-ends", test_rubber_band_at_the_ends);
  g_test_add_func ("/zoom/pinch-around-midpoint", test_pinch_around_midpoint);
  g_test_add_func ("/zoom/double-tap", test_double_tap);
  g_test_add_func ("/zoom/pan-then-page", test_pan_then_page);
  g_test_add_func ("/zoom/pan-fling", test_pan_fling);
  g_test_add_func ("/zoom/pull-down-to-close", test_pull_down_to_close);
  g_test_add_func ("/zoom/turn", test_turn);
  g_test_add_func ("/zoom/catch-a-moving-strip", test_catch_a_moving_strip);
  return g_test_run ();
}
