/* vibeos-datausage: how much mobile data and Wi-Fi each app used, as Android's Settings shows it (Network and
 * internet > Data usage).
 *
 * The kernel counts every socket's traffic by its control group, the process that opened it and the interface
 * (du-bpf.h); this daemon reads those counters, tells which app each is (du-apps.h) and which network each interface
 * is (du-net.h), and keeps the bytes per day, network and app (du-store.h): a year and more of it, through restarts
 * and reboots. What the interfaces counted themselves is the ground truth the apps' figures add up to (du-account.h).
 *
 * It never wakes the phone, and with the screen off it does nothing of its own. It reads the counters:
 *  - when the screen goes off (org.gnome.ScreenSaver's ActiveChanged in the active session, as the sleep daemon
 *    follows it: on the phones whose daemon suspends them behind logind's back, the last moment before a sleep) and
 *    when it comes on again;
 *  - when logind is about to suspend or shut down the system (PrepareForSleep, PrepareForShutdown), and at SIGTERM;
 *  - when a network comes or goes (NetworkManager's devices and state);
 *  - when another app comes in front (vibeos.Shell's FocusedApp), so that an app's traffic in front and behind are
 *    told apart;
 *  - every INTERVAL seconds while the screen is on (a monotonic timer: it does not run in a suspend), and when
 *    Settings asks (Refresh).
 * The store is written when the screen goes off, before a suspend or a shutdown, at a new day, and every half hour
 * the screen is on.
 *
 * A data warning (and a limit, for now a warning too) for each network: when the current cycle's usage reaches it,
 * Settings is asked to say so (its action "data-usage-alert", in the user's language), once per cycle.
 *
 * D-Bus, system bus: vibeos.DataUsage at /vibeos/DataUsage, interface vibeos.DataUsage. Days are "YYYY-MM-DD", local;
 * NET is "mobile" or "wifi" (or "wired"); only root and the user of the active session may ask.
 *   GetPolicy (s net) -> a{sv}           "cycle-day" u (1..31), "warning" t, "limit" t (bytes, 0: none)
 *   SetPolicy (s net, a{sv} policy)      any of those
 *   GetCycles (s net, u count) -> a(ss)  the cycles' first and last days, the current one first, back to the first
 *                                        day with data (count at most)
 *   GetUsage (s net, s first, s last) -> (t rx, t tx, a(stttt) apps, a(stt) days)
 *                                        the total, each app's (id, rx in front, tx in front, rx behind, tx behind,
 *                                        the biggest first) and each day's (day, rx, tx)
 *   GetAppUsage (s net, s app, s first, s last) -> a(stttt)
 *                                        an app's days (day, rx in front, tx in front, rx behind, tx behind)
 *   Refresh ()                           reads the counters now
 *   signal Changed ()                    the figures changed (after a reading that found traffic)
 *   signal ThresholdCrossed (s net, s kind, t used, t threshold)    kind: "warning" or "limit"
 * App ids are desktop ids without ".desktop", or @system, @tethering, @android, @other (du-store.h).
 *
 *   vibeos-datausage [--interval SECONDS]          the daemon (root, from its unit)
 *   vibeos-datausage --print [--state-dir DIR]     the current cycles' usage, per app, from the store
 *   vibeos-datausage --serve --state-dir DIR [--session]   the store on the bus, nothing counted (for tests)
 *   vibeos-datausage --unpin                       the pinned counters taken away (the package's removal) */
#define _GNU_SOURCE 1
#include "du-account.h"
#include "du-apps.h"
#include "du-bpf.h"
#include "du-cycle.h"
#include "du-net.h"
#include "du-store.h"

#include <errno.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <locale.h>
#include <pwd.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define BUS_NAME     "vibeos.DataUsage"
#define OBJECT_PATH  "/vibeos/DataUsage"
#define INTERFACE    "vibeos.DataUsage"
#define PINS         "/sys/fs/bpf/vibeos-datausage-1"
#define KEEP_MONTHS  14                     /* this month and the 13 before: a year and more */
#define FLUSH_US     (30 * 60 * G_USEC_PER_SEC)
#define RANGE_DAYS   800                    /* the longest span asked for at once */
#define SETTINGS_APP "vibeos.Settings"

static const char introspection_xml[] =
  "<node>"
  "  <interface name='" INTERFACE "'>"
  "    <method name='GetPolicy'><arg name='net' type='s' direction='in'/>"
  "      <arg name='policy' type='a{sv}' direction='out'/></method>"
  "    <method name='SetPolicy'><arg name='net' type='s' direction='in'/>"
  "      <arg name='policy' type='a{sv}' direction='in'/></method>"
  "    <method name='GetCycles'><arg name='net' type='s' direction='in'/><arg name='count' type='u' direction='in'/>"
  "      <arg name='cycles' type='a(ss)' direction='out'/></method>"
  "    <method name='GetUsage'><arg name='net' type='s' direction='in'/>"
  "      <arg name='first' type='s' direction='in'/><arg name='last' type='s' direction='in'/>"
  "      <arg name='rx' type='t' direction='out'/><arg name='tx' type='t' direction='out'/>"
  "      <arg name='apps' type='a(stttt)' direction='out'/><arg name='days' type='a(stt)' direction='out'/></method>"
  "    <method name='GetAppUsage'><arg name='net' type='s' direction='in'/><arg name='app' type='s' direction='in'/>"
  "      <arg name='first' type='s' direction='in'/><arg name='last' type='s' direction='in'/>"
  "      <arg name='days' type='a(stttt)' direction='out'/></method>"
  "    <method name='Refresh'/>"
  "    <signal name='Changed'/>"
  "    <signal name='ThresholdCrossed'><arg name='net' type='s'/><arg name='kind' type='s'/>"
  "      <arg name='used' type='t'/><arg name='threshold' type='t'/></signal>"
  "  </interface>"
  "</node>";

