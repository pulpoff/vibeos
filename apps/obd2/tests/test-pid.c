/* The sensors' formulas and the units they are shown in */
#include "obd-pid.h"
#include "obd-units.h"

#include <math.h>

static double
value (guint8 pid, int sub, const guint8 *d, int n)
{
  const ObdSensor *s = obd_sensor_find (OBD_SENSOR_ID (1, pid, sub));
  g_assert_nonnull (s);
  return obd_sensor_decode (s, d, n);
}

static void
test_formulas (void)
{
  g_assert_cmpfloat_with_epsilon (value (0x0c, 0, (guint8[]) { 0x1a, 0xf8 }, 2), 1726, 1e-9);     /* rpm / 4 */
  g_assert_cmpfloat_with_epsilon (value (0x05, 0, (guint8[]) { 0x7b }, 1), 83, 1e-9);              /* A - 40 */
  g_assert_cmpfloat_with_epsilon (value (0x0d, 0, (guint8[]) { 0x64 }, 1), 100, 1e-9);
  g_assert_cmpfloat_with_epsilon (value (0x04, 0, (guint8[]) { 0xff }, 1), 100, 1e-9);             /* A * 100 / 255 */
  g_assert_cmpfloat_with_epsilon (value (0x06, 0, (guint8[]) { 0x80 }, 1), 0, 1e-9);               /* trim: 128 is 0 */
  g_assert_cmpfloat_with_epsilon (value (0x06, 0, (guint8[]) { 0x00 }, 1), -100, 1e-9);
  g_assert_cmpfloat_with_epsilon (value (0x10, 0, (guint8[]) { 0x01, 0xf4 }, 2), 5.0, 1e-9);       /* MAF / 100 */
  g_assert_cmpfloat_with_epsilon (value (0x0e, 0, (guint8[]) { 0x80 }, 1), 0, 1e-9);               /* A / 2 - 64 */
  g_assert_cmpfloat_with_epsilon (value (0x14, 0, (guint8[]) { 0x64, 0x80 }, 2), 0.5, 1e-9);       /* O2 V */
  g_assert_cmpfloat_with_epsilon (value (0x14, 1, (guint8[]) { 0x64, 0x80 }, 2), 0, 1e-9);         /* its trim */
  g_assert_true (isnan (value (0x14, 1, (guint8[]) { 0x64, 0xff }, 2)));                            /* not used */
  g_assert_cmpfloat_with_epsilon (value (0x42, 0, (guint8[]) { 0x37, 0x14 }, 2), 14.1, 1e-9);
  g_assert_cmpfloat_with_epsilon (value (0x3c, 0, (guint8[]) { 0x11, 0xf8 }, 2), 420, 1e-9);       /* /10 - 40 */
  g_assert_cmpfloat_with_epsilon (value (0x44, 0, (guint8[]) { 0x80, 0x00 }, 2), 1.0, 1e-9);       /* lambda */
  g_assert_cmpfloat_with_epsilon (value (0x32, 0, (guint8[]) { 0xff, 0xfc }, 2), -0.001, 1e-12);   /* signed Pa/4 */
  g_assert_cmpfloat_with_epsilon (value (0x5e, 0, (guint8[]) { 0x00, 0xc8 }, 2), 10, 1e-9);        /* L/h */
  g_assert_cmpfloat_with_epsilon (value (0xa6, 0, (guint8[]) { 0x00, 0x12, 0xd6, 0x87 }, 4), 123456.7, 1e-6);
  g_assert_cmpfloat_with_epsilon (value (0xa4, 0, (guint8[]) { 0x02, 0x30, 0, 0 }, 4), 3, 1e-9);   /* the gear */
  g_assert_cmpfloat_with_epsilon (value (0x67, 1, (guint8[]) { 0x03, 0x7b, 0x7c }, 3), 84, 1e-9);
  g_assert_true (isnan (value (0x67, 1, (guint8[]) { 0x01, 0x7b, 0x7c }, 3)));                      /* not there */
  g_assert_true (isnan (value (0x0c, 0, (guint8[]) { 0x1a }, 1)));                                  /* too short */
}

static void
test_support (void)
{
  guint8 set[32] = { 0 };

  /* BE 1F A8 13: 01 03 04 05 06 07 0C 0D 0E 0F 10 11 13 15 1C 1F 20 */
  obd_support_bits (0x00, (guint8[]) { 0xbe, 0x1f, 0xa8, 0x13 }, 4, set);
  g_assert_true (OBD_SET_HAS (set, 0x01));
  g_assert_false (OBD_SET_HAS (set, 0x02));
  g_assert_true (OBD_SET_HAS (set, 0x0c));
  g_assert_true (OBD_SET_HAS (set, 0x0d));
  g_assert_false (OBD_SET_HAS (set, 0x0b));
  g_assert_true (OBD_SET_HAS (set, 0x1c));
  g_assert_true (OBD_SET_HAS (set, 0x20));
  g_assert_false (OBD_SET_HAS (set, 0x21));
}

