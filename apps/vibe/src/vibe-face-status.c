/* vibe-face-status: see vibe-face-status.h.
 *
 * NetworkManager, ModemManager and BlueZ each come through a GDBusObjectManagerClient: their objects with their
 * properties kept up to date by the services' own signals, and the objects of a service that restarts gone and back
 * with it. An item is read again from those caches whenever its service says something changed; it is told to the
 * face only when what it shows did change. */
#include "vibe-face-status.h"

#include "dictate-phone-info.h"

#include <glib/gi18n.h>
#include <libsoup/soup.h>
#include <math.h>
#include <string.h>
#include <vibeos.h>

#define NM              "org.freedesktop.NetworkManager"
#define NM_PATH         "/org/freedesktop/NetworkManager"
#define MM              "org.freedesktop.ModemManager1"
#define BLUEZ           "org.bluez"
#define LOGIND          "org.freedesktop.login1"
#define WEATHER_EVERY   (30 * 60 * G_USEC_PER_SEC)      /* µs: the weather asked for at most this often */
#define WEATHER_TIMEOUT 15                              /* s a request may take */
#define USER_AGENT      "vibeos-agent/1.0 (VibeOS)"     /* the get_weather tool's */

/* NetworkManager's NMState and NMDeviceState */
#define NM_STATE_CONNECTED_GLOBAL       70
#define NM_DEVICE_PREPARE               40
#define NM_DEVICE_ACTIVATED             100

/* ModemManager's MMModemState and MMModemStateFailedReason */
#define MM_STATE_FAILED                 -1
#define MM_STATE_LOCKED                 2
#define MM_STATE_DISABLED               3
#define MM_STATE_ENABLED                6
#define MM_STATE_REGISTERED             8
#define MM_FAILED_SIM_MISSING           2

/* UPower's states */
#define UP_CHARGING                     1
#define UP_FULL                         4
#define UP_PENDING_CHARGE               5

typedef enum { RADIO_WIFI, RADIO_MOBILE, RADIO_BLUETOOTH, N_RADIOS } Radio;

static const struct {
  const char *name, *path;      /* the service, and where its object manager is */
} RADIOS[N_RADIOS] = {
  [RADIO_WIFI] = { NM, "/org/freedesktop" },
  [RADIO_MOBILE] = { MM, "/org/freedesktop/ModemManager1" },
  [RADIO_BLUETOOTH] = { BLUEZ, "/" },
};

/* a signal's bars of four (dictate_signal_bars) as Adwaita draws them */
static const char *const WIFI_BARS[] = {
  "network-wireless-signal-none-symbolic", "network-wireless-signal-weak-symbolic",
  "network-wireless-signal-ok-symbolic", "network-wireless-signal-good-symbolic",
  "network-wireless-signal-excellent-symbolic",
};
static const char *const MOBILE_BARS[] = {
  "network-cellular-signal-none-symbolic", "network-cellular-signal-weak-symbolic",
  "network-cellular-signal-ok-symbolic", "network-cellular-signal-good-symbolic",
  "network-cellular-signal-excellent-symbolic",
};

enum
{
  SIGNAL_CHANGED,
  N_SIGNALS,
};

static guint signals[N_SIGNALS];

typedef struct
{
  char *icon;                   /* NULL: hidden */
  char *value, *spoken;
} Item;

struct _VibeFaceStatus
{
  GObject parent;

  Item items[VIBE_FACE_STATUS_N];
  gboolean active;

  /* the battery, all along */
  GCancellable *always;
  GDBusProxy *upower;           /* UPower's DisplayDevice; NULL until it answers, or with no system bus */
  int percent;                  /* rounded; -1: none */
  guint32 battery_state;

  /* the radios, while active */
  GCancellable *cancellable;
  GDBusObjectManager *radio[N_RADIOS];
  char *wifi_ap;                /* the access point the Wi-Fi row shows, whose signal it follows */
  GDBusConnection *system;      /* logind's, for the phone waking up */
  guint sleep_id;

  /* the weather */
  GSettings *dictate;           /* vibeos.Dictate, for access-location; NULL without the schema: no weather */
  GSettings *weather;           /* vibeos.Weather, for its unit; NULL without the Weather app */
  SoupSession *session;
  GCancellable *fetch;          /* the request on its way, if one is */
  guint weather_id;
  gint64 fetched_at;            /* g_get_real_time's µs: the last request sent; 0 none */
  gboolean have_weather;
  gint64 weather_from;          /* when the weather shown was the weather */
  double weather_lat, weather_lon;
  double celsius;
  gint64 code;                  /* WMO's weather code, -1 none */
  gboolean day;
};

G_DEFINE_FINAL_TYPE (VibeFaceStatus, vibe_face_status, G_TYPE_OBJECT)

/* ---- the items -------------------------------------------------------------------------------------------------- */

/* `which` shown as `icon` (NULL: hidden) with `value`, and `spoken` for a screen reader; told only when it changed */
static void
item_set (VibeFaceStatus *self, VibeFaceStatusItem which, const char *icon, const char *value, const char *spoken)
{
  Item *item = &self->items[which];

  if (!icon)
    value = spoken = NULL;
  if (!g_strcmp0 (icon, item->icon) && !g_strcmp0 (value, item->value) && !g_strcmp0 (spoken, item->spoken))
    return;
  g_free (item->icon);
  g_free (item->value);
  g_free (item->spoken);
  item->icon = g_strdup (icon);
  item->value = g_strdup (value);
  item->spoken = g_strdup (spoken);
  g_signal_emit (self, signals[SIGNAL_CHANGED], 0);
}

