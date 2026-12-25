/* VgSctp: a small SCTP association over packets handed in and out (vg-sctp.h). */
#include "vg-sctp.h"

#include <string.h>

/* chunk types (RFC 9260 3.2) */
enum {
  CH_DATA = 0, CH_INIT = 1, CH_INIT_ACK = 2, CH_SACK = 3, CH_HEARTBEAT = 4, CH_HEARTBEAT_ACK = 5, CH_ABORT = 6,
  CH_SHUTDOWN = 7, CH_SHUTDOWN_ACK = 8, CH_ERROR = 9, CH_COOKIE_ECHO = 10, CH_COOKIE_ACK = 11,
  CH_SHUTDOWN_COMPLETE = 14,
};
#define PARAM_STATE_COOKIE 7
#define DATA_E 0x01
#define DATA_B 0x02
#define DATA_U 0x04

#define COMMON_HEADER   12
#define DATA_HEADER     16
#define MY_RWND         (256 * 1024)
#define MY_STREAMS      1024
#define MAX_BUFFERED    (1024 * 1024)    /* out-of-order data held for the far end, at most */
#define MAX_IN_FLIGHT   (64 * 1024)
#define RTO_INITIAL_MS  1000
#define RTO_MIN_MS      300
#define RTO_MAX_MS      3000
#define SACK_DELAY_MS   200
#define MAX_GAPS        32
#define MAX_DUPS        16
#define COOKIE_MAGIC    "VGSCTP01"
#define COOKIE_SIZE     (8 + 4 + 4 + 4 + 4 + 8)

typedef enum { ST_CLOSED, ST_COOKIE_WAIT, ST_COOKIE_ECHOED, ST_ESTABLISHED, ST_ENDED } State;

typedef struct {
  guint32  tsn;
  guint16  stream, ssn;
  guint32  ppid;
  guint8   flags;
  GBytes  *data;
  guint    sends;           /* times sent */
  gint64   sent_at;         /* monotonic µs of the last send */
  gboolean acked;           /* covered by the last SACK's gap reports */
  gboolean resend;          /* goes out again in the next flush */
  guint    missed;          /* SACKs that reported a gap above it */
} OutChunk;

typedef struct {
  guint16 stream;
  guint32 ppid;
  GBytes *data;
} OutMessage;

typedef struct {
  guint32 tsn;
  guint16 stream;
  guint32 ppid;
  guint8  flags;
  GBytes *data;
} InChunk;

struct _VgSctp {
  VgSctpOptions   opt;
  VgSctpCallbacks cb;
  gpointer        data;
  GRand          *rand;
  State           state;

  guint32  my_tag, peer_tag;
  guint32  my_initial_tsn, next_tsn;
  guint32  peer_rwnd;
  guint8   nonce[8];                 /* in our cookies: one made by this association */
  GBytes  *cookie_echo;              /* the far end's cookie, while ours is being echoed */

  GQueue   messages;                 /* OutMessage, not yet in chunks */
  gsize    send_offset;              /* how much of the first one is in chunks already */
  GQueue   outstanding;              /* OutChunk, sent, ascending TSN */
  GHashTable *ssn;                   /* stream -> next SSN + 1 */
  gsize    in_flight;                /* bytes of outstanding chunks not acknowledged */
  guint32  last_cum_acked;

  guint32  cum_tsn;                  /* the far end's last TSN received in order */
  GTree   *ooo;                      /* TSN (GUINT_TO_POINTER) -> InChunk, above cum_tsn */
  gsize    ooo_bytes;
  GByteArray *reassembly;            /* a message's fragments so far */
  gboolean reassembling;
  guint    packets_unacked;          /* DATA packets since our last SACK */
  gboolean sack_now;
  guint32  dups[MAX_DUPS];
  guint    n_dups;

  guint    rto_ms;
  double   srtt, rttvar;
  gboolean have_rtt;
  guint    t1, t1_ms, t3, sack_timer, flush_idle;

  int      busy;                     /* inside a callback */
  gboolean freed;                    /* vg_sctp_free from a callback: freed once the callback returns */
};

/* ---- CRC32c ---- */

static guint32 crc_table[256];

static void
crc_init (void)
{
  static gsize once;
  if (!g_once_init_enter (&once))
    return;
  for (guint32 i = 0; i < 256; i++) {
    guint32 c = i;
    for (int k = 0; k < 8; k++)
      c = c & 1 ? (c >> 1) ^ 0x82F63B78u : c >> 1;
    crc_table[i] = c;
  }
  g_once_init_leave (&once, 1);
}

guint32
vg_sctp_crc32c (const guint8 *data, gsize len)
{
  crc_init ();
  guint32 c = 0xffffffffu;
  for (gsize i = 0; i < len; i++)
    c = crc_table[(c ^ data[i]) & 0xff] ^ (c >> 8);
  return ~c;
}

