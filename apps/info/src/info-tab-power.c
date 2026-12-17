/* The Battery and Thermal tabs (info-tabs.h): the kernel's power supplies (/sys/class/power_supply, their uevent),
 * with UPower's answers for what those do not say, and every thermal zone and hardware monitor's temperature. */
#include "info-format.h"
#include "info-sysfs.h"
#include "info-tabs.h"

#include <glib/gi18n.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  char *name;
  char *uevent;
} Supply;

static void
supply_free (gpointer data)
{
  Supply *s = data;

  g_free (s->name);
  g_free (s->uevent);
  g_free (s);
}

static char *
prop (Supply *s, const char *key)
{
  g_autofree char *full = g_strconcat ("POWER_SUPPLY_", key, NULL);

  return info_keyfile_get (s->uevent, full);
}

static gboolean
prop_int (Supply *s, const char *key, gint64 *value)
{
  g_autofree char *text = prop (s, key);
  char *end;

  if (!text)
    return FALSE;
  *value = g_ascii_strtoll (text, &end, 10);
  return end != text;
}

static GPtrArray *
supplies (void)
{
  g_autoptr(GPtrArray) names = info_dir ("/sys/class/power_supply", NULL);
  GPtrArray *out = g_ptr_array_new_with_free_func (supply_free);

  for (guint i = 0; i < names->len; i++)
    {
      g_autofree char *path = g_strdup_printf ("/sys/class/power_supply/%s/uevent", (char *) names->pdata[i]);
      g_autofree char *uevent = info_read (path);
      Supply *s;

      if (!uevent)
        continue;
      s = g_new0 (Supply, 1);
      s->name = g_strdup (names->pdata[i]);
      s->uevent = g_steal_pointer (&uevent);
      g_ptr_array_add (out, s);
    }
  return out;
}

static gboolean
is_battery (Supply *s)
{
  g_autofree char *type = prop (s, "TYPE");

  return !g_strcmp0 (type, "Battery");
}

/* a mouse's or a game controller's battery, not the device's own */
static gboolean
is_peripheral (Supply *s)
{
  g_autofree char *scope = prop (s, "SCOPE");

  return !g_strcmp0 (scope, "Device");
}

/* the device's own battery, present */
static Supply *
system_battery (GPtrArray *all)
{
  for (guint i = 0; i < all->len; i++)
    {
      Supply *s = all->pdata[i];
      gint64 present = 1;

      prop_int (s, "PRESENT", &present);
      if (is_battery (s) && !is_peripheral (s) && present)
        return s;
    }
  return NULL;
}

static const char *
health_text (const char *health)
{
  static const struct {
    const char *kernel;
    const char *text;
  } map[] = {
    { "Good", N_("Good") }, { "Overheat", N_("Overheat") }, { "Dead", N_("Dead") },
    { "Over voltage", N_("Over voltage") }, { "Unspecified failure", N_("Failure") }, { "Cold", N_("Cold") },
    { "Watchdog timer expire", N_("Watchdog timer expired") }, { "Safety timer expire", N_("Safety timer expired") },
    { "Over current", N_("Over current") }, { "Calibration required", N_("Calibration required") },
    { "Warm", N_("Warm") }, { "Cool", N_("Cool") }, { "Hot", N_("Hot") }, { "No battery", N_("No battery") },
  };

  for (guint i = 0; health && i < G_N_ELEMENTS (map); i++)
    if (!strcmp (health, map[i].kernel))
      return _(map[i].text);
  return health && strcmp (health, "Unknown") ? health : NULL;
}

static const char *
status_text (const char *status)
{
  if (!g_strcmp0 (status, "Charging"))
    return _("Charging");
  if (!g_strcmp0 (status, "Discharging"))
    return _("Discharging");
  if (!g_strcmp0 (status, "Full"))
    /* TRANSLATORS: the battery is fully charged */
    return _("Full");
  if (!g_strcmp0 (status, "Not charging"))
    return _("Not charging");
  return NULL;
}

static const char *
technology_text (const char *technology)
{
  static const struct {
    const char *kernel, *text;
  } map[] = {
    { "Li-ion", "Li-ion" }, { "Li-poly", "Li-poly" }, { "LiFe", "LiFePO₄" }, { "NiMH", "NiMH" }, { "NiCd", "NiCd" },
    { "LiMn", "LiMn" },
  };

  for (guint i = 0; technology && i < G_N_ELEMENTS (map); i++)
    if (!strcmp (technology, map[i].kernel))
      return map[i].text;
  return NULL;
}

