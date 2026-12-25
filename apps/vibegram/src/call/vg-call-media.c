/* VgCallMedia: one call's media in-process: webrtcbin, the microphone, the camera, the far end's voice and picture,
 * and the data channel (vg-call-media.h).
 *
 * From YesMan's call/ym-media.c (the owner's own app, whose calls run on the same phones), with what Telegram's
 * calls need on top: the servers from TDLib, Opus and VP8 only at the far end's payload types, no video orientation
 * extension, the data channel, a decoder for each video stream the far end starts. */
#include "vg-call-media.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define GST_USE_UNSTABLE_API      /* gst/webrtc is "unstable API" in gst-plugins-bad, and says so with a #warning */
#include <gio/gio.h>
#include <glib/gi18n.h>
#include <gst/gst.h>
#include <gst/sdp/sdp.h>
#include <gst/webrtc/webrtc.h>
#include <agent.h>

#define STATS_INTERVAL_S 4          /* CallManager.kt startStatsLogging: every 4 s */

/* ---------------------------------------------------------------------------
 * process-wide: init, what the device can do
 * --------------------------------------------------------------------------- */

static gboolean media_ok, show_video_ok;
static gboolean webrtc_missing;     /* gstreamer1.0-plugins-bad's WebRTC parts are not installed */
static int device_kind = -1;        /* 0 other, 1 Galaxy S10e, 2 POCO X3 */

static GMutex cam_lock;
static GPtrArray *cameras;          /* GstDevice, NULL until probed */
static gboolean cam_probing;
static GSList *cam_waiters;         /* ProbeDone, while a probe runs (main thread only) */

/* libwebrtc (BoringSSL) on the Android client negotiates DTLS 1.3 when offered and the handshake then fails against
 * OpenSSL 3.5's DTLS stack with "provider signature failure": cap DTLS at 1.2 (call/openssl-dtls12.cnf, which
 * media.py ran under OPENSSL_CONF). The dtls plugin reads it when it first creates an SSL context, so it is set
 * before GStreamer has started a single thread. */
static const char DTLS12_CNF[] =
  "openssl_conf = openssl_init\n[openssl_init]\nssl_conf = ssl_sect\n[ssl_sect]\n"
  "system_default = system_default_sect\n[system_default_sect]\nMaxProtocol = DTLSv1.2\n";

static gboolean
has_factory (const char *name)
{
  if (!g_strcmp0 (name, "webrtcbin") && !g_strcmp0 (g_getenv ("VIBEGRAM_CALL_NO_WEBRTC"), "1"))
    return FALSE;
  g_autoptr (GstElementFactory) f = gst_element_factory_find (name);
  return f != NULL;
}

/* OpenSSL reads its configuration once, when it is first used: in VibeGram that is TDLib, at the start, so the cap
 * goes in before (vg-main.c). TLS is not touched by it: the version cap is a DTLS one. */
void
vg_call_media_early_init (void)
{
  static gsize once;
  if (!g_once_init_enter (&once))
    return;
  if (!g_getenv ("OPENSSL_CONF")) {
    g_autofree char *path = g_build_filename (g_get_user_runtime_dir (), "vibegram-dtls12.cnf", NULL);
    if (g_file_set_contents (path, DTLS12_CNF, -1, NULL))
      g_setenv ("OPENSSL_CONF", path, FALSE);
  }
  g_once_init_leave (&once, 1);
}

static void
media_init (void)
{
  static gsize once;
  if (!g_once_init_enter (&once))
    return;
  vg_call_media_early_init ();
  g_autoptr (GError) error = NULL;
  if (!gst_init_check (NULL, NULL, &error)) {
    g_message ("[call] GStreamer: %s", error->message);
  } else {
    static const char *need[] = { "webrtcbin", "dtlssrtpenc", "nicesrc", "rtpbin", "opusenc", "opusdec",
                                  "rtpopuspay", "rtpopusdepay", "audioconvert", "audioresample", "volume",
                                  "audiopanorama", "queue", "capsfilter", "fakesink", "sctpenc", "sctpdec" };
    media_ok = TRUE;
    for (guint i = 0; i < G_N_ELEMENTS (need); i++)
      if (!has_factory (need[i])) {
        g_message ("[call] GStreamer has no %s: no calls on this device", need[i]);
        media_ok = FALSE;
        /* the ones gstreamer1.0-plugins-bad has */
        if (g_str_equal (need[i], "webrtcbin") || g_str_equal (need[i], "dtlssrtpenc") || g_str_has_prefix (need[i], "sctp"))
          webrtc_missing = TRUE;
      }
    if (media_ok && !vg_call_media_test_mode () && !(has_factory ("pulsesrc") && has_factory ("pulsesink"))) {
      g_message ("[call] no pulsesrc/pulsesink: no calls on this device");
      media_ok = FALSE;
    }
    show_video_ok = media_ok && has_factory ("gtk4paintablesink") && has_factory ("vp8dec")
                    && has_factory ("rtpvp8depay") && has_factory ("videoconvert") && has_factory ("input-selector");
  }
  g_once_init_leave (&once, 1);
}

gboolean
vg_call_media_test_mode (void)
{
  return !g_strcmp0 (g_getenv ("VIBEGRAM_CALL_TEST_MEDIA"), "1");
}

gboolean
vg_call_media_available (void)
{
  media_init ();
  return media_ok;
}

const char *
vg_call_media_unavailable_note (void)
{
  media_init ();
  if (media_ok)
    return NULL;
  return webrtc_missing ? _("Calls need gstreamer1.0-plugins-bad")
                        : _("Calls cannot be made on this device: its sound or its WebRTC parts are missing.");
}

gboolean
vg_call_media_can_show_video (void)
{
  media_init ();
  return show_video_ok;
}

static gboolean
contains (const char *hay, gsize len, const char *needle)
{
  gsize n = strlen (needle);
  for (gsize i = 0; i + n <= len; i++)
    if (!memcmp (hay + i, needle, n))
      return TRUE;
  return FALSE;
}

/* Installed from Software, the app runs in vibeos-sandbox, which says so the way Flatpak does */
static gboolean
sandboxed (void)
{
  static int sb = -1;
  if (sb < 0)
    sb = g_file_test ("/.flatpak-info", G_FILE_TEST_EXISTS);
  return sb;
}

static int
device (void)
{
  if (device_kind < 0) {
    g_autofree char *c = NULL;
    gsize len = 0;
    device_kind = 0;
    if (g_file_get_contents ("/proc/device-tree/compatible", &c, &len, NULL)
        || g_file_get_contents ("/sys/firmware/devicetree/base/compatible", &c, &len, NULL)) {
      device_kind = contains (c, len, "samsung,beyond0lte") ? 1 : contains (c, len, "xiaomi,surya") ? 2 : 0;
    } else if (g_file_get_contents ("/proc/asound/cards", &c, &len, NULL)) {
      /* The sandbox has neither: /proc/device-tree points into /sys/firmware, which it does not bind. The phone's
       * sound card is still in its /proc: its name comes from the device tree's model. Without this the S10e and
       * the POCO were "other" there, with no speaker button and no earpiece (2026-11-25). The S10e's card is
       * " 0 [S10e           ]: S10e - S10e" (s10e_madera.c names it "S10e"), the POCO's "POCO X3". */
      device_kind = contains (c, len, "[S10e ") ? 1 : contains (c, len, "POCO X3") ? 2 : 0;
    }
    g_message ("[call] device: %s%s", device_kind == 1 ? "Galaxy S10e" : device_kind == 2 ? "POCO X3" : "other",
               sandboxed () ? " (sandboxed)" : "");
  }
  return device_kind;
}

/* The POCO with the system's call routing (VibeOS, 2026-11-25): the card's HiFi verb has an "Earpiece" device next
 * to its "Speaker", and the sound server's communication-profile hook moves the card to it while an app plays with
 * media.role "Communication" and records at the same time. The app only says which: its playback stream with the
 * role is the earpiece, one without it the loudspeaker. This works in vibeos-sandbox, which has no /dev/snd for the
 * amixer route, and the earpiece needs both halves: the UCM device and the hook's WirePlumber component. */
static gboolean
poco_call_routing (void)
{
  static int r = -1;
  if (r < 0) {
    g_autofree char *ucm = NULL;
    r = device () == 2
        && g_file_get_contents ("/usr/share/alsa/ucm2/Xiaomi/surya/HiFi.conf", &ucm, NULL, NULL)
        && strstr (ucm, "SectionDevice.\"Earpiece\"") != NULL
        && g_file_test ("/usr/share/wireplumber/wireplumber.conf.d/61-vibeos-communication-profile.conf",
                        G_FILE_TEST_EXISTS);
    if (device () == 2)
      g_message ("[call] the sound server routes calls to the earpiece: %s", r ? "yes" : "no");
  }
  return r;
}

/* The S10e's "Built-in Audio Speaker" sink is stereo with the top (earpiece) amp on the left and the bottom
 * loudspeaker on the right (s10e bring-up notes), so the earpiece is the left channel alone, at ear level; the POCO
 * switches its two TAS2562 amps (media.py route). Anywhere else there is nothing to switch between, and the speaker
 * button goes (media.py answered route ok=false and the GJS screen hid it). */
gboolean
vg_call_media_can_route (void)
{
  if (vg_call_media_test_mode ())
    return TRUE;
  if (device () == 2 && poco_call_routing ())
    return TRUE;
  /* the POCO's switch is amixer on the card, and vibeos-sandbox has no /dev/snd: there the button would do nothing,
   * so it goes, and the call stays on the loudspeaker, unless the system routes calls to the earpiece itself */
  if (device () == 2 && sandboxed ())
    return FALSE;
  return device () != 0;
}

static void
probe_thread (GTask *task, gpointer src, gpointer data, GCancellable *c)
{
  GPtrArray *found = g_ptr_array_new_with_free_func (gst_object_unref);
  if (vg_call_media_available ()) {
    g_autoptr (GstDeviceMonitor) mon = gst_device_monitor_new ();
    gst_device_monitor_add_filter (mon, "Video/Source", NULL);
    if (gst_device_monitor_start (mon)) {
      GList *devs = gst_device_monitor_get_devices (mon);
      for (GList *l = devs; l; l = l->next)
        g_ptr_array_add (found, l->data);           /* takes the list's ref */
      g_list_free (devs);
      gst_device_monitor_stop (mon);
    }
  }
  g_task_return_pointer (task, found, (GDestroyNotify) g_ptr_array_unref);
}

typedef struct { GCallback done; gpointer data; } ProbeDone;

static void
on_probed (GObject *src, GAsyncResult *res, gpointer data)
{
  GPtrArray *found = g_task_propagate_pointer (G_TASK (res), NULL);
  g_mutex_lock (&cam_lock);
  g_clear_pointer (&cameras, g_ptr_array_unref);
  cameras = found ? found : g_ptr_array_new_with_free_func (gst_object_unref);
  cam_probing = FALSE;
  g_mutex_unlock (&cam_lock);
  for (guint i = 0; i < cameras->len; i++) {
    g_autofree char *name = gst_device_get_display_name (cameras->pdata[i]);
    g_message ("[call] camera %u: %s", i, name);
  }
  if (!cameras->len)
    g_message ("[call] no camera: calls send no video");
  GSList *waiters = g_slist_reverse (g_steal_pointer (&cam_waiters));
  for (GSList *l = waiters; l; l = l->next) {
    ProbeDone *p = l->data;
    ((void (*) (gpointer)) p->done) (p->data);
  }
  g_slist_free_full (waiters, g_free);
}

void
vg_call_media_probe_cameras (GCallback done, gpointer data)
{
  if (vg_call_media_cameras_known ()) {
    if (done)
      ((void (*) (gpointer)) done) (data);
    return;
  }
  if (done) {
    ProbeDone *p = g_new0 (ProbeDone, 1);
    p->done = done;
    p->data = data;
    cam_waiters = g_slist_prepend (cam_waiters, p);
  }
  if (cam_probing)
    return;
  cam_probing = TRUE;
  g_autoptr (GTask) t = g_task_new (NULL, NULL, on_probed, NULL);
  g_task_run_in_thread (t, probe_thread);
}

gboolean
vg_call_media_cameras_known (void)
{
  return vg_call_media_test_mode () || cameras != NULL;
}

static guint
n_cameras (void)
{
  if (vg_call_media_test_mode ())
    return 2;                          /* media.py's fallback: two test patterns stand in for front and back */
  return cameras ? cameras->len : 0;
}

gboolean
vg_call_media_can_send_video (void)
{
  return vg_call_media_available () && n_cameras () > 0;
}

/* ---------------------------------------------------------------------------
 * the object
 * --------------------------------------------------------------------------- */

/* What webrtcbin's threads may touch: never the VgCallMedia itself, only this (refcounted, its own refs) and, on the
 * main thread, the weak ref back to the object. */
typedef struct {
  gatomicrefcount rc;
  GWeakRef        self;
  GstElement     *pipe, *webrtc, *rx_audio, *rx_video;
  GstElement     *vsel;                       /* before rx_video: the newest stream of the far end's goes on */
  gint            mic_peak, rx_peak;          /* the loudest |sample| since the last stats line */
  gint            mic_pick;                   /* MIC_*: which of the S10e's two mics goes up (pick_mic) */
  gint            stopped;
  gint            has_camera;                 /* our camera feeds a video transceiver */
  gint            receive_video;              /* answer an idle video section receive-only (allowReceivingVideo) */
  gint            dtls_role;                  /* DTLS_ROLE_*: the side of the handshake this transport settled on */
  gint            mic_buffers;                /* buffers out of the microphone since the start */
  gint            mic_buffers_stats;          /* mic_buffers at the last stats (on_stats' thread only) */
  GMutex          lock;                       /* for what follows */
  char           *ice_ufrag, *ice_pwd;        /* an ICE restart's credentials, for the next local description */
} Link;

/* webrtcbin answers every offer "a=setup:active", the first and every later one alike. A renegotiation the far end
 * offers after this side made the first offer (and was answered "active", so is the DTLS server) then asks to swap
 * roles on a live transport, which libwebrtc refuses outright ("Failed to set SSL role for the transport") and the
 * call never gets the far end's video. So the role the transport settled on is remembered and kept. */
enum { DTLS_ROLE_UNKNOWN, DTLS_ROLE_CLIENT, DTLS_ROLE_SERVER };

/* the a=setup of the first m-section that has one */
static int
sdp_setup_role (const char *sdp, gboolean ours)
{
  const char *a = strstr (sdp, "a=setup:");
  if (!a)
    return DTLS_ROLE_UNKNOWN;
  a += 8;
  /* our "active" or theirs "passive": this side connects */
  if (g_str_has_prefix (a, "active"))
    return ours ? DTLS_ROLE_CLIENT : DTLS_ROLE_SERVER;
  if (g_str_has_prefix (a, "passive"))
    return ours ? DTLS_ROLE_SERVER : DTLS_ROLE_CLIENT;
  return DTLS_ROLE_UNKNOWN;
}

static char *
keep_dtls_role (Link *l, const char *answer)
{
  if (g_atomic_int_get (&l->dtls_role) != DTLS_ROLE_SERVER || !strstr (answer, "a=setup:active"))
    return g_strdup (answer);
  g_auto (GStrv) parts = g_strsplit (answer, "a=setup:active", -1);
  return g_strjoinv ("a=setup:passive", parts);
}

