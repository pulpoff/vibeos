/* vg-main-tabs: Telegram's main screen (vg-main-tabs.h). MainTabsActivity's ViewPager is not in Telegram's published
 * source: the slide between the pages is a guess (GtkStack's, 250 ms). */
#include "vg-main-tabs.h"

#include "vg-app.h"
#include "vg-avatar.h"
#include "vg-contacts.h"
#include "vg-pages.h"
#include "vg-ui.h"
#include "tg/vg-tg-action-bar.h"
#include "tg/vg-tg-tabs.h"

#include <glib/gi18n.h>
#include <spongy-gtk.h>
#include <vibeos.h>

#define SLIDE_MS 250

typedef struct {
  GtkWidget *overlay, *stack, *bar;
  GtkWidget *pages[VG_MAIN_N_TABS];
} Tabs;

static const char *const names[VG_MAIN_N_TABS] = { "chats", "contacts", "settings", "profile" };

static Tabs *
tabs_of (GtkWidget *widget)
{
  return g_object_get_data (G_OBJECT (widget), "vg-main-tabs");
}

/* a page made to be pushed, shown as a tab: no back arrow in its bar */
static void
drop_back (GtkWidget *page)
{
  GtkWidget *first = gtk_widget_get_first_child (page);
  if (vibeos_settings_is_page (page))
    vibeos_top_bar_set_back (vibeos_settings_page_get_bar (page), FALSE);
  else if (first != NULL && VIBEOS_IS_TOP_BAR (first))
    vibeos_top_bar_set_back (VIBEOS_TOP_BAR (first), FALSE);
  else if (first != NULL && VG_IS_TG_ACTION_BAR (first))
    vg_tg_action_bar_set_back (VG_TG_ACTION_BAR (first), FALSE);
  else if (g_object_get_data (G_OBJECT (page), "vg-page-bar"))   /* a bar over the page's list (Settings') */
    vg_tg_action_bar_set_back (g_object_get_data (G_OBJECT (page), "vg-page-bar"), FALSE);
}

/* the first scroll view in `widget` (a page's), or NULL */
static GtkWidget *
find_scroller (GtkWidget *widget)
{
  if (SPONGY_IS_SCROLL_VIEW (widget) || GTK_IS_SCROLLED_WINDOW (widget))
    return widget;
  for (GtkWidget *c = gtk_widget_get_first_child (widget); c; c = gtk_widget_get_next_sibling (c))
    {
      GtkWidget *found = find_scroller (c);

      if (found)
        return found;
    }
  return NULL;
}

/* the page's content scrolls out from under the bar: room at its end as tall as the bar's box (DialogsActivity's list
 * padding, MAIN_TABS_HEIGHT_WITH_MARGINS: 72 dp), as every tab's page has in Telegram */
static void
leave_bar_room (GtkWidget *page)
{
  GtkWidget *scroller = find_scroller (page), *child = NULL;

  if (scroller && SPONGY_IS_SCROLL_VIEW (scroller))
    child = spongy_scroll_view_get_child (SPONGY_SCROLL_VIEW (scroller));
  else if (scroller)
    child = gtk_scrolled_window_get_child (GTK_SCROLLED_WINDOW (scroller));
  if (GTK_IS_VIEWPORT (child))
    child = gtk_viewport_get_child (GTK_VIEWPORT (child));
  if (child)
    gtk_widget_set_margin_bottom (child, MAX (gtk_widget_get_margin_bottom (child), 72));
}

static GtkWidget *
make_page (Tabs *t, VgMainTab tab)
{
  GtkWidget *page = NULL;
  switch (tab)
    {
    case VG_MAIN_TAB_CONTACTS:
      page = vg_contacts_page_new (VG_CONTACTS_TAB);
      break;
    case VG_MAIN_TAB_SETTINGS:
      page = vg_settings_page_new ();
      break;
    case VG_MAIN_TAB_PROFILE:
      page = vg_profile_page_new ();
      break;
    case VG_MAIN_TAB_CHATS:
    default:
      g_return_val_if_reached (NULL);
    }
  drop_back (page);
  leave_bar_room (page);
  gtk_widget_add_css_class (page, "vg-main-tabs-page");
  gtk_stack_add_named (GTK_STACK (t->stack), page, names[tab]);
  return page;
}

GtkWidget *
vg_main_tabs_get_page (GtkWidget *tabs, VgMainTab tab)
{
  Tabs *t = tabs_of (tabs);
  g_return_val_if_fail (t != NULL && tab < VG_MAIN_N_TABS, NULL);
  if (t->pages[tab] == NULL)
    t->pages[tab] = make_page (t, tab);
  return t->pages[tab];
}

static void
show_page (Tabs *t, VgMainTab tab, gboolean animate)
{
  GtkWidget *page = vg_main_tabs_get_page (t->overlay, tab);
  gtk_stack_set_transition_type (GTK_STACK (t->stack), animate ? GTK_STACK_TRANSITION_TYPE_SLIDE_LEFT_RIGHT
                                                               : GTK_STACK_TRANSITION_TYPE_NONE);
  gtk_stack_set_visible_child (GTK_STACK (t->stack), page);
}

static void
on_selected (VgTgTabs *bar, int index, Tabs *t)
{
  show_page (t, index, TRUE);
}