static void
item_hide (VibeFaceStatus *self, VibeFaceStatusItem which)
{
  item_set (self, which, NULL, NULL, NULL);
}

/* the cached property `name` of `proxy` when it is of `type`, else NULL */
static GVariant *
property (GDBusProxy *proxy, const char *name, const char *type)
{
  GVariant *value = proxy ? g_dbus_proxy_get_cached_property (proxy, name) : NULL;

  if (value && !g_variant_is_of_type (value, G_VARIANT_TYPE (type)))
    g_clear_pointer (&value, g_variant_unref);
  return value;
}

static guint32
property_uint (GDBusProxy *proxy, const char *name, guint32 fallback)
{
  g_autoptr (GVariant) value = property (proxy, name, "u");

  return value ? g_variant_get_uint32 (value) : fallback;
}

static gboolean
property_bool (GDBusProxy *proxy, const char *name, gboolean fallback)
{
  g_autoptr (GVariant) value = property (proxy, name, "b");

  return value ? g_variant_get_boolean (value) : fallback;
}

/* a string or an object path; NULL for none, or an empty one */
static char *
property_string (GDBusProxy *proxy, const char *name)
{
  g_autoptr (GVariant) value = property (proxy, name, "s");

  if (!value)
    value = property (proxy, name, "o");
  return value && *g_variant_get_string (value, NULL) ? g_variant_dup_string (value, NULL) : NULL;
}

static GDBusProxy *
interface_at (GDBusObjectManager *manager, const char *path, const char *name)
{
  return manager && path && g_variant_is_object_path (path)
         ? G_DBUS_PROXY (g_dbus_object_manager_get_interface (manager, path, name)) : NULL;
}

/* the object of `manager` with the interface `name` whose path comes first, so the same one each time; NULL none */
static GDBusProxy *
first_with (GDBusObjectManager *manager, const char *name)
{
  GList *objects = manager ? g_dbus_object_manager_get_objects (manager) : NULL;
  GDBusInterface *found = NULL;

  for (GList *l = objects; l; l = l->next)
    {
      GDBusInterface *interface = g_dbus_object_get_interface (l->data, name);

      if (interface && (!found || strcmp (g_dbus_object_get_object_path (l->data),
                                          g_dbus_proxy_get_object_path (G_DBUS_PROXY (found))) < 0))
        g_set_object (&found, interface);
      g_clear_object (&interface);
    }
  g_list_free_full (objects, g_object_unref);
  return found ? G_DBUS_PROXY (found) : NULL;
}

/* ---- Wi-Fi ------------------------------------------------------------------------------------------------------ */

/* the Wi-Fi device: an activated one before any other, else the first */
static GDBusProxy *
wifi_device (GDBusObjectManager *nm)
{
  GList *objects = g_dbus_object_manager_get_objects (nm);
  GDBusProxy *found = NULL;
  guint32 found_state = 0;

  for (GList *l = objects; l; l = l->next)
    {
      g_autoptr (GDBusInterface) wireless = g_dbus_object_get_interface (l->data, NM ".Device.Wireless");
      g_autoptr (GDBusInterface) device = wireless ? g_dbus_object_get_interface (l->data, NM ".Device") : NULL;
      guint32 state = device ? property_uint (G_DBUS_PROXY (device), "State", 0) : 0;

      if (device && (!found || state > found_state
                     || (state == found_state && strcmp (g_dbus_object_get_object_path (l->data),
                                                         g_dbus_proxy_get_object_path (found)) < 0)))
        {
          g_set_object (&found, G_DBUS_PROXY (device));
          found_state = state;
        }
    }
  g_list_free_full (objects, g_object_unref);
  return found;
}

/* the network's name: its SSID (bytes, not always UTF-8), else its connection's name */
static char *
wifi_name (GDBusObjectManager *nm, GDBusProxy *ap, GDBusProxy *device)
{
  g_autoptr (GVariant) ssid = property (ap, "Ssid", "ay");
  g_autofree char *connection = NULL;
  g_autoptr (GDBusProxy) active = NULL;
  gsize length = 0;
  const char *bytes = ssid ? g_variant_get_fixed_array (ssid, &length, 1) : NULL;

  if (length)
    return g_utf8_make_valid (bytes, length);
  /* a hidden network */
  connection = property_string (device, "ActiveConnection");
  active = interface_at (nm, connection, NM ".Connection.Active");
  return property_string (active, "Id");
}

