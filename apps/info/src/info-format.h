/* How Info writes its numbers: clocks, sizes, temperatures, time, in the user's language (its decimal mark). */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

/* a CPU's clock as the per-core rows show it: "1300 MHz" (kHz in) */
char *info_format_mhz         (gint64 khz);
/* a clock to two decimals when a gigahertz or more: "2.73 GHz", else "442 MHz" (kHz in) */
char *info_format_clock       (gint64 khz);
/* a range of clocks: "442 MHz - 2.73 GHz" */
char *info_format_clock_range (gint64 min_khz, gint64 max_khz);
/* a temperature to one decimal in the unit chosen: "29.0 °C", "84.2 °F" */
char *info_format_temperature (double celsius, gboolean fahrenheit);
/* mebibytes from kibibytes: "5464 MB", as the original says */
char *info_format_mb          (gint64 kib);
/* a size in bytes, in the system's way (GLib's): "109.0 GB" */
char *info_format_size        (guint64 bytes);
/* "884 MB (16%)", "93.9 GB (82%)" */
char *info_format_part        (const char *amount, gint64 part, gint64 whole);
/* how long the system has been up, as the original writes it: "3 days, 00:03:10", or "08:06:39" under a day */
char *info_format_uptime      (gint64 seconds);
/* a duration to the minute: "2 h 36 min", "45 min" */
char *info_format_duration    (gint64 seconds);
/* a number to `decimals` places in the user's decimal mark */
char *info_format_number      (double value, int decimals);

G_END_DECLS
