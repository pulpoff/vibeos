/* vg-model: TDLib's objects as VibeGram keeps them (vg-model.h). Everything here runs on TDLib's thread as the JSON
 * comes in, but for vg_message_invalidate and the layout fields, which are the main thread's. */
#include "vg-model.h"

#include <string.h>

/* the width in screen pixels a photo is shown at, at most: the photo size picked is the smallest that covers it */
int vg_model_photo_target = 960;

/* ---- files ---- */

void
vg_file_info_init_from_json (VgFileInfo *file, JsonObject *object)
{
  JsonObject *local = vg_json_object (object, "local"), *remote = vg_json_object (object, "remote");

  memset (file, 0, sizeof *file);
  file->path = g_strdup ("");
  if (!object)
    return;
  file->id = vg_json_int (object, "id");
  file->size = vg_json_int (object, "size");
  if (!file->size)
    file->size = vg_json_int (object, "expected_size");
  if (local)
    {
      g_free (file->path);
      file->path = g_strdup (vg_json_string (local, "path"));
      file->complete = vg_json_bool (local, "is_downloading_completed");
      file->downloaded = vg_json_int (local, "downloaded_size");
      file->download_offset = vg_json_int (local, "download_offset");
      file->prefix = vg_json_int (local, "downloaded_prefix_size");
      file->active = vg_json_bool (local, "is_downloading_active");
    }
  if (remote)
    {
      file->uploaded = vg_json_int (remote, "uploaded_size");
      file->uploading = vg_json_bool (remote, "is_uploading_active");
      file->upload_done = vg_json_bool (remote, "is_uploading_completed");
    }
}

void
vg_file_info_clear (VgFileInfo *file)
{
  g_clear_pointer (&file->path, g_free);
  file->id = 0;
}

void
vg_file_info_copy (VgFileInfo *to, const VgFileInfo *from)
{
  *to = *from;
  to->path = g_strdup (from->path ? from->path : "");
}

/* ---- messages ---- */

G_DEFINE_FINAL_TYPE (VgMessage, vg_message, G_TYPE_OBJECT)

static void
clear_content (VgMessage *self)
{
  vg_text_clear (&self->text);
  vg_file_info_clear (&self->file);
  vg_file_info_clear (&self->thumb);
  vg_file_info_clear (&self->full);
  vg_file_info_clear (&self->preview);
  g_clear_pointer (&self->minithumb, g_bytes_unref);
  g_clear_pointer (&self->waveform, g_free);
  g_clear_pointer (&self->file_name, g_free);
  g_clear_pointer (&self->mime_type, g_free);
  g_clear_pointer (&self->emoji, g_free);
  g_clear_pointer (&self->service_text, g_free);
  g_clear_pointer (&self->service_users, g_free);
  self->n_waveform = self->n_service_users = 0;
  self->width = self->height = self->duration = 0;
  self->sticker_animated = self->listened = self->streamable = FALSE;
  self->service = VG_SERVICE_NONE;
}

void
vg_message_take_content (VgMessage *self, VgMessage *from)
{
#define TAKE(field) do { self->field = from->field; from->field = 0; } while (0)
  clear_content (self);
  self->text = from->text;
  memset (&from->text, 0, sizeof from->text);
  self->file = from->file;
  memset (&from->file, 0, sizeof from->file);
  self->thumb = from->thumb;
  memset (&from->thumb, 0, sizeof from->thumb);
  self->full = from->full;
  memset (&from->full, 0, sizeof from->full);
  self->preview = from->preview;
  memset (&from->preview, 0, sizeof from->preview);
  self->minithumb = g_steal_pointer (&from->minithumb);
  self->waveform = g_steal_pointer (&from->waveform);
  self->file_name = g_steal_pointer (&from->file_name);
  self->mime_type = g_steal_pointer (&from->mime_type);
  self->emoji = g_steal_pointer (&from->emoji);
  self->service_text = g_steal_pointer (&from->service_text);
  self->service_users = g_steal_pointer (&from->service_users);
  TAKE (n_waveform);
  TAKE (n_service_users);
  TAKE (width);
  TAKE (height);
  TAKE (duration);
  TAKE (sticker_animated);
  TAKE (listened);
  TAKE (streamable);
  self->kind = from->kind;
  self->service = from->service;
#undef TAKE
}

static void
vg_message_finalize (GObject *object)
{
  VgMessage *self = VG_MESSAGE (object);

  clear_content (self);
  vg_message_invalidate (self);
  g_free (self->author_signature);
  g_free (self->send_error);
  g_free (self->origin_name);
  G_OBJECT_CLASS (vg_message_parent_class)->finalize (object);
}

static guint message_changed_signal;

