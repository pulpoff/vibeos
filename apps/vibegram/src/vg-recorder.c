/* VgRecorder: a voice message or a round video recorded (vg-recorder.h). */
#include "vg-recorder.h"

#include <errno.h>
#include <glib/gi18n.h>
#include <glib/gstdio.h>
#include <gst/gst.h>
#include <math.h>
#include <string.h>

#define LEVEL_NS     (50 * GST_MSECOND)     /* "level" 20 times a second */
#define EOS_TIMEOUT  5                      /* seconds to wait for the file's end after a stop */

struct _VgRecorder {
  GObject       parent;
  VgRecordKind  kind;
  char         *dir, *path;
  GstElement   *pipe, *preview_sink;
  GdkPaintable *preview;
  guint         bus_watch, eos_timeout;
  gint64        started;              /* the monotonic time it began recording, 0 before */
  double        seconds;              /* once stopped: all of it */
  gboolean      stopping, done;
  GArray       *levels;               /* double: the peaks, LEVEL_NS apart */
  GBytes       *waveform;
};

enum { SIG_LEVEL, SIG_FINISHED, SIG_FAILED, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE (VgRecorder, vg_recorder, G_TYPE_OBJECT)

/* ---- what this device has ---- */

static gboolean
test_mode (void)
{
  return g_strcmp0 (g_getenv ("VIBEGRAM_RECORD_TEST"), "1") == 0;
}

static gboolean
has_factory (const char *name)
{
  GstElementFactory *f = gst_element_factory_find (name);

  if (!f)
    return FALSE;
  gst_object_unref (f);
  return TRUE;
}

static gboolean
sandboxed (void)
{
  static int sb = -1;

  if (sb < 0)
    sb = g_file_test ("/.flatpak-info", G_FILE_TEST_EXISTS);
  return sb;
}

/* the S10e, whose microphones the sound server gives as two channels (vg-call-media.c's device ()) */
static gboolean
is_s10e (void)
{
  static int s10e = -1;

  if (s10e < 0)
    {
      g_autofree char *c = NULL;
      gsize len = 0;

      s10e = 0;
      if (g_file_get_contents ("/proc/device-tree/compatible", &c, &len, NULL) ||
          g_file_get_contents ("/sys/firmware/devicetree/base/compatible", &c, &len, NULL))
        s10e = g_strstr_len (c, len, "samsung,beyond0lte") != NULL;
      else if (g_file_get_contents ("/proc/asound/cards", &c, &len, NULL))
        s10e = g_strstr_len (c, len, "[S10e ") != NULL;
    }
  return s10e;
}

/* the microphone, as the calls take it, then mono at 48 kHz */
static char *
mic_description (void)
{
  const char *src;

  if (test_mode ())
    src = "audiotestsrc is-live=true wave=sine freq=440 volume=0.4";
  else if (sandboxed () && has_factory ("pipewiresrc"))
    src = is_s10e () ? "pipewiresrc always-copy=true provide-clock=false ! audio/x-raw,channels=2"
                     : "pipewiresrc always-copy=true provide-clock=false";
  else
    src = is_s10e () ? "pulsesrc buffer-time=300000 latency-time=10000 ! audio/x-raw,channels=2"
                     : "pulsesrc buffer-time=80000 latency-time=10000";
  return g_strdup_printf ("%s ! audioconvert ! audioresample ! audio/x-raw,rate=48000,channels=1"
                          " ! level name=level interval=%" G_GUINT64_FORMAT " post-messages=true ! audioconvert",
                          src, (guint64) LEVEL_NS);
}

static const char *
h264_encoder (void)
{
  if (has_factory ("x264enc"))
    return "x264enc tune=zerolatency speed-preset=veryfast bitrate=1000 key-int-max=60"
           " ! video/x-h264,profile=main";
  if (has_factory ("openh264enc"))
    return "openh264enc bitrate=1000000";
  return NULL;
}

static const char *
aac_encoder (void)
{
  if (has_factory ("avenc_aac"))
    return "avenc_aac bitrate=64000";
  if (has_factory ("voaacenc"))
    return "voaacenc bitrate=64000";
  if (has_factory ("fdkaacenc"))
    return "fdkaacenc bitrate=64000";
  return NULL;
}

/* the cameras, listed once; the front one first */
static GstDevice *
camera (gboolean *front)
{
  static GstDevice *found;
  static gboolean found_front, looked;

  if (!looked)
    {
      GstDeviceMonitor *monitor = gst_device_monitor_new ();
      GList *devices;

      looked = TRUE;
      gst_device_monitor_add_filter (monitor, "Video/Source", NULL);
      if (gst_device_monitor_start (monitor))
        {
          devices = gst_device_monitor_get_devices (monitor);
          for (GList *l = devices; l; l = l->next)
            {
              GstStructure *props = gst_device_get_properties (l->data);
              const char *location = props ? gst_structure_get_string (props, "api.libcamera.location") : NULL;
              g_autofree char *name = g_ascii_strdown (gst_device_get_display_name (l->data), -1);
              gboolean is_front = g_strcmp0 (location, "front") == 0 || strstr (name, "front") != NULL;

              if (!found || (is_front && !found_front))
                {
                  g_clear_object (&found);
                  found = gst_object_ref (l->data);
                  found_front = is_front;
                }
              g_clear_pointer (&props, gst_structure_free);
            }
          g_list_free_full (devices, gst_object_unref);
          gst_device_monitor_stop (monitor);
        }
      gst_object_unref (monitor);
      g_message ("[record] cameras: %s", found ? (found_front ? "front" : "one, not front") : "none");
    }
  *front = found_front;
  return found ? gst_object_ref (found) : NULL;
}

gboolean
vg_recorder_can (VgRecordKind kind)
{
  gboolean front;
  g_autoptr (GstDevice) cam = NULL;

  if (!gst_is_initialized ())
    gst_init (NULL, NULL);
  if (!test_mode () && !has_factory ("pulsesrc") && !has_factory ("pipewiresrc"))
    return FALSE;
  if (!has_factory ("level") || !has_factory ("audioresample"))
    return FALSE;
  if (kind == VG_RECORD_VOICE)
    return has_factory ("opusenc") && has_factory ("oggmux");
  if (!h264_encoder () || !aac_encoder () || !has_factory ("mp4mux") || !has_factory ("aspectratiocrop") ||
      !has_factory ("gtk4paintablesink"))
    return FALSE;
  if (test_mode ())
    return TRUE;
  cam = camera (&front);
  return cam != NULL;
}

/* ---- the waveform ---- */

GBytes *
vg_waveform_pack (const guint8 *samples, guint n)
{
  gsize len = (n * 5 + 7) / 8;
  guint8 *data = g_malloc0 (MAX (len, 1));

  for (guint i = 0; i < n; i++)
    {
      guint bit = i * 5, byte = bit / 8, v = (samples[i] & 31u) << (bit % 8);

      data[byte] |= v & 0xff;
      if (byte + 1 < len)
        data[byte + 1] |= v >> 8;
    }
  return g_bytes_new_take (data, len);
}

void
vg_waveform_from_levels (const double *levels, guint n, guint8 out[VG_WAVEFORM_SAMPLES])
{
  double peaks[VG_WAVEFORM_SAMPLES] = { 0 }, top = 0;

  for (guint i = 0; i < VG_WAVEFORM_SAMPLES; i++)
    {
      guint from = n * i / VG_WAVEFORM_SAMPLES, to = MAX (from + 1, n * (i + 1) / VG_WAVEFORM_SAMPLES);

      for (guint j = from; j < to && j < n; j++)
        peaks[i] = MAX (peaks[i], levels[j]);
      top = MAX (top, peaks[i]);
    }
  for (guint i = 0; i < VG_WAVEFORM_SAMPLES; i++)
    out[i] = top > 0 ? (guint8) CLAMP (round (peaks[i] / top * 31), 0, 31) : 0;
}

/* ---- recording ---- */

static void
finish (VgRecorder *self, const char *failed)
{
  if (self->done)
    return;
  self->done = TRUE;
  g_clear_handle_id (&self->eos_timeout, g_source_remove);
  if (self->started && !self->stopping)
    self->seconds = (g_get_monotonic_time () - self->started) / (double) G_USEC_PER_SEC;
  if (self->pipe)
    gst_element_set_state (self->pipe, GST_STATE_NULL);
  if (failed)
    {
      if (self->path)
        g_unlink (self->path);
      g_signal_emit (self, signals[SIG_FAILED], 0, failed);
      return;
    }
  if (self->kind == VG_RECORD_VOICE)
    {
      guint8 samples[VG_WAVEFORM_SAMPLES];

      vg_waveform_from_levels ((double *) (gpointer) self->levels->data, self->levels->len, samples);
      self->waveform = vg_waveform_pack (samples, VG_WAVEFORM_SAMPLES);
    }
  g_message ("[record] %s finished, %.1f s", self->kind == VG_RECORD_VOICE ? "voice" : "round", self->seconds);
  g_signal_emit (self, signals[SIG_FINISHED], 0);
}

static gboolean
on_eos_timeout (gpointer data)
{
  VgRecorder *self = data;

  self->eos_timeout = 0;
  g_message ("[record] no end of stream after the stop");
  finish (self, _("The recording could not be saved."));
  return G_SOURCE_REMOVE;
}

static void
on_level (VgRecorder *self, const GstStructure *s)
{
  const GValue *peaks = gst_structure_get_value (s, "peak");
  double peak = -100, level;

  /* level's peaks are a GValueArray, one per channel (GStreamer has kept the deprecated type) */
  G_GNUC_BEGIN_IGNORE_DEPRECATIONS
  if (peaks && G_VALUE_TYPE (peaks) == g_value_array_get_type ())
    {
      GValueArray *array = g_value_get_boxed (peaks);

      for (guint i = 0; array && i < array->n_values; i++)
        peak = MAX (peak, g_value_get_double (g_value_array_get_nth (array, i)));
    }
  else if (peaks && GST_VALUE_HOLDS_LIST (peaks))
    for (guint i = 0; i < gst_value_list_get_size (peaks); i++)
      peak = MAX (peak, g_value_get_double (gst_value_list_get_value (peaks, i)));
  G_GNUC_END_IGNORE_DEPRECATIONS
  level = CLAMP (pow (10, peak / 20), 0, 1);
  if (!self->stopping)
    g_array_append_val (self->levels, level);
  g_signal_emit (self, signals[SIG_LEVEL], 0, level);
}

static gboolean
on_bus (GstBus *bus, GstMessage *message, gpointer data)
{
  VgRecorder *self = data;

  switch (GST_MESSAGE_TYPE (message))
    {
    case GST_MESSAGE_ELEMENT:
      {
        const GstStructure *s = gst_message_get_structure (message);

        if (s && gst_structure_has_name (s, "level"))
          on_level (self, s);
      }
      break;
    case GST_MESSAGE_STATE_CHANGED:
      if (GST_MESSAGE_SRC (message) == GST_OBJECT (self->pipe) && !self->started)
        {
          GstState state;

          gst_message_parse_state_changed (message, NULL, &state, NULL);
          if (state == GST_STATE_PLAYING)
            {
              self->started = g_get_monotonic_time ();
              g_message ("[record] recording");
            }
        }
      break;
    case GST_MESSAGE_EOS:
      finish (self, NULL);
      break;
    case GST_MESSAGE_ERROR:
      {
        g_autoptr (GError) error = NULL;

        gst_message_parse_error (message, &error, NULL);
        g_message ("[record] error from %s: %s %d", GST_OBJECT_NAME (GST_MESSAGE_SRC (message)),
                   error ? g_quark_to_string (error->domain) : "?", error ? error->code : 0);
        finish (self, _("The recording could not be made."));
      }
      break;
    default:
      break;
    }
  return G_SOURCE_CONTINUE;
}

static GstElement *
build (VgRecorder *self, GError **error)
{
  g_autofree char *mic = mic_description (), *desc = NULL;
  GstElement *pipe;

  if (self->kind == VG_RECORD_VOICE)
    desc = g_strdup_printf ("%s ! opusenc bitrate=32000 audio-type=voice ! oggmux ! filesink name=sink", mic);
  else
    {
      gboolean front = FALSE;
      g_autoptr (GstDevice) cam = test_mode () ? NULL : camera (&front);
      const char *h264 = h264_encoder (), *aac = aac_encoder ();
      GstElement *src, *vin;

      if (!h264 || !aac || (!cam && !test_mode ()))
        {
          g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, "no camera or encoder");
          return NULL;
        }
      /* the middle square at 30 a second, 384 dp (InstantCameraView's), to the file and to the preview */
      desc = g_strdup_printf (
        "queue name=vin ! videoconvert ! videoscale ! videorate ! video/x-raw,framerate=30/1"
        " ! aspectratiocrop aspect-ratio=1/1 ! videoscale"
        " ! video/x-raw,width=%d,height=%d,pixel-aspect-ratio=1/1%s ! tee name=t"
        " t. ! queue ! videoconvert ! %s ! h264parse ! queue ! mux."
        " t. ! queue max-size-buffers=1 leaky=downstream ! videoconvert ! gtk4paintablesink name=preview sync=false"
        " %s ! %s ! queue ! mux."
        " mp4mux name=mux faststart=true ! filesink name=sink",
        VG_RECORD_ROUND_SIZE, VG_RECORD_ROUND_SIZE, front ? " ! videoflip method=horizontal-flip" : "", h264,
        mic, aac);
      pipe = gst_parse_launch (desc, error);
      if (!pipe)
        return NULL;
      src = cam ? gst_device_create_element (cam, "camera")
                : gst_parse_bin_from_description ("videotestsrc is-live=true pattern=ball"
                                                  " ! capsfilter caps=video/x-raw,width=640,height=480", TRUE,
                                                  NULL);
      vin = gst_bin_get_by_name (GST_BIN (pipe), "vin");
      if (!src || !vin || !gst_bin_add (GST_BIN (pipe), src) || !gst_element_link (src, vin))
        {
          g_clear_object (&vin);
          gst_object_unref (pipe);
          g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED, "the camera did not link");
          return NULL;
        }
      gst_object_unref (vin);
      self->preview_sink = gst_bin_get_by_name (GST_BIN (pipe), "preview");
      if (self->preview_sink)
        g_object_get (self->preview_sink, "paintable", &self->preview, NULL);
      return pipe;
    }
  return gst_parse_launch (desc, error);
}

