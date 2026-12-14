/* devd-android-screen: Android's screen as text, and which of its buttons are the user's alone to tap.
 *
 * A copy of apps/vibe/src/dictate-android.h + dictate-android-screen.c, trimmed to what devd needs (no JsonNode tool
 * glue): devd is its own binary, built by its own meson project, so the two cannot share one .c file across the
 * package boundary. Keep this in sync by hand with the original if the screen format or the risk words change. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

typedef enum {
  DEVD_ANDROID_TEXT,
  DEVD_ANDROID_BUTTON,   /* anything that takes a tap */
  DEVD_ANDROID_FIELD,    /* takes typing */
  DEVD_ANDROID_SWITCH,   /* on or off */
} DevdAndroidKind;

typedef struct {
  DevdAndroidKind kind;
  char *label;
  char *value;   /* a field's text; NULL otherwise */
  char *id;
  gboolean checked, password;
  int x, y;      /* its middle, on Android's screen */
} DevdAndroidElement;

typedef struct {
  char *package;
  GPtrArray *elements;   /* DevdAndroidElement, top to bottom as Android lists them */
  int width, height;
} DevdAndroidScreen;

/* uiautomator's XML as a screen; NULL with `error` when it is not that */
DevdAndroidScreen *devd_android_parse (const char *xml, GError **error);
void               devd_android_screen_free (DevdAndroidScreen *screen);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (DevdAndroidScreen, devd_android_screen_free)

/* the screen as an agent reads it: a line for each element, numbered from 1 */
char    *devd_android_describe (const DevdAndroidScreen *screen);
/* tapping it may send, order, pay, delete or call: only the user's tap, never an unattended session's */
gboolean devd_android_needs_tap (const DevdAndroidElement *element, gboolean typed);
/* the number of the element whose label or id is exactly `words` (case-folded); 0 when none does */
gint64   devd_android_numbered (const DevdAndroidScreen *screen, const char *words);

G_END_DECLS
