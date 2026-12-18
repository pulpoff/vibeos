/* A wireless car's start: Bluetooth (BlueZ), the car's Wi-Fi (NetworkManager) and the TCP address (car-wireless.h) */
#include "car-wireless.h"

#include "car-pb.h"

#include <glib/gi18n.h>

#include <gio/gunixfdlist.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define BLUEZ "org.bluez"
#define BLUEZ_DEVICE "org.bluez.Device1"
#define PROFILE_PATH "/vibeos/Car/wireless"
#define NM "org.freedesktop.NetworkManager"
#define NM_PATH "/org/freedesktop/NetworkManager"
#define NM_DEVICE "org.freedesktop.NetworkManager.Device"
#define NM_ACTIVE "org.freedesktop.NetworkManager.Connection.Active"
#define NM_DEVICE_TYPE_WIFI 2
#define NM_ACTIVE_ACTIVATED 2
#define NM_ACTIVE_DEACTIVATED 4
/* how long the car's Wi-Fi may take to join */
#define JOIN_TIMEOUT_S 40
/* a message's protobuf at most: the info response is the largest, some 200 bytes */
#define MAX_MESSAGE 4096

static const char profile_xml[] =
    "<node><interface name='org.bluez.Profile1'>"
    "<method name='Release'/>"
    "<method name='NewConnection'><arg type='o' direction='in'/><arg type='h' direction='in'/>"
    "<arg type='a{sv}' direction='in'/></method>"
    "<method name='RequestDisconnection'><arg type='o' direction='in'/></method>"
    "</interface></node>";

typedef enum {
    STEP_NONE,                     /* no car link */
    STEP_START,                    /* linked: the car's start request awaited */
    STEP_INFO,                     /* the info request sent: its answer awaited */
    STEP_JOINING,                  /* the car's Wi-Fi being joined */
    STEP_UP,                       /* joined: the session runs */
} Step;

struct _CarWireless {
    GDBusConnection *bus;
    CarLog *log;
    CarWirelessCallbacks cb;
    void *user;
    GCancellable *cancel;          /* every call's; cancelled at the end */

    guint bluez_watch;
    guint profile_object;
    bool registered;
    guint added_sub, props_sub;
    GHashTable *asked;             /* the device paths asked to connect the profile in their present connection */

    /* the car's link */
    Step step;
    char *device;
    GIOStream *link;
    GCancellable *link_cancel;
    GByteArray *in;
    guint8 buffer[1024];

    /* the car's Wi-Fi */
    char *host;
    guint16 port;
    char *ssid, *key;
    guint8 bssid[6];
    bool has_bssid;
    char *wifi_device;             /* NetworkManager's Wi-Fi device */
    char *previous;                /* the phone's own Wi-Fi connection (its settings path), active before; or NULL */
    char *car_active;              /* the car's Wi-Fi's active connection */
    guint active_sub;
    guint join_timeout;
};

static void link_close (CarWireless *w);
static void wifi_leave (CarWireless *w);

/* ---- the messages ---- */

GBytes *
car_wireless_frame (guint16 id, const GByteArray *protobuf)
{
    guint len = protobuf ? protobuf->len : 0;
    GByteArray *out = g_byte_array_sized_new (len + 4);
    guint8 head[4] = { (guint8) (len >> 8), (guint8) len, (guint8) (id >> 8), (guint8) id };
    g_byte_array_append (out, head, 4);
    if (len)
        g_byte_array_append (out, protobuf->data, len);
    return g_byte_array_free_to_bytes (out);
}

static void
send_message (CarWireless *w, guint16 id, GByteArray *protobuf)
{
    g_autoptr (GBytes) frame = car_wireless_frame (id, protobuf);
    g_autoptr (GError) error = NULL;
    if (protobuf)
        g_byte_array_unref (protobuf);
    if (!w->link)
        return;
    gsize n;
    const void *data = g_bytes_get_data (frame, &n);
    if (!g_output_stream_write_all (g_io_stream_get_output_stream (w->link), data, n, NULL, w->link_cancel, &error))
        car_log_add (w->log, "wireless: could not send message %u: %s", id, error->message);
}

/* phone -> car 6, and 7 with the address it goes to */
static void
send_status (CarWireless *w, int status)
{
    GByteArray *start = g_byte_array_new ();
    car_pb_put_string (start, 1, w->host ? w->host : "");
    car_pb_put_uint (start, 2, w->port);
    car_pb_put_int (start, 3, status);
    send_message (w, CAR_WIRELESS_START_RESPONSE, start);
    GByteArray *connected = g_byte_array_new ();
    car_pb_put_int (connected, 1, status);
    send_message (w, CAR_WIRELESS_CONNECT_STATUS, connected);
}