/* ---- bytes ---- */

static inline guint16 rd16 (const guint8 *p) { return (guint16) (p[0] << 8 | p[1]); }
static inline guint32 rd32 (const guint8 *p) { return (guint32) p[0] << 24 | (guint32) p[1] << 16 | (guint32) p[2] << 8 | p[3]; }
static inline void wr16 (guint8 *p, guint16 v) { p[0] = v >> 8; p[1] = v; }
static inline void wr32 (guint8 *p, guint32 v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }

/* TSN order, with wrap-around */
static inline gboolean tsn_lt (guint32 a, guint32 b) { return (gint32) (a - b) < 0; }
static inline gboolean tsn_le (guint32 a, guint32 b) { return (gint32) (a - b) <= 0; }

static int
tsn_cmp (gconstpointer a, gconstpointer b, gpointer unused)
{
  guint32 x = GPOINTER_TO_UINT (a), y = GPOINTER_TO_UINT (b);
  return x == y ? 0 : tsn_lt (x, y) ? -1 : 1;
}

/* ---- packets out ---- */

typedef struct {
  guint8 *buf;
  gsize   len, cap;
  guint32 vtag;
} Packet;

static void
packet_start (VgSctp *self, Packet *p, guint32 vtag)
{
  p->cap = self->opt.mtu;
  p->buf = g_malloc0 (p->cap);
  p->len = COMMON_HEADER;
  p->vtag = vtag;
}

static gsize
packet_room (Packet *p)
{
  return p->cap - p->len;
}

/* a chunk of `value_len` bytes of value; its value is filled in by the caller at the returned pointer */
static guint8 *
packet_add (Packet *p, guint8 type, guint8 flags, gsize value_len)
{
  gsize total = 4 + value_len, padded = (total + 3) & ~(gsize) 3;
  if (p->len + padded > p->cap) {
    p->cap = MAX (p->cap * 2, p->len + padded);
    p->buf = g_realloc (p->buf, p->cap);
  }
  guint8 *c = p->buf + p->len;
  memset (c, 0, padded);
  c[0] = type;
  c[1] = flags;
  wr16 (c + 2, (guint16) total);
  p->len += padded;
  return c + 4;
}

static void
callback_enter (VgSctp *self)
{
  self->busy++;
}

/* FALSE when the association was freed in the callback */
static gboolean
callback_leave (VgSctp *self)
{
  if (--self->busy == 0 && self->freed) {
    vg_sctp_free (self);
    return FALSE;
  }
  return !self->freed;
}

static gboolean
packet_send (VgSctp *self, Packet *p)
{
  if (p->len <= COMMON_HEADER) {
    g_free (p->buf);
    return TRUE;
  }
  guint16 port = self->opt.port;
  wr16 (p->buf, port);
  wr16 (p->buf + 2, port);
  wr32 (p->buf + 4, p->vtag);
  wr32 (p->buf + 8, 0);
  guint32 crc = vg_sctp_crc32c (p->buf, p->len);
  /* the CRC32c goes in least significant byte first */
  p->buf[8] = crc;
  p->buf[9] = crc >> 8;
  p->buf[10] = crc >> 16;
  p->buf[11] = crc >> 24;
  callback_enter (self);
  self->cb.output (p->buf, p->len, self->data);
  g_free (p->buf);
  p->buf = NULL;
  return callback_leave (self);
}

/* ---- the far end's data ---- */

static void
in_chunk_free (gpointer data)
{
  InChunk *c = data;
  g_bytes_unref (c->data);
  g_free (c);
}

static void out_chunk_free (gpointer data)
{
  OutChunk *c = data;
  g_bytes_unref (c->data);
  g_free (c);
}

static void
out_message_free (gpointer data)
{
  OutMessage *m = data;
  g_bytes_unref (m->data);
  g_free (m);
}

/* ---- timers ---- */

static gboolean on_t1_guarded (gpointer data);
static gboolean on_t3 (gpointer data);
static gboolean on_sack_timer (gpointer data);
static gboolean flush (VgSctp *self);

static void
t1_start (VgSctp *self, guint ms)
{
  g_clear_handle_id (&self->t1, g_source_remove);
  self->t1_ms = ms;
  self->t1 = g_timeout_add (ms, on_t1_guarded, self);
}

static void
t3_restart (VgSctp *self)
{
  g_clear_handle_id (&self->t3, g_source_remove);
  if (self->outstanding.length)
    self->t3 = g_timeout_add (self->rto_ms, on_t3, self);
}

/* ---- the handshake ---- */

