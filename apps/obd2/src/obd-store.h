/* What the app keeps between runs, in one JSON file in its data folder ($XDG_DATA_HOME/vibeos-obd2, or
 * $OBD2_DATA_DIR): the cars and their connections, the units, the settings, each car's dashboard, the trips, the
 * acceleration tests' results; and the recordings, CSV files in the folder's recordings/. */
#pragma once

#include <json-glib/json-glib.h>

#include "obd-session.h"

G_BEGIN_DECLS

typedef struct {
  char          *id;
  char          *name;
  char          *brand;          /* the make chosen; "" for any car with OBD-II or EOBD */
  ObdConnection  connection;
  ObdFuel        fuel;
  double         displacement;   /* L */
  int            cylinders;
  double         fuel_price;     /* per L (kg for methane) */
  double         energy_price;   /* per kWh */
} ObdCar;

typedef struct {
  gint64  started;               /* s since 1970 */
  double  seconds, moving, distance, fuel, max_speed, cost;
  char   *car;                   /* its id */
} ObdTripRecord;

typedef struct {
  gint64      when;
  ObdPerfKind kind;
  double      time, distance, end_speed;
  char       *car;
} ObdPerfRecord;

typedef struct {
  GPtrArray *cars;               /* ObdCar * */
  char      *current;            /* the car in use: its id */
  gboolean   set_up;             /* the first run's steps are done */
  gboolean   stats_always;       /* add up trips whenever connected, not only while a screen shows them */
  gboolean   keep_screen_on;
  gboolean   animate_gauges;
  GPtrArray *trips;              /* ObdTripRecord *, newest last */
  GPtrArray *results;            /* ObdPerfRecord *, newest last */
  JsonObject *dashboards;        /* car id → its dashboard, as the dashboard keeps it */
} ObdStore;

ObdStore   *obd_store_get          (void);
/* writes it all out */
void        obd_store_save         (void);
/* forgets the one in memory (the tests) */
void        obd_store_reset        (void);
char       *obd_store_dir          (void);

ObdCar     *obd_car_new            (const char *name);
void        obd_car_free           (ObdCar *car);
/* the car in use; one is made when there is none */
ObdCar     *obd_store_car          (void);
ObdCar     *obd_store_find_car     (const char *id);
void        obd_store_remove_car   (const char *id);
void        obd_car_spec           (const ObdCar *car, ObdCarSpec *spec);

void        obd_store_add_trip     (const ObdTrip *trip, const char *car, double price);
void        obd_store_add_result   (const ObdPerf *perf, const char *car);

JsonNode   *obd_store_dashboard    (const char *car);           /* NULL when it has none yet; owned by the store */
void        obd_store_set_dashboard (const char *car, JsonNode *node);   /* takes `node` */

/* a recording: one row of values a time, as CSV */
typedef struct _ObdRecording ObdRecording;

ObdRecording *obd_recording_new    (const guint32 *ids, int n, GError **error);
void        obd_recording_add      (ObdRecording *rec, double t, const double *values);
int         obd_recording_rows     (ObdRecording *rec);
/* closes it; returns its path */
char       *obd_recording_finish   (ObdRecording *rec);
/* the recordings there are, newest first: their paths */
GStrv       obd_recordings_list    (void);

G_END_DECLS