struct _VgCallMedia {
  GObject       parent;
  Link         *link;
  GstElement   *pipe, *webrtc;
  GstElement   *cam_src, *vid_bin;
  GstPad       *vid_pad;                    /* webrtcbin's sink pad the camera goes into */
  GdkPaintable *local_paintable, *remote_paintable;
  guint         bus_watch, stats_timer, offer_wait;
  guint         offer_waited;               /* ticks of offer_wait so far */
  gboolean      stopped, camera_on, speaker, remote_video;
  gboolean      on_phone;           /* the user picked the earpiece or the loudspeaker (vibeos.call.route) */
  gboolean      system_clock;       /* the pipeline runs on the system clock: the far end's stream can be remade */
  guint         bt_watch;           /* S10e: where the far end's stream plays, looked at each second (bt_check) */
  gboolean      on_bluetooth;       /* S10e: it plays on a car or a headset */
  guint         camera;                     /* index into the cameras (0 = front) */
  GstElement   *mic;                        /* the microphone's branch, once it is in */
  gboolean      outgoing;                   /* this side placed the call: it makes the first offer */
  gboolean      want_video;                 /* the camera joins when the far end's offer comes (callee) */
  gboolean      mic_on;
  gboolean      held;                       /* a phone call is up: no mic, no far end (vg_call_media_set_hold) */
  char         *remote_offer;               /* the far end's offer being answered (its payload types) */
  char         *later_offer;                /* our offer, sent, to be set locally with its answer */
  guint         answer_wait, answer_waited;
  gboolean      offer_later;                /* the waiting offer is one to set with its answer */
  guint         camera_restart, camera_restarts;
  GstWebRTCDataChannel *channel;            /* "data": the caller makes it, the callee gets it */
  gboolean      channel_open;
  char         *probe_name;
  gint64        started_at;                 /* monotonic, when the pipeline went to PLAYING */
  gboolean      mic_told;                   /* "mic-failed" emitted */
  gboolean      mic_stalled;                /* "the microphone stalled" logged, not yet "flows again" */
};

G_DEFINE_FINAL_TYPE (VgCallMedia, vg_call_media, G_TYPE_OBJECT)

enum { SIG_LOCAL_DESC, SIG_ICE, SIG_REMOTE_SET, SIG_ICE_STATE, SIG_VIDEO, SIG_STATS, SIG_FAILED, SIG_MIC_FAILED,
       SIG_DATA_OPEN, SIG_DATA_MESSAGE, SIG_NEGOTIATION_FAILED, N_SIGNALS };
static guint signals[N_SIGNALS];

static Link *
link_ref (Link *l)
{
  g_atomic_ref_count_inc (&l->rc);
  return l;
}

/* the link's elements go, once the pipeline has stopped (its teardown thread): the pads' probes hold the link, and
 * the link held the pipeline */
static void
link_detach (Link *l)
{
  if (!l)
    return;
  g_clear_pointer (&l->rx_audio, gst_object_unref);
  g_clear_pointer (&l->rx_video, gst_object_unref);
  g_clear_pointer (&l->vsel, gst_object_unref);
  g_clear_pointer (&l->webrtc, gst_object_unref);
  g_clear_pointer (&l->pipe, gst_object_unref);
}

static void
link_unref (gpointer data)
{
  Link *l = data;
  if (!g_atomic_ref_count_dec (&l->rc))
    return;
  g_weak_ref_clear (&l->self);
  link_detach (l);
  g_free (l->ice_ufrag);
  g_free (l->ice_pwd);
  g_mutex_clear (&l->lock);
  g_free (l);
}

/* the same, as a signal handler's destroy notify */
static void
link_closure_unref (gpointer data, GClosure *closure)
{
  link_unref (data);
}

/* ---- the hop to the main thread ---- */

enum { HOP_LOCAL_DESC, HOP_ICE, HOP_REMOTE_SET, HOP_ICE_STATE, HOP_STREAM, HOP_STATS, HOP_FAILED, HOP_LOG,
       HOP_REMOTE_OFFER, HOP_CHANNEL, HOP_DATA_OPEN, HOP_DATA_CLOSED, HOP_DATA_MESSAGE, HOP_NEGOTIATION };

typedef struct {
  Link    *link;
  int      kind;
  char    *a, *b;
  guint    u;
  gint64   n[11];
  GObject *obj;
} Hop;

static void
hop_free (gpointer data)
{
  Hop *h = data;
  link_unref (h->link);
  g_free (h->a);
  g_free (h->b);
  g_clear_object (&h->obj);
  g_free (h);
}

static gboolean hop_dispatch (gpointer data);
static void prepare_answer (VgCallMedia *self);
static gboolean senders_ready (VgCallMedia *self);
static gboolean add_mic (VgCallMedia *self, int mline, int pt);

static Hop *
hop_new (Link *l, int kind, const char *a, const char *b, guint u)
{
  Hop *h = g_new0 (Hop, 1);
  h->link = link_ref (l);
  h->kind = kind;
  h->a = g_strdup (a);
  h->b = g_strdup (b);
  h->u = u;
  return h;
}

/* always deferred, even from the main thread: a promise webrtcbin fails at once must not re-enter the caller */
static void
hop_post (Hop *h)
{
  GSource *s = g_idle_source_new ();
  g_source_set_priority (s, G_PRIORITY_DEFAULT);
  g_source_set_callback (s, hop_dispatch, h, hop_free);
  g_source_attach (s, NULL);
  g_source_unref (s);
}

static void
hop (Link *l, int kind, const char *a, const char *b, guint u)
{
  hop_post (hop_new (l, kind, a, b, u));
}

/* ---- SDP helpers ---- */

/* CallManager.kt tuneOpusForVoice: mono, no DTX (it bursts packets when speech resumes and the far jitter buffer
 * grows), in-band FEC for lossy links, 32 kbps average — on both the offer and the answer, so the parameters stick */
static char *
tune_opus (const char *sdp)
{
  g_auto (GStrv) lines = g_regex_split_simple ("\r?\n", sdp, 0, 0);
  const char *params = "minptime=10;useinbandfec=1;stereo=0;sprop-stereo=0;usedtx=0;maxaveragebitrate=32000";
  g_autofree char *pt = NULL;
  for (guint i = 0; lines[i] && !pt; i++)
    if (g_str_has_prefix (lines[i], "a=rtpmap:") && g_ascii_strncasecmp (lines[i] + strcspn (lines[i], " "),
                                                                       " opus/48000", 11) == 0) {
      const char *p = lines[i] + 9;
      pt = g_strndup (p, strcspn (p, " "));
    }
  GString *out = g_string_new (NULL);
  g_autofree char *fmtp = pt ? g_strdup_printf ("a=fmtp:%s ", pt) : NULL;
  g_autofree char *rtpmap = pt ? g_strdup_printf ("a=rtpmap:%s ", pt) : NULL;
  gboolean had_fmtp = FALSE;
  for (guint i = 0; lines[i]; i++)
    if (fmtp && g_str_has_prefix (lines[i], fmtp))
      had_fmtp = TRUE;
  for (guint i = 0; lines[i]; i++) {
    if (!*lines[i] && !lines[i + 1])
      break;                                   /* the empty piece after the last newline */
    if (fmtp && g_str_has_prefix (lines[i], fmtp)) {
      g_string_append_printf (out, "%s%s\r\n", fmtp, params);
      continue;
    }
    g_string_append_printf (out, "%s\r\n", lines[i]);
    if (rtpmap && !had_fmtp && g_str_has_prefix (lines[i], rtpmap))
      g_string_append_printf (out, "%s%s\r\n", fmtp, params);
  }
  return g_string_free (out, FALSE);
}

/* An ICE restart's credentials in every a=ice-ufrag and a=ice-pwd of a description of ours (webrtcbin keeps the
 * first ones for good) */
static char *
restart_credentials (Link *l, const char *sdp)
{
  /* kept for every later description too: webrtcbin would put in the ones it first made, which libnice no longer
   * has once restarted */
  g_mutex_lock (&l->lock);
  g_autofree char *ufrag = g_strdup (l->ice_ufrag);
  g_autofree char *pwd = g_strdup (l->ice_pwd);
  g_mutex_unlock (&l->lock);
  if (!ufrag || !pwd)
    return g_strdup (sdp);
  g_auto (GStrv) lines = g_strsplit (sdp, "\r\n", -1);
  GString *out = g_string_new (NULL);
  for (guint i = 0; lines[i]; i++) {
    if (!*lines[i] && !lines[i + 1])
      break;
    if (g_str_has_prefix (lines[i], "a=ice-ufrag:"))
      g_string_append_printf (out, "a=ice-ufrag:%s\r\n", ufrag);
    else if (g_str_has_prefix (lines[i], "a=ice-pwd:"))
      g_string_append_printf (out, "a=ice-pwd:%s\r\n", pwd);
    else
      g_string_append_printf (out, "%s\r\n", lines[i]);
  }
  return g_string_free (out, FALSE);
}

/* No video orientation extension (urn:3gpp:video-orientation) in what this side says: a far end that has it sends
 * its picture unturned with the turn in a header extension, which nothing here reads. Without it, libwebrtc turns
 * the frames before it encodes them. */
static char *
strip_orientation (const char *sdp)
{
  g_auto (GStrv) lines = g_strsplit (sdp, "\r\n", -1);
  GString *out = g_string_new (NULL);
  for (guint i = 0; lines[i]; i++) {
    if (!*lines[i] && !lines[i + 1])
      break;
    if (g_str_has_prefix (lines[i], "a=extmap:") && strstr (lines[i], "urn:3gpp:video-orientation"))
      continue;
    g_string_append_printf (out, "%s\r\n", lines[i]);
  }
  return g_string_free (out, FALSE);
}

static GstWebRTCSessionDescription *
desc_from_text (GstWebRTCSDPType type, const char *text)
{
  GstSDPMessage *msg = NULL;
  /* the server trims the signal payload: the parser wants every line ended (ensureSdpTrailingNewline) */
  g_autofree char *fixed = g_str_has_suffix (text, "\n") ? g_strdup (text) : g_strconcat (text, "\r\n", NULL);
  if (gst_sdp_message_new_from_text (fixed, &msg) != GST_SDP_OK || !msg) {
    if (msg)
      gst_sdp_message_free (msg);
    return NULL;
  }
  return gst_webrtc_session_description_new (type, msg);
}

static gboolean
promise_ok (GstPromise *promise, const char *what, Link *l)
{
  GstPromiseResult r = gst_promise_wait (promise);
  const GstStructure *reply = r == GST_PROMISE_RESULT_REPLIED ? gst_promise_get_reply (promise) : NULL;
  GError *error = NULL;
  if (reply && gst_structure_has_field (reply, "error")) {
    gst_structure_get (reply, "error", G_TYPE_ERROR, &error, NULL);
    g_autofree char *m = g_strdup_printf ("%s: %s", what, error ? error->message : "failed");
    hop (l, HOP_NEGOTIATION, m, NULL, 0);
    g_clear_error (&error);
    return FALSE;
  }
  if (r != GST_PROMISE_RESULT_REPLIED && !g_atomic_int_get (&l->stopped)) {
    g_autofree char *m = g_strdup_printf ("%s: no reply", what);
    hop (l, HOP_NEGOTIATION, m, NULL, 0);
    return FALSE;
  }
  return r == GST_PROMISE_RESULT_REPLIED;
}

/* create-offer / create-answer answered: tune, set it locally, hand the text to the main thread. On webrtcbin's
 * thread, so the set-local-description queued here runs before any candidate of it can be gathered. */
typedef struct {
  Link    *link;
  gboolean offer;
  gboolean later;             /* an offer set locally only with its answer (vg_call_media_create_offer_later) */
} Creating;

static void
creating_free (gpointer data)
{
  Creating *c = data;
  link_unref (c->link);
  g_free (c);
}

static void
on_description_created (GstPromise *promise, gpointer data)
{
  Creating *c = data;
  Link *l = c->link;
  gboolean offer = c->offer;
  const char *field = offer ? "offer" : "answer";
  if (!promise_ok (promise, offer ? "create-offer" : "create-answer", l))
    return;
  const GstStructure *reply = gst_promise_get_reply (promise);
  GstWebRTCSessionDescription *desc = NULL;
  if (!reply || !gst_structure_get (reply, field, GST_TYPE_WEBRTC_SESSION_DESCRIPTION, &desc, NULL) || !desc) {
    hop (l, HOP_NEGOTIATION, offer ? "create-offer gave nothing" : "create-answer gave nothing", NULL, 0);
    return;
  }
  g_autofree char *text = gst_sdp_message_as_text (desc->sdp);
  gst_webrtc_session_description_free (desc);
  g_autofree char *opus = tune_opus (text);
  g_autofree char *fresh = restart_credentials (l, opus);
  g_autofree char *plain = strip_orientation (fresh);
  g_autofree char *tuned = offer ? g_strdup (plain) : keep_dtls_role (l, plain);
  if (!offer && g_atomic_int_get (&l->dtls_role) == DTLS_ROLE_UNKNOWN)
    g_atomic_int_set (&l->dtls_role, sdp_setup_role (tuned, TRUE));
  GstWebRTCSessionDescription *local = desc_from_text (offer ? GST_WEBRTC_SDP_TYPE_OFFER : GST_WEBRTC_SDP_TYPE_ANSWER,
                                                       tuned);
  if (!local) {
    hop (l, HOP_NEGOTIATION, "local description did not parse", NULL, 0);
    return;
  }
  if (!c->later)
    g_signal_emit_by_name (l->webrtc, "set-local-description", local, NULL);
  gst_webrtc_session_description_free (local);
  hop (l, HOP_LOCAL_DESC, field, tuned, c->later);
}

static void
create_full (Link *l, gboolean offer, gboolean later)
{
  Creating *c = g_new0 (Creating, 1);
  c->link = link_ref (l);
  c->offer = offer;
  c->later = offer && later;
  GstPromise *p = gst_promise_new_with_change_func (on_description_created, c, creating_free);
  g_signal_emit_by_name (l->webrtc, offer ? "create-offer" : "create-answer", NULL, p);
  gst_promise_unref (p);
}

static void
create (Link *l, gboolean offer)
{
  create_full (l, offer, FALSE);
}

/* Before the answer is made: never claim to send video we have no camera for (a section the far end offered
 * sendrecv would be answered sendrecv, and the far end would then show a black picture of us), and let an idle one
 * receive when the call is in video (CallManager.kt allowReceivingVideo, which runs at the same point). Here, on
 * webrtcbin's thread, because the answer is created from this callback. */
static void
fix_answer_directions (Link *l)
{
  GArray *all = NULL;
  gboolean camera = g_atomic_int_get (&l->has_camera), receive = g_atomic_int_get (&l->receive_video);
  g_signal_emit_by_name (l->webrtc, "get-transceivers", &all);
  for (guint i = 0; all && i < all->len; i++) {
    GstWebRTCRTPTransceiver *t = g_array_index (all, GstWebRTCRTPTransceiver *, i);
    GstWebRTCKind kind = GST_WEBRTC_KIND_UNKNOWN;
    GstWebRTCRTPTransceiverDirection dir = GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_NONE;
    g_object_get (t, "kind", &kind, "direction", &dir, NULL);
    if (kind != GST_WEBRTC_KIND_VIDEO || camera)
      continue;
    if (dir == GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_SENDRECV || dir == GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_SENDONLY
        || (receive && (dir == GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_NONE
                        || dir == GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_INACTIVE)))
      g_object_set (t, "direction", GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_RECVONLY, NULL);
  }
  if (all)
    g_array_unref (all);
}

/* the far end's offer is in: the main thread puts the senders in at its payload types, then answers */
static void
on_remote_offer_set (GstPromise *promise, gpointer data)
{
  Link *l = data;
  if (!promise_ok (promise, "set-remote-description(offer)", l))
    return;
  hop (l, HOP_REMOTE_OFFER, NULL, NULL, 0);
}

static void
on_remote_answer_set (GstPromise *promise, gpointer data)
{
  Link *l = data;
  if (promise_ok (promise, "set-remote-description(answer)", l))
    hop (l, HOP_REMOTE_SET, NULL, NULL, 0);
}

/* ---- webrtcbin's signals (its threads) ---- */

static void
on_ice_candidate (GstElement *w, guint mline, char *candidate, gpointer data)
{
  hop (data, HOP_ICE, candidate, NULL, mline);
}

