/* Trouble codes: their characters, their meanings, the lists in a reply */
#include "obd-dtc.h"
#include "obd-tests.h"

static void
test_format (void)
{
  char c[6];

  g_assert_true (obd_dtc_format (0x03, 0x01, c));
  g_assert_cmpstr (c, ==, "P0301");
  g_assert_true (obd_dtc_format (0x41, 0x23, c));
  g_assert_cmpstr (c, ==, "C0123");
  g_assert_true (obd_dtc_format (0x9a, 0xbc, c));
  g_assert_cmpstr (c, ==, "B1ABC");
  g_assert_true (obd_dtc_format (0xc1, 0x00, c));
  g_assert_cmpstr (c, ==, "U0100");
  g_assert_false (obd_dtc_format (0, 0, c));
  g_assert_cmpint (obd_dtc_parse ("P0301"), ==, 0x0301);
  g_assert_cmpint (obd_dtc_parse ("u0100"), ==, 0xc100);
  g_assert_cmpint (obd_dtc_parse ("P4301"), ==, -1);
  g_assert_cmpint (obd_dtc_parse ("X0301"), ==, -1);
}

static void
test_descriptions (void)
{
  g_assert_cmpstr (obd_dtc_description ("P0301"), ==, "Misfire detected, cylinder 1");
  g_assert_cmpstr (obd_dtc_description ("P0312"), ==, "Misfire detected, cylinder 12");
  g_assert_cmpstr (obd_dtc_description ("P0420"), ==, "Catalyst system efficiency below threshold, bank 1");
  g_assert_cmpstr (obd_dtc_description ("P0102"), ==, "Mass air flow sensor A circuit low");
  g_assert_cmpstr (obd_dtc_description ("P0118"), ==, "Engine coolant temperature sensor 1 circuit high");
  g_assert_cmpstr (obd_dtc_description ("P0134"), ==, "Oxygen sensor circuit no activity, B1S1");
  g_assert_cmpstr (obd_dtc_description ("P0161"), ==, "Oxygen sensor heater circuit, B2S2");
  g_assert_cmpstr (obd_dtc_description ("P0032"), ==, "Oxygen sensor heater control circuit high, B1S1");
  g_assert_cmpstr (obd_dtc_description ("P0264"), ==, "Injector circuit low, cylinder 2");
  g_assert_cmpstr (obd_dtc_description ("P0296"), ==, "Cylinder 12 contribution or balance");
  g_assert_cmpstr (obd_dtc_description ("P0753"), ==, "Shift solenoid A electrical");
  g_assert_cmpstr (obd_dtc_description ("P2303"), ==, "Ignition coil B primary control circuit high");
  g_assert_cmpstr (obd_dtc_description ("P0733"), ==, "Gear 3 incorrect ratio");
  g_assert_cmpstr (obd_dtc_description ("U0100"), ==, "Lost communication with the engine control module");
  g_assert_true (obd_dtc_is_known ("P0171"));
  /* not in the list: its group, or a manufacturer's */
  g_assert_false (obd_dtc_is_known ("P0399"));
  g_assert_cmpstr (obd_dtc_description ("P0399"), ==, "Ignition system or misfire");
  g_assert_cmpstr (obd_dtc_description ("P1234"), ==, "Manufacturer-specific powertrain code");
  g_assert_cmpstr (obd_dtc_description ("B1234"), ==, "Manufacturer-specific body code");
  g_assert_cmpstr (obd_dtc_description ("P3401"), ==, "Cylinder deactivation");
  g_assert_true (obd_dtc_is_generic ("P2135"));
  g_assert_false (obd_dtc_is_generic ("P3001"));
  g_assert_true (obd_dtc_is_generic ("P3401"));
}

static void
test_lists (void)
{
  g_auto (GStrv) can = obd_dtc_list_parse ((guint8[]) { 0x02, 0x03, 0x01, 0x04, 0x20 }, 5, TRUE);
  g_auto (GStrv) old = obd_dtc_list_parse ((guint8[]) { 0x03, 0x01, 0x04, 0x20, 0x00, 0x00 }, 6, FALSE);
  g_auto (GStrv) none = obd_dtc_list_parse ((guint8[]) { 0x00 }, 1, TRUE);
  g_auto (GStrv) twice = obd_dtc_list_parse ((guint8[]) { 0x03, 0x01, 0x03, 0x01 }, 4, FALSE);

  g_assert_cmpuint (g_strv_length (can), ==, 2);
  g_assert_cmpstr (can[0], ==, "P0301");
  g_assert_cmpstr (can[1], ==, "P0420");
  g_assert_cmpuint (g_strv_length (old), ==, 2);
  g_assert_cmpuint (g_strv_length (none), ==, 0);
  g_assert_cmpuint (g_strv_length (twice), ==, 1);
}

static void
test_mode06 (void)
{
  const guint8 d[] = { 0x01, 0x01, 0x0a, 0x0e, 0x6a, 0x0c, 0x00, 0x10, 0x00,
                       0x21, 0x80, 0x20, 0x00, 0x90, 0x00, 0x00, 0x00, 0x80 };
  g_autoptr (GArray) r = obd_tests_parse (d, sizeof d);
  ObdTestResult *t;
  g_autofree char *mid = obd_test_mid_name (0x21), *tid = obd_test_tid_name (0x01, 0x05), *misfire = NULL;

  g_assert_cmpuint (r->len, ==, 2);
  t = &g_array_index (r, ObdTestResult, 0);
  g_assert_cmpfloat_with_epsilon (t->value, 3690 * 0.122, 1e-6);
  g_assert_cmpstr (t->unit, ==, "mV");
  g_assert_true (t->passed);
  t = &g_array_index (r, ObdTestResult, 1);
  g_assert_false (t->passed);
  g_assert_cmpstr (mid, ==, "Catalyst monitor, bank 1");
  g_assert_cmpstr (tid, ==, "Rich to lean switch time");
  misfire = obd_test_mid_name (0xa3);
  g_assert_cmpstr (misfire, ==, "Misfire monitor, cylinder 2");
  /* a signed id */
  g_assert_cmpfloat_with_epsilon (obd_test_scale (0x96, 0xff9c, NULL, NULL), -10, 1e-9);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/dtc/format", test_format);
  g_test_add_func ("/dtc/descriptions", test_descriptions);
  g_test_add_func ("/dtc/lists", test_lists);
  g_test_add_func ("/dtc/mode06", test_mode06);
  return g_test_run ();
}
