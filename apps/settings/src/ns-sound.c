/* Sound and vibration. The media and microphone volumes and the output device through libpulse (PipeWire's pulse
 * server here), connected once at start (ns_sound_init) and followed by its subscription. The sound mode and the
 * vibration strength are feedbackd's settings, which the volume panel, the Phone and the Clock all follow.
 *
 * The sound patterns are the apps' keys: the Phone app (its ringer, apps/dialer/src/ringer.c) plays vibeos.Dialer
 * ringtone at ring-volume, the Clock (alarm-klaxon.c) plays vibeos.Clock default-alarm-ringtone at alarm-volume
 * (both set the speaker to that volume while they ring), and Messages and the shell play vibeos.Shell
 * notification-sound (apps/messaging/src/sms-service.c, extension/notifysound.js). The sounds to pick from are
 * vibeos-sounds' (LineageOS's ringtones, notification sounds and alarm sounds, in sounds/vibeos of the system data
 * dirs), as those apps list and name them (sounds/lib/vibeos-sounds.h).
 *
 * Each slider shows what its value does as Android's do, once the user's finger stops on it or lets go (ns-preview.h):
 * Media volume plays the shell's volume sound on its output (nothing when something already plays there), Ring
 * volume a second of the ringtone by the Phone's call service and Alarm volume a second of the alarm sound by the
 * Clock's service, each at its volume the way a call or an alarm would ring, and Vibration intensity one buzz at the
 * new strength through feedbackd. */
#include "ns-caps.h"
#include "ns-motor.h"
#include "ns-pages.h"
#include "ns-preview.h"
#include "ns-sound.h"
#include "ns-ui.h"
#include "vibeos-sounds.h"

#include <pulse/glib-mainloop.h>
#include <pulse/pulseaudio.h>
#include <stdlib.h>

static pa_context *ctx;
static gboolean ready;

typedef struct {
  GtkWidget *media, *mic, *outs;    /* two scales, the output card */
  char      *sink, *source;         /* the defaults */
  guint32    sink_index;
  guint8     sink_ch, source_ch;
  char      *sink_list;             /* the sinks last listed, to rebuild the card only when they change */
  GPtrArray *names;
  gboolean   syncing;
} Sound;

static Sound *shown;                /* the open page's, or NULL */

static void refresh (void);
static gboolean media_frozen (void);

static void
subscribed (pa_context *c, pa_subscription_event_type_t t, uint32_t idx, void *data)
{
  refresh ();
}

static void
state (pa_context *c, void *data)
{
  pa_context_state_t s = pa_context_get_state (c);
  if (s == PA_CONTEXT_READY) {
    ready = TRUE;
    pa_context_set_subscribe_callback (c, subscribed, NULL);
    pa_operation *o = pa_context_subscribe (c, PA_SUBSCRIPTION_MASK_SINK | PA_SUBSCRIPTION_MASK_SOURCE
                                               | PA_SUBSCRIPTION_MASK_SERVER, NULL, NULL);
    if (o)
      pa_operation_unref (o);
    refresh ();
  } else if (s == PA_CONTEXT_FAILED || s == PA_CONTEXT_TERMINATED) {
    ready = FALSE;
  }
}

void
ns_sound_init (void)
{
  pa_glib_mainloop *ml = pa_glib_mainloop_new (NULL);
  pa_proplist *p = pa_proplist_new ();
  pa_proplist_sets (p, PA_PROP_APPLICATION_ID, "vibeos.Settings");
  ctx = pa_context_new_with_proplist (pa_glib_mainloop_get_api (ml), "Settings", p);
  pa_proplist_free (p);
  pa_context_set_state_callback (ctx, state, NULL);
  pa_context_connect (ctx, NULL, PA_CONTEXT_NOFAIL, NULL);
}

static void
op (pa_operation *o)
{
  if (o)
    pa_operation_unref (o);
}

static double
percent (const pa_cvolume *v, int mute)
{
  return mute ? 0 : 100.0 * pa_cvolume_avg (v) / PA_VOLUME_NORM;
}

static void
show_scale (GtkWidget *scale, double v)
{
  /* not while a finger is on it */
  if (gtk_widget_has_focus (scale) && gtk_widget_get_state_flags (scale) & GTK_STATE_FLAG_ACTIVE)
    return;
  shown->syncing = TRUE;
  gtk_range_set_value (GTK_RANGE (scale), v);
  shown->syncing = FALSE;
}

static void
sink_got (pa_context *c, const pa_sink_info *i, int eol, void *data)
{
  if (eol || !i || !shown)
    return;
  shown->sink_ch = i->volume.channels;
  shown->sink_index = i->index;
  /* not the ring or the alarm volume the Phone or the Clock set the speaker to for a preview, for a moment */
  if (!media_frozen ())
    show_scale (shown->media, percent (&i->volume, i->mute));
}

