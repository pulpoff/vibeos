/* The whole connection, end to end, against the adapter in software: over the Demo's socket pair, over TCP (a Wi-Fi
 * adapter) and over a pseudo-terminal (a USB one); on CAN and on ISO 9141; reading values, codes, the freeze frame,
 * the identifiers, the monitors' tests; clearing codes; the car that does not answer and the adapter that does not */
#define _GNU_SOURCE
#include "obd-dtc.h"
#include "obd-session.h"

#include <fcntl.h>
#include <gio/gunixinputstream.h>
#include <gio/gunixoutputstream.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

static GMainLoop *loop;

static gboolean
give_up (gpointer data)
{
  g_error ("the test took too long: %s", (const char *) data);
  return G_SOURCE_REMOVE;
}

static void
on_state (ObdSession *s, gpointer data)
{
  ObdState st = obd_session_get_state (s);
  if (st == OBD_STATE_CONNECTED || st == OBD_STATE_DISCONNECTED)
    g_main_loop_quit (loop);
}

/* connects and waits; TRUE when connected */
static gboolean
connect_to (ObdSession *s, const ObdConnection *c)
{
  gulong h = g_signal_connect (s, "state-changed", G_CALLBACK (on_state), NULL);
  guint t = g_timeout_add_seconds (60, give_up, (gpointer) "connecting");

  obd_session_connect (s, c);
  g_main_loop_run (loop);
  g_source_remove (t);
  g_signal_handler_disconnect (s, h);
  return obd_session_get_state (s) == OBD_STATE_CONNECTED;
}

static int rounds;

static void
on_values (ObdSession *s, gpointer data)
{
  if (--rounds <= 0)
    g_main_loop_quit (loop);
}

static void
wait_values (ObdSession *s, int n)
{
  gulong h = g_signal_connect (s, "values-changed", G_CALLBACK (on_values), NULL);
  guint t = g_timeout_add_seconds (60, give_up, (gpointer) "values");
  rounds = n;
  g_main_loop_run (loop);
  g_source_remove (t);
  g_signal_handler_disconnect (s, h);
}

static GAsyncResult *result;

static void
done (GObject *source, GAsyncResult *r, gpointer data)
{
  result = g_object_ref (r);
  g_main_loop_quit (loop);
}

static GAsyncResult *
wait_result (void)
{
  guint t = g_timeout_add_seconds (60, give_up, (gpointer) "a read");
  g_clear_object (&result);
  g_main_loop_run (loop);
  g_source_remove (t);
  return result;
}

static gboolean
has_code (ObdCodes *codes, const char *code, ObdCodeKind kind, guint32 ecu)
{
  for (guint i = 0; i < codes->codes->len; i++) {
    ObdCode *c = &g_array_index (codes->codes, ObdCode, i);
    if (!strcmp (c->code, code) && c->kind == kind && (!ecu || c->ecu == ecu))
      return TRUE;
  }
  return FALSE;
}

static GPtrArray *sent;

static void
on_traffic (ObdSession *s, gboolean out, const char *text, gpointer data)
{
  if (out)
    g_ptr_array_add (sent, g_strdup (text));
}

