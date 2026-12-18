/* The Sensors tab (info-tabs.h): every IIO device the kernel has (/sys/bus/iio/devices), its channels read raw and
 * scaled as the kernel's IIO ABI says (Documentation/ABI/testing/sysfs-bus-iio), then what iio-sensor-proxy makes of
 * them for the system: the screen's orientation, the light level, near or far, the compass. */
#include "info-format.h"
#include "info-sysfs.h"
#include "info-tabs.h"

#include <glib/gi18n.h>
#include <string.h>

#define IIO_DIR "/sys/bus/iio/devices"

/* the channel types the ABI names, what they measure once scaled, and how to show it. The factors take the ABI's
 * units to the ones shown: a magnetometer's gauss to µT, a barometer's kPa to hPa, milli-percent and milli-degrees to
 * percent and degrees */
static const struct {
  const char *type;
  const char *kind;       /* the device a first channel of this type makes */
  const char *unit;       /* after the factor; NULL: a plain count */
  double      factor;     /* from the ABI's unit to the one shown */
  int         decimals;
} types[] = {
  { "accel",            N_("Accelerometer"),    "m/s²", 1,     2 },
  { "anglvel",          N_("Gyroscope"),        "rad/s", 1,    3 },
  { "magn",             N_("Magnetometer"),     "µT",   100,   1 },
  { "rot",              N_("Compass"),          "°",    1,     1 },
  { "incli",            N_("Inclinometer"),     "°",    1,     1 },
  { "gravity",          N_("Gravity sensor"),   "m/s²", 1,     2 },
  { "illuminance",      N_("Light sensor"),     "lux",  1,     1 },
  { "intensity",        N_("Light sensor"),     NULL,   1,     0 },
  { "colortemp",        N_("Light sensor"),     "K",    1,     0 },
  { "proximity",        N_("Proximity sensor"), NULL,   1,     0 },
  { "distance",         N_("Distance sensor"),  "m",    1,     2 },
  { "pressure",         N_("Barometer"),        "hPa",  10,    1 },
  { "humidityrelative", N_("Humidity sensor"),  "%",    0.001, 1 },
  { "temp",             N_("Temperature"),      "°C",   0.001, 1 },
  { "steps",            N_("Step counter"),     NULL,   1,     0 },
  { "voltage",          N_("Voltage sensor"),   "mV",   1,     0 },
  { "current",          N_("Current sensor"),   "mA",   1,     0 },
  { "power",            N_("Power sensor"),     "mW",   1,     0 },
  { "uvindex",          N_("UV sensor"),        NULL,   1,     1 },
};

typedef struct {
  char *spec;       /* "accel_x", "illuminance", "rot_from_north_magnetic_tilt_comp" */
  char *file;       /* "in_accel_x_raw" */
  int   type;       /* in types[], -1: not known */
  char *modifier;   /* "x", "red", NULL */
  int   index;      /* voltage0's 0, -1 */
} Channel;

static void
channel_free (gpointer data)
{
  Channel *c = data;

  g_free (c->spec);
  g_free (c->file);
  g_free (c->modifier);
  g_free (c);
}

/* "accel_x" -> accel, -1, "x"; "voltage0" -> voltage, 0; "proximity1_adc" -> proximity, 1, "adc" */
static void
parse_spec (Channel *c)
{
  const char *p = c->spec;
  gsize best = 0;

  c->type = -1;
  c->index = -1;
  for (guint i = 0; i < G_N_ELEMENTS (types); i++)
    {
      gsize n = strlen (types[i].type);

      if (n > best && !strncmp (p, types[i].type, n) && (!p[n] || p[n] == '_' || g_ascii_isdigit (p[n])))
        {
          best = n;
          c->type = i;
        }
    }
  if (c->type < 0)
    {
      best = strcspn (p, "_0123456789");
    }
  p += best;
  if (g_ascii_isdigit (*p))
    c->index = (int) g_ascii_strtoll (p, (char **) &p, 10);
  if (*p == '_' && p[1])
    c->modifier = g_strdup (p + 1);
}

static int
by_type (gconstpointer pa, gconstpointer pb)
{
  const Channel *a = *(Channel **) pa, *b = *(Channel **) pb;
  guint ta = a->type < 0 ? G_N_ELEMENTS (types) : (guint) a->type;
  guint tb = b->type < 0 ? G_N_ELEMENTS (types) : (guint) b->type;

  if (ta != tb)
    return ta < tb ? -1 : 1;
  if (a->index != b->index)
    return a->index < b->index ? -1 : 1;
  return g_strcmp0 (a->spec, b->spec);
}