static void
write_init_body (VgSctp *self, guint8 *v)
{
  wr32 (v, self->my_tag);
  wr32 (v + 4, MY_RWND);
  wr16 (v + 8, MY_STREAMS);
  wr16 (v + 10, MY_STREAMS);
  wr32 (v + 12, self->my_initial_tsn);
}

static gboolean
send_init (VgSctp *self)
{
  Packet p;
  packet_start (self, &p, 0);
  write_init_body (self, packet_add (&p, CH_INIT, 0, 16));
  return packet_send (self, &p);
}

/* the INIT ACK to an INIT whose initiate tag, TSN and window these are: our own tag and TSN always (the same ones in
 * every INIT ACK and in our INIT, so a handshake that both ends started settles on one association), and a cookie
 * that names the far end's */
static gboolean
send_init_ack (VgSctp *self, guint32 peer_tag, guint32 peer_tsn, guint32 peer_rwnd)
{
  Packet p;
  packet_start (self, &p, peer_tag);
  guint8 *v = packet_add (&p, CH_INIT_ACK, 0, 16 + 4 + COOKIE_SIZE);
  write_init_body (self, v);
  guint8 *param = v + 16;
  wr16 (param, PARAM_STATE_COOKIE);
  wr16 (param + 2, 4 + COOKIE_SIZE);
  guint8 *c = param + 4;
  memcpy (c, COOKIE_MAGIC, 8);
  wr32 (c + 8, self->my_tag);
  wr32 (c + 12, peer_tag);
  wr32 (c + 16, peer_tsn);
  wr32 (c + 20, peer_rwnd);
  memcpy (c + 24, self->nonce, 8);
  return packet_send (self, &p);
}

static gboolean
send_cookie_echo (VgSctp *self)
{
  Packet p;
  gsize n = g_bytes_get_size (self->cookie_echo);
  packet_start (self, &p, self->peer_tag);
  memcpy (packet_add (&p, CH_COOKIE_ECHO, 0, n), g_bytes_get_data (self->cookie_echo, NULL), n);
  return packet_send (self, &p);
}

static gboolean
on_t1 (gpointer data)
{
  VgSctp *self = data;
  self->t1 = 0;
  guint next = MIN (self->t1_ms * 2, self->opt.max_backoff_ms);
  if (self->state == ST_COOKIE_WAIT) {
    t1_start (self, next);
    send_init (self);
  } else if (self->state == ST_COOKIE_ECHOED) {
    t1_start (self, next);
    send_cookie_echo (self);
  }
  return G_SOURCE_REMOVE;
}

static gboolean
established (VgSctp *self)
{
  g_clear_handle_id (&self->t1, g_source_remove);
  g_clear_pointer (&self->cookie_echo, g_bytes_unref);
  self->state = ST_ESTABLISHED;
  callback_enter (self);
  if (self->cb.state)
    self->cb.state (TRUE, self->data);
  return callback_leave (self);
}

static gboolean
ended (VgSctp *self)
{
  if (self->state == ST_ENDED)
    return TRUE;
  self->state = ST_ENDED;
  g_clear_handle_id (&self->t1, g_source_remove);
  g_clear_handle_id (&self->t3, g_source_remove);
  g_clear_handle_id (&self->sack_timer, g_source_remove);
  callback_enter (self);
  if (self->cb.state)
    self->cb.state (FALSE, self->data);
  return callback_leave (self);
}

/* the far end's half of the association: its tag, its first TSN and its window */
static void
set_peer (VgSctp *self, guint32 tag, guint32 tsn, guint32 rwnd)
{
  self->peer_tag = tag;
  self->cum_tsn = tsn - 1;
  self->peer_rwnd = rwnd;
}

/* INIT: answered in every state but ENDED (a late or repeated one gets the same INIT ACK) */
static gboolean
handle_init (VgSctp *self, const guint8 *v, gsize len)
{
  if (len < 16 || self->state == ST_ENDED)
    return TRUE;
  guint32 tag = rd32 (v), rwnd = rd32 (v + 4), tsn = rd32 (v + 12);
  if (!tag || !rd16 (v + 8) || !rd16 (v + 10))
    return TRUE;
  if (self->state == ST_ESTABLISHED && tag != self->peer_tag)
    g_message ("[call] signaling SCTP: the far end started a new association; this one goes on");
  return send_init_ack (self, tag, tsn, rwnd);
}

