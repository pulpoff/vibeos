/* VgCallSignaling: a call's signaling channel of protocol 11.0.0 (vg-call-signaling.h). */
#include "vg-call-signaling.h"
#include "vg-call-crypt.h"
#include "vg-sctp.h"

#include <string.h>

#define PPID_BINARY        53
#define FAST_HEADER        20
#define FAST_MAX_POSITION  64
#define GUNZIP_LIMIT       (2 * 1024 * 1024)

struct _VgCallSignaling {
  VgCallSignalingCallbacks cb;
  gpointer     user;
  gboolean     outgoing;
  VgCallCrypt *crypt;
  VgSctp      *sctp;
  gboolean     up;

  /* the fast path */
  gboolean     fast_path;
  gboolean     peer_sends_fast_path;
  guint32      next_send_position;
  GPtrArray   *sent_without_envelope;    /* GBytes envelopes, the callee's, until the caller's first one comes */
  gboolean     broken;                   /* the positions no longer line up: SCTP alone from here on */
  guint32      next_position;
  guint64      sctp_messages;
  GHashTable  *held;                     /* position -> GBytes, envelopes ahead of the next position */
  GHashTable  *from_envelopes;           /* position -> GBytes, delivered from an envelope, its SCTP copy to come */

  guint        undecryptable;
};

/* ---- the envelope ---- */

GBytes *
vg_call_fast_path_encode (guint32 position, const guint8 *message, gsize len)
{
  guint8 *p = g_malloc0 (FAST_HEADER + len);
  memcpy (p + 4, "TGFP", 4);
  memcpy (p + 8, "TGFP", 4);           /* 0x54474650, big-endian */
  p[12] = 0xff;
  p[13] = 1;
  p[16] = position >> 24;
  p[17] = position >> 16;
  p[18] = position >> 8;
  p[19] = position;
  if (len)
    memcpy (p + FAST_HEADER, message, len);
  return g_bytes_new_take (p, FAST_HEADER + len);
}

gboolean
vg_call_fast_path_decode (const guint8 *p, gsize len, guint32 *position, const guint8 **message, gsize *message_len)
{
  static const guint8 zero[4];
  if (len < FAST_HEADER || memcmp (p, zero, 4) || memcmp (p + 4, "TGFP", 4) || p[12] != 0xff || p[13] != 1 || p[14]
      || p[15])
    return FALSE;
  *position = (guint32) p[16] << 24 | (guint32) p[17] << 16 | (guint32) p[18] << 8 | p[19];
  *message = p + FAST_HEADER;
  *message_len = len - FAST_HEADER;
  return TRUE;
}

/* ---- messages in ---- */

static const char *
message_type (JsonObject *o)
{
  const char *t = o && json_object_has_member (o, "@type") ? json_object_get_string_member_with_default (o, "@type", NULL)
                                                         : NULL;
  return t ? t : "?";
}

/* one SCTP message (or envelope) from the far end: decrypted, unzipped, parsed and handed up */
static void
handle (VgCallSignaling *self, GBytes *packet)
{
  gsize n = 0;
  const guint8 *d = g_bytes_get_data (packet, &n);
  g_autoptr (GBytes) plain = vg_call_crypt_decrypt (self->crypt, d, n);
  if (!plain) {
    if (self->undecryptable++ < 5)
      g_message ("[call] signaling: a message that does not decrypt (%" G_GSIZE_FORMAT " bytes), or one seen already", n);
    return;
  }
  gsize pn = 0;
  const guint8 *p = g_bytes_get_data (plain, &pn);
  g_autoptr (GBytes) json = vg_call_is_gzip (p, pn) ? vg_call_gunzip (p, pn, GUNZIP_LIMIT) : g_bytes_ref (plain);
  if (!json) {
    g_message ("[call] signaling: a message that does not unzip");
    return;
  }
  gsize jn = 0;
  const char *j = g_bytes_get_data (json, &jn);
  g_autoptr (JsonParser) parser = json_parser_new ();
  if (!json_parser_load_from_data (parser, j, (gssize) jn, NULL) || !JSON_NODE_HOLDS_OBJECT (json_parser_get_root (parser))) {
    g_message ("[call] signaling: a message that is not a JSON object");
    return;
  }
  JsonObject *o = json_node_get_object (json_parser_get_root (parser));
  g_debug ("[call] signaling: in %s", message_type (o));
  self->cb.message (o, self->user);
}

