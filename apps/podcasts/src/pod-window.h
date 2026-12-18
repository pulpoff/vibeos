/* PodWindow: Podcasts' window, laid out as the original is.
 *
 * Four tabs, Home, Queue, Inbox and Subscriptions, and More, which opens a menu of the other screens (Episodes,
 * Downloads, Playback history, Favorites, Statistics, Add podcast, Settings, and About last): on a phone in a bottom
 * navigation bar, on a tablet (upright too) in a rail at the side. A screen opened from a tab (a podcast, an episode,
 * Settings) goes over the tabs, the bar or the rail staying, as the original's do; tapping a tab goes back to it.
 * The mini player sits over the bar on every screen while an episode is loaded; a tap on it, or swiping it up, opens
 * the full player over everything, which swiping down or Back closes.
 *
 * Back (the shell's gesture, Escape, Alt+Left, the Back key): the full player closes; the page on top goes; on the
 * tabs, Home; there, the window closes, an episode playing on (the app stays while it plays, pod-main.c).
 *
 * `from` in the functions below is any widget in the window. */
#pragma once

#include "pod-store.h"

#include <gtk/gtk.h>

G_BEGIN_DECLS

typedef enum {
  POD_TAB_HOME,
  POD_TAB_QUEUE,
  POD_TAB_INBOX,
  POD_TAB_SUBSCRIPTIONS,
  POD_N_TABS,
} PodTab;

/* the lists More opens (pod-lists.h) */
typedef enum {
  POD_LIST_EPISODES,
  POD_LIST_DOWNLOADS,
  POD_LIST_HISTORY,
  POD_LIST_FAVORITES,
} PodListKind;

GtkWidget *pod_window_new          (GtkApplication *app);

void       pod_window_show_tab     (GtkWidget *from, PodTab tab);
/* a page over the tabs (or over the page `from` is on) */
void       pod_window_push         (GtkWidget *from, GtkWidget *page);
/* the same, `pressed` (the row tapped) highlighted first */
void       pod_window_push_from    (GtkWidget *from, GtkWidget *page, GtkWidget *pressed);
void       pod_window_pop          (GtkWidget *from);
/* a page replacing the one on top (a preview that became the podcast subscribed to) */
void       pod_window_replace      (GtkWidget *from, GtkWidget *page);
/* the page under the tabs' bar on a phone, so that a list's end is not hidden: the bar's and the mini player's
 * height together, which a page's last item keeps clear of */
int        pod_window_bottom_inset (GtkWidget *from);

/* a short message at the bottom; with `action` ("Undo"), `callback` when it is tapped */
void       pod_window_toast        (GtkWidget *from, const char *text);
void       pod_window_toast_action (GtkWidget *from, const char *text, const char *action,
                                    void (*callback) (gpointer data), gpointer data, GDestroyNotify destroy);

/* the screens */
void       pod_window_open_feed    (GtkWidget *from, gint64 feed_id);
void       pod_window_open_episode (GtkWidget *from, PodEpisode *episode);
void       pod_window_open_list    (GtkWidget *from, PodListKind kind);
void       pod_window_open_add     (GtkWidget *from);
void       pod_window_open_settings (GtkWidget *from);
void       pod_window_open_stats   (GtkWidget *from);
void       pod_window_open_player  (GtkWidget *from);
void       pod_window_close_player (GtkWidget *from);
gboolean   pod_window_player_is_open (GtkWidget *from);
/* the More menu, under `anchor` */
void       pod_window_more_menu    (GtkWidget *from, GtkWidget *anchor);
/* the About sheet */
void       pod_window_about        (GtkWidget *from);

/* steps for screenshots and tests (POD_STEPS): "tab:queue", "feed:N" (the Nth podcast), "episode:N" (the Nth
 * episode of the page shown), "player", "list:downloads", "add", "search:TEXT", "settings", "stats", "more", "back",
 * separated by ";", one every POD_STEP_MS (900 ms) */
void       pod_window_run_steps    (GtkWidget *window, const char *steps);
/* one step, now (the UI test's) */
void       pod_window_step         (GtkWidget *window, const char *step);
/* A page's own steps: g_object_set_data (page, "pod-step", func), a PodStepFunc, which the window calls with the
 * steps it does not know itself ("episode", "search", ...) when the page is on top (the full player when it is
 * open); TRUE when it did it */
typedef gboolean (*PodStepFunc) (GtkWidget *page, const char *step, const char *arg);

G_END_DECLS