static void
fail (CarWireless *w, const char *log_text, const char *user_text)
{
    car_log_add (w->log, "wireless: %s", log_text);
    if (w->step == STEP_JOINING)
        send_status (w, -1);
    wifi_leave (w);
    link_close (w);
    if (w->cb.failed)
        w->cb.failed (w->user, user_text);
}

/* ---- the car's Wi-Fi (NetworkManager) ---- */

static void
on_joined (CarWireless *w)
{
    g_clear_handle_id (&w->join_timeout, g_source_remove);
    w->step = STEP_UP;
    car_log_add (w->log, "wireless: the car's Wi-Fi joined: the session over TCP, port %u", w->port);
    send_status (w, 0);
    if (w->cb.ready)
        w->cb.ready (w->user, w->host, w->port);
}

static void
active_changed (GDBusConnection *bus, const char *sender, const char *path, const char *iface, const char *signal,
                GVariant *params, gpointer data)
{
    CarWireless *w = data;
    const char *of;
    g_autoptr (GVariant) changed = NULL;
    guint32 state;
    g_variant_get (params, "(&s@a{sv}as)", &of, &changed, NULL);
    if (strcmp (of, NM_ACTIVE) || !g_variant_lookup (changed, "State", "u", &state))
        return;
    if (state == NM_ACTIVE_ACTIVATED && w->step == STEP_JOINING) {
        on_joined (w);
    } else if (state == NM_ACTIVE_DEACTIVATED) {
        g_clear_pointer (&w->car_active, g_free);
        if (w->step == STEP_JOINING)
            fail (w, "the car's Wi-Fi was not joined", _("Could not join the car's Wi-Fi."));
        else if (w->step == STEP_UP)
            car_log_add (w->log, "wireless: the car's Wi-Fi went");
    }
}

static gboolean
join_timed_out (gpointer data)
{
    CarWireless *w = data;
    w->join_timeout = 0;
    fail (w, "the car's Wi-Fi took too long", _("Could not join the car's Wi-Fi."));
    return G_SOURCE_REMOVE;
}

static void
active_state_got (GObject *source, GAsyncResult *res, gpointer data)
{
    CarWireless *w = data;
    g_autoptr (GVariant) ret = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), res, NULL);
    g_autoptr (GVariant) value = NULL;
    if (!ret)
        return;
    g_variant_get (ret, "(v)", &value);
    if (w->step == STEP_JOINING && g_variant_get_uint32 (value) == NM_ACTIVE_ACTIVATED)
        on_joined (w);
}

static void
added_and_activated (GObject *source, GAsyncResult *res, gpointer data)
{
    CarWireless *w = data;
    g_autoptr (GError) error = NULL;
    g_autoptr (GVariant) ret = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), res, &error);
    if (!ret) {
        if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
            fail (w, error->message, _("Could not join the car's Wi-Fi."));
        return;
    }
    g_variant_get (ret, "(@oo@a{sv})", NULL, &w->car_active, NULL);
    w->active_sub = g_dbus_connection_signal_subscribe (w->bus, NM, "org.freedesktop.DBus.Properties",
                                                        "PropertiesChanged", w->car_active, NM_ACTIVE,
                                                        G_DBUS_SIGNAL_FLAGS_NONE, active_changed, w, NULL);
    /* activated already, before the subscription */
    g_dbus_connection_call (w->bus, NM, w->car_active, "org.freedesktop.DBus.Properties", "Get",
                            g_variant_new ("(ss)", NM_ACTIVE, "State"), G_VARIANT_TYPE ("(v)"),
                            G_DBUS_CALL_FLAGS_NONE, -1, w->cancel, active_state_got, w);
}

