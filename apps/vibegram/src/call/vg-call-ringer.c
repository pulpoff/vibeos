/* The sounds of a VibeGram call (vg-call-ringer.h): GStreamer for the ringtone and the tones, feedbackd for the
 * vibration and the ringer mode. */
#include "vg-call-ringer.h"
#include "vg-call-media.h"
#include "vibeos-sounds.h"

#include <gio/gio.h>
#include <gst/gst.h>

#define VIBRATE_ON_MS     1000
#define VIBRATE_PERIOD_MS 2000
#define RINGBACK_ON_MS    1000
#define RINGBACK_OFF_MS   3000
#define BEEP_MS           200
#define BEEPS             3
#define TONE_VOLUME       0.08      /* the ringback and the beeps: quiet, at the ear or on the table */

/* playbin's GstPlayFlags: audio, with its own volume */
#define PLAY_FLAG_AUDIO       (1 << 1)
#define PLAY_FLAG_SOFT_VOLUME (1 << 4)

typedef enum { MODE_RING, MODE_VIBRATE, MODE_SILENT } Mode;

struct _VgCallRinger {
  GSettings  *phone;          /* vibeos.Dialer: the ringtone, its volume, "Also vibrate for calls"; or NULL */
  GSettings  *feedback;       /* org.sigxcpu.feedbackd: the ringer mode; or NULL */
  gboolean    ringing, ringback;
  GstElement *player;         /* the ringtone */
  guint       player_watch;
  guint       vibrate_id;
  GstElement *tone;           /* the ringback and the beeps */
  guint       tone_id;
  guint       beeps_left;
  gboolean    tone_on;
};

static GSettings *
settings_if_there (const char *schema)
{
  GSettingsSchemaSource *source = g_settings_schema_source_get_default ();
  g_autoptr (GSettingsSchema) found = source ? g_settings_schema_source_lookup (source, schema, TRUE) : NULL;

  return found ? g_settings_new (schema) : NULL;
}

static Mode
mode (VgCallRinger *self)
{
  g_autofree char *profile = self->feedback ? g_settings_get_string (self->feedback, "profile") : NULL;

  if (g_strcmp0 (profile, "silent") == 0)
    return MODE_SILENT;
  if (g_strcmp0 (profile, "quiet") == 0)
    return MODE_VIBRATE;
  return MODE_RING;
}

static GstElement *
sink_new (void)
{
  GstElement *sink;

  if (vg_call_media_test_mode ())
    return gst_element_factory_make ("fakesink", NULL);
  sink = gst_element_factory_make ("pulsesink", NULL);
  if (sink)
    {
      g_autoptr (GstStructure) props = gst_structure_new ("props", "media.role", G_TYPE_STRING, "phone",
                                                         "application.id", G_TYPE_STRING, "vibeos.VibeGram", NULL);

      g_object_set (sink, "stream-properties", props, NULL);
    }
  return sink;
}

/* ---- the vibration ---- */

static void
vibrate (void)
{
  g_autoptr (GDBusConnection) bus = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, NULL);
  GVariantBuilder pattern;

  if (!bus)
    return;
  g_variant_builder_init (&pattern, G_VARIANT_TYPE ("a(du)"));
  g_variant_builder_add (&pattern, "(du)", 1.0, (guint32) VIBRATE_ON_MS);
  g_dbus_connection_call (bus, "org.sigxcpu.Feedback", "/org/sigxcpu/Feedback", "org.sigxcpu.Feedback.Haptic",
                          "Vibrate", g_variant_new ("(sa(du))", "vibeos.VibeGram", &pattern), NULL,
                          G_DBUS_CALL_FLAGS_NO_AUTO_START, -1, NULL, NULL, NULL);
}

static gboolean
vibrate_step (gpointer data)
{
  vibrate ();
  return G_SOURCE_CONTINUE;
}

/* ---- the ringtone ---- */

static gboolean
on_player_message (GstBus *bus, GstMessage *m, gpointer data)
{
  VgCallRinger *self = data;

  if (GST_MESSAGE_TYPE (m) == GST_MESSAGE_EOS && self->player)
    gst_element_seek_simple (self->player, GST_FORMAT_TIME, GST_SEEK_FLAG_FLUSH, 0);   /* again, until answered */
  else if (GST_MESSAGE_TYPE (m) == GST_MESSAGE_ERROR)
    {
      g_autoptr (GError) error = NULL;

      gst_message_parse_error (m, &error, NULL);
      g_message ("[call] the ringtone does not play: %s", error ? error->message : "?");
    }
  return G_SOURCE_CONTINUE;
}

static void
stop_player (VgCallRinger *self)
{
  g_clear_handle_id (&self->player_watch, g_source_remove);
  if (self->player)
    {
      gst_element_set_state (self->player, GST_STATE_NULL);
      g_clear_object (&self->player);
    }
}

static void
play_ringtone (VgCallRinger *self)
{
  g_autofree char *setting = self->phone ? g_settings_get_string (self->phone, "ringtone") : g_strdup ("default");
  g_autofree char *uri = vibeos_sounds_resolve (VIBEOS_SOUND_RINGTONE, setting, "none");
  double volume = self->phone ? g_settings_get_double (self->phone, "ring-volume") : 1.0;
  GstElement *sink;
  g_autoptr (GstBus) bus = NULL;

  if (!uri || volume <= 0)
    return;   /* "None", or no ringtone installed: it rings silent (and vibrates) */
  self->player = gst_element_factory_make ("playbin", "vg-ringer");
  if (!self->player)
    return;
  gst_object_ref_sink (self->player);
  sink = sink_new ();
  if (sink)
    g_object_set (self->player, "audio-sink", sink, NULL);
  g_object_set (self->player, "uri", uri, "flags", PLAY_FLAG_AUDIO | PLAY_FLAG_SOFT_VOLUME,
                "volume", CLAMP (volume, 0.0, 1.0), NULL);
  bus = gst_element_get_bus (self->player);
  self->player_watch = gst_bus_add_watch (bus, on_player_message, self);
  gst_element_set_state (self->player, GST_STATE_PLAYING);
}

