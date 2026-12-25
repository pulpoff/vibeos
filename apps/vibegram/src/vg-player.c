/* VgPlayer: a video played in the app (vg-player.h). */
#include "vg-player.h"

#include "vg-stream.h"
#include "vg-voice.h"

#include <glib/gi18n.h>
#include <gst/gst.h>
#include <string.h>

/* playbin's flags */
#define PLAY_FLAG_VIDEO       (1 << 0)
#define PLAY_FLAG_AUDIO       (1 << 1)
#define PLAY_FLAG_SOFT_VOLUME (1 << 4)

/* streaming: how long the source may wait for TDLib before the video pauses to load, and how much must be there
 * ahead of it to go on */
#define WAIT_BEFORE_PAUSE (300 * 1000)
#define AHEAD_TO_GO_ON    (1024 * 1024)

struct _VgPlayer {
  VgStore         *store;
  VgFileInfo       file;
  gboolean         loop, muted;
  VgPlayerChanged  changed;
  gpointer         data;

  GstElement      *playbin, *sink;  /* sink: gtk4paintablesink, inside a glsinkbin or not */
  GdkPaintable    *paintable;
  VgStream        *stream;
  guint            bus_watch, tick;
  /* the attempts: the hardware's decoders left out after they failed, then GL left out */
  gboolean         software, no_gl;
  gboolean         gl;              /* this attempt has GStreamer's GL upload the frames (glsinkbin) */
  gboolean         used_hardware;   /* this attempt has a hardware decoder (set on GStreamer's threads) */
  GMutex           lock;
  char            *decoder;         /* under lock */

  gboolean         wanted, prerolled, ended, buffering;
  gint64           buffering_since;
  double           pending_seek;    /* < 0: none */
  double           position, duration;
  char            *error;
  guint64          rendered, dropped;  /* of the attempts before this one */
};

static void build (VgPlayer *self);

static void
notify (VgPlayer *self)
{
  if (self->changed)
    self->changed (self->data);
}

/* ---- the decoder ---- */

static gboolean
is_hardware (GstElementFactory *factory)
{
  const char *klass = gst_element_factory_get_metadata (factory, GST_ELEMENT_METADATA_KLASS);

  return klass && strstr (klass, "Decoder") && strstr (klass, "Hardware");
}

static void
on_element_added (GstBin *bin, GstBin *sub_bin, GstElement *element, VgPlayer *self)
{
  GstElementFactory *factory = gst_element_get_factory (element);
  const char *klass = factory ? gst_element_factory_get_metadata (factory, GST_ELEMENT_METADATA_KLASS) : NULL;

  if (!klass || !strstr (klass, "Decoder") || !strstr (klass, "Video"))
    return;
  g_mutex_lock (&self->lock);
  g_free (self->decoder);
  self->decoder = g_strdup (gst_plugin_feature_get_name (GST_PLUGIN_FEATURE (factory)));
  if (is_hardware (factory))
    self->used_hardware = TRUE;
  g_mutex_unlock (&self->lock);
}

/* the hardware's video decoders left out of autoplugging, in this process, from now on */
static void
demote_hardware (void)
{
  GList *factories = gst_element_factory_list_get_elements (GST_ELEMENT_FACTORY_TYPE_DECODER |
                                                            GST_ELEMENT_FACTORY_TYPE_MEDIA_VIDEO, GST_RANK_NONE);

  for (GList *l = factories; l; l = l->next)
    if (is_hardware (l->data))
      gst_plugin_feature_set_rank (l->data, GST_RANK_NONE);
  gst_plugin_feature_list_free (factories);
}

/* ---- the pipeline ---- */

static void
take_stats (VgPlayer *self)
{
  GstStructure *stats = NULL;
  guint64 rendered = 0, dropped = 0;

  if (!self->sink)
    return;
  g_object_get (self->sink, "stats", &stats, NULL);
  if (stats)
    {
      gst_structure_get_uint64 (stats, "rendered", &rendered);
      gst_structure_get_uint64 (stats, "dropped", &dropped);
      gst_structure_free (stats);
    }
  self->rendered += rendered;
  self->dropped += dropped;
}