static void
test_demo (void)
{
  g_autoptr (ObdSession) s = obd_session_new ();
  ObdConnection c = { .link = { .kind = OBD_LINK_DEMO }, .mode = OBD_ADAPTER_STANDARD };
  g_autoptr (GPtrArray) sensors = NULL;
  g_autoptr (ObdCodes) codes = NULL, after = NULL;
  g_autoptr (ObdFreezeFrame) frame = NULL;
  g_autoptr (ObdVehicleInfo) info = NULL;
  g_autoptr (GArray) tests = NULL;
  g_autoptr (GError) error = NULL;
  gboolean rpm_found = FALSE, failing = FALSE;
  const guint32 *ecus;
  int n;

  g_assert_true (connect_to (s, &c));
  g_assert_true (obd_session_is_demo (s));
  g_assert_cmpstr (obd_session_get_adapter (s), ==, "ELM327 v1.5");
  g_assert_cmpint (obd_session_get_protocol (s), ==, OBD_PROTO_CAN_11_500);
  ecus = obd_session_get_ecus (s, &n);
  g_assert_cmpint (n, ==, 2);
  g_assert_cmpuint (ecus[0], ==, 0x7e8);
  g_assert_cmpuint (ecus[1], ==, 0x7e9);
  g_assert_true (obd_session_supports (s, 0x0c));
  g_assert_true (obd_session_supports (s, 0xa6));        /* found in the ranges after 0x20 */
  g_assert_true (obd_session_supports (s, 0xa4));        /* the transmission's */
  g_assert_false (obd_session_supports (s, 0x0a));
  g_assert_cmpfloat_with_epsilon (obd_session_value (s, OBD_APP_ID (OBD_APP_VOLTAGE)), 14.1, 1e-9);
  sensors = obd_session_sensors (s);
  for (guint i = 0; i < sensors->len; i++)
    rpm_found |= ((const ObdSensor *) sensors->pdata[i])->id == OBD_SENSOR_ID (1, 0x0c, 0);
  g_assert_true (rpm_found);

  /* values */
  obd_session_watch (s, OBD_SENSOR_ID (1, 0x0c, 0));
  obd_session_watch (s, OBD_SENSOR_ID (1, 0x05, 0));
  obd_session_watch (s, OBD_APP_ID (OBD_APP_CONSUMPTION));
  wait_values (s, 12);
  g_assert_cmpfloat (obd_session_value (s, OBD_SENSOR_ID (1, 0x0c, 0)), >, 500);
  g_assert_cmpfloat (obd_session_value (s, OBD_SENSOR_ID (1, 0x05, 0)), >=, 19);
  g_assert_true (isfinite (obd_session_value (s, OBD_APP_ID (OBD_APP_FUEL_RATE))));
  {
    const float *t, *v;
    int start, size;
    g_assert_cmpint (obd_session_history (s, OBD_SENSOR_ID (1, 0x0c, 0), &t, &v, &start, &size), >=, 2);
  }
  g_assert_cmpfloat (obd_session_rate (s), >, 1);

  /* codes */
  obd_session_read_codes (s, NULL, done, NULL);
  codes = obd_session_read_codes_finish (s, wait_result (), &error);
  g_assert_no_error (error);
  g_assert_true (codes->mil);
  g_assert_cmpint (codes->count, ==, 2);
  g_assert_true (has_code (codes, "P0301", OBD_CODE_STORED, 0x7e8));
  g_assert_true (has_code (codes, "P0420", OBD_CODE_STORED, 0x7e8));
  g_assert_true (has_code (codes, "P0715", OBD_CODE_STORED, 0x7e9));
  g_assert_true (has_code (codes, "P0171", OBD_CODE_PENDING, 0x7e8));
  g_assert_true (has_code (codes, "P0420", OBD_CODE_PERMANENT, 0x7e8));
  g_assert_cmpuint (codes->codes->len, ==, 5);

  /* the freeze frame */
  obd_session_read_freeze (s, NULL, done, NULL);
  frame = obd_session_read_freeze_finish (s, wait_result (), &error);
  g_assert_no_error (error);
  g_assert_cmpstr (frame->code, ==, "P0301");
  {
    gboolean rpm = FALSE;
    for (guint i = 0; i < frame->values->len; i++) {
      ObdFrameValue *v = &g_array_index (frame->values, ObdFrameValue, i);
      if (v->id == OBD_SENSOR_ID (1, 0x0c, 0)) {
        g_assert_cmpfloat_with_epsilon (v->value, 2400, 0.5);
        rpm = TRUE;
      }
    }
    g_assert_true (rpm);
    g_assert_cmpuint (frame->values->len, >=, 8);
  }

  /* the identifiers and the monitors */
  obd_session_read_info (s, NULL, done, NULL);
  info = obd_session_read_info_finish (s, wait_result (), &error);
  g_assert_no_error (error);
  g_assert_cmpstr (info->vin, ==, obd_sim_vin ());
  g_assert_cmpuint (info->ecus->len, ==, 2);
  {
    ObdEcuInfo *e = info->ecus->pdata[0], *t = info->ecus->pdata[1];
    g_assert_cmpuint (e->ecu, ==, 0x7e8);
    g_assert_cmpstr (e->name, ==, "ECM-EngineControl");
    g_assert_cmpstr (t->name, ==, "TCM-TransmissionCtl");
    g_assert_nonnull (e->calibrations);
    g_assert_cmpstr (e->calibrations[0], ==, "VIBEOBD2SIM0001");
    g_assert_cmpstr (e->cvns[0], ==, "1A2B3C4D");
    g_assert_true (e->has_since_clear);
    g_assert_true (e->has_this_cycle);
    g_assert_true (e->since_clear.mil);
    g_assert_nonnull (e->obd_standard);
    g_assert_cmpint (e->n_pids, >, 30);
  }

  /* the monitors' tests */
  obd_session_read_tests (s, NULL, done, NULL);
  tests = obd_session_read_tests_finish (s, wait_result (), &error);
  g_assert_no_error (error);
  g_assert_cmpuint (tests->len, >=, 10);
  for (guint i = 0; i < tests->len; i++) {
    ObdTestResult *r = &g_array_index (tests, ObdTestResult, i);
    if (r->mid == 0x21 && !r->passed)
      failing = TRUE;
  }
  g_assert_true (failing);

  /* clearing: the stored and pending codes go, the permanent one stays */
  obd_session_clear_codes (s, NULL, done, NULL);
  g_assert_true (obd_session_clear_codes_finish (s, wait_result (), &error));
  g_assert_no_error (error);
  obd_session_read_codes (s, NULL, done, NULL);
  after = obd_session_read_codes_finish (s, wait_result (), &error);
  g_assert_false (after->mil);
  g_assert_cmpuint (after->codes->len, ==, 1);
  g_assert_true (has_code (after, "P0420", OBD_CODE_PERMANENT, 0x7e8));

  /* the values went on meanwhile */
  wait_values (s, 3);
  obd_session_disconnect (s);
  g_assert_cmpint (obd_session_get_state (s), ==, OBD_STATE_DISCONNECTED);
  g_clear_object (&result);
}

