/* pod-settings: see pod-settings.h */
#include "pod-settings.h"

#define POD_APP_ID "vibeos.Podcasts"

static gboolean allowed_once[POD_NET_IMAGES + 1];

/* every key the app reads: a compiled schema without one of them (an older one, during an upgrade) would abort it
 * at the first read. The test checks the list against the schema. */
static const char *const keys[] = {
  "skip-forward", "skip-back", "speed", "speeds", "continuous", "smart-mark-played", "enqueue-position",
  "enqueue-downloaded", "pause-for-interruptions", "resume-after-call", "hardware-forward", "hardware-previous",
  "prefer-streaming", "sleep-timer-minutes", "player-time-left", "sleep-timer-fade", "update-interval",
  "mobile-refresh", "mobile-download", "mobile-auto-download", "mobile-streaming", "mobile-images", "auto-download",
  "auto-download-limit", "episode-cleanup", "keep-favorites", "delete-removes-from-queue", "download-folder",
  "subscriptions-view", "subscriptions-columns", "subscriptions-titles", "subscriptions-sort",
  "subscriptions-counter", "queue-locked", "queue-keep-sorted", "inbox-sort", "episodes-filter", "home-sections", NULL,
};

const char *const *
pod_settings_keys (void)
{
  return keys;
}

gboolean
pod_settings_available (char **why)
{
  GSettingsSchemaSource *source = g_settings_schema_source_get_default ();
  g_autoptr (GSettingsSchema) schema = source ? g_settings_schema_source_lookup (source, POD_APP_ID, TRUE) : NULL;

  if (!schema)
    {
      if (why)
        *why = g_strdup_printf ("the settings schema %s is not installed", POD_APP_ID);
      return FALSE;
    }
  for (guint i = 0; keys[i]; i++)
    if (!g_settings_schema_has_key (schema, keys[i]))
      {
        if (why)
          *why = g_strdup_printf ("the settings schema %s has no key %s (an older one)", POD_APP_ID, keys[i]);
        return FALSE;
      }
  return TRUE;
}

GSettings *
pod_settings (void)
{
  static GSettings *settings;

  if (!settings)
    settings = g_settings_new (POD_APP_ID);
  return settings;
}

static const char *
dir_of (const char *env, const char *base)
{
  const char *set = g_getenv (env);

  if (set && *set)
    return set;
  return g_build_filename (base, "vibeos-podcasts", NULL);
}

const char *
pod_data_dir (void)
{
  static const char *dir;

  if (!dir)
    {
      dir = dir_of ("POD_DATA_DIR", g_get_user_data_dir ());
      g_mkdir_with_parents (dir, 0700);
    }
  return dir;
}

const char *
pod_cache_dir (void)
{
  static const char *dir;

  if (!dir)
    {
      dir = dir_of ("POD_CACHE_DIR", g_get_user_cache_dir ());
      g_mkdir_with_parents (dir, 0700);
    }
  return dir;
}

char *
pod_download_dir (void)
{
  g_autofree char *chosen = g_settings_get_string (pod_settings (), "download-folder");

  if (chosen && *chosen && g_path_is_absolute (chosen))
    return g_steal_pointer (&chosen);
  return g_build_filename (pod_data_dir (), "episodes", NULL);
}

gboolean
pod_settings_net_metered (void)
{
  const char *forced = g_getenv ("POD_METERED");

  /* the tests' network, metered or not */
  if (forced && *forced)
    return *forced == '1';
  return g_network_monitor_get_network_metered (g_network_monitor_get_default ());
}

gboolean
pod_settings_net_allowed (PodNetUse use)
{
  static const char *const keys[] = { "mobile-refresh", "mobile-download", "mobile-auto-download", "mobile-streaming",
                                      "mobile-images" };

  if (!pod_settings_net_metered ())
    return TRUE;
  if (allowed_once[use])
    return TRUE;
  return g_settings_get_boolean (pod_settings (), keys[use]);
}

void
pod_settings_allow_once (PodNetUse use)
{
  allowed_once[use] = TRUE;
}
