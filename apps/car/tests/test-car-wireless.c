/* A wireless car's start (car-wireless.c) against mock BlueZ and NetworkManager on a private bus (GTestDBus), never
 * the desk's own: a paired car connects, its projection service is connected, the car's start request and Wi-Fi come
 * over the "RFCOMM" link (one end of a socket pair), the car's Wi-Fi is joined (a volatile connection, never the
 * default route) and the session's address handed on; at the end the car's Wi-Fi is left and the phone's own
 * activated again. Also: a car with a security mode the phone does not take, and a phone whose Wi-Fi was off. */
#include "car-log.h"
#include "car-pb.h"
#include "car-wireless.h"

#include <gio/gunixfdlist.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define DEVICE_PATH "/org/bluez/hci0/dev_00_11_22_33_44_55"
#define WIFI_PATH "/org/freedesktop/NetworkManager/Devices/3"
#define WIRED_PATH "/org/freedesktop/NetworkManager/Devices/1"
#define HOME_ACTIVE "/org/freedesktop/NetworkManager/ActiveConnection/1"
#define HOME_SETTINGS "/org/freedesktop/NetworkManager/Settings/1"
#define CAR_ACTIVE "/org/freedesktop/NetworkManager/ActiveConnection/9"
#define CAR_SETTINGS "/org/freedesktop/NetworkManager/Settings/9"

static const char mock_xml[] =
    "<node>"
    "<interface name='org.freedesktop.DBus.ObjectManager'>"
    "  <method name='GetManagedObjects'><arg type='a{oa{sa{sv}}}' direction='out'/></method>"
    "</interface>"
    "<interface name='org.bluez.ProfileManager1'>"
    "  <method name='RegisterProfile'><arg type='o' direction='in'/><arg type='s' direction='in'/>"
    "    <arg type='a{sv}' direction='in'/></method>"
    "  <method name='UnregisterProfile'><arg type='o' direction='in'/></method>"
    "</interface>"
    "<interface name='org.bluez.Device1'>"
    "  <method name='ConnectProfile'><arg type='s' direction='in'/></method>"
    "  <property name='Connected' type='b' access='read'/>"
    "  <property name='Paired' type='b' access='read'/>"
    "  <property name='UUIDs' type='as' access='read'/>"
    "</interface>"
    "<interface name='org.freedesktop.NetworkManager'>"
    "  <method name='GetDevices'><arg type='ao' direction='out'/></method>"
    "  <method name='AddAndActivateConnection2'><arg type='a{sa{sv}}' direction='in'/><arg type='o' direction='in'/>"
    "    <arg type='o' direction='in'/><arg type='a{sv}' direction='in'/><arg type='o' direction='out'/>"
    "    <arg type='o' direction='out'/><arg type='a{sv}' direction='out'/></method>"
    "  <method name='ActivateConnection'><arg type='o' direction='in'/><arg type='o' direction='in'/>"
    "    <arg type='o' direction='in'/><arg type='o' direction='out'/></method>"
    "  <method name='DeactivateConnection'><arg type='o' direction='in'/></method>"
    "</interface>"
    "<interface name='org.freedesktop.NetworkManager.Device'>"
    "  <property name='DeviceType' type='u' access='read'/>"
    "  <property name='ActiveConnection' type='o' access='read'/>"
    "</interface>"
    "<interface name='org.freedesktop.NetworkManager.Connection.Active'>"
    "  <property name='Connection' type='o' access='read'/>"
    "  <property name='State' type='u' access='read'/>"
    "</interface>"
    "</node>";

typedef struct {
    GTestDBus *dbus;
    GDBusConnection *mock, *phone;
    GDBusNodeInfo *node;
    guint names[2];
    GPtrArray *objects;

    /* the mock's state */
    bool connected;
    bool home_wifi;               /* the phone's own Wi-Fi was on */
    guint32 car_state;
    char *profile_owner, *profile_path, *profile_role;
    int car_fd;                   /* the car's end of the "RFCOMM" link */
    GByteArray *car_in;           /* read from it, not yet taken */
    GVariant *added;              /* AddAndActivateConnection2's settings */
    char *added_device, *persist;
    char *deactivated, *activated, *activated_device;

    /* what the phone did */
    CarLog *log;
    CarWireless *wireless;
    char *ready_host;
    guint16 ready_port;
    char *failed;
} Fixture;