static struct {
  GMainLoop       *loop;
  GDBusConnection *sys;
  GDBusNodeInfo   *node;
  gboolean         serve;           /* the store on the bus only */
  char            *state_dir, *run_dir;
  guint            interval;
  DuStore         *store;
  DuBpf           *bpf;
  DuApps          *apps;
  DuIfaces        *ifaces;
  GKeyFile        *policy;
  char            *policy_path;
  GDate            day;             /* the day of the last reading */
  gint64           last_flush;
  guint            timer, net_later, session_later;
  /* the active session */
  GDBusConnection *sess;
  uid_t            sess_uid;
  guint            ss_sub, ss_watch, shell_sub, shell_watch;
  gboolean         screen_off;
  char            *front_app;       /* the app in front, NULL for none */
} d = { .sess_uid = (uid_t) -1 };

static void schedule (void);

/* ---- the policy: /var/lib/vibeos-datausage/policy.ini ---- */

static guint
policy_day (DuNet net)
{
  g_autoptr (GError) e = NULL;
  int v = g_key_file_get_integer (d.policy, du_net_name (net), "cycle-day", &e);
  return e ? 1 : (guint) CLAMP (v, DU_CYCLE_DAY_MIN, DU_CYCLE_DAY_MAX);
}

static guint64
policy_bytes (DuNet net, const char *key)
{
  g_autoptr (GError) e = NULL;
  guint64 v = g_key_file_get_uint64 (d.policy, du_net_name (net), key, &e);
  return e ? 0 : v;
}

static void
policy_save (void)
{
  g_autoptr (GError) error = NULL;
  if (!g_key_file_save_to_file (d.policy, d.policy_path, &error))
    g_warning ("%s", error->message);
}

/* ---- the readings ---- */

static const char *
resolve (guint64 cgroup, guint32 pid, gpointer data)
{
  return du_apps_resolve (d.apps, cgroup, pid);
}

static void
check_thresholds (void)
{
  for (DuNet net = 0; net < DU_N_NETS; net++) {
    guint64 warning = policy_bytes (net, "warning"), limit = policy_bytes (net, "limit");
    if (!warning && !limit)
      continue;
    GDate today, first, last;
    du_day_today (&today);
    du_cycle_of (&today, policy_day (net), &first, &last);
    DuCounts total;
    du_store_usage (d.store, net, &first, &today, NULL, NULL, &total);
    guint64 used = du_counts_all (&total);
    g_autofree char *cycle = du_day_format (&first);
    const struct { const char *kind; guint64 threshold; } t[] = { { "warning", warning }, { "limit", limit } };
    for (guint i = 0; i < G_N_ELEMENTS (t); i++) {
      if (!t[i].threshold || used < t[i].threshold)
        continue;
      g_autofree char *key = g_strdup_printf ("%s-%s", du_net_name (net), t[i].kind);
      g_autofree char *told = g_key_file_get_string (d.policy, "notified", key, NULL);
      if (!g_strcmp0 (told, cycle))
        continue;
      g_key_file_set_string (d.policy, "notified", key, cycle);
      policy_save ();
      g_message ("%s data %s reached: %" G_GUINT64_FORMAT " of %" G_GUINT64_FORMAT " bytes", du_net_name (net),
                 t[i].kind, used, t[i].threshold);
      g_dbus_connection_emit_signal (d.sys, NULL, OBJECT_PATH, INTERFACE, "ThresholdCrossed",
                                     g_variant_new ("(sstt)", du_net_name (net), t[i].kind, used, t[i].threshold),
                                     NULL);
      if (d.sess) {
        /* Settings says it, in the user's language, and opens the page from its notification */
        GVariant *param = g_variant_new_variant (g_variant_new ("(sstt)", du_net_name (net), t[i].kind, used,
                                                                t[i].threshold));
        g_dbus_connection_call (d.sess, SETTINGS_APP, "/vibeos/Settings", "org.freedesktop.Application",
                                "ActivateAction",
                                g_variant_new ("(s@av@a{sv})", "data-usage-alert",
                                               g_variant_new_array (G_VARIANT_TYPE_VARIANT, &param, 1),
                                               g_variant_new_array (G_VARIANT_TYPE ("{sv}"), NULL, 0)),
                                NULL, G_DBUS_CALL_FLAGS_NONE, 20000, NULL, NULL, NULL);
      }
    }
  }
}

static void
flush (const char *why)
{
  g_autoptr (GError) error = NULL;
  d.last_flush = g_get_monotonic_time ();
  if (!du_store_dirty (d.store))
    return;
  if (!du_store_flush (d.store, &error))
    g_warning ("the store not written (%s): %s", why, error->message);
  else
    g_debug ("store written: %s", why);
}

static void
take_reading (const char *why)
{
  if (d.serve)
    return;
  g_autoptr (GArray) counts = d.bpf ? du_bpf_drain (d.bpf) : NULL;
  du_ifaces_scan (d.ifaces);
  g_autoptr (GArray) deltas = du_ifaces_read (d.ifaces);
  DuNet primary = DU_NET_MOBILE;
  gboolean have_primary = du_ifaces_primary (d.ifaces, "/proc/net", &primary);
  GDate today;
  du_day_today (&today);
  if (g_date_valid (&d.day) && g_date_compare (&today, &d.day) != 0) {
    /* a new day: yesterday's figures written, the oldest month let go */
    flush ("a new day");
    du_store_prune (d.store, &today, KEEP_MONTHS);
    du_store_trim (d.store, &today);
  }
  d.day = today;
  du_account (d.store, &today, counts, deltas, d.ifaces, have_primary, primary, d.screen_off ? NULL : d.front_app,
              resolve, NULL);
  du_apps_forget_gone (d.apps);
  du_ifaces_forget_gone (d.ifaces);
  g_debug ("reading (%s): %u counters, %u interfaces", why, counts ? counts->len : 0, deltas->len);
  if ((counts && counts->len) || deltas->len) {
    check_thresholds ();
    g_dbus_connection_emit_signal (d.sys, NULL, OBJECT_PATH, INTERFACE, "Changed", NULL, NULL);
  }
}

