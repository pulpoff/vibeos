/* pod-home: the Home tab, as the original's: what to carry on with (episodes in progress), the inbox's newest, a
 * surprise (unplayed episodes picked at random, shuffled again on a tap), the classics (the podcasts played most) and
 * the latest downloads, each a section with a "more" link to its list; with no subscriptions, a welcome that leads to
 * Add podcast. Its top bar has the title, search and ⋮ (refresh, Settings for the sections). */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

GtkWidget *pod_home_new (void);

G_END_DECLS
