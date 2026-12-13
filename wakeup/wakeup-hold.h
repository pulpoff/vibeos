/* The phone held awake after a wake-up: a logind "sleep" block inhibitor for a few seconds, taken again when logind
 * refuses it because the phone is only now coming out of suspend (wakeup-hold.c). */
#pragma once

#include <gio/gio.h>

/* @bus is the system bus; the inhibitor is held @seconds after each wakeup_hold (). Calling it again starts afresh:
 * a hold of the earlier call is let go. */
void wakeup_hold_init (GDBusConnection *bus, guint seconds);

/* keeps the phone up for the hold's seconds from now; @why is what logind shows */
void wakeup_hold (const char *why);

/* whether the inhibitor is held now */
gboolean wakeup_hold_held (void);

/* whether a hold is wanted (its time has not run out), held or not */
gboolean wakeup_hold_wanted (void);
