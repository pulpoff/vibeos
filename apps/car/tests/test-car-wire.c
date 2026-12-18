/* Frames on the wire (car-wire.c). */
#include "car-proto.h"
#include "car-wire.h"

#include <string.h>

typedef struct {
    uint8_t channel;
    bool encrypted, control;
    uint16_t id;
    GByteArray *body;
} Got;

static GPtrArray *got;

static void
got_free (gpointer data)
{
    Got *g = data;
    g_byte_array_unref (g->body);
    g_free (g);
}

static void
on_message (void *user, uint8_t channel, bool encrypted, bool control, const uint8_t *payload, size_t len)
{
    Got *g = g_new0 (Got, 1);
    g->channel = channel;
    g->encrypted = encrypted;
    g->control = control;
    g->id = car_wire_message_id (payload, len);
    g->body = g_byte_array_new ();
    g_byte_array_append (g->body, payload + 2, (guint) len - 2);
    g_ptr_array_add (got, g);
}

/* a stand-in cipher: each byte + 1, and one byte more, as a record header would add */
static bool
fake_encrypt (void *user, const uint8_t *in, size_t len, GByteArray *out, GError **error)
{
    uint8_t mark = 0xee;
    g_byte_array_append (out, &mark, 1);
    for (size_t i = 0; i < len; i++) {
        uint8_t b = (uint8_t) (in[i] + 1);
        g_byte_array_append (out, &b, 1);
    }
    return true;
}

static bool
fake_decrypt (void *user, const uint8_t *in, size_t len, GByteArray *out, GError **error)
{
    if (len < 1 || in[0] != 0xee) {
        g_set_error (error, CAR_WIRE_ERROR, CAR_WIRE_ERROR_CRYPTO, "bad record");
        return false;
    }
    for (size_t i = 1; i < len; i++) {
        uint8_t b = (uint8_t) (in[i] - 1);
        g_byte_array_append (out, &b, 1);
    }
    return true;
}

static void
setup (void)
{
    if (got)
        g_ptr_array_unref (got);
    got = g_ptr_array_new_with_free_func (got_free);
}

static void
test_small (void)
{
    setup ();
    CarWire *w = car_wire_new (NULL, NULL, on_message, NULL);
    static const uint8_t body[] = { 0, 1, 0, 7, 0, 0 };
    g_autoptr (GByteArray) out = g_byte_array_new ();
    g_assert_true (car_wire_pack (w, 0, false, false, CAR_MSG_VERSION_RESPONSE, body, sizeof body, out, NULL));
    /* one whole frame: channel 0, flags 3, length 8, then id 2 and the body */
    static const uint8_t want[] = { 0, 3, 0, 8, 0, 2, 0, 1, 0, 7, 0, 0 };
    g_assert_cmpmem (out->data, out->len, want, sizeof want);
    g_assert_true (car_wire_feed (w, out->data, out->len, NULL));
    g_assert_cmpuint (got->len, ==, 1);
    Got *g = got->pdata[0];
    g_assert_cmpuint (g->id, ==, CAR_MSG_VERSION_RESPONSE);
    g_assert_cmpmem (g->body->data, g->body->len, body, sizeof body);
    g_assert_false (g->encrypted);
    car_wire_free (w);
}

static void
test_split (void)
{
    setup ();
    CarWire *w = car_wire_new (NULL, NULL, on_message, NULL);
    gsize n = 40000;
    g_autofree uint8_t *body = g_malloc (n);
    for (gsize i = 0; i < n; i++)
        body[i] = (uint8_t) (i * 7);
    g_autoptr (GByteArray) out = g_byte_array_new ();
    g_assert_true (car_wire_pack (w, 3, false, false, CAR_MEDIA_DATA, body, n, out, NULL));
    /* three frames: first (with the total), middle, last */
    g_assert_cmphex (out->data[1], ==, CAR_FRAME_FIRST);
    guint total = (guint) out->data[4] << 24 | (guint) out->data[5] << 16 | (guint) out->data[6] << 8 | out->data[7];
    g_assert_cmpuint (total, ==, n + 2);
    guint first_len = (guint) out->data[2] << 8 | out->data[3];
    g_assert_cmpuint (first_len, ==, CAR_FRAME_MAX_PLAIN);
    guint second = 8 + first_len;
    g_assert_cmphex (out->data[second + 1], ==, 0);
    guint third = second + 4 + ((guint) out->data[second + 2] << 8 | out->data[second + 3]);
    g_assert_cmphex (out->data[third + 1], ==, CAR_FRAME_LAST);
    /* fed a byte at a time */
    for (guint i = 0; i < out->len; i++)
        g_assert_true (car_wire_feed (w, out->data + i, 1, NULL));
    g_assert_cmpuint (got->len, ==, 1);
    Got *g = got->pdata[0];
    g_assert_cmpuint (g->channel, ==, 3);
    g_assert_cmpmem (g->body->data, g->body->len, body, n);
    car_wire_free (w);
}

