#include "devd-sandbox.h"

#include <gio/gio.h>
#include <string.h>

gboolean
devd_sandbox_enabled (void)
{
  const char *mode = g_getenv ("VIBEOS_DEVD_SANDBOX");

  return !mode || strcmp (mode, "off") != 0;
}

/* the vibeos-sandbox program: VIBEOS_SANDBOX, the installed one, or one on the PATH; NULL when there is none */
static char *
program (void)
{
  const char *env = g_getenv ("VIBEOS_SANDBOX");

  if (env && *env)
    return g_file_test (env, G_FILE_TEST_IS_EXECUTABLE) ? g_strdup (env) : NULL;
  if (g_file_test (SANDBOX_PROGRAM, G_FILE_TEST_IS_EXECUTABLE))
    return g_strdup (SANDBOX_PROGRAM);
  return g_find_program_in_path ("vibeos-sandbox");
}

const char *
devd_sandbox_state (void)
{
  g_autofree char *p = NULL;

  if (!devd_sandbox_enabled ())
    return "off";
  p = program ();
  return p ? "on" : "missing";
}

static char **
refuse (GError **error)
{
  g_set_error_literal (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED,
                       "the developer sandbox is not installed (vibeos-sandbox): nothing is run outside it. Install "
                       "the vibeos-sandbox package, or start vibeos-devd with VIBEOS_DEVD_SANDBOX=off to run your "
                       "own project's code with your own rights");
  return NULL;
}

gboolean
devd_sandbox_check (GError **error)
{
  if (strcmp (devd_sandbox_state (), "missing") != 0)
    return TRUE;
  refuse (error);
  return FALSE;
}

static void
add_all (GPtrArray *out, char **argv)
{
  for (int i = 0; argv[i]; i++)
    g_ptr_array_add (out, g_strdup (argv[i]));
}

static void
add2 (GPtrArray *out, const char *option, const char *value)
{
  g_ptr_array_add (out, g_strdup (option));
  g_ptr_array_add (out, g_strdup (value));
}

/* vibeos-sandbox dev: `ro` read-only, `rw` writable, the extra read-only directories, the network or not */
char **
devd_sandbox_wrap_dev (char **argv, const char *const *ro, const char *const *rw, const char *chdir, gboolean network,
                       GError **error)
{
  g_autofree char *vs = NULL;
  const char *extra = g_getenv ("VIBEOS_DEVD_SANDBOX_RO");
  g_auto (GStrv) extra_dirs = NULL;
  GPtrArray *out;

  if (!devd_sandbox_enabled ())
    return g_strdupv (argv);
  vs = program ();
  if (!vs)
    return refuse (error);

  out = g_ptr_array_new ();
  g_ptr_array_add (out, g_steal_pointer (&vs));
  g_ptr_array_add (out, g_strdup ("dev"));
  for (int i = 0; ro && ro[i]; i++)
    add2 (out, "--ro-bind", ro[i]);
  for (int i = 0; rw && rw[i]; i++)
    add2 (out, "--bind", rw[i]);
  extra_dirs = extra && *extra ? g_strsplit (extra, ":", -1) : NULL;
  for (int i = 0; extra_dirs && extra_dirs[i]; i++)
    if (*extra_dirs[i])
      add2 (out, "--ro-bind", extra_dirs[i]);
  if (network)
    g_ptr_array_add (out, g_strdup ("--network"));
  if (chdir)
    add2 (out, "--chdir", chdir);
  g_ptr_array_add (out, g_strdup ("--"));
  add_all (out, argv);
  g_ptr_array_add (out, NULL);
  return (char **) g_ptr_array_free (out, FALSE);
}

