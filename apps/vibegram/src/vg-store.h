/* VgStore: what the account looks like now, on the main thread, kept up to date from TDLib's updates.
 *
 *   VgChat      a chat: its title, photo, last message, unread counts, its place in each chat list. Emits "changed"
 *               when any of that changes (a row showing it draws again).
 *   VgChatList  one chat list (the main one, the archive, a folder) as a GListModel of VgChat, in TDLib's order:
 *               pinned first, then by the last message. A chat moves within it as its order changes: one
 *               items-changed of a removal and one of an insertion, wherever they are.
 *   VgStore     the chats, users, groups, files and folders, the authorization state and the options. Its signals
 *               pass on the message updates to whatever shows the chat (vg-chat-page.c). */
#pragma once

#include "vg-model.h"
#include "vg-td.h"

#include <gio/gio.h>

G_BEGIN_DECLS

#define VG_TYPE_CHAT (vg_chat_get_type ())
G_DECLARE_FINAL_TYPE (VgChat, vg_chat, VG, CHAT, GObject)

struct _VgChat {
  GObject     parent;

  gint64      id;
  VgChatKind  kind;
  gint64      type_id;
  char       *title;
  VgFileInfo  photo;
  GBytes     *photo_mini;
  VgMessage  *last_message;
  GArray     *positions;      /* VgPosition */
  int         unread_count, unread_mentions;
  gint64      last_read_inbox, last_read_outbox;
  gboolean    marked_unread;
  int         mute_for;
  gboolean    default_mute;
  JsonObject *notify;         /* its chatNotificationSettings as TDLib gave them, or NULL */
  gboolean    perm_send;      /* its permissions let members write */
  gboolean    can_send;       /* the user may write in it: perm_send and their own status in the group */

  /* someone typing (or recording) in it, and until when (monotonic µs) */
  gint64      action_sender;
  char       *action;
  gint64      action_until;

  /* the rows' cache: what the time and the preview say, made again when the last message changes */
  char       *time_text;
  char       *preview_text;
  gint64      time_text_day;
};

/* the chat's position in `list`, or NULL when it is not in it */
const VgPosition *vg_chat_get_position (VgChat *chat, int list);
gboolean          vg_chat_is_muted     (VgChat *chat);
/* a setChatNotificationSettings that mutes the chat or unmutes it, and keeps the rest of its settings (a sound or a
 * preview chosen on another device) */
JsonObject       *vg_chat_mute_request (VgChat *chat, gboolean mute);

#define VG_TYPE_CHAT_LIST (vg_chat_list_get_type ())
G_DECLARE_FINAL_TYPE (VgChatList, vg_chat_list, VG, CHAT_LIST, GObject)

int         vg_chat_list_get_list (VgChatList *self);
/* the chat's index, or -1 */
int         vg_chat_list_find     (VgChatList *self, VgChat *chat);
/* whether TDLib has given every chat of the list (loadChats answered 404) */
gboolean    vg_chat_list_is_complete (VgChatList *self);

#define VG_TYPE_STORE (vg_store_get_type ())
G_DECLARE_FINAL_TYPE (VgStore, vg_store, VG, STORE, GObject)

typedef struct {
  int   id;
  char *name;
} VgFolder;

VgStore     *vg_store_new              (VgTd *td);
/* everything forgotten, for the next account (after a log out): the lists made before are not the store's any more */
void         vg_store_reset            (VgStore *self);
VgTd        *vg_store_get_td           (VgStore *self);
/* an update or answer TDLib gave, as the store takes them from its client (the tests give their own) */
void         vg_store_handle_event     (VgStore *self, VgEvent *event);

/* the authorization state: TDLib's type ("authorizationStateReady"), and its JSON */
const char  *vg_store_get_auth         (VgStore *self);
JsonObject  *vg_store_get_auth_json    (VgStore *self);
gint64       vg_store_get_my_id        (VgStore *self);
const char  *vg_store_get_connection   (VgStore *self);

VgChat      *vg_store_get_chat         (VgStore *self, gint64 id);
/* the list's model, made on first use; loads its first chats from TDLib */
VgChatList  *vg_store_get_list         (VgStore *self, int list);
/* asks TDLib for more of the list's chats (a page of them) */
void         vg_store_load_more        (VgStore *self, int list);
/* the folders, in order (VgFolder) */
GArray      *vg_store_get_folders      (VgStore *self);
/* where All Chats goes among them (main_chat_list_position: 0, first, but for Premium accounts that moved it) */
int          vg_store_get_main_position (VgStore *self);
/* a list's unread count, as TDLib keeps it: of messages or of chats, in chats not muted only or in all */
guint        vg_store_get_unread       (VgStore *self, int list, gboolean chats, gboolean unmuted);

const VgUserData *vg_store_get_user    (VgStore *self, gint64 id);
/* a user's name to show: first and last name, or "Deleted account" */
char        *vg_store_user_name        (VgStore *self, gint64 id);
/* the sender of a message: a user's first name, or a chat's title */
char        *vg_store_sender_name      (VgStore *self, VgMessage *message, gboolean full);
/* a group's or a channel's member count, or -1 */
int          vg_store_member_count     (VgStore *self, VgChat *chat);

const VgFileInfo *vg_store_get_file    (VgStore *self, int id);
/* a file of a message or a chat as it is now: the store's newer copy if it has one */
void         vg_store_update_file      (VgStore *self, VgFileInfo *file);

/* TDLib's list of downloads (vg-files.h): whether the file is in it, and `paused` whether it is paused there */
gboolean     vg_store_get_download     (VgStore *self, int file_id, gboolean *paused);
/* the list as searchFileDownloads tells it: the file in it (`listed`) or not, paused or not */
void         vg_store_set_download     (VgStore *self, int file_id, gboolean listed, gboolean paused);
/* the scope's mute time for a chat of this kind */
int          vg_store_scope_mute       (VgStore *self, VgChatKind kind);

/* Signals:
 *   "auth-changed" ()                                the authorization state
 *   "connection-changed" ()
 *   "folders-changed" ()
 *   "chat-changed" (VgChat *)                        anything of a chat's (its own "changed" too)
 *   "user-changed" (gint64 id)
 *   "file-changed" (int id)                          downloaded more, or done; or its place in the list of downloads
 *   "new-message" (VgMessage *)                      sent or received
 *   "message-sent" (VgMessage *, gint64 old_id)      a message sent has its server id (or failed)
 *   "message-content" (gint64 chat, gint64 id, VgMessage *with_new_content)
 *   "message-edited" (gint64 chat, gint64 id, gint64 edit_date)
 *   "messages-deleted" (gint64 chat, GArray *ids, gboolean permanent)
 *   "chat-read" (VgChat *)                           its unread count changed */

G_END_DECLS