static gboolean
handle_init_ack (VgSctp *self, const guint8 *v, gsize len)
{
  if (self->state != ST_COOKIE_WAIT || len < 16)
    return TRUE;
  guint32 tag = rd32 (v), rwnd = rd32 (v + 4), tsn = rd32 (v + 12);
  const guint8 *cookie = NULL;
  gsize cookie_len = 0;
  for (gsize off = 16; off + 4 <= len;) {
    guint16 type = rd16 (v + off), plen = rd16 (v + off + 2);
    if (plen < 4 || off + plen > len)
      break;
    if (type == PARAM_STATE_COOKIE) {
      cookie = v + off + 4;
      cookie_len = plen - 4;
    }
    off += (plen + 3) & ~3u;
  }
  if (!tag || !cookie)
    return TRUE;
  set_peer (self, tag, tsn, rwnd);
  g_clear_pointer (&self->cookie_echo, g_bytes_unref);
  self->cookie_echo = g_bytes_new (cookie, cookie_len);
  self->state = ST_COOKIE_ECHOED;
  t1_start (self, self->opt.t1_cookie_ms);
  return send_cookie_echo (self);
}

/* COOKIE ECHO: one of our cookies brings the association up (or, up already, gets its COOKIE ACK again) */
static gboolean
handle_cookie_echo (VgSctp *self, guint32 vtag, const guint8 *v, gsize len)
{
  if (len != COOKIE_SIZE || memcmp (v, COOKIE_MAGIC, 8) || rd32 (v + 8) != self->my_tag || vtag != self->my_tag
      || memcmp (v + 24, self->nonce, 8) || self->state == ST_ENDED)
    return TRUE;
  guint32 peer_tag = rd32 (v + 12), peer_tsn = rd32 (v + 16), peer_rwnd = rd32 (v + 20);
  if (self->state == ST_ESTABLISHED && peer_tag != self->peer_tag)
    return TRUE;                          /* a restarted far end: not supported, the old association goes on */
  gboolean was_up = self->state == ST_ESTABLISHED;
  if (self->state != ST_COOKIE_ECHOED || self->peer_tag != peer_tag)
    if (!was_up)
      set_peer (self, peer_tag, peer_tsn, peer_rwnd);
  Packet p;
  packet_start (self, &p, self->peer_tag);
  packet_add (&p, CH_COOKIE_ACK, 0, 0);
  if (!packet_send (self, &p))
    return FALSE;
  return was_up ? TRUE : established (self);
}

static gboolean
handle_cookie_ack (VgSctp *self)
{
  if (self->state != ST_COOKIE_ECHOED)
    return TRUE;
  return established (self);
}

/* ---- receiving data ---- */

static gboolean
deliver (VgSctp *self, guint16 stream, guint32 ppid, const guint8 *data, gsize len)
{
  callback_enter (self);
  self->cb.message (stream, ppid, data, len, self->data);
  return callback_leave (self);
}

/* the chunk right after cum_tsn: into the message being put together, which goes up once it is whole */
static gboolean
take_in_order (VgSctp *self, InChunk *c)
{
  gsize n = 0;
  const guint8 *d = g_bytes_get_data (c->data, &n);
  if (c->flags & DATA_B) {
    if (self->reassembling)
      g_message ("[call] signaling SCTP: a message's start without the end of the one before");
    g_byte_array_set_size (self->reassembly, 0);
    self->reassembling = TRUE;
  }
  if (!self->reassembling)
    return TRUE;                          /* a middle or an end without a start: dropped */
  if (c->flags & DATA_B && c->flags & DATA_E) {
    self->reassembling = FALSE;
    return deliver (self, c->stream, c->ppid, d, n);
  }
  g_byte_array_append (self->reassembly, d, n);
  if (!(c->flags & DATA_E))
    return TRUE;
  self->reassembling = FALSE;
  g_autoptr (GBytes) whole = g_byte_array_free_to_bytes (g_steal_pointer (&self->reassembly));
  self->reassembly = g_byte_array_new ();
  gsize wlen = 0;
  const guint8 *w = g_bytes_get_data (whole, &wlen);
  return deliver (self, c->stream, c->ppid, w, wlen);
}

static gboolean
handle_data (VgSctp *self, guint8 flags, const guint8 *v, gsize len)
{
  if (self->state != ST_ESTABLISHED || len < 12)
    return TRUE;
  guint32 tsn = rd32 (v);
  self->packets_unacked++;
  if (tsn_le (tsn, self->cum_tsn) || g_tree_lookup (self->ooo, GUINT_TO_POINTER (tsn))) {
    if (self->n_dups < MAX_DUPS)
      self->dups[self->n_dups++] = tsn;
    self->sack_now = TRUE;
    return TRUE;
  }
  if (len - 12 + self->ooo_bytes > MAX_BUFFERED)
    return TRUE;                          /* over our window: the far end sends it again */
  InChunk *c = g_new0 (InChunk, 1);
  c->tsn = tsn;
  c->stream = rd16 (v + 4);
  c->ppid = rd32 (v + 8);
  c->flags = flags;
  c->data = g_bytes_new (v + 12, len - 12);
  if (tsn != self->cum_tsn + 1)
    self->sack_now = TRUE;                /* a gap: say so at once */
  g_tree_insert (self->ooo, GUINT_TO_POINTER (tsn), c);
  self->ooo_bytes += len - 12;
  for (;;) {
    InChunk *next = g_tree_lookup (self->ooo, GUINT_TO_POINTER (self->cum_tsn + 1));
    if (!next)
      break;
    g_tree_steal (self->ooo, GUINT_TO_POINTER (next->tsn));
    self->ooo_bytes -= g_bytes_get_size (next->data);
    self->cum_tsn = next->tsn;
    gboolean alive = take_in_order (self, next);
    in_chunk_free (next);
    if (!alive)
      return FALSE;
  }
  return TRUE;
}

