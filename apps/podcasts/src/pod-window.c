/* PodWindow: see pod-window.h */
#include "pod-window.h"
#include "pod-actions.h"
#include "pod-add.h"
#include "pod-episode-page.h"
#include "pod-feed-page.h"
#include "pod-home.h"
#include "pod-lists.h"
#include "pod-player-ui.h"
#include "pod-player.h"
#include "pod-settings-ui.h"
#include "pod-settings.h"
#include "pod-stats.h"
#include "pod-subscriptions.h"

#include <glib/gi18n.h>
#include <string.h>
#include <vibeos.h>

#define NAV_HEIGHT 80
#define MINI_HEIGHT 64
#define POD_STEP_MS 900

typedef struct {
  GtkWidget  *window, *outer, *stack, *tabs, *nav, *rail, *snackbar, *marker, *mini, *full;
  GtkWidget  *homes[POD_N_TABS];
  VibeosLayout *layout;
  PodTab      tab;
  gboolean    player_open;
  char      **steps;
  guint       step, step_timeout;
  gpointer    toast;            /* the snackbar's action's, until the next one */
} Win;

static Win *
win_of (GtkWidget *widget)
{
  GtkRoot *root = widget ? gtk_widget_get_root (widget) : NULL;

  return root ? g_object_get_data (G_OBJECT (root), "pod-win") : NULL;
}

/* the shell's back gesture asks the accessibility tree: a dialog showing means "send Escape", nothing means "leave
 * the app". So the marker shows whenever Back has somewhere to go in here. */
static void
update_marker (Win *win)
{
  gboolean deeper = vibeos_page_stack_get_depth (VIBEOS_PAGE_STACK (win->stack)) > 1 || win->tab != POD_TAB_HOME
                    || win->player_open;

  gtk_widget_set_visible (win->marker, deeper);
}

static void
select_tab (Win *win, PodTab tab)
{
  win->tab = tab;
  gtk_stack_set_visible_child (GTK_STACK (win->tabs), win->homes[tab]);
  vibeos_nav_bar_set_selected (VIBEOS_NAV_BAR (win->nav), tab);
  vibeos_nav_rail_set_selected (VIBEOS_NAV_RAIL (win->rail), tab);
  update_marker (win);
}

/* where the More menu opens from: More's own icon, the last item's (the bar's and the rail's items are their icon,
 * label and badge, in order), so that it opens over More as the original's does */
static GtkWidget *
more_anchor (GtkWidget *nav)
{
  for (GtkWidget *child = gtk_widget_get_last_child (nav); child; child = gtk_widget_get_prev_sibling (child))
    if (GTK_IS_IMAGE (child))
      return child;
  return nav;
}

static void
on_nav_selected (GtkWidget *nav, int index, Win *win)
{
  /* More: a menu of the other screens, the selection staying where it was */
  if (index == POD_N_TABS)
    {
      vibeos_nav_bar_set_selected (VIBEOS_NAV_BAR (win->nav), win->tab);
      vibeos_nav_rail_set_selected (VIBEOS_NAV_RAIL (win->rail), win->tab);
      pod_window_more_menu (win->window, more_anchor (nav));
      return;
    }
  if (win->player_open)
    pod_window_close_player (win->window);
  if (vibeos_page_stack_get_depth (VIBEOS_PAGE_STACK (win->stack)) > 1)
    vibeos_page_stack_pop_to_root (VIBEOS_PAGE_STACK (win->stack));
  select_tab (win, index);
}

static gboolean
back (Win *win)
{
  if (win->player_open)
    {
      pod_window_close_player (win->window);
      return TRUE;
    }
  if (vibeos_page_stack_get_depth (VIBEOS_PAGE_STACK (win->stack)) > 1)
    {
      vibeos_page_stack_pop (VIBEOS_PAGE_STACK (win->stack));
      return TRUE;
    }
  if (win->tab != POD_TAB_HOME)
    {
      select_tab (win, POD_TAB_HOME);
      return TRUE;
    }
  gtk_window_close (GTK_WINDOW (win->window));
  return TRUE;
}

