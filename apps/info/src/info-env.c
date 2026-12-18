/* What Info's window knows (info-env.h) */
#include "info-env.h"

#include <epoxy/gl.h>
#include <math.h>
#include <vibeos.h>

/* ---- OpenGL, the monitor, the versions ------------------------------------------------------------------------ */

static char *
gl_string (GLenum name)
{
  const GLubyte *s = glGetString (name);

  return s && *s ? g_strdup ((const char *) s) : NULL;
}

void
info_env_read_gl (InfoEnv *env, GdkDisplay *display)
{
  g_autoptr(GdkGLContext) context = NULL;
  g_autoptr(GError) error = NULL;

  g_clear_pointer (&env->gl_vendor, g_free);
  g_clear_pointer (&env->gl_renderer, g_free);
  g_clear_pointer (&env->gl_version, g_free);
  context = display ? gdk_display_create_gl_context (display, &error) : NULL;
  if (!context || !gdk_gl_context_realize (context, &error))
    {
      g_debug ("No OpenGL: %s", error ? error->message : "no display");
      return;
    }
  gdk_gl_context_make_current (context);
  env->gl_vendor = gl_string (GL_VENDOR);
  env->gl_renderer = gl_string (GL_RENDERER);
  env->gl_version = gl_string (GL_VERSION);
  env->gl_es = gdk_gl_context_get_use_es (context);
  gdk_gl_context_clear_current ();
}

void
info_env_read_monitor (InfoEnv *env, GtkWidget *window)
{
  GdkDisplay *display = gtk_widget_get_display (window);
  GtkNative *native = gtk_widget_get_native (window);
  GdkSurface *surface = native ? gtk_native_get_surface (native) : NULL;
  GdkMonitor *monitor = surface ? gdk_display_get_monitor_at_surface (display, surface) : NULL;
  GdkRectangle geometry;
  double scale;

  if (!monitor)
    {
      GListModel *monitors = gdk_display_get_monitors (display);
      g_autoptr(GdkMonitor) first = monitors ? g_list_model_get_item (monitors, 0) : NULL;

      if (!first)
        return;
      monitor = first;
      /* (the list keeps it) */
    }
  gdk_monitor_get_geometry (monitor, &geometry);
  scale = gdk_monitor_get_scale (monitor);
  env->scale = scale;
  env->px_width = (int) lround (geometry.width * scale);
  env->px_height = (int) lround (geometry.height * scale);
  env->width_mm = gdk_monitor_get_width_mm (monitor);
  env->height_mm = gdk_monitor_get_height_mm (monitor);
  env->refresh_mhz = gdk_monitor_get_refresh_rate (monitor);
}

void
info_env_read_versions (InfoEnv *env)
{
  g_free (env->gtk_version);
  env->gtk_version = g_strdup_printf ("%u.%u.%u", gtk_get_major_version (), gtk_get_minor_version (),
                                      gtk_get_micro_version ());
  g_free (env->vibeos_release);
  env->vibeos_release = g_strdup (vibeos_release ());
}

/* ---- the system bus ------------------------------------------------------------------------------------------- */

#define PROXY_NAME     "net.hadess.SensorProxy"
#define PROXY_PATH     "/net/hadess/SensorProxy"
#define COMPASS_PATH   "/net/hadess/SensorProxy/Compass"
#define COMPASS_IFACE  "net.hadess.SensorProxy.Compass"
#define UPOWER_NAME    "org.freedesktop.UPower"
#define UPOWER_PATH    "/org/freedesktop/UPower/devices/DisplayDevice"
#define UPOWER_IFACE   "org.freedesktop.UPower.Device"

struct _InfoBus {
  GDBusProxy   *sensors, *compass, *upower;
  GCancellable *cancellable;
  gboolean      claimed;        /* wanted claimed */
  gboolean      compass_failed; /* iio-sensor-proxy lets only some callers have the compass */
  GCallback     changed;
  gpointer      data;
};

static void
notify_changed (InfoBus *bus)
{
  if (bus->changed)
    ((void (*) (gpointer)) bus->changed) (bus->data);
}