static GVariant *
car_connection (CarWireless *w)
{
    GVariantBuilder all, section;
    g_variant_builder_init (&all, G_VARIANT_TYPE ("a{sa{sv}}"));

    g_variant_builder_init (&section, G_VARIANT_TYPE ("a{sv}"));
    g_variant_builder_add (&section, "{sv}", "id", g_variant_new_string ("VibeOS Car"));
    g_variant_builder_add (&section, "{sv}", "type", g_variant_new_string ("802-11-wireless"));
    g_variant_builder_add (&section, "{sv}", "autoconnect", g_variant_new_boolean (FALSE));
    g_variant_builder_add (&all, "{s@a{sv}}", "connection", g_variant_builder_end (&section));

    g_variant_builder_init (&section, G_VARIANT_TYPE ("a{sv}"));
    g_variant_builder_add (&section, "{sv}", "ssid",
                           g_variant_new_fixed_array (G_VARIANT_TYPE_BYTE, w->ssid, strlen (w->ssid), 1));
    g_variant_builder_add (&section, "{sv}", "mode", g_variant_new_string ("infrastructure"));
    /* a car's access point may not show its name */
    g_variant_builder_add (&section, "{sv}", "hidden", g_variant_new_boolean (TRUE));
    if (w->has_bssid)
        g_variant_builder_add (&section, "{sv}", "bssid",
                               g_variant_new_fixed_array (G_VARIANT_TYPE_BYTE, w->bssid, 6, 1));
    g_variant_builder_add (&all, "{s@a{sv}}", "802-11-wireless", g_variant_builder_end (&section));

    g_variant_builder_init (&section, G_VARIANT_TYPE ("a{sv}"));
    g_variant_builder_add (&section, "{sv}", "key-mgmt", g_variant_new_string ("wpa-psk"));
    g_variant_builder_add (&section, "{sv}", "psk", g_variant_new_string (w->key));
    g_variant_builder_add (&all, "{s@a{sv}}", "802-11-wireless-security", g_variant_builder_end (&section));

    /* the car's network has no internet: the phone's stays on mobile data */
    for (int v = 4; v <= 6; v += 2) {
        g_variant_builder_init (&section, G_VARIANT_TYPE ("a{sv}"));
        g_variant_builder_add (&section, "{sv}", "method", g_variant_new_string ("auto"));
        g_variant_builder_add (&section, "{sv}", "never-default", g_variant_new_boolean (TRUE));
        g_variant_builder_add (&section, "{sv}", "ignore-auto-dns", g_variant_new_boolean (TRUE));
        g_variant_builder_add (&all, "{s@a{sv}}", v == 4 ? "ipv4" : "ipv6", g_variant_builder_end (&section));
    }
    return g_variant_builder_end (&all);
}

static void
join (CarWireless *w)
{
    GVariantBuilder options;
    g_variant_builder_init (&options, G_VARIANT_TYPE ("a{sv}"));
    /* never saved: gone once deactivated */
    g_variant_builder_add (&options, "{sv}", "persist", g_variant_new_string ("volatile"));
    g_dbus_connection_call (w->bus, NM, NM_PATH, NM, "AddAndActivateConnection2",
                            g_variant_new ("(@a{sa{sv}}oo@a{sv})", car_connection (w), w->wifi_device, "/",
                                           g_variant_builder_end (&options)),
                            G_VARIANT_TYPE ("(ooa{sv})"), G_DBUS_CALL_FLAGS_NONE, -1, w->cancel,
                            added_and_activated, w);
}

static void
previous_got (GObject *source, GAsyncResult *res, gpointer data)
{
    CarWireless *w = data;
    g_autoptr (GVariant) ret = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), res, NULL);
    g_autoptr (GVariant) value = NULL;
    if (w->step != STEP_JOINING)
        return;
    if (ret) {
        g_variant_get (ret, "(v)", &value);
        const char *settings = g_variant_get_string (value, NULL);
        if (settings && strcmp (settings, "/"))
            w->previous = g_strdup (settings);
    }
    car_log_add (w->log, "wireless: the phone's own Wi-Fi %s", w->previous ? "comes back after the drive" : "was off");
    join (w);
}

static void
device_active_got (GObject *source, GAsyncResult *res, gpointer data)
{
    CarWireless *w = data;
    g_autoptr (GVariant) ret = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), res, NULL);
    g_autoptr (GVariant) value = NULL;
    if (w->step != STEP_JOINING)
        return;
    const char *active = NULL;
    if (ret) {
        g_variant_get (ret, "(v)", &value);
        active = g_variant_get_string (value, NULL);
    }
    if (!active || !strcmp (active, "/")) {
        car_log_add (w->log, "wireless: the phone's own Wi-Fi was off");
        join (w);
        return;
    }
    /* the active connection's settings: what is activated again afterwards */
    g_dbus_connection_call (w->bus, NM, active, "org.freedesktop.DBus.Properties", "Get",
                            g_variant_new ("(ss)", NM_ACTIVE, "Connection"), G_VARIANT_TYPE ("(v)"),
                            G_DBUS_CALL_FLAGS_NONE, -1, w->cancel, previous_got, w);
}

static void wifi_device_next (CarWireless *w, GVariantIter *devices);

typedef struct {
    CarWireless *w;
    GVariantIter *devices;
    char *path;
} DeviceAsk;

