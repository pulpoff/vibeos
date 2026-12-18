/* An ELM327 adapter with a car behind it, in software: the app's Demo, and what the tests and the screenshots talk to
 * (tests/obd-simd.c serves it over TCP or a pseudo-terminal).
 *
 * It answers the AT commands an app sends (reset, echo, linefeeds, spaces, headers, protocols, the voltage) the way an
 * ELM327 v1.5 does, and OBD requests from a car with an engine control unit and, if asked, a transmission one: a
 * one-minute drive over and over (idle, away to 100 km/h through the gears, cruising, slowing, stopping), its
 * engine warming up; services 01 and 02 (with a freeze frame), 03, 04, 07, 0A (stored, pending and permanent codes,
 * cleared by 04 but the permanent one), 06 (on CAN) and 09 (the VIN, the calibration ID, its check number, the ECU's
 * name). On CAN a long reply comes as ISO 15765-2 frames; on ISO 9141-2 as numbered messages with header and
 * checksum. The first request after a reset searches for the protocol (SEARCHING...); a protocol set that is not the
 * car's does not connect. An unknown request is NO DATA, an unknown command "?".
 *
 * Time is the caller's: every request says how many seconds have passed, so a test gets the same values each run. */
#pragma once

#include "obd-frames.h"

#include <glib.h>

G_BEGIN_DECLS

typedef struct {
  ObdProto protocol;        /* the car's bus (OBD_PROTO_CAN_11_500 if 0) */
  gboolean transmission;    /* a transmission ECU answers too */
  guint    delay_ms;        /* each reply's wait, beyond the usual; a slow adapter */
  gboolean padded;          /* CAN frames shown with all eight bytes (some adapters do) */
  gboolean no_codes;        /* a car with no trouble codes */
  gboolean clone;           /* a cheap copy: says v2.1, does not know AT AT2 or the protocol's name */
} ObdSimOptions;

typedef struct _ObdSim ObdSim;

ObdSim   *obd_sim_new       (const ObdSimOptions *options);
void      obd_sim_free      (ObdSim *sim);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (ObdSim, obd_sim_free)

/* The reply to one command line (without its CR), at `now` seconds into the drive: everything the adapter sends, the
 * echo and the '>' prompt included. `delay_ms` is set to how long a real one would take to answer. */
char     *obd_sim_command   (ObdSim *sim, const char *line, double now, guint *delay_ms);

/* What the adapter does with the bytes it is sent: each line ended by CR is a command; returns its reply, or NULL
 * while the line is not complete. Several lines in one go: the replies of each, one after the other. */
char     *obd_sim_feed      (ObdSim *sim, const char *data, gsize len, double now, guint *delay_ms);

/* the car's state, for checks: its speed in km/h and its engine's in rpm at `now` */
double    obd_sim_speed     (ObdSim *sim, double now);
double    obd_sim_rpm       (ObdSim *sim, double now);
/* the VIN the car has */
const char *obd_sim_vin     (void);
/* how many requests it has answered (OBD ones, not AT) */
guint     obd_sim_requests  (ObdSim *sim);

G_END_DECLS
