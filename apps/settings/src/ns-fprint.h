/* fprintd (net.reactivated.Fprint on the system bus) as Fingerprint uses it: the default device, its calls and its
 * EnrollStatus signal (ns-fprint.c). The app's and the tests'.
 *
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#pragma once

#include <gio/gio.h>

#define NS_TYPE_FPRINT_DEVICE (ns_fprint_device_get_type ())
G_DECLARE_FINAL_TYPE (NsFprintDevice, ns_fprint_device, NS, FPRINT_DEVICE, GObject)

/* fprintd's default device: NULL without an error when there is none (no sensor, or no fprintd at all) */
void            ns_fprint_find (GCancellable *cancellable, GAsyncReadyCallback callback, gpointer user_data);
NsFprintDevice *ns_fprint_find_finish (GAsyncResult *result, GError **error);

/* one of the device's methods (Claim, Release, ListEnrolledFingers, EnrollStart, EnrollStop, DeleteEnrolledFinger,
 * ...): its reply, or NULL and the error. A call polkit may ask the owner about waits for the answer. */
void      ns_fprint_device_call (NsFprintDevice *self, const char *method, GVariant *parameters,
                                 GCancellable *cancellable, GAsyncReadyCallback callback, gpointer user_data);
GVariant *ns_fprint_device_call_finish (NsFprintDevice *self, GAsyncResult *result, GError **error);

/* ListEnrolledFingers' reply as a list (empty for NoEnrolledPrints: pass the error) */
char    **ns_fprint_fingers (GVariant *reply, const GError *error);

/* the device's steps for one fingerprint (num-enroll-stages: only once it is claimed, -1 before) */
int         ns_fprint_device_get_stages (NsFprintDevice *self);
const char *ns_fprint_device_get_name (NsFprintDevice *self);
const char *ns_fprint_device_get_path (NsFprintDevice *self);

/* whether @error is fprintd's net.reactivated.Fprint.Error.@name */
gboolean    ns_fprint_error_is (const GError *error, const char *name);

/* Signal "enroll-status" (const char *result, gboolean done): fprintd's EnrollStatus while this process enrols */
