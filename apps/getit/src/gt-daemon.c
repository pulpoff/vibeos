/* vibeos-getit-daemon: Getit's downloads with the app closed.
 *
 * The libtorrent session lives here, not in the app: the app is a window onto it over D-Bus (vibeos.Getit.Daemon,
 * /vibeos/Getit/Daemon, vibeos.Getit.Daemon1 below), so closing the window never stops a download. The bus starts the
 * daemon when the app first calls it (vibeos-getit-daemon.service, a user unit), and it stays while a torrent is
 * downloading or seeding, or the app is open; 30 s after neither it saves everything and exits.
 *
 * While torrents are active a notification says how the downloads go (how many, the progress of all, the speeds),
 * with Pause all and Quit, as Flud's notification does; a tap opens the app. A finished download has a notification
 * of its own (Settings: Notify when finished).
 *
 * The settings (vibeos.Getit) are followed as they change. Three of them pause the whole session while their
 * condition holds, each torrent keeping its own state: Wi-Fi only (NetworkManager's primary connection is not Wi-Fi
 * or a cable), Only while charging and Pause at low battery (UPower). Keep awake while downloading (off by default)
 * holds a logind sleep inhibitor while a torrent downloads, so a phone left alone does not suspend under it.
 *
 * At login (vibeos-getit-login.service) `vibeos-getit-daemon --login` starts the daemon only when torrents were left
 * going and Resume at login is on; otherwise it exits at once without loading libtorrent's session.
 *
 * GETIT_STATE_DIR moves the state (the tests); G_MESSAGES_DEBUG=vibeos-getit tells what it does. */
#include "gt-engine.h"
#include "gt-format.h"

#include <gio/gio.h>
#include <gio/gunixfdlist.h>
#include <glib-unix.h>
#include <glib/gi18n.h>
#include <glib/gstdio.h>
#include <locale.h>
#include <string.h>
#include <unistd.h>

#define BUS_NAME     "vibeos.Getit.Daemon"
#define OBJECT_PATH  "/vibeos/Getit/Daemon"
#define INTERFACE    "vibeos.Getit.Daemon1"
#define APP_ID       "vibeos.Getit"
#define IDLE_SECONDS 30
#define NOTIFY_SECONDS 2

static const char introspection[] =
  "<node>"
  " <interface name='" INTERFACE "'>"
  "  <method name='Inspect'><arg direction='in' type='ay' name='torrent'/>"
  "   <arg direction='out' type='a{sv}' name='info'/></method>"
  "  <method name='Add'><arg direction='in' type='ay' name='torrent'/><arg direction='in' type='a{sv}' name='options'/>"
  "   <arg direction='out' type='s' name='id'/></method>"
  "  <method name='AddMagnet'><arg direction='in' type='s' name='uri'/><arg direction='in' type='a{sv}' name='options'/>"
  "   <arg direction='in' type='b' name='preview'/><arg direction='out' type='s' name='id'/></method>"
  "  <method name='Confirm'><arg direction='in' type='s' name='id'/><arg direction='in' type='a{sv}' name='options'/></method>"
  "  <method name='Cancel'><arg direction='in' type='s' name='id'/></method>"
  "  <method name='Info'><arg direction='in' type='s' name='id'/><arg direction='out' type='a{sv}' name='info'/></method>"
  "  <method name='List'><arg direction='out' type='aa{sv}' name='torrents'/></method>"
  "  <method name='Totals'><arg direction='out' type='a{sv}' name='totals'/></method>"
  "  <method name='Details'><arg direction='in' type='s' name='id'/><arg direction='out' type='a{sv}' name='details'/></method>"
  "  <method name='Files'><arg direction='in' type='s' name='id'/><arg direction='out' type='a(sttib)' name='files'/></method>"
  "  <method name='Trackers'><arg direction='in' type='s' name='id'/><arg direction='out' type='aa{sv}' name='trackers'/></method>"
  "  <method name='Peers'><arg direction='in' type='s' name='id'/><arg direction='out' type='aa{sv}' name='peers'/></method>"
  "  <method name='Pieces'><arg direction='in' type='s' name='id'/><arg direction='out' type='ay' name='pieces'/></method>"
  "  <method name='Magnet'><arg direction='in' type='s' name='id'/><arg direction='out' type='s' name='uri'/></method>"
  "  <method name='DataPath'><arg direction='in' type='s' name='id'/><arg direction='out' type='s' name='path'/></method>"
  "  <method name='Pause'><arg direction='in' type='as' name='ids'/></method>"
  "  <method name='Resume'><arg direction='in' type='as' name='ids'/></method>"
  "  <method name='PauseAll'/>"
  "  <method name='ResumeAll'/>"
  "  <method name='Remove'><arg direction='in' type='as' name='ids'/><arg direction='in' type='b' name='with_data'/></method>"
  "  <method name='Recheck'><arg direction='in' type='s' name='id'/></method>"
  "  <method name='Reannounce'><arg direction='in' type='s' name='id'/></method>"
  "  <method name='SetPriorities'><arg direction='in' type='s' name='id'/><arg direction='in' type='ai' name='priorities'/></method>"
  "  <method name='SetSequential'><arg direction='in' type='s' name='id'/><arg direction='in' type='b' name='on'/></method>"
  "  <method name='SetFirstLast'><arg direction='in' type='s' name='id'/><arg direction='in' type='b' name='on'/></method>"
  "  <method name='SetLimits'><arg direction='in' type='s' name='id'/><arg direction='in' type='i' name='down'/>"
  "   <arg direction='in' type='i' name='up'/></method>"
  "  <method name='Move'><arg direction='in' type='s' name='id'/><arg direction='in' type='s' name='path'/></method>"
  "  <method name='AddTrackers'><arg direction='in' type='s' name='id'/><arg direction='in' type='as' name='urls'/></method>"
  "  <method name='RemoveTrackers'><arg direction='in' type='s' name='id'/><arg direction='in' type='as' name='urls'/></method>"
  "  <method name='AddPeer'><arg direction='in' type='s' name='id'/><arg direction='in' type='s' name='address'/></method>"
  "  <method name='Create'><arg direction='in' type='s' name='path'/><arg direction='in' type='a{sv}' name='options'/>"
  "   <arg direction='out' type='s' name='job'/></method>"
  "  <method name='CancelCreate'><arg direction='in' type='s' name='job'/></method>"
  "  <method name='Quit'/>"
  "  <signal name='Changed'/>"
  "  <signal name='Finished'><arg type='s' name='id'/><arg type='s' name='name'/></signal>"
  "  <signal name='Error'><arg type='s' name='id'/><arg type='s' name='message'/></signal>"
  "  <signal name='Metadata'><arg type='s' name='id'/></signal>"
  "  <signal name='CreateProgress'><arg type='s' name='job'/><arg type='d' name='fraction'/></signal>"
  "  <signal name='CreateDone'><arg type='s' name='job'/><arg type='s' name='path'/><arg type='s' name='magnet'/>"
  "   <arg type='s' name='error'/></signal>"
  " </interface>"
  "</node>";

