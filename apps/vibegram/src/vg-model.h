/* vg-model: what VibeGram knows of TDLib's objects, made from their JSON on TDLib's thread (vg-td.c), so that the
 * main thread only puts them in place.
 *
 *   VgMessage   one message: who sent it and when, its text with entities, the media it has (the file ids and sizes
 *               to show it), the message it replies to and where it was forwarded from. A GObject: the items of a
 *               chat's message list (vg-message-list.h). Made on TDLib's thread, then only touched on the main one.
 *   VgFileInfo  a file of TDLib's: its id, where it is on disk and whether it is all there
 *   VgChatData  a chat as updateNewChat gives it
 *   VgUserData  a user as updateUser gives it
 *   VgEvent     one update or answer, with whichever of these it carries */
#pragma once

#include "vg-json.h"

#include <glib-object.h>

G_BEGIN_DECLS

typedef struct {
  int      id;                /* 0: none */
  gint64   size;
  char    *path;              /* local path, "" until downloading started */
  gboolean complete;
  gint64   downloaded;
  /* a download that streams (a video played as it comes): where TDLib downloads from now, and how much of the file
   * from there it has, in one piece; whether it is downloading */
  gint64   download_offset;
  gint64   prefix;
  gboolean active;
  /* a file sent from the device: how much of it TDLib has uploaded, whether it is uploading, and whether all is */
  gint64   uploaded;
  gboolean uploading, upload_done;
} VgFileInfo;

void vg_file_info_init_from_json (VgFileInfo *file, JsonObject *object);
void vg_file_info_clear          (VgFileInfo *file);
void vg_file_info_copy           (VgFileInfo *to, const VgFileInfo *from);

typedef enum {
  VG_CONTENT_TEXT,
  VG_CONTENT_PHOTO,
  VG_CONTENT_VIDEO,
  VG_CONTENT_ANIMATION,
  VG_CONTENT_STICKER,
  VG_CONTENT_VOICE,
  VG_CONTENT_VIDEO_NOTE,
  VG_CONTENT_AUDIO,
  VG_CONTENT_DOCUMENT,
  VG_CONTENT_LOCATION,
  VG_CONTENT_CONTACT,
  VG_CONTENT_POLL,
  VG_CONTENT_CALL,
  VG_CONTENT_SERVICE,         /* a line in the middle of the chat: someone joined, the title changed */
  VG_CONTENT_UNSUPPORTED,
  /* after the others: vg-history keeps the kinds by number */
  VG_CONTENT_EMOJI,           /* an emoji alone that Telegram animates (messageAnimatedEmoji): text the emoji, file
                               * its sticker (none when TDLib has no animation for it) */
} VgContentKind;

typedef enum {
  VG_SERVICE_NONE,
  VG_SERVICE_CREATED,         /* the group was made (service_text: its title) */
  VG_SERVICE_ADDED,           /* service_users joined, added by the sender */
  VG_SERVICE_JOINED,          /* the sender joined (by a link or a request) */
  VG_SERVICE_LEFT,            /* service_users[0] left or was removed */
  VG_SERVICE_TITLE,           /* the title is now service_text */
  VG_SERVICE_PHOTO,           /* a new photo */
  VG_SERVICE_PHOTO_REMOVED,
  VG_SERVICE_PINNED,          /* the sender pinned a message */
  VG_SERVICE_SCREENSHOT,
  VG_SERVICE_REGISTERED,      /* the contact joined */
  VG_SERVICE_OTHER,           /* service_text says it */
} VgServiceKind;

typedef enum {
  VG_ORIGIN_NONE,
  VG_ORIGIN_USER,             /* origin_id: a user */
  VG_ORIGIN_HIDDEN,           /* origin_name */
  VG_ORIGIN_CHAT,             /* origin_id: a chat (a channel, a group's anonymous admin) */
} VgOriginKind;

#define VG_TYPE_MESSAGE (vg_message_get_type ())
G_DECLARE_FINAL_TYPE (VgMessage, vg_message, VG, MESSAGE, GObject)

struct _VgMessage {
  GObject       parent;

  gint64        id, chat_id;
  gint64        sender_id;          /* a user, or a chat when sender_is_chat */
  gboolean      sender_is_chat;
  gint64        date, edit_date;
  gboolean      outgoing, channel_post, pending, failed;
  /* meant to go: self-destructing (a timer, or once viewed) or deleted by the chat's auto-delete timer. The device
   * never keeps it (vg-history.c): not when it is deleted, nor its earlier texts */
  gboolean      ephemeral;
  char         *send_error;         /* a failed message's reason, as TDLib gives it (NULL: none) */
  char         *author_signature;

  gint64        reply_to_id;        /* the message replied to, in this chat or reply_chat_id; 0: none */
  gint64        reply_chat_id;      /* the chat the replied message is in, when not this one; else 0 */

  VgOriginKind  origin;
  gint64        origin_id;
  char         *origin_name;

