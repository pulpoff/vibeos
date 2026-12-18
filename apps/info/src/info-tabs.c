/* Info's tabs (info-tabs.h): their names, the state between refreshes, the report, and the SoC tab. The Device and
 * System tabs are in info-tab-device.c, Battery and Thermal in info-tab-power.c, Sensors in info-tab-sensors.c. */
#include "info-format.h"
#include "info-socdb.h"
#include "info-sysfs.h"
#include "info-tabs.h"

#include <glib/gi18n.h>
#include <string.h>

/* ---- the tabs ------------------------------------------------------------------------------------------------- */

const char *
info_tab_title (InfoTab tab)
{
  switch (tab)
    {
    /* TRANSLATORS: the tab of the system on a chip: the processor, its cores, the GPU */
    case INFO_TAB_SOC:     return _("SoC");
    case INFO_TAB_DEVICE:  return _("Device");
    case INFO_TAB_SYSTEM:  return _("System");
    case INFO_TAB_BATTERY: return _("Battery");
    /* TRANSLATORS: the tab of the temperatures */
    case INFO_TAB_THERMAL: return _("Thermal");
    case INFO_TAB_SENSORS: return _("Sensors");
    case INFO_TAB_ABOUT:   return _("About");
    default:               return "";
    }
}

/* Font Awesome Free's solid glyphs (data/icons, CC BY 4.0) */
const char *
info_tab_icon (InfoTab tab)
{
  switch (tab)
    {
    case INFO_TAB_SOC:     return "info-microchip-symbolic";
    case INFO_TAB_DEVICE:  return "info-mobile-screen-button-symbolic";
    case INFO_TAB_SYSTEM:  return "info-layer-group-symbolic";
    case INFO_TAB_BATTERY: return "info-battery-three-quarters-symbolic";
    case INFO_TAB_THERMAL: return "info-temperature-half-symbolic";
    case INFO_TAB_SENSORS: return "info-gauge-high-symbolic";
    case INFO_TAB_ABOUT:   return "info-circle-info-symbolic";
    default:               return NULL;
    }
}

guint
info_tab_interval (InfoTab tab)
{
  return tab == INFO_TAB_SENSORS ? 250 : 1000;
}

InfoTable *
info_tab_fill (InfoTab tab, InfoState *state, const InfoPrefs *prefs, const InfoEnv *env)
{
  switch (tab)
    {
    case INFO_TAB_SOC:     return info_tab_soc (state, prefs, env);
    case INFO_TAB_DEVICE:  return info_tab_device (state, prefs, env);
    case INFO_TAB_SYSTEM:  return info_tab_system (state, prefs, env);
    case INFO_TAB_BATTERY: return info_tab_battery (state, prefs, env);
    case INFO_TAB_THERMAL: return info_tab_thermal (state, prefs, env);
    case INFO_TAB_SENSORS: return info_tab_sensors (state, prefs, env);
    default:               return NULL;
    }
}

/* ---- the state ------------------------------------------------------------------------------------------------ */

InfoState *
info_state_new (void)
{
  InfoState *state = g_new0 (InfoState, 1);

  state->cpu = info_cpu_read ();
  state->gpu = info_gpu_read ();
  return state;
}

void
info_state_free (InfoState *state)
{
  if (!state)
    return;
  info_cpu_free (state->cpu);
  info_gpu_free (state->gpu);
  g_free (state->package_version);
  g_free (state->package_name);
  g_free (state);
}

void
info_state_refresh (InfoState *state, InfoTab tab)
{
  if (tab == INFO_TAB_SOC)
    {
      info_cpu_refresh (state->cpu);
      info_gpu_refresh (state->gpu);
    }
}

void
info_env_clear (InfoEnv *env)
{
  g_free (env->gl_vendor);
  g_free (env->gl_renderer);
  g_free (env->gl_version);
  g_free (env->gtk_version);
  g_free (env->vibeos_release);
  g_free (env->accel_orientation);
  g_free (env->accel_tilt);
  g_free (env->light_unit);
  memset (env, 0, sizeof *env);
}

const char *
info_without_epoch (const char *version)
{
  const char *colon = version ? strchr (version, ':') : NULL;

  return colon ? colon + 1 : version;
}

/* ---- the SoC tab ---------------------------------------------------------------------------------------------- */

