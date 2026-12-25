/* VgVoice: voice messages and audio files played with GStreamer (vg-voice.h). */
#include "vg-app.h"
#include "vg-voice.h"

#include <glib/gi18n.h>

typedef struct {
  gulong         id;
  VgVoiceChanged changed;
  VgVoiceEnded   ended;
  gpointer       data;
} Listener;

struct _VgVoice {
  VgStore    *store;
  GstElement *playbin;
  guint       bus_watch, tick;
  gint64      chat, message;
  int         file_id;        /* waiting for its download */
  gboolean    download_seen;  /* TDLib said the download goes */
  gboolean    playing, prerolled;
  double      progress;
  double      pending_seek;   /* a fraction to go to once it can, < 0: none */
  GArray     *listeners;
  gulong      next_id, file_handler;
  char       *error;          /* for error_chat's page */
  gint64      error_chat;
};

GstElement *
vg_audio_sink_new (void)
{
  const char *name = g_getenv ("VIBEGRAM_AUDIO_SINK");
  GstElement *sink;

  if (name && *name)
    {
      /* in time, as a sound card plays (a fakesink does not wait by itself) */
      sink = gst_element_factory_make (name, NULL);
      if (sink && g_object_class_find_property (G_OBJECT_GET_CLASS (sink), "sync"))
        g_object_set (sink, "sync", TRUE, NULL);
      return sink;
    }
  sink = gst_element_factory_make ("pulsesink", NULL);
  if (sink)
    {
      g_autoptr (GstStructure) props = gst_structure_new ("props", "media.role", G_TYPE_STRING, "music", NULL);

      g_object_set (sink, "stream-properties", props, "client-name", "VibeGram", NULL);
      return sink;
    }
  return gst_element_factory_make ("autoaudiosink", NULL);
}

static void
notify (VgVoice *self)
{
  for (guint i = 0; i < self->listeners->len; i++)
    {
      Listener *l = &g_array_index (self->listeners, Listener, i);

      if (l->changed)
        l->changed (self->chat, self->message, l->data);
    }
}

static gboolean
on_tick (gpointer data)
{
  VgVoice *self = data;
  gint64 position = 0, duration = 0;

  if (self->playbin && gst_element_query_position (self->playbin, GST_FORMAT_TIME, &position) &&
      gst_element_query_duration (self->playbin, GST_FORMAT_TIME, &duration) && duration > 0)
    self->progress = CLAMP ((double) position / duration, 0, 1);
  notify (self);
  return G_SOURCE_CONTINUE;
}

void
vg_voice_stop (VgVoice *self)
{
  g_clear_handle_id (&self->tick, g_source_remove);
  if (self->playbin)
    {
      gst_element_set_state (self->playbin, GST_STATE_NULL);
      g_clear_handle_id (&self->bus_watch, g_source_remove);
      gst_clear_object (&self->playbin);
    }
  if (self->file_id)
    {
      /* what was downloaded for it stays, for the next time */
      JsonObject *req = vg_req ("cancelDownloadFile");

      json_object_set_int_member (req, "file_id", self->file_id);
      json_object_set_boolean_member (req, "only_if_pending", FALSE);
      vg_td_send (vg_store_get_td (self->store), req, NULL, NULL);
    }
  if (self->message)
    {
      self->playing = FALSE;
      self->progress = 0;
      notify (self);
    }
  self->chat = self->message = 0;
  self->file_id = 0;
  self->pending_seek = -1;
}

static void
failed (VgVoice *self, const char *error)
{
  g_free (self->error);
  self->error = g_strdup (error);
  self->error_chat = self->chat;
  vg_voice_stop (self);
}

static void
seek_now (VgVoice *self, double fraction)
{
  gint64 duration = 0;

  if (!gst_element_query_duration (self->playbin, GST_FORMAT_TIME, &duration) || duration <= 0)
    return;
  gst_element_seek_simple (self->playbin, GST_FORMAT_TIME, GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_ACCURATE,
                           (gint64) (CLAMP (fraction, 0, 0.999) * duration));
  self->progress = CLAMP (fraction, 0, 1);
}