static void
source_got (pa_context *c, const pa_source_info *i, int eol, void *data)
{
  if (eol || !i || !shown)
    return;
  shown->source_ch = i->volume.channels;
  show_scale (shown->mic, percent (&i->volume, i->mute));
  gtk_widget_set_visible (gtk_widget_get_ancestor (shown->mic, GTK_TYPE_LIST_BOX_ROW), TRUE);
}

static void
out_picked (GtkWidget *row, guint i, gpointer data)
{
  if (shown && i < shown->names->len)
    op (pa_context_set_default_sink (ctx, shown->names->pdata[i], NULL, NULL));
}

/* the output card: a picker when there is more than one place for the sound to go */
static void
sinks_got (pa_context *c, const pa_sink_info *i, int eol, void *data)
{
  static GString *names;
  static GPtrArray *labels;
  if (!names) {
    names = g_string_new (NULL);
    labels = g_ptr_array_new_with_free_func (g_free);
  }
  if (!eol && i) {
    g_string_append_printf (names, "%s\n", i->name);
    g_ptr_array_add (labels, g_strdup (i->description ? i->description : i->name));
    return;
  }
  if (shown && g_strcmp0 (shown->sink_list, names->str)) {
    g_free (shown->sink_list);
    shown->sink_list = g_strdup (names->str);
    g_ptr_array_set_size (shown->names, 0);
    g_auto (GStrv) n = g_strsplit (names->str, "\n", -1);
    guint sel = 0;
    for (guint k = 0; n[k] && *n[k]; k++) {
      if (!g_strcmp0 (n[k], shown->sink))
        sel = k;
      g_ptr_array_add (shown->names, g_strdup (n[k]));
    }
    g_ptr_array_add (labels, NULL);
    ns_group_clear (shown->outs);
    if (shown->names->len > 1)
      ns_row_pick_names (shown->outs, _("Audio will play on"), (const char *const *) labels->pdata, sel, out_picked,
                         NULL);
    else if (labels->len > 1)
      ns_row_info (shown->outs, _("Audio will play on"), labels->pdata[0]);
    ns_group_set_visible (shown->outs, labels->len > 1);
  }
  g_string_truncate (names, 0);
  g_ptr_array_set_size (labels, 0);
}

static void
server_got (pa_context *c, const pa_server_info *i, void *data)
{
  if (!shown || !i)
    return;
  gboolean moved = g_strcmp0 (shown->sink, i->default_sink_name) != 0;
  g_free (shown->sink);
  g_free (shown->source);
  shown->sink = g_strdup (i->default_sink_name);
  shown->source = g_strdup (i->default_source_name);
  if (moved)
    g_clear_pointer (&shown->sink_list, g_free);
  if (shown->sink)
    op (pa_context_get_sink_info_by_name (c, shown->sink, sink_got, NULL));
  if (shown->source)
    op (pa_context_get_source_info_by_name (c, shown->source, source_got, NULL));
  op (pa_context_get_sink_info_list (c, sinks_got, NULL));
}

static void
refresh (void)
{
  if (ready && shown)
    op (pa_context_get_server_info (ctx, server_got, NULL));
}

static void
volume_set (GtkRange *r, gpointer is_mic)
{
  if (!shown || shown->syncing || !ready)
    return;
  const char *name = is_mic ? shown->source : shown->sink;
  guint8 ch = is_mic ? shown->source_ch : shown->sink_ch;
  if (!name || !ch)
    return;
  double p = gtk_range_get_value (r);
  pa_cvolume v;
  pa_cvolume_set (&v, ch, (pa_volume_t) (PA_VOLUME_NORM * p / 100.0));
  if (is_mic) {
    op (pa_context_set_source_volume_by_name (ctx, name, &v, NULL, NULL));
    op (pa_context_set_source_mute_by_name (ctx, name, p < 0.5, NULL, NULL));
  } else {
    op (pa_context_set_sink_volume_by_name (ctx, name, &v, NULL, NULL));
    op (pa_context_set_sink_mute_by_name (ctx, name, p < 0.5, NULL, NULL));
  }
}

static void
sound_free (Sound *s)
{
  if (shown == s)
    shown = NULL;
  g_free (s->sink);
  g_free (s->source);
  g_free (s->sink_list);
  g_ptr_array_unref (s->names);
  g_free (s);
}

/* ---- sound patterns: the Phone's ringtone, the notification sound, the Clock's alarm sound ---- */

/* A sound the apps can play, as vibeos-sounds lists it: its file's URI, and its title (the index's, from the file's
 * TITLE tag, else the file's name without the extension) */
typedef VibeosSound Tone;

/* ---- the previews: one sound at a time (a picked ringtone, a volume slider's), stopped by the next one and when
 * the picker or the page is left ---- */

/* the Phone's call service (PreviewRingtone: a ringtone played once at the ring volume, the way a call rings; ""
 * stops it) and the Clock's (PlaySound: a sound at the alarm volume for as long as asked; StopSound) */
