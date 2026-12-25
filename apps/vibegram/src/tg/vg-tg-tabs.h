/* vg-tg-tabs: Telegram Android 13.4's bottom tab bar (MainTabsLayout, GlassTabView), 1:1.
 *
 * 72 dp tall across the window; the bar at most 344 dp wide, centred, a glass pill (radius 28 dp, 7.666 dp inside the
 * 72 dp box: about 56.7 dp tall), the tabs in it 12 dp from the box's edges, sharing its width. A tab: its icon 24 dp
 * at 4 dp from its top (a Lottie: played forward as it is selected, back as it is left), its label 12 sp Medium at
 * 28.33 dp, ExtraBold when selected; the selected one on a pill of the whole tab in glass_tabSelected at 9 %, which
 * grows from 0.6 as it comes. Colours blend over 320 ms. A counter (the Chats tab's unread count) sits at the tab's
 * centre + 11 dp, 10 dp down: a 16 dp pill in telegram_color, 10 sp Medium white, cut out of the icon by a 1.33 dp
 * ring. Under the bar the window's colour fades in over 60 dp, so the list fades out behind it.
 *
 * The bar is a widget of class tg-glass (and vibeos-card, for the UI themes), styled by tg.css; the tabs are buttons
 * (named for screen readers) the bar draws itself, at Telegram's fractional positions. Signals: "selected" (index)
 * when another tab is tapped, "reselected" (index) when the selected one is (Telegram scrolls its page to the top),
 * "long-pressed" (index) (Telegram's menus: the folders on Chats, the accounts on Profile). */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define VG_TYPE_TG_TABS (vg_tg_tabs_get_type ())
G_DECLARE_FINAL_TYPE (VgTgTabs, vg_tg_tabs, VG, TG_TABS, GtkWidget)

GtkWidget *vg_tg_tabs_new          (void);
/* a tab: its label and its icon, a Lottie resource (tg/lottie: "/vibeos/VibeGram/tg/lottie/tab_chats.json") */
int        vg_tg_tabs_append       (VgTgTabs *self, const char *label, const char *lottie);
void       vg_tg_tabs_set_selected (VgTgTabs *self, int index, gboolean animate);
int        vg_tg_tabs_get_selected (VgTgTabs *self);
/* a widget in place of a tab's Lottie: the Profile tab's picture of the user, a 22 dp circle 5 dp from the top
 * (GlassTabView's backup image); NULL gives the Lottie back */
void       vg_tg_tabs_set_picture  (VgTgTabs *self, int index, GtkWidget *picture);
/* the counter on a tab; 0 hides it */
void       vg_tg_tabs_set_count    (VgTgTabs *self, int index, guint count);
guint      vg_tg_tabs_get_n_tabs   (VgTgTabs *self);
/* shown or hidden (Telegram hides the bar while searching): 380 ms EASE_OUT_QUINT, 40 dp down and faded out */
void       vg_tg_tabs_set_revealed (VgTgTabs *self, gboolean revealed, gboolean animate);

G_END_DECLS
