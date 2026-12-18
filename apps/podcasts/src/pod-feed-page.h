/* pod-feed-page: a podcast's page, as the original's.
 *
 *   the page         its cover, title and author over the cover's picture blurred and darkened, the top bar clear
 *                    over it (the bar takes its fill and the title once the header has scrolled under it); a line
 *                    when the last refresh failed (Retry) and one when a filter is on (Clear); then its episodes,
 *                    filtered and sorted as chosen for it, a tap opening one and a long press starting selection
 *                    mode. Search within the podcast, the filter, refresh and ⋮ (sort, mark all played, empty the
 *                    inbox, copy the feed's address, the website, info, settings, rename, remove) in the top bar.
 *   the info page    its description, the feed's address (a tap copies it), its website, the links to support it
 *                    (Podcasting 2.0's podcast:funding), what was played of it, its language, and the last refresh
 *                    with its error
 *   its settings     keep updated, new episodes to the inbox, auto download and auto delete (the app's setting,
 *                    always or never), its playback speed, the seconds skipped at an episode's start and end, and its
 *                    name, kept with pod_store_save_feed_settings */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

GtkWidget *pod_feed_page_new          (gint64 feed_id);
GtkWidget *pod_feed_info_page_new     (gint64 feed_id);
GtkWidget *pod_feed_settings_page_new (gint64 feed_id);

G_END_DECLS