/* the recordings sent more than a week ago: TDLib has long uploaded them (it keeps its own copy) */
static void
sweep (const char *dir)
{
  g_autoptr (GDir) d = g_dir_open (dir, 0, NULL);
  gint64 old = g_get_real_time () / G_USEC_PER_SEC - 7 * 24 * 3600;
  const char *name;

  while (d && (name = g_dir_read_name (d)))
    {
      g_autofree char *path = g_build_filename (dir, name, NULL);
      GStatBuf st;

      if ((g_str_has_prefix (name, "voice-") || g_str_has_prefix (name, "round-")) && g_stat (path, &st) == 0 &&
          st.st_mtime < old)
        g_unlink (path);
    }
}

gboolean
vg_recorder_start (VgRecorder *self, GError **error)
{
  g_autoptr (GstElement) sink = NULL;
  g_autoptr (GstBus) bus = NULL;
  g_autofree char *name = NULL;

  g_return_val_if_fail (VG_IS_RECORDER (self), FALSE);
  g_return_val_if_fail (!self->pipe, FALSE);
  if (!gst_is_initialized ())
    gst_init (NULL, NULL);
  sweep (self->dir);
  if (g_mkdir_with_parents (self->dir, 0700) != 0)
    {
      g_set_error_literal (error, G_IO_ERROR, g_io_error_from_errno (errno), "no folder for the recording");
      return FALSE;
    }
  name = g_strdup_printf ("%s-%" G_GINT64_FORMAT "%s", self->kind == VG_RECORD_VOICE ? "voice" : "round",
                          g_get_real_time (), self->kind == VG_RECORD_VOICE ? ".ogg" : ".mp4");
  self->path = g_build_filename (self->dir, name, NULL);
  self->pipe = build (self, error);
  if (!self->pipe)
    {
      g_message ("[record] no pipeline: %s", error && *error ? (*error)->message : "?");
      return FALSE;
    }
  sink = gst_bin_get_by_name (GST_BIN (self->pipe), "sink");
  g_object_set (sink, "location", self->path, NULL);
  bus = gst_element_get_bus (self->pipe);
  self->bus_watch = gst_bus_add_watch (bus, on_bus, self);
  if (gst_element_set_state (self->pipe, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED, "the recording did not start");
      g_message ("[record] the pipeline did not start");
      gst_element_set_state (self->pipe, GST_STATE_NULL);
      g_unlink (self->path);
      return FALSE;
    }
  return TRUE;
}