static void
wifi_read (VibeFaceStatus *self)
{
  GDBusObjectManager *nm = self->radio[RADIO_WIFI];
  g_autoptr (GDBusProxy) manager = interface_at (nm, NM_PATH, NM);
  g_autoptr (GDBusProxy) device = manager ? wifi_device (nm) : NULL;
  g_autoptr (GDBusProxy) wireless = NULL, ap = NULL;
  g_autoptr (GVariant) strength = NULL;
  g_autofree char *name = NULL, *spoken = NULL;
  const char *icon, *value;
  guint32 state;

  g_clear_pointer (&self->wifi_ap, g_free);
  /* NetworkManager not running, or no Wi-Fi on this device */
  if (!device)
    {
      item_hide (self, VIBE_FACE_STATUS_WIFI);
      return;
    }
  state = property_uint (device, "State", 0);
  if (!property_bool (manager, "WirelessEnabled", TRUE))
    {
      icon = "network-wireless-disabled-symbolic";
      value = _("Off");
    }
  else if (state == NM_DEVICE_ACTIVATED)
    {
      wireless = interface_at (nm, g_dbus_proxy_get_object_path (device), NM ".Device.Wireless");
      self->wifi_ap = property_string (wireless, "ActiveAccessPoint");
      ap = interface_at (nm, self->wifi_ap, NM ".AccessPoint");
      strength = property (ap, "Strength", "y");
      name = wifi_name (nm, ap, device);
      icon = strength ? WIFI_BARS[dictate_signal_bars (g_variant_get_byte (strength))]
                      : "network-wireless-connected-symbolic";
      value = name ? name : _("On");
    }
  else
    {
      /* on the way to a network, or on none */
      icon = state >= NM_DEVICE_PREPARE ? "network-wireless-acquiring-symbolic" : "network-wireless-offline-symbolic";
      /* TRANSLATORS: Vision help's face, at the top beside the Wi-Fi icon: Wi-Fi is on, on no network */
      value = _("Not connected");
    }
  /* TRANSLATORS: Vision help's face, read by a screen reader: %s is what the top shows for Wi-Fi (a network's
   * name, "Off", "Not connected") */
  spoken = g_strdup_printf (_("Wi-Fi: %s"), value);
  item_set (self, VIBE_FACE_STATUS_WIFI, icon, value, spoken);
}

/* ---- the mobile network ----------------------------------------------------------------------------------------- */

static void
mobile_read (VibeFaceStatus *self)
{
  GDBusObjectManager *mm = self->radio[RADIO_MOBILE];
  g_autoptr (GDBusProxy) modem = first_with (mm, MM ".Modem");
  g_autoptr (GDBusProxy) gpp = NULL;
  g_autoptr (GVariant) state_value = property (modem, "State", "i");
  g_autoptr (GVariant) quality_value = property (modem, "SignalQuality", "(ub)");
  g_autofree char *sim = NULL, *operator = NULL, *spoken = NULL;
  const char *icon, *value;
  gint32 state = state_value ? g_variant_get_int32 (state_value) : 0;
  guint32 quality = 0;
  gboolean recent;

  /* no ModemManager, or no modem: a tablet's Wi-Fi only */
  if (!modem)
    {
      item_hide (self, VIBE_FACE_STATUS_MOBILE);
      return;
    }
  if (quality_value)
    g_variant_get (quality_value, "(ub)", &quality, &recent);
  /* ("/" once the modem knows its SIM is missing; before it does, the modem is still starting) */
  sim = property_string (modem, "Sim");
  if ((state == MM_STATE_FAILED && property_uint (modem, "StateFailedReason", 0) == MM_FAILED_SIM_MISSING)
      || (state >= MM_STATE_DISABLED && (!sim || !strcmp (sim, "/"))))
    {
      icon = "auth-sim-missing-symbolic";
      /* TRANSLATORS: Vision help's face, at the top beside the mobile network's icon: the phone has no SIM card */
      value = _("No SIM");
    }
  else if (state == MM_STATE_LOCKED)
    {
      icon = "auth-sim-locked-symbolic";
      value = _("SIM locked");
    }
  else if (state < MM_STATE_ENABLED)
    {
      /* turned off (airplane mode among others), still starting, or failed */
      icon = "network-cellular-disabled-symbolic";
      value = _("Off");
    }
  else if (state < MM_STATE_REGISTERED)
    {
      /* on, but on no network yet: searching, or out of reach */
      icon = MOBILE_BARS[0];
      /* TRANSLATORS: Vision help's face, at the top beside the mobile network's icon: on, but on no network */
      value = _("No signal");
    }
  else
    {
      const char *generation = dictate_mobile_generation (property_uint (modem, "AccessTechnologies", 0));

      gpp = interface_at (mm, g_dbus_proxy_get_object_path (modem), MM ".Modem.Modem3gpp");
      operator = property_string (gpp, "OperatorName");
      icon = MOBILE_BARS[dictate_signal_bars (quality)];
      /* the operator's name; without it, the network's generation ("4G") */
      value = operator ? operator : generation ? generation : _("On");
    }
  /* TRANSLATORS: Vision help's face, read by a screen reader: %s is what the top shows for the mobile network (the
   * operator's name, "4G", "No SIM", "Off", "No signal") */
  spoken = g_strdup_printf (_("Mobile network: %s"), value);
  item_set (self, VIBE_FACE_STATUS_MOBILE, icon, value, spoken);
}

/* ---- Bluetooth -------------------------------------------------------------------------------------------------- */