static void
deliver_held (VgCallSignaling *self, GPtrArray *out)
{
  for (;;) {
    GBytes *m = g_hash_table_lookup (self->held, GUINT_TO_POINTER (self->next_position));
    if (!m)
      break;
    g_ptr_array_add (out, g_bytes_ref (m));
    g_hash_table_steal (self->held, GUINT_TO_POINTER (self->next_position));
    g_hash_table_insert (self->from_envelopes, GUINT_TO_POINTER (self->next_position), m);
    self->next_position++;
  }
}

static void
handle_all (VgCallSignaling *self, GPtrArray *out)
{
  for (guint i = 0; i < out->len; i++)
    handle (self, out->pdata[i]);
  g_ptr_array_unref (out);
}

static void
on_envelope (VgCallSignaling *self, guint32 position, GBytes *message)
{
  GPtrArray *out = g_ptr_array_new_with_free_func ((GDestroyNotify) g_bytes_unref);
  if (!self->broken && position < FAST_MAX_POSITION && position >= self->next_position) {
    if (!g_hash_table_contains (self->held, GUINT_TO_POINTER (position)))   /* a repeat keeps the first copy */
      g_hash_table_insert (self->held, GUINT_TO_POINTER (position), g_bytes_ref (message));
    deliver_held (self, out);
  }
  handle_all (self, out);
}

static void
on_sctp_message (VgCallSignaling *self, GBytes *message)
{
  GPtrArray *out = g_ptr_array_new_with_free_func ((GDestroyNotify) g_bytes_unref);
  if (!self->fast_path || self->broken) {
    g_ptr_array_add (out, g_bytes_ref (message));
    handle_all (self, out);
    return;
  }
  /* SCTP's j-th message is the one at position j: one an envelope brought already is dropped */
  guint64 position = self->sctp_messages++;
  if (position < self->next_position) {
    GBytes *sent = g_hash_table_lookup (self->from_envelopes, GUINT_TO_POINTER ((guint) position));
    if (sent && g_bytes_equal (sent, message)) {
      g_hash_table_remove (self->from_envelopes, GUINT_TO_POINTER ((guint) position));
      handle_all (self, out);
      return;
    }
  }
  if (position != self->next_position) {
    g_message ("[call] signaling: an SCTP message does not match the fast path's at its position: SCTP alone now");
    self->broken = TRUE;
    g_hash_table_remove_all (self->held);
    g_hash_table_remove_all (self->from_envelopes);
    g_ptr_array_add (out, g_bytes_ref (message));
    handle_all (self, out);
    return;
  }
  g_ptr_array_add (out, g_bytes_ref (message));
  self->next_position++;
  deliver_held (self, out);
  handle_all (self, out);
}

/* ---- the SCTP's callbacks ---- */

static void
emit (VgCallSignaling *self, const guint8 *data, gsize len)
{
  g_autoptr (GBytes) b = g_bytes_new (data, len);
  self->cb.emit (b, self->user);
}

static void
on_output (const guint8 *packet, gsize len, gpointer data)
{
  emit (data, packet, len);
}

static void
on_message (guint16 stream, guint32 ppid, const guint8 *message, gsize len, gpointer data)
{
  VgCallSignaling *self = data;
  if (stream != 0 || ppid != PPID_BINARY)
    return;
  g_autoptr (GBytes) m = g_bytes_new (message, len);
  on_sctp_message (self, m);
}

static void
on_state (gboolean up, gpointer data)
{
  VgCallSignaling *self = data;
  self->up = up;
  if (up) {
    g_message ("[call] signaling: the association is up");
    g_ptr_array_set_size (self->sent_without_envelope, 0);
  } else {
    g_message ("[call] signaling: the association has ended");
  }
}

/* ---- the object ---- */

void
vg_call_signaling_options_from (VgCallSignalingOptions *o, JsonObject *custom)
{
  memset (o, 0, sizeof *o);
  if (!custom)
    return;
  JsonNode *fp = json_object_get_member (custom, "network_sctp_fast_path");
  o->fast_path = fp && JSON_NODE_HOLDS_VALUE (fp) && json_node_get_value_type (fp) == G_TYPE_BOOLEAN
                 && json_node_get_boolean (fp);
  const char *timers[] = { "network_sctp_t1_init_ms", "network_sctp_t1_cookie_ms", "network_sctp_max_backoff_ms" };
  guint *into[] = { &o->t1_init_ms, &o->t1_cookie_ms, &o->max_backoff_ms };
  for (guint i = 0; i < G_N_ELEMENTS (timers); i++) {
    JsonNode *n = json_object_get_member (custom, timers[i]);
    if (n && JSON_NODE_HOLDS_VALUE (n)) {
      gint64 v = json_node_get_value_type (n) == G_TYPE_INT64 ? json_node_get_int (n)
                 : json_node_get_value_type (n) == G_TYPE_DOUBLE ? (gint64) json_node_get_double (n) : 0;
      if (v > 0 && v <= 60000)              /* SignalingSctpConnection: anything else keeps the default */
        *into[i] = (guint) v;
    }
  }
}

