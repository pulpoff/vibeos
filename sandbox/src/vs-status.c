/* vibeos-sandbox-status wifi|wifi-scan|bluetooth|modem: what an app with the wifi, wifi-scan, bluetooth or modem
 * permission may know of the radios, read-only, on the session bus.
 *
 * A sandboxed app never has the system bus (vs-bwrap.c), where NetworkManager, BlueZ and ModemManager are, and should
 * not: their properties hold more than the permissions give (device addresses, connection secrets, the IMEI and the
 * SIM's numbers), and their methods change things. Each mode reads one of them and shows a few properties under a
 * name of its own, which the sandbox's bus filter lets an app talk to when it has the permission:
 *
 *   vibeos.Device.Wifi       Enabled (b), Connected (b), Strength (u, 0-100)
 *   vibeos.Device.WifiScan   Networks (a(ssuuusb): the networks around, the strongest first: each one's name, its
 *                            access point's address, frequency in MHz, channel, strength 0-100, security as nmcli
 *                            says it ("WPA2 WPA3", "" for none), and whether the phone is connected to it); and
 *                            Scan(), which asks NetworkManager to look again (at most every SCAN_GAP seconds; the
 *                            networks change when it has)
 *   vibeos.Device.Bluetooth  Powered (b), Devices (a(sb): each paired device's name, and whether it is connected)
 *   vibeos.Device.Modem      Present (b), SimState (s), Registration (s), Operator (s), Technology (s),
 *                            SignalQuality (u, 0-100)
 *
 * at /vibeos/Device/<Radio>, interface vibeos.Device.<Radio>: properties, PropertiesChanged when one does, and no
 * method but WifiScan's Scan. The networks around tell where the phone is, which is why they have a permission of their
 * own, apart from the Wi-Fi's status. One process per name: the filter allows a connection by any name it owns, so one
 * process owning them all would let an app with one permission ask for the others. The bus starts it the first time
 * an app asks; it stays. */
#include <gio/gio.h>
#include <string.h>

#define NM             "org.freedesktop.NetworkManager"
#define NM_PATH        "/org/freedesktop/NetworkManager"
#define NM_DEVICE      NM ".Device"
#define NM_WIRELESS    NM ".Device.Wireless"
#define NM_AP          NM ".AccessPoint"
#define NM_TYPE_WIFI   2
#define NM_ACTIVATED   100

/* NM80211ApFlags, NM80211ApSecurityFlags */
#define AP_PRIVACY     0x1
#define AP_PSK         0x100
#define AP_8021X       0x200
#define AP_SAE         0x400
#define AP_OWE         0x800
#define AP_OWE_TM      0x1000
#define AP_SUITE_B     0x2000

#define SCAN_GAP       10      /* seconds: Scan() asks NetworkManager no more often than this */

#define BLUEZ_ADAPTER  "org.bluez.Adapter1"
#define BLUEZ_DEVICE   "org.bluez.Device1"

#define MM             "org.freedesktop.ModemManager1"
#define MM_PATH        "/org/freedesktop/ModemManager1"
#define MM_MODEM       MM ".Modem"
#define MM_3GPP        MM ".Modem.Modem3gpp"

/* ModemManager's MMModemState, MMModemStateFailedReason, MMModemLock */
enum { MM_STATE_FAILED = -1, MM_STATE_LOCKED = 2 };
enum { MM_FAILED_SIM_MISSING = 2, MM_FAILED_SIM_ERROR = 3 };
enum { MM_LOCK_SIM_PIN = 2, MM_LOCK_SIM_PUK = 4 };

typedef struct _Status Status;

typedef struct {
  const char *mode, *name, *path, *xml;
  const char *system_name, *system_path;   /* the system service and its object manager */
  void      (*compute) (Status *s, GHashTable *values);
  /* a method of its interface: NULL for none */
  void      (*method) (Status *s, const char *name, GDBusMethodInvocation *invocation);
} Mode;

