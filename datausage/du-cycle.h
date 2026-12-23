/* Data usage's days and monthly cycles (du-cycle.c). A day is a local calendar date, written "YYYY-MM-DD" on D-Bus and
 * in the store. A cycle is the carrier's month: it starts on the same day of every month (1 to 31) and ends the day
 * before the next one starts; in a month too short for that day it starts on the month's last day (a cycle from the
 * 31st starts on 28 February, then on 31 March). */
#pragma once

#include <glib.h>

#define DU_CYCLE_DAY_MIN 1
#define DU_CYCLE_DAY_MAX 31

/* "2026-12-23" into a valid date; FALSE (and @day untouched) for anything else */
gboolean du_day_parse (const char *text, GDate *day);
/* a valid date as "2026-12-23" (newly allocated) */
char *du_day_format (const GDate *day);
/* today, in local time */
void du_day_today (GDate *day);

/* the day a cycle starting on @start_day starts in @year's @month: @start_day, or the month's last day if it is
 * shorter. @start_day is clamped to 1..31 */
void du_cycle_start_in (GDateYear year, GDateMonth month, guint start_day, GDate *out);
/* the cycle @day is in: its first and last day */
void du_cycle_of (const GDate *day, guint start_day, GDate *first, GDate *last);
/* the cycle before the one starting on @first (a cycle's first day): its first and last day */
void du_cycle_before (const GDate *first, guint start_day, GDate *prev_first, GDate *prev_last);
