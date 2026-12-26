/* vibeos-location: see vibeos-location.h. */
#include "vibeos-location.h"

#define LOCATION_SCHEMA "org.gnome.system.location"
#define SHELL_NAME      "vibeos.Shell"
#define SHELL_PATH      "/vibeos/Shell"
#define PORTAL_NOT_ALLOWED "org.freedesktop.portal.Error.NotAllowed"

/* in a sandbox (vibeos-sandbox's or Flatpak's: /.flatpak-info), whose settings are its own (GSettings' keyfile), not
 * the system's: the switch cannot be read there */
static gboolean
sandboxed (void)
{
  static int known = -1;
  if (known < 0)
    known = g_file_test ("/.flatpak-info", G_FILE_TEST_EXISTS);
  return known;
}

/* the switch's settings, new each time (Vibe asks from a thread of its own); NULL without the schema, or in a
 * sandbox */
static GSettings *
location_settings (void)
{
  if (sandboxed ())
    return NULL;
  GSettingsSchemaSource *source = g_settings_schema_source_get_default ();
  g_autoptr (GSettingsSchema) schema = source ? g_settings_schema_source_lookup (source, LOCATION_SCHEMA, TRUE) : NULL;
  if (!schema || !g_settings_schema_has_key (schema, "enabled"))
    return NULL;
  return g_settings_new_full (schema, NULL, NULL);
}

gboolean
vibeos_location_enabled (void)
{
  g_autoptr (GSettings) settings = location_settings ();
  return !settings || g_settings_get_boolean (settings, "enabled");
}

gboolean
vibeos_location_error_is_off (const GError *error)
{
  if (!error)
    return FALSE;
  gboolean portal = FALSE;
  if (g_dbus_error_is_remote_error (error)) {
    g_autofree char *name = g_dbus_error_get_remote_error (error);
    portal = !g_strcmp0 (name, PORTAL_NOT_ALLOWED);
  }
  /* in a sandbox the portal's NotAllowed is Location's alone (its lockdown); the user's no is a Request's answer */
  if (sandboxed ())
    return portal;
  return (portal || g_error_matches (error, G_DBUS_ERROR, G_DBUS_ERROR_ACCESS_DENIED)) && !vibeos_location_enabled ();
}

/* ---- the shell's offer ---- */

/* the user's tap with no shell to ask (none running, or one from before the offer, as after an upgrade until the
 * shell restarts): Settings' Location page, where the switch is, as the shell's own Settings button opens it */
static void
open_settings (void)
{
  g_autofree char *settings = sandboxed () ? NULL : g_find_program_in_path ("vibeos-settings");
  if (!settings)
    return;
  const char *argv[] = { settings, "--page", "location", NULL };
  g_autoptr (GError) error = NULL;
  if (!g_spawn_async (NULL, (char **) argv, NULL, G_SPAWN_DEFAULT, NULL, NULL, NULL, &error))
    g_message ("location: Settings: %s", error->message);
}

static void
asked (GObject *src, GAsyncResult *res, gpointer data)
{
  g_autoptr (GTask) task = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (src), res, &error);
  if (!reply) {
    if (GPOINTER_TO_INT (g_task_get_task_data (task)) && !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
      open_settings ();
    g_task_return_error (task, g_steal_pointer (&error));
    return;
  }
  gboolean on = FALSE;
  g_variant_get (reply, "(b)", &on);
  g_task_return_boolean (task, on);
}

