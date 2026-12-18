/* gt-format: the numbers Getit shows, in words the user reads: sizes, speeds, times left, durations, ratios.
 * GLib only (the daemon's notification and the app share it; the tests link it alone). Sizes are decimal (kB, MB,
 * GB: g_format_size), as Files and Settings show them; every string is newly allocated. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

/* "27.0 MB" */
char *gt_format_size     (guint64 bytes);
/* "1.2 MB/s"; "512 B/s" below a kB, "0 B/s" for none */
char *gt_format_speed    (guint64 bytes_per_second);
/* "12.0 MB of 27.0 MB" */
char *gt_format_progress (guint64 done, guint64 size);
/* the time left: "45 s", "12 min", "2 h 5 min", "3 days"; "∞" for unknown (seconds < 0) */
char *gt_format_eta      (gint64 seconds);
/* a duration spent: "45 s", "12 min", "2 h 5 min", "3 d 4 h" */
char *gt_format_duration (gint64 seconds);
/* "1.25"; "∞" when there was nothing to divide by */
char *gt_format_ratio    (double ratio);
/* "45%" (a whole number, never 100% before the end: 99.95% is 99%) */
char *gt_format_percent  (double fraction);
/* a date and time in the user's locale ("17 Dec 2026, 21:16"); "" for 0 */
char *gt_format_date     (gint64 unix_seconds);
/* a speed limit in KiB/s for a settings row: "Unlimited" for 0, else "500 kB/s" */
char *gt_format_limit    (int kib_per_second);

G_END_DECLS