void
vg_call_ringer_ring (VgCallRinger *self, gboolean on)
{
  Mode m;

  if (!self || self->ringing == on)
    return;
  self->ringing = on;
  if (!on)
    {
      stop_player (self);
      g_clear_handle_id (&self->vibrate_id, g_source_remove);
      return;
    }
  m = mode (self);
  if (m == MODE_RING)
    play_ringtone (self);
  if (m == MODE_VIBRATE || (m == MODE_RING && (!self->phone || g_settings_get_boolean (self->phone,
                                                                                        "vibrate-when-ringing"))))
    {
      vibrate ();
      self->vibrate_id = g_timeout_add (VIBRATE_PERIOD_MS, vibrate_step, self);
    }
  g_message ("[call] ringing (%s)", m == MODE_RING ? "ring" : m == MODE_VIBRATE ? "vibrate" : "mute");
}

gboolean
vg_call_ringer_ringing (VgCallRinger *self)
{
  return self && self->ringing;
}

/* ---- the tones ---- */

static void
tone_set (VgCallRinger *self, gboolean on)
{
  g_autoptr (GstElement) vol = self->tone ? gst_bin_get_by_name (GST_BIN (self->tone), "vol") : NULL;

  self->tone_on = on;
  if (vol)
    g_object_set (vol, "mute", !on, NULL);
}

static void
stop_tone (VgCallRinger *self)
{
  g_clear_handle_id (&self->tone_id, g_source_remove);
  self->ringback = FALSE;
  self->beeps_left = 0;
  if (self->tone)
    {
      gst_element_set_state (self->tone, GST_STATE_NULL);
      g_clear_object (&self->tone);
    }
}

static gboolean
start_tone (VgCallRinger *self)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *description = g_strdup_printf (
    "audiotestsrc wave=sine freq=425 volume=%g is-live=true ! audioconvert ! audioresample ! volume name=vol mute=true"
    " ! %s name=sink", TONE_VOLUME, vg_call_media_test_mode () ? "fakesink" : "pulsesink");
  g_autoptr (GstElement) sink = NULL;

  self->tone = gst_parse_launch (description, &error);
  if (!self->tone)
    {
      g_message ("[call] no tones: %s", error ? error->message : "?");
      return FALSE;
    }
  gst_object_ref_sink (self->tone);
  sink = gst_bin_get_by_name (GST_BIN (self->tone), "sink");
  if (sink && !vg_call_media_test_mode ())
    {
      g_autoptr (GstStructure) props = gst_structure_new ("props", "media.role", G_TYPE_STRING, "phone",
                                                         "application.id", G_TYPE_STRING, "vibeos.VibeGram", NULL);

      g_object_set (sink, "stream-properties", props, NULL);
    }
  gst_element_set_state (self->tone, GST_STATE_PLAYING);
  return TRUE;
}

static gboolean
ringback_step (gpointer data)
{
  VgCallRinger *self = data;

  tone_set (self, !self->tone_on);
  self->tone_id = g_timeout_add (self->tone_on ? RINGBACK_ON_MS : RINGBACK_OFF_MS, ringback_step, self);
  return G_SOURCE_REMOVE;
}

void
vg_call_ringer_ringback (VgCallRinger *self, gboolean on)
{
  if (!self || self->ringback == on)
    return;
  stop_tone (self);
  if (!on || !start_tone (self))
    return;
  self->ringback = TRUE;
  tone_set (self, TRUE);
  self->tone_id = g_timeout_add (RINGBACK_ON_MS, ringback_step, self);
}

static gboolean
beep_step (gpointer data)
{
  VgCallRinger *self = data;

  self->tone_id = 0;
  if (self->tone_on)
    {
      tone_set (self, FALSE);
      if (--self->beeps_left == 0)
        {
          stop_tone (self);
          return G_SOURCE_REMOVE;
        }
    }
  else
    tone_set (self, TRUE);
  self->tone_id = g_timeout_add (BEEP_MS, beep_step, self);
  return G_SOURCE_REMOVE;
}

void
vg_call_ringer_ended (VgCallRinger *self)
{
  if (!self)
    return;
  stop_tone (self);
  if (!start_tone (self))
    return;
  self->beeps_left = BEEPS;
  tone_set (self, TRUE);
  self->tone_id = g_timeout_add (BEEP_MS, beep_step, self);
}

/* ---- the object ---- */

VgCallRinger *
vg_call_ringer_new (void)
{
  VgCallRinger *self = g_new0 (VgCallRinger, 1);

  gst_init_check (NULL, NULL, NULL);
  self->phone = settings_if_there ("vibeos.Dialer");
  self->feedback = settings_if_there ("org.sigxcpu.feedbackd");
  return self;
}

void
vg_call_ringer_free (VgCallRinger *self)
{
  if (!self)
    return;
  vg_call_ringer_ring (self, FALSE);
  stop_tone (self);
  g_clear_object (&self->phone);
  g_clear_object (&self->feedback);
  g_free (self);
}
