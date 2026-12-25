/* The chat list's sideways swipe between folders, as numbers (vg-swipe.h): the edge zones the shell's back gesture
 * has, the slop before a direction is taken and the direction kept to the end, a swipe that follows the finger (a
 * third as far past the ends), the snap past a third or on a fling, and back otherwise. */
#include "vg-swipe.h"

#include <math.h>

#define WINDOW 400.0
#define WIDTH  400.0

static void
assert_position (VgSwipe *s, double want)
{
  g_assert_cmpfloat_with_epsilon (vg_swipe_position (s), want, 1e-9);
}

static void
test_edges (void)
{
  VgSwipe s;

  /* the shell's back gesture: 30 px on either side */
  g_assert_false (vg_swipe_begin (&s, 0, WINDOW, WIDTH, 1, 4));
  g_assert_cmpint (s.phase, ==, VG_SWIPE_REFUSED);
  g_assert_false (vg_swipe_begin (&s, 29.5, WINDOW, WIDTH, 1, 4));
  g_assert_false (vg_swipe_begin (&s, WINDOW - 10, WINDOW, WIDTH, 1, 4));
  /* and it stays so, however the finger goes */
  g_assert_cmpint (vg_swipe_update (&s, -200, 0), ==, VG_SWIPE_REFUSED);
  assert_position (&s, 1);
  g_assert_cmpint (vg_swipe_end (&s, -3000), ==, 1);
  g_assert_cmpint (s.phase, ==, VG_SWIPE_IDLE);
  /* just inside */
  g_assert_true (vg_swipe_begin (&s, 31, WINDOW, WIDTH, 1, 4));
  g_assert_true (vg_swipe_begin (&s, WINDOW - 31, WINDOW, WIDTH, 1, 4));
  g_assert_cmpint (s.phase, ==, VG_SWIPE_UNDECIDED);
  /* one page: nothing to swipe to */
  g_assert_false (vg_swipe_begin (&s, 200, WINDOW, WIDTH, 0, 1));
  /* not laid out yet */
  g_assert_false (vg_swipe_begin (&s, 200, WINDOW, 0, 0, 3));
}

static void
test_lock (void)
{
  VgSwipe s;

  /* within the slop: nothing decided, nothing moves */
  g_assert_true (vg_swipe_begin (&s, 200, WINDOW, WIDTH, 1, 4));
  g_assert_cmpint (vg_swipe_update (&s, -6, 5), ==, VG_SWIPE_UNDECIDED);
  assert_position (&s, 1);

  /* more along than across: the list's scroll, to the end of the touch */
  g_assert_cmpint (vg_swipe_update (&s, -6, 9), ==, VG_SWIPE_ALONG);
  g_assert_cmpint (vg_swipe_update (&s, -300, 9), ==, VG_SWIPE_ALONG);
  assert_position (&s, 1);
  g_assert_cmpint (vg_swipe_end (&s, -2000), ==, 1);

  /* across: the pager's, kept when it turns along later */
  g_assert_true (vg_swipe_begin (&s, 200, WINDOW, WIDTH, 1, 4));
  g_assert_cmpint (vg_swipe_update (&s, -10, 4), ==, VG_SWIPE_ACROSS);
  g_assert_cmpint (vg_swipe_update (&s, -40, 300), ==, VG_SWIPE_ACROSS);
  assert_position (&s, 1.1);
  vg_swipe_cancel (&s);
  g_assert_cmpint (s.phase, ==, VG_SWIPE_IDLE);

  /* exactly diagonal is along: the list keeps it */
  g_assert_true (vg_swipe_begin (&s, 200, WINDOW, WIDTH, 1, 4));
  g_assert_cmpint (vg_swipe_update (&s, 10, 10), ==, VG_SWIPE_ALONG);
  vg_swipe_end (&s, 0);
}