static gboolean
tick (gpointer data)
{
  take_reading ("timer");
  if (g_get_monotonic_time () - d.last_flush >= FLUSH_US)
    flush ("half an hour");
  return G_SOURCE_CONTINUE;
}

/* the timer runs only while the screen is on */
static void
schedule (void)
{
  gboolean want = !d.serve && !d.screen_off;
  if (want && !d.timer)
    d.timer = g_timeout_add_seconds (d.interval, tick, NULL);
  else if (!want)
    g_clear_handle_id (&d.timer, g_source_remove);
}

static void
new_process (guint32 pid, gpointer data)
{
  du_apps_note_process (d.apps, pid);
}

/* ---- NetworkManager: which interface is which network ---- */

#define NM        "org.freedesktop.NetworkManager"
#define NM_PATH   "/org/freedesktop/NetworkManager"
#define NM_DEVICE NM ".Device"

enum { NM_ETHERNET = 1, NM_WIFI = 2, NM_MODEM = 8, NM_BRIDGE = 13, NM_TUN = 16, NM_WIREGUARD = 29 };
enum { NM_MODE_AP = 3 };

static GVariant *
nm_get (const char *path, const char *iface, const char *prop)
{
  g_autoptr (GVariant) v = g_dbus_connection_call_sync (d.sys, NM, path, "org.freedesktop.DBus.Properties", "Get",
                                                        g_variant_new ("(ss)", iface, prop), G_VARIANT_TYPE ("(v)"),
                                                        G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL);
  GVariant *inner = NULL;
  if (v)
    g_variant_get (v, "(v)", &inner);
  return inner;
}

/* whether the device's active connection shares its network (a hotspot, USB tethering) */
static gboolean
nm_shared (const char *active)
{
  if (!active || !strcmp (active, "/"))
    return FALSE;
  g_autoptr (GVariant) conn = nm_get (active, NM ".Connection.Active", "Connection");
  if (!conn || !g_variant_is_of_type (conn, G_VARIANT_TYPE_OBJECT_PATH))
    return FALSE;
  g_autoptr (GVariant) s = g_dbus_connection_call_sync (d.sys, NM, g_variant_get_string (conn, NULL),
                                                        NM ".Settings.Connection", "GetSettings", NULL,
                                                        G_VARIANT_TYPE ("(a{sa{sv}})"), G_DBUS_CALL_FLAGS_NONE, 2000,
                                                        NULL, NULL);
  if (!s)
    return FALSE;
  g_autoptr (GVariant) all = g_variant_get_child_value (s, 0);
  g_autoptr (GVariant) ipv4 = g_variant_lookup_value (all, "ipv4", G_VARIANT_TYPE ("a{sv}"));
  const char *method = NULL;
  return ipv4 && g_variant_lookup (ipv4, "method", "&s", &method) && !g_strcmp0 (method, "shared");
}

static void
nm_classify (void)
{
  du_ifaces_clear_classes (d.ifaces);
  g_autoptr (GVariant) v = g_dbus_connection_call_sync (d.sys, NM, NM_PATH, NM, "GetDevices", NULL,
                                                        G_VARIANT_TYPE ("(ao)"), G_DBUS_CALL_FLAGS_NONE, 2000, NULL,
                                                        NULL);
  if (!v)
    return;
  g_autoptr (GVariantIter) it = NULL;
  const char *path;
  g_variant_get (v, "(ao)", &it);
  while (g_variant_iter_next (it, "&o", &path)) {
    g_autoptr (GVariant) all = NULL;
    g_autoptr (GVariant) r = g_dbus_connection_call_sync (d.sys, NM, path, "org.freedesktop.DBus.Properties",
                                                          "GetAll", g_variant_new ("(s)", NM_DEVICE),
                                                          G_VARIANT_TYPE ("(a{sv})"), G_DBUS_CALL_FLAGS_NONE, 2000,
                                                          NULL, NULL);
    if (!r)
      continue;
    all = g_variant_get_child_value (r, 0);
    const char *iface = "", *ip = "", *active = NULL;
    guint32 type = 0;
    g_variant_lookup (all, "Interface", "&s", &iface);
    g_variant_lookup (all, "IpInterface", "&s", &ip);
    g_variant_lookup (all, "DeviceType", "u", &type);
    g_variant_lookup (all, "ActiveConnection", "&o", &active);
    const char *name = *ip ? ip : iface;
    if (!*name)
      continue;
    gboolean shared = nm_shared (active);
    switch (type) {
    case NM_WIFI: {
      g_autoptr (GVariant) mode = nm_get (path, NM_DEVICE ".Wireless", "Mode");
      gboolean ap = mode && g_variant_is_of_type (mode, G_VARIANT_TYPE_UINT32) && g_variant_get_uint32 (mode) ==
                    NM_MODE_AP;
      if (ap || shared)
        du_ifaces_set_class (d.ifaces, name, TRUE, DU_IF_DOWNSTREAM, DU_NET_WIFI, DU_APP_TETHERING);
      else
        du_ifaces_set_class (d.ifaces, name, TRUE, DU_IF_UPLINK, DU_NET_WIFI, NULL);
      break;
    }
    case NM_MODEM:
      /* the modem's control port (Interface) carries no IP; its data interface is IpInterface */
      if (*ip)
        du_ifaces_set_class (d.ifaces, ip, TRUE, DU_IF_UPLINK, DU_NET_MOBILE, NULL);
      break;
    case NM_ETHERNET:
      if (shared)
        du_ifaces_set_class (d.ifaces, name, TRUE, DU_IF_DOWNSTREAM, DU_NET_WIRED, DU_APP_TETHERING);
      else
        du_ifaces_set_class (d.ifaces, name, TRUE, DU_IF_UPLINK, DU_NET_WIRED, NULL);
      break;
    case NM_TUN:
    case NM_WIREGUARD:
      du_ifaces_set_class (d.ifaces, name, TRUE, DU_IF_VPN, DU_NET_WIRED, NULL);
      break;
    default:
      /* another kind with a shared connection (a USB gadget's): tethering; the rest as sysfs says */
      if (shared)
        du_ifaces_set_class (d.ifaces, name, TRUE, DU_IF_DOWNSTREAM, DU_NET_WIRED, DU_APP_TETHERING);
      break;
    }
  }
}

