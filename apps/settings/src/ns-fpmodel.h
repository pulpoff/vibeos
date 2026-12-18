/* Fingerprint (Lock screen): what Android's Settings decides while a fingerprint is set up and kept, apart from the
 * pages (ns-fingerprint.c): which fprintd finger name a new fingerprint takes, its name in the list, where the
 * enrolment is and what it says, and what each of fprintd's enroll statuses means. The app's and the tests'.
 *
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#pragma once

#include <gio/gio.h>

/* Android's limit (config_fingerprintMaxTemplatesPerUser): "Add fingerprint" is off at this many */
#define NS_FP_MAX 5
/* FingerprintEnrollEnrolling's HINT_TIMEOUT_DURATION: a finger kept on the sensor this long after a step is told to
 * lift */
#define NS_FP_HINT_MS 2500
/* the fingerprint HAL's enrolment timeout: this long without a touch the enrolment ends ("Fingerprint setup timed
 * out"), and the sensor is let go */
#define NS_FP_TIMEOUT_S 60

/* the finger name (fprintd's) the next fingerprint is enrolled as: the first of Android's usual fingers that has
 * none, or NULL when all ten have one */
const char *ns_fp_next_finger (const char *const *enrolled);
gboolean    ns_fp_is_finger (const char *name);

/* fprintd's duplicate check: for a device that can identify (a match-on-chip sensor, the POCO X3's) fprintd adds a
 * step of its own to num-enroll-stages and passes it first, before the device takes a sample; on the POCO it passes
 * before any touch. It is no sample: not counted, and the ring stays empty until the first touch. A first
 * enroll-stage-passed this soon after EnrollStart is taken for it (no finger can have touched yet); a later one is
 * a sample (a device without the check). */
#define NS_FP_CHECK_MS 1500
gboolean    ns_fp_is_check (int passed_before, gint64 ms_since_start);

/* the device's own time-out: the POCO X3's sensor ends an enrolment left untouched for 60 s (120 s before the first
 * touch), and fprintd says enroll-unknown-error. Android says "Fingerprint setup timed out" for its sensor's
 * time-out, not that setup failed: an enroll-unknown-error this long after the start or the last status is that, an
 * earlier one a failure. */
#define NS_FP_DEVICE_TIMEOUT_MS 50000
gboolean    ns_fp_is_timeout (const char *status, gint64 ms_idle);

/* where an enrolment is, by the samples taken out of the device's (num-enroll-stages, less fprintd's check where it
 * made one): before the first touch, the finger's centre (lifted and touched again), then its tip, its left edge,
 * its right edge (the side sensor's stages, config_sfps_enroll_stage_thresholds: 0.36, 0.52, 0.76 of them) */
typedef enum {
  NS_FP_STAGE_TOUCH,
  NS_FP_STAGE_LIFT,
  NS_FP_STAGE_TIP,
  NS_FP_STAGE_LEFT_EDGE,
  NS_FP_STAGE_RIGHT_EDGE,
} NsFpStage;

NsFpStage   ns_fp_stage (int done, int total);
/* the stage's header and the line under it (N_() strings, untranslated; the line may be "") */
const char *ns_fp_stage_title (NsFpStage stage);
const char *ns_fp_stage_message (NsFpStage stage);
/* the ring, 0 to 1: the samples taken of all (empty until the first touch) */
double      ns_fp_progress (int done, int total);

/* one EnrollStatus of fprintd, as Android's enrolment takes the HAL's acquired and error messages */
typedef enum {
  NS_FP_EVENT_PROGRESS,   /* enroll-stage-passed: a step more */
  NS_FP_EVENT_HELP,       /* a retry (done FALSE): the help line, and the enrolment goes on */
  NS_FP_EVENT_DUPLICATE,  /* enroll-duplicate: this finger is set up already; the help line, and it starts again */
  NS_FP_EVENT_COMPLETED,  /* enroll-completed: "Fingerprint added" */
  NS_FP_EVENT_FAILED,     /* enroll-failed: "Can't complete fingerprint setup", with Try again */
  NS_FP_EVENT_ERROR,      /* data full, disconnected, unknown: the error dialog, set up later */
} NsFpEvent;

/* @help: the help line for a retry or a duplicate (an N_() string, untranslated), else NULL */
NsFpEvent   ns_fp_enroll_event (const char *status, gboolean done, const char **help);

/* The names Settings shows (fprintd knows only finger names): vibeos.Shell fingerprint-names, a{ss} of finger name to
 * the name, in the order the fingerprints were added. Each returns a new floating a{ss}. */
/* @finger named @name: in its place, or added at the end */
GVariant   *ns_fp_names_set (GVariant *names, const char *finger, const char *name);
/* only the fingers fprintd lists, and each of them named: a new one "Finger N" (@format, "Finger %d" translated),
 * N the lowest that no name has (Android's FingerprintUserState.getUniqueName), in Android's finger order */
GVariant   *ns_fp_names_sync (GVariant *names, const char *const *enrolled, const char *format);
/* "Finger N" for a fingerprint about to be added */
char       *ns_fp_unique_name (GVariant *names, const char *format);
/* the fingers, in the order of @names (the order they were added) */
char      **ns_fp_sorted (GVariant *names, const char *const *enrolled);
