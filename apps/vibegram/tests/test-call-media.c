/* Two calls of VibeGram's in one process, a caller and a callee, over a pipe that stands in for TDLib's signaling
 * (sendCallSignalingData to updateNewCallSignalingData): the whole of protocol 11.0.0 as this side speaks it, with
 * webrtcbin under each, on test media (VIBEGRAM_CALL_TEST_MEDIA=1: a tone for the microphone, test patterns for
 * the cameras). And the answer to an offer shaped as libwebrtc makes them. Runs on a headless weston (run-ui.sh),
 * where gtk4paintablesink can make its pictures. */
#include <gtk/gtk.h>
#include <string.h>

#include "call/vg-call-media.h"
#include "call/vg-call-session.h"

typedef struct Peer Peer;
struct Peer {
  const char    *name;
  VgCallSession *s;
  Peer          *other;
  VgCallNet      net;
  gboolean       remote_muted;
  VgCallVideo    remote_video;
  guint          remote_states;
  gint64         bytes_in, far_peak;
  guint          stats;
  gulong         stats_handler;
  guint          packets;
};

static Peer A = { .name = "caller" }, B = { .name = "callee" };
static guint delay_ms = 30;               /* each way, like a fast network under TDLib */

typedef struct {
  Peer   *to;
  GBytes *data;
} Flight;

static gboolean
land (gpointer data)
{
  Flight *f = data;
  if (f->to->s) {
    gsize len;
    const guint8 *p = g_bytes_get_data (f->data, &len);
    vg_call_session_receive (f->to->s, p, len);
  }
  g_bytes_unref (f->data);
  g_free (f);
  return G_SOURCE_REMOVE;
}

static void
on_emit (GBytes *data, gpointer user)
{
  Peer *from = user;
  from->packets++;
  Flight *f = g_new0 (Flight, 1);
  f->to = from->other;
  f->data = g_bytes_ref (data);
  g_timeout_add (delay_ms, land, f);
}

static void
on_net (VgCallNet net, const char *reason, gpointer user)
{
  Peer *p = user;
  p->net = net;
  g_test_message ("%s: connection %d%s%s", p->name, net, reason ? " " : "", reason ? reason : "");
}

static void
on_remote (gboolean muted, VgCallVideo video, gboolean low, gpointer user)
{
  Peer *p = user;
  p->remote_muted = muted;
  p->remote_video = video;
  p->remote_states++;
}

static void
on_stats (VgCallMedia *m, gint64 bytes, gint64 peak, gpointer user)
{
  Peer *p = user;
  p->bytes_in = bytes;
  p->far_peak = peak;
  p->stats++;
}

static const VgCallSessionCallbacks callbacks = { .emit = on_emit, .net = on_net, .remote = on_remote };

static guint8 key[256];

/* VIBEGRAM_TEST_SDP_LINES=1: the m= and a=mid lines of each description, for a failing negotiation */
static void
on_local_lines (VgCallMedia *m, const char *type, const char *sdp, gpointer user)
{
  Peer *p = user;
  g_auto (GStrv) lines = g_strsplit (sdp, "\r\n", -1);
  GString *out = g_string_new (NULL);
  for (guint i = 0; lines[i]; i++)
    if (g_str_has_prefix (lines[i], "m=") || g_str_has_prefix (lines[i], "a=mid:") || g_str_has_prefix (lines[i], "a=send")
        || g_str_has_prefix (lines[i], "a=recv") || g_str_has_prefix (lines[i], "a=inactive")
        || g_str_has_prefix (lines[i], "a=rtpmap:") || (g_str_has_prefix (lines[i], "a=ssrc:") && strstr (lines[i], "cname"))
        || g_str_has_prefix (lines[i], "a=extmap:"))
      g_string_append_printf (out, " | %.60s", lines[i]);
  g_test_message ("%s %s:%s", p->name, type, out->str);
  g_string_free (out, TRUE);
}

