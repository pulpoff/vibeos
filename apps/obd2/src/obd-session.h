/* ObdSession: the connection to the car, through the adapter. It sets the adapter up, finds the car's bus and its
 * ECUs and what each reports, reads the sensors the screens watch over and over, keeps their recent values for the
 * charts, adds up the trip, and runs the one-off reads: trouble codes (and clearing them), the freeze frame, the
 * vehicle's identifiers, the readiness monitors and the noncontinuous monitors' tests. */
#pragma once

#include <gio/gio.h>

#include "obd-frames.h"
#include "obd-link.h"
#include "obd-pid.h"
#include "obd-tests.h"
#include "obd-trip.h"
#include "obd-units.h"

G_BEGIN_DECLS

typedef enum {
  OBD_STATE_DISCONNECTED,
  OBD_STATE_LINK,            /* opening the way to the adapter */
  OBD_STATE_ADAPTER,         /* setting the adapter up */
  OBD_STATE_ECU,             /* looking for the car */
  OBD_STATE_CONNECTED,
} ObdState;

/* how the adapter is driven: the original adapters and good copies are fine with Fast (several sensors in one
 * request, the adapter's shortest waits); slow or picky copies need Compatible */
typedef enum {
  OBD_ADAPTER_STANDARD,
  OBD_ADAPTER_FAST,
  OBD_ADAPTER_COMPATIBLE,
} ObdAdapterMode;

typedef struct {
  ObdLinkTarget  link;
  ObdProto       protocol;      /* OBD_PROTO_AUTO: the adapter searches */
  ObdAdapterMode mode;
  char          *init;          /* more commands for the adapter after the usual ones, ";" between them */
} ObdConnection;

/* the car, for working out the fuel it burns when it does not say */
typedef struct {
  ObdFuel fuel;
  double  displacement;         /* L */
  double  fuel_price;           /* per L (per kg for methane, per kWh for electric) */
} ObdCarSpec;

#define OBD_TYPE_SESSION (obd_session_get_type ())
G_DECLARE_FINAL_TYPE (ObdSession, obd_session, OBD, SESSION, GObject)

ObdSession   *obd_session_new            (void);

void          obd_session_connect        (ObdSession *self, const ObdConnection *connection);
void          obd_session_disconnect     (ObdSession *self);
ObdState      obd_session_get_state      (ObdSession *self);
/* what it is doing ("Resetting the adapter"), or why the last connection failed, translated */
const char   *obd_session_get_status     (ObdSession *self);
gboolean      obd_session_is_demo        (ObdSession *self);
const char   *obd_session_get_adapter    (ObdSession *self);     /* "ELM327 v1.5" */
ObdProto      obd_session_get_protocol   (ObdSession *self);
/* the ECUs that answered, in order (the engine's first) */
const guint32 *obd_session_get_ecus      (ObdSession *self, int *n);
void          obd_session_set_car        (ObdSession *self, const ObdCarSpec *car);
void          obd_session_set_trip_always (ObdSession *self, gboolean always);

/* what the car reports: the service 01 PIDs any ECU has, and the sensors there are values for (the app's own,
 * worked out from those, included) */
gboolean      obd_session_supports       (ObdSession *self, guint8 pid);
GPtrArray    *obd_session_sensors        (ObdSession *self);    /* const ObdSensor *, in the table's order */

/* the sensors read over and over: each screen adds the ones it shows while it shows, and takes them off after */
void          obd_session_watch          (ObdSession *self, guint32 id);
void          obd_session_unwatch        (ObdSession *self, guint32 id);
/* the latest value (NaN when there is none), in the quantity's metric unit; a text sensor's text */
double        obd_session_value          (ObdSession *self, guint32 id);
char         *obd_session_text           (ObdSession *self, guint32 id);
/* the values of the last few minutes: times (s on the session's clock) and values, oldest first; returns how many */
int           obd_session_history        (ObdSession *self, guint32 id, const float **times, const float **values,
                                          int *start, int *size);
double        obd_session_now            (ObdSession *self);    /* the session's clock, s */
/* requests a second (the last few seconds) */
double        obd_session_rate           (ObdSession *self);
const ObdTrip *obd_session_get_trip      (ObdSession *self);
void          obd_session_reset_trip     (ObdSession *self);

/* ---- one-off reads ---- */