static void
device_type_got (GObject *source, GAsyncResult *res, gpointer data)
{
    DeviceAsk *ask = data;
    CarWireless *w = ask->w;
    g_autoptr (GError) error = NULL;
    g_autoptr (GVariant) ret = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), res, &error);
    g_autoptr (GVariant) value = NULL;
    if (!ret && g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
        g_variant_iter_free (ask->devices);
        g_free (ask->path);
        g_free (ask);
        return;
    }
    if (ret)
        g_variant_get (ret, "(v)", &value);
    if (value && g_variant_get_uint32 (value) == NM_DEVICE_TYPE_WIFI) {
        g_free (w->wifi_device);
        w->wifi_device = g_steal_pointer (&ask->path);
        g_variant_iter_free (ask->devices);
        g_free (ask);
        g_dbus_connection_call (w->bus, NM, w->wifi_device, "org.freedesktop.DBus.Properties", "Get",
                                g_variant_new ("(ss)", NM_DEVICE, "ActiveConnection"), G_VARIANT_TYPE ("(v)"),
                                G_DBUS_CALL_FLAGS_NONE, -1, w->cancel, device_active_got, w);
        return;
    }
    GVariantIter *devices = ask->devices;
    g_free (ask->path);
    g_free (ask);
    wifi_device_next (w, devices);
}

static void
wifi_device_next (CarWireless *w, GVariantIter *devices)
{
    const char *path;
    if (!g_variant_iter_next (devices, "&o", &path)) {
        g_variant_iter_free (devices);
        fail (w, "the phone has no Wi-Fi device", _("The phone's Wi-Fi is not there."));
        return;
    }
    DeviceAsk *ask = g_new0 (DeviceAsk, 1);
    ask->w = w;
    ask->devices = devices;
    ask->path = g_strdup (path);
    g_dbus_connection_call (w->bus, NM, path, "org.freedesktop.DBus.Properties", "Get",
                            g_variant_new ("(ss)", NM_DEVICE, "DeviceType"), G_VARIANT_TYPE ("(v)"),
                            G_DBUS_CALL_FLAGS_NONE, -1, w->cancel, device_type_got, ask);
}

static void
devices_got (GObject *source, GAsyncResult *res, gpointer data)
{
    CarWireless *w = data;
    g_autoptr (GError) error = NULL;
    g_autoptr (GVariant) ret = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), res, &error);
    if (!ret) {
        if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
            fail (w, error->message, _("The phone's Wi-Fi could not be used."));
        return;
    }
    GVariantIter *devices;
    g_variant_get (ret, "(ao)", &devices);
    wifi_device_next (w, devices);
}

static void
wifi_join (CarWireless *w)
{
    w->step = STEP_JOINING;
    w->join_timeout = g_timeout_add_seconds (JOIN_TIMEOUT_S, join_timed_out, w);
    g_dbus_connection_call (w->bus, NM, NM_PATH, NM, "GetDevices", NULL, G_VARIANT_TYPE ("(ao)"),
                            G_DBUS_CALL_FLAGS_NONE, -1, w->cancel, devices_got, w);
}

static void
call_logged (GObject *source, GAsyncResult *res, gpointer data)
{
    g_autoptr (GError) error = NULL;
    g_autoptr (GVariant) ret = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), res, &error);
    if (!ret)
        g_message ("wireless: %s: %s", (const char *) data, error->message);
}

/* the car's Wi-Fi left (its volatile connection goes with it), the phone's own activated again */
static void
wifi_leave (CarWireless *w)
{
    g_clear_handle_id (&w->join_timeout, g_source_remove);
    if (w->active_sub) {
        g_dbus_connection_signal_unsubscribe (w->bus, w->active_sub);
        w->active_sub = 0;
    }
    if (w->car_active) {
        car_log_add (w->log, "wireless: the car's Wi-Fi left");
        g_dbus_connection_call (w->bus, NM, NM_PATH, NM, "DeactivateConnection", g_variant_new ("(o)", w->car_active),
                                NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, call_logged, "leaving the car's Wi-Fi");
        g_clear_pointer (&w->car_active, g_free);
    }
    if (w->previous && w->wifi_device) {
        car_log_add (w->log, "wireless: the phone's own Wi-Fi back");
        g_dbus_connection_call (w->bus, NM, NM_PATH, NM, "ActivateConnection",
                                g_variant_new ("(ooo)", w->previous, w->wifi_device, "/"), G_VARIANT_TYPE ("(o)"),
                                G_DBUS_CALL_FLAGS_NONE, -1, NULL, call_logged, "the phone's own Wi-Fi");
    }
    g_clear_pointer (&w->previous, g_free);
    g_clear_pointer (&w->wifi_device, g_free);
}