char *
info_cpu_clean_name (const char *model_name)
{
  static const char *const drop[] = { "(R)", "(r)", "(TM)", "(tm)", "®", "™", " CPU", " Processor", NULL };
  g_autoptr(GString) name = NULL;
  char *at;

  if (!model_name)
    return NULL;
  name = g_string_new (model_name);
  /* the clock it was sold at: "@ 3.00GHz" */
  if ((at = strchr (name->str, '@')))
    g_string_truncate (name, at - name->str);
  for (guint i = 0; drop[i]; i++)
    g_string_replace (name, drop[i], "", 0);
  while (g_string_replace (name, "  ", " ", 0))
    ;
  g_strstrip (name->str);
  g_string_set_size (name, strlen (name->str));
  return name->len ? g_string_free (g_steal_pointer (&name), FALSE) : NULL;
}

static char **
compatibles (void)
{
  return info_read_strv ("/proc/device-tree/compatible");
}

static const InfoSoc *
soc_entry (char **compat)
{
  g_autofree char *machine = info_read_line ("/sys/devices/soc0/machine");

  return info_socdb_lookup ((const char *const *) compat, machine);
}

/* "qcom,sm7325" -> "Qualcomm SM7325", for a SoC the table does not have */
static char *
name_from_compatible (const char *compatible)
{
  const char *comma = compatible ? strchr (compatible, ',') : NULL;
  g_autofree char *prefix = NULL, *model = NULL;
  const char *vendor;

  if (!comma)
    return NULL;
  prefix = g_strndup (compatible, comma - compatible);
  model = g_ascii_strup (comma + 1, -1);
  vendor = info_socdb_vendor (prefix);
  return vendor ? g_strdup_printf ("%s %s", vendor, model) : g_strdup (model);
}

char *
info_soc_name (InfoState *state)
{
  g_auto(GStrv) compat = compatibles ();
  const InfoSoc *soc = soc_entry (compat);
  guint n = compat ? g_strv_length (compat) : 0;

  if (soc)
    return g_strdup_printf ("%s %s", soc->vendor, soc->name);
  if (state->cpu->x86 && state->cpu->model_name)
    return info_cpu_clean_name (state->cpu->model_name);
  /* the SoC's compatible comes last, after the board's */
  if (n > 1)
    return name_from_compatible (compat[n - 1]);
  if (state->cpu->model_name)
    return g_strdup (state->cpu->model_name);
  return NULL;
}

/* "4x Cortex-A55 @ 1.95 GHz", one line per cluster */
static char *
topology (InfoCpu *cpu)
{
  g_autoptr(GString) out = g_string_new (NULL);

  for (guint i = 0; i < cpu->clusters->len; i++)
    {
      InfoCluster *c = &g_array_index (cpu->clusters, InfoCluster, i);
      g_autofree char *name = c->has_midr ? info_cpu_core_name (c->implementer, c->part) : g_strdup (_("Core"));

      if (out->len)
        g_string_append_c (out, '\n');
      if (c->max_khz > 0)
        {
          g_autofree char *clock = info_format_clock (c->max_khz);

          /* TRANSLATORS: a cluster of cores: "4x Cortex-A55 @ 1.95 GHz" */
          g_string_append_printf (out, _("%dx %s @ %s"), c->count, name, clock);
        }
      else
        /* TRANSLATORS: a cluster of cores, its clock not known: "4x Cortex-A55" */
        g_string_append_printf (out, _("%dx %s"), c->count, name);
    }
  return out->len ? g_string_free (g_steal_pointer (&out), FALSE) : NULL;
}

/* the cores' kinds, each once, in the clusters' order */
static char *
architecture (InfoCpu *cpu)
{
  g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func (g_free);

  for (guint i = 0; i < cpu->clusters->len; i++)
    {
      InfoCluster *c = &g_array_index (cpu->clusters, InfoCluster, i);
      char *name;

      if (!c->has_midr)
        continue;
      name = info_cpu_core_name (c->implementer, c->part);
      if (g_ptr_array_find_with_equal_func (names, name, g_str_equal, NULL))
        g_free (name);
      else
        g_ptr_array_add (names, name);
    }
  if (!names->len)
    return NULL;
  g_ptr_array_add (names, NULL);
  return g_strjoinv (", ", (char **) names->pdata);
}

static char *
revisions (InfoCpu *cpu)
{
  g_autoptr(GString) out = g_string_new (NULL);
  g_autofree char *last = NULL;

  for (guint i = 0; i < cpu->clusters->len; i++)
    {
      InfoCluster *c = &g_array_index (cpu->clusters, InfoCluster, i);
      g_autofree char *r = NULL;

      if (!c->has_midr)
        continue;
      r = g_strdup_printf ("r%up%u", c->variant, c->revision);
      if (!g_strcmp0 (r, last))
        continue;
      g_string_append_printf (out, "%s%s", out->len ? ", " : "", r);
      g_free (last);
      last = g_steal_pointer (&r);
    }
  return out->len ? g_string_free (g_steal_pointer (&out), FALSE) : NULL;
}

