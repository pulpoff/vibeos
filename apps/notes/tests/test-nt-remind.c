/* Reminders' repeats and what is due. Run with TZ=Europe/Berlin (meson.build). */
#include "nt-remind.h"

static gint64
local (int y, int m, int d, int h, int min)
{
  g_autoptr(GDateTime) t = g_date_time_new_local (y, m, d, h, min, 0);

  return g_date_time_to_unix (t);
}

static void
assert_local (gint64 t, int y, int m, int d, int h, int min)
{
  g_autoptr(GDateTime) dt = g_date_time_new_from_unix_local (t);

  g_assert_cmpint (g_date_time_get_year (dt), ==, y);
  g_assert_cmpint (g_date_time_get_month (dt), ==, m);
  g_assert_cmpint (g_date_time_get_day_of_month (dt), ==, d);
  g_assert_cmpint (g_date_time_get_hour (dt), ==, h);
  g_assert_cmpint (g_date_time_get_minute (dt), ==, min);
}

static void
test_repeats (void)
{
  /* daily at 8:00 across the change to summer time (29 March 2026): still 8:00 */
  gint64 t = local (2026, 3, 28, 8, 0);

  assert_local (nt_remind_occurrence (t, NT_REPEAT_DAILY, 1), 2026, 3, 29, 8, 0);
  assert_local (nt_remind_occurrence (t, NT_REPEAT_DAILY, 2), 2026, 3, 30, 8, 0);
  g_assert_cmpint (nt_remind_occurrence (t, NT_REPEAT_DAILY, 2) - nt_remind_occurrence (t, NT_REPEAT_DAILY, 1), ==,
                   86400);
  g_assert_cmpint (nt_remind_occurrence (t, NT_REPEAT_DAILY, 1) - t, ==, 86400 - 3600);
  /* weekly: the same weekday */
  assert_local (nt_remind_occurrence (t, NT_REPEAT_WEEKLY, 3), 2026, 4, 18, 8, 0);
  /* monthly on the 31st: the month's last day when shorter, the 31st again after */
  t = local (2026, 1, 31, 9, 30);
  assert_local (nt_remind_occurrence (t, NT_REPEAT_MONTHLY, 1), 2026, 2, 28, 9, 30);
  assert_local (nt_remind_occurrence (t, NT_REPEAT_MONTHLY, 2), 2026, 3, 31, 9, 30);
  assert_local (nt_remind_occurrence (t, NT_REPEAT_MONTHLY, 3), 2026, 4, 30, 9, 30);
  assert_local (nt_remind_occurrence (t, NT_REPEAT_MONTHLY, 12), 2027, 1, 31, 9, 30);
  /* yearly on 29 February */
  t = local (2028, 2, 29, 7, 0);
  assert_local (nt_remind_occurrence (t, NT_REPEAT_YEARLY, 1), 2029, 2, 28, 7, 0);
  assert_local (nt_remind_occurrence (t, NT_REPEAT_YEARLY, 4), 2032, 2, 29, 7, 0);
  /* none repeats only once */
  g_assert_cmpint (nt_remind_occurrence (t, NT_REPEAT_NONE, 1), ==, 0);
}

static void
test_next_last (void)
{
  gint64 t = local (2026, 1, 1, 8, 0);
  gint64 now = local (2026, 6, 15, 12, 0);

  assert_local (nt_remind_next_after (t, NT_REPEAT_DAILY, now), 2026, 6, 16, 8, 0);
  assert_local (nt_remind_last_before (t, NT_REPEAT_DAILY, now), 2026, 6, 15, 8, 0);
  assert_local (nt_remind_next_after (t, NT_REPEAT_MONTHLY, now), 2026, 7, 1, 8, 0);
  assert_local (nt_remind_last_before (t, NT_REPEAT_MONTHLY, now), 2026, 6, 1, 8, 0);
  assert_local (nt_remind_next_after (t, NT_REPEAT_YEARLY, now), 2027, 1, 1, 8, 0);
  assert_local (nt_remind_last_before (t, NT_REPEAT_WEEKLY, now), 2026, 6, 11, 8, 0);
  /* exactly at an occurrence: it is the last, the next is the one after */
  now = local (2026, 6, 15, 8, 0);
  g_assert_cmpint (nt_remind_last_before (t, NT_REPEAT_DAILY, now), ==, now);
  assert_local (nt_remind_next_after (t, NT_REPEAT_DAILY, now), 2026, 6, 16, 8, 0);
  /* before the first */
  g_assert_cmpint (nt_remind_last_before (t, NT_REPEAT_DAILY, t - 1), ==, 0);
  g_assert_cmpint (nt_remind_next_after (t, NT_REPEAT_DAILY, t - 1), ==, t);
  /* no repeat */
  g_assert_cmpint (nt_remind_next_after (t, NT_REPEAT_NONE, t), ==, 0);
  g_assert_cmpint (nt_remind_last_before (t, NT_REPEAT_NONE, t + 5), ==, t);
  /* far ahead, still quick and right */
  assert_local (nt_remind_next_after (t, NT_REPEAT_DAILY, local (2090, 3, 10, 9, 0)), 2090, 3, 11, 8, 0);
}