static const char *
ice_state_name (GstWebRTCICEConnectionState s)
{
  switch (s) {
  case GST_WEBRTC_ICE_CONNECTION_STATE_NEW: return "new";
  case GST_WEBRTC_ICE_CONNECTION_STATE_CHECKING: return "checking";
  case GST_WEBRTC_ICE_CONNECTION_STATE_CONNECTED: return "connected";
  case GST_WEBRTC_ICE_CONNECTION_STATE_COMPLETED: return "completed";
  case GST_WEBRTC_ICE_CONNECTION_STATE_FAILED: return "failed";
  case GST_WEBRTC_ICE_CONNECTION_STATE_DISCONNECTED: return "disconnected";
  case GST_WEBRTC_ICE_CONNECTION_STATE_CLOSED: return "closed";
  default: return "unknown";
  }
}

static void
on_ice_state (GObject *w, GParamSpec *ps, gpointer data)
{
  GstWebRTCICEConnectionState s = GST_WEBRTC_ICE_CONNECTION_STATE_NEW;
  g_object_get (w, "ice-connection-state", &s, NULL);
  hop (data, HOP_ICE_STATE, ice_state_name (s), NULL, 0);
}

/* A stream the far end starts sending before the SDP that names its SSRC has come (its answer still on its way
 * through TDLib, the media already here) is put on webrtcbin's first m-line, the voice's: its caps (from the payload
 * type) tell what it is, before the transceiver does */
static gboolean
pad_is_video (GstPad *pad)
{
  g_autoptr (GstCaps) caps = gst_pad_get_current_caps (pad);
  if (!caps)
    caps = gst_pad_query_caps (pad, NULL);
  const GstStructure *s = caps && gst_caps_get_size (caps) ? gst_caps_get_structure (caps, 0) : NULL;
  const char *media = s ? gst_structure_get_string (s, "media") : NULL;
  if (media && (g_str_equal (media, "video") || g_str_equal (media, "audio")))
    return g_str_equal (media, "video");
  GstWebRTCRTPTransceiver *trans = NULL;
  if (g_object_class_find_property (G_OBJECT_GET_CLASS (pad), "transceiver"))
    g_object_get (pad, "transceiver", &trans, NULL);
  GstWebRTCKind kind = GST_WEBRTC_KIND_UNKNOWN;
  if (trans) {
    if (g_object_class_find_property (G_OBJECT_GET_CLASS (trans), "kind"))
      g_object_get (trans, "kind", &kind, NULL);
    gst_object_unref (trans);
  }
  return kind == GST_WEBRTC_KIND_VIDEO;
}

/* A video stream of the far end's: its own decoder, into the picture's input-selector, which shows it from now on.
 * libwebrtc gives a camera that comes back a new m-line, so a call can bring several, one after the other. Built
 * here, on the streaming thread: nothing in it is GTK's (the paintable sink is the selector's, made with the
 * pipeline). */
static gboolean
link_video_stream (Link *l, GstPad *pad)
{
  if (!l->vsel)
    return FALSE;
  GstElement *dec = gst_parse_bin_from_description ("queue ! rtpvp8depay ! vp8dec ! videoconvert", TRUE, NULL);
  if (!dec)
    return FALSE;
  gst_bin_add (GST_BIN (l->pipe), dec);
  g_autoptr (GstPad) in = gst_element_get_static_pad (dec, "sink");
  g_autoptr (GstPad) out = gst_element_get_static_pad (dec, "src");
  GstPad *sel = gst_element_request_pad_simple (l->vsel, "sink_%u");
  gboolean ok = sel && gst_pad_link (out, sel) == GST_PAD_LINK_OK && gst_pad_link (pad, in) == GST_PAD_LINK_OK;
  if (ok) {
    g_object_set (l->vsel, "active-pad", sel, NULL);
    gst_element_sync_state_with_parent (dec);
  }
  g_clear_object (&sel);
  return ok;
}

/* The far end's stream: its voice into the playback branch that was built with the pipeline, so nothing has to be
 * made here, on a streaming thread; its picture through a decoder of its own. A second voice, or one with nowhere to
 * go, ends in a fakesink. */
static void
on_pad_added (GstElement *w, GstPad *pad, gpointer data)
{
  Link *l = data;
  if (GST_PAD_DIRECTION (pad) != GST_PAD_SRC || g_atomic_int_get (&l->stopped))
    return;
  gboolean video = pad_is_video (pad);
  if (video && link_video_stream (l, pad)) {
    hop (l, HOP_STREAM, "video", NULL, 1);
    return;
  }
  GstElement *target = video ? NULL : l->rx_audio;
  g_autoptr (GstPad) sink = target ? gst_element_get_static_pad (target, "sink") : NULL;
  if (sink && !gst_pad_is_linked (sink) && gst_pad_link (pad, sink) == GST_PAD_LINK_OK) {
    hop (l, HOP_STREAM, "audio", NULL, 1);
    return;
  }
  GstElement *fs = gst_element_factory_make ("fakesink", NULL);
  g_object_set (fs, "sync", FALSE, "async", FALSE, NULL);
  gst_bin_add (GST_BIN (l->pipe), fs);
  gst_element_sync_state_with_parent (fs);
  g_autoptr (GstPad) fsink = gst_element_get_static_pad (fs, "sink");
  gst_pad_link (pad, fsink);
  hop (l, HOP_STREAM, video ? "video" : "audio", NULL, 0);
}

/* ---- levels: the loudest sample of each second, mic and far end (tells "nothing captured" from "not sent") ---- */

/* the probes run as long as the pipeline does, which can outlive the object (its teardown thread): each holds the
 * link it writes into */
typedef struct {
  Link *link;
  gint *peak;                 /* in the link */
} LevelWatch;

static void
level_watch_free (gpointer data)
{
  LevelWatch *w = data;
  link_unref (w->link);
  g_free (w);
}

static GstPadProbeReturn
on_level_buffer (GstPad *pad, GstPadProbeInfo *info, gpointer data)
{
  gint *peak = ((LevelWatch *) data)->peak;
  GstBuffer *buf = GST_PAD_PROBE_INFO_BUFFER (info);
  GstMapInfo map;
  if (buf && gst_buffer_map (buf, &map, GST_MAP_READ)) {
    const gint16 *s = (const gint16 *) map.data;
    int m = g_atomic_int_get (peak);
    for (gsize i = 0; i < map.size / 2; i++) {
      int v = s[i] < 0 ? -(int) s[i] : s[i];
      if (v > m)
        m = v;
    }
    g_atomic_int_set (peak, m);
    gst_buffer_unmap (buf, &map);
  }
  return GST_PAD_PROBE_OK;
}

static void
watch_level (GstElement *bin, const char *name, Link *l, gint *peak)
{
  g_autoptr (GstElement) e = gst_bin_get_by_name (GST_BIN (bin), name);
  g_autoptr (GstPad) p = e ? gst_element_get_static_pad (e, "src") : NULL;
  if (!p)
    return;
  LevelWatch *w = g_new0 (LevelWatch, 1);
  w->link = link_ref (l);
  w->peak = peak;
  gst_pad_add_probe (p, GST_PAD_PROBE_TYPE_BUFFER, on_level_buffer, w, level_watch_free);
}

static GstPadProbeReturn
on_mic_buffer (GstPad *pad, GstPadProbeInfo *info, gpointer data)
{
  g_atomic_int_inc (&((Link *) data)->mic_buffers);
  return GST_PAD_PROBE_OK;
}

/* the microphone's first buffers, for the stats timer's check that it records at all */
static void
count_mic_buffers (GstElement *mic, Link *l)
{
  g_autoptr (GstElement) e = gst_bin_get_by_name (GST_BIN (mic), "micfmt");
  g_autoptr (GstPad) p = e ? gst_element_get_static_pad (e, "src") : NULL;
  if (p)
    gst_pad_add_probe (p, GST_PAD_PROBE_TYPE_BUFFER, on_mic_buffer, link_ref (l), link_unref);
}

/* ---- the S10e's two mics: one of them, as far from the sound as it gets ----
 *
 * Its capture is stereo, the bottom mic on the left and the top one on the right (s10e bring-up notes). Mixed, the
 * bottom mic carried the loudspeaker into the call: a -20 dBFS 1 kHz tone on the loudspeaker reached it at -15 dBFS
 * and the top mic at -41; on the earpiece (the top amp) the top mic heard -29 and the bottom one -46. The echo
 * canceller cannot take out an echo that loud (the agent answered its own sentences), so the loudspeaker sends the
 * top mic alone and the earpiece the bottom one. The picked channel is copied over the other before the downmix.
 * The capture is asked for in stereo: left to itself pulsesrc took one channel, the sound server's mix of both. */

enum { MIC_BOTH, MIC_LEFT, MIC_RIGHT };

static GstPadProbeReturn
on_pick_buffer (GstPad *pad, GstPadProbeInfo *info, gpointer data)
{
  Link *l = data;
  int pick = g_atomic_int_get (&l->mic_pick);
  if (pick == MIC_BOTH)
    return GST_PAD_PROBE_OK;
  static int told = -1;
  if (told != pick) {
    told = pick;
    g_message ("[call] uplink from the %s mic", pick == MIC_LEFT ? "bottom" : "top");
  }
  GstBuffer *buf = gst_buffer_make_writable (GST_PAD_PROBE_INFO_BUFFER (info));
  GST_PAD_PROBE_INFO_DATA (info) = buf;
  GstMapInfo map;
  if (gst_buffer_map (buf, &map, GST_MAP_READWRITE)) {
    gint16 *s = (gint16 *) map.data;
    int from = pick == MIC_LEFT ? 0 : 1;
    for (gsize i = 0; i + 1 < map.size / 2; i += 2)
      s[i + 1 - from] = s[i + from];
    gst_buffer_unmap (buf, &map);
  }
  return GST_PAD_PROBE_OK;
}

static void
pick_mic (GstElement *bin, Link *l)
{
  g_autoptr (GstElement) e = gst_bin_get_by_name (GST_BIN (bin), "micpick");
  g_autoptr (GstPad) p = e ? gst_element_get_static_pad (e, "src") : NULL;
  if (p)
    gst_pad_add_probe (p, GST_PAD_PROBE_TYPE_BUFFER, on_pick_buffer, link_ref (l), link_unref);
}

/* ---- the echo canceller's lead ----
 *
 * For each 10 ms of the mic, webrtcdsp asks webrtcechoprobe for the far end's sound that will play "delay" ms later,
 * and the probe takes that delay to be the latency upstream of itself: here the jitterbuffer's 200 ms. But the far
 * end reaches the probe only (pipeline latency - upstream latency), 70 ms, before it plays, so the sound 200 ms ahead
 * is never there yet: the probe flushes what it holds and hands the canceller silence, and nothing is cancelled (the
 * test pipeline with 200 ms of latency in front of the probe: -17 dB of echo for good, against -50 dB without it).
 * The probe asks for that latency itself while the LATENCY event passes it, in the same thread, so only that one
 * answer is changed: it is told half of what lies between it and the loudspeaker, which is always there and still
 * leaves the canceller a lead on the echo. The pipeline's own latency queries pass the probe untouched. */

static GPrivate probe_latency_ms;   /* in this thread, the LATENCY event passing through a probe: ms + 1, or 0 */

static GstPadProbeReturn
on_probe_latency_event (GstPad *pad, GstPadProbeInfo *info, gpointer data)
{
  GstEvent *ev = GST_PAD_PROBE_INFO_EVENT (info);
  if (GST_EVENT_TYPE (ev) == GST_EVENT_LATENCY) {
    GstClockTime latency = 0;
    if (data)   /* arriving at the probe */
      gst_event_parse_latency (ev, &latency);
    g_private_set (&probe_latency_ms, data ? GUINT_TO_POINTER ((guint) (latency / GST_MSECOND) + 1) : NULL);
  }
  return GST_PAD_PROBE_OK;
}

static GstPadProbeReturn
on_probe_latency_query (GstPad *pad, GstPadProbeInfo *info, gpointer data)
{
  GstQuery *q = GST_PAD_PROBE_INFO_QUERY (info);
  guint armed = GPOINTER_TO_UINT (g_private_get (&probe_latency_ms));
  if (!armed || GST_QUERY_TYPE (q) != GST_QUERY_LATENCY)
    return GST_PAD_PROBE_OK;
  g_private_set (&probe_latency_ms, NULL);
  gboolean live;
  GstClockTime min, max;
  gst_query_parse_latency (q, &live, &min, &max);
  GstClockTime latency = (armed - 1) * GST_MSECOND, lead = latency > min ? (latency - min) / 2 : 0;
  g_message ("[call] echo canceller: %u ms ahead (%u ms upstream of the probe, %u ms to the loudspeaker)",
             (guint) (lead / GST_MSECOND), (guint) (min / GST_MSECOND), (guint) (latency / GST_MSECOND));
  gst_query_set_latency (q, live, lead, max);
  return GST_PAD_PROBE_OK;
}

static void
lead_echo_probe (GstElement *probe)
{
  g_autoptr (GstPad) src = gst_element_get_static_pad (probe, "src");
  g_autoptr (GstPad) sink = gst_element_get_static_pad (probe, "sink");
  /* armed as the event arrives, disarmed as it leaves upstream, so a stray query never meets an armed thread */
  gst_pad_add_probe (src, GST_PAD_PROBE_TYPE_EVENT_UPSTREAM, on_probe_latency_event, GINT_TO_POINTER (1), NULL);
  gst_pad_add_probe (sink, GST_PAD_PROBE_TYPE_EVENT_UPSTREAM, on_probe_latency_event, NULL, NULL);
  gst_pad_add_probe (sink, GST_PAD_PROBE_TYPE_QUERY_UPSTREAM | GST_PAD_PROBE_TYPE_PULL, on_probe_latency_query, NULL,
                     NULL);
}

/* ---- stats ---- */

typedef struct {
  GHashTable *codec_kind;       /* codec id -> "audio"/"video" */
  GHashTable *cand_type;        /* candidate id -> type */
  gint64      a_in_bytes, a_in_pkts, a_lost, a_out_pkts, v_in_bytes, v_in_pkts, v_out_pkts;
  double      a_jitter;
  char       *pair;
} StatsAcc;

static const char *
stat_kind (StatsAcc *acc, const GstStructure *s)
{
  const char *kind = gst_structure_get_string (s, "kind");
  if (!kind) {
    const char *codec = gst_structure_get_string (s, "codec-id");
    kind = codec ? g_hash_table_lookup (acc->codec_kind, codec) : NULL;
  }
  return kind;
}

static gboolean
stats_pass1 (GQuark field, const GValue *value, gpointer data)
{
  StatsAcc *acc = data;
  if (!GST_VALUE_HOLDS_STRUCTURE (value))
    return TRUE;
  const GstStructure *s = gst_value_get_structure (value);
  int type = 0;
  if (!gst_structure_get_enum (s, "type", GST_TYPE_WEBRTC_STATS_TYPE, &type))
    return TRUE;
  const char *id = gst_structure_get_string (s, "id");
  if (!id)
    return TRUE;
  if (type == GST_WEBRTC_STATS_CODEC) {
    const char *mime = gst_structure_get_string (s, "mime-type");
    if (mime)
      g_hash_table_insert (acc->codec_kind, g_strdup (id),
                           g_str_has_prefix (mime, "video") ? (gpointer) "video" : (gpointer) "audio");
  } else if (type == GST_WEBRTC_STATS_LOCAL_CANDIDATE || type == GST_WEBRTC_STATS_REMOTE_CANDIDATE) {
    const char *t = gst_structure_get_string (s, "candidate-type");
    if (t)
      g_hash_table_insert (acc->cand_type, g_strdup (id), g_strdup (t));
  }
  return TRUE;
}

/* a counter whatever integer type this GStreamer reports it in */
static gboolean
get_count (const GstStructure *s, const char *field, guint64 *out)
{
  const GValue *v = gst_structure_get_value (s, field);
  if (!v)
    return FALSE;
  if (G_VALUE_HOLDS_UINT64 (v))
    *out = g_value_get_uint64 (v);
  else if (G_VALUE_HOLDS_INT64 (v))
    *out = (guint64) MAX (0, g_value_get_int64 (v));
  else if (G_VALUE_HOLDS_UINT (v))
    *out = g_value_get_uint (v);
  else if (G_VALUE_HOLDS_INT (v))
    *out = (guint64) MAX (0, g_value_get_int (v));
  else
    return FALSE;
  return TRUE;
}