/* ---- the mocks ---- */

static void
emit_changed (Fixture *f, const char *path, const char *iface, const char *name, GVariant *value)
{
    GVariantBuilder changed;
    g_variant_builder_init (&changed, G_VARIANT_TYPE ("a{sv}"));
    g_variant_builder_add (&changed, "{sv}", name, value);
    g_dbus_connection_emit_signal (f->mock, NULL, path, "org.freedesktop.DBus.Properties", "PropertiesChanged",
                                   g_variant_new ("(sa{sv}as)", iface, &changed, NULL), NULL);
}

static GVariant *
uuids (void)
{
    const char *list[] = { "0000111e-0000-1000-8000-00805f9b34fb", CAR_WIRELESS_UUID, NULL };
    return g_variant_new_strv (list, -1);
}

static GVariant *
get_property (GDBusConnection *bus, const char *sender, const char *path, const char *iface, const char *name,
              GError **error, gpointer data)
{
    Fixture *f = data;
    if (!strcmp (name, "Connected"))
        return g_variant_new_boolean (f->connected);
    if (!strcmp (name, "Paired"))
        return g_variant_new_boolean (TRUE);
    if (!strcmp (name, "UUIDs"))
        return uuids ();
    if (!strcmp (name, "DeviceType"))
        return g_variant_new_uint32 (!strcmp (path, WIFI_PATH) ? 2 : 1);
    if (!strcmp (name, "ActiveConnection"))
        return g_variant_new_object_path (!strcmp (path, WIFI_PATH) && f->home_wifi ? HOME_ACTIVE : "/");
    if (!strcmp (name, "Connection"))
        return g_variant_new_object_path (!strcmp (path, CAR_ACTIVE) ? CAR_SETTINGS : HOME_SETTINGS);
    if (!strcmp (name, "State"))
        return g_variant_new_uint32 (!strcmp (path, CAR_ACTIVE) ? f->car_state : 2);
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_PROPERTY, "%s", name);
    return NULL;
}

static gboolean
car_activated (gpointer data)
{
    Fixture *f = data;
    f->car_state = 2;
    emit_changed (f, CAR_ACTIVE, "org.freedesktop.NetworkManager.Connection.Active", "State",
                  g_variant_new_uint32 (2));
    return G_SOURCE_REMOVE;
}