#define PHONE "vibeos.Dialer.Calls", "/vibeos/Dialer/Calls", "vibeos.Dialer.Calls"
#define CLOCK "vibeos.Clock.Alarms", "/vibeos/Clock/App", "vibeos.Clock.App"
/* the shell's sound for a step of the volume (extension/sounds.js VOLUME_EVENT, from the freedesktop theme) */
#define VOLUME_SOUND "sounds/freedesktop/stereo/audio-volume-change.oga"

typedef struct _Preview Preview;

static GSubprocess *preview;        /* a sound played here: a picked ringtone, the media slider's volume sound */
static guint32 preview_pid;         /* the process of the last one, which is not something else playing */
static NsPreviewSound running;      /* the slider's preview that plays now */
static guint running_end;           /* its time is up */
static guint thaw;                  /* the media slider shows the speaker's volume again */
static guint media_query;           /* the media slider's latest look at what plays on its output */
static gboolean media_busy;
static Preview *waiting;            /* the slider whose preview waits for the speaker to be put back */
static guint handover;

static GDBusConnection *
session_bus (void)
{
  GApplication *app = g_application_get_default ();
  return app ? g_application_get_dbus_connection (app) : NULL;
}

static void
service_call (const char *name, const char *path, const char *iface, const char *method, GVariant *params)
{
  GDBusConnection *bus = session_bus ();
  if (bus)
    g_dbus_connection_call (bus, name, path, iface, method, params, NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL,
                            NULL);
  else if (params)
    g_variant_unref (g_variant_ref_sink (params));
}

static gboolean
thawed (gpointer data)
{
  thaw = 0;
  refresh ();
  return G_SOURCE_REMOVE;
}

static gboolean
media_frozen (void)
{
  return running == NS_PREVIEW_RING || running == NS_PREVIEW_ALARM || thaw;
}

/* what plays stops: the sound played here, the Phone's ringtone, the Clock's alarm sound */
static void
running_stop (void)
{
  if (preview)
    g_subprocess_force_exit (preview);
  g_clear_object (&preview);
  g_clear_handle_id (&running_end, g_source_remove);
  media_query++;
  if (running == NS_PREVIEW_RING)
    service_call (PHONE, "PreviewRingtone", g_variant_new ("(s)", ""));
  else if (running == NS_PREVIEW_ALARM)
    service_call (CLOCK, "StopSound", NULL);
  if (running == NS_PREVIEW_RING || running == NS_PREVIEW_ALARM) {
    /* the app puts the speaker back; the media slider shows it once it has */
    g_clear_handle_id (&thaw, g_source_remove);
    thaw = g_timeout_add (NS_PREVIEW_HANDOVER_MS, thawed, NULL);
  }
  running = NS_PREVIEW_NONE;
}

static void
preview_stop (void)
{
  running_stop ();
  g_clear_handle_id (&handover, g_source_remove);
  waiting = NULL;
}

static void
preview_page_left (GtkWidget *page, gpointer data)
{
  preview_stop ();
}

static void
sound_back (NsPage *page)
{
  preview_stop ();
}

/* @path played here, on the output named @sink (NULL for the default one) */
static void
play_here (const char *path, const char *sink)
{
  g_autofree char *pw = g_find_program_in_path ("pw-play");
  if (sink)
    preview = g_subprocess_new (G_SUBPROCESS_FLAGS_NONE, NULL, pw ? "pw-play" : "paplay", pw ? "--target" : "-d",
                                sink, path, NULL);
  else
    preview = g_subprocess_new (G_SUBPROCESS_FLAGS_NONE, NULL, pw ? "pw-play" : "paplay", path, NULL);
  const char *id = preview ? g_subprocess_get_identifier (preview) : NULL;
  if (id)
    preview_pid = (guint32) strtoul (id, NULL, 10);
}

static void
preview_play (const char *uri)
{
  preview_stop ();
  g_autofree char *path = g_filename_from_uri (uri, NULL, NULL);
  if (path)
    play_here (path, NULL);
}

/* ---- the sliders' previews (ns-preview.h) ---- */

struct _Preview {
  GtkRange       *range;
  NsPreviewSound  sound;        /* what it plays; NONE for Vibration intensity, which buzzes */
  GSettings      *settings;     /* the key's: the Phone's, for its ringtone */
  NsSettle        settle;
  guint           timer;
};

static gint64
now_ms (void)
{
  return g_get_monotonic_time () / 1000;
}

/* One buzz at the slider's strength. feedbackd reads max-haptic-strength from dconf for each vibration it plays and
 * caps it at that: the binding has written the new value, and g_settings_sync waits until dconf has it, so the
 * buzz is felt as everything else will vibrate now. Through feedbackd's Haptic, as the Phone and the Clock vibrate
 * (and so not in Mute, where feedbackd vibrates for nobody). */
