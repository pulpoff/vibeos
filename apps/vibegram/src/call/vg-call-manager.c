/* VibeGram's private calls on TDLib (vg-call-manager.h). */
#include "vg-call-manager.h"

#include <glib/gi18n.h>
#include <string.h>

#define PROTOCOL_VERSION "11.0.0"
#define MAX_EARLY_SIGNALING 64        /* packets kept for a call that is not ready yet */
#define TDLIB_MISSED_CODE 4005000     /* callStateError: our call was not answered in time */

/* a session's link back to the manager: cut (self NULL) when the call ends, while the session waits to be freed */
typedef struct {
  VgCallManager *self;
  VgCallSession *session;
} Link;

struct _VgCallManager {
  GObject           parent;
  VgCallSend        send;
  gpointer          backend;
  VgCallPhoneState  phone;

  VgCallPhase       phase;
  int               id;               /* TDLib's call id, 0 while REQUESTING or IDLE */
  gint64            user;
  gboolean          outgoing, is_video, received, accepted;
  gboolean          want_video;       /* our camera from the start */
  gboolean          muted, speaker, speaker_set;
  VgCallEnd         end;
  char             *error;
  char            **emojis;
  gint64            connected_at;     /* monotonic, the first connection */
  VgCallNet         net;
  gboolean          remote_muted, remote_low_battery;
  VgCallVideo       remote_video;
  Link             *link;             /* the connection, while ACTIVE */
  GPtrArray        *early;            /* GBytes: the call's signaling before it is ready */

  GArray           *turned_away;      /* int: calls declined as busy, whose updates are not ours */
  GArray           *done;             /* int: our ended calls, whose last updates are not looked at */
};

