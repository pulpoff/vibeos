/* vg-call-ui: VibeGram's calls on screen (the manager: vg-calls.h).
 *
 * A call placed opens the call window (vg-call-window.h). A call that comes rings (vg-call-ringer.h) and shows its
 * window as the Phone shows its calls: with the phone asleep or locked the shell turns the screen on for it, over
 * the lock screen (LaunchFullScreen, vibeos.VibeGram.Call's desktop file); with the phone in use a notification
 * with Decline and Answer comes instead, and its tap opens the window. A window closed while its call goes on
 * leaves a notification that brings it back. A missed call is a notification (vg-notify.h).
 *
 * The app's actions: app.show-call (the call window again; vibeos-vibegram --show-call, the desktop file's), and
 * app.call-answer, app.call-decline, app.call-hang-up (the notifications' buttons). */
#pragma once

#include <gtk/gtk.h>

#include "vg-store.h"

G_BEGIN_DECLS

/* the actions and the manager's signals; after vg_calls_init */
void       vg_call_ui_init        (GtkApplication *app);
/* places a call to `user_id`, from the chat header (`from`: where a refusal is told) */
void       vg_call_ui_call        (GtkWidget *from, gint64 user_id, gboolean video);
/* whether `chat` can be called: a private chat with someone, not a bot, not oneself, with calls possible here */
gboolean   vg_call_ui_can_call    (VgChat *chat);
/* whether this device can make calls (GStreamer's WebRTC parts are installed): when not, the Call buttons are shown
 * dimmed, and a tap says why (vg_call_media_unavailable_note) */
gboolean   vg_call_ui_available   (void);
/* the chat header's Call button, or NULL for a chat that cannot be called */
GtkWidget *vg_call_ui_chat_button (VgChat *chat);

G_END_DECLS