static void
tear_down (VgPlayer *self)
{
  g_clear_handle_id (&self->bus_watch, g_source_remove);
  /* the stream let go first, so that a source waiting for TDLib returns */
  g_clear_pointer (&self->stream, vg_stream_free);
  if (self->playbin)
    {
      take_stats (self);
      gst_element_set_state (self->playbin, GST_STATE_NULL);
      gst_clear_object (&self->playbin);
    }
  gst_clear_object (&self->sink);
}

static void
fail (VgPlayer *self, const char *error)
{
  g_free (self->error);
  self->error = g_strdup (error);
  self->wanted = FALSE;
  tear_down (self);
  notify (self);
}

static void
on_stream_changed (gpointer data)
{
  notify (data);
}

static void
on_source_setup (GstElement *playbin, GstElement *source, VgPlayer *self)
{
  if (self->stream && g_str_equal (G_OBJECT_TYPE_NAME (source), "GstAppSrc"))
    vg_stream_attach (self->stream, source);
}

static void restart (VgPlayer *self);

static gboolean
on_bus (GstBus *bus, GstMessage *message, gpointer data)
{
  VgPlayer *self = data;

  switch (GST_MESSAGE_TYPE (message))
    {
    case GST_MESSAGE_EOS:
      if (self->loop)
        gst_element_seek_simple (self->playbin, GST_FORMAT_TIME, GST_SEEK_FLAG_FLUSH, 0);
      else
        {
          self->ended = TRUE;
          self->wanted = FALSE;
          self->position = self->duration;
          gst_element_set_state (self->playbin, GST_STATE_PAUSED);
          notify (self);
        }
      break;
    case GST_MESSAGE_ERROR:
      {
        g_autoptr (GError) error = NULL;
        gboolean hardware;

        gst_message_parse_error (message, &error, NULL);
        /* not the error's text: GStreamer puts the file's name in it */
        g_warning ("Video: it could not be played (%s %d)%s", g_quark_to_string (error->domain), error->code,
                   self->software ? "" : ", trying again");
        g_mutex_lock (&self->lock);
        hardware = self->used_hardware;
        g_mutex_unlock (&self->lock);
        if (!self->software && hardware)
          {
            self->software = TRUE;
            demote_hardware ();
            restart (self);
          }
        else if (self->gl && !self->no_gl)
          {
            self->no_gl = TRUE;
            self->software = TRUE;
            demote_hardware ();
            restart (self);
          }
        else if (g_error_matches (error, GST_CORE_ERROR, GST_CORE_ERROR_MISSING_PLUGIN) ||
                 g_error_matches (error, GST_STREAM_ERROR, GST_STREAM_ERROR_CODEC_NOT_FOUND) ||
                 g_error_matches (error, GST_STREAM_ERROR, GST_STREAM_ERROR_TYPE_NOT_FOUND))
          fail (self, _("This video cannot be played: there is no decoder for its format on this device."));
        else
          fail (self, _("This video cannot be played."));
        return G_SOURCE_REMOVE;
      }
    case GST_MESSAGE_ASYNC_DONE:
      if (!self->prerolled)
        {
          self->prerolled = TRUE;
          if (self->pending_seek >= 0)
            {
              gst_element_seek_simple (self->playbin, GST_FORMAT_TIME,
                                       GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_KEY_UNIT | GST_SEEK_FLAG_SNAP_NEAREST,
                                       (gint64) (self->pending_seek * GST_SECOND));
              self->pending_seek = -1;
            }
          if (self->wanted && !self->buffering)
            gst_element_set_state (self->playbin, GST_STATE_PLAYING);
        }
      notify (self);
      break;
    case GST_MESSAGE_DURATION_CHANGED:
      notify (self);
      break;
    case GST_MESSAGE_ELEMENT:
      {
        /* no decoder at all for the video (playbin would go on with the sound alone, and the video "end" behind its
         * still): said as a failure. GStreamer's missing-plugin message, read without libgstpbutils */
        const GstStructure *s = gst_message_get_structure (message);
        GstCaps *caps = NULL;
        gboolean video = FALSE;

        if (!s || !gst_structure_has_name (s, "missing-plugin") ||
            g_strcmp0 (gst_structure_get_string (s, "type"), "decoder") != 0 ||
            !gst_structure_get (s, "detail", GST_TYPE_CAPS, &caps, NULL))
          break;
        if (caps && gst_caps_get_size (caps) > 0)
          video = g_str_has_prefix (gst_structure_get_name (gst_caps_get_structure (caps, 0)), "video/");
        gst_clear_caps (&caps);
        if (!video)
          break;
        g_warning ("Video: there is no decoder for its video");
        fail (self, _("This video cannot be played: there is no decoder for its format on this device."));
        return G_SOURCE_REMOVE;
      }
    default:
      break;
    }
  return G_SOURCE_CONTINUE;
}