/* ---- the car's link (RFCOMM) ---- */

static bool
parse_bssid (const char *text, guint8 out[6])
{
    unsigned v[6];
    if (!text || sscanf (text, "%x:%x:%x:%x:%x:%x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6)
        return false;
    for (int i = 0; i < 6; i++) {
        if (v[i] > 0xff)
            return false;
        out[i] = (guint8) v[i];
    }
    return true;
}

static void
take_start (CarWireless *w, const guint8 *body, size_t len)
{
    CarPbReader r;
    CarPbField f;
    car_pb_reader_init (&r, body, len);
    while (car_pb_next (&r, &f)) {
        if (f.number == 1 && f.wire == CAR_PB_BYTES) {
            g_free (w->host);
            w->host = car_pb_field_string (&f);
        } else if (f.number == 2 && f.wire == CAR_PB_VARINT) {
            w->port = (guint16) f.varint;
        }
    }
    if (!w->host || !*w->host || !w->port) {
        fail (w, "the car's start request has no address", _("The car did not say where to connect."));
        return;
    }
    car_log_add (w->log, "wireless: the car's start request");
    w->step = STEP_INFO;
    send_message (w, CAR_WIRELESS_INFO_REQUEST, NULL);
}

static void
take_info (CarWireless *w, const guint8 *body, size_t len)
{
    CarPbReader r;
    CarPbField f;
    int security = -1, ap_type = -1;
    g_autofree char *bssid = NULL;
    car_pb_reader_init (&r, body, len);
    while (car_pb_next (&r, &f)) {
        if (f.number == 1 && f.wire == CAR_PB_BYTES) {
            g_free (w->ssid);
            w->ssid = car_pb_field_string (&f);
        } else if (f.number == 2 && f.wire == CAR_PB_BYTES) {
            g_free (w->key);
            w->key = car_pb_field_string (&f);
        } else if (f.number == 3 && f.wire == CAR_PB_BYTES) {
            g_free (bssid);
            bssid = car_pb_field_string (&f);
        } else if (f.number == 4 && f.wire == CAR_PB_VARINT) {
            security = (int) f.varint;
        } else if (f.number == 5 && f.wire == CAR_PB_VARINT) {
            ap_type = (int) f.varint;
        }
    }
    w->has_bssid = parse_bssid (bssid, w->bssid);
    car_log_add (w->log, "wireless: the car's Wi-Fi: security mode %d, access point type %d%s", security, ap_type,
                 w->has_bssid ? "" : ", no BSSID");
    if (!w->ssid || !*w->ssid || !w->key || !*w->key) {
        fail (w, "the car's Wi-Fi has no name or key", _("The car did not give its Wi-Fi."));
        return;
    }
    if (security != CAR_WIRELESS_WPA2_PERSONAL && security != CAR_WIRELESS_WPA2_WPA3_PERSONAL) {
        fail (w, "the car's Wi-Fi security is not WPA2", _("The car's Wi-Fi security is not supported."));
        return;
    }
    wifi_join (w);
}

static void
take_message (CarWireless *w, guint16 id, const guint8 *body, size_t len)
{
    switch (id) {
    case CAR_WIRELESS_START_REQUEST:
        if (w->step == STEP_START)
            take_start (w, body, len);
        break;
    case CAR_WIRELESS_INFO_RESPONSE:
        if (w->step == STEP_INFO)
            take_info (w, body, len);
        break;
    default:
        car_log_add (w->log, "wireless: message %u (%zu bytes) not taken", id, len);
        break;
    }
}

static void read_more (CarWireless *w);

static void
link_read (GObject *source, GAsyncResult *res, gpointer data)
{
    CarWireless *w = data;
    g_autoptr (GError) error = NULL;
    gssize n = g_input_stream_read_finish (G_INPUT_STREAM (source), res, &error);
    if (n < 0 && g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        return;
    if (n <= 0) {
        if (w->step == STEP_UP) {
            /* the session runs on over the car's Wi-Fi: the Bluetooth link is not needed for it */
            car_log_add (w->log, "wireless: the car's Bluetooth link closed");
            link_close (w);
        } else {
            fail (w, n < 0 ? error->message : "the car closed the Bluetooth link",
                  _("The car's Bluetooth link went before its Wi-Fi was joined."));
        }
        return;
    }
    g_byte_array_append (w->in, w->buffer, (guint) n);
    while (w->link && w->in->len >= 4) {
        guint len = (guint) w->in->data[0] << 8 | w->in->data[1];
        guint16 id = (guint16) (w->in->data[2] << 8 | w->in->data[3]);
        if (len > MAX_MESSAGE) {
            fail (w, "the car's message is too long", _("The car's Bluetooth messages were not understood."));
            return;
        }
        if (w->in->len < 4 + len)
            break;
        g_autofree guint8 *body = g_memdup2 (w->in->data + 4, len);
        g_byte_array_remove_range (w->in, 0, 4 + len);
        take_message (w, id, body, len);
    }
    if (w->link)
        read_more (w);
}

static void
read_more (CarWireless *w)
{
    g_input_stream_read_async (g_io_stream_get_input_stream (w->link), w->buffer, sizeof w->buffer,
                               G_PRIORITY_DEFAULT, w->link_cancel, link_read, w);
}

static void
link_close (CarWireless *w)
{
    if (w->link_cancel)
        g_cancellable_cancel (w->link_cancel);
    g_clear_object (&w->link_cancel);
    if (w->link)
        g_io_stream_close (w->link, NULL, NULL);
    g_clear_object (&w->link);
    if (w->step != STEP_UP)
        w->step = STEP_NONE;
    g_byte_array_set_size (w->in, 0);
}

static void
profile_call (GDBusConnection *bus, const char *sender, const char *path, const char *iface, const char *method,
              GVariant *params, GDBusMethodInvocation *invocation, gpointer data)
{
    CarWireless *w = data;
    if (!strcmp (method, "NewConnection")) {
        const char *device;
        gint32 index;
        g_variant_get (params, "(&oh@a{sv})", &device, &index, NULL);
        GUnixFDList *fds = g_dbus_message_get_unix_fd_list (g_dbus_method_invocation_get_message (invocation));
        g_autoptr (GError) error = NULL;
        int fd = fds ? g_unix_fd_list_get (fds, index, &error) : -1;
        if (fd < 0) {
            g_dbus_method_invocation_return_dbus_error (invocation, "org.bluez.Error.Rejected", "no descriptor");
            return;
        }
        if (w->step != STEP_NONE) {
            car_log_add (w->log, "wireless: a second car link while one is open: refused");
            close (fd);
            g_dbus_method_invocation_return_dbus_error (invocation, "org.bluez.Error.Rejected", "busy");
            return;
        }
        g_autoptr (GSocket) socket = g_socket_new_from_fd (fd, &error);
        if (!socket) {
            close (fd);
            g_dbus_method_invocation_return_dbus_error (invocation, "org.bluez.Error.Rejected", error->message);
            return;
        }
        car_log_add (w->log, "wireless: the car's Bluetooth link is open");
        g_free (w->device);
        w->device = g_strdup (device);
        w->link = G_IO_STREAM (g_socket_connection_factory_create_connection (socket));
        w->link_cancel = g_cancellable_new ();
        w->step = STEP_START;
        g_dbus_method_invocation_return_value (invocation, NULL);
        read_more (w);
    } else if (!strcmp (method, "RequestDisconnection")) {
        if (w->step != STEP_UP && w->step != STEP_NONE)
            fail (w, "the car's Bluetooth link was asked to close", _("The car's Bluetooth link went."));
        else
            link_close (w);
        g_dbus_method_invocation_return_value (invocation, NULL);
    } else {
        /* Release: BlueZ is done with the profile */
        w->registered = false;
        g_dbus_method_invocation_return_value (invocation, NULL);
    }
}

static const GDBusInterfaceVTable profile_vtable = { profile_call, NULL, NULL, { 0 } };

/* ---- the cars (BlueZ's devices) ---- */

static void
profile_connected (GObject *source, GAsyncResult *res, gpointer data)
{
    g_autoptr (GError) error = NULL;
    g_autoptr (GVariant) ret = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), res, &error);
    CarWireless *w = data;
    if (!ret && !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        car_log_add (w->log, "wireless: the car's projection service did not connect: %s", error->message);
}

static bool
offers_projection (GVariant *uuids)
{
    if (!uuids)
        return false;
    GVariantIter iter;
    const char *uuid;
    g_variant_iter_init (&iter, uuids);
    while (g_variant_iter_next (&iter, "&s", &uuid))
        if (!g_ascii_strcasecmp (uuid, CAR_WIRELESS_UUID))
            return true;
    return false;
}

/* a paired car, connected and offering the projection's service: its service is connected (once a connection) */
static void
consider (CarWireless *w, const char *path, GVariant *props)
{
    gboolean connected = FALSE, paired = FALSE;
    g_autoptr (GVariant) uuids = g_variant_lookup_value (props, "UUIDs", G_VARIANT_TYPE ("as"));
    bool has_connected = g_variant_lookup (props, "Connected", "b", &connected);
    g_variant_lookup (props, "Paired", "b", &paired);
    if (has_connected && !connected) {
        g_hash_table_remove (w->asked, path);
        return;
    }
    if (!connected || !paired || !offers_projection (uuids) || g_hash_table_contains (w->asked, path) ||
        w->step != STEP_NONE || !w->registered)
        return;
    g_hash_table_add (w->asked, g_strdup (path));
    car_log_add (w->log, "wireless: a car offers projection over Wi-Fi: connecting its service");
    g_dbus_connection_call (w->bus, BLUEZ, path, BLUEZ_DEVICE, "ConnectProfile",
                            g_variant_new ("(s)", CAR_WIRELESS_UUID), NULL, G_DBUS_CALL_FLAGS_NONE, 30000,
                            w->cancel, profile_connected, w);
}

/* Connected, Paired and UUIDs read together: a change of one is looked at with the others */
typedef struct {
    CarWireless *w;
    char *path;
} PropsAsk;

static void
device_all_got (GObject *source, GAsyncResult *res, gpointer data)
{
    PropsAsk *ask = data;
    g_autoptr (GVariant) ret = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), res, NULL);
    if (ret) {
        g_autoptr (GVariant) props = NULL;
        g_variant_get (ret, "(@a{sv})", &props);
        consider (ask->w, ask->path, props);
    }
    g_free (ask->path);
    g_free (ask);
}