static void
method_call (GDBusConnection *bus, const char *sender, const char *path, const char *iface, const char *method,
             GVariant *params, GDBusMethodInvocation *invocation, gpointer data)
{
    Fixture *f = data;
    if (!strcmp (method, "GetManagedObjects")) {
        GVariantBuilder objects, ifaces, props;
        g_variant_builder_init (&objects, G_VARIANT_TYPE ("a{oa{sa{sv}}}"));
        g_variant_builder_init (&props, G_VARIANT_TYPE ("a{sv}"));
        g_variant_builder_add (&props, "{sv}", "Connected", g_variant_new_boolean (f->connected));
        g_variant_builder_add (&props, "{sv}", "Paired", g_variant_new_boolean (TRUE));
        g_variant_builder_add (&props, "{sv}", "UUIDs", uuids ());
        g_variant_builder_init (&ifaces, G_VARIANT_TYPE ("a{sa{sv}}"));
        g_variant_builder_add (&ifaces, "{sa{sv}}", "org.bluez.Device1", &props);
        g_variant_builder_add (&objects, "{oa{sa{sv}}}", DEVICE_PATH, &ifaces);
        g_dbus_method_invocation_return_value (invocation, g_variant_new ("(a{oa{sa{sv}}})", &objects));
    } else if (!strcmp (method, "RegisterProfile")) {
        const char *object, *uuid;
        g_autoptr (GVariant) options = NULL;
        g_variant_get (params, "(&o&s@a{sv})", &object, &uuid, &options);
        g_assert_cmpstr (uuid, ==, CAR_WIRELESS_UUID);
        f->profile_owner = g_strdup (sender);
        f->profile_path = g_strdup (object);
        g_variant_lookup (options, "Role", "s", &f->profile_role);
        g_dbus_method_invocation_return_value (invocation, NULL);
    } else if (!strcmp (method, "UnregisterProfile")) {
        g_dbus_method_invocation_return_value (invocation, NULL);
    } else if (!strcmp (method, "ConnectProfile")) {
        const char *uuid;
        g_variant_get (params, "(&s)", &uuid);
        g_assert_cmpstr (uuid, ==, CAR_WIRELESS_UUID);
        g_assert_nonnull (f->profile_owner);
        int pair[2];
        g_assert_cmpint (socketpair (AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair), ==, 0);
        f->car_fd = pair[0];
        g_autoptr (GUnixFDList) fds = g_unix_fd_list_new_from_array (&pair[1], 1);
        GVariantBuilder props;
        g_variant_builder_init (&props, G_VARIANT_TYPE ("a{sv}"));
        g_dbus_connection_call_with_unix_fd_list (f->mock, f->profile_owner, f->profile_path, "org.bluez.Profile1",
                                                  "NewConnection",
                                                  g_variant_new ("(oha{sv})", DEVICE_PATH, 0, &props), NULL,
                                                  G_DBUS_CALL_FLAGS_NONE, -1, fds, NULL, NULL, NULL);
        g_dbus_method_invocation_return_value (invocation, NULL);
    } else if (!strcmp (method, "GetDevices")) {
        const char *devices[] = { WIRED_PATH, WIFI_PATH, NULL };
        g_dbus_method_invocation_return_value (invocation, g_variant_new ("(^ao)", devices));
    } else if (!strcmp (method, "AddAndActivateConnection2")) {
        const char *device;
        g_autoptr (GVariant) options = NULL;
        g_variant_get (params, "(@a{sa{sv}}&o&o@a{sv})", &f->added, &device, NULL, &options);
        f->added_device = g_strdup (device);
        g_variant_lookup (options, "persist", "s", &f->persist);
        f->car_state = 1;
        g_timeout_add (30, car_activated, f);
        g_dbus_method_invocation_return_value (invocation,
                                               g_variant_new ("(ooa{sv})", CAR_SETTINGS, CAR_ACTIVE, NULL));
    } else if (!strcmp (method, "ActivateConnection")) {
        const char *connection, *device;
        g_variant_get (params, "(&o&o&o)", &connection, &device, NULL);
        f->activated = g_strdup (connection);
        f->activated_device = g_strdup (device);
        g_dbus_method_invocation_return_value (invocation, g_variant_new ("(o)", HOME_ACTIVE));
    } else if (!strcmp (method, "DeactivateConnection")) {
        const char *active;
        g_variant_get (params, "(&o)", &active);
        f->deactivated = g_strdup (active);
        g_dbus_method_invocation_return_value (invocation, NULL);
    } else {
        g_dbus_method_invocation_return_error (invocation, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD, "%s", method);
    }
}

static const GDBusInterfaceVTable vtable = { method_call, get_property, NULL, { 0 } };

static void
export (Fixture *f, const char *path, const char *iface)
{
    GDBusInterfaceInfo *info = g_dbus_node_info_lookup_interface (f->node, iface);
    g_assert_nonnull (info);
    guint id = g_dbus_connection_register_object (f->mock, path, info, &vtable, f, NULL, NULL);
    g_assert_cmpuint (id, >, 0);
    g_ptr_array_add (f->objects, GUINT_TO_POINTER (id));
}

/* ---- the phone's callbacks ---- */

static void
on_ready (void *user, const char *host, guint16 port)
{
    Fixture *f = user;
    f->ready_host = g_strdup (host);
    f->ready_port = port;
}

static void
on_failed (void *user, const char *message)
{
    Fixture *f = user;
    f->failed = g_strdup (message);
}

static const CarWirelessCallbacks callbacks = { on_ready, on_failed };

/* ---- helpers ---- */

static bool
spin_until (bool (*done) (Fixture *f), Fixture *f)
{
    gint64 end = g_get_monotonic_time () + 5 * G_USEC_PER_SEC;
    while (!done (f) && g_get_monotonic_time () < end)
        g_main_context_iteration (NULL, FALSE), g_usleep (1000);
    return done (f);
}

static bool linked (Fixture *f) { return f->car_fd >= 0; }
static bool registered (Fixture *f) { return f->profile_owner != NULL; }
static bool ready_or_failed (Fixture *f) { return f->ready_host || f->failed; }
static bool home_back (Fixture *f) { return f->deactivated && (f->activated || !f->home_wifi); }

