/* vg-main-tabs: Telegram's main screen (MainTabsActivity): the bottom tab bar over the pages it switches between.
 *
 * Chats (the main chat list), Contacts, Settings and Profile (the user's own info page), in Telegram's order. The app
 * starts on Chats. A tap on another tab goes to its page; a tap on the
 * one shown scrolls its page to the top; Back on another tab goes to Chats. The pages are made when first shown
 * (Chats at once), and the bar floats over them, so they leave its height free at their ends (.vg-main-tabs-page). */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

typedef enum {
  VG_MAIN_TAB_CHATS,
  VG_MAIN_TAB_CONTACTS,
  VG_MAIN_TAB_SETTINGS,
  VG_MAIN_TAB_PROFILE,
  VG_MAIN_N_TABS
} VgMainTab;

/* `chats`: the chat list page */
GtkWidget *vg_main_tabs_new          (GtkWidget *chats);
void       vg_main_tabs_select       (GtkWidget *tabs, VgMainTab tab, gboolean animate);
VgMainTab  vg_main_tabs_get_selected (GtkWidget *tabs);
/* the tab's page, made if it is not yet */
GtkWidget *vg_main_tabs_get_page     (GtkWidget *tabs, VgMainTab tab);
/* the bar shown or hidden (Telegram hides it while the chat list searches) */
void       vg_main_tabs_set_bar_shown (GtkWidget *tabs, gboolean shown);
/* Back: to Chats from another tab (TRUE), or nothing to do here (FALSE) */
gboolean   vg_main_tabs_back         (GtkWidget *tabs);

G_END_DECLS
