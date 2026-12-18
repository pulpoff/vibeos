/* ns-lockstep: a change of the screen lock as Settings makes it, one step after the other (see ns-lockstep.c): the
 * root side, then the login keyring, and the keyring only once the root side said yes.
 *
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#pragma once

#include <gio/gio.h>

/* the root side's exit status (NS_LOCKSTEP_FAILED when it did not run or was killed), and the keyring's (likewise, and
 * NS_LOCKSTEP_NOT_RUN when the root side said no and the keyring was left alone) */
#define NS_LOCKSTEP_FAILED (-1)
#define NS_LOCKSTEP_NOT_RUN (-2)
typedef void (*NsLockStepDone) (int lock_status, int keyring_status, gpointer data);
/* the root side said yes, and the keyring's step starts */
typedef void (*NsLockStepNext) (gpointer data);

/* runs lock_argv with lock_input on its stdin, and only once it exits 0 keyring_argv with keyring_input (next(), when
 * not NULL, just before); both inputs are wiped when they are done with. done() runs once, at the end. */
void ns_lockstep_run (const char *const *lock_argv, GBytes *lock_input, const char *const *keyring_argv,
                      GBytes *keyring_input, NsLockStepNext next, NsLockStepDone done, gpointer data);
