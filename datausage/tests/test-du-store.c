/* Data usage's store (du-store.h): figures kept per day, network and app, through a flush and a new store (a restart),
 * the system's share made up from the interfaces' count, the months let go after a year. */
#include "../du-cycle.h"
#include "../du-store.h"

#include <glib/gstdio.h>

static GDate
day (const char *s)
{
  GDate d;
  g_assert_true (du_day_parse (s, &d));
  return d;
}

static char *
tmpdir (void)
{
  g_autoptr (GError) error = NULL;
  char *dir = g_dir_make_tmp ("du-store-XXXXXX", &error);
  g_assert_no_error (error);
  return dir;
}

static void
rm_dir (const char *dir)
{
  g_autoptr (GDir) d = g_dir_open (dir, 0, NULL);
  const char *name;
  while (d && (name = g_dir_read_name (d))) {
    g_autofree char *p = g_build_filename (dir, name, NULL);
    g_remove (p);
  }
  g_rmdir (dir);
}

static DuCounts *
app_of (GHashTable *apps, const char *app)
{
  return g_hash_table_lookup (apps, app);
}

static void
test_add_flush_read (void)
{
  g_autofree char *dir = tmpdir ();
  GDate d1 = day ("2026-12-01"), d2 = day ("2026-12-23"), n1 = day ("2026-11-30");
  {
    g_autoptr (DuStore) s = du_store_new (dir);
    g_assert_false (du_store_dirty (s));
    du_store_add (s, &d1, DU_NET_MOBILE, "vibeos.Browser", 1000, 100, TRUE);
    du_store_add (s, &d1, DU_NET_MOBILE, "vibeos.Browser", 500, 50, FALSE);
    du_store_add (s, &d2, DU_NET_MOBILE, "vibeos.Podcasts", 7000, 70, FALSE);
    du_store_add (s, &d2, DU_NET_WIFI, "vibeos.Browser", 9, 9, TRUE);
    du_store_add (s, &n1, DU_NET_MOBILE, "vibeos.Maps", 3, 4, FALSE);
    /* nothing, or an id that would break a line: not stored */
    du_store_add (s, &d1, DU_NET_MOBILE, "nothing", 0, 0, FALSE);
    g_test_expect_message (G_LOG_DOMAIN, G_LOG_LEVEL_WARNING, "*not stored*");
    du_store_add (s, &d1, DU_NET_MOBILE, "bad\tid", 1, 1, FALSE);
    g_test_assert_expected_messages ();
    g_assert_true (du_store_dirty (s));
    g_autoptr (GError) error = NULL;
    g_assert_true (du_store_flush (s, &error));
    g_assert_no_error (error);
    g_assert_false (du_store_dirty (s));
  }
  g_autofree char *dec = g_build_filename (dir, "2026-12.tsv", NULL);
  g_autofree char *text = NULL;
  g_assert_true (g_file_get_contents (dec, &text, NULL, NULL));
  g_assert_cmpstr (text, ==,
                   "# vibeos-datausage 1\n"
                   "01\tmobile\tvibeos.Browser\t1000\t100\t500\t50\n"
                   "23\tmobile\tvibeos.Podcasts\t0\t0\t7000\t70\n"
                   "23\twifi\tvibeos.Browser\t9\t9\t0\t0\n");

  /* a new store (the daemon restarted): the same figures, and more on top */
  g_autoptr (DuStore) s = du_store_new (dir);
  du_store_add (s, &d2, DU_NET_MOBILE, "vibeos.Podcasts", 1000, 30, FALSE);
  g_autoptr (GHashTable) apps = NULL;
  g_autoptr (GArray) days = NULL;
  DuCounts total;
  GDate f = day ("2026-11-30");
  du_store_usage (s, DU_NET_MOBILE, &f, &d2, &apps, &days, &total);
  g_assert_cmpuint (days->len, ==, 24);
  g_assert_cmpuint (g_hash_table_size (apps), ==, 3);
  g_assert_cmpuint (du_counts_all (app_of (apps, "vibeos.Browser")), ==, 1650);
  g_assert_cmpuint (app_of (apps, "vibeos.Browser")->rx_fg, ==, 1000);
  g_assert_cmpuint (app_of (apps, "vibeos.Podcasts")->rx_bg, ==, 8000);
  g_assert_cmpuint (app_of (apps, "vibeos.Podcasts")->tx_bg, ==, 100);
  g_assert_cmpuint (du_counts_all (app_of (apps, "vibeos.Maps")), ==, 7);
  g_assert_cmpuint (du_counts_rx (&total), ==, 1000 + 500 + 8000 + 3);
  g_assert_cmpuint (du_counts_tx (&total), ==, 100 + 50 + 100 + 4);
  g_assert_cmpuint (du_counts_all (&g_array_index (days, DuCounts, 0)), ==, 7);
  g_assert_cmpuint (du_counts_all (&g_array_index (days, DuCounts, 1)), ==, 1650);
  g_assert_cmpuint (du_counts_all (&g_array_index (days, DuCounts, 2)), ==, 0);
  g_assert_cmpuint (du_counts_all (&g_array_index (days, DuCounts, 23)), ==, 8100);

  g_autoptr (GArray) one = du_store_app_days (s, DU_NET_WIFI, "vibeos.Browser", &d1, &d2);
  g_assert_cmpuint (one->len, ==, 23);
  g_assert_cmpuint (g_array_index (one, DuCounts, 22).rx_fg, ==, 9);
  g_assert_cmpuint (du_counts_all (&g_array_index (one, DuCounts, 0)), ==, 0);

  GDate first;
  g_assert_true (du_store_first_day (s, DU_NET_MOBILE, &first));
  g_assert_cmpint (g_date_compare (&first, &n1), ==, 0);
  g_assert_true (du_store_first_day (s, DU_NET_WIFI, &first));
  g_assert_cmpint (g_date_compare (&first, &d2), ==, 0);
  g_assert_false (du_store_first_day (s, DU_NET_WIRED, &first));
  rm_dir (dir);
}