static gboolean
on_back_key (GtkWidget *widget, GVariant *args, gpointer data)
{
  return back (data);
}

static void
on_top_changed (VibeosPageStack *stack, Win *win)
{
  update_marker (win);
}

/* a tablet (upright too) has the rail at the side, a phone the bar at the bottom, its items side by side when it is
 * turned */
static void
update_layout (Win *win)
{
  gboolean tablet = vibeos_layout_is_tablet (win->layout);

  gtk_widget_set_visible (win->nav, !tablet);
  gtk_widget_set_visible (win->rail, tablet);
  vibeos_nav_bar_set_horizontal_items (VIBEOS_NAV_BAR (win->nav), vibeos_layout_is_landscape (win->layout));
  update_marker (win);
}

/* ---- the pages ---------------------------------------------------------------------------------------------- */

void
pod_window_show_tab (GtkWidget *from, PodTab tab)
{
  Win *win = win_of (from);

  if (!win)
    return;
  if (win->player_open)
    pod_window_close_player (win->window);
  vibeos_page_stack_pop_to_root (VIBEOS_PAGE_STACK (win->stack));
  select_tab (win, tab);
}

void
pod_window_push (GtkWidget *from, GtkWidget *page)
{
  Win *win = win_of (from);

  if (!win)
    {
      g_object_ref_sink (page);
      g_object_unref (page);
      return;
    }
  if (win->player_open)
    pod_window_close_player (win->window);
  vibeos_page_stack_push (VIBEOS_PAGE_STACK (win->stack), page);
}

void
pod_window_push_from (GtkWidget *from, GtkWidget *page, GtkWidget *pressed)
{
  Win *win = win_of (from);

  if (!win)
    {
      g_object_ref_sink (page);
      g_object_unref (page);
      return;
    }
  if (win->player_open)
    pod_window_close_player (win->window);
  vibeos_page_stack_push_from (VIBEOS_PAGE_STACK (win->stack), page, pressed);
}

void
pod_window_pop (GtkWidget *from)
{
  Win *win = win_of (from);

  if (win)
    vibeos_page_stack_pop (VIBEOS_PAGE_STACK (win->stack));
}

void
pod_window_replace (GtkWidget *from, GtkWidget *page)
{
  Win *win = win_of (from);

  if (win)
    vibeos_page_stack_replace (VIBEOS_PAGE_STACK (win->stack), page);
}

int
pod_window_bottom_inset (GtkWidget *from)
{
  /* the bar and the mini player are under the pages, not over them: nothing to keep clear of */
  return 0;
}

void
pod_window_toast (GtkWidget *from, const char *text)
{
  pod_window_toast_action (from, text, NULL, NULL, NULL, NULL);
}

typedef struct {
  void (*callback) (gpointer data);
  gpointer data;
  GDestroyNotify destroy;
} Toast;

static void
toast_free (gpointer data)
{
  Toast *t = data;

  if (!t)
    return;
  if (t->destroy)
    t->destroy (t->data);
  g_free (t);
}

static void
on_toast_action (gpointer data)
{
  Toast *t = data;

  if (t->callback)
    t->callback (t->data);
}

void
pod_window_toast_action (GtkWidget *from, const char *text, const char *action, void (*callback) (gpointer data),
                         gpointer data, GDestroyNotify destroy)
{
  Win *win = win_of (from);
  GtkWidget *snackbar;
  Toast *t;

  if (!win)
    {
      if (destroy)
        destroy (data);
      return;
    }
  /* the full player over everything has a snackbar of its own (pod-player-ui.c): the window's is under it */
  snackbar = win->player_open && g_object_get_data (G_OBJECT (win->full), "pod-snackbar")
             ? g_object_get_data (G_OBJECT (win->full), "pod-snackbar") : win->snackbar;
  /* the snackbar shows one at a time: the last one's action goes with it */
  g_clear_pointer (&win->toast, toast_free);
  t = g_new0 (Toast, 1);
  t->callback = callback;
  t->data = data;
  t->destroy = destroy;
  win->toast = t;
  vibeos_snackbar_show (VIBEOS_SNACKBAR (snackbar), text, action, action ? on_toast_action : NULL, t,
                        action ? 6000 : 3000);
}