enum { SIG_CHANGED, SIG_VIDEO, SIG_MISSED, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE (VgCallManager, vg_call_manager, G_TYPE_OBJECT)

JsonObject *
vg_call_manager_protocol (void)
{
  JsonObject *p = json_object_new ();
  JsonArray *versions = json_array_new ();

  /* the official apps' layers; the one version VibeGram speaks (InstanceV2's reference implementation) */
  json_object_set_string_member (p, "@type", "callProtocol");
  json_object_set_boolean_member (p, "udp_p2p", TRUE);
  json_object_set_boolean_member (p, "udp_reflector", TRUE);
  json_object_set_int_member (p, "min_layer", 65);
  json_object_set_int_member (p, "max_layer", 92);
  json_array_add_string_element (versions, PROTOCOL_VERSION);
  json_object_set_array_member (p, "library_versions", versions);
  return p;
}

/* ---- helpers ---- */

static const char *
type_of (JsonObject *o)
{
  return o && json_object_has_member (o, "@type") ? json_object_get_string_member_with_default (o, "@type", "") : "";
}

static JsonObject *
member (JsonObject *o, const char *name)
{
  JsonNode *n = o ? json_object_get_member (o, name) : NULL;
  return n && JSON_NODE_HOLDS_OBJECT (n) ? json_node_get_object (n) : NULL;
}

static gboolean
array_has (GArray *a, int id)
{
  for (guint i = 0; i < a->len; i++)
    if (g_array_index (a, int, i) == id)
      return TRUE;
  return FALSE;
}

static void
array_remember (GArray *a, int id)
{
  if (array_has (a, id))
    return;
  /* a few are enough: their updates end within seconds */
  if (a->len >= 16)
    g_array_remove_index (a, 0);
  g_array_append_val (a, id);
}

static void
changed (VgCallManager *self)
{
  g_signal_emit (self, signals[SIG_CHANGED], 0);
}

static const char *
phase_name (VgCallPhase phase)
{
  static const char *const names[] = { "idle", "requesting", "waiting", "ringing", "exchanging keys", "active",
                                       "ended" };
  return names[phase];
}

static void
set_phase (VgCallManager *self, VgCallPhase phase)
{
  if (self->phase == phase)
    return;
  self->phase = phase;
  g_message ("[call] %d: %s", self->id, phase_name (phase));
}

static void
send (VgCallManager *self, JsonObject *request, VgCallRequest kind)
{
  if (self->send)
    self->send (request, kind, self->backend);
  else
    json_object_unref (request);
}

static void
discard (VgCallManager *self, int id, gboolean disconnected, int duration, gboolean video)
{
  JsonObject *r = json_object_new ();

  json_object_set_string_member (r, "@type", "discardCall");
  json_object_set_int_member (r, "call_id", id);
  json_object_set_boolean_member (r, "is_disconnected", disconnected);
  json_object_set_string_member (r, "invite_link", "");
  json_object_set_int_member (r, "duration", duration);
  json_object_set_boolean_member (r, "is_video", video);
  json_object_set_int_member (r, "connection_id", 0);
  send (self, r, VG_CALL_REQUEST_OTHER);
}

/* TDLib's error as a sentence for the user */
static char *
error_text (JsonObject *error)
{
  const char *message = error ? json_object_get_string_member_with_default (error, "message", "") : "";

  if (strstr (message, "USER_PRIVACY_RESTRICTED"))
    return g_strdup (_("This person does not take calls from you."));
  if (strstr (message, "PARTICIPANT_VERSION_OUTDATED"))
    return g_strdup (_("This person's Telegram app is too old for calls."));
  if (strstr (message, "USER_IS_BLOCKED") || strstr (message, "USER_BLOCKED"))
    return g_strdup (_("You cannot call this person."));
  if (strstr (message, "PARTICIPANT_CALL_FAILED") || strstr (message, "CALL_PEER_INVALID"))
    return g_strdup (_("The call could not reach this person."));
  return g_strdup (_("The call could not be made."));
}

/* ---- the connection ---- */

static gboolean
free_link_idle (gpointer data)
{
  Link *link = data;

  vg_call_session_free (link->session);
  g_free (link);
  return G_SOURCE_REMOVE;
}

static void
drop_session (VgCallManager *self)
{
  Link *link = self->link;

  if (!link)
    return;
  self->link = NULL;
  link->self = NULL;
  /* the session may be in one of its own callbacks now */
  g_idle_add (free_link_idle, link);
  g_signal_emit (self, signals[SIG_VIDEO], 0);
}

static int
duration (VgCallManager *self)
{
  return self->connected_at ? (int) ((g_get_monotonic_time () - self->connected_at) / G_USEC_PER_SEC) : 0;
}

/* the call is over here: `end` unless the far end's reason came first */
static void
finish (VgCallManager *self, VgCallEnd end)
{
  gboolean missed;

  if (self->phase == VG_CALL_ENDED || self->phase == VG_CALL_IDLE)
    return;
  missed = !self->outgoing && !self->accepted && (end == VG_CALL_END_MISSED || end == VG_CALL_END_HUNG_UP ||
                                                  end == VG_CALL_END_BUSY);
  self->end = end;
  drop_session (self);
  if (self->id)
    array_remember (self->done, self->id);
  g_clear_pointer (&self->early, g_ptr_array_unref);
  set_phase (self, VG_CALL_ENDED);
  changed (self);
  if (missed)
    g_signal_emit (self, signals[SIG_MISSED], 0, self->user, self->is_video);
}

static void
on_emit (GBytes *data, gpointer user)
{
  Link *link = user;
  VgCallManager *self = link->self;
  JsonObject *r;
  gsize len;
  const guint8 *bytes;
  g_autofree char *b64 = NULL;

  if (!self || !self->id)
    return;
  bytes = g_bytes_get_data (data, &len);
  b64 = g_base64_encode (bytes, len);
  r = json_object_new ();
  json_object_set_string_member (r, "@type", "sendCallSignalingData");
  json_object_set_int_member (r, "call_id", self->id);
  json_object_set_string_member (r, "data", b64);
  send (self, r, VG_CALL_REQUEST_OTHER);
}

static void
on_net (VgCallNet net, const char *reason, gpointer user)
{
  Link *link = user;
  VgCallManager *self = link->self;

  if (!self)
    return;
  self->net = net;
  if (net == VG_CALL_NET_CONNECTED && !self->connected_at)
    self->connected_at = g_get_monotonic_time ();
  if (net == VG_CALL_NET_FAILED)
    {
      g_message ("[call] %d: the connection failed (%s): hung up", self->id, reason ? reason : "?");
      discard (self, self->id, TRUE, duration (self), self->is_video || vg_call_session_video (link->session));
      finish (self, VG_CALL_END_FAILED);
      return;
    }
  changed (self);
}

static void
on_remote (gboolean muted, VgCallVideo video, gboolean low_battery, gpointer user)
{
  Link *link = user;
  VgCallManager *self = link->self;

  if (!self)
    return;
  self->remote_muted = muted;
  self->remote_video = video;
  self->remote_low_battery = low_battery;
  changed (self);
}

static void
on_video (gpointer user)
{
  Link *link = user;

  if (link->self)
    g_signal_emit (link->self, signals[SIG_VIDEO], 0);
}

static gboolean
speaks_our_version (JsonObject *protocol)
{
  JsonNode *n = protocol ? json_object_get_member (protocol, "library_versions") : NULL;
  JsonArray *versions = n && JSON_NODE_HOLDS_ARRAY (n) ? json_node_get_array (n) : NULL;

  /* TDLib gives the far end's versions: none named is taken as ours */
  if (!versions || json_array_get_length (versions) == 0)
    return TRUE;
  for (guint i = 0; i < json_array_get_length (versions); i++)
    if (g_strcmp0 (json_array_get_string_element (versions, i), PROTOCOL_VERSION) == 0)
      return TRUE;
  return FALSE;
}

static void
start_session (VgCallManager *self, JsonObject *ready)
{
  static const VgCallSessionCallbacks callbacks = { on_emit, on_net, on_remote, on_video };
  g_autoptr (GError) error = NULL;
  const char *key_b64 = json_object_get_string_member_with_default (ready, "encryption_key", "");
  g_autofree guint8 *key = NULL;
  gsize key_len = 0;
  JsonNode *servers = json_object_get_member (ready, "servers");
  JsonNode *emojis = json_object_get_member (ready, "emojis");
  VgCallSessionConfig cfg = { 0 };
  Link *link;

  key = g_base64_decode (key_b64, &key_len);
  if (key_len != 256)
    {
      g_message ("[call] %d: the key is %" G_GSIZE_FORMAT " bytes, not 256: hung up", self->id, key_len);
      discard (self, self->id, TRUE, 0, self->is_video);
      self->error = g_strdup (_("The call could not be made."));
      finish (self, VG_CALL_END_ERROR);
      return;
    }
  if (!speaks_our_version (member (ready, "protocol")))
    {
      g_message ("[call] %d: the far end's app does not speak " PROTOCOL_VERSION ": hung up", self->id);
      discard (self, self->id, TRUE, 0, self->is_video);
      self->error = g_strdup (_("This person's Telegram app cannot take a call from VibeGram."));
      finish (self, VG_CALL_END_ERROR);
      return;
    }
  g_strfreev (self->emojis);
  self->emojis = NULL;
  if (emojis && JSON_NODE_HOLDS_ARRAY (emojis))
    {
      JsonArray *a = json_node_get_array (emojis);
      GStrvBuilder *b = g_strv_builder_new ();

      for (guint i = 0; i < json_array_get_length (a); i++)
        g_strv_builder_add (b, json_array_get_string_element (a, i));
      self->emojis = g_strv_builder_end (b);
      g_strv_builder_unref (b);
    }
  cfg.key = key;
  cfg.outgoing = self->outgoing;
  cfg.servers = servers && JSON_NODE_HOLDS_ARRAY (servers) ? json_node_get_array (servers) : NULL;
  cfg.allow_p2p = json_object_get_boolean_member_with_default (ready, "allow_p2p", TRUE);
  cfg.custom_parameters = json_object_get_string_member_with_default (ready, "custom_parameters", NULL);
  cfg.video = self->want_video;
  cfg.muted = self->muted;
  cfg.speaker = self->speaker;
  link = g_new0 (Link, 1);
  link->self = self;
  link->session = vg_call_session_new (&cfg, &callbacks, link, &error);
  memset (key, 0, key_len);
  if (!link->session)
    {
      g_free (link);
      g_message ("[call] %d: no connection: %s", self->id, error->message);
      discard (self, self->id, TRUE, 0, self->is_video);
      self->error = g_strdup (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED)
                              ? _("This call needs a newer VibeGram.")
                              : _("Calls cannot be made on this device: its sound or its WebRTC parts are missing."));
      finish (self, VG_CALL_END_ERROR);
      return;
    }
  self->link = link;
  self->net = VG_CALL_NET_CONNECTING;
  if (self->phone == VG_CALL_PHONE_IN_CALL)
    vg_call_session_set_hold (link->session, TRUE);
  set_phase (self, VG_CALL_ACTIVE);
  /* what came before */
  if (self->early)
    {
      g_autoptr (GPtrArray) early = g_steal_pointer (&self->early);

      for (guint i = 0; i < early->len && self->link == link; i++)
        {
          gsize len;
          const guint8 *bytes = g_bytes_get_data (early->pdata[i], &len);

          vg_call_session_receive (link->session, bytes, len);
        }
    }
  changed (self);
}