struct _Status {
  const Mode         *mode;
  GMainLoop          *loop;
  GDBusConnection    *session;
  GDBusNodeInfo      *node;
  GDBusObjectManager *manager;    /* NULL: none yet, or no system bus */
  GHashTable         *values;     /* property name → GVariant: what the app sees */
  guint               object_id;
  guint               owner_id;
  guint               idle_id;
  guint               wait_id;
  gint64              scanned;    /* when Scan() last asked NetworkManager, g_get_monotonic_time; 0: never */
};

/* ---- what the system services say ---- */

static GVariant *
prop (GDBusObject *object, const char *iface, const char *name, const GVariantType *type)
{
  g_autoptr (GDBusInterface) i = object ? g_dbus_object_get_interface (object, iface) : NULL;
  g_autoptr (GVariant) v = i ? g_dbus_proxy_get_cached_property (G_DBUS_PROXY (i), name) : NULL;
  return v && g_variant_is_of_type (v, type) ? g_steal_pointer (&v) : NULL;
}

static gboolean
prop_bool (GDBusObject *object, const char *iface, const char *name)
{
  g_autoptr (GVariant) v = prop (object, iface, name, G_VARIANT_TYPE_BOOLEAN);
  return v && g_variant_get_boolean (v);
}

/* a u, a y or an i; `fallback` when there is none */
static gint64
prop_int (GDBusObject *object, const char *iface, const char *name, gint64 fallback)
{
  g_autoptr (GVariant) v = prop (object, iface, name, G_VARIANT_TYPE_ANY);
  if (v && g_variant_is_of_type (v, G_VARIANT_TYPE_UINT32))
    return g_variant_get_uint32 (v);
  if (v && g_variant_is_of_type (v, G_VARIANT_TYPE_BYTE))
    return g_variant_get_byte (v);
  if (v && g_variant_is_of_type (v, G_VARIANT_TYPE_INT32))
    return g_variant_get_int32 (v);
  return fallback;
}

/* an s or an o; NULL when there is none */
static char *
prop_string (GDBusObject *object, const char *iface, const char *name)
{
  g_autoptr (GVariant) v = prop (object, iface, name, G_VARIANT_TYPE_ANY);
  if (v && (g_variant_is_of_type (v, G_VARIANT_TYPE_STRING) || g_variant_is_of_type (v, G_VARIANT_TYPE_OBJECT_PATH)))
    return g_variant_dup_string (v, NULL);
  return NULL;
}

static gint
by_path (gconstpointer a, gconstpointer b)
{
  return strcmp (g_dbus_object_get_object_path ((GDBusObject *) a), g_dbus_object_get_object_path ((GDBusObject *) b));
}

/* the manager's objects in the order of their paths, so that the same state always shows the same */
static GList *
objects (Status *s)
{
  return s->manager ? g_list_sort (g_dbus_object_manager_get_objects (s->manager), by_path) : NULL;
}

static guint
percent (gint64 v)
{
  return (guint) CLAMP (v, 0, 100);
}

static void
set (GHashTable *values, const char *name, GVariant *value)
{
  g_hash_table_replace (values, (gpointer) name, g_variant_ref_sink (value));
}

/* ---- the three ---- */

static void
wifi (Status *s, GHashTable *values)
{
  g_autoptr (GDBusObject) root = s->manager ? g_dbus_object_manager_get_object (s->manager, NM_PATH) : NULL;
  gboolean enabled = prop_bool (root, NM, "WirelessEnabled") && prop_bool (root, NM, "WirelessHardwareEnabled");
  gboolean connected = FALSE;
  guint strength = 0;
  GList *all = objects (s);

  for (GList *l = all; l; l = l->next) {
    if (prop_int (l->data, NM_DEVICE, "DeviceType", 0) != NM_TYPE_WIFI
        || prop_int (l->data, NM_DEVICE, "State", 0) != NM_ACTIVATED)
      continue;
    connected = TRUE;
    g_autofree char *ap_path = prop_string (l->data, NM_WIRELESS, "ActiveAccessPoint");
    g_autoptr (GDBusObject) ap = ap_path ? g_dbus_object_manager_get_object (s->manager, ap_path) : NULL;
    strength = MAX (strength, percent (prop_int (ap, NM_AP, "Strength", 0)));
  }
  g_list_free_full (all, g_object_unref);
  set (values, "Enabled", g_variant_new_boolean (enabled));
  set (values, "Connected", g_variant_new_boolean (connected));
  set (values, "Strength", g_variant_new_uint32 (strength));
}

