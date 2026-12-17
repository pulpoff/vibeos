/* The protocol buffers wire format (car-pb.h). */
#include "car-pb.h"

#include <string.h>

void
car_pb_put_varint (GByteArray *out, uint64_t value)
{
    uint8_t buf[10];
    size_t n = 0;
    do {
        uint8_t byte = value & 0x7f;
        value >>= 7;
        if (value)
            byte |= 0x80;
        buf[n++] = byte;
    } while (value);
    g_byte_array_append (out, buf, n);
}

static void
put_key (GByteArray *out, uint32_t field, int wire)
{
    car_pb_put_varint (out, ((uint64_t) field << 3) | (uint64_t) wire);
}

void
car_pb_put_uint (GByteArray *out, uint32_t field, uint64_t value)
{
    put_key (out, field, CAR_PB_VARINT);
    car_pb_put_varint (out, value);
}

void
car_pb_put_int (GByteArray *out, uint32_t field, int64_t value)
{
    put_key (out, field, CAR_PB_VARINT);
    car_pb_put_varint (out, (uint64_t) value);
}

void
car_pb_put_bool (GByteArray *out, uint32_t field, bool value)
{
    car_pb_put_uint (out, field, value ? 1 : 0);
}

void
car_pb_put_bytes (GByteArray *out, uint32_t field, const void *data, size_t len)
{
    put_key (out, field, CAR_PB_BYTES);
    car_pb_put_varint (out, len);
    if (len)
        g_byte_array_append (out, data, len);
}

void
car_pb_put_string (GByteArray *out, uint32_t field, const char *value)
{
    car_pb_put_bytes (out, field, value, strlen (value));
}

void
car_pb_put_message (GByteArray *out, uint32_t field, const GByteArray *message)
{
    car_pb_put_bytes (out, field, message->data, message->len);
}

void
car_pb_reader_init (CarPbReader *reader, const void *data, size_t len)
{
    reader->data = data;
    reader->len = len;
    reader->pos = 0;
    reader->error = false;
}

static bool
get_varint (CarPbReader *reader, uint64_t *value)
{
    uint64_t result = 0;
    for (int shift = 0; shift < 64; shift += 7) {
        if (reader->pos >= reader->len)
            return false;
        uint8_t byte = reader->data[reader->pos++];
        result |= (uint64_t) (byte & 0x7f) << shift;
        if (!(byte & 0x80)) {
            *value = result;
            return true;
        }
    }
    return false;
}

bool
car_pb_next (CarPbReader *reader, CarPbField *field)
{
    if (reader->error || reader->pos >= reader->len)
        return false;
    uint64_t key;
    if (!get_varint (reader, &key) || (key >> 3) == 0 || (key >> 3) > UINT32_MAX)
        goto bad;
    memset (field, 0, sizeof *field);
    field->number = (uint32_t) (key >> 3);
    field->wire = (int) (key & 7);
    switch (field->wire) {
    case CAR_PB_VARINT:
        if (!get_varint (reader, &field->varint))
            goto bad;
        return true;
    case CAR_PB_FIXED64:
        if (reader->len - reader->pos < 8)
            goto bad;
        for (int i = 7; i >= 0; i--)
            field->varint = (field->varint << 8) | reader->data[reader->pos + i];
        reader->pos += 8;
        return true;
    case CAR_PB_FIXED32:
        if (reader->len - reader->pos < 4)
            goto bad;
        for (int i = 3; i >= 0; i--)
            field->varint = (field->varint << 8) | reader->data[reader->pos + i];
        reader->pos += 4;
        return true;
    case CAR_PB_BYTES: {
        uint64_t len;
        if (!get_varint (reader, &len) || len > reader->len - reader->pos)
            goto bad;
        field->bytes = reader->data + reader->pos;
        field->len = (size_t) len;
        reader->pos += (size_t) len;
        return true;
    }
    default:
        /* groups (3, 4) are not in this protocol */
        goto bad;
    }
bad:
    reader->error = true;
    return false;
}

char *
car_pb_field_string (const CarPbField *field)
{
    if (field->wire != CAR_PB_BYTES || !g_utf8_validate ((const char *) field->bytes, (gssize) field->len, NULL))
        return NULL;
    return g_strndup ((const char *) field->bytes, field->len);
}
