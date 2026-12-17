/* dictate-lock: see dictate-lock.h. */
#include "dictate-lock.h"

#include <gio/gio.h>
#include <grp.h>

#define SWIPE_GROUP "vibeos-swipe"      /* root's state for the Swipe lock (vibeos-set-screen-lock) */

gboolean
dictate_lock_has_secret (void)
{
  GSettingsSchemaSource *source;
  g_autoptr (GSettingsSchema) schema = NULL;
  g_autoptr (GSettings) shell = NULL;
  g_autofree char *type = NULL;
  struct group *gr = getgrnam (SWIPE_GROUP);

  /* a swipe is root's state, the user in the group vibeos-swipe, as the lock screen reads it (keyguard.js) */
  if (gr)
    {
      for (char **m = gr->gr_mem; m && *m; m++)
        if (!g_strcmp0 (*m, g_get_user_name ()))
          return FALSE;
      return TRUE;
    }
  /* lock-type "swipe" only on a system without that group; anything not known is taken to have a secret */
  source = g_settings_schema_source_get_default ();
  schema = source ? g_settings_schema_source_lookup (source, "vibeos.Shell", TRUE) : NULL;
  if (!schema || !g_settings_schema_has_key (schema, "lock-type"))
    return TRUE;
  shell = g_settings_new_full (schema, NULL, NULL);
  type = g_settings_get_string (shell, "lock-type");
  return g_strcmp0 (type, "swipe") != 0;
}

#define LOGIN1 "org.freedesktop.login1"

/* this session's logind object: its LockedHint kept by its PropertiesChanged (made on the main thread, at the first
 * question); the last value read; no system bus at all (the tests) */
static GDBusProxy *session;
static gboolean no_bus, known, last;
static gint64 tried;            /* when the session was last looked for: not more than once in 30 s */

static void
connect_session (void)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GDBusConnection) bus = g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, &error);
  g_autoptr (GVariant) reply = NULL;
  const char *path = NULL;

  if (!bus)
    {
      g_message ("lock: no system bus (%s): the phone is taken as unlocked", error->message);
      no_bus = TRUE;
      return;
    }
  /* the session's own path: "auto" sends no PropertiesChanged, so a proxy on it would keep its first LockedHint for
   * good (arch-a11y-b3 P1-d): none then, and asked again later */
  reply = g_dbus_connection_call_sync (bus, LOGIN1, "/org/freedesktop/login1", LOGIN1 ".Manager", "GetSession",
                                       g_variant_new ("(s)", "auto"), G_VARIANT_TYPE ("(o)"),
                                       G_DBUS_CALL_FLAGS_NO_AUTO_START, 2000, NULL, &error);
  if (!reply)
    {
      g_message ("lock: logind's session not found: %s", error->message);
      return;
    }
  g_variant_get (reply, "(&o)", &path);
  session = g_dbus_proxy_new_sync (bus, G_DBUS_PROXY_FLAGS_GET_INVALIDATED_PROPERTIES
                                        | G_DBUS_PROXY_FLAGS_DO_NOT_AUTO_START,
                                   NULL, LOGIN1, path, LOGIN1 ".Session", NULL, &error);
  if (!session)
    g_message ("lock: logind's session: %s", error->message);
}

gboolean
dictate_lock_hint (void)
{
  g_autoptr (GVariant) value = NULL;

  if (!session && !no_bus && (!tried || g_get_monotonic_time () - tried > 30 * G_USEC_PER_SEC))
    {
      tried = g_get_monotonic_time ();
      connect_session ();
    }
  if (no_bus)
    return FALSE;
  value = session ? g_dbus_proxy_get_cached_property (session, "LockedHint") : NULL;
  if (!value && session)
    {
      /* not known (logind restarted, say): read once more */
      g_autoptr (GVariant) reply = g_dbus_connection_call_sync (g_dbus_proxy_get_connection (session), LOGIN1,
                                                                g_dbus_proxy_get_object_path (session),
                                                                "org.freedesktop.DBus.Properties", "Get",
                                                                g_variant_new ("(ss)", LOGIN1 ".Session",
                                                                               "LockedHint"),
                                                                G_VARIANT_TYPE ("(v)"),
                                                                G_DBUS_CALL_FLAGS_NO_AUTO_START, 2000, NULL, NULL);
      if (reply)
        g_variant_get (reply, "(v)", &value);
    }
  if (value && g_variant_is_of_type (value, G_VARIANT_TYPE_BOOLEAN))
    {
      known = TRUE;
      last = g_variant_get_boolean (value);
      return last;
    }
  /* logind did not answer (arch-a11y-b2 P1-3): the last value read, or locked when none was ever read */
  g_message ("lock: logind's LockedHint not read: taken as %s", known && !last ? "unlocked, as last read" : "locked");
  return known ? last : TRUE;
}

gboolean
dictate_lock_locked (void)
{
  return dictate_lock_hint () && dictate_lock_has_secret ();
}
