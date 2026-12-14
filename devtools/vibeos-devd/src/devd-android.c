#include "devd-android.h"

#include "devd-android-screen.h"

#include <gio/gdesktopappinfo.h>
#include <gio/gunixsocketaddress.h>
#include <string.h>

#define HELPER_SOCKET "/run/vibeos-android-apps/helper.sock"
#define HELPER_TIMEOUT_S 40
#define ANSWER_MAX (256 * 1024)
#define OPEN_WAIT_S 40
#define SETTLE_MS   900
#define TEXT_MAX    1000

/* the screen the last call read, which "button" is about */
static DevdAndroidScreen *last;

gboolean
devd_android_available (void)
{
  return g_file_test (HELPER_SOCKET, G_FILE_TEST_EXISTS);
}

static char *
ask (const char *request, GError **error)
{
  g_autoptr (GSocketClient) client = g_socket_client_new ();
  g_autoptr (GSocketAddress) address = g_unix_socket_address_new (HELPER_SOCKET);
  g_autoptr (GSocketConnection) connection = NULL;
  g_autoptr (GString) answer = g_string_new (NULL);
  g_autofree char *line = g_strconcat (request, "\n", NULL);
  char buffer[16384];
  GInputStream *in;

  g_socket_client_set_timeout (client, HELPER_TIMEOUT_S);
  connection = g_socket_client_connect (client, G_SOCKET_CONNECTABLE (address), NULL, NULL);
  if (!connection
      || !g_output_stream_write_all (g_io_stream_get_output_stream (G_IO_STREAM (connection)), line, strlen (line),
                                     NULL, NULL, NULL))
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                           "Android apps cannot be reached: they may not be set up on this phone");
      return NULL;
    }
  in = g_io_stream_get_input_stream (G_IO_STREAM (connection));
  while (answer->len < ANSWER_MAX)
    {
      gssize n = g_input_stream_read (in, buffer, sizeof buffer, NULL, NULL);

      if (n <= 0)
        break;
      g_string_append_len (answer, buffer, n);
      if (memchr (buffer, '\n', n))
        break;
    }
  g_strchomp (answer->str);
  if (!strcmp (answer->str, "ok") || g_str_has_prefix (answer->str, "ok "))
    return g_strdup (answer->str[2] ? answer->str + 3 : "");
  if (!strcmp (answer->str, "error unknown request"))
    g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                         "the phone's Android apps package is too old for this");
  else if (g_str_has_prefix (answer->str, "error "))
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Android: %s", answer->str + 6);
  else
    g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Android did not answer");
  return NULL;
}

static gboolean
tell (const char *request, GError **error)
{
  g_autofree char *answer = ask (request, error);

  return answer != NULL;
}

static void
wait_ms (guint ms)
{
  g_usleep (ms * 1000);
}

static DevdAndroidScreen *
read_screen (GError **error)
{
  g_autofree char *encoded = ask ("ui-screen", error);
  g_autofree guchar *bytes = NULL;
  g_autofree char *xml = NULL, *valid = NULL;
  DevdAndroidScreen *screen;
  gsize n = 0;

  if (!encoded)
    return NULL;
  bytes = g_base64_decode (encoded, &n);
  xml = g_strndup ((char *) bytes, n);
  valid = g_utf8_make_valid (xml, -1);
  screen = devd_android_parse (valid, NULL);
  if (!screen)
    g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED, "the screen cannot be read now");
  return screen;
}

/* Waydroid writes each Android app's entry as waydroid.PACKAGE.desktop */
static char *
package_of (GAppInfo *info)
{
  const char *id = g_app_info_get_id (info);

  if (!id || !g_str_has_prefix (id, "waydroid.") || !g_str_has_suffix (id, ".desktop")
      || strlen (id) <= strlen ("waydroid..desktop"))
    return NULL;
  return g_strndup (id + strlen ("waydroid."), strlen (id) - strlen ("waydroid..desktop"));
}

