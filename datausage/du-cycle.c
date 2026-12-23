/* Data usage's days and monthly cycles: see du-cycle.h. */
#include "du-cycle.h"

#include <stdio.h>
#include <string.h>

gboolean
du_day_parse (const char *text, GDate *day)
{
  unsigned y, m, d;
  char end;
  if (!text || strlen (text) != 10 || text[4] != '-' || text[7] != '-')
    return FALSE;
  for (guint i = 0; i < 10; i++)
    if (i != 4 && i != 7 && !g_ascii_isdigit (text[i]))
      return FALSE;
  if (sscanf (text, "%4u-%2u-%2u%c", &y, &m, &d, &end) != 3)
    return FALSE;
  if (y < 1 || y > 9999 || !g_date_valid_dmy ((GDateDay) d, (GDateMonth) m, (GDateYear) y))
    return FALSE;
  g_date_clear (day, 1);
  g_date_set_dmy (day, (GDateDay) d, (GDateMonth) m, (GDateYear) y);
  return TRUE;
}

char *
du_day_format (const GDate *day)
{
  g_return_val_if_fail (g_date_valid (day), NULL);
  return g_strdup_printf ("%04u-%02u-%02u", g_date_get_year (day), g_date_get_month (day), g_date_get_day (day));
}

void
du_day_today (GDate *day)
{
  g_autoptr (GDateTime) now = g_date_time_new_now_local ();
  g_date_clear (day, 1);
  g_date_set_dmy (day, (GDateDay) g_date_time_get_day_of_month (now), (GDateMonth) g_date_time_get_month (now),
                  (GDateYear) g_date_time_get_year (now));
}

void
du_cycle_start_in (GDateYear year, GDateMonth month, guint start_day, GDate *out)
{
  guint8 last = g_date_get_days_in_month (month, year);
  guint d = CLAMP (start_day, DU_CYCLE_DAY_MIN, DU_CYCLE_DAY_MAX);
  g_date_clear (out, 1);
  g_date_set_dmy (out, (GDateDay) MIN (d, last), month, year);
}

/* the month after (@year, @month) */
static void
next_month (GDateYear *year, GDateMonth *month)
{
  if (*month == G_DATE_DECEMBER) {
    *month = G_DATE_JANUARY;
    (*year)++;
  } else {
    (*month)++;
  }
}

static void
prev_month (GDateYear *year, GDateMonth *month)
{
  if (*month == G_DATE_JANUARY) {
    *month = G_DATE_DECEMBER;
    (*year)--;
  } else {
    (*month)--;
  }
}

void
du_cycle_of (const GDate *day, guint start_day, GDate *first, GDate *last)
{
  GDateYear y = g_date_get_year (day);
  GDateMonth m = g_date_get_month (day);
  du_cycle_start_in (y, m, start_day, first);
  if (g_date_compare (day, first) < 0) {
    prev_month (&y, &m);
    du_cycle_start_in (y, m, start_day, first);
  }
  /* the next cycle's first day, less one */
  y = g_date_get_year (first);
  m = g_date_get_month (first);
  next_month (&y, &m);
  du_cycle_start_in (y, m, start_day, last);
  g_date_subtract_days (last, 1);
}

void
du_cycle_before (const GDate *first, guint start_day, GDate *prev_first, GDate *prev_last)
{
  GDate day = *first;
  g_date_subtract_days (&day, 1);
  du_cycle_of (&day, start_day, prev_first, prev_last);
}
