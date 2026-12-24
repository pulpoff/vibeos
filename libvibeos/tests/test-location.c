/* test-location: vibeos-location's Location switch (org.gnome.system.location enabled, in memory), whose refusals are
 * Location's, the shell's offer (vibeos.Shell AskLocation, a stand-in of the test's own on a D-Bus of its own) and the
 * switch followed for an app that waits for it. With "no-schema": no switch at all. */
#include "vibeos-location.h"

#include <glib/gstdio.h>

/* ---- a stand-in shell ---- */

static const char SHELL_XML[] =
  "<node><interface name='vibeos.Shell'>"
  " <method name='AskLocation'>"
  "  <arg type='s' direction='in'/><arg type='b' direction='in'/><arg type='b' direction='out'/>"
  " </method>"
  "</interface></node>";

static struct {
  GDBusConnection *bus;
  guint asks;
  char *app_id;
  gboolean user_action;
  gboolean turn_on;       /* the user's answer: Turn on (the switch on first) or Not now */
} shell;

static void
shell_call (GDBusConnection *conn, const char *sender, const char *path, const char *iface, const char *method,
            GVariant *params, GDBusMethodInvocation *call, gpointer data)
{
  shell.asks++;
  g_free (shell.app_id);
  g_variant_get (params, "(sb)", &shell.app_id, &shell.user_action);
  if (shell.turn_on) {
    g_autoptr (GSettings) location = g_settings_new ("org.gnome.system.location");
    g_settings_set_boolean (location, "enabled", TRUE);
  }
  g_dbus_method_invocation_return_value (call, g_variant_new ("(b)", shell.turn_on));
}

static const GDBusInterfaceVTable shell_vtable = { shell_call, NULL, NULL };

static void
spin (guint ms)
{
  gint64 end = g_get_monotonic_time () + ms * 1000;
  while (g_get_monotonic_time () < end)
    g_main_context_iteration (NULL, FALSE), g_usleep (2000);
}

/* ---- the switch and its refusals ---- */

static void
set_on (gboolean on)
{
  g_autoptr (GSettings) location = g_settings_new ("org.gnome.system.location");
  g_settings_set_boolean (location, "enabled", on);
  spin (20);
}

static void
test_switch (void)
{
  set_on (FALSE);
  g_assert_false (vibeos_location_enabled ());
  g_autoptr (GError) denied = g_error_new_literal (G_DBUS_ERROR, G_DBUS_ERROR_ACCESS_DENIED,
                                                   "Geolocation disabled for UID 1000");
  g_assert_true (vibeos_location_error_is_off (denied));
  /* the portal's NotAllowed, as GDBus hands a remote error it does not know */
  g_autoptr (GError) portal = g_dbus_error_new_for_dbus_error ("org.freedesktop.portal.Error.NotAllowed",
                                                               "Location services disabled");
  g_assert_true (vibeos_location_error_is_off (portal));
  g_autoptr (GError) other = g_error_new_literal (G_DBUS_ERROR, G_DBUS_ERROR_SERVICE_UNKNOWN, "no GeoClue");
  g_assert_false (vibeos_location_error_is_off (other));
  g_assert_false (vibeos_location_error_is_off (NULL));
  set_on (TRUE);
  g_assert_true (vibeos_location_enabled ());
  /* refused with Location on: the app's alone */
  g_assert_false (vibeos_location_error_is_off (denied));
  g_assert_false (vibeos_location_error_is_off (portal));
}

/* ---- the offer ---- */

typedef struct {
  gboolean done, on;
  GError *error;
} Answer;

static void
answered (GObject *src, GAsyncResult *res, gpointer data)
{
  Answer *a = data;
  a->on = vibeos_location_ask_finish (res, &a->error);
  a->done = TRUE;
}

static void
ask (const char *app_id, gboolean user_action, Answer *a)
{
  *a = (Answer) { 0 };
  vibeos_location_ask (app_id, user_action, NULL, answered, a);
  for (int i = 0; i < 500 && !a->done; i++)
    spin (10);
  g_assert_true (a->done);
}