static void
buzz (Preview *p)
{
  double strength = ns_preview_strength (gtk_range_get_value (p->range));
  GDBusConnection *bus = session_bus ();
  if (strength <= 0 || !bus || !ns_motor_present ())
    return;
  g_settings_sync ();
  GVariantBuilder steps;
  g_variant_builder_init (&steps, G_VARIANT_TYPE ("a(du)"));
  g_variant_builder_add (&steps, "(du)", strength, (guint32) NS_PREVIEW_BUZZ_MS);
  g_dbus_connection_call (bus, "org.sigxcpu.Feedback", "/org/sigxcpu/Feedback", "org.sigxcpu.Feedback.Haptic",
                          "Vibrate", g_variant_new ("(sa(du))", "vibeos.Settings", &steps), NULL,
                          G_DBUS_CALL_FLAGS_NO_AUTO_START, -1, NULL, NULL, NULL);
}

static gboolean
running_ended (gpointer data)
{
  running_end = 0;
  running_stop ();
  return G_SOURCE_REMOVE;
}

static void
running_for (NsPreviewSound sound)
{
  running = sound;
  running_end = g_timeout_add (NS_PREVIEW_SOUND_MS, running_ended, NULL);
}

/* the shell's volume sound on the media slider's output, at the volume the slider just gave it */
static void
media_play (void)
{
  if (!shown || !shown->sink)
    return;
  g_autofree char *file = NULL;
  const char *const *dirs = g_get_system_data_dirs ();
  for (guint i = 0; dirs[i] && !file; i++) {
    char *f = g_build_filename (dirs[i], VOLUME_SOUND, NULL);
    if (g_file_test (f, G_FILE_TEST_IS_REGULAR))
      file = f;
    else
      g_free (f);
  }
  if (!file)
    return;
  play_here (file, shown->sink);
  running_for (NS_PREVIEW_MEDIA);
}

/* what plays on the media slider's output: something already does (music, a video), and the user hears it at the
 * new volume, or nothing does and the volume sound plays */
static void
media_inputs_got (pa_context *c, const pa_sink_input_info *i, int eol, void *data)
{
  if (GPOINTER_TO_UINT (data) != media_query)
    return;
  if (!eol && i) {
    if (shown && i->sink == shown->sink_index) {
      const char *pid = pa_proplist_gets (i->proplist, PA_PROP_APPLICATION_PROCESS_ID);
      if (ns_preview_stream_plays (i->corked, pa_proplist_gets (i->proplist, PA_PROP_MEDIA_ROLE),
                                   pid ? (guint32) strtoul (pid, NULL, 10) : 0, preview_pid))
        media_busy = TRUE;
    }
    return;
  }
  if (eol > 0 && !media_busy)
    media_play ();
}

static void
preview_sound (Preview *p)
{
  /* nothing to hear at 0: a muted output, a silent ring */
  if (gtk_range_get_value (p->range) < 0.5)
    return;
  switch (p->sound) {
  case NS_PREVIEW_MEDIA:
    if (!ready || !shown || !shown->sink)
      return;
    media_busy = FALSE;
    op (pa_context_get_sink_input_info_list (ctx, media_inputs_got, GUINT_TO_POINTER (++media_query)));
    break;
  case NS_PREVIEW_RING: {
    if (!ns_caps_has (NS_CAP_MODEM))
      return;
    g_autofree char *tone = ns_has_key (p->settings, "ringtone") ? g_settings_get_string (p->settings, "ringtone")
                                                                  : NULL;
    const char *uri = ns_preview_ringtone (tone);
    if (!uri)
      return;
    /* the ring volume in dconf first, where the Phone reads it as it sets the speaker; it plays nothing in Vibrate
     * and Mute (no call rings there either) or while a call is on */
    g_settings_sync ();
    service_call (PHONE, "PreviewRingtone", g_variant_new ("(s)", uri));
    running_for (NS_PREVIEW_RING);
    break;
  }
  case NS_PREVIEW_ALARM:
    /* the default alarm sound, as the Clock's own Alarm volume plays it, for as long as Settings asks; it stops by
     * itself if Settings goes */
    g_settings_sync ();
    service_call (CLOCK, "PlaySound", g_variant_new ("(su)", "", (guint32) NS_PREVIEW_SOUND_MS));
    running_for (NS_PREVIEW_ALARM);
    break;
  default:
    break;
  }
}

static gboolean
handed_over (gpointer data)
{
  handover = 0;
  Preview *p = waiting;
  waiting = NULL;
  if (p)
    preview_sound (p);
  return G_SOURCE_REMOVE;
}

/* the slider's preview, now: the buzz at once, a sound after the one before it has stopped */
static void
preview_now (Preview *p)
{
  if (p->sound == NS_PREVIEW_NONE) {
    buzz (p);
    return;
  }
  /* still waiting for the speaker: this one plays then, instead */
  if (handover) {
    waiting = p;
    return;
  }
  /* (`thaw` runs once the Phone or the Clock has had the time to put the speaker back) */
  gboolean wait = ns_preview_waits (running, thaw != 0);
  running_stop ();
  if (!wait) {
    preview_sound (p);
    return;
  }
  waiting = p;
  handover = g_timeout_add (NS_PREVIEW_HANDOVER_MS, handed_over, NULL);
}