static gboolean
net_changed_later (gpointer data)
{
  d.net_later = 0;
  /* the traffic so far on the interfaces as they were, then their new roles */
  take_reading ("network");
  nm_classify ();
  du_ifaces_scan (d.ifaces);
  return G_SOURCE_REMOVE;
}

static void
on_nm_signal (GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *signal,
              GVariant *params, gpointer data)
{
  /* a burst of them comes at once: one look a second later */
  if (d.net_later)
    g_source_remove (d.net_later);
  d.net_later = g_timeout_add_seconds (1, net_changed_later, NULL);
}

/* ---- the active session: its screen and the app in front ---- */

static void
set_screen_off (gboolean off)
{
  if (off == d.screen_off)
    return;
  /* what came while the screen was as it was, then the new state */
  take_reading (off ? "the screen went off" : "the screen came on");
  d.screen_off = off;
  if (off)
    flush ("the screen went off");
  schedule ();
}

static void
set_front (const char *app)
{
  if (!g_strcmp0 (app && *app ? app : NULL, d.front_app))
    return;
  take_reading ("another app in front");
  g_free (d.front_app);
  d.front_app = app && *app ? g_strdup (app) : NULL;
}

static void
on_active_changed (GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *signal,
                   GVariant *params, gpointer data)
{
  gboolean active;
  if (g_variant_is_of_type (params, G_VARIANT_TYPE ("(b)"))) {
    g_variant_get (params, "(b)", &active);
    set_screen_off (active);
  }
}

static void
on_get_active (GObject *src, GAsyncResult *res, gpointer data)
{
  g_autoptr (GVariant) v = g_dbus_connection_call_finish (G_DBUS_CONNECTION (src), res, NULL);
  gboolean active = FALSE;
  if (v)
    g_variant_get (v, "(b)", &active);
  set_screen_off (active);
}

static void
on_ss_appeared (GDBusConnection *c, const char *name, const char *owner, gpointer data)
{
  g_dbus_connection_call (c, "org.gnome.ScreenSaver", "/org/gnome/ScreenSaver", "org.gnome.ScreenSaver", "GetActive",
                          NULL, G_VARIANT_TYPE ("(b)"), G_DBUS_CALL_FLAGS_NONE, 2000, NULL, on_get_active, NULL);
}

static void
on_ss_vanished (GDBusConnection *c, const char *name, gpointer data)
{
  /* no shell: nobody says the screen is off, so it counts as on (the timer runs) */
  set_screen_off (FALSE);
}

static void
on_shell_props (GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *signal,
                GVariant *params, gpointer data)
{
  const char *which, *app;
  g_autoptr (GVariant) changed = NULL;
  if (!g_variant_is_of_type (params, G_VARIANT_TYPE ("(sa{sv}as)")))
    return;
  g_variant_get (params, "(&s@a{sv}@as)", &which, &changed, NULL);
  if (g_variant_lookup (changed, "FocusedApp", "&s", &app))
    set_front (app);
}

static void
on_get_front (GObject *src, GAsyncResult *res, gpointer data)
{
  g_autoptr (GVariant) v = g_dbus_connection_call_finish (G_DBUS_CONNECTION (src), res, NULL);
  g_autoptr (GVariant) inner = NULL;
  if (v)
    g_variant_get (v, "(v)", &inner);
  set_front (inner && g_variant_is_of_type (inner, G_VARIANT_TYPE_STRING) ? g_variant_get_string (inner, NULL) : NULL);
}

static void
on_shell_appeared (GDBusConnection *c, const char *name, const char *owner, gpointer data)
{
  g_dbus_connection_call (c, "vibeos.Shell", "/vibeos/Shell", "org.freedesktop.DBus.Properties", "Get",
                          g_variant_new ("(ss)", "vibeos.Shell", "FocusedApp"), G_VARIANT_TYPE ("(v)"),
                          G_DBUS_CALL_FLAGS_NONE, 2000, NULL, on_get_front, NULL);
}

static void
on_shell_vanished (GDBusConnection *c, const char *name, gpointer data)
{
  set_front (NULL);
}

static void
session_drop (void)
{
  if (!d.sess)
    return;
  g_clear_handle_id (&d.ss_watch, g_bus_unwatch_name);
  g_clear_handle_id (&d.shell_watch, g_bus_unwatch_name);
  if (d.ss_sub)
    g_dbus_connection_signal_unsubscribe (d.sess, d.ss_sub);
  if (d.shell_sub)
    g_dbus_connection_signal_unsubscribe (d.sess, d.shell_sub);
  d.ss_sub = d.shell_sub = 0;
  g_clear_object (&d.sess);
  d.sess_uid = (uid_t) -1;
  set_front (NULL);
  set_screen_off (FALSE);
}

static void
on_sess_closed (GDBusConnection *c, gboolean remote, GError *err, gpointer data)
{
  g_message ("the session bus of uid %u closed", d.sess_uid);
  session_drop ();
}

/* the user of the active session on seat0, or -1 */
static uid_t
active_uid (void)
{
  g_autoptr (GVariant) v = g_dbus_connection_call_sync (
    d.sys, "org.freedesktop.login1", "/org/freedesktop/login1/seat/seat0", "org.freedesktop.DBus.Properties", "Get",
    g_variant_new ("(ss)", "org.freedesktop.login1.Seat", "ActiveSession"), G_VARIANT_TYPE ("(v)"),
    G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL);
  g_autoptr (GVariant) sv = NULL, uv = NULL;
  const char *path = NULL;
  guint32 uid;
  if (!v)
    return (uid_t) -1;
  g_variant_get (v, "(v)", &sv);
  if (!g_variant_is_of_type (sv, G_VARIANT_TYPE ("(so)")))
    return (uid_t) -1;
  g_variant_get (sv, "(&s&o)", NULL, &path);
  if (!path || !strcmp (path, "/"))
    return (uid_t) -1;
  g_autoptr (GVariant) u = g_dbus_connection_call_sync (
    d.sys, "org.freedesktop.login1", path, "org.freedesktop.DBus.Properties", "Get",
    g_variant_new ("(ss)", "org.freedesktop.login1.Session", "User"), G_VARIANT_TYPE ("(v)"), G_DBUS_CALL_FLAGS_NONE,
    2000, NULL, NULL);
  if (!u)
    return (uid_t) -1;
  g_variant_get (u, "(v)", &uv);
  if (!g_variant_is_of_type (uv, G_VARIANT_TYPE ("(uo)")))
    return (uid_t) -1;
  g_variant_get (uv, "(u&o)", &uid, NULL);
  return uid;
}

