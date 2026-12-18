/* How Info writes its numbers (info-format.h), in English with a decimal point */
#include "info-format.h"

#include <locale.h>

#define CHECK(expr, expected) G_STMT_START { g_autofree char *s_ = (expr); g_assert_cmpstr (s_, ==, expected); } G_STMT_END

static void
test_clock (void)
{
  CHECK (info_format_mhz (1300000), "1300 MHz");
  CHECK (info_format_mhz (507000), "507 MHz");
  CHECK (info_format_clock (2530000), "2.53 GHz");
  CHECK (info_format_clock (702000), "702 MHz");
  CHECK (info_format_clock_range (442000, 2530000), "442 MHz - 2.53 GHz");
}

static void
test_units (void)
{
  CHECK (info_format_temperature (29.0, FALSE), "29.0 °C");
  CHECK (info_format_temperature (100.0, TRUE), "212.0 °F");
  CHECK (info_format_mb (5595684), "5464 MB");
  CHECK (info_format_part ("883 MB", 905024, 5595684), "883 MB (16%)");
  CHECK (info_format_number (9.751, 2), "9.75");
}

static void
test_time (void)
{
  CHECK (info_format_uptime (29198), "08:06:38");
  CHECK (info_format_uptime (86400 + 3661), "1 day, 01:01:01");
  CHECK (info_format_uptime (1458220), "16 days, 21:03:40");
  CHECK (info_format_duration (8055), "2 h 14 min");
  CHECK (info_format_duration (600), "10 min");
}

int
main (int argc, char **argv)
{
  setlocale (LC_ALL, "");
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/format/clock", test_clock);
  g_test_add_func ("/format/units", test_units);
  g_test_add_func ("/format/time", test_time);
  return g_test_run ();
}
