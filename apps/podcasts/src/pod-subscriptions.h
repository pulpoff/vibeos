/* pod-subscriptions: the Subscriptions tab, as the original's: the podcasts in a grid of covers (the columns
 * vibeos.Podcasts subscriptions-columns says on a phone, more as the window widens, the tiles keeping their size) or
 * in a list, each with its count (new, unplayed or downloaded episodes, as chosen) and sorted as chosen; a tap opens
 * the podcast, a long press its menu (select, mark all played, remove all from the inbox, refresh, its settings,
 * remove it), and selection mode acts on several. The "+" button adds a podcast; search, refresh and the view's
 * choices (sort, grid or list, columns, titles, the counter) are in the top bar. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

GtkWidget *pod_subscriptions_new (void);

/* A dialog of choices (a sort, a counter) titled `title`, a radio mark at `selected`'s (G_MAXUINT: none): a tap on
 * one closes it and `chosen` gets its index. The podcast's page asks its sort the same way. */
typedef void (*PodChosen) (GtkWidget *from, guint index, gpointer data);
void       pod_choose            (GtkWidget *from, const char *title, const char *const *labels, guint selected,
                                  PodChosen chosen, gpointer data);

G_END_DECLS