  VgContentKind kind;
  VgText        text;               /* the text, or the media's caption */
  VgFileInfo    file;               /* the photo of the size to show, the sticker, the voice note, the document */
  VgFileInfo    thumb;              /* a video's, an animation's, a document's or an animated sticker's still */
  VgFileInfo    full;               /* a photo's largest size, for the full-screen viewer */
  VgFileInfo    preview;            /* a photo's small size (320 px at most), shown when it does not download by itself */
  GBytes       *minithumb;          /* a tiny JPEG, shown blurred until the picture is there */
  int           width, height;      /* the media's size (a photo's largest) */
  int           duration;           /* seconds */
  guint8       *waveform;           /* a voice note's: 0..31 each */
  guint         n_waveform;
  char         *file_name, *mime_type;
  char         *emoji;              /* a sticker's, an animated emoji's */
  gboolean      sticker_animated;   /* TGS or WebM: the still for now (an animated emoji's TGS plays) */
  gboolean      listened;           /* a voice note heard (or a video note seen); a call's is_video */
  gboolean      streamable;         /* a video TDLib says can be played as it downloads (supports_streaming) */
  gint64        album_id;           /* the album (media_album_id) it is one of, or 0 */

  VgServiceKind service;
  char         *service_text;
  gint64       *service_users;
  guint         n_service_users;

  /* VibeGram's own: kept by vg-history after TDLib deleted it, or edited (how many earlier texts are kept) */
  gboolean      deleted;
  guint         n_edits;

  /* the main thread's: the layout of the bubble's text at a width (vg-bubble.c) and its size */
  gpointer      layout;
  int           layout_width;
  guint         layout_text;        /* VgApp's text_layouts it was made for: the text's size and font then */
  char         *time_text;
  gint          day;                /* vg_message_day's, once asked */
  /* the first and the last of a run of messages from one sender (vg-message-list.c sets them) */
  gboolean      series_first, series_last;
};

/* `object` a TDLib message */
VgMessage  *vg_message_new_from_json (JsonObject *object);
/* replaces the content with a new one (updateMessageContent's): `object` a MessageContent */
void        vg_message_set_content   (VgMessage *self, JsonObject *content);
/* `from`'s content (kind, text, media) moved into `self` (updateMessageContent's), on the main thread */
void        vg_message_take_content  (VgMessage *self, VgMessage *from);
/* the layout cache dropped (the text or the width changed) */
void        vg_message_invalidate    (VgMessage *self);
/* emits "changed": what the message shows changed (its content, its marks, its place in a run), on the main thread */
void        vg_message_changed       (VgMessage *self);
/* a message with media that shows as a picture (a photo, a video's still, a sticker) */
gboolean    vg_message_is_visual     (VgMessage *self);
/* the GLib day (days since 0001-01-01, local time) the message was sent on */
gint        vg_message_day           (VgMessage *self);

/* ---- chats and users ---- */

typedef enum {
  VG_CHAT_PRIVATE,
  VG_CHAT_GROUP,              /* a basic group */
  VG_CHAT_SUPERGROUP,
  VG_CHAT_CHANNEL,
  VG_CHAT_SECRET,
} VgChatKind;

/* a chat list: the main one, the archive or a folder (its id) */
typedef struct {
  int    list;                /* VG_LIST_MAIN, VG_LIST_ARCHIVE or a folder's id (> 0) */
  gint64 order;               /* 0: not in the list */
  gboolean pinned;
} VgPosition;

#define VG_LIST_MAIN    0
#define VG_LIST_ARCHIVE -1

typedef struct {
  gint64      id;
  VgChatKind  kind;
  gint64      type_id;        /* the user, the basic group or the supergroup */
  char       *title;
  VgFileInfo  photo;          /* small */
  GBytes     *photo_mini;
  VgMessage  *last_message;
  VgPosition *positions;
  guint       n_positions;
  int         unread_count, unread_mentions;
  gint64      last_read_inbox, last_read_outbox;
  gboolean    marked_unread;
  int         mute_for;       /* seconds, from its notification settings */
  gboolean    default_mute;   /* the scope's mute_for applies */
  JsonObject *notify;         /* its chatNotificationSettings, whole */
  gboolean    can_send;       /* its permissions let members write (the user's own status in a group is the group's) */
} VgChatData;

void vg_chat_data_free (VgChatData *chat);
/* `object` a chatPosition; FALSE when its list is one VibeGram does not show */
gboolean vg_position_from_json (VgPosition *position, JsonObject *object);
/* "chatListMain", "chatListArchive", "chatListFolder" as VG_LIST_* or a folder's id; -2 for none */
int      vg_list_from_json     (JsonObject *chat_list);

typedef enum {
  VG_STATUS_NONE,
  VG_STATUS_ONLINE,
  VG_STATUS_OFFLINE,          /* was_online */
  VG_STATUS_RECENTLY,
  VG_STATUS_LAST_WEEK,
  VG_STATUS_LAST_MONTH,
} VgStatusKind;

