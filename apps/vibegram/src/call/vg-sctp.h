/* VgSctp: a small SCTP association (RFC 9260) over packets handed in and out, for a call's signaling channel.
 *
 * Telegram's calls of protocol 11.0.0 carry their signaling messages over SCTP (WebRTC's dcsctp in the official
 * clients) whose packets travel as the call's signaling data through Telegram's servers: no IP, no DTLS under it.
 * This is what that needs and no more: one association; the handshake both ways, including both ends starting it
 * at once; DATA with fragmentation and reassembly, ordered delivery, SACKs (delayed, with gap reports),
 * retransmission on a timer and fast retransmission; answers to HEARTBEAT, ABORT and SHUTDOWN. No partial
 * reliability, no stream reset, no I-DATA, no multi-homing: they are not offered, so the far end does not use them.
 *
 * Everything runs on the thread whose main context was the default when the association was made: timers are GLib
 * sources there. The callbacks may send, and may free the association. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

typedef struct _VgSctp VgSctp;

typedef struct {
  /* a packet for the far end */
  void (*output)  (const guint8 *packet, gsize len, gpointer data);
  /* a whole message from the far end */
  void (*message) (guint16 stream, guint32 ppid, const guint8 *message, gsize len, gpointer data);
  /* the association is up (TRUE), or it has ended (FALSE: an ABORT or a SHUTDOWN from the far end) */
  void (*state)   (gboolean up, gpointer data);
} VgSctpCallbacks;

typedef struct {
  guint16 port;              /* the port at both ends (0: 5000) */
  guint   mtu;               /* the largest packet (0: 1191, WebRTC's) */
  guint   t1_init_ms;        /* the INIT's first retransmission (0: 400 ms) */
  guint   t1_cookie_ms;      /* the COOKIE ECHO's (0: 400 ms) */
  guint   max_backoff_ms;    /* the longest wait between handshake retransmissions (0: 750 ms) */
  guint32 seed;              /* the tags and TSNs from this seed (tests); 0: random */
} VgSctpOptions;

VgSctp  *vg_sctp_new      (const VgSctpOptions *options, const VgSctpCallbacks *callbacks, gpointer data);
void     vg_sctp_free     (VgSctp *self);
/* starts the handshake (the INIT); without it the association waits for the far end's */
void     vg_sctp_connect  (VgSctp *self);
/* a packet from the far end */
void     vg_sctp_receive  (VgSctp *self, const guint8 *packet, gsize len);
/* queues a message, ordered, on `stream`; it goes once the association is up */
void     vg_sctp_send     (VgSctp *self, guint16 stream, guint32 ppid, const guint8 *message, gsize len);
gboolean vg_sctp_is_up    (VgSctp *self);
/* messages queued or sent and not yet acknowledged (the tests) */
guint    vg_sctp_unacked  (VgSctp *self);

/* the CRC32c of SCTP (the tests, and the fast path's envelope check) */
guint32  vg_sctp_crc32c   (const guint8 *data, gsize len);

G_END_DECLS