void
pod_window_open_feed (GtkWidget *from, gint64 feed_id)
{
  pod_window_push (from, pod_feed_page_new (feed_id));
}

void
pod_window_open_episode (GtkWidget *from, PodEpisode *episode)
{
  pod_window_push (from, pod_episode_page_new (episode));
}

void
pod_window_open_list (GtkWidget *from, PodListKind kind)
{
  pod_window_push (from, pod_list_page_new (kind));
}

void
pod_window_open_add (GtkWidget *from)
{
  pod_window_push (from, pod_add_page_new ());
}

void
pod_window_open_settings (GtkWidget *from)
{
  pod_window_push (from, pod_settings_page_new ());
}

void
pod_window_open_stats (GtkWidget *from)
{
  pod_window_push (from, pod_stats_page_new ());
}

void
pod_window_open_player (GtkWidget *from)
{
  Win *win = win_of (from);

  if (!win || win->player_open || !pod_player_get_episode (pod_player_get_default ()))
    return;
  win->player_open = TRUE;
  pod_full_player_set_open (win->full, TRUE, gtk_widget_get_mapped (win->window));
  update_marker (win);
}

void
pod_window_close_player (GtkWidget *from)
{
  Win *win = win_of (from);

  if (!win || !win->player_open)
    return;
  win->player_open = FALSE;
  pod_full_player_set_open (win->full, FALSE, gtk_widget_get_mapped (win->window));
  update_marker (win);
}

gboolean
pod_window_player_is_open (GtkWidget *from)
{
  Win *win = win_of (from);

  return win && win->player_open;
}

static void
on_mini_open (GtkWidget *mini, Win *win)
{
  pod_window_open_player (win->window);
}

static void
on_full_close (GtkWidget *full, Win *win)
{
  pod_window_close_player (win->window);
}

/* nothing loaded any more: the full player has nothing to show */
static void
on_episode_changed (PodPlayer *player, Win *win)
{
  if (!pod_player_get_episode (player) && win->player_open)
    pod_window_close_player (win->window);
}

/* ---- More --------------------------------------------------------------------------------------------------- */

static void
more_episodes (gpointer data)
{
  pod_window_open_list (data, POD_LIST_EPISODES);
}

static void
more_downloads (gpointer data)
{
  pod_window_open_list (data, POD_LIST_DOWNLOADS);
}

static void
more_history (gpointer data)
{
  pod_window_open_list (data, POD_LIST_HISTORY);
}

static void
more_favorites (gpointer data)
{
  pod_window_open_list (data, POD_LIST_FAVORITES);
}

static void
more_stats (gpointer data)
{
  pod_window_open_stats (data);
}

static void
more_add (gpointer data)
{
  pod_window_open_add (data);
}

static void
more_settings (gpointer data)
{
  pod_window_open_settings (data);
}

static const VibeosAboutSection credits[] = {
  { N_("Podcast directories"),
    N_("Search and the top podcasts by <a href=\"https://podcasts.apple.com\">Apple Podcasts</a> (the iTunes Search "
       "API), <a href=\"https://fyyd.de\">fyyd</a> and <a href=\"https://gpodder.net\">gpodder.net</a>, none of "
       "them with an account") },
  { N_("Icons"),
    N_("<a href=\"https://fontawesome.com\">Font Awesome Free</a> by Fonticons, Inc., CC BY 4.0") },
  { NULL, NULL }
};

static const VibeosAboutInfo *
about_info (void)
{
  static const VibeosAboutInfo info = { .name = N_("Podcasts"), .icon_name = "vibeos.Podcasts", .credits = credits };

  return &info;
}