/* the name of the first device connected through `adapter`, NULL for none */
static char *
bluetooth_connected (GDBusObjectManager *bluez, const char *adapter)
{
  GList *objects = g_dbus_object_manager_get_objects (bluez);
  const char *first = NULL;
  char *name = NULL;

  for (GList *l = objects; l; l = l->next)
    {
      g_autoptr (GDBusInterface) device = g_dbus_object_get_interface (l->data, BLUEZ ".Device1");
      g_autofree char *on = device ? property_string (G_DBUS_PROXY (device), "Adapter") : NULL;
      const char *path = g_dbus_object_get_object_path (l->data);

      if (device && !g_strcmp0 (on, adapter) && property_bool (G_DBUS_PROXY (device), "Connected", FALSE)
          && (!first || strcmp (path, first) < 0))
        {
          first = path;
          g_free (name);
          name = property_string (G_DBUS_PROXY (device), "Alias");
          if (!name)
            name = property_string (G_DBUS_PROXY (device), "Name");
          if (!name)
            name = g_strdup (_("On"));
        }
    }
  g_list_free_full (objects, g_object_unref);
  return name;
}

static void
bluetooth_read (VibeFaceStatus *self)
{
  GDBusObjectManager *bluez = self->radio[RADIO_BLUETOOTH];
  g_autoptr (GDBusProxy) adapter = first_with (bluez, BLUEZ ".Adapter1");
  g_autofree char *device = NULL, *spoken = NULL;
  const char *icon, *value;

  /* BlueZ not running, or no adapter: no Bluetooth on this phone */
  if (!adapter)
    {
      item_hide (self, VIBE_FACE_STATUS_BLUETOOTH);
      return;
    }
  if (!property_bool (adapter, "Powered", FALSE))
    {
      icon = "bluetooth-disabled-symbolic";
      value = _("Off");
    }
  else
    {
      device = bluetooth_connected (bluez, g_dbus_proxy_get_object_path (adapter));
      icon = "bluetooth-active-symbolic";
      value = device ? device : _("On");
    }
  /* TRANSLATORS: Vision help's face, read by a screen reader: %s is what the top shows for Bluetooth (a connected
   * device's name, "On", "Off") */
  spoken = g_strdup_printf (_("Bluetooth: %s"), value);
  item_set (self, VIBE_FACE_STATUS_BLUETOOTH, icon, value, spoken);
}

/* ---- the battery ------------------------------------------------------------------------------------------------ */

/* the DisplayDevice's charge, shown while UPower is there and the phone has a battery */
static void
battery_read (VibeFaceStatus *self)
{
  g_autofree char *owner = g_dbus_proxy_get_name_owner (self->upower);
  g_autoptr (GVariant) percentage = owner && property_bool (self->upower, "IsPresent", FALSE)
                                    ? property (self->upower, "Percentage", "d") : NULL;
  g_autofree char *icon = NULL, *value = NULL, *charge = NULL, *spoken = NULL;
  int level;

  self->percent = percentage ? (int) (g_variant_get_double (percentage) + 0.5) : -1;
  self->battery_state = self->percent >= 0 ? property_uint (self->upower, "State", 0) : 0;
  if (self->percent < 0)
    {
      item_hide (self, VIBE_FACE_STATUS_BATTERY);
      return;
    }
  /* Adwaita's levels are tens, as the shell's: a battery at 95 % is drawn at 90; and there is no 100 charging */
  level = CLAMP (self->percent / 10 * 10, 0, 100);
  if (self->battery_state == UP_FULL || (self->battery_state == UP_CHARGING && level == 100))
    icon = g_strdup ("battery-level-100-charged-symbolic");
  else
    icon = g_strdup_printf ("battery-level-%d%s-symbolic", level,
                            self->battery_state == UP_CHARGING ? "-charging"
                            : self->battery_state == UP_PENDING_CHARGE ? "-plugged-in" : "");
  {
    /* the number never split from its "%" */
    g_autofree char *percent = g_strdup_printf (_("%d %%"), self->percent);
    g_auto (GStrv) parts = g_strsplit (percent, " %", -1);

    value = g_strjoinv (" %", parts);
  }
  charge = self->battery_state == UP_CHARGING ? g_strdup_printf (_("%d %%, charging"), self->percent)
           : self->battery_state == UP_FULL ? g_strdup_printf (_("%d %%, full"), self->percent)
           : g_strdup_printf (_("%d %%"), self->percent);
  /* TRANSLATORS: Vision help's face, read by a screen reader: %s is the battery's charge ("80 %", "80 %, charging") */
  spoken = g_strdup_printf (_("Battery: %s"), charge);
  item_set (self, VIBE_FACE_STATUS_BATTERY, icon, value, spoken);
}

static void
on_upower (GObject *source, GAsyncResult *result, gpointer data)
{
  GDBusProxy *proxy = g_dbus_proxy_new_for_bus_finish (result, NULL);
  VibeFaceStatus *self = data;

  /* no system bus (the battery stays hidden), or the status gone first (cancelled) */
  if (!proxy)
    return;
  self->upower = proxy;
  /* PropertiesChanged, through the proxy's cache; UPower going away or coming back */
  g_signal_connect_swapped (proxy, "g-properties-changed", G_CALLBACK (battery_read), self);
  g_signal_connect_swapped (proxy, "notify::g-name-owner", G_CALLBACK (battery_read), self);
  battery_read (self);
}

/* ---- the weather ------------------------------------------------------------------------------------------------ */

static void weather_check (VibeFaceStatus *self);

static gboolean
weather_allowed (VibeFaceStatus *self)
{
  return self->dictate && g_settings_get_boolean (self->dictate, "access-location");
}