VgCallSignaling *
vg_call_signaling_new (const guint8 *key, gboolean outgoing, const VgCallSignalingOptions *options,
                       const VgCallSignalingCallbacks *callbacks, gpointer user)
{
  VgCallSignaling *self = g_new0 (VgCallSignaling, 1);
  VgCallSignalingOptions none = { 0 };
  if (!options)
    options = &none;
  self->cb = *callbacks;
  self->user = user;
  self->outgoing = outgoing;
  self->crypt = vg_call_crypt_new (key, outgoing);
  self->fast_path = options->fast_path;
  self->sent_without_envelope = g_ptr_array_new_with_free_func ((GDestroyNotify) g_bytes_unref);
  self->held = g_hash_table_new_full (NULL, NULL, NULL, (GDestroyNotify) g_bytes_unref);
  self->from_envelopes = g_hash_table_new_full (NULL, NULL, NULL, (GDestroyNotify) g_bytes_unref);
  VgSctpOptions so = { .t1_init_ms = options->t1_init_ms, .t1_cookie_ms = options->t1_cookie_ms,
                       .max_backoff_ms = options->max_backoff_ms, .seed = options->seed };
  VgSctpCallbacks scb = { on_output, on_message, on_state };
  self->sctp = vg_sctp_new (&so, &scb, self);
  g_message ("[call] signaling: %s, fast path %s", outgoing ? "caller" : "callee", self->fast_path ? "on" : "off");
  if (outgoing)
    vg_sctp_connect (self->sctp);
  return self;
}

void
vg_call_signaling_free (VgCallSignaling *self)
{
  if (!self)
    return;
  g_clear_pointer (&self->sctp, vg_sctp_free);
  vg_call_crypt_free (self->crypt);
  g_ptr_array_unref (self->sent_without_envelope);
  g_hash_table_unref (self->held);
  g_hash_table_unref (self->from_envelopes);
  g_free (self);
}

void
vg_call_signaling_receive (VgCallSignaling *self, const guint8 *data, gsize len)
{
  guint32 position;
  const guint8 *message;
  gsize message_len;
  if (self->fast_path && vg_call_fast_path_decode (data, len, &position, &message, &message_len)) {
    if (!self->peer_sends_fast_path) {
      self->peer_sends_fast_path = TRUE;
      g_message ("[call] signaling: the far end sends on the fast path");
      if (!self->up)
        for (guint i = 0; i < self->sent_without_envelope->len; i++) {
          gsize n = 0;
          const guint8 *e = g_bytes_get_data (self->sent_without_envelope->pdata[i], &n);
          emit (self, e, n);
        }
      g_ptr_array_set_size (self->sent_without_envelope, 0);
    }
    g_autoptr (GBytes) m = g_bytes_new (message, message_len);
    on_envelope (self, position, m);
    return;
  }
  vg_sctp_receive (self->sctp, data, len);
}

void
vg_call_signaling_send (VgCallSignaling *self, JsonObject *message)
{
  g_autoptr (JsonNode) node = json_node_new (JSON_NODE_OBJECT);
  json_node_set_object (node, message);
  g_autofree char *text = json_to_string (node, FALSE);
  g_autoptr (GBytes) zipped = vg_call_gzip ((const guint8 *) text, strlen (text));
  if (!zipped) {
    g_message ("[call] signaling: a message could not be zipped");   /* not sent: an empty one would be dropped */
    return;
  }
  g_autoptr (GBytes) packet = vg_call_crypt_encrypt (self->crypt, g_bytes_get_data (zipped, NULL),
                                                     g_bytes_get_size (zipped));
  if (!packet)
    return;
  gsize n = 0;
  const guint8 *p = g_bytes_get_data (packet, &n);
  g_debug ("[call] signaling: out %s (%" G_GSIZE_FORMAT " bytes)", message_type (message), n);
  guint32 position = self->next_send_position++;
  if (self->fast_path && !self->up && position < FAST_MAX_POSITION) {
    g_autoptr (GBytes) envelope = vg_call_fast_path_encode (position, p, n);
    if (self->outgoing || self->peer_sends_fast_path)
      emit (self, g_bytes_get_data (envelope, NULL), g_bytes_get_size (envelope));
    else
      g_ptr_array_add (self->sent_without_envelope, g_bytes_ref (envelope));
  }
  vg_sctp_send (self->sctp, 0, PPID_BINARY, p, n);
}

gboolean
vg_call_signaling_is_up (VgCallSignaling *self)
{
  return self && self->up;
}