/* the channels of a device, each once: its processed value (_input) where there is one, else the raw one */
static GPtrArray *
channels (const char *dir)
{
  g_autoptr(GPtrArray) files = info_dir (dir, "in_");
  GPtrArray *out = g_ptr_array_new_with_free_func (channel_free);

  for (guint i = 0; i < files->len; i++)
    {
      const char *file = files->pdata[i];
      gboolean input = g_str_has_suffix (file, "_input"), raw = g_str_has_suffix (file, "_raw");
      g_autofree char *spec = NULL;
      Channel *c;
      guint j;

      if (!input && !raw)
        continue;
      spec = g_strndup (file + 3, strlen (file) - 3 - (input ? 6 : 4));
      if (!*spec || g_str_has_prefix (spec, "timestamp"))
        continue;
      for (j = 0; j < out->len; j++)
        if (!strcmp (((Channel *) out->pdata[j])->spec, spec))
          break;
      if (j < out->len)
        {
          if (input)
            {
              Channel *same = out->pdata[j];

              g_free (same->file);
              same->file = g_strdup (file);
            }
          continue;
        }
      c = g_new0 (Channel, 1);
      c->spec = g_steal_pointer (&spec);
      c->file = g_strdup (file);
      parse_spec (c);
      g_ptr_array_add (out, c);
    }
  /* the device's main measure first (a light sensor's lux before its colours), then by index and name */
  g_ptr_array_sort (out, by_type);
  return out;
}

/* in_<spec>_<what>, else the type's own (in_accel_scale), else the indexed type's (in_voltage0_scale) */
static gboolean
attribute (const char *dir, Channel *c, const char *what, double *value)
{
  g_autofree char *path = g_strdup_printf ("%s/in_%s_%s", dir, c->spec, what);

  if (info_read_double (path, value))
    return TRUE;
  if (c->type >= 0)
    {
      g_free (path);
      path = g_strdup_printf ("%s/in_%s_%s", dir, types[c->type].type, what);
      if (info_read_double (path, value))
        return TRUE;
      if (c->index >= 0)
        {
          g_free (path);
          path = g_strdup_printf ("%s/in_%s%d_%s", dir, types[c->type].type, c->index, what);
          if (info_read_double (path, value))
            return TRUE;
        }
    }
  return FALSE;
}

static char *
channel_name (const char *dir, Channel *c)
{
  g_autofree char *label = info_readf ("%s/in_%s_label", dir, c->spec);

  if (label)
    return g_steal_pointer (&label);
  if (!c->modifier || g_str_has_prefix (c->modifier, "from_north"))
    return c->index > 0 ? g_strdup_printf ("%d", c->index) : NULL;
  if (!strcmp (c->modifier, "red"))
    return g_strdup (_("Red"));
  if (!strcmp (c->modifier, "green"))
    return g_strdup (_("Green"));
  if (!strcmp (c->modifier, "blue"))
    return g_strdup (_("Blue"));
  if (!strcmp (c->modifier, "clear"))
    /* TRANSLATORS: a light sensor's channel without a colour filter */
    return g_strdup (_("Clear"));
  /* x, y, z; ir, uv, adc */
  if (strlen (c->modifier) <= 3)
    return g_ascii_strup (c->modifier, -1);
  /* "light_both" -> "Light both" */
  {
    char *name = g_strdup (c->modifier);

    g_strdelimit (name, "_", ' ');
    name[0] = g_ascii_toupper (name[0]);
    return name;
  }
}

static char *
channel_value (const char *dir, Channel *c)
{
  g_autofree char *path = g_strdup_printf ("%s/%s", dir, c->file);
  gboolean input = g_str_has_suffix (c->file, "_input");
  double v, scale = 1, offset = 0, factor = 1;
  gboolean scaled = FALSE;
  int decimals = 0;
  const char *unit = NULL;
  g_autofree char *number = NULL;

  if (!info_read_double (path, &v))
    return NULL;
  if (!input)
    {
      attribute (dir, c, "offset", &offset);
      scaled = attribute (dir, c, "scale", &scale);
      v = (v + offset) * scale;
    }
  if (c->type >= 0)
    {
      /* a raw count with no scale has no unit; a processed value always has the ABI's */
      if (input || scaled)
        {
          unit = types[c->type].unit;
          factor = types[c->type].factor;
          decimals = types[c->type].decimals;
        }
    }
  else if (scaled)
    decimals = 2;
  number = info_format_number (v * factor, decimals);
  if (unit && !strcmp (unit, "°"))
    return g_strconcat (number, unit, NULL);
  return unit ? g_strdup_printf ("%s %s", number, unit) : g_steal_pointer (&number);
}