/* a short word for WMO's weather code (Open-Meteo's), and its icon by day or night; NULL for a code it has none for */
static const char *
condition (gint64 code, gboolean day, const char **icon)
{
  switch (code)
    {
    case 0: case 1:
      *icon = day ? "weather-clear-symbolic" : "weather-clear-night-symbolic";
      /* TRANSLATORS: Vision help's face, after the temperature at the top ("12° Clear"): as short as it can be */
      return C_("weather", "Clear");
    case 2:
      *icon = day ? "weather-few-clouds-symbolic" : "weather-few-clouds-night-symbolic";
      return C_("weather", "Partly cloudy");
    case 3:
      *icon = "weather-overcast-symbolic";
      return C_("weather", "Cloudy");
    case 45: case 48:
      *icon = "weather-fog-symbolic";
      return C_("weather", "Fog");
    case 51: case 53: case 55: case 56: case 57:
      *icon = "weather-showers-scattered-symbolic";
      return C_("weather", "Drizzle");
    case 61: case 63: case 65: case 66: case 67:
      *icon = "weather-showers-symbolic";
      return C_("weather", "Rain");
    case 80: case 81: case 82:
      *icon = "weather-showers-symbolic";
      return C_("weather", "Showers");
    case 71: case 73: case 75: case 77: case 85: case 86:
      *icon = "weather-snow-symbolic";
      return C_("weather", "Snow");
    case 95: case 96: case 99:
      *icon = "weather-storm-symbolic";
      return C_("weather", "Thunderstorm");
    default:
      *icon = "weather-overcast-symbolic";
      return NULL;
    }
}

/* the weather kept, in the unit Weather shows (its own setting, else the region's, as wx-units.c) */
static void
weather_show (VibeFaceStatus *self)
{
  g_autofree char *unit = self->weather ? g_settings_get_string (self->weather, "temperature-unit") : NULL;
  gboolean fahrenheit = !g_strcmp0 (unit, "fahrenheit")
                        || (g_strcmp0 (unit, "celsius") && vibeos_locale_uses_fahrenheit ());
  g_autofree char *temperature = NULL, *value = NULL, *spoken = NULL;
  const char *icon, *word;
  double degrees;

  if (!self->have_weather || !weather_allowed (self))
    {
      item_hide (self, VIBE_FACE_STATUS_WEATHER);
      return;
    }
  word = condition (self->code, self->day, &icon);
  degrees = round (fahrenheit ? self->celsius * 9 / 5 + 32 : self->celsius);
  /* a minus sign, wider than a hyphen and so easier to see; never "−0°" */
  temperature = g_strdup_printf ("%s%.0f°", degrees < 0 ? "−" : "", fabs (degrees));
  value = word ? g_strdup_printf ("%s %s", temperature, word) : g_steal_pointer (&temperature);
  /* TRANSLATORS: Vision help's face, read by a screen reader: %s is the weather at the top ("12° Rain") */
  spoken = g_strdup_printf (_("Weather: %s"), value);
  item_set (self, VIBE_FACE_STATUS_WEATHER, icon, value, spoken);
}

/* nothing kept to show: Location and maps turned off, or another place */
static void
weather_forget (VibeFaceStatus *self)
{
  self->have_weather = FALSE;
  item_hide (self, VIBE_FACE_STATUS_WEATHER);
}

/* the weather now from a forecast (Open-Meteo's "current"), for the place at `lat`, `lon` as of `from` */
static gboolean
weather_take (VibeFaceStatus *self, JsonNode *forecast, double lat, double lon, gint64 from)
{
  JsonObject *f = JSON_NODE_HOLDS_OBJECT (forecast) ? json_node_get_object (forecast) : NULL;
  JsonNode *node = f ? json_object_get_member (f, "current") : NULL;
  JsonObject *current = node && JSON_NODE_HOLDS_OBJECT (node) ? json_node_get_object (node) : NULL;
  JsonNode *temperature = current ? json_object_get_member (current, "temperature_2m") : NULL;

  if (!temperature || !JSON_NODE_HOLDS_VALUE (temperature))
    return FALSE;
  self->celsius = json_node_get_double (temperature);
  self->code = json_object_get_int_member_with_default (current, "weather_code", -1);
  self->day = json_object_get_int_member_with_default (current, "is_day", 1) != 0;
  self->weather_lat = lat;
  self->weather_lon = lon;
  self->weather_from = from;
  self->have_weather = TRUE;
  weather_show (self);
  return TRUE;
}

static gboolean
on_weather_due (gpointer data)
{
  VibeFaceStatus *self = data;

  self->weather_id = 0;
  weather_check (self);
  return G_SOURCE_REMOVE;
}

/* the next look in `wait` µs: whole seconds, a little after it is due rather than before */
static void
weather_wait (VibeFaceStatus *self, gint64 wait)
{
  g_clear_handle_id (&self->weather_id, g_source_remove);
  self->weather_id = g_timeout_add_seconds ((guint) CLAMP (wait / G_USEC_PER_SEC, 0, WEATHER_EVERY / G_USEC_PER_SEC) + 1,
                                            on_weather_due, self);
}

