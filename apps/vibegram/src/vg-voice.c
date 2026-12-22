/* VgVoice: voice notes played with GStreamer (vg-voice.h). */
#include "vg-app.h"
#include "vg-voice.h"

#include <gst/gst.h>

typedef struct {
  gulong         id;
  VgVoiceChanged changed;
  gpointer       data;
} Listener;

struct _VgVoice {
  VgStore    *store;
  GstElement *playbin;
  guint       bus_watch, tick;
  gint64      chat, message;
  int         file_id;        /* waiting for its download */
  gboolean    playing;
  double      progress;
  GArray     *listeners;
  gulong      next_id, file_handler;
};

static void
notify (VgVoice *self)
{
  for (guint i = 0; i < self->listeners->len; i++)
    {
      Listener *l = &g_array_index (self->listeners, Listener, i);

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
  if (self->message)
    {
      self->playing = FALSE;
      self->progress = 0;
      notify (self);
    }
  self->chat = self->message = 0;
  self->file_id = 0;
}

static gboolean
on_bus (GstBus *bus, GstMessage *message, gpointer data)
{
  VgVoice *self = data;

  switch (GST_MESSAGE_TYPE (message))
    {
    case GST_MESSAGE_EOS:
      vg_voice_stop (self);
      break;
    case GST_MESSAGE_ERROR:
      {
        g_autoptr (GError) error = NULL;

        gst_message_parse_error (message, &error, NULL);
        /* not the error's text: GStreamer puts the file's name in it */
        g_warning ("Voice message: it could not be played (%s %d)", g_quark_to_string (error->domain), error->code);
        vg_voice_stop (self);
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
  GstBus *bus;

  self->playbin = gst_element_factory_make ("playbin", NULL);
  if (!self->playbin)
    {
      g_warning ("Voice message: no playbin");
      vg_voice_stop (self);
      return;
    }
  g_object_set (self->playbin, "uri", uri, NULL);
  {
    /* sound only */
    const char *sink = g_getenv ("VIBEGRAM_AUDIO_SINK");

    if (sink)
      g_object_set (self->playbin, "audio-sink", gst_element_factory_make (sink, NULL), NULL);
    g_object_set (self->playbin, "video-sink", gst_element_factory_make ("fakesink", NULL), NULL);
  }
  bus = gst_element_get_bus (self->playbin);
  self->bus_watch = gst_bus_add_watch (bus, on_bus, self);
  gst_object_unref (bus);
  gst_element_set_state (self->playbin, GST_STATE_PLAYING);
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
  if (file && file->complete && *file->path)
    {
      self->file_id = 0;
      play_path (self, file->path);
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
  /* that it was heard is a read receipt of its own: not in ghost mode */
  if (vg_ghost_read ())
    return;
  req = vg_req ("openMessageContent");
  json_object_set_int_member (req, "chat_id", message->chat_id);
  json_object_set_int_member (req, "message_id", message->id);
  vg_td_send (vg_store_get_td (vg_app ()->store), req, NULL, NULL);
}

void
vg_voice_toggle (VgVoice *self, VgMessage *message)
{
  const VgFileInfo *file;

  if (self->message == message->id && self->chat == message->chat_id && (self->playbin || self->file_id))
    {
      if (!self->playbin)
        return;
      self->playing = !self->playing;
      gst_element_set_state (self->playbin, self->playing ? GST_STATE_PLAYING : GST_STATE_PAUSED);
      notify (self);
      return;
    }
  vg_voice_stop (self);
  gst_init (NULL, NULL);
  self->chat = message->chat_id;
  self->message = message->id;
  mark_listened (message);
  file = vg_store_get_file (self->store, message->file.id);
  if (!file)
    file = &message->file;
  if (file->complete && *file->path)
    play_path (self, file->path);
  else
    {
      self->file_id = message->file.id;
      vg_media_download (vg_app ()->media, message->file.id, 32);
      notify (self);
    }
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

gulong
vg_voice_connect (VgVoice *self, VgVoiceChanged changed, gpointer data)
{
  Listener l = { ++self->next_id, changed, data };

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
  g_free (self);
}