void
vg_recorder_stop (VgRecorder *self, gboolean keep)
{
  g_return_if_fail (VG_IS_RECORDER (self));
  if (self->stopping || self->done || !self->pipe)
    return;
  self->stopping = TRUE;
  self->seconds = self->started ? (g_get_monotonic_time () - self->started) / (double) G_USEC_PER_SEC : 0;
  if (!keep)
    {
      self->done = TRUE;
      gst_element_set_state (self->pipe, GST_STATE_NULL);
      g_unlink (self->path);
      g_message ("[record] cancelled, %.1f s", self->seconds);
      return;
    }
  /* the end of the stream through the encoders and the muxer: the file is complete at the EOS on the bus */
  gst_element_send_event (self->pipe, gst_event_new_eos ());
  self->eos_timeout = g_timeout_add_seconds (EOS_TIMEOUT, on_eos_timeout, self);
}

VgRecordKind
vg_recorder_get_kind (VgRecorder *self)
{
  g_return_val_if_fail (VG_IS_RECORDER (self), VG_RECORD_VOICE);
  return self->kind;
}

double
vg_recorder_get_seconds (VgRecorder *self)
{
  g_return_val_if_fail (VG_IS_RECORDER (self), 0);
  if (self->stopping || self->done || !self->started)
    return self->seconds;
  return (g_get_monotonic_time () - self->started) / (double) G_USEC_PER_SEC;
}

