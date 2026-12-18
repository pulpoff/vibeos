/* Fingerprint: the owner's PIN or pattern, once, before a fingerprint is added or deleted (ns-fpauth.c).
 *
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#pragma once

#include <gio/gio.h>

/* fprintd's action for adding and deleting fingerprints (its policy: auth_self_keep for the active session) */
#define NS_FP_ENROLL_ACTION "net.reactivated.fprint.device.enroll"

/* polkit's answer for this process: the shell's prompt asks for the PIN or the pattern (@secret NULL), or this process
 * answers with @secret, the PIN or pattern the owner has just set; TRUE once authorized. The authorization is kept for
 * this process for a few minutes (polkit's _keep), so fprintd's own checks then ask nothing. */
void     ns_fp_authorize (const char *secret, GCancellable *cancellable, GAsyncReadyCallback callback,
                          gpointer user_data);
gboolean ns_fp_authorize_finish (GAsyncResult *result, GError **error);
