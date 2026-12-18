/* The grid's day headers (gal-dates.h): Today, Yesterday, "N days ago" within the week, then the date. */
#include "gal-dates.h"

#include <locale.h>

static void
test_keys (void)
{
  g_autoptr(GDateTime) late = g_date_time_new_local (2026, 12, 9, 23, 59, 59);
  g_autoptr(GDateTime) early = g_date_time_new_local (2026, 12, 10, 0, 0, 0);

  /* the day in the local time zone */
  g_assert_cmpint (gal_day_key (g_date_time_to_unix (late)), ==, 20261209);
  g_assert_cmpint (gal_day_key (g_date_time_to_unix (early)), ==, 20261210);
}

static void
test_labels (void)
{
  struct { int key; const char *label; } cases[] = {
    { 20261217, "Today" },
    { 20261216, "Yesterday" },
    { 20261215, "2 days ago" },
    { 20261211, "6 days ago" },
    { 20261210, "Dec 10, 2026" },
    { 20251217, "Dec 17, 2025" },
    /* across a month's end and a year's */
    { 20261130, "Nov 30, 2026" },
  };

  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      g_autofree char *label = gal_day_label (cases[i].key, 20261217);

      g_assert_cmpstr (label, ==, cases[i].label);
    }
  {
    g_autofree char *label = gal_day_label (20261231, 20270102);

    g_assert_cmpstr (label, ==, "2 days ago");
  }
  {
    g_autofree char *size = gal_format_size (2400000);

    /* (GLib puts a no-break space before the unit) */
    g_assert_cmpstr (size, ==, "2.4\u00a0MB");
  }
}

int
main (int argc, char **argv)
{
  setlocale (LC_ALL, "");
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/dates/keys", test_keys);
  g_test_add_func ("/dates/labels", test_labels);
  return g_test_run ();
}
