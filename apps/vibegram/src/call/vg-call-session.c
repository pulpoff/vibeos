/* VgCallSession: protocol 11.0.0's connection over VgCallSignaling and VgCallMedia (vg-call-session.h). */
#include "vg-call-session.h"

#include <string.h>

#include "vg-call-signaling.h"

#define CONNECT_TIMEOUT_US   (20 * G_USEC_PER_SEC)  /* tgcalls: failed after 20 s without a connection */
#define DISCONNECT_REPORT_MS 2000                   /* a lost connection is told after 2 s */
#define RESTART_INTERVAL_US  (5 * G_USEC_PER_SEC)   /* the caller's ICE restarts, at most one in 5 s */
#define MAX_PENDING_ICE      256
#define MAX_LOCAL_ICE        64

struct _VgCallSession {
  VgCallSessionCallbacks cb;
  gpointer               user;
  gboolean               outgoing;
  VgCallSignaling       *sig;
  VgCallMedia           *media;
  gulong                 handlers[10];

  gboolean               making_offer;      /* our offer is being made (create-offer until it is set) */
  gboolean               offer_out;         /* the caller's later offer, sent, its answer not here yet */
  gboolean               setting_answer;    /* the far end's answer is going in */
  gboolean               answering;         /* the far end's offer is going in, our answer to come */
  gboolean               pending_renegotiation;
  gboolean               resend_candidates; /* after the next local description: an ICE restart's */
  char                  *crossed_offer;     /* the callee's offer that came while ours was being made (caller) */
  GQueue                 pending_ice;       /* JsonObject: the far end's candidates, until both descriptions */
  GPtrArray             *local_ice;         /* JsonObject: the candidates we sent, for a restart */
  char                  *remote_ufrag;

  VgCallNet              net;
  gboolean               ice_up, connected, stalled, ever_connected;
  gint64                 last_disconnected; /* monotonic */
  gint64                 last_restart;
  guint                  check_timer, report_timer;
  gint64                 last_bytes_in;
  gboolean               bytes_flowed;

  gboolean               muted, video_on, low_battery, speaker;
  gboolean               held;              /* a phone call is up (vg_call_session_set_hold) */
};

/* ---- the far end's messages ---- */

static void flush_renegotiation (VgCallSession *self);

static void
set_net (VgCallSession *self, VgCallNet net, const char *reason)
{
  if (self->net == net || self->net == VG_CALL_NET_FAILED)
    return;
  self->net = net;
  g_message ("[call] connection: %s%s%s", net == VG_CALL_NET_CONNECTED ? "connected"
                                          : net == VG_CALL_NET_RECONNECTING ? "reconnecting"
                                          : net == VG_CALL_NET_FAILED ? "failed" : "connecting",
             reason ? ": " : "", reason ? reason : "");
  if (self->cb.net)
    self->cb.net (net, reason, self->user);
}

static gboolean
on_disconnect_report (gpointer data)
{
  VgCallSession *self = data;
  self->report_timer = 0;
  if (!self->connected)
    set_net (self, self->ever_connected ? VG_CALL_NET_RECONNECTING : VG_CALL_NET_CONNECTING, NULL);
  return G_SOURCE_REMOVE;
}

static void
update_connected (VgCallSession *self)
{
  gboolean connected = self->ice_up && !self->stalled;
  if (connected == self->connected)
    return;
  self->connected = connected;
  if (connected) {
    g_clear_handle_id (&self->report_timer, g_source_remove);
    self->ever_connected = TRUE;
    set_net (self, VG_CALL_NET_CONNECTED, NULL);
  } else {
    self->last_disconnected = g_get_monotonic_time ();
    g_clear_handle_id (&self->report_timer, g_source_remove);
    self->report_timer = g_timeout_add (DISCONNECT_REPORT_MS, on_disconnect_report, self);
  }
}

static gboolean
on_check (gpointer data)
{
  VgCallSession *self = data;
  if (!self->connected && self->last_disconnected + CONNECT_TIMEOUT_US < g_get_monotonic_time ()) {
    self->check_timer = 0;
    set_net (self, VG_CALL_NET_FAILED, "no connection for 20 s");
    return G_SOURCE_REMOVE;
  }
  return G_SOURCE_CONTINUE;
}

