/* The connection log: what happened between the phone and the car, kept so that a user can save it and send it with
 * a report when a car does not work.
 *
 * What goes in: times since the connection began, the protocol's steps, message ids and lengths, the car's and the
 * head unit's make, model, year and software version, the services the head unit offers, statuses and errors, and
 * the shape (field numbers and wire types) of a message Car could not read.
 *
 * What never goes in: the car's serial number or VIN, the head unit's own name for itself, any location, speed or
 * other sensor value apart from the driving and night states, phone numbers, names, message or media contents, and
 * the certificates' fingerprints or subjects (only who issued the car's certificate). Callers keep to this; the
 * export also replaces any run of seven or more digits, which could be a phone number, with "[number]". */
#pragma once

#include <glib.h>
#include <stdbool.h>

typedef struct _CarLog CarLog;

CarLog *car_log_new (void);
void car_log_free (CarLog *log);

/* a new connection: the times restart from 0 and a separator line is written */
void car_log_begin (CarLog *log, const char *transport);

void car_log_add (CarLog *log, const char *format, ...) G_GNUC_PRINTF (2, 3);

/* also printed on stderr when set (the desk prototype, tests) */
void car_log_set_echo (CarLog *log, bool echo);

/* the whole log as text, scrubbed, with a header naming Car's version and the system */
char *car_log_text (CarLog *log);
bool car_log_export (CarLog *log, const char *path, GError **error);

/* replace runs of 7 or more digits (spaces, dashes, dots and a leading + count as part of the run) with "[number]" */
char *car_log_scrub (const char *text);

/* the shape of a protobuf message for the log: "1:v 2:b(12) 3:{1:v}" without the values */
char *car_log_shape (const void *data, size_t len);
