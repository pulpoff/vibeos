/* VgHistory: VibeGram's own record of messages, so that a message deleted by its sender, or edited, can still be read
 * here. It is a SQLite file in the app's data folder (history.sqlite), on this device only: nothing in it is ever
 * sent anywhere.
 *
 * TDLib forgets a deleted message, and keeps only the newest text of an edited one. So every message the app is told
 * about (received, sent, loaded with a chat's history) is noted as it comes, on TDLib's thread (vg_history_hook):
 * its sender, date, kind and text. When TDLib then says a message was deleted for good, the note becomes a kept
 * message (when "Keep deleted messages" is on); when a message's text changes, the text it had is kept as an earlier
 * version (when "Keep edit history" is on). Notes of messages are dropped after VG_HISTORY_DAYS days; kept messages
 * and earlier versions stay until the user clears them. */
#pragma once

#include "vg-model.h"

G_BEGIN_DECLS

#define VG_HISTORY_DAYS 60

typedef struct _VgHistory VgHistory;

typedef struct {
  char  *text;
  gint64 time;                /* when it was replaced (the edit's date, or when it was seen) */
} VgEdit;

VgHistory *vg_history_open          (const char *path, GError **error);
void       vg_history_close         (VgHistory *self);
/* what is kept from now on (any thread) */
void       vg_history_set_keep      (VgHistory *self, gboolean deleted, gboolean edits);
/* TDLib's events, on its thread (vg_td_set_thread_hook): the notes made, and what deletions and edits keep */
void       vg_history_hook          (VgEvent *event, gpointer history);

/* The rest may be called from any thread, and does disk work: call it from a worker (vg_history_load_async). */

/* the messages of `chat` kept after their deletion with ids in [from, to] (0: no bound), as VgMessages marked
 * deleted */
GPtrArray *vg_history_deleted_in    (VgHistory *self, gint64 chat, gint64 from, gint64 to);
/* how many earlier versions each of `ids` has: id -> count (only those with some) */
GHashTable *vg_history_edit_counts  (VgHistory *self, gint64 chat, const gint64 *ids, guint n);
/* a message's earlier texts, newest first (VgEdit, freed with the array) */
GArray    *vg_history_edits         (VgHistory *self, gint64 chat, gint64 id);
/* how many messages are kept, in all */
guint      vg_history_count_deleted (VgHistory *self);
/* forgets every kept message and earlier version */
void       vg_history_clear         (VgHistory *self);
/* drops the notes of messages older than VG_HISTORY_DAYS */
void       vg_history_prune         (VgHistory *self);

/* both lookups for a page of history, on a worker thread: `deleted` and `edits` as above */
typedef void (*VgHistoryLoaded) (GPtrArray *deleted, GHashTable *edits, gpointer data);
void       vg_history_load_async    (VgHistory *self, gint64 chat, gint64 from, gint64 to, GArray *ids,
                                     GObject *owner, VgHistoryLoaded done);

G_END_DECLS