static gboolean
stats_pass2 (GQuark field, const GValue *value, gpointer data)
{
  StatsAcc *acc = data;
  if (!GST_VALUE_HOLDS_STRUCTURE (value))
    return TRUE;
  const GstStructure *s = gst_value_get_structure (value);
  int type = 0;
  if (!gst_structure_get_enum (s, "type", GST_TYPE_WEBRTC_STATS_TYPE, &type))
    return TRUE;
  guint64 u = 0;
  gint64 i = 0;
  double d = 0;
  const char *kind = stat_kind (acc, s);
  if (type == GST_WEBRTC_STATS_INBOUND_RTP) {
    gboolean video = !g_strcmp0 (kind, "video");
    if (get_count (s, "bytes-received", &u))
      *(video ? &acc->v_in_bytes : &acc->a_in_bytes) += (gint64) u;
    if (get_count (s, "packets-received", &u))
      *(video ? &acc->v_in_pkts : &acc->a_in_pkts) += (gint64) u;
    if (!video && gst_structure_get_int64 (s, "packets-lost", &i))
      acc->a_lost += i;
    if (!video && gst_structure_get_double (s, "jitter", &d))
      acc->a_jitter = d;
  } else if (type == GST_WEBRTC_STATS_OUTBOUND_RTP) {
    if (get_count (s, "packets-sent", &u))
      *(!g_strcmp0 (kind, "video") ? &acc->v_out_pkts : &acc->a_out_pkts) += (gint64) u;
  } else if (type == GST_WEBRTC_STATS_CANDIDATE_PAIR && !acc->pair) {
    const char *lc = gst_structure_get_string (s, "local-candidate-id");
    const char *rc = gst_structure_get_string (s, "remote-candidate-id");
    const char *lt = lc ? g_hash_table_lookup (acc->cand_type, lc) : NULL;
    const char *rt = rc ? g_hash_table_lookup (acc->cand_type, rc) : NULL;
    if (lt || rt)
      acc->pair = g_strdup_printf ("%s<->%s", lt ? lt : "?", rt ? rt : "?");
  }
  return TRUE;
}

static void
on_stats (GstPromise *promise, gpointer data)
{
  Link *l = data;
  if (gst_promise_wait (promise) != GST_PROMISE_RESULT_REPLIED)
    return;
  const GstStructure *reply = gst_promise_get_reply (promise);
  if (!reply)
    return;
  StatsAcc acc = { g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL),
                   g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free) };
  gst_structure_foreach (reply, stats_pass1, &acc);
  gst_structure_foreach (reply, stats_pass2, &acc);
  Hop *h = hop_new (l, HOP_STATS, acc.pair, NULL, 0);
  h->n[0] = acc.a_in_bytes;
  h->n[1] = acc.a_in_pkts;
  h->n[2] = acc.a_lost;
  h->n[3] = (gint64) (acc.a_jitter * 1000);
  h->n[4] = acc.a_out_pkts;
  h->n[5] = acc.v_in_bytes;
  h->n[6] = acc.v_in_pkts;
  h->n[7] = acc.v_out_pkts;
  h->n[8] = g_atomic_int_and (&l->mic_peak, 0);
  h->n[9] = g_atomic_int_and (&l->rx_peak, 0);
  gint mic = g_atomic_int_get (&l->mic_buffers);
  h->n[10] = mic - l->mic_buffers_stats;
  l->mic_buffers_stats = mic;
  hop_post (h);
  g_hash_table_unref (acc.codec_kind);
  g_hash_table_unref (acc.cand_type);
  g_free (acc.pair);
}

/* A microphone that gives nothing at all a few seconds in is not there for this app. Under vibeos-sandbox without
 * the microphone permission the capture stream is never linked: pulsesrc waited for a stream the sound server never
 * made ready, the far end heard nothing and nothing here said why (2026-11-25, the POCO). Said once; the call goes
 * on, the far end can still be heard. */
#define MIC_START_TIMEOUT_US (3 * G_USEC_PER_SEC)
#define MIC_STALL_BUFFERS    40      /* in one stats interval (4 s): a tenth of what a recording mic gives */

static void
check_mic (VgCallMedia *self)
{
  if (self->mic_told || g_atomic_int_get (&self->link->mic_buffers) > 0
      || g_get_monotonic_time () - self->started_at < MIC_START_TIMEOUT_US)
    return;
  self->mic_told = TRUE;
  g_message ("[call] the microphone gave nothing in %d s: it is not there for this app%s",
             (int) ((g_get_monotonic_time () - self->started_at) / G_USEC_PER_SEC),
             sandboxed () ? " (sandboxed: the microphone permission?)" : "");
  g_signal_emit (self, signals[SIG_MIC_FAILED], 0);
}

static gboolean
on_stats_timer (gpointer data)
{
  VgCallMedia *self = data;
  check_mic (self);
  if (self->stopped)
    return G_SOURCE_REMOVE;
  GstPromise *p = gst_promise_new_with_change_func (on_stats, link_ref (self->link), link_unref);
  g_signal_emit_by_name (self->webrtc, "get-stats", NULL, p);
  gst_promise_unref (p);
  return G_SOURCE_CONTINUE;
}

static double
peak_db (gint64 peak)
{
  return peak > 0 ? 20.0 * log10 ((double) peak / 32768.0) : -99.0;
}

/* ---- main thread ---- */

static gboolean
hop_dispatch (gpointer data)
{
  Hop *h = data;
  g_autoptr (VgCallMedia) self = g_weak_ref_get (&h->link->self);
  if (!self || self->stopped)
    return G_SOURCE_REMOVE;
  switch (h->kind) {
  case HOP_LOCAL_DESC:
    if (h->u) {
      g_free (self->later_offer);
      self->later_offer = g_strdup (h->b);
    }
    g_signal_emit (self, signals[SIG_LOCAL_DESC], 0, h->a, h->b);
    break;
  case HOP_ICE:
    if (h->a && *h->a)
      g_signal_emit (self, signals[SIG_ICE], 0, h->u, h->a);
    break;
  case HOP_REMOTE_SET:
    g_signal_emit (self, signals[SIG_REMOTE_SET], 0, "answer");
    break;
  case HOP_REMOTE_OFFER:
    g_signal_emit (self, signals[SIG_REMOTE_SET], 0, "offer");
    if (!self->stopped)
      prepare_answer (self);
    break;
  case HOP_CHANNEL:
    if (!self->channel) {
      self->channel = GST_WEBRTC_DATA_CHANNEL (g_object_ref (h->obj));
      GstWebRTCDataChannelState st = GST_WEBRTC_DATA_CHANNEL_STATE_CONNECTING;
      g_object_get (self->channel, "ready-state", &st, NULL);
      g_message ("[call] the far end's data channel came");
      if (st == GST_WEBRTC_DATA_CHANNEL_STATE_OPEN && !self->channel_open) {
        self->channel_open = TRUE;
        g_signal_emit (self, signals[SIG_DATA_OPEN], 0);
      }
    }
    break;
  case HOP_DATA_OPEN:
    if (self->channel && !self->channel_open) {
      self->channel_open = TRUE;
      g_message ("[call] the data channel is open");
      g_signal_emit (self, signals[SIG_DATA_OPEN], 0);
    }
    break;
  case HOP_DATA_CLOSED:
    if (self->channel_open)
      g_message ("[call] the data channel closed");
    self->channel_open = FALSE;
    break;
  case HOP_DATA_MESSAGE:
    g_signal_emit (self, signals[SIG_DATA_MESSAGE], 0, h->a);
    break;
  case HOP_ICE_STATE:
    g_signal_emit (self, signals[SIG_ICE_STATE], 0, h->a);
    break;
  case HOP_STREAM:
    g_message ("[call] remote %s stream%s", h->a, h->u ? "" : " (no branch for it: fakesink)");
    if (!g_strcmp0 (h->a, "video") && h->u) {
      self->remote_video = TRUE;
      g_signal_emit (self, signals[SIG_VIDEO], 0);
    }
    break;
  case HOP_STATS:
    g_message ("[call] stats: path=%s audio in %" G_GINT64_FORMAT " B / %" G_GINT64_FORMAT " pkts, lost %"
               G_GINT64_FORMAT ", jitter %" G_GINT64_FORMAT " ms, out %" G_GINT64_FORMAT " pkts; video in %"
               G_GINT64_FORMAT " B / %" G_GINT64_FORMAT " pkts, out %" G_GINT64_FORMAT " pkts; mic peak %.0f dB, "
               "far end peak %.0f dB; mic %" G_GINT64_FORMAT " buffers", h->a ? h->a : "?", h->n[0], h->n[1], h->n[2],
               h->n[3], h->n[4], h->n[5], h->n[6], h->n[7], peak_db (h->n[8]), peak_db (h->n[9]), h->n[10]);
    /* A microphone that started and then all but stopped: 90-100 buffers a second when it records. pipewiresrc on
     * the pipeline's PipeWire clock did that the moment the far end began to play (2026-11-25, the POCO, call
     * 2511: out 108 packets, then one a second; the agent heard nothing). Logged, the call screen is not told. */
    if (g_atomic_int_get (&h->link->mic_buffers) > h->n[10]) {
      gboolean stalled = h->n[10] < MIC_STALL_BUFFERS;
      if (stalled != self->mic_stalled) {
        self->mic_stalled = stalled;
        if (stalled)
          g_message ("[call] the microphone stalled (%" G_GINT64_FORMAT " buffers since the last stats)", h->n[10]);
        else
          g_message ("[call] the microphone flows again");
      }
    }
    g_signal_emit (self, signals[SIG_STATS], 0, h->n[0], h->n[9]);
    break;
  case HOP_FAILED:
    g_message ("[call] media: %s", h->a);
    g_signal_emit (self, signals[SIG_FAILED], 0, h->a);
    break;
  case HOP_LOG:
    g_message ("[call] media: %s", h->a);
    break;
  case HOP_NEGOTIATION:
    g_message ("[call] media: %s", h->a);
    g_signal_emit (self, signals[SIG_NEGOTIATION_FAILED], 0, h->a);
    break;
  }
  return G_SOURCE_REMOVE;
}

static void remove_camera_source (VgCallMedia *self);
static gboolean add_camera_source (VgCallMedia *self);
static void force_keyframe (VgCallMedia *self);

static gboolean
restart_camera (gpointer data)
{
  VgCallMedia *self = data;
  self->camera_restart = 0;
  if (self->stopped || !self->cam_src)
    return G_SOURCE_REMOVE;
  remove_camera_source (self);
  if (add_camera_source (self))
    force_keyframe (self);
  return G_SOURCE_REMOVE;
}

static gboolean
on_bus (GstBus *bus, GstMessage *m, gpointer data)
{
  if (GST_MESSAGE_TYPE (m) == GST_MESSAGE_ERROR || GST_MESSAGE_TYPE (m) == GST_MESSAGE_WARNING) {
    g_autoptr (GError) e = NULL;
    g_autofree char *dbg = NULL;
    if (GST_MESSAGE_TYPE (m) == GST_MESSAGE_ERROR)
      gst_message_parse_error (m, &e, &dbg);
    else
      gst_message_parse_warning (m, &e, &dbg);
    g_message ("[call] gst %s from %s: %s", GST_MESSAGE_TYPE (m) == GST_MESSAGE_ERROR ? "error" : "warning",
               GST_OBJECT_NAME (GST_MESSAGE_SRC (m)), e ? e->message : "?");
    VgCallMedia *self = data;
    /* the camera's source stopped (its streaming thread ended: a sensor gone, a flow error): made again, a few
     * times in a call */
    if (GST_MESSAGE_TYPE (m) == GST_MESSAGE_ERROR && self->cam_src && !self->stopped
        && (GST_MESSAGE_SRC (m) == GST_OBJECT (self->cam_src)
            || gst_object_has_as_ancestor (GST_MESSAGE_SRC (m), GST_OBJECT (self->cam_src)))
        && self->camera_restarts < 3 && !self->camera_restart) {
      g_message ("[call] the camera stopped (%s): made again", dbg ? dbg : "?");
      self->camera_restarts++;
      self->camera_restart = g_idle_add (restart_camera, self);
    }
  } else if (GST_MESSAGE_TYPE (m) == GST_MESSAGE_CLOCK_LOST) {
    /* pipewiresrc's stream paused and came back (a driver or quantum change). Its clock is not the pipeline's
     * (provide-clock=false), so this is only said */
    g_message ("[call] gst clock lost from %s", GST_OBJECT_NAME (GST_MESSAGE_SRC (m)));
  }
  return G_SOURCE_CONTINUE;
}

/* ---- building ---- */

static GstElement *
bin (const char *desc, GError **error)
{
  GstElement *b = gst_parse_bin_from_description (desc, TRUE, error);
  if (!b)
    g_message ("[call] could not build \"%s\"", desc);
  return b;
}

static void
set_if (gpointer e, const char *prop, gboolean v)
{
  if (e && g_object_class_find_property (G_OBJECT_GET_CLASS (e), prop))
    g_object_set (e, prop, v, NULL);
}

static GstElement *
by_name (GstElement *in, const char *name)
{
  return in ? gst_bin_get_by_name (GST_BIN (in), name) : NULL;
}

/* "turn://user:pass@host:port", both escaped; an IPv6 address in brackets */
static char *
server_uri (const char *scheme, const char *host, gint64 port, const char *user, const char *pass)
{
  g_autofree char *h = strchr (host, ':') ? g_strdup_printf ("[%s]", host) : g_strdup (host);
  if (!user)
    return g_strdup_printf ("%s://%s:%" G_GINT64_FORMAT, scheme, h, port);
  g_autofree char *u = g_uri_escape_string (user, NULL, FALSE);
  g_autofree char *p = g_uri_escape_string (pass ? pass : "", NULL, FALSE);
  return g_strdup_printf ("%s://%s:%s@%s:%" G_GINT64_FORMAT, scheme, u, p, h, port);
}

/* The call's servers from TDLib (callStateReady.servers): its WebRTC ones as TURN (UDP) and STUN servers, the way
 * the official clients of 11.0.0 use them. Telegram's own reflectors speak a protocol of their own that only
 * tgcalls has: they are left out (the far end's candidates on them fail their checks, and the pair goes another
 * way). webrtcbin takes one STUN server: the first. The logs name how many, never an address. */
static void
configure_ice (GstElement *w, JsonArray *servers)
{
  g_autofree char *stun = NULL;
  guint turns = 0, reflectors = 0;
  for (guint i = 0; servers && i < json_array_get_length (servers); i++) {
    JsonObject *s = json_array_get_object_element (servers, i);
    JsonObject *type = s && json_object_has_member (s, "type") ? json_object_get_object_member (s, "type") : NULL;
    const char *t = type ? json_object_get_string_member_with_default (type, "@type", "") : "";
    if (g_str_equal (t, "callServerTypeTelegramReflector")) {
      reflectors++;
      continue;
    }
    if (!g_str_equal (t, "callServerTypeWebrtc"))
      continue;
    gint64 port = json_object_get_int_member_with_default (s, "port", 0);
    const char *user = json_object_get_string_member_with_default (type, "username", "");
    const char *pass = json_object_get_string_member_with_default (type, "password", "");
    const char *hosts[] = { json_object_get_string_member_with_default (s, "ip_address", ""),
                            json_object_get_string_member_with_default (s, "ipv6_address", "") };
    for (guint k = 0; k < G_N_ELEMENTS (hosts); k++) {
      if (!hosts[k] || !*hosts[k] || port <= 0 || port > 65535)
        continue;
      if (json_object_get_boolean_member_with_default (type, "supports_turn", FALSE) && *user && *pass) {
        g_autofree char *uri = server_uri ("turn", hosts[k], port, user, pass);
        gboolean ok = FALSE;
        g_signal_emit_by_name (w, "add-turn-server", uri, &ok);
        turns += ok;
      }
      if (json_object_get_boolean_member_with_default (type, "supports_stun", FALSE) && !stun)
        stun = server_uri ("stun", hosts[k], port, NULL, NULL);
    }
  }
  if (stun)
    g_object_set (w, "stun-server", stun, NULL);
  g_message ("[call] servers: %u TURN, %s STUN, %u reflectors left out", turns, stun ? "a" : "no", reflectors);
}