typedef struct {
  GMainLoop       *loop;
  GDBusConnection *bus, *system;
  GtEngine        *engine;
  GSettings       *settings;
  char            *state_dir;
  guint            owner_id, object_id, app_watch, idle_id, notify_id, watch_rescan;
  gboolean         app_running;
  /* what pauses the whole session: "" or "wifi", "charger", "battery" */
  const char      *waiting;
  /* NetworkManager and UPower, as last read */
  GDBusProxy      *nm, *upower, *battery;
  /* the notification */
  guint32          note_id;
  char            *note_text;
  guint            action_signal, closed_signal;
  /* the sleep inhibitor */
  int              inhibit_fd;
  gboolean         inhibit_asking;
  /* torrent creation */
  GHashTable      *jobs;          /* job id -> GCancellable */
  guint            next_job;
  /* the folder watched for .torrent files */
  GFileMonitor    *watch;
  /* the settings' strings, alive while the engine has them */
  char            *move_to;
  char           **trackers;
} Daemon;

static Daemon d;

/* ---- settings ------------------------------------------------------------------------------------------------- */

static void
read_settings (GtSettings *s)
{
  gt_settings_init_defaults (s);
  g_clear_pointer (&d.move_to, g_free);
  g_clear_pointer (&d.trackers, g_strfreev);
  s->download_limit = MAX (0, g_settings_get_int (d.settings, "download-limit")) * 1024;
  s->upload_limit = MAX (0, g_settings_get_int (d.settings, "upload-limit")) * 1024;
  s->max_connections = g_settings_get_int (d.settings, "max-connections");
  s->max_downloads = g_settings_get_int (d.settings, "max-downloads");
  s->max_seeds = g_settings_get_int (d.settings, "max-seeds");
  s->max_active = g_settings_get_int (d.settings, "max-active");
  s->add_to_top = g_settings_get_boolean (d.settings, "add-to-top");
  s->port = g_settings_get_int (d.settings, "port");
  g_autofree char *enc = g_settings_get_string (d.settings, "encryption");
  s->encryption = g_str_equal (enc, "require") ? GT_ENCRYPTION_REQUIRE
                : g_str_equal (enc, "off") ? GT_ENCRYPTION_OFF : GT_ENCRYPTION_PREFER;
  s->dht = g_settings_get_boolean (d.settings, "dht");
  s->pex = g_settings_get_boolean (d.settings, "pex");
  s->lsd = g_settings_get_boolean (d.settings, "lsd");
  s->upnp = g_settings_get_boolean (d.settings, "upnp");
  s->utp = g_settings_get_boolean (d.settings, "utp");
  s->seed = g_settings_get_boolean (d.settings, "seed");
  s->ratio_limit = g_settings_get_double (d.settings, "ratio-limit");
  s->seed_minutes = g_settings_get_int (d.settings, "seed-time-limit");
  if (g_settings_get_boolean (d.settings, "move-finished"))
    {
      d.move_to = g_settings_get_string (d.settings, "move-finished-folder");
      s->move_to = d.move_to;
    }
  d.trackers = g_settings_get_strv (d.settings, "default-trackers");
  s->trackers = (const char *const *) d.trackers;
  /* the tests: one host, no network beyond it (no DHT, local peer discovery, UPnP or NAT-PMP, whatever the settings
   * say) */
  s->listen_host = g_getenv ("GETIT_LISTEN_HOST");
  if (s->listen_host && *s->listen_host)
    s->dht = s->lsd = s->upnp = FALSE;
}

/* ---- the bus's signals ---------------------------------------------------------------------------------------- */

static void
signal_emit (const char *name, GVariant *params)
{
  if (d.bus)
    g_dbus_connection_emit_signal (d.bus, NULL, OBJECT_PATH, INTERFACE, name, params, NULL);
  else if (params)
    g_variant_unref (g_variant_ref_sink (params));
}

/* ---- the notification ----------------------------------------------------------------------------------------- */

#define NOTIFICATIONS      "org.freedesktop.Notifications"
#define NOTIFICATIONS_PATH "/org/freedesktop/Notifications"

