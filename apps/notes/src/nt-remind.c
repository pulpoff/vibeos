/* Reminders' times (nt-remind.h). */
#include "nt-remind.h"

static int
days_in_month (int year, int month)
{
  return g_date_get_days_in_month (month, year);
}

gint64
nt_remind_occurrence (gint64 time, NtRepeat repeat, guint n)
{
  g_autoptr(GDateTime) first = g_date_time_new_from_unix_local (time);
  g_autoptr(GDateTime) at = NULL;
  int y, m, d;

  if (!first)
    return 0;
  if (n == 0 || repeat == NT_REPEAT_NONE)
    return n == 0 ? time : 0;
  g_date_time_get_ymd (first, &y, &m, &d);
  switch (repeat)
    {
    case NT_REPEAT_DAILY:
    case NT_REPEAT_WEEKLY:
      {
        /* the date moved on by whole days, at the same wall-clock time */
        GDate date;

        g_date_clear (&date, 1);
        g_date_set_dmy (&date, d, m, y);
        g_date_add_days (&date, n * (repeat == NT_REPEAT_WEEKLY ? 7 : 1));
        y = g_date_get_year (&date), m = g_date_get_month (&date), d = g_date_get_day (&date);
        break;
      }
    case NT_REPEAT_MONTHLY:
      {
        int months = (m - 1) + (int) n;

        y += months / 12;
        m = months % 12 + 1;
        d = MIN (d, days_in_month (y, m));
        break;
      }
    case NT_REPEAT_YEARLY:
      y += n;
      d = MIN (d, days_in_month (y, m));
      break;
    default:
      return 0;
    }
  if (y > 9999)
    return 0;
  at = g_date_time_new_local (y, m, d, g_date_time_get_hour (first), g_date_time_get_minute (first),
                              g_date_time_get_seconds (first));
  return at ? g_date_time_to_unix (at) : 0;
}

/* how many occurrences, about, fit between the first and `t`: where a search for the one around `t` starts */
static guint
estimate (gint64 time, NtRepeat repeat, gint64 t)
{
  double span = t - time;

  if (span <= 0)
    return 0;
  switch (repeat)
    {
    case NT_REPEAT_DAILY:
      return span / 86400.0;
    case NT_REPEAT_WEEKLY:
      return span / (7 * 86400.0);
    case NT_REPEAT_MONTHLY:
      return span / (31 * 86400.0);
    case NT_REPEAT_YEARLY:
      return span / (366 * 86400.0);
    default:
      return 0;
    }
}

gint64
nt_remind_next_after (gint64 time, NtRepeat repeat, gint64 after)
{
  guint n;
  gint64 t;

  if (time > after)
    return time;
  if (repeat == NT_REPEAT_NONE)
    return 0;
  /* from a little before where it must be, forward */
  n = estimate (time, repeat, after);
  n = n > 2 ? n - 2 : 0;
  for (;; n++)
    {
      t = nt_remind_occurrence (time, repeat, n);
      if (!t)
        return 0;
      if (t > after)
        return t;
    }
}

gint64
nt_remind_last_before (gint64 time, NtRepeat repeat, gint64 before)
{
  gint64 last = 0, t;
  guint n;

  if (time > before)
    return 0;
  if (repeat == NT_REPEAT_NONE)
    return time;
  n = estimate (time, repeat, before);
  n = n > 2 ? n - 2 : 0;
  for (;; n++)
    {
      t = nt_remind_occurrence (time, repeat, n);
      if (!t || t > before)
        return last ? last : (n == 0 ? 0 : nt_remind_occurrence (time, repeat, n - 1));
      last = t;
    }
}

gboolean
nt_remind_is_past (const NtReminder *r, gint64 now)
{
  return r->time && r->repeat == NT_REPEAT_NONE && r->time <= now;
}

gint64
nt_remind_shown_time (const NtReminder *r, gint64 now)
{
  gint64 next;

  if (!r->time || r->repeat == NT_REPEAT_NONE)
    return r->time;
  next = nt_remind_next_after (r->time, r->repeat, now - 1);
  return next ? next : r->time;
}

void
nt_due_free (NtDue *due)
{
  g_free (due->note);
  g_free (due);
}

void
nt_remind_due (GPtrArray *notes, GHashTable *fired, gint64 now, gint64 look_back, GPtrArray *due, gint64 *next)
{
  *next = 0;
  for (guint i = 0; i < notes->len; i++)
    {
      NtNote *note = notes->pdata[i];
      gint64 *done, last, upcoming;

      if (!note->reminder.time || note->trashed)
        continue;
      done = g_hash_table_lookup (fired, note->id);
      last = nt_remind_last_before (note->reminder.time, note->reminder.repeat, now);
      if (last && last >= now - look_back && (!done || last > *done))
        {
          NtDue *d = g_new0 (NtDue, 1);

          d->note = g_strdup (note->id);
          d->time = last;
          g_ptr_array_add (due, d);
        }
      upcoming = nt_remind_next_after (note->reminder.time, note->reminder.repeat, now);
      if (upcoming && (!*next || upcoming < *next))
        *next = upcoming;
    }
}