static void
test_system_share (void)
{
  g_autofree char *dir = tmpdir ();
  g_autoptr (DuStore) s = du_store_new (dir);
  GDate d = day ("2026-12-10"), e = day ("2026-12-11");
  /* the interfaces counted more than the sockets: the rest is the system's */
  du_store_add (s, &d, DU_NET_MOBILE, DU_APP_TOTAL, 10000, 2000, FALSE);
  du_store_add (s, &d, DU_NET_MOBILE, "vibeos.Browser", 6000, 1000, TRUE);
  du_store_add (s, &d, DU_NET_MOBILE, DU_APP_SYSTEM, 1000, 200, FALSE);
  du_store_add (s, &d, DU_NET_MOBILE, DU_APP_TETHERING, 2000, 500, FALSE);
  /* through a VPN: the VPN's own sockets carried the apps' traffic once more, which is not the system's */
  du_store_add (s, &e, DU_NET_MOBILE, DU_APP_TOTAL, 5000, 500, FALSE);
  du_store_add (s, &e, DU_NET_MOBILE, "vibeos.Browser", 4000, 400, FALSE);
  du_store_add (s, &e, DU_NET_MOBILE, DU_APP_VPN, 4000, 400, FALSE);
  du_store_add (s, &e, DU_NET_MOBILE, DU_APP_SYSTEM, 4600, 450, FALSE);
  g_autoptr (GHashTable) apps = NULL;
  g_autoptr (GArray) days = NULL;
  DuCounts total;
  du_store_usage (s, DU_NET_MOBILE, &d, &d, &apps, &days, &total);
  g_assert_null (app_of (apps, DU_APP_TOTAL));
  g_assert_null (app_of (apps, DU_APP_VPN));
  g_assert_cmpuint (app_of (apps, DU_APP_SYSTEM)->rx_bg, ==, 2000);
  g_assert_cmpuint (app_of (apps, DU_APP_SYSTEM)->tx_bg, ==, 500);
  g_assert_cmpuint (du_counts_rx (&total), ==, 10000);
  g_assert_cmpuint (du_counts_tx (&total), ==, 2000);
  g_clear_pointer (&apps, g_hash_table_unref);
  du_store_usage (s, DU_NET_MOBILE, &e, &e, &apps, NULL, &total);
  /* 5000 - 4000 = 1000 against 4600 - 4000 = 600: the interfaces' rest */
  g_assert_cmpuint (app_of (apps, DU_APP_SYSTEM)->rx_bg, ==, 1000);
  g_assert_cmpuint (app_of (apps, DU_APP_SYSTEM)->tx_bg, ==, 100);
  g_assert_cmpuint (du_counts_all (&total), ==, 5500);
  g_clear_pointer (&apps, g_hash_table_unref);
  /* the sockets counted more than the interface (a reading of the interface lost): the system's own figure */
  GDate f = day ("2026-12-12");
  du_store_add (s, &f, DU_NET_MOBILE, "vibeos.Browser", 100, 10, FALSE);
  du_store_add (s, &f, DU_NET_MOBILE, DU_APP_SYSTEM, 50, 5, FALSE);
  du_store_usage (s, DU_NET_MOBILE, &f, &f, &apps, NULL, &total);
  g_assert_cmpuint (du_counts_all (app_of (apps, DU_APP_SYSTEM)), ==, 55);
  g_assert_cmpuint (du_counts_all (&total), ==, 165);
  rm_dir (dir);
}