static void
car_send (Fixture *f, guint16 id, GByteArray *body)
{
    g_autoptr (GBytes) frame = car_wireless_frame (id, body);
    gsize n;
    const void *data = g_bytes_get_data (frame, &n);
    g_assert_cmpint (write (f->car_fd, data, n), ==, (gssize) n);
    g_byte_array_unref (body);
}

/* the next message from the phone: its id, its body in *body */
static guint16
car_read (Fixture *f, GByteArray **body)
{
    GByteArray *in = f->car_in;
    gint64 end = g_get_monotonic_time () + 5 * G_USEC_PER_SEC;
    guint8 buf[256];
    for (;;) {
        if (in->len >= 4) {
            guint len = (guint) in->data[0] << 8 | in->data[1];
            if (in->len >= 4 + len) {
                guint16 id = (guint16) (in->data[2] << 8 | in->data[3]);
                *body = g_byte_array_new ();
                g_byte_array_append (*body, in->data + 4, len);
                g_byte_array_remove_range (in, 0, 4 + len);
                return id;
            }
        }
        g_assert_cmpint (g_get_monotonic_time (), <, end);
        g_main_context_iteration (NULL, FALSE);
        gssize n = recv (f->car_fd, buf, sizeof buf, MSG_DONTWAIT);
        if (n > 0)
            g_byte_array_append (in, buf, (guint) n);
        else
            g_usleep (1000);
    }
}

static int64_t
field_int (GByteArray *body, uint32_t number)
{
    CarPbReader r;
    CarPbField field;
    car_pb_reader_init (&r, body->data, body->len);
    while (car_pb_next (&r, &field))
        if (field.number == number)
            return car_pb_field_int (&field);
    return G_MININT64;
}

static void
setup (Fixture *f, gconstpointer data)
{
    f->car_fd = -1;
    f->car_in = g_byte_array_new ();
    f->home_wifi = data == NULL;
    f->dbus = g_test_dbus_new (G_TEST_DBUS_NONE);
    g_test_dbus_up (f->dbus);
    const char *address = g_test_dbus_get_bus_address (f->dbus);
    GDBusConnectionFlags flags = G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
                                 G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION;
    f->mock = g_dbus_connection_new_for_address_sync (address, flags, NULL, NULL, NULL);
    f->phone = g_dbus_connection_new_for_address_sync (address, flags, NULL, NULL, NULL);
    g_assert_nonnull (f->mock);
    g_assert_nonnull (f->phone);
    f->node = g_dbus_node_info_new_for_xml (mock_xml, NULL);
    f->objects = g_ptr_array_new ();
    export (f, "/", "org.freedesktop.DBus.ObjectManager");
    export (f, "/org/bluez", "org.bluez.ProfileManager1");
    export (f, DEVICE_PATH, "org.bluez.Device1");
    export (f, "/org/freedesktop/NetworkManager", "org.freedesktop.NetworkManager");
    export (f, WIRED_PATH, "org.freedesktop.NetworkManager.Device");
    export (f, WIFI_PATH, "org.freedesktop.NetworkManager.Device");
    export (f, HOME_ACTIVE, "org.freedesktop.NetworkManager.Connection.Active");
    export (f, CAR_ACTIVE, "org.freedesktop.NetworkManager.Connection.Active");
    f->names[0] = g_bus_own_name_on_connection (f->mock, "org.bluez", G_BUS_NAME_OWNER_FLAGS_NONE, NULL, NULL,
                                                NULL, NULL);
    f->names[1] = g_bus_own_name_on_connection (f->mock, "org.freedesktop.NetworkManager",
                                                G_BUS_NAME_OWNER_FLAGS_NONE, NULL, NULL, NULL, NULL);
    f->log = car_log_new ();
    car_log_begin (f->log, "test");
    car_log_set_echo (f->log, g_getenv ("CAR_TEST_ECHO") != NULL);
    f->wireless = car_wireless_new (f->phone, f->log, &callbacks, f);
    g_assert_true (spin_until (registered, f));
    g_assert_cmpstr (f->profile_role, ==, "client");
    /* the car connects (hands-free up): the phone connects its projection service */
    f->connected = TRUE;
    emit_changed (f, DEVICE_PATH, "org.bluez.Device1", "Connected", g_variant_new_boolean (TRUE));
    g_assert_true (spin_until (linked, f));
}

