/* pod-episode-page: an episode's page, as the original's: its cover beside the podcast's name and its title, a line
 * with its date, length and size, the buttons (play, stream or pause; download, cancel or delete; the queue), how far
 * it was heard, and its show notes, whose times ("12:34") play it from there and whose links open in the browser;
 * then its chapters (a tap plays from one) and its transcript and the podcast's support links. It follows the
 * episode, its download and the player as they change. Its other actions are in ⋮: mark played or unplayed, the
 * queue, favorite, out of the inbox, delete the download, copy its address, its web page, the podcast. */
#pragma once

#include "pod-store.h"

#include <gtk/gtk.h>

G_BEGIN_DECLS

GtkWidget *pod_episode_page_new (PodEpisode *episode);

G_END_DECLS
