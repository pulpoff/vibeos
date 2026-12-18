/* vibeos.Car.Link on the session bus (car-bus.h). */
#include "car-bus.h"

static const char introspection[] =
    "<node>"
    "  <interface name='" CAR_BUS_INTERFACE "'>"
    "    <property name='State' type='s' access='read'/>"
    "    <property name='Monitor' type='s' access='read'/>"
    "    <property name='Driving' type='b' access='read'/>"
    "    <property name='Night' type='b' access='read'/>"
    "    <property name='RailWidth' type='i' access='read'/>"
    "    <property name='CarName' type='s' access='read'/>"
    "    <property name='Message' type='s' access='read'/>"
    "    <property name='Usb' type='b' access='read'/>"
    "    <property name='UsbAvailable' type='b' access='read'/>"
    "    <method name='GetLog'><arg name='text' type='s' direction='out'/></method>"
    "    <method name='SetUsb'><arg name='on' type='b' direction='in'/></method>"
    "    <method name='ShowNative'/>"
    "    <method name='Assistant'/>"
    "    <method name='SetRail'><arg name='width' type='i' direction='in'/></method>"
    "  </interface>"
    "</node>";

struct _CarBus {
    CarBusCallbacks cb;
    void *user;
    guint owner_id, object_id;
    GDBusConnection *bus;
    GDBusNodeInfo *info;
    char *state, *monitor, *car_name, *message;
    bool driving, night, usb, usb_available;
    int rail;
};

static GVariant *
get_property (GDBusConnection *bus, const char *sender, const char *path, const char *iface, const char *name,
              GError **error, gpointer data)
{
    CarBus *s = data;
    if (g_str_equal (name, "State"))
        return g_variant_new_string (s->state);
    if (g_str_equal (name, "Monitor"))
        return g_variant_new_string (s->monitor);
    if (g_str_equal (name, "Driving"))
        return g_variant_new_boolean (s->driving);
    if (g_str_equal (name, "Night"))
        return g_variant_new_boolean (s->night);
    if (g_str_equal (name, "RailWidth"))
        return g_variant_new_int32 (s->rail);
    if (g_str_equal (name, "CarName"))
        return g_variant_new_string (s->car_name);
    if (g_str_equal (name, "Message"))
        return g_variant_new_string (s->message);
    if (g_str_equal (name, "Usb"))
        return g_variant_new_boolean (s->usb);
    if (g_str_equal (name, "UsbAvailable"))
        return g_variant_new_boolean (s->usb_available);
    return NULL;
}