void
pod_window_more_menu (GtkWidget *from, GtkWidget *anchor)
{
  Win *win = win_of (from);
  VibeosMenu *menu;

  if (!win)
    return;
  menu = vibeos_menu_new ();
  vibeos_menu_append (menu, _("Episodes"), more_episodes, win->window);
  vibeos_menu_append (menu, _("Downloads"), more_downloads, win->window);
  vibeos_menu_append (menu, _("Playback history"), more_history, win->window);
  vibeos_menu_append (menu, _("Favorites"), more_favorites, win->window);
  vibeos_menu_append (menu, _("Statistics"), more_stats, win->window);
  vibeos_menu_append (menu, _("Add podcast"), more_add, win->window);
  vibeos_menu_append (menu, _("Settings"), more_settings, win->window);
  vibeos_menu_append_about (menu, about_info ());
  vibeos_menu_present (menu, anchor ? anchor : win->window);
}

void
pod_window_about (GtkWidget *from)
{
  vibeos_about_present (from, about_info ());
}

/* ---- steps, for screenshots ----------------------------------------------------------------------------- */

static GtkWidget *
top_page (Win *win)
{
  GtkWidget *top = vibeos_page_stack_get_top (VIBEOS_PAGE_STACK (win->stack));

  return top == win->tabs ? win->homes[win->tab] : top;
}

static void
do_step (Win *win, const char *step)
{
  g_auto (GStrv) parts = g_strsplit (step, ":", 2);
  const char *what = parts[0], *arg = parts[1] ? parts[1] : "";
  GtkWidget *page;
  PodStepFunc func;

  g_debug ("step %s", step);
  /* the window's tabs; another "tab:NAME" is the page's own (Statistics' tabs) */
  if (!strcmp (what, "tab"))
    {
      static const char *const names[] = { "home", "queue", "inbox", "subscriptions" };

      for (int i = 0; i < POD_N_TABS; i++)
        if (!strcmp (arg, names[i]))
          {
            pod_window_show_tab (win->window, i);
            return;
          }
    }
  if (!strcmp (what, "feed"))
    {
      g_autoptr (GPtrArray) feeds = pod_store_feeds (pod_store_get_default (),
                                                     g_settings_get_enum (pod_settings (), "subscriptions-sort"));
      guint n = (guint) g_ascii_strtoull (arg, NULL, 10);

      if (n < feeds->len)
        pod_window_open_feed (win->window, ((PodFeed *) feeds->pdata[n])->id);
      return;
    }
  if (!strcmp (what, "player"))
    {
      pod_window_open_player (win->window);
      return;
    }
  if (!strcmp (what, "close-player"))
    {
      pod_window_close_player (win->window);
      return;
    }
  if (!strcmp (what, "list"))
    {
      static const char *const names[] = { "episodes", "downloads", "history", "favorites" };

      for (int i = 0; i < 4; i++)
        if (!strcmp (arg, names[i]))
          pod_window_open_list (win->window, i);
      return;
    }
  if (!strcmp (what, "add"))
    {
      pod_window_open_add (win->window);
      return;
    }
  if (!strcmp (what, "settings"))
    {
      pod_window_open_settings (win->window);
      return;
    }
  if (!strcmp (what, "stats"))
    {
      pod_window_open_stats (win->window);
      return;
    }
  if (!strcmp (what, "more"))
    {
      pod_window_more_menu (win->window, more_anchor (gtk_widget_get_visible (win->nav) ? win->nav : win->rail));
      return;
    }
  if (!strcmp (what, "back"))
    {
      back (win);
      return;
    }
  if (!strcmp (what, "wait"))
    return;
  /* the page's own: "episode:N", "search:TEXT", "preview:N", "subpage:NAME"... */
  page = win->player_open ? win->full : top_page (win);
  func = page ? g_object_get_data (G_OBJECT (page), "pod-step") : NULL;
  if (!func || !func (page, what, arg))
    g_message ("step %s: nothing does it here", step);
}

