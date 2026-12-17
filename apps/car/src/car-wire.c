/* Frames on the wire (car-wire.h). */
#include "car-wire.h"

#include "car-proto.h"

#include <string.h>

G_DEFINE_QUARK (car-wire-error-quark, car_wire_error)

typedef struct {
    GByteArray *data;      /* the message so far, decrypted */
    uint32_t total;        /* what the first frame announced */
    bool encrypted, control;
    bool open;             /* a first frame came, the last not yet */
} Partial;

struct _CarWire {
    CarWireCrypt encrypt, decrypt;
    CarWireMessage on_message;
    void *user;
    GByteArray *in;        /* bytes not yet a whole frame */
    Partial partial[256];  /* per channel: a head unit may send other channels' frames between a message's frames */
    GByteArray *scratch;
};

CarWire *
car_wire_new (CarWireCrypt encrypt, CarWireCrypt decrypt, CarWireMessage on_message, void *user)
{
    CarWire *wire = g_new0 (CarWire, 1);
    wire->encrypt = encrypt;
    wire->decrypt = decrypt;
    wire->on_message = on_message;
    wire->user = user;
    wire->in = g_byte_array_new ();
    wire->scratch = g_byte_array_new ();
    return wire;
}

void
car_wire_free (CarWire *wire)
{
    if (!wire)
        return;
    for (int i = 0; i < 256; i++)
        if (wire->partial[i].data)
            g_byte_array_unref (wire->partial[i].data);
    g_byte_array_unref (wire->in);
    g_byte_array_unref (wire->scratch);
    g_free (wire);
}

/* One frame's payload: decrypted if it says so, added to its channel's message, which goes out when it is whole. */
static bool
take_frame (CarWire *wire, uint8_t channel, uint8_t flags, uint32_t total, const uint8_t *payload, size_t len,
            GError **error)
{
    Partial *p = &wire->partial[channel];
    bool first = flags & CAR_FRAME_FIRST, last = flags & CAR_FRAME_LAST;
    bool encrypted = flags & CAR_FRAME_ENCRYPTED;

    if (first) {
        if (p->open) {
            g_set_error (error, CAR_WIRE_ERROR, CAR_WIRE_ERROR_FRAMING,
                         "channel %u: a new message began before the last one ended", channel);
            return false;
        }
        if (!p->data)
            p->data = g_byte_array_new ();
        g_byte_array_set_size (p->data, 0);
        p->total = total;
        p->encrypted = encrypted;
        p->control = flags & CAR_FRAME_CONTROL;
        p->open = true;
    } else if (!p->open) {
        g_set_error (error, CAR_WIRE_ERROR, CAR_WIRE_ERROR_FRAMING,
                     "channel %u: a message's later frame came without its first", channel);
        return false;
    }

    if (encrypted) {
        if (!wire->decrypt) {
            g_set_error (error, CAR_WIRE_ERROR, CAR_WIRE_ERROR_CRYPTO, "an encrypted frame before TLS");
            return false;
        }
        if (!wire->decrypt (wire->user, payload, len, p->data, error))
            return false;
    } else {
        g_byte_array_append (p->data, payload, (guint) len);
    }
    if (p->data->len > CAR_WIRE_MAX_MESSAGE) {
        g_set_error (error, CAR_WIRE_ERROR, CAR_WIRE_ERROR_FRAMING, "channel %u: a message over %u bytes",
                     channel, CAR_WIRE_MAX_MESSAGE);
        return false;
    }
    if (!last)
        return true;

    p->open = false;
    /* The announced total is not checked against what came: head units differ on whether it counts the message
     * before or after encryption, and the frames' own lengths already delimit it. */
    wire->on_message (wire->user, channel, p->encrypted, p->control, p->data->data, p->data->len);
    return true;
}

bool
car_wire_feed (CarWire *wire, const uint8_t *data, size_t len, GError **error)
{
    g_byte_array_append (wire->in, data, (guint) len);
    size_t pos = 0;
    bool ok = true;
    while (ok) {
        const uint8_t *b = wire->in->data + pos;
        size_t have = wire->in->len - pos;
        if (have < 4)
            break;
        uint8_t channel = b[0], flags = b[1];
        /* only a first frame that is not also the last carries the total */
        size_t header = (flags & CAR_FRAME_WHOLE) == CAR_FRAME_FIRST ? 8 : 4;
        if (have < header)
            break;
        size_t frame_len = (size_t) b[2] << 8 | b[3];
        uint32_t total = header == 8 ? (uint32_t) b[4] << 24 | (uint32_t) b[5] << 16 | (uint32_t) b[6] << 8 | b[7] : 0;
        if (have < header + frame_len)
            break;
        ok = take_frame (wire, channel, flags, total, b + header, frame_len, error);
        pos += header + frame_len;
    }
    g_byte_array_remove_range (wire->in, 0, (guint) pos);
    return ok;
}

static void
put_header (GByteArray *out, uint8_t channel, uint8_t flags, size_t frame_len, size_t total)
{
    uint8_t h[8] = { channel, flags, (uint8_t) (frame_len >> 8), (uint8_t) frame_len,
                     (uint8_t) (total >> 24), (uint8_t) (total >> 16), (uint8_t) (total >> 8), (uint8_t) total };
    g_byte_array_append (out, h, (flags & CAR_FRAME_WHOLE) == CAR_FRAME_FIRST ? 8 : 4);
}

bool
car_wire_pack (CarWire *wire, uint8_t channel, bool control, bool encrypt, uint16_t id,
               const uint8_t *body, size_t len, GByteArray *out, GError **error)
{
    /* the message: id then body */
    GByteArray *msg = wire->scratch;
    g_byte_array_set_size (msg, 0);
    uint8_t idb[2] = { (uint8_t) (id >> 8), (uint8_t) id };
    g_byte_array_append (msg, idb, 2);
    if (len)
        g_byte_array_append (msg, body, (guint) len);

    if (encrypt && !wire->encrypt) {
        g_set_error (error, CAR_WIRE_ERROR, CAR_WIRE_ERROR_CRYPTO, "encryption asked for before TLS");
        return false;
    }

    size_t total = msg->len;
    GByteArray *cipher = encrypt ? g_byte_array_new () : NULL;
    bool ok = true;
    for (size_t off = 0; off < total && ok;) {
        size_t n = MIN (total - off, (size_t) CAR_FRAME_MAX_PLAIN);
        uint8_t flags = (control ? CAR_FRAME_CONTROL : 0) | (encrypt ? CAR_FRAME_ENCRYPTED : 0);
        if (off == 0)
            flags |= CAR_FRAME_FIRST;
        if (off + n == total)
            flags |= CAR_FRAME_LAST;
        const uint8_t *payload = msg->data + off;
        size_t payload_len = n;
        if (encrypt) {
            g_byte_array_set_size (cipher, 0);
            ok = wire->encrypt (wire->user, payload, n, cipher, error);
            payload = cipher->data;
            payload_len = cipher->len;
        }
        if (ok && payload_len > 0xffff) {
            g_set_error (error, CAR_WIRE_ERROR, CAR_WIRE_ERROR_FRAMING, "a frame over 65535 bytes");
            ok = false;
        }
        if (ok) {
            put_header (out, channel, flags, payload_len, total);
            g_byte_array_append (out, payload, (guint) payload_len);
        }
        off += n;
    }
    if (cipher)
        g_byte_array_unref (cipher);
    return ok;
}