/* A user's bus takes only that user: connected to with it as the effective uid (the peer credentials are the
 * connect ()'s, and EXTERNAL sends geteuid ()), as the sleep daemon does */
static GDBusConnection *
connect_as (uid_t uid, GError **err)
{
  g_autofree char *addr = g_strdup_printf ("unix:path=/run/user/%u/bus", uid);
  if (setresuid ((uid_t) -1, uid, (uid_t) -1) < 0) {
    int e = errno;
    g_set_error (err, G_IO_ERROR, g_io_error_from_errno (e), "seteuid %u: %s", uid, g_strerror (e));
    return NULL;
  }
  GDBusConnection *c = g_dbus_connection_new_for_address_sync (
    addr, G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION, NULL, NULL,
    err);
  if (setresuid ((uid_t) -1, 0, (uid_t) -1) < 0)
    g_error ("cannot become root again: %s", g_strerror (errno));
  return c;
}

/* where the user's apps are: their own, Flatpak's, the system's */
static void
user_data_dirs (uid_t uid)
{
  struct passwd *pw = getpwuid (uid);
  g_autoptr (GPtrArray) dirs = g_ptr_array_new_with_free_func (g_free);
  if (pw && pw->pw_dir) {
    g_ptr_array_add (dirs, g_build_filename (pw->pw_dir, ".local", "share", NULL));
    g_ptr_array_add (dirs, g_build_filename (pw->pw_dir, ".local", "share", "flatpak", "exports", "share", NULL));
  }
  g_ptr_array_add (dirs, g_strdup ("/var/lib/flatpak/exports/share"));
  g_ptr_array_add (dirs, g_strdup ("/usr/local/share"));
  g_ptr_array_add (dirs, g_strdup ("/usr/share"));
  g_ptr_array_add (dirs, NULL);
  du_apps_set_data_dirs (d.apps, (const char *const *) dirs->pdata);
}

static gboolean
session_check (gpointer data)
{
  d.session_later = 0;
  uid_t uid = active_uid ();
  if (d.sess && uid == d.sess_uid)
    return G_SOURCE_REMOVE;
  session_drop ();
  if (uid == (uid_t) -1)
    return G_SOURCE_REMOVE;
  user_data_dirs (uid);
  g_autoptr (GError) err = NULL;
  d.sess = connect_as (uid, &err);
  if (!d.sess) {
    g_debug ("the session bus of uid %u: %s", uid, err->message);
    /* the session's bus comes a moment after logind's session: again in a while */
    d.session_later = g_timeout_add_seconds (5, session_check, NULL);
    return G_SOURCE_REMOVE;
  }
  d.sess_uid = uid;
  g_dbus_connection_set_exit_on_close (d.sess, FALSE);
  g_signal_connect (d.sess, "closed", G_CALLBACK (on_sess_closed), NULL);
  d.ss_sub = g_dbus_connection_signal_subscribe (d.sess, "org.gnome.ScreenSaver", "org.gnome.ScreenSaver",
                                                 "ActiveChanged", "/org/gnome/ScreenSaver", NULL,
                                                 G_DBUS_SIGNAL_FLAGS_NONE, on_active_changed, NULL, NULL);
  d.ss_watch = g_bus_watch_name_on_connection (d.sess, "org.gnome.ScreenSaver", G_BUS_NAME_WATCHER_FLAGS_NONE,
                                               on_ss_appeared, on_ss_vanished, NULL, NULL);
  d.shell_sub = g_dbus_connection_signal_subscribe (d.sess, "vibeos.Shell", "org.freedesktop.DBus.Properties",
                                                    "PropertiesChanged", "/vibeos/Shell", "vibeos.Shell",
                                                    G_DBUS_SIGNAL_FLAGS_NONE, on_shell_props, NULL, NULL);
  d.shell_watch = g_bus_watch_name_on_connection (d.sess, "vibeos.Shell", G_BUS_NAME_WATCHER_FLAGS_NONE,
                                                  on_shell_appeared, on_shell_vanished, NULL, NULL);
  g_message ("following the screen of uid %u", uid);
  return G_SOURCE_REMOVE;
}

static void
on_seat_changed (GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *signal,
                 GVariant *params, gpointer data)
{
  if (!d.session_later)
    d.session_later = g_timeout_add (500, session_check, NULL);
}

static void
on_logind (GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *signal,
           GVariant *params, gpointer data)
{
  gboolean start;
  if (!g_variant_is_of_type (params, G_VARIANT_TYPE ("(b)")))
    return;
  g_variant_get (params, "(b)", &start);
  if (!start)
    return;
  take_reading (signal);
  flush (signal);
}

/* ---- D-Bus ---- */

static gboolean
caller_allowed (const char *sender)
{
  if (d.serve)
    return TRUE;
  g_autoptr (GVariant) v = g_dbus_connection_call_sync (d.sys, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                                        "org.freedesktop.DBus", "GetConnectionUnixUser",
                                                        g_variant_new ("(s)", sender), G_VARIANT_TYPE ("(u)"),
                                                        G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL);
  guint32 uid;
  if (!v)
    return FALSE;
  g_variant_get (v, "(u)", &uid);
  if (uid == 0)
    return TRUE;
  uid_t active = d.sess_uid != (uid_t) -1 ? d.sess_uid : active_uid ();
  return uid == active;
}

