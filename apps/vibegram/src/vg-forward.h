/* vg-forward: a message forwarded to another chat, picked in a sheet of the chats the account can write in, searched
 * by their names (forwardMessages: a forward, with its origin, not a copy). */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* the sheet over `from`'s window, for the message `message_id` of `chat_id` */
void     vg_forward_open (GtkWidget *from, gint64 chat_id, gint64 message_id);
/* the tests': search:TEXT, or chat:ID (that chat picked, as a tap on its row), on the sheet open; FALSE without one */
gboolean vg_forward_step (GtkWidget *window, const char *what);
/* how many chats the open sheet lists (-1 without one) */
int      vg_forward_count (GtkWidget *window);

G_END_DECLS
