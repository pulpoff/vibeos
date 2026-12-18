/* gt-format: Getit's numbers in words (gt-format.h). */
#include "gt-format.h"

#include <glib/gi18n.h>
#include <math.h>

char *
gt_format_size (guint64 bytes)
{
  return g_format_size (bytes);
}

char *
gt_format_speed (guint64 bytes_per_second)
{
  if (bytes_per_second < 1000)
    /* TRANSLATORS: a slow speed, in bytes a second: "0 B/s", "512 B/s" (B as in kB and MB) */
    return g_strdup_printf (_("%u B/s"), (guint) bytes_per_second);
  g_autofree char *size = g_format_size (bytes_per_second);
  /* TRANSLATORS: a speed: "1.2 MB/s" */
  return g_strdup_printf (_("%s/s"), size);
}

char *
gt_format_progress (guint64 done, guint64 size)
{
  g_autofree char *d = g_format_size (done);
  g_autofree char *s = g_format_size (size);
  /* TRANSLATORS: how much of a download is there: "12.0 MB of 27.0 MB" */
  return g_strdup_printf (_("%s of %s"), d, s);
}

char *
gt_format_eta (gint64 seconds)
{
  if (seconds < 0)
    return g_strdup ("∞");
  return gt_format_duration (seconds);
}

char *
gt_format_duration (gint64 seconds)
{
  if (seconds < 0)
    seconds = 0;
  if (seconds < 60)
    /* TRANSLATORS: seconds, short: "45 s" */
    return g_strdup_printf (_("%d s"), (int) seconds);
  gint64 minutes = seconds / 60;
  if (minutes < 60)
    /* TRANSLATORS: minutes, short: "12 min" */
    return g_strdup_printf (_("%d min"), (int) minutes);
  gint64 hours = minutes / 60;
  if (hours < 24)
    {
      if (minutes % 60 == 0)
        /* TRANSLATORS: hours, short: "2 h" */
        return g_strdup_printf (_("%d h"), (int) hours);
      /* TRANSLATORS: hours and minutes, short: "2 h 5 min" */
      return g_strdup_printf (_("%d h %d min"), (int) hours, (int) (minutes % 60));
    }
  gint64 days = hours / 24;
  if (days >= 100 || hours % 24 == 0)
    /* TRANSLATORS: days, short: "3 d" */
    return g_strdup_printf (_("%d d"), (int) days);
  /* TRANSLATORS: days and hours, short: "3 d 4 h" */
  return g_strdup_printf (_("%d d %d h"), (int) days, (int) (hours % 24));
}

char *
gt_format_ratio (double ratio)
{
  if (!isfinite (ratio) || ratio < 0)
    return g_strdup ("∞");
  return g_strdup_printf ("%.2f", ratio);
}

char *
gt_format_percent (double fraction)
{
  if (fraction < 0)
    fraction = 0;
  int percent = (int) floor (fraction * 100.0);
  if (fraction >= 1.0)
    percent = 100;
  else if (percent >= 100)
    percent = 99;
  /* TRANSLATORS: a percentage: "45%" (in French "45 %", with a no-break space) */
  return g_strdup_printf (_("%d%%"), percent);
}

char *
gt_format_date (gint64 unix_seconds)
{
  if (unix_seconds <= 0)
    return g_strdup ("");
  g_autoptr (GDateTime) dt = g_date_time_new_from_unix_local (unix_seconds);
  if (!dt)
    return g_strdup ("");
  /* TRANSLATORS: a date and time, strftime's: "17 Dec 2026, 21:16" */
  return g_date_time_format (dt, _("%e %b %Y, %H:%M"));
}

char *
gt_format_limit (int kib_per_second)
{
  if (kib_per_second <= 0)
    return g_strdup (_("Unlimited"));
  return gt_format_speed ((guint64) kib_per_second * 1024);
}