static gboolean
run_step (gpointer data)
{
  Win *win = data;

  if (!win->steps[win->step])
    {
      win->step_timeout = 0;
      return G_SOURCE_REMOVE;
    }
  do_step (win, win->steps[win->step++]);
  return G_SOURCE_CONTINUE;
}

void
pod_window_step (GtkWidget *window, const char *step)
{
  Win *win = win_of (window);

  if (win)
    do_step (win, step);
}

void
pod_window_run_steps (GtkWidget *window, const char *steps)
{
  Win *win = win_of (window);

  if (!win || !steps)
    return;
  g_clear_handle_id (&win->step_timeout, g_source_remove);
  g_strfreev (win->steps);
  win->steps = g_strsplit (steps, ";", -1);
  win->step = 0;
  win->step_timeout = g_timeout_add (POD_STEP_MS, run_step, win);
}

/* ---- the window ---------------------------------------------------------------------------------------------- */

static void
win_free (gpointer data)
{
  Win *win = data;

  g_clear_handle_id (&win->step_timeout, g_source_remove);
  g_strfreev (win->steps);
  g_clear_pointer (&win->toast, toast_free);
  g_signal_handlers_disconnect_by_data (pod_player_get_default (), win);
  if (win->layout)
    {
      g_signal_handlers_disconnect_by_data (win->layout, win);
      g_object_unref (win->layout);
    }
  g_free (win);
}

