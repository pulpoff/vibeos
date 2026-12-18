/* Info's settings (info-prefs.h) */
#include "info-prefs.h"

#include <errno.h>
#include <glib/gstdio.h>

#define GROUP "Info"

void
info_prefs_defaults (InfoPrefs *prefs)
{
  prefs->fahrenheit = FALSE;
  prefs->gpu = TRUE;
  prefs->cpu_load = TRUE;
  prefs->sensors = TRUE;
}

static gboolean
get_bool (GKeyFile *file, const char *key, gboolean fallback)
{
  g_autoptr(GError) error = NULL;
  gboolean value = g_key_file_get_boolean (file, GROUP, key, &error);

  return error ? fallback : value;
}

gboolean
info_prefs_load (InfoPrefs *prefs, const char *path)
{
  g_autoptr(GKeyFile) file = g_key_file_new ();
  g_autofree char *unit = NULL;

  info_prefs_defaults (prefs);
  if (!g_key_file_load_from_file (file, path, G_KEY_FILE_NONE, NULL))
    return FALSE;
  unit = g_key_file_get_string (file, GROUP, "temperature-unit", NULL);
  prefs->fahrenheit = !g_strcmp0 (unit, "fahrenheit");
  prefs->gpu = get_bool (file, "gpu", prefs->gpu);
  prefs->cpu_load = get_bool (file, "cpu-load", prefs->cpu_load);
  prefs->sensors = get_bool (file, "sensors", prefs->sensors);
  return TRUE;
}

gboolean
info_prefs_save (const InfoPrefs *prefs, const char *path, GError **error)
{
  g_autoptr(GKeyFile) file = g_key_file_new ();
  g_autofree char *dir = g_path_get_dirname (path);

  g_key_file_set_string (file, GROUP, "temperature-unit", prefs->fahrenheit ? "fahrenheit" : "celsius");
  g_key_file_set_boolean (file, GROUP, "gpu", prefs->gpu);
  g_key_file_set_boolean (file, GROUP, "cpu-load", prefs->cpu_load);
  g_key_file_set_boolean (file, GROUP, "sensors", prefs->sensors);
  if (g_mkdir_with_parents (dir, 0700) != 0)
    {
      g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (errno), "%s: %s", dir, g_strerror (errno));
      return FALSE;
    }
  /* g_file_set_contents: a temporary file renamed over the old one */
  return g_key_file_save_to_file (file, path, error);
}

char *
info_prefs_path (void)
{
  return g_build_filename (g_get_user_data_dir (), "vibeos-info", "settings.ini", NULL);
}
