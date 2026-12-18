/* pod-player-ui: the mini player and the full player, as the original's.
 *
 * The mini player: a bar over the navigation with the episode's cover, title and podcast, play/pause, and how far it
 * is along its top edge; a tap, or a swipe up, emits "open". It hides itself while nothing is loaded.
 *
 * The full player: over the whole window. Its cover (the chapter's picture when it has one), title, podcast and
 * chapter; the position slider with the time played and left; rewind and fast forward by the seconds set, play/pause,
 * skip to the next in the queue; speed (a sheet of the speeds, with + and -), the sleep timer (a sheet: minutes, the
 * end of the episode, extend, off); and three panes under it: the cover, the show notes (times that seek) and the
 * chapters. ⋮: favorite, mark played, the episode's page, the podcast's, copy the link, the website, the playback
 * settings. Swiping it down or Back emits "close".
 *
 * Upright it is one column (a tablet's clamped to a readable width); turned, or in a window wider than tall, the panes
 * take the left half and the title and the controls the right, following the window's size as it changes.
 *
 * Its steps (pod-window.h's PodStepFunc, while it is open): "cover", "notes", "chapters" show that pane; "speed" and
 * "sleep" open those sheets; "sleep-on" sets the sleep timer first; "menu" opens ⋮. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define POD_TYPE_MINI_PLAYER (pod_mini_player_get_type ())
G_DECLARE_FINAL_TYPE (PodMiniPlayer, pod_mini_player, POD, MINI_PLAYER, GtkWidget)

#define POD_TYPE_FULL_PLAYER (pod_full_player_get_type ())
G_DECLARE_FINAL_TYPE (PodFullPlayer, pod_full_player, POD, FULL_PLAYER, GtkWidget)

/* Signals: "open" () */
GtkWidget *pod_mini_player_new (void);
/* Signals: "close" () */
GtkWidget *pod_full_player_new (void);
/* shows or hides it, sliding up or down (`animate`) */
void       pod_full_player_set_open (GtkWidget *player, gboolean open, gboolean animate);

G_END_DECLS
