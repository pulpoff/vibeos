/* The calls' signaling (src/call/): the encryption against packets made by Telegram's own code (tgcalls'
 * PrepareAesKeyIv and EncryptedConnection, built apart from VibeGram with a made-up key), the counters' window, the
 * gzip, the fast path's envelopes, and two channels talking over a pipe that loses, reorders and repeats pieces,
 * with the fast path off and on. */
#include "call/vg-call-crypt.h"
#include "call/vg-call-signaling.h"

#include <string.h>

/* key[i] = i * 7 + 3; made by tgcalls' encryption with that key */
static const char *vector_out_1 = "2bbe6cb0cd91fea9579d02f3f598570029f4dd23cbfa787e7b6c96a1b4f6db3f6e03c1c8ef4e7c02ae6c4b8245d03027d7";
static const char *vector_in_1 = "ea84df5258985027626b7515049164c10061532070b58f121fc8bcfdb29cfb8b82cbd5d2da8b708572adbf04b1d621891d";
static const char *vector_out_7 = "f23a9c33e1ffc65507eee9ee98d8cc643d99279aca4629640975ba4d32aa31796851d017e726f5a57e88e713dce8136703ae7e9f016fb69f2338f1ecb2ecf63d3e88a102444854e85d0932d9d68277e4833ac23c2f404e711b1050773ce3bbceaa4a5b0c91c20db68fcb7d40ffd6a9a0404d9be8aeb60db09ae48679155802ad2643fb4066b61550c093cba5031ccf7dccf3bed5fb905342601af34e070f89b25201ef17260a597b3aa804cf2b7546c9e228eac8f9770837890de853ff37057e0744fdc83eadd0f9923e265880d99103c112b284b2745deb8c6a97c0e56597412b841274c03de42cb0b1d576a8ba76cdadabdc953faec9959a923ae78283c4aa3d30f49231d05f8c3372a2548a7f75bf2eb21a02c81c32f45ab4d623e2c0b83addf55cdba110c720937cbd81ff1e3207cd3b969c7445bedec31c6b299ba5a477";
static const char *vector_text = "{\"@type\":\"offer\",\"sdp\":\"v=0\"}";

static guint8 key[VG_CALL_KEY_SIZE];

static GBytes *
unhex (const char *h)
{
  gsize n = strlen (h) / 2;
  guint8 *d = g_malloc (n);
  for (gsize i = 0; i < n; i++)
    d[i] = (guint8) (g_ascii_xdigit_value (h[2 * i]) << 4 | g_ascii_xdigit_value (h[2 * i + 1]));
  return g_bytes_new_take (d, n);
}

static GBytes *
big_payload (void)
{
  guint8 *d = g_malloc (300);
  for (int i = 0; i < 300; i++)
    d[i] = (guint8) (i * 13 + 1);
  return g_bytes_new_take (d, 300);
}

static void
test_vectors (void)
{
  VgCallCrypt *caller = vg_call_crypt_new (key, TRUE), *callee = vg_call_crypt_new (key, FALSE);
  g_autoptr (GBytes) want1 = unhex (vector_out_1), want2 = unhex (vector_in_1), want3 = unhex (vector_out_7);
  g_autoptr (GBytes) got1 = vg_call_crypt_encrypt (caller, (const guint8 *) vector_text, strlen (vector_text));
  g_assert_true (g_bytes_equal (got1, want1));
  g_autoptr (GBytes) got2 = vg_call_crypt_encrypt (callee, (const guint8 *) vector_text, strlen (vector_text));
  g_assert_true (g_bytes_equal (got2, want2));
  g_autoptr (GBytes) big = big_payload ();
  g_autoptr (GBytes) got3 = vg_call_crypt_encrypt_with_counter (caller, 7, g_bytes_get_data (big, NULL), 300);
  g_assert_true (g_bytes_equal (got3, want3));
  /* each side reads the other's */
  g_autoptr (GBytes) plain1 = vg_call_crypt_decrypt (callee, g_bytes_get_data (want1, NULL), g_bytes_get_size (want1));
  g_assert_nonnull (plain1);
  g_assert_cmpmem (g_bytes_get_data (plain1, NULL), g_bytes_get_size (plain1), vector_text, strlen (vector_text));
  g_autoptr (GBytes) plain3 = vg_call_crypt_decrypt (callee, g_bytes_get_data (want3, NULL), g_bytes_get_size (want3));
  g_assert_true (plain3 && g_bytes_equal (plain3, big));
  g_autoptr (GBytes) plain2 = vg_call_crypt_decrypt (caller, g_bytes_get_data (want2, NULL), g_bytes_get_size (want2));
  g_assert_nonnull (plain2);
  /* not its own, not twice, not a changed byte */
  g_assert_null (vg_call_crypt_decrypt (caller, g_bytes_get_data (want1, NULL), g_bytes_get_size (want1)));
  g_assert_null (vg_call_crypt_decrypt (callee, g_bytes_get_data (want1, NULL), g_bytes_get_size (want1)));
  g_autofree guint8 *bad = g_memdup2 (g_bytes_get_data (want3, NULL), g_bytes_get_size (want3));
  bad[40] ^= 1;
  VgCallCrypt *fresh = vg_call_crypt_new (key, FALSE);
  g_assert_null (vg_call_crypt_decrypt (fresh, bad, g_bytes_get_size (want3)));
  g_assert_null (vg_call_crypt_decrypt (fresh, bad, 20));
  vg_call_crypt_free (fresh);
  vg_call_crypt_free (caller);
  vg_call_crypt_free (callee);
}

