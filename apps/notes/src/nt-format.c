/* Times (nt-format.h). */
#include "nt-format.h"

#include <glib/gi18n.h>
#include <vibeos-locale.h>

/* days from `a`'s date to `b`'s, in local time */
static int
days_between (GDateTime *a, GDateTime *b)
{
  GDate da, db;

  g_date_clear (&da, 1);
  g_date_clear (&db, 1);
  g_date_set_dmy (&da, g_date_time_get_day_of_month (a), g_date_time_get_month (a), g_date_time_get_year (a));
  g_date_set_dmy (&db, g_date_time_get_day_of_month (b), g_date_time_get_month (b), g_date_time_get_year (b));
  return g_date_days_between (&da, &db);
}

char *
nt_format_edited (gint64 edited, gint64 now)
{
  g_autoptr(GDateTime) t = g_date_time_new_from_unix_local (edited / G_USEC_PER_SEC);
  g_autoptr(GDateTime) n = g_date_time_new_from_unix_local (now / G_USEC_PER_SEC);
  int days = days_between (t, n);

  if (days == 0)
    {
      g_autofree char *time = vibeos_format_time (t);

      /* TRANSLATORS: the editor's foot, a note last changed today; %s is the time ("21:40") */
      return g_strdup_printf (_ ("Edited %s"), time);
    }
  if (days == 1)
    {
      g_autofree char *time = vibeos_format_time (t);

      /* TRANSLATORS: the editor's foot, a note last changed yesterday; %s is the time ("21:40") */
      return g_strdup_printf (_ ("Edited yesterday, %s"), time);
    }
  {
    g_autofree char *date = vibeos_format_date (t, g_date_time_get_year (t) == g_date_time_get_year (n) ? "MMMd"
                                                                                                         : "yMMMd");

    /* TRANSLATORS: the editor's foot, a note last changed on a day before yesterday; %s is the date ("3 Dec") */
    return g_strdup_printf (_ ("Edited %s"), date);
  }
}

char *
nt_format_day (gint64 time, gint64 now)
{
  g_autoptr(GDateTime) t = g_date_time_new_from_unix_local (time);
  g_autoptr(GDateTime) n = g_date_time_new_from_unix_local (now);
  int days = days_between (n, t);

  if (days == 0)
    return g_strdup (_ ("Today"));
  if (days == 1)
    return g_strdup (_ ("Tomorrow"));
  if (days == -1)
    return g_strdup (_ ("Yesterday"));
  return vibeos_format_date (t, g_date_time_get_year (t) == g_date_time_get_year (n) ? "MMMd" : "yMMMd");
}

char *
nt_format_time (gint64 time)
{
  g_autoptr(GDateTime) t = g_date_time_new_from_unix_local (time);

  return vibeos_format_time (t);
}

char *
nt_format_reminder (gint64 time, gint64 now)
{
  g_autofree char *day = nt_format_day (time, now);
  g_autofree char *at = nt_format_time (time);

  /* TRANSLATORS: a reminder's time on a note: %1$s the day ("Today", "19 Dec"), %2$s the time ("18:00") */
  return g_strdup_printf (_ ("%1$s, %2$s"), day, at);
}

char *
nt_format_duration (double seconds)
{
  long s = (long) (seconds + 0.5);

  if (s >= 3600)
    return g_strdup_printf ("%ld:%02ld:%02ld", s / 3600, s / 60 % 60, s % 60);
  return g_strdup_printf ("%ld:%02ld", s / 60, s % 60);
}

const char *
nt_format_repeat (NtRepeat repeat)
{
  switch (repeat)
    {
    case NT_REPEAT_DAILY:
      return _ ("Daily");
    case NT_REPEAT_WEEKLY:
      return _ ("Weekly");
    case NT_REPEAT_MONTHLY:
      return _ ("Monthly");
    case NT_REPEAT_YEARLY:
      return _ ("Yearly");
    default:
      return _ ("Does not repeat");
    }
}
