/* Trips add up, and the acceleration tests time what they should */
#include "obd-trip.h"

#include <math.h>

static void
test_trip (void)
{
  ObdTrip t;

  obd_trip_reset (&t, 1000);
  /* 100 s at 36 km/h burning 3.6 L/h: 1 km, 0.1 L, 10 L/100 km */
  for (int i = 0; i <= 100; i++)
    obd_trip_feed (&t, i, 36, 3.6);
  g_assert_cmpfloat_with_epsilon (t.distance, 1.0, 1e-9);
  g_assert_cmpfloat_with_epsilon (t.fuel, 0.1, 1e-9);
  g_assert_cmpfloat_with_epsilon (obd_trip_avg_consumption (&t), 10, 1e-6);
  g_assert_cmpfloat_with_epsilon (obd_trip_avg_speed (&t), 36, 1e-6);
  g_assert_cmpfloat_with_epsilon (t.moving, 100, 1e-9);
  /* the link lost for a minute: not driven */
  obd_trip_feed (&t, 160, 36, 3.6);
  g_assert_cmpfloat_with_epsilon (t.distance, 1.0, 1e-9);
  /* standing, the fuel still burns; the speed unknown does nothing */
  obd_trip_feed (&t, 161, 0, 0.8);
  obd_trip_feed (&t, 162, NAN, 0.8);
  obd_trip_feed (&t, 163, 0, 0.8);
  g_assert_cmpfloat (t.distance, >, 1.0);
  g_assert_cmpfloat_with_epsilon (t.max_speed, 36, 1e-9);
  /* no fuel known */
  obd_trip_reset (&t, 0);
  obd_trip_feed (&t, 0, 50, NAN);
  obd_trip_feed (&t, 1, 50, NAN);
  g_assert_true (isnan (obd_trip_avg_consumption (&t)));
}

/* the speed rising evenly by `per_s` km/h a second from a standstill, sampled ten times a second */
static ObdPerfState
run (ObdPerf *p, ObdPerfKind kind, double v0, double per_s, double seconds)
{
  obd_perf_start (p, kind);
  for (int i = 0; i < 5; i++)
    obd_perf_feed (p, i * 0.1, v0);
  for (int i = 0; i <= seconds * 10; i++) {
    obd_perf_feed (p, 0.5 + i * 0.1, MAX (v0 + per_s * i * 0.1, 0));
    if (p->state >= OBD_PERF_DONE)
      break;
  }
  return p->state;
}

static void
test_perf (void)
{
  ObdPerf p;

  /* 12 km/h a second: 100 km/h in 8.33 s; the start is the last sample standing, 0.1 s early at most */
  g_assert_cmpint (run (&p, OBD_PERF_0_100, 0, 12, 20), ==, OBD_PERF_DONE);
  g_assert_cmpfloat_with_epsilon (p.time, 100.0 / 12, 0.11);
  g_assert_cmpint (run (&p, OBD_PERF_0_60MPH, 0, 12, 20), ==, OBD_PERF_DONE);
  g_assert_cmpfloat_with_epsilon (p.time, 96.56064 / 12, 0.11);
  /* rolling: from 50, 60 to 100 takes 3.33 s */
  g_assert_cmpint (run (&p, OBD_PERF_60_100, 50, 12, 20), ==, OBD_PERF_DONE);
  g_assert_cmpfloat_with_epsilon (p.time, 40.0 / 12, 0.01);
  /* starting above 60 it waits */
  obd_perf_start (&p, OBD_PERF_60_100);
  obd_perf_feed (&p, 0, 70);
  g_assert_cmpint (p.state, ==, OBD_PERF_WAITING);
  /* a quarter mile at 3 m/s² (10.8 km/h a second): sqrt (2 * 402.336 / 3) = 16.38 s */
  g_assert_cmpint (run (&p, OBD_PERF_QUARTER, 0, 10.8, 30), ==, OBD_PERF_DONE);
  g_assert_cmpfloat_with_epsilon (p.time, sqrt (2 * 402.336 / 3), 0.15);
  g_assert_cmpfloat_with_epsilon (p.end_speed, 3 * sqrt (2 * 402.336 / 3) * 3.6, 2);
  /* braking at 10 m/s² (36 km/h a second) from 110: 100 to 0 takes 2.78 s */
  g_assert_cmpint (run (&p, OBD_PERF_100_0, 110, -36, 10), ==, OBD_PERF_DONE);
  g_assert_cmpfloat_with_epsilon (p.time, 100.0 / 36, 0.06);       /* the stop is the first sample at 0 */
  /* a lift off on the way: failed */
  obd_perf_start (&p, OBD_PERF_0_100);
  obd_perf_feed (&p, 0, 0);
  obd_perf_feed (&p, 1, 20);
  obd_perf_feed (&p, 2, 40);
  g_assert_cmpint (p.state, ==, OBD_PERF_RUNNING);
  obd_perf_feed (&p, 3, 30);
  g_assert_cmpint (p.state, ==, OBD_PERF_FAILED);
  g_assert_nonnull (p.why);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/trip/trip", test_trip);
  g_test_add_func ("/trip/perf", test_perf);
  return g_test_run ();
}
