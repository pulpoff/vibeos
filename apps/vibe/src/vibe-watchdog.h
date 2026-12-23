/* vibe-watchdog: Vibe's main loop watched from a thread of its own. A main loop that has not run for a period (a
 * dispatch that blocks: S10e 12-23, a window closing joined the brain thread while its warm-up waited 60 s on the
 * network, and the shell's "hold" calls timed out) is said in the journal, once for each time it stops: what the main
 * thread is doing as the kernel sees it (its state, wchan and system call; its kernel stack where that is readable,
 * as root), the words on its stack that point into code (its callers, give or take a stale one: a module and an
 * offset each, for addr2line), and every thread's state; then how long it stood still once it runs again.
 *
 * Cheap: the thread sleeps the period, then hands the main loop an idle to run (one wakeup each way), and reads /proc
 * only once the main loop is late. The clock it keeps (the monotonic one) stops while the phone sleeps. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

#define VIBE_WATCHDOG_MS 5000

/* from the main thread, once: the thread started, its period `period_ms` (0: VIBE_WATCHDOG_MS), a stall said once
 * the main loop has not run for that long */
void vibe_watchdog_start (guint period_ms);

G_END_DECLS