static bool
has_key (GVariant *dict, const char *key)
{
    g_autoptr (GVariant) value = g_variant_lookup_value (dict, key, NULL);
    return value != NULL;
}

static void
device_changed (GDBusConnection *bus, const char *sender, const char *path, const char *iface, const char *signal,
                GVariant *params, gpointer data)
{
    CarWireless *w = data;
    const char *of;
    g_autoptr (GVariant) changed = NULL;
    g_variant_get (params, "(&s@a{sv}as)", &of, &changed, NULL);
    if (strcmp (of, BLUEZ_DEVICE))
        return;
    gboolean connected;
    if (g_variant_lookup (changed, "Connected", "b", &connected) && !connected) {
        g_hash_table_remove (w->asked, path);
        return;
    }
    if (!has_key (changed, "Connected") && !has_key (changed, "UUIDs") && !has_key (changed, "Paired"))
        return;
    PropsAsk *ask = g_new0 (PropsAsk, 1);
    ask->w = w;
    ask->path = g_strdup (path);
    g_dbus_connection_call (w->bus, BLUEZ, path, "org.freedesktop.DBus.Properties", "GetAll",
                            g_variant_new ("(s)", BLUEZ_DEVICE), G_VARIANT_TYPE ("(a{sv})"), G_DBUS_CALL_FLAGS_NONE,
                            -1, w->cancel, device_all_got, ask);
}