/* ---- TDLib's updates ---- */

static void
reset (VgCallManager *self)
{
  drop_session (self);
  self->phase = VG_CALL_IDLE;
  self->id = 0;
  self->user = 0;
  self->outgoing = self->is_video = self->received = self->accepted = self->want_video = FALSE;
  self->muted = self->speaker = self->speaker_set = FALSE;
  self->end = VG_CALL_END_NONE;
  g_clear_pointer (&self->error, g_free);
  g_clear_pointer (&self->emojis, g_strfreev);
  self->connected_at = 0;
  self->net = VG_CALL_NET_CONNECTING;
  self->remote_muted = self->remote_low_battery = FALSE;
  self->remote_video = VG_CALL_VIDEO_INACTIVE;
  g_clear_pointer (&self->early, g_ptr_array_unref);
}

static gboolean
busy (VgCallManager *self)
{
  return (self->phase != VG_CALL_IDLE && self->phase != VG_CALL_ENDED) || self->phone != VG_CALL_PHONE_IDLE;
}

static VgCallEnd
end_from_reason (VgCallManager *self, JsonObject *reason)
{
  const char *t = type_of (reason);

  if (g_str_equal (t, "callDiscardReasonMissed"))
    return VG_CALL_END_MISSED;
  if (g_str_equal (t, "callDiscardReasonDeclined"))
    return VG_CALL_END_DECLINED;
  if (g_str_equal (t, "callDiscardReasonDisconnected"))
    return VG_CALL_END_FAILED;
  /* an incoming call that the caller gave up on before it was answered: missed here */
  if (!self->outgoing && !self->accepted)
    return VG_CALL_END_MISSED;
  return VG_CALL_END_HUNG_UP;
}

