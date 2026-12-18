/* pod-add: Add podcast and what it leads to, as the original's: a search field, then a grid of Apple Podcasts' top
 * podcasts of the user's country ("Suggestions from Apple Podcasts", with Discover for the whole chart and its
 * country), then rows: Add podcast by its address, Search Apple Podcasts, Search fyyd, Search gpodder.net, and
 * Import podcast list (OPML). The search lists the directories' answers together, each podcast once; a result, a
 * cover or an address opens the feed's preview (its cover blurred behind its title and author, its description and
 * its first episodes) with Subscribe, which becomes Open podcast once subscribed.
 *
 * Steps (pod-window.h) on Add podcast: "search:TEXT", "preview:URL", "url" (the address dialog), "discover",
 * "opml:PATH" (a podcast list's import, without the file chooser). */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

GtkWidget *pod_add_page_new     (void);
/* the preview of the feed at `url` (`title` and `image` from a search result, shown while it loads; may be NULL) */
GtkWidget *pod_preview_page_new (const char *url, const char *title, const char *image);
/* the directories searched for `text` */
GtkWidget *pod_add_search_new   (const char *text);
/* a podcast list (OPML) chosen, then its podcasts listed to import (Add podcast's and Settings' Import) */
void       pod_add_import_opml  (GtkWidget *from);

G_END_DECLS