static gboolean
on_bus (GstBus *bus, GstMessage *message, gpointer data)
{
  VgVoice *self = data;

  switch (GST_MESSAGE_TYPE (message))
    {
    case GST_MESSAGE_EOS:
      {
        gint64 chat = self->chat, id = self->message;

        g_message ("Voice message: it ended");
        vg_voice_stop (self);
        /* the next one not heard yet, its chat's page says which */
        for (guint i = 0; i < self->listeners->len; i++)
          {
            Listener *l = &g_array_index (self->listeners, Listener, i);

            if (l->ended && l->ended (chat, id, l->data))
              break;
          }
      }
      break;
    case GST_MESSAGE_ERROR:
      {
        g_autoptr (GError) error = NULL;

        gst_message_parse_error (message, &error, NULL);
        /* not the error's text: GStreamer puts the file's name in it */
        g_warning ("Voice message: it could not be played (%s %d)", g_quark_to_string (error->domain), error->code);
        failed (self, g_error_matches (error, GST_CORE_ERROR, GST_CORE_ERROR_MISSING_PLUGIN) ||
                      g_error_matches (error, GST_STREAM_ERROR, GST_STREAM_ERROR_CODEC_NOT_FOUND) ||
                      g_error_matches (error, GST_STREAM_ERROR, GST_STREAM_ERROR_TYPE_NOT_FOUND)
                      ? _("This voice message cannot be played: there is no decoder for its format on this device.")
                      : g_error_matches (error, GST_RESOURCE_ERROR, GST_RESOURCE_ERROR_OPEN_WRITE) ||
                        g_error_matches (error, GST_RESOURCE_ERROR, GST_RESOURCE_ERROR_OPEN_READ_WRITE) ||
                        g_error_matches (error, GST_RESOURCE_ERROR, GST_RESOURCE_ERROR_BUSY)
                        ? _("This voice message cannot be played: the sound output is not available.")
                        : _("This voice message cannot be played."));
      }
      break;
    case GST_MESSAGE_ASYNC_DONE:
      if (!self->prerolled && GST_MESSAGE_SRC (message) == GST_OBJECT (self->playbin))
        {
          self->prerolled = TRUE;
          if (self->pending_seek >= 0)
            seek_now (self, self->pending_seek);
          self->pending_seek = -1;
        }
      break;
    default:
      break;
    }
  return G_SOURCE_CONTINUE;
}

