/* vg-notify: new messages as notifications (vg-notify.c). */
#pragma once

#include "vg-app.h"

G_BEGIN_DECLS

void vg_notify_init       (VgApp *app);
/* the chat came on screen: its notification goes */
void vg_notify_chat_shown (gint64 chat);
/* every one withdrawn (a log out) */
void vg_notify_clear      (void);

G_END_DECLS
