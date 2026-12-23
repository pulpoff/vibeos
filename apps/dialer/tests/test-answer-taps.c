/* answer-taps: which touches on the answer screen's two halves answer or decline (answer-taps.h), at the times a hand
 * gives them. Two big buttons (elder-confirm, item 4): one tap does nothing; a 1 s press and a second press starting
 * 1.5 s after the first was let go answers; a press over 1.2 s, a second starting over 2 s after, a move, a release on
 * the other half or a touch as the screen comes do nothing. Vision help keeps its own quick timing: a 1 s press is
 * not a tap there, and the second must be let go within 500 ms of the first. */
#include "../src/answer-taps.h"

#define MS 1000                 /* µs */
#define ANSWER 1
#define DECLINE (-1)

/* the screen shown at 0, the clock starting 1 s later (past the settle time) */
static gint64 clock_now;

static void
start (AnswerTaps *taps, const AnswerTapsTiming *timing)
{
  answer_taps_reset (taps, timing, 0);
  clock_now = 1000 * MS;
}

/* a press on @half held @hold_ms, let go on @release_on having moved @moved px, @after_ms after the last one ended */
static AnswerTapsResult
press (AnswerTaps *taps, int half, gint64 after_ms, gint64 hold_ms, int release_on, double moved)
{
  clock_now += after_ms * MS;
  answer_taps_down (taps, half, clock_now);
  clock_now += hold_ms * MS;
  return answer_taps_up (taps, release_on, moved, clock_now);
}

static AnswerTapsResult
tap (AnswerTaps *taps, int half, gint64 after_ms, gint64 hold_ms)
{
  return press (taps, half, after_ms, hold_ms, half, 0);
}

static void
test_buttons_one_tap (void)
{
  AnswerTaps taps;

  start (&taps, &answer_taps_buttons);
  g_assert_cmpint (tap (&taps, ANSWER, 0, 100), ==, ANSWER_TAPS_ARMED);
  /* nothing follows: a later tap, past the 2 s, is a first tap again */
  g_assert_cmpint (tap (&taps, ANSWER, 2100, 100), ==, ANSWER_TAPS_ARMED);
  /* the same on the decline half */
  start (&taps, &answer_taps_buttons);
  g_assert_cmpint (tap (&taps, DECLINE, 0, 300), ==, ANSWER_TAPS_ARMED);
}

static void
test_buttons_slow_double (void)
{
  AnswerTaps taps;

  /* the plan's case: a 1 s press, then a second press 1.5 s after the first was let go (held 1 s itself) */
  start (&taps, &answer_taps_buttons);
  g_assert_cmpint (tap (&taps, ANSWER, 0, 1000), ==, ANSWER_TAPS_ARMED);
  clock_now += 1500 * MS;
  answer_taps_down (&taps, ANSWER, clock_now);
  /* down in time: "Tap again" stays while it is held */
  g_assert_true (answer_taps_second_down (&taps));
  clock_now += 1000 * MS;
  g_assert_cmpint (answer_taps_up (&taps, ANSWER, 0, clock_now), ==, ANSWER_TAPS_ACT);
  /* decline the same way, at the limits: 1.2 s presses, the second 2 s after */
  start (&taps, &answer_taps_buttons);
  g_assert_cmpint (tap (&taps, DECLINE, 0, 1200), ==, ANSWER_TAPS_ARMED);
  g_assert_cmpint (tap (&taps, DECLINE, 2000, 1200), ==, ANSWER_TAPS_ACT);
  /* quick taps count too */
  start (&taps, &answer_taps_buttons);
  g_assert_cmpint (tap (&taps, ANSWER, 0, 80), ==, ANSWER_TAPS_ARMED);
  g_assert_cmpint (tap (&taps, ANSWER, 150, 80), ==, ANSWER_TAPS_ACT);
}