static gboolean
preview_timer (gpointer data)
{
  Preview *p = data;
  gint64 wait;
  p->timer = 0;
  if (ns_settle_check (&p->settle, now_ms (), &wait))
    preview_now (p);
  else if (wait > 0)
    p->timer = g_timeout_add ((guint) wait, preview_timer, p);
  return G_SOURCE_REMOVE;
}

/* The user moved the slider: GtkRange emits change-value for a drag, a tap, a key or a scroll, and never for a value
 * set in code (the GSettings binding, the sound server's volume), so neither those nor the page opening preview */
static gboolean
preview_moved (GtkRange *r, GtkScrollType scroll, double value, Preview *p)
{
  ns_settle_moved (&p->settle, now_ms ());
  if (!p->timer)
    p->timer = g_timeout_add (NS_PREVIEW_SETTLE_MS, preview_timer, p);
  return FALSE;
}

static gboolean
preview_released (gpointer data)
{
  Preview *p = data;
  p->timer = 0;
  preview_now (p);
  return G_SOURCE_REMOVE;
}

/* the finger or the pointer let go: the preview once the range has handled the release */
static gboolean
preview_event (GtkEventControllerLegacy *c, GdkEvent *event, Preview *p)
{
  GdkEventType type = gdk_event_get_event_type (event);
  if ((type == GDK_BUTTON_RELEASE || type == GDK_TOUCH_END || type == GDK_TOUCH_CANCEL)
      && ns_settle_released (&p->settle)) {
    g_clear_handle_id (&p->timer, g_source_remove);
    p->timer = g_idle_add (preview_released, p);
  }
  return GDK_EVENT_PROPAGATE;
}

static void
preview_free (Preview *p)
{
  g_clear_handle_id (&p->timer, g_source_remove);
  if (waiting == p)
    waiting = NULL;
  g_free (p);
}

/* @scale previews its value when the user moves it: @sound, or a buzz for NS_PREVIEW_NONE */
static void
preview_wire (GtkWidget *scale, NsPreviewSound sound, GSettings *settings)
{
  Preview *p = g_new0 (Preview, 1);
  p->range = GTK_RANGE (scale);
  p->sound = sound;
  p->settings = settings;
  g_signal_connect (scale, "change-value", G_CALLBACK (preview_moved), p);
  /* the release, seen on its way to the range, before the range's own gestures take it */
  GtkEventController *c = gtk_event_controller_legacy_new ();
  gtk_event_controller_set_propagation_phase (c, GTK_PHASE_CAPTURE);
  g_signal_connect (c, "event", G_CALLBACK (preview_event), p);
  gtk_widget_add_controller (scale, c);
  g_object_set_data_full (G_OBJECT (scale), "ns-preview", p, (GDestroyNotify) preview_free);
}

/* One app's sound setting, a string key: '' (or "default") plays the default sound of its kind, `none` (when the app
 * has that choice) plays nothing, anything else is a sound's URI */
typedef struct {
  GSettings      *s;
  const char     *key;
  VibeosSoundKind kind;
  char           *default_uri;  /* what '' plays (Orion, Argon, Hassium), or NULL when it is not installed */
  const char     *none;         /* the key's value for no sound, or NULL */
  GPtrArray      *tones;        /* the picker's rows after None: the list, and the current sound if not in it */
} ToneKey;

static void
tone_key_free (ToneKey *k)
{
  g_ptr_array_unref (k->tones);
  g_free (k->default_uri);
  g_free (k);
}

static void
tone_picked (GtkWidget *row, guint i, gpointer data)
{
  ToneKey *k = data;
  if (k->none && i == 0) {
    preview_stop ();
    g_settings_set_string (k->s, k->key, k->none);
    return;
  }
  Tone *t = k->tones->pdata[i - (k->none ? 1 : 0)];
  g_settings_set_string (k->s, k->key, t->uri);
  preview_play (t->uri);
}

/* the picker's row for the key's value: None, the default's file when the key is unset, or the URI; G_MAXUINT for
 * a sound that is not in the list */
static guint
tone_index (ToneKey *k)
{
  g_autofree char *cur = g_settings_get_string (k->s, k->key);
  guint first = k->none ? 1 : 0;
  if (k->none && !g_strcmp0 (cur, k->none))
    return 0;
  gboolean unset = !*cur || !g_strcmp0 (cur, "default");
  const char *want = unset ? k->default_uri : cur;
  for (guint i = 0; want && i < k->tones->len; i++) {
    Tone *t = k->tones->pdata[i];
    if (!g_strcmp0 (t->uri, want))
      return i + first;
  }
  return G_MAXUINT;
}

