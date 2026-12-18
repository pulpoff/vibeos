/* "Set pattern" / "Set PIN": the new unlock pattern or PIN becomes the user's password (see ns-pattern.c).
 *
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#pragma once

#include <gtk/gtk.h>

/* ok: the pattern (or PIN) was confirmed and is now the user's password */
typedef void (*NsPatternDone) (gboolean ok, gpointer user_data);

void ns_pattern_dialog_present (GtkWidget *parent, gboolean pin, NsPatternDone callback, gpointer user_data);

/* the same for Fingerprint's "PIN • Fingerprint" and "Pattern • Fingerprint": @secret is the new PIN or pattern once
 * the root side said yes to it (the dialog still up, its keyring step running), only for the call; NULL when the
 * dialog went without one */
typedef void (*NsPatternSecret) (const char *secret, gpointer user_data);
void ns_pattern_dialog_present_secret (GtkWidget *parent, gboolean pin, NsPatternSecret callback, gpointer user_data);

/* Swipe: the current PIN or pattern, and the screen lock is Swipe (ok); the password stays as it is */
void ns_pattern_dialog_present_swipe (GtkWidget *parent, NsPatternDone callback, gpointer user_data);
/* the same with a step of the caller's own once the current PIN or pattern is accepted, before the screen lock changes
 * (Lock screen's: the fingerprints deleted): @before gets that secret, only for the call, and @dialog, which waits
 * for ns_pattern_dialog_go_on (@dialog, ok): TRUE goes on to Swipe, FALSE leaves the screen lock as it was and says so */
typedef void (*NsPatternBefore) (const char *secret, gpointer dialog, gpointer user_data);
void ns_pattern_dialog_present_swipe_after (GtkWidget *parent, NsPatternBefore before, NsPatternDone callback,
                                            gpointer user_data);
void ns_pattern_dialog_go_on (gpointer dialog, gboolean ok);

/* The screen lock is Swipe: 1 when the user is in the group vibeos-swipe, root's state (vibeos-set-screen-lock), 0 when
 * not, -1 when there is no such group (a system without it: vibeos.Shell lock-type is all there is). Whether the lock
 * screen asks for a secret follows this, never lock-type, which only says how it asks: the pattern or the PIN pad. */
#define NS_SWIPE_GROUP "vibeos-swipe"
/* root's record of each user's password form, as vibeos-set-own-password keeps it (FORM_DIR there) */
#define NS_SCREEN_LOCK_FORMS "/var/lib/vibeos/screen-lock"
int ns_screen_lock_swipe (void);
/* the password's form as root keeps it (vibeos-set-own-password, /var/lib/vibeos/screen-lock/USER): "pin", "pattern",
 * or NULL without that record; read again at each call */
const char *ns_screen_lock_form (void);