static gboolean
parse_net (GDBusMethodInvocation *call, const char *name, DuNet *net)
{
  if (du_net_parse (name, net))
    return TRUE;
  g_dbus_method_invocation_return_error (call, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS, "no network \"%s\"", name);
  return FALSE;
}

static gboolean
parse_range (GDBusMethodInvocation *call, const char *a, const char *b, GDate *first, GDate *last)
{
  if (!du_day_parse (a, first) || !du_day_parse (b, last) || g_date_compare (first, last) > 0 ||
      g_date_days_between (first, last) >= RANGE_DAYS) {
    g_dbus_method_invocation_return_error (call, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS,
                                           "not a span of days: %s to %s", a, b);
    return FALSE;
  }
  return TRUE;
}

typedef struct {
  const char *app;
  DuCounts   *c;
} Row;

static int
by_bytes (gconstpointer a, gconstpointer b)
{
  const Row *x = a, *y = b;
  guint64 p = du_counts_all (x->c), q = du_counts_all (y->c);
  return p > q ? -1 : p < q ? 1 : strcmp (x->app, y->app);
}

static GVariant *
usage_reply (DuNet net, const GDate *first, const GDate *last)
{
  g_autoptr (GHashTable) apps = NULL;
  g_autoptr (GArray) days = NULL;
  DuCounts total;
  du_store_usage (d.store, net, first, last, &apps, &days, &total);
  g_autoptr (GArray) rows = g_array_new (FALSE, FALSE, sizeof (Row));
  GHashTableIter it;
  Row r;
  g_hash_table_iter_init (&it, apps);
  while (g_hash_table_iter_next (&it, (gpointer *) &r.app, (gpointer *) &r.c))
    if (du_counts_all (r.c))
      g_array_append_val (rows, r);
  g_array_sort (rows, by_bytes);
  GVariantBuilder ab, db;
  g_variant_builder_init (&ab, G_VARIANT_TYPE ("a(stttt)"));
  for (guint i = 0; i < rows->len; i++) {
    Row *x = &g_array_index (rows, Row, i);
    g_variant_builder_add (&ab, "(stttt)", x->app, x->c->rx_fg, x->c->tx_fg, x->c->rx_bg, x->c->tx_bg);
  }
  g_variant_builder_init (&db, G_VARIANT_TYPE ("a(stt)"));
  GDate day = *first;
  for (guint i = 0; i < days->len; i++, g_date_add_days (&day, 1)) {
    DuCounts *c = &g_array_index (days, DuCounts, i);
    g_autofree char *s = du_day_format (&day);
    g_variant_builder_add (&db, "(stt)", s, du_counts_rx (c), du_counts_tx (c));
  }
  return g_variant_new ("(tta(stttt)a(stt))", du_counts_rx (&total), du_counts_tx (&total), &ab, &db);
}

static void
method_call (GDBusConnection *conn, const char *sender, const char *path, const char *iface, const char *method,
             GVariant *params, GDBusMethodInvocation *call, gpointer data)
{
  if (!caller_allowed (sender)) {
    g_dbus_method_invocation_return_error (call, G_DBUS_ERROR, G_DBUS_ERROR_ACCESS_DENIED,
                                           "only the active session's user may ask");
    return;
  }
  const char *netname = NULL;
  DuNet net;
  GDate today;
  du_day_today (&today);

  if (!strcmp (method, "GetPolicy")) {
    g_variant_get (params, "(&s)", &netname);
    if (!parse_net (call, netname, &net))
      return;
    GVariantBuilder b;
    g_variant_builder_init (&b, G_VARIANT_TYPE ("a{sv}"));
    g_variant_builder_add (&b, "{sv}", "cycle-day", g_variant_new_uint32 (policy_day (net)));
    g_variant_builder_add (&b, "{sv}", "warning", g_variant_new_uint64 (policy_bytes (net, "warning")));
    g_variant_builder_add (&b, "{sv}", "limit", g_variant_new_uint64 (policy_bytes (net, "limit")));
    g_dbus_method_invocation_return_value (call, g_variant_new ("(a{sv})", &b));
  } else if (!strcmp (method, "SetPolicy")) {
    g_autoptr (GVariant) policy = NULL;
    g_variant_get (params, "(&s@a{sv})", &netname, &policy);
    if (!parse_net (call, netname, &net))
      return;
    guint32 day;
    guint64 bytes;
    const char *group = du_net_name (net);
    if (g_variant_lookup (policy, "cycle-day", "u", &day)) {
      if (day < DU_CYCLE_DAY_MIN || day > DU_CYCLE_DAY_MAX) {
        g_dbus_method_invocation_return_error (call, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS, "no day %u", day);
        return;
      }
      g_key_file_set_integer (d.policy, group, "cycle-day", (int) day);
    }
    /* a threshold set again is told again when reached, in this cycle too */
    static const char *const KINDS[] = { "warning", "limit" };
    for (guint i = 0; i < G_N_ELEMENTS (KINDS); i++)
      if (g_variant_lookup (policy, KINDS[i], "t", &bytes)) {
        g_key_file_set_uint64 (d.policy, group, KINDS[i], bytes);
        g_autofree char *key = g_strdup_printf ("%s-%s", group, KINDS[i]);
        g_key_file_remove_key (d.policy, "notified", key, NULL);
      }
    policy_save ();
    g_dbus_method_invocation_return_value (call, NULL);
    check_thresholds ();
  } else if (!strcmp (method, "GetCycles")) {
    guint32 count;
    g_variant_get (params, "(&su)", &netname, &count);
    if (!parse_net (call, netname, &net))
      return;
    GDate first, last, start;
    gboolean any = du_store_first_day (d.store, net, &start);
    du_cycle_of (&today, policy_day (net), &first, &last);
    GVariantBuilder b;
    g_variant_builder_init (&b, G_VARIANT_TYPE ("a(ss)"));
    for (guint i = 0; i < MAX (count, 1u); i++) {
      g_autofree char *a = du_day_format (&first), *z = du_day_format (&last);
      g_variant_builder_add (&b, "(ss)", a, z);
      if (!any || g_date_compare (&first, &start) <= 0)
        break;
      GDate pf, pl;
      du_cycle_before (&first, policy_day (net), &pf, &pl);
      first = pf;
      last = pl;
    }
    g_dbus_method_invocation_return_value (call, g_variant_new ("(a(ss))", &b));
    du_store_trim (d.store, &today);
  } else if (!strcmp (method, "GetUsage")) {
    const char *a, *z;
    GDate first, last;
    g_variant_get (params, "(&s&s&s)", &netname, &a, &z);
    if (!parse_net (call, netname, &net) || !parse_range (call, a, z, &first, &last))
      return;
    g_dbus_method_invocation_return_value (call, usage_reply (net, &first, &last));
    du_store_trim (d.store, &today);
  } else if (!strcmp (method, "GetAppUsage")) {
    const char *app, *a, *z;
    GDate first, last;
    g_variant_get (params, "(&s&s&s&s)", &netname, &app, &a, &z);
    if (!parse_net (call, netname, &net) || !parse_range (call, a, z, &first, &last))
      return;
    g_autoptr (GArray) days = NULL;
    GVariantBuilder b;
    g_variant_builder_init (&b, G_VARIANT_TYPE ("a(stttt)"));
    if (!strcmp (app, DU_APP_SYSTEM)) {
      /* the system's figure is made up each day from the others (du_store_usage): each day's on its own */
      GDate day = first;
      for (; g_date_compare (&day, &last) <= 0; g_date_add_days (&day, 1)) {
        g_autoptr (GHashTable) apps = NULL;
        du_store_usage (d.store, net, &day, &day, &apps, NULL, NULL);
        DuCounts *c = g_hash_table_lookup (apps, DU_APP_SYSTEM);
        DuCounts zero = { 0 };
        if (!c)
          c = &zero;
        g_autofree char *s = du_day_format (&day);
        g_variant_builder_add (&b, "(stttt)", s, c->rx_fg, c->tx_fg, c->rx_bg, c->tx_bg);
      }
    } else {
      days = du_store_app_days (d.store, net, app, &first, &last);
      GDate day = first;
      for (guint i = 0; i < days->len; i++, g_date_add_days (&day, 1)) {
        DuCounts *c = &g_array_index (days, DuCounts, i);
        g_autofree char *s = du_day_format (&day);
        g_variant_builder_add (&b, "(stttt)", s, c->rx_fg, c->tx_fg, c->rx_bg, c->tx_bg);
      }
    }
    g_dbus_method_invocation_return_value (call, g_variant_new ("(a(stttt))", &b));
    du_store_trim (d.store, &today);
  } else if (!strcmp (method, "Refresh")) {
    take_reading ("asked");
    g_dbus_method_invocation_return_value (call, NULL);
  } else {
    g_dbus_method_invocation_return_error (call, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD, "no %s", method);
  }
}

