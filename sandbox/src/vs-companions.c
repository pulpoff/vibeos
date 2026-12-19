/* What an app needs to run in the sandbox (vs-companions.h) */
#include "vs-companions.h"

#include <string.h>

GKeyFile *
vs_companions_load (const VsDirs *dirs)
{
  GKeyFile *rules = g_key_file_new ();
  const char *env = g_getenv ("VIBEOS_SANDBOX_COMPANIONS");
  g_autofree char *path = env && *env ? g_strdup (env) : g_strconcat (dirs->sysroot, VS_COMPANIONS_PATH, NULL);
  g_autoptr (GError) error = NULL;
  if (!g_key_file_load_from_file (rules, path, G_KEY_FILE_NONE, &error)
      && !g_error_matches (error, G_FILE_ERROR, G_FILE_ERROR_NOENT)) {
    g_printerr ("vibeos-sandbox: %s: %s\n", path, error->message);
    g_key_file_free (rules);
    rules = g_key_file_new ();
  }
  return rules;
}

void
vs_needs_free (VsNeeds *needs)
{
  if (!needs)
    return;
  g_ptr_array_unref (needs->install);
  g_ptr_array_unref (needs->env);
  g_free (needs->x11_only);
  g_free (needs);
}

char **
vs_depends_names (const char *field)
{
  GStrvBuilder *names = g_strv_builder_new ();
  g_auto (GStrv) items = g_strsplit_set (field ? field : "", ",|", -1);
  for (guint i = 0; items[i]; i++) {
    /* "name:any (>= 1.0) [arm64] <!nocheck>": the name alone */
    char *s = g_strstrip (items[i]);
    gsize n = strcspn (s, " \t(:[<");
    if (n > 0) {
      g_autofree char *name = g_strndup (s, n);
      g_strv_builder_add (names, name);
    }
  }
  return g_strv_builder_unref_to_strv (names);
}

static gboolean
matches (GKeyFile *rules, const char *group, const char *package, const char *const *depends)
{
  g_auto (GStrv) match = g_key_file_get_string_list (rules, group, "Match", NULL, NULL);
  for (guint i = 0; match && match[i]; i++)
    if (!g_strcmp0 (match[i], package) || (depends && g_strv_contains (depends, match[i])))
      return TRUE;
  return FALSE;
}

static void
add_unique (GPtrArray *a, const char *s)
{
  for (guint i = 0; i < a->len; i++)
    if (!strcmp (a->pdata[i], s))
      return;
  g_ptr_array_add (a, g_strdup (s));
}

VsNeeds *
vs_needs_for (GKeyFile *rules, const char *package, const char *const *depends)
{
  VsNeeds *needs = g_new0 (VsNeeds, 1);
  needs->install = g_ptr_array_new_with_free_func (g_free);
  needs->env = g_ptr_array_new_with_free_func (g_free);
  g_autofree char *x11_only = NULL;
  gboolean other = FALSE;
  g_auto (GStrv) groups = g_key_file_get_groups (rules, NULL);
  for (guint i = 0; groups[i]; i++) {
    if (!matches (rules, groups[i], package, depends))
      continue;
    if (g_key_file_get_boolean (rules, groups[i], "X11Only", NULL)) {
      if (!x11_only)
        x11_only = g_strdup (groups[i]);
      continue;
    }
    other = TRUE;
    g_auto (GStrv) install = g_key_file_get_string_list (rules, groups[i], "Install", NULL, NULL);
    g_auto (GStrv) env = g_key_file_get_string_list (rules, groups[i], "Environment", NULL, NULL);
    for (guint j = 0; install && install[j]; j++)
      if (*install[j] && strcmp (install[j], package))
        add_unique (needs->install, install[j]);
    for (guint j = 0; env && env[j]; j++) {
      const char *eq = strchr (env[j], '=');
      if (eq && eq > env[j])
        add_unique (needs->env, env[j]);
    }
  }
  if (!other)
    needs->x11_only = g_steal_pointer (&x11_only);
  return needs;
}

static void
missing_free (VsMissing *m)
{
  g_free (m->companion);
  g_free (m->package);
  g_free (m->version);
  g_free (m);
}