static void
test_fast (void)
{
  g_autoptr (ObdSession) s = obd_session_new ();
  ObdConnection c = { .link = { .kind = OBD_LINK_DEMO }, .mode = OBD_ADAPTER_FAST };
  gboolean many = FALSE;

  sent = g_ptr_array_new_with_free_func (g_free);
  g_signal_connect (s, "traffic", G_CALLBACK (on_traffic), NULL);
  g_assert_true (connect_to (s, &c));
  obd_session_watch (s, OBD_SENSOR_ID (1, 0x0c, 0));
  obd_session_watch (s, OBD_SENSOR_ID (1, 0x0d, 0));
  obd_session_watch (s, OBD_SENSOR_ID (1, 0x05, 0));
  obd_session_watch (s, OBD_SENSOR_ID (1, 0x04, 0));
  wait_values (s, 5);
  for (guint i = 0; i < sent->len; i++)
    many |= !strcmp (sent->pdata[i], "0104050C0D1");     /* four PIDs, one ECU has them */
  g_assert_true (many);
  g_assert_cmpfloat (obd_session_value (s, OBD_SENSOR_ID (1, 0x0c, 0)), >, 500);
  g_assert_true (isfinite (obd_session_value (s, OBD_SENSOR_ID (1, 0x0d, 0))));
  g_assert_true (isfinite (obd_session_value (s, OBD_SENSOR_ID (1, 0x04, 0))));
  obd_session_disconnect (s);
  g_ptr_array_unref (g_steal_pointer (&sent));
}

/* a port on this machine */
static guint
listen_local (GSocketService *service)
{
  g_autoptr (GInetAddress) lo = g_inet_address_new_loopback (G_SOCKET_FAMILY_IPV4);
  g_autoptr (GSocketAddress) any = g_inet_socket_address_new (lo, 0);
  g_autoptr (GSocketAddress) bound = NULL;

  g_assert_true (g_socket_listener_add_address (G_SOCKET_LISTENER (service), any, G_SOCKET_TYPE_STREAM,
                                                G_SOCKET_PROTOCOL_TCP, NULL, &bound, NULL));
  return g_inet_socket_address_get_port (G_INET_SOCKET_ADDRESS (bound));
}