/* another call while one is up, or during a phone call: declined at once, as the official apps do; and every call
 * that comes when calls cannot be made here (vg_call_media_unavailable_note): a missed call, never a ring that
 * cannot be answered */
static void
turn_away (VgCallManager *self, JsonObject *call, int id)
{
  if (array_has (self->turned_away, id))
    return;
  array_remember (self->turned_away, id);
  g_message ("[call] %d: turned away: %s", id,
             !vg_call_media_available () ? "no calls on this device"
             : self->phone != VG_CALL_PHONE_IDLE ? "a phone call" : "another call");
  discard (self, id, FALSE, 0, json_object_get_boolean_member_with_default (call, "is_video", FALSE));
  g_signal_emit (self, signals[SIG_MISSED], 0, json_object_get_int_member_with_default (call, "user_id", 0),
                 json_object_get_boolean_member_with_default (call, "is_video", FALSE));
}

static void
our_call (VgCallManager *self, JsonObject *call, JsonObject *state, const char *t)
{
  if (g_str_equal (t, "callStatePending"))
    {
      if (self->outgoing)
        {
          gboolean received = json_object_get_boolean_member_with_default (state, "is_received", FALSE);

          if (self->phase == VG_CALL_REQUESTING)
            set_phase (self, VG_CALL_WAITING);
          if (received != self->received)
            {
              self->received = received;
              g_message ("[call] %d: %s", self->id, received ? "ringing at the far end" : "sent");
            }
          changed (self);
        }
    }
  else if (g_str_equal (t, "callStateExchangingKeys"))
    {
      self->accepted = TRUE;
      set_phase (self, VG_CALL_EXCHANGING);
      changed (self);
    }
  else if (g_str_equal (t, "callStateReady"))
    {
      self->accepted = TRUE;
      if (!self->link)
        start_session (self, state);
    }
  else if (g_str_equal (t, "callStateHangingUp"))
    {
      /* ours, hanging up: the connection goes now (the reason comes with Discarded) */
      drop_session (self);
    }
  else if (g_str_equal (t, "callStateDiscarded"))
    finish (self, end_from_reason (self, member (state, "reason")));
  else if (g_str_equal (t, "callStateError"))
    {
      JsonObject *error = member (state, "error");

      if (json_object_get_int_member_with_default (error, "code", 0) == TDLIB_MISSED_CODE)
        finish (self, VG_CALL_END_MISSED);
      else
        {
          g_message ("[call] %d: TDLib's error %" G_GINT64_FORMAT, self->id,
                     json_object_get_int_member_with_default (error, "code", 0));
          g_free (self->error);
          self->error = error_text (error);
          finish (self, VG_CALL_END_ERROR);
        }
    }
}