typedef struct {
  gint64       id;
  char        *first_name, *last_name, *username, *phone;
  VgFileInfo   photo;
  GBytes      *photo_mini;
  VgStatusKind status;
  gint64       status_time;   /* online: until; offline: when last seen */
  gboolean     bot, deleted;
  gboolean     premium;       /* Telegram Premium: larger files */
  gboolean     contact;       /* is_contact: in the account's contacts */
} VgUserData;

void vg_user_data_free (VgUserData *user);
void vg_user_status_from_json (JsonObject *status, VgStatusKind *kind, gint64 *time);

/* ---- events ---- */

typedef enum {
  VG_EVENT_OTHER,             /* json only */
  VG_EVENT_AUTH,              /* auth: the state's type; json the state */
  VG_EVENT_OPTION,            /* name, value in json */
  VG_EVENT_NEW_CHAT,          /* chat */
  VG_EVENT_CHAT_TITLE,        /* chat_id, text */
  VG_EVENT_CHAT_PHOTO,        /* chat_id, file, bytes */
  VG_EVENT_CHAT_LAST_MESSAGE, /* chat_id, message (or NULL), positions */
  VG_EVENT_CHAT_POSITION,     /* chat_id, positions[0] */
  VG_EVENT_CHAT_DRAFT,        /* chat_id, positions (a draft changed, and with it maybe the chat's place) */
  VG_EVENT_CHAT_READ_INBOX,   /* chat_id, id (last read), count (unread) */
  VG_EVENT_CHAT_READ_OUTBOX,  /* chat_id, id */
  VG_EVENT_CHAT_MENTIONS,     /* chat_id, count */
  VG_EVENT_CHAT_MARKED_UNREAD,/* chat_id, flag */
  VG_EVENT_CHAT_NOTIFY,       /* chat_id, count (mute_for), flag (use the default); the settings in json */
  VG_EVENT_SCOPE_NOTIFY,      /* text (the scope), count (mute_for) */
  VG_EVENT_CHAT_ACTION,       /* chat_id, sender id in id, text (the action's type) */
  VG_EVENT_USER,              /* user */
  VG_EVENT_USER_STATUS,       /* id, status, time */
  VG_EVENT_GROUP,             /* id, count (members), flag (a basic group), send (the user's status lets them write: 1,
                               * 0, or -1 as the chat's permissions say) */
  VG_EVENT_CHAT_PERMISSIONS,  /* chat_id, flag (members may write) */
  VG_EVENT_NEW_MESSAGE,       /* message */
  VG_EVENT_MESSAGE_SENT,      /* message, id (the old id), flag (failed), text (the failure's reason) */
  VG_EVENT_MESSAGE_CONTENT,   /* chat_id, id, message (a new one with the content in it) */
  VG_EVENT_MESSAGE_EDITED,    /* chat_id, id, time (edit_date) */
  VG_EVENT_MESSAGES_DELETED,  /* chat_id, ids, flag (permanent: not just out of the cache) */
  VG_EVENT_FILE,              /* file */
  VG_EVENT_FOLDERS,           /* folders (ids), folder_names, count (the main list's place among them) */
  VG_EVENT_DOWNLOAD,          /* a file in TDLib's list of downloads: id (the file), count (1 in the list, 0 taken out
                               * of it), flag (paused), time (when it was done, 0 not yet) */
  VG_EVENT_CONNECTION,        /* text: the state's type */
  VG_EVENT_UNREAD,            /* a list's unread count: chat_id (the list), flag (chats, else messages), count (in
                                 chats not muted), time (all) */
  VG_EVENT_ANSWER,            /* an answer to a request: extra; messages for "messages"/"foundMessages", ids for
                                 "chats", error_code/text for "error", json the whole */
} VgEventKind;

typedef struct {
  VgEventKind  kind;
  JsonNode    *json;          /* the whole object, for what is not taken out */
  const char  *type;          /* its "@type", in json */
  gint64       extra;         /* the request's number for an answer, else 0 */

  gint64       chat_id, id, time;
  int          count;
  gboolean     flag;
  char        *text;
  char        *auth;
  VgStatusKind status;
  int          send;
  int          error_code;

  VgChatData  *chat;
  VgUserData  *user;
  VgMessage   *message;
  GPtrArray   *messages;      /* VgMessage */
  GArray      *ids;           /* gint64 */
  VgPosition  *positions;
  guint        n_positions;
  VgFileInfo   file;
  GBytes      *bytes;
  GArray      *folders;       /* int ids */
  GPtrArray   *folder_names;  /* char * */
} VgEvent;

/* `node` an object TDLib gave: its event, with what it carries taken out */
VgEvent    *vg_event_new_from_json (JsonNode *node);
void        vg_event_free          (VgEvent *event);

G_END_DECLS