/* a Wi-Fi adapter: TCP on this machine, a car on ISO 9141 */
static gboolean
on_incoming (GSocketService *service, GSocketConnection *connection, GObject *source, gpointer data)
{
  obd_sim_serve (obd_sim_new (data), G_IO_STREAM (connection));
  return TRUE;
}

static void
test_tcp_iso9141 (void)
{
  g_autoptr (GSocketService) service = g_socket_service_new ();
  g_autoptr (ObdSession) s = obd_session_new ();
  static ObdSimOptions options = { .protocol = OBD_PROTO_ISO9141 };
  g_autoptr (ObdVehicleInfo) info = NULL;
  g_autoptr (ObdCodes) codes = NULL;
  g_autoptr (GError) error = NULL;
  g_autoptr (GArray) tests = NULL;
  ObdConnection c = { .link = { .kind = OBD_LINK_WIFI, .address = (char *) "127.0.0.1" } };

  c.link.port = listen_local (service);
  g_signal_connect (service, "incoming", G_CALLBACK (on_incoming), &options);
  g_socket_service_start (service);

  g_assert_true (connect_to (s, &c));
  g_assert_cmpint (obd_session_get_protocol (s), ==, OBD_PROTO_ISO9141);
  obd_session_read_info (s, NULL, done, NULL);
  info = obd_session_read_info_finish (s, wait_result (), &error);
  g_assert_no_error (error);
  g_assert_cmpstr (info->vin, ==, obd_sim_vin ());
  g_assert_cmpuint (((ObdEcuInfo *) info->ecus->pdata[0])->ecu, ==, 0x10);
  obd_session_read_codes (s, NULL, done, NULL);
  codes = obd_session_read_codes_finish (s, wait_result (), &error);
  g_assert_true (has_code (codes, "P0301", OBD_CODE_STORED, 0x10));
  g_assert_true (has_code (codes, "P0420", OBD_CODE_STORED, 0x10));
  g_assert_true (has_code (codes, "P0171", OBD_CODE_PENDING, 0x10));
  obd_session_read_tests (s, NULL, done, NULL);
  tests = obd_session_read_tests_finish (s, wait_result (), &error);
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
  obd_session_watch (s, OBD_SENSOR_ID (1, 0x0d, 0));
  wait_values (s, 3);
  g_assert_true (isfinite (obd_session_value (s, OBD_SENSOR_ID (1, 0x0d, 0))));
  obd_session_disconnect (s);
  g_socket_service_stop (service);
  g_clear_object (&result);
}

/* a USB adapter: a pseudo-terminal, a slow adapter, driven the Compatible way */
static void
test_pty (void)
{
  int master = posix_openpt (O_RDWR | O_NOCTTY), keep;
  g_autoptr (ObdSession) s = obd_session_new ();
  ObdConnection c = { .link = { .kind = OBD_LINK_USB }, .mode = OBD_ADAPTER_COMPATIBLE };
  g_autoptr (GInputStream) in = NULL;
  g_autoptr (GOutputStream) out = NULL;
  g_autoptr (GIOStream) io = NULL;
  struct termios t;

  g_assert_cmpint (master, >=, 0);
  g_assert_cmpint (grantpt (master), ==, 0);
  g_assert_cmpint (unlockpt (master), ==, 0);
  c.link.address = ptsname (master);
  /* held open, so that the master end never reads the end of it */
  keep = open (c.link.address, O_RDWR | O_NOCTTY);
  tcgetattr (keep, &t);
  cfmakeraw (&t);
  tcsetattr (keep, TCSANOW, &t);
  in = g_unix_input_stream_new (master, TRUE);
  out = g_unix_output_stream_new (master, FALSE);
  io = g_simple_io_stream_new (in, out);
  obd_sim_serve (obd_sim_new (&(ObdSimOptions) { .delay_ms = 150, .clone = TRUE }), io);

  g_assert_true (connect_to (s, &c));
  g_assert_cmpstr (obd_session_get_adapter (s), ==, "ELM327 v2.1");
  obd_session_watch (s, OBD_SENSOR_ID (1, 0x0c, 0));
  wait_values (s, 2);
  g_assert_cmpfloat (obd_session_value (s, OBD_SENSOR_ID (1, 0x0c, 0)), >, 500);
  obd_session_disconnect (s);
  close (keep);
}

