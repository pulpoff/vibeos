/* The answer screen's two halves (Vision help, and "Answer calls with: Two big buttons"): which touches on them answer
 * or decline. A half acts on a deliberate double tap only (a11y-r6 P1-1, ui-r4 P1-5): a palm or a thumb holding the
 * phone neither answers nor declines. A tap counts when it is short enough, moves little, is let go on the half it went
 * down on and does not come as the screen comes (the hand that picks the phone up as it starts ringing); the second
 * must follow the first in time, on the same half.
 *
 * Vision help's timing is quick (a11y-r3); Two big buttons' is slow, for a sighted hand that presses firmly and looks
 * between the taps (elder-confirm, item 4): a press of up to 1.2 s counts, and the second may start up to 2 s after the
 * first was let go, "Tap again" showing all that time and while the second is held.
 *
 * Times are g_get_monotonic_time ()'s, µs; the halves 1 (answer), -1 (decline), 0 (neither). */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

typedef struct
{
  gint64 tap_ms;                /* a tap: pressed this long at most, */
  double move;                  /* moving this little (px), */
  gint64 double_ms;             /* the second within this of the first, */
  gboolean from_release;        /* measured from the first's release to the second's touch-down (else release to
                                 * release), */
  gint64 settle_ms;             /* and none going down this soon after the screen came */
} AnswerTapsTiming;

extern const AnswerTapsTiming answer_taps_vision;      /* 400 ms, 16 px, 500 ms release to release, 500 ms */
extern const AnswerTapsTiming answer_taps_buttons;     /* 1200 ms, 16 px, 2000 ms release to touch-down, 500 ms */

typedef enum
{
  ANSWER_TAPS_NONE,             /* nothing: not a tap, or nothing pending */
  ANSWER_TAPS_ARMED,            /* a first tap: it waits for the second ("Tap again") */
  ANSWER_TAPS_ACT,              /* the second tap: the half acts */
} AnswerTapsResult;

typedef struct
{
  const AnswerTapsTiming *timing;
  gint64 shown_at, down_at, tap_at;
  int down_half, tap_half;
} AnswerTaps;

/* the screen came (a new call, another mode) at `now`, with `timing`: nothing pending */
void             answer_taps_reset       (AnswerTaps *taps, const AnswerTapsTiming *timing, gint64 now);
/* a touch went down on `half` at `now`: the half it is taken for, 0 when it is not (beside the halves, or too soon) */
int              answer_taps_down        (AnswerTaps *taps, int half, gint64 now);
/* the touch was let go at `now` on `released_on`, having moved `moved` px */
AnswerTapsResult answer_taps_up          (AnswerTaps *taps, int released_on, double moved, gint64 now);
/* the touch went elsewhere (a cancel): it counts for nothing */
void             answer_taps_cancel      (AnswerTaps *taps);
/* the touch down now is a second press of the half waiting, in time for it */
gboolean         answer_taps_second_down (const AnswerTaps *taps);

G_END_DECLS
