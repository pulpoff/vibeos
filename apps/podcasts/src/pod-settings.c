/* pod-settings: see pod-settings.h */
#include "pod-settings.h"

#define POD_APP_ID "vibeos.Podcasts"

static gboolean allowed_once[POD_NET_IMAGES + 1];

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
