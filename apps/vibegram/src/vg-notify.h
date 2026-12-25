/* vg-notify: new messages as notifications (vg-notify.c). */
#pragma once

#include "vg-app.h"

G_BEGIN_DECLS

void vg_notify_init       (VgApp *app);
/* the chat came on screen: its notification goes */
void vg_notify_chat_shown (gint64 chat);
/* every one withdrawn (a log out) */
void vg_notify_clear      (void);
/* a call that came was not answered here (src/call): "Missed Call", its tap opening the caller's chat */
void vg_notify_missed_call (gint64 user, gboolean video);

G_END_DECLS
