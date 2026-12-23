#include "devd-paths.h"

#include "devd-sandbox.h"

#include <gio/gio.h>
#include <stdlib.h>
#include <string.h>

/* VIBEOS_DEVD_ROOT as the developer sandbox can bind it: absolute (a relative one against the current directory),
 * without ".", ".." or "//", and without symbolic links when it is there already. "$PWD/../devd-root" was taken as it
 * was, and every build then failed in the sandbox ("cannot be bound in"). The sandbox never binds /proc, /dev, /sys or
 * /run, nor a name with control characters: such a root is refused here, at start, with the sandbox on. */
gboolean
devd_paths_init (GError **error)
{
  const char *given = g_getenv ("VIBEOS_DEVD_ROOT");
  static const char *const never[] = { "/proc", "/dev", "/sys", "/run", NULL };
  g_autofree char *path = NULL;
  char *real;

  if (!given || !*given)
    return TRUE;
  path = g_canonicalize_filename (given, NULL);
  real = realpath (path, NULL);
  if (real) {
    g_free (path);
    path = g_strdup (real);
    free (real);
  }
  for (const char *c = path; *c; c++)
    if ((guchar) *c < 0x20 || *c == 0x7f) {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_FILENAME, "VIBEOS_DEVD_ROOT has a control character");
      return FALSE;
    }
  if (devd_sandbox_enabled ())
    for (int i = 0; never[i]; i++)
      if (!strcmp (path, never[i]) || (g_str_has_prefix (path, never[i]) && path[strlen (never[i])] == '/')) {
        g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_FILENAME,
                     "VIBEOS_DEVD_ROOT %s is under %s, which the developer sandbox never binds: choose another "
                     "directory, or turn the sandbox off (VIBEOS_DEVD_SANDBOX=off)", path, never[i]);
        return FALSE;
      }
  if (!strcmp (path, "/")) {
    g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_FILENAME, "VIBEOS_DEVD_ROOT cannot be /");
    return FALSE;
  }
  if (strcmp (path, given))
    g_message ("vibeos-devd: VIBEOS_DEVD_ROOT %s is %s", given, path);
  g_setenv ("VIBEOS_DEVD_ROOT", path, TRUE);
  return TRUE;
}

static const char *
root (void)
{
  const char *r = g_getenv ("VIBEOS_DEVD_ROOT");

  return r && *r ? r : NULL;
}

char *
devd_projects_dir (void)
{
  return root () ? g_build_filename (root (), "projects", NULL)
                 : g_build_filename (g_get_user_data_dir (), "vibeos", "projects", NULL);
}

char *
devd_agents_homes_dir (void)
{
  return root () ? g_build_filename (root (), "agents", NULL)
                 : g_build_filename (g_get_user_data_dir (), "vibeos", "agents", NULL);
}

char *
devd_agent_home (const char *profile)
{
  g_autofree char *dir = devd_agents_homes_dir ();

  return g_build_filename (dir, profile, NULL);
}

char *
devd_project_dir (const char *app_id)
{
  g_autofree char *dir = devd_projects_dir ();

  return g_build_filename (dir, app_id, NULL);
}

char *
devd_state_dir (void)
{
  return root () ? g_build_filename (root (), "state", NULL)
                 : g_build_filename (g_get_user_state_dir (), "vibeos", "devd", NULL);
}

char *
devd_logs_dir (void)
{
  g_autofree char *dir = devd_state_dir ();

  return g_build_filename (dir, "logs", NULL);
}

char *
devd_log_path (guint job)
{
  g_autofree char *dir = devd_logs_dir ();
  g_autofree char *name = g_strdup_printf ("job-%u.log", job);

  return g_build_filename (dir, name, NULL);
}

char *
devd_build_dir (const char *app_id)
{
  return root () ? g_build_filename (root (), "cache", "build", app_id, NULL)
                 : g_build_filename (g_get_user_cache_dir (), "vibeos", "devd", "build", app_id, NULL);
}

char *
devd_package_build_dir (const char *app_id)
{
  return root () ? g_build_filename (root (), "cache", "package", app_id, NULL)
                 : g_build_filename (g_get_user_cache_dir (), "vibeos", "devd", "package", app_id, NULL);
}

char *
devd_package_out_dir (const char *app_id)
{
  g_autofree char *dir = devd_state_dir ();

  return g_build_filename (dir, "packages", app_id, NULL);
}

char *
devd_docs_dir (void)
{
  const char *d = g_getenv ("VIBEOS_SDK_DOCS");

  return g_strdup (d && *d ? d : DOCS_DIR);
}

char *
devd_templates_dir (void)
{
  const char *t = g_getenv ("VIBEOS_SDK_TEMPLATES");

  return g_strdup (t && *t ? t : TEMPLATES_DIR);
}

char *
devd_agents_dir (void)
{
  const char *d = g_getenv ("VIBEOS_SDK_AGENTS");

  return g_strdup (d && *d ? d : AGENTS_DIR);
}

char *
devd_dev_mcp_path (void)
{
  const char *p = g_getenv ("VIBEOS_DEV_MCP");

  return g_strdup (p && *p ? p : DEV_MCP);
}