GtkWidget *
pod_window_new (GtkApplication *app)
{
  Win *win = g_new0 (Win, 1);
  GtkWidget *window = vibeos_window_new (app), *root = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *overlay = gtk_overlay_new (), *page_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkEventController *shortcuts = gtk_shortcut_controller_new ();
  GtkShortcutAction *action;
  static const char *const icons[] = { "pod-home-symbolic", "pod-queue-symbolic", "pod-inbox-symbolic",
                                       "pod-subscriptions-symbolic", "pod-more-symbolic" };
  static const char *const labels[] = { N_("Home"), N_("Queue"), N_("Inbox"), N_("Subscriptions"), N_("More") };

  win->window = window;
  g_object_set_data_full (G_OBJECT (window), "pod-win", win, win_free);
  gtk_window_set_title (GTK_WINDOW (window), _("Podcasts"));
  gtk_widget_add_css_class (window, "pod-window");

  /* the tabs: a stack of the four, shown at once as a nav bar's are */
  win->tabs = gtk_stack_new ();
  gtk_stack_set_transition_type (GTK_STACK (win->tabs), GTK_STACK_TRANSITION_TYPE_NONE);
  gtk_widget_add_css_class (win->tabs, "pod-page");
  win->homes[POD_TAB_HOME] = pod_home_new ();
  win->homes[POD_TAB_QUEUE] = pod_queue_new ();
  win->homes[POD_TAB_INBOX] = pod_inbox_new ();
  win->homes[POD_TAB_SUBSCRIPTIONS] = pod_subscriptions_new ();
  for (int i = 0; i < POD_N_TABS; i++)
    gtk_stack_add_child (GTK_STACK (win->tabs), win->homes[i]);
  win->rail = vibeos_nav_rail_new ();
  win->nav = vibeos_nav_bar_new ();
  for (int i = 0; i <= POD_N_TABS; i++)
    {
      vibeos_nav_bar_append (VIBEOS_NAV_BAR (win->nav), icons[i], _(labels[i]));
      vibeos_nav_rail_append (VIBEOS_NAV_RAIL (win->rail), icons[i], _(labels[i]));
    }
  g_signal_connect (win->nav, "selected", G_CALLBACK (on_nav_selected), win);
  g_signal_connect (win->rail, "selected", G_CALLBACK (on_nav_selected), win);
  g_signal_connect (win->rail, "reselected", G_CALLBACK (on_nav_selected), win);

  /* the pages: the tabs first, a screen opened from them over them */
  win->stack = vibeos_page_stack_new ();
  vibeos_page_stack_set_backdrop (VIBEOS_PAGE_STACK (win->stack), VIBEOS_SURFACE);
  gtk_widget_set_vexpand (win->stack, TRUE);
  vibeos_page_stack_set_root (VIBEOS_PAGE_STACK (win->stack), win->tabs);
  g_signal_connect (win->stack, "top-changed", G_CALLBACK (on_top_changed), win);
  gtk_overlay_set_child (GTK_OVERLAY (overlay), win->stack);
  win->snackbar = vibeos_snackbar_new ();
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), win->snackbar);
  gtk_widget_set_hexpand (overlay, TRUE);

  /* beside the rail (a tablet): the pages, the mini player under them; on a phone the bar under both */
  {
    GtkWidget *column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);

    gtk_box_append (GTK_BOX (column), overlay);
    win->mini = pod_mini_player_new ();
    if (g_signal_lookup ("open", G_OBJECT_TYPE (win->mini)))
      g_signal_connect (win->mini, "open", G_CALLBACK (on_mini_open), win);
    gtk_box_append (GTK_BOX (column), win->mini);
    gtk_widget_set_hexpand (column, TRUE);
    gtk_box_append (GTK_BOX (page_row), win->rail);
    gtk_box_append (GTK_BOX (page_row), column);
  }
  gtk_widget_set_vexpand (page_row, TRUE);
  gtk_box_append (GTK_BOX (root), page_row);
  gtk_box_append (GTK_BOX (root), win->nav);

  win->marker = g_object_new (GTK_TYPE_BOX, "accessible-role", GTK_ACCESSIBLE_ROLE_DIALOG, NULL);
  gtk_accessible_update_property (GTK_ACCESSIBLE (win->marker), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Podcasts"), -1);
  gtk_widget_set_can_target (win->marker, FALSE);
  gtk_box_append (GTK_BOX (root), win->marker);

  /* the full player over all of it */
  win->outer = gtk_overlay_new ();
  gtk_overlay_set_child (GTK_OVERLAY (win->outer), root);
  win->full = pod_full_player_new ();
  if (g_signal_lookup ("close", G_OBJECT_TYPE (win->full)))
    g_signal_connect (win->full, "close", G_CALLBACK (on_full_close), win);
  gtk_overlay_add_overlay (GTK_OVERLAY (win->outer), win->full);
  pod_full_player_set_open (win->full, FALSE, FALSE);
  vibeos_window_set_content (GTK_WINDOW (window), win->outer);

  action = gtk_callback_action_new (on_back_key, win, NULL);
  gtk_shortcut_controller_add_shortcut (GTK_SHORTCUT_CONTROLLER (shortcuts),
                                        gtk_shortcut_new (gtk_keyval_trigger_new (GDK_KEY_Escape, 0),
                                                          g_object_ref (action)));
  gtk_shortcut_controller_add_shortcut (GTK_SHORTCUT_CONTROLLER (shortcuts),
                                        gtk_shortcut_new (gtk_keyval_trigger_new (GDK_KEY_Left, GDK_ALT_MASK),
                                                          g_object_ref (action)));
  gtk_shortcut_controller_add_shortcut (GTK_SHORTCUT_CONTROLLER (shortcuts),
                                        gtk_shortcut_new (gtk_keyval_trigger_new (GDK_KEY_Back, 0), action));
  gtk_widget_add_controller (window, shortcuts);

  g_signal_connect (pod_player_get_default (), "episode-changed", G_CALLBACK (on_episode_changed), win);
  pod_actions_watch (window);
  win->layout = g_object_ref (vibeos_layout_get_for_window (GTK_WINDOW (window)));
  g_signal_connect_swapped (win->layout, "changed", G_CALLBACK (update_layout), win);
  select_tab (win, POD_TAB_HOME);
  update_layout (win);
  return window;
}