static void
test_follow (void)
{
  VgSwipe s;

  /* to the left is to the next page, the finger's distance over the width */
  g_assert_true (vg_swipe_begin (&s, 200, WINDOW, WIDTH, 1, 4));
  vg_swipe_update (&s, -100, 0);
  assert_position (&s, 1.25);
  vg_swipe_update (&s, 200, 0);
  assert_position (&s, 0.5);
  /* never more than one page away */
  vg_swipe_update (&s, 900, 0);
  assert_position (&s, 0);
  vg_swipe_cancel (&s);

  /* past the first page: a third as far, and it goes back */
  g_assert_true (vg_swipe_begin (&s, 200, WINDOW, WIDTH, 0, 4));
  vg_swipe_update (&s, 300, 0);
  assert_position (&s, -0.25);
  g_assert_cmpint (vg_swipe_end (&s, 0), ==, 0);
  g_assert_true (vg_swipe_begin (&s, 200, WINDOW, WIDTH, 0, 4));
  vg_swipe_update (&s, 300, 0);
  g_assert_cmpint (vg_swipe_end (&s, 3000), ==, 0);
  /* past the last */
  g_assert_true (vg_swipe_begin (&s, 200, WINDOW, WIDTH, 3, 4));
  vg_swipe_update (&s, -150, 0);
  assert_position (&s, 3.125);
  g_assert_cmpint (vg_swipe_end (&s, -3000), ==, 3);
}

static void
test_snap (void)
{
  VgSwipe s;

  /* slowly, past a third: the next page; short of it: back */
  g_assert_true (vg_swipe_begin (&s, 200, WINDOW, WIDTH, 1, 4));
  vg_swipe_update (&s, -140, 0);
  g_assert_cmpint (vg_swipe_end (&s, -50), ==, 2);
  g_assert_cmpint (s.phase, ==, VG_SWIPE_IDLE);
  g_assert_true (vg_swipe_begin (&s, 200, WINDOW, WIDTH, 1, 4));
  vg_swipe_update (&s, -120, 0);
  g_assert_cmpint (vg_swipe_end (&s, 0), ==, 1);
  g_assert_true (vg_swipe_begin (&s, 200, WINDOW, WIDTH, 1, 4));
  vg_swipe_update (&s, 140, 0);
  g_assert_cmpint (vg_swipe_end (&s, 0), ==, 0);

  /* a fling, short of a third: the way it went */
  g_assert_true (vg_swipe_begin (&s, 200, WINDOW, WIDTH, 1, 4));
  vg_swipe_update (&s, -30, 2);
  g_assert_cmpint (vg_swipe_end (&s, -VG_SWIPE_FLING), ==, 2);
  g_assert_true (vg_swipe_begin (&s, 200, WINDOW, WIDTH, 2, 4));
  vg_swipe_update (&s, 30, 2);
  g_assert_cmpint (vg_swipe_end (&s, 1500), ==, 1);
  /* not quite a fling */
  g_assert_true (vg_swipe_begin (&s, 200, WINDOW, WIDTH, 1, 4));
  vg_swipe_update (&s, -30, 2);
  g_assert_cmpint (vg_swipe_end (&s, -VG_SWIPE_FLING + 1), ==, 1);
  /* past a third, then flung back: back */
  g_assert_true (vg_swipe_begin (&s, 200, WINDOW, WIDTH, 1, 4));
  vg_swipe_update (&s, -250, 0);
  g_assert_cmpint (vg_swipe_end (&s, 2000), ==, 1);
  /* a fling along the list (a scroll) is no swipe */
  g_assert_true (vg_swipe_begin (&s, 200, WINDOW, WIDTH, 1, 4));
  vg_swipe_update (&s, -5, -40);
  g_assert_cmpint (vg_swipe_end (&s, -3000), ==, 1);
  /* a touch that never left the slop (a tap) */
  g_assert_true (vg_swipe_begin (&s, 200, WINDOW, WIDTH, 1, 4));
  vg_swipe_update (&s, -3, 1);
  g_assert_cmpint (vg_swipe_end (&s, -3000), ==, 1);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/swipe/edges", test_edges);
  g_test_add_func ("/swipe/lock", test_lock);
  g_test_add_func ("/swipe/follow", test_follow);
  g_test_add_func ("/swipe/snap", test_snap);
  return g_test_run ();
}
