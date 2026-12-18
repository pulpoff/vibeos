/* gal-dates: the photo grid's day headers, as the reference gallery (LineageOS's) writes them: "Today",
 * "Yesterday", "3 days ago" for the rest of the week, then the date with its year in the user's language
 * ("9 Dec 2026", "9. Dez. 2026"). Days are local days. No GTK. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

/* the local day of a Unix time, as a number that sorts: 20261209 */
int   gal_day_key   (gint64 time);
/* the header for the day `key`, seen on the local day `today` (gal_day_key of now); newly allocated */
char *gal_day_label (int key, int today);
/* the viewer's title: the date ("9 Dec 2026") and the time ("14:05") of a Unix time; newly allocated */
char *gal_format_date (gint64 time);
char *gal_format_time (gint64 time);
/* the details sheet's: "Wednesday, 9 December 2026" */
char *gal_format_long_date (gint64 time);
/* a file's size: "1.9 MB" (GLib's units) */
char *gal_format_size (guint64 bytes);

G_END_DECLS