static void
test_ask (void)
{
  Answer a;
  /* on already: TRUE, the shell not asked */
  set_on (TRUE);
  shell.asks = 0;
  ask ("vibeos.Navi", FALSE, &a);
  g_assert_true (a.on);
  g_assert_no_error (a.error);
  g_assert_cmpuint (shell.asks, ==, 0);

  /* no shell on the bus: FALSE, with the bus's error; for the user's tap, Settings' Location page instead (a stand-in
   * vibeos-settings on PATH, which writes its arguments down) */
  set_on (FALSE);
  g_autofree char *dir = g_dir_make_tmp ("test-location-XXXXXX", NULL);
  g_autofree char *script = g_build_filename (dir, "vibeos-settings", NULL);
  g_autofree char *out = g_build_filename (dir, "opened", NULL);
  g_autofree char *body = g_strdup_printf ("#!/bin/sh\necho \"$*\" > '%s'\n", out);
  g_assert_true (g_file_set_contents (script, body, -1, NULL));
  g_assert_cmpint (g_chmod (script, 0755), ==, 0);
  g_autofree char *path = g_strdup (g_getenv ("PATH"));
  g_setenv ("PATH", dir, TRUE);
  ask ("vibeos.Navi", FALSE, &a);
  g_assert_false (a.on);
  g_assert_nonnull (a.error);
  g_clear_error (&a.error);
  spin (300);
  g_assert_false (g_file_test (out, G_FILE_TEST_EXISTS));
  ask ("vibeos.Navi", TRUE, &a);
  g_assert_false (a.on);
  g_assert_nonnull (a.error);
  g_clear_error (&a.error);
  for (int i = 0; i < 100 && !g_file_test (out, G_FILE_TEST_EXISTS); i++)
    spin (20);
  g_autofree char *opened = NULL;
  g_assert_true (g_file_get_contents (out, &opened, NULL, NULL));
  g_assert_cmpstr (opened, ==, "--page location\n");
  g_setenv ("PATH", path, TRUE);
  g_unlink (out);
  g_unlink (script);
  g_rmdir (dir);

  /* the shell's answer */
  guint reg = g_dbus_connection_register_object (shell.bus, "/vibeos/Shell",
                                                 g_dbus_node_info_lookup_interface (
                                                   g_dbus_node_info_new_for_xml (SHELL_XML, NULL), "vibeos.Shell"),
                                                 &shell_vtable, NULL, NULL, NULL);
  guint owner = g_bus_own_name_on_connection (shell.bus, "vibeos.Shell", G_BUS_NAME_OWNER_FLAGS_NONE, NULL, NULL,
                                              NULL, NULL);
  spin (200);
  shell.turn_on = FALSE;
  ask ("vibeos.Navi", TRUE, &a);
  g_assert_no_error (a.error);
  g_assert_false (a.on);
  g_assert_cmpuint (shell.asks, ==, 1);
  g_assert_cmpstr (shell.app_id, ==, "vibeos.Navi");
  g_assert_true (shell.user_action);
  shell.turn_on = TRUE;
  ask ("vibeos.Weather", FALSE, &a);
  g_assert_no_error (a.error);
  g_assert_true (a.on);
  g_assert_cmpstr (shell.app_id, ==, "vibeos.Weather");
  g_assert_false (shell.user_action);
  spin (20);
  g_assert_true (vibeos_location_enabled ());
  g_bus_unown_name (owner);
  g_dbus_connection_unregister_object (shell.bus, reg);
  set_on (FALSE);
}

/* ---- the switch followed ---- */

static guint ons;
static gint64 last_on;

static void
on_cb (gpointer data)
{
  ons++;
  last_on = g_get_monotonic_time ();
}

static void
test_watch (void)
{
  set_on (FALSE);
  ons = 0;
  g_autoptr (VibeosLocationWatch) watch = vibeos_location_watch_new (on_cb, NULL);
  /* off: a refusal stands */
  g_assert_false (vibeos_location_watch_refused (watch));
  gint64 t0 = g_get_monotonic_time ();
  set_on (TRUE);
  spin (VIBEOS_LOCATION_SETTLE_MS / 2);
  g_assert_cmpuint (ons, ==, 0);  /* not before GeoClue has heard */
  spin (VIBEOS_LOCATION_SETTLE_MS);
  g_assert_cmpuint (ons, ==, 1);
  g_assert_cmpint (last_on - t0, >=, VIBEOS_LOCATION_SETTLE_MS * 1000);
  /* refused moments after: once more, a second later; then the refusal stands */
  g_assert_true (vibeos_location_watch_refused (watch));
  spin (600);
  g_assert_cmpuint (ons, ==, 1);
  spin (700);
  g_assert_cmpuint (ons, ==, 2);
  g_assert_false (vibeos_location_watch_refused (watch));
  spin (1300);
  g_assert_cmpuint (ons, ==, 2);
  /* off again, and on: the same once more */
  set_on (FALSE);
  set_on (TRUE);
  spin (VIBEOS_LOCATION_SETTLE_MS + 200);
  g_assert_cmpuint (ons, ==, 3);
  g_assert_true (vibeos_location_watch_refused (watch));
  /* off before it settled: nothing */
  set_on (FALSE);
  spin (1300);
  g_assert_cmpuint (ons, ==, 3);
  set_on (TRUE);
  set_on (FALSE);
  spin (VIBEOS_LOCATION_SETTLE_MS + 200);
  g_assert_cmpuint (ons, ==, 3);
}

/* ---- no switch ---- */

static void
test_no_schema (void)
{
  g_assert_true (vibeos_location_enabled ());
  g_autoptr (GError) denied = g_error_new_literal (G_DBUS_ERROR, G_DBUS_ERROR_ACCESS_DENIED, "refused");
  g_assert_false (vibeos_location_error_is_off (denied));
  ons = 0;
  g_autoptr (VibeosLocationWatch) watch = vibeos_location_watch_new (on_cb, NULL);
  g_assert_false (vibeos_location_watch_refused (watch));
  Answer a;
  ask ("vibeos.Navi", FALSE, &a);
  g_assert_true (a.on);
  spin (100);
  g_assert_cmpuint (ons, ==, 0);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_setenv ("GSETTINGS_BACKEND", "memory", TRUE);
  if (argc > 1 && g_str_equal (argv[1], "no-schema")) {
    g_test_add_func ("/location/no-schema", test_no_schema);
    return g_test_run ();
  }
  g_autoptr (GTestDBus) dbus = g_test_dbus_new (G_TEST_DBUS_NONE);
  g_test_dbus_up (dbus);
  shell.bus = g_dbus_connection_new_for_address_sync (g_test_dbus_get_bus_address (dbus),
                                                      G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
                                                      G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
                                                      NULL, NULL, NULL);
  g_assert_nonnull (shell.bus);
  g_test_add_func ("/location/switch", test_switch);
  g_test_add_func ("/location/ask", test_ask);
  g_test_add_func ("/location/watch", test_watch);
  int rc = g_test_run ();
  g_dbus_connection_close_sync (shell.bus, NULL, NULL);
  g_clear_object (&shell.bus);
  g_test_dbus_down (dbus);
  return rc;
}