static void
on_update_call (VgCallManager *self, JsonObject *call)
{
  JsonObject *state = member (call, "state");
  const char *t = type_of (state);
  int id = (int) json_object_get_int_member_with_default (call, "id", 0);
  gboolean outgoing = json_object_get_boolean_member_with_default (call, "is_outgoing", FALSE);
  gboolean ends = g_str_equal (t, "callStateDiscarded") || g_str_equal (t, "callStateError");

  if (!id || !state)
    return;
  /* ours, its id not here yet (TDLib's update can come before createCall's answer) */
  if (self->phase == VG_CALL_REQUESTING && !self->id && outgoing &&
      json_object_get_int_member_with_default (call, "user_id", 0) == self->user && !array_has (self->done, id))
    {
      self->id = id;
      g_message ("[call] %d: placed%s", id, self->is_video ? " (video)" : "");
    }
  if (self->id == id && self->phase != VG_CALL_ENDED && self->phase != VG_CALL_IDLE)
    {
      our_call (self, call, state, t);
      return;
    }
  if (array_has (self->turned_away, id) || array_has (self->done, id))
    return;
  if (ends || g_str_equal (t, "callStateHangingUp"))
    return;
  if (!outgoing && g_str_equal (t, "callStatePending"))
    {
      if (busy (self) || !vg_call_media_available ())
        {
          turn_away (self, call, id);
          return;
        }
      reset (self);
      self->id = id;
      self->user = json_object_get_int_member_with_default (call, "user_id", 0);
      self->is_video = json_object_get_boolean_member_with_default (call, "is_video", FALSE);
      self->outgoing = FALSE;
      g_message ("[call] %d: coming%s", id, self->is_video ? " (video)" : "");
      set_phase (self, VG_CALL_RINGING);
      changed (self);
      return;
    }
  /* a call this run of the app does not know (one from before a restart): it cannot go on without its connection */
  g_message ("[call] %d: not ours (%s): hung up", id, t);
  array_remember (self->done, id);
  discard (self, id, TRUE, 0, json_object_get_boolean_member_with_default (call, "is_video", FALSE));
}

static void
on_signaling (VgCallManager *self, JsonObject *update)
{
  int id = (int) json_object_get_int_member_with_default (update, "call_id", 0);
  const char *b64 = json_object_get_string_member_with_default (update, "data", "");
  g_autofree guint8 *data = NULL;
  gsize len = 0;

  if (!id || id != self->id || self->phase == VG_CALL_ENDED || self->phase == VG_CALL_IDLE)
    return;
  data = g_base64_decode (b64, &len);
  if (!len)
    return;
  if (self->link)
    {
      vg_call_session_receive (self->link->session, data, len);
      return;
    }
  if (!self->early)
    self->early = g_ptr_array_new_with_free_func ((GDestroyNotify) g_bytes_unref);
  if (self->early->len < MAX_EARLY_SIGNALING)
    g_ptr_array_add (self->early, g_bytes_new_take (g_steal_pointer (&data), len));
}

void
vg_call_manager_update (VgCallManager *self, JsonObject *update)
{
  const char *t = type_of (update);

  g_return_if_fail (VG_IS_CALL_MANAGER (self));
  if (g_str_equal (t, "updateCall"))
    on_update_call (self, member (update, "call"));
  else if (g_str_equal (t, "updateNewCallSignalingData"))
    on_signaling (self, update);
}

