/* VgMessageList: the messages of one chat that are loaded, oldest first, as a GListModel of VgMessage and a
 * GtkSectionModel of days: each day's messages are a section, whose header (the day's pill) the chat's list view
 * draws over them.
 *
 * Messages come in batches (a page of history, older or newer; a new one) and are merged by id: one items-changed for
 * each run of them that lands together, so that a page of older history put on top is one change, and the list view
 * keeps its place. Each message knows whether it starts or ends a run from one sender (series_first, series_last),
 * and those of its neighbours that change with a merge emit "changed". */
#pragma once

#include "vg-model.h"

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define VG_TYPE_MESSAGE_LIST (vg_message_list_get_type ())
G_DECLARE_FINAL_TYPE (VgMessageList, vg_message_list, VG, MESSAGE_LIST, GObject)

VgMessageList *vg_message_list_new        (gint64 chat_id);
gint64         vg_message_list_get_chat   (VgMessageList *self);
guint          vg_message_list_length     (VgMessageList *self);
/* the message at `index`, not a new reference */
VgMessage     *vg_message_list_get        (VgMessageList *self, guint index);
/* the index of the message `id`, or -1 */
int            vg_message_list_find       (VgMessageList *self, gint64 id);
/* the index of the first message whose id is at least `id` (the length when none) */
guint          vg_message_list_lower      (VgMessageList *self, gint64 id);
VgMessage     *vg_message_list_lookup     (VgMessageList *self, gint64 id);
gint64         vg_message_list_first_id   (VgMessageList *self);
gint64         vg_message_list_last_id    (VgMessageList *self);
/* merges `messages` (VgMessage, any order): new ones in, the same id again replaces the one there. Returns how many
 * were new */
guint          vg_message_list_add        (VgMessageList *self, GPtrArray *messages);
void           vg_message_list_add_one    (VgMessageList *self, VgMessage *message);
/* takes these out */
void           vg_message_list_remove     (VgMessageList *self, const gint64 *ids, guint n);
/* everything out */
void           vg_message_list_clear      (VgMessageList *self);

G_END_DECLS