/* whether a request can go out: NetworkManager connected to the internet, or no NetworkManager to say otherwise */
static gboolean
network_up (VibeFaceStatus *self)
{
  g_autoptr (GDBusProxy) manager = interface_at (self->radio[RADIO_WIFI], NM_PATH, NM);

  return property_uint (manager, "State", NM_STATE_CONNECTED_GLOBAL) >= NM_STATE_CONNECTED_GLOBAL;
}

/* a request's own: the status is looked at only if this was not cancelled, which its going away would have done */
typedef struct
{
  VibeFaceStatus *self;
  GCancellable *cancellable;
  double lat, lon;
} Fetch;

static void
on_weather (GObject *source, GAsyncResult *result, gpointer data)
{
  Fetch *fetch = data;
  VibeFaceStatus *self = fetch->self;
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) body = soup_session_send_and_read_finish (SOUP_SESSION (source), result, &error);
  SoupMessage *msg = soup_session_get_async_result_message (SOUP_SESSION (source), result);
  g_autoptr (JsonParser) parser = json_parser_new ();

  if (!g_cancellable_is_cancelled (fetch->cancellable))
    {
      g_clear_object (&self->fetch);
      if (!body || !msg || soup_message_get_status (msg) != SOUP_STATUS_OK
          || !json_parser_load_from_data (parser, g_bytes_get_data (body, NULL), g_bytes_get_size (body), NULL)
          || !weather_take (self, json_parser_get_root (parser), fetch->lat, fetch->lon, g_get_real_time ()))
        /* what was shown stays, and the next request is in half an hour as ever */
        g_message ("face status: no weather this time: %s",
                   error ? error->message : msg ? soup_message_get_reason_phrase (msg) : "no request");
      weather_check (self);
    }
  g_object_unref (fetch->cancellable);
  g_free (fetch);
}

/* the weather, if it is time: the Weather app's own forecast when it is fresh, else Open-Meteo's, at most once in 30
 * minutes; then the next look, at the time it is due */
static void
weather_check (VibeFaceStatus *self)
{
  gint64 now = g_get_real_time (), due, saved = 0;
  g_autofree char *name = NULL, *url = NULL;
  g_autoptr (JsonNode) cached = NULL;
  SoupMessage *msg;
  Fetch *fetch;
  double lat, lon;

  g_clear_handle_id (&self->weather_id, g_source_remove);
  if (!self->active || self->fetch)
    return;
  if (!weather_allowed (self) || !dictate_weather_place (&lat, &lon, &name))
    {
      /* Location and maps off, or no place yet: nothing shown, nothing asked (a place the Weather app finds later
       * is looked for again as the face comes back) */
      weather_forget (self);
      return;
    }
  if (self->have_weather && (fabs (self->weather_lat - lat) > 0.05 || fabs (self->weather_lon - lon) > 0.05))
    weather_forget (self);
  /* due half an hour after the weather shown, and never sooner than half an hour after the last request (one that
   * failed too) */
  due = MAX (self->have_weather ? self->weather_from : 0, self->fetched_at) + WEATHER_EVERY;
  if (now < due)
    {
      weather_wait (self, due - now);
      return;
    }
  cached = dictate_weather_cached (lat, lon, &saved);
  if (cached && weather_take (self, cached, lat, lon, saved))
    {
      weather_wait (self, saved + WEATHER_EVERY - now);
      return;
    }
  /* offline: NetworkManager's State coming back to connected looks again */
  if (!network_up (self))
    return;
  url = dictate_weather_url (lat, lon, "current=temperature_2m,weather_code,is_day&forecast_days=1");
  if (!(msg = soup_message_new ("GET", url)))
    return;
  if (!self->session)
    self->session = soup_session_new_with_options ("timeout", WEATHER_TIMEOUT, "user-agent", USER_AGENT, NULL);
  self->fetched_at = now;
  self->fetch = g_cancellable_new ();
  fetch = g_new0 (Fetch, 1);
  fetch->self = self;
  fetch->cancellable = g_object_ref (self->fetch);
  fetch->lat = lat;
  fetch->lon = lon;
  soup_session_send_and_read_async (self->session, msg, G_PRIORITY_LOW, self->fetch, on_weather, fetch);
  g_object_unref (msg);
}

static void
on_access_location (VibeFaceStatus *self)
{
  /* turned off: gone from the face at once, shown or not */
  if (!weather_allowed (self))
    weather_forget (self);
  weather_check (self);
}

/* the phone awake again: the timer has not counted the time it slept */
static void
on_sleep (GDBusConnection *bus, const char *sender, const char *path, const char *iface, const char *name,
          GVariant *parameters, gpointer data)
{
  VibeFaceStatus *self = data;
  gboolean going = TRUE;

  if (g_variant_is_of_type (parameters, G_VARIANT_TYPE ("(b)")))
    g_variant_get (parameters, "(b)", &going);
  if (!going)
    weather_check (self);
}

/* ---- the radios ------------------------------------------------------------------------------------------------- */

