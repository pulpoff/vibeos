/* Times as the notes show them, in the user's language and 12/24-hour setting (vibeos-locale). */
#pragma once

#include <glib.h>

#include "nt-note.h"

G_BEGIN_DECLS

/* the editor's foot: "Edited 21:40" today, "Edited yesterday, 21:40", "Edited 3 Dec", "Edited 3 Dec 2025"; `edited`
 * and `now` in µs */
char *nt_format_edited   (gint64 edited, gint64 now);
/* a reminder's chip: "Today, 18:00", "Tomorrow, 08:00", "Yesterday, 08:00", "Fri, 19 Dec, 08:00", "3 Feb 2027,
 * 08:00"; seconds */
char *nt_format_reminder (gint64 time, gint64 now);
/* a date alone and a time alone, for the reminder dialog's rows */
char *nt_format_day      (gint64 time, gint64 now);
char *nt_format_time     (gint64 time);
/* a recording's length, "0:07", "12:30", "1:02:03" */
char *nt_format_duration (double seconds);
/* the repeat's name, "Does not repeat", "Daily" */
const char *nt_format_repeat (NtRepeat repeat);

G_END_DECLS