static char *
governors (InfoCpu *cpu)
{
  g_autoptr(GPtrArray) seen = g_ptr_array_new ();

  for (guint i = 0; i < cpu->cores->len; i++)
    {
      InfoCore *core = &g_array_index (cpu->cores, InfoCore, i);

      if (core->governor && !g_ptr_array_find_with_equal_func (seen, core->governor, g_str_equal, NULL))
        g_ptr_array_add (seen, core->governor);
    }
  if (!seen->len)
    return NULL;
  g_ptr_array_add (seen, NULL);
  return g_strjoinv (", ", (char **) seen->pdata);
}

static char *
percent_text (int value)
{
  /* TRANSLATORS: a load in percent */
  return value < 0 ? NULL : g_strdup_printf (_("%d%%"), value);
}

static void
gpu_rows (InfoTable *t, InfoState *state, const InfoEnv *env, const InfoSoc *soc)
{
  InfoGpu *gpu = state->gpu;
  const char *vendor = info_socdb_gpu_vendor (gpu->driver);
  g_autofree char *renderer = NULL, *max = gpu->max_hz > 0 ? info_format_clock (gpu->max_hz / 1000) : NULL;
  const char *name = env->gl_renderer ? env->gl_renderer : soc ? soc->gpu : NULL;

  info_table_group (t, "gpu", _("GPU"));
  info_table_add (t, INFO_ITEM_ROW, "gpu.vendor", _("GPU vendor"), vendor ? vendor : env->gl_vendor);
  if (name && max)
    /* TRANSLATORS: the GPU and its highest clock: "Mali-G76 (Panfrost) @ 702 MHz" */
    renderer = g_strdup_printf (_("%s @ %s"), name, max);
  else
    renderer = g_strdup (name);
  info_table_add (t, INFO_ITEM_ROW, "gpu.renderer", _("GPU renderer"), renderer);
  info_table_take (t, INFO_ITEM_ROW, "gpu.clock", _("GPU clock"),
                   gpu->cur_hz > 0 ? info_format_mhz (gpu->cur_hz / 1000) : NULL);
  info_table_take (t, INFO_ITEM_ROW, "gpu.load", _("GPU load"), percent_text (gpu->load));
  info_table_add (t, INFO_ITEM_ROW, "gpu.driver", _("GPU driver"), gpu->driver);
  if (gpu->governor)
    info_table_add (t, INFO_ITEM_ROW, "gpu.governor", _("GPU governor"), gpu->governor);
}