static void
test_window (void)
{
  VgCallCrypt *tx = vg_call_crypt_new (key, TRUE), *rx = vg_call_crypt_new (key, FALSE);
  GPtrArray *p = g_ptr_array_new_with_free_func ((GDestroyNotify) g_bytes_unref);
  for (guint c = 0; c <= 200; c++)
    g_ptr_array_add (p, vg_call_crypt_encrypt_with_counter (tx, c, (const guint8 *) "x", 1));
#define TRY(c) vg_call_crypt_decrypt (rx, g_bytes_get_data (p->pdata[c], NULL), g_bytes_get_size (p->pdata[c]))
  GBytes *b;
  g_assert_nonnull ((b = TRY (100))); g_bytes_unref (b);
  g_assert_nonnull ((b = TRY (50))); g_bytes_unref (b);       /* 50 + 64 > 100 */
  g_assert_null (TRY (36));                                     /* 36 + 64 <= 100: too old */
  g_assert_null (TRY (100));                                    /* seen */
  g_assert_null (TRY (50));
  g_assert_nonnull ((b = TRY (200))); g_bytes_unref (b);
  g_assert_null (TRY (136));                                    /* 136 + 64 <= 200 */
  g_assert_nonnull ((b = TRY (137))); g_bytes_unref (b);
  for (guint c = 138; c < 200; c++) {
    g_assert_nonnull ((b = TRY (c)));
    g_bytes_unref (b);
  }
  g_assert_null (TRY (150));
#undef TRY
  g_ptr_array_unref (p);
  vg_call_crypt_free (tx);
  vg_call_crypt_free (rx);
}

static void
test_gzip (void)
{
  GString *s = g_string_new (NULL);
  for (int i = 0; i < 2000; i++)
    g_string_append_printf (s, "a=candidate:%d 1 udp 2122260223 192.0.2.%d 5%04d typ host\r\n", i, i % 250, i);
  g_autoptr (GBytes) z = vg_call_gzip ((const guint8 *) s->str, s->len);
  gsize zn = 0;
  const guint8 *zd = g_bytes_get_data (z, &zn);
  g_assert_true (vg_call_is_gzip (zd, zn));
  g_assert_cmpuint (zn, <, s->len / 4);
  g_autoptr (GBytes) back = vg_call_gunzip (zd, zn, 0);
  g_assert_cmpmem (g_bytes_get_data (back, NULL), g_bytes_get_size (back), s->str, s->len);
  g_assert_null (vg_call_gunzip (zd, zn, 1000));                /* over the limit */
  g_assert_null (vg_call_gunzip (zd, zn / 2, 0));               /* cut short */
  g_assert_null (vg_call_gunzip ((const guint8 *) "{}", 2, 0));
  g_string_free (s, TRUE);
}

static void
test_envelope (void)
{
  g_autoptr (GBytes) e = vg_call_fast_path_encode (0x01020304, (const guint8 *) "hey", 3);
  static const guint8 want[] = { 0, 0, 0, 0, 'T', 'G', 'F', 'P', 0x54, 0x47, 0x46, 0x50, 0xff, 1, 0, 0, 1, 2, 3, 4,
                                 'h', 'e', 'y' };
  g_assert_cmpmem (g_bytes_get_data (e, NULL), g_bytes_get_size (e), want, sizeof want);
  guint32 pos;
  const guint8 *m;
  gsize n;
  g_assert_true (vg_call_fast_path_decode (want, sizeof want, &pos, &m, &n));
  g_assert_cmpuint (pos, ==, 0x01020304);
  g_assert_cmpmem (m, n, "hey", 3);
  guint8 sctp[sizeof want];
  memcpy (sctp, want, sizeof want);
  sctp[0] = 0x13;                                              /* port 5000 */
  g_assert_false (vg_call_fast_path_decode (sctp, sizeof sctp, &pos, &m, &n));
}

