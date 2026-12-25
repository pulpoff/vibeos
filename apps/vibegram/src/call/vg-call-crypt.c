/* VgCallCrypt: a call's signaling encryption, and the gzip of its messages (vg-call-crypt.h). */
#include "vg-call-crypt.h"

#include <gio/gio.h>
#include <openssl/evp.h>
#include <openssl/crypto.h>
#include <string.h>

#define MIN_PACKET      21               /* the message key, the counter and a byte */
#define MAX_PACKET      (128 * 1024)
#define KEEP_COUNTERS   64               /* counters this far behind the newest are refused */

struct _VgCallCrypt {
  guint8   key[VG_CALL_KEY_SIZE];
  gboolean outgoing;
  guint32  counter;                      /* the last one sent */
  guint32  seen[KEEP_COUNTERS];          /* the newest counters received, ascending */
  guint    n_seen;
};

VgCallCrypt *
vg_call_crypt_new (const guint8 *key, gboolean outgoing)
{
  VgCallCrypt *self = g_new0 (VgCallCrypt, 1);
  memcpy (self->key, key, VG_CALL_KEY_SIZE);
  self->outgoing = outgoing;
  return self;
}

void
vg_call_crypt_free (VgCallCrypt *self)
{
  if (!self)
    return;
  OPENSSL_cleanse (self->key, sizeof self->key);
  g_free (self);
}

static void
sha256 (const guint8 *a, gsize a_len, const guint8 *b, gsize b_len, guint8 out[32])
{
  EVP_MD_CTX *ctx = EVP_MD_CTX_new ();
  unsigned int n = 32;
  EVP_DigestInit_ex (ctx, EVP_sha256 (), NULL);
  EVP_DigestUpdate (ctx, a, a_len);
  EVP_DigestUpdate (ctx, b, b_len);
  EVP_DigestFinal_ex (ctx, out, &n);
  EVP_MD_CTX_free (ctx);
}

/* the AES key and IV for a message key, and AES-256-CTR over `len` bytes (in place is fine) */
static gboolean
aes_ctr (const guint8 *key, const guint8 msg_key[16], int x, const guint8 *in, guint8 *out, gsize len)
{
  guint8 a[32], b[32], aes_key[32], iv[16];
  sha256 (msg_key, 16, key + x, 36, a);
  sha256 (key + 40 + x, 36, msg_key, 16, b);
  memcpy (aes_key, a, 8);
  memcpy (aes_key + 8, b + 8, 16);
  memcpy (aes_key + 24, a + 24, 8);
  memcpy (iv, b, 4);
  memcpy (iv + 4, a + 8, 8);
  memcpy (iv + 12, b + 24, 4);
  EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new ();
  int n = 0, m = 0;
  gboolean ok = ctx && EVP_EncryptInit_ex (ctx, EVP_aes_256_ctr (), NULL, aes_key, iv)
                && EVP_EncryptUpdate (ctx, out, &n, in, (int) len) && EVP_EncryptFinal_ex (ctx, out + n, &m);
  EVP_CIPHER_CTX_free (ctx);
  OPENSSL_cleanse (aes_key, sizeof aes_key);
  OPENSSL_cleanse (a, sizeof a);
  OPENSSL_cleanse (b, sizeof b);
  return ok;
}

GBytes *
vg_call_crypt_encrypt_with_counter (VgCallCrypt *self, guint32 counter, const guint8 *data, gsize len)
{
  if (len > MAX_PACKET - 20)
    return NULL;
  gsize plain_len = 4 + len;
  guint8 *plain = g_malloc (plain_len);
  plain[0] = counter >> 24;
  plain[1] = counter >> 16;
  plain[2] = counter >> 8;
  plain[3] = counter;
  if (len)
    memcpy (plain + 4, data, len);
  int x = (self->outgoing ? 0 : 8) + 128;
  guint8 large[32];
  sha256 (self->key + 88 + x, 32, plain, plain_len, large);
  guint8 *packet = g_malloc (16 + plain_len);
  memcpy (packet, large + 8, 16);
  gboolean ok = aes_ctr (self->key, packet, x, plain, packet + 16, plain_len);
  OPENSSL_cleanse (plain, plain_len);
  g_free (plain);
  if (!ok) {
    g_free (packet);
    return NULL;
  }
  return g_bytes_new_take (packet, 16 + plain_len);
}

GBytes *
vg_call_crypt_encrypt (VgCallCrypt *self, const guint8 *data, gsize len)
{
  return vg_call_crypt_encrypt_with_counter (self, ++self->counter, data, len);
}

/* EncryptedConnection's window: a counter seen already, or KEEP_COUNTERS behind the newest, is refused; the rest is
 * kept in order, without the ones that have fallen out of the window */
