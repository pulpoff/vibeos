/* Data usage's figures as Settings shows them (ns-datausage-model.h): sizes in Android's words, the daemon's replies
 * read, the chart's running total, a typed data warning. */
#include "../src/ns-datausage-model.h"

#include <locale.h>

static void
assert_size (guint64 bytes, const char *want)
{
  g_autofree char *s = ns_du_size (bytes);
  g_assert_cmpstr (s, ==, want);
}

static void
test_sizes (void)
{
  /* as the reference phone writes them */
  assert_size (4960000000, "4.96 GB");
  assert_size (26350000, "26.35 MB");
  assert_size (13810000, "13.81 MB");
  assert_size (1310000000, "1.31 GB");
  assert_size (800000000, "800 MB");
  assert_size (625000000, "625 MB");
  /* and Android's edges: whole bytes, up a unit past 900 */
  assert_size (0, "0 B");
  assert_size (900, "900 B");
  assert_size (901, "0.90 kB");
  assert_size (99994, "99.99 kB");
  assert_size (100000, "100 kB");
  assert_size (999000000, "1.00 GB");
  assert_size (G_GUINT64_CONSTANT (2500000000000000), "2.50 PB");
  g_autofree char *n = NULL, *u = NULL;
  ns_du_size_parts (4960000000, &n, &u);
  g_assert_cmpstr (n, ==, "4.96");
  g_assert_cmpstr (u, ==, "GB");
}

static gboolean
installed (const char *id, gpointer data)
{
  return g_strcmp0 (id, "org.example.Gone") && g_strcmp0 (id, "org.example.Gone2");
}

static void
test_usage (void)
{
  g_autoptr (GVariant) reply = g_variant_ref_sink (g_variant_new_parsed (
    "(uint64 1500, uint64 300, [('vibeos.Browser', uint64 100, uint64 10, uint64 0, uint64 0), "
    "('@system', 0, 0, 900, 90), ('org.example.Gone', 0, 0, 50, 5), ('org.example.Gone2', 0, 0, 40, 4), "
    "('vibeos.Nothing', 0, 0, 0, 0), ('@tethering', 0, 0, 410, 191)], "
    "[('2026-12-01', uint64 1000, uint64 200), ('2026-12-02', 0, 0), ('2026-12-03', 500, 100)])"));
  g_autoptr (NsDuUsage) u = ns_du_usage_from_variant (reply, installed, NULL);
  g_assert_nonnull (u);
  g_assert_cmpuint (u->rx, ==, 1500);
  g_assert_cmpuint (u->tx, ==, 300);
  g_assert_cmpuint (u->apps->len, ==, 4);
  NsDuApp *a = (NsDuApp *) u->apps->data;
  g_assert_cmpstr (a[0].id, ==, "@system");
  g_assert_cmpstr (a[1].id, ==, "@tethering");
  g_assert_cmpstr (a[2].id, ==, "vibeos.Browser");
  g_assert_cmpuint (a[2].rx_fg, ==, 100);
  g_assert_cmpstr (a[3].id, ==, NS_DU_REMOVED);
  g_assert_cmpuint (ns_du_app_total (&a[3]), ==, 99);
  g_assert_cmpuint (u->days->len, ==, 3);
  g_assert_cmpuint (g_date_get_day (&u->first), ==, 1);
  g_autoptr (GArray) run = ns_du_cumulative (u->days, 1);
  g_assert_cmpuint (run->len, ==, 2);
  g_assert_cmpuint (g_array_index (run, guint64, 1), ==, 1200);
  g_autoptr (GArray) all = ns_du_cumulative (u->days, 99);
  g_assert_cmpuint (all->len, ==, 3);
  g_assert_cmpuint (g_array_index (all, guint64, 2), ==, 1800);
  /* without the installed apps' list: every app as it is */
  g_autoptr (NsDuUsage) v = ns_du_usage_from_variant (reply, NULL, NULL);
  g_assert_cmpuint (v->apps->len, ==, 5);
  g_autoptr (GVariant) wrong = g_variant_ref_sink (g_variant_new_parsed ("(uint64 1, uint64 2)"));
  g_assert_null (ns_du_usage_from_variant (wrong, NULL, NULL));
  g_assert_null (ns_du_usage_from_variant (NULL, NULL, NULL));

  g_autoptr (GVariant) cycles = g_variant_ref_sink (g_variant_new_parsed (
    "([('2026-12-01', '2026-12-31'), ('2026-11-01', '2026-11-30'), ('bad', '2026-10-31')],)"));
  GArray *c = ns_du_cycles_from_variant (cycles);
  g_assert_cmpuint (c->len, ==, 2);
  g_assert_cmpstr (g_array_index (c, NsDuCycle, 1).last, ==, "2026-11-30");
  ns_du_cycles_free (c);
}

static void
test_warning (void)
{
  guint64 b;
  g_assert_true (ns_du_parse_gb ("2", &b));
  g_assert_cmpuint (b, ==, 2000000000);
  g_assert_true (ns_du_parse_gb (" 2.5 ", &b));
  g_assert_cmpuint (b, ==, 2500000000);
  g_assert_true (ns_du_parse_gb ("0,75", &b));
  g_assert_cmpuint (b, ==, 750000000);
  g_assert_true (ns_du_parse_gb ("8", &b));
  static const char *const bad[] = { "", " ", "0", "0.0", "-1", "1.2.3", "1e3", "abc", "2 GB", "100001", ".", NULL };
  for (guint i = 0; bad[i]; i++)
    g_assert_false (ns_du_parse_gb (bad[i], &b));
  g_assert_false (ns_du_parse_gb (NULL, &b));
  g_autofree char *t1 = ns_du_gb_text (2000000000), *t2 = ns_du_gb_text (2500000000), *t3 = ns_du_gb_text (1234567);
  g_assert_cmpstr (t1, ==, "2");
  g_assert_cmpstr (t2, ==, "2.5");
  g_assert_cmpstr (t3, ==, "0.001");
  /* in a language that writes a decimal comma, where the desk has one */
  if (setlocale (LC_NUMERIC, "de_DE.UTF-8")) {
    g_autofree char *t4 = ns_du_gb_text (2500000000), *s = ns_du_size (4960000000);
    g_assert_cmpstr (t4, ==, "2,5");
    g_assert_cmpstr (s, ==, "4,96 GB");
    setlocale (LC_NUMERIC, "C");
  }
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/datausage/sizes", test_sizes);
  g_test_add_func ("/datausage/usage", test_usage);
  g_test_add_func ("/datausage/warning", test_warning);
  return g_test_run ();
}
