/* VgChatRow: one row of the chat list, drawn by itself (no child widgets), so that binding it to another chat while
 * the list scrolls is setting a few texts. It is Telegram's DialogCell in its two-line form: the avatar, the name with
 * its marks (secret, muted, locked), the time (in its pill when pinned) and the ticks of a message sent, the preview
 * (or who is typing), and the unread and mention badges. */
#pragma once

#include "vg-store.h"

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define VG_TYPE_CHAT_ROW (vg_chat_row_get_type ())
G_DECLARE_FINAL_TYPE (VgChatRow, vg_chat_row, VG, CHAT_ROW, GtkWidget)

/* the rows' height, dp: DialogCell's two-line 70 dp */
#define VG_CHAT_ROW_HEIGHT 70

GtkWidget *vg_chat_row_new      (void);
void       vg_chat_row_bind     (VgChatRow *self, VgChat *chat, int list);
/* a search's result: the chat with `message` in place of its last one */
void       vg_chat_row_bind_message (VgChatRow *self, VgChat *chat, VgMessage *message);
void       vg_chat_row_unbind   (VgChatRow *self);
VgChat    *vg_chat_row_get_chat (VgChatRow *self);
/* no chat: an empty row `height` dp tall, the room the list leaves under its header and over the tab bar (Telegram's
 * list paddings) */
void       vg_chat_row_bind_spacer (VgChatRow *self, int height);
/* the chat shown beside the list (a tablet), its row marked; 0: none */
void       vg_chat_row_set_current (gint64 chat_id);

/* The archive's row while it is hidden above the list (SharedConfig.archiveHidden) and pulled into view: `shown` dp
 * of it showing, its height then (< 0: an ordinary row again). Drawn as Telegram's PullForegroundDrawable over the
 * row's foot, the row under it bottom-anchored: "Swipe down for archive" and the arrow down; with `release` (past
 * SNAP_HEIGHT) "Release for archive", the arrow up and avatar_backgroundArchivedHidden grown from the arrow's circle;
 * `out` 0..1 the drawing fading as the row is let show. */
void       vg_chat_row_set_pull (VgChatRow *self, double shown, gboolean release, double out);

/* A swipe to the left on the row (SPEC A1 §4): the row `offset` px moved (<= 0), over what it does: `look`'s
 * colours, its Lottie (tg/lottie/ICON.json) playing once it shows, its label; past 0.45 of the width the other colour
 * grows from the icon. `look` NULL: the same as before */
typedef struct {
  const char *icon;           /* a Lottie's name: swipe_pin, chats_archive, ... */
  const char *label;
  int         back, reveal;   /* VgTgKey: the colour under the row, and the one that grows past the threshold */
} VgChatRowSwipe;
typedef void (*VgChatRowSettled) (VgChatRow *row, gpointer data);

void       vg_chat_row_set_swipe        (VgChatRow *self, double offset, const VgChatRowSwipe *look);
double     vg_chat_row_get_swipe        (VgChatRow *self);
gboolean   vg_chat_row_is_swiped_past   (VgChatRow *self);
/* the row goes to `to` (0: back; minus its width: out) in 200 ms, then `settled` */
void       vg_chat_row_settle_swipe     (VgChatRow *self, double to, VgChatRowSettled settled, gpointer data);

G_END_DECLS