typedef struct {
  char     *ssid, *bssid, *security;
  guint     frequency, channel, strength;
  gboolean  active;
} Network;

static void
network_free (Network *n)
{
  g_free (n->ssid);
  g_free (n->bssid);
  g_free (n->security);
  g_free (n);
}

/* the strongest first; then by name and address, so that the same networks always show in the same order */
static gint
by_strength (gconstpointer a, gconstpointer b)
{
  const Network *x = a, *y = b;
  if (x->strength != y->strength)
    return x->strength > y->strength ? -1 : 1;
  int c = g_utf8_collate (x->ssid, y->ssid);
  return c ? c : strcmp (x->bssid, y->bssid);
}

/* 2.4, 5 and 6 GHz; 0 for another band */
static guint
channel (guint mhz)
{
  if (mhz == 2484)
    return 14;
  if (mhz >= 2412 && mhz <= 2472)
    return (mhz - 2407) / 5;
  if (mhz >= 5955 && mhz <= 7115)
    return (mhz - 5950) / 5;
  if (mhz >= 5160 && mhz <= 5885)
    return (mhz - 5000) / 5;
  return 0;
}

/* as nmcli's SECURITY: "WPA1 WPA2 802.1X", "WPA3", "WEP", "OWE"; "" for an open network */
static char *
security (guint flags, guint wpa, guint rsn)
{
  GString *out = g_string_new (NULL);
  guint both = wpa | rsn;
#define WORD(w) g_string_append (out, out->len ? " " w : w)
  if ((flags & AP_PRIVACY) && !wpa && !rsn)
    WORD ("WEP");
  if (wpa)
    WORD ("WPA1");
  if (rsn & (AP_PSK | AP_8021X))
    WORD ("WPA2");
  if (rsn & (AP_SAE | AP_SUITE_B))
    WORD ("WPA3");
  if (both & (AP_OWE | AP_OWE_TM))
    WORD ("OWE");
  if (both & AP_8021X)
    WORD ("802.1X");
#undef WORD
  return g_string_free (out, FALSE);
}

static void
wifi_scan (Status *s, GHashTable *values)
{
  GList *networks = NULL;
  GList *all = objects (s);

  for (GList *l = all; l; l = l->next) {
    if (prop_int (l->data, NM_DEVICE, "DeviceType", 0) != NM_TYPE_WIFI)
      continue;
    g_autofree char *active = prop_string (l->data, NM_WIRELESS, "ActiveAccessPoint");
    g_autoptr (GVariant) aps = prop (l->data, NM_WIRELESS, "AccessPoints", G_VARIANT_TYPE_OBJECT_PATH_ARRAY);
    g_autofree const char **paths = aps ? g_variant_get_objv (aps, NULL) : NULL;
    for (guint i = 0; paths && paths[i]; i++) {
      g_autoptr (GDBusObject) ap = g_dbus_object_manager_get_object (s->manager, paths[i]);
      if (!ap)
        continue;
      g_autoptr (GVariant) ssid = prop (ap, NM_AP, "Ssid", G_VARIANT_TYPE_BYTESTRING);
      gsize len = 0;
      const char *bytes = ssid ? g_variant_get_fixed_array (ssid, &len, 1) : NULL;
      Network *n = g_new0 (Network, 1);
      n->ssid = g_utf8_make_valid (bytes ? bytes : "", bytes ? (gssize) len : 0);
      n->bssid = prop_string (ap, NM_AP, "HwAddress");
      if (!n->bssid)
        n->bssid = g_strdup ("");
      n->frequency = (guint) prop_int (ap, NM_AP, "Frequency", 0);
      n->channel = channel (n->frequency);
      n->strength = percent (prop_int (ap, NM_AP, "Strength", 0));
      n->security = security ((guint) prop_int (ap, NM_AP, "Flags", 0), (guint) prop_int (ap, NM_AP, "WpaFlags", 0),
                              (guint) prop_int (ap, NM_AP, "RsnFlags", 0));
      n->active = active && !strcmp (active, paths[i]);
      networks = g_list_prepend (networks, n);
    }
  }
  g_list_free_full (all, g_object_unref);
  networks = g_list_sort (networks, by_strength);
  GVariantBuilder list;
  g_variant_builder_init (&list, G_VARIANT_TYPE ("a(ssuuusb)"));
  for (GList *l = networks; l; l = l->next) {
    Network *n = l->data;
    g_variant_builder_add (&list, "(ssuuusb)", n->ssid, n->bssid, n->frequency, n->channel, n->strength, n->security,
                           n->active);
  }
  g_list_free_full (networks, (GDestroyNotify) network_free);
  set (values, "Networks", g_variant_builder_end (&list));
}

