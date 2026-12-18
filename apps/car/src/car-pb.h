/* The protocol buffers wire format, as far as Car needs it: a writer that appends fields to a GByteArray and a reader
 * that walks the fields of one message. No schema and no generated code: the messages (car-msg.c) write and read
 * their fields by number. Proto2 and proto3 senders differ only in what they leave out (proto3 omits fields that are
 * 0, and some head units do the same with proto2), so a reader takes every field as optional with a default.
 *
 * Wire types used by the protocol: 0 varint (ints, enums, bools), 1 fixed 64-bit, 2 length-delimited (strings, bytes,
 * nested messages, packed repeated), 5 fixed 32-bit. */
#pragma once

#include <glib.h>
#include <stdbool.h>
#include <stdint.h>

enum {
    CAR_PB_VARINT = 0,
    CAR_PB_FIXED64 = 1,
    CAR_PB_BYTES = 2,
    CAR_PB_FIXED32 = 5,
};

/* ---- writing ---- */

void car_pb_put_varint (GByteArray *out, uint64_t value);
void car_pb_put_uint (GByteArray *out, uint32_t field, uint64_t value);
/* a negative int32/int64 is sent as its 64-bit two's complement, as protobuf does (ten bytes) */
void car_pb_put_int (GByteArray *out, uint32_t field, int64_t value);
void car_pb_put_bool (GByteArray *out, uint32_t field, bool value);
void car_pb_put_bytes (GByteArray *out, uint32_t field, const void *data, size_t len);
void car_pb_put_string (GByteArray *out, uint32_t field, const char *value);
/* a nested message: its bytes, already written into their own array */
void car_pb_put_message (GByteArray *out, uint32_t field, const GByteArray *message);

/* ---- reading ---- */

typedef struct {
    const uint8_t *data;
    size_t len;
    size_t pos;
    bool error;      /* a truncated or malformed field: the walk stops */
} CarPbReader;

typedef struct {
    uint32_t number;
    int wire;
    uint64_t varint;            /* wire 0, and wire 1/5 as their integer value */
    const uint8_t *bytes;       /* wire 2 */
    size_t len;                 /* wire 2 */
} CarPbField;

void car_pb_reader_init (CarPbReader *reader, const void *data, size_t len);
/* The next field, or false at the end of the message or on an error (reader->error then). */
bool car_pb_next (CarPbReader *reader, CarPbField *field);

/* the field's value as the protocol's signed types: int32 fields come as 64-bit two's complement varints */
static inline int64_t
car_pb_field_int (const CarPbField *field)
{
    return (int64_t) field->varint;
}

/* a copy of a string field, valid UTF-8 or NULL */
char *car_pb_field_string (const CarPbField *field);
