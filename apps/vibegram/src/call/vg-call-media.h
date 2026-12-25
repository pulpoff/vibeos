/* VgCallMedia: the media side of one call, in-process: GStreamer's webrtcbin, as YesMan runs its calls (its
 * call/ym-media.c, the owner's own app), for Telegram's protocol 11.0.0.
 *
 * The microphone (pulsesrc, pipewiresrc in vibeos-sandbox; through webrtcdsp's echo canceller) goes out as Opus, the
 * camera (when there is one) as VP8 at 15 fps; the far end's voice plays through webrtcechoprobe to pulsesink with
 * media.role "Communication" (VibeOS's call routing), its video lands in a GdkPaintable (gtk4paintablesink) for a
 * GtkPicture. The caller's microphone, camera and "data" channel are in before its offer; the callee's go in when
 * the offer comes, at the payload types the offer names. Signaling stays in VgCallSession: this object takes SDP and
 * ICE in, and gives them out through its signals.
 *
 * webrtcbin calls back on its own threads. Nothing of this object is touched there: every callback carries what it
 * found to the main thread first.
 *
 * VIBEGRAM_CALL_TEST_MEDIA=1 replaces the microphone with a 440 Hz tone, the cameras with two test patterns and the
 * loudspeaker with a fakesink, so calls can be tested on a desk or on a phone whose microphone, camera and speaker
 * belong to somebody else. */
#pragma once

#include <gtk/gtk.h>
#include <json-glib/json-glib.h>

G_BEGIN_DECLS

#define VG_TYPE_CALL_MEDIA (vg_call_media_get_type ())
G_DECLARE_FINAL_TYPE (VgCallMedia, vg_call_media, VG, CALL_MEDIA, GObject)

typedef struct {
  JsonArray *servers;       /* TDLib's callServer objects (borrowed): its WebRTC ones become TURN and STUN */
  gboolean   outgoing;      /* this side placed the call: its offer goes first */
  gboolean   video;         /* the camera sends from the start */
  gboolean   mic_on;        /* FALSE while muted */
  gboolean   speaker;       /* loudspeaker (TRUE) or earpiece */
  gboolean   on_phone;      /* the user picked the earpiece or the loudspeaker: never on a car or headset */
  gboolean   relay_only;    /* ice-transport-policy=relay (allow_p2p FALSE) */
} VgCallMediaConfig;

/* before OpenSSL is first used in the process (vg-main.c): DTLS stays at 1.2, which libwebrtc's BoringSSL and the
 * phones' OpenSSL agree on (YesMan's finding) */
void          vg_call_media_early_init (void);
/* GStreamer and every element a call needs are there */
gboolean      vg_call_media_available (void);
/* why calls cannot be made here, for the user, or NULL when they can: "Calls need gstreamer1.0-plugins-bad" when
 * GStreamer's WebRTC parts are not installed (webrtcbin with its DTLS, SRTP and SCTP: Debian's gstreamer1.0-plugins-bad,
 * which VibeGram only recommends, as it can be held back by Debian), else that the sound or the WebRTC parts are
 * missing. VIBEGRAM_CALL_NO_WEBRTC=1 (the tests) takes webrtcbin away. */
const char   *vg_call_media_unavailable_note (void);
/* VIBEGRAM_CALL_TEST_MEDIA=1 */
gboolean      vg_call_media_test_mode (void);
/* the far end's video can be shown (gtk4paintablesink, vp8dec) */
gboolean      vg_call_media_can_show_video (void);
/* a camera to send from: known after vg_call_media_probe_cameras has finished (FALSE until then) */
gboolean      vg_call_media_can_send_video (void);
/* look for cameras off the main thread, once per process; `done` (may be NULL) runs on the main thread after, at
 * once when they are already known */
void          vg_call_media_probe_cameras (GCallback done, gpointer data);
gboolean      vg_call_media_cameras_known (void);
/* the earpiece and the loudspeaker can be told apart on this device */
gboolean      vg_call_media_can_route (void);

VgCallMedia  *vg_call_media_new (const VgCallMediaConfig *cfg, GError **error);
/* stop everything (idempotent); the object can be dropped after */
void          vg_call_media_stop (VgCallMedia *self);
/* SDP: the result comes back as "local-description" */
void          vg_call_media_create_offer (VgCallMedia *self);
void          vg_call_media_apply_offer (VgCallMedia *self, const char *sdp);
void          vg_call_media_apply_answer (VgCallMedia *self, const char *sdp);
/* an offer set locally only when vg_call_media_apply_answer gives its answer (`later`), so that one the far end's
 * crosses can be dropped (vg_call_media_drop_offer): webrtcbin's rollback is not one */
