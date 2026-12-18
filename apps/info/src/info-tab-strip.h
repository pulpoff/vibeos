/* InfoTabStrip: Material 3's scrollable primary tabs, each an icon beside its label, under the top bar: the tabs of a
 * phone's Info. The strip scrolls sideways when the tabs are wider than it, and spreads them out when they are not.
 *
 * Its indicator, a line in the primary colour under the selected tab's label, follows the pager under the strip as a
 * finger drags it (info_tab_strip_set_position: 1.5 is halfway from the second tab to the third), and the strip
 * scrolls the selected tab into view.
 *
 * Signals: "selected" (int index), a tap on a tab, the one already selected too. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define INFO_TYPE_TAB_STRIP (info_tab_strip_get_type ())
G_DECLARE_FINAL_TYPE (InfoTabStrip, info_tab_strip, INFO, TAB_STRIP, GtkWidget)

GtkWidget *info_tab_strip_new          (void);
int        info_tab_strip_append       (InfoTabStrip *self, const char *icon_name, const char *label);
/* where the pager is, in tabs; the selected tab is the nearest */
void       info_tab_strip_set_position (InfoTabStrip *self, double position);
int        info_tab_strip_get_selected (InfoTabStrip *self);

G_END_DECLS
