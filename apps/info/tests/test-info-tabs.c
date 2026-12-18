/* What each tab shows (info-tabs.h), on the fixture trees: an S10e (Exynos 9820), a PC, a Snapdragon 732G phone, and
 * a root with nothing in it, where every value says it is not available */
#include "info-format.h"
#include "info-sysfs.h"
#include "info-tabs.h"

#include <glib/gstdio.h>
#include <locale.h>
#include <string.h>

static InfoPrefs prefs = { .gpu = TRUE, .cpu_load = TRUE, .sensors = TRUE };

static InfoState *
state_for (const char *name)
{
  g_autofree char *root = g_build_filename (g_getenv ("INFO_FIXTURES"), name, NULL);

  info_root_set (root);
  return info_state_new ();
}

static const char *
value (InfoTable *t, const char *id)
{
  const InfoItem *item = info_table_find (t, id);

  if (!item)
    g_error ("no row %s", id);
  return item->value;
}

static const char *
label (InfoTable *t, const char *id)
{
  const InfoItem *item = info_table_find (t, id);

  if (!item)
    g_error ("no row %s", id);
  return item->label;
}

static void
test_s10e (void)
{
  g_autoptr(InfoState) state = state_for ("s10e");
  InfoEnv env = { .px_width = 1080, .px_height = 2280, .width_mm = 62, .height_mm = 131, .scale = 2.5,
                  .refresh_mhz = 60000, .proxy = TRUE, .has_accel = TRUE, .has_light = TRUE, .has_proximity = TRUE,
                  .has_compass = TRUE, .accel_orientation = "normal", .light_unit = "lux", .light_level = 6,
                  .heading = 300.27 };
  g_autoptr(InfoTable) soc = info_tab_soc (state, &prefs, &env);
  g_autoptr(InfoTable) device = info_tab_device (state, &prefs, &env);
  g_autoptr(InfoTable) system = info_tab_system (state, &prefs, &env);
  g_autoptr(InfoTable) battery = info_tab_battery (state, &prefs, &env);
  g_autoptr(InfoTable) thermal = info_tab_thermal (state, &prefs, &env);
  g_autoptr(InfoTable) sensors = info_tab_sensors (state, &prefs, &env);

  g_assert_cmpstr (label (soc, "soc"), ==, "Samsung Exynos 9820");
  g_assert_cmpstr (value (soc, "soc"), ==, "2.53 GHz");
  g_assert_cmpstr (value (soc, "model"), ==, "samsung,exynos9820");
  g_assert_cmpstr (value (soc, "cores"), ==, "8");
  g_assert_cmpstr (value (soc, "clusters"), ==, "Yes, 3 clusters");
  g_assert_cmpstr (value (soc, "arch"), ==, "Cortex-A55, Cortex-A75, Exynos M4");
  g_assert_cmpstr (value (soc, "topology"), ==,
                   "4x Cortex-A55 @ 1.95 GHz\n2x Cortex-A75 @ 2.31 GHz\n2x Exynos M4 @ 2.53 GHz");
  g_assert_cmpstr (value (soc, "isa"), ==, "ARMv8.2-A");
  g_assert_cmpstr (value (soc, "revision"), ==, "r1p0, r2p1, r1p0");
  g_assert_cmpstr (value (soc, "process"), ==, "8 nm");
  g_assert_cmpstr (value (soc, "clock"), ==, "442 MHz - 2.53 GHz");
  g_assert_cmpstr (value (soc, "cpu.0"), ==, "1300 MHz");
  g_assert_cmpstr (value (soc, "cpu.6"), ==, "520 MHz");
  g_assert_cmpstr (value (soc, "governor"), ==, "schedutil");
  g_assert_cmpstr (value (soc, "gpu.vendor"), ==, "ARM");
  g_assert_cmpstr (value (soc, "gpu.renderer"), ==, "Mali-G76 MP12 @ 702 MHz");
  g_assert_cmpstr (value (soc, "gpu.clock"), ==, "156 MHz");
  g_assert_cmpstr (value (soc, "gpu.load"), ==, "Not available");
  g_assert_cmpstr (value (soc, "gpu.driver"), ==, "panfrost");
  g_assert_cmpstr (value (soc, "gpu.governor"), ==, "simple_ondemand");

  g_assert_cmpstr (value (device, "model"), ==, "Samsung Galaxy S10e (SM-G970F)");
  g_assert_cmpstr (value (device, "maker"), ==, "Samsung");
  g_assert_cmpstr (value (device, "board"), ==, "samsung,beyond0lte");
  g_assert_cmpstr (value (device, "screen.size"), ==, "5.71 inches");
  g_assert_cmpstr (value (device, "screen.resolution"), ==, "1080 x 2280 pixels");
  g_assert_cmpstr (value (device, "screen.density"), ==, "442 dpi");
  g_assert_cmpstr (value (device, "screen.scale"), ==, "250%");
  g_assert_cmpstr (value (device, "screen.refresh"), ==, "60 Hz");
  g_assert_cmpstr (value (device, "ram"), ==, "5464 MB");
  g_assert_cmpstr (value (device, "ram.free"), ==, "883 MB (16%)");
  g_assert_cmpstr (value (device, "swap"), ==, "3071 MB (1429 MB free)");
  g_assert_nonnull (value (device, "storage"));

  g_assert_cmpstr (value (system, "vibeos"), ==, "0.2.4");
  g_assert_cmpstr (value (system, "debian"), ==, "forky/sid");
  g_assert_cmpstr (value (system, "os"), ==, "Debian GNU/Linux forky/sid");
  g_assert_cmpstr (value (system, "bootloader"), ==, "Not available");
  g_assert_cmpstr (value (system, "kernel.arch"), ==, "aarch64");
  g_assert_cmpstr (value (system, "kernel"), ==, "7.2.15-s10e-3\n#1 SMP PREEMPT Tue Dec  1 02:23:34 CET 2026");
  g_assert_cmpstr (value (system, "uptime"), ==, "08:06:38");
  g_assert_nonnull (value (system, "admin"));

  g_assert_cmpstr (value (battery, "health"), ==, "Good");
  g_assert_cmpstr (value (battery, "level"), ==, "52%");
  g_assert_cmpstr (value (battery, "source"), ==, "USB");
  g_assert_cmpstr (value (battery, "status"), ==, "Discharging");
  g_assert_cmpstr (value (battery, "technology"), ==, "Li-ion");
  g_assert_cmpstr (value (battery, "temperature"), ==, "29.0 °C");
  g_assert_cmpstr (value (battery, "voltage"), ==, "3738 mV");
  g_assert_cmpstr (value (battery, "current"), ==, "-677 mA");
  g_assert_cmpstr (value (battery, "power"), ==, "2.53 W");
  g_assert_cmpstr (value (battery, "design"), ==, "3000 mAh");
  g_assert_cmpstr (value (battery, "full"), ==, "2283 mAh (76%)");
  g_assert_cmpstr (value (battery, "charge"), ==, "1257 mAh");
  g_assert_cmpstr (value (battery, "cycles"), ==, "438");
  g_assert_cmpstr (label (battery, "time"), ==, "Time left");
  g_assert_cmpstr (value (battery, "time"), ==, "2 h 14 min");
  g_assert_null (info_table_find (battery, "peripherals"));

  g_assert_cmpstr (value (thermal, "battery"), ==, "29.0 °C");
  g_assert_cmpstr (label (thermal, "tz.1"), ==, "cpucl2-thermal");
  g_assert_cmpstr (value (thermal, "tz.1"), ==, "45.0 °C");
  g_assert_cmpstr (label (thermal, "tz.4"), ==, "g3d-thermal");
  /* the battery's own zone, shown once already */
  g_assert_null (info_table_find (thermal, "tz.0"));
  /* the hardware monitors there only mirror the zones and the battery */
  g_assert_null (info_table_find (thermal, "hwmon"));

  g_assert_cmpstr (label (sensors, "iio.0"), ==, "Accelerometer (bcm4775-accel)");
  g_assert_cmpstr (value (sensors, "iio.0"), ==, "X = 0.27 m/s², Y = 0.23 m/s², Z = 9.75 m/s²");
  g_assert_cmpstr (label (sensors, "iio.1"), ==, "Light sensor (bcm4775-light)");
  g_assert_cmpstr (value (sensors, "iio.1"), ==, "6.0 lux, Blue = 21, Clear = 6, Green = 1, Red = 8, 0 K");
  g_assert_cmpstr (value (sensors, "iio.2"), ==, "0, ADC = 534");
  g_assert_cmpstr (label (sensors, "iio.3"), ==, "Compass (bcm4775-compass)");
  g_assert_cmpstr (value (sensors, "iio.3"), ==, "302.8°");
  g_assert_cmpstr (value (sensors, "proxy.orientation"), ==, "Portrait");
  g_assert_cmpstr (value (sensors, "proxy.light"), ==, "6.0 lux");
  g_assert_cmpstr (value (sensors, "proxy.proximity"), ==, "Far");
  g_assert_cmpstr (value (sensors, "proxy.compass"), ==, "300°");
}

