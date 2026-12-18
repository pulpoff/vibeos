/* The CPU (info-cpu.h): cores, clusters, their names, the instruction set, on the fixture trees */
#include "info-cpu.h"
#include "info-sysfs.h"

#include <glib/gstdio.h>
#include <string.h>

static InfoCpu *
read_from (const char *name)
{
  g_autofree char *root = g_build_filename (g_getenv ("INFO_FIXTURES"), name, NULL);

  info_root_set (root);
  return info_cpu_read ();
}

static void
test_exynos (void)
{
  g_autoptr(InfoCpu) cpu = read_from ("s10e");
  InfoCluster *c;
  g_autofree char *name0 = NULL, *name2 = NULL, *isa = NULL, *features = NULL;

  g_assert_false (cpu->x86);
  g_assert_cmpuint (cpu->cores->len, ==, 8);
  /* three clusters: 4 A55, 2 A75, 2 Exynos M4 */
  g_assert_cmpuint (cpu->clusters->len, ==, 3);
  c = &g_array_index (cpu->clusters, InfoCluster, 0);
  g_assert_cmpint (c->count, ==, 4);
  g_assert_cmpint (c->max_khz, ==, 1950000);
  name0 = info_cpu_core_name (c->implementer, c->part);
  g_assert_cmpstr (name0, ==, "Cortex-A55");
  g_assert_cmpuint (c->variant, ==, 1);
  c = &g_array_index (cpu->clusters, InfoCluster, 1);
  g_assert_cmpint (c->count, ==, 2);
  g_assert_cmpuint (c->part, ==, 0xd0a);
  g_assert_cmpuint (c->variant, ==, 2);
  g_assert_cmpuint (c->revision, ==, 1);
  c = &g_array_index (cpu->clusters, InfoCluster, 2);
  g_assert_cmpint (c->count, ==, 2);
  g_assert_cmpint (c->first, ==, 6);
  name2 = info_cpu_core_name (c->implementer, c->part);
  g_assert_cmpstr (name2, ==, "Exynos M4");
  g_assert_cmpint (info_cpu_min_khz (cpu), ==, 442000);
  g_assert_cmpint (info_cpu_max_khz (cpu), ==, 2530000);
  isa = info_cpu_isa (cpu);
  g_assert_cmpstr (isa, ==, "ARMv8.2-A");
  features = info_cpu_features (cpu);
  g_assert_true (g_str_has_prefix (features, "fp, asimd, "));
  g_assert_cmpint (g_array_index (cpu->cores, InfoCore, 0).cur_khz, ==, 1300000);
  g_assert_true (g_array_index (cpu->cores, InfoCore, 7).online);
  /* one sample: no load yet; a second of the same file: no time passed, still none */
  g_assert_cmpint (cpu->load, ==, -1);
  info_cpu_refresh (cpu);
  g_assert_cmpint (cpu->load, ==, -1);
}

static void
test_x86 (void)
{
  g_autoptr(InfoCpu) cpu = read_from ("pc");
  g_autofree char *isa = NULL, *features = NULL;

  g_assert_true (cpu->x86);
  g_assert_cmpuint (cpu->cores->len, ==, 8);
  g_assert_cmpuint (cpu->clusters->len, ==, 1);
  g_assert_cmpint (cpu->physical_cores, ==, 4);
  g_assert_cmpint (cpu->family, ==, 6);
  g_assert_cmpint (cpu->model, ==, 165);
  g_assert_cmpint (cpu->stepping, ==, 3);
  g_assert_cmpstr (cpu->vendor_id, ==, "GenuineIntel");
  isa = info_cpu_isa (cpu);
  g_assert_cmpstr (isa, ==, "x86-64-v3");
  features = info_cpu_features (cpu);
  g_assert_nonnull (strstr (features, "AVX2"));
  g_assert_null (strstr (features, "AVX-512"));
}

static void
test_offline (void)
{
  g_autoptr(InfoCpu) cpu = read_from ("surya");
  InfoCore *core7;
  g_autofree char *gold = NULL, *isa = NULL;

  g_assert_cmpuint (cpu->cores->len, ==, 8);
  g_assert_cmpuint (cpu->clusters->len, ==, 2);
  core7 = &g_array_index (cpu->cores, InfoCore, 7);
  g_assert_false (core7->online);
  g_assert_cmpint (core7->cur_khz, ==, -1);
  g_assert_cmpint (g_array_index (cpu->clusters, InfoCluster, 0).count, ==, 6);
  gold = info_cpu_core_name (0x51, 0x804);
  g_assert_cmpstr (gold, ==, "Kryo 4xx Gold");
  g_assert_cmpuint (g_array_index (cpu->clusters, InfoCluster, 1).variant, ==, 0xd);
  g_assert_cmpuint (g_array_index (cpu->clusters, InfoCluster, 1).revision, ==, 14);
  isa = info_cpu_isa (cpu);
  g_assert_cmpstr (isa, ==, "ARMv8.2-A");
}

static void
test_nothing (void)
{
  g_autofree char *empty = g_dir_make_tmp ("info-XXXXXX", NULL);
  g_autoptr(InfoCpu) cpu = NULL;
  g_autofree char *isa = NULL;

  info_root_set (empty);
  cpu = info_cpu_read ();
  g_assert_cmpuint (cpu->cores->len, ==, 0);
  g_assert_cmpint (info_cpu_max_khz (cpu), ==, -1);
  isa = info_cpu_isa (cpu);
  g_assert_null (isa);
  g_rmdir (empty);
}

static void
test_list (void)
{
  g_autoptr(GArray) a = g_array_new (FALSE, FALSE, sizeof (int));

  g_assert_true (info_cpu_parse_list ("0-3,5,7-8", a));
  g_assert_cmpuint (a->len, ==, 7);
  g_assert_cmpint (g_array_index (a, int, 4), ==, 5);
  g_array_set_size (a, 0);
  g_assert_false (info_cpu_parse_list ("", a));
  g_assert_false (info_cpu_parse_list ("x", a));
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/cpu/exynos", test_exynos);
  g_test_add_func ("/cpu/x86", test_x86);
  g_test_add_func ("/cpu/offline", test_offline);
  g_test_add_func ("/cpu/nothing", test_nothing);
  g_test_add_func ("/cpu/list", test_list);
  return g_test_run ();
}