/* the address of the interface the default route goes out of (no packet is sent: a UDP connect only picks it) */
static char *
default_route_ip (void)
{
  g_autoptr (GSocket) s = g_socket_new (G_SOCKET_FAMILY_IPV4, G_SOCKET_TYPE_DATAGRAM, G_SOCKET_PROTOCOL_UDP, NULL);
  g_autoptr (GInetAddress) dst = g_inet_address_new_from_string ("1.1.1.1");
  g_autoptr (GSocketAddress) to = g_inet_socket_address_new (dst, 53);
  if (!s || !g_socket_connect (s, to, NULL, NULL))
    return NULL;
  g_autoptr (GSocketAddress) local = g_socket_get_local_address (s, NULL);
  if (!G_IS_INET_SOCKET_ADDRESS (local))
    return NULL;
  return g_inet_address_to_string (g_inet_socket_address_get_address (G_INET_SOCKET_ADDRESS (local)));
}

/* UDP only, and only on the interface that carries the default route (media.py): with ICE-TCP pairs the DTLS
 * records arrived corrupted on the phone (libnice 0.1.23 against libwebrtc), and the USB gadget address,
 * link-local and ULA IPv6 candidates let the far end switch pairs mid-handshake */
static void
restrict_ice (GstElement *w)
{
  GObject *ice = NULL;
  if (!g_object_class_find_property (G_OBJECT_GET_CLASS (w), "ice-agent"))
    return;
  g_object_get (w, "ice-agent", &ice, NULL);
  if (!ice)
    return;
  set_if (ice, "ice-tcp", FALSE);
  /* no UPnP port mappings asked of the router: libnice would ask for one in each call, and its timers outlived the
   * agent (a crash on the desk, after a call's end) */
  GObject *agent = NULL;
  if (g_object_class_find_property (G_OBJECT_GET_CLASS (ice), "agent"))
    g_object_get (ice, "agent", &agent, NULL);
  if (agent && g_object_class_find_property (G_OBJECT_GET_CLASS (agent), "upnp"))
    g_object_set (agent, "upnp", FALSE, NULL);
  g_clear_object (&agent);
  g_autofree char *ip = default_route_ip ();
  if (ip && g_signal_lookup ("add-local-ip-address", G_OBJECT_TYPE (ice))) {
    gboolean ok = FALSE;
    g_signal_emit_by_name (ice, "add-local-ip-address", ip, &ok);
    g_message ("[call] ICE gathering on the default route's address%s", ok ? "" : " (refused)");
  }
  g_object_unref (ice);
}

/* the remote description's text (the pending one while an offer is being answered), or NULL */
static char *
remote_sdp_text (VgCallMedia *self)
{
  GstWebRTCSessionDescription *d = NULL;
  g_object_get (self->webrtc, "remote-description", &d, NULL);
  if (!d)
    return self->remote_offer ? g_strdup (self->remote_offer) : NULL;
  char *text = gst_sdp_message_as_text (d->sdp);
  gst_webrtc_session_description_free (d);
  return text;
}

/* The m-line index of the first live section of kind `media` ("audio", "video"; NULL: section `want`), and the
 * payload type its a=rtpmap gives `codec` (case aside), or -1 */
static int
sdp_find (const char *sdp, const char *media, int want, const char *codec, int *pt)
{
  *pt = -1;
  if (!sdp)
    return -1;
  g_auto (GStrv) lines = g_regex_split_simple ("\r?\n", sdp, 0, 0);
  int mline = -1, found = -1;
  for (guint i = 0; lines[i]; i++) {
    const char *l = lines[i];
    if (g_str_has_prefix (l, "m=")) {
      mline++;
      if (found >= 0)
        break;
      gboolean kind = media ? g_str_has_prefix (l + 2, media) && l[2 + strlen (media)] == ' ' : mline == want;
      const char *port = strchr (l, ' ');
      if (kind && port && atoi (port + 1) != 0)    /* port 0: a rejected section */
        found = mline;
      continue;
    }
    if (found < 0 || *pt >= 0 || !g_str_has_prefix (l, "a=rtpmap:"))
      continue;
    const char *sp = strchr (l, ' ');
    if (sp && !g_ascii_strncasecmp (sp + 1, codec, strlen (codec)) && sp[1 + strlen (codec)] == '/')
      *pt = atoi (l + 9);
  }
  return found;
}

static void
sdp_section (const char *sdp, int mline, const char *codec, int *pt)
{
  sdp_find (sdp, NULL, mline, codec, pt);
}

static GstElement *
camera_source (guint index, GError **error)
{
  if (vg_call_media_test_mode ()) {
    /* a caps filter cannot end a description: the parser wants an element after it */
    g_autofree char *desc = g_strdup_printf ("videotestsrc is-live=true pattern=%s ! capsfilter "
                                             "caps=\"video/x-raw,width=480,height=640,framerate=15/1\"",
                                             index == 0 ? "smpte" : "ball");
    return bin (desc, error);
  }
  g_mutex_lock (&cam_lock);
  GstDevice *dev = cameras && index < cameras->len ? gst_object_ref (cameras->pdata[index]) : NULL;
  g_mutex_unlock (&cam_lock);
  if (!dev) {
    g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "no camera");
    return NULL;
  }
  /* VGA at 15: a phone call needs no more, and it leaves the encoder and the uplink headroom (CallManager.kt
   * startCapture 640x480) */
  GstElement *b = gst_bin_new (NULL);
  GstElement *src = gst_device_create_element (dev, NULL);
  gst_object_unref (dev);
  GstElement *rest = bin ("videoconvert ! videoscale ! videorate"
                          " ! capsfilter caps=\"video/x-raw,width=640,height=480,framerate=15/1\"", error);
  if (!src || !rest) {
    g_clear_pointer (&src, gst_object_unref);
    g_clear_pointer (&rest, gst_object_unref);
    gst_object_unref (b);
    return NULL;
  }
  gst_bin_add_many (GST_BIN (b), src, rest, NULL);
  gst_element_link (src, rest);
  g_autoptr (GstPad) out = gst_element_get_static_pad (rest, "src");
  gst_element_add_pad (b, gst_ghost_pad_new ("src", out));
  return b;
}

/* the transceiver a video request left receive-only, if any: the camera goes into IT (sink_<mline>), not into a
 * second m=video */
static int
idle_video_mline (VgCallMedia *self)
{
  GArray *all = NULL;
  int found = -1;
  g_signal_emit_by_name (self->webrtc, "get-transceivers", &all);
  for (guint i = 0; all && i < all->len && found < 0; i++) {
    GstWebRTCRTPTransceiver *t = g_array_index (all, GstWebRTCRTPTransceiver *, i);
    GstWebRTCKind kind = GST_WEBRTC_KIND_UNKNOWN;
    guint mline = G_MAXUINT;
    g_object_get (t, "kind", &kind, "mlineindex", &mline, NULL);
    if (kind == GST_WEBRTC_KIND_VIDEO && mline != G_MAXUINT)
      found = (int) mline;
  }
  if (all)
    g_array_unref (all);
  return found;
}

static void
set_video_direction (VgCallMedia *self, GstWebRTCRTPTransceiverDirection dir, gboolean only_inactive)
{
  GArray *all = NULL;
  g_signal_emit_by_name (self->webrtc, "get-transceivers", &all);
  for (guint i = 0; all && i < all->len; i++) {
    GstWebRTCRTPTransceiver *t = g_array_index (all, GstWebRTCRTPTransceiver *, i);
    GstWebRTCKind kind = GST_WEBRTC_KIND_UNKNOWN;
    GstWebRTCRTPTransceiverDirection cur = GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_NONE;
    g_object_get (t, "kind", &kind, "direction", &cur, NULL);
    if (kind != GST_WEBRTC_KIND_VIDEO)
      continue;
    if (only_inactive && cur != GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_INACTIVE)
      continue;
    g_object_set (t, "direction", dir, NULL);
  }
  if (all)
    g_array_unref (all);
}

static gboolean
add_camera_source (VgCallMedia *self)
{
  g_autoptr (GError) error = NULL;
  GstElement *src = camera_source (self->camera, &error);
  if (!src) {
    g_message ("[call] camera %u: %s", self->camera, error ? error->message : "?");
    return FALSE;
  }
  gst_bin_add (GST_BIN (self->pipe), src);
  if (!gst_element_link (src, self->vid_bin) || !gst_element_sync_state_with_parent (src)) {
    gst_element_set_state (src, GST_STATE_NULL);
    gst_bin_remove (GST_BIN (self->pipe), src);
    return FALSE;
  }
  self->cam_src = src;
  g_atomic_int_set (&self->link->has_camera, 1);
  return TRUE;
}

static void
remove_camera_source (VgCallMedia *self)
{
  if (!self->cam_src)
    return;
  /* it must let go of the sensor (and stop its streaming thread) before the unlink */
  gst_element_set_state (self->cam_src, GST_STATE_NULL);
  gst_element_unlink (self->cam_src, self->vid_bin);
  gst_bin_remove (GST_BIN (self->pipe), self->cam_src);
  self->cam_src = NULL;
  g_atomic_int_set (&self->link->has_camera, 0);
}

static void
force_keyframe (VgCallMedia *self)
{
  g_autoptr (GstElement) enc = by_name (self->vid_bin, "venc");
  g_autoptr (GstPad) sink = enc ? gst_element_get_static_pad (enc, "sink") : NULL;
  if (sink)
    gst_pad_send_event (sink, gst_event_new_custom (GST_EVENT_CUSTOM_DOWNSTREAM,
                          gst_structure_new ("GstForceKeyUnit", "timestamp", G_TYPE_UINT64, GST_CLOCK_TIME_NONE,
                                             "stream-time", G_TYPE_UINT64, GST_CLOCK_TIME_NONE,
                                             "running-time", G_TYPE_UINT64, GST_CLOCK_TIME_NONE,
                                             "all-headers", G_TYPE_BOOLEAN, TRUE, "count", G_TYPE_UINT, 0, NULL)));
}

gboolean
vg_call_media_start_video (VgCallMedia *self)
{
  if (!VG_IS_CALL_MEDIA (self))
    return FALSE;
  if (self->stopped || !vg_call_media_can_send_video ())
    return FALSE;
  if (self->vid_bin) {                   /* back after a stop_video: a source into the branch that is still there */
    if (!self->cam_src && !add_camera_source (self))
      return FALSE;
    vg_call_media_set_camera (self, TRUE);
    set_video_direction (self, GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_SENDRECV, FALSE);
    g_signal_emit (self, signals[SIG_VIDEO], 0);
    return TRUE;
  }
  g_autoptr (GError) error = NULL;
  int mline = idle_video_mline (self);
  /* the far end's payload type for VP8 on the m-line the camera goes into, when it named one */
  int pt = -1;
  if (mline >= 0) {
    g_autofree char *remote = remote_sdp_text (self);
    sdp_section (remote, mline, "VP8", &pt);
  }
  if (pt < 0)
    pt = 96;
  /* the encoder: VP8 at 600 kbit/s, realtime, a keyframe every 2 s (media.py); the preview: a quarter-size copy
   * for the self-view, dropped rather than queued when the screen is slow */
  g_autofree char *desc = g_strdup_printf (
    "videoconvert ! tee name=t"
    " ! queue max-size-buffers=2 leaky=downstream ! valve name=camvalve ! videoconvert"
    " ! vp8enc name=venc deadline=1 cpu-used=8 target-bitrate=600000 keyframe-max-dist=30"
    " ! rtpvp8pay pt=%d ! capsfilter caps=\"application/x-rtp,media=video,encoding-name=VP8,payload=%d\""
    " t. ! queue max-size-buffers=1 leaky=downstream ! videoscale ! video/x-raw,width=240"
    " ! videoconvert ! gtk4paintablesink name=lsink sync=false async=false", pt, pt);
  GstElement *vb = bin (desc, &error);
  if (!vb)
    return FALSE;
  self->vid_bin = vb;
  gst_bin_add (GST_BIN (self->pipe), vb);
  g_autoptr (GstElement) lsink = by_name (vb, "lsink");
  g_clear_object (&self->local_paintable);
  if (lsink)
    g_object_get (lsink, "paintable", &self->local_paintable, NULL);
  /* webrtcbin refuses a sink pad for a receive-only (or inactive) transceiver: it sends from here on */
  if (mline >= 0)
    set_video_direction (self, GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_SENDRECV, FALSE);
  g_autofree char *name = mline >= 0 ? g_strdup_printf ("sink_%d", mline) : NULL;
  GstPadTemplate *tmpl = gst_element_get_pad_template (self->webrtc, "sink_%u");
  self->vid_pad = gst_element_request_pad (self->webrtc, tmpl, name, NULL);
  g_autoptr (GstPad) out = gst_element_get_static_pad (vb, "src");
  if (!self->vid_pad || gst_pad_link (out, self->vid_pad) != GST_PAD_LINK_OK) {
    g_message ("[call] the camera could not join the call");
    if (self->vid_pad)
      gst_element_release_request_pad (self->webrtc, self->vid_pad);
    g_clear_pointer (&self->vid_pad, gst_object_unref);
    gst_element_set_state (vb, GST_STATE_NULL);
    gst_bin_remove (GST_BIN (self->pipe), vb);
    self->vid_bin = NULL;
    g_clear_object (&self->local_paintable);
    if (mline >= 0)
      set_video_direction (self, GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_RECVONLY, FALSE);
    return FALSE;
  }
  gst_element_sync_state_with_parent (vb);
  if (!add_camera_source (self))
    return FALSE;
  self->camera_on = TRUE;
  set_video_direction (self, GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_SENDRECV, FALSE);
  g_message ("[call] camera %u on (%s)", self->camera, mline >= 0 ? "into the receiving transceiver" : "new");
  g_signal_emit (self, signals[SIG_VIDEO], 0);
  return TRUE;
}

/* the senders of the answer in: the microphone at the far end's Opus payload type and m-line (a callee's), the
 * camera into the far end's video section when the call wants it; then the answer once their caps are there */
static gboolean
on_answer_wait (gpointer data)
{
  VgCallMedia *self = data;
  if (!senders_ready (self) && ++self->answer_waited < 30)
    return G_SOURCE_CONTINUE;
  self->answer_wait = 0;
  if (!self->stopped) {
    fix_answer_directions (self->link);
    create (self->link, FALSE);
  }
  return G_SOURCE_REMOVE;
}

static void
prepare_answer (VgCallMedia *self)
{
  g_autofree char *offer = remote_sdp_text (self);
  if (!self->mic) {
    int pt;
    int mline = sdp_find (offer, "audio", -1, "opus", &pt);
    if (mline < 0)
      g_message ("[call] the far end's offer has no audio");
    else
      add_mic (self, mline, pt >= 0 ? pt : 111);
  }
  if (self->want_video && !self->vid_bin && vg_call_media_can_send_video ())
    vg_call_media_start_video (self);
  g_clear_handle_id (&self->answer_wait, g_source_remove);
  self->answer_waited = 0;
  if (senders_ready (self)) {
    fix_answer_directions (self->link);
    create (self->link, FALSE);
  } else {
    self->answer_wait = g_timeout_add (50, on_answer_wait, self);
  }
}

void
vg_call_media_stop_video (VgCallMedia *self)
{
  if (!VG_IS_CALL_MEDIA (self))
    return;
  if (self->stopped || !self->vid_bin)
    return;
  vg_call_media_set_camera (self, FALSE);
  remove_camera_source (self);
  set_video_direction (self, GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_INACTIVE, FALSE);
  g_signal_emit (self, signals[SIG_VIDEO], 0);
}