static guint32
notify (guint32 replaces, const char *title, const char *body, const char *const *actions, guint8 urgency,
        gboolean resident)
{
  const char *none[] = { NULL };
  GVariantBuilder hints;
  g_variant_builder_init (&hints, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add (&hints, "{sv}", "desktop-entry", g_variant_new_string (APP_ID));
  g_variant_builder_add (&hints, "{sv}", "urgency", g_variant_new_byte (urgency));
  if (resident)
    g_variant_builder_add (&hints, "{sv}", "resident", g_variant_new_boolean (TRUE));
  g_autofree char *markup = g_markup_escape_text (body ? body : "", -1);
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply = g_dbus_connection_call_sync (d.bus, NOTIFICATIONS, NOTIFICATIONS_PATH, NOTIFICATIONS,
                                                            "Notify",
                                                            g_variant_new ("(susss^asa{sv}i)", _("Getit"), replaces,
                                                                           "", title, markup,
                                                                           actions ? actions : none, &hints, -1),
                                                            G_VARIANT_TYPE ("(u)"), G_DBUS_CALL_FLAGS_NONE, 3000, NULL,
                                                            &error);
  guint32 id = 0;
  if (reply)
    g_variant_get (reply, "(u)", &id);
  else
    g_debug ("notification: %s", error->message);
  return id;
}

static void
notify_close (guint32 id)
{
  if (!id || !d.bus)
    return;
  g_dbus_connection_call (d.bus, NOTIFICATIONS, NOTIFICATIONS_PATH, NOTIFICATIONS, "CloseNotification",
                          g_variant_new ("(u)", id), NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
}

static void
activate_app (const char *action, GVariant *target)
{
  GVariantBuilder params;
  g_variant_builder_init (&params, G_VARIANT_TYPE ("av"));
  if (target)
    g_variant_builder_add (&params, "v", target);
  g_autofree char *path = g_strdup ("/" APP_ID);
  g_strdelimit (path, ".", '/');
  if (action)
    g_dbus_connection_call (d.bus, APP_ID, path, "org.freedesktop.Application", "ActivateAction",
                            g_variant_new ("(sava{sv})", action, &params, NULL), NULL, G_DBUS_CALL_FLAGS_NONE, -1,
                            NULL, NULL, NULL);
  else
    {
      g_variant_builder_clear (&params);
      g_dbus_connection_call (d.bus, APP_ID, path, "org.freedesktop.Application", "Activate",
                              g_variant_new ("(a{sv})", NULL), NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
    }
}

static void quit_daemon (void);

static void
on_notification_action (GDBusConnection *bus, const char *sender, const char *path, const char *iface,
                        const char *signal, GVariant *params, gpointer data)
{
  guint32 id;
  const char *action;
  g_variant_get (params, "(u&s)", &id, &action);
  g_debug ("notification %u: %s (the progress is %u)", id, action, d.note_id);
  if (id != d.note_id)
    {
      /* a finished download's: open the app on it */
      if (g_str_has_prefix (action, "open:"))
        activate_app ("show-torrent", g_variant_new_string (action + 5));
      else if (g_str_equal (action, "default"))
        activate_app (NULL, NULL);
      return;
    }
  if (g_str_equal (action, "pause-all"))
    gt_engine_pause_all (d.engine);
  else if (g_str_equal (action, "quit"))
    quit_daemon ();
  else
    activate_app (NULL, NULL);
}

static void
on_notification_closed (GDBusConnection *bus, const char *sender, const char *path, const char *iface,
                        const char *signal, GVariant *params, gpointer data)
{
  guint32 id, reason;
  g_variant_get (params, "(uu)", &id, &reason);
  if (id == d.note_id)
    {
      /* swiped away: it comes back at the next change (Android keeps a foreground service's) */
      d.note_id = 0;
      g_clear_pointer (&d.note_text, g_free);
    }
}

static void
update_notification (void)
{
  if (!d.bus || !d.engine)
    return;
  g_autoptr (GVariant) totals = gt_engine_totals (d.engine);
  g_autoptr (GVariant) list = gt_engine_list (d.engine);
  int downloading = 0, seeding = 0, waiting = 0;
  guint64 size = 0, done = 0;
  guint32 down = 0, up = 0;
  const char *one = NULL;
  GVariantIter iter;
  GVariant *t;
  g_variant_iter_init (&iter, list);
  while ((t = g_variant_iter_next_value (&iter)))
    {
      const char *state = "", *name = "";
      guint64 s = 0, dn = 0;
      g_variant_lookup (t, "state", "&s", &state);
      g_variant_lookup (t, "name", "&s", &name);
      g_variant_lookup (t, "size", "t", &s);
      g_variant_lookup (t, "done", "t", &dn);
      if (g_str_equal (state, "downloading") || g_str_equal (state, "metadata") || g_str_equal (state, "checking"))
        {
          downloading++;
          size += s;
          done += dn;
          one = downloading == 1 ? g_intern_string (name) : NULL;
        }
      else if (g_str_equal (state, "seeding"))
        seeding++;
      else if (g_str_equal (state, "queued"))
        waiting++;
      g_variant_unref (t);
    }
  g_variant_lookup (totals, "down", "u", &down);
  g_variant_lookup (totals, "up", "u", &up);

  g_autofree char *title = NULL, *body = NULL;
  const char *pause[] = { "default", "", "pause-all", _("Pause all"), "quit", _("Quit"), NULL };
  const char *quit[] = { "default", "", "quit", _("Quit"), NULL };
  const char *const *actions = pause;
  if (downloading + seeding + waiting == 0)
    {
      notify_close (d.note_id);
      d.note_id = 0;
      g_clear_pointer (&d.note_text, g_free);
      return;
    }
  if (*d.waiting)
    {
      title = g_strdup (g_str_equal (d.waiting, "wifi") ? _("Waiting for Wi-Fi")
                        : g_str_equal (d.waiting, "charger") ? _("Waiting for the charger")
                        : _("Paused: the battery is low"));
      body = g_strdup_printf (ngettext ("%d torrent waits", "%d torrents wait", downloading + seeding + waiting),
                              downloading + seeding + waiting);
    }
  else if (downloading > 0)
    {
      g_autofree char *percent = gt_format_percent (size ? (double) done / (double) size : 0);
      g_autofree char *dspeed = gt_format_speed (down), *uspeed = gt_format_speed (up);
      title = one ? g_strdup_printf (_("Downloading %s"), one)
                  : g_strdup_printf (ngettext ("Downloading %d torrent", "Downloading %d torrents", downloading),
                                     downloading);
      /* TRANSLATORS: the notification while downloading: "45% · ↓ 1.2 MB/s · ↑ 30 kB/s" */
      body = g_strdup_printf (_("%s · ↓ %s · ↑ %s"), percent, dspeed, uspeed);
    }
  else if (seeding > 0)
    {
      g_autofree char *uspeed = gt_format_speed (up);
      title = g_strdup_printf (ngettext ("Seeding %d torrent", "Seeding %d torrents", seeding), seeding);
      body = g_strdup_printf ("↑ %s", uspeed);
    }
  else
    {
      title = g_strdup_printf (ngettext ("%d torrent queued", "%d torrents queued", waiting), waiting);
      body = g_strdup ("");
      actions = quit;
    }
  g_autofree char *text = g_strconcat (title, "\n", body, NULL);
  if (d.note_id && d.note_text && g_str_equal (text, d.note_text))
    return;
  /* low urgency: filed under the silent ones, never peeking, as Android's ongoing downloads are */
  d.note_id = notify (d.note_id, title, body, actions, 0, TRUE);
  g_free (d.note_text);
  d.note_text = g_steal_pointer (&text);
}

static void
notify_finished (const char *id, const char *name)
{
  if (!g_settings_get_boolean (d.settings, "notify-finished"))
    return;
  g_autofree char *open = g_strconcat ("open:", id, NULL);
  const char *actions[] = { "default", "", open, _("Show"), NULL };
  notify (0, _("Download finished"), name, actions, 1, FALSE);
}

/* ---- the sleep inhibitor -------------------------------------------------------------------------------------- */

static void
inhibit_answered (GObject *src, GAsyncResult *res, gpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GUnixFDList) fds = NULL;
  g_autoptr (GVariant) v = g_dbus_connection_call_with_unix_fd_list_finish (G_DBUS_CONNECTION (src), &fds, res,
                                                                             &error);
  d.inhibit_asking = FALSE;
  int fd = -1;
  if (v && fds)
    {
      gint32 index = -1;
      g_variant_get (v, "(h)", &index);
      fd = g_unix_fd_list_get (fds, index, &error);
    }
  if (fd < 0)
    g_message ("no sleep inhibitor from logind: %s", error ? error->message : "no file descriptor");
  else if (d.inhibit_fd < 0)
    {
      d.inhibit_fd = fd;
      g_debug ("sleep inhibitor held");
    }
  else
    close (fd);
}

static void
update_inhibitor (void)
{
  gboolean want = d.engine && g_settings_get_boolean (d.settings, "keep-awake") && !*d.waiting
                  && gt_engine_has_downloading (d.engine);
  if (!want && d.inhibit_fd >= 0)
    {
      close (d.inhibit_fd);
      d.inhibit_fd = -1;
      g_debug ("sleep inhibitor let go");
    }
  else if (want && d.inhibit_fd < 0 && !d.inhibit_asking && d.system)
    {
      d.inhibit_asking = TRUE;
      g_dbus_connection_call_with_unix_fd_list (d.system, "org.freedesktop.login1", "/org/freedesktop/login1",
                                                "org.freedesktop.login1.Manager", "Inhibit",
                                                g_variant_new ("(ssss)", "sleep", _("Getit"),
                                                               _("Downloading torrents"), "block"),
                                                G_VARIANT_TYPE ("(h)"), G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL,
                                                inhibit_answered, NULL);
    }
}

/* ---- Wi-Fi only, the charger, the battery --------------------------------------------------------------------- */

static gboolean
on_wifi_or_cable (void)
{
  if (!d.nm || !g_dbus_proxy_get_name_owner (d.nm))
    return TRUE;   /* no NetworkManager: nothing says it is mobile data */
  g_autoptr (GVariant) type = g_dbus_proxy_get_cached_property (d.nm, "PrimaryConnectionType");
  const char *t = type ? g_variant_get_string (type, NULL) : "";
  if (g_str_equal (t, "802-11-wireless") || g_str_equal (t, "802-3-ethernet"))
    return TRUE;
  if (g_str_equal (t, "vpn") || g_str_equal (t, "wireguard"))
    {
      /* a VPN over what? NetworkManager's metered says whether it is over mobile data */
      g_autoptr (GVariant) metered = g_dbus_proxy_get_cached_property (d.nm, "Metered");
      guint32 m = metered ? g_variant_get_uint32 (metered) : 0;
      return m != 1 && m != 3;
    }
  return FALSE;
}

static void
read_power (gboolean *on_battery, double *percent)
{
  *on_battery = FALSE;
  *percent = 100;
  if (d.upower && g_dbus_proxy_get_name_owner (d.upower))
    {
      g_autoptr (GVariant) v = g_dbus_proxy_get_cached_property (d.upower, "OnBattery");
      *on_battery = v && g_variant_get_boolean (v);
    }
  if (d.battery && g_dbus_proxy_get_name_owner (d.battery))
    {
      g_autoptr (GVariant) present = g_dbus_proxy_get_cached_property (d.battery, "IsPresent");
      g_autoptr (GVariant) p = g_dbus_proxy_get_cached_property (d.battery, "Percentage");
      if (present && g_variant_get_boolean (present) && p)
        *percent = g_variant_get_double (p);
    }
}

static void
update_waiting (void)
{
  const char *was = d.waiting;
  gboolean on_battery;
  double percent;
  read_power (&on_battery, &percent);
  int limit = g_settings_get_int (d.settings, "battery-limit");
  if (g_settings_get_boolean (d.settings, "wifi-only") && !on_wifi_or_cable ())
    d.waiting = "wifi";
  else if (g_settings_get_boolean (d.settings, "only-charging") && on_battery)
    d.waiting = "charger";
  else if (limit > 0 && on_battery && percent < limit)
    d.waiting = "battery";
  else
    d.waiting = "";
  if (d.engine)
    gt_engine_set_session_paused (d.engine, *d.waiting != '\0');
  if (!g_str_equal (was, d.waiting))
    {
      g_debug ("waiting: '%s'", d.waiting);
      signal_emit ("Changed", NULL);
      update_notification ();
      update_inhibitor ();
    }
}

static void
on_props_changed (GDBusProxy *proxy, GVariant *changed, GStrv invalidated, gpointer data)
{
  update_waiting ();
}

static void
on_owner_changed (GObject *proxy, GParamSpec *pspec, gpointer data)
{
  update_waiting ();
}

static GDBusProxy *
system_proxy (const char *name, const char *path, const char *iface)
{
  if (!d.system)
    return NULL;
  GDBusProxy *p = g_dbus_proxy_new_sync (d.system, G_DBUS_PROXY_FLAGS_DO_NOT_AUTO_START, NULL, name, path, iface,
                                         NULL, NULL);
  if (p)
    {
      g_signal_connect (p, "g-properties-changed", G_CALLBACK (on_props_changed), NULL);
      g_signal_connect (p, "notify::g-name-owner", G_CALLBACK (on_owner_changed), NULL);
    }
  return p;
}

/* ---- staying alive -------------------------------------------------------------------------------------------- */

static void
quit_daemon (void)
{
  g_debug ("quitting");
  g_main_loop_quit (d.loop);
}

static gboolean
on_idle_timeout (gpointer data)
{
  d.idle_id = 0;
  if (!d.app_running && !gt_engine_has_active (d.engine) && g_hash_table_size (d.jobs) == 0)
    quit_daemon ();
  return G_SOURCE_REMOVE;
}

static void
check_idle (void)
{
  gboolean idle = !d.app_running && !gt_engine_has_active (d.engine) && g_hash_table_size (d.jobs) == 0;
  if (idle && !d.idle_id)
    d.idle_id = g_timeout_add_seconds (IDLE_SECONDS, on_idle_timeout, NULL);
  else if (!idle && d.idle_id)
    g_clear_handle_id (&d.idle_id, g_source_remove);
}

static gboolean
on_notify_tick (gpointer data)
{
  update_notification ();
  update_inhibitor ();
  check_idle ();
  if (g_settings_get_boolean (d.settings, "quit-when-done") && !gt_engine_has_downloading (d.engine))
    {
      g_autoptr (GVariant) totals = gt_engine_totals (d.engine);
      int finished = 0;
      g_variant_lookup (totals, "finished", "i", &finished);
      if (finished > 0 && !d.app_running)
        {
          g_message ("every download finished: quitting (Quit when done)");
          gt_engine_pause_all (d.engine);
          quit_daemon ();
        }
    }
  return G_SOURCE_CONTINUE;
}

static void
on_app_appeared (GDBusConnection *bus, const char *name, const char *owner, gpointer data)
{
  d.app_running = TRUE;
  check_idle ();
}

static void
on_app_vanished (GDBusConnection *bus, const char *name, gpointer data)
{
  d.app_running = FALSE;
  check_idle ();
}

/* ---- the engine's events -------------------------------------------------------------------------------------- */

static void
on_engine_event (GtEngine *engine, GtEvent event, const char *id, const char *text, gpointer data)
{
  switch (event)
    {
    case GT_EVENT_FINISHED:
      signal_emit ("Finished", g_variant_new ("(ss)", id, text));
      notify_finished (id, text);
      break;
    case GT_EVENT_ERROR:
      signal_emit ("Error", g_variant_new ("(ss)", id, text));
      break;
    case GT_EVENT_METADATA:
      signal_emit ("Metadata", g_variant_new ("(s)", id));
      break;
    default:
      break;
    }
  signal_emit ("Changed", NULL);
  check_idle ();
}

/* ---- the folder watched for .torrent files -------------------------------------------------------------------- */

static void
add_watched (GFile *file)
{
  g_autofree char *path = g_file_get_path (file);
  if (!path || !g_str_has_suffix (path, ".torrent"))
    return;
  g_autoptr (GBytes) bytes = g_file_load_bytes (file, NULL, NULL, NULL);
  if (!bytes)
    return;
  g_autoptr (GError) error = NULL;
  g_autofree char *folder = g_settings_get_string (d.settings, "download-folder");
  GVariantBuilder options;
  g_variant_builder_init (&options, G_VARIANT_TYPE_VARDICT);
  if (*folder)
    g_variant_builder_add (&options, "{sv}", "save-path", g_variant_new_string (folder));
  g_autoptr (GVariant) opts = g_variant_ref_sink (g_variant_builder_end (&options));
  g_autofree char *id = gt_engine_add (d.engine, bytes, opts, NULL, &error);
  if (!id && !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_EXISTS))
    {
      g_message ("%s: %s", path, error->message);
      return;
    }
  /* done with: renamed, so it is not added again */
  g_autofree char *done = g_strconcat (path, ".added", NULL);
  g_rename (path, done);
}

static void
on_watch_changed (GFileMonitor *monitor, GFile *file, GFile *other, GFileMonitorEvent event, gpointer data)
{
  if (event == G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT || event == G_FILE_MONITOR_EVENT_MOVED_IN
      || event == G_FILE_MONITOR_EVENT_RENAMED)
    add_watched (other && event != G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT ? other : file);
}

static void
update_watch (void)
{
  g_clear_object (&d.watch);
  g_autofree char *path = g_settings_get_string (d.settings, "watch-folder-path");
  if (!g_settings_get_boolean (d.settings, "watch-folder") || !*path)
    return;
  g_autoptr (GFile) dir = g_file_new_for_path (path);
  d.watch = g_file_monitor_directory (dir, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);
  if (d.watch)
    g_signal_connect (d.watch, "changed", G_CALLBACK (on_watch_changed), NULL);
  /* what is there already */
  g_autoptr (GFileEnumerator) e = g_file_enumerate_children (dir, G_FILE_ATTRIBUTE_STANDARD_NAME, 0, NULL, NULL);
  GFileInfo *info;
  while (e && (info = g_file_enumerator_next_file (e, NULL, NULL)))
    {
      g_autoptr (GFile) child = g_file_get_child (dir, g_file_info_get_name (info));
      add_watched (child);
      g_object_unref (info);
    }
}

static void
on_settings_changed (GSettings *settings, const char *key, gpointer data)
{
  if (g_str_equal (key, "wifi-only") || g_str_equal (key, "only-charging") || g_str_equal (key, "battery-limit"))
    {
      update_waiting ();
      return;
    }
  if (g_str_equal (key, "keep-awake"))
    {
      update_inhibitor ();
      return;
    }
  if (g_str_equal (key, "watch-folder") || g_str_equal (key, "watch-folder-path"))
    {
      update_watch ();
      return;
    }
  GtSettings s;
  read_settings (&s);
  gt_engine_apply_settings (d.engine, &s);
}

/* ---- making a .torrent ---------------------------------------------------------------------------------------- */

typedef struct {
  char         *job, *path, *save_to;
  GVariant     *options;
  GCancellable *cancel;
  gboolean      seed;
  GBytes       *result;
  GError       *error;
} Job;

typedef struct {
  char  *job;
  double fraction;
} Progress;

static gboolean
emit_progress (gpointer data)
{
  Progress *p = data;
  signal_emit ("CreateProgress", g_variant_new ("(sd)", p->job, p->fraction));
  g_free (p->job);
  g_free (p);
  return G_SOURCE_REMOVE;
}

static void
job_progress (double fraction, gpointer data)
{
  Job *job = data;
  Progress *p = g_new0 (Progress, 1);
  p->job = g_strdup (job->job);
  p->fraction = fraction;
  g_idle_add (emit_progress, p);
}

static void
job_free (Job *job)
{
  g_free (job->job);
  g_free (job->path);
  g_free (job->save_to);
  g_clear_pointer (&job->options, g_variant_unref);
  g_clear_object (&job->cancel);
  g_clear_pointer (&job->result, g_bytes_unref);
  g_clear_error (&job->error);
  g_free (job);
}

static void
job_thread (GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  Job *job = data;
  job->result = gt_engine_create_torrent (job->path, job->options, job_progress, job, job->cancel, &job->error);
  g_task_return_boolean (task, TRUE);
}

static void
job_done (GObject *source, GAsyncResult *res, gpointer data)
{
  Job *job = data;
  g_autofree char *out = NULL, *magnet = NULL;
  g_autoptr (GError) error = NULL;
  if (job->result)
    {
      g_autofree char *base = g_path_get_basename (job->path);
      g_autofree char *name = g_strconcat (base, ".torrent", NULL);
      g_mkdir_with_parents (job->save_to, 0755);
      out = g_build_filename (job->save_to, name, NULL);
      for (int n = 2; g_file_test (out, G_FILE_TEST_EXISTS) && n < 1000; n++)
        {
          g_free (out);
          g_autofree char *numbered = g_strdup_printf ("%s (%d).torrent", base, n);
          out = g_build_filename (job->save_to, numbered, NULL);
        }
      gsize len;
      const char *bytes = g_bytes_get_data (job->result, &len);
      if (!g_file_set_contents (out, bytes, (gssize) len, &error))
        g_clear_pointer (&out, g_free);
      g_autoptr (GVariant) info = out ? gt_engine_inspect (job->result, NULL) : NULL;
      if (info)
        g_variant_lookup (info, "magnet", "s", &magnet);
      if (out && job->seed)
        {
          g_autofree char *parent = g_path_get_dirname (job->path);
          GVariantBuilder options;
          g_variant_builder_init (&options, G_VARIANT_TYPE_VARDICT);
          g_variant_builder_add (&options, "{sv}", "save-path", g_variant_new_string (parent));
          g_variant_builder_add (&options, "{sv}", "seeding", g_variant_new_boolean (TRUE));
          g_autoptr (GVariant) opts = g_variant_ref_sink (g_variant_builder_end (&options));
          g_autoptr (GError) add_error = NULL;
          g_autofree char *id = gt_engine_add (d.engine, job->result, opts, NULL, &add_error);
          if (!id)
            g_message ("seeding %s: %s", out, add_error->message);
        }
    }
  const char *message = job->error ? job->error->message : error ? error->message : "";
  signal_emit ("CreateDone", g_variant_new ("(ssss)", job->job, out ? out : "", magnet ? magnet : "", message));
  g_hash_table_remove (d.jobs, job->job);
  job_free (job);
  check_idle ();
}

static char *
start_job (const char *path, GVariant *options)
{
  Job *job = g_new0 (Job, 1);
  job->job = g_strdup_printf ("%u", ++d.next_job);
  job->path = g_strdup (path);
  job->options = g_variant_ref (options);
  job->cancel = g_cancellable_new ();
  const char *save_to = NULL;
  if (g_variant_lookup (options, "save-to", "&s", &save_to) && *save_to)
    job->save_to = g_strdup (save_to);
  else
    job->save_to = g_get_user_special_dir (G_USER_DIRECTORY_DOWNLOAD)
                     ? g_strdup (g_get_user_special_dir (G_USER_DIRECTORY_DOWNLOAD))
                     : g_build_filename (g_get_home_dir (), "Downloads", NULL);   /* as the engine's */
  if (!g_variant_lookup (options, "seed", "b", &job->seed))
    job->seed = TRUE;
  g_hash_table_insert (d.jobs, g_strdup (job->job), g_object_ref (job->cancel));
  GTask *task = g_task_new (NULL, NULL, job_done, job);
  g_task_set_task_data (task, job, NULL);   /* the thread's: job_done frees it */
  g_task_run_in_thread (task, job_thread);
  g_object_unref (task);
  check_idle ();
  return g_strdup (job->job);
}

/* ---- the bus's methods ---------------------------------------------------------------------------------------- */

static GBytes *
bytes_of (GVariant *ay)
{
  gsize n = 0;
  const guint8 *data = g_variant_get_fixed_array (ay, &n, 1);
  return g_bytes_new (data, n);
}

static void
reply_bool (GDBusMethodInvocation *inv, gboolean ok, GError **error)
{
  /* the error is read here, after the call that set it (an argument's value could be read before the call that is
   * another argument) */
  if (ok)
    g_dbus_method_invocation_return_value (inv, NULL);
  else if (error && *error)
    g_dbus_method_invocation_return_gerror (inv, *error);
  else
    g_dbus_method_invocation_return_error (inv, G_IO_ERROR, G_IO_ERROR_FAILED, "Failed");
}

static void
reply_value (GDBusMethodInvocation *inv, GVariant *value, GError **error)
{
  if (value)
    {
      g_dbus_method_invocation_return_value (inv, g_variant_new_tuple (&value, 1));
      g_variant_unref (value);
    }
  else if (error && *error)
    g_dbus_method_invocation_return_gerror (inv, *error);
  else
    g_dbus_method_invocation_return_error (inv, G_IO_ERROR, G_IO_ERROR_FAILED, "Failed");
}

static void
on_method (GDBusConnection *bus, const char *sender, const char *path, const char *iface, const char *method,
           GVariant *params, GDBusMethodInvocation *inv, gpointer data)
{
  g_autoptr (GError) error = NULL;
  GtEngine *e = d.engine;
  const char *id = NULL;

  if (g_str_equal (method, "Inspect"))
    {
      g_autoptr (GVariant) ay = g_variant_get_child_value (params, 0);
      g_autoptr (GBytes) bytes = bytes_of (ay);
      reply_value (inv, gt_engine_inspect (bytes, &error), &error);
    }
  else if (g_str_equal (method, "Add"))
    {
      g_autoptr (GVariant) ay = g_variant_get_child_value (params, 0);
      g_autoptr (GVariant) options = g_variant_get_child_value (params, 1);
      g_autoptr (GBytes) bytes = bytes_of (ay);
      g_autofree char *added = gt_engine_add (e, bytes, options, NULL, &error);
      reply_value (inv, added ? g_variant_ref_sink (g_variant_new_string (added)) : NULL, &error);
    }
  else if (g_str_equal (method, "AddMagnet"))
    {
      const char *uri;
      gboolean preview;
      g_autoptr (GVariant) options = g_variant_get_child_value (params, 1);
      g_variant_get_child (params, 0, "&s", &uri);
      g_variant_get_child (params, 2, "b", &preview);
      g_autofree char *added = gt_engine_add_magnet (e, uri, options, preview, NULL, &error);
      reply_value (inv, added ? g_variant_ref_sink (g_variant_new_string (added)) : NULL, &error);
    }
  else if (g_str_equal (method, "Confirm"))
    {
      g_autoptr (GVariant) options = g_variant_get_child_value (params, 1);
      g_variant_get_child (params, 0, "&s", &id);
      reply_bool (inv, gt_engine_confirm (e, id, options, &error), &error);
    }
  else if (g_str_equal (method, "Cancel"))
    {
      g_variant_get (params, "(&s)", &id);
      reply_bool (inv, gt_engine_cancel (e, id, &error), &error);
    }
  else if (g_str_equal (method, "Info"))
    {
      g_variant_get (params, "(&s)", &id);
      reply_value (inv, gt_engine_info (e, id, &error), &error);
    }
  else if (g_str_equal (method, "List"))
    reply_value (inv, gt_engine_list (e), NULL);
  else if (g_str_equal (method, "Totals"))
    {
      g_autoptr (GVariant) totals = gt_engine_totals (e);
      GVariantBuilder b;
      GVariantIter iter;
      const char *key;
      GVariant *value;
      g_variant_builder_init (&b, G_VARIANT_TYPE_VARDICT);
      g_variant_iter_init (&iter, totals);
      while (g_variant_iter_loop (&iter, "{&sv}", &key, &value))
        g_variant_builder_add (&b, "{sv}", key, value);
      g_variant_builder_add (&b, "{sv}", "waiting", g_variant_new_string (d.waiting));
      reply_value (inv, g_variant_ref_sink (g_variant_builder_end (&b)), NULL);
    }
  else if (g_str_equal (method, "Details"))
    {
      g_variant_get (params, "(&s)", &id);
      reply_value (inv, gt_engine_details (e, id, &error), &error);
    }
  else if (g_str_equal (method, "Files"))
    {
      g_variant_get (params, "(&s)", &id);
      reply_value (inv, gt_engine_files (e, id, &error), &error);
    }
  else if (g_str_equal (method, "Trackers"))
    {
      g_variant_get (params, "(&s)", &id);
      reply_value (inv, gt_engine_trackers (e, id, &error), &error);
    }
  else if (g_str_equal (method, "Peers"))
    {
      g_variant_get (params, "(&s)", &id);
      reply_value (inv, gt_engine_peers (e, id, &error), &error);
    }
  else if (g_str_equal (method, "Pieces"))
    {
      g_variant_get (params, "(&s)", &id);
      g_autoptr (GBytes) pieces = gt_engine_pieces (e, id, &error);
      reply_value (inv, pieces ? g_variant_ref_sink (g_variant_new_from_bytes (G_VARIANT_TYPE ("ay"), pieces, TRUE))
                               : NULL, &error);
    }
  else if (g_str_equal (method, "Magnet") || g_str_equal (method, "DataPath"))
    {
      g_variant_get (params, "(&s)", &id);
      g_autofree char *s = g_str_equal (method, "Magnet") ? gt_engine_magnet (e, id, &error)
                                                          : gt_engine_data_path (e, id, &error);
      reply_value (inv, s ? g_variant_ref_sink (g_variant_new_string (s)) : NULL, &error);
    }
  else if (g_str_equal (method, "Pause") || g_str_equal (method, "Resume") || g_str_equal (method, "Remove"))
    {
      g_autofree const char **ids = NULL;
      gboolean with_data = FALSE;
      if (g_str_equal (method, "Remove"))
        g_variant_get (params, "(^a&sb)", &ids, &with_data);
      else
        g_variant_get (params, "(^a&s)", &ids);
      gboolean ok = TRUE;
      for (int i = 0; ids && ids[i] && ok; i++)
        ok = g_str_equal (method, "Pause") ? gt_engine_pause (e, ids[i], &error)
           : g_str_equal (method, "Resume") ? gt_engine_resume (e, ids[i], &error)
           : gt_engine_remove (e, ids[i], with_data, &error);
      reply_bool (inv, ok, &error);
    }
  else if (g_str_equal (method, "PauseAll"))
    {
      gt_engine_pause_all (e);
      reply_bool (inv, TRUE, NULL);
    }
  else if (g_str_equal (method, "ResumeAll"))
    {
      gt_engine_resume_all (e);
      reply_bool (inv, TRUE, NULL);
    }
  else if (g_str_equal (method, "Recheck") || g_str_equal (method, "Reannounce"))
    {
      g_variant_get (params, "(&s)", &id);
      reply_bool (inv, g_str_equal (method, "Recheck") ? gt_engine_recheck (e, id, &error)
                                                       : gt_engine_reannounce (e, id, &error), &error);
    }
  else if (g_str_equal (method, "SetPriorities"))
    {
      g_autoptr (GVariant) prios = g_variant_get_child_value (params, 1);
      g_variant_get_child (params, 0, "&s", &id);
      reply_bool (inv, gt_engine_set_priorities (e, id, prios, &error), &error);
    }
  else if (g_str_equal (method, "SetSequential") || g_str_equal (method, "SetFirstLast"))
    {
      gboolean on;
      g_variant_get (params, "(&sb)", &id, &on);
      reply_bool (inv, g_str_equal (method, "SetSequential") ? gt_engine_set_sequential (e, id, on, &error)
                                                             : gt_engine_set_first_last (e, id, on, &error), &error);
    }
  else if (g_str_equal (method, "SetLimits"))
    {
      int down, up;
      g_variant_get (params, "(&sii)", &id, &down, &up);
      reply_bool (inv, gt_engine_set_limits (e, id, down, up, &error), &error);
    }
  else if (g_str_equal (method, "Move") || g_str_equal (method, "AddPeer"))
    {
      const char *arg;
      g_variant_get (params, "(&s&s)", &id, &arg);
      reply_bool (inv, g_str_equal (method, "Move") ? gt_engine_move (e, id, arg, &error)
                                                    : gt_engine_add_peer (e, id, arg, &error), &error);
    }
  else if (g_str_equal (method, "AddTrackers") || g_str_equal (method, "RemoveTrackers"))
    {
      g_autofree const char **urls = NULL;
      g_variant_get (params, "(&s^a&s)", &id, &urls);
      reply_bool (inv, g_str_equal (method, "AddTrackers") ? gt_engine_add_trackers (e, id, urls, &error)
                                                           : gt_engine_remove_trackers (e, id, urls, &error), &error);
    }
  else if (g_str_equal (method, "Create"))
    {
      const char *src;
      g_autoptr (GVariant) options = g_variant_get_child_value (params, 1);
      g_variant_get_child (params, 0, "&s", &src);
      if (!g_file_test (src, G_FILE_TEST_EXISTS))
        {
          g_dbus_method_invocation_return_error (inv, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "%s: no such file", src);
          return;
        }
      g_autofree char *job = start_job (src, options);
      reply_value (inv, g_variant_ref_sink (g_variant_new_string (job)), NULL);
    }
  else if (g_str_equal (method, "CancelCreate"))
    {
      const char *job;
      g_variant_get (params, "(&s)", &job);
      GCancellable *c = g_hash_table_lookup (d.jobs, job);
      if (c)
        g_cancellable_cancel (c);
      reply_bool (inv, TRUE, NULL);
    }
  else if (g_str_equal (method, "Quit"))
    {
      reply_bool (inv, TRUE, NULL);
      quit_daemon ();
    }
  else
    g_dbus_method_invocation_return_error (inv, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD, "No method %s", method);

  /* whatever changed shows at once in the list and the notification */
  if (!g_str_equal (method, "List") && !g_str_equal (method, "Totals") && !g_str_equal (method, "Details")
      && !g_str_equal (method, "Files") && !g_str_equal (method, "Trackers") && !g_str_equal (method, "Peers")
      && !g_str_equal (method, "Pieces") && !g_str_equal (method, "Info") && !g_str_equal (method, "Inspect")
      && d.engine)
    {
      update_notification ();
      check_idle ();
    }
}

static const GDBusInterfaceVTable vtable = { on_method, NULL, NULL, { 0 } };

static void
on_bus_acquired (GDBusConnection *bus, const char *name, gpointer data)
{
  g_autoptr (GDBusNodeInfo) info = g_dbus_node_info_new_for_xml (introspection, NULL);
  g_autoptr (GError) error = NULL;
  d.object_id = g_dbus_connection_register_object (bus, OBJECT_PATH, info->interfaces[0], &vtable, NULL, NULL, &error);
  if (!d.object_id)
    g_warning ("%s", error->message);
}

static void
on_name_lost (GDBusConnection *bus, const char *name, gpointer data)
{
  /* another daemon has the name (or there is no bus): this one has nothing to do */
  g_message ("%s is taken or the bus is gone: exiting", BUS_NAME);
  quit_daemon ();
}

/* ---- the start ------------------------------------------------------------------------------------------------ */

static char *
state_dir (void)
{
  const char *env = g_getenv ("GETIT_STATE_DIR");
  if (env && *env)
    return g_strdup (env);
  return g_build_filename (g_get_user_data_dir (), "vibeos-getit", NULL);
}

static int
login_check (void)
{
  g_autoptr (GSettings) settings = g_settings_new (APP_ID);
  g_autofree char *dir = state_dir ();
  if (!g_settings_get_boolean (settings, "start-at-login"))
    return 0;
  if (!gt_engine_state_has_active (dir))
    return 0;
  g_autoptr (GDBusConnection) bus = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, NULL);
  if (!bus)
    return 0;
  /* the daemon itself through the bus, so that it runs in its own unit */
  g_autoptr (GVariant) r = g_dbus_connection_call_sync (bus, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                                        "org.freedesktop.DBus", "StartServiceByName",
                                                        g_variant_new ("(su)", BUS_NAME, 0), NULL,
                                                        G_DBUS_CALL_FLAGS_NONE, 25000, NULL, NULL);
  return 0;
}