/* a battery that says only roughly how full it is (a keyboard's) */
static const char *
level_text (const char *level)
{
  if (!g_strcmp0 (level, "Full"))
    return _("Full");
  if (!g_strcmp0 (level, "High"))
    /* TRANSLATORS: a battery's rough level */
    return _("High");
  if (!g_strcmp0 (level, "Normal"))
    /* TRANSLATORS: a battery's rough level */
    return _("Normal");
  if (!g_strcmp0 (level, "Low"))
    /* TRANSLATORS: a battery's rough level */
    return _("Low");
  if (!g_strcmp0 (level, "Critical"))
    /* TRANSLATORS: a battery's rough level */
    return _("Critical");
  return NULL;
}

static gboolean
has_level (Supply *s)
{
  g_autofree char *level = prop (s, "CAPACITY_LEVEL");

  return level_text (level) != NULL;
}

/* what the device is powered from: a charger, USB, a wireless pad, or its battery */
static const char *
power_source (GPtrArray *all, Supply *battery)
{
  const char *source = NULL;

  for (guint i = 0; i < all->len; i++)
    {
      Supply *s = all->pdata[i];
      g_autofree char *type = prop (s, "TYPE");
      gint64 online = 0;

      if (is_battery (s) || !prop_int (s, "ONLINE", &online) || !online)
        continue;
      if (!g_strcmp0 (type, "Mains"))
        return _("AC charger");
      if (type && g_str_has_prefix (type, "USB"))
        source = _("USB");
      else if (!g_strcmp0 (type, "Wireless"))
        source = source ? source : _("Wireless charger");
    }
  if (source)
    return source;
  if (battery)
    {
      g_autofree char *status = prop (battery, "STATUS");

      if (!g_strcmp0 (status, "Discharging"))
        return _("Battery");
    }
  return NULL;
}

static char *
milli (gint64 micro, const char *format)
{
  return g_strdup_printf (format, (int) llround (micro / 1000.0));
}

/* "2283 mAh", or "50.1 Wh" for a battery that counts energy */
static char *
amount (Supply *s, const char *charge_key, const char *energy_key)
{
  gint64 v;

  if (prop_int (s, charge_key, &v) && v > 0)
    /* TRANSLATORS: a battery's charge in milliampere-hours */
    return milli (v, _("%d mAh"));
  if (prop_int (s, energy_key, &v) && v > 0)
    /* TRANSLATORS: a battery's energy in watt-hours */
    return g_strdup_printf (_("%.1f Wh"), v / 1e6);
  return NULL;
}