static char *
sdp_ufrag (const char *sdp)
{
  const char *u = sdp ? strstr (sdp, "a=ice-ufrag:") : NULL;
  if (!u)
    return NULL;
  u += strlen ("a=ice-ufrag:");
  return g_strndup (u, strcspn (u, "\r\n"));
}

static void
send_json (VgCallSession *self, JsonObject *o)
{
  vg_call_signaling_send (self->sig, o);
}

static void
commit_pending_ice (VgCallSession *self)
{
  if (!vg_call_media_has_local_description (self->media) || !vg_call_media_has_remote_description (self->media))
    return;
  guint n = 0;
  JsonObject *c;
  while ((c = g_queue_pop_head (&self->pending_ice))) {
    vg_call_media_add_ice (self->media, json_object_get_int_member_with_default (c, "mline", 0),
                           json_object_get_string_member_with_default (c, "sdp", ""));
    json_object_unref (c);
    n++;
  }
  if (n)
    g_debug ("[call] %u candidates of the far end's in", n);
}

static void
apply_offer (VgCallSession *self, const char *sdp)
{
  /* the far end restarts ICE (new credentials): so does this side, and the answer carries its new ones */
  g_autofree char *ufrag = sdp_ufrag (sdp);
  if (self->remote_ufrag && ufrag && g_strcmp0 (ufrag, self->remote_ufrag)) {
    g_message ("[call] the far end restarts ICE");
    if (vg_call_media_restart_ice (self->media))
      self->resend_candidates = TRUE;
  }
  g_free (self->remote_ufrag);
  self->remote_ufrag = g_steal_pointer (&ufrag);
  self->answering = TRUE;
  vg_call_media_apply_offer (self->media, sdp);
}

static void
handle_remote_sdp (VgCallSession *self, const char *type, const char *sdp)
{
  gboolean offer = g_str_equal (type, "offer");
  if (!offer && !g_str_equal (type, "answer"))
    return;
  g_message ("[call] the far end's %s (%zu bytes)", type, strlen (sdp));
  gboolean ready = !self->making_offer && !self->offer_out && !self->answering
                   && (vg_call_media_stable (self->media) || self->setting_answer);
  if (offer && !ready) {
    if (!self->outgoing) {
      g_message ("[call] an offer that crossed ours: ignored (the caller takes ours)");
      return;
    }
    /* the caller gives way: its own offer dropped (never set: vg_call_media_create_offer_later), the callee's in,
     * and its own again after */
    self->pending_renegotiation = TRUE;
    if (self->making_offer || self->answering) {
      g_free (self->crossed_offer);
      self->crossed_offer = g_strdup (sdp);
      return;
    }
    if (!self->offer_out) {
      g_message ("[call] an offer while ours waits for its answer: left");
      return;
    }
    g_message ("[call] an offer that crossed ours: ours is dropped");
    vg_call_media_drop_offer (self->media);
    self->offer_out = FALSE;
  }
  if (offer) {
    apply_offer (self, sdp);
  } else {
    if (!self->offer_out && vg_call_media_stable (self->media)) {
      g_message ("[call] an answer to no offer of ours: left");
      return;
    }
    g_autofree char *ufrag = sdp_ufrag (sdp);
    if (ufrag) {
      g_free (self->remote_ufrag);
      self->remote_ufrag = g_steal_pointer (&ufrag);
    }
    self->offer_out = FALSE;
    self->setting_answer = TRUE;
    vg_call_media_apply_answer (self->media, sdp);
  }
}

static VgCallVideo
video_state (const char *s)
{
  return !g_strcmp0 (s, "active") ? VG_CALL_VIDEO_ACTIVE
       : !g_strcmp0 (s, "suspended") ? VG_CALL_VIDEO_SUSPENDED : VG_CALL_VIDEO_INACTIVE;
}

static void
handle_media_state (VgCallSession *self, JsonObject *m)
{
  gboolean muted = json_object_get_boolean_member_with_default (m, "muted", FALSE);
  gboolean low = json_object_get_boolean_member_with_default (m, "lowBattery", FALSE);
  VgCallVideo video = video_state (json_object_get_string_member_with_default (m, "videoState", NULL));
  VgCallVideo screen = video_state (json_object_get_string_member_with_default (m, "screencastState", NULL));
  if (screen != VG_CALL_VIDEO_INACTIVE)
    video = screen;
  g_debug ("[call] the far end: %s, video %d%s", muted ? "muted" : "speaking", video, low ? ", low battery" : "");
  if (self->cb.remote)
    self->cb.remote (muted, video, low, self->user);
}

