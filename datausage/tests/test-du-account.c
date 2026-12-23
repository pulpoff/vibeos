/* One reading's traffic into the store (du-account.h): the apps' on their networks, in front and behind, through a
 * VPN, the hotspot's and the Android container's from what their interfaces carried, each network's own count. */
#include "../du-account.h"
#include "../du-bpf.h"
#include "../du-cycle.h"

#include <glib/gstdio.h>
#include <string.h>

static char *root;

static void
put (const char *rel, const char *text)
{
  g_autofree char *p = g_build_filename (root, rel, NULL);
  g_autofree char *dir = g_path_get_dirname (p);
  g_assert_cmpint (g_mkdir_with_parents (dir, 0755), ==, 0);
  g_assert_true (g_file_set_contents (p, text, -1, NULL));
}

static void
iface (const char *name, guint index, const char *extra)
{
  g_autofree char *i = g_strdup_printf ("net/%s/ifindex", name), *iv = g_strdup_printf ("%u\n", index);
  g_autofree char *t = g_strdup_printf ("net/%s/type", name);
  put (i, iv);
  put (t, "1\n");
  if (extra) {
    g_autofree char *e = g_strdup_printf ("net/%s/%s", name, extra);
    put (e, "x\n");
  }
}

static void
rm_tree (const char *dir)
{
  g_autoptr (GDir) d = g_dir_open (dir, 0, NULL);
  const char *name;
  while (d && (name = g_dir_read_name (d))) {
    g_autofree char *p = g_build_filename (dir, name, NULL);
    if (g_file_test (p, G_FILE_TEST_IS_DIR))
      rm_tree (p);
    else
      g_remove (p);
  }
  g_rmdir (dir);
}

static const char *
resolve (guint64 cgroup, guint32 pid, gpointer data)
{
  switch (pid) {
  case 200: return "vibeos.Browser";
  case 300: return "vibeos.Podcasts";
  default: return DU_APP_SYSTEM;
  }
}

static DuBpfCount
count (guint32 pid, guint32 ifindex, guint64 rx, guint64 tx)
{
  DuBpfCount c = { .cgroup = 7, .pid = pid, .ifindex = ifindex, .rx_bytes = rx, .tx_bytes = tx, .rx_packets = 1,
                   .tx_packets = 1 };
  return c;
}

static DuCounts
raw (DuStore *s, const GDate *d, DuNet net, const char *app)
{
  g_autoptr (GArray) a = du_store_app_days (s, net, app, d, d);
  return g_array_index (a, DuCounts, 0);
}

