/* pod-actions: what can be done to an episode or a podcast, the same from every screen: play, stream, download,
 * queue, mark played, favorite, delete, open; asked first where the original asks (streaming or downloading over
 * mobile data when Settings does not allow it, removing a podcast, deleting downloads). `from` is any widget in the
 * window: the dialogs and the snackbar go in it. */
#pragma once

#include "pod-store.h"

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* plays it (from its download, else streamed), or pauses it when it is the one playing */
void pod_action_play           (GtkWidget *from, PodEpisode *episode);
/* the row's button: pause when it plays; cancel a download running; play a downloaded one; else download it, or
 * stream it (prefer-streaming, or a video) */
void pod_action_primary        (GtkWidget *from, PodEpisode *episode);
void pod_action_download       (GtkWidget *from, PodEpisode *episode);
/* the download deleted, with "Undo"-less confirmation in a snackbar */
void pod_action_delete         (GtkWidget *from, PodEpisode *episode);
void pod_action_toggle_queue   (GtkWidget *from, PodEpisode *episode);
void pod_action_toggle_played  (GtkWidget *from, PodEpisode *episode);
void pod_action_toggle_favorite (GtkWidget *from, PodEpisode *episode);
/* out of the inbox (unplayed), with Undo */
void pod_action_remove_from_inbox (GtkWidget *from, PodEpisode *episode);
/* a web page in the browser */
void pod_action_open_url       (GtkWidget *from, const char *url);
/* the episode's actions in a menu under `anchor` (a long press on a row) */
void pod_action_episode_menu   (GtkWidget *from, GtkWidget *anchor, PodEpisode *episode);

/* the same for many (selection mode): queue, unqueue, played, unplayed, download, delete, favorite */
typedef enum {
  POD_BATCH_QUEUE,
  POD_BATCH_UNQUEUE,
  POD_BATCH_PLAYED,
  POD_BATCH_UNPLAYED,
  POD_BATCH_DOWNLOAD,
  POD_BATCH_DELETE,
  POD_BATCH_FAVORITE,
  POD_BATCH_UNFAVORITE,
  POD_BATCH_INBOX_OUT,
} PodBatch;
void pod_action_batch          (GtkWidget *from, GPtrArray *episodes, PodBatch what);

/* a podcast removed, asked first ("Remove podcast?"), its downloads deleted */
void pod_action_remove_feed    (GtkWidget *from, gint64 feed_id);
/* every podcast asked for new episodes now (the user's: over mobile data too), with a snackbar when it is done */
void pod_action_refresh_all    (GtkWidget *from);

/* for the window: the dialogs the player and the downloads ask for (streaming and downloading over mobile data,
 * held back), and the snackbars they cause (a download failed, an episode cannot be played) */
void pod_actions_watch         (GtkWidget *window);

G_END_DECLS
