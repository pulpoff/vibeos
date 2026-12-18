/* The adapter in software answers as an ELM327 does, and its replies read back as the car it plays */
#include "obd-dtc.h"
#include "obd-frames.h"
#include "obd-pid.h"
#include "obd-sim.h"

#include <string.h>

/* the reply without the echo and the prompt */
static char *
ask (ObdSim *sim, const char *cmd, double now)
{
  char *r = obd_sim_command (sim, cmd, now, NULL);
  g_assert_true (g_str_has_suffix (r, ">"));
  r[strlen (r) - 1] = 0;
  return r;
}

static void
setup (ObdSim *sim)
{
  g_free (ask (sim, "ATZ", 0));
  g_free (ask (sim, "ATE0", 0));
  g_free (ask (sim, "ATL0", 0));
  g_free (ask (sim, "ATH1", 0));
}

static void
test_at (void)
{
  g_autoptr (ObdSim) sim = obd_sim_new (NULL);
  g_autofree char *z = ask (sim, "ATZ", 0), *e = NULL, *i = NULL, *x = NULL, *dpn = NULL, *rv = NULL;

  g_assert_nonnull (strstr (z, "ELM327 v1.5"));
  g_assert_true (g_str_has_prefix (z, "ATZ\r"));                 /* the echo, on after a reset */
  e = ask (sim, "ATE0", 0);
  g_assert_nonnull (strstr (e, "OK"));
  i = ask (sim, "ATI", 0);
  g_assert_true (g_str_has_prefix (i, "ELM327"));                /* no echo now */
  x = ask (sim, "ATXYZ", 0);
  g_assert_true (g_str_has_prefix (x, "?"));
  dpn = ask (sim, "ATDPN", 0);
  g_assert_true (g_str_has_prefix (dpn, "A0"));
  rv = ask (sim, "ATRV", 0);
  g_assert_true (g_str_has_prefix (rv, "14.1V"));
}

static void
test_can (void)
{
  g_autoptr (ObdSim) sim = obd_sim_new (&(ObdSimOptions) { .transmission = TRUE });
  g_autofree char *first = NULL, *rpm = NULL, *vin = NULL, *dpn = NULL, *multi = NULL, *none = NULL;
  g_autoptr (ObdReply) r = NULL, v = NULL, mr = NULL, nr = NULL;
  g_autoptr (GBytes) vb = NULL;
  const ObdMessage *m;
  guint32 ecus[4];
  guint delay;

  setup (sim);
  g_free (obd_sim_command (sim, "0100", 0, &delay));
  g_assert_cmpuint (delay, >=, 900);                             /* the search takes its time */
  dpn = ask (sim, "ATDPN", 0);
  g_assert_true (g_str_has_prefix (dpn, "A6"));
  first = ask (sim, "0100", 0);
  r = obd_reply_parse (first, OBD_PROTO_CAN_11_500, TRUE, NULL);
  g_assert_cmpint (obd_reply_ecus (r, 0x01, ecus, 4), ==, 2);

  rpm = ask (sim, "010C", 30);                                   /* cruising */
  r = (obd_reply_free (r), obd_reply_parse (rpm, OBD_PROTO_CAN_11_500, TRUE, NULL));
  m = obd_reply_find (r, 0x01, 0x0c, 0x7e8);
  g_assert_nonnull (m);
  g_assert_cmpfloat_with_epsilon (obd_sensor_decode (obd_sensor_find (OBD_SENSOR_ID (1, 0x0c, 0)), m->data + 2,
                                                     m->len - 2), obd_sim_rpm (sim, 30), 0.25);

  vin = ask (sim, "0902", 0);
  v = obd_reply_parse (vin, OBD_PROTO_CAN_11_500, TRUE, NULL);
  vb = obd_reply_info (v, 0x02, 0x7e8, TRUE);
  g_assert_cmpmem (g_bytes_get_data (vb, NULL), g_bytes_get_size (vb), obd_sim_vin (), 17);

  /* several PIDs in one request: one message with each PID and its bytes */
  multi = ask (sim, "010C0D05", 30);
  mr = obd_reply_parse (multi, OBD_PROTO_CAN_11_500, TRUE, NULL);
  m = obd_reply_find (mr, 0x01, 0x0c, 0x7e8);
  g_assert_nonnull (m);
  g_assert_cmpuint (m->len, ==, 1 + 3 + 2 + 2);
  g_assert_cmpuint (m->data[4], ==, 0x0d);

  none = ask (sim, "0123", 0);
  nr = obd_reply_parse (none, OBD_PROTO_CAN_11_500, TRUE, NULL);
  g_assert_cmpstr (nr->error, ==, "NO DATA");
}