static void
test_pc (void)
{
  g_autoptr(InfoState) state = state_for ("pc");
  InfoEnv env = { 0 };
  InfoPrefs f = prefs;
  g_autoptr(InfoTable) soc = info_tab_soc (state, &prefs, &env);
  g_autoptr(InfoTable) device = info_tab_device (state, &prefs, &env);
  g_autoptr(InfoTable) system = info_tab_system (state, &prefs, &env);
  g_autoptr(InfoTable) battery = info_tab_battery (state, &prefs, &env);
  g_autoptr(InfoTable) thermal = NULL;
  g_autoptr(InfoTable) sensors = info_tab_sensors (state, &prefs, &env);

  g_assert_cmpstr (label (soc, "soc"), ==, "Intel Core i3-10100T");
  g_assert_cmpstr (value (soc, "soc"), ==, "3.80 GHz");
  g_assert_cmpstr (value (soc, "cores"), ==, "4");
  g_assert_cmpstr (value (soc, "threads"), ==, "8");
  g_assert_cmpstr (value (soc, "vendor"), ==, "Intel");
  g_assert_cmpstr (value (soc, "isa"), ==, "x86-64-v3");
  g_assert_cmpstr (value (soc, "revision"), ==, "Family 6, model 165, stepping 3");
  g_assert_cmpstr (value (soc, "process"), ==, "Not available");
  g_assert_cmpstr (value (soc, "clock"), ==, "800 MHz - 3.80 GHz");
  g_assert_cmpstr (value (soc, "cpu.7"), ==, "2900 MHz");
  g_assert_cmpstr (value (soc, "gpu.vendor"), ==, "Intel");
  g_assert_cmpstr (value (soc, "gpu.clock"), ==, "350 MHz");
  g_assert_cmpstr (value (soc, "gpu.driver"), ==, "i915");

  g_assert_cmpstr (value (device, "model"), ==, "OptiPlex 3080");
  g_assert_cmpstr (value (device, "maker"), ==, "Dell Inc.");
  g_assert_cmpstr (value (device, "board"), ==, "0M3F6C");
  g_assert_cmpstr (value (device, "hardware"), ==, "Desktop");
  g_assert_cmpstr (value (device, "screen.size"), ==, "Not available");

  g_assert_cmpstr (value (system, "vibeos"), ==, "0.2.4");
  g_assert_cmpstr (value (system, "debian"), ==, "13.8");
  g_assert_cmpstr (value (system, "firmware"), ==, "UEFI, Dell Inc. 2.36.0 (06/12/2025)");
  g_assert_cmpstr (value (system, "uptime"), ==, "16 days, 21:03:40");

  g_assert_cmpstr (label (battery, "none"), ==, "No battery");
  g_assert_cmpstr (label (battery, "peripheral.hidpp_battery_2"), ==, "Logitech Wireless Keyboard");
  g_assert_cmpstr (value (battery, "peripheral.hidpp_battery_2"), ==, "Normal");

  f.fahrenheit = TRUE;
  thermal = info_tab_thermal (state, &f, &env);
  g_assert_cmpstr (value (thermal, "tz.0"), ==, "113.0 °F");
  g_assert_nonnull (info_table_find (thermal, "hwmon"));
  g_assert_null (info_table_find (thermal, "hwmon.hwmon0.temp1"));
  g_assert_cmpstr (label (thermal, "hwmon.hwmon1.temp1"), ==, "nvme Composite");
  g_assert_cmpstr (value (thermal, "hwmon.hwmon1.temp1"), ==, "102.0 °F");
  g_assert_cmpstr (label (thermal, "hwmon.hwmon4.temp2"), ==, "coretemp Core 0");
  g_assert_cmpstr (value (thermal, "hwmon.hwmon5.fan1"), ==, "1210 RPM");

  g_assert_cmpstr (label (sensors, "none"), ==, "No sensors");
}