/* ---- two channels ---- */

typedef struct _Side Side;

typedef struct {
  double   loss, dup, reorder;
  GRand   *rand;
  guint    pieces, envelopes;
  guint    refs;
  gboolean closed;
} Wire;

struct _Side {
  VgCallSignaling *sig;
  Side            *peer;
  Wire            *wire;
  GPtrArray       *got;            /* the "n" of each message, in order */
};

typedef struct {
  Wire   *wire;
  Side   *to;
  GBytes *data;
} Piece;

static void
wire_unref (Wire *w)
{
  if (--w->refs)
    return;
  g_rand_free (w->rand);
  g_free (w);
}

static gboolean
arrive (gpointer data)
{
  Piece *p = data;
  if (!p->wire->closed)
    vg_call_signaling_receive (p->to->sig, g_bytes_get_data (p->data, NULL), g_bytes_get_size (p->data));
  wire_unref (p->wire);
  g_bytes_unref (p->data);
  g_free (p);
  return G_SOURCE_REMOVE;
}

static void
send_piece (Side *to, GBytes *data, guint delay)
{
  Piece *p = g_new0 (Piece, 1);
  p->wire = to->wire;
  p->wire->refs++;
  p->to = to;
  p->data = g_bytes_ref (data);
  g_timeout_add (delay, arrive, p);
}

static void
on_emit (GBytes *data, gpointer user)
{
  Side *self = user;
  Wire *w = self->wire;
  guint32 pos;
  const guint8 *m;
  gsize n;
  w->pieces++;
  if (vg_call_fast_path_decode (g_bytes_get_data (data, NULL), g_bytes_get_size (data), &pos, &m, &n))
    w->envelopes++;
  if (g_rand_double (w->rand) < w->loss)
    return;
  guint delay = 20 + (g_rand_double (w->rand) < w->reorder ? g_rand_int_range (w->rand, 10, 150) : 0);
  send_piece (self->peer, data, delay);
  if (g_rand_double (w->rand) < w->dup)
    send_piece (self->peer, data, delay + g_rand_int_range (w->rand, 1, 80));
}

static void
on_message (JsonObject *message, gpointer user)
{
  Side *self = user;
  g_assert_cmpstr (json_object_get_string_member (message, "@type"), ==, "test");
  g_ptr_array_add (self->got, GINT_TO_POINTER ((int) json_object_get_int_member (message, "n")));
}

static JsonObject *
test_message (int n)
{
  JsonObject *o = json_object_new ();
  json_object_set_string_member (o, "@type", "test");
  json_object_set_int_member (o, "n", n);
  /* an SDP's worth of text now and then */
  if (n % 5 == 0) {
    GString *s = g_string_new (NULL);
    for (int i = 0; i < 40 + n * 3; i++)
      g_string_append_printf (s, "a=ssrc:%d cname:%x%x\r\n", n * 1000 + i, g_random_int (), g_random_int ());
    json_object_set_string_member (o, "sdp", s->str);
    g_string_free (s, TRUE);
  }
  return o;
}

static gboolean
fail_timeout (gpointer data)
{
  g_error ("the channels did not deliver everything in time");
  return G_SOURCE_REMOVE;
}

#define N_MESSAGES 40

static void
set_true (gpointer data)
{
  *(gboolean *) data = TRUE;
}