/* a car on another bus than the one set: it does not answer */
static void
test_wrong_protocol (void)
{
  g_autoptr (GSocketService) service = g_socket_service_new ();
  g_autoptr (ObdSession) s = obd_session_new ();
  static ObdSimOptions options = { .protocol = OBD_PROTO_ISO9141 };
  ObdConnection c = { .link = { .kind = OBD_LINK_WIFI, .address = (char *) "127.0.0.1" },
                      .protocol = OBD_PROTO_CAN_11_500 };

  c.link.port = listen_local (service);
  g_signal_connect (service, "incoming", G_CALLBACK (on_incoming), &options);
  g_socket_service_start (service);
  g_assert_false (connect_to (s, &c));
  g_assert_nonnull (strstr (obd_session_get_status (s), "CAN ERROR"));
  g_socket_service_stop (service);
}

/* nothing listens: the connection fails at once, and says so */
static void
test_nobody (void)
{
  g_autoptr (ObdSession) s = obd_session_new ();
  ObdConnection c = { .link = { .kind = OBD_LINK_WIFI, .address = (char *) "127.0.0.1", .port = 1 } };

  g_assert_false (connect_to (s, &c));
  g_assert_true (g_str_has_prefix (obd_session_get_status (s), "Could not connect to the adapter"));
}

/* a peer that takes everything and never answers */
static gboolean
on_silent (GSocketService *service, GSocketConnection *connection, GObject *source, gpointer data)
{
  g_ptr_array_add (data, g_object_ref (connection));
  return TRUE;
}

static void
test_silent (void)
{
  g_autoptr (GSocketService) service = g_socket_service_new ();
  g_autoptr (ObdSession) s = obd_session_new ();
  g_autoptr (GPtrArray) held = g_ptr_array_new_with_free_func (g_object_unref);
  ObdConnection c = { .link = { .kind = OBD_LINK_WIFI, .address = (char *) "127.0.0.1" } };

  c.link.port = listen_local (service);
  g_signal_connect (service, "incoming", G_CALLBACK (on_silent), held);
  g_socket_service_start (service);
  g_assert_false (connect_to (s, &c));
  g_assert_cmpstr (obd_session_get_status (s), ==, "The adapter does not answer");
  g_socket_service_stop (service);
}

static void
test_vin (void)
{
  g_assert_cmpint (obd_vin_year ("VBDEM0CAR1N123456"), ==, 2001);        /* 1: 2001, 2031 is still to come */
  g_assert_cmpint (obd_vin_year ("1FAFP4041WF123456"), ==, 1998);        /* W: 1998, 2028 is still to come */
  g_assert_cmpint (obd_vin_year ("short"), ==, 0);
  g_assert_cmpstr (obd_vin_region ("WVWZZZ1JZXW000001"), ==, "Europe");
  g_assert_cmpstr (obd_vin_region ("JHMCM56557C404453"), ==, "Asia");
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  loop = g_main_loop_new (NULL, FALSE);
  g_test_add_func ("/session/demo", test_demo);
  g_test_add_func ("/session/fast", test_fast);
  g_test_add_func ("/session/tcp-iso9141", test_tcp_iso9141);
  g_test_add_func ("/session/pty", test_pty);
  g_test_add_func ("/session/wrong-protocol", test_wrong_protocol);
  g_test_add_func ("/session/nobody", test_nobody);
  g_test_add_func ("/session/silent", test_silent);
  g_test_add_func ("/session/vin", test_vin);
  return g_test_run ();
}