static void
test_prune_trim (void)
{
  g_autofree char *dir = tmpdir ();
  g_autoptr (DuStore) s = du_store_new (dir);
  /* fourteen months, then a year and a bit kept */
  GDate d = day ("2025-11-05");
  for (int i = 0; i < 14; i++) {
    du_store_add (s, &d, DU_NET_WIFI, "vibeos.Browser", 1, 1, FALSE);
    g_date_add_months (&d, 1);
  }
  g_autoptr (GError) error = NULL;
  g_assert_true (du_store_flush (s, &error));
  GDate today = day ("2026-12-23");
  du_store_prune (s, &today, 13);
  g_autofree char *gone = g_build_filename (dir, "2025-11.tsv", NULL);
  g_autofree char *kept = g_build_filename (dir, "2025-12.tsv", NULL);
  g_assert_false (g_file_test (gone, G_FILE_TEST_EXISTS));
  g_assert_true (g_file_test (kept, G_FILE_TEST_EXISTS));
  GDate first;
  g_assert_true (du_store_first_day (s, DU_NET_WIFI, &first));
  g_autofree char *fs = du_day_format (&first);
  g_assert_cmpstr (fs, ==, "2025-12-05");
  /* the months read for a question are let go; their figures come back from the files */
  du_store_trim (s, &today);
  GDate a = day ("2026-01-01"), b = day ("2026-01-31");
  DuCounts total;
  du_store_usage (s, DU_NET_WIFI, &a, &b, NULL, NULL, &total);
  g_assert_cmpuint (du_counts_all (&total), ==, 2);
  /* a line that does not read is skipped, the rest kept */
  g_autofree char *jan = g_build_filename (dir, "2026-01.tsv", NULL);
  g_assert_true (g_file_set_contents (jan, "# vibeos-datausage 1\n05\twifi\tx\t1\t2\t3\t4\n06\twifi\ty\tq\t1\t1\t1\n"
                                      "40\twifi\tz\t1\t1\t1\t1\n07\tsky\tz\t1\t1\t1\t1\n07\twifi\tz\t1\t1\t1\n", -1,
                                      NULL));
  du_store_trim (s, &today);
  du_store_usage (s, DU_NET_WIFI, &a, &b, NULL, NULL, &total);
  g_assert_cmpuint (du_counts_all (&total), ==, 10);
  rm_dir (dir);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/datausage/store/add-flush-read", test_add_flush_read);
  g_test_add_func ("/datausage/store/system-share", test_system_share);
  g_test_add_func ("/datausage/store/prune-trim", test_prune_trim);
  return g_test_run ();
}