static void
test_account (void)
{
  g_autoptr (GError) error = NULL;
  root = g_dir_make_tmp ("du-account-XXXXXX", &error);
  g_assert_no_error (error);
  iface ("lo", 1, NULL);
  iface ("wlan0", 2, "wireless/x");
  iface ("rmnet_data0", 4, NULL);
  iface ("usb0", 5, NULL);
  iface ("tun0", 6, NULL);
  iface ("waydroid0", 7, NULL);
  iface ("ap0", 11, "phy80211/name");
  g_autofree char *net = g_build_filename (root, "net", NULL), *store_dir = g_build_filename (root, "store", NULL);
  g_autoptr (DuIfaces) f = du_ifaces_new (net, NULL, TRUE);
  du_ifaces_set_class (f, "ap0", TRUE, DU_IF_DOWNSTREAM, DU_NET_WIFI, DU_APP_TETHERING);
  du_ifaces_scan (f);
  g_assert_cmpint (du_ifaces_lookup (f, 11)->role, ==, DU_IF_DOWNSTREAM);
  g_autoptr (DuStore) s = du_store_new (store_dir);
  GDate d;
  g_assert_true (du_day_parse ("2026-12-23", &d));

  g_autoptr (GArray) counts = g_array_new (FALSE, FALSE, sizeof (DuBpfCount));
  DuBpfCount cs[] = {
    count (200, 2, 1000, 100),   /* the Browser on Wi-Fi, in front */
    count (300, 4, 500, 50),     /* Podcasts on mobile data, behind */
    count (200, 6, 300, 30),     /* the Browser through the VPN, out by mobile data */
    count (500, 7, 40, 40),      /* the phone talking to the container (adb): no internet */
    count (600, 11, 100, 200),   /* the hotspot's DHCP and DNS: no internet either */
    count (300, 5, 9, 9),        /* the developer's USB link: not counted */
    count (300, 99, 9, 9),       /* an interface not known: not counted */
    count (300, 4, 0, 0),
  };
  g_array_append_vals (counts, cs, G_N_ELEMENTS (cs));
  g_autoptr (GArray) deltas = g_array_new (FALSE, FALSE, sizeof (DuIfDelta));
  DuIfDelta ds[] = {
    { du_ifaces_lookup (f, 2), 1200, 150 },
    { du_ifaces_lookup (f, 4), 4000, 1200 },
    { du_ifaces_lookup (f, 7), 1040, 2040 },
    { du_ifaces_lookup (f, 11), 5000, 9000 },
  };
  g_array_append_vals (deltas, ds, G_N_ELEMENTS (ds));
  du_account (s, &d, counts, deltas, f, TRUE, DU_NET_MOBILE, "vibeos.Browser", resolve, NULL);

  DuCounts c = raw (s, &d, DU_NET_WIFI, "vibeos.Browser");
  g_assert_cmpuint (c.rx_fg, ==, 1000);
  g_assert_cmpuint (c.tx_fg, ==, 100);
  g_assert_cmpuint (c.rx_bg, ==, 0);
  c = raw (s, &d, DU_NET_MOBILE, "vibeos.Podcasts");
  g_assert_cmpuint (c.rx_bg, ==, 500);
  g_assert_cmpuint (c.tx_bg, ==, 50);
  g_assert_cmpuint (c.rx_fg, ==, 0);
  c = raw (s, &d, DU_NET_MOBILE, "vibeos.Browser");
  g_assert_cmpuint (c.rx_fg, ==, 300);
  g_assert_cmpuint (c.tx_fg, ==, 30);
  c = raw (s, &d, DU_NET_MOBILE, DU_APP_VPN);
  g_assert_cmpuint (du_counts_rx (&c), ==, 300);
  g_assert_cmpuint (du_counts_tx (&c), ==, 30);
  c = raw (s, &d, DU_NET_WIFI, DU_APP_TOTAL);
  g_assert_cmpuint (du_counts_rx (&c), ==, 1200);
  g_assert_cmpuint (du_counts_tx (&c), ==, 150);
  c = raw (s, &d, DU_NET_MOBILE, DU_APP_TOTAL);
  g_assert_cmpuint (du_counts_rx (&c), ==, 4000);
  /* the container sent 1000 out by the uplink (in on its bridge) and was sent 2000 */
  c = raw (s, &d, DU_NET_MOBILE, DU_APP_ANDROID);
  g_assert_cmpuint (du_counts_rx (&c), ==, 2000);
  g_assert_cmpuint (du_counts_tx (&c), ==, 1000);
  c = raw (s, &d, DU_NET_MOBILE, DU_APP_TETHERING);
  g_assert_cmpuint (du_counts_rx (&c), ==, 8800);
  g_assert_cmpuint (du_counts_tx (&c), ==, 4900);
  /* the hotspot's own count is not Wi-Fi's: it is the devices' */
  c = raw (s, &d, DU_NET_WIFI, DU_APP_TETHERING);
  g_assert_cmpuint (du_counts_all (&c), ==, 0);
  c = raw (s, &d, DU_NET_MOBILE, DU_APP_SYSTEM);
  g_assert_cmpuint (du_counts_all (&c), ==, 0);

  /* with no network out, nothing goes through a VPN or the hotspot */
  g_autoptr (DuStore) s2 = du_store_new (store_dir);
  du_account (s2, &d, counts, deltas, f, FALSE, DU_NET_MOBILE, NULL, resolve, NULL);
  c = raw (s2, &d, DU_NET_MOBILE, DU_APP_VPN);
  g_assert_cmpuint (du_counts_all (&c), ==, 0);
  c = raw (s2, &d, DU_NET_MOBILE, DU_APP_TETHERING);
  g_assert_cmpuint (du_counts_all (&c), ==, 0);
  c = raw (s2, &d, DU_NET_WIFI, "vibeos.Browser");
  g_assert_cmpuint (c.rx_bg, ==, 1000);
  g_assert_cmpuint (c.rx_fg, ==, 0);

  rm_tree (root);
  g_clear_pointer (&root, g_free);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/datausage/account", test_account);
  return g_test_run ();
}
