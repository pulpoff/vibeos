/* The app and its settings schema: the keys it reads are the schema's, and it never aborts for want of them.
 * While dpkg installs or upgrades Podcasts, the schema is unpacked but compiled only later, by a trigger: a refresh the
 * timer ran meanwhile aborted ("Settings schema 'vibeos.Podcasts' is not installed", the S10e, 2026-12-18).
 *
 * test-settings APP GLIB-COMPILE-SCHEMAS SCHEMA.xml, with GSETTINGS_SCHEMA_DIR the build directory's */
#include "pod-settings.h"

#include <glib/gstdio.h>
#include <string.h>

static const char *app, *compiler, *schema_xml;

/* every key of the schema is one pod_settings_available checks, and the other way round */
static void
test_keys (void)
{
  GSettingsSchemaSource *source = g_settings_schema_source_get_default ();
  g_autoptr (GSettingsSchema) schema = g_settings_schema_source_lookup (source, "vibeos.Podcasts", TRUE);
  g_auto (GStrv) keys = NULL;
  const char *const *checked = pod_settings_keys ();
  g_autofree char *why = NULL;

  g_assert_nonnull (schema);
  keys = g_settings_schema_list_keys (schema);
  for (guint i = 0; keys[i]; i++)
    if (!g_strv_contains (checked, keys[i]))
      g_error ("the schema's key %s is not in pod-settings.c's list", keys[i]);
  for (guint i = 0; checked[i]; i++)
    g_assert_true (g_settings_schema_has_key (schema, checked[i]));
  g_assert_true (pod_settings_available (&why));
  g_assert_null (why);
}

/* runs the app (with `option`, or none: its window) with the schemas of `dir` alone (none when it has none): its exit
 * status and what it said */
static int
run (const char *dir, const char *option, char **err)
{
  g_autofree char *home = g_build_filename (dir, "home", NULL);
  g_auto (GStrv) env = g_get_environ ();
  const char *argv[] = { app, option, NULL };
  g_autoptr (GError) error = NULL;
  int status;

  g_mkdir_with_parents (home, 0700);
  env = g_environ_setenv (env, "GSETTINGS_SCHEMA_DIR", dir, TRUE);
  env = g_environ_setenv (env, "XDG_DATA_DIRS", dir, TRUE);
  env = g_environ_setenv (env, "XDG_DATA_HOME", home, TRUE);
  env = g_environ_setenv (env, "XDG_CACHE_HOME", home, TRUE);
  env = g_environ_setenv (env, "POD_DATA_DIR", home, TRUE);
  env = g_environ_setenv (env, "POD_CACHE_DIR", home, TRUE);
  env = g_environ_setenv (env, "GSETTINGS_BACKEND", "memory", TRUE);
  /* no window can open here: the app must have gone before it tries */
  env = g_environ_unsetenv (env, "WAYLAND_DISPLAY");
  env = g_environ_unsetenv (env, "DISPLAY");
  g_assert_true (g_spawn_sync (NULL, (char **) argv, env, G_SPAWN_STDOUT_TO_DEV_NULL, NULL, NULL, NULL, err,
                               &status, &error));
  g_assert_no_error (error);
  g_print ("# %s %s: %s", app, option ? option : "", *err);
  /* a signal (an abort) is a failure, whatever the status */
  g_assert_true (WIFEXITED (status));
  return WEXITSTATUS (status);
}

/* no schema at all: the timer's refresh leaves quietly (exit 0, the systemd unit not failed); the window cannot open
 * and says why */
static void
test_no_schema (void)
{
  g_autofree char *dir = g_dir_make_tmp ("podcasts-schema-XXXXXX", NULL);
  g_autofree char *err = NULL, *err2 = NULL;

  g_assert_cmpint (run (dir, "--refresh", &err), ==, 0);
  g_assert_nonnull (strstr (err, "vibeos.Podcasts is not installed"));
  g_assert_cmpint (run (dir, NULL, &err2), ==, 1);
  g_assert_nonnull (strstr (err2, "cannot start"));
}

/* the schema compiled from an older release (a key less): the same, as an upgrade's refresh would find it */
static void
test_older_schema (void)
{
  g_autofree char *dir = g_dir_make_tmp ("podcasts-schema-XXXXXX", NULL);
  g_autofree char *xml = NULL, *path = g_build_filename (dir, "vibeos.Podcasts.gschema.xml", NULL);
  g_autofree char *err = NULL, *err2 = NULL, *out = NULL, *compiled_err = NULL;
  const char *argv[] = { compiler, "--strict", dir, NULL };
  g_autoptr (GError) error = NULL;
  const char *key, *end;
  g_autoptr (GString) older = NULL;
  int status;

  g_assert_true (g_file_get_contents (schema_xml, &xml, NULL, &error));
  /* the last key left out */
  key = g_strrstr (xml, "<key name=");
  g_assert_nonnull (key);
  end = strstr (key, "</key>");
  g_assert_nonnull (end);
  older = g_string_new_len (xml, key - xml);
  g_string_append (older, end + strlen ("</key>"));
  g_assert_true (g_file_set_contents (path, older->str, -1, &error));
  g_assert_true (g_spawn_sync (NULL, (char **) argv, NULL, G_SPAWN_DEFAULT, NULL, NULL, &out, &compiled_err, &status,
                               &error));
  g_assert_no_error (error);
  g_assert_true (g_spawn_check_wait_status (status, &error));
  g_assert_cmpint (run (dir, "--refresh", &err), ==, 0);
  g_assert_nonnull (strstr (err, "has no key"));
  g_assert_cmpint (run (dir, NULL, &err2), ==, 1);
  g_assert_nonnull (strstr (err2, "has no key"));
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_assert_cmpint (argc, ==, 4);
  app = argv[1];
  compiler = argv[2];
  schema_xml = argv[3];
  g_test_add_func ("/settings/keys", test_keys);
  g_test_add_func ("/settings/no-schema", test_no_schema);
  g_test_add_func ("/settings/older-schema", test_older_schema);
  return g_test_run ();
}