void
vg_call_manager_answer (VgCallManager *self, VgCallRequest kind, JsonObject *answer)
{
  gboolean failed = g_str_equal (type_of (answer), "error");

  g_return_if_fail (VG_IS_CALL_MANAGER (self));
  if (kind == VG_CALL_REQUEST_CREATE)
    {
      int id = (int) json_object_get_int_member_with_default (answer, "id", 0);

      if (failed || !id)
        {
          if (self->phase != VG_CALL_REQUESTING)
            return;
          g_message ("[call] the call was not placed: TDLib's error %" G_GINT64_FORMAT,
                     json_object_get_int_member_with_default (answer, "code", 0));
          self->error = error_text (answer);
          finish (self, VG_CALL_END_ERROR);
          return;
        }
      if (self->id == id)
        {
          /* its first update came before the answer */
          if (self->phase == VG_CALL_REQUESTING)
            {
              set_phase (self, VG_CALL_WAITING);
              changed (self);
            }
          return;
        }
      if (self->phase == VG_CALL_REQUESTING && !self->id)
        {
          self->id = id;
          g_message ("[call] %d: placed%s", id, self->is_video ? " (video)" : "");
          set_phase (self, VG_CALL_WAITING);
          changed (self);
          return;
        }
      /* hung up before TDLib answered */
      if (!array_has (self->done, id))
        {
          g_message ("[call] %d: cancelled before it was placed: hung up", id);
          array_remember (self->done, id);
          discard (self, id, FALSE, 0, FALSE);
        }
    }
  else if (kind == VG_CALL_REQUEST_ACCEPT && failed && self->phase != VG_CALL_ENDED && !self->outgoing)
    {
      g_message ("[call] %d: not answered: TDLib's error %" G_GINT64_FORMAT, self->id,
                 json_object_get_int_member_with_default (answer, "code", 0));
      self->error = error_text (answer);
      finish (self, VG_CALL_END_ERROR);
    }
}

/* ---- the phone's calls ---- */

void
vg_call_manager_set_phone (VgCallManager *self, VgCallPhoneState state)
{
  g_return_if_fail (VG_IS_CALL_MANAGER (self));
  if (self->phone == state)
    return;
  self->phone = state;
  /* theirs rang unanswered and the phone call was taken: theirs is turned away now; ours, not answered yet, is
   * cancelled (it would be answered into a phone call) */
  if (state == VG_CALL_PHONE_IN_CALL && self->phase == VG_CALL_RINGING)
    {
      g_message ("[call] %d: a phone call was answered: declined", self->id);
      discard (self, self->id, FALSE, 0, self->is_video);
      finish (self, VG_CALL_END_BUSY);
      return;
    }
  if (state == VG_CALL_PHONE_IN_CALL && (self->phase == VG_CALL_REQUESTING || self->phase == VG_CALL_WAITING))
    {
      g_message ("[call] %d: a phone call was answered: cancelled", self->id);
      vg_call_manager_hang_up (self);
      return;
    }
  if (self->link)
    vg_call_session_set_hold (self->link->session, state == VG_CALL_PHONE_IN_CALL);
  changed (self);
}

VgCallPhoneState
vg_call_manager_phone (VgCallManager *self)
{
  return self->phone;
}

/* ---- the user's asks ---- */

gboolean
vg_call_manager_call (VgCallManager *self, gint64 user_id, gboolean video, GError **error)
{
  JsonObject *r;

  g_return_val_if_fail (VG_IS_CALL_MANAGER (self), FALSE);
  if (self->phase != VG_CALL_IDLE && self->phase != VG_CALL_ENDED)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_BUSY, _("You are in a call already."));
      return FALSE;
    }
  if (self->phone != VG_CALL_PHONE_IDLE)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_BUSY, _("Not while there is a phone call."));
      return FALSE;
    }
  if (!vg_call_media_available ())
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, vg_call_media_unavailable_note ());
      return FALSE;
    }
  reset (self);
  self->user = user_id;
  self->outgoing = TRUE;
  self->is_video = video;
  self->want_video = video && vg_call_media_can_send_video ();
  /* a video call on the loudspeaker, a voice call at the ear, as the official apps start them */
  self->speaker = video;
  set_phase (self, VG_CALL_REQUESTING);
  r = json_object_new ();
  json_object_set_string_member (r, "@type", "createCall");
  json_object_set_int_member (r, "user_id", user_id);
  json_object_set_object_member (r, "protocol", vg_call_manager_protocol ());
  json_object_set_boolean_member (r, "is_video", video);
  send (self, r, VG_CALL_REQUEST_CREATE);
  changed (self);
  return TRUE;
}

