/* The car home without Navi (home-software.c): Navi comes from Software (from 0.3.0), so the home's Navi may have
 * nothing to open. Not installed (the test's own data directories have no vibeos.Navi.desktop; one written there is);
 * its store id and search ("vibeos.Navi", "Navi"); and Software, a stand-in on a private bus (GTestDBus, never the
 * desk's own), asked for Navi's page with its "show-app" action, or, a Software without that action, opened as it is.
 * With no Software at all, nothing is shown and nothing crashes. */
#include "home/home-software.h"

#include <gio/gio.h>
#include <glib/gstdio.h>

static const char SOFTWARE_XML[] =
    "<node><interface name='org.freedesktop.Application'>"
    "<method name='Activate'><arg type='a{sv}' direction='in'/></method>"
    "<method name='ActivateAction'><arg type='s' direction='in'/><arg type='av' direction='in'/>"
    "<arg type='a{sv}' direction='in'/></method>"
    "</interface></node>";

typedef struct {
    gboolean knows_show_app;   /* a Software from before "show-app" refuses it */
    GPtrArray *calls;          /* "Activate", "ActivateAction show-app vibeos.Navi Navi" */
} Stand;

static void
stand_call (GDBusConnection *bus, const char *sender, const char *path, const char *iface, const char *method,
            GVariant *params, GDBusMethodInvocation *invocation, gpointer data)
{
    Stand *s = data;
    if (g_str_equal (method, "Activate")) {
        g_ptr_array_add (s->calls, g_strdup ("Activate"));
        g_dbus_method_invocation_return_value (invocation, NULL);
        return;
    }
    const char *action = NULL;
    g_autoptr (GVariant) args = NULL;
    g_variant_get (params, "(&s@ava{sv})", &action, &args, NULL);
    if (!s->knows_show_app) {
        g_ptr_array_add (s->calls, g_strdup_printf ("ActivateAction %s refused", action));
        g_dbus_method_invocation_return_dbus_error (invocation, "org.freedesktop.DBus.Error.InvalidArgs",
                                                    "No such action");
        return;
    }
    g_autoptr (GVariant) first = g_variant_n_children (args) ? g_variant_get_child_value (args, 0) : NULL;
    g_autoptr (GVariant) pair = first ? g_variant_get_variant (first) : NULL;
    const char *id = "", *search = "";
    if (pair && g_variant_is_of_type (pair, G_VARIANT_TYPE ("(ss)")))
        g_variant_get (pair, "(&s&s)", &id, &search);
    g_ptr_array_add (s->calls, g_strdup_printf ("ActivateAction %s %s %s", action, id, search));
    g_dbus_method_invocation_return_value (invocation, NULL);
}

typedef struct {
    gboolean finished, shown;
} Done;

static void
on_done (gboolean shown, gpointer data)
{
    Done *d = data;
    d->finished = TRUE;
    d->shown = shown;
}

/* home_software_show against the stand-in (or none): whether it said shown, and what the stand-in was asked */
static gboolean
show (GDBusConnection *bus, Stand *s)
{
    Done d = { 0 };
    home_software_show (bus, "vibeos.Navi.desktop", on_done, &d);
    while (!d.finished)
        g_main_context_iteration (NULL, TRUE);
    return d.shown;
}

static void
test_not_installed (void)
{
    /* installed: its desktop file where the phone's apps are (written before the first look: GIO reads the
     * directories once, then follows them from the main loop) */
    g_autofree char *dir = g_build_filename (g_get_user_data_dir (), "applications", NULL);
    g_autofree char *file = g_build_filename (dir, "vibeos.Car-test-app.desktop", NULL);
    g_assert_cmpint (g_mkdir_with_parents (dir, 0700), ==, 0);
    g_assert_true (g_file_set_contents (file, "[Desktop Entry]\nType=Application\nName=Test\nExec=true\n", -1, NULL));
    g_assert_true (home_app_installed ("vibeos.Car-test-app.desktop"));
    g_assert_false (home_app_installed ("vibeos.Navi.desktop"));

    g_autofree char *id = home_store_id ("vibeos.Navi.desktop");
    g_autofree char *search = home_store_search ("vibeos.Navi.desktop");
    g_assert_cmpstr (id, ==, "vibeos.Navi");
    g_assert_cmpstr (search, ==, "Navi");
}

static void
test_software (void)
{
    GTestDBus *dbus = g_test_dbus_new (G_TEST_DBUS_NONE);
    g_test_dbus_up (dbus);
    g_autoptr (GError) error = NULL;
    g_autoptr (GDBusConnection) bus = g_dbus_connection_new_for_address_sync (
        g_test_dbus_get_bus_address (dbus),
        G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION, NULL, NULL,
        &error);
    g_assert_no_error (error);

    /* no Software on the bus: not shown, no crash */
    Stand s = { TRUE, g_ptr_array_new_with_free_func (g_free) };
    g_assert_false (show (bus, &s));
    g_assert_cmpuint (s.calls->len, ==, 0);

    /* the stand-in Software, on its own connection as the real one is */
    g_autoptr (GDBusConnection) other = g_dbus_connection_new_for_address_sync (
        g_test_dbus_get_bus_address (dbus),
        G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION, NULL, NULL,
        &error);
    g_assert_no_error (error);
    g_autoptr (GDBusNodeInfo) node = g_dbus_node_info_new_for_xml (SOFTWARE_XML, &error);
    g_assert_no_error (error);
    GDBusInterfaceVTable vtable = { stand_call, NULL, NULL, { 0 } };
    guint reg = g_dbus_connection_register_object (other, "/vibeos/Software", node->interfaces[0], &vtable, &s, NULL,
                                                   &error);
    g_assert_no_error (error);
    g_autoptr (GVariant) owned = g_dbus_connection_call_sync (
        other, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "RequestName",
        g_variant_new ("(su)", "vibeos.Software", 4), G_VARIANT_TYPE ("(u)"), G_DBUS_CALL_FLAGS_NONE, -1, NULL, &error);
    g_assert_no_error (error);

    /* Software with "show-app": Navi's page, by its store id, with the search for a store without it */
    g_assert_true (show (bus, &s));
    g_assert_cmpuint (s.calls->len, ==, 1);
    g_assert_cmpstr (s.calls->pdata[0], ==, "ActivateAction show-app vibeos.Navi Navi");

    /* a Software from before "show-app": opened as it is */
    g_ptr_array_set_size (s.calls, 0);
    s.knows_show_app = FALSE;
    g_assert_true (show (bus, &s));
    g_assert_cmpuint (s.calls->len, ==, 2);
    g_assert_cmpstr (s.calls->pdata[0], ==, "ActivateAction show-app refused");
    g_assert_cmpstr (s.calls->pdata[1], ==, "Activate");

    /* no bus at all: not shown */
    g_assert_false (show (NULL, &s));

    g_dbus_connection_unregister_object (other, reg);
    g_ptr_array_unref (s.calls);
    g_dbus_connection_close_sync (other, NULL, NULL);
    g_dbus_connection_close_sync (bus, NULL, NULL);
    g_test_dbus_down (dbus);
    g_object_unref (dbus);
}

int
main (int argc, char **argv)
{
    g_test_init (&argc, &argv, G_TEST_OPTION_ISOLATE_DIRS, NULL);
    g_test_add_func ("/car-home/not-installed", test_not_installed);
    g_test_add_func ("/car-home/software", test_software);
    return g_test_run ();
}
