/* The interfaces as data usage sees them (du-net.h), on a made-up /sys/class/net and /proc/net. */
#include "../du-net.h"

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
iface (const char *name, guint index, guint type, const char *uevent)
{
  g_autofree char *i = g_strdup_printf ("net/%s/ifindex", name), *iv = g_strdup_printf ("%u\n", index);
  g_autofree char *t = g_strdup_printf ("net/%s/type", name), *tv = g_strdup_printf ("%u\n", type);
  g_autofree char *u = g_strdup_printf ("net/%s/uevent", name);
  put (i, iv);
  put (t, tv);
  put (u, uevent ? uevent : "");
}

static void
counters (const char *name, guint64 rx, guint64 tx, guint64 rxp, guint64 txp)
{
  const char *files[] = { "rx_bytes", "tx_bytes", "rx_packets", "tx_packets" };
  guint64 v[] = { rx, tx, rxp, txp };
  for (guint i = 0; i < 4; i++) {
    g_autofree char *f = g_strdup_printf ("net/%s/statistics/%s", name, files[i]);
    g_autofree char *s = g_strdup_printf ("%" G_GUINT64_FORMAT "\n", v[i]);
    put (f, s);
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

static DuIfDelta *
delta_of (GArray *deltas, const char *name)
{
  for (guint i = 0; i < deltas->len; i++) {
    DuIfDelta *d = &g_array_index (deltas, DuIfDelta, i);
    if (!strcmp (d->iface->name, name))
      return d;
  }
  return NULL;
}

static void
make_phone (void)
{
  g_autoptr (GError) error = NULL;
  root = g_dir_make_tmp ("du-net-XXXXXX", &error);
  g_assert_no_error (error);
  iface ("lo", 1, 772, NULL);
  iface ("wlan0", 2, 1, "DEVTYPE=wlan\nINTERFACE=wlan0\n");
  put ("net/wlan0/phy80211/name", "phy0\n");
  iface ("rmnet_ipa0", 3, 519, NULL);
  put ("net/rmnet_ipa0/upper_rmnet_data0/ifindex", "4\n");
  iface ("rmnet_data0", 4, 530, NULL);
  iface ("usb0", 5, 1, "DEVTYPE=gadget\n");
  iface ("tun0", 6, 65534, NULL);
  iface ("waydroid0", 7, 1, "DEVTYPE=bridge\n");
  iface ("wwan0", 8, 65534, "DEVTYPE=wwan\n");
  iface ("p2p-wlan0-0", 9, 1, "DEVTYPE=wlan\n");
  iface ("enx001122", 10, 1, NULL);
  const char *all[] = { "lo", "wlan0", "rmnet_ipa0", "rmnet_data0", "usb0", "tun0", "waydroid0", "wwan0",
                        "p2p-wlan0-0", "enx001122" };
  for (guint i = 0; i < G_N_ELEMENTS (all); i++)
    counters (all[i], 0, 0, 0, 0);
}

static void
test_guess (void)
{
  make_phone ();
  g_autofree char *net = g_build_filename (root, "net", NULL);
  static const struct { const char *name; DuIfRole role; DuNet net; const char *down; } want[] = {
    { "lo", DU_IF_NONE }, { "wlan0", DU_IF_UPLINK, DU_NET_WIFI }, { "rmnet_ipa0", DU_IF_NONE },
    { "rmnet_data0", DU_IF_UPLINK, DU_NET_MOBILE }, { "usb0", DU_IF_NONE }, { "tun0", DU_IF_VPN },
    { "waydroid0", DU_IF_DOWNSTREAM, 0, DU_APP_ANDROID }, { "wwan0", DU_IF_UPLINK, DU_NET_MOBILE },
    { "p2p-wlan0-0", DU_IF_NONE }, { "enx001122", DU_IF_UPLINK, DU_NET_WIRED },
  };
  for (guint i = 0; i < G_N_ELEMENTS (want); i++) {
    DuNet n = DU_N_NETS;
    const char *down = NULL;
    DuIfRole role = du_ifaces_guess (net, want[i].name, &n, &down);
    g_test_message ("%s", want[i].name);
    g_assert_cmpint (role, ==, want[i].role);
    if (role == DU_IF_UPLINK)
      g_assert_cmpint (n, ==, want[i].net);
    g_assert_cmpstr (down, ==, want[i].down);
  }
  rm_tree (root);
  g_clear_pointer (&root, g_free);
}

static void
test_read (void)
{
  make_phone ();
  g_autofree char *net = g_build_filename (root, "net", NULL);
  g_autofree char *state = g_build_filename (root, "readings", NULL);
  counters ("wlan0", 10000 + 14 * 10, 2000 + 14 * 5, 10, 5);
  counters ("rmnet_data0", 3000, 300, 3, 2);
  counters ("rmnet_ipa0", 3100, 310, 3, 2);
  counters ("usb0", 5000, 5000, 9, 9);
  {
    g_autoptr (DuIfaces) f = du_ifaces_new (net, state, TRUE);
    du_ifaces_scan (f);
    g_assert_cmpint (du_ifaces_lookup (f, 2)->role, ==, DU_IF_UPLINK);
    g_assert_true (du_ifaces_lookup (f, 2)->ether);
    g_assert_false (du_ifaces_lookup (f, 4)->ether);
    /* the boot's first reading counts from 0: the Ethernet headers taken off Wi-Fi's */
    g_autoptr (GArray) d = du_ifaces_read (f);
    g_assert_cmpuint (d->len, ==, 2);
    g_assert_cmpuint (delta_of (d, "wlan0")->rx, ==, 10000);
    g_assert_cmpuint (delta_of (d, "wlan0")->tx, ==, 2000);
    g_assert_cmpuint (delta_of (d, "rmnet_data0")->rx, ==, 3000);
    g_assert_null (delta_of (d, "usb0"));
    g_assert_null (delta_of (d, "rmnet_ipa0"));
    /* the next: what came since */
    counters ("wlan0", 10140 + 1000 + 14 * 2, 2070, 12, 5);
    g_autoptr (GArray) d2 = du_ifaces_read (f);
    g_assert_cmpuint (d2->len, ==, 1);
    g_assert_cmpuint (delta_of (d2, "wlan0")->rx, ==, 1000);
    g_assert_cmpuint (delta_of (d2, "wlan0")->tx, ==, 0);
    /* NetworkManager says wlan0 is a hotspot now */
    du_ifaces_set_class (f, "wlan0", TRUE, DU_IF_DOWNSTREAM, DU_NET_WIFI, DU_APP_TETHERING);
    g_assert_cmpint (du_ifaces_lookup (f, 2)->role, ==, DU_IF_DOWNSTREAM);
    du_ifaces_scan (f);
    g_assert_cmpstr (du_ifaces_lookup (f, 2)->down_app, ==, DU_APP_TETHERING);
    du_ifaces_set_class (f, "wlan0", FALSE, DU_IF_NONE, DU_NET_WIFI, NULL);
    du_ifaces_scan (f);
    g_assert_cmpint (du_ifaces_lookup (f, 2)->role, ==, DU_IF_UPLINK);
  }
  /* a daemon after it (restarted) goes on from the readings it left: nothing counted twice, nothing lost */
  counters ("rmnet_data0", 3500, 330, 4, 3);
  {
    g_autoptr (DuIfaces) f = du_ifaces_new (net, state, TRUE);
    du_ifaces_scan (f);
    g_autoptr (GArray) d = du_ifaces_read (f);
    g_assert_cmpuint (d->len, ==, 1);
    g_assert_cmpuint (delta_of (d, "rmnet_data0")->rx, ==, 500);
    g_assert_cmpuint (delta_of (d, "rmnet_data0")->tx, ==, 30);
    /* the interface came back (its module loaded again): its counters start from 0 */
    counters ("rmnet_data0", 200, 20, 1, 1);
    g_autoptr (GArray) d2 = du_ifaces_read (f);
    g_assert_cmpuint (delta_of (d2, "rmnet_data0")->rx, ==, 200);
    /* an interface gone, and its index another's */
    g_autofree char *gone = g_build_filename (root, "net", "wwan0", NULL);
    rm_tree (gone);
    du_ifaces_scan (f);
    g_assert_false (du_ifaces_lookup (f, 8)->present);
    du_ifaces_forget_gone (f);
    g_assert_null (du_ifaces_lookup (f, 8));
    iface ("rmnet_data1", 8, 530, NULL);
    counters ("rmnet_data1", 50, 5, 1, 1);
    du_ifaces_scan (f);
    g_autoptr (GArray) d3 = du_ifaces_read (f);
    g_assert_cmpuint (delta_of (d3, "rmnet_data1")->rx, ==, 50);
  }
  /* started later than the boot, with no readings: counts from its first reading on */
  g_remove (state);
  counters ("rmnet_data0", 900, 90, 2, 2);
  {
    g_autoptr (DuIfaces) f = du_ifaces_new (net, state, FALSE);
    du_ifaces_scan (f);
    g_autoptr (GArray) d = du_ifaces_read (f);
    g_assert_cmpuint (d->len, ==, 0);
    counters ("rmnet_data0", 1000, 90, 3, 2);
    g_autoptr (GArray) d2 = du_ifaces_read (f);
    g_assert_cmpuint (delta_of (d2, "rmnet_data0")->rx, ==, 100);
    /* but one that comes up after it started is counted from 0 */
    iface ("rmnet_data2", 12, 530, NULL);
    counters ("rmnet_data2", 70, 7, 1, 1);
    du_ifaces_scan (f);
    g_autoptr (GArray) d3 = du_ifaces_read (f);
    g_assert_cmpuint (delta_of (d3, "rmnet_data2")->rx, ==, 70);
  }
  rm_tree (root);
  g_clear_pointer (&root, g_free);
}

static void
test_primary (void)
{
  make_phone ();
  g_autofree char *net = g_build_filename (root, "net", NULL);
  g_autofree char *proc_net = g_build_filename (root, "proc-net", NULL);
  g_autoptr (DuIfaces) f = du_ifaces_new (net, NULL, TRUE);
  du_ifaces_scan (f);
  DuNet n;
  g_assert_false (du_ifaces_primary (f, proc_net, &n));
  const char *head = "Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\t\tMTU\tWindow\tIRTT\n";
  /* Wi-Fi before mobile data (the lower metric); a VPN's default route is no network of its own */
  g_autofree char *both = g_strconcat (head,
                                       "tun0\t00000000\t00000000\t0001\t0\t0\t50\t00000000\t0\t0\t0\n"
                                       "rmnet_data0\t00000000\t00000000\t0001\t0\t0\t700\t00000000\t0\t0\t0\n"
                                       "wlan0\t00000000\t0101A8C0\t0003\t0\t0\t600\t00000000\t0\t0\t0\n"
                                       "wlan0\t0001A8C0\t00000000\t0001\t0\t0\t600\t00FFFFFF\t0\t0\t0\n", NULL);
  put ("proc-net/route", both);
  g_assert_true (du_ifaces_primary (f, proc_net, &n));
  g_assert_cmpint (n, ==, DU_NET_WIFI);
  g_autofree char *mobile = g_strconcat (head,
                                         "rmnet_data0\t00000000\t00000000\t0001\t0\t0\t700\t00000000\t0\t0\t0\n", NULL);
  put ("proc-net/route", mobile);
  g_assert_true (du_ifaces_primary (f, proc_net, &n));
  g_assert_cmpint (n, ==, DU_NET_MOBILE);
  /* IPv6 only */
  put ("proc-net/route", head);
  put ("proc-net/ipv6_route",
       "fe800000000000000000000000000000 40 00000000000000000000000000000000 00 00000000000000000000000000000000 "
       "00000100 00000001 00000000 00000001     wlan0\n"
       "00000000000000000000000000000000 00 00000000000000000000000000000000 00 fe800000000000000000000000000001 "
       "00000400 00000001 00000000 00000003 rmnet_data0\n");
  g_assert_true (du_ifaces_primary (f, proc_net, &n));
  g_assert_cmpint (n, ==, DU_NET_MOBILE);
  rm_tree (root);
  g_clear_pointer (&root, g_free);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/datausage/net/guess", test_guess);
  g_test_add_func ("/datausage/net/read", test_read);
  g_test_add_func ("/datausage/net/primary", test_primary);
  return g_test_run ();
}
