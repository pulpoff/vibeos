/* vg-swipe: a sideways swipe between pages (the chat list's folders), as numbers only, so that it is tested without
 * a screen (tests/test-swipe.c).
 *
 * A touch that starts in the edge zone on either side of the window is the shell's (its back gesture) and is never
 * a swipe. Otherwise nothing is decided until the finger has gone `slop` px: then the swipe is sideways when it went
 * more across than along, and the list's scroll (or a long press) has it otherwise; that is kept to the end of the
 * touch. A sideways swipe moves the pages with the finger, the next page showing beside; past the first or the last
 * page they follow a third as far. It ends on the next page when it went past a third of the width, or on a fling
 * that way; otherwise it goes back. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

typedef enum {
  VG_SWIPE_IDLE,              /* no touch */
  VG_SWIPE_UNDECIDED,         /* a touch, not far enough yet */
  VG_SWIPE_ACROSS,            /* a swipe between pages: the pager has the touch */
  VG_SWIPE_ALONG,             /* the list's (a scroll): not a swipe to the end of the touch */
  VG_SWIPE_REFUSED,           /* from the edge zone, or with one page only: not a swipe */
} VgSwipePhase;

#define VG_SWIPE_SLOP      10.0    /* px before a direction is taken */
#define VG_SWIPE_EDGE      30.0    /* px: the shell's back gesture, from each side of the screen */
#define VG_SWIPE_FLING    400.0    /* px/s */
#define VG_SWIPE_RESIST     3.0    /* past the first or the last page, the pages follow 1/3 as far */

typedef struct {
  VgSwipePhase phase;
  int          index, count;  /* the page shown when the touch began, and the pages */
  double       width;         /* the pages' */
  double       dx, dy;        /* from where the touch began */
} VgSwipe;

/* a touch at `x` px from the window's left side, the window `window_width` wide, on pages `width` wide showing
 * `index` of `count`: FALSE (VG_SWIPE_REFUSED) when it can never be a swipe */
gboolean     vg_swipe_begin    (VgSwipe *swipe, double x, double window_width, double width, int index, int count);
/* the finger now `dx`, `dy` px from where it began: the phase, decided once past the slop */
VgSwipePhase vg_swipe_update   (VgSwipe *swipe, double dx, double dy);
/* the page shown now, fractional: `index` at rest, `index` + 0.5 halfway to the next one */
double       vg_swipe_position (const VgSwipe *swipe);
/* the finger up, at `velocity` px/s across (positive: to the right): the page it ends on. The swipe is idle after */
int          vg_swipe_end      (VgSwipe *swipe, double velocity);
/* the touch taken by something else (a long press, the window): where it was, back to `index`. Idle after */
void         vg_swipe_cancel   (VgSwipe *swipe);

G_END_DECLS
