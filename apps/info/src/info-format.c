/* How Info writes its numbers (info-format.h). printf's %f follows the user's decimal mark (LC_NUMERIC, set by
 * setlocale () in main), as the original's "2,30 GHz" does in German. */
#include "info-format.h"

#include <glib/gi18n.h>
#include <math.h>

char *
info_format_number (double value, int decimals)
{
  return g_strdup_printf ("%.*f", decimals, value);
}

char *
info_format_mhz (gint64 khz)
{
  /* TRANSLATORS: a processor's clock in megahertz */
  return g_strdup_printf (_("%d MHz"), (int) llround (khz / 1000.0));
}

char *
info_format_clock (gint64 khz)
{
  if (khz >= 1000000)
    /* TRANSLATORS: a clock in gigahertz, to two decimals */
    return g_strdup_printf (_("%.2f GHz"), khz / 1e6);
  return info_format_mhz (khz);
}

char *
info_format_clock_range (gint64 min_khz, gint64 max_khz)
{
  g_autofree char *lo = info_format_clock (min_khz);
  g_autofree char *hi = info_format_clock (max_khz);

  /* TRANSLATORS: the lowest and the highest clock: "442 MHz - 2.73 GHz" */
  return g_strdup_printf (_("%s - %s"), lo, hi);
}

char *
info_format_temperature (double celsius, gboolean fahrenheit)
{
  if (fahrenheit)
    /* TRANSLATORS: a temperature in degrees Fahrenheit */
    return g_strdup_printf (_("%.1f °F"), celsius * 9 / 5 + 32);
  /* TRANSLATORS: a temperature in degrees Celsius */
  return g_strdup_printf (_("%.1f °C"), celsius);
}

char *
info_format_mb (gint64 kib)
{
  /* TRANSLATORS: an amount of memory in megabytes */
  return g_strdup_printf (_("%d MB"), (int) (kib / 1024));
}

char *
info_format_size (guint64 bytes)
{
  return g_format_size (bytes);
}

char *
info_format_part (const char *amount, gint64 part, gint64 whole)
{
  if (whole <= 0)
    return g_strdup (amount);
  /* TRANSLATORS: an amount and its share of the whole: "884 MB (16%)" */
  return g_strdup_printf (_("%s (%d%%)"), amount, (int) llround (100.0 * part / whole));
}

char *
info_format_uptime (gint64 seconds)
{
  gint64 days = seconds / 86400, rest = seconds % 86400;
  g_autofree char *clock = g_strdup_printf ("%02d:%02d:%02d", (int) (rest / 3600), (int) (rest / 60 % 60),
                                            (int) (rest % 60));

  if (seconds < 0)
    return NULL;
  if (days == 0)
    return g_steal_pointer (&clock);
  /* TRANSLATORS: how long the system has been up: "3 days, 00:03:10" */
  return g_strdup_printf (g_dngettext (GETTEXT_PACKAGE, "%d day, %s", "%d days, %s", days), (int) days, clock);
}

char *
info_format_duration (gint64 seconds)
{
  gint64 minutes = (seconds + 30) / 60;

  if (seconds < 0)
    return NULL;
  if (minutes >= 60)
    /* TRANSLATORS: a time left, in hours and minutes */
    return g_strdup_printf (_("%d h %d min"), (int) (minutes / 60), (int) (minutes % 60));
  /* TRANSLATORS: a time left, in minutes */
  return g_strdup_printf (_("%d min"), (int) minutes);
}
