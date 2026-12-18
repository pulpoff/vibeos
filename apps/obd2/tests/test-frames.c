/* Reading adapters' replies: headers on and off, CAN's long messages, the older buses, the error words */
#include "obd-frames.h"

#include <string.h>

static void
test_can_single (void)
{
  g_autoptr (ObdReply) r = obd_reply_parse ("7E8 06 41 00 BE 3F A8 13 \r7E9 06 41 00 80 08 00 01 \r\r",
                                            OBD_PROTO_CAN_11_500, TRUE, NULL);
  const ObdMessage *m;
  guint32 ecus[4];

  g_assert_null (r->error);
  g_assert_cmpuint (r->messages->len, ==, 2);
  m = obd_reply_find (r, 0x01, 0x00, 0x7e8);
  g_assert_nonnull (m);
  g_assert_cmpuint (m->len, ==, 6);
  g_assert_cmpuint (m->data[2], ==, 0xbe);
  g_assert_cmpint (obd_reply_ecus (r, 0x01, ecus, 4), ==, 2);
  g_assert_cmpuint (ecus[1], ==, 0x7e9);
}

static void
test_can_padded_and_tight (void)
{
  /* all eight bytes shown (padding after the length), and no spaces at all */
  g_autoptr (ObdReply) r = obd_reply_parse ("7E8 03 41 0D 32 AA AA AA AA\r", OBD_PROTO_CAN_11_500, TRUE, NULL);
  g_autoptr (ObdReply) t = obd_reply_parse ("7E803410D32\r", OBD_PROTO_CAN_11_500, TRUE, NULL);
  const ObdMessage *m = obd_reply_find (r, 0x01, 0x0d, 0);

  g_assert_nonnull (m);
  g_assert_cmpuint (m->len, ==, 3);
  g_assert_cmpuint (m->data[2], ==, 0x32);
  m = obd_reply_find (t, 0x01, 0x0d, 0x7e8);
  g_assert_nonnull (m);
  g_assert_cmpuint (m->len, ==, 3);
}

static const char *vin_can =
  "7E8 10 14 49 02 01 56 42 44\r"
  "7E8 21 45 4D 30 43 41 52 31\r"
  "7E8 22 4E 31 32 33 34 35 36\r\r";

static void
test_can_multi (void)
{
  g_autoptr (ObdReply) r = obd_reply_parse (vin_can, OBD_PROTO_CAN_11_500, TRUE, NULL);
  g_autoptr (GBytes) vin = NULL;

  g_assert_cmpuint (r->messages->len, ==, 1);
  vin = obd_reply_info (r, 0x02, 0x7e8, TRUE);
  g_assert_nonnull (vin);
  g_assert_cmpuint (g_bytes_get_size (vin), ==, 17);
  g_assert_cmpmem (g_bytes_get_data (vin, NULL), 17, "VBDEM0CAR1N123456", 17);
}

static void
test_can_multi_interleaved (void)
{
  /* two ECUs' long messages mixed, as they come on the bus */
  g_autoptr (ObdReply) r = obd_reply_parse ("7E8 10 0A 49 0A 01 45 43 4D\r"
                                            "7E9 10 0A 49 0A 01 54 43 4D\r"
                                            "7E8 21 00 2D 45 4E 47\r"
                                            "7E9 21 00 2D 54 52 41\r", OBD_PROTO_CAN_11_500, TRUE, NULL);
  g_autoptr (GBytes) e = NULL, t = NULL;

  g_assert_cmpuint (r->messages->len, ==, 2);
  e = obd_reply_info (r, 0x0a, 0x7e8, TRUE);
  t = obd_reply_info (r, 0x0a, 0x7e9, TRUE);
  g_assert_cmpmem (g_bytes_get_data (e, NULL), 7, "ECM\0-EN", 7);
  g_assert_cmpmem (g_bytes_get_data (t, NULL), 7, "TCM\0-TR", 7);
}

static void
test_can_headers_off (void)
{
  g_autoptr (ObdReply) r = obd_reply_parse ("014\r0: 49 02 01 56 42 44\r1: 45 4D 30 43 41 52 31\r"
                                            "2: 4E 31 32 33 34 35 36\r\r", OBD_PROTO_CAN_11_500, FALSE, NULL);
  g_autoptr (ObdReply) s = obd_reply_parse ("41 0C 1A F8 \r", OBD_PROTO_CAN_11_500, FALSE, NULL);
  g_autoptr (GBytes) vin = NULL;

  g_assert_cmpuint (r->messages->len, ==, 1);
  vin = obd_reply_info (r, 0x02, 0, TRUE);
  g_assert_cmpmem (g_bytes_get_data (vin, NULL), 17, "VBDEM0CAR1N123456", 17);
  g_assert_nonnull (obd_reply_find (s, 0x01, 0x0c, 0));
}