static void
test_buttons_not_taps (void)
{
  AnswerTaps taps;

  /* a press too long, first or second */
  start (&taps, &answer_taps_buttons);
  g_assert_cmpint (tap (&taps, ANSWER, 0, 1300), ==, ANSWER_TAPS_NONE);
  g_assert_cmpint (tap (&taps, ANSWER, 100, 100), ==, ANSWER_TAPS_ARMED);
  g_assert_cmpint (tap (&taps, ANSWER, 100, 1300), ==, ANSWER_TAPS_NONE);
  g_assert_cmpint (tap (&taps, ANSWER, 100, 100), ==, ANSWER_TAPS_ARMED);
  /* the second too late */
  start (&taps, &answer_taps_buttons);
  g_assert_cmpint (tap (&taps, ANSWER, 0, 500), ==, ANSWER_TAPS_ARMED);
  clock_now += 2100 * MS;
  answer_taps_down (&taps, ANSWER, clock_now);
  g_assert_false (answer_taps_second_down (&taps));
  clock_now += 100 * MS;
  g_assert_cmpint (answer_taps_up (&taps, ANSWER, 0, clock_now), ==, ANSWER_TAPS_ARMED);
  /* the second on the other half: a first tap there */
  start (&taps, &answer_taps_buttons);
  g_assert_cmpint (tap (&taps, ANSWER, 0, 100), ==, ANSWER_TAPS_ARMED);
  g_assert_cmpint (tap (&taps, DECLINE, 300, 100), ==, ANSWER_TAPS_ARMED);
  /* moved (a palm sliding), or let go on the other half */
  start (&taps, &answer_taps_buttons);
  g_assert_cmpint (press (&taps, ANSWER, 0, 100, ANSWER, 20), ==, ANSWER_TAPS_NONE);
  g_assert_cmpint (press (&taps, ANSWER, 100, 100, DECLINE, 0), ==, ANSWER_TAPS_NONE);
  g_assert_cmpint (tap (&taps, ANSWER, 100, 100), ==, ANSWER_TAPS_ARMED);
  /* a touch as the screen comes (the hand picking the phone up) is not taken, and does not count */
  answer_taps_reset (&taps, &answer_taps_buttons, 0);
  g_assert_cmpint (answer_taps_down (&taps, ANSWER, 300 * MS), ==, 0);
  g_assert_cmpint (answer_taps_up (&taps, ANSWER, 0, 400 * MS), ==, ANSWER_TAPS_NONE);
  g_assert_cmpint (answer_taps_down (&taps, ANSWER, 600 * MS), ==, ANSWER);
  g_assert_cmpint (answer_taps_up (&taps, ANSWER, 0, 700 * MS), ==, ANSWER_TAPS_ARMED);
  /* a touch beside the halves, or one the screen lost (cancelled) */
  g_assert_cmpint (answer_taps_down (&taps, 0, 800 * MS), ==, 0);
  g_assert_cmpint (answer_taps_up (&taps, 0, 0, 900 * MS), ==, ANSWER_TAPS_NONE);
  answer_taps_down (&taps, ANSWER, 1000 * MS);
  answer_taps_cancel (&taps);
  g_assert_cmpint (answer_taps_up (&taps, ANSWER, 0, 1100 * MS), ==, ANSWER_TAPS_NONE);
}

static void
test_vision_unchanged (void)
{
  AnswerTaps taps;

  g_assert_cmpint (answer_taps_vision.tap_ms, ==, 400);
  g_assert_cmpint (answer_taps_vision.double_ms, ==, 500);
  g_assert_cmpint (answer_taps_vision.settle_ms, ==, 500);
  g_assert_cmpfloat (answer_taps_vision.move, ==, 16);
  /* a 1 s press is not a tap in Vision help, nor is the plan's slow double tap */
  start (&taps, &answer_taps_vision);
  g_assert_cmpint (tap (&taps, ANSWER, 0, 1000), ==, ANSWER_TAPS_NONE);
  g_assert_cmpint (tap (&taps, ANSWER, 0, 300), ==, ANSWER_TAPS_ARMED);
  g_assert_cmpint (tap (&taps, ANSWER, 1500, 300), ==, ANSWER_TAPS_ARMED);
  /* its double tap: let go within 500 ms of the first's release */
  start (&taps, &answer_taps_vision);
  g_assert_cmpint (tap (&taps, ANSWER, 0, 100), ==, ANSWER_TAPS_ARMED);
  g_assert_cmpint (tap (&taps, ANSWER, 250, 200), ==, ANSWER_TAPS_ACT);
  /* a second starting in time but let go late: release to release over 500 ms */
  start (&taps, &answer_taps_vision);
  g_assert_cmpint (tap (&taps, DECLINE, 0, 100), ==, ANSWER_TAPS_ARMED);
  g_assert_cmpint (tap (&taps, DECLINE, 300, 300), ==, ANSWER_TAPS_ARMED);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/answer-taps/buttons/one-tap", test_buttons_one_tap);
  g_test_add_func ("/answer-taps/buttons/slow-double", test_buttons_slow_double);
  g_test_add_func ("/answer-taps/buttons/not-taps", test_buttons_not_taps);
  g_test_add_func ("/answer-taps/vision/unchanged", test_vision_unchanged);
  return g_test_run ();
}
