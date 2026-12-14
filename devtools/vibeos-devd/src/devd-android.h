/* devd-android: using the phone's Android apps from a coding-agent session (vibeos.Devd1.Android), so an agent can
 * read an existing Android app's screen (and, carefully, act on it) to base a native VibeOS app on its interface and
 * flow. Through vibeos-android-helper, the same local socket apps/vibe/src/dictate-tools-android.c uses.
 *
 * What a tap does cannot be known, only guessed from its label: one that looks like it sends, pays, orders, deletes
 * or confirms is refused here outright (devd-android-screen.h's risk words) rather than proposed on a card, because
 * an agent session runs unattended for up to an hour with nobody at the screen to tap a card. Only the user does
 * those, in the Android app itself. */
#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

/* vibeos-android-apps is installed and its helper is up */
gboolean devd_android_available (void);

/* the Android apps on the phone, newest first: a(ss) of package id and display name */
GVariant *devd_android_list (GError **error);

/* opens the app named or packaged `app` (its display name, or a name it contains; the closest match), waits for it,
 * and reads its screen: the description text (devd_android_describe's words), prefixed with the app's name */
char *devd_android_open (const char *app, GError **error);
/* the screen already open, read again */
char *devd_android_screen (GError **error);
/* `button`: a number from the last screen read (as text), or the exact words on it. Refused when it looks like it
 * sends, pays, deletes, or confirms something */
char *devd_android_tap (const char *button, GError **error);
/* types `text` into the field `button` names; refused for a password field. `enter`: submit afterwards, where the
 * app takes that */
char *devd_android_type (const char *button, const char *text, gboolean enter, GError **error);
/* "up" or "down" the screen last read */
char *devd_android_scroll (const char *direction, GError **error);
char *devd_android_back (GError **error);

G_END_DECLS
