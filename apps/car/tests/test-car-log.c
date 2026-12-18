/* The connection log (car-log.c): what stays out of it. */
#include "car-log.h"
#include "car-pb.h"

#include <string.h>

static void
check (const char *in, const char *want)
{
    g_autofree char *out = car_log_scrub (in);
    g_assert_cmpstr (out, ==, want);
}

static void
test_scrub (void)
{
    /* phone numbers, as people write them */
    check ("call +49 170 1234567 now", "call [number] now");
    check ("0170-1234567", "[number]");
    check ("(555) 123-4567", "[number]");
    check ("+44 20 7946 0958.", "[number].");
    check ("number 5551234567", "number [number]");
    /* what the log itself writes stays */
    check ("---- 2026-12-17: a new connection", "---- 2026-12-17: a new connection");
    check ("   12.345 video: 1280x720, 160 dpi", "   12.345 video: 1280x720, 160 dpi");
    check ("auth complete: status -3", "auth complete: status -3");
    check ("System: Linux 6.12.48+deb13-amd64 x86_64", "System: Linux 6.12.48+deb13-amd64 x86_64");
    check ("head unit at 192.168.100.20", "head unit at 192.168.100.20");
    /* lists are written with commas, which do not join numbers */
    check ("keys 84, 231, 65536, 65537", "keys 84, 231, 65536, 65537");
    /* numbers joined by spaces could be a phone number, and go */
    check ("keys 84 231 65536 65537", "keys [number]");
    /* a long number inside a word is not a phone number's start */
    check ("build abc1234567890", "build abc1234567890");
}

static void
test_shape (void)
{
    g_autoptr (GByteArray) inner = g_byte_array_new ();
    car_pb_put_uint (inner, 1, 800);
    g_autoptr (GByteArray) b = g_byte_array_new ();
    car_pb_put_uint (b, 1, 5);
    car_pb_put_message (b, 3, inner);
    car_pb_put_string (b, 4, "+49 170 1234567");
    g_autofree char *shape = car_log_shape (b->data, b->len);
    /* the values are not in it; the string reads as bytes */
    g_assert_cmpstr (shape, ==, "1:v 3:{1:v} 4:b(15)");
}

static void
test_text (void)
{
    CarLog *log = car_log_new ();
    car_log_begin (log, "TCP");
    car_log_add (log, "a caller +1 555 123 4567 rang");
    g_autofree char *text = car_log_text (log);
    g_assert_nonnull (strstr (text, "VibeOS Car"));
    g_assert_nonnull (strstr (text, "a new connection, TCP"));
    g_assert_nonnull (strstr (text, "a caller [number] rang"));
    g_assert_null (strstr (text, "4567"));
    car_log_free (log);
}

int
main (int argc, char **argv)
{
    g_test_init (&argc, &argv, NULL);
    g_test_add_func ("/log/scrub", test_scrub);
    g_test_add_func ("/log/shape", test_shape);
    g_test_add_func ("/log/text", test_text);
    return g_test_run ();
}