typedef struct {
  guint32 cum;
  guint16 gaps[MAX_GAPS][2];
  guint   n;
  guint32 run_start, run_end;
  gboolean in_run;
} GapWalk;

static gboolean
gap_walk (gpointer key, gpointer value, gpointer data)
{
  GapWalk *g = data;
  guint32 tsn = GPOINTER_TO_UINT (key);
  if (g->in_run && tsn == g->run_end + 1) {
    g->run_end = tsn;
    return FALSE;
  }
  if (g->in_run) {
    g->gaps[g->n][0] = (guint16) (g->run_start - g->cum);
    g->gaps[g->n][1] = (guint16) (g->run_end - g->cum);
    if (++g->n == MAX_GAPS)
      return TRUE;
  }
  g->in_run = TRUE;
  g->run_start = g->run_end = tsn;
  return FALSE;
}

static void
add_sack (VgSctp *self, Packet *p)
{
  GapWalk g = { .cum = self->cum_tsn };
  g_tree_foreach (self->ooo, gap_walk, &g);
  if (g.in_run && g.n < MAX_GAPS) {
    g.gaps[g.n][0] = (guint16) (g.run_start - g.cum);
    g.gaps[g.n][1] = (guint16) (g.run_end - g.cum);
    g.n++;
  }
  guint8 *v = packet_add (p, CH_SACK, 0, 12 + 4 * g.n + 4 * self->n_dups);
  wr32 (v, self->cum_tsn);
  wr32 (v + 4, (guint32) (MY_RWND > self->ooo_bytes ? MY_RWND - self->ooo_bytes : 0));
  wr16 (v + 8, (guint16) g.n);
  wr16 (v + 10, (guint16) self->n_dups);
  for (guint i = 0; i < g.n; i++) {
    wr16 (v + 12 + 4 * i, g.gaps[i][0]);
    wr16 (v + 14 + 4 * i, g.gaps[i][1]);
  }
  for (guint i = 0; i < self->n_dups; i++)
    wr32 (v + 12 + 4 * g.n + 4 * i, self->dups[i]);
  self->n_dups = 0;
  self->packets_unacked = 0;
  self->sack_now = FALSE;
  g_clear_handle_id (&self->sack_timer, g_source_remove);
}

static gboolean
on_sack_timer (gpointer data)
{
  VgSctp *self = data;
  self->sack_timer = 0;
  self->sack_now = TRUE;
  callback_enter (self);
  flush (self);
  callback_leave (self);
  return G_SOURCE_REMOVE;
}

/* ---- sending data ---- */

static void
rtt_sample (VgSctp *self, gint64 sent_at)
{
  double r = (g_get_monotonic_time () - sent_at) / 1000.0;
  if (!self->have_rtt) {
    self->srtt = r;
    self->rttvar = r / 2;
    self->have_rtt = TRUE;
  } else {
    self->rttvar = 0.75 * self->rttvar + 0.25 * (self->srtt > r ? self->srtt - r : r - self->srtt);
    self->srtt = 0.875 * self->srtt + 0.125 * r;
  }
  self->rto_ms = (guint) CLAMP (self->srtt + 4 * self->rttvar, RTO_MIN_MS, RTO_MAX_MS);
}

