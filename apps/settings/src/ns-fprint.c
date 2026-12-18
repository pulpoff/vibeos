/* fprintd as Fingerprint uses it (ns-fprint.h): its default device, found through the manager, and the device's
 * methods and EnrollStatus signal through one proxy. fprintd is started by D-Bus activation and goes once no client
 * has held a device for a while; the proxy follows its name. Nothing here blocks.
 *
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include "ns-fprint.h"

#include <string.h>

#define FP_NAME "net.reactivated.Fprint"
#define FP_MANAGER "/net/reactivated/Fprint/Manager"
#define FP_IMANAGER "net.reactivated.Fprint.Manager"
#define FP_IDEVICE "net.reactivated.Fprint.Device"
#define FP_ERROR "net.reactivated.Fprint.Error."
/* a call polkit may ask the owner about (the enrolment's action, auth_self_keep) waits for the answer */
#define CALL_TIMEOUT_MS (5 * 60 * 1000)

struct _NsFprintDevice {
  GObject     parent_instance;
  GDBusProxy *proxy;
};

G_DEFINE_FINAL_TYPE (NsFprintDevice, ns_fprint_device, G_TYPE_OBJECT)

enum {
  ENROLL_STATUS,
  N_SIGNALS,
};
static guint signals[N_SIGNALS];


static void
ns_fprint_device_dispose (GObject *object)
{
  NsFprintDevice *self = NS_FPRINT_DEVICE (object);

  if (self->proxy)
    g_signal_handlers_disconnect_by_data (self->proxy, self);
  g_clear_object (&self->proxy);
  G_OBJECT_CLASS (ns_fprint_device_parent_class)->dispose (object);
}


static void
ns_fprint_device_class_init (NsFprintDeviceClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = ns_fprint_device_dispose;
  signals[ENROLL_STATUS] = g_signal_new ("enroll-status", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                         NULL, G_TYPE_NONE, 2, G_TYPE_STRING, G_TYPE_BOOLEAN);
}


static void
ns_fprint_device_init (NsFprintDevice *self)
{
}


gboolean
ns_fprint_error_is (const GError *error, const char *name)
{
  g_autofree char *remote = NULL;

  if (!error || !g_dbus_error_is_remote_error (error))
    return FALSE;
  remote = g_dbus_error_get_remote_error (error);
  return remote && g_str_has_prefix (remote, FP_ERROR) && !strcmp (remote + strlen (FP_ERROR), name);
}


static void
on_signal (GDBusProxy *proxy, const char *sender, const char *signal, GVariant *parameters, NsFprintDevice *self)
{
  const char *result;
  gboolean done;

  if (strcmp (signal, "EnrollStatus") || !g_variant_is_of_type (parameters, G_VARIANT_TYPE ("(sb)")))
    return;
  g_variant_get (parameters, "(&sb)", &result, &done);
  g_signal_emit (self, signals[ENROLL_STATUS], 0, result, done);
}


/* --- finding the device --------------------------------------------------------------------------------------- */

static void
proxy_made (GObject *source, GAsyncResult *res, gpointer data)
{
  g_autoptr (GTask) task = data;
  g_autoptr (GError) error = NULL;
  GDBusProxy *proxy = g_dbus_proxy_new_finish (res, &error);
  NsFprintDevice *self;

  if (!proxy) {
    g_task_return_error (task, g_steal_pointer (&error));
    return;
  }
  self = g_object_new (NS_TYPE_FPRINT_DEVICE, NULL);
  self->proxy = proxy;
  g_signal_connect (proxy, "g-signal", G_CALLBACK (on_signal), self);
  g_task_return_pointer (task, self, g_object_unref);
}


/* no sensor, or no fprintd: not an error, there is just no device */
static gboolean
no_device (const GError *error)
{
  return ns_fprint_error_is (error, "NoSuchDevice")
         || g_error_matches (error, G_DBUS_ERROR, G_DBUS_ERROR_SERVICE_UNKNOWN)
         || g_error_matches (error, G_DBUS_ERROR, G_DBUS_ERROR_NAME_HAS_NO_OWNER)
         || g_error_matches (error, G_DBUS_ERROR, G_DBUS_ERROR_SPAWN_SERVICE_NOT_FOUND)
         || g_error_matches (error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD);
}


