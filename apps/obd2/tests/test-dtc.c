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
  /* OBDex's titles, in English (in sentence case) */
  obd_dtc_set_language ("en_GB.UTF-8");
  g_assert_cmpstr (obd_dtc_description ("P0300"), ==, "Random/multiple cylinder misfire detected");
  g_assert_cmpstr (obd_dtc_description ("P0301"), ==, "Cylinder 1 misfire detected");
  g_assert_cmpstr (obd_dtc_description ("P0420"), ==, "Catalyst system efficiency below threshold bank 1");
  g_assert_cmpstr (obd_dtc_description ("U0100"), ==, "Lost communication with ECM/PCM A");
  g_assert_cmpstr (obd_dtc_description ("p0171"), ==, "System too lean bank 1");
  g_assert_cmpstr (obd_dtc_description ("C0035"), ==, "Right front wheel speed sensor supply");
  g_assert_true (obd_dtc_is_known ("P0171"));
  g_assert_true (g_str_has_prefix (obd_dtc_explanation ("P0300"), "The engine module detects misfire"));
  g_assert_true (g_str_has_prefix (obd_dtc_explanation ("P0420"), "The engine module checks whether the catalyst"));
  g_assert_true (g_str_has_prefix (obd_dtc_explanation ("U0100"), "U0100 is stored by a module"));

  /* and in German */
  obd_dtc_set_language ("de_DE.UTF-8");
  g_assert_cmpstr (obd_dtc_description ("P0300"), ==, "Zufällige/mehrere Zylinder – Fehlzündung erkannt");
  g_assert_cmpstr (obd_dtc_description ("P0420"), ==, "Katalysatorsystem Wirkungsgrad unter Schwellwert Bank 1");
  g_assert_cmpstr (obd_dtc_description ("U0100"), ==, "Kommunikation mit ECM/PCM A verloren");
  g_assert_true (g_str_has_prefix (obd_dtc_explanation ("P0300"), "Das Motorsteuergerät"));
  g_assert_nonnull (obd_dtc_explanation ("P0420"));
  g_assert_nonnull (obd_dtc_explanation ("U0100"));
  g_assert_cmpstr (obd_dtc_explanation ("P0420"), !=, obd_dtc_explanation ("U0100"));
  obd_dtc_set_language ("de");
  g_assert_cmpstr (obd_dtc_description ("P0420"), ==, "Katalysatorsystem Wirkungsgrad unter Schwellwert Bank 1");
  /* only German is not English */
  obd_dtc_set_language ("fr_FR.UTF-8");
  g_assert_cmpstr (obd_dtc_description ("P0420"), ==, "Catalyst system efficiency below threshold bank 1");
  obd_dtc_set_language ("deu");
  g_assert_cmpstr (obd_dtc_description ("P0420"), ==, "Catalyst system efficiency below threshold bank 1");

  /* a generic code OBDex does not have: its group, in the app's words */
  obd_dtc_set_language ("C");
  g_assert_false (obd_dtc_is_known ("P034D"));
  g_assert_cmpstr (obd_dtc_description ("P034D"), ==, "Ignition system or misfire");
  g_assert_null (obd_dtc_explanation ("P034D"));
  g_assert_cmpstr (obd_dtc_description ("P340E"), ==, "Cylinder deactivation");
  g_assert_cmpstr (obd_dtc_description ("P2F00"), ==, "Powertrain");
  /* a manufacturer's own code */
  g_assert_false (obd_dtc_is_known ("P1234"));
  g_assert_cmpstr (obd_dtc_description ("P1234"), ==, "Manufacturer-specific powertrain code");
  g_assert_cmpstr (obd_dtc_description ("B1234"), ==, "Manufacturer-specific body code");
  g_assert_cmpstr (obd_dtc_description ("P3001"), ==, "Manufacturer-specific powertrain code");
  g_assert_null (obd_dtc_explanation ("P1234"));
  g_assert_cmpstr (obd_dtc_description ("XYZ"), ==, "Not a trouble code");
  g_assert_null (obd_dtc_explanation ("XYZ"));
  obd_dtc_set_language ("de_AT");
  g_assert_cmpstr (obd_dtc_description ("P034D"), ==, "Zündsystem oder Verbrennungsaussetzer");
  g_assert_cmpstr (obd_dtc_description ("P1234"), ==, "Herstellerspezifischer Antriebscode");
  obd_dtc_set_language ("C");

  g_assert_true (obd_dtc_is_generic ("P2135"));
  g_assert_false (obd_dtc_is_generic ("P3001"));
  g_assert_true (obd_dtc_is_generic ("P3401"));
}

/* every file of codes: each line's code in it, each code's English title and description there */
static void
test_table (void)
{
  guint n = 0;
  char code[6];

  obd_dtc_set_language ("C");
  for (int sys = 0; sys < 4; sys++)
    for (int v = 0; v < 0x4000; v++) {
      obd_dtc_format ((sys << 6) | (v >> 8), v & 0xff, code);
      if (obd_dtc_is_known (code)) {
        n++;
        g_assert_true (obd_dtc_is_generic (code));
        g_assert_nonnull (obd_dtc_explanation (code));
      }
    }
  g_assert_cmpuint (n, ==, 9533);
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
  g_test_add_func ("/dtc/table", test_table);
  g_test_add_func ("/dtc/lists", test_lists);
  g_test_add_func ("/dtc/mode06", test_mode06);
  return g_test_run ();
}
