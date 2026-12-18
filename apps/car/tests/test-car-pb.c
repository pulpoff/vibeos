/* The protocol buffers wire format (car-pb.c). */
#include "car-pb.h"

#include <string.h>

static void
test_varints (void)
{
    static const struct {
        uint64_t value;
        guint len;
    } cases[] = { { 0, 1 }, { 1, 1 }, { 127, 1 }, { 128, 2 }, { 300, 2 }, { 16383, 2 }, { 16384, 3 },
                  { UINT32_MAX, 5 }, { UINT64_MAX, 10 } };
    for (guint i = 0; i < G_N_ELEMENTS (cases); i++) {
        g_autoptr (GByteArray) b = g_byte_array_new ();
        car_pb_put_uint (b, 3, cases[i].value);
        g_assert_cmpuint (b->len, ==, 1 + cases[i].len);
        CarPbReader r;
        CarPbField f;
        car_pb_reader_init (&r, b->data, b->len);
        g_assert_true (car_pb_next (&r, &f));
        g_assert_cmpuint (f.number, ==, 3);
        g_assert_cmpint (f.wire, ==, CAR_PB_VARINT);
        g_assert_cmpuint (f.varint, ==, cases[i].value);
        g_assert_false (car_pb_next (&r, &f));
        g_assert_false (r.error);
    }
    /* 300 is ac 02, as the format's own example has it */
    g_autoptr (GByteArray) b = g_byte_array_new ();
    car_pb_put_varint (b, 300);
    g_assert_cmpuint (b->len, ==, 2);
    g_assert_cmphex (b->data[0], ==, 0xac);
    g_assert_cmphex (b->data[1], ==, 0x02);
}

static void
test_negative (void)
{
    /* an int32 of -3 (a refused authentication) is ten bytes on the wire */
    g_autoptr (GByteArray) b = g_byte_array_new ();
    car_pb_put_int (b, 1, -3);
    g_assert_cmpuint (b->len, ==, 11);
    CarPbReader r;
    CarPbField f;
    car_pb_reader_init (&r, b->data, b->len);
    g_assert_true (car_pb_next (&r, &f));
    g_assert_cmpint (car_pb_field_int (&f), ==, -3);
    g_assert_cmpint ((int) f.varint, ==, -3);
}

static void
test_nested (void)
{
    g_autoptr (GByteArray) inner = g_byte_array_new ();
    car_pb_put_uint (inner, 1, 800);
    car_pb_put_uint (inner, 2, 480);
    g_autoptr (GByteArray) outer = g_byte_array_new ();
    car_pb_put_string (outer, 4, "VibeOS");
    car_pb_put_message (outer, 2, inner);
    car_pb_put_bool (outer, 7, true);

    CarPbReader r;
    CarPbField f;
    car_pb_reader_init (&r, outer->data, outer->len);
    g_assert_true (car_pb_next (&r, &f));
    g_autofree char *label = car_pb_field_string (&f);
    g_assert_cmpstr (label, ==, "VibeOS");
    g_assert_true (car_pb_next (&r, &f));
    g_assert_cmpuint (f.number, ==, 2);
    g_assert_cmpuint (f.len, ==, inner->len);
    CarPbReader nr;
    CarPbField nf;
    car_pb_reader_init (&nr, f.bytes, f.len);
    g_assert_true (car_pb_next (&nr, &nf));
    g_assert_cmpuint (nf.varint, ==, 800);
    g_assert_true (car_pb_next (&nr, &nf));
    g_assert_cmpuint (nf.varint, ==, 480);
    g_assert_true (car_pb_next (&r, &f));
    g_assert_cmpuint (f.number, ==, 7);
    g_assert_cmpuint (f.varint, ==, 1);
    g_assert_false (car_pb_next (&r, &f));
}

static void
test_fixed (void)
{
    /* fixed 32 and 64 are little-endian */
    static const uint8_t data[] = { (1 << 3) | 5, 0x78, 0x56, 0x34, 0x12, (2 << 3) | 1, 1, 0, 0, 0, 0, 0, 0, 0x80 };
    CarPbReader r;
    CarPbField f;
    car_pb_reader_init (&r, data, sizeof data);
    g_assert_true (car_pb_next (&r, &f));
    g_assert_cmphex (f.varint, ==, 0x12345678);
    g_assert_true (car_pb_next (&r, &f));
    g_assert_cmphex (f.varint, ==, 0x8000000000000001ull);
    g_assert_false (car_pb_next (&r, &f));
    g_assert_false (r.error);
}

static void
test_bad (void)
{
    CarPbReader r;
    CarPbField f;
    /* a length past the end */
    static const uint8_t past[] = { (1 << 3) | 2, 5, 'a', 'b' };
    car_pb_reader_init (&r, past, sizeof past);
    g_assert_false (car_pb_next (&r, &f));
    g_assert_true (r.error);
    /* a varint cut off */
    static const uint8_t cut[] = { (1 << 3), 0x80 };
    car_pb_reader_init (&r, cut, sizeof cut);
    g_assert_false (car_pb_next (&r, &f));
    g_assert_true (r.error);
    /* field number 0 */
    static const uint8_t zero[] = { 0, 1 };
    car_pb_reader_init (&r, zero, sizeof zero);
    g_assert_false (car_pb_next (&r, &f));
    g_assert_true (r.error);
    /* a group (wire type 3) */
    static const uint8_t group[] = { (1 << 3) | 3 };
    car_pb_reader_init (&r, group, sizeof group);
    g_assert_false (car_pb_next (&r, &f));
    g_assert_true (r.error);
    /* invalid UTF-8 is not a string */
    static const uint8_t latin[] = { (1 << 3) | 2, 2, 0xff, 0xfe };
    car_pb_reader_init (&r, latin, sizeof latin);
    g_assert_true (car_pb_next (&r, &f));
    g_assert_null (car_pb_field_string (&f));
}

int
main (int argc, char **argv)
{
    g_test_init (&argc, &argv, NULL);
    g_test_add_func ("/pb/varints", test_varints);
    g_test_add_func ("/pb/negative", test_negative);
    g_test_add_func ("/pb/nested", test_nested);
    g_test_add_func ("/pb/fixed", test_fixed);
    g_test_add_func ("/pb/bad", test_bad);
    return g_test_run ();
}