static void
test_encrypted (void)
{
    setup ();
    CarWire *w = car_wire_new (fake_encrypt, fake_decrypt, on_message, NULL);
    gsize n = 20000;
    g_autofree uint8_t *body = g_malloc (n);
    for (gsize i = 0; i < n; i++)
        body[i] = (uint8_t) (i * 13);
    g_autoptr (GByteArray) out = g_byte_array_new ();
    g_assert_true (car_wire_pack (w, 2, true, true, CAR_MSG_CHANNEL_OPEN_REQUEST, body, n, out, NULL));
    g_assert_cmphex (out->data[1], ==, CAR_FRAME_FIRST | CAR_FRAME_CONTROL | CAR_FRAME_ENCRYPTED);
    /* the frame length is the encrypted one; the total the plain one */
    guint first_len = (guint) out->data[2] << 8 | out->data[3];
    g_assert_cmpuint (first_len, ==, CAR_FRAME_MAX_PLAIN + 1);
    guint total = (guint) out->data[4] << 24 | (guint) out->data[5] << 16 | (guint) out->data[6] << 8 | out->data[7];
    g_assert_cmpuint (total, ==, n + 2);
    g_assert_true (car_wire_feed (w, out->data, out->len, NULL));
    g_assert_cmpuint (got->len, ==, 1);
    Got *g = got->pdata[0];
    g_assert_true (g->encrypted);
    g_assert_true (g->control);
    g_assert_cmpuint (g->id, ==, CAR_MSG_CHANNEL_OPEN_REQUEST);
    g_assert_cmpmem (g->body->data, g->body->len, body, n);
    car_wire_free (w);
}

static void
test_interleaved (void)
{
    setup ();
    CarWire *w = car_wire_new (NULL, NULL, on_message, NULL);
    gsize n = 20000;
    g_autofree uint8_t *big = g_malloc0 (n);
    g_autoptr (GByteArray) a = g_byte_array_new ();
    g_autoptr (GByteArray) b = g_byte_array_new ();
    g_assert_true (car_wire_pack (w, 1, false, false, CAR_MEDIA_DATA, big, n, a, NULL));
    g_assert_true (car_wire_pack (w, 0, false, false, CAR_MSG_PING_REQUEST, (const uint8_t *) "\x08\x01", 2, b, NULL));
    /* channel 0's whole message between channel 1's first and last frames */
    guint first = 8 + ((guint) a->data[2] << 8 | a->data[3]);
    g_assert_true (car_wire_feed (w, a->data, first, NULL));
    g_assert_true (car_wire_feed (w, b->data, b->len, NULL));
    g_assert_true (car_wire_feed (w, a->data + first, a->len - first, NULL));
    g_assert_cmpuint (got->len, ==, 2);
    g_assert_cmpuint (((Got *) got->pdata[0])->channel, ==, 0);
    g_assert_cmpuint (((Got *) got->pdata[1])->channel, ==, 1);
    g_assert_cmpuint (((Got *) got->pdata[1])->body->len, ==, n);
    car_wire_free (w);
}

static void
test_errors (void)
{
    setup ();
    CarWire *w = car_wire_new (NULL, NULL, on_message, NULL);
    /* a last frame with no first */
    static const uint8_t orphan[] = { 1, CAR_FRAME_LAST, 0, 2, 0, 0 };
    g_autoptr (GError) error = NULL;
    g_assert_false (car_wire_feed (w, orphan, sizeof orphan, &error));
    g_assert_error (error, CAR_WIRE_ERROR, CAR_WIRE_ERROR_FRAMING);
    car_wire_free (w);

    /* an encrypted frame before TLS */
    w = car_wire_new (NULL, NULL, on_message, NULL);
    static const uint8_t early[] = { 0, CAR_FRAME_WHOLE | CAR_FRAME_ENCRYPTED, 0, 2, 0, 0 };
    g_clear_error (&error);
    g_assert_false (car_wire_feed (w, early, sizeof early, &error));
    g_assert_error (error, CAR_WIRE_ERROR, CAR_WIRE_ERROR_CRYPTO);
    car_wire_free (w);
}

int
main (int argc, char **argv)
{
    g_test_init (&argc, &argv, NULL);
    g_test_add_func ("/wire/small", test_small);
    g_test_add_func ("/wire/split", test_split);
    g_test_add_func ("/wire/encrypted", test_encrypted);
    g_test_add_func ("/wire/interleaved", test_interleaved);
    g_test_add_func ("/wire/errors", test_errors);
    int r = g_test_run ();
    g_ptr_array_unref (got);
    return r;
}