static gboolean
handle_sack (VgSctp *self, const guint8 *v, gsize len)
{
  if (self->state != ST_ESTABLISHED || len < 12)
    return TRUE;
  guint32 cum = rd32 (v), rwnd = rd32 (v + 4);
  guint n_gaps = rd16 (v + 8);
  if (12 + 4 * (gsize) n_gaps > len)
    return TRUE;
  if (tsn_lt (cum, self->last_cum_acked))
    return TRUE;                          /* an old one, overtaken */
  gboolean advanced = cum != self->last_cum_acked;
  self->last_cum_acked = cum;
  while (self->outstanding.length) {
    OutChunk *c = g_queue_peek_head (&self->outstanding);
    if (!tsn_le (c->tsn, cum))
      break;
    g_queue_pop_head (&self->outstanding);
    if (c->sends == 1 && !c->acked)
      rtt_sample (self, c->sent_at);
    if (!c->acked)
      self->in_flight -= g_bytes_get_size (c->data);
    out_chunk_free (c);
  }
  guint32 highest = cum;
  for (GList *l = self->outstanding.head; l; l = l->next) {
    OutChunk *c = l->data;
    gboolean acked = FALSE;
    for (guint i = 0; i < n_gaps && !acked; i++) {
      guint32 start = cum + rd16 (v + 12 + 4 * i), end = cum + rd16 (v + 14 + 4 * i);
      acked = tsn_le (start, c->tsn) && tsn_le (c->tsn, end);
    }
    if (acked && !c->acked)
      self->in_flight -= g_bytes_get_size (c->data);
    else if (!acked && c->acked)
      self->in_flight += g_bytes_get_size (c->data);
    c->acked = acked;
    if (acked)
      highest = c->tsn;
  }
  /* fast retransmission: a chunk below a reported one, missed in three SACKs, goes again once */
  for (GList *l = self->outstanding.head; l; l = l->next) {
    OutChunk *c = l->data;
    if (!tsn_lt (c->tsn, highest))
      break;
    if (!c->acked && ++c->missed == 3 && c->sends == 1)
      c->resend = TRUE;
  }
  self->peer_rwnd = rwnd > self->in_flight ? rwnd - (guint32) self->in_flight : 0;
  if (!self->outstanding.length)
    g_clear_handle_id (&self->t3, g_source_remove);
  else if (advanced)
    t3_restart (self);
  return TRUE;
}

static gboolean
on_t3 (gpointer data)
{
  VgSctp *self = data;
  self->t3 = 0;
  self->rto_ms = MIN (self->rto_ms * 2, RTO_MAX_MS);
  for (GList *l = self->outstanding.head; l; l = l->next) {
    OutChunk *c = l->data;
    if (!c->acked)
      c->resend = TRUE;
  }
  callback_enter (self);
  if (flush (self) && !self->t3)
    t3_restart (self);
  callback_leave (self);
  return G_SOURCE_REMOVE;
}

/* the next chunk of the first queued message, at most `room` bytes of its data */
static OutChunk *
next_chunk (VgSctp *self, gsize room)
{
  OutMessage *m = g_queue_peek_head (&self->messages);
  gsize total = g_bytes_get_size (m->data), n = MIN (total - self->send_offset, room);
  OutChunk *c = g_new0 (OutChunk, 1);
  c->tsn = self->next_tsn++;
  c->stream = m->stream;
  c->ppid = m->ppid;
  c->ssn = (guint16) GPOINTER_TO_UINT (g_hash_table_lookup (self->ssn, GUINT_TO_POINTER (m->stream)));
  c->flags = (self->send_offset == 0 ? DATA_B : 0) | (self->send_offset + n == total ? DATA_E : 0);
  c->data = g_bytes_new_from_bytes (m->data, self->send_offset, n);
  self->send_offset += n;
  if (self->send_offset == total) {
    g_hash_table_insert (self->ssn, GUINT_TO_POINTER (m->stream), GUINT_TO_POINTER ((guint) c->ssn + 1));
    out_message_free (g_queue_pop_head (&self->messages));
    self->send_offset = 0;
  }
  return c;
}

static void
add_data (Packet *p, OutChunk *c)
{
  gsize n = g_bytes_get_size (c->data);
  guint8 *v = packet_add (p, CH_DATA, c->flags, 12 + n);
  wr32 (v, c->tsn);
  wr16 (v + 4, c->stream);
  wr16 (v + 6, c->ssn);
  wr32 (v + 8, c->ppid);
  memcpy (v + 12, g_bytes_get_data (c->data, NULL), n);
}

static gboolean
window_open (VgSctp *self)
{
  return self->in_flight < MAX_IN_FLIGHT && (self->in_flight == 0 || self->in_flight < self->peer_rwnd);
}

/* everything that is due, packed into packets: a SACK, the chunks to send again, then new ones as the window
 * allows */
