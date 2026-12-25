/* VgCallSignaling: a call's signaling channel, as Telegram's protocol 11.0.0 runs it.
 *
 * A message (a JSON object: an SDP offer or answer, an ICE candidate) is gzip'd, encrypted with the call's key
 * (vg-call-crypt.h) and sent as one SCTP message on stream 0 with PPID 53 (vg-sctp.h); each SCTP packet is one piece
 * of the call's signaling data, which TDLib carries to the far end (sendCallSignalingData), and each piece that comes
 * from there (updateNewCallSignalingData) goes back into the SCTP. The caller starts the SCTP handshake; the callee
 * answers it.
 *
 * With the server's "network_sctp_fast_path" on, each of the first 64 messages also goes at once, before the
 * association is up, in an envelope of its own (a 20-byte header: four zero bytes, "TGFP", the same again, 0xff,
 * version 1, two zero bytes, the message's position): the caller always, the callee once the caller's first
 * envelope has come. Whichever copy comes first is delivered, once, in the sender's order.
 *
 * The callbacks run on the main thread and must not free the channel (free it from an idle, after them); the logs
 * say what kind of message went and came, never its content. */
#pragma once

#include <json-glib/json-glib.h>

G_BEGIN_DECLS

typedef struct _VgCallSignaling VgCallSignaling;

typedef struct {
  /* a piece of signaling data for the far end (sendCallSignalingData's data) */
  void (*emit)    (GBytes *data, gpointer user);
  /* a message from the far end (borrowed) */
  void (*message) (JsonObject *message, gpointer user);
} VgCallSignalingCallbacks;

typedef struct {
  gboolean fast_path;        /* network_sctp_fast_path */
  guint    t1_init_ms;       /* network_sctp_t1_init_ms, 0: the default */
  guint    t1_cookie_ms;     /* network_sctp_t1_cookie_ms */
  guint    max_backoff_ms;   /* network_sctp_max_backoff_ms */
  guint32  seed;             /* the SCTP's tags from this (tests), 0: random */
} VgCallSignalingOptions;

/* the options from callStateReady's custom_parameters (a JSON object, or NULL) */
void              vg_call_signaling_options_from (VgCallSignalingOptions *options, JsonObject *custom_parameters);

/* `key`: the call's 256-byte encryption key; `outgoing`: this side placed the call. The caller's SCTP starts at
 * once */
VgCallSignaling  *vg_call_signaling_new     (const guint8 *key, gboolean outgoing,
                                             const VgCallSignalingOptions *options,
                                             const VgCallSignalingCallbacks *callbacks, gpointer user);
void              vg_call_signaling_free    (VgCallSignaling *self);
/* a piece of signaling data from the far end */
void              vg_call_signaling_receive (VgCallSignaling *self, const guint8 *data, gsize len);
/* sends a message (not taken) */
void              vg_call_signaling_send    (VgCallSignaling *self, JsonObject *message);
/* the SCTP association is up */
gboolean          vg_call_signaling_is_up   (VgCallSignaling *self);

/* the fast path's envelope: encode, and decode (FALSE for anything else, an SCTP packet included) */
GBytes           *vg_call_fast_path_encode  (guint32 position, const guint8 *message, gsize len);
gboolean          vg_call_fast_path_decode  (const guint8 *packet, gsize len, guint32 *position,
                                             const guint8 **message, gsize *message_len);

G_END_DECLS