static void
start (Peer *p, gboolean outgoing, gboolean video)
{
  g_autoptr (JsonArray) servers = json_array_new ();
  VgCallSessionConfig cfg = {
    .key = key, .outgoing = outgoing, .servers = servers, .allow_p2p = TRUE,
    .custom_parameters = "{\"network_sctp_fast_path\":true}", .video = video,
  };
  g_autoptr (GError) error = NULL;
  p->s = vg_call_session_new (&cfg, &callbacks, p, &error);
  g_assert_no_error (error);
  g_assert_nonnull (p->s);
  p->net = VG_CALL_NET_CONNECTING;
  p->remote_states = 0;
  p->remote_video = VG_CALL_VIDEO_INACTIVE;
  p->stats = 0;
  p->bytes_in = 0;
  p->stats_handler = g_signal_connect (vg_call_session_media (p->s), "stats", G_CALLBACK (on_stats), p);
  if (g_getenv ("VIBEGRAM_TEST_SDP_LINES"))
    g_signal_connect (vg_call_session_media (p->s), "local-description", G_CALLBACK (on_local_lines), p);
}

static gboolean
drain_done (gpointer data)
{
  *(gboolean *) data = TRUE;
  return G_SOURCE_REMOVE;
}

/* the main loop for `ms`, or until `cond` */
static gboolean
wait_for (gboolean (*cond) (void), guint ms)
{
  gint64 end = g_get_monotonic_time () + ms * (gint64) 1000;
  gboolean tick = FALSE;
  while (!(cond && cond ())) {
    if (g_get_monotonic_time () > end)
      return FALSE;
    tick = FALSE;
    guint id = g_timeout_add (20, drain_done, &tick);
    while (!tick)
      g_main_context_iteration (NULL, TRUE);
    (void) id;
  }
  return TRUE;
}

static void
stop (Peer *p)
{
  if (!p->s)
    return;
  g_signal_handler_disconnect (vg_call_session_media (p->s), p->stats_handler);
  g_clear_pointer (&p->s, vg_call_session_free);
}

static void
stop_both (void)
{
  stop (&A);
  stop (&B);
  wait_for (NULL, 300);                     /* the flights in the air land on nothing, the old pipelines stop */
}

static gboolean both_connected (void) { return A.net == VG_CALL_NET_CONNECTED && B.net == VG_CALL_NET_CONNECTED; }
static gboolean both_states (void) { return A.remote_states > 0 && B.remote_states > 0; }

/* the far end's tone is heard on both sides: bytes that grow, and a loud decoded sample */
static gint64 a_mark, b_mark;
static guint a_stats, b_stats;
static gboolean
voice_both_ways (void)
{
  return A.stats > a_stats && B.stats > b_stats && A.bytes_in > a_mark && B.bytes_in > b_mark && A.far_peak > 1000
         && B.far_peak > 1000;
}

static void
mark_voice (void)
{
  a_mark = A.bytes_in;
  b_mark = B.bytes_in;
  a_stats = A.stats;
  b_stats = B.stats;
}

static gboolean
paintable_has_frames (GdkPaintable *p)
{
  return p && gdk_paintable_get_intrinsic_width (p) > 0;
}

static gboolean a_sees_video (void)
{
  VgCallMedia *m = vg_call_session_media (A.s);
  return A.remote_video == VG_CALL_VIDEO_ACTIVE && vg_call_media_has_remote_video (m)
         && paintable_has_frames (vg_call_media_remote_paintable (m));
}

static gboolean b_sees_video (void)
{
  VgCallMedia *m = vg_call_session_media (B.s);
  return B.remote_video == VG_CALL_VIDEO_ACTIVE && vg_call_media_has_remote_video (m)
         && paintable_has_frames (vg_call_media_remote_paintable (m));
}

static gboolean both_see_video (void) { return a_sees_video () && b_sees_video (); }
static gboolean b_told_inactive (void) { return B.remote_video == VG_CALL_VIDEO_INACTIVE; }
static gboolean b_told_muted (void) { return B.remote_muted; }
static gboolean b_told_unmuted (void) { return !B.remote_muted; }

static void
connect_audio_call (void)
{
  start (&A, TRUE, FALSE);
  start (&B, FALSE, FALSE);
  g_assert_true (wait_for (both_connected, 20000));
  /* the data channel: each side's MediaState has come */
  g_assert_true (wait_for (both_states, 10000));
}