static void
on_name_lost (GDBusConnection *c, const char *name, gpointer data)
{
  g_warning ("the bus name %s is someone else's", name);
  g_main_loop_quit (d.loop);
}

static gboolean
on_term (gpointer data)
{
  g_main_loop_quit (d.loop);
  return G_SOURCE_REMOVE;
}

/* ---- --print ---- */

static char *
size_text (guint64 bytes)
{
  return g_format_size_full (bytes, G_FORMAT_SIZE_DEFAULT);
}

static int
print_usage (void)
{
  GDate today;
  du_day_today (&today);
  for (DuNet net = 0; net < DU_N_NETS; net++) {
    GDate first, last;
    du_cycle_of (&today, policy_day (net), &first, &last);
    g_autoptr (GHashTable) apps = NULL;
    DuCounts total;
    du_store_usage (d.store, net, &first, &last, &apps, NULL, &total);
    if (!du_counts_all (&total))
      continue;
    g_autofree char *a = du_day_format (&first), *z = du_day_format (&last), *t = size_text (du_counts_all (&total));
    printf ("%s %s .. %s: %s\n", du_net_name (net), a, z, t);
    g_autoptr (GArray) rows = g_array_new (FALSE, FALSE, sizeof (Row));
    GHashTableIter it;
    Row r;
    g_hash_table_iter_init (&it, apps);
    while (g_hash_table_iter_next (&it, (gpointer *) &r.app, (gpointer *) &r.c))
      g_array_append_val (rows, r);
    g_array_sort (rows, by_bytes);
    for (guint i = 0; i < rows->len; i++) {
      Row *x = &g_array_index (rows, Row, i);
      g_autofree char *all = size_text (du_counts_all (x->c)), *rx = size_text (du_counts_rx (x->c));
      g_autofree char *tx = size_text (du_counts_tx (x->c)), *fg = size_text (x->c->rx_fg + x->c->tx_fg);
      printf ("  %-32s %10s  (in %s, out %s, in front %s)\n", x->app, all, rx, tx, fg);
    }
  }
  return 0;
}

/* ---- the start ---- */

/* seconds since the boot */
static double
uptime (void)
{
  g_autofree char *text = NULL;
  return g_file_get_contents ("/proc/uptime", &text, NULL, NULL) ? g_ascii_strtod (text, NULL) : 0;
}