static void
play_path (VgVoice *self, const char *path)
{
  g_autofree char *uri = g_filename_to_uri (path, NULL, NULL);
  GstElement *sink;
  GstBus *bus;

  self->playbin = gst_element_factory_make ("playbin", NULL);
  sink = vg_audio_sink_new ();
  if (!self->playbin || !sink || !uri)
    {
      g_warning ("Voice message: %s", !self->playbin ? "no playbin" : !sink ? "no audio sink" : "no URI for its file");
      if (sink)
        gst_object_unref (gst_object_ref_sink (sink));
      failed (self, !uri ? _("This voice message cannot be played.")
                         : _("This voice message cannot be played: GStreamer is missing."));
      return;
    }
  gst_object_ref_sink (self->playbin);
  /* sound only */
  g_object_set (self->playbin, "uri", uri, "audio-sink", sink, "flags", (1 << 1) | (1 << 4), NULL);
  bus = gst_element_get_bus (self->playbin);
  self->bus_watch = gst_bus_add_watch (bus, on_bus, self);
  gst_object_unref (bus);
  self->prerolled = FALSE;
  if (gst_element_set_state (self->playbin, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE)
    {
      g_warning ("Voice message: it did not start");
      failed (self, _("This voice message cannot be played."));
      return;
    }
  g_message ("Voice message: playing");
  self->playing = TRUE;
  self->tick = g_timeout_add (100, on_tick, self);
  notify (self);
}

static void
on_file (VgStore *store, int id, VgVoice *self)
{
  const VgFileInfo *file;

  if (!self->file_id || id != self->file_id)
    return;
  file = vg_store_get_file (store, id);
  if (!file)
    return;
  if (file->complete && *file->path)
    {
      self->file_id = 0;
      g_message ("Voice message: downloaded");
      play_path (self, file->path);
    }
  else if (file->active)
    self->download_seen = TRUE;
  else if (self->download_seen)
    {
      /* it stopped short: TDLib could not download it */
      g_warning ("Voice message: its download stopped");
      self->file_id = 0;
      failed (self, _("This voice message could not be downloaded."));
    }
}

static void
mark_listened (VgMessage *message)
{
  JsonObject *req;

  if (message->listened || message->outgoing)
    return;
  message->listened = TRUE;
  vg_message_changed (message);
  /* that it was heard is a read receipt of its own */
  req = vg_req ("openMessageContent");
  json_object_set_int_member (req, "chat_id", message->chat_id);
  json_object_set_int_member (req, "message_id", message->id);
  vg_td_send (vg_store_get_td (vg_app ()->store), req, NULL, NULL);
}

static void
start (VgVoice *self, VgMessage *message, double from)
{
  const VgFileInfo *file;
  gboolean downloaded;

  vg_voice_stop (self);
  gst_init (NULL, NULL);
  g_clear_pointer (&self->error, g_free);
  self->chat = message->chat_id;
  self->message = message->id;
  self->pending_seek = from > 0 ? from : -1;
  mark_listened (message);
  file = vg_store_get_file (self->store, message->file.id);
  if (!file)
    file = &message->file;
  /* downloaded, and still there (not deleted since by Settings > Storage, TDLib's updateFile not here yet) */
  downloaded = file->complete && *file->path && g_file_test (file->path, G_FILE_TEST_IS_REGULAR);
  g_message ("Voice message: asked to play it (%s)", !message->file.id ? "no file"
                                                      : downloaded ? "downloaded" : "to download");
  if (!message->file.id)
    failed (self, _("This voice message cannot be played."));
  else if (downloaded)
    play_path (self, file->path);
  else
    {
      self->file_id = message->file.id;
      self->download_seen = file->active;
      vg_media_download (vg_app ()->media, message->file.id, 32);
      notify (self);
    }
}

void
vg_voice_toggle (VgVoice *self, VgMessage *message)
{
  if (self->message == message->id && self->chat == message->chat_id && (self->playbin || self->file_id))
    {
      if (!self->playbin)
        return;
      self->playing = !self->playing;
      gst_element_set_state (self->playbin, self->playing ? GST_STATE_PLAYING : GST_STATE_PAUSED);
      notify (self);
      return;
    }
  start (self, message, 0);
}

void
vg_voice_seek (VgVoice *self, VgMessage *message, double fraction)
{
  if (self->message == message->id && self->chat == message->chat_id && (self->playbin || self->file_id))
    {
      if (self->playbin && self->prerolled)
        seek_now (self, fraction);
      else
        self->pending_seek = fraction;
      if (self->playbin && !self->playing)
        {
          self->playing = TRUE;
          gst_element_set_state (self->playbin, GST_STATE_PLAYING);
        }
      notify (self);
      return;
    }
  start (self, message, fraction);
}

int
vg_voice_state (VgVoice *self, gint64 chat, gint64 message, double *progress)
{
  if (self->chat != chat || self->message != message || !message)
    return 0;
  if (progress)
    *progress = self->progress;
  return self->playing || self->file_id ? 1 : 2;
}

int
vg_voice_current (VgVoice *self, gint64 *chat, gint64 *message, double *progress)
{
  if (chat)
    *chat = self->chat;
  if (message)
    *message = self->message;
  return vg_voice_state (self, self->chat, self->message, progress);
}

char *
vg_voice_take_error (VgVoice *self, gint64 chat)
{
  if (!self->error || self->error_chat != chat)
    return NULL;
  return g_steal_pointer (&self->error);
}

gulong
vg_voice_connect (VgVoice *self, VgVoiceChanged changed, VgVoiceEnded ended, gpointer data)
{
  Listener l = { ++self->next_id, changed, ended, data };

  g_array_append_val (self->listeners, l);
  return l.id;
}

void
vg_voice_disconnect (VgVoice *self, gulong id)
{
  for (guint i = 0; i < self->listeners->len; i++)
    if (g_array_index (self->listeners, Listener, i).id == id)
      {
        g_array_remove_index (self->listeners, i);
        return;
      }
}

VgVoice *
vg_voice_new (VgStore *store)
{
  VgVoice *self = g_new0 (VgVoice, 1);

  self->store = g_object_ref (store);
  self->listeners = g_array_new (FALSE, FALSE, sizeof (Listener));
  self->pending_seek = -1;
  self->file_handler = g_signal_connect (store, "file-changed", G_CALLBACK (on_file), self);
  return self;
}

void
vg_voice_free (VgVoice *self)
{
  if (!self)
    return;
  vg_voice_stop (self);
  g_signal_handler_disconnect (self->store, self->file_handler);
  g_object_unref (self->store);
  g_array_unref (self->listeners);
  g_free (self->error);
  g_free (self);
}