static void
test_audio (void)
{
  gint64 t0 = g_get_monotonic_time ();
  start (&A, TRUE, FALSE);
  start (&B, FALSE, FALSE);
  g_assert_true (wait_for (both_connected, 20000));
  g_test_message ("connected after %" G_GINT64_FORMAT " ms (%u + %u packets of signaling)",
                  (g_get_monotonic_time () - t0) / 1000, A.packets, B.packets);
  g_assert_true (wait_for (both_states, 10000));
  g_assert_false (A.remote_muted);
  g_assert_cmpint (A.remote_video, ==, VG_CALL_VIDEO_INACTIVE);
  mark_voice ();
  g_assert_true (wait_for (voice_both_ways, 15000));
  g_test_message ("the tone both ways: %" G_GINT64_FORMAT " and %" G_GINT64_FORMAT " bytes in, peaks %"
                  G_GINT64_FORMAT " and %" G_GINT64_FORMAT, A.bytes_in, B.bytes_in, A.far_peak, B.far_peak);
  vg_call_session_set_muted (A.s, TRUE);
  g_assert_true (wait_for (b_told_muted, 5000));
  vg_call_session_set_muted (A.s, FALSE);
  g_assert_true (wait_for (b_told_unmuted, 5000));
  stop_both ();
}

/* the callee's camera mid-call (a callee's offer), then the caller's, then the caller's off again */
static void
test_camera_mid_call (void)
{
  connect_audio_call ();
  g_assert_true (vg_call_session_set_video (B.s, TRUE));
  g_assert_true (wait_for (a_sees_video, 20000));
  g_test_message ("the caller sees the callee's camera");
  g_assert_true (vg_call_session_set_video (A.s, TRUE));
  g_assert_true (wait_for (both_see_video, 20000));
  g_test_message ("both see each other");
  vg_call_session_set_video (A.s, FALSE);
  g_assert_true (wait_for (b_told_inactive, 5000));
  g_assert_true (vg_call_session_set_video (A.s, TRUE));
  g_assert_true (wait_for (both_see_video, 10000));
  mark_voice ();
  g_assert_true (wait_for (voice_both_ways, 15000));
  stop_both ();
}

static void
test_video_call (void)
{
  start (&A, TRUE, TRUE);
  start (&B, FALSE, TRUE);
  g_assert_true (wait_for (both_connected, 20000));
  g_assert_true (wait_for (both_see_video, 20000));
  g_assert_true (vg_call_session_flip (A.s));
  mark_voice ();
  g_assert_true (wait_for (voice_both_ways, 15000));
  stop_both ();
}

/* both cameras at once: the offers cross, the callee's wins, the caller's comes after */
static void
test_glare (void)
{
  connect_audio_call ();
  vg_call_session_set_video (A.s, TRUE);
  vg_call_session_set_video (B.s, TRUE);
  g_assert_true (wait_for (both_see_video, 30000));
  mark_voice ();
  g_assert_true (wait_for (voice_both_ways, 15000));
  stop_both ();
}

/* an ICE restart (new credentials both ways, the candidates again) and the voice goes on */
static void
test_restart (void)
{
  connect_audio_call ();
  mark_voice ();
  g_assert_true (wait_for (voice_both_ways, 15000));
  vg_call_session_restart (A.s);
  wait_for (NULL, 1000);
  g_assert_true (wait_for (both_connected, 20000));
  mark_voice ();
  g_assert_true (wait_for (voice_both_ways, 15000));
  g_test_message ("the voice goes on after the restart");
  stop_both ();
}

/* the caller's messages arrive late and lossy: TDLib's updates keep their order, but the SCTP sees its own
 * retransmissions; here a slow pipe (250 ms each way) */
static void
test_slow (void)
{
  delay_ms = 250;
  connect_audio_call ();
  mark_voice ();
  g_assert_true (wait_for (voice_both_ways, 15000));
  stop_both ();
  delay_ms = 30;
}

/* ---- an offer as libwebrtc (the official clients) makes it ---- */

