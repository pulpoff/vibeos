/* gal-dates (gal-dates.h). */
#include "gal-dates.h"

#include <glib/gi18n.h>
#include <vibeos-locale.h>

int
gal_day_key (gint64 time)
{
  g_autoptr(GDateTime) dt = g_date_time_new_from_unix_local (time);

  if (!dt)
    return 0;
  return g_date_time_get_year (dt) * 10000 + g_date_time_get_month (dt) * 100 + g_date_time_get_day_of_month (dt);
}

static gboolean
key_to_date (int key, GDate *date)
{
  int y = key / 10000, m = key / 100 % 100, d = key % 100;

  g_date_clear (date, 1);
  if (!g_date_valid_dmy (d, m, y))
    return FALSE;
  g_date_set_dmy (date, d, m, y);
  return TRUE;
}

char *
gal_day_label (int key, int today)
{
  GDate day, now;
  int ago;
  g_autoptr(GDateTime) dt = NULL;

  if (!key_to_date (key, &day))
    return g_strdup ("");
  if (key_to_date (today, &now))
    {
      ago = g_date_days_between (&day, &now);
      if (ago == 0)
        return g_strdup (_("Today"));
      if (ago == 1)
        return g_strdup (_("Yesterday"));
      if (ago > 1 && ago < 7)
        return g_strdup_printf (ngettext ("%d day ago", "%d days ago", ago), ago);
    }
  dt = g_date_time_new_local (g_date_get_year (&day), g_date_get_month (&day), g_date_get_day (&day), 12, 0, 0);
  return vibeos_format_date (dt, "yMMMd");
}

char *
gal_format_date (gint64 time)
{
  g_autoptr(GDateTime) dt = g_date_time_new_from_unix_local (time);

  return dt ? vibeos_format_date (dt, "yMMMd") : g_strdup ("");
}

char *
gal_format_time (gint64 time)
{
  g_autoptr(GDateTime) dt = g_date_time_new_from_unix_local (time);

  return dt ? vibeos_format_time (dt) : g_strdup ("");
}

char *
gal_format_long_date (gint64 time)
{
  g_autoptr(GDateTime) dt = g_date_time_new_from_unix_local (time);

  return dt ? vibeos_format_date (dt, "yMMMMEEEEd") : g_strdup ("");
}

char *
gal_format_size (guint64 bytes)
{
  return g_format_size (bytes);
}