static void
scan_requested (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, &error);
  /* "scanning already", "not allowed to scan yet": the networks come when NetworkManager has them anyway */
  if (!reply)
    g_debug ("vibeos-sandbox-status: RequestScan: %s", error->message);
}

/* Scan(): each Wi-Fi device asked to look again, no more often than every SCAN_GAP seconds; the app hears of the
 * networks as they change. Answered at once: the scan itself takes seconds. */
static void
wifi_scan_method (Status *s, const char *name, GDBusMethodInvocation *invocation)
{
  gint64 now = g_get_monotonic_time ();
  if (!s->manager) {
    g_dbus_method_invocation_return_dbus_error (invocation, "vibeos.Device.WifiScan.Error.NoWifi",
                                                "NetworkManager is not running");
    return;
  }
  if (s->scanned && now - s->scanned < SCAN_GAP * G_USEC_PER_SEC) {
    g_dbus_method_invocation_return_value (invocation, NULL);
    return;
  }
  s->scanned = now;
  GDBusConnection *system = g_dbus_object_manager_client_get_connection (G_DBUS_OBJECT_MANAGER_CLIENT (s->manager));
  GList *all = objects (s);
  for (GList *l = all; l; l = l->next)
    if (prop_int (l->data, NM_DEVICE, "DeviceType", 0) == NM_TYPE_WIFI)
      g_dbus_connection_call (system, NM, g_dbus_object_get_object_path (l->data), NM_WIRELESS, "RequestScan",
                              g_variant_new_parsed ("(@a{sv} {},)"), NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL,
                              scan_requested, NULL);
  g_list_free_full (all, g_object_unref);
  g_dbus_method_invocation_return_value (invocation, NULL);
}

typedef struct {
  char     *name;
  gboolean  connected;
} Paired;

static gint
by_name (gconstpointer a, gconstpointer b)
{
  return g_utf8_collate (((const Paired *) a)->name, ((const Paired *) b)->name);
}

/* a device's name. BlueZ's Alias is its address when it has no name, which the app does not get: then its Name,
 * or none */
static char *
device_name (GDBusObject *object)
{
  g_autofree char *alias = prop_string (object, BLUEZ_DEVICE, "Alias");
  g_autofree char *address = prop_string (object, BLUEZ_DEVICE, "Address");
  if (alias && address) {
    g_autofree char *dashed = g_strdelimit (g_strdup (address), ":", '-');
    if (!g_ascii_strcasecmp (alias, address) || !g_ascii_strcasecmp (alias, dashed))
      g_clear_pointer (&alias, g_free);
  }
  if (alias)
    return g_steal_pointer (&alias);
  g_autofree char *name = prop_string (object, BLUEZ_DEVICE, "Name");
  return g_strdup (name ? name : "");
}