static void
default_device (GObject *source, GAsyncResult *res, gpointer data)
{
  g_autoptr (GTask) task = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), res, &error);
  const char *path;

  if (!reply) {
    if (no_device (error))
      g_task_return_pointer (task, NULL, NULL);
    else
      g_task_return_error (task, g_steal_pointer (&error));
    return;
  }
  g_variant_get (reply, "(&o)", &path);
  g_dbus_proxy_new (G_DBUS_CONNECTION (source), G_DBUS_PROXY_FLAGS_NONE, NULL, FP_NAME, path, FP_IDEVICE,
                    g_task_get_cancellable (task), proxy_made, g_object_ref (task));
}


static void
bus_got (GObject *source, GAsyncResult *res, gpointer data)
{
  g_autoptr (GTask) task = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GDBusConnection) bus = g_bus_get_finish (res, &error);

  if (!bus) {
    g_task_return_error (task, g_steal_pointer (&error));
    return;
  }
  g_dbus_connection_call (bus, FP_NAME, FP_MANAGER, FP_IMANAGER, "GetDefaultDevice", NULL, G_VARIANT_TYPE ("(o)"),
                          G_DBUS_CALL_FLAGS_NONE, -1, g_task_get_cancellable (task), default_device,
                          g_object_ref (task));
}


void
ns_fprint_find (GCancellable *cancellable, GAsyncReadyCallback callback, gpointer user_data)
{
  GTask *task = g_task_new (NULL, cancellable, callback, user_data);

  g_task_set_source_tag (task, ns_fprint_find);
  g_bus_get (G_BUS_TYPE_SYSTEM, cancellable, bus_got, task);
}


NsFprintDevice *
ns_fprint_find_finish (GAsyncResult *result, GError **error)
{
  return g_task_propagate_pointer (G_TASK (result), error);
}


/* --- the device ----------------------------------------------------------------------------------------------- */

static void
called (GObject *proxy, GAsyncResult *res, gpointer data)
{
  g_autoptr (GTask) task = data;
  GError *error = NULL;
  GVariant *reply = g_dbus_proxy_call_finish (G_DBUS_PROXY (proxy), res, &error);

  if (reply)
    g_task_return_pointer (task, reply, (GDestroyNotify) g_variant_unref);
  else
    g_task_return_error (task, error);
}


/* the answer comes with the device as its source object (the callbacks take it as one), not its proxy */
void
ns_fprint_device_call (NsFprintDevice *self, const char *method, GVariant *parameters, GCancellable *cancellable,
                       GAsyncReadyCallback callback, gpointer user_data)
{
  GTask *task = g_task_new (self, cancellable, callback, user_data);

  g_task_set_source_tag (task, ns_fprint_device_call);
  g_dbus_proxy_call (self->proxy, method, parameters, G_DBUS_CALL_FLAGS_NONE, CALL_TIMEOUT_MS, cancellable,
                     called, task);
}


GVariant *
ns_fprint_device_call_finish (NsFprintDevice *self, GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (g_task_is_valid (result, self), NULL);
  return g_task_propagate_pointer (G_TASK (result), error);
}


char **
ns_fprint_fingers (GVariant *reply, const GError *error)
{
  g_autofree const char **list = NULL;

  if (!reply || !g_variant_is_of_type (reply, G_VARIANT_TYPE ("(as)")))
    return g_new0 (char *, 1);
  g_variant_get (reply, "(^a&s)", &list);
  return g_strdupv ((char **) list);
}


int
ns_fprint_device_get_stages (NsFprintDevice *self)
{
  g_autoptr (GVariant) v = g_dbus_proxy_get_cached_property (self->proxy, "num-enroll-stages");

  return v && g_variant_is_of_type (v, G_VARIANT_TYPE_INT32) ? g_variant_get_int32 (v) : -1;
}


const char *
ns_fprint_device_get_name (NsFprintDevice *self)
{
  g_autoptr (GVariant) v = g_dbus_proxy_get_cached_property (self->proxy, "name");

  /* the string lives as long as the proxy's cache holds the value: the cache keeps its own reference */
  return v && g_variant_is_of_type (v, G_VARIANT_TYPE_STRING) ? g_variant_get_string (v, NULL) : "";
}


const char *
ns_fprint_device_get_path (NsFprintDevice *self)
{
  return g_dbus_proxy_get_object_path (self->proxy);
}