gboolean
vg_call_manager_accept (VgCallManager *self, gboolean video, GError **error)
{
  JsonObject *r;

  g_return_val_if_fail (VG_IS_CALL_MANAGER (self), FALSE);
  if (self->phase != VG_CALL_RINGING)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, _("The call is over."));
      return FALSE;
    }
  if (!vg_call_media_available ())
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, vg_call_media_unavailable_note ());
      return FALSE;
    }
  self->accepted = TRUE;
  self->want_video = video && vg_call_media_can_send_video ();
  if (!self->speaker_set)
    self->speaker = self->is_video;
  r = json_object_new ();
  json_object_set_string_member (r, "@type", "acceptCall");
  json_object_set_int_member (r, "call_id", self->id);
  json_object_set_object_member (r, "protocol", vg_call_manager_protocol ());
  send (self, r, VG_CALL_REQUEST_ACCEPT);
  set_phase (self, VG_CALL_EXCHANGING);
  changed (self);
  return TRUE;
}

void
vg_call_manager_hang_up (VgCallManager *self)
{
  g_return_if_fail (VG_IS_CALL_MANAGER (self));
  switch (self->phase)
    {
    case VG_CALL_IDLE:
    case VG_CALL_ENDED:
      return;
    case VG_CALL_REQUESTING:
      /* createCall's answer (or its first update) is hung up when it comes */
      g_message ("[call] cancelled before it was placed");
      finish (self, VG_CALL_END_HUNG_UP);
      return;
    case VG_CALL_RINGING:
      g_message ("[call] %d: declined", self->id);
      discard (self, self->id, FALSE, 0, self->is_video);
      finish (self, VG_CALL_END_DECLINED);
      return;
    default:
      g_message ("[call] %d: hung up here", self->id);
      discard (self, self->id, FALSE, duration (self),
               self->is_video || (self->link && vg_call_session_video (self->link->session)));
      finish (self, VG_CALL_END_HUNG_UP);
      return;
    }
}

void
vg_call_manager_set_muted (VgCallManager *self, gboolean muted)
{
  g_return_if_fail (VG_IS_CALL_MANAGER (self));
  if (self->muted == muted)
    return;
  self->muted = muted;
  if (self->link)
    vg_call_session_set_muted (self->link->session, muted);
  changed (self);
}

gboolean
vg_call_manager_set_video (VgCallManager *self, gboolean on)
{
  g_return_val_if_fail (VG_IS_CALL_MANAGER (self), FALSE);
  if (self->link)
    {
      gboolean ok = vg_call_session_set_video (self->link->session, on);

      changed (self);
      return ok;
    }
  if (on && !vg_call_media_can_send_video ())
    return FALSE;
  self->want_video = on;
  changed (self);
  return TRUE;
}

void
vg_call_manager_set_speaker (VgCallManager *self, gboolean on)
{
  g_return_if_fail (VG_IS_CALL_MANAGER (self));
  self->speaker_set = TRUE;
  if (self->speaker == on)
    return;
  self->speaker = on;
  if (self->link)
    vg_call_session_set_speaker (self->link->session, on);
  changed (self);
}

gboolean
vg_call_manager_flip (VgCallManager *self)
{
  g_return_val_if_fail (VG_IS_CALL_MANAGER (self), FALSE);
  return self->link && vg_call_session_flip (self->link->session);
}

void
vg_call_manager_dismiss (VgCallManager *self)
{
  g_return_if_fail (VG_IS_CALL_MANAGER (self));
  if (self->phase != VG_CALL_ENDED)
    return;
  reset (self);
  changed (self);
}

/* ---- the call's state ---- */