static void
handle_message (VgCallSession *self, JsonObject *m)
{
  const char *type = json_object_get_string_member_with_default (m, "@type", "");
  if (g_str_equal (type, "offer") || g_str_equal (type, "answer")) {
    const char *sdp = json_object_get_string_member_with_default (m, "sdp", NULL);
    if (sdp)
      handle_remote_sdp (self, type, sdp);
  } else if (g_str_equal (type, "candidate")) {
    if (!json_object_has_member (m, "mid") || !json_object_has_member (m, "mline")
        || !json_object_get_string_member_with_default (m, "sdp", NULL))
      return;
    if (g_queue_get_length (&self->pending_ice) >= MAX_PENDING_ICE)
      json_object_unref (g_queue_pop_head (&self->pending_ice));
    g_queue_push_tail (&self->pending_ice, json_object_ref (m));
    commit_pending_ice (self);
  } else if (g_str_equal (type, "MediaState")) {
    handle_media_state (self, m);
  } else {
    g_debug ("[call] a message of a kind this side does not know");
  }
}

static void
on_signaling_message (JsonObject *m, gpointer data)
{
  handle_message (data, m);
}

static void
on_signaling_emit (GBytes *bytes, gpointer data)
{
  VgCallSession *self = data;
  if (self->cb.emit)
    self->cb.emit (bytes, self->user);
}

/* ---- our side ---- */

static void
send_media_state (VgCallSession *self)
{
  if (!vg_call_media_data_open (self->media))
    return;
  g_autoptr (JsonBuilder) b = json_builder_new ();
  json_builder_begin_object (b);
  json_builder_set_member_name (b, "@type");
  json_builder_add_string_value (b, "MediaState");
  json_builder_set_member_name (b, "muted");
  json_builder_add_boolean_value (b, self->muted || self->held);
  json_builder_set_member_name (b, "lowBattery");
  json_builder_add_boolean_value (b, self->low_battery);
  json_builder_set_member_name (b, "videoState");
  /* held, the camera pauses: tgcalls' "suspended" (the far end keeps the picture's place) */
  json_builder_add_string_value (b, !self->video_on ? "inactive" : self->held ? "suspended" : "active");
  json_builder_set_member_name (b, "videoRotation");
  json_builder_add_int_value (b, 0);
  json_builder_set_member_name (b, "screencastState");
  json_builder_add_string_value (b, "inactive");
  json_builder_end_object (b);
  g_autoptr (JsonNode) root = json_builder_get_root (b);
  g_autofree char *text = json_to_string (root, FALSE);
  vg_call_media_send_data (self->media, text);
}

/* The caller's offers after its first are set locally with their answer: one the callee's offer crosses is then
 * dropped, which webrtcbin's rollback cannot do. The first cannot be crossed (the callee waits for it). */
static void
make_offer (VgCallSession *self)
{
  self->pending_renegotiation = FALSE;
  self->making_offer = TRUE;
  vg_call_media_create_offer_later (self->media,
                                    self->outgoing && vg_call_media_has_local_description (self->media));
}

/* a new offer of ours, when the last one is through: the callee's only after the caller's first is in */
static void
flush_renegotiation (VgCallSession *self)
{
  if (!self->pending_renegotiation || self->making_offer || self->offer_out || self->setting_answer
      || self->answering)
    return;
  if (!vg_call_media_stable (self->media))
    return;
  if (!self->outgoing && !vg_call_media_has_remote_description (self->media))
    return;
  make_offer (self);
}

static void
resend_candidates (VgCallSession *self)
{
  self->resend_candidates = FALSE;
  for (guint i = 0; i < self->local_ice->len; i++)
    send_json (self, g_ptr_array_index (self->local_ice, i));
  g_message ("[call] %u candidates of ours again, for the restart", self->local_ice->len);
}

/* the answer we made sends no video, though the camera is on: it was not offered, so an offer of ours brings it */
static gboolean
answer_lacks_video (const char *sdp)
{
  g_auto (GStrv) lines = g_regex_split_simple ("\\r?\\n", sdp, 0, 0);
  gboolean in_video = FALSE, sends = FALSE;
  for (guint i = 0; lines[i]; i++) {
    if (g_str_has_prefix (lines[i], "m=")) {
      in_video = g_str_has_prefix (lines[i], "m=video ") && !g_str_has_prefix (lines[i], "m=video 0 ");
      continue;
    }
    if (in_video && (g_str_equal (lines[i], "a=sendrecv") || g_str_equal (lines[i], "a=sendonly")))
      sends = TRUE;
  }
  return !sends;
}

