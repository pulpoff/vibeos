/* What Info hears on the system bus (info-bus.h) */
#include "info-bus.h"

/* a tab that went away keeps its claims this long, in case it comes back (a swipe past it) */
#ifndef INFO_RELEASE_DELAY_MS
#define INFO_RELEASE_DELAY_MS 2000
#endif
/* a window that went keeps the application this long at most for iio-sensor-proxy's answers */
#ifndef INFO_CLOSE_WAIT_S
#define INFO_CLOSE_WAIT_S 10
#endif

#define PROXY_NAME     "net.hadess.SensorProxy"
#define PROXY_PATH     "/net/hadess/SensorProxy"
#define COMPASS_PATH   "/net/hadess/SensorProxy/Compass"
#define COMPASS_IFACE  "net.hadess.SensorProxy.Compass"
#define UPOWER_NAME    "org.freedesktop.UPower"
#define UPOWER_PATH    "/org/freedesktop/UPower/devices/DisplayDevice"
#define UPOWER_IFACE   "org.freedesktop.UPower.Device"

/* in the order they are claimed and released */
typedef enum { ACCEL, LIGHT, PROXIMITY, COMPASS, N_SENSORS } Sensor;

static const struct {
  const char *has, *claim, *release;
} SENSORS[N_SENSORS] = {
  [ACCEL]     = { "HasAccelerometer", "ClaimAccelerometer", "ReleaseAccelerometer" },
  [LIGHT]     = { "HasAmbientLight", "ClaimLight", "ReleaseLight" },
  [PROXIMITY] = { "HasProximity", "ClaimProximity", "ReleaseProximity" },
  [COMPASS]   = { "HasCompass", "ClaimCompass", "ReleaseCompass" },
};

struct _InfoBus {
  GDBusProxy   *sensors, *compass, *upower;
  GCancellable *cancellable;              /* the proxies' making (the calls are not cancelled: they are waited for) */
  gboolean      claimed;                  /* the tab shows */
  gboolean      wanted;                   /* claimed, or not INFO_RELEASE_DELAY_MS ago: what the calls go after */
  guint         release_id;
  gboolean      held[N_SENSORS];          /* claimed with this iio-sensor-proxy (answered or on its way) */
  gboolean      failed[N_SENSORS];        /* this iio-sensor-proxy refused it (only some callers have the compass) */
  char         *owner[2];                 /* this iio-sensor-proxy (its unique name), as [0] the sensors' and [1] the
                                           * compass' proxy last saw it: the one held[] and failed[] are of */
  gboolean      busy;                     /* a call not answered yet */
  GApplication *app;                      /* held while iio-sensor-proxy has a claim of Info's or a call on its way */
  gboolean      closing;                  /* info_bus_free was called: the claims released, then the end of it */
  gboolean      given_up;                 /* closing and INFO_CLOSE_WAIT_S passed: the application let go */
  guint         close_id;
  GCallback     changed;
  gpointer      data;
};

static void
notify_changed (InfoBus *bus)
{
  if (bus->changed)
    ((void (*) (gpointer)) bus->changed) (bus->data);
}

static gboolean
owned (GDBusProxy *proxy)
{
  g_autofree char *owner = proxy ? g_dbus_proxy_get_name_owner (proxy) : NULL;

  return owner != NULL;
}

static gboolean
has (GDBusProxy *proxy, const char *property)
{
  g_autoptr(GVariant) v = proxy ? g_dbus_proxy_get_cached_property (proxy, property) : NULL;

  return v && g_variant_is_of_type (v, G_VARIANT_TYPE_BOOLEAN) && g_variant_get_boolean (v);
}

static GDBusProxy *
proxy_of (InfoBus *bus, Sensor s)
{
  return s == COMPASS ? bus->compass : bus->sensors;
}

static gboolean
anything_held (InfoBus *bus)
{
  for (int s = 0; s < N_SENSORS; s++)
    if (bus->held[s])
      return TRUE;
  return FALSE;
}

static void
set_holding (InfoBus *bus, gboolean on)
{
  if (on && !bus->app && !bus->given_up && (bus->app = g_application_get_default ()))
    {
      g_object_ref (bus->app);
      g_application_hold (bus->app);
    }
  else if (!on && bus->app)
    {
      g_application_release (bus->app);
      g_clear_object (&bus->app);
    }
}

/* the last of it: only when no call is on its way (each holds the bus) */
static void
destroy (InfoBus *bus)
{
  g_clear_handle_id (&bus->release_id, g_source_remove);
  g_clear_handle_id (&bus->close_id, g_source_remove);
  set_holding (bus, FALSE);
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
  g_free (bus->owner[0]);
  g_free (bus->owner[1]);
  g_free (bus);
}

/* whether iio-sensor-proxy is there for the sensors' (or the compass') proxy; a new one (the last crashed and systemd
 * started it again) or none: what the last one had is gone with it */
static gboolean
check_owner (InfoBus *bus, gboolean compass)
{
  GDBusProxy *proxy = compass ? bus->compass : bus->sensors;
  g_autofree char *owner = proxy ? g_dbus_proxy_get_name_owner (proxy) : NULL;

  if (g_strcmp0 (owner, bus->owner[compass]) != 0)
    {
      for (Sensor s = 0; s < N_SENSORS; s++)
        if ((s == COMPASS) == compass)
          bus->held[s] = bus->failed[s] = FALSE;
      g_free (bus->owner[compass]);
      bus->owner[compass] = g_steal_pointer (&owner);
    }
  return bus->owner[compass] != NULL;
}