static void
test_codes (void)
{
  g_autoptr (ObdSim) sim = obd_sim_new (&(ObdSimOptions) { .transmission = TRUE });
  g_autofree char *stored = NULL, *after = NULL, *perm = NULL, *clear = NULL, *mon = NULL;
  g_autoptr (ObdReply) r = NULL, a = NULL, p = NULL, mr = NULL;
  g_autoptr (GBytes) b = NULL, ab = NULL, pb = NULL;
  g_auto (GStrv) codes = NULL, left = NULL, permanent = NULL;

  setup (sim);
  stored = ask (sim, "03", 0);
  r = obd_reply_parse (stored, OBD_PROTO_CAN_11_500, TRUE, NULL);
  b = obd_reply_dtc_bytes (r, 0x03, 0x7e8);
  codes = obd_dtc_list_parse (g_bytes_get_data (b, NULL), g_bytes_get_size (b), TRUE);
  g_assert_cmpuint (g_strv_length (codes), ==, 2);
  g_assert_cmpstr (codes[0], ==, "P0301");

  clear = ask (sim, "04", 0);
  g_assert_nonnull (strstr (clear, "44"));
  after = ask (sim, "03", 0);
  a = obd_reply_parse (after, OBD_PROTO_CAN_11_500, TRUE, NULL);
  ab = obd_reply_dtc_bytes (a, 0x03, 0x7e8);
  left = obd_dtc_list_parse (g_bytes_get_data (ab, NULL), g_bytes_get_size (ab), TRUE);
  g_assert_cmpuint (g_strv_length (left), ==, 0);
  perm = ask (sim, "0A", 0);
  p = obd_reply_parse (perm, OBD_PROTO_CAN_11_500, TRUE, NULL);
  pb = obd_reply_dtc_bytes (p, 0x0a, 0x7e8);
  permanent = obd_dtc_list_parse (g_bytes_get_data (pb, NULL), g_bytes_get_size (pb), TRUE);
  g_assert_cmpuint (g_strv_length (permanent), ==, 1);           /* the permanent code stays */

  mon = ask (sim, "0101", 0);
  mr = obd_reply_parse (mon, OBD_PROTO_CAN_11_500, TRUE, NULL);
  g_assert_cmpuint (obd_reply_find (mr, 0x01, 0x01, 0x7e8)->data[2], ==, 0x00);   /* the light off, no codes */
}

