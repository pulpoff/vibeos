/* What a drive adds up to (distance, fuel, time), and the acceleration tests' stopwatch: both fed with the car's
 * speed as it comes, at whatever pace the adapter manages. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

typedef struct {
  gint64  started;        /* the wall clock's seconds when it started */
  double  seconds;        /* how long */
  double  moving;         /* of that, how long the car moved */
  double  distance;       /* km */
  double  fuel;           /* L (kg for methane) */
  double  max_speed;      /* km/h */
  /* where the last sample left it */
  double  last_t, last_speed, last_rate;
  gboolean have_last;
} ObdTrip;

void    obd_trip_reset           (ObdTrip *trip, gint64 now_wall);
/* a sample at `t` seconds (any monotonic clock): the speed in km/h and the fuel burnt in L/h (NaN when the car does
 * not say); a gap of more than 5 s is not counted as driven */
void    obd_trip_feed            (ObdTrip *trip, double t, double speed, double rate);
double  obd_trip_avg_consumption (const ObdTrip *trip);   /* L/100 km; NaN below 100 m */
double  obd_trip_avg_speed       (const ObdTrip *trip);   /* km/h; NaN before a second */

/* The acceleration and braking tests */
typedef enum {
  OBD_PERF_0_100,          /* 0-100 km/h */
  OBD_PERF_0_60MPH,        /* 0-60 mph */
  OBD_PERF_60_100,         /* 60-100 km/h, rolling */
  OBD_PERF_80_120,         /* 80-120 km/h, rolling */
  OBD_PERF_100_200,        /* 100-200 km/h, rolling */
  OBD_PERF_QUARTER,        /* 1/4 mile from standing */
  OBD_PERF_EIGHTH,         /* 1/8 mile from standing */
  OBD_PERF_100_0,          /* braking from 100 km/h */
  OBD_N_PERF,
} ObdPerfKind;

typedef enum {
  OBD_PERF_WAITING,        /* not where the test starts: stop, or get below or up to the speed it starts at */
  OBD_PERF_READY,          /* go */
  OBD_PERF_RUNNING,
  OBD_PERF_DONE,
  OBD_PERF_FAILED,
} ObdPerfState;

typedef struct {
  ObdPerfKind  kind;
  ObdPerfState state;
  double       start_t;        /* when it started, on the samples' clock */
  double       time;           /* the result, s (DONE), or how long it has run */
  double       distance;       /* m covered */
  double       end_speed;      /* km/h at the end (the distance tests) */
  double       last_t, last_speed;
  gboolean     have_last;
  const char  *why;            /* FAILED: why (N_()) */
} ObdPerf;

const char *obd_perf_name   (ObdPerfKind kind);     /* "0-100 km/h", translated */
const char *obd_perf_key    (ObdPerfKind kind);     /* "0-100", for the files */
void        obd_perf_start  (ObdPerf *perf, ObdPerfKind kind);
/* a speed sample; returns TRUE when the state changed */
gboolean    obd_perf_feed   (ObdPerf *perf, double t, double speed);

G_END_DECLS