static gboolean
on_tick (gpointer data)
{
  VgPlayer *self = data;
  gint64 position = 0, duration = 0, since = 0;

  if (!self->playbin)
    return G_SOURCE_CONTINUE;
  if (!self->ended && gst_element_query_position (self->playbin, GST_FORMAT_TIME, &position) && position >= 0)
    self->position = (double) position / GST_SECOND;
  if (gst_element_query_duration (self->playbin, GST_FORMAT_TIME, &duration) && duration > 0)
    self->duration = (double) duration / GST_SECOND;
  if (self->stream)
    {
      gint64 now = g_get_monotonic_time ();
      gboolean waiting = vg_stream_waiting (self->stream, &since, NULL);

      if (!self->buffering && waiting && self->prerolled && now - since > WAIT_BEFORE_PAUSE)
        {
          /* to what is not downloaded yet: paused while it loads, rather than played in jerks */
          self->buffering = TRUE;
          self->buffering_since = now;
          gst_element_set_state (self->playbin, GST_STATE_PAUSED);
        }
      else if (self->buffering && (vg_stream_complete (self->stream) || vg_stream_ahead (self->stream) >= AHEAD_TO_GO_ON ||
                                   (!waiting && now - self->buffering_since > 3 * G_USEC_PER_SEC)))
        {
          self->buffering = FALSE;
          if (self->wanted)
            gst_element_set_state (self->playbin, GST_STATE_PLAYING);
        }
    }
  notify (self);
  return G_SOURCE_CONTINUE;
}

