/* Reading the kernel's files under a root (info-sysfs.h), on the fixture trees */
#include "info-sysfs.h"

static void
use (const char *name)
{
  g_autofree char *root = g_build_filename (g_getenv ("INFO_FIXTURES"), name, NULL);

  info_root_set (root);
}

static void
test_read (void)
{
  g_autofree char *model = NULL, *missing = NULL, *uptime = NULL;
  gint64 v = 0;
  double d = 0;

  use ("s10e");
  model = info_read_line ("/proc/device-tree/model");
  g_assert_cmpstr (model, ==, "Samsung Galaxy S10e (SM-G970F)");
  missing = info_read ("/proc/nothing");
  g_assert_null (missing);
  g_assert_true (info_read_int ("/sys/devices/system/cpu/cpu0/regs/identification/midr_el1", &v));
  g_assert_cmpint (v, ==, 0x411fd050);
  g_assert_true (info_read_intf (&v, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", 6));
  g_assert_cmpint (v, ==, 2530000);
  g_assert_true (info_read_double ("/sys/bus/iio/devices/iio:device0/in_accel_scale", &d));
  g_assert_cmpfloat_with_epsilon (d, 0.002394202, 1e-9);
  g_assert_false (info_read_int ("/proc/nothing", &v));
  uptime = info_read_line ("/proc/uptime");
  g_assert_cmpstr (uptime, ==, "29198.48 87851.60");
}

static void
test_strv (void)
{
  g_auto(GStrv) compat = NULL;

  use ("s10e");
  compat = info_read_strv ("/proc/device-tree/compatible");
  g_assert_cmpuint (g_strv_length (compat), ==, 2);
  g_assert_cmpstr (compat[0], ==, "samsung,beyond0lte");
  g_assert_cmpstr (compat[1], ==, "samsung,exynos9820");
}

static void
test_dir (void)
{
  g_autoptr(GPtrArray) zones = NULL, none = NULL;

  use ("s10e");
  zones = info_dir ("/sys/class/thermal", "thermal_zone");
  g_assert_cmpuint (zones->len, ==, 6);
  g_assert_cmpstr (zones->pdata[0], ==, "thermal_zone0");
  g_assert_cmpstr (zones->pdata[5], ==, "thermal_zone5");
  none = info_dir ("/sys/class/nothing", NULL);
  g_assert_cmpuint (none->len, ==, 0);
}

static void
test_link (void)
{
  g_autofree char *device = NULL, *driver = NULL, *devfreq = NULL;

  use ("s10e");
  /* card2 is itself a link into /sys/devices, and its device's link counts from there */
  device = info_link ("/sys/class/drm/card2/device");
  g_assert_cmpstr (device, ==, "/sys/devices/platform/soc@0/18500000.gpu");
  driver = info_link ("/sys/class/drm/card2/device/driver");
  g_assert_cmpstr (driver, ==, "/sys/bus/platform/drivers/panfrost");
  devfreq = info_link ("/sys/class/devfreq/18500000.gpu");
  g_assert_cmpstr (devfreq, ==, "/sys/devices/platform/soc@0/18500000.gpu/devfreq/18500000.gpu");
}

static void
test_keyfile (void)
{
  const char *text = "NAME=\"Debian GNU/Linux\"\nID=debian\nEMPTY=\nQ='x y'\n";
  g_autofree char *name = info_keyfile_get (text, "NAME");
  g_autofree char *id = info_keyfile_get (text, "ID");
  g_autofree char *q = info_keyfile_get (text, "Q");
  g_autofree char *none = info_keyfile_get (text, "NAM");

  g_assert_cmpstr (name, ==, "Debian GNU/Linux");
  g_assert_cmpstr (id, ==, "debian");
  g_assert_cmpstr (q, ==, "x y");
  g_assert_null (none);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/sysfs/read", test_read);
  g_test_add_func ("/sysfs/strv", test_strv);
  g_test_add_func ("/sysfs/dir", test_dir);
  g_test_add_func ("/sysfs/link", test_link);
  g_test_add_func ("/sysfs/keyfile", test_keyfile);
  return g_test_run ();
}