InfoTable *
info_tab_soc (InfoState *state, const InfoPrefs *prefs, const InfoEnv *env)
{
  InfoTable *t = info_table_new ();
  InfoCpu *cpu = state->cpu;
  g_auto(GStrv) compat = compatibles ();
  const InfoSoc *soc = soc_entry (compat);
  g_autofree char *name = info_soc_name (state);
  g_autofree char *model = NULL;
  gint64 lo = info_cpu_min_khz (cpu), hi = info_cpu_max_khz (cpu);
  guint n = compat ? g_strv_length (compat) : 0;

  info_table_take (t, INFO_ITEM_HERO, "soc", name ? name : _("Unknown processor"),
                   hi > 0 ? info_format_clock (hi) : g_strdup (""));

  /* the die as the system names it: the SoC's compatible, the SoC driver's machine, x86's model */
  if (cpu->x86)
    model = g_strdup (cpu->model_name);
  else
    {
      g_autofree char *family = info_read_line ("/sys/devices/soc0/family");
      g_autofree char *machine = info_read_line ("/sys/devices/soc0/machine");

      if (machine)
        model = family ? g_strdup_printf ("%s %s", family, machine) : g_steal_pointer (&machine);
      else if (n > 1)
        model = g_strdup (compat[n - 1]);
      else
        model = g_strdup (cpu->model_name);
    }
  info_table_take (t, INFO_ITEM_ROW, "model", _("Model"), g_steal_pointer (&model));

  if (cpu->x86)
    {
      if (cpu->physical_cores > 0)
        info_table_take (t, INFO_ITEM_ROW, "cores", _("Cores"), g_strdup_printf ("%d", cpu->physical_cores));
      info_table_take (t, INFO_ITEM_ROW, "threads", _("Threads"), g_strdup_printf ("%u", cpu->cores->len));
      info_table_add (t, INFO_ITEM_ROW, "vendor", _("Vendor"),
                      !g_strcmp0 (cpu->vendor_id, "GenuineIntel") ? "Intel"
                      : !g_strcmp0 (cpu->vendor_id, "AuthenticAMD") ? "AMD"
                      : !g_strcmp0 (cpu->vendor_id, "CentaurHauls") ? "VIA"
                      : !g_strcmp0 (cpu->vendor_id, "HygonGenuine") ? "Hygon"
                      : cpu->vendor_id);
    }
  else
    {
      int clusters = cpu->clusters->len;

      info_table_take (t, INFO_ITEM_ROW, "cores", _("Cores"),
                       cpu->cores->len ? g_strdup_printf ("%u", cpu->cores->len) : NULL);
      info_table_take (t, INFO_ITEM_ROW, "clusters", _("big.LITTLE"),
                       clusters == 0 ? NULL : clusters > 1 ? g_strdup_printf (g_dngettext (GETTEXT_PACKAGE, "Yes, %d cluster",
                                                                    "Yes, %d clusters", clusters), clusters)
                                    : g_strdup (_("No")));
      info_table_take (t, INFO_ITEM_ROW, "arch", _("Architecture"), architecture (cpu));
      info_table_take (t, INFO_ITEM_ROW, "topology", _("Topology"), topology (cpu));
    }
  info_table_take (t, INFO_ITEM_ROW, "isa", _("Instruction set"), info_cpu_isa (cpu));
  if (cpu->x86)
    info_table_take (t, INFO_ITEM_ROW, "revision", _("Revision"),
                     cpu->family >= 0 ? g_strdup_printf (_("Family %d, model %d, stepping %d"), cpu->family,
                                                         cpu->model, cpu->stepping)
                                      : NULL);
  else
    info_table_take (t, INFO_ITEM_ROW, "revision", _("Revision"), revisions (cpu));
  /* TRANSLATORS: the process node the chip is made in, in nanometres */
  info_table_take (t, INFO_ITEM_ROW, "process", _("Process"), soc && soc->nm ? g_strdup_printf (_("%d nm"), soc->nm)
                                                                                : NULL);
  info_table_take (t, INFO_ITEM_ROW, "clock", _("Clock speed"),
                   lo > 0 && hi > 0 ? info_format_clock_range (lo, hi) : NULL);
  for (guint i = 0; i < cpu->cores->len; i++)
    {
      InfoCore *core = &g_array_index (cpu->cores, InfoCore, i);
      g_autofree char *id = g_strdup_printf ("cpu.%d", core->id);
      /* TRANSLATORS: one core of the processor, by its number */
      g_autofree char *label = g_strdup_printf (_("CPU %d"), core->id);
      char *value = NULL;

      if (!core->online)
        /* TRANSLATORS: a core the system has turned off */
        value = g_strdup (_("Offline"));
      else if (core->cur_khz > 0)
        {
          g_autofree char *clock = info_format_mhz (core->cur_khz);

          if (prefs->cpu_load && core->load >= 0)
            /* TRANSLATORS: a core's clock and its load: "1300 MHz · 23%" */
            value = g_strdup_printf (_("%s · %d%%"), clock, core->load);
          else
            value = g_steal_pointer (&clock);
        }
      else if (prefs->cpu_load && core->load >= 0)
        value = percent_text (core->load);
      info_table_take (t, INFO_ITEM_SUB, id, label, value);
    }
  if (prefs->cpu_load)
    info_table_take (t, INFO_ITEM_ROW, "load", _("CPU load"), percent_text (cpu->load));
  info_table_take (t, INFO_ITEM_ROW, "governor", _("Scaling governor"), governors (cpu));
  info_table_take (t, INFO_ITEM_ROW, "features", _("Features"), info_cpu_features (cpu));
  if (prefs->gpu)
    gpu_rows (t, state, env, soc);
  return t;
}

/* ---- the report ----------------------------------------------------------------------------------------------- */

char *
info_report (InfoState *state, const InfoPrefs *prefs, const InfoEnv *env, GDateTime *now)
{
  g_autoptr(GString) out = g_string_new (NULL);
  g_autofree char *when = g_date_time_format (now, "%Y-%m-%d %H:%M:%S");
  g_autofree char *model = info_read_line ("/proc/device-tree/model");

  if (!model)
    model = info_read_line ("/sys/class/dmi/id/product_name");
  /* TRANSLATORS: the first line of the text report */
  g_string_append_printf (out, "%s\n", _("Info report"));
  if (model)
    g_string_append_printf (out, "%s\n", model);
  g_string_append_printf (out, "%s\n", when);
  for (InfoTab tab = 0; tab < INFO_N_TABS; tab++)
    {
      g_autoptr(InfoTable) table = info_tab_fill (tab, state, prefs, env);

      if (!table)
        continue;
      g_string_append_printf (out, "\n%s\n", info_tab_title (tab));
      info_table_write (table, out);
    }
  return g_string_free (g_steal_pointer (&out), FALSE);
}