/* NetworkManager says much more than the row shows (every network round about, every address): only what it shows */
static void
on_nm_properties (GDBusObjectManagerClient *manager, GDBusObjectProxy *object, GDBusProxy *proxy, GVariant *changed,
                  GStrv invalidated, VibeFaceStatus *self)
{
  const char *interface = g_dbus_proxy_get_interface_name (proxy);
  g_autoptr (GVariant) state = NULL;

  if (!strcmp (interface, NM ".AccessPoint") && g_strcmp0 (g_dbus_proxy_get_object_path (proxy), self->wifi_ap))
    return;
  if (strcmp (interface, NM) && strcmp (interface, NM ".Device") && strcmp (interface, NM ".Device.Wireless")
      && strcmp (interface, NM ".AccessPoint") && strcmp (interface, NM ".Connection.Active"))
    return;
  wifi_read (self);
  /* online again: the weather, if it waited for that */
  if (!strcmp (interface, NM) && (state = g_variant_lookup_value (changed, "State", NULL)))
    weather_check (self);
}

/* BlueZ's devices round about, while something searches for them, change their signal's strength all the time */
static void
on_bluez_properties (GDBusObjectManagerClient *manager, GDBusObjectProxy *object, GDBusProxy *proxy,
                     GVariant *changed, GStrv invalidated, VibeFaceStatus *self)
{
  static const char *const SHOWN[] = { "Connected", "Alias", "Name", "Powered", "Adapter" };
  gboolean shown = invalidated && *invalidated;

  for (guint i = 0; !shown && i < G_N_ELEMENTS (SHOWN); i++)
    {
      g_autoptr (GVariant) value = g_variant_lookup_value (changed, SHOWN[i], NULL);

      shown = value != NULL;
    }
  if (shown)
    bluetooth_read (self);
}

static void
radio_read (VibeFaceStatus *self, Radio radio)
{
  switch (radio)
    {
    case RADIO_WIFI:
      wifi_read (self);
      break;
    case RADIO_MOBILE:
      mobile_read (self);
      break;
    case RADIO_BLUETOOTH:
    case N_RADIOS:
    default:
      bluetooth_read (self);
      break;
    }
}

static void
radio_ready (GAsyncResult *result, VibeFaceStatus *self, Radio radio)
{
  g_autoptr (GError) error = NULL;
  GDBusObjectManager *manager = g_dbus_object_manager_client_new_for_bus_finish (result, &error);
  GCallback read = radio == RADIO_WIFI ? G_CALLBACK (wifi_read)
                   : radio == RADIO_MOBILE ? G_CALLBACK (mobile_read) : G_CALLBACK (bluetooth_read);

  /* hidden or gone first: nothing of it touched */
  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  self->radio[radio] = manager;
  if (manager)
    {
      /* the service coming and going, its objects added and removed, and what they say of themselves */
      g_signal_connect_swapped (manager, "notify::name-owner", read, self);
      g_signal_connect_swapped (manager, "object-added", read, self);
      g_signal_connect_swapped (manager, "object-removed", read, self);
      g_signal_connect_swapped (manager, "interface-added", read, self);
      g_signal_connect_swapped (manager, "interface-removed", read, self);
      if (radio == RADIO_WIFI)
        g_signal_connect (manager, "interface-proxy-properties-changed", G_CALLBACK (on_nm_properties), self);
      else if (radio == RADIO_BLUETOOTH)
        g_signal_connect (manager, "interface-proxy-properties-changed", G_CALLBACK (on_bluez_properties), self);
      else
        g_signal_connect_swapped (manager, "interface-proxy-properties-changed", read, self);
    }
  else
    g_message ("face status: %s cannot be watched: %s", RADIOS[radio].name, error ? error->message : "");
  radio_read (self, radio);
  if (radio != RADIO_WIFI)
    return;
  /* the weather once NetworkManager can say whether the phone is online; and again each time it wakes up */
  if (manager && !self->sleep_id)
    {
      self->system = g_object_ref (g_dbus_object_manager_client_get_connection (G_DBUS_OBJECT_MANAGER_CLIENT (manager)));
      self->sleep_id = g_dbus_connection_signal_subscribe (self->system, LOGIND, LOGIND ".Manager", "PrepareForSleep",
                                                           "/org/freedesktop/login1", NULL, G_DBUS_SIGNAL_FLAGS_NONE,
                                                           on_sleep, self, NULL);
    }
  weather_check (self);
}

static void
on_nm (GObject *source, GAsyncResult *result, gpointer data)
{
  radio_ready (result, data, RADIO_WIFI);
}

static void
on_mm (GObject *source, GAsyncResult *result, gpointer data)
{
  radio_ready (result, data, RADIO_MOBILE);
}

static void
on_bluez (GObject *source, GAsyncResult *result, gpointer data)
{
  radio_ready (result, data, RADIO_BLUETOOTH);
}

/* nothing watched but the battery, nothing asked: what was shown is kept for the next time */
static void
radios_stop (VibeFaceStatus *self)
{
  g_cancellable_cancel (self->cancellable);
  g_clear_object (&self->cancellable);
  for (guint i = 0; i < N_RADIOS; i++)
    {
      if (self->radio[i])
        g_signal_handlers_disconnect_by_data (self->radio[i], self);
      g_clear_object (&self->radio[i]);
    }
  g_clear_pointer (&self->wifi_ap, g_free);
  if (self->sleep_id)
    g_dbus_connection_signal_unsubscribe (self->system, self->sleep_id);
  self->sleep_id = 0;
  g_clear_object (&self->system);
  g_clear_handle_id (&self->weather_id, g_source_remove);
  g_cancellable_cancel (self->fetch);
  g_clear_object (&self->fetch);
}