static void
test_iso9141 (void)
{
  g_autoptr (ObdSim) sim = obd_sim_new (&(ObdSimOptions) { .protocol = OBD_PROTO_ISO9141 });
  g_autofree char *vin = NULL, *dtc = NULL, *wrong = NULL;
  g_autoptr (ObdReply) v = NULL, d = NULL, w = NULL;
  g_autoptr (GBytes) vb = NULL, db = NULL;
  guint delay;

  setup (sim);
  g_free (obd_sim_command (sim, "0100", 0, &delay));
  g_assert_cmpuint (delay, >=, 2500);                            /* 5-baud init is slow */
  vin = ask (sim, "0902", 0);
  v = obd_reply_parse (vin, OBD_PROTO_ISO9141, TRUE, NULL);
  vb = obd_reply_info (v, 0x02, 0x10, FALSE);
  g_assert_cmpuint (g_bytes_get_size (vb), ==, 20);
  g_assert_cmpmem ((const char *) g_bytes_get_data (vb, NULL) + 3, 17, obd_sim_vin (), 17);
  dtc = ask (sim, "03", 0);
  d = obd_reply_parse (dtc, OBD_PROTO_ISO9141, TRUE, NULL);
  db = obd_reply_dtc_bytes (d, 0x03, 0x10);
  g_assert_cmpuint (g_bytes_get_size (db), ==, 6);

  /* a CAN protocol set on a car that has none */
  g_free (ask (sim, "ATSP6", 0));
  wrong = ask (sim, "0100", 0);
  w = obd_reply_parse (wrong, OBD_PROTO_CAN_11_500, TRUE, NULL);
  g_assert_nonnull (w->error);
}

static void
test_headers_off_and_feed (void)
{
  g_autoptr (ObdSim) sim = obd_sim_new (NULL);
  g_autofree char *vin = NULL, *both = NULL;
  g_autoptr (ObdReply) v = NULL;
  g_autoptr (GBytes) vb = NULL;

  g_free (ask (sim, "ATE0", 0));
  vin = ask (sim, "0902", 0);
  v = obd_reply_parse (vin, OBD_PROTO_CAN_11_500, FALSE, NULL);
  vb = obd_reply_info (v, 0x02, 0, TRUE);
  g_assert_cmpmem (g_bytes_get_data (vb, NULL), g_bytes_get_size (vb), obd_sim_vin (), 17);
  /* bytes as a stream: nothing until the CR, then both replies */
  g_assert_null (obd_sim_feed (sim, "AT", 2, 0, NULL));
  both = obd_sim_feed (sim, "I\rATRV\r", 7, 0, NULL);
  g_assert_nonnull (strstr (both, "ELM327"));
  g_assert_nonnull (strstr (both, "14.1V"));
}

static void
test_mode06_and_freeze (void)
{
  g_autoptr (ObdSim) sim = obd_sim_new (NULL);
  g_autofree char *sup = NULL, *mid = NULL, *ff = NULL;
  g_autoptr (ObdReply) s = NULL, m = NULL, f = NULL;
  const ObdMessage *msg;

  setup (sim);
  sup = ask (sim, "0600", 0);
  s = obd_reply_parse (sup, OBD_PROTO_CAN_11_500, TRUE, NULL);
  msg = obd_reply_find (s, 0x06, 0x00, 0x7e8);
  g_assert_nonnull (msg);
  g_assert_cmpuint (msg->len, ==, 6);
  mid = ask (sim, "0621", 0);
  m = obd_reply_parse (mid, OBD_PROTO_CAN_11_500, TRUE, NULL);
  msg = obd_reply_find (m, 0x06, 0x21, 0x7e8);
  g_assert_nonnull (msg);
  g_assert_cmpuint ((msg->len - 1) % 9, ==, 0);
  ff = ask (sim, "020200", 0);
  f = obd_reply_parse (ff, OBD_PROTO_CAN_11_500, TRUE, NULL);
  msg = obd_reply_find (f, 0x02, 0x02, 0x7e8);
  g_assert_nonnull (msg);
  g_assert_cmpuint (msg->data[3], ==, 0x03);                     /* P0301 caused it */
  g_assert_cmpuint (msg->data[4], ==, 0x01);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/sim/at", test_at);
  g_test_add_func ("/sim/can", test_can);
  g_test_add_func ("/sim/codes", test_codes);
  g_test_add_func ("/sim/iso9141", test_iso9141);
  g_test_add_func ("/sim/headers-off", test_headers_off_and_feed);
  g_test_add_func ("/sim/mode06-freeze", test_mode06_and_freeze);
  return g_test_run ();
}
