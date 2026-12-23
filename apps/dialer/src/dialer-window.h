/* The Phone app's window: the Dialer's main screen.
 *
 * Top to bottom: the search bar; the tab's page (Favorites, Recents or Contacts) with the button that opens the
 * dialpad over its corner; the bottom navigation with the three tabs. The dialpad slides up over all of it. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

GtkWidget *dialer_window_new          (GtkApplication *app, GSettings *settings);
/* the Recents tab (a tap on a missed call's notification) */
void       dialer_window_show_recents (GtkWidget *window);
/* the dialpad, with @number typed in (a tel: link) or as it was (NULL: Add call) */
void       dialer_window_show_dialpad (GtkWidget *window, const char *number);
/* the window's snackbar with @message: why a call another app asked for did not go out */
void       dialer_window_show_message (GtkWidget *window, const char *message);
/* a call button's number (a contact's, a recent call's) that is a code, not a number (mmi.h: *100#, **21*…#): the
 * dialpad opens with it, to be sent with the dial button as one typed would be, and TRUE. A code is never run from a
 * list, a link or another app with one tap. FALSE: a number (an emergency number is one), to be called */
gboolean   dialer_window_open_code    (GtkWidget *widget, const char *number);

G_END_DECLS