InfoTable *
info_tab_battery (InfoState *state, const InfoPrefs *prefs, const InfoEnv *env)
{
  InfoTable *t = info_table_new ();
  g_autoptr(GPtrArray) all = supplies ();
  Supply *b = system_battery (all);
  g_autofree char *health = NULL, *status = NULL, *technology = NULL, *maker = NULL, *model = NULL;
  gint64 v, full = 0, design = 0, volts = 0, amps = 0;
  gboolean have_v, have_i;
  gint64 to_empty = 0, to_full = 0;
  char *power = NULL;
  int peripherals = 0;

  if (!b)
    {
      const char *source = power_source (all, NULL);

      /* TRANSLATORS: a computer with no battery of its own */
      info_table_add (t, INFO_ITEM_NOTE, "none", _("No battery"), "");
      /* TRANSLATORS: what a computer without a battery runs on */
      info_table_add (t, INFO_ITEM_ROW, "source", _("Power source"), source ? source : _("Mains power"));
    }
  else
    {
      health = prop (b, "HEALTH");
      status = prop (b, "STATUS");
      technology = prop (b, "TECHNOLOGY");
      info_table_add (t, INFO_ITEM_ROW, "health", _("Health"), health_text (health));
      /* TRANSLATORS: the battery's charge in percent */
      info_table_take (t, INFO_ITEM_ROW, "level", _("Level"),
                       prop_int (b, "CAPACITY", &v) ? g_strdup_printf (_("%d%%"), (int) v) : NULL);
      info_table_add (t, INFO_ITEM_ROW, "source", _("Power source"), power_source (all, b));
      info_table_add (t, INFO_ITEM_ROW, "status", _("Status"), status_text (status));
      info_table_add (t, INFO_ITEM_ROW, "technology", _("Technology"), technology_text (technology));
      info_table_take (t, INFO_ITEM_ROW, "temperature", _("Temperature"),
                       prop_int (b, "TEMP", &v) ? info_format_temperature (v / 10.0, prefs->fahrenheit) : NULL);
      have_v = prop_int (b, "VOLTAGE_NOW", &volts);
      /* TRANSLATORS: a voltage in millivolts */
      info_table_take (t, INFO_ITEM_ROW, "voltage", _("Voltage"), have_v ? milli (volts, _("%d mV")) : NULL);
      have_i = prop_int (b, "CURRENT_NOW", &amps);
      /* TRANSLATORS: a current in milliamperes, negative while discharging */
      info_table_take (t, INFO_ITEM_ROW, "current", _("Current"), have_i ? milli (amps, _("%d mA")) : NULL);
      if (prop_int (b, "POWER_NOW", &v) && v != 0)
        power = g_strdup_printf (_("%.2f W"), fabs (v / 1e6));
      else if (have_v && have_i && amps != 0)
        power = g_strdup_printf (_("%.2f W"), fabs ((double) volts * amps / 1e12));
      else if (env->upower && env->up_energy_rate > 0)
        power = g_strdup_printf (_("%.2f W"), env->up_energy_rate);
      /* TRANSLATORS: the power the battery gives or takes, in watts */
      info_table_take (t, INFO_ITEM_ROW, "power", _("Power"), power);
      info_table_take (t, INFO_ITEM_ROW, "design", _("Design capacity"),
                       amount (b, "CHARGE_FULL_DESIGN", "ENERGY_FULL_DESIGN"));
      if ((prop_int (b, "CHARGE_FULL", &full) && prop_int (b, "CHARGE_FULL_DESIGN", &design))
          || (prop_int (b, "ENERGY_FULL", &full) && prop_int (b, "ENERGY_FULL_DESIGN", &design)))
        {
          g_autofree char *now = amount (b, "CHARGE_FULL", "ENERGY_FULL");

          info_table_take (t, INFO_ITEM_ROW, "full", _("Full charge capacity"), info_format_part (now, full, design));
        }
      else
        info_table_take (t, INFO_ITEM_ROW, "full", _("Full charge capacity"), amount (b, "CHARGE_FULL", "ENERGY_FULL"));
      info_table_take (t, INFO_ITEM_ROW, "charge", _("Remaining charge"), amount (b, "CHARGE_NOW", "ENERGY_NOW"));
      if (prop_int (b, "CYCLE_COUNT", &v) && v > 0)
        info_table_take (t, INFO_ITEM_ROW, "cycles", _("Charge cycles"), g_strdup_printf ("%d", (int) v));
      /* how long it has left: the driver's estimate, else UPower's */
      if (!prop_int (b, "TIME_TO_EMPTY_NOW", &to_empty) && env->upower)
        to_empty = env->up_time_to_empty;
      if (!prop_int (b, "TIME_TO_FULL_NOW", &to_full) && env->upower)
        to_full = env->up_time_to_full;
      if (!g_strcmp0 (status, "Charging") && to_full > 0)
        info_table_take (t, INFO_ITEM_ROW, "time", _("Time to full"), info_format_duration (to_full));
      else if (!g_strcmp0 (status, "Discharging") && to_empty > 0)
        info_table_take (t, INFO_ITEM_ROW, "time", _("Time left"), info_format_duration (to_empty));
      maker = prop (b, "MANUFACTURER");
      model = prop (b, "MODEL_NAME");
      if (maker || model)
        info_table_take (t, INFO_ITEM_ROW, "model", _("Model"),
                         maker && model ? g_strdup_printf ("%s %s", maker, model) : g_strdup (maker ? maker : model));
    }

  /* a mouse's, a keyboard's, a game controller's battery */
  for (guint i = 0; i < all->len; i++)
    {
      Supply *s = all->pdata[i];
      g_autofree char *id = NULL, *name = NULL, *label = NULL, *smodel = NULL, *smaker = NULL;

      if (!is_battery (s) || !is_peripheral (s))
        continue;
      /* (a phone charging from the computer is one too, saying nothing) */
      if (!prop_int (s, "CAPACITY", &v) && !has_level (s))
        continue;
      if (peripherals++ == 0)
        info_table_group (t, "peripherals", _("Other batteries"));
      smodel = prop (s, "MODEL_NAME");
      smaker = prop (s, "MANUFACTURER");
      label = smodel ? (smaker && !g_str_has_prefix (smodel, smaker) ? g_strdup_printf ("%s %s", smaker, smodel)
                                                                     : g_strdup (smodel))
                     : g_strdup (s->name);
      id = g_strdup_printf ("peripheral.%s", s->name);
      if (prop_int (s, "CAPACITY", &v))
        info_table_take (t, INFO_ITEM_ROW, id, label, g_strdup_printf (_("%d%%"), (int) v));
      else
        {
          /* only a rough level */
          g_autofree char *level = prop (s, "CAPACITY_LEVEL");

          info_table_add (t, INFO_ITEM_ROW, id, label, level_text (level));
        }
    }
  return t;
}

