/* VgChatRow: one row of the chat list, drawn by itself (no child widgets), so that binding it to another chat while
 * the list scrolls is setting a few texts: the avatar, the title with its marks (muted, locked), the time and the
 * ticks of a message sent, the preview (or who is typing), and the unread, mention and pinned badges. */
#pragma once

#include "vg-store.h"

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define VG_TYPE_CHAT_ROW (vg_chat_row_get_type ())
G_DECLARE_FINAL_TYPE (VgChatRow, vg_chat_row, VG, CHAT_ROW, GtkWidget)

/* the rows' height, dp */
#define VG_CHAT_ROW_HEIGHT 72

GtkWidget *vg_chat_row_new      (void);
void       vg_chat_row_bind     (VgChatRow *self, VgChat *chat, int list);
/* a search's result: the chat with `message` in place of its last one */
void       vg_chat_row_bind_message (VgChatRow *self, VgChat *chat, VgMessage *message);
void       vg_chat_row_unbind   (VgChatRow *self);
VgChat    *vg_chat_row_get_chat (VgChatRow *self);
/* the chat shown beside the list (a tablet), its row marked; 0: none */
void       vg_chat_row_set_current (gint64 chat_id);

G_END_DECLS