static void
teardown (Fixture *f, gconstpointer data)
{
    car_wireless_free (f->wireless);
    for (int i = 0; i < 5; i++)
        g_main_context_iteration (NULL, FALSE);
    car_log_free (f->log);
    if (f->car_fd >= 0)
        close (f->car_fd);
    g_byte_array_unref (f->car_in);
    for (guint i = 0; i < f->objects->len; i++)
        g_dbus_connection_unregister_object (f->mock, GPOINTER_TO_UINT (f->objects->pdata[i]));
    g_ptr_array_unref (f->objects);
    g_bus_unown_name (f->names[0]);
    g_bus_unown_name (f->names[1]);
    g_dbus_node_info_unref (f->node);
    g_clear_pointer (&f->added, g_variant_unref);
    g_object_unref (f->phone);
    g_object_unref (f->mock);
    g_test_dbus_down (f->dbus);
    g_object_unref (f->dbus);
    g_free (f->profile_owner);
    g_free (f->profile_path);
    g_free (f->profile_role);
    g_free (f->added_device);
    g_free (f->persist);
    g_free (f->deactivated);
    g_free (f->activated);
    g_free (f->activated_device);
    g_free (f->ready_host);
    g_free (f->failed);
}

/* the car's start request and its Wi-Fi, as a car sends them */
static void
car_start (Fixture *f, int security)
{
    GByteArray *start = g_byte_array_new ();
    car_pb_put_string (start, 1, "192.168.50.1");
    car_pb_put_uint (start, 2, 5288);
    car_send (f, CAR_WIRELESS_START_REQUEST, start);
    GByteArray *body;
    g_assert_cmpuint (car_read (f, &body), ==, CAR_WIRELESS_INFO_REQUEST);
    g_assert_cmpuint (body->len, ==, 0);
    g_byte_array_unref (body);
    GByteArray *info = g_byte_array_new ();
    car_pb_put_string (info, 1, "CarAP-1234");
    car_pb_put_string (info, 2, "car-secret-key");
    car_pb_put_string (info, 3, "AA:BB:CC:DD:EE:0F");
    car_pb_put_uint (info, 4, (uint64_t) security);
    car_pb_put_uint (info, 5, 1);
    car_send (f, CAR_WIRELESS_INFO_RESPONSE, info);
}

static void
check_no_secrets (Fixture *f)
{
    g_autofree char *text = car_log_text (f->log);
    g_assert_null (strstr (text, "CarAP"));
    g_assert_null (strstr (text, "car-secret-key"));
    g_assert_null (strstr (text, "192.168"));
    g_assert_null (g_strstr_len (text, -1, "AA:BB"));
}

