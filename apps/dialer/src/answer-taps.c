/* The answer screen's two halves: see answer-taps.h. */
#include "answer-taps.h"

/* Vision help's, as they were (a11y-r6 P1-1, ui-r4 P1-5) */
const AnswerTapsTiming answer_taps_vision = { 400, 16, 500, FALSE, 500 };
/* Two big buttons' (elder-confirm, item 4): a 1 s press counts, with room to spare */
const AnswerTapsTiming answer_taps_buttons = { 1200, 16, 2000, TRUE, 500 };

void
answer_taps_reset (AnswerTaps *taps, const AnswerTapsTiming *timing, gint64 now)
{
  *taps = (AnswerTaps) { .timing = timing, .shown_at = now };
}

int
answer_taps_down (AnswerTaps *taps, int half, gint64 now)
{
  taps->down_at = now;
  taps->down_half = now - taps->shown_at < taps->timing->settle_ms * 1000 ? 0 : half;
  return taps->down_half;
}

AnswerTapsResult
answer_taps_up (AnswerTaps *taps, int released_on, double moved, gint64 now)
{
  const AnswerTapsTiming *t = taps->timing;
  int half = taps->down_half;
  gint64 since;

  taps->down_half = 0;
  if (!half)
    return ANSWER_TAPS_NONE;
  /* a deliberate tap: short, still, let go on the half it went down on; anything else starts over */
  if (now - taps->down_at > t->tap_ms * 1000 || moved > t->move || released_on != half)
    {
      taps->tap_at = 0;
      return ANSWER_TAPS_NONE;
    }
  since = t->from_release ? taps->down_at : now;
  if (taps->tap_at && taps->tap_half == half && since - taps->tap_at <= t->double_ms * 1000)
    {
      taps->tap_at = 0;
      return ANSWER_TAPS_ACT;
    }
  taps->tap_at = now;
  taps->tap_half = half;
  return ANSWER_TAPS_ARMED;
}

void
answer_taps_cancel (AnswerTaps *taps)
{
  taps->down_half = 0;
}

gboolean
answer_taps_second_down (const AnswerTaps *taps)
{
  return taps->down_half && taps->tap_at && taps->down_half == taps->tap_half
         && taps->down_at - taps->tap_at <= taps->timing->double_ms * 1000;
}
