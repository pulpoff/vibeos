/* Info's tabs and what each shows, as InfoTables (info-table.h), with no GTK: the tests read fixture trees through
 * them, and the text report is made of them.
 *
 * A tab's table is made from three things: the files of the kernel (read here, under info-sysfs.h's root), what
 * the app's window knows (InfoEnv: OpenGL, the monitor, the answers of iio-sensor-proxy and UPower on the system
 * bus) and what the user chose in Settings (InfoPrefs). InfoState keeps what one refresh needs of the last (the CPU's
 * load is a difference) and what is read once (the cores, the GPU, the packages' versions). */
#pragma once

#include "info-cpu.h"
#include "info-gpu.h"
#include "info-table.h"

G_BEGIN_DECLS

typedef enum {
  INFO_TAB_SOC,
  INFO_TAB_DEVICE,
  INFO_TAB_SYSTEM,
  INFO_TAB_BATTERY,
  INFO_TAB_THERMAL,
  INFO_TAB_SENSORS,
  INFO_TAB_ABOUT,
  INFO_N_TABS
} InfoTab;

typedef struct {
  gboolean fahrenheit;    /* temperatures in °F */
  gboolean gpu;           /* the GPU's rows (OpenGL asked once at the start) */
  gboolean cpu_load;      /* each core's load beside its clock, and the whole CPU's */
  gboolean sensors;       /* the Sensors tab reads its sensors */
} InfoPrefs;

typedef struct {
  /* OpenGL, from a context the window made: NULL when there is none (or the GPU's rows are off) */
  char    *gl_vendor, *gl_renderer, *gl_version;
  gboolean gl_es;
  char    *gtk_version;           /* "4.18.6" */
  char    *vibeos_release;        /* libvibeos's: "0.2.4" */
  /* the monitor the window is on: its mode in pixels, its size in mm (0: not known), the system's scale */
  int      px_width, px_height, width_mm, height_mm, refresh_mhz;
  double   scale;
  /* iio-sensor-proxy (net.hadess.SensorProxy), while the Sensors tab shows */
  gboolean proxy;
  gboolean has_accel, has_light, has_proximity, has_compass;
  char    *accel_orientation, *accel_tilt, *light_unit;
  double   light_level, heading;
  gboolean near;
  /* UPower's battery (its DisplayDevice): what the power_supply files may not say */
  gboolean upower;
  double   up_energy_rate;        /* W */
  gint64   up_time_to_empty, up_time_to_full;   /* seconds, 0: not known */
} InfoEnv;

typedef struct {
  InfoCpu *cpu;
  InfoGpu *gpu;
  char    *package_version;       /* the vibeos package's, "1:0.2.4+1", or NULL */
  char    *package_name;          /* the package it came from */
  gboolean packages_read;
} InfoState;

InfoState  *info_state_new   (void);
void        info_state_free  (InfoState *state);
/* the cores' clocks and the load, the GPU's clock: once a second while the SoC tab shows */
void        info_state_refresh (InfoState *state, InfoTab tab);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (InfoState, info_state_free)

void        info_env_clear   (InfoEnv *env);

/* the tab's name ("SoC") and the glyph of its icon (FA Free's, "info-microchip-symbolic") */
const char *info_tab_title   (InfoTab tab);
const char *info_tab_icon    (InfoTab tab);
/* what the tab shows now; NULL for About, which is the app's own page */
InfoTable  *info_tab_fill    (InfoTab tab, InfoState *state, const InfoPrefs *prefs, const InfoEnv *env);
/* the refresh interval the tab needs while it shows, in ms: the sensors are read faster */
guint       info_tab_interval (InfoTab tab);

/* every tab as plain text, with a line on top naming the device and when it was made */
char       *info_report      (InfoState *state, const InfoPrefs *prefs, const InfoEnv *env, GDateTime *now);

/* the parts of the tabs, for the tests */
InfoTable  *info_tab_soc     (InfoState *state, const InfoPrefs *prefs, const InfoEnv *env);
InfoTable  *info_tab_device  (InfoState *state, const InfoPrefs *prefs, const InfoEnv *env);
InfoTable  *info_tab_system  (InfoState *state, const InfoPrefs *prefs, const InfoEnv *env);
InfoTable  *info_tab_battery (InfoState *state, const InfoPrefs *prefs, const InfoEnv *env);
InfoTable  *info_tab_thermal (InfoState *state, const InfoPrefs *prefs, const InfoEnv *env);
InfoTable  *info_tab_sensors (InfoState *state, const InfoPrefs *prefs, const InfoEnv *env);
/* the SoC's name as the SoC tab's top line says it: "Samsung Exynos 9820", "Intel Core i3-10100T" */
char       *info_soc_name    (InfoState *state);
/* an x86 CPU's "model name" without its trademarks and clock: "Intel Core i3-10100T" */
char       *info_cpu_clean_name (const char *model_name);
/* a version without its Debian epoch: "1:0.2.4+1" -> "0.2.4+1" */
const char *info_without_epoch (const char *version);

G_END_DECLS