static void
build (VgPlayer *self)
{
  const VgFileInfo *known = vg_store_get_file (self->store, self->file.id);
  const VgFileInfo *file = known ? known : &self->file;
  GstElement *video_sink;
  GstBus *bus;
  guint flags;

  self->playbin = gst_element_factory_make ("playbin", NULL);
  /* VIBEGRAM_VIDEO_SINK: another sink (the tests' fakesink, with sync on), and no picture */
  if (g_getenv ("VIBEGRAM_VIDEO_SINK") && *g_getenv ("VIBEGRAM_VIDEO_SINK"))
    {
      self->sink = gst_element_factory_make (g_getenv ("VIBEGRAM_VIDEO_SINK"), NULL);
      if (self->sink && g_object_class_find_property (G_OBJECT_GET_CLASS (self->sink), "sync"))
        g_object_set (self->sink, "sync", TRUE, NULL);
    }
  else
    self->sink = gst_element_factory_make ("gtk4paintablesink", NULL);
  if (!self->playbin || !self->sink)
    {
      fail (self, !self->playbin ? _("This video cannot be played: GStreamer is missing.")
                                 : _("This video cannot be played: GStreamer's GTK 4 video sink "
                                     "(gstreamer1.0-gtk4) is missing."));
      return;
    }
  gst_object_ref_sink (self->playbin);
  gst_object_ref_sink (self->sink);
  g_clear_object (&self->paintable);
  if (g_object_class_find_property (G_OBJECT_GET_CLASS (self->sink), "paintable"))
    g_object_get (self->sink, "paintable", &self->paintable, NULL);
  video_sink = self->sink;
  /* the frames uploaded by GStreamer's GL, in GTK's own GL context, when GTK draws with GL (on the phones) */
  if (!self->no_gl && self->paintable && g_strcmp0 (g_getenv ("VIBEGRAM_VIDEO_GL"), "0") != 0 &&
      g_object_class_find_property (G_OBJECT_GET_CLASS (self->paintable), "gl-context"))
    {
      g_autoptr (GObject) context = NULL;

      g_object_get (self->paintable, "gl-context", &context, NULL);
      if (context && (video_sink = gst_element_factory_make ("glsinkbin", NULL)))
        g_object_set (video_sink, "sink", self->sink, NULL);
      else
        video_sink = self->sink;
    }
  self->gl = video_sink != self->sink;
  flags = PLAY_FLAG_VIDEO | (self->muted ? 0 : PLAY_FLAG_AUDIO | PLAY_FLAG_SOFT_VOLUME);
  g_object_set (self->playbin, "flags", flags, "video-sink", video_sink, NULL);
  if (!self->muted)
    g_object_set (self->playbin, "audio-sink", vg_audio_sink_new (), NULL);
  g_signal_connect (self->playbin, "deep-element-added", G_CALLBACK (on_element_added), self);
  if (file->complete && *file->path && g_file_test (file->path, G_FILE_TEST_IS_REGULAR))
    {
      g_autofree char *uri = g_filename_to_uri (file->path, NULL, NULL);

      g_object_set (self->playbin, "uri", uri, NULL);
    }
  else
    {
      self->stream = vg_stream_new (self->store, file, on_stream_changed, self);
      g_signal_connect (self->playbin, "source-setup", G_CALLBACK (on_source_setup), self);
      g_object_set (self->playbin, "uri", "appsrc://", NULL);
    }
  bus = gst_element_get_bus (self->playbin);
  self->bus_watch = gst_bus_add_watch (bus, on_bus, self);
  gst_object_unref (bus);
  self->prerolled = FALSE;
  self->used_hardware = FALSE;
  if (gst_element_set_state (self->playbin, GST_STATE_PAUSED) == GST_STATE_CHANGE_FAILURE && !self->error)
    fail (self, _("This video cannot be played."));
}

/* again from where it was, after a failure */
static void
restart (VgPlayer *self)
{
  if (self->position > 0.5)
    self->pending_seek = self->position;
  tear_down (self);
  build (self);
  notify (self);
}

VgPlayer *
vg_player_new (VgStore *store, const VgFileInfo *file, gboolean loop, gboolean muted, VgPlayerChanged changed,
               gpointer data)
{
  VgPlayer *self = g_new0 (VgPlayer, 1);

  gst_init (NULL, NULL);
  g_mutex_init (&self->lock);
  self->store = g_object_ref (store);
  vg_file_info_copy (&self->file, file);
  self->loop = loop;
  self->muted = muted;
  self->changed = changed;
  self->data = data;
  self->pending_seek = -1;
  self->wanted = TRUE;
  self->software = g_strcmp0 (g_getenv ("VIBEGRAM_VIDEO_SOFTWARE"), "1") == 0;
  if (self->software)
    demote_hardware ();
  build (self);
  self->tick = g_timeout_add (100, on_tick, self);
  return self;
}

void
vg_player_free (VgPlayer *self)
{
  if (!self)
    return;
  self->changed = NULL;
  g_clear_handle_id (&self->tick, g_source_remove);
  tear_down (self);
  if (g_strcmp0 (g_getenv ("VIBEGRAM_VIDEO_STATS"), "1") == 0)
    g_printerr ("VibeGram video: decoder %s%s, %" G_GUINT64_FORMAT " frames shown, %" G_GUINT64_FORMAT " dropped\n",
                self->decoder ? self->decoder : "none", self->software ? " (software only)" : "", self->rendered,
                self->dropped);
  g_clear_object (&self->paintable);
  g_clear_object (&self->store);
  vg_file_info_clear (&self->file);
  g_free (self->decoder);
  g_free (self->error);
  g_mutex_clear (&self->lock);
  g_free (self);
}