int
main (int argc, char **argv)
{
  gboolean print = FALSE, unpin = FALSE, session = FALSE;
  int interval = 300;
  g_autofree char *state_dir = NULL, *run_dir = NULL, *cgroup = NULL, *pins = NULL;
  const GOptionEntry options[] = {
    { "interval", 0, 0, G_OPTION_ARG_INT, &interval, "Seconds between two readings while the screen is on", "S" },
    { "state-dir", 0, 0, G_OPTION_ARG_FILENAME, &state_dir, "The store (/var/lib/vibeos-datausage)", "DIR" },
    { "run-dir", 0, 0, G_OPTION_ARG_FILENAME, &run_dir, "This boot's readings (/run/vibeos-datausage)", "DIR" },
    { "cgroup", 0, 0, G_OPTION_ARG_FILENAME, &cgroup, "The control group counted (/sys/fs/cgroup)", "DIR" },
    { "pins", 0, 0, G_OPTION_ARG_FILENAME, &pins, "Where the counters are pinned (" PINS ")", "DIR" },
    { "print", 0, 0, G_OPTION_ARG_NONE, &print, "Print the current cycles' usage from the store", NULL },
    { "serve", 0, 0, G_OPTION_ARG_NONE, &d.serve, "Serve the store on the bus, counting nothing (tests)", NULL },
    { "session", 0, 0, G_OPTION_ARG_NONE, &session, "With --serve: on the session bus", NULL },
    { "unpin", 0, 0, G_OPTION_ARG_NONE, &unpin, "Take the pinned counters away", NULL },
    { NULL }
  };
  setlocale (LC_ALL, "");
  g_autoptr (GOptionContext) ctx = g_option_context_new ("- data usage per app");
  g_autoptr (GError) error = NULL;
  g_option_context_add_main_entries (ctx, options, NULL);
  if (!g_option_context_parse (ctx, &argc, &argv, &error)) {
    g_printerr ("%s\n", error->message);
    return 2;
  }
  if (unpin) {
    if (!du_bpf_unpin (pins ? pins : PINS, &error)) {
      g_printerr ("%s\n", error->message);
      return 1;
    }
    return 0;
  }
  d.interval = (guint) CLAMP (interval, 10, 3600);
  d.state_dir = g_strdup (state_dir ? state_dir : "/var/lib/vibeos-datausage");
  d.run_dir = g_strdup (run_dir ? run_dir : "/run/vibeos-datausage");
  d.store = du_store_new (d.state_dir);
  d.policy = g_key_file_new ();
  d.policy_path = g_build_filename (d.state_dir, "policy.ini", NULL);
  g_key_file_load_from_file (d.policy, d.policy_path, G_KEY_FILE_KEEP_COMMENTS, NULL);
  if (print)
    return print_usage ();

  d.loop = g_main_loop_new (NULL, FALSE);
  d.sys = g_bus_get_sync (d.serve && session ? G_BUS_TYPE_SESSION : G_BUS_TYPE_SYSTEM, NULL, &error);
  if (!d.sys) {
    g_printerr ("no bus: %s\n", error->message);
    return 1;
  }
  g_mkdir_with_parents (d.state_dir, 0755);
  if (!d.serve) {
    g_mkdir_with_parents (d.run_dir, 0755);
    const char *const none[] = { "/usr/local/share", "/usr/share", NULL };
    /* --cgroup is where the counting starts; the control groups' names are always the whole tree's */
    d.apps = du_apps_new ("/proc", "/sys/fs/cgroup", none);
    g_autofree char *readings = g_build_filename (d.run_dir, "interfaces", NULL);
    /* started with the boot (its first minutes): an interface's traffic since it came up is counted */
    d.ifaces = du_ifaces_new ("/sys/class/net", readings, uptime () < 600);
    d.bpf = du_bpf_new (cgroup ? cgroup : "/sys/fs/cgroup", pins ? pins : PINS, DU_BPF_DEFAULT, new_process, NULL,
                        &error);
    if (!d.bpf)
      g_warning ("the kernel counts no app's traffic (only the interfaces' totals are kept): %s", error->message);
    g_clear_error (&error);
    /* NetworkManager's devices, logind's sleeps and sessions */
    static const char *const NM_SIGNALS[][2] = { { NM, "StateChanged" }, { NM, "DeviceAdded" },
                                                 { NM, "DeviceRemoved" }, { NM_DEVICE, "StateChanged" } };
    for (guint i = 0; i < G_N_ELEMENTS (NM_SIGNALS); i++)
      g_dbus_connection_signal_subscribe (d.sys, NM, NM_SIGNALS[i][0], NM_SIGNALS[i][1], NULL, NULL,
                                          G_DBUS_SIGNAL_FLAGS_NONE, on_nm_signal, NULL, NULL);
    g_dbus_connection_signal_subscribe (d.sys, "org.freedesktop.login1", "org.freedesktop.login1.Manager",
                                        "PrepareForSleep", "/org/freedesktop/login1", NULL, G_DBUS_SIGNAL_FLAGS_NONE,
                                        on_logind, NULL, NULL);
    g_dbus_connection_signal_subscribe (d.sys, "org.freedesktop.login1", "org.freedesktop.login1.Manager",
                                        "PrepareForShutdown", "/org/freedesktop/login1", NULL,
                                        G_DBUS_SIGNAL_FLAGS_NONE, on_logind, NULL, NULL);
    g_dbus_connection_signal_subscribe (d.sys, "org.freedesktop.login1", "org.freedesktop.DBus.Properties",
                                        "PropertiesChanged", "/org/freedesktop/login1/seat/seat0", NULL,
                                        G_DBUS_SIGNAL_FLAGS_NONE, on_seat_changed, NULL, NULL);
    nm_classify ();
    du_ifaces_scan (d.ifaces);
    session_check (NULL);
    take_reading ("the start");
    du_day_today (&d.day);
    GDate today = d.day;
    du_store_prune (d.store, &today, KEEP_MONTHS);
  }
  d.node = g_dbus_node_info_new_for_xml (introspection_xml, NULL);
  static const GDBusInterfaceVTable vtable = { method_call, NULL, NULL, { NULL } };
  if (!g_dbus_connection_register_object (d.sys, OBJECT_PATH, d.node->interfaces[0], &vtable, NULL, NULL, &error)) {
    g_printerr ("%s\n", error->message);
    return 1;
  }
  g_bus_own_name_on_connection (d.sys, BUS_NAME, G_BUS_NAME_OWNER_FLAGS_NONE, NULL, on_name_lost, NULL, NULL);
  d.last_flush = g_get_monotonic_time ();
  schedule ();
  g_unix_signal_add (SIGTERM, on_term, NULL);
  g_unix_signal_add (SIGINT, on_term, NULL);
  g_main_loop_run (d.loop);

  take_reading ("the end");
  flush ("the end");
  g_clear_pointer (&d.bpf, du_bpf_free);
  return 0;
}
