/* vg-viewer: a chat's photos and videos, full screen.
 *
 * A page over the window (on its page stack, as the settings are), dark, with the chat's name at the top and the
 * caption and the count ("3 of 12") at the bottom. A tap shows or hides them; a swipe sideways goes to the next or
 * the previous photo or video of the chat (an album's items are next to each other); a pinch or a double tap zooms,
 * and a drag moves the zoomed picture; a swipe down, the back arrow or Back closes it.
 *
 * A photo is shown at once from its tiny preview, then in full (its largest size, up to 2560 px a side, decoded off
 * the main thread). A video, a GIF or a round video message plays in it (VgPlayer): at once, streamed while it
 * downloads; with play and pause, the time, a seek bar that also shows how much is downloaded, and full screen. When
 * a photo or a video cannot be shown, the page says so; nothing in it can take the app down. */
#pragma once

#include "vg-model.h"

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* over the window `from` is in, at `messages[index]`: `messages` (VgMessage, the chat's photos and videos in its
 * order; a reference is kept) are what a swipe goes through; `title` is the chat's name */
void      vg_viewer_open        (GtkWidget *from, const char *title, GPtrArray *messages, guint index);
/* a message the viewer shows: a photo, a video, a GIF or a round video message */
gboolean  vg_viewer_can_show    (VgMessage *message);
/* VIBEGRAM_START's viewer steps, on the viewer open in `window`: next, prev, zoom, play, pause, seek:SECONDS,
 * fullscreen. FALSE when there is no viewer or the step is not one of these */
gboolean  vg_viewer_step        (GtkWidget *window, const char *what);
/* the viewer open in `window`, its state for the tests: the index shown, whether its picture is there (a photo's full
 * one, or a video's first frame), the player's state (VgPlayerState) or -1, and the player's position */
gboolean  vg_viewer_get_state   (GtkWidget *window, guint *index, gboolean *shown, int *player_state, double *position);

G_END_DECLS