static void
test_shown (void)
{
  NtReminder r = { local (2026, 1, 1, 8, 0), NT_REPEAT_NONE, 0 };
  gint64 now = local (2026, 1, 5, 8, 0);

  g_assert_true (nt_remind_is_past (&r, now));
  g_assert_cmpint (nt_remind_shown_time (&r, now), ==, r.time);
  r.repeat = NT_REPEAT_DAILY;
  g_assert_false (nt_remind_is_past (&r, now));
  g_assert_cmpint (nt_remind_shown_time (&r, now), ==, now);            /* today's, while it is now */
  assert_local (nt_remind_shown_time (&r, now + 1), 2026, 1, 6, 8, 0);
}

static void
test_due (void)
{
  g_autoptr(GPtrArray) notes = g_ptr_array_new_with_free_func ((GDestroyNotify) nt_note_unref);
  g_autoptr(GHashTable) fired = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
  g_autoptr(GPtrArray) due = g_ptr_array_new_with_free_func ((GDestroyNotify) nt_due_free);
  gint64 now = local (2026, 6, 15, 12, 0), next;
  NtNote *once = nt_note_new ("once"), *daily = nt_note_new ("daily"), *later = nt_note_new ("later");
  NtNote *trashed = nt_note_new ("trashed"), *ancient = nt_note_new ("ancient");
  gint64 *at;

  once->reminder.time = local (2026, 6, 15, 11, 0);
  daily->reminder.time = local (2026, 6, 1, 9, 0);
  daily->reminder.repeat = NT_REPEAT_DAILY;
  later->reminder.time = local (2026, 6, 15, 18, 0);
  trashed->reminder.time = local (2026, 6, 15, 10, 0);
  trashed->trashed = 1;
  ancient->reminder.time = local (2026, 5, 1, 10, 0);
  g_ptr_array_add (notes, once);
  g_ptr_array_add (notes, daily);
  g_ptr_array_add (notes, later);
  g_ptr_array_add (notes, trashed);
  g_ptr_array_add (notes, ancient);

  nt_remind_due (notes, fired, now, 7 * 86400, due, &next);
  g_assert_cmpuint (due->len, ==, 2);
  g_assert_cmpstr (((NtDue *) due->pdata[0])->note, ==, "once");
  g_assert_cmpstr (((NtDue *) due->pdata[1])->note, ==, "daily");
  assert_local (((NtDue *) due->pdata[1])->time, 2026, 6, 15, 9, 0);    /* only today's, not the days missed */
  g_assert_cmpint (next, ==, later->reminder.time);

  /* notified: not again; the daily one's next is tomorrow's */
  for (guint i = 0; i < due->len; i++)
    {
      at = g_new (gint64, 1);
      *at = ((NtDue *) due->pdata[i])->time;
      g_hash_table_replace (fired, g_strdup (((NtDue *) due->pdata[i])->note), at);
    }
  g_ptr_array_set_size (due, 0);
  nt_remind_due (notes, fired, now, 7 * 86400, due, &next);
  g_assert_cmpuint (due->len, ==, 0);
  g_ptr_array_set_size (due, 0);
  nt_remind_due (notes, fired, local (2026, 6, 16, 9, 0), 7 * 86400, due, &next);
  g_assert_cmpuint (due->len, ==, 2);       /* daily again, and later */
  assert_local (next, 2026, 6, 17, 9, 0);
  /* a reminder moved later than what was notified rings again */
  g_ptr_array_set_size (due, 0);
  once->reminder.time = local (2026, 6, 15, 11, 30);
  nt_remind_due (notes, fired, now, 7 * 86400, due, &next);
  g_assert_cmpuint (due->len, ==, 1);
  g_assert_cmpstr (((NtDue *) due->pdata[0])->note, ==, "once");
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/remind/repeats", test_repeats);
  g_test_add_func ("/remind/next-last", test_next_last);
  g_test_add_func ("/remind/shown", test_shown);
  g_test_add_func ("/remind/due", test_due);
  return g_test_run ();
}