static gboolean
on_signal (gpointer data)
{
  quit_daemon ();
  return G_SOURCE_CONTINUE;
}

int
main (int argc, char **argv)
{
  setlocale (LC_ALL, "");
  bindtextdomain ("vibeos-getit", LOCALEDIR);
  bind_textdomain_codeset ("vibeos-getit", "UTF-8");
  textdomain ("vibeos-getit");

  gboolean login = FALSE;
  GOptionEntry entries[] = {
    { "login", 0, 0, G_OPTION_ARG_NONE, &login, "Start the daemon if torrents were left going (at login)", NULL },
    { NULL }
  };
  g_autoptr (GOptionContext) ctx = g_option_context_new (NULL);
  g_option_context_add_main_entries (ctx, entries, NULL);
  g_autoptr (GError) error = NULL;
  if (!g_option_context_parse (ctx, &argc, &argv, &error))
    {
      g_printerr ("%s\n", error->message);
      return 2;
    }
  if (login)
    return login_check ();

  d.loop = g_main_loop_new (NULL, FALSE);
  d.settings = g_settings_new (APP_ID);
  d.state_dir = state_dir ();
  d.waiting = "";
  d.inhibit_fd = -1;
  d.jobs = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_object_unref);
  d.bus = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, &error);
  if (!d.bus)
    {
      g_printerr ("vibeos-getit-daemon: %s\n", error->message);
      return 1;
    }
  d.system = g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, NULL);

  GtSettings s;
  read_settings (&s);
  d.engine = gt_engine_new (d.state_dir, &s, &error);
  if (!d.engine)
    {
      g_printerr ("vibeos-getit-daemon: %s\n", error->message);
      return 1;
    }
  gt_engine_set_event_func (d.engine, on_engine_event, NULL);
  g_signal_connect (d.settings, "changed", G_CALLBACK (on_settings_changed), NULL);

  d.nm = system_proxy ("org.freedesktop.NetworkManager", "/org/freedesktop/NetworkManager",
                       "org.freedesktop.NetworkManager");
  d.upower = system_proxy ("org.freedesktop.UPower", "/org/freedesktop/UPower", "org.freedesktop.UPower");
  d.battery = system_proxy ("org.freedesktop.UPower", "/org/freedesktop/UPower/devices/DisplayDevice",
                            "org.freedesktop.UPower.Device");
  update_waiting ();
  update_watch ();

  d.action_signal = g_dbus_connection_signal_subscribe (d.bus, NOTIFICATIONS, NOTIFICATIONS, "ActionInvoked",
                                                        NOTIFICATIONS_PATH, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
                                                        on_notification_action, NULL, NULL);
  d.closed_signal = g_dbus_connection_signal_subscribe (d.bus, NOTIFICATIONS, NOTIFICATIONS, "NotificationClosed",
                                                        NOTIFICATIONS_PATH, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
                                                        on_notification_closed, NULL, NULL);
  d.app_watch = g_bus_watch_name_on_connection (d.bus, APP_ID, G_BUS_NAME_WATCHER_FLAGS_NONE, on_app_appeared,
                                                on_app_vanished, NULL, NULL);
  /* the object first, then the name: a call the bus held for the name (activation) is answered by the object, which
   * GDBus looks up as the call comes in */
  on_bus_acquired (d.bus, BUS_NAME, NULL);
  d.owner_id = g_bus_own_name_on_connection (d.bus, BUS_NAME, G_BUS_NAME_OWNER_FLAGS_DO_NOT_QUEUE, NULL,
                                             on_name_lost, NULL, NULL);
  d.notify_id = g_timeout_add_seconds (NOTIFY_SECONDS, on_notify_tick, NULL);
  g_unix_signal_add (SIGTERM, on_signal, NULL);
  g_unix_signal_add (SIGINT, on_signal, NULL);
  check_idle ();

  g_main_loop_run (d.loop);

  /* everything saved before the session goes */
  if (d.object_id)
    g_dbus_connection_unregister_object (d.bus, d.object_id);
  g_bus_unown_name (d.owner_id);
  notify_close (d.note_id);
  if (d.inhibit_fd >= 0)
    close (d.inhibit_fd);
  GHashTableIter it;
  gpointer key, value;
  g_hash_table_iter_init (&it, d.jobs);
  while (g_hash_table_iter_next (&it, &key, &value))
    g_cancellable_cancel (value);
  gt_engine_save_all (d.engine, 5000);
  gt_engine_free (d.engine);
  g_dbus_connection_flush_sync (d.bus, NULL, NULL);
  return 0;
}