static void
bluetooth (Status *s, GHashTable *values)
{
  gboolean powered = FALSE;
  GList *paired = NULL;
  GList *all = objects (s);

  for (GList *l = all; l; l = l->next) {
    powered |= prop_bool (l->data, BLUEZ_ADAPTER, "Powered");
    if (!prop_bool (l->data, BLUEZ_DEVICE, "Paired"))
      continue;
    Paired *p = g_new0 (Paired, 1);
    p->name = device_name (l->data);
    p->connected = prop_bool (l->data, BLUEZ_DEVICE, "Connected");
    paired = g_list_prepend (paired, p);
  }
  g_list_free_full (all, g_object_unref);
  /* stable: the same names keep the order of their paths */
  paired = g_list_sort (g_list_reverse (paired), by_name);
  GVariantBuilder devices;
  g_variant_builder_init (&devices, G_VARIANT_TYPE ("a(sb)"));
  for (GList *l = paired; l; l = l->next) {
    Paired *p = l->data;
    g_variant_builder_add (&devices, "(sb)", p->name, p->connected);
    g_free (p->name);
    g_free (p);
  }
  g_list_free (paired);
  set (values, "Powered", g_variant_new_boolean (powered));
  set (values, "Devices", g_variant_builder_end (&devices));
}

/* MMModem3gppRegistrationState */
static const char *
registration (gint64 state)
{
  switch (state) {
  case 0:  return "idle";
  case 1:  /* home */
  case 6:  /* home, SMS only */
  case 9:  /* home, CSFB not preferred */
    return "home";
  case 5:  /* roaming */
  case 7:
  case 10:
    return "roaming";
  case 2:  return "searching";
  case 3:  return "denied";
  default: return "unknown";
  }
}

/* the best of MMModemAccessTechnology's bits */
static const char *
technology (gint64 bits)
{
  if (bits & (1 << 15))                                   /* 5GNR */
    return "5g";
  if (bits & ((1 << 14) | (1 << 16) | (1 << 17)))         /* LTE, LTE Cat-M, NB-IoT */
    return "4g";
  if (bits & ((0x1f << 5) | (0x7 << 11)))                 /* UMTS to HSPA+, EV-DO */
    return "3g";
  if (bits & ((0xf << 1) | (1 << 10)))                    /* GSM, GSM compact, GPRS, EDGE, 1xRTT */
    return "2g";
  return "";
}

static void
modem (Status *s, GHashTable *values)
{
  GDBusObject *found = NULL;
  GList *all = objects (s);

  for (GList *l = all; l && !found; l = l->next) {
    g_autoptr (GDBusInterface) i = g_dbus_object_get_interface (l->data, MM_MODEM);
    if (i)
      found = l->data;
  }
  const char *sim = "", *reg = "", *tech = "";
  g_autofree char *operator_name = NULL;
  guint signal = 0;
  if (found) {
    gint64 state = prop_int (found, MM_MODEM, "State", 0);
    gint64 failed = prop_int (found, MM_MODEM, "StateFailedReason", 0);
    gint64 lock = prop_int (found, MM_MODEM, "UnlockRequired", 0);
    g_autofree char *sim_path = prop_string (found, MM_MODEM, "Sim");
    if (!sim_path || !strcmp (sim_path, "/")
        || (state == MM_STATE_FAILED && (failed == MM_FAILED_SIM_MISSING || failed == MM_FAILED_SIM_ERROR)))
      sim = "missing";
    else if (state == MM_STATE_LOCKED || lock == MM_LOCK_SIM_PIN || lock == MM_LOCK_SIM_PUK)
      sim = "locked";
    else
      sim = "ready";
    g_autoptr (GDBusInterface) gpp = g_dbus_object_get_interface (found, MM_3GPP);
    reg = gpp ? registration (prop_int (found, MM_3GPP, "RegistrationState", 4)) : "unknown";
    operator_name = prop_string (found, MM_3GPP, "OperatorName");
    tech = technology (prop_int (found, MM_MODEM, "AccessTechnologies", 0));
    g_autoptr (GVariant) quality = prop (found, MM_MODEM, "SignalQuality", G_VARIANT_TYPE ("(ub)"));
    if (quality) {
      guint32 q;
      gboolean recent;
      g_variant_get (quality, "(ub)", &q, &recent);
      signal = percent (q);
    }
  }
  set (values, "Present", g_variant_new_boolean (found != NULL));
  set (values, "SimState", g_variant_new_string (sim));
  set (values, "Registration", g_variant_new_string (reg));
  set (values, "Operator", g_variant_new_string (operator_name ? operator_name : ""));
  set (values, "Technology", g_variant_new_string (tech));
  set (values, "SignalQuality", g_variant_new_uint32 (signal));
  g_list_free_full (all, g_object_unref);
}