static gboolean
register_counter (VgCallCrypt *self, guint32 counter)
{
  guint32 largest = self->n_seen ? self->seen[self->n_seen - 1] : 0;
  guint pos = 0;
  while (pos < self->n_seen && self->seen[pos] < counter)
    pos++;
  if (pos < self->n_seen && self->seen[pos] == counter)
    return FALSE;
  if ((guint64) counter + KEEP_COUNTERS <= largest)
    return FALSE;
  guint drop = 0;
  while (drop < self->n_seen && (guint64) self->seen[drop] + KEEP_COUNTERS <= counter)
    drop++;
  memmove (self->seen, self->seen + drop, (self->n_seen - drop) * sizeof (guint32));
  self->n_seen -= drop;
  pos -= MIN (pos, drop);
  if (self->n_seen == KEEP_COUNTERS) {           /* cannot happen with distinct counters inside the window */
    memmove (self->seen, self->seen + 1, (KEEP_COUNTERS - 1) * sizeof (guint32));
    self->n_seen--;
    pos = pos ? pos - 1 : 0;
  }
  memmove (self->seen + pos + 1, self->seen + pos, (self->n_seen - pos) * sizeof (guint32));
  self->seen[pos] = counter;
  self->n_seen++;
  return TRUE;
}

GBytes *
vg_call_crypt_decrypt (VgCallCrypt *self, const guint8 *data, gsize len)
{
  if (len < MIN_PACKET || len > MAX_PACKET)
    return NULL;
  int x = (self->outgoing ? 8 : 0) + 128;
  gsize plain_len = len - 16;
  guint8 *plain = g_malloc (plain_len);
  if (!aes_ctr (self->key, data, x, data + 16, plain, plain_len)) {
    g_free (plain);
    return NULL;
  }
  guint8 large[32];
  sha256 (self->key + 88 + x, 32, plain, plain_len, large);
  if (CRYPTO_memcmp (large + 8, data, 16) != 0) {
    g_free (plain);
    return NULL;
  }
  guint32 counter = ((guint32) plain[0] << 24 | (guint32) plain[1] << 16 | (guint32) plain[2] << 8 | plain[3])
                    & ~(3u << 30);
  if (!register_counter (self, counter)) {
    g_free (plain);
    return NULL;
  }
  GBytes *out = g_bytes_new (plain + 4, plain_len - 4);
  OPENSSL_cleanse (plain, plain_len);
  g_free (plain);
  return out;
}

gboolean
vg_call_is_gzip (const guint8 *data, gsize len)
{
  return len >= 2 && ((data[0] == 0x1f && data[1] == 0x8b) || (data[0] == 0x78 && data[1] == 0x9c));
}

/* all of `data` through a converter, at most `limit` bytes out (0: no limit) */
static GBytes *
convert (GConverter *conv, const guint8 *data, gsize len, gsize limit)
{
  GByteArray *out = g_byte_array_new ();
  guint8 buf[16384];
  gsize in_off = 0;
  for (;;) {
    gsize read = 0, written = 0;
    g_autoptr (GError) error = NULL;
    GConverterResult r = g_converter_convert (conv, data + in_off, len - in_off, buf, sizeof buf,
                                              G_CONVERTER_INPUT_AT_END, &read, &written, &error);
    if (r == G_CONVERTER_ERROR) {
      g_byte_array_unref (out);
      return NULL;
    }
    in_off += read;
    g_byte_array_append (out, buf, written);
    if (limit && out->len > limit) {
      g_byte_array_unref (out);
      return NULL;
    }
    if (r == G_CONVERTER_FINISHED)
      break;
    if (!read && !written) {               /* nothing moved: a truncated stream */
      g_byte_array_unref (out);
      return NULL;
    }
  }
  return g_byte_array_free_to_bytes (out);
}

GBytes *
vg_call_gzip (const guint8 *data, gsize len)
{
  g_autoptr (GZlibCompressor) c = g_zlib_compressor_new (G_ZLIB_COMPRESSOR_FORMAT_GZIP, 9);
  return convert (G_CONVERTER (c), data, len, 0);
}

GBytes *
vg_call_gunzip (const guint8 *data, gsize len, gsize limit)
{
  if (!vg_call_is_gzip (data, len))
    return NULL;
  g_autoptr (GZlibDecompressor) d = g_zlib_decompressor_new (data[0] == 0x1f ? G_ZLIB_COMPRESSOR_FORMAT_GZIP
                                                                             : G_ZLIB_COMPRESSOR_FORMAT_ZLIB);
  return convert (G_CONVERTER (d), data, len, limit);
}