static void
changed (CarBus *s, const char *name, GVariant *value)
{
    if (!s->bus || !s->object_id) {
        g_variant_unref (g_variant_ref_sink (value));
        return;
    }
    GVariantBuilder props;
    g_variant_builder_init (&props, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add (&props, "{sv}", name, value);
    g_dbus_connection_emit_signal (s->bus, NULL, CAR_BUS_PATH, "org.freedesktop.DBus.Properties",
                                   "PropertiesChanged",
                                   g_variant_new ("(sa{sv}as)", CAR_BUS_INTERFACE, &props, NULL), NULL);
}

static void
method_call (GDBusConnection *bus, const char *sender, const char *path, const char *iface, const char *method,
             GVariant *params, GDBusMethodInvocation *invocation, gpointer data)
{
    CarBus *s = data;
    if (g_str_equal (method, "ShowNative")) {
        if (s->cb.show_native)
            s->cb.show_native (s->user);
    } else if (g_str_equal (method, "Assistant")) {
        if (s->cb.assistant)
            s->cb.assistant (s->user);
    } else if (g_str_equal (method, "GetLog")) {
        g_autofree char *text = s->cb.get_log ? s->cb.get_log (s->user) : NULL;
        g_dbus_method_invocation_return_value (invocation, g_variant_new ("(s)", text ? text : ""));
        return;
    } else if (g_str_equal (method, "SetUsb")) {
        gboolean on;
        g_variant_get (params, "(b)", &on);
        if (on && (!s->usb_available || !s->cb.set_usb || !s->cb.set_usb (s->user, true))) {
            g_dbus_method_invocation_return_error_literal (invocation, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                                                           "This phone cannot be connected to a car by USB yet");
            return;
        }
        if (!on && s->cb.set_usb)
            s->cb.set_usb (s->user, false);
    } else if (g_str_equal (method, "SetRail")) {
        int width;
        g_variant_get (params, "(i)", &width);
        width = CLAMP (width, 0, 4096);
        if (width != s->rail) {
            s->rail = width;
            changed (s, "RailWidth", g_variant_new_int32 (width));
        }
    }
    g_dbus_method_invocation_return_value (invocation, NULL);
}

static const GDBusInterfaceVTable vtable = { method_call, get_property, NULL };

static void
bus_acquired (GDBusConnection *bus, const char *name, gpointer data)
{
    CarBus *s = data;
    g_autoptr (GError) error = NULL;
    s->bus = g_object_ref (bus);
    s->object_id = g_dbus_connection_register_object (bus, CAR_BUS_PATH, s->info->interfaces[0], &vtable, s,
                                                      NULL, &error);
    if (!s->object_id)
        g_warning ("car: %s on the bus: %s", CAR_BUS_PATH, error->message);
}

CarBus *
car_bus_new (const CarBusCallbacks *callbacks, void *user)
{
    CarBus *s = g_new0 (CarBus, 1);
    if (callbacks)
        s->cb = *callbacks;
    s->user = user;
    s->state = g_strdup ("off");
    s->monitor = g_strdup ("");
    s->car_name = g_strdup ("");
    s->message = g_strdup ("");
    s->info = g_dbus_node_info_new_for_xml (introspection, NULL);
    s->owner_id = g_bus_own_name (G_BUS_TYPE_SESSION, CAR_BUS_NAME, G_BUS_NAME_OWNER_FLAGS_NONE, bus_acquired,
                                  NULL, NULL, s, NULL);
    return s;
}

void
car_bus_free (CarBus *s)
{
    if (!s)
        return;
    if (s->object_id)
        g_dbus_connection_unregister_object (s->bus, s->object_id);
    g_bus_unown_name (s->owner_id);
    g_clear_object (&s->bus);
    g_dbus_node_info_unref (s->info);
    g_free (s->state);
    g_free (s->monitor);
    g_free (s->car_name);
    g_free (s->message);
    g_free (s);
}

void
car_bus_set_state (CarBus *s, const char *state)
{
    if (g_strcmp0 (state, s->state) == 0)
        return;
    g_free (s->state);
    s->state = g_strdup (state);
    changed (s, "State", g_variant_new_string (state));
}

void
car_bus_set_monitor (CarBus *s, const char *connector)
{
    if (!connector)
        connector = "";
    if (g_strcmp0 (connector, s->monitor) == 0)
        return;
    g_free (s->monitor);
    s->monitor = g_strdup (connector);
    changed (s, "Monitor", g_variant_new_string (connector));
}

void
car_bus_set_driving (CarBus *s, bool driving, bool night)
{
    if (driving != s->driving) {
        s->driving = driving;
        changed (s, "Driving", g_variant_new_boolean (driving));
    }
    if (night != s->night) {
        s->night = night;
        changed (s, "Night", g_variant_new_boolean (night));
    }
}

static void
set_string (CarBus *s, char **field, const char *name, const char *value)
{
    if (!value)
        value = "";
    if (g_strcmp0 (*field, value) == 0)
        return;
    g_free (*field);
    *field = g_strdup (value);
    changed (s, name, g_variant_new_string (value));
}

void
car_bus_set_car_name (CarBus *s, const char *name)
{
    set_string (s, &s->car_name, "CarName", name);
}

void
car_bus_set_message (CarBus *s, const char *message)
{
    set_string (s, &s->message, "Message", message);
}

void
car_bus_set_usb (CarBus *s, bool on, bool available)
{
    if (s->usb_available != available) {
        s->usb_available = available;
        changed (s, "UsbAvailable", g_variant_new_boolean (available));
    }
    if (s->usb != on) {
        s->usb = on;
        changed (s, "Usb", g_variant_new_boolean (on));
    }
}