static gboolean
flush (VgSctp *self)
{
  g_clear_handle_id (&self->flush_idle, g_source_remove);
  if (self->state != ST_ESTABLISHED)
    return TRUE;
  gsize max_data = self->opt.mtu - COMMON_HEADER - DATA_HEADER;
  gboolean want_sack = self->sack_now || self->packets_unacked >= 2;
  for (;;) {
    Packet p;
    gboolean any = FALSE, resend_left = FALSE;
    packet_start (self, &p, self->peer_tag);
    if (want_sack) {
      add_sack (self, &p);
      want_sack = FALSE;
      any = TRUE;
    }
    for (GList *l = self->outstanding.head; l; l = l->next) {
      OutChunk *c = l->data;
      if (!c->resend)
        continue;
      if (packet_room (&p) < DATA_HEADER + g_bytes_get_size (c->data)) {
        resend_left = TRUE;
        break;
      }
      add_data (&p, c);
      c->resend = FALSE;
      c->missed = 0;
      c->sends++;
      c->sent_at = g_get_monotonic_time ();
      any = TRUE;
    }
    while (!resend_left && self->messages.length && window_open (self)) {
      gsize room = MIN (packet_room (&p) > DATA_HEADER ? packet_room (&p) - DATA_HEADER : 0, max_data) & ~(gsize) 3;
      OutMessage *m = g_queue_peek_head (&self->messages);
      gsize left = g_bytes_get_size (m->data) - self->send_offset;
      if (room < MIN (left, (gsize) 256))
        break;                            /* the rest goes in the next packet */
      OutChunk *c = next_chunk (self, room);
      c->sends = 1;
      c->sent_at = g_get_monotonic_time ();
      g_queue_push_tail (&self->outstanding, c);
      self->in_flight += g_bytes_get_size (c->data);
      add_data (&p, c);
      any = TRUE;
    }
    if (!any) {
      g_free (p.buf);
      break;
    }
    if (!packet_send (self, &p))
      return FALSE;
  }
  if (self->packets_unacked && !self->sack_timer)
    self->sack_timer = g_timeout_add (SACK_DELAY_MS, on_sack_timer, self);
  if (self->outstanding.length && !self->t3)
    t3_restart (self);
  return TRUE;
}

static gboolean
on_flush_idle (gpointer data)
{
  VgSctp *self = data;
  self->flush_idle = 0;
  callback_enter (self);
  flush (self);
  callback_leave (self);
  return G_SOURCE_REMOVE;
}

/* ---- the far end's packets ---- */

static gboolean
handle_heartbeat (VgSctp *self, const guint8 *v, gsize len)
{
  if (self->state != ST_ESTABLISHED && self->state != ST_COOKIE_ECHOED)
    return TRUE;
  Packet p;
  packet_start (self, &p, self->peer_tag);
  memcpy (packet_add (&p, CH_HEARTBEAT_ACK, 0, len), v, len);
  return packet_send (self, &p);
}

static gboolean
handle_shutdown (VgSctp *self, guint8 type)
{
  if (self->state != ST_ESTABLISHED)
    return TRUE;
  Packet p;
  packet_start (self, &p, self->peer_tag);
  if (type == CH_SHUTDOWN) {
    packet_add (&p, CH_SHUTDOWN_ACK, 0, 0);
  } else {
    packet_add (&p, CH_SHUTDOWN_COMPLETE, 0, 0);
  }
  if (!packet_send (self, &p))
    return FALSE;
  g_message ("[call] signaling SCTP: the far end shut the association down");
  return ended (self);
}

static gboolean
process (VgSctp *self, const guint8 *packet, gsize len)
{
  if (len < COMMON_HEADER + 4)
    return TRUE;
  guint32 stored = packet[8] | (guint32) packet[9] << 8 | (guint32) packet[10] << 16 | (guint32) packet[11] << 24;
  g_autofree guint8 *copy = g_memdup2 (packet, len);
  memset (copy + 8, 0, 4);
  if (vg_sctp_crc32c (copy, len) != stored)
    return TRUE;
  guint32 vtag = rd32 (packet + 4);
  gboolean had_data = FALSE;
  for (gsize off = COMMON_HEADER; off + 4 <= len;) {
    guint8 type = packet[off], flags = packet[off + 1];
    guint16 clen = rd16 (packet + off + 2);
    if (clen < 4 || off + clen > len)
      break;
    const guint8 *v = packet + off + 4;
    gsize vlen = clen - 4;
    off += (clen + 3) & ~3u;
    gboolean ok = TRUE;
    if (type == CH_INIT) {
      if (vtag != 0 || off < len)
        return TRUE;                      /* an INIT goes alone, with tag 0 */
      return handle_init (self, v, vlen);
    }
    if (type == CH_ABORT || type == CH_SHUTDOWN_COMPLETE) {
      gboolean mine = flags & 1 ? vtag == self->peer_tag && self->peer_tag : vtag == self->my_tag;
      if (!mine)
        return TRUE;
      if (type == CH_ABORT)
        g_message ("[call] signaling SCTP: the far end aborted the association");
      return ended (self);
    }
    if (vtag != self->my_tag)
      return TRUE;
    switch (type) {
    case CH_DATA:
      had_data = TRUE;
      ok = handle_data (self, flags, v, vlen);
      break;
    case CH_INIT_ACK:
      ok = handle_init_ack (self, v, vlen);
      break;
    case CH_SACK:
      ok = handle_sack (self, v, vlen);
      break;
    case CH_HEARTBEAT:
      ok = handle_heartbeat (self, v, vlen);
      break;
    case CH_HEARTBEAT_ACK:
    case CH_ERROR:
      break;
    case CH_SHUTDOWN:
    case CH_SHUTDOWN_ACK:
      ok = handle_shutdown (self, type);
      break;
    case CH_COOKIE_ECHO:
      ok = handle_cookie_echo (self, vtag, v, vlen);
      break;
    case CH_COOKIE_ACK:
      ok = handle_cookie_ack (self);
      break;
    default:
      /* an unknown chunk: the top bit of its type says whether the rest of the packet is read */
      if (!(type & 0x80))
        off = len;
      break;
    }
    if (!ok)
      return FALSE;
  }
  if (had_data && !self->sack_now && self->packets_unacked < 2 && !self->sack_timer
      && self->state == ST_ESTABLISHED)
    self->sack_timer = g_timeout_add (SACK_DELAY_MS, on_sack_timer, self);
  return flush (self);
}

