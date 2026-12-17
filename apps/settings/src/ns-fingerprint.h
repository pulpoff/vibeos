/* Fingerprint (Lock screen): its row, and Android's pages for setting fingerprints up and keeping them
 * (ns-fingerprint.c).
 *
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#pragma once

#include "ns-ui.h"

/* the Fingerprint row in @group of the Lock screen page @page: hidden until fprintd names a device, so a phone
 * without a fingerprint sensor never shows it */
GtkWidget *ns_fingerprint_row (GtkWidget *group, NsPage *page);

/* Swipe from a PIN or pattern (ns-shell.c): whether this user has fingerprints (FALSE without a sensor or fprintd),
 * which Android's "Remove all types of device unlock?" then says go with it */
void     ns_fingerprint_any (GCancellable *cancellable, GAsyncReadyCallback callback, gpointer user_data);
gboolean ns_fingerprint_any_finish (GAsyncResult *result);
/* ... and every one of them deleted (fprintd's Claim, DeleteEnrolledFingers2, Release), with @secret, the current PIN
 * or pattern just entered and checked, given to polkit for fprintd's enrolment action (ns-fpauth.c: no prompt; NULL:
 * the shell's prompt asks). TRUE once none is left, and without a sensor. */
void     ns_fingerprint_delete_all (const char *secret, GCancellable *cancellable, GAsyncReadyCallback callback,
                                    gpointer user_data);
gboolean ns_fingerprint_delete_all_finish (GAsyncResult *result, GError **error);