static void
on_local_description (VgCallMedia *media, const char *type, const char *sdp, gpointer data)
{
  VgCallSession *self = data;
  gboolean offer = g_str_equal (type, "offer");
  if (offer) {
    self->making_offer = FALSE;
    gboolean later = vg_call_media_offer_waits (self->media);
    if (self->crossed_offer && later) {
      /* the callee's offer came while this one was made: it goes in instead (and ours after) */
      g_autofree char *crossed = g_steal_pointer (&self->crossed_offer);
      g_message ("[call] an offer that crossed ours: ours is dropped");
      vg_call_media_drop_offer (self->media);
      self->pending_renegotiation = TRUE;
      apply_offer (self, crossed);
      return;
    }
    self->offer_out = later;
  } else {
    self->answering = FALSE;
  }
  g_message ("[call] our %s (%zu bytes)", type, strlen (sdp));
  g_autoptr (JsonObject) o = json_object_new ();
  json_object_set_string_member (o, "@type", type);
  json_object_set_string_member (o, "sdp", sdp);
  send_json (self, o);
  if (self->resend_candidates)
    resend_candidates (self);
  commit_pending_ice (self);
  if (!offer) {
    if (self->video_on && answer_lacks_video (sdp))
      self->pending_renegotiation = TRUE;
    if (self->crossed_offer) {
      g_autofree char *crossed = g_steal_pointer (&self->crossed_offer);
      apply_offer (self, crossed);
      return;
    }
    flush_renegotiation (self);
  }
}

static void
on_ice_candidate (VgCallMedia *media, guint mline, const char *candidate, gpointer data)
{
  VgCallSession *self = data;
  g_autofree char *mid = vg_call_media_local_mid (media, mline);
  JsonObject *o = json_object_new ();
  json_object_set_string_member (o, "@type", "candidate");
  json_object_set_string_member (o, "sdp", candidate);
  json_object_set_string_member (o, "mid", mid ? mid : "");
  json_object_set_int_member (o, "mline", mline);
  send_json (self, o);
  if (self->local_ice->len >= MAX_LOCAL_ICE)
    g_ptr_array_remove_index (self->local_ice, 0);
  g_ptr_array_add (self->local_ice, o);
}

static void
on_remote_set (VgCallMedia *media, const char *type, gpointer data)
{
  VgCallSession *self = data;
  if (g_str_equal (type, "answer")) {
    self->setting_answer = FALSE;
    commit_pending_ice (self);
    flush_renegotiation (self);
  } else {
    commit_pending_ice (self);
  }
}

static void
on_negotiation_failed (VgCallMedia *media, const char *what, gpointer data)
{
  VgCallSession *self = data;
  self->making_offer = self->offer_out = self->setting_answer = self->answering = FALSE;
  g_clear_pointer (&self->crossed_offer, g_free);
  flush_renegotiation (self);
}

static void
maybe_restart (VgCallSession *self)
{
  if (!self->outgoing || self->net == VG_CALL_NET_FAILED)
    return;
  gint64 now = g_get_monotonic_time ();
  if (self->last_restart && self->last_restart + RESTART_INTERVAL_US > now)
    return;
  self->last_restart = now;
  g_message ("[call] ICE restart");
  if (!vg_call_media_restart_ice (self->media))
    return;
  self->resend_candidates = TRUE;
  self->pending_renegotiation = TRUE;
  flush_renegotiation (self);
}

static void
on_ice_state (VgCallMedia *media, const char *state, gpointer data)
{
  VgCallSession *self = data;
  g_message ("[call] ICE %s", state);
  gboolean up = g_str_equal (state, "connected") || g_str_equal (state, "completed");
  if (up != self->ice_up) {
    self->ice_up = up;
    update_connected (self);
  }
  if (g_str_equal (state, "failed") || g_str_equal (state, "disconnected"))
    maybe_restart (self);
}

/* libnice has no consent checks under webrtcbin: a path that went away still reads "connected". The far end's
 * voice tells: libwebrtc sends it all the time, muted or not. */
