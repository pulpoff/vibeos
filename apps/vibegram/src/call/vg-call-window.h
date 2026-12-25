/* VgCallWindow: the screen of a VibeGram call, laid out as Telegram Android's (VoIPFragment; the design spec's A5 §C),
 * a window of its own (as the Phone's in-call screen is), so that it alone may show over the lock screen: its app id is
 * vibeos.VibeGram.Call, whose desktop file says so (whenlocked.js). It shows the call and nothing of the chats: the
 * other side's name and picture, the call's state, its key's emojis, the pictures of a video call, and the buttons.
 *
 * A call that comes: Accept (left) and Decline (right), and for a video call Speaker, Video and Mute under them. A call
 * under way: Speaker (Flip in a video call, the speaker moving to the top right), Video, Mute and End Call. Back, at
 * the top left, closes the emojis' panel, or hides the window while the call goes on. An ended call shows why for a
 * moment; then the window closes (vg-call-ui.c). */
#pragma once

#include <gtk/gtk.h>

#include "vg-call-manager.h"

G_BEGIN_DECLS

#define VG_TYPE_CALL_WINDOW (vg_call_window_get_type ())
G_DECLARE_FINAL_TYPE (VgCallWindow, vg_call_window, VG, CALL_WINDOW, GtkWindow)

#define VG_CALL_APP_ID "vibeos.VibeGram.Call"

/* `name` the other side's, `first_name` its first name (in "%s's microphone is off"); `avatar` its picture (a widget,
 * taken), or NULL for its initials. A NULL `first_name` keeps the name out of the texts (a chat behind a PIN) */
GtkWidget *vg_call_window_new (VgCallManager *manager, const char *name, const char *first_name, GtkWidget *avatar);
/* the user ended the call here (no end tone then) */
gboolean   vg_call_window_hung_up_here (VgCallWindow *self);

G_END_DECLS