char **
devd_sandbox_wrap_session (char **argv, const char *home, const char *const *ro_home, const char *const *ro,
                           const char *const *rw, const char *chdir, const char *const *env,
                           const char *const *bus_calls, GError **error)
{
  g_autofree char *vs = devd_sandbox_enabled () ? program () : NULL;
  GPtrArray *out;

  if (!devd_sandbox_enabled ()) {
    g_set_error_literal (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED,
                         "a coding agent runs only in the developer sandbox, and vibeos-devd was started with it off "
                         "(VIBEOS_DEVD_SANDBOX=off): no session starts so");
    return NULL;
  }
  if (!vs) {
    g_set_error_literal (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED,
                         "the developer sandbox is not installed (vibeos-sandbox), and a coding agent runs only in "
                         "it. Install the vibeos-sandbox package");
    return NULL;
  }
  out = g_ptr_array_new ();
  g_ptr_array_add (out, g_steal_pointer (&vs));
  g_ptr_array_add (out, g_strdup ("dev"));
  if (home)
    add2 (out, "--home", home);
  for (int i = 0; home && ro_home && ro_home[i]; i++)
    add2 (out, "--ro-home", ro_home[i]);
  for (int i = 0; ro && ro[i]; i++)
    add2 (out, "--ro-bind", ro[i]);
  for (int i = 0; rw && rw[i]; i++)
    add2 (out, "--bind", rw[i]);
  g_ptr_array_add (out, g_strdup ("--network"));
  for (int i = 0; env && env[i]; i++) {
    const char *eq = strchr (env[i], '=');

    if (!eq)
      continue;
    g_ptr_array_add (out, g_strdup ("--setenv"));
    g_ptr_array_add (out, g_strndup (env[i], eq - env[i]));
    g_ptr_array_add (out, g_strdup (eq + 1));
  }
  for (int i = 0; bus_calls && bus_calls[i]; i++)
    add2 (out, "--bus-call", bus_calls[i]);
  if (chdir)
    add2 (out, "--chdir", chdir);
  g_ptr_array_add (out, g_strdup ("--"));
  add_all (out, argv);
  g_ptr_array_add (out, NULL);
  return (char **) g_ptr_array_free (out, FALSE);
}

/* the project read-only, `rw` writable, starting in the project */
static char **
wrap_dev (char **argv, const char *project_dir, const char *rw, gboolean network, GError **error)
{
  const char *ro[] = { project_dir, NULL };
  const char *rws[] = { rw, NULL };

  return devd_sandbox_wrap_dev (argv, ro, rws, project_dir, network, error);
}

char **
devd_sandbox_wrap_build (char **argv, const char *project_dir, const char *build_dir, GError **error)
{
  return wrap_dev (argv, project_dir, build_dir, FALSE, error);
}

char **
devd_sandbox_wrap_fetch (char **argv, const char *project_dir, const char *subprojects_dir, GError **error)
{
  return wrap_dev (argv, project_dir, subprojects_dir, TRUE, error);
}

char **
devd_sandbox_wrap_run (const char *app_id, char **argv, const char *project_dir, const char *build_dir,
                       char **permissions, char **usb, GError **error)
{
  g_autofree char *vs = NULL;
  g_autofree char *declared = NULL;
  GPtrArray *out;

  if (!devd_sandbox_enabled ())
    return g_strdupv (argv);
  vs = program ();
  if (!vs)
    return refuse (error);

  declared = g_strjoinv (",", permissions ? permissions : (char *[]) { NULL });
  out = g_ptr_array_new ();
  g_ptr_array_add (out, g_steal_pointer (&vs));
  g_ptr_array_add (out, g_strdup ("run"));
  add2 (out, "--ro-bind", project_dir);
  add2 (out, "--ro-bind", build_dir);
  add2 (out, "--declared", declared);
  if (usb && usb[0]) {
    g_autofree char *devices = g_strjoinv (",", usb);

    add2 (out, "--usb", devices);
  }
  add2 (out, "--chdir", project_dir);
  g_ptr_array_add (out, g_strdup (app_id));
  g_ptr_array_add (out, g_strdup ("--"));
  add_all (out, argv);
  g_ptr_array_add (out, NULL);
  return (char **) g_ptr_array_free (out, FALSE);
}