/* The key changed, here or in the app itself (the Phone's own ringtone list, the Clock's): the row shows what is set
 * now. A sound not in the list still gets its title. */
static void
tone_changed (GSettings *s, const char *key, GtkWidget *row)
{
  ToneKey *k = g_object_get_data (G_OBJECT (row), "ns-tone");
  guint at = tone_index (k);
  ns_row_pick_select (row, at);
  if (at == G_MAXUINT) {
    g_autofree char *cur = g_settings_get_string (s, key);
    g_autofree char *title = !*cur || !g_strcmp0 (cur, "default") ? g_strdup (vibeos_sounds_default_title (k->kind))
                                                                   : vibeos_sounds_title (cur);
    ns_row_set_subtitle (row, title);
  }
}

static GtkWidget *
tone_row (GtkWidget *g, const char *title, GSettings *s, const char *key, VibeosSoundKind kind, const char *none)
{
  ToneKey *k = g_new0 (ToneKey, 1);
  k->s = s;
  k->key = key;
  k->kind = kind;
  k->default_uri = vibeos_sounds_default_uri (kind);
  k->none = none;
  k->tones = vibeos_sounds_list (kind);

  /* A sound picked from elsewhere (the Clock's own "Add") gets a row of its own, so the picker shows what is set */
  g_autofree char *cur = g_settings_get_string (s, key);
  if (tone_index (k) == G_MAXUINT && *cur && g_strcmp0 (cur, "default")) {
    Tone *t = g_new0 (Tone, 1);
    t->uri = g_strdup (cur);
    t->title = vibeos_sounds_title (cur);
    g_ptr_array_add (k->tones, t);
  }

  g_autoptr (GPtrArray) labels = g_ptr_array_new ();
  if (none)
    g_ptr_array_add (labels, (gpointer) C_("no sound", "None"));
  for (guint i = 0; i < k->tones->len; i++)
    g_ptr_array_add (labels, ((Tone *) k->tones->pdata[i])->title);
  g_ptr_array_add (labels, NULL);
  GtkWidget *row = ns_row_pick_names (g, title, (const char *const *) labels->pdata, tone_index (k), tone_picked, k);
  g_object_set_data_full (G_OBJECT (row), "ns-tone", k, (GDestroyNotify) tone_key_free);
  /* connected for as long as the row lives: the settings object is the page's and outlives it */
  g_autofree char *signal = g_strconcat ("changed::", key, NULL);
  g_signal_connect_object (s, signal, G_CALLBACK (tone_changed), row, 0);
  return row;
}

/* ---- a 0…1 volume key (the Phone's ring-volume, the Clock's alarm-volume) on a 0…100 slider ---- */

static gboolean
level_get (GValue *value, GVariant *v, gpointer data)
{
  g_value_set_double (value, 100.0 * g_variant_get_double (v));
  return TRUE;
}

static GVariant *
level_set (const GValue *value, const GVariantType *type, gpointer data)
{
  return g_variant_new_double (g_value_get_double (value) / 100.0);
}

static GtkWidget *
level_row (GtkWidget *g, const char *title, const char *icon, GSettings *s, const char *key, NsPreviewSound sound)
{
  GtkWidget *scale;
  GtkWidget *row = ns_row_volume (g, title, icon, 0, 100, 1, &scale);
  g_settings_bind_with_mapping (s, key, gtk_range_get_adjustment (GTK_RANGE (scale)), "value",
                                G_SETTINGS_BIND_DEFAULT, level_get, level_set, NULL, NULL);
  preview_wire (scale, sound, s);
  return row;
}

/* ---- the page ---- */

static const char *const profiles[] = { "full", "quiet", "silent", NULL };
static const char *const profile_labels[] = { N_("Sound"), N_("Vibrate"), N_("Mute"), NULL };

/* "Louder than 100%" moves the end of the media slider at once */
static void
louder_changed (GSettings *snd, const char *key, GtkWidget *media)
{
  gtk_range_set_range (GTK_RANGE (media), 0, g_settings_get_boolean (snd, key) ? 150 : 100);
}

/* The motor, as ns-motor.c reads it: an input device that plays force feedback (which feedbackd's udev rules tag as a
 * vibra and drive), a vibrator LED, or a device feedbackd tagged. A device without one (a tablet with the driver's
 * node but no motor gets none in its device tree) has no Vibration intensity, and has the keyboard and volume
 * sounds on until the user says otherwise. Read once: a motor does not come and go. */
static gboolean
has_vibrator (void)
{
  return ns_motor_present ();
}

/* A switch for a vibeos.Shell sound that has no value of its own until the user sets it: unset, it shows what the
 * shell plays (on with no motor, off with one: extension/sounds.js enabled(); the lock sounds': on for a tablet, off
 * for a phone: extension/locksound.js lockSoundsOn()); a touch of it stores the choice. */
typedef gboolean (*ShellDefault) (void);