static void
on_stats (VgCallMedia *media, gint64 bytes_in, gint64 far_peak, gpointer data)
{
  VgCallSession *self = data;
  gboolean grew = bytes_in > self->last_bytes_in;
  self->last_bytes_in = bytes_in;
  if (grew)
    self->bytes_flowed = TRUE;
  gboolean stalled = self->bytes_flowed && !grew && self->ice_up;
  if (stalled != self->stalled) {
    self->stalled = stalled;
    g_message ("[call] the far end's voice %s", stalled ? "stopped coming" : "comes again");
    update_connected (self);
  }
  if (stalled)
    maybe_restart (self);
}

static void
on_data_open (VgCallMedia *media, gpointer data)
{
  send_media_state (data);
}

static void
on_data_message (VgCallMedia *media, const char *text, gpointer data)
{
  VgCallSession *self = data;
  g_autoptr (JsonParser) p = json_parser_new ();
  if (!text || !json_parser_load_from_data (p, text, -1, NULL))
    return;
  JsonNode *root = json_parser_get_root (p);
  if (root && JSON_NODE_HOLDS_OBJECT (root))
    handle_message (self, json_node_get_object (root));
}

static void
on_video_changed (VgCallMedia *media, gpointer data)
{
  VgCallSession *self = data;
  if (self->cb.video)
    self->cb.video (self->user);
}

static void
on_media_failed (VgCallMedia *media, const char *message, gpointer data)
{
  set_net (data, VG_CALL_NET_FAILED, "the media stopped");
}

/* ---- the session ---- */

VgCallSession *
vg_call_session_new (const VgCallSessionConfig *cfg, const VgCallSessionCallbacks *callbacks, gpointer user,
                     GError **error)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  JsonObject *custom = NULL;
  if (cfg->custom_parameters && *cfg->custom_parameters
      && json_parser_load_from_data (parser, cfg->custom_parameters, -1, NULL)) {
    JsonNode *root = json_parser_get_root (parser);
    if (root && JSON_NODE_HOLDS_OBJECT (root))
      custom = json_node_get_object (root);
  }
  /* 13.0.0's media transport in place of DTLS-SRTP: libwebrtc's own, not webrtcbin's */
  if (custom && json_object_has_member (custom, "network_use_mtproto")
      && json_object_get_boolean_member_with_default (custom, "network_use_mtproto", FALSE)) {
    g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                         "this call asks for a media transport VibeGram does not have");
    return NULL;
  }
  VgCallMediaConfig mc = {
    .servers = cfg->servers, .outgoing = cfg->outgoing, .video = cfg->video, .mic_on = !cfg->muted,
    .speaker = cfg->speaker, .relay_only = !cfg->allow_p2p,
  };
  VgCallMedia *media = vg_call_media_new (&mc, error);
  if (!media)
    return NULL;

  VgCallSession *self = g_new0 (VgCallSession, 1);
  if (callbacks)
    self->cb = *callbacks;
  self->user = user;
  self->outgoing = cfg->outgoing;
  self->media = media;
  self->muted = cfg->muted;
  self->speaker = cfg->speaker;
  /* the callee's camera joins when the caller's offer comes */
  self->video_on = cfg->video && (cfg->outgoing ? vg_call_media_has_local_video (media)
                                                : vg_call_media_can_send_video ());
  g_queue_init (&self->pending_ice);
  self->local_ice = g_ptr_array_new_with_free_func ((GDestroyNotify) json_object_unref);
  self->last_disconnected = g_get_monotonic_time ();
  self->net = VG_CALL_NET_CONNECTING;

  guint h = 0;
  self->handlers[h++] = g_signal_connect (media, "local-description", G_CALLBACK (on_local_description), self);
  self->handlers[h++] = g_signal_connect (media, "ice-candidate", G_CALLBACK (on_ice_candidate), self);
  self->handlers[h++] = g_signal_connect (media, "remote-set", G_CALLBACK (on_remote_set), self);
  self->handlers[h++] = g_signal_connect (media, "negotiation-failed", G_CALLBACK (on_negotiation_failed), self);
  self->handlers[h++] = g_signal_connect (media, "ice-state", G_CALLBACK (on_ice_state), self);
  self->handlers[h++] = g_signal_connect (media, "stats", G_CALLBACK (on_stats), self);
  self->handlers[h++] = g_signal_connect (media, "data-open", G_CALLBACK (on_data_open), self);
  self->handlers[h++] = g_signal_connect (media, "data-message", G_CALLBACK (on_data_message), self);
  self->handlers[h++] = g_signal_connect (media, "video-changed", G_CALLBACK (on_video_changed), self);
  self->handlers[h++] = g_signal_connect (media, "failed", G_CALLBACK (on_media_failed), self);
  g_assert (h <= G_N_ELEMENTS (self->handlers));

  VgCallSignalingOptions options;
  vg_call_signaling_options_from (&options, custom);
  VgCallSignalingCallbacks scb = { .emit = on_signaling_emit, .message = on_signaling_message };
  self->sig = vg_call_signaling_new (cfg->key, cfg->outgoing, &options, &scb, self);
  self->check_timer = g_timeout_add_seconds (1, on_check, self);
  g_message ("[call] session: %s%s%s", cfg->outgoing ? "outgoing" : "incoming", cfg->video ? ", video" : "",
             cfg->allow_p2p ? "" : ", relays only");
  /* tgcalls' beginSignaling: the caller's offer at once */
  if (self->outgoing)
    make_offer (self);
  return self;
}