static void
test_surya (void)
{
  g_autoptr(InfoState) state = state_for ("surya");
  InfoEnv env = { 0 };
  g_autoptr(InfoTable) soc = info_tab_soc (state, &prefs, &env);
  g_autoptr(InfoTable) device = info_tab_device (state, &prefs, &env);
  g_autoptr(InfoTable) system = info_tab_system (state, &prefs, &env);
  g_autoptr(InfoTable) battery = info_tab_battery (state, &prefs, &env);

  g_assert_cmpstr (label (soc, "soc"), ==, "Qualcomm Snapdragon 732G");
  g_assert_cmpstr (value (soc, "soc"), ==, "2.30 GHz");
  g_assert_cmpstr (value (soc, "clusters"), ==, "Yes, 2 clusters");
  g_assert_cmpstr (value (soc, "topology"), ==, "6x Kryo 4xx Silver @ 1.80 GHz\n2x Kryo 4xx Gold @ 2.30 GHz");
  g_assert_cmpstr (value (soc, "revision"), ==, "r13p14");
  g_assert_cmpstr (value (soc, "cpu.6"), ==, "2304 MHz");
  g_assert_cmpstr (value (soc, "cpu.7"), ==, "Offline");
  g_assert_cmpstr (value (soc, "gpu.vendor"), ==, "Qualcomm");
  g_assert_cmpstr (value (soc, "gpu.renderer"), ==, "Adreno 618 @ 800 MHz");
  g_assert_cmpstr (value (soc, "gpu.clock"), ==, "180 MHz");
  g_assert_cmpstr (value (soc, "gpu.governor"), ==, "msm-adreno-tz");

  g_assert_cmpstr (value (device, "model"), ==, "Xiaomi POCO X3 NFC");
  g_assert_cmpstr (value (device, "maker"), ==, "Xiaomi");
  g_assert_cmpstr (value (system, "bootloader"), ==, "unknown-surya-1.0");
  g_assert_cmpstr (value (system, "debian"), ==, "Not available");

  g_assert_cmpstr (value (battery, "source"), ==, "AC charger");
  g_assert_cmpstr (value (battery, "status"), ==, "Charging");
  g_assert_cmpstr (value (battery, "technology"), ==, "Li-poly");
  g_assert_cmpstr (value (battery, "power"), ==, "6.45 W");
  g_assert_cmpstr (value (battery, "design"), ==, "19.8 Wh");
  g_assert_cmpstr (value (battery, "full"), ==, "19.0 Wh (96%)");
}

