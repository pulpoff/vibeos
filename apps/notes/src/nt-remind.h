/* Reminders' times: a repeating reminder's occurrences, which are due, and when the next one is. No GTK; the app and
 * the reminder service (nt-reminders-main.c) share it.
 *
 * A reminder repeats at the same time of day in the local time zone (across a change to summer time too): daily,
 * weekly on the same weekday, monthly on the same day (the month's last when it is shorter: the 31st is the 30th in
 * April, and the 31st again in May), yearly on the same date (29 February the 28th in other years). */
#pragma once

#include "nt-note.h"

G_BEGIN_DECLS

/* the first occurrence of a reminder at `time` repeating `repeat` that is after `after` (seconds); 0 when there is
 * none (a reminder that does not repeat, at or before `after`) */
gint64      nt_remind_next_after    (gint64 time, NtRepeat repeat, gint64 after);
/* the last occurrence at or before `before`; 0 when there is none (the first is later) */
gint64      nt_remind_last_before   (gint64 time, NtRepeat repeat, gint64 before);
/* the occurrence `n` (0: the first) */
gint64      nt_remind_occurrence    (gint64 time, NtRepeat repeat, guint n);

/* a reminder that does not repeat and whose time has passed: shown struck through, as done */
gboolean    nt_remind_is_past       (const NtReminder *reminder, gint64 now);
/* the time a reminder chip shows: the next occurrence from `now` (a repeating one's), or its own time */
gint64      nt_remind_shown_time    (const NtReminder *reminder, gint64 now);

typedef struct {
  char  *note;        /* its id */
  gint64 time;        /* the occurrence due */
} NtDue;

void        nt_due_free             (NtDue *due);

/* What is due by `now`: for each note in `notes` (NtNote) not in the Trash, its latest occurrence at or before `now`
 * when it is later than what `fired` (note id -> gint64 * seconds) says was notified already and not older than
 * `look_back` seconds; added to `due` (NtDue). `next` gets the soonest occurrence after `now`, 0 for none. */
void        nt_remind_due           (GPtrArray *notes, GHashTable *fired, gint64 now, gint64 look_back,
                                     GPtrArray *due, gint64 *next);

G_END_DECLS