static void
take_object (CarWireless *w, const char *path, GVariant *interfaces)
{
    g_autoptr (GVariant) device = g_variant_lookup_value (interfaces, BLUEZ_DEVICE, G_VARIANT_TYPE ("a{sv}"));
    if (device)
        consider (w, path, device);
}

static void
interfaces_added (GDBusConnection *bus, const char *sender, const char *path, const char *iface, const char *signal,
                  GVariant *params, gpointer data)
{
    const char *object;
    g_autoptr (GVariant) interfaces = NULL;
    g_variant_get (params, "(&o@a{sa{sv}})", &object, &interfaces);
    take_object (data, object, interfaces);
}

static void
objects_got (GObject *source, GAsyncResult *res, gpointer data)
{
    CarWireless *w = data;
    g_autoptr (GVariant) ret = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), res, NULL);
    if (!ret)
        return;
    g_autoptr (GVariant) objects = g_variant_get_child_value (ret, 0);
    GVariantIter iter;
    const char *path;
    GVariant *interfaces;
    g_variant_iter_init (&iter, objects);
    while (g_variant_iter_next (&iter, "{&o@a{sa{sv}}}", &path, &interfaces)) {
        take_object (w, path, interfaces);
        g_variant_unref (interfaces);
    }
}

static void
registered (GObject *source, GAsyncResult *res, gpointer data)
{
    CarWireless *w = data;
    g_autoptr (GError) error = NULL;
    g_autoptr (GVariant) ret = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), res, &error);
    if (!ret) {
        if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
            car_log_add (w->log, "wireless: the Bluetooth profile was not registered: %s", error->message);
        return;
    }
    w->registered = true;
    car_log_add (w->log, "wireless: waiting for a car over Bluetooth");
    g_dbus_connection_call (w->bus, BLUEZ, "/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects", NULL,
                            G_VARIANT_TYPE ("(a{oa{sa{sv}}})"), G_DBUS_CALL_FLAGS_NONE, -1, w->cancel, objects_got,
                            w);
}

