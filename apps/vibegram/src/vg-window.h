/* vg-window: VibeGram's window (vg-window.c). */
#pragma once

#include "vg-frames.h"

#include <gtk/gtk.h>

G_BEGIN_DECLS

GtkWidget *vg_window_new       (void);
/* a chat opened in it (a notification's) */
void       vg_window_show_chat (GtkWidget *window, gint64 chat_id);
/* one of VIBEGRAM_START's steps: 1 done, 0 not yet (asked again a little later), -1 under way (`done` is called) */
int        vg_window_step      (GtkWidget *window, const char *step, VgFramesDone done, gpointer data);

G_END_DECLS
