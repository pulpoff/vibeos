/* Frames on the wire (car-proto.h, "framing"): cutting the phone's messages into frames, encrypted one frame at a
 * time once TLS is up, and putting the head unit's frames back together into messages. Bytes in and out only: the
 * transport (USB endpoints, a TCP socket, a test's buffer) is the caller's. */
#pragma once

#include <glib.h>
#include <stdbool.h>
#include <stdint.h>

#define CAR_WIRE_ERROR (car_wire_error_quark ())
GQuark car_wire_error_quark (void);

typedef enum {
    CAR_WIRE_ERROR_FRAMING,    /* a frame that cannot be: a bad length, a message too long, a missing first frame */
    CAR_WIRE_ERROR_CRYPTO,     /* the TLS layer refused a frame */
} CarWireError;

/* Encrypt or decrypt one frame's payload, appending the result to out. */
typedef bool (*CarWireCrypt) (void *user, const uint8_t *in, size_t len, GByteArray *out, GError **error);

/* A whole message from the head unit: payload starts with the u16 BE message id. encrypted: it came encrypted;
 * control: it had the channel-control flag. */
typedef void (*CarWireMessage) (void *user, uint8_t channel, bool encrypted, bool control,
                                const uint8_t *payload, size_t len);

typedef struct _CarWire CarWire;

CarWire *car_wire_new (CarWireCrypt encrypt, CarWireCrypt decrypt, CarWireMessage on_message, void *user);
void car_wire_free (CarWire *wire);

/* Bytes from the head unit, as they come (any split). Calls on_message for each complete message, in order. False on
 * a framing or decryption error: the session cannot go on. */
bool car_wire_feed (CarWire *wire, const uint8_t *data, size_t len, GError **error);

/* One message to the head unit, as frames appended to out: id, then body. */
bool car_wire_pack (CarWire *wire, uint8_t channel, bool control, bool encrypt, uint16_t id,
                    const uint8_t *body, size_t len, GByteArray *out, GError **error);

/* the largest message the reader takes: a head unit's messages are small; video goes the other way */
#define CAR_WIRE_MAX_MESSAGE (4u << 20)

static inline uint16_t
car_wire_message_id (const uint8_t *payload, size_t len)
{
    return len >= 2 ? (uint16_t) (payload[0] << 8 | payload[1]) : 0xffff;
}
