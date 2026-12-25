/* vg-window: VibeGram's window (vg-window.c). */
#pragma once

#include "vg-frames.h"

#include <gtk/gtk.h>

G_BEGIN_DECLS

GtkWidget *vg_window_new       (void);
/* a chat opened in it (a notification's) */
void       vg_window_show_chat (GtkWidget *window, gint64 chat_id);
/* the page on top of all, and the chat page open in it, or NULL (the tests) */
GtkWidget *vg_window_get_top_page (GtkWidget *window);
/* the chat list's page on top in its pane (the main one, or the archive) */
GtkWidget *vg_window_get_list_page (GtkWidget *window);
GtkWidget *vg_window_get_chat_page (GtkWidget *window);
/* one of VIBEGRAM_START's steps: 1 done, 0 not yet (asked again a little later), -1 under way (`done` is called) */
int        vg_window_step      (GtkWidget *window, const char *step, VgFramesDone done, gpointer data);

G_END_DECLS
