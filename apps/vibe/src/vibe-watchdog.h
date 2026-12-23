/* vibe-watchdog: Vibe's main loop watched from a thread of its own. A main loop that has not run for a period (a
 * dispatch that blocks: S10e 12-23, a window closing joined the brain thread while its warm-up waited 60 s on the
 * network, and the shell's "hold" calls timed out) is said in the journal, once for each time it stops: what the main
 * thread is doing as the kernel sees it (its state, wchan and system call; its kernel stack where that is readable,
 * as root), the words on its stack that point into code (its callers, give or take a stale one: a module and an
 * offset each, for addr2line), and every thread's state; then how long it stood still once it runs again.
 *
 * Only while there is something to watch: a Vibe window (every turn has one, a hidden one for a locked phone's
 * power key or an announced call), held from its making to the end of its going (whose joins are what stalled).
 * With none (Vibe idle for the session with Announce calls on), the thread waits on a condition and never wakes. While
 * held it sleeps the period, then hands the main loop an idle to run (one wakeup each way), and reads /proc only once
 * the main loop is late. The clock it keeps (the monotonic one) stops while the phone sleeps. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

#define VIBE_WATCHDOG_MS 5000

/* from the main thread, once: the thread started, its period `period_ms` (0: VIBE_WATCHDOG_MS), a stall said once
 * the main loop has not run for that long; it watches only while held */
void vibe_watchdog_start (guint period_ms);
/* the main loop watched from now (a window made), until as many releases (the window gone); any thread */
void vibe_watchdog_hold (void);
void vibe_watchdog_release (void);

G_END_DECLS