void
vg_call_session_free (VgCallSession *self)
{
  if (!self)
    return;
  g_clear_handle_id (&self->check_timer, g_source_remove);
  g_clear_handle_id (&self->report_timer, g_source_remove);
  for (guint i = 0; i < G_N_ELEMENTS (self->handlers); i++)
    if (self->handlers[i])
      g_signal_handler_disconnect (self->media, self->handlers[i]);
  vg_call_media_stop (self->media);
  g_clear_object (&self->media);
  g_clear_pointer (&self->sig, vg_call_signaling_free);
  g_queue_clear_full (&self->pending_ice, (GDestroyNotify) json_object_unref);
  g_ptr_array_unref (self->local_ice);
  g_free (self->crossed_offer);
  g_free (self->remote_ufrag);
  g_free (self);
}

void
vg_call_session_receive (VgCallSession *self, const guint8 *data, gsize len)
{
  if (self && data && len)
    vg_call_signaling_receive (self->sig, data, len);
}

void
vg_call_session_set_muted (VgCallSession *self, gboolean muted)
{
  if (!self || self->muted == muted)
    return;
  self->muted = muted;
  vg_call_media_set_mic (self->media, !muted);
  send_media_state (self);
}

void
vg_call_session_set_hold (VgCallSession *self, gboolean held)
{
  if (!self || self->held == held)
    return;
  self->held = held;
  vg_call_media_set_hold (self->media, held);
  if (self->video_on)
    vg_call_media_set_camera (self->media, !held);
  send_media_state (self);
}

gboolean
vg_call_session_held (VgCallSession *self)
{
  return self && self->held;
}

/* The first time, the camera joins the call (a new video section, or the far end's): a new offer. After, it only
 * stops and starts sending (YesMan's way: no offer for each switch), and the MediaState says which. */
gboolean
vg_call_session_set_video (VgCallSession *self, gboolean on)
{
  if (!self || self->video_on == on)
    return self && self->video_on == on;
  if (on && !vg_call_media_has_local_video (self->media)) {
    if (!vg_call_media_start_video (self->media))
      return FALSE;
    self->pending_renegotiation = TRUE;
  } else if (!self->held) {
    vg_call_media_set_camera (self->media, on);
  }
  self->video_on = on;
  send_media_state (self);
  flush_renegotiation (self);
  return TRUE;
}

gboolean
vg_call_session_video (VgCallSession *self)
{
  return self && self->video_on;
}

void
vg_call_session_set_speaker (VgCallSession *self, gboolean on)
{
  if (!self)
    return;
  self->speaker = on;
  vg_call_media_keep_on_phone (self->media);
  vg_call_media_set_speaker (self->media, on);
}

void
vg_call_session_set_low_battery (VgCallSession *self, gboolean low)
{
  if (!self || self->low_battery == low)
    return;
  self->low_battery = low;
  send_media_state (self);
}

gboolean
vg_call_session_flip (VgCallSession *self)
{
  return self && vg_call_media_flip (self->media);
}

VgCallNet
vg_call_session_net (VgCallSession *self)
{
  return self ? self->net : VG_CALL_NET_FAILED;
}

VgCallMedia *
vg_call_session_media (VgCallSession *self)
{
  return self ? self->media : NULL;
}

void
vg_call_session_restart (VgCallSession *self)
{
  if (!self)
    return;
  self->last_restart = 0;
  maybe_restart (self);
}