GdkPaintable *
vg_recorder_get_preview (VgRecorder *self)
{
  g_return_val_if_fail (VG_IS_RECORDER (self), NULL);
  return self->preview;
}

const char *
vg_recorder_get_path (VgRecorder *self)
{
  g_return_val_if_fail (VG_IS_RECORDER (self), NULL);
  return self->path;
}

GBytes *
vg_recorder_get_waveform (VgRecorder *self)
{
  g_return_val_if_fail (VG_IS_RECORDER (self), NULL);
  return self->waveform;
}

static void
vg_recorder_dispose (GObject *object)
{
  VgRecorder *self = VG_RECORDER (object);

  g_clear_handle_id (&self->eos_timeout, g_source_remove);
  g_clear_handle_id (&self->bus_watch, g_source_remove);
  if (self->pipe)
    {
      gst_element_set_state (self->pipe, GST_STATE_NULL);
      /* stopped before its end: nothing of it stays (a finished one stays for TDLib to upload) */
      if (!self->done && self->path)
        g_unlink (self->path);
    }
  g_clear_object (&self->preview);
  g_clear_object (&self->preview_sink);
  g_clear_object (&self->pipe);
  G_OBJECT_CLASS (vg_recorder_parent_class)->dispose (object);
}

static void
vg_recorder_finalize (GObject *object)
{
  VgRecorder *self = VG_RECORDER (object);

  g_free (self->dir);
  g_free (self->path);
  g_array_unref (self->levels);
  g_clear_pointer (&self->waveform, g_bytes_unref);
  G_OBJECT_CLASS (vg_recorder_parent_class)->finalize (object);
}

static void
vg_recorder_class_init (VgRecorderClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->dispose = vg_recorder_dispose;
  object_class->finalize = vg_recorder_finalize;
  signals[SIG_LEVEL] = g_signal_new ("level", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                     G_TYPE_NONE, 1, G_TYPE_DOUBLE);
  signals[SIG_FINISHED] = g_signal_new ("finished", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                        NULL, G_TYPE_NONE, 0);
  signals[SIG_FAILED] = g_signal_new ("failed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                      G_TYPE_NONE, 1, G_TYPE_STRING);
}

static void
vg_recorder_init (VgRecorder *self)
{
  self->levels = g_array_new (FALSE, FALSE, sizeof (double));
}

VgRecorder *
vg_recorder_new (VgRecordKind kind, const char *dir)
{
  VgRecorder *self = g_object_new (VG_TYPE_RECORDER, NULL);

  self->kind = kind;
  self->dir = g_strdup (dir);
  return self;
}