static void
test_monitors (void)
{
  ObdReadiness r;

  /* the light on, 2 codes, spark; misfire, fuel, components there; catalyst, EVAP, O2, heater, EGR there, EVAP not
   * complete */
  g_assert_true (obd_readiness_parse ((guint8[]) { 0x82, 0x07, 0xe5, 0x04 }, 4, FALSE, &r));
  g_assert_true (r.mil);
  g_assert_cmpint (r.dtc_count, ==, 2);
  g_assert_false (r.compression);
  g_assert_cmpint (r.n_monitors, ==, 11);
  g_assert_cmpint (r.monitors[0].state, ==, OBD_MON_COMPLETE);
  g_assert_cmpstr (r.monitors[3].name, ==, "Catalyst");
  g_assert_cmpint (r.monitors[3].state, ==, OBD_MON_COMPLETE);
  g_assert_cmpint (r.monitors[4].state, ==, OBD_MON_NOT_AVAILABLE);
  g_assert_cmpstr (r.monitors[5].name, ==, "Evaporative system");
  g_assert_cmpint (r.monitors[5].state, ==, OBD_MON_INCOMPLETE);
  /* a diesel: compression-ignition monitors, two of the bits reserved */
  g_assert_true (obd_readiness_parse ((guint8[]) { 0x00, 0x0f, 0xff, 0x00 }, 4, FALSE, &r));
  g_assert_true (r.compression);
  g_assert_cmpint (r.n_monitors, ==, 9);
  g_assert_cmpstr (r.monitors[3].name, ==, "NMHC catalyst");
}

static void
test_units (void)
{
  ObdUnits u = { .currency = (char *) "€" };
  g_autofree char *a = NULL, *b = NULL, *c = NULL, *d = NULL;

  g_assert_cmpfloat_with_epsilon (obd_units_convert (&u, OBD_Q_SPEED, 100), 100, 1e-9);
  u.speed = OBD_UNITS_IMPERIAL;
  g_assert_cmpfloat_with_epsilon (obd_units_convert (&u, OBD_Q_SPEED, 100), 62.137119, 1e-5);
  g_assert_cmpstr (obd_units_symbol (&u, OBD_Q_DISTANCE), ==, "mi");
  u.temperature = OBD_TEMP_F;
  g_assert_cmpfloat_with_epsilon (obd_units_convert (&u, OBD_Q_TEMPERATURE, 100), 212, 1e-9);
  g_assert_cmpfloat_with_epsilon (obd_units_to_base (&u, OBD_Q_TEMPERATURE, 212), 100, 1e-9);
  u.consumption = OBD_CONS_MPG;
  g_assert_cmpfloat_with_epsilon (obd_units_convert (&u, OBD_Q_CONSUMPTION, 10), 23.5215, 1e-3);
  g_assert_true (isnan (obd_units_convert (&u, OBD_Q_CONSUMPTION, 0)));
  u.consumption = OBD_CONS_KML;
  g_assert_cmpfloat_with_epsilon (obd_units_convert (&u, OBD_Q_CONSUMPTION, 5), 20, 1e-9);
  g_assert_cmpfloat_with_epsilon (obd_units_to_base (&u, OBD_Q_CONSUMPTION, 20), 5, 1e-9);
  u.pressure = OBD_PRES_PSI;
  g_assert_cmpfloat_with_epsilon (obd_units_convert (&u, OBD_Q_PRESSURE, 101.325), 14.6959, 1e-3);
  g_assert_cmpstr ((a = obd_units_format (&u, OBD_Q_PRESSURE, 101.325, 0)), ==, "14.7");
  u.pressure = OBD_PRES_BAR;
  g_assert_cmpstr ((b = obd_units_format (&u, OBD_Q_PRESSURE, 101.325, 0)), ==, "1.01");
  g_assert_cmpstr ((c = obd_units_format (&u, OBD_Q_TEMPERATURE, NAN, 0)), ==, "—");
  g_assert_cmpstr ((d = obd_units_format (&u, OBD_Q_PERCENT, -0.01, 1)), ==, "0.0");
  g_assert_cmpstr (obd_units_symbol (&u, OBD_Q_MONEY), ==, "€");
}

static void
test_names (void)
{
  const ObdSensor *s = obd_sensor_find (OBD_SENSOR_ID (1, 0x14, 0));
  const ObdSensor *f[4];

  g_assert_cmpstr (obd_sensor_name (s), ==, "Oxygen sensor B1S1 voltage");
  g_assert_cmpstr (obd_sensor_short_name (s), ==, "O2 B1S1");
  s = obd_sensor_find (OBD_SENSOR_ID (1, 0x06, 0));
  g_assert_cmpstr (obd_sensor_name (s), ==, "Short term fuel trim, bank 1");
  g_assert_cmpint (obd_sensors_for_pid (0x14, f, 4), ==, 2);
  g_assert_cmpint (obd_sensors_for_pid (0x0c, f, 4), ==, 1);
  g_assert_cmpint (obd_pid_length (0x0c), ==, 2);
  g_assert_cmpint (obd_pid_length (0x06), ==, 0);
  /* every sensor of service 01 with a fixed length says the same length as the table */
  guint n;
  const ObdSensor *all = obd_sensors (&n);
  for (guint i = 0; i < n; i++)
    if (OBD_SENSOR_MODE (all[i].id) == 1 && all[i].bytes)
      g_assert_cmpint (all[i].bytes, ==, obd_pid_length (OBD_SENSOR_PID (all[i].id)));
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/pid/formulas", test_formulas);
  g_test_add_func ("/pid/support", test_support);
  g_test_add_func ("/pid/monitors", test_monitors);
  g_test_add_func ("/pid/units", test_units);
  g_test_add_func ("/pid/names", test_names);
  return g_test_run ();
}