void
vg_call_media_set_camera (VgCallMedia *self, gboolean on)
{
  if (!VG_IS_CALL_MEDIA (self))
    return;
  self->camera_on = on;
  g_autoptr (GstElement) v = by_name (self->vid_bin, "camvalve");
  if (v)
    g_object_set (v, "drop", !on, NULL);
  if (on)
    force_keyframe (self);
}

void
vg_call_media_allow_receiving_video (VgCallMedia *self)
{
  if (!VG_IS_CALL_MEDIA (self))
    return;
  g_atomic_int_set (&self->link->receive_video, 1);
  if (!self->stopped)
    set_video_direction (self, GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_RECVONLY, TRUE);
}

/* a receive-only m=video for an offer from a pipeline without a camera: a rebuilt session keeps its m-lines (the far
 * end refuses an offer that drops one), and a video call from a phone without a camera still shows the other's */
void
vg_call_media_add_video_transceiver (VgCallMedia *self)
{
  if (!VG_IS_CALL_MEDIA (self) || self->stopped || idle_video_mline (self) >= 0 || self->vid_bin)
    return;
  g_autoptr (GstCaps) caps = gst_caps_from_string ("application/x-rtp,media=video,encoding-name=VP8,payload=96,"
                                                   "clock-rate=90000");
  GstWebRTCRTPTransceiver *t = NULL;
  g_signal_emit_by_name (self->webrtc, "add-transceiver", GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_RECVONLY, caps, &t);
  g_clear_object (&t);
  g_atomic_int_set (&self->link->receive_video, 1);
}

void
vg_call_media_set_receive_video (VgCallMedia *self, gboolean on)
{
  if (!VG_IS_CALL_MEDIA (self))
    return;
  g_atomic_int_set (&self->link->receive_video, on ? 1 : 0);
}

gboolean
vg_call_media_can_flip (VgCallMedia *self)
{
  return self && n_cameras () > 1;
}

gboolean
vg_call_media_front_camera (VgCallMedia *self)
{
  return !self || self->camera == 0;
}

/* front <-> back while the call runs: the old source stops (it lets go of the sensor first), a new one links into
 * the same send branch; encoder, payloader and webrtcbin's pad stay (media.py flip) */
gboolean
vg_call_media_flip (VgCallMedia *self)
{
  if (!VG_IS_CALL_MEDIA (self))
    return FALSE;
  if (self->stopped || !self->vid_bin || n_cameras () < 2)
    return FALSE;
  guint prev = self->camera;
  remove_camera_source (self);
  self->camera = (prev + 1) % n_cameras ();
  if (!add_camera_source (self)) {
    g_message ("[call] flip: camera %u did not start, back to %u", self->camera, prev);
    self->camera = prev;
    add_camera_source (self);
    return FALSE;
  }
  /* the far end's decoder needs a keyframe of the new picture now, not at the next scheduled one */
  force_keyframe (self);
  g_signal_emit (self, signals[SIG_VIDEO], 0);
  return TRUE;
}

void
vg_call_media_set_mic (VgCallMedia *self, gboolean on)
{
  if (!VG_IS_CALL_MEDIA (self))
    return;
  self->mic_on = on;
  g_autoptr (GstElement) v = by_name (self->pipe, "micvol");
  if (v)
    g_object_set (v, "mute", !on || self->held, NULL);
}

/* a phone call is up: the mic and the far end's voice silent (the streams go on, so that the call comes back as
 * it was), until the phone call is over */
void
vg_call_media_set_hold (VgCallMedia *self, gboolean on)
{
  if (!VG_IS_CALL_MEDIA (self) || self->held == on)
    return;
  self->held = on;
  g_autoptr (GstElement) mic = by_name (self->pipe, "micvol");
  if (mic)
    g_object_set (mic, "mute", !self->mic_on || on, NULL);
  g_autoptr (GstElement) out = self->link && self->link->rx_audio ? by_name (self->link->rx_audio, "outvol") : NULL;
  if (out)
    g_object_set (out, "mute", on, NULL);
  g_message ("[call] %s", on ? "on hold: a phone call" : "off hold");
}

static void
amixer (const char *control, const char *value)
{
  g_autofree char *name = g_strdup_printf ("name='%s'", control);
  const char *argv[] = { "amixer", "-q", "-c", "0", "cset", name, value, NULL };
  g_autoptr (GSubprocess) p = g_subprocess_newv (argv, G_SUBPROCESS_FLAGS_STDOUT_SILENCE |
                                                 G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL);
  if (p)
    g_subprocess_wait_async (p, NULL, NULL, NULL);
}

/* The POCO X3's two TAS2562 amps on one I2S link (media.py route): "earpiece" = the top amp ('Left') alone at
 * -10 dB, the bottom one muted; "speaker" = both at 0 dB. 108 is the driver's real 0 dB (110 reads past its gain
 * table and once muted both). Both amps take the mix of both slots, or the earpiece sat on the empty one. */
static void
poco_route (gboolean speaker)
{
  if (sandboxed () || poco_call_routing ())
    return;   /* no /dev/snd (vg_call_media_can_route said no), or the sound server routes: apply_rx_props */
  amixer ("Left ASI1 Sel", "LeftRightDiv2");
  amixer ("Right ASI1 Sel", "LeftRightDiv2");
  amixer ("Left Digital Volume Control", speaker ? "108" : "98");
  amixer ("Right Digital Volume Control", speaker ? "108" : "0");
}

/* runs in the far end's streaming thread, held just upstream of the sink: the sink makes its stream again (with
 * the properties now set) and the thread goes on into it. The sink alone to READY and back did not work: the
 * thread pushing into it got FLUSHING and stopped for good (a silent test, 2026-11-25). Not async, so the pipeline
 * keeps its state while the sink comes back. */
static GstPadProbeReturn
remake_sink (GstPad *pad, GstPadProbeInfo *info, gpointer data)
{
  GstElement *sink = data;
  gst_element_set_state (sink, GST_STATE_NULL);
  g_object_set (sink, "async", FALSE, NULL);
  gst_element_sync_state_with_parent (sink);
  return GST_PAD_PROBE_REMOVE;
}

/* The far end's stream as VibeOS's call routing reads it (vibeos-session's call-routing.lua): an app that plays with
 * media.role "Communication" and records is in a call, which goes to a connected car or headset, as on Android;
 * vibeos.call.route "phone" keeps it on the phone, once the user has picked the earpiece or the loudspeaker. The
 * POCO's earpiece hook reads the same role: there the loudspeaker is a stream without it (and no car then). */
static GstStructure *
rx_props (VgCallMedia *self)
{
  GstStructure *props = gst_structure_new_empty ("props");
  if (!(device () == 2 && poco_call_routing () && self->speaker))
    gst_structure_set (props, "media.role", G_TYPE_STRING, "Communication", NULL);
  if (self->on_phone)
    gst_structure_set (props, "vibeos.call.route", G_TYPE_STRING, "phone", NULL);
  return props;
}

/* the far end's stream with rx_props: pulsesink reads the properties when it makes its stream, so a playing one is
 * made again, on the system clock the pipeline runs on (on the sink's own clock it would leave the pipeline without
 * one: there the change waits for the next stream) */
static void
apply_rx_props (VgCallMedia *self)
{
  g_autoptr (GstElement) sink = by_name (self->link->rx_audio, "rxsink");
  if (!sink)
    return;
  g_autoptr (GstStructure) props = rx_props (self);
  GstStructure *now = NULL;
  g_object_get (sink, "stream-properties", &now, NULL);
  gboolean same = now && gst_structure_is_equal (now, props);
  g_clear_pointer (&now, gst_structure_free);
  if (same)
    return;
  GstState state = GST_STATE_NULL;
  gst_element_get_state (sink, &state, NULL, 0);
  if (state >= GST_STATE_PAUSED && !self->system_clock) {
    g_message ("[call] the far end's stream keeps its properties until it is made again (the pipeline's clock is its)");
    return;
  }
  g_object_set (sink, "stream-properties", props, NULL);
  if (state >= GST_STATE_PAUSED) {
    g_autoptr (GstPad) in = gst_element_get_static_pad (sink, "sink");
    g_autoptr (GstPad) up = in ? gst_pad_get_peer (in) : NULL;
    if (up)
      gst_pad_add_probe (up, GST_PAD_PROBE_TYPE_BLOCK_DOWNSTREAM, remake_sink, gst_object_ref (sink),
                         gst_object_unref);
  }
  g_message ("[call] the far end's stream: role %s%s", gst_structure_has_field (props, "media.role") ? "Communication"
             : "none", self->on_phone ? ", kept on the phone" : "");
}

void
vg_call_media_keep_on_phone (VgCallMedia *self)
{
  if (!VG_IS_CALL_MEDIA (self) || self->on_phone)
    return;
  self->on_phone = TRUE;
  if (!self->stopped && !vg_call_media_test_mode ())
    apply_rx_props (self);
}

void
vg_call_media_set_speaker (VgCallMedia *self, gboolean on)
{
  if (!VG_IS_CALL_MEDIA (self))
    return;
  self->speaker = on;
  if (self->stopped)
    return;
  if (!vg_call_media_test_mode ())
    apply_rx_props (self);
  if (device () == 2 && !vg_call_media_test_mode ()) {
    if (poco_call_routing ())
      g_message ("[call] audio to the %s (the sound server routes it)", on ? "loudspeaker" : "earpiece");
    else
      poco_route (on);
    return;
  }
  if (device () != 1 && !vg_call_media_test_mode ())
    return;
  /* S10e: the earpiece is the sink's left channel (the top amp), turned down to ear level; the loudspeaker is the
   * bottom one alone, as the stock phone does it, so the top amp is not playing beside the mic the call then uses.
   * On a car or a headset neither: its hands-free sink is mono, and one channel of two came out at half (the
   * earpiece's at 0.35 of that), so there the voice is both channels at full level. */
  g_autoptr (GstElement) pan = by_name (self->link->rx_audio, "pan");
  g_autoptr (GstElement) vol = by_name (self->link->rx_audio, "outvol");
  const char *env = g_getenv ("VIBEGRAM_EARPIECE_GAIN");
  double ear = env ? g_ascii_strtod (env, NULL) : 0.35;
  gboolean bt = self->on_bluetooth;
  if (!vg_call_media_test_mode ())
    g_atomic_int_set (&self->link->mic_pick, on ? MIC_RIGHT : MIC_LEFT);
  if (pan)
    g_object_set (pan, "panorama", bt ? 0.0f : on ? 1.0f : -1.0f, NULL);
  if (vol)
    g_object_set (vol, "volume", bt || on ? 1.0 : CLAMP (ear, 0.0, 1.0), NULL);
  g_message ("[call] audio to the %s%s", bt ? "car or headset" : on ? "loudspeaker" : "earpiece",
             vg_call_media_test_mode () ? " (test media: a fakesink)" : "");
}

/* S10e: whether the far end's stream plays on a Bluetooth device (VibeOS gives a call to a connected car or headset,
 * and takes it back when the device goes), and the earpiece's shaping off or on again with it */
static gboolean
bt_check (gpointer data)
{
  VgCallMedia *self = data;
  g_autoptr (GstElement) sink = by_name (self->link->rx_audio, "rxsink");
  g_autofree char *dev = NULL;
  if (sink)
    g_object_get (sink, "current-device", &dev, NULL);
  gboolean bt = dev && g_str_has_prefix (dev, "bluez_output.");
  if (bt != self->on_bluetooth) {
    self->on_bluetooth = bt;
    g_message ("[call] the far end's voice %s", bt ? "plays on a car or headset" : "plays on the phone again");
    vg_call_media_set_speaker (self, self->speaker);
  }
  return G_SOURCE_CONTINUE;
}

/* the transceiver of m-line `mline` ("get-transceiver" counts transceivers, not m-lines) */
static void
set_mline_direction (VgCallMedia *self, int mline, GstWebRTCRTPTransceiverDirection dir)
{
  GArray *all = NULL;
  g_signal_emit_by_name (self->webrtc, "get-transceivers", &all);
  for (guint i = 0; all && i < all->len; i++) {
    GstWebRTCRTPTransceiver *t = g_array_index (all, GstWebRTCRTPTransceiver *, i);
    guint m = G_MAXUINT;
    g_object_get (t, "mlineindex", &m, NULL);
    if (m == (guint) mline)
      g_object_set (t, "direction", dir, NULL);
  }
  if (all)
    g_array_unref (all);
}

/* The microphone (a test tone with VIBEGRAM_CALL_TEST_MEDIA) through WebRTC's echo canceller, into webrtcbin's pad
 * for m-line `mline` (-1: a new transceiver) as Opus at payload type `pt`. On a loudspeaker phone the far end would
 * otherwise hear itself (webrtcdsp leaves the user's sound server alone); gain control off: its analog mode once
 * turned the real mic down to a third (YesMan's media.py). */
static gboolean
add_mic (VgCallMedia *self, int mline, int pt)
{
  if (self->mic)
    return TRUE;
  gboolean test = vg_call_media_test_mode ();
  gboolean dsp = has_factory ("webrtcdsp") && has_factory ("webrtcechoprobe");
  /* The S10e's mics and speakers run 4096-frame ALSA periods (85 ms): an 80 ms ring overflowed on every one
   * ("Can't record audio fast enough"), and each dropped piece moved the mic against the echo canceller's probe. */
  gboolean s10e = device () == 1 && !test;
  /* In vibeos-sandbox the capture goes through PipeWire itself: there every pulsesrc failed while pipewiresrc
   * recorded, the microphone permission given. Never the pipeline's clock: pipewiresrc waits for each buffer on it,
   * and the clock stopped matching the buffers' times once the far end's sound began (YesMan, 2026-11-25). */
  gboolean pw_mic = !test && sandboxed () && has_factory ("pipewiresrc");
  /* pipewiresrc asks the sound server never to move its stream (node.dont-reconnect): the card's nodes all go and
   * come back when its profile changes, as it does when a call moves to the POCO's earpiece */
#define PW_MIC_RELINK "stream-properties=\"props,node.dont-reconnect=false,media.role=Communication\""
  /* the microphone's stream says it is a call's too (call-routing.lua needs it on the far end's alone) */
#define MIC_ROLE "stream-properties=\"props,media.role=Communication\""
  const char *mic_src = test ? "audiotestsrc is-live=true wave=sine freq=440 volume=0.25"
                        : pw_mic ? (s10e ? "pipewiresrc always-copy=true provide-clock=false " PW_MIC_RELINK
                                           " ! audio/x-raw,channels=2"
                                         : "pipewiresrc always-copy=true provide-clock=false " PW_MIC_RELINK)
                        : s10e ? "pulsesrc buffer-time=300000 latency-time=10000 " MIC_ROLE " ! audio/x-raw,channels=2"
                               : "pulsesrc buffer-time=80000 latency-time=10000 " MIC_ROLE;
  g_autofree char *mic_desc = g_strdup_printf (
    "%s%s ! audioconvert ! audioresample"
    " ! capsfilter name=micfmt caps=\"audio/x-raw,format=S16LE,rate=48000,channels=1\""
    "%s ! audioconvert ! volume name=micvol ! queue ! opusenc bitrate=32000 ! rtpopuspay pt=%d"
    /* the channel count is spelled out: without it the offer reads "OPUS/48000", and libwebrtc has no mono Opus, so
     * it answers with the audio m-line rejected */
    " ! capsfilter caps=\"application/x-rtp,media=audio,encoding-name=OPUS,payload=%d,clock-rate=48000,"
    "encoding-params=(string)2\"",
    mic_src,
    s10e ? " ! audioconvert ! audioresample"
           " ! capsfilter name=micpick caps=\"audio/x-raw,format=S16LE,rate=48000,channels=2\"" : "",
    dsp ? " ! webrtcdsp name=dsp" : "", pt, pt);
  g_autoptr (GError) error = NULL;
  GstElement *mic = bin (mic_desc, &error);
  if (!mic)
    return FALSE;
  if (dsp) {
    g_autoptr (GstElement) d = by_name (mic, "dsp");
    g_object_set (d, "probe", self->probe_name, NULL);
    set_if (d, "gain-control", FALSE);
    set_if (d, "noise-suppression", TRUE);
    set_if (d, "high-pass-filter", TRUE);
    set_if (d, "echo-cancel", TRUE);
  }
  gst_bin_add (GST_BIN (self->pipe), mic);
  /* webrtcbin gives no sink pad for the receive-only transceiver the far end's offer made: it sends from now on */
  if (mline >= 0)
    set_mline_direction (self, mline, GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_SENDRECV);
  g_autofree char *name = mline >= 0 ? g_strdup_printf ("sink_%d", mline) : NULL;
  GstPadTemplate *tmpl = gst_element_get_pad_template (self->webrtc, "sink_%u");
  g_autoptr (GstPad) sink = gst_element_request_pad (self->webrtc, tmpl, name, NULL);
  g_autoptr (GstPad) out = gst_element_get_static_pad (mic, "src");
  if (!sink || gst_pad_link (out, sink) != GST_PAD_LINK_OK) {
    g_message ("[call] the microphone could not join the call");
    gst_bin_remove (GST_BIN (self->pipe), mic);
    return FALSE;
  }
  self->mic = mic;
  pick_mic (mic, self->link);
  watch_level (mic, "micfmt", self->link, &self->link->mic_peak);
  count_mic_buffers (mic, self->link);
  vg_call_media_set_mic (self, self->mic_on);
  gst_element_sync_state_with_parent (mic);
  if (!self->started_at)
    self->started_at = g_get_monotonic_time ();
  g_message ("[call] microphone in (%s%s, payload type %d)", test ? "test tone" : pw_mic ? "through PipeWire" : "pulse",
             dsp ? ", echo canceller" : "", pt);
  return TRUE;
}