static void
bluez_appeared (GDBusConnection *bus, const char *name, const char *owner, gpointer data)
{
    CarWireless *w = data;
    GVariantBuilder options;
    g_variant_builder_init (&options, G_VARIANT_TYPE ("a{sv}"));
    g_variant_builder_add (&options, "{sv}", "Name", g_variant_new_string ("VibeOS Car"));
    g_variant_builder_add (&options, "{sv}", "Role", g_variant_new_string ("client"));
    g_variant_builder_add (&options, "{sv}", "RequireAuthentication", g_variant_new_boolean (TRUE));
    g_dbus_connection_call (w->bus, BLUEZ, "/org/bluez", "org.bluez.ProfileManager1", "RegisterProfile",
                            g_variant_new ("(os@a{sv})", PROFILE_PATH, CAR_WIRELESS_UUID,
                                           g_variant_builder_end (&options)),
                            NULL, G_DBUS_CALL_FLAGS_NONE, -1, w->cancel, registered, w);
}

static void
bluez_vanished (GDBusConnection *bus, const char *name, gpointer data)
{
    CarWireless *w = data;
    w->registered = false;
    g_hash_table_remove_all (w->asked);
}

/* ---- the API ---- */

CarWireless *
car_wireless_new (GDBusConnection *bus, CarLog *log, const CarWirelessCallbacks *callbacks, void *user)
{
    CarWireless *w = g_new0 (CarWireless, 1);
    w->bus = g_object_ref (bus);
    w->log = log;
    w->cb = *callbacks;
    w->user = user;
    w->cancel = g_cancellable_new ();
    w->asked = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
    w->in = g_byte_array_new ();
    g_autoptr (GDBusNodeInfo) node = g_dbus_node_info_new_for_xml (profile_xml, NULL);
    g_autoptr (GError) error = NULL;
    w->profile_object = g_dbus_connection_register_object (bus, PROFILE_PATH, node->interfaces[0], &profile_vtable,
                                                           w, NULL, &error);
    if (!w->profile_object)
        car_log_add (w->log, "wireless: %s", error->message);
    w->added_sub = g_dbus_connection_signal_subscribe (bus, BLUEZ, "org.freedesktop.DBus.ObjectManager",
                                                       "InterfacesAdded", NULL, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
                                                       interfaces_added, w, NULL);
    w->props_sub = g_dbus_connection_signal_subscribe (bus, BLUEZ, "org.freedesktop.DBus.Properties",
                                                       "PropertiesChanged", NULL, BLUEZ_DEVICE,
                                                       G_DBUS_SIGNAL_FLAGS_NONE, device_changed, w, NULL);
    w->bluez_watch = g_bus_watch_name_on_connection (bus, BLUEZ, G_BUS_NAME_WATCHER_FLAGS_NONE, bluez_appeared,
                                                     bluez_vanished, w, NULL);
    return w;
}

bool
car_wireless_busy (CarWireless *w)
{
    return w->step != STEP_NONE;
}

void
car_wireless_finish (CarWireless *w)
{
    if (w->step == STEP_NONE && !w->car_active)
        return;
    wifi_leave (w);
    w->step = STEP_NONE;
    link_close (w);
    /* the car's next connection asks again */
    if (w->device)
        g_hash_table_remove (w->asked, w->device);
    g_clear_pointer (&w->host, g_free);
    g_clear_pointer (&w->ssid, g_free);
    if (w->key)
        memset (w->key, 0, strlen (w->key));
    g_clear_pointer (&w->key, g_free);
}

void
car_wireless_free (CarWireless *w)
{
    if (!w)
        return;
    car_wireless_finish (w);
    g_cancellable_cancel (w->cancel);
    g_bus_unwatch_name (w->bluez_watch);
    g_dbus_connection_signal_unsubscribe (w->bus, w->added_sub);
    g_dbus_connection_signal_unsubscribe (w->bus, w->props_sub);
    if (w->registered)
        g_dbus_connection_call (w->bus, BLUEZ, "/org/bluez", "org.bluez.ProfileManager1", "UnregisterProfile",
                                g_variant_new ("(o)", PROFILE_PATH), NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL,
                                NULL);
    if (w->profile_object)
        g_dbus_connection_unregister_object (w->bus, w->profile_object);
    g_hash_table_unref (w->asked);
    g_byte_array_unref (w->in);
    g_free (w->device);
    g_object_unref (w->cancel);
    g_object_unref (w->bus);
    g_free (w);
}