void
vibeos_location_ask (const char *app_id, gboolean user_action, GCancellable *cancellable, GAsyncReadyCallback callback,
                     gpointer user_data)
{
  g_autoptr (GTask) task = g_task_new (NULL, cancellable, callback, user_data);
  g_task_set_source_tag (task, vibeos_location_ask);
  g_task_set_task_data (task, GINT_TO_POINTER (user_action), NULL);
  /* (in a sandbox the switch cannot be read: the shell is asked, if the sandbox lets it be) */
  if (!sandboxed () && vibeos_location_enabled ()) {
    g_task_return_boolean (task, TRUE);
    return;
  }
  g_autoptr (GError) error = NULL;
  g_autoptr (GDBusConnection) bus = g_bus_get_sync (G_BUS_TYPE_SESSION, cancellable, &error);
  if (!bus) {
    if (user_action)
      open_settings ();
    g_task_return_error (task, g_steal_pointer (&error));
    return;
  }
  /* no timeout: the reply waits for the user; never started for it (no shell, no question) */
  g_dbus_connection_call (bus, SHELL_NAME, SHELL_PATH, SHELL_NAME, "AskLocation",
                          g_variant_new ("(sb)", app_id ? app_id : "", user_action), G_VARIANT_TYPE ("(b)"),
                          G_DBUS_CALL_FLAGS_NO_AUTO_START, G_MAXINT, cancellable, asked, g_steal_pointer (&task));
}

gboolean
vibeos_location_ask_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (g_task_is_valid (result, NULL), FALSE);
  return g_task_propagate_boolean (G_TASK (result), error);
}

/* ---- the switch followed ---- */

struct _VibeosLocationWatch {
  GSettings *settings;
  gulong changed;
  gboolean on;            /* as last read */
  gint64 on_since;        /* monotonic, when it last went on; 0 while off */
  gboolean retried;       /* the one more try since it went on */
  guint timer;
  VibeosLocationOn on_cb;
  gpointer data;
};

static gboolean
settled (gpointer data)
{
  VibeosLocationWatch *watch = data;
  watch->timer = 0;
  if (watch->on)
    watch->on_cb (watch->data);
  return G_SOURCE_REMOVE;
}

static void
switch_changed (GSettings *settings, const char *key, gpointer data)
{
  VibeosLocationWatch *watch = data;
  gboolean on = g_settings_get_boolean (settings, "enabled");
  if (on == watch->on)
    return;
  watch->on = on;
  g_clear_handle_id (&watch->timer, g_source_remove);
  watch->on_since = on ? g_get_monotonic_time () : 0;
  watch->retried = FALSE;
  if (on)
    watch->timer = g_timeout_add (VIBEOS_LOCATION_SETTLE_MS, settled, watch);
}

VibeosLocationWatch *
vibeos_location_watch_new (VibeosLocationOn on, gpointer user_data)
{
  g_return_val_if_fail (on != NULL, NULL);
  VibeosLocationWatch *watch = g_new0 (VibeosLocationWatch, 1);
  watch->on_cb = on;
  watch->data = user_data;
  watch->settings = location_settings ();
  if (watch->settings) {
    watch->on = g_settings_get_boolean (watch->settings, "enabled");
    watch->changed = g_signal_connect (watch->settings, "changed::enabled", G_CALLBACK (switch_changed), watch);
  } else {
    watch->on = TRUE;
  }
  return watch;
}

gboolean
vibeos_location_watch_refused (VibeosLocationWatch *watch)
{
  g_return_val_if_fail (watch != NULL, FALSE);
  /* the switch reads on, its change not heard here yet (the app read it, or the shell's answer came first): it went on
   * just now */
  if (!watch->on && watch->settings && g_settings_get_boolean (watch->settings, "enabled")) {
    switch_changed (watch->settings, "enabled", watch);
    watch->retried = TRUE;
    return TRUE;
  }
  if (!watch->on || !watch->on_since || watch->retried ||
      g_get_monotonic_time () - watch->on_since > VIBEOS_LOCATION_RETRY_S * G_USEC_PER_SEC)
    return FALSE;
  watch->retried = TRUE;
  g_clear_handle_id (&watch->timer, g_source_remove);
  watch->timer = g_timeout_add (1000, settled, watch);
  return TRUE;
}

void
vibeos_location_watch_free (VibeosLocationWatch *watch)
{
  if (!watch)
    return;
  g_clear_handle_id (&watch->timer, g_source_remove);
  if (watch->settings)
    g_clear_signal_handler (&watch->changed, watch->settings);
  g_clear_object (&watch->settings);
  g_free (watch);
}