/* ---- the data channel ---- */

static void
on_channel_open (GstWebRTCDataChannel *c, gpointer data)
{
  hop (data, HOP_DATA_OPEN, NULL, NULL, 0);
}

static void
on_channel_close (GstWebRTCDataChannel *c, gpointer data)
{
  hop (data, HOP_DATA_CLOSED, NULL, NULL, 0);
}

static void
on_channel_string (GstWebRTCDataChannel *c, const char *text, gpointer data)
{
  if (text)
    hop (data, HOP_DATA_MESSAGE, text, NULL, 0);
}

static void
watch_channel (GstWebRTCDataChannel *c, Link *l)
{
  g_signal_connect_data (c, "on-open", G_CALLBACK (on_channel_open), link_ref (l), link_closure_unref, 0);
  g_signal_connect_data (c, "on-close", G_CALLBACK (on_channel_close), link_ref (l), link_closure_unref, 0);
  g_signal_connect_data (c, "on-message-string", G_CALLBACK (on_channel_string), link_ref (l), link_closure_unref, 0);
}

/* the callee's: the caller's "data" channel has come (its handlers go on here, before a message can) */
static void
on_data_channel (GstElement *w, GstWebRTCDataChannel *c, gpointer data)
{
  Link *l = data;
  if (g_atomic_int_get (&l->stopped))
    return;
  watch_channel (c, l);
  Hop *h = hop_new (l, HOP_CHANNEL, NULL, NULL, 0);
  h->obj = g_object_ref (G_OBJECT (c));
  hop_post (h);
}

/* Opus and VP8 only, at whatever payload type the far end gives them: what this side decodes. A transceiver the far
 * end's offer made has no preference, and webrtcbin would answer with all of its codecs, H.264 and H.265 first. */
static void
on_new_transceiver (GstElement *w, GstWebRTCRTPTransceiver *t, gpointer data)
{
  GstCaps *prefs = NULL;
  GstWebRTCKind kind = GST_WEBRTC_KIND_UNKNOWN;
  g_object_get (t, "codec-preferences", &prefs, "kind", &kind, NULL);
  if (prefs) {
    gst_caps_unref (prefs);
    return;
  }
  /* one of ours, made for a pad, has the kind of its caps later and offers what its pad sends */
  if (kind != GST_WEBRTC_KIND_AUDIO && kind != GST_WEBRTC_KIND_VIDEO)
    return;
  g_autoptr (GstCaps) caps = gst_caps_from_string (kind == GST_WEBRTC_KIND_AUDIO
    ? "application/x-rtp,media=audio,encoding-name=OPUS,clock-rate=48000"
    : "application/x-rtp,media=video,encoding-name=VP8,clock-rate=90000");
  g_object_set (t, "codec-preferences", caps, NULL);
}

/* media that has not been stopped yet: an old pipeline is stopped on an idle, after the call's next one is up */
static int live_media;

VgCallMedia *
vg_call_media_new (const VgCallMediaConfig *cfg, GError **error)
{
  static guint serial;
  if (!vg_call_media_available ()) {
    g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, "Calls are not available on this device");
    return NULL;
  }
  VgCallMedia *self = g_object_new (VG_TYPE_CALL_MEDIA, NULL);
  live_media++;
  gboolean test = vg_call_media_test_mode ();
  self->outgoing = cfg->outgoing;
  self->want_video = cfg->video;
  self->mic_on = cfg->mic_on;
  self->probe_name = g_strdup_printf ("vgcallprobe%u", serial++);
  self->pipe = gst_object_ref_sink (gst_pipeline_new ("call"));
  self->webrtc = gst_element_factory_make ("webrtcbin", "webrtc");
  g_object_set (self->webrtc, "bundle-policy", GST_WEBRTC_BUNDLE_POLICY_MAX_BUNDLE, "latency", 200, NULL);
  if (cfg->relay_only)
    g_object_set (self->webrtc, "ice-transport-policy", GST_WEBRTC_ICE_TRANSPORT_POLICY_RELAY, NULL);
  configure_ice (self->webrtc, cfg->servers);
  restrict_ice (self->webrtc);
  gst_bin_add (GST_BIN (self->pipe), self->webrtc);

  /* The far end's voice, built first: the echo canceller on the microphone finds its probe by name when it starts.
   * Mono 48 kHz into the sink with 80 ms of buffer in 10 ms periods and Opus concealment for a lost packet. The sink
   * keeps its default clock slaving: slave-method=resample stretched what it played by the clock's jitter, and the
   * echo stopped matching the canceller's copy of it (YesMan, the S10e). */
  g_autofree char *rx_desc = g_strdup_printf (
    "queue ! rtpopusdepay ! opusdec plc=true ! audioconvert ! audioresample"
    " ! capsfilter name=rxfmt caps=\"audio/x-raw,format=S16LE,rate=48000,channels=1\"%s%s"
    " ! audioconvert ! audiopanorama name=pan method=simple ! volume name=outvol ! %s",
    has_factory ("webrtcechoprobe") ? " ! webrtcechoprobe name=" : "",
    has_factory ("webrtcechoprobe") ? self->probe_name : "",
    test ? "fakesink sync=true" : "pulsesink name=rxsink buffer-time=80000 latency-time=10000");
  GstElement *rx_audio = bin (rx_desc, error);
  /* the far end's picture: the selector and the sink, built here, on the main thread, where gtk4paintablesink makes
   * its paintable; each stream's decoder joins it as the stream comes (link_video_stream) */
  GstElement *rx_video = vg_call_media_can_show_video ()
    ? bin ("videoconvert ! gtk4paintablesink name=rsink sync=false async=false", NULL) : NULL;
  /* the selector in the pipeline itself, with the decoders: a pad links only to one under the same parent */
  GstElement *vsel = rx_video ? gst_element_factory_make ("input-selector", "vsel") : NULL;
  if (vsel)
    g_object_set (vsel, "sync-streams", FALSE, NULL);
  if (!rx_audio) {
    g_clear_pointer (&rx_video, gst_object_unref);
    g_clear_pointer (&vsel, gst_object_unref);
    gst_object_unref (self->pipe);
    self->pipe = self->webrtc = NULL;
    g_object_unref (self);
    if (error && !*error)
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED, "the call's media could not be built");
    return NULL;
  }
  gst_bin_add (GST_BIN (self->pipe), rx_audio);
  if (rx_video) {
    gst_bin_add_many (GST_BIN (self->pipe), vsel, rx_video, NULL);
    gst_element_link (vsel, rx_video);
    g_autoptr (GstElement) rsink = by_name (rx_video, "rsink");
    if (rsink)
      g_object_get (rsink, "paintable", &self->remote_paintable, NULL);
  }
  if (has_factory ("webrtcdsp") && has_factory ("webrtcechoprobe")) {
    g_autoptr (GstElement) p = by_name (rx_audio, self->probe_name);
    if (p)
      lead_echo_probe (p);
  }

  Link *l = g_new0 (Link, 1);
  g_atomic_ref_count_init (&l->rc);
  g_mutex_init (&l->lock);
  g_weak_ref_init (&l->self, self);
  l->pipe = gst_object_ref (self->pipe);
  l->webrtc = gst_object_ref (self->webrtc);
  l->rx_audio = gst_object_ref (rx_audio);
  l->rx_video = rx_video ? gst_object_ref (rx_video) : NULL;
  l->vsel = vsel ? gst_object_ref (vsel) : NULL;
  self->link = l;
  /* whatever the far end starts to send, this side shows: its video sections are answered receiving */
  g_atomic_int_set (&l->receive_video, vg_call_media_can_show_video ());
  watch_level (rx_audio, "rxfmt", l, &l->rx_peak);

  g_signal_connect_data (self->webrtc, "on-ice-candidate", G_CALLBACK (on_ice_candidate), link_ref (l),
                         link_closure_unref, 0);
  g_signal_connect_data (self->webrtc, "notify::ice-connection-state", G_CALLBACK (on_ice_state), link_ref (l),
                         link_closure_unref, 0);
  g_signal_connect_data (self->webrtc, "pad-added", G_CALLBACK (on_pad_added), link_ref (l),
                         link_closure_unref, 0);
  g_signal_connect_data (self->webrtc, "on-data-channel", G_CALLBACK (on_data_channel), link_ref (l),
                         link_closure_unref, 0);
  g_signal_connect (self->webrtc, "on-new-transceiver", G_CALLBACK (on_new_transceiver), NULL);
  g_autoptr (GstBus) bus = gst_pipeline_get_bus (GST_PIPELINE (self->pipe));
  self->bus_watch = gst_bus_add_watch (bus, on_bus, self);

  self->on_phone = cfg->on_phone;
  if (device () == 1 && !test)
    self->bt_watch = g_timeout_add_seconds (1, bt_check, self);
  gboolean pw_mic = !test && sandboxed () && has_factory ("pipewiresrc");
  if (pw_mic || (device () == 2 && poco_call_routing () && !test)) {
    /* the system clock, whatever offers one later (the loudspeaker's, once it plays): pipewiresrc's times are on it,
     * and apply_rx_props makes the loudspeaker's stream again */
    GstClock *c = gst_system_clock_obtain ();
    gst_pipeline_use_clock (GST_PIPELINE (self->pipe), c);
    gst_object_unref (c);
    self->system_clock = TRUE;
  }
  if (gst_element_set_state (self->pipe, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
    g_message ("[call] the pipeline did not start");
    vg_call_media_stop (self);
    g_object_unref (self);
    g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED, "the call's media did not start");
    return NULL;
  }
  vg_call_media_set_speaker (self, cfg->speaker);
  /* The caller offers first: its microphone, its camera and the "data" channel are in before the offer. The callee's
   * go in when the offer comes, at the payload types it names (prepare_answer). */
  if (self->outgoing) {
    add_mic (self, -1, 111);
    /* A video section from the first offer, even in a voice call: either camera joins it later with no new
     * section, so an offer of ours that the far end's crosses (and that is dropped) never has one the answer to the
     * far end's has not: webrtcbin checks each answer's mids against its last offer, set or not, and aborts */
    if (!(cfg->video && vg_call_media_start_video (self)) && vg_call_media_can_show_video ())
      vg_call_media_add_video_transceiver (self);
    GstWebRTCDataChannel *c = NULL;
    g_signal_emit_by_name (self->webrtc, "create-data-channel", "data", NULL, &c);
    if (c) {
      watch_channel (c, l);
      self->channel = c;
    } else {
      g_message ("[call] no data channel: the far end will not hear of mute or camera changes");
    }
  }
  self->stats_timer = g_timeout_add_seconds (STATS_INTERVAL_S, on_stats_timer, self);
  g_message ("[call] media up (%s%s%s)", test ? "test media" : "device", cfg->video ? ", video" : "",
             cfg->relay_only ? ", relay only" : "");
  return self;
}

/* The camera's pad has no caps until its first frame is encoded, and an offer made before that has no a=ssrc and no
 * a=msid for it (webrtcbin: "no negotiation possible until caps have been received on all sink pads"). So an offer
 * that follows a camera start waits for them — briefly: a camera that never delivers must not hold the call up. */
/* every pad webrtcbin is sent into has its caps: an offer or an answer made before has no a=ssrc and no a=msid for
 * the pad's stream */
static gboolean
senders_ready (VgCallMedia *self)
{
  gboolean ready = TRUE;
  GstIterator *it = gst_element_iterate_sink_pads (self->webrtc);
  GValue v = G_VALUE_INIT;
  while (ready && gst_iterator_next (it, &v) == GST_ITERATOR_OK) {
    ready = gst_pad_has_current_caps (g_value_get_object (&v)) || !gst_pad_is_linked (g_value_get_object (&v));
    g_value_reset (&v);
  }
  g_value_unset (&v);
  gst_iterator_free (it);
  return ready;
}

static gboolean
on_offer_wait (gpointer data)
{
  VgCallMedia *self = data;
  if (!senders_ready (self) && ++self->offer_waited < 30)
    return G_SOURCE_CONTINUE;
  self->offer_wait = 0;
  if (!self->stopped)
    create_full (self->link, TRUE, self->offer_later);
  return G_SOURCE_REMOVE;
}

void
vg_call_media_create_offer (VgCallMedia *self)
{
  vg_call_media_create_offer_later (self, FALSE);
}

/* webrtcbin takes an offer of its own back only in part (a rollback leaves its transceivers and later answers
 * assert on their mids): an offer the far end's can cross is set locally only once its answer is here */
void
vg_call_media_create_offer_later (VgCallMedia *self, gboolean later)
{
  if (!VG_IS_CALL_MEDIA (self))
    return;
  if (self->stopped)
    return;
  if (self->offer_wait)
    return;                                 /* the one already waiting will be made */
  if (senders_ready (self)) {
    create_full (self->link, TRUE, later);
    return;
  }
  self->offer_waited = 0;
  self->offer_later = later;
  self->offer_wait = g_timeout_add (50, on_offer_wait, self);
}

gboolean
vg_call_media_offer_waits (VgCallMedia *self)
{
  return self && self->later_offer;
}

void
vg_call_media_drop_offer (VgCallMedia *self)
{
  if (self)
    g_clear_pointer (&self->later_offer, g_free);
}

void
vg_call_media_apply_offer (VgCallMedia *self, const char *sdp)
{
  if (!VG_IS_CALL_MEDIA (self))
    return;
  if (self->stopped || !sdp)
    return;
  GstWebRTCSessionDescription *d = desc_from_text (GST_WEBRTC_SDP_TYPE_OFFER, sdp);
  if (!d) {
    g_message ("[call] the remote offer did not parse");
    return;
  }
  g_free (self->remote_offer);
  self->remote_offer = g_strdup (sdp);
  GstPromise *p = gst_promise_new_with_change_func (on_remote_offer_set, link_ref (self->link), link_unref);
  g_signal_emit_by_name (self->webrtc, "set-remote-description", d, p);
  gst_promise_unref (p);
  gst_webrtc_session_description_free (d);
}

