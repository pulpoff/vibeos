/* The sensors: what each OBD-II parameter (SAE J1979 / ISO 15031-5, service 01 and 02) is called, how many bytes it
 * has and how its value is worked out from them, in the metric unit of its quantity (obd-units.h); and the app's own
 * sensors, worked out from the others (fuel consumption, the trip's distance) or asked of the adapter (its voltage).
 *
 * The formulas are written here from the standard's public descriptions of the parameters (the scaling of each data
 * byte); no table of another program's was used.
 *
 * A sensor is one value: a parameter with several (an oxygen sensor's voltage and its fuel trim, two temperature
 * sensors in one reply) is several sensors, one per `sub`. Most are linear: `len` bytes from byte `at` (big-endian,
 * two's complement when `sign`), times `mul`, plus `add`; the rest have a decoder of their own. */
#pragma once

#include "obd-units.h"

#include <glib.h>

G_BEGIN_DECLS

/* a sensor's id: the service (0x01, or OBD_MODE_APP for the app's own), the PID and which of its values */
#define OBD_SENSOR_ID(mode, pid, sub) ((guint32) (((mode) & 0xff) << 16 | ((pid) & 0xff) << 8 | ((sub) & 0xff)))
#define OBD_SENSOR_MODE(id)           (((id) >> 16) & 0xff)
#define OBD_SENSOR_PID(id)            (((id) >> 8) & 0xff)
#define OBD_SENSOR_SUB(id)            ((id) & 0xff)
#define OBD_MODE_APP                  0xff
#define OBD_APP_ID(n)                 OBD_SENSOR_ID (OBD_MODE_APP, n, 0)

/* the app's own sensors (PID, sub 0) */
enum {
  OBD_APP_VOLTAGE = 1,        /* the adapter's reading of the car's battery (AT RV) */
  OBD_APP_FUEL_RATE,          /* L/h burnt now */
  OBD_APP_CONSUMPTION,        /* L/100 km now */
  OBD_APP_AVG_CONSUMPTION,    /* L/100 km since the trip started */
  OBD_APP_DISTANCE,           /* km since the trip started */
  OBD_APP_FUEL_USED,          /* L since the trip started */
  OBD_APP_TRIP_TIME,          /* s since the trip started */
  OBD_APP_AVG_SPEED,          /* km/h over the trip */
  OBD_APP_FUEL_COST,          /* what the fuel used cost */
  OBD_APP_ACCELERATION,       /* m/s², from the speed */
  OBD_APP_POWER,              /* kW, from the torque and the engine speed */
  OBD_N_APP
};

typedef struct _ObdSensor ObdSensor;

/* the value from the data bytes after the PID (`n` of them); NaN when they do not make one */
typedef double (*ObdDecodeFunc) (const ObdSensor *sensor, const guint8 *d, int n);
/* a status in words, from the data bytes; newly allocated, translated */
typedef char  *(*ObdTextFunc)   (const ObdSensor *sensor, const guint8 *d, int n);

struct _ObdSensor {
  guint32       id;
  const char   *name;        /* N_(): "Engine coolant temperature"; with `tag`, a format whose %s it is */
  const char   *short_name;  /* N_(): "Coolant temp.", for a gauge; the same */
  const char   *tag;         /* "B1S1": which of several alike (not translated), or NULL */
  ObdQuantity   quantity;
  double        min, max;    /* a gauge's range, in the quantity's metric unit */
  int           digits;      /* decimals shown */
  int           bytes;       /* data bytes after the PID; 0: not fixed (never asked with others) */
  /* the linear value: `len` bytes at `at`, `sign`ed, times `mul` plus `add`; with `need` a bit of byte 0 that has to
   * be set (a sensor the reply says is there) */
  guint8        at, len, need;
  gboolean      sign;
  double        mul, add;
  ObdDecodeFunc decode;      /* or a decoder of its own */
  ObdTextFunc   text;        /* for OBD_Q_TEXT */
};

/* every sensor, service 01's in PID order then the app's; `n` set to how many */
const ObdSensor *obd_sensors          (guint *n);
const ObdSensor *obd_sensor_find      (guint32 id);
/* the sensors of one PID of service 01, up to `max`; how many */
int              obd_sensors_for_pid  (guint8 pid, const ObdSensor **out, int max);
/* how many data bytes service 01's `pid` has (0: not known or not fixed) */
int              obd_pid_length       (guint8 pid);
/* PIDs 0x00, 0x20, 0x40 ...: the ones that say which PIDs the car has */
gboolean         obd_pid_is_support   (guint8 pid);

/* the value of `sensor` from a reply's data bytes */
double           obd_sensor_decode    (const ObdSensor *sensor, const guint8 *d, int n);
/* its status in words, for a text sensor */
char            *obd_sensor_text      (const ObdSensor *sensor, const guint8 *d, int n);
/* the name, translated */
const char      *obd_sensor_name      (const ObdSensor *sensor);
const char      *obd_sensor_short_name (const ObdSensor *sensor);

/* The PIDs a support PID's four bytes say the car has: bit 7 of the first byte is base + 1. Adds them to `set` (a
 * 256-bit set: set[pid / 8] & (1 << pid % 8)). */
void             obd_support_bits     (guint8 base, const guint8 *d, int n, guint8 set[32]);
#define OBD_SET_HAS(set, pid) (((set)[(pid) / 8] >> ((pid) % 8)) & 1)
#define OBD_SET_ADD(set, pid) ((set)[(pid) / 8] |= 1 << ((pid) % 8))

/* ---- the monitors (PID 0x01 since the codes were cleared, 0x41 this drive cycle) ---- */

typedef enum {
  OBD_MON_NOT_AVAILABLE,
  OBD_MON_COMPLETE,
  OBD_MON_INCOMPLETE,
} ObdMonitorState;

typedef struct {
  const char      *name;      /* N_() */
  ObdMonitorState  state;
} ObdMonitor;

typedef struct {
  gboolean   mil;              /* the check engine light is on (PID 0x01 only) */
  int        dtc_count;        /* codes stored (PID 0x01 only) */
  gboolean   compression;      /* a diesel: the compression-ignition monitors */
  ObdMonitor monitors[11];     /* misfire, fuel system, components, then the engine's own */
  int        n_monitors;
} ObdReadiness;

/* reads PID 0x01's or 0x41's four bytes; FALSE when there are fewer */
gboolean         obd_readiness_parse  (const guint8 *d, int n, gboolean this_cycle, ObdReadiness *r);

G_END_DECLS
