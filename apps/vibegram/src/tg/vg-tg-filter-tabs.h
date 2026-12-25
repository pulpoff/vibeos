/* vg-tg-filter-tabs: Telegram's folder tabs over the chat list (ui/Components/FilterTabsView.java; SPEC A1 §5).
 *
 * A glass strip 50 dp tall (7 + 36 + 7) whose glass sits 6.666 dp inside it, radius 18; the tabs in a row 36 dp tall
 * from 11.5 dp in, each max (16, title + counter) + 24 dp wide, the room left over shared out when they all fit
 * ("All Chats" says "All" when they do not, and then the row scrolls sideways). Titles 14 sp Medium in
 * actionBarTabUnactiveText, the selected one in actionBarTabActiveText; the selected tab under a 28 dp pill, radius 14,
 * of actionBarTabLine at 12 %, which slides to another tab in 320 ms EASE_OUT_QUINT, or follows a swipe between the
 * pages (vg_tg_filter_tabs_set_position). A tab's unread counter: a 17.333 dp pill 5 dp after its title, 11 sp Medium.
 *
 * Signals: "selected" (int), a tab tapped; "reselected" (int), the selected one tapped again. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define VG_TG_FILTER_TABS_HEIGHT 50

#define VG_TYPE_TG_FILTER_TABS (vg_tg_filter_tabs_get_type ())
G_DECLARE_FINAL_TYPE (VgTgFilterTabs, vg_tg_filter_tabs, VG, TG_FILTER_TABS, GtkWidget)

GtkWidget *vg_tg_filter_tabs_new          (void);
/* a tab at the end; `short_title` (or NULL) is said when the tabs do not fit ("All" for "All Chats") */
int        vg_tg_filter_tabs_append       (VgTgFilterTabs *self, const char *title, const char *short_title);
void       vg_tg_filter_tabs_clear        (VgTgFilterTabs *self);
guint      vg_tg_filter_tabs_get_count    (VgTgFilterTabs *self);
/* its unread counter; 0 for none */
void       vg_tg_filter_tabs_set_counter  (VgTgFilterTabs *self, int index, guint count);
/* the tab selected, the pill sliding to it when `animate` */
void       vg_tg_filter_tabs_set_selected (VgTgFilterTabs *self, int index, gboolean animate);
int        vg_tg_filter_tabs_get_selected (VgTgFilterTabs *self);
/* the pill at `position`, fractional in a swipe between pages (1.5: halfway from the second tab to the third) */
void       vg_tg_filter_tabs_set_position (VgTgFilterTabs *self, double position);
/* the pill's left side and its width, in the widget's coordinates (the tests) */
double     vg_tg_filter_tabs_get_pill     (VgTgFilterTabs *self, double *width);

G_END_DECLS
