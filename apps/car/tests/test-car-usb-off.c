/* "Connect to car by USB" while it is not offered (meson's usb option off): the car service (vibeos-car --service,
 * argv[1]) on a private bus (GTestDBus), never the desk's own, with a stand-in for the USB helper in CAR_USBD_COMMAND
 * that leaves a mark if it is ever started. The service says USB is unavailable and off, refuses SetUsb (true), and
 * the stand-in never runs; turning it off is still answered. */
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <signal.h>

#define LINK_NAME "vibeos.Car.Link"
#define LINK_PATH "/vibeos/Car"
#define LINK_IFACE "vibeos.Car"

static const char *service;

static gboolean
link_owned (GDBusConnection *bus)
{
    g_autoptr (GVariant) ret = g_dbus_connection_call_sync (bus, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                                             "org.freedesktop.DBus", "NameHasOwner",
                                                             g_variant_new ("(s)", LINK_NAME), G_VARIANT_TYPE ("(b)"),
                                                             G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL);
    gboolean owned = FALSE;
    if (ret)
        g_variant_get (ret, "(b)", &owned);
    return owned;
}

static gboolean
property (GDBusConnection *bus, const char *name)
{
    g_autoptr (GError) error = NULL;
    g_autoptr (GVariant) ret = g_dbus_connection_call_sync (bus, LINK_NAME, LINK_PATH, "org.freedesktop.DBus.Properties",
                                                             "Get", g_variant_new ("(ss)", LINK_IFACE, name),
                                                             G_VARIANT_TYPE ("(v)"), G_DBUS_CALL_FLAGS_NONE, -1, NULL,
                                                             &error);
    g_assert_no_error (error);
    g_autoptr (GVariant) value = NULL;
    g_variant_get (ret, "(v)", &value);
    return g_variant_get_boolean (value);
}

static void
pump (guint ms)
{
    gint64 end = g_get_monotonic_time () + ms * 1000;
    while (g_get_monotonic_time () < end) {
        g_main_context_iteration (NULL, FALSE);
        g_usleep (10000);
    }
}

static void
test_usb_off (void)
{
    g_autoptr (GError) error = NULL;
    g_autofree char *dir = g_dir_make_tmp ("car-usb-off-XXXXXX", &error);
    g_assert_no_error (error);
    g_autofree char *mark = g_build_filename (dir, "helper-started", NULL);
    g_autofree char *quoted = g_shell_quote (mark);
    g_autofree char *stand_in = g_strdup_printf ("touch %s", quoted);

    GTestDBus *dbus = g_test_dbus_new (G_TEST_DBUS_NONE);
    g_test_dbus_up (dbus);
    g_autoptr (GDBusConnection) bus =
        g_dbus_connection_new_for_address_sync (g_test_dbus_get_bus_address (dbus),
                                                G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
                                                    G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
                                                NULL, NULL, &error);
    g_assert_no_error (error);

    /* the service: no wireless cars (no system bus wanted), its certificate in the test's folder */
    g_autoptr (GSubprocessLauncher) launcher = g_subprocess_launcher_new (G_SUBPROCESS_FLAGS_NONE);
    g_subprocess_launcher_setenv (launcher, "DBUS_SESSION_BUS_ADDRESS", g_test_dbus_get_bus_address (dbus), TRUE);
    g_subprocess_launcher_setenv (launcher, "XDG_DATA_HOME", dir, TRUE);
    g_subprocess_launcher_setenv (launcher, "CAR_USBD_COMMAND", stand_in, TRUE);
    g_autoptr (GSubprocess) car =
        g_subprocess_launcher_spawn (launcher, &error, service, "--service", "--no-wireless", NULL);
    g_assert_no_error (error);

    /* its certificate is made first, which takes a while under an emulator */
    gint64 end = g_get_monotonic_time () + 150 * G_USEC_PER_SEC;
    while (!link_owned (bus) && g_get_monotonic_time () < end)
        pump (100);
    g_assert_true (link_owned (bus));

    g_assert_false (property (bus, "UsbAvailable"));
    g_assert_false (property (bus, "Usb"));

    /* turned on by a call of anyone's: refused */
    g_autoptr (GVariant) ret = g_dbus_connection_call_sync (bus, LINK_NAME, LINK_PATH, LINK_IFACE, "SetUsb",
                                                             g_variant_new ("(b)", TRUE), NULL,
                                                             G_DBUS_CALL_FLAGS_NONE, -1, NULL, &error);
    g_assert_null (ret);
    g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
    g_clear_error (&error);
    pump (500);
    g_assert_false (property (bus, "Usb"));
    g_assert_false (property (bus, "UsbAvailable"));
    g_assert_false (g_file_test (mark, G_FILE_TEST_EXISTS));

    /* off: answered, and nothing started either */
    g_autoptr (GVariant) off = g_dbus_connection_call_sync (bus, LINK_NAME, LINK_PATH, LINK_IFACE, "SetUsb",
                                                             g_variant_new ("(b)", FALSE), NULL,
                                                             G_DBUS_CALL_FLAGS_NONE, -1, NULL, &error);
    g_assert_no_error (error);
    g_assert_false (g_file_test (mark, G_FILE_TEST_EXISTS));

    g_subprocess_send_signal (car, SIGTERM);
    g_subprocess_wait (car, NULL, NULL);
    g_dbus_connection_close_sync (bus, NULL, NULL);
    g_test_dbus_down (dbus);
    g_object_unref (dbus);

    /* the test's folder: the certificate and nothing else of ours */
    g_autofree char *identity = g_build_filename (dir, "vibeos-car", NULL);
    g_autoptr (GDir) d = g_dir_open (identity, 0, NULL);
    for (const char *name; d && (name = g_dir_read_name (d));) {
        g_autofree char *path = g_build_filename (identity, name, NULL);
        g_unlink (path);
    }
    g_rmdir (identity);
    g_unlink (mark);
    g_rmdir (dir);
}

int
main (int argc, char **argv)
{
    g_test_init (&argc, &argv, NULL);
    if (argc < 2) {
        g_printerr ("usage: test-car-usb-off PATH-OF-VIBEOS-CAR\n");
        return 2;
    }
    service = argv[1];
    g_test_add_func ("/usb/off", test_usb_off);
    return g_test_run ();
}
