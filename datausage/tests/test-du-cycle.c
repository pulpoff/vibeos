/* Data usage's days and monthly cycles (du-cycle.h). */
#include "../du-cycle.h"

static GDate
day (const char *s)
{
  GDate d;
  g_assert_true (du_day_parse (s, &d));
  return d;
}

static void
assert_day (const GDate *d, const char *want)
{
  g_autofree char *s = du_day_format (d);
  g_assert_cmpstr (s, ==, want);
}

static void
test_parse (void)
{
  GDate d;
  g_assert_true (du_day_parse ("2026-12-23", &d));
  assert_day (&d, "2026-12-23");
  g_assert_true (du_day_parse ("2028-02-29", &d));
  static const char *const bad[] = { "2026-02-29", "2026-13-01", "2026-00-10", "2026-1-01", "2026-01-1",
                                     "2026-01-01x", "2026/01/01", "2026-+1-01", " 026-01-01", "", "0000-01-01", NULL };
  for (guint i = 0; bad[i]; i++)
    g_assert_false (du_day_parse (bad[i], &d));
  g_assert_false (du_day_parse (NULL, &d));
}

static void
assert_cycle (const char *on, guint start, const char *first, const char *last)
{
  GDate d = day (on), f, l;
  du_cycle_of (&d, start, &f, &l);
  assert_day (&f, first);
  assert_day (&l, last);
}

static void
test_cycles (void)
{
  assert_cycle ("2026-12-23", 1, "2026-12-01", "2026-12-31");
  assert_cycle ("2026-12-01", 1, "2026-12-01", "2026-12-31");
  assert_cycle ("2026-12-23", 15, "2026-12-15", "2027-01-14");
  assert_cycle ("2026-12-14", 15, "2026-11-15", "2026-12-14");
  assert_cycle ("2027-01-05", 15, "2026-12-15", "2027-01-14");
  /* a start on the 31st: on a short month's last day */
  assert_cycle ("2027-02-28", 31, "2027-02-28", "2027-03-30");
  assert_cycle ("2027-02-27", 31, "2027-01-31", "2027-02-27");
  assert_cycle ("2027-03-31", 31, "2027-03-31", "2027-04-29");
  assert_cycle ("2027-04-30", 31, "2027-04-30", "2027-05-30");
  assert_cycle ("2028-02-29", 30, "2028-02-29", "2028-03-29");
  /* out of range: clamped */
  assert_cycle ("2026-12-23", 0, "2026-12-01", "2026-12-31");
  assert_cycle ("2026-12-23", 99, "2026-11-30", "2026-12-30");

  /* back through a year, without a gap or an overlap */
  GDate f = day ("2027-03-31"), l, pf, pl;
  du_cycle_of (&f, 31, &f, &l);
  for (int i = 0; i < 14; i++) {
    du_cycle_before (&f, 31, &pf, &pl);
    GDate next = pl;
    g_date_add_days (&next, 1);
    g_assert_cmpint (g_date_compare (&next, &f), ==, 0);
    g_assert_cmpint (g_date_compare (&pf, &pl), <, 0);
    f = pf;
  }
  assert_day (&f, "2026-01-31");
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/datausage/cycle/parse", test_parse);
  g_test_add_func ("/datausage/cycle/cycles", test_cycles);
  return g_test_run ();
}
