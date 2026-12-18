/* Info's window: the top bar, the tabs (a strip under the bar on a phone, a rail at the side on a tablet), the pages
 * a finger swipes between, each tab's rows kept up to date while it shows, the About tab, Settings, and the report.
 *
 * INFO_START in the environment opens it somewhere else, for the tests' pictures: a tab's number (0 to 6),
 * "settings", or "menu". */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

GtkWidget *info_window_new (GtkApplication *app);

G_END_DECLS
