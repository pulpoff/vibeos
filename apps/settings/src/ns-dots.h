/* The unlock pattern's dots as the lock screen joins them (extension/bouncer.js, PatternView: _hit, _join, _move), and
 * the tick a newly joined dot gives there (extension/haptics.js: vibrateRaw (DOT_TICK)). Settings' pattern
 * (ns-pattern.c) draws with these, so that drawing a pattern in Settings feels as it does on the lock screen.
 *
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#pragma once

#include <gio/gio.h>

/* The lock screen's tick for a dot: feedbackd's Haptic Vibrate, one step at magnitude 1.0 for 12 ms, twice the
 * strength of a key's click (the owner's, 2026-11-09). These mirror haptics.js DOT_TICK, the lock screen's own: a
 * change there is a change here. feedbackd's Haptic interface vibrates whatever its profile, under its
 * max-haptic-strength, for every app alike: the lock screen's conditions, as the call is the same. */
#define NS_DOT_TICK_MAGNITUDE 1.0
#define NS_DOT_TICK_MS 12

/* @seq the dots joined so far, as the digits '1'…'9' (room for 10 bytes, NUL-terminated), @len their count. @dot (0…8)
 * under the finger is joined, and first the dot halfway to it from the last one when that lies on the way: a straight
 * line over a dot joins that dot too, as on the lock screen. Returns how many dots it joined: 0 when @dot was joined
 * already. */
guint ns_dots_join (char *seq, guint *len, guint dot);

/* the finger reaches @dot (0…8): joined as ns_dots_join () does, with the lock screen's tick when that joined any, one
 * tick for the dot reached (a dot passed over on the way to it gives none of its own, as there), sent on @bus as
 * @app_id. Returns what ns_dots_join () did. */
guint ns_dots_reach (GDBusConnection *bus, const char *app_id, char *seq, guint *len, guint dot);

/* the tick alone, not waited for */
void ns_dots_tick (GDBusConnection *bus, const char *app_id);
