/* pod-stats: Statistics, as the original's: the time listened in all (since when), per podcast (the most first, with
 * a bar each), per month, and the downloads' space per podcast; a period to show, and reset. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

GtkWidget *pod_stats_page_new (void);

G_END_DECLS