void          vg_call_media_create_offer_later (VgCallMedia *self, gboolean later);
void          vg_call_media_drop_offer (VgCallMedia *self);
/* an offer of ours waits for its answer to be set */
gboolean      vg_call_media_offer_waits (VgCallMedia *self);
gboolean      vg_call_media_stable (VgCallMedia *self);
gboolean      vg_call_media_has_local_description (VgCallMedia *self);
gboolean      vg_call_media_has_remote_description (VgCallMedia *self);
void          vg_call_media_add_ice (VgCallMedia *self, guint mline, const char *candidate);
/* new ICE credentials (libnice's stream restarts), in the next local description: an ICE restart, which webrtcbin
 * cannot make by itself. The candidates gathered stay, and are not given again: they are the caller's to resend. */
gboolean      vg_call_media_restart_ice (VgCallMedia *self);
/* the a=mid of m-line `mline` in the local description, or NULL */
char         *vg_call_media_local_mid (VgCallMedia *self, guint mline);
/* a text message on the data channel, once it is open */
void          vg_call_media_send_data (VgCallMedia *self, const char *text);
gboolean      vg_call_media_data_open (VgCallMedia *self);

void          vg_call_media_set_mic (VgCallMedia *self, gboolean on);
/* both ways silent while a phone call is up; the mic's own state comes back after */
void          vg_call_media_set_hold (VgCallMedia *self, gboolean on);
void          vg_call_media_set_speaker (VgCallMedia *self, gboolean on);
/* the user picked where the call plays (the speaker button): the call stays on the phone, off a car or headset
 * VibeOS would give it to, for the rest of this media's life (VgCallMediaConfig.on_phone for the next one) */
void          vg_call_media_keep_on_phone (VgCallMedia *self);
/* add the camera to the call (a transceiver of its own, or the receive-only one the far end's video left); FALSE
 * when there is no camera. A new offer (or an answer) is the caller's job. */
gboolean      vg_call_media_start_video (VgCallMedia *self);
/* the camera leaves the call and its transceiver goes inactive */
void          vg_call_media_stop_video (VgCallMedia *self);
/* sending the camera on/off without leaving video: no frames while off */
void          vg_call_media_set_camera (VgCallMedia *self, gboolean on);
void          vg_call_media_allow_receiving_video (VgCallMedia *self);
void          vg_call_media_set_receive_video (VgCallMedia *self, gboolean on);
/* a receive-only video transceiver, for an offer from a pipeline without a camera (no-op when there is video) */
void          vg_call_media_add_video_transceiver (VgCallMedia *self);
/* the other camera; FALSE when there is only one */
gboolean      vg_call_media_flip (VgCallMedia *self);
gboolean      vg_call_media_can_flip (VgCallMedia *self);
/* the camera that sends is the front one (the preview is mirrored) */
gboolean      vg_call_media_front_camera (VgCallMedia *self);
gboolean      vg_call_media_has_local_video (VgCallMedia *self);
/* the far end's video has a stream linked (frames may still be on their way) */
gboolean      vg_call_media_has_remote_video (VgCallMedia *self);
GdkPaintable *vg_call_media_local_paintable (VgCallMedia *self);
GdkPaintable *vg_call_media_remote_paintable (VgCallMedia *self);

/* signals (all on the main thread):
 *   "local-description"  (const char *type "offer"|"answer", const char *sdp)   set locally, send it
 *   "ice-candidate"      (guint mline, const char *candidate)
 *   "remote-set"         (const char *type)   the far end's "offer" or "answer" is in place (after an offer, the
 *                        answer is on its way: its senders go in first)
 *   "ice-state"          (const char *state)   new|checking|connected|completed|failed|disconnected|closed
 *   "video-changed"      ()       a preview or the far end's stream came or went
 *   "stats"              (gint64 audio_bytes_in, gint64 far_peak)   every 4 s; also logged
 *   "failed"             (const char *message)   the pipeline stopped with an error
 *   "negotiation-failed" (const char *what)   a description was not made or not taken (the call goes on)
 *   "mic-failed"         ()       the microphone gave nothing in its first seconds
 *   "data-open"          ()       the data channel is open (send the media state)
 *   "data-message"       (const char *text)   a text message on the data channel */

G_END_DECLS