/* the page shown, scrolled to its top (Telegram's onParentScrollToTop) */
static void
on_reselected (VgTgTabs *bar, int index, Tabs *t)
{
  GtkWidget *scroller = NULL;
  if (index == VG_MAIN_TAB_CHATS)
    scroller = vg_chat_list_page_get_scroller (t->pages[VG_MAIN_TAB_CHATS]);
  else if (index >= 0 && index < VG_MAIN_N_TABS && t->pages[index])
    scroller = find_scroller (t->pages[index]);
  if (scroller != NULL && SPONGY_IS_SCROLL_VIEW (scroller))
    spongy_scroll_view_scroll_to (SPONGY_SCROLL_VIEW (scroller), 0);
  else if (scroller != NULL && GTK_IS_SCROLLED_WINDOW (scroller))
    {
      GtkAdjustment *adjustment = gtk_scrolled_window_get_vadjustment (GTK_SCROLLED_WINDOW (scroller));
      gtk_adjustment_set_value (adjustment, gtk_adjustment_get_lower (adjustment));
    }
}

/* the Chats tab's counter: MessagesStorage.getMainUnreadCount, the unread messages in chats not muted */
static void
update_counter (GtkWidget *bar, int list)
{
  if (list == VG_LIST_MAIN)
    vg_tg_tabs_set_count (VG_TG_TABS (bar), VG_MAIN_TAB_CHATS,
                          vg_store_get_unread (vg_app ()->store, VG_LIST_MAIN, FALSE, TRUE));
}

static void
update_picture (Tabs *t)
{
  gint64 me = vg_store_get_my_id (vg_app ()->store);
  VgChat *chat = me != 0 ? vg_store_get_chat (vg_app ()->store, me) : NULL;
  GtkWidget *avatar;
  if (chat == NULL)
    return;
  avatar = vg_avatar_new (22);
  vg_avatar_set_chat (VG_AVATAR (avatar), chat);
  vg_tg_tabs_set_picture (VG_TG_TABS (t->bar), VG_MAIN_TAB_PROFILE, avatar);
}

GtkWidget *
vg_main_tabs_new (GtkWidget *chats)
{
  Tabs *t = g_new0 (Tabs, 1);

  t->overlay = gtk_overlay_new ();
  gtk_widget_add_css_class (t->overlay, "vg-main-tabs");
  g_object_set_data_full (G_OBJECT (t->overlay), "vg-main-tabs", t, g_free);
  t->stack = gtk_stack_new ();
  gtk_stack_set_transition_duration (GTK_STACK (t->stack), SLIDE_MS);
  gtk_stack_set_hhomogeneous (GTK_STACK (t->stack), TRUE);
  gtk_stack_set_vhomogeneous (GTK_STACK (t->stack), TRUE);
  gtk_overlay_set_child (GTK_OVERLAY (t->overlay), t->stack);
  t->pages[VG_MAIN_TAB_CHATS] = chats;
  gtk_widget_add_css_class (chats, "vg-main-tabs-page");
  gtk_stack_add_named (GTK_STACK (t->stack), chats, names[VG_MAIN_TAB_CHATS]);

  t->bar = vg_tg_tabs_new ();
  /* Telegram's labels (MainTabsChats, MainTabsContacts, Settings, MainTabsProfile) */
  vg_tg_tabs_append (VG_TG_TABS (t->bar), _("Chats"), "/vibeos/VibeGram/tg/lottie/tab_chats.json");
  vg_tg_tabs_append (VG_TG_TABS (t->bar), _("Contacts"), "/vibeos/VibeGram/tg/lottie/tab_contacts.json");
  vg_tg_tabs_append (VG_TG_TABS (t->bar), _("Settings"), "/vibeos/VibeGram/tg/lottie/tab_settings.json");
  /* the user's picture, the contacts icon until it is known */
  vg_tg_tabs_append (VG_TG_TABS (t->bar), _("Profile"), "/vibeos/VibeGram/tg/lottie/tab_contacts.json");
  update_picture (t);
  g_signal_connect (t->bar, "selected", G_CALLBACK (on_selected), t);
  g_signal_connect (t->bar, "reselected", G_CALLBACK (on_reselected), t);
  g_signal_connect_object (vg_app ()->store, "unread-changed", G_CALLBACK (update_counter), t->bar,
                           G_CONNECT_SWAPPED);
  update_counter (t->bar, VG_LIST_MAIN);
  gtk_overlay_add_overlay (GTK_OVERLAY (t->overlay), t->bar);
  return t->overlay;
}

void
vg_main_tabs_select (GtkWidget *tabs, VgMainTab tab, gboolean animate)
{
  Tabs *t = tabs_of (tabs);
  g_return_if_fail (t != NULL && tab < VG_MAIN_N_TABS);
  if (t->pages[VG_MAIN_TAB_PROFILE] == NULL && tab == VG_MAIN_TAB_PROFILE)
    update_picture (t);
  vg_tg_tabs_set_selected (VG_TG_TABS (t->bar), tab, animate);
  show_page (t, tab, animate);
}

VgMainTab
vg_main_tabs_get_selected (GtkWidget *tabs)
{
  Tabs *t = tabs_of (tabs);
  g_return_val_if_fail (t != NULL, VG_MAIN_TAB_CHATS);
  return vg_tg_tabs_get_selected (VG_TG_TABS (t->bar));
}

void
vg_main_tabs_set_bar_shown (GtkWidget *tabs, gboolean shown)
{
  Tabs *t = tabs_of (tabs);
  g_return_if_fail (t != NULL);
  vg_tg_tabs_set_revealed (VG_TG_TABS (t->bar), shown, TRUE);
}

gboolean
vg_main_tabs_back (GtkWidget *tabs)
{
  Tabs *t = tabs_of (tabs);
  if (t == NULL || vg_main_tabs_get_selected (tabs) == VG_MAIN_TAB_CHATS)
    return FALSE;
  vg_main_tabs_select (tabs, VG_MAIN_TAB_CHATS, TRUE);
  return TRUE;
}