static void
iio_rows (InfoTable *t, int *count)
{
  g_autoptr(GPtrArray) devices = info_dir (IIO_DIR, "iio:device");

  for (guint i = 0; i < devices->len; i++)
    {
      g_autofree char *dir = g_strdup_printf (IIO_DIR "/%s", (char *) devices->pdata[i]);
      g_autofree char *name = info_readf ("%s/name", dir);
      g_autofree char *label = NULL, *id = NULL;
      g_autoptr(GPtrArray) chans = channels (dir);
      g_autoptr(GString) values = g_string_new (NULL);
      int kind = -1;

      if (!chans->len)
        continue;
      for (guint k = 0; k < chans->len; k++)
        {
          Channel *c = chans->pdata[k];
          g_autofree char *cname = channel_name (dir, c);
          g_autofree char *value = channel_value (dir, c);

          if (kind < 0)
            kind = c->type;
          if (values->len)
            g_string_append (values, ", ");
          if (cname)
            /* TRANSLATORS: a sensor's channel and its value: "X = 0.20 m/s²" */
            g_string_append_printf (values, _("%s = %s"), cname, value ? value : info_not_available ());
          else
            g_string_append (values, value ? value : info_not_available ());
        }
      if (kind >= 0 && name)
        /* TRANSLATORS: a sensor: what it is and its name in the kernel: "Accelerometer (bcm4775-accel)" */
        label = g_strdup_printf (_("%s (%s)"), _(types[kind].kind), name);
      else if (kind >= 0)
        label = g_strdup (_(types[kind].kind));
      else
        label = g_strdup (name ? name : devices->pdata[i]);
      id = g_strdup_printf ("iio.%s", (char *) devices->pdata[i] + strlen ("iio:device"));
      info_table_add (t, INFO_ITEM_TWO_LINE, id, label, values->str);
      (*count)++;
    }
}

static const char *
orientation_text (const char *orientation)
{
  if (!g_strcmp0 (orientation, "normal"))
    /* TRANSLATORS: how the device is held, as iio-sensor-proxy says */
    return _("Portrait");
  if (!g_strcmp0 (orientation, "bottom-up"))
    return _("Portrait, upside down");
  if (!g_strcmp0 (orientation, "left-up"))
    return _("Landscape, left side up");
  if (!g_strcmp0 (orientation, "right-up"))
    return _("Landscape, right side up");
  if (!g_strcmp0 (orientation, "undefined"))
    /* TRANSLATORS: the device lies flat, so it has no orientation */
    return _("Flat");
  return NULL;
}

static void
proxy_rows (InfoTable *t, const InfoEnv *env, int *count)
{
  if (!env->proxy || !(env->has_accel || env->has_light || env->has_proximity || env->has_compass))
    return;
  /* TRANSLATORS: what iio-sensor-proxy, the system's sensor service, makes of the sensors */
  info_table_group (t, "proxy", _("Sensor service"));
  if (env->has_accel)
    info_table_add (t, INFO_ITEM_ROW, "proxy.orientation", _("Orientation"),
                    orientation_text (env->accel_orientation));
  if (env->has_light)
    {
      g_autofree char *number = info_format_number (env->light_level, 1);

      info_table_take (t, INFO_ITEM_ROW, "proxy.light", _("Light level"),
                       !g_strcmp0 (env->light_unit, "vendor") ? g_strdup_printf (_("%s%%"), number)
                                                              : g_strdup_printf (_("%s lux"), number));
    }
  if (env->has_proximity)
    info_table_add (t, INFO_ITEM_ROW, "proxy.proximity", _("Proximity"),
                    /* TRANSLATORS: something is close to the proximity sensor (the ear in a call), or not */
                    env->near ? _("Near") : _("Far"));
  if (env->has_compass)
    {
      g_autofree char *number = info_format_number (env->heading, 0);

      info_table_take (t, INFO_ITEM_ROW, "proxy.compass", _("Compass heading"),
                       env->heading >= 0 ? g_strdup_printf ("%s°", number) : NULL);
    }
  (*count)++;
}

InfoTable *
info_tab_sensors (InfoState *state, const InfoPrefs *prefs, const InfoEnv *env)
{
  InfoTable *t = info_table_new ();
  int count = 0;

  if (!prefs->sensors)
    {
      info_table_add (t, INFO_ITEM_NOTE, "off", _("Sensors are turned off in Settings"), "");
      return t;
    }
  iio_rows (t, &count);
  proxy_rows (t, env, &count);
  if (!count)
    info_table_add (t, INFO_ITEM_NOTE, "none", _("No sensors"), "");
  return t;
}