typedef struct {
  GSettings *s;
  const char *key;
  GtkWidget *sw;
  ShellDefault dflt;
} ShellSwitch;

static gboolean
default_no_motor (void)
{
  return !has_vibrator ();
}

static gboolean
default_tablet (void)
{
  return ns_is_tablet_device ();
}

static gboolean
shell_switch_value (GSettings *s, const char *key, ShellDefault dflt)
{
  g_autoptr (GVariant) user = g_settings_get_user_value (s, key);
  return user ? g_variant_get_boolean (user) : dflt ();
}

static void
shell_switch_show (GSettings *s, const char *key, ShellSwitch *w)
{
  gboolean on = shell_switch_value (w->s, w->key, w->dflt);
  if (ns_switch_get_active (w->sw) != on)
    ns_switch_quiet (w->sw, on);
}

static void
shell_switch_toggled (GtkWidget *sw, GParamSpec *ps, ShellSwitch *w)
{
  if (ns_switch_syncing (sw))
    return;
  gboolean on = ns_switch_get_active (sw);
  if (on != shell_switch_value (w->s, w->key, w->dflt))
    g_settings_set_boolean (w->s, w->key, on);
}

static void
shell_switch_free (ShellSwitch *w)
{
  g_signal_handlers_disconnect_by_data (w->s, w);
  g_free (w);
}

static GtkWidget *
shell_switch_row (GtkWidget *group, const char *title, GSettings *s, const char *key, ShellDefault dflt)
{
  GtkWidget *row = ns_row_switch (group, title, NULL, NULL, NULL);
  ShellSwitch *w = g_new0 (ShellSwitch, 1);
  w->s = s;
  w->key = key;
  w->dflt = dflt;
  w->sw = ns_row_get_switch (row);
  shell_switch_show (s, key, w);
  g_signal_connect (w->sw, "notify::active", G_CALLBACK (shell_switch_toggled), w);
  g_autofree char *sig = g_strconcat ("changed::", key, NULL);
  g_signal_connect (s, sig, G_CALLBACK (shell_switch_show), w);
  g_object_set_data_full (G_OBJECT (row), "ns-own", w, (GDestroyNotify) shell_switch_free);
  return row;
}

/* Not on this page, and why:
 * - "Flash for notifications" (feedbackd prefer-flash): feedbackd lights an LED only for the events it is sent,
 *   and nothing sends it one: the Phone and the Clock vibrate through its Haptic interface, notifications do not
 *   go through it at all.
 * - "Volume down silences calls" (Phosh's quick-silent): the keys are VibeOS's (volume.js), which has no such
 *   rule. */