typedef enum {
  OBD_CODE_STORED,     /* confirmed: the light may be on */
  OBD_CODE_PENDING,    /* seen once, not yet confirmed */
  OBD_CODE_PERMANENT,  /* stays until the monitor passes, clearing does not remove it */
} ObdCodeKind;

typedef struct {
  char        code[6];
  ObdCodeKind kind;
  guint32     ecu;
} ObdCode;

typedef struct {
  GArray   *codes;          /* ObdCode */
  gboolean  mil;            /* the check engine light */
  int       count;          /* the codes the car counts as stored */
  gboolean  permanent_read; /* the car answered service 0A */
} ObdCodes;

void          obd_codes_free             (ObdCodes *codes);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (ObdCodes, obd_codes_free)

void          obd_session_read_codes     (ObdSession *self, GCancellable *cancellable, GAsyncReadyCallback callback,
                                          gpointer data);
ObdCodes     *obd_session_read_codes_finish (ObdSession *self, GAsyncResult *result, GError **error);
void          obd_session_clear_codes    (ObdSession *self, GCancellable *cancellable, GAsyncReadyCallback callback,
                                          gpointer data);
gboolean      obd_session_clear_codes_finish (ObdSession *self, GAsyncResult *result, GError **error);

typedef struct {
  guint32  id;              /* the sensor */
  double   value;
  char    *text;            /* a text sensor's */
} ObdFrameValue;

typedef struct {
  char     code[6];         /* the code that froze it, "" when none */
  guint32  ecu;
  GArray  *values;          /* ObdFrameValue */
} ObdFreezeFrame;

void          obd_freeze_frame_free      (ObdFreezeFrame *frame);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (ObdFreezeFrame, obd_freeze_frame_free)
void          obd_session_read_freeze    (ObdSession *self, GCancellable *cancellable, GAsyncReadyCallback callback,
                                          gpointer data);
ObdFreezeFrame *obd_session_read_freeze_finish (ObdSession *self, GAsyncResult *result, GError **error);

typedef struct {
  guint32  ecu;
  char    *name;            /* service 09 info 0A, cleaned: "ECM-EngineControl" */
  GStrv    calibrations;    /* calibration IDs */
  GStrv    cvns;            /* calibration verification numbers, hex */
  ObdReadiness since_clear;       /* service 01 PID 01 */
  ObdReadiness this_cycle;        /* PID 41 */
  gboolean has_since_clear, has_this_cycle;
  char    *obd_standard;    /* PID 1C's text */
  char    *fuel_type;       /* PID 51's */
  int      n_pids;          /* the service 01 PIDs it reports */
} ObdEcuInfo;

typedef struct {
  char      *vin;           /* NULL when the car does not say */
  GPtrArray *ecus;          /* ObdEcuInfo *, the engine's first */
} ObdVehicleInfo;

void          obd_vehicle_info_free      (ObdVehicleInfo *info);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (ObdVehicleInfo, obd_vehicle_info_free)
void          obd_session_read_info      (ObdSession *self, GCancellable *cancellable, GAsyncReadyCallback callback,
                                          gpointer data);
ObdVehicleInfo *obd_session_read_info_finish (ObdSession *self, GAsyncResult *result, GError **error);

/* service 06, CAN cars: every supported monitor's tests; an array of ObdTestResult, with the ECU in `ecus` */
void          obd_session_read_tests     (ObdSession *self, GCancellable *cancellable, GAsyncReadyCallback callback,
                                          gpointer data);
GArray       *obd_session_read_tests_finish (ObdSession *self, GAsyncResult *result, GError **error);

/* a command as typed (the adapter's terminal): the adapter's reply as it came */
void          obd_session_send_raw       (ObdSession *self, const char *command, GCancellable *cancellable,
                                          GAsyncReadyCallback callback, gpointer data);
char         *obd_session_send_raw_finish (ObdSession *self, GAsyncResult *result, GError **error);

/* the VIN's model year (its 10th character, the newer of the two years it can mean that is not in the future) and
 * the region its maker is in; 0 and NULL when it does not say */
int           obd_vin_year               (const char *vin);
const char   *obd_vin_region             (const char *vin);

/* Signals: "state-changed", "values-changed" (after each round of reads), "traffic" (gboolean sent, const char *):
 * the adapter's log */

G_END_DECLS
