/* vg-sessions: Settings' Devices, Telegram's SessionsActivity: the session in use, Terminate All Other Sessions, the
 * other sessions (a tap terminates one, after asking), and how long an unused session lives (TDLib's
 * getActiveSessions, terminateSession, terminateAllOtherSessions, setInactiveSessionTtl). */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

GtkWidget *vg_sessions_page_new  (void);
/* VIBEGRAM_START's settings:PAGE, over Settings' `page`: devices, devices-terminate-all, devices-terminate:N (the
 * Nth other session's alert), devices-ttl (its choice); FALSE for another */
gboolean   vg_sessions_page_open (GtkWidget *page, const char *what);
/* for tests: the sessions shown (the current one first), -1 before they come */
int        vg_sessions_page_count (GtkWidget *page);

G_END_DECLS
