/* pod-settings-ui: Settings, as the original's, on VibeOS's settings pages (vibeos-settings-page.h): User interface
 * (the subscriptions' view and order, Home's sections), Playback (skip times, the headset's buttons, speeds,
 * continuous playback, smart mark as played, where episodes join the queue, pausing for calls), Downloads (refresh,
 * mobile data, automatic download and delete, keeping favorites, the episodes' folder and space), Import and export
 * (OPML), and About.
 *
 * Steps (pod-window.h): "page:interface|playback|downloads|import" opens that page. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

GtkWidget *pod_settings_page_new (void);

G_END_DECLS