static void
run_channels (gboolean fast, double loss, guint32 seed)
{
  Wire *w = g_new0 (Wire, 1);
  *w = (Wire) { loss, loss / 2, loss * 2, g_rand_new_with_seed (seed), 0, 0, 1 };
  Side caller = { NULL, NULL, w, g_ptr_array_new () }, callee = { NULL, NULL, w, g_ptr_array_new () };
  caller.peer = &callee;
  callee.peer = &caller;
  VgCallSignalingOptions o = { .fast_path = fast, .seed = seed };
  VgCallSignalingCallbacks cb = { on_emit, on_message };
  caller.sig = vg_call_signaling_new (key, TRUE, &o, &cb, &caller);
  o.seed = seed + 1000;
  callee.sig = vg_call_signaling_new (key, FALSE, &o, &cb, &callee);
  /* the caller's offer goes first; the callee answers what it gets */
  for (int i = 0; i < N_MESSAGES / 2; i++) {
    g_autoptr (JsonObject) m = test_message (i);
    vg_call_signaling_send (caller.sig, m);
  }
  guint guard = g_timeout_add_seconds (120, fail_timeout, NULL);
  gboolean answered = FALSE;
  gint64 first_at = 0, start = g_get_monotonic_time ();
  while (caller.got->len < N_MESSAGES || callee.got->len < N_MESSAGES / 2) {
    g_main_context_iteration (NULL, TRUE);
    if (!first_at && callee.got->len)
      first_at = g_get_monotonic_time ();
    if (callee.got->len && !answered) {
      answered = TRUE;
      for (int i = 0; i < N_MESSAGES; i++) {
        g_autoptr (JsonObject) m = test_message (100 + i);
        vg_call_signaling_send (callee.sig, m);
      }
    }
  }
  gint64 all_at = g_get_monotonic_time ();
  /* the association comes up and SCTP's copies arrive too (the fast path's are there already): nothing twice */
  gboolean waited = FALSE;
  g_timeout_add_seconds_once (3, set_true, &waited);
  while (!vg_call_signaling_is_up (caller.sig) || !vg_call_signaling_is_up (callee.sig) || !waited)
    g_main_context_iteration (NULL, TRUE);
  g_source_remove (guard);
  g_assert_cmpuint (callee.got->len, ==, N_MESSAGES / 2);
  g_assert_cmpuint (caller.got->len, ==, N_MESSAGES);
  for (int i = 0; i < N_MESSAGES / 2; i++)
    g_assert_cmpint (GPOINTER_TO_INT (callee.got->pdata[i]), ==, i);
  for (int i = 0; i < N_MESSAGES; i++)
    g_assert_cmpint (GPOINTER_TO_INT (caller.got->pdata[i]), ==, 100 + i);
  if (fast)
    g_assert_cmpuint (w->envelopes, >, 0);
  else
    g_assert_cmpuint (w->envelopes, ==, 0);
  g_test_message ("fast path %s, loss %.0f%%: %u pieces (%u envelopes), first message after %.0f ms, all in %.1f s",
                  fast ? "on" : "off", loss * 100, w->pieces, w->envelopes, (first_at - start) / 1e3,
                  (all_at - start) / 1e6);
  w->closed = TRUE;
  vg_call_signaling_free (caller.sig);
  vg_call_signaling_free (callee.sig);
  g_ptr_array_unref (caller.got);
  g_ptr_array_unref (callee.got);
  wire_unref (w);
}

static void test_channels (void) { run_channels (FALSE, 0, 11); }
static void test_channels_fast (void) { run_channels (TRUE, 0, 12); }
static void test_channels_lossy (void) { run_channels (FALSE, 0.2, 13); }
static void test_channels_fast_lossy (void) { run_channels (TRUE, 0.2, 14); }

static void
test_options (void)
{
  g_autoptr (JsonParser) p = json_parser_new ();
  g_assert_true (json_parser_load_from_data (p, "{\"network_sctp_fast_path\":true,\"network_sctp_t1_init_ms\":250,"
                                             "\"network_sctp_t1_cookie_ms\":1500000,\"network_sctp_max_backoff_ms\":0}",
                                             -1, NULL));
  VgCallSignalingOptions o;
  vg_call_signaling_options_from (&o, json_node_get_object (json_parser_get_root (p)));
  g_assert_true (o.fast_path);
  g_assert_cmpuint (o.t1_init_ms, ==, 250);
  g_assert_cmpuint (o.t1_cookie_ms, ==, 0);
  g_assert_cmpuint (o.max_backoff_ms, ==, 0);
  vg_call_signaling_options_from (&o, NULL);
  g_assert_false (o.fast_path);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  for (int i = 0; i < VG_CALL_KEY_SIZE; i++)
    key[i] = (guint8) (i * 7 + 3);
  g_test_add_func ("/call-signaling/vectors", test_vectors);
  g_test_add_func ("/call-signaling/window", test_window);
  g_test_add_func ("/call-signaling/gzip", test_gzip);
  g_test_add_func ("/call-signaling/envelope", test_envelope);
  g_test_add_func ("/call-signaling/options", test_options);
  g_test_add_func ("/call-signaling/channels", test_channels);
  g_test_add_func ("/call-signaling/channels-fast-path", test_channels_fast);
  g_test_add_func ("/call-signaling/channels-lossy", test_channels_lossy);
  g_test_add_func ("/call-signaling/channels-fast-path-lossy", test_channels_fast_lossy);
  return g_test_run ();
}