/* nothing there at all: every tab still has its rows, and says what is missing */
static void
test_nothing (void)
{
  g_autofree char *empty = g_dir_make_tmp ("info-XXXXXX", NULL);
  g_autoptr(InfoState) state = NULL;
  g_autoptr(GDateTime) now = g_date_time_new_utc (2026, 12, 17, 12, 0, 0);
  g_autofree char *report = NULL;
  InfoEnv env = { 0 };
  InfoPrefs off = prefs;

  info_root_set (empty);
  state = info_state_new ();
  {
    g_autoptr(InfoTable) soc = info_tab_soc (state, &prefs, &env);
    g_autoptr(InfoTable) system = info_tab_system (state, &prefs, &env);
    g_autoptr(InfoTable) battery = info_tab_battery (state, &prefs, &env);
    g_autoptr(InfoTable) thermal = info_tab_thermal (state, &prefs, &env);
    g_autoptr(InfoTable) sensors = NULL;

    g_assert_cmpstr (label (soc, "soc"), ==, "Unknown processor");
    g_assert_cmpstr (value (soc, "model"), ==, "Not available");
    g_assert_cmpstr (value (soc, "cores"), ==, "Not available");
    g_assert_cmpstr (value (soc, "clusters"), ==, "Not available");
    g_assert_cmpstr (value (soc, "gpu.renderer"), ==, "Not available");
    g_assert_cmpstr (value (system, "vibeos"), ==, "Not available");
    g_assert_cmpstr (value (system, "kernel"), ==, "Not available");
    g_assert_cmpstr (label (battery, "none"), ==, "No battery");
    g_assert_cmpstr (label (thermal, "none"), ==, "No temperature sensors");
    off.sensors = FALSE;
    sensors = info_tab_sensors (state, &off, &env);
    g_assert_cmpstr (label (sensors, "off"), ==, "Sensors are turned off in Settings");
  }
  report = info_report (state, &prefs, &env, now);
  g_assert_true (g_str_has_prefix (report, "Info report\n2026-12-17 12:00:00\n\nSoC\n  Unknown processor\n"));
  g_rmdir (empty);
}