static GAppInfo *
find_android_app (const char *name)
{
  GList *all = g_app_info_get_all ();
  g_autofree char *want = name ? g_utf8_casefold (name, -1) : NULL;
  GAppInfo *found = NULL;
  int best = 0;

  for (GList *l = all; l; l = l->next)
    {
      GAppInfo *info = l->data;
      g_autofree char *package = package_of (info);
      g_autofree char *display = NULL;
      int score;

      if (!package || strstr (package, ".inputmethod."))
        continue;
      if (!want || !*want)
        continue;
      display = g_utf8_casefold (g_app_info_get_display_name (info), -1);
      score = !strcmp (display, want) ? 4 : strstr (display, want) ? 2 : 0;
      if (score && g_app_info_should_show (info))
        score++;
      if (score > best)
        best = score, found = info;
    }
  if (found)
    g_object_ref (found);
  g_list_free_full (all, g_object_unref);
  return found;
}

GVariant *
devd_android_list (GError **error)
{
  GList *all = g_app_info_get_all ();
  GVariantBuilder b;

  if (!devd_android_available ())
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                           "Android apps are not set up on this phone (vibeos-android-apps)");
      return NULL;
    }
  g_variant_builder_init (&b, G_VARIANT_TYPE ("a(ss)"));
  for (GList *l = all; l; l = l->next)
    {
      GAppInfo *info = l->data;
      g_autofree char *package = package_of (info);

      if (!package || strstr (package, ".inputmethod.") || !g_app_info_should_show (info))
        continue;
      g_variant_builder_add (&b, "(ss)", package, g_app_info_get_display_name (info));
    }
  g_list_free_full (all, g_object_unref);
  return g_variant_new ("(a(ss))", &b);
}

/* brings `id` (a .desktop id) to the front, as the shell's launcher does, so the user sees it there too */
static gboolean
launch_app (const char *id)
{
  g_autoptr (GDBusConnection) bus = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, NULL);
  g_autoptr (GVariant) reply = NULL;

  if (bus)
    reply = g_dbus_connection_call_sync (bus, "vibeos.Shell", "/vibeos/Shell", "vibeos.Shell", "Launch",
                                         g_variant_new ("(s(dddd)s)", id, 0.0, 0.0, 0.0, 0.0, ""), NULL,
                                         G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL);
  if (reply)
    return TRUE;
  {
    g_autoptr (GDesktopAppInfo) info = g_desktop_app_info_new (id);

    return info && g_app_info_launch (G_APP_INFO (info), NULL, NULL, NULL);
  }
}

static char *
tap_request (int x, int y)
{
  return g_strdup_printf ("ui-tap %d %d", x, y);
}

static char *
screen_text (DevdAndroidScreen *screen, const char *prefix)
{
  g_autofree char *text = devd_android_describe (screen);
  g_autofree char *name = NULL;
  GAppInfo *app;

  if ((app = find_android_app (screen->package)))
    name = g_strdup (g_app_info_get_display_name (app)), g_object_unref (app);
  else
    name = g_strdup (screen->package);
  g_clear_pointer (&last, devd_android_screen_free);
  last = screen;
  return g_strdup_printf ("%s%s:\n%s", prefix ? prefix : "", name, text);
}

char *
devd_android_open (const char *app, GError **error)
{
  g_autoptr (GAppInfo) info = find_android_app (app);
  g_autofree char *package = NULL;
  DevdAndroidScreen *screen = NULL;
  gint64 until;

  if (!devd_android_available ())
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                           "Android apps are not set up on this phone (vibeos-android-apps)");
      return NULL;
    }
  if (!info)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "there is no Android app called \"%s\"",
                  app ? app : "");
      return NULL;
    }
  package = package_of (G_APP_INFO (info));
  if (!launch_app (g_app_info_get_id (G_APP_INFO (info))))
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s could not be started",
                  g_app_info_get_display_name (G_APP_INFO (info)));
      return NULL;
    }
  until = g_get_monotonic_time () + OPEN_WAIT_S * G_TIME_SPAN_SECOND;
  while (g_get_monotonic_time () < until)
    {
      wait_ms (1500);
      g_clear_pointer (&screen, devd_android_screen_free);
      screen = read_screen (NULL);
      if (screen && !strcmp (screen->package, package))
        break;
    }
  if (!screen)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Android is still starting, or cannot be read yet");
      return NULL;
    }
  /* it may not have come to the front in time: say so plainly rather than silently describing whatever is, which
   * could otherwise read as success */
  return screen_text (screen, strcmp (screen->package, package)
                               ? "(this app did not come to the front in time; what is in front now is) "
                               : NULL);
}