typedef struct {
  InfoBus *bus;
  Sensor   sensor;
  gboolean claim;
  char    *owner;   /* the iio-sensor-proxy it went to */
} Call;

static void next_call (InfoBus *bus);

static void
on_called (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autofree Call *call = data;
  g_autofree char *owner = call->owner;
  InfoBus *bus = call->bus;
  g_autoptr(GError) error = NULL;
  g_autoptr(GVariant) reply = g_dbus_proxy_call_finish (G_DBUS_PROXY (source), result, &error);
  Sensor s = call->sensor;

  bus->busy = FALSE;
  if (!reply)
    {
      g_autofree char *now = g_dbus_proxy_get_name_owner (G_DBUS_PROXY (source));

      g_debug ("iio-sensor-proxy: %s: %s", call->claim ? SENSORS[s].claim : SENSORS[s].release, error->message);
      /* not claimed, and not asked again of this iio-sensor-proxy (one that went is forgotten by check_owner) */
      if (call->claim && !g_strcmp0 (owner, now))
        {
          bus->held[s] = FALSE;
          bus->failed[s] = TRUE;
          notify_changed (bus);
        }
    }
  next_call (bus);
}

static void
send (InfoBus *bus, Sensor s, gboolean claim)
{
  Call *call = g_new (Call, 1);

  *call = (Call) { bus, s, claim, g_strdup (bus->owner[s == COMPASS]) };
  bus->busy = TRUE;
  bus->held[s] = claim;
  set_holding (bus, TRUE);
  g_debug ("iio-sensor-proxy: %s", claim ? SENSORS[s].claim : SENSORS[s].release);
  g_dbus_proxy_call (proxy_of (bus, s), claim ? SENSORS[s].claim : SENSORS[s].release, NULL, G_DBUS_CALL_FLAGS_NONE,
                     -1, NULL, on_called, call);
}

/* the next call that brings iio-sensor-proxy's claims to what is wanted, once the last one is answered; nothing left
 * to call: the application let go, and a window that went is done with */
static void
next_call (InfoBus *bus)
{
  if (bus->busy)
    return;
  for (Sensor s = 0; s < N_SENSORS; s++)
    {
      GDBusProxy *proxy = proxy_of (bus, s);
      gboolean there = check_owner (bus, s == COMPASS);
      gboolean want = bus->wanted && there && has (proxy, SENSORS[s].has) && !bus->failed[s];

      if (want != bus->held[s])
        {
          send (bus, s, want);
          return;
        }
    }
  if (!anything_held (bus))
    set_holding (bus, FALSE);
  if (bus->closing)
    destroy (bus);
}

static void
on_properties (GDBusProxy *proxy, GVariant *changed, GStrv invalidated, InfoBus *bus)
{
  notify_changed (bus);
  /* (a sensor found late, HasCompass now true) */
  if (proxy != bus->upower)
    next_call (bus);
}

/* iio-sensor-proxy gone, or a new one: the new one is asked for what the tab wants (check_owner) */
static void
on_owner (GDBusProxy *proxy, GParamSpec *pspec, InfoBus *bus)
{
  notify_changed (bus);
  next_call (bus);
}

static gboolean
on_release_time (gpointer data)
{
  InfoBus *bus = data;

  bus->release_id = 0;
  bus->wanted = FALSE;
  next_call (bus);
  return G_SOURCE_REMOVE;
}

static gboolean
on_close_time (gpointer data)
{
  InfoBus *bus = data;

  bus->close_id = 0;
  g_debug ("iio-sensor-proxy: not answered in %d s: the application let go", INFO_CLOSE_WAIT_S);
  bus->given_up = TRUE;
  set_holding (bus, FALSE);
  return G_SOURCE_REMOVE;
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
  if (proxy != bus->upower)
    g_signal_connect (proxy, "notify::g-name-owner", G_CALLBACK (on_owner), bus);
  notify_changed (bus);
  /* the sensors wanted already: claimed now that their proxy is there */
  next_call (bus);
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
  g_clear_handle_id (&bus->release_id, g_source_remove);
  bus->claimed = bus->wanted = FALSE;
  bus->changed = NULL;
  bus->closing = TRUE;
  /* (no proxy made from now on: the calls that need one were sent through it) */
  g_cancellable_cancel (bus->cancellable);
  if (bus->busy || anything_held (bus))
    bus->close_id = g_timeout_add_seconds (INFO_CLOSE_WAIT_S, on_close_time, bus);
  /* the releases, each once the call before is answered; or, with none, the end of it now */
  next_call (bus);
}

void
info_bus_set_claimed (InfoBus *bus, gboolean claimed)
{
  if (claimed == bus->claimed)
    return;
  bus->claimed = claimed;
  g_clear_handle_id (&bus->release_id, g_source_remove);
  if (claimed)
    {
      bus->wanted = TRUE;
      next_call (bus);
    }
  else if (bus->wanted)
    bus->release_id = g_timeout_add (INFO_RELEASE_DELAY_MS, on_release_time, bus);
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
  gboolean sensors = owned (bus->sensors);
  gboolean compass = owned (bus->compass) && !bus->failed[COMPASS];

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

  env->upower = owned (bus->upower) && has (bus->upower, "IsPresent");
  env->up_energy_rate = env->upower ? get_double (bus->upower, "EnergyRate", 0) : 0;
  env->up_time_to_empty = env->upower ? get_int64 (bus->upower, "TimeToEmpty") : 0;
  env->up_time_to_full = env->upower ? get_int64 (bus->upower, "TimeToFull") : 0;
}