static const Mode modes[] = {
  { "wifi", "vibeos.Device.Wifi", "/vibeos/Device/Wifi",
    "<node><interface name='vibeos.Device.Wifi'>"
    "<property name='Enabled' type='b' access='read'/>"
    "<property name='Connected' type='b' access='read'/>"
    "<property name='Strength' type='u' access='read'/>"
    "</interface></node>",
    NM, "/org/freedesktop", wifi },
  { "wifi-scan", "vibeos.Device.WifiScan", "/vibeos/Device/WifiScan",
    "<node><interface name='vibeos.Device.WifiScan'>"
    "<property name='Networks' type='a(ssuuusb)' access='read'/>"
    "<method name='Scan'/>"
    "</interface></node>",
    NM, "/org/freedesktop", wifi_scan, wifi_scan_method },
  { "bluetooth", "vibeos.Device.Bluetooth", "/vibeos/Device/Bluetooth",
    "<node><interface name='vibeos.Device.Bluetooth'>"
    "<property name='Powered' type='b' access='read'/>"
    "<property name='Devices' type='a(sb)' access='read'/>"
    "</interface></node>",
    "org.bluez", "/", bluetooth },
  { "modem", "vibeos.Device.Modem", "/vibeos/Device/Modem",
    "<node><interface name='vibeos.Device.Modem'>"
    "<property name='Present' type='b' access='read'/>"
    "<property name='SimState' type='s' access='read'/>"
    "<property name='Registration' type='s' access='read'/>"
    "<property name='Operator' type='s' access='read'/>"
    "<property name='Technology' type='s' access='read'/>"
    "<property name='SignalQuality' type='u' access='read'/>"
    "</interface></node>",
    MM, MM_PATH, modem },
};

/* ---- what the app sees ---- */

static void
update (Status *s)
{
  GHashTable *now = g_hash_table_new_full (g_str_hash, g_str_equal, NULL, (GDestroyNotify) g_variant_unref);
  GVariantBuilder changed;
  gboolean any = FALSE;
  GHashTableIter it;
  gpointer key, value;

  s->mode->compute (s, now);
  g_variant_builder_init (&changed, G_VARIANT_TYPE ("a{sv}"));
  g_hash_table_iter_init (&it, now);
  while (g_hash_table_iter_next (&it, &key, &value)) {
    GVariant *before = s->values ? g_hash_table_lookup (s->values, key) : NULL;
    if (before && g_variant_equal (before, value))
      continue;
    g_variant_builder_add (&changed, "{sv}", key, value);
    any = TRUE;
  }
  g_clear_pointer (&s->values, g_hash_table_unref);
  s->values = now;
  if (any && s->object_id)
    g_dbus_connection_emit_signal (s->session, NULL, s->mode->path, "org.freedesktop.DBus.Properties",
                                   "PropertiesChanged",
                                   g_variant_new ("(sa{sv}as)", s->mode->name, &changed, NULL), NULL);
  else
    g_variant_builder_clear (&changed);
}

static gboolean
update_idle (gpointer data)
{
  Status *s = data;
  s->idle_id = 0;
  update (s);
  return G_SOURCE_REMOVE;
}

/* whatever changed on the system side: looked at once, when the changes have come in */
static void
changed (Status *s)
{
  if (!s->idle_id)
    s->idle_id = g_idle_add (update_idle, s);
}

static GVariant *
get_property (GDBusConnection *connection, const char *sender, const char *path, const char *iface,
              const char *name, GError **error, gpointer data)
{
  Status *s = data;
  GVariant *v = g_hash_table_lookup (s->values, name);
  if (!v) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_PROPERTY, "No property %s", name);
    return NULL;
  }
  return g_variant_ref (v);
}