GdkPaintable *
vg_player_get_paintable (VgPlayer *self)
{
  return self->error ? NULL : self->paintable;
}

void
vg_player_play (VgPlayer *self)
{
  if (!self->playbin)
    return;
  self->wanted = TRUE;
  if (self->ended)
    {
      self->ended = FALSE;
      self->position = 0;
      gst_element_seek_simple (self->playbin, GST_FORMAT_TIME, GST_SEEK_FLAG_FLUSH, 0);
    }
  if (self->prerolled && !self->buffering)
    gst_element_set_state (self->playbin, GST_STATE_PLAYING);
  notify (self);
}

void
vg_player_pause (VgPlayer *self)
{
  if (!self->playbin)
    return;
  self->wanted = FALSE;
  gst_element_set_state (self->playbin, GST_STATE_PAUSED);
  notify (self);
}

void
vg_player_toggle (VgPlayer *self)
{
  if (self->wanted)
    vg_player_pause (self);
  else
    vg_player_play (self);
}

void
vg_player_seek (VgPlayer *self, double seconds)
{
  if (!self->playbin)
    return;
  seconds = MAX (0, self->duration > 0 ? MIN (seconds, self->duration) : seconds);
  self->ended = FALSE;
  self->position = seconds;
  if (!self->prerolled)
    {
      self->pending_seek = seconds;
      return;
    }
  gst_element_seek_simple (self->playbin, GST_FORMAT_TIME,
                           GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_KEY_UNIT | GST_SEEK_FLAG_SNAP_NEAREST,
                           (gint64) (seconds * GST_SECOND));
  notify (self);
}

VgPlayerState
vg_player_get_state (VgPlayer *self)
{
  if (self->error)
    return VG_PLAYER_FAILED;
  if (self->ended)
    return VG_PLAYER_ENDED;
  if (!self->prerolled || self->buffering)
    return VG_PLAYER_LOADING;
  return self->wanted ? VG_PLAYER_PLAYING : VG_PLAYER_PAUSED;
}

gboolean
vg_player_get_wanted (VgPlayer *self)
{
  return self->wanted;
}

double
vg_player_get_position (VgPlayer *self)
{
  return self->position;
}

double
vg_player_get_duration (VgPlayer *self)
{
  return self->duration;
}

double
vg_player_get_downloaded (VgPlayer *self)
{
  if (!self->stream)
    return 1;
  return vg_stream_fraction (self->stream);
}

const char *
vg_player_get_error (VgPlayer *self)
{
  return self->error;
}

const char *
vg_player_get_decoder (VgPlayer *self)
{
  const char *decoder;

  g_mutex_lock (&self->lock);
  decoder = self->decoder;
  g_mutex_unlock (&self->lock);
  return decoder;
}

void
vg_player_get_frames (VgPlayer *self, guint64 *rendered, guint64 *dropped)
{
  GstStructure *stats = NULL;
  guint64 r = 0, d = 0;

  if (self->sink)
    g_object_get (self->sink, "stats", &stats, NULL);
  if (stats)
    {
      gst_structure_get_uint64 (stats, "rendered", &r);
      gst_structure_get_uint64 (stats, "dropped", &d);
      gst_structure_free (stats);
    }
  if (rendered)
    *rendered = self->rendered + r;
  if (dropped)
    *dropped = self->dropped + d;
}

gint64
vg_player_get_streamed (VgPlayer *self)
{
  gint64 bytes = 0;

  if (self->stream)
    vg_stream_get_stats (self->stream, &bytes, NULL);
  return bytes;
}