void
vg_sctp_receive (VgSctp *self, const guint8 *packet, gsize len)
{
  callback_enter (self);
  process (self, packet, len);
  callback_leave (self);
}

/* ---- the object ---- */

static gboolean
on_t1_guarded (gpointer data)
{
  VgSctp *self = data;
  callback_enter (self);
  on_t1 (self);
  callback_leave (self);
  return G_SOURCE_REMOVE;
}

VgSctp *
vg_sctp_new (const VgSctpOptions *options, const VgSctpCallbacks *callbacks, gpointer data)
{
  VgSctp *self = g_new0 (VgSctp, 1);
  if (options)
    self->opt = *options;
  if (!self->opt.port)
    self->opt.port = 5000;
  if (!self->opt.mtu)
    self->opt.mtu = 1191;
  if (!self->opt.t1_init_ms)
    self->opt.t1_init_ms = 400;
  if (!self->opt.t1_cookie_ms)
    self->opt.t1_cookie_ms = 400;
  if (!self->opt.max_backoff_ms)
    self->opt.max_backoff_ms = 750;
  self->cb = *callbacks;
  self->data = data;
  self->rand = self->opt.seed ? g_rand_new_with_seed (self->opt.seed) : g_rand_new ();
  do
    self->my_tag = g_rand_int (self->rand);
  while (!self->my_tag);
  self->my_initial_tsn = self->next_tsn = g_rand_int (self->rand);
  self->last_cum_acked = self->my_initial_tsn - 1;
  for (int i = 0; i < 8; i++)
    self->nonce[i] = (guint8) g_rand_int_range (self->rand, 0, 256);
  self->peer_rwnd = MY_RWND;
  self->ssn = g_hash_table_new (NULL, NULL);
  self->ooo = g_tree_new_full (tsn_cmp, NULL, NULL, in_chunk_free);
  self->reassembly = g_byte_array_new ();
  self->rto_ms = RTO_INITIAL_MS;
  return self;
}

void
vg_sctp_free (VgSctp *self)
{
  if (!self)
    return;
  if (self->busy) {
    self->freed = TRUE;
    return;
  }
  g_clear_handle_id (&self->t1, g_source_remove);
  g_clear_handle_id (&self->t3, g_source_remove);
  g_clear_handle_id (&self->sack_timer, g_source_remove);
  g_clear_handle_id (&self->flush_idle, g_source_remove);
  g_queue_clear_full (&self->messages, out_message_free);
  g_queue_clear_full (&self->outstanding, out_chunk_free);
  g_hash_table_unref (self->ssn);
  g_tree_unref (self->ooo);
  g_byte_array_unref (self->reassembly);
  g_clear_pointer (&self->cookie_echo, g_bytes_unref);
  g_rand_free (self->rand);
  g_free (self);
}

void
vg_sctp_connect (VgSctp *self)
{
  if (self->state != ST_CLOSED)
    return;
  self->state = ST_COOKIE_WAIT;
  callback_enter (self);
  t1_start (self, self->opt.t1_init_ms);
  send_init (self);
  callback_leave (self);
}

void
vg_sctp_send (VgSctp *self, guint16 stream, guint32 ppid, const guint8 *message, gsize len)
{
  if (self->state == ST_ENDED || !len)
    return;
  OutMessage *m = g_new0 (OutMessage, 1);
  m->stream = stream;
  m->ppid = ppid;
  m->data = g_bytes_new (message, len);
  g_queue_push_tail (&self->messages, m);
  if (self->state == ST_ESTABLISHED && !self->flush_idle)
    self->flush_idle = g_idle_add (on_flush_idle, self);
}

gboolean
vg_sctp_is_up (VgSctp *self)
{
  return self && self->state == ST_ESTABLISHED;
}

guint
vg_sctp_unacked (VgSctp *self)
{
  return self->messages.length + self->outstanding.length;
}