static const char LIBWEBRTC_OFFER[] =
  "v=0\r\n"
  "o=- 4611731400430051336 2 IN IP4 127.0.0.1\r\n"
  "s=-\r\n"
  "t=0 0\r\n"
  "a=group:BUNDLE 0 1 2\r\n"
  "a=extmap-allow-mixed\r\n"
  "a=msid-semantic: WMS 0\r\n"
  "m=application 9 UDP/DTLS/SCTP webrtc-datachannel\r\n"
  "c=IN IP4 0.0.0.0\r\n"
  "a=ice-ufrag:Tq3r\r\n"
  "a=ice-pwd:x6LhJ3wB1Wq2mDk9Gf0aQz4e\r\n"
  "a=ice-options:trickle\r\n"
  "a=fingerprint:sha-256 6B:8B:F0:65:5F:78:E2:51:3B:AC:6F:F3:3F:46:1B:35:DC:B8:5F:64:1A:24:C2:43:F0:A1:58:D0:A1:"
  "2C:19:08\r\n"
  "a=setup:actpass\r\n"
  "a=mid:0\r\n"
  "a=sctp-port:5000\r\n"
  "a=max-message-size:262144\r\n"
  "m=audio 9 UDP/TLS/RTP/SAVPF 111 63 9 0 8 13 110 126\r\n"
  "c=IN IP4 0.0.0.0\r\n"
  "a=rtcp:9 IN IP4 0.0.0.0\r\n"
  "a=ice-ufrag:Tq3r\r\n"
  "a=ice-pwd:x6LhJ3wB1Wq2mDk9Gf0aQz4e\r\n"
  "a=ice-options:trickle\r\n"
  "a=fingerprint:sha-256 6B:8B:F0:65:5F:78:E2:51:3B:AC:6F:F3:3F:46:1B:35:DC:B8:5F:64:1A:24:C2:43:F0:A1:58:D0:A1:"
  "2C:19:08\r\n"
  "a=setup:actpass\r\n"
  "a=mid:1\r\n"
  "a=extmap:1 urn:ietf:params:rtp-hdrext:ssrc-audio-level\r\n"
  "a=extmap:2 http://www.webrtc.org/experiments/rtp-hdrext/abs-send-time\r\n"
  "a=extmap:3 http://www.ietf.org/id/draft-holmer-rmcat-transport-wide-cc-extensions-01\r\n"
  "a=extmap:4 urn:ietf:params:rtp-hdrext:sdes:mid\r\n"
  "a=sendrecv\r\n"
  "a=msid:0 0\r\n"
  "a=rtcp-mux\r\n"
  "a=rtpmap:111 opus/48000/2\r\n"
  "a=rtcp-fb:111 transport-cc\r\n"
  "a=fmtp:111 minptime=10;useinbandfec=1\r\n"
  "a=rtpmap:63 red/48000/2\r\n"
  "a=fmtp:63 111/111\r\n"
  "a=rtpmap:9 G722/8000\r\n"
  "a=rtpmap:0 PCMU/8000\r\n"
  "a=rtpmap:8 PCMA/8000\r\n"
  "a=rtpmap:13 CN/8000\r\n"
  "a=rtpmap:110 telephone-event/48000\r\n"
  "a=rtpmap:126 telephone-event/8000\r\n"
  "a=ssrc:2876391127 cname:Wg1pCuh2a7X4lS8n\r\n"
  "a=ssrc:2876391127 msid:0 0\r\n"
  "m=video 9 UDP/TLS/RTP/SAVPF 104 105 106 107 100 101 102 103\r\n"
  "c=IN IP4 0.0.0.0\r\n"
  "a=rtcp:9 IN IP4 0.0.0.0\r\n"
  "a=ice-ufrag:Tq3r\r\n"
  "a=ice-pwd:x6LhJ3wB1Wq2mDk9Gf0aQz4e\r\n"
  "a=ice-options:trickle\r\n"
  "a=fingerprint:sha-256 6B:8B:F0:65:5F:78:E2:51:3B:AC:6F:F3:3F:46:1B:35:DC:B8:5F:64:1A:24:C2:43:F0:A1:58:D0:A1:"
  "2C:19:08\r\n"
  "a=setup:actpass\r\n"
  "a=mid:2\r\n"
  "a=extmap:14 urn:ietf:params:rtp-hdrext:toffset\r\n"
  "a=extmap:2 http://www.webrtc.org/experiments/rtp-hdrext/abs-send-time\r\n"
  "a=extmap:13 urn:3gpp:video-orientation\r\n"
  "a=extmap:3 http://www.ietf.org/id/draft-holmer-rmcat-transport-wide-cc-extensions-01\r\n"
  "a=extmap:4 urn:ietf:params:rtp-hdrext:sdes:mid\r\n"
  "a=sendrecv\r\n"
  "a=msid:1 1\r\n"
  "a=rtcp-mux\r\n"
  "a=rtcp-rsize\r\n"
  "a=rtpmap:104 H265/90000\r\n"
  "a=rtcp-fb:104 goog-remb\r\n"
  "a=rtcp-fb:104 transport-cc\r\n"
  "a=rtcp-fb:104 ccm fir\r\n"
  "a=rtcp-fb:104 nack\r\n"
  "a=rtcp-fb:104 nack pli\r\n"
  "a=rtpmap:105 rtx/90000\r\n"
  "a=fmtp:105 apt=104\r\n"
  "a=rtpmap:106 H264/90000\r\n"
  "a=rtcp-fb:106 goog-remb\r\n"
  "a=rtcp-fb:106 transport-cc\r\n"
  "a=rtcp-fb:106 ccm fir\r\n"
  "a=rtcp-fb:106 nack\r\n"
  "a=rtcp-fb:106 nack pli\r\n"
  "a=fmtp:106 level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=42e01f\r\n"
  "a=rtpmap:107 rtx/90000\r\n"
  "a=fmtp:107 apt=106\r\n"
  "a=rtpmap:100 VP8/90000\r\n"
  "a=rtcp-fb:100 goog-remb\r\n"
  "a=rtcp-fb:100 transport-cc\r\n"
  "a=rtcp-fb:100 ccm fir\r\n"
  "a=rtcp-fb:100 nack\r\n"
  "a=rtcp-fb:100 nack pli\r\n"
  "a=rtpmap:101 rtx/90000\r\n"
  "a=fmtp:101 apt=100\r\n"
  "a=rtpmap:102 VP9/90000\r\n"
  "a=rtcp-fb:102 goog-remb\r\n"
  "a=rtcp-fb:102 transport-cc\r\n"
  "a=rtcp-fb:102 ccm fir\r\n"
  "a=rtcp-fb:102 nack\r\n"
  "a=rtcp-fb:102 nack pli\r\n"
  "a=fmtp:102 profile-id=0\r\n"
  "a=rtpmap:103 rtx/90000\r\n"
  "a=fmtp:103 apt=102\r\n"
  "a=ssrc-group:FID 1622134512 3436425214\r\n"
  "a=ssrc:1622134512 cname:Wg1pCuh2a7X4lS8n\r\n"
  "a=ssrc:1622134512 msid:1 1\r\n"
  "a=ssrc:3436425214 cname:Wg1pCuh2a7X4lS8n\r\n"
  "a=ssrc:3436425214 msid:1 1\r\n";