char *
devd_android_screen (GError **error)
{
  DevdAndroidScreen *screen = read_screen (error);

  return screen ? screen_text (screen, NULL) : NULL;
}

/* the element "button" names in `last`: a number, or its exact label/id (case-folded) */
static const DevdAndroidElement *
resolve (const char *button, GError **error)
{
  gint64 n = 0;
  char *end = NULL;

  if (!last)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                           "no screen has been read yet: call Open or Screen first");
      return NULL;
    }
  if (button)
    n = g_ascii_strtoll (button, &end, 10);
  if (!button || !end || *end || n < 1)
    n = devd_android_numbered (last, button ? button : "");
  if (n < 1 || n > (gint64) last->elements->len)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "nothing on the screen is numbered or says \"%s\"",
                  button ? button : "");
      return NULL;
    }
  return g_ptr_array_index (last->elements, n - 1);
}

char *
devd_android_tap (const char *button, GError **error)
{
  const DevdAndroidElement *e = resolve (button, error);
  g_autofree char *request = NULL;
  g_autofree char *label = NULL;
  DevdAndroidScreen *screen;

  if (!e)
    return NULL;
  if (devd_android_needs_tap (e, FALSE))
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                  "\"%s\" looks like it sends, pays, deletes, calls or confirms something: only the user taps "
                  "that, in the Android app itself. Tell them what it is and where it is.",
                  *e->label ? e->label : e->id);
      return NULL;
    }
  label = g_strdup (*e->label ? e->label : e->id);
  request = tap_request (e->x, e->y);
  if (!tell (request, error))
    return NULL;
  wait_ms (SETTLE_MS);
  if (!(screen = read_screen (error)))
    return NULL;
  return screen_text (screen, NULL);
}

char *
devd_android_type (const char *button, const char *text, gboolean enter, GError **error)
{
  const DevdAndroidElement *e = resolve (button, error);
  g_autofree char *line = NULL, *encoded = NULL, *tap = NULL, *request = NULL;
  DevdAndroidScreen *screen;

  if (!e)
    return NULL;
  if (!text || g_utf8_strlen (text, -1) > TEXT_MAX)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "text is missing, or too long");
      return NULL;
    }
  if (e->kind != DEVD_ANDROID_FIELD)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                           "that is not a text field, so nothing can be typed there");
      return NULL;
    }
  if (e->password)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                           "passwords and codes are for the user to type, not an agent session");
      return NULL;
    }
  line = g_strdelimit (g_strdup (text), "\r\n\t", ' ');
  encoded = g_base64_encode ((const guchar *) line, strlen (line));
  tap = tap_request (e->x, e->y);
  request = g_strconcat ("ui-text ", encoded, enter ? " submit" : "", NULL);
  if (!tell (tap, error))
    return NULL;
  wait_ms (SETTLE_MS);
  if (!tell (request, error))
    return NULL;
  wait_ms (SETTLE_MS);
  if (!(screen = read_screen (error)))
    return NULL;
  return screen_text (screen, NULL);
}

char *
devd_android_scroll (const char *direction, GError **error)
{
  gboolean up = !g_strcmp0 (direction, "up");
  g_autofree char *request = NULL;
  DevdAndroidScreen *screen;
  int width = 0, height = 0;

  if (last)
    width = last->width, height = last->height;
  if (!width || !height)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                           "no screen has been read yet: call Open or Screen first");
      return NULL;
    }
  request = g_strdup_printf ("ui-swipe %d %d %d %d", width / 2, height * (up ? 35 : 70) / 100, width / 2,
                             height * (up ? 70 : 35) / 100);
  if (!tell (request, error))
    return NULL;
  wait_ms (SETTLE_MS);
  if (!(screen = read_screen (error)))
    return NULL;
  return screen_text (screen, NULL);
}

char *
devd_android_back (GError **error)
{
  DevdAndroidScreen *screen;

  if (!tell ("ui-back", error))
    return NULL;
  wait_ms (SETTLE_MS);
  if (!(screen = read_screen (error)))
    return NULL;
  return screen_text (screen, NULL);
}