/* ---- Thermal -------------------------------------------------------------------------------------------------- */

static char *
temperature (gint64 millis, const InfoPrefs *prefs)
{
  /* a zone that is off reads as absolute zero or worse, a broken one as hundreds of degrees */
  if (millis <= -100000 || millis >= 250000)
    return NULL;
  return info_format_temperature (millis / 1000.0, prefs->fahrenheit);
}

/* a hardware monitor that only mirrors a thermal zone or a power supply, shown already */
static gboolean
mirrored (const char *hwmon)
{
  g_autofree char *path = g_strdup_printf ("/sys/class/hwmon/%s", hwmon);
  g_autofree char *target = info_link (path);

  return target && (strstr (target, "/thermal/thermal_zone") || strstr (target, "/power_supply/"));
}

InfoTable *
info_tab_thermal (InfoState *state, const InfoPrefs *prefs, const InfoEnv *env)
{
  InfoTable *t = info_table_new ();
  g_autoptr(GPtrArray) all = supplies ();
  Supply *b = system_battery (all);
  g_autoptr(GPtrArray) zones = info_dir ("/sys/class/thermal", "thermal_zone");
  g_autoptr(GPtrArray) hwmons = info_dir ("/sys/class/hwmon", "hwmon");
  gint64 v;
  gboolean grouped = FALSE;

  /* the battery's first, as the original has it */
  if (b && prop_int (b, "TEMP", &v))
    info_table_take (t, INFO_ITEM_ROW, "battery", _("Battery"), info_format_temperature (v / 10.0, prefs->fahrenheit));

  for (guint i = 0; i < zones->len; i++)
    {
      const char *zone = zones->pdata[i];
      g_autofree char *type = info_readf ("/sys/class/thermal/%s/type", zone);
      g_autofree char *id = g_strdup_printf ("tz.%s", zone + strlen ("thermal_zone"));

      /* the battery's own zone (the kernel makes one for a power supply that reads its temperature), shown above */
      if (b && type && !strcmp (type, b->name))
        continue;
      info_table_take (t, INFO_ITEM_ROW, id, type ? type : zone,
                       info_read_intf (&v, "/sys/class/thermal/%s/temp", zone) ? temperature (v, prefs) : NULL);
    }

  /* a computer's sensors: the CPU package and cores, the drives, the GPU, the fans */
  for (guint i = 0; i < hwmons->len; i++)
    {
      const char *hwmon = hwmons->pdata[i];
      g_autofree char *dir = g_strdup_printf ("/sys/class/hwmon/%s", hwmon);
      g_autofree char *name = info_readf ("%s/name", dir);
      g_autoptr(GPtrArray) files = NULL;

      if (mirrored (hwmon))
        continue;
      files = info_dir (dir, NULL);
      for (guint f = 0; f < files->len; f++)
        {
          const char *file = files->pdata[f];
          gboolean temp = g_str_has_prefix (file, "temp") && g_str_has_suffix (file, "_input");
          gboolean fan = g_str_has_prefix (file, "fan") && g_str_has_suffix (file, "_input");
          g_autofree char *base = NULL, *label = NULL, *row = NULL, *id = NULL;

          if (!temp && !fan)
            continue;
          base = g_strndup (file, strlen (file) - strlen ("_input"));
          label = info_readf ("%s/%s_label", dir, base);
          row = g_strdup_printf ("%s %s", name ? name : hwmon, label ? label : base);
          id = g_strdup_printf ("hwmon.%s.%s", hwmon, base);
          if (!grouped)
            {
              info_table_group (t, "hwmon", _("Hardware monitors"));
              grouped = TRUE;
            }
          if (!info_read_intf (&v, "%s/%s", dir, file))
            info_table_add (t, INFO_ITEM_ROW, id, row, NULL);
          else if (temp)
            info_table_take (t, INFO_ITEM_ROW, id, row, temperature (v, prefs));
          else
            /* TRANSLATORS: a fan's speed in revolutions per minute */
            info_table_take (t, INFO_ITEM_ROW, id, row, g_strdup_printf (_("%d RPM"), (int) v));
        }
    }
  if (info_table_size (t) == 0)
    info_table_add (t, INFO_ITEM_NOTE, "none", _("No temperature sensors"), "");
  return t;
}
