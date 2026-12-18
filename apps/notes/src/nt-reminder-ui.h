/* A reminder chosen: the sheet of quick times (later today, tomorrow morning, next week's first day) and "Choose a
 * date & time", whose dialog has the date, the time and the repeat; on notes that have one, Delete too. */
#pragma once

#include <gtk/gtk.h>

#include "nt-app.h"

G_BEGIN_DECLS

/* `notes` (NtNote) get the reminder chosen and are saved; `changed` runs after */
void   nt_reminder_choose     (GtkWidget *parent, NtApp *app, GPtrArray *notes, GCallback changed, gpointer data);
/* the default times (GSettings morning, afternoon, evening: "08:00") as seconds: today's or the next day's */
gint64 nt_reminder_later_today (NtApp *app, gint64 now);
gint64 nt_reminder_tomorrow    (NtApp *app, gint64 now);

G_END_DECLS
