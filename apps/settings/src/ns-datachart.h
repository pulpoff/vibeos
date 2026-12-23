/* Data usage's charts (ns-datachart.c): a cycle's data as it added up, an area rising day by day with the data warning
 * as a line over it, as Android's and One UI's Data usage draw it; and an app's days as bars. */
#pragma once

#include <gtk/gtk.h>

GtkWidget *ns_data_chart_new (void);
/* the area: @running the running total (guint64) of each day so far, of the cycle's @n_days; @warning, when not 0, a
 * line with @warning_text at its end; @start and @end under the chart's ends */
void ns_data_chart_set_total (GtkWidget *chart, GArray *running, guint n_days, guint64 warning,
                              const char *warning_text, const char *start, const char *end);
/* the bars: @days (guint64) a bar each */
void ns_data_chart_set_bars (GtkWidget *chart, GArray *days, const char *start, const char *end);
