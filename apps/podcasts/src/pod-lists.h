/* pod-lists: the episode lists, as the original's.
 *
 *   the Queue tab       the queue in its order, "N episodes • T left" over it; reordered by dragging the handles (or
 *                       Move to top / bottom); locked against that; sorted once or kept sorted; cleared
 *   the Inbox tab       the new episodes, newest first; each removed from it by its menu, all at once from ⋮
 *   Episodes            every episode, with a filter (unplayed, in progress, played, downloaded, favorites...) and
 *                       sorts
 *   Downloads           the downloads running or failed first, then the downloaded ones with their size; deleted one
 *                       by one or selected
 *   Playback history    the latest played first; cleared from ⋮
 *   Favorites           the episodes starred
 *   the search          podcasts and episodes whose titles or notes have the words typed (the top bars' search)
 *
 * Every list: a tap opens the episode; a long press starts selection mode with that episode checked (⋮ "Select"
 * starts it too), whose bar acts on all those checked. The search's results have the episode's menu on a long press
 * instead. Each list follows the store as it changes, in place, keeping where it was scrolled to; it holds thousands
 * of episodes, its rows made only for what shows (a GtkListView). */
#pragma once

#include "pod-store.h"
#include "pod-window.h"

#include <gtk/gtk.h>

G_BEGIN_DECLS

GtkWidget *pod_queue_new     (void);
GtkWidget *pod_inbox_new     (void);
GtkWidget *pod_list_page_new (PodListKind kind);
/* Episodes with a filter of its own (PodFilter bits: Home's "in progress"), not the one Settings keeps */
GtkWidget *pod_list_page_new_filtered (PodListKind kind, guint filter);
/* the search page, `text` typed already (NULL: none yet) */
GtkWidget *pod_search_page_new (const char *text);
/* a podcast's cover, `size` wide, and its name under it in two lines at most; a tap opens the podcast. For rows
 * that scroll sideways (Home's, the search's) */
GtkWidget *pod_feed_card_new  (PodFeed *feed, int size);

G_END_DECLS