static void
test_drive (Fixture *f, gconstpointer data)
{
    car_start (f, CAR_WIRELESS_WPA2_PERSONAL);
    g_assert_true (spin_until (ready_or_failed, f));
    g_assert_null (f->failed);
    g_assert_cmpstr (f->ready_host, ==, "192.168.50.1");
    g_assert_cmpuint (f->ready_port, ==, 5288);
    g_assert_true (car_wireless_busy (f->wireless));

    /* the car's Wi-Fi: volatile, WPA-PSK, its SSID and BSSID, never the default route, on the Wi-Fi device */
    g_assert_cmpstr (f->added_device, ==, WIFI_PATH);
    g_assert_cmpstr (f->persist, ==, "volatile");
    g_autoptr (GVariant) wifi = g_variant_lookup_value (f->added, "802-11-wireless", NULL);
    g_autoptr (GVariant) ssid = g_variant_lookup_value (wifi, "ssid", G_VARIANT_TYPE_BYTESTRING);
    gsize n;
    const char *bytes = g_variant_get_fixed_array (ssid, &n, 1);
    g_assert_cmpmem (bytes, n, "CarAP-1234", 10);
    g_autoptr (GVariant) bssid = g_variant_lookup_value (wifi, "bssid", G_VARIANT_TYPE_BYTESTRING);
    const guint8 *mac = g_variant_get_fixed_array (bssid, &n, 1);
    const guint8 want[6] = { 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0x0f };
    g_assert_cmpmem (mac, n, want, 6);
    g_autoptr (GVariant) security = g_variant_lookup_value (f->added, "802-11-wireless-security", NULL);
    const char *s;
    g_assert_true (g_variant_lookup (security, "key-mgmt", "&s", &s));
    g_assert_cmpstr (s, ==, "wpa-psk");
    g_assert_true (g_variant_lookup (security, "psk", "&s", &s));
    g_assert_cmpstr (s, ==, "car-secret-key");
    g_autoptr (GVariant) connection = g_variant_lookup_value (f->added, "connection", NULL);
    gboolean autoconnect = TRUE;
    g_assert_true (g_variant_lookup (connection, "autoconnect", "b", &autoconnect));
    g_assert_false (autoconnect);
    for (int i = 0; i < 2; i++) {
        g_autoptr (GVariant) ip = g_variant_lookup_value (f->added, i ? "ipv6" : "ipv4", NULL);
        gboolean never = FALSE;
        g_assert_true (g_variant_lookup (ip, "never-default", "b", &never));
        g_assert_true (never);
    }

    /* the phone tells the car: started (7) and connected (6), both with status 0 */
    GByteArray *body;
    g_assert_cmpuint (car_read (f, &body), ==, CAR_WIRELESS_START_RESPONSE);
    g_assert_cmpint (field_int (body, 2), ==, 5288);
    g_assert_cmpint (field_int (body, 3), ==, 0);
    g_byte_array_unref (body);
    g_assert_cmpuint (car_read (f, &body), ==, CAR_WIRELESS_CONNECT_STATUS);
    g_assert_cmpint (field_int (body, 1), ==, 0);
    g_byte_array_unref (body);

    /* the drive ends: the car's Wi-Fi left, the phone's own back on the Wi-Fi device */
    car_wireless_finish (f->wireless);
    g_assert_true (spin_until (home_back, f));
    g_assert_cmpstr (f->deactivated, ==, CAR_ACTIVE);
    g_assert_cmpstr (f->activated, ==, HOME_SETTINGS);
    g_assert_cmpstr (f->activated_device, ==, WIFI_PATH);
    g_assert_false (car_wireless_busy (f->wireless));
    check_no_secrets (f);
}

static void
test_wifi_was_off (Fixture *f, gconstpointer data)
{
    car_start (f, CAR_WIRELESS_WPA2_WPA3_PERSONAL);
    g_assert_true (spin_until (ready_or_failed, f));
    g_assert_null (f->failed);
    car_wireless_finish (f->wireless);
    g_assert_true (spin_until (home_back, f));
    /* nothing to bring back */
    g_assert_null (f->activated);
}

static void
test_wpa_refused (Fixture *f, gconstpointer data)
{
    /* WPA-Personal (4): not taken, and no Wi-Fi joined */
    car_start (f, 4);
    g_assert_true (spin_until (ready_or_failed, f));
    g_assert_nonnull (f->failed);
    g_assert_null (f->ready_host);
    g_assert_null (f->added);
    g_assert_false (car_wireless_busy (f->wireless));
    check_no_secrets (f);
}

static void
test_frame (void)
{
    GByteArray *body = g_byte_array_new ();
    car_pb_put_uint (body, 2, 5288);
    g_autoptr (GBytes) frame = car_wireless_frame (CAR_WIRELESS_START_REQUEST, body);
    gsize n;
    const guint8 *d = g_bytes_get_data (frame, &n);
    const guint8 want[] = { 0, 3, 0, 1, 0x10, 0xa8, 0x29 };
    g_assert_cmpmem (d, n, want, sizeof want);
    g_byte_array_unref (body);
}

int
main (int argc, char **argv)
{
    g_test_init (&argc, &argv, NULL);
    g_test_add_func ("/wireless/frame", test_frame);
    g_autofree char *daemon = g_find_program_in_path ("dbus-daemon");
    if (daemon) {
        g_test_add ("/wireless/drive", Fixture, NULL, setup, test_drive, teardown);
        g_test_add ("/wireless/wifi-was-off", Fixture, GINT_TO_POINTER (1), setup, test_wifi_was_off, teardown);
        g_test_add ("/wireless/wpa-refused", Fixture, NULL, setup, test_wpa_refused, teardown);
    } else {
        g_printerr ("no dbus-daemon: the tests on a private bus are skipped\n");
    }
    return g_test_run ();
}