/* only the methods of the mode's own interface come here (GDBus refuses the others) */
static void
method_call (GDBusConnection *connection, const char *sender, const char *path, const char *iface, const char *name,
             GVariant *parameters, GDBusMethodInvocation *invocation, gpointer data)
{
  Status *s = data;
  if (s->mode->method)
    s->mode->method (s, name, invocation);
  else
    g_dbus_method_invocation_return_error (invocation, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD, "No method %s", name);
}

static const GDBusInterfaceVTable vtable = { method_call, get_property, NULL };

static void
name_lost (GDBusConnection *connection, const char *name, gpointer data)
{
  Status *s = data;
  /* another one has it, or the bus is gone */
  g_main_loop_quit (s->loop);
}

/* the name last: the bus holds an app's first call until then, so that it gets what the system service says, not
 * what this says before it has asked */
static void
own (Status *s)
{
  g_clear_handle_id (&s->wait_id, g_source_remove);
  if (s->owner_id)
    return;
  s->owner_id = g_bus_own_name_on_connection (s->session, s->mode->name, G_BUS_NAME_OWNER_FLAGS_NONE, NULL,
                                              name_lost, s, NULL);
}

static gboolean
waited (gpointer data)
{
  Status *s = data;
  s->wait_id = 0;
  own (s);
  return G_SOURCE_REMOVE;
}

static void
manager_made (GObject *source, GAsyncResult *result, gpointer data)
{
  Status *s = data;
  g_autoptr (GError) error = NULL;
  s->manager = g_dbus_object_manager_client_new_finish (result, &error);
  if (!s->manager) {
    g_printerr ("vibeos-sandbox-status: %s: %s\n", s->mode->system_name, error->message);
    own (s);
    return;
  }
  /* it follows the service: gone, back, restarted (and then has the new one's objects) */
  static const char *const signals[] = { "object-added", "object-removed", "interface-added", "interface-removed",
                                         "interface-proxy-properties-changed", "notify::name-owner" };
  for (guint i = 0; i < G_N_ELEMENTS (signals); i++)
    g_signal_connect_swapped (s->manager, signals[i], G_CALLBACK (changed), s);
  update (s);
  own (s);
}

static void
system_bus (GObject *source, GAsyncResult *result, gpointer data)
{
  Status *s = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GDBusConnection) system = g_bus_get_finish (result, &error);
  if (!system) {
    g_printerr ("vibeos-sandbox-status: the system bus: %s\n", error->message);
    own (s);
    return;
  }
  /* not started for this: a service that is not running has nothing to say */
  g_dbus_object_manager_client_new (system, G_DBUS_OBJECT_MANAGER_CLIENT_FLAGS_DO_NOT_AUTO_START,
                                    s->mode->system_name, s->mode->system_path, NULL, NULL, NULL, NULL,
                                    manager_made, s);
}

int
main (int argc, char **argv)
{
  const Mode *mode = NULL;
  for (guint i = 0; argc == 2 && i < G_N_ELEMENTS (modes); i++)
    if (!strcmp (argv[1], modes[i].mode))
      mode = &modes[i];
  if (!mode) {
    g_printerr ("usage: vibeos-sandbox-status wifi|wifi-scan|bluetooth|modem\n");
    return 2;
  }

  g_autoptr (GError) error = NULL;
  Status s = { .mode = mode, .loop = g_main_loop_new (NULL, FALSE) };
  s.session = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, &error);
  if (!s.session) {
    g_printerr ("vibeos-sandbox-status: %s\n", error->message);
    return 1;
  }
  s.node = g_dbus_node_info_new_for_xml (mode->xml, &error);
  g_assert_no_error (error);
  update (&s);
  s.object_id = g_dbus_connection_register_object (s.session, mode->path, s.node->interfaces[0], &vtable, &s, NULL,
                                                   &error);
  if (!s.object_id) {
    g_printerr ("vibeos-sandbox-status: %s\n", error->message);
    return 1;
  }
  /* a service that does not answer does not keep the app waiting long */
  s.wait_id = g_timeout_add_seconds (3, waited, &s);
  g_bus_get (G_BUS_TYPE_SYSTEM, NULL, system_bus, &s);
  g_main_loop_run (s.loop);
  return 0;
}