static void
test_report (void)
{
  g_autoptr(InfoState) state = state_for ("s10e");
  g_autoptr(GDateTime) now = g_date_time_new_utc (2026, 12, 17, 12, 0, 0);
  InfoEnv env = { 0 };
  g_autofree char *report = info_report (state, &prefs, &env, now);

  g_assert_true (g_str_has_prefix (report, "Info report\nSamsung Galaxy S10e (SM-G970F)\n2026-12-17 12:00:00\n"));
  g_assert_nonnull (strstr (report, "\nSoC\n  Samsung Exynos 9820\n  2.53 GHz\n"));
  g_assert_nonnull (strstr (report, "\n    Topology: 4x Cortex-A55 @ 1.95 GHz\n              2x Cortex-A75"));
  g_assert_nonnull (strstr (report, "\n      CPU 0: 1300 MHz\n"));
  g_assert_nonnull (strstr (report, "\nBattery\n    Health: Good\n"));
  g_assert_nonnull (strstr (report, "\nSensors\n"));
  g_assert_null (strstr (report, "\nAbout\n"));
}

static void
test_cpu_name (void)
{
  g_autofree char *a = info_cpu_clean_name ("Intel(R) Core(TM) i3-10100T CPU @ 3.00GHz");
  g_autofree char *b = info_cpu_clean_name ("AMD Ryzen 7 5800X 8-Core Processor");
  g_autofree char *c = info_cpu_clean_name ("Intel(R) Celeron(R) N4020 CPU @ 1.10GHz");

  g_assert_cmpstr (a, ==, "Intel Core i3-10100T");
  g_assert_cmpstr (b, ==, "AMD Ryzen 7 5800X 8-Core");
  g_assert_cmpstr (c, ==, "Intel Celeron N4020");
  g_assert_cmpstr (info_without_epoch ("1:0.2.4+1"), ==, "0.2.4+1");
  g_assert_cmpstr (info_without_epoch ("0.2.4"), ==, "0.2.4");
}

int
main (int argc, char **argv)
{
  setlocale (LC_ALL, "");
  g_test_init (&argc, &argv, NULL);
  g_test_set_nonfatal_assertions ();
  g_test_add_func ("/tabs/s10e", test_s10e);
  g_test_add_func ("/tabs/pc", test_pc);
  g_test_add_func ("/tabs/surya", test_surya);
  g_test_add_func ("/tabs/nothing", test_nothing);
  g_test_add_func ("/tabs/report", test_report);
  g_test_add_func ("/tabs/cpu-name", test_cpu_name);
  return g_test_run ();
}