void
vg_call_media_apply_answer (VgCallMedia *self, const char *sdp)
{
  if (!VG_IS_CALL_MEDIA (self))
    return;
  if (self->stopped || !sdp)
    return;
  GstWebRTCSessionDescription *d = desc_from_text (GST_WEBRTC_SDP_TYPE_ANSWER, sdp);
  if (!d) {
    g_message ("[call] the remote answer did not parse");
    return;
  }
  int role = sdp_setup_role (sdp, FALSE);
  if (role != DTLS_ROLE_UNKNOWN)
    g_atomic_int_set (&self->link->dtls_role, role);
  if (self->later_offer) {
    /* webrtcbin runs these in turn: our offer, then its answer */
    g_autofree char *offer = g_steal_pointer (&self->later_offer);
    GstWebRTCSessionDescription *o = desc_from_text (GST_WEBRTC_SDP_TYPE_OFFER, offer);
    if (o) {
      g_signal_emit_by_name (self->webrtc, "set-local-description", o, NULL);
      gst_webrtc_session_description_free (o);
    }
  }
  GstPromise *p = gst_promise_new_with_change_func (on_remote_answer_set, link_ref (self->link), link_unref);
  g_signal_emit_by_name (self->webrtc, "set-remote-description", d, p);
  gst_promise_unref (p);
  gst_webrtc_session_description_free (d);
}

void
vg_call_media_add_ice (VgCallMedia *self, guint mline, const char *candidate)
{
  if (!VG_IS_CALL_MEDIA (self))
    return;
  if (!self->stopped && candidate && *candidate)
    g_signal_emit_by_name (self->webrtc, "add-ice-candidate", mline, candidate);
}

gboolean
vg_call_media_has_local_video (VgCallMedia *self)
{
  return self && self->cam_src != NULL;
}

gboolean
vg_call_media_has_remote_video (VgCallMedia *self)
{
  return self && self->remote_video;
}

GdkPaintable *
vg_call_media_local_paintable (VgCallMedia *self)
{
  return self ? self->local_paintable : NULL;
}

GdkPaintable *
vg_call_media_remote_paintable (VgCallMedia *self)
{
  return self ? self->remote_paintable : NULL;
}

/* A stopped pipeline goes down on a thread of its own. Its NULL state change waits for each element's streaming
 * thread, and one of them can wait for good: a pulsesrc whose record stream the sound server never makes ready
 * (vibeos-sandbox without the microphone permission) holds its ring buffer's lock all through acquire, and the
 * pause takes that lock. Done on the main thread, that froze the app at the first reconnect until it was killed
 * (2026-11-25, the POCO, eu-stack: gst_audio_ring_buffer_pause under vg_call_media_stop). A thread that never comes
 * back costs that one pipeline; the app goes on. */
typedef struct {
  gatomicrefcount rc;
  GstElement     *pipe;
  Link           *link;
  gint64          since;
  gint            done;
} Teardown;

static void
teardown_unref (gpointer data)
{
  Teardown *t = data;
  if (!g_atomic_ref_count_dec (&t->rc))
    return;
  if (t->link)
    link_unref (t->link);
  g_free (t);
}

static gboolean release_pipeline (gpointer data);

/* gtk4paintablesink stops on the main thread alone (off it, it aborts the process: "Value accessed from different
 * thread than where it was created"): before the rest of the pipeline goes, and out of its state changes */
static void
stop_picture_sinks (GstElement *pipe)
{
  GstIterator *it = gst_bin_iterate_recurse (GST_BIN (pipe));
  GValue v = G_VALUE_INIT;
  GSList *sinks = NULL;
  gboolean done = FALSE;
  while (!done) {
    switch (gst_iterator_next (it, &v)) {
    case GST_ITERATOR_OK: {
      GstElement *e = g_value_get_object (&v);
      GstElementFactory *f = gst_element_get_factory (e);
      if (f && g_str_equal (GST_OBJECT_NAME (f), "gtk4paintablesink"))
        sinks = g_slist_prepend (sinks, gst_object_ref (e));
      g_value_reset (&v);
      break;
    }
    case GST_ITERATOR_RESYNC:
      g_slist_free_full (sinks, gst_object_unref);
      sinks = NULL;
      gst_iterator_resync (it);
      break;
    default:
      done = TRUE;
    }
  }
  g_value_unset (&v);
  gst_iterator_free (it);
  for (GSList *l = sinks; l; l = l->next) {
    gst_element_set_locked_state (l->data, TRUE);
    gst_element_set_state (l->data, GST_STATE_NULL);
  }
  g_slist_free_full (sinks, gst_object_unref);
}

static gpointer
teardown_thread (gpointer data)
{
  Teardown *t = data;
  gst_element_set_state (t->pipe, GST_STATE_NULL);
  /* nothing streams any more: the link lets go of the elements */
  link_detach (t->link);
  gint64 ms = (g_get_monotonic_time () - t->since) / 1000;
  g_atomic_int_set (&t->done, 1);
  if (ms >= 1000)
    g_message ("[call] the old pipeline took %" G_GINT64_FORMAT " ms to stop", ms);
  /* let go of it a little later, and on the main thread: whatever webrtcbin still answers (an interrupted promise)
   * never holds the last reference on its own thread, and the picture sinks end where they were made */
  g_usleep (2 * G_USEC_PER_SEC);
  g_idle_add_full (G_PRIORITY_LOW, release_pipeline, t->pipe, NULL);
  teardown_unref (t);
  return NULL;
}

static gboolean
teardown_watch (gpointer data)
{
  Teardown *t = data;
  if (!g_atomic_int_get (&t->done))
    g_message ("[call] the old pipeline is still stopping after 5 s (an element is stuck): left to its thread");
  return G_SOURCE_REMOVE;
}

static gboolean
release_pipeline (gpointer data)
{
  gst_object_unref (data);
  return G_SOURCE_REMOVE;
}

static void
tear_down (GstElement *pipe, Link *link)
{
  stop_picture_sinks (pipe);
  Teardown *t = g_new0 (Teardown, 1);
  g_atomic_ref_count_init (&t->rc);        /* the thread's */
  g_atomic_ref_count_inc (&t->rc);         /* the watch's */
  t->pipe = pipe;
  t->link = link;
  t->since = g_get_monotonic_time ();
  g_autoptr (GError) error = NULL;
  GThread *th = g_thread_try_new ("vg-call-teardown", teardown_thread, t, &error);
  if (!th) {
    /* no thread to be had: here, as before */
    g_message ("[call] no teardown thread (%s): stopping the pipeline here", error->message);
    g_free (t);
    gst_element_set_state (pipe, GST_STATE_NULL);
    link_detach (link);
    if (link)
      link_unref (link);
    g_timeout_add_seconds_full (G_PRIORITY_LOW, 2, release_pipeline, pipe, NULL);
    return;
  }
  g_thread_unref (th);
  g_timeout_add_seconds_full (G_PRIORITY_LOW, 5, teardown_watch, t, teardown_unref);
}

void
vg_call_media_stop (VgCallMedia *self)
{
  if (!VG_IS_CALL_MEDIA (self))
    return;
  if (self->stopped)
    return;
  self->stopped = TRUE;
  g_clear_handle_id (&self->stats_timer, g_source_remove);
  g_clear_handle_id (&self->bt_watch, g_source_remove);
  g_clear_handle_id (&self->offer_wait, g_source_remove);
  g_clear_handle_id (&self->answer_wait, g_source_remove);
  g_clear_handle_id (&self->camera_restart, g_source_remove);
  g_clear_handle_id (&self->bus_watch, g_source_remove);
  if (self->channel) {
    g_signal_handlers_disconnect_matched (self->channel, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, self->link);
    self->channel_open = FALSE;
  }
  if (self->link)
    g_atomic_int_set (&self->link->stopped, 1);
  /* the handlers hold the link, which holds webrtcbin: disconnected, the pipeline can go */
  if (self->webrtc && self->link)
    g_signal_handlers_disconnect_matched (self->webrtc, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, self->link);
  if (self->pipe)
    tear_down (g_steal_pointer (&self->pipe), self->link ? link_ref (self->link) : NULL);
  self->webrtc = NULL;                /* the pipeline's, like the camera's elements */
  self->cam_src = self->vid_bin = NULL;
  g_clear_pointer (&self->vid_pad, gst_object_unref);
  /* the amps go back to loudspeaker for everything else on the phone, unless this is the old media of a call that
   * goes on (End & accept, a rebuilt connection): it is stopped after its successor has set the route */
  if (--live_media == 0 && device () == 2 && !vg_call_media_test_mode ())
    poco_route (TRUE);
  g_message ("[call] media stopped");
}

static void
vg_call_media_dispose (GObject *object)
{
  VgCallMedia *self = VG_CALL_MEDIA (object);
  vg_call_media_stop (self);
  g_clear_pointer (&self->link, link_unref);
  g_clear_object (&self->local_paintable);
  g_clear_object (&self->remote_paintable);
  g_clear_object (&self->channel);
  G_OBJECT_CLASS (vg_call_media_parent_class)->dispose (object);
}

static void
vg_call_media_finalize (GObject *object)
{
  g_free (VG_CALL_MEDIA (object)->probe_name);
  g_free (VG_CALL_MEDIA (object)->remote_offer);
  g_free (VG_CALL_MEDIA (object)->later_offer);
  G_OBJECT_CLASS (vg_call_media_parent_class)->finalize (object);
}

static void
vg_call_media_class_init (VgCallMediaClass *klass)
{
  GObjectClass *oc = G_OBJECT_CLASS (klass);
  oc->dispose = vg_call_media_dispose;
  oc->finalize = vg_call_media_finalize;
  signals[SIG_LOCAL_DESC] = g_signal_new ("local-description", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                                          NULL, NULL, NULL, G_TYPE_NONE, 2, G_TYPE_STRING, G_TYPE_STRING);
  signals[SIG_ICE] = g_signal_new ("ice-candidate", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                   NULL, G_TYPE_NONE, 2, G_TYPE_UINT, G_TYPE_STRING);
  signals[SIG_REMOTE_SET] = g_signal_new ("remote-set", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                          NULL, NULL, G_TYPE_NONE, 1, G_TYPE_STRING);
  signals[SIG_ICE_STATE] = g_signal_new ("ice-state", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                         NULL, G_TYPE_NONE, 1, G_TYPE_STRING);
  signals[SIG_VIDEO] = g_signal_new ("video-changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                     NULL, G_TYPE_NONE, 0);
  signals[SIG_STATS] = g_signal_new ("stats", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                     G_TYPE_NONE, 2, G_TYPE_INT64, G_TYPE_INT64);
  signals[SIG_FAILED] = g_signal_new ("failed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                      G_TYPE_NONE, 1, G_TYPE_STRING);
  signals[SIG_MIC_FAILED] = g_signal_new ("mic-failed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                          NULL, G_TYPE_NONE, 0);
  signals[SIG_NEGOTIATION_FAILED] = g_signal_new ("negotiation-failed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST,
                                                  0, NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_STRING);
  signals[SIG_DATA_OPEN] = g_signal_new ("data-open", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                         NULL, G_TYPE_NONE, 0);
  signals[SIG_DATA_MESSAGE] = g_signal_new ("data-message", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                            NULL, NULL, G_TYPE_NONE, 1, G_TYPE_STRING);
}

static void
vg_call_media_init (VgCallMedia *self)
{
  self->camera_on = TRUE;
}

void
vg_call_media_send_data (VgCallMedia *self, const char *text)
{
  if (!VG_IS_CALL_MEDIA (self) || self->stopped || !self->channel || !self->channel_open)
    return;
  g_autoptr (GError) error = NULL;
  if (!gst_webrtc_data_channel_send_string_full (self->channel, text, &error))
    g_message ("[call] the data channel did not take a message: %s", error ? error->message : "?");
}

gboolean
vg_call_media_data_open (VgCallMedia *self)
{
  return self && self->channel_open;
}

gboolean
vg_call_media_stable (VgCallMedia *self)
{
  if (!self || self->stopped)
    return FALSE;
  GstWebRTCSignalingState st = GST_WEBRTC_SIGNALING_STATE_STABLE;
  g_object_get (self->webrtc, "signaling-state", &st, NULL);
  return st == GST_WEBRTC_SIGNALING_STATE_STABLE;
}

gboolean
vg_call_media_has_remote_description (VgCallMedia *self)
{
  if (!self || self->stopped)
    return FALSE;
  GstWebRTCSessionDescription *d = NULL;
  g_object_get (self->webrtc, "remote-description", &d, NULL);
  if (d)
    gst_webrtc_session_description_free (d);
  return d != NULL;
}

gboolean
vg_call_media_has_local_description (VgCallMedia *self)
{
  if (!self || self->stopped)
    return FALSE;
  GstWebRTCSessionDescription *d = NULL;
  g_object_get (self->webrtc, "local-description", &d, NULL);
  if (d)
    gst_webrtc_session_description_free (d);
  return d != NULL;
}

/* The ICE agent and the stream of the bundle: libnice's, under webrtcbin (its ICE transport's nicesrc names the
 * stream) */
static NiceAgent *
nice_stream (VgCallMedia *self, guint *stream)
{
  NiceAgent *agent = NULL;
  GstWebRTCICE *ice = NULL;
  g_object_get (self->webrtc, "ice-agent", &ice, NULL);
  if (ice && g_object_class_find_property (G_OBJECT_GET_CLASS (ice), "agent"))
    g_object_get (ice, "agent", &agent, NULL);
  g_clear_object (&ice);
  *stream = 0;
  GArray *all = NULL;
  g_signal_emit_by_name (self->webrtc, "get-transceivers", &all);
  for (guint i = 0; agent && all && i < all->len && !*stream; i++) {
    GstWebRTCRTPTransceiver *t = g_array_index (all, GstWebRTCRTPTransceiver *, i);
    GstWebRTCRTPSender *sender = NULL;
    GstWebRTCDTLSTransport *dtls = NULL;
    GstWebRTCICETransport *it = NULL;
    g_object_get (t, "sender", &sender, NULL);
    if (sender)
      g_object_get (sender, "transport", &dtls, NULL);
    if (dtls)
      g_object_get (dtls, "transport", &it, NULL);
    if (it && it->src && g_object_class_find_property (G_OBJECT_GET_CLASS (it->src), "stream"))
      g_object_get (it->src, "stream", stream, NULL);
    g_clear_object (&it);
    g_clear_object (&dtls);
    g_clear_object (&sender);
  }
  if (all)
    g_array_unref (all);
  if (agent && !*stream)
    g_clear_object (&agent);
  return agent;
}

gboolean
vg_call_media_restart_ice (VgCallMedia *self)
{
  if (!VG_IS_CALL_MEDIA (self) || self->stopped)
    return FALSE;
  guint stream = 0;
  NiceAgent *agent = nice_stream (self, &stream);
  gchar *ufrag = NULL, *pwd = NULL;
  gboolean ok = agent && nice_agent_restart_stream (agent, stream)
                && nice_agent_get_local_credentials (agent, stream, &ufrag, &pwd);
  g_clear_object (&agent);
  if (!ok) {
    g_message ("[call] the ICE agent could not restart");
    g_free (ufrag);
    g_free (pwd);
    return FALSE;
  }
  g_mutex_lock (&self->link->lock);
  g_free (self->link->ice_ufrag);
  g_free (self->link->ice_pwd);
  self->link->ice_ufrag = ufrag;
  self->link->ice_pwd = pwd;
  g_mutex_unlock (&self->link->lock);
  g_message ("[call] ICE restarts: new credentials in the next description");
  return TRUE;
}

char *
vg_call_media_local_mid (VgCallMedia *self, guint mline)
{
  if (!self || self->stopped)
    return NULL;
  GstWebRTCSessionDescription *d = NULL;
  g_object_get (self->webrtc, "local-description", &d, NULL);
  if (!d)
    return NULL;
  char *mid = NULL;
  if (mline < gst_sdp_message_medias_len (d->sdp))
    mid = g_strdup (gst_sdp_media_get_attribute_val (gst_sdp_message_get_media (d->sdp, mline), "mid"));
  gst_webrtc_session_description_free (d);
  return mid;
}
