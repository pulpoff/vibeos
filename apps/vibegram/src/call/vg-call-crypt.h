/* VgCallCrypt: the end-to-end encryption of a call's signaling messages, as Telegram's calls (protocol 11.0.0) do it
 * with the call's 256-byte key from TDLib's callStateReady.
 *
 * A message goes out as a 16-byte message key and the AES-256-CTR of (a 4-byte big-endian counter, 1 for the first
 * message, then the message). The message key is bytes 8..23 of SHA-256 (32 bytes of the key at 88 + x, the
 * plaintext); the AES key and IV come from SHA-256s of the message key and two 36-byte pieces of the call key at x
 * and 40 + x. x is 128 for the caller's messages and 136 for the callee's, so each side reads with the other's.
 * A message whose key does not match, or whose counter came before (or is 64 behind the newest), is dropped.
 *
 * The messages themselves are gzip'd JSON (vg_call_gzip): a received one that does not start with gzip's or zlib's
 * magic is taken as plain JSON, as the official clients do. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

#define VG_CALL_KEY_SIZE 256

typedef struct _VgCallCrypt VgCallCrypt;

/* `key` is the call's encryption_key (256 bytes, copied); `outgoing` says this side placed the call */
VgCallCrypt *vg_call_crypt_new     (const guint8 *key, gboolean outgoing);
void         vg_call_crypt_free    (VgCallCrypt *self);
/* the packet for `len` bytes of `data`, with the next counter */
GBytes      *vg_call_crypt_encrypt (VgCallCrypt *self, const guint8 *data, gsize len);
/* the same with a given counter (the tests) */
GBytes      *vg_call_crypt_encrypt_with_counter (VgCallCrypt *self, guint32 counter, const guint8 *data, gsize len);
/* the message in a packet from the other side, or NULL: not 21 bytes to 128 KiB, a wrong key, or seen already */
GBytes      *vg_call_crypt_decrypt (VgCallCrypt *self, const guint8 *data, gsize len);

/* gzip (level 9) of `len` bytes */
GBytes      *vg_call_gzip          (const guint8 *data, gsize len);
/* what a gzip or zlib stream holds, at most `limit` bytes; NULL when it is neither, broken, or larger */
GBytes      *vg_call_gunzip        (const guint8 *data, gsize len, gsize limit);
/* the data starts with gzip's (1f 8b) or zlib's (78 9c) magic */
gboolean     vg_call_is_gzip       (const guint8 *data, gsize len);

G_END_DECLS
