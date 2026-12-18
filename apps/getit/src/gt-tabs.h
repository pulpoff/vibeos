/* gt-tabs: a row of tabs with the selected one underlined, as Android's TabLayout: fixed (the list's All, Queued,
 * Finished share the width) or scrollable (a torrent's six pages, as wide as their words, the row scrolling sideways
 * when they do not fit). Keyboard: arrow keys between the tabs. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

typedef void (*GtTabsSelected) (GtkWidget *tabs, int index, gpointer data);

GtkWidget *gt_tabs_new          (gboolean scrollable, GtTabsSelected selected, gpointer data);
int        gt_tabs_append       (GtkWidget *tabs, const char *label);
/* selects tab `index` without calling `selected` */
void       gt_tabs_set_selected (GtkWidget *tabs, int index);
int        gt_tabs_get_selected (GtkWidget *tabs);
void       gt_tabs_set_label    (GtkWidget *tabs, int index, const char *label);

G_END_DECLS