void
ns_page_sound (GtkWidget *row, gpointer data)
{
  GtkWidget *c;
  NsPage *page = ns_page_new (_("Sound and vibration"), &c);
  Sound *s = g_new0 (Sound, 1);
  s->names = g_ptr_array_new_with_free_func (g_free);
  g_object_set_data_full (G_OBJECT (page), "sound", s, (GDestroyNotify) sound_free);
  shown = s;
  /* back from a ringtone picker (or gone): its preview stops */
  ns_page_on_back (page, sound_back);
  g_signal_connect (page, "destroy", G_CALLBACK (preview_page_left), NULL);

  GSettings *fb = ns_page_settings (page, "org.sigxcpu.feedbackd");
  GSettings *phone = ns_page_settings (page, "vibeos.Dialer");
  GSettings *clock = ns_page_settings (page, "vibeos.Clock");
  GSettings *shell = ns_page_settings (page, "vibeos.Shell");
  GtkWidget *g;

  /* Android 17's order: where the sound goes, then each volume in a row of its own (Media first), then the rest */
  s->outs = ns_group (c, NULL);
  ns_group_set_visible (s->outs, FALSE);

  GSettings *snd = ns_page_settings (page, "org.gnome.desktop.sound");
  double top = snd && ns_has_key (snd, "allow-volume-above-100-percent")
               && g_settings_get_boolean (snd, "allow-volume-above-100-percent") ? 150 : 100;
  g = ns_group (c, NULL);
  ns_row_volume (g, _("Media volume"), "audio-x-generic-symbolic", 0, top, 1, &s->media);
  g_signal_connect (s->media, "value-changed", G_CALLBACK (volume_set), NULL);
  preview_wire (s->media, NS_PREVIEW_MEDIA, NULL);
  /* what is for calls shows with a modem only */
  if (ns_has_key (phone, "ring-volume"))
    ns_caps_bind_visible (level_row (g, _("Ring volume"), "call-start-symbolic", phone, "ring-volume",
                                     NS_PREVIEW_RING), NS_CAP_MODEM);
  if (ns_has_key (clock, "alarm-volume"))
    level_row (g, _("Alarm volume"), "alarm-symbolic", clock, "alarm-volume", NS_PREVIEW_ALARM);
  GtkWidget *mr = ns_row_volume (g, _("Microphone"), "audio-input-microphone-symbolic", 0, 100, 1, &s->mic);
  gtk_widget_set_visible (mr, FALSE);
  g_signal_connect (s->mic, "value-changed", G_CALLBACK (volume_set), GINT_TO_POINTER (1));

  if (fb) {
    g = ns_group (c, NULL);
    ns_row_choice (g, _("Sound mode"), fb, "profile", profiles, profile_labels);
  }

  if (fb || phone) {
    g = ns_group (c, _("Vibration"));
    /* feedbackd's max-haptic-strength, the most it drives the motor with (the shell's ticks, the Phone and the
     * Clock all vibrate through feedbackd); the slider follows the key, whoever sets it */
    gboolean strength = ns_has_key (fb, "max-haptic-strength") && has_vibrator ();
    if (strength) {
      GtkWidget *scale;
      ns_row_scale (g, _("Vibration intensity"), "phone-symbolic", 0, 100, 10, &scale);
      g_settings_bind_with_mapping (fb, "max-haptic-strength", gtk_range_get_adjustment (GTK_RANGE (scale)), "value",
                                    G_SETTINGS_BIND_DEFAULT, level_get, level_set, NULL, NULL);
      /* moved by the user: one buzz at the new strength */
      preview_wire (scale, NS_PREVIEW_NONE, fb);
    }
    if (ns_has_key (phone, "vibrate-when-ringing") && has_vibrator ())
      ns_caps_bind_visible (ns_row_switch (g, _("Vibrate while ringing"),
                                           _("Calls vibrate as well as ring in Sound mode"),
                                           phone, "vibrate-when-ringing"), NS_CAP_MODEM);
    /* nothing but the calls' row in it, or nothing at all: the card goes with it */
    if (!has_vibrator ())
      ns_group_set_visible (g, FALSE);
    else if (!strength)
      ns_caps_bind_visible (g, NS_CAP_MODEM);
  }

  gboolean notification = ns_has_key (shell, "notification-sound");
  if (phone || clock || notification) {
    g = ns_group (c, _("Sound patterns"));
    /* Android's order; the defaults are LineageOS's (vibeos-sounds' index), as the apps play them. None is each
     * key's own value for no sound (the Clock's "silent" is its own Silent) */
    if (ns_has_key (phone, "ringtone"))
      ns_caps_bind_visible (tone_row (g, _("Phone ringtone"), phone, "ringtone", VIBEOS_SOUND_RINGTONE, "none"),
                            NS_CAP_MODEM);
    if (notification)
      tone_row (g, _("Default notification sound"), shell, "notification-sound", VIBEOS_SOUND_NOTIFICATION, "none");
    if (ns_has_key (clock, "default-alarm-ringtone"))
      tone_row (g, _("Default alarm sound"), clock, "default-alarm-ringtone", VIBEOS_SOUND_ALARM, "silent");
  }

  /* "Other sounds and vibrations" of Android's Sound settings: the dial pad's tones (a phone's, so with a modem
   * only), the screen locking sound (on for a tablet, off for a phone until the user says), the charger's sounds, then the touch
   * sounds (the keyboard's), then the volume's own, which the shell plays too */
  gboolean dial = ns_has_key (phone, "dtmf-tone-when-dialing");
  gboolean locking = ns_has_key (shell, "lockscreen-sounds");
  gboolean charging = ns_has_key (shell, "charging-sounds");
  gboolean keys = ns_has_key (shell, "keyboard-sounds");
  gboolean steps = ns_has_key (shell, "volume-change-sound");
  if (dial || locking || charging || keys || steps) {
    g = ns_group (c, _("System sounds"));
    if (dial)
      ns_caps_bind_visible (ns_row_switch (g, _("Dial pad tones"), NULL, phone, "dtmf-tone-when-dialing"), NS_CAP_MODEM);
    /* on for a tablet and off for a phone until the user says */
    if (locking)
      shell_switch_row (g, _("Screen locking sound"), shell, "lockscreen-sounds", default_tablet);
    if (charging)
      ns_row_switch (g, _("Charging sounds"), NULL, shell, "charging-sounds");
    if (keys)
      shell_switch_row (g, _("Keyboard sounds"), shell, "keyboard-sounds", default_no_motor);
    if (steps)
      shell_switch_row (g, _("Volume change sound"), shell, "volume-change-sound", default_no_motor);
    /* the dial pad's tones alone: the card goes with them on a device with no modem */
    if (dial && !locking && !charging && !keys && !steps)
      ns_caps_bind_visible (g, NS_CAP_MODEM);
  }

  if (ns_has_key (snd, "allow-volume-above-100-percent")) {
    g = ns_group (c, NULL);
    ns_row_switch (g, _("Louder than 100%"), _("Can distort the sound"), snd, "allow-volume-above-100-percent");
    g_signal_connect_object (snd, "changed::allow-volume-above-100-percent", G_CALLBACK (louder_changed), s->media,
                             0);
  }
  refresh ();
  ns_push (page);
}
