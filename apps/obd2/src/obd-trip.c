/* Trips and acceleration tests (obd-trip.h) */
#include "obd-trip.h"

#include <glib/gi18n.h>
#include <math.h>

#define GAP 5.0     /* s: longer between samples is a lost link, not a drive */

void
obd_trip_reset (ObdTrip *trip, gint64 now_wall)
{
  *trip = (ObdTrip) { .started = now_wall };
}

void
obd_trip_feed (ObdTrip *trip, double t, double speed, double rate)
{
  if (!isfinite (speed))
    return;
  if (trip->have_last && t > trip->last_t) {
    double dt = t - trip->last_t;
    if (dt <= GAP) {
      double v = (speed + trip->last_speed) / 2;
      trip->seconds += dt;
      trip->distance += v * dt / 3600;
      if (v > 0.5)
        trip->moving += dt;
      if (isfinite (rate) && isfinite (trip->last_rate))
        trip->fuel += (rate + trip->last_rate) / 2 * dt / 3600;
      else if (isfinite (rate))
        trip->fuel += rate * dt / 3600;
    }
  }
  trip->max_speed = MAX (trip->max_speed, speed);
  trip->last_t = t;
  trip->last_speed = speed;
  trip->last_rate = rate;
  trip->have_last = TRUE;
}

double
obd_trip_avg_consumption (const ObdTrip *trip)
{
  return trip->distance >= 0.1 && trip->fuel > 0 ? trip->fuel / trip->distance * 100 : NAN;
}

double
obd_trip_avg_speed (const ObdTrip *trip)
{
  return trip->seconds >= 1 ? trip->distance / (trip->seconds / 3600) : NAN;
}

/* ---- acceleration tests ---- */

static const struct {
  const char *key, *name;
  double      from, to;        /* km/h */
  double      distance;        /* m, the distance tests */
} perfs[] = {
  [OBD_PERF_0_100] = { "0-100", N_("0-100 km/h"), 0, 100, 0 },
  [OBD_PERF_0_60MPH] = { "0-60mph", N_("0-60 mph"), 0, 96.56064, 0 },
  [OBD_PERF_60_100] = { "60-100", N_("60-100 km/h"), 60, 100, 0 },
  [OBD_PERF_80_120] = { "80-120", N_("80-120 km/h"), 80, 120, 0 },
  [OBD_PERF_100_200] = { "100-200", N_("100-200 km/h"), 100, 200, 0 },
  [OBD_PERF_QUARTER] = { "quarter-mile", N_("1/4 mile"), 0, 0, 402.336 },
  [OBD_PERF_EIGHTH] = { "eighth-mile", N_("1/8 mile"), 0, 0, 201.168 },
  [OBD_PERF_100_0] = { "100-0", N_("Braking 100-0 km/h"), 100, 0, 0 },
};

const char *
obd_perf_name (ObdPerfKind kind)
{
  return _(perfs[kind].name);
}

const char *
obd_perf_key (ObdPerfKind kind)
{
  return perfs[kind].key;
}

void
obd_perf_start (ObdPerf *perf, ObdPerfKind kind)
{
  *perf = (ObdPerf) { .kind = kind };
}

/* when between two samples the speed went past `at` */
static double
crossing (double t0, double v0, double t1, double v1, double at)
{
  return v1 == v0 ? t1 : t0 + (at - v0) / (v1 - v0) * (t1 - t0);
}

static gboolean
set_state (ObdPerf *perf, ObdPerfState state)
{
  gboolean changed = perf->state != state;
  perf->state = state;
  return changed;
}

gboolean
obd_perf_feed (ObdPerf *perf, double t, double v)
{
  double from = perfs[perf->kind].from, to = perfs[perf->kind].to, goal = perfs[perf->kind].distance;
  gboolean braking = perf->kind == OBD_PERF_100_0, standing = from == 0 && !braking;
  double t0 = perf->last_t, v0 = perf->last_speed;
  gboolean had = perf->have_last, changed = FALSE;

  if (!isfinite (v))
    return FALSE;
  perf->last_t = t;
  perf->last_speed = v;
  perf->have_last = TRUE;

  switch (perf->state) {
  case OBD_PERF_WAITING:
  case OBD_PERF_READY:
    if (braking) {
      if (!(perf->state == OBD_PERF_READY && had && v0 >= from && v < from))
        return set_state (perf, v >= from ? OBD_PERF_READY : OBD_PERF_WAITING);
      perf->start_t = crossing (t0, v0, t, v, from);
    } else if (standing) {
      if (v < 1)
        return set_state (perf, OBD_PERF_READY);
      if (!(perf->state == OBD_PERF_READY && had))
        return set_state (perf, OBD_PERF_WAITING);
      /* off: the start is the last sample at a standstill */
      perf->start_t = t0;
    } else {
      if (v < from)
        return set_state (perf, OBD_PERF_READY);
      if (!(perf->state == OBD_PERF_READY && had && v0 < from))
        return set_state (perf, OBD_PERF_WAITING);
      perf->start_t = crossing (t0, v0, t, v, from);
    }
    perf->distance = ((standing ? 0 : from) + v) / 2 * (t - perf->start_t) / 3.6;
    perf->time = t - perf->start_t;
    set_state (perf, OBD_PERF_RUNNING);
    changed = TRUE;
    break;
  case OBD_PERF_RUNNING:
    perf->distance += (v0 + v) / 2 * (t - t0) / 3.6;
    perf->time = t - perf->start_t;
    break;
  default:
    return FALSE;
  }

  if (goal > 0) {
    if (perf->distance >= goal) {
      /* back to the moment the distance was reached */
      double over = (perf->distance - goal) / MAX (v / 3.6, 0.1);
      perf->time = MAX (t - over - perf->start_t, 0);
      perf->end_speed = v;
      perf->distance = goal;
      return set_state (perf, OBD_PERF_DONE);
    }
  } else if (braking) {
    if (v < 0.5) {
      perf->time = (v0 > v ? crossing (t0, v0, t, v, 0) : t) - perf->start_t;
      return set_state (perf, OBD_PERF_DONE);
    }
    if (v > v0 + 5) {
      perf->why = N_("The car sped up");
      return set_state (perf, OBD_PERF_FAILED);
    }
  } else if (v >= to) {
    perf->time = crossing (t0, v0, t, v, to) - perf->start_t;
    return set_state (perf, OBD_PERF_DONE);
  }
  if (!braking && v < v0 - 5) {
    perf->why = N_("The car slowed down");
    return set_state (perf, OBD_PERF_FAILED);
  }
  if (perf->time > 120) {
    perf->why = N_("It took too long");
    return set_state (perf, OBD_PERF_FAILED);
  }
  return changed;
}
