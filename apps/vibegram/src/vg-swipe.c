/* vg-swipe: a sideways swipe between pages, as numbers only (vg-swipe.h). */
#include "vg-swipe.h"

#include <math.h>

gboolean
vg_swipe_begin (VgSwipe *swipe, double x, double window_width, double width, int index, int count)
{
  swipe->index = index;
  swipe->count = count;
  swipe->width = width;
  swipe->dx = swipe->dy = 0;
  if (count < 2 || width <= 0 || x < VG_SWIPE_EDGE || x > window_width - VG_SWIPE_EDGE)
    {
      swipe->phase = VG_SWIPE_REFUSED;
      return FALSE;
    }
  swipe->phase = VG_SWIPE_UNDECIDED;
  return TRUE;
}

VgSwipePhase
vg_swipe_update (VgSwipe *swipe, double dx, double dy)
{
  if (swipe->phase != VG_SWIPE_UNDECIDED && swipe->phase != VG_SWIPE_ACROSS)
    return swipe->phase;
  swipe->dx = dx;
  swipe->dy = dy;
  if (swipe->phase == VG_SWIPE_UNDECIDED && hypot (dx, dy) >= VG_SWIPE_SLOP)
    swipe->phase = fabs (dx) > fabs (dy) ? VG_SWIPE_ACROSS : VG_SWIPE_ALONG;
  return swipe->phase;
}

double
vg_swipe_position (const VgSwipe *swipe)
{
  double moved;

  if (swipe->phase != VG_SWIPE_ACROSS || swipe->width <= 0)
    return swipe->index;
  /* to the left is to the next page */
  moved = -swipe->dx / swipe->width;
  if ((moved < 0 && swipe->index == 0) || (moved > 0 && swipe->index == swipe->count - 1))
    moved /= VG_SWIPE_RESIST;
  return swipe->index + CLAMP (moved, -1.0, 1.0);
}

int
vg_swipe_end (VgSwipe *swipe, double velocity)
{
  int target = swipe->index;

  if (swipe->phase == VG_SWIPE_ACROSS && swipe->width > 0)
    {
      double moved = -swipe->dx / swipe->width;

      if (fabs (velocity) >= VG_SWIPE_FLING && (velocity < 0) == (moved > 0) && moved != 0)
        /* a fling: the way it went, even short of a third */
        target = swipe->index + (velocity < 0 ? 1 : -1);
      else if (fabs (velocity) < VG_SWIPE_FLING && fabs (moved) > 1.0 / 3)
        target = swipe->index + (moved > 0 ? 1 : -1);
      /* a fling back the other way goes back */
    }
  target = CLAMP (target, 0, MAX (swipe->count - 1, 0));
  swipe->phase = VG_SWIPE_IDLE;
  swipe->dx = swipe->dy = 0;
  return target;
}

void
vg_swipe_cancel (VgSwipe *swipe)
{
  swipe->phase = VG_SWIPE_IDLE;
  swipe->dx = swipe->dy = 0;
}