static void
vg_message_class_init (VgMessageClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = vg_message_finalize;
  message_changed_signal = g_signal_new ("changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                         NULL, G_TYPE_NONE, 0);
}

void
vg_message_changed (VgMessage *self)
{
  vg_message_invalidate (self);
  g_signal_emit (self, message_changed_signal, 0);
}

static void
vg_message_init (VgMessage *self)
{
}

void
vg_message_invalidate (VgMessage *self)
{
  g_clear_object ((GObject **) &self->layout);
  g_clear_pointer (&self->time_text, g_free);
  self->layout_width = 0;
}

static void
minithumb (VgMessage *self, JsonObject *object)
{
  JsonObject *mini = vg_json_object (object, "minithumbnail");

  g_clear_pointer (&self->minithumb, g_bytes_unref);
  if (mini)
    self->minithumb = vg_json_bytes (mini, "data");
}

static void
thumbnail (VgMessage *self, JsonObject *object)
{
  JsonObject *thumb = vg_json_object (object, "thumbnail");
  const char *format = vg_json_member_type (thumb, "format");

  vg_file_info_clear (&self->thumb);
  /* a still: not an animated one (TGS, WebM, GIF) */
  if (thumb && (g_str_equal (format, "thumbnailFormatJpeg") || g_str_equal (format, "thumbnailFormatPng") ||
                g_str_equal (format, "thumbnailFormatWebp")))
    vg_file_info_init_from_json (&self->thumb, vg_json_object (thumb, "file"));
  else
    vg_file_info_init_from_json (&self->thumb, NULL);
}

static void
caption (VgMessage *self, JsonObject *content)
{
  vg_text_clear (&self->text);
  vg_text_init_from_json (&self->text, vg_json_object (content, "caption"));
}

static void
photo (VgMessage *self, JsonObject *photo)
{
  JsonArray *sizes = vg_json_array (photo, "sizes");
  guint n = sizes ? json_array_get_length (sizes) : 0;
  JsonObject *best = NULL, *largest = NULL, *preview = NULL;
  int best_side = G_MAXINT, largest_side = 0, preview_side = 0;

  minithumb (self, photo);
  for (guint i = 0; i < n; i++)
    {
      JsonObject *size = json_array_get_object_element (sizes, i);
      int w = vg_json_int (size, "width"), h = vg_json_int (size, "height"), side = MAX (w, h);

      if (side > largest_side)
        {
          largest = size;
          largest_side = side;
        }
      /* the preview: the largest up to 320 px (Telegram's "m"); none without one (the minithumbnail then) */
      if (side <= 320 && side > preview_side)
        {
          preview = size;
          preview_side = side;
        }
      if (side >= vg_model_photo_target && side < best_side)
        {
          best = size;
          best_side = side;
        }
    }
  if (!best)
    best = largest;
  if (largest)
    {
      self->width = vg_json_int (largest, "width");
      self->height = vg_json_int (largest, "height");
    }
  vg_file_info_clear (&self->file);
  vg_file_info_init_from_json (&self->file, best ? vg_json_object (best, "photo") : NULL);
  vg_file_info_clear (&self->full);
  vg_file_info_init_from_json (&self->full, largest ? vg_json_object (largest, "photo") : NULL);
  vg_file_info_clear (&self->preview);
  vg_file_info_init_from_json (&self->preview, preview ? vg_json_object (preview, "photo") : NULL);
}

static void
waveform (VgMessage *self, JsonObject *voice)
{
  g_autoptr (GBytes) bytes = vg_json_bytes (voice, "waveform");
  gsize len = 0;
  const guint8 *data = bytes ? g_bytes_get_data (bytes, &len) : NULL;
  guint n = len * 8 / 5;

  if (!n)
    return;
  self->waveform = g_new (guint8, n);
  self->n_waveform = n;
  for (guint i = 0; i < n; i++)
    {
      guint bit = i * 5, byte = bit / 8;
      guint v = data[byte] | (byte + 1 < len ? data[byte + 1] << 8 : 0);

      self->waveform[i] = (v >> (bit % 8)) & 31;
    }
}

static void
users (VgMessage *self, JsonArray *ids)
{
  guint n = ids ? json_array_get_length (ids) : 0;

  self->service_users = g_new0 (gint64, MAX (n, 1));
  self->n_service_users = n;
  for (guint i = 0; i < n; i++)
    self->service_users[i] = json_array_get_int_element (ids, i);
}

static void
service (VgMessage *self, VgServiceKind kind, const char *text)
{
  self->kind = VG_CONTENT_SERVICE;
  self->service = kind;
  self->service_text = g_strdup (text);
}

void
vg_message_set_content (VgMessage *self, JsonObject *content)
{
  const char *type = vg_json_type (content);
  JsonObject *o;

  clear_content (self);
  vg_file_info_init_from_json (&self->file, NULL);
  vg_file_info_init_from_json (&self->thumb, NULL);
  vg_file_info_init_from_json (&self->full, NULL);
  vg_file_info_init_from_json (&self->preview, NULL);
  self->kind = VG_CONTENT_UNSUPPORTED;
  if (g_str_equal (type, "messageText"))
    {
      self->kind = VG_CONTENT_TEXT;
      vg_text_init_from_json (&self->text, vg_json_object (content, "text"));
    }
  else if (g_str_equal (type, "messagePhoto"))
    {
      self->kind = VG_CONTENT_PHOTO;
      caption (self, content);
      photo (self, vg_json_object (content, "photo"));
    }
  else if (g_str_equal (type, "messageVideo") || g_str_equal (type, "messageAnimation"))
    {
      gboolean video = g_str_equal (type, "messageVideo");

      self->kind = video ? VG_CONTENT_VIDEO : VG_CONTENT_ANIMATION;
      caption (self, content);
      o = vg_json_object (content, video ? "video" : "animation");
      self->width = vg_json_int (o, "width");
      self->height = vg_json_int (o, "height");
      self->duration = vg_json_int (o, "duration");
      self->file_name = g_strdup (vg_json_string (o, "file_name"));
      self->mime_type = g_strdup (vg_json_string (o, "mime_type"));
      self->streamable = video ? vg_json_bool (o, "supports_streaming") : TRUE;
      minithumb (self, o);
      thumbnail (self, o);
      vg_file_info_clear (&self->file);
      vg_file_info_init_from_json (&self->file, vg_json_object (o, video ? "video" : "animation"));
    }
  else if (g_str_equal (type, "messageSticker"))
    {
      const char *format;

      self->kind = VG_CONTENT_STICKER;
      o = vg_json_object (content, "sticker");
      format = vg_json_member_type (o, "format");
      self->width = vg_json_int (o, "width");
      self->height = vg_json_int (o, "height");
      self->emoji = g_strdup (vg_json_string (o, "emoji"));
      self->sticker_animated = !g_str_equal (format, "stickerFormatWebp");
      thumbnail (self, o);
      vg_file_info_clear (&self->file);
      vg_file_info_init_from_json (&self->file, vg_json_object (o, "sticker"));
    }
  else if (g_str_equal (type, "messageVoiceNote"))
    {
      self->kind = VG_CONTENT_VOICE;
      caption (self, content);
      o = vg_json_object (content, "voice_note");
      self->duration = vg_json_int (o, "duration");
      self->mime_type = g_strdup (vg_json_string (o, "mime_type"));
      self->listened = vg_json_bool (content, "is_listened");
      waveform (self, o);
      vg_file_info_clear (&self->file);
      vg_file_info_init_from_json (&self->file, vg_json_object (o, "voice"));
    }
  else if (g_str_equal (type, "messageVideoNote"))
    {
      self->kind = VG_CONTENT_VIDEO_NOTE;
      o = vg_json_object (content, "video_note");
      self->duration = vg_json_int (o, "duration");
      self->width = self->height = vg_json_int (o, "length");
      self->listened = vg_json_bool (content, "is_viewed");
      minithumb (self, o);
      thumbnail (self, o);
      vg_file_info_clear (&self->file);
      vg_file_info_init_from_json (&self->file, vg_json_object (o, "video"));
    }
  else if (g_str_equal (type, "messageAudio"))
    {
      self->kind = VG_CONTENT_AUDIO;
      caption (self, content);
      o = vg_json_object (content, "audio");
      self->duration = vg_json_int (o, "duration");
      self->file_name = *vg_json_string (o, "title")
                          ? g_strdup_printf ("%s%s%s", vg_json_string (o, "performer"),
                                             *vg_json_string (o, "performer") ? " – " : "", vg_json_string (o, "title"))
                          : g_strdup (vg_json_string (o, "file_name"));
      self->mime_type = g_strdup (vg_json_string (o, "mime_type"));
      vg_file_info_clear (&self->file);
      vg_file_info_init_from_json (&self->file, vg_json_object (o, "audio"));
    }
  else if (g_str_equal (type, "messageDocument"))
    {
      self->kind = VG_CONTENT_DOCUMENT;
      caption (self, content);
      o = vg_json_object (content, "document");
      self->file_name = g_strdup (vg_json_string (o, "file_name"));
      self->mime_type = g_strdup (vg_json_string (o, "mime_type"));
      minithumb (self, o);
      thumbnail (self, o);
      vg_file_info_clear (&self->file);
      vg_file_info_init_from_json (&self->file, vg_json_object (o, "document"));
    }
  else if (g_str_equal (type, "messageAnimatedEmoji"))
    {
      /* an emoji alone, with the sticker Telegram animates it with (Telegram's emojiAnimatedSticker) */
      JsonObject *animated = vg_json_object (content, "animated_emoji");
      JsonObject *sticker = vg_json_object (animated, "sticker");

      self->kind = VG_CONTENT_EMOJI;
      vg_text_clear (&self->text);
      self->text.text = g_strdup (vg_json_string (content, "emoji"));
      self->emoji = g_strdup (self->text.text);
      self->width = vg_json_int (animated, "sticker_width");
      self->height = vg_json_int (animated, "sticker_height");
      if (sticker)
        {
          self->sticker_animated = g_str_equal (vg_json_member_type (sticker, "format"), "stickerFormatTgs");
          thumbnail (self, sticker);
          vg_file_info_clear (&self->file);
          vg_file_info_init_from_json (&self->file, vg_json_object (sticker, "sticker"));
        }
    }
  else if (g_str_equal (type, "messageDice"))
    {
      /* for now as text: the dice's emoji and what it rolled (0 while it rolls) */
      int value = vg_json_int (content, "value");

      self->kind = VG_CONTENT_TEXT;
      vg_text_clear (&self->text);
      self->text.text = value > 0 ? g_strdup_printf ("%s %d", vg_json_string (content, "emoji"), value)
                                  : g_strdup (vg_json_string (content, "emoji"));
    }
  else if (g_str_equal (type, "messageGame"))
    {
      /* for now as text: the game's title in bold, and its text or description under it */
      JsonObject *game = vg_json_object (content, "game");
      JsonObject *about = vg_json_object (game, "text");
      const char *title = vg_json_string (game, "title");
      const char *text = about && *vg_json_string (about, "text") ? vg_json_string (about, "text")
                                                                   : vg_json_string (game, "description");

      self->kind = VG_CONTENT_TEXT;
      vg_text_clear (&self->text);
      self->text.text = *text ? g_strdup_printf ("%s\n%s", title, text) : g_strdup (title);
      if (*title)
        {
          self->text.entities = g_new0 (VgEntity, 1);
          self->text.entities[0].kind = VG_ENTITY_BOLD;
          self->text.entities[0].end = strlen (title);
          self->text.n_entities = 1;
        }
    }
  else if (g_str_equal (type, "messageLocation") || g_str_equal (type, "messageVenue") ||
           g_str_equal (type, "messageLiveLocation"))
    {
      self->kind = VG_CONTENT_LOCATION;
      o = vg_json_object (content, "venue");
      self->service_text = g_strdup (o ? vg_json_string (o, "title") : "");
    }
  else if (g_str_equal (type, "messageContact"))
    {
      self->kind = VG_CONTENT_CONTACT;
      o = vg_json_object (content, "contact");
      self->service_text = g_strdup_printf ("%s %s", vg_json_string (o, "first_name"), vg_json_string (o, "last_name"));
      g_strstrip (self->service_text);
      self->file_name = g_strdup (vg_json_string (o, "phone_number"));
    }
  else if (g_str_equal (type, "messagePoll"))
    {
      self->kind = VG_CONTENT_POLL;
      o = vg_json_object (content, "poll");
      vg_text_init_from_json (&self->text, vg_json_object (o, "question"));
    }
  else if (g_str_equal (type, "messageCall"))
    {
      self->kind = VG_CONTENT_CALL;
      self->duration = vg_json_int (content, "duration");
      self->listened = vg_json_bool (content, "is_video");
    }
  else if (g_str_equal (type, "messageBasicGroupChatCreate") || g_str_equal (type, "messageSupergroupChatCreate"))
    service (self, VG_SERVICE_CREATED, vg_json_string (content, "title"));
  else if (g_str_equal (type, "messageChatAddMembers"))
    {
      service (self, VG_SERVICE_ADDED, NULL);
      users (self, vg_json_array (content, "member_user_ids"));
    }
  else if (g_str_equal (type, "messageChatJoinByLink") || g_str_equal (type, "messageChatJoinByRequest"))
    service (self, VG_SERVICE_JOINED, NULL);
  else if (g_str_equal (type, "messageChatDeleteMember"))
    {
      service (self, VG_SERVICE_LEFT, NULL);
      self->service_users = g_new (gint64, 1);
      self->service_users[0] = vg_json_int (content, "user_id");
      self->n_service_users = 1;
    }
  else if (g_str_equal (type, "messageChatChangeTitle"))
    service (self, VG_SERVICE_TITLE, vg_json_string (content, "title"));
  else if (g_str_equal (type, "messageChatChangePhoto"))
    service (self, VG_SERVICE_PHOTO, NULL);
  else if (g_str_equal (type, "messageChatDeletePhoto"))
    service (self, VG_SERVICE_PHOTO_REMOVED, NULL);
  else if (g_str_equal (type, "messagePinMessage"))
    service (self, VG_SERVICE_PINNED, NULL);
  else if (g_str_equal (type, "messageScreenshotTaken"))
    service (self, VG_SERVICE_SCREENSHOT, NULL);
  else if (g_str_equal (type, "messageContactRegistered"))
    service (self, VG_SERVICE_REGISTERED, NULL);
  else if (g_str_equal (type, "messageCustomServiceAction"))
    service (self, VG_SERVICE_OTHER, vg_json_string (content, "text"));
  else if (g_str_has_prefix (type, "messageChat") || g_str_has_prefix (type, "messageGift") ||
           g_str_has_prefix (type, "messageSupergroup") || g_str_has_prefix (type, "messageForumTopic"))
    service (self, VG_SERVICE_OTHER, NULL);
  if (!self->text.text)
    self->text.text = g_strdup ("");
  if (!self->file.path)
    vg_file_info_init_from_json (&self->file, NULL);
  if (!self->thumb.path)
    vg_file_info_init_from_json (&self->thumb, NULL);
}

VgMessage *
vg_message_new_from_json (JsonObject *object)
{
  VgMessage *self = g_object_new (VG_TYPE_MESSAGE, NULL);
  JsonObject *sender = vg_json_object (object, "sender_id"), *reply = vg_json_object (object, "reply_to");
  JsonObject *forward = vg_json_object (object, "forward_info"), *origin = vg_json_object (forward, "origin");
  const char *sending = vg_json_member_type (object, "sending_state"), *otype = vg_json_type (origin);

  self->id = vg_json_int (object, "id");
  self->chat_id = vg_json_int (object, "chat_id");
  self->sender_is_chat = g_str_equal (vg_json_type (sender), "messageSenderChat");
  self->sender_id = vg_json_int (sender, self->sender_is_chat ? "chat_id" : "user_id");
  self->date = vg_json_int (object, "date");
  self->edit_date = vg_json_int (object, "edit_date");
  self->outgoing = vg_json_bool (object, "is_outgoing");
  self->channel_post = vg_json_bool (object, "is_channel_post");
  self->album_id = vg_json_int (object, "media_album_id");
  self->pending = g_str_equal (sending, "messageSendingStatePending");
  self->failed = g_str_equal (sending, "messageSendingStateFailed");
  self->ephemeral = vg_json_object (object, "self_destruct_type") != NULL ||
                    vg_json_double (object, "self_destruct_in") > 0 || vg_json_double (object, "auto_delete_in") > 0;
  if (self->failed)
    {
      const char *why = vg_json_string (vg_json_object (vg_json_object (object, "sending_state"), "error"), "message");

      self->send_error = *why ? g_strdup (why) : NULL;
    }
  self->author_signature = g_strdup (vg_json_string (object, "author_signature"));
  if (g_str_equal (vg_json_type (reply), "messageReplyToMessage"))
    {
      self->reply_to_id = vg_json_int (reply, "message_id");
      self->reply_chat_id = vg_json_int (reply, "chat_id");
      if (self->reply_chat_id == self->chat_id)
        self->reply_chat_id = 0;
    }
  if (g_str_equal (otype, "messageOriginUser"))
    {
      self->origin = VG_ORIGIN_USER;
      self->origin_id = vg_json_int (origin, "sender_user_id");
    }
  else if (g_str_equal (otype, "messageOriginHiddenUser"))
    {
      self->origin = VG_ORIGIN_HIDDEN;
      self->origin_name = g_strdup (vg_json_string (origin, "sender_name"));
    }
  else if (g_str_equal (otype, "messageOriginChat"))
    {
      self->origin = VG_ORIGIN_CHAT;
      self->origin_id = vg_json_int (origin, "sender_chat_id");
    }
  else if (g_str_equal (otype, "messageOriginChannel"))
    {
      self->origin = VG_ORIGIN_CHAT;
      self->origin_id = vg_json_int (origin, "chat_id");
    }
  vg_message_set_content (self, vg_json_object (object, "content"));
  return self;
}

gboolean
vg_message_is_visual (VgMessage *self)
{
  return self->kind == VG_CONTENT_PHOTO || self->kind == VG_CONTENT_VIDEO || self->kind == VG_CONTENT_ANIMATION ||
         self->kind == VG_CONTENT_STICKER || self->kind == VG_CONTENT_VIDEO_NOTE;
}

gint
vg_message_day (VgMessage *self)
{
  if (!self->day)
    {
      g_autoptr (GDateTime) local = g_date_time_new_from_unix_local (self->date);
      GDate date;
      int y, m, d;

      if (!local)
        return 0;
      g_date_time_get_ymd (local, &y, &m, &d);
      g_date_clear (&date, 1);
      g_date_set_dmy (&date, d, m, y);
      self->day = g_date_get_julian (&date);
    }
  return self->day;
}

/* ---- chats and users ---- */

int
vg_list_from_json (JsonObject *list)
{
  const char *type = vg_json_type (list);

  if (g_str_equal (type, "chatListMain"))
    return VG_LIST_MAIN;
  if (g_str_equal (type, "chatListArchive"))
    return VG_LIST_ARCHIVE;
  if (g_str_equal (type, "chatListFolder"))
    return vg_json_int (list, "chat_folder_id");
  return -2;
}

gboolean
vg_position_from_json (VgPosition *position, JsonObject *object)
{
  position->list = vg_list_from_json (vg_json_object (object, "list"));
  position->order = vg_json_int (object, "order");
  position->pinned = vg_json_bool (object, "is_pinned");
  return position->list >= VG_LIST_ARCHIVE;
}

static void
positions_from_json (JsonArray *array, VgPosition **positions, guint *n_positions)
{
  guint n = array ? json_array_get_length (array) : 0;

  *positions = g_new0 (VgPosition, MAX (n, 1));
  *n_positions = 0;
  for (guint i = 0; i < n; i++)
    if (vg_position_from_json (&(*positions)[*n_positions], json_array_get_object_element (array, i)))
      (*n_positions)++;
}

static void
notification_settings (VgChatData *chat, JsonObject *settings)
{
  chat->default_mute = vg_json_bool (settings, "use_default_mute_for");
  chat->mute_for = vg_json_int (settings, "mute_for");
  chat->notify = settings ? json_object_ref (settings) : NULL;
}

/* `status` the user's chatMemberStatus in a group or channel: 1 they may write, 0 not, -1 as the chat's permissions
 * for members say */
static int
member_send (JsonObject *status, gboolean channel)
{
  const char *t = vg_json_type (status);

  if (g_str_equal (t, "chatMemberStatusCreator"))
    return vg_json_bool (status, "is_member");
  if (g_str_equal (t, "chatMemberStatusAdministrator"))
    return !channel || vg_json_bool (vg_json_object (status, "rights"), "can_post_messages");
  if (g_str_equal (t, "chatMemberStatusMember"))
    return channel ? 0 : -1;
  if (g_str_equal (t, "chatMemberStatusRestricted"))
    return vg_json_bool (status, "is_member") &&
           vg_json_bool (vg_json_object (status, "permissions"), "can_send_basic_messages");
  if (g_str_equal (t, "chatMemberStatusLeft") || g_str_equal (t, "chatMemberStatusBanned"))
    return 0;
  return channel ? 0 : -1;
}

static VgChatData *
chat_from_json (JsonObject *object)
{
  VgChatData *chat = g_new0 (VgChatData, 1);
  JsonObject *type = vg_json_object (object, "type"), *photo = vg_json_object (object, "photo");
  JsonObject *last = vg_json_object (object, "last_message"), *perms = vg_json_object (object, "permissions");
  const char *t = vg_json_type (type);

  chat->id = vg_json_int (object, "id");
  if (g_str_equal (t, "chatTypePrivate"))
    {
      chat->kind = VG_CHAT_PRIVATE;
      chat->type_id = vg_json_int (type, "user_id");
    }
  else if (g_str_equal (t, "chatTypeSecret"))
    {
      chat->kind = VG_CHAT_SECRET;
      chat->type_id = vg_json_int (type, "user_id");
    }
  else if (g_str_equal (t, "chatTypeBasicGroup"))
    {
      chat->kind = VG_CHAT_GROUP;
      chat->type_id = vg_json_int (type, "basic_group_id");
    }
  else
    {
      chat->kind = vg_json_bool (type, "is_channel") ? VG_CHAT_CHANNEL : VG_CHAT_SUPERGROUP;
      chat->type_id = vg_json_int (type, "supergroup_id");
    }
  chat->title = g_strdup (vg_json_string (object, "title"));
  vg_file_info_init_from_json (&chat->photo, vg_json_object (photo, "small"));
  if (photo && vg_json_object (photo, "minithumbnail"))
    chat->photo_mini = vg_json_bytes (vg_json_object (photo, "minithumbnail"), "data");
  chat->last_message = last ? vg_message_new_from_json (last) : NULL;
  positions_from_json (vg_json_array (object, "positions"), &chat->positions, &chat->n_positions);
  chat->unread_count = vg_json_int (object, "unread_count");
  chat->unread_mentions = vg_json_int (object, "unread_mention_count");
  chat->last_read_inbox = vg_json_int (object, "last_read_inbox_message_id");
  chat->last_read_outbox = vg_json_int (object, "last_read_outbox_message_id");
  chat->marked_unread = vg_json_bool (object, "is_marked_as_unread");
  chat->can_send = !perms || vg_json_bool (perms, "can_send_basic_messages");
  notification_settings (chat, vg_json_object (object, "notification_settings"));
  return chat;
}

void
vg_chat_data_free (VgChatData *chat)
{
  if (!chat)
    return;
  g_free (chat->title);
  vg_file_info_clear (&chat->photo);
  g_clear_pointer (&chat->photo_mini, g_bytes_unref);
  g_clear_object (&chat->last_message);
  g_free (chat->positions);
  g_clear_pointer (&chat->notify, json_object_unref);
  g_free (chat);
}

void
vg_user_status_from_json (JsonObject *status, VgStatusKind *kind, gint64 *time)
{
  const char *t = vg_json_type (status);

  *time = 0;
  if (g_str_equal (t, "userStatusOnline"))
    {
      *kind = VG_STATUS_ONLINE;
      *time = vg_json_int (status, "expires");
    }
  else if (g_str_equal (t, "userStatusOffline"))
    {
      *kind = VG_STATUS_OFFLINE;
      *time = vg_json_int (status, "was_online");
    }
  else if (g_str_equal (t, "userStatusRecently"))
    *kind = VG_STATUS_RECENTLY;
  else if (g_str_equal (t, "userStatusLastWeek"))
    *kind = VG_STATUS_LAST_WEEK;
  else if (g_str_equal (t, "userStatusLastMonth"))
    *kind = VG_STATUS_LAST_MONTH;
  else
    *kind = VG_STATUS_NONE;
}

static VgUserData *
user_from_json (JsonObject *object)
{
  VgUserData *user = g_new0 (VgUserData, 1);
  JsonObject *photo = vg_json_object (object, "profile_photo"), *names = vg_json_object (object, "usernames");
  JsonArray *active = vg_json_array (names, "active_usernames");
  const char *type = vg_json_member_type (object, "type");

  user->id = vg_json_int (object, "id");
  user->first_name = g_strdup (vg_json_string (object, "first_name"));
  user->last_name = g_strdup (vg_json_string (object, "last_name"));
  user->username = g_strdup (active && json_array_get_length (active) ? json_array_get_string_element (active, 0) : "");
  user->phone = g_strdup (vg_json_string (object, "phone_number"));
  vg_file_info_init_from_json (&user->photo, vg_json_object (photo, "small"));
  if (photo && vg_json_object (photo, "minithumbnail"))
    user->photo_mini = vg_json_bytes (vg_json_object (photo, "minithumbnail"), "data");
  vg_user_status_from_json (vg_json_object (object, "status"), &user->status, &user->status_time);
  user->bot = g_str_equal (type, "userTypeBot");
  user->deleted = g_str_equal (type, "userTypeDeleted");
  user->premium = vg_json_bool (object, "is_premium");
  user->contact = vg_json_bool (object, "is_contact");
  return user;
}

void
vg_user_data_free (VgUserData *user)
{
  if (!user)
    return;
  g_free (user->first_name);
  g_free (user->last_name);
  g_free (user->username);
  g_free (user->phone);
  vg_file_info_clear (&user->photo);
  g_clear_pointer (&user->photo_mini, g_bytes_unref);
  g_free (user);
}

/* ---- events ---- */

static GPtrArray *
messages_from_json (JsonArray *array)
{
  guint n = array ? json_array_get_length (array) : 0;
  GPtrArray *messages = g_ptr_array_new_full (n, g_object_unref);

  for (guint i = 0; i < n; i++)
    {
      JsonNode *node = json_array_get_element (array, i);

      /* getChatHistory's answer can have nulls for messages it does not know */
      if (JSON_NODE_HOLDS_OBJECT (node))
        g_ptr_array_add (messages, vg_message_new_from_json (json_node_get_object (node)));
    }
  return messages;
}

static GArray *
ids_from_json (JsonArray *array)
{
  guint n = array ? json_array_get_length (array) : 0;
  GArray *ids = g_array_sized_new (FALSE, FALSE, sizeof (gint64), n);

  for (guint i = 0; i < n; i++)
    {
      gint64 id = json_array_get_int_element (array, i);
      g_array_append_val (ids, id);
    }
  return ids;
}

static void
folders (VgEvent *event, JsonArray *array)
{
  guint n = array ? json_array_get_length (array) : 0;

  event->folders = g_array_new (FALSE, FALSE, sizeof (int));
  event->folder_names = g_ptr_array_new_with_free_func (g_free);
  for (guint i = 0; i < n; i++)
    {
      JsonObject *folder = json_array_get_object_element (array, i);
      JsonObject *name = vg_json_object (folder, "name");
      int id = vg_json_int (folder, "id");
      /* chatFolderName (formatted text) in newer TDLib, a plain string in older */
      const char *title = name ? vg_json_string (vg_json_object (name, "text"), "text")
                               : vg_json_string (folder, "title");

      g_array_append_val (event->folders, id);
      g_ptr_array_add (event->folder_names, g_strdup (title));
    }
}

VgEvent *
vg_event_new_from_json (JsonNode *node)
{
  VgEvent *event = g_new0 (VgEvent, 1);
  JsonObject *o = JSON_NODE_HOLDS_OBJECT (node) ? json_node_get_object (node) : NULL;
  const char *type = vg_json_type (o);

  event->json = json_node_ref (node);
  event->type = type;
  if (o && json_object_has_member (o, "@extra"))
    {
      event->kind = VG_EVENT_ANSWER;
      event->extra = vg_json_int (o, "@extra");
      if (g_str_equal (type, "messages") || g_str_equal (type, "foundMessages") ||
          g_str_equal (type, "foundChatMessages"))
        event->messages = messages_from_json (vg_json_array (o, "messages"));
      else if (g_str_equal (type, "message"))
        event->message = vg_message_new_from_json (o);
      else if (g_str_equal (type, "chats"))
        event->ids = ids_from_json (vg_json_array (o, "chat_ids"));
      else if (g_str_equal (type, "users") || g_str_equal (type, "importedContacts"))
        event->ids = ids_from_json (vg_json_array (o, "user_ids"));
      else if (g_str_equal (type, "createdBasicGroupChat"))
        event->chat_id = vg_json_int (o, "chat_id");
      else if (g_str_equal (type, "chat"))
        event->chat = chat_from_json (o);
      else if (g_str_equal (type, "user"))
        event->user = user_from_json (o);
      else if (g_str_equal (type, "file"))
        vg_file_info_init_from_json (&event->file, o);
      else if (g_str_equal (type, "error"))
        {
          event->error_code = vg_json_int (o, "code");
          event->text = g_strdup (vg_json_string (o, "message"));
        }
      return event;
    }
  if (g_str_equal (type, "updateAuthorizationState"))
    {
      event->kind = VG_EVENT_AUTH;
      event->auth = g_strdup (vg_json_member_type (o, "authorization_state"));
    }
  else if (g_str_equal (type, "updateOption"))
    {
      event->kind = VG_EVENT_OPTION;
      event->text = g_strdup (vg_json_string (o, "name"));
      event->id = vg_json_int (vg_json_object (o, "value"), "value");
    }
  else if (g_str_equal (type, "updateNewChat"))
    {
      event->kind = VG_EVENT_NEW_CHAT;
      event->chat = chat_from_json (vg_json_object (o, "chat"));
    }
  else if (g_str_equal (type, "updateChatTitle"))
    {
      event->kind = VG_EVENT_CHAT_TITLE;
      event->chat_id = vg_json_int (o, "chat_id");
      event->text = g_strdup (vg_json_string (o, "title"));
    }
  else if (g_str_equal (type, "updateChatPhoto"))
    {
      JsonObject *photo = vg_json_object (o, "photo");

      event->kind = VG_EVENT_CHAT_PHOTO;
      event->chat_id = vg_json_int (o, "chat_id");
      vg_file_info_init_from_json (&event->file, vg_json_object (photo, "small"));
      if (photo && vg_json_object (photo, "minithumbnail"))
        event->bytes = vg_json_bytes (vg_json_object (photo, "minithumbnail"), "data");
    }
  else if (g_str_equal (type, "updateChatLastMessage"))
    {
      JsonObject *last = vg_json_object (o, "last_message");

      event->kind = VG_EVENT_CHAT_LAST_MESSAGE;
      event->chat_id = vg_json_int (o, "chat_id");
      event->message = last ? vg_message_new_from_json (last) : NULL;
      positions_from_json (vg_json_array (o, "positions"), &event->positions, &event->n_positions);
    }
  else if (g_str_equal (type, "updateChatDraftMessage"))
    {
      event->kind = VG_EVENT_CHAT_DRAFT;
      event->chat_id = vg_json_int (o, "chat_id");
      positions_from_json (vg_json_array (o, "positions"), &event->positions, &event->n_positions);
    }
  else if (g_str_equal (type, "updateChatPosition"))
    {
      event->kind = VG_EVENT_CHAT_POSITION;
      event->chat_id = vg_json_int (o, "chat_id");
      event->positions = g_new0 (VgPosition, 1);
      event->n_positions = vg_position_from_json (event->positions, vg_json_object (o, "position")) ? 1 : 0;
    }
  else if (g_str_equal (type, "updateChatReadInbox"))
    {
      event->kind = VG_EVENT_CHAT_READ_INBOX;
      event->chat_id = vg_json_int (o, "chat_id");
      event->id = vg_json_int (o, "last_read_inbox_message_id");
      event->count = vg_json_int (o, "unread_count");
    }
  else if (g_str_equal (type, "updateChatReadOutbox"))
    {
      event->kind = VG_EVENT_CHAT_READ_OUTBOX;
      event->chat_id = vg_json_int (o, "chat_id");
      event->id = vg_json_int (o, "last_read_outbox_message_id");
    }
  else if (g_str_equal (type, "updateChatUnreadMentionCount"))
    {
      event->kind = VG_EVENT_CHAT_MENTIONS;
      event->chat_id = vg_json_int (o, "chat_id");
      event->count = vg_json_int (o, "unread_mention_count");
    }
  else if (g_str_equal (type, "updateChatIsMarkedAsUnread"))
    {
      event->kind = VG_EVENT_CHAT_MARKED_UNREAD;
      event->chat_id = vg_json_int (o, "chat_id");
      event->flag = vg_json_bool (o, "is_marked_as_unread");
    }
  else if (g_str_equal (type, "updateChatNotificationSettings"))
    {
      JsonObject *settings = vg_json_object (o, "notification_settings");

      event->kind = VG_EVENT_CHAT_NOTIFY;
      event->chat_id = vg_json_int (o, "chat_id");
      event->count = vg_json_int (settings, "mute_for");
      event->flag = vg_json_bool (settings, "use_default_mute_for");
    }
  else if (g_str_equal (type, "updateScopeNotificationSettings"))
    {
      event->kind = VG_EVENT_SCOPE_NOTIFY;
      event->text = g_strdup (vg_json_member_type (o, "scope"));
      event->count = vg_json_int (vg_json_object (o, "notification_settings"), "mute_for");
    }
  else if (g_str_equal (type, "updateChatAction"))
    {
      JsonObject *sender = vg_json_object (o, "sender_id");

      event->kind = VG_EVENT_CHAT_ACTION;
      event->chat_id = vg_json_int (o, "chat_id");
      event->id = vg_json_int (sender, g_str_equal (vg_json_type (sender), "messageSenderChat") ? "chat_id" : "user_id");
      event->text = g_strdup (vg_json_member_type (o, "action"));
    }
  else if (g_str_equal (type, "updateUser"))
    {
      event->kind = VG_EVENT_USER;
      event->user = user_from_json (vg_json_object (o, "user"));
    }
  else if (g_str_equal (type, "updateUserStatus"))
    {
      event->kind = VG_EVENT_USER_STATUS;
      event->id = vg_json_int (o, "user_id");
      vg_user_status_from_json (vg_json_object (o, "status"), &event->status, &event->time);
    }
  else if (g_str_equal (type, "updateBasicGroup") || g_str_equal (type, "updateSupergroup"))
    {
      gboolean basic = g_str_equal (type, "updateBasicGroup");
      JsonObject *group = vg_json_object (o, basic ? "basic_group" : "supergroup");

      event->kind = VG_EVENT_GROUP;
      event->id = vg_json_int (group, "id");
      event->count = vg_json_int (group, "member_count");
      event->flag = basic;
      event->send = member_send (vg_json_object (group, "status"), !basic && vg_json_bool (group, "is_channel"));
    }
  else if (g_str_equal (type, "updateChatPermissions"))
    {
      event->kind = VG_EVENT_CHAT_PERMISSIONS;
      event->chat_id = vg_json_int (o, "chat_id");
      event->flag = vg_json_bool (vg_json_object (o, "permissions"), "can_send_basic_messages");
    }
  else if (g_str_equal (type, "updateNewMessage"))
    {
      event->kind = VG_EVENT_NEW_MESSAGE;
      event->message = vg_message_new_from_json (vg_json_object (o, "message"));
      event->chat_id = event->message->chat_id;
    }
  else if (g_str_equal (type, "updateMessageSendSucceeded") || g_str_equal (type, "updateMessageSendFailed"))
    {
      event->kind = VG_EVENT_MESSAGE_SENT;
      event->message = vg_message_new_from_json (vg_json_object (o, "message"));
      event->chat_id = event->message->chat_id;
      event->id = vg_json_int (o, "old_message_id");
      event->flag = g_str_equal (type, "updateMessageSendFailed");
      if (event->flag)
        event->text = g_strdup (vg_json_string (vg_json_object (o, "error"), "message"));
    }
  else if (g_str_equal (type, "updateMessageContent"))
    {
      event->kind = VG_EVENT_MESSAGE_CONTENT;
      event->chat_id = vg_json_int (o, "chat_id");
      event->id = vg_json_int (o, "message_id");
      event->message = g_object_new (VG_TYPE_MESSAGE, NULL);
      vg_message_set_content (event->message, vg_json_object (o, "new_content"));
    }
  else if (g_str_equal (type, "updateMessageEdited"))
    {
      event->kind = VG_EVENT_MESSAGE_EDITED;
      event->chat_id = vg_json_int (o, "chat_id");
      event->id = vg_json_int (o, "message_id");
      event->time = vg_json_int (o, "edit_date");
    }
  else if (g_str_equal (type, "updateDeleteMessages"))
    {
      event->kind = VG_EVENT_MESSAGES_DELETED;
      event->chat_id = vg_json_int (o, "chat_id");
      event->ids = ids_from_json (vg_json_array (o, "message_ids"));
      event->flag = vg_json_bool (o, "is_permanent") && !vg_json_bool (o, "from_cache");
    }
  else if (g_str_equal (type, "updateFile"))
    {
      event->kind = VG_EVENT_FILE;
      vg_file_info_init_from_json (&event->file, vg_json_object (o, "file"));
    }
  else if (g_str_equal (type, "updateFileAddedToDownloads") || g_str_equal (type, "updateFileDownload") ||
           g_str_equal (type, "updateFileRemovedFromDownloads"))
    {
      JsonObject *download = g_str_equal (type, "updateFileAddedToDownloads") ? vg_json_object (o, "file_download") : o;

      event->kind = VG_EVENT_DOWNLOAD;
      event->id = vg_json_int (download, "file_id");
      event->count = !g_str_equal (type, "updateFileRemovedFromDownloads");
      event->flag = vg_json_bool (download, "is_paused");
      event->time = vg_json_int (download, "complete_date");
    }
  else if (g_str_equal (type, "updateChatFolders"))
    {
      event->kind = VG_EVENT_FOLDERS;
      folders (event, vg_json_array (o, "chat_folders"));
      event->count = (int) vg_json_int (o, "main_chat_list_position");
    }
  else if (g_str_equal (type, "updateUnreadMessageCount") || g_str_equal (type, "updateUnreadChatCount"))
    {
      event->kind = VG_EVENT_UNREAD;
      event->chat_id = vg_list_from_json (vg_json_object (o, "chat_list"));
      event->flag = g_str_equal (type, "updateUnreadChatCount");
      event->count = (int) vg_json_int (o, "unread_unmuted_count");
      event->time = vg_json_int (o, "unread_count");
    }
  else if (g_str_equal (type, "updateConnectionState"))
    {
      event->kind = VG_EVENT_CONNECTION;
      event->text = g_strdup (vg_json_member_type (o, "state"));
    }
  return event;
}

void
vg_event_free (VgEvent *event)
{
  if (!event)
    return;
  g_clear_pointer (&event->json, json_node_unref);
  g_free (event->text);
  g_free (event->auth);
  vg_chat_data_free (event->chat);
  vg_user_data_free (event->user);
  g_clear_object (&event->message);
  g_clear_pointer (&event->messages, g_ptr_array_unref);
  g_clear_pointer (&event->ids, g_array_unref);
  g_free (event->positions);
  vg_file_info_clear (&event->file);
  g_clear_pointer (&event->bytes, g_bytes_unref);
  g_clear_pointer (&event->folders, g_array_unref);
  g_clear_pointer (&event->folder_names, g_ptr_array_unref);
  g_free (event);
}