static void
test_29bit (void)
{
  g_autoptr (ObdReply) r = obd_reply_parse ("18 DA F1 10 04 41 0C 1A F8\r", OBD_PROTO_CAN_29_500, TRUE, NULL);
  const ObdMessage *m = obd_reply_find (r, 0x01, 0x0c, 0x18daf110);

  g_assert_nonnull (m);
  g_assert_cmpuint (m->len, ==, 4);
}

static void
test_iso9141 (void)
{
  /* the VIN in five numbered messages, each with its header and checksum */
  g_autoptr (ObdReply) r = obd_reply_parse ("48 6B 10 49 02 01 00 00 00 56 00\r"
                                            "48 6B 10 49 02 02 42 44 45 4D 00\r"
                                            "48 6B 10 49 02 03 30 43 41 52 00\r"
                                            "48 6B 10 49 02 04 31 4E 31 32 00\r"
                                            "48 6B 10 49 02 05 33 34 35 36 00\r", OBD_PROTO_ISO9141, TRUE, NULL);
  g_autoptr (GBytes) vin = obd_reply_info (r, 0x02, 0x10, FALSE);
  g_autoptr (ObdReply) dtc = obd_reply_parse ("48 6B 10 43 03 01 04 20 00 00 C3\r", OBD_PROTO_ISO9141, TRUE, NULL);
  g_autoptr (GBytes) codes = obd_reply_dtc_bytes (dtc, 0x03, 0x10);

  g_assert_cmpuint (g_bytes_get_size (vin), ==, 20);
  g_assert_cmpmem ((const char *) g_bytes_get_data (vin, NULL) + 3, 17, "VBDEM0CAR1N123456", 17);
  g_assert_cmpuint (g_bytes_get_size (codes), ==, 6);
}

static void
test_errors (void)
{
  g_autoptr (ObdReply) a = obd_reply_parse ("SEARCHING...\rUNABLE TO CONNECT\r\r", OBD_PROTO_AUTO, TRUE, NULL);
  g_autoptr (ObdReply) b = obd_reply_parse ("NO DATA\r\r", OBD_PROTO_CAN_11_500, TRUE, NULL);
  g_autoptr (ObdReply) c = obd_reply_parse ("BUS INIT: ...ERROR\r", OBD_PROTO_ISO9141, TRUE, NULL);
  g_autoptr (ObdReply) d = obd_reply_parse ("0100\rSEARCHING...\r7E8 06 41 00 BE 3F A8 13\r", OBD_PROTO_AUTO, TRUE,
                                            "0100");
  g_autoptr (ObdReply) e = obd_reply_parse ("7E8 03 7F 01 12\r", OBD_PROTO_CAN_11_500, TRUE, NULL);
  g_autoptr (ObdReply) f = obd_reply_parse ("?\r", OBD_PROTO_CAN_11_500, TRUE, NULL);

  g_assert_cmpstr (a->error, ==, "UNABLE TO CONNECT");
  g_assert_cmpstr (b->error, ==, "NO DATA");
  g_assert_cmpstr (c->error, ==, "BUS ERROR");
  g_assert_null (d->error);
  g_assert_nonnull (obd_reply_find (d, 0x01, 0x00, 0x7e8));      /* the bus told by the header */
  g_assert_null (obd_reply_find (e, 0x01, -1, 0));                /* a negative reply */
  g_assert_cmpstr (f->error, ==, "?");
  g_assert_cmpint (obd_proto_from_dpn ("A6"), ==, 6);
  g_assert_cmpint (obd_proto_from_dpn ("3"), ==, 3);
  g_assert_cmpint (obd_proto_from_dpn ("AA"), ==, 10);
  g_assert_cmpint (obd_proto_from_dpn ("?"), ==, -1);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/frames/can-single", test_can_single);
  g_test_add_func ("/frames/can-padded", test_can_padded_and_tight);
  g_test_add_func ("/frames/can-multi", test_can_multi);
  g_test_add_func ("/frames/can-interleaved", test_can_multi_interleaved);
  g_test_add_func ("/frames/can-headers-off", test_can_headers_off);
  g_test_add_func ("/frames/29bit", test_29bit);
  g_test_add_func ("/frames/iso9141", test_iso9141);
  g_test_add_func ("/frames/errors", test_errors);
  return g_test_run ();
}