/* ---- the status ------------------------------------------------------------------------------------------------- */

void
vibe_face_status_set_active (VibeFaceStatus *self, gboolean active)
{
  static const GAsyncReadyCallback READY[N_RADIOS] = { on_nm, on_mm, on_bluez };

  g_return_if_fail (VIBE_IS_FACE_STATUS (self));
  if (!active == !self->active)
    return;
  self->active = active;
  if (!active)
    {
      radios_stop (self);
      return;
    }
  self->cancellable = g_cancellable_new ();
  /* not started for the face: a service that is not running is shown once it is */
  for (guint i = 0; i < N_RADIOS; i++)
    g_dbus_object_manager_client_new_for_bus (G_BUS_TYPE_SYSTEM, G_DBUS_OBJECT_MANAGER_CLIENT_FLAGS_DO_NOT_AUTO_START,
                                              RADIOS[i].name, RADIOS[i].path, NULL, NULL, NULL, self->cancellable,
                                              READY[i], self);
}

gboolean
vibe_face_status_get_item (VibeFaceStatus *self, VibeFaceStatusItem item, const char **icon, const char **value,
                           const char **spoken)
{
  g_return_val_if_fail (VIBE_IS_FACE_STATUS (self) && item < VIBE_FACE_STATUS_N, FALSE);
  if (icon)
    *icon = self->items[item].icon;
  if (value)
    *value = self->items[item].value;
  if (spoken)
    *spoken = self->items[item].spoken;
  return self->items[item].icon != NULL;
}

gboolean
vibe_face_status_get_battery (VibeFaceStatus *self, int *percent, gboolean *charging)
{
  g_return_val_if_fail (VIBE_IS_FACE_STATUS (self), FALSE);
  if (percent)
    *percent = MAX (self->percent, 0);
  if (charging)
    *charging = self->percent >= 0 && self->battery_state == UP_CHARGING;
  return self->percent >= 0;
}

static void
vibe_face_status_dispose (GObject *object)
{
  VibeFaceStatus *self = VIBE_FACE_STATUS (object);

  self->active = FALSE;
  radios_stop (self);
  g_cancellable_cancel (self->always);
  g_clear_object (&self->always);
  if (self->upower)
    g_signal_handlers_disconnect_by_data (self->upower, self);
  g_clear_object (&self->upower);
  if (self->dictate)
    g_signal_handlers_disconnect_by_data (self->dictate, self);
  g_clear_object (&self->dictate);
  if (self->weather)
    g_signal_handlers_disconnect_by_data (self->weather, self);
  g_clear_object (&self->weather);
  g_clear_object (&self->session);
  G_OBJECT_CLASS (vibe_face_status_parent_class)->dispose (object);
}

static void
vibe_face_status_finalize (GObject *object)
{
  VibeFaceStatus *self = VIBE_FACE_STATUS (object);

  for (guint i = 0; i < VIBE_FACE_STATUS_N; i++)
    {
      g_free (self->items[i].icon);
      g_free (self->items[i].value);
      g_free (self->items[i].spoken);
    }
  G_OBJECT_CLASS (vibe_face_status_parent_class)->finalize (object);
}

static void
vibe_face_status_class_init (VibeFaceStatusClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = vibe_face_status_dispose;
  G_OBJECT_CLASS (klass)->finalize = vibe_face_status_finalize;
  signals[SIGNAL_CHANGED] = g_signal_new ("changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                          NULL, G_TYPE_NONE, 0);
}

/* a schema's settings where it is installed, else NULL */
static GSettings *
settings_of (const char *id, const char *key)
{
  GSettingsSchemaSource *source = g_settings_schema_source_get_default ();
  g_autoptr (GSettingsSchema) schema = source ? g_settings_schema_source_lookup (source, id, TRUE) : NULL;

  return schema && g_settings_schema_has_key (schema, key) ? g_settings_new_full (schema, NULL, NULL) : NULL;
}

static void
vibe_face_status_init (VibeFaceStatus *self)
{
  self->percent = -1;
  self->code = -1;
  self->day = TRUE;
  /* Location and maps, and Weather's unit, as they change; GSettings tells of a key's changes only once it has been
   * read */
  self->dictate = settings_of ("vibeos.Dictate", "access-location");
  if (self->dictate)
    {
      g_signal_connect_swapped (self->dictate, "changed::access-location", G_CALLBACK (on_access_location), self);
      g_settings_get_boolean (self->dictate, "access-location");
    }
  self->weather = settings_of ("vibeos.Weather", "temperature-unit");
  if (self->weather)
    {
      g_signal_connect_swapped (self->weather, "changed::temperature-unit", G_CALLBACK (weather_show), self);
      g_free (g_settings_get_string (self->weather, "temperature-unit"));
    }
  self->always = g_cancellable_new ();
  g_dbus_proxy_new_for_bus (G_BUS_TYPE_SYSTEM, G_DBUS_PROXY_FLAGS_NONE, NULL, "org.freedesktop.UPower",
                            "/org/freedesktop/UPower/devices/DisplayDevice", "org.freedesktop.UPower.Device",
                            self->always, on_upower, self);
}

VibeFaceStatus *
vibe_face_status_new (void)
{
  return g_object_new (VIBE_TYPE_FACE_STATUS, NULL);
}