GPtrArray *
vs_companions_missing (const VsDirs *dirs, GKeyFile *rules, GHashTable *installed)
{
  GPtrArray *missing = g_ptr_array_new_with_free_func ((GDestroyNotify) missing_free);
  g_autoptr (GPtrArray) names = vs_registry_list (dirs);
  for (guint i = 0; i < names->len; i++) {
    const VsDpkgPackage *d = g_hash_table_lookup (installed, names->pdata[i]);
    if (!d)
      continue;
    g_autoptr (VsNeeds) needs = vs_needs_for (rules, d->name, (const char *const *) d->depends);
    for (guint j = 0; j < needs->install->len; j++) {
      const char *c = needs->install->pdata[j];
      gboolean listed = FALSE;
      for (guint k = 0; k < missing->len && !listed; k++)
        listed = !strcmp (((VsMissing *) missing->pdata[k])->companion, c);
      if (listed || g_hash_table_contains (installed, c))
        continue;
      VsMissing *m = g_new0 (VsMissing, 1);
      m->companion = g_strdup (c);
      m->package = g_strdup (d->name);
      m->version = g_strdup (d->version);
      g_ptr_array_add (missing, m);
    }
  }
  return missing;
}

static char *
asked_path (const VsDirs *dirs)
{
  return g_build_filename (dirs->data_home, "vibeos-sandbox", "companions-asked", NULL);
}

static char *
asked_value (const VsMissing *m)
{
  return g_strconcat (m->package, " ", m->version, NULL);
}

gboolean
vs_companion_asked (const VsDirs *dirs, const VsMissing *m)
{
  g_autofree char *path = asked_path (dirs);
  g_autoptr (GKeyFile) k = g_key_file_new ();
  g_autofree char *value = asked_value (m);
  g_autofree char *was = NULL;
  return g_key_file_load_from_file (k, path, G_KEY_FILE_NONE, NULL)
         && (was = g_key_file_get_string (k, "Asked", m->companion, NULL)) && !strcmp (was, value);
}

void
vs_companion_mark (const VsDirs *dirs, const VsMissing *m)
{
  g_autofree char *path = asked_path (dirs);
  g_autofree char *dir = g_path_get_dirname (path);
  g_autoptr (GKeyFile) k = g_key_file_new ();
  g_autofree char *value = asked_value (m);
  g_key_file_load_from_file (k, path, G_KEY_FILE_NONE, NULL);
  g_key_file_set_string (k, "Asked", m->companion, value);
  g_mkdir_with_parents (dir, 0700);
  g_key_file_save_to_file (k, path, NULL);
}

/* A sandboxed app whose toolkit's part for Wayland is not installed (libreoffice-gtk3 for LibreOffice: apt installed
 * or updated it, or it came before the rules) gets it from App Installer, as an install from Software brings it.
 * Never by dpkg or apt from here: App Installer's own PackageKit transaction, after dpkg is done, which polkit allows
 * as for any install (or asks the PIN). Asked once for a version of the app: a "no" or a failure is not asked again
 * until the app is updated (Software installs it any time). */
guint
vs_companions_ask (const VsDirs *dirs, GDBusConnection *bus)
{
  g_autoptr (GHashTable) installed = vs_dpkg_installed (dirs, NULL);
  if (!installed)
    return 0;
  g_autoptr (GKeyFile) rules = vs_companions_load (dirs);
  g_autoptr (GPtrArray) missing = vs_companions_missing (dirs, rules, installed);
  g_autoptr (GDBusConnection) own = NULL;
  guint asked = 0;
  for (guint i = 0; i < missing->len; i++) {
    const VsMissing *m = missing->pdata[i];
    if (vs_companion_asked (dirs, m))
      continue;
    g_autoptr (GError) error = NULL;
    if (!bus && !(bus = own = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, &error))) {
      g_printerr ("vibeos-sandbox: %s needs %s: no session bus to ask App Installer: %s\n", m->package, m->companion,
                  error->message);
      return asked;
    }
    g_autoptr (GVariant) r = g_dbus_connection_call_sync (
        bus, "vibeos.Installer", "/vibeos/Installer", "vibeos.Installer1", "InstallPackage",
        g_variant_new ("(s@a{sv})", m->companion, g_variant_new_array (G_VARIANT_TYPE ("{sv}"), NULL, 0)),
        G_VARIANT_TYPE ("(u)"), G_DBUS_CALL_FLAGS_NONE, 60000, NULL, &error);
    if (!r) {
      g_printerr ("vibeos-sandbox: %s needs %s, and App Installer was not reached: %s\n", m->package, m->companion,
                  error->message);
      continue;
    }
    vs_companion_mark (dirs, m);
    asked++;
    g_print ("%s: needs %s here: App Installer installs it\n", m->package, m->companion);
  }
  return asked;
}