static void
on_properties (GDBusProxy *proxy, GVariant *changed, GStrv invalidated, InfoBus *bus)
{
  notify_changed (bus);
}

static gboolean
has (GDBusProxy *proxy, const char *property)
{
  g_autoptr(GVariant) v = proxy ? g_dbus_proxy_get_cached_property (proxy, property) : NULL;

  return v && g_variant_is_of_type (v, G_VARIANT_TYPE_BOOLEAN) && g_variant_get_boolean (v);
}

static void
on_called (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr(GError) error = NULL;
  g_autoptr(GVariant) reply = g_dbus_proxy_call_finish (G_DBUS_PROXY (source), result, &error);

  if (!reply && !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    {
      if (data)
        {
          InfoBus *bus = data;

          bus->compass_failed = TRUE;
          notify_changed (bus);
        }
      g_debug ("iio-sensor-proxy: %s", error->message);
    }
}

static void
call (InfoBus *bus, GDBusProxy *proxy, const char *method, gboolean compass)
{
  /* (a release is not cancelled with the window: it is sent as the window goes) */
  g_dbus_proxy_call (proxy, method, NULL, G_DBUS_CALL_FLAGS_NONE, -1,
                     g_str_has_prefix (method, "Claim") ? bus->cancellable : NULL, on_called,
                     compass && g_str_has_prefix (method, "Claim") ? bus : NULL);
}

static void
claim (InfoBus *bus, gboolean on)
{
  if (bus->sensors && g_dbus_proxy_get_name_owner (bus->sensors))
    {
      if (has (bus->sensors, "HasAccelerometer"))
        call (bus, bus->sensors, on ? "ClaimAccelerometer" : "ReleaseAccelerometer", FALSE);
      if (has (bus->sensors, "HasAmbientLight"))
        call (bus, bus->sensors, on ? "ClaimLight" : "ReleaseLight", FALSE);
      if (has (bus->sensors, "HasProximity"))
        call (bus, bus->sensors, on ? "ClaimProximity" : "ReleaseProximity", FALSE);
    }
  if (bus->compass && g_dbus_proxy_get_name_owner (bus->compass) && has (bus->compass, "HasCompass")
      && !bus->compass_failed)
    call (bus, bus->compass, on ? "ClaimCompass" : "ReleaseCompass", TRUE);
}

/* the proxies are made in turn, each with its bus in its user data */
typedef struct {
  InfoBus     *bus;
  GDBusProxy **slot;
} Making;

static void
on_made (GObject *source, GAsyncResult *result, gpointer data)
{
  Making *making = data;
  g_autoptr(GError) error = NULL;
  GDBusProxy *proxy = g_dbus_proxy_new_for_bus_finish (result, &error);
  InfoBus *bus = making->bus;

  if (!proxy)
    {
      if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        g_debug ("System bus: %s", error->message);
      g_free (making);
      return;
    }
  *making->slot = proxy;
  g_free (making);
  g_signal_connect (proxy, "g-properties-changed", G_CALLBACK (on_properties), bus);
  /* the sensors wanted already: claimed now that their proxy is there */
  if (bus->claimed && proxy != bus->upower)
    {
      if (proxy == bus->sensors)
        {
          if (has (proxy, "HasAccelerometer"))
            call (bus, proxy, "ClaimAccelerometer", FALSE);
          if (has (proxy, "HasAmbientLight"))
            call (bus, proxy, "ClaimLight", FALSE);
          if (has (proxy, "HasProximity"))
            call (bus, proxy, "ClaimProximity", FALSE);
        }
      else if (has (proxy, "HasCompass"))
        call (bus, proxy, "ClaimCompass", TRUE);
    }
  notify_changed (bus);
}

static void
make (InfoBus *bus, GDBusProxy **slot, const char *name, const char *path, const char *iface)
{
  Making *making = g_new0 (Making, 1);

  making->bus = bus;
  making->slot = slot;
  g_dbus_proxy_new_for_bus (G_BUS_TYPE_SYSTEM, G_DBUS_PROXY_FLAGS_NONE, NULL, name, path, iface, bus->cancellable,
                            on_made, making);
}

InfoBus *
info_bus_new (GCallback changed, gpointer data)
{
  InfoBus *bus = g_new0 (InfoBus, 1);

  bus->changed = changed;
  bus->data = data;
  bus->cancellable = g_cancellable_new ();
  make (bus, &bus->sensors, PROXY_NAME, PROXY_PATH, PROXY_NAME);
  make (bus, &bus->compass, PROXY_NAME, COMPASS_PATH, COMPASS_IFACE);
  make (bus, &bus->upower, UPOWER_NAME, UPOWER_PATH, UPOWER_IFACE);
  return bus;
}

void
info_bus_free (InfoBus *bus)
{
  if (!bus)
    return;
  if (bus->claimed)
    claim (bus, FALSE);
  g_cancellable_cancel (bus->cancellable);
  g_clear_object (&bus->cancellable);
  if (bus->sensors)
    g_signal_handlers_disconnect_by_data (bus->sensors, bus);
  if (bus->compass)
    g_signal_handlers_disconnect_by_data (bus->compass, bus);
  if (bus->upower)
    g_signal_handlers_disconnect_by_data (bus->upower, bus);
  g_clear_object (&bus->sensors);
  g_clear_object (&bus->compass);
  g_clear_object (&bus->upower);
  g_free (bus);
}

void
info_bus_set_claimed (InfoBus *bus, gboolean claimed)
{
  if (claimed == bus->claimed)
    return;
  bus->claimed = claimed;
  claim (bus, claimed);
}

static double
get_double (GDBusProxy *proxy, const char *property, double fallback)
{
  g_autoptr(GVariant) v = proxy ? g_dbus_proxy_get_cached_property (proxy, property) : NULL;

  return v && g_variant_is_of_type (v, G_VARIANT_TYPE_DOUBLE) ? g_variant_get_double (v) : fallback;
}

static gint64
get_int64 (GDBusProxy *proxy, const char *property)
{
  g_autoptr(GVariant) v = proxy ? g_dbus_proxy_get_cached_property (proxy, property) : NULL;

  return v && g_variant_is_of_type (v, G_VARIANT_TYPE_INT64) ? g_variant_get_int64 (v) : 0;
}

static char *
get_string (GDBusProxy *proxy, const char *property)
{
  g_autoptr(GVariant) v = proxy ? g_dbus_proxy_get_cached_property (proxy, property) : NULL;

  return v && g_variant_is_of_type (v, G_VARIANT_TYPE_STRING) ? g_variant_dup_string (v, NULL) : NULL;
}

void
info_bus_read (InfoBus *bus, InfoEnv *env)
{
  gboolean sensors = bus->sensors && g_dbus_proxy_get_name_owner (bus->sensors);
  gboolean compass = bus->compass && g_dbus_proxy_get_name_owner (bus->compass) && !bus->compass_failed;

  env->proxy = sensors || compass;
  env->has_accel = sensors && has (bus->sensors, "HasAccelerometer");
  env->has_light = sensors && has (bus->sensors, "HasAmbientLight");
  env->has_proximity = sensors && has (bus->sensors, "HasProximity");
  env->has_compass = compass && has (bus->compass, "HasCompass");
  g_free (env->accel_orientation);
  env->accel_orientation = sensors ? get_string (bus->sensors, "AccelerometerOrientation") : NULL;
  g_free (env->accel_tilt);
  env->accel_tilt = sensors ? get_string (bus->sensors, "AccelerometerTilt") : NULL;
  g_free (env->light_unit);
  env->light_unit = sensors ? get_string (bus->sensors, "LightLevelUnit") : NULL;
  env->light_level = get_double (bus->sensors, "LightLevel", 0);
  env->near = has (bus->sensors, "ProximityNear");
  env->heading = get_double (bus->compass, "CompassHeading", -1);

  env->upower = bus->upower && g_dbus_proxy_get_name_owner (bus->upower) && has (bus->upower, "IsPresent");
  env->up_energy_rate = env->upower ? get_double (bus->upower, "EnergyRate", 0) : 0;
  env->up_time_to_empty = env->upower ? get_int64 (bus->upower, "TimeToEmpty") : 0;
  env->up_time_to_full = env->upower ? get_int64 (bus->upower, "TimeToFull") : 0;
}