static char *answer_type, *answer_sdp;

static void
on_answer (VgCallMedia *m, const char *type, const char *sdp, gpointer user)
{
  g_free (answer_type);
  g_free (answer_sdp);
  answer_type = g_strdup (type);
  answer_sdp = g_strdup (sdp);
}

static gboolean have_answer (void) { return answer_sdp != NULL; }

/* the section of m-line `n` of `sdp` */
static char *
section (const char *sdp, guint n)
{
  const char *p = sdp;
  for (guint i = 0; p && i <= n; i++) {
    p = strstr (p + (i ? 1 : 0), "m=");
    while (p && p != sdp && p[-1] != '\n')
      p = strstr (p + 1, "m=");
  }
  if (!p)
    return NULL;
  const char *e = strstr (p + 1, "\nm=");
  return e ? g_strndup (p, e + 1 - p) : g_strdup (p);
}

static void
test_libwebrtc_offer (void)
{
  g_autoptr (JsonArray) servers = json_array_new ();
  VgCallMediaConfig cfg = { .servers = servers, .outgoing = FALSE, .video = TRUE, .mic_on = TRUE };
  g_autoptr (GError) error = NULL;
  VgCallMedia *m = vg_call_media_new (&cfg, &error);
  g_assert_no_error (error);
  g_signal_connect (m, "local-description", G_CALLBACK (on_answer), NULL);
  vg_call_media_apply_offer (m, LIBWEBRTC_OFFER);
  g_assert_true (wait_for (have_answer, 10000));
  g_assert_cmpstr (answer_type, ==, "answer");
  g_autofree char *app = section (answer_sdp, 0), *audio = section (answer_sdp, 1), *video = section (answer_sdp, 2);
  g_assert_nonnull (app);
  g_assert_nonnull (audio);
  g_assert_nonnull (video);
  g_assert_null (section (answer_sdp, 3));
  /* the order and the mids of the offer's */
  g_assert_true (g_str_has_prefix (app, "m=application 9 UDP/DTLS/SCTP webrtc-datachannel"));
  g_assert_nonnull (strstr (app, "a=mid:0\r\n"));
  g_assert_nonnull (strstr (app, "a=sctp-port:5000"));
  g_assert_true (g_str_has_prefix (audio, "m=audio 9 UDP/TLS/RTP/SAVPF 111\r\n"));
  g_assert_nonnull (strstr (audio, "a=mid:1\r\n"));
  g_assert_nonnull (strstr (audio, "a=rtpmap:111 OPUS/48000/2") ? strstr (audio, "a=rtpmap:111 OPUS/48000/2")
                                                                 : strstr (audio, "a=rtpmap:111 opus/48000/2"));
  g_assert_nonnull (strstr (audio, "a=sendrecv"));
  g_assert_nonnull (strstr (audio, "a=ssrc:"));
  /* VP8 alone, at the offer's payload type, and no picture turning extension */
  g_assert_true (g_str_has_prefix (video, "m=video 9 UDP/TLS/RTP/SAVPF 100\r\n"));
  g_assert_nonnull (strstr (video, "a=mid:2\r\n"));
  g_assert_nonnull (strstr (video, "VP8/90000"));
  g_assert_null (strstr (answer_sdp, "H264"));
  g_assert_null (strstr (answer_sdp, "H265"));
  g_assert_null (strstr (answer_sdp, "video-orientation"));
  g_assert_nonnull (strstr (video, "a=sendrecv"));
  g_assert_nonnull (strstr (video, "a=ssrc:"));
  /* the DTLS client (libwebrtc's offers say actpass) and one bundle */
  g_assert_nonnull (strstr (answer_sdp, "a=setup:active"));
  g_assert_nonnull (strstr (answer_sdp, "a=group:BUNDLE 0 1 2"));
  g_test_message ("the answer: %zu bytes, VP8 at 100, Opus at 111", strlen (answer_sdp));
  vg_call_media_stop (m);
  g_object_unref (m);
  g_clear_pointer (&answer_type, g_free);
  g_clear_pointer (&answer_sdp, g_free);
  wait_for (NULL, 300);
}

int
main (int argc, char **argv)
{
  g_setenv ("VIBEGRAM_CALL_TEST_MEDIA", "1", TRUE);
  vg_call_media_early_init ();
  g_test_init (&argc, &argv, NULL);
  if (!gtk_init_check ()) {
    g_test_skip ("no display");
    return 77;
  }
  if (!vg_call_media_available ()) {
    g_print ("test-call-media: skipped: GStreamer's WebRTC elements are not all here\n");
    return 77;
  }
  for (guint i = 0; i < sizeof key; i++)
    key[i] = (guint8) (i * 7 + 3);
  A.other = &B;
  B.other = &A;
  g_test_add_func ("/call/media/libwebrtc-offer", test_libwebrtc_offer);
  g_test_add_func ("/call/media/audio", test_audio);
  g_test_add_func ("/call/media/camera-mid-call", test_camera_mid_call);
  g_test_add_func ("/call/media/video-call", test_video_call);
  g_test_add_func ("/call/media/glare", test_glare);
  g_test_add_func ("/call/media/restart", test_restart);
  g_test_add_func ("/call/media/slow", test_slow);
  return g_test_run ();
}