VgCallPhase vg_call_manager_phase (VgCallManager *self) { return self->phase; }
int         vg_call_manager_id (VgCallManager *self) { return self->id; }
gint64      vg_call_manager_user (VgCallManager *self) { return self->user; }
gboolean    vg_call_manager_outgoing (VgCallManager *self) { return self->outgoing; }
gboolean    vg_call_manager_is_video (VgCallManager *self) { return self->is_video; }
gboolean    vg_call_manager_received (VgCallManager *self) { return self->received; }
VgCallNet   vg_call_manager_net (VgCallManager *self) { return self->net; }
gboolean    vg_call_manager_muted (VgCallManager *self) { return self->muted; }
gboolean    vg_call_manager_speaker (VgCallManager *self) { return self->speaker; }
gboolean    vg_call_manager_remote_muted (VgCallManager *self) { return self->remote_muted; }
VgCallVideo vg_call_manager_remote_video (VgCallManager *self) { return self->remote_video; }
gboolean    vg_call_manager_remote_low_battery (VgCallManager *self) { return self->remote_low_battery; }
VgCallEnd   vg_call_manager_end (VgCallManager *self) { return self->end; }
const char *vg_call_manager_error (VgCallManager *self) { return self->error; }

const char *const *
vg_call_manager_emojis (VgCallManager *self)
{
  return self->phase == VG_CALL_ACTIVE ? (const char *const *) self->emojis : NULL;
}

int
vg_call_manager_duration (VgCallManager *self)
{
  return duration (self);
}

gboolean
vg_call_manager_video (VgCallManager *self)
{
  return self->link ? vg_call_session_video (self->link->session) : self->want_video;
}

gboolean
vg_call_manager_held (VgCallManager *self)
{
  return self->link ? vg_call_session_held (self->link->session) : FALSE;
}

VgCallMedia *
vg_call_manager_media (VgCallManager *self)
{
  return self->link ? vg_call_session_media (self->link->session) : NULL;
}

/* ---- the object ---- */

static void
vg_call_manager_dispose (GObject *object)
{
  VgCallManager *self = VG_CALL_MANAGER (object);

  /* a call up when the app ends: hung up, so that the far end is not left waiting */
  if (self->phase != VG_CALL_IDLE && self->phase != VG_CALL_ENDED && self->phase != VG_CALL_REQUESTING && self->id)
    discard (self, self->id, FALSE, duration (self), self->is_video);
  self->send = NULL;
  drop_session (self);
  G_OBJECT_CLASS (vg_call_manager_parent_class)->dispose (object);
}

static void
vg_call_manager_finalize (GObject *object)
{
  VgCallManager *self = VG_CALL_MANAGER (object);

  g_free (self->error);
  g_strfreev (self->emojis);
  g_clear_pointer (&self->early, g_ptr_array_unref);
  g_array_unref (self->turned_away);
  g_array_unref (self->done);
  G_OBJECT_CLASS (vg_call_manager_parent_class)->finalize (object);
}

static void
vg_call_manager_class_init (VgCallManagerClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GType type = G_TYPE_FROM_CLASS (klass);

  object_class->dispose = vg_call_manager_dispose;
  object_class->finalize = vg_call_manager_finalize;
  /* the call's phase or anything about it */
  signals[SIG_CHANGED] = g_signal_new ("changed", type, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
  /* a picture came or went (vg_call_manager_media's paintables) */
  signals[SIG_VIDEO] = g_signal_new ("video-changed", type, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
  /* a call that came was not answered here (missed, or turned away as busy): its user id, whether video */
  signals[SIG_MISSED] = g_signal_new ("missed", type, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 2,
                                      G_TYPE_INT64, G_TYPE_BOOLEAN);
}

static void
vg_call_manager_init (VgCallManager *self)
{
  self->turned_away = g_array_new (FALSE, FALSE, sizeof (int));
  self->done = g_array_new (FALSE, FALSE, sizeof (int));
  self->net = VG_CALL_NET_CONNECTING;
}

VgCallManager *
vg_call_manager_new (VgCallSend send, gpointer backend)
{
  VgCallManager *self = g_object_new (VG_TYPE_CALL_MANAGER, NULL);

  self->send = send;
  self->backend = backend;
  return self;
}
