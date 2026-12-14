/* vibe-sdk: the developer's command line. A thin client of vibeos-devd (vibeos.Devd1, dbus/vibeos.Devd1.xml in
 * vibeos-devd): everything it does, App Studio and the agents' adapter do through the same calls.
 *
 *   vibe-sdk templates
 *   vibe-sdk init [--template NAME] [--name TEXT] APP_ID     a new project, in ~/.local/share/vibeos/projects/APP_ID
 *   vibe-sdk list
 *   vibe-sdk icons                                            the Font Awesome glyphs an icon may use
 *   vibe-sdk icon GLYPH COLOR [PROJECT]                       the app's icon: GLYPH (calculator) in white on COLOR
 *                                                             (#1e88e5, or blue): a new project has one already
 *   vibe-sdk check [PROJECT]                                  every problem with the manifest and files; exit 1 if any
 *   vibe-sdk build [PROJECT]                                  builds, showing the output; exit 1 if it fails
 *   vibe-sdk run [--follow] [PROJECT]                         starts the built program; --follow shows its output
 *   vibe-sdk jobs [PROJECT]
 *   vibe-sdk log [--follow] JOB
 *   vibe-sdk cancel JOB
 *   vibe-sdk package [--check] [PROJECT]                      makes the project's .deb (--check: checks the one
 *                                                             made last again); exit 1 if it fails
 *   vibe-sdk install [PROJECT]                                hands the package to App Installer, which asks you
 *   vibe-sdk docs [QUERY…] | docs --read PATH                 the SDK's documents: every one, the lines with every
 *                                                             word of QUERY, or one of them
 *
 * PROJECT is an app id, or the project's directory (. in it); left out, the project in the current directory. */
#include "vd-icon.h"
#include "vd-manifest.h"

#include <gio/gio.h>
#include <glib/gi18n.h>
#include <glib-object.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define BUS_NAME  "vibeos.Devd"
#define OBJECT    "/vibeos/Devd"
#define PROJECTS  "vibeos.Devd1.Projects"
#define BUILDS    "vibeos.Devd1.Builds"
#define RUNTIME   "vibeos.Devd1.Runtime"
#define PACKAGES  "vibeos.Devd1.Packages"
#define SDK       "vibeos.Devd1.Sdk"

static GDBusConnection *bus;

static int
fail (const char *fmt, ...) G_GNUC_PRINTF (1, 2);

static int
fail (const char *fmt, ...)
{
  va_list ap;
  g_autofree char *text = NULL;

  va_start (ap, fmt);
  text = g_strdup_vprintf (fmt, ap);
  va_end (ap);
  g_printerr ("vibe-sdk: %s\n", text);
  return 1;
}

static GVariant *
call (const char *iface, const char *method, GVariant *params, GError **error)
{
  GVariant *result = g_dbus_connection_call_sync (bus, BUS_NAME, OBJECT, iface, method, params, NULL,
                                                  G_DBUS_CALL_FLAGS_NONE, 60000, NULL, error);

  if (!result && error && *error)
    g_dbus_error_strip_remote_error (*error);
  return result;
}

static int
dbus_fail (GError *error)
{
  int rc = fail ("%s", error->message);

  g_error_free (error);
  return rc;
}

/* ---- which project --------------------------------------------------------------------------------------------- */

/* the app id of the project in `dir`, from its manifest */
static char *
id_of_dir (const char *dir, GError **error)
{
  g_autofree char *file = g_build_filename (dir, VD_MANIFEST_FILE, NULL);
  g_autoptr (VdManifest) m = vd_manifest_load (file, error);

  if (!m)
    return NULL;
  if (!m->id) {
    g_set_error (error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "%s has no app.id", file);
    return NULL;
  }
  return g_strdup (m->id);
}

/* the project the arguments name: an id, a directory, or (no argument) the current directory. A directory must be the
 * project itself: the daemon works on the one in its own projects directory, so another copy of it would be built
 * as that one. */
static char *
resolve_project (const char *arg, GError **error)
{
  g_autofree char *dir = NULL;
  g_autofree char *id = NULL;

  if (arg && !strchr (arg, '/') && strcmp (arg, ".") && strcmp (arg, ".."))
    return g_strdup (arg);

  dir = g_canonicalize_filename (arg ? arg : ".", NULL);
  id = id_of_dir (dir, error);
  if (id) {
    g_autoptr (GVariant) info = call (PROJECTS, "GetProject", g_variant_new ("(s)", id), error);
    g_autoptr (GVariant) dict = info ? g_variant_get_child_value (info, 0) : NULL;
    const char *path = NULL;

    if (!dict)
      return NULL;
    g_variant_lookup (dict, "path", "&s", &path);
    if (!path) {
      g_set_error (error, G_FILE_ERROR, G_FILE_ERROR_FAILED, "the daemon did not say where %s is", id);
      return NULL;
    } else {
      g_autofree char *real = g_canonicalize_filename (path, NULL);

      if (strcmp (real, dir)) {
        g_set_error (error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                     "%s has the id %s, but the project %s is at %s: work in that one", dir, id, id, real);
        return NULL;
      }
    }
    return g_steal_pointer (&id);
  }
  if (!arg)
    g_prefix_error (error, "no project here and none named (give an app id or a directory): ");
  return NULL;
}

/* ---- jobs ------------------------------------------------------------------------------------------------------ */

static const char *
job_state (guint job, int *exit_status, GError **error)
{
  g_autoptr (GVariant) reply = call (BUILDS, "GetJob", g_variant_new ("(u)", job), error);
  g_autoptr (GVariant) dict = reply ? g_variant_get_child_value (reply, 0) : NULL;
  static char state[16];
  const char *s = NULL;

  if (!dict)
    return NULL;
  g_variant_lookup (dict, "state", "&s", &s);
  g_variant_lookup (dict, "exit-status", "i", exit_status);
  g_strlcpy (state, s ? s : "", sizeof state);
  return state;
}

/* the log from `*offset`; returns how many bytes it wrote */
static gssize
drain (guint job, guint64 *offset, GError **error)
{
  g_autoptr (GVariant) reply = call (BUILDS, "GetJobLog", g_variant_new ("(ut)", job, *offset), error);
  g_autoptr (GVariant) bytes = NULL;
  gsize n;
  const guint8 *data;
  guint64 next;

  if (!reply)
    return -1;
  bytes = g_variant_get_child_value (reply, 0);
  g_variant_get_child (reply, 1, "t", &next);
  data = g_variant_get_fixed_array (bytes, &n, 1);
  if (n && fwrite (data, 1, n, stdout) != n)
    return -1;
  fflush (stdout);
  *offset = next;
  return (gssize) n;
}

/* shows the job's output as it comes, until it has finished (or, without `follow`, what there is now); the exit
 * status for vibe-sdk: 0 when it succeeded */
static int
show_job (guint job, gboolean follow)
{
  guint64 offset = 0;
  GError *error = NULL;
  int exit_status = -1;

  for (;;) {
    /* the state first, then the log: what it printed before it finished is all read when it has */
    const char *state = follow ? job_state (job, &exit_status, &error) : "";
    gssize n;
    gboolean finished;

    if (!state)
      return dbus_fail (error);
    finished = !follow || (strcmp (state, "queued") && strcmp (state, "running"));
    while ((n = drain (job, &offset, &error)) > 0)
      ;
    if (n < 0)
      return error ? dbus_fail (error) : fail ("cannot write the output");
    if (finished)
      break;
    g_usleep (150 * 1000);
  }
  if (!follow)
    return 0;
  {
    const char *state = job_state (job, &exit_status, &error);

    if (!state)
      return dbus_fail (error);
    return !strcmp (state, "succeeded") ? 0 : 1;
  }
}

/* ---- the commands ---------------------------------------------------------------------------------------------- */

static int
cmd_templates (void)
{
  GError *error = NULL;
  g_autoptr (GVariant) reply = call (PROJECTS, "ListTemplates", NULL, &error);
  g_autofree const char **names = NULL;

  if (!reply)
    return dbus_fail (error);
  g_variant_get (reply, "(^a&s)", &names);
  for (int i = 0; names[i]; i++)
    g_print ("%s\n", names[i]);
  return 0;
}

/* "top.example.notes" -> "Notes" */
static char *
default_name (const char *id)
{
  const char *last = strrchr (id, '.');
  g_autofree char *name = g_strdup (last ? last + 1 : id);

  if (*name)
    name[0] = g_ascii_toupper (name[0]);
  return g_steal_pointer (&name);
}

static int
cmd_init (int argc, char **argv)
{
  const char *template = "basic-gtk", *name = NULL, *id = NULL;
  g_autofree char *fallback = NULL;
  g_autoptr (GVariant) reply = NULL;
  GError *error = NULL;
  const char *path;

  for (int i = 0; i < argc; i++) {
    if (!strcmp (argv[i], "--template") && i + 1 < argc)
      template = argv[++i];
    else if (!strcmp (argv[i], "--name") && i + 1 < argc)
      name = argv[++i];
    else if (argv[i][0] != '-' && !id)
      id = argv[i];
    else
      return fail ("init: do not know %s", argv[i]);
  }
  if (!id)
    return fail ("init: give the new app's id, like top.example.notes");
  if (!name)
    name = fallback = default_name (id);
  reply = call (PROJECTS, "CreateProject", g_variant_new ("(sss)", template, id, name), &error);
  if (!reply)
    return dbus_fail (error);
  g_variant_get (reply, "(&s)", &path);
  g_print ("%s\n", path);
  return 0;
}

static int
cmd_list (void)
{
  GError *error = NULL;
  g_autoptr (GVariant) reply = call (PROJECTS, "ListProjects", NULL, &error);
  g_autoptr (GVariant) list = NULL;
  GVariantIter it;
  const char *id, *name, *version, *path;

  if (!reply)
    return dbus_fail (error);
  list = g_variant_get_child_value (reply, 0);
  g_variant_iter_init (&it, list);
  while (g_variant_iter_next (&it, "(&s&s&s&s)", &id, &name, &version, &path))
    g_print ("%s\t%s\t%s\t%s\n", id, name, version, path);
  return 0;
}

static int
cmd_icons (void)
{
  g_autofree char *names = vd_icon_names ();

  g_print ("%s", names);
  return 0;
}

static int
cmd_icon (int argc, char **argv)
{
  GError *error = NULL;
  g_autofree char *id = NULL;
  g_autoptr (GVariant) reply = NULL;

  if (argc < 2 || argc > 3)
    return fail ("icon: vibe-sdk icon GLYPH COLOR [PROJECT]  (vibe-sdk icons lists the glyphs)");
  id = resolve_project (argc > 2 ? argv[2] : NULL, &error);
  if (!id)
    return dbus_fail (error);
  reply = call (PROJECTS, "SetIcon", g_variant_new ("(sss)", id, argv[0], argv[1]), &error);
  if (!reply)
    return dbus_fail (error);
  g_print ("%s: icon %s on %s\n", id, argv[0], argv[1]);
  return 0;
}

static int
cmd_check (const char *arg)
{
  GError *error = NULL;
  g_autofree char *id = resolve_project (arg, &error);
  g_autoptr (GVariant) reply = NULL;
  g_autofree const char **problems = NULL;

  if (!id)
    return dbus_fail (error);
  reply = call (PROJECTS, "ValidateProject", g_variant_new ("(s)", id), &error);
  if (!reply)
    return dbus_fail (error);
  g_variant_get (reply, "(^a&s)", &problems);
  for (int i = 0; problems[i]; i++)
    g_print ("%s\n", problems[i]);
  if (!problems[0])
    g_print ("%s: no problems\n", id);
  return problems[0] ? 1 : 0;
}

static int
cmd_job_of (const char *iface, const char *method, const char *arg, gboolean follow)
{
  GError *error = NULL;
  g_autofree char *id = resolve_project (arg, &error);
  g_autoptr (GVariant) reply = NULL;
  guint job;

  if (!id)
    return dbus_fail (error);
  /* Launch also wants an xdg-activation token: none from a command line */
  reply = call (iface, method, strcmp (method, "Launch") ? g_variant_new ("(s)", id)
                                                          : g_variant_new ("(ss)", id, ""), &error);
  if (!reply)
    return dbus_fail (error);
  g_variant_get (reply, "(u)", &job);
  if (!follow) {
    g_print ("job %u\n", job);
    return 0;
  }
  return show_job (job, TRUE);
}

static int
cmd_jobs (const char *arg)
{
  GError *error = NULL;
  g_autofree char *id = resolve_project (arg, &error);
  g_autoptr (GVariant) reply = NULL;
  g_autoptr (GVariant) list = NULL;
  GVariantIter it;
  guint job;
  const char *kind, *state;
  int status;

  if (!id)
    return dbus_fail (error);
  reply = call (BUILDS, "ListJobs", g_variant_new ("(s)", id), &error);
  if (!reply)
    return dbus_fail (error);
  list = g_variant_get_child_value (reply, 0);
  g_variant_iter_init (&it, list);
  while (g_variant_iter_next (&it, "(u&s&si)", &job, &kind, &state, &status))
    g_print ("%u\t%s\t%s\t%d\n", job, kind, state, status);
  return 0;
}

static gboolean
parse_job (const char *text, guint *job)
{
  char *end;
  guint64 n = g_ascii_strtoull (text, &end, 10);

  *job = (guint) n;
  return *text && !*end && n > 0 && n < G_MAXUINT;
}

static int
cmd_log (int argc, char **argv)
{
  gboolean follow = FALSE;
  const char *arg = NULL;
  guint job;

  for (int i = 0; i < argc; i++) {
    if (!strcmp (argv[i], "--follow"))
      follow = TRUE;
    else if (!arg)
      arg = argv[i];
    else
      return fail ("log: do not know %s", argv[i]);
  }
  if (!arg || !parse_job (arg, &job))
    return fail ("log: give a job number");
  return show_job (job, follow);
}

static int
cmd_cancel (const char *arg)
{
  GError *error = NULL;
  g_autoptr (GVariant) reply = NULL;
  guint job;

  if (!arg || !parse_job (arg, &job))
    return fail ("cancel: give a job number");
  reply = call (BUILDS, "CancelJob", g_variant_new ("(u)", job), &error);
  return reply ? 0 : dbus_fail (error);
}

/* what GetPackage says, after a package job */
static int
show_package (const char *id)
{
  GError *error = NULL;
  g_autoptr (GVariant) reply = call (PACKAGES, "GetPackage", g_variant_new ("(s)", id), &error);
  g_autoptr (GVariant) dict = reply ? g_variant_get_child_value (reply, 0) : NULL;
  const char *name = "", *version = "", *file = "";
  g_autofree const char **problems = NULL;
  gboolean valid = FALSE;

  if (!dict)
    return dbus_fail (error);
  g_variant_lookup (dict, "package", "&s", &name);
  g_variant_lookup (dict, "version", "&s", &version);
  g_variant_lookup (dict, "file", "&s", &file);
  g_variant_lookup (dict, "valid", "b", &valid);
  g_variant_lookup (dict, "problems", "^a&s", &problems);
  g_print ("package: %s %s\nfile: %s\n", name, version, *file ? file : "none");
  for (int i = 0; problems && problems[i]; i++)
    g_print ("problem: %s\n", problems[i]);
  return valid ? 0 : 1;
}

static int
cmd_package (int argc, char **argv)
{
  gboolean check = FALSE;
  const char *arg = NULL;
  GError *error = NULL;
  g_autofree char *id = NULL;
  g_autoptr (GVariant) reply = NULL;
  guint job;
  int rc;

  for (int i = 0; i < argc; i++) {
    if (!strcmp (argv[i], "--check"))
      check = TRUE;
    else if (!arg)
      arg = argv[i];
    else
      return fail ("package: do not know %s", argv[i]);
  }
  if (!(id = resolve_project (arg, &error)))
    return dbus_fail (error);
  reply = call (PACKAGES, check ? "ValidatePackage" : "CreatePackage", g_variant_new ("(s)", id), &error);
  if (!reply)
    return dbus_fail (error);
  g_variant_get (reply, "(u)", &job);
  rc = show_job (job, TRUE);
  return show_package (id) || rc;
}

static int
cmd_docs (int argc, char **argv)
{
  GError *error = NULL;
  g_autoptr (GVariant) reply = NULL;

  if (argc == 2 && !strcmp (argv[0], "--read")) {
    const char *text;

    reply = call (SDK, "ReadDoc", g_variant_new ("(s)", argv[1]), &error);
    if (!reply)
      return dbus_fail (error);
    g_variant_get (reply, "(&s)", &text);
    g_print ("%s", text);
    return 0;
  }
  if (argc == 0) {
    g_autofree const char **paths = NULL;

    reply = call (SDK, "ListDocs", NULL, &error);
    if (!reply)
      return dbus_fail (error);
    g_variant_get (reply, "(^a&s)", &paths);
    for (int i = 0; paths[i]; i++)
      g_print ("%s\n", paths[i]);
    return 0;
  }
  {
    g_autofree char *query = g_strjoinv (" ", argv);
    g_autoptr (GVariant) hits = NULL;
    GVariantIter it;
    const char *path, *text;
    guint line, n = 0;

    reply = call (SDK, "SearchDocs", g_variant_new ("(su)", query, 50), &error);
    if (!reply)
      return dbus_fail (error);
    hits = g_variant_get_child_value (reply, 0);
    g_variant_iter_init (&it, hits);
    while (g_variant_iter_next (&it, "(&su&s)", &path, &line, &text)) {
      g_print ("%s:%u: %s\n", path, line, text);
      n++;
    }
    return n ? 0 : 1;
  }
}

static int
usage (void)
{
  g_printerr ("usage: vibe-sdk templates\n"
              "       vibe-sdk init [--template NAME] [--name TEXT] APP_ID\n"
              "       vibe-sdk list\n"
              "       vibe-sdk icons\n"
              "       vibe-sdk icon GLYPH COLOR [PROJECT]\n"
              "       vibe-sdk check [PROJECT]\n"
              "       vibe-sdk build [PROJECT]\n"
              "       vibe-sdk run [--follow] [PROJECT]\n"
              "       vibe-sdk jobs [PROJECT]\n"
              "       vibe-sdk log [--follow] JOB\n"
              "       vibe-sdk cancel JOB\n"
              "       vibe-sdk package [--check] [PROJECT]\n"
              "       vibe-sdk install [PROJECT]\n"
              "       vibe-sdk docs [QUERY...] | vibe-sdk docs --read PATH\n"
              "PROJECT is an app id or a directory; without one, the project in the current directory.\n");
  return 2;
}

int
main (int argc, char **argv)
{
  GError *error = NULL;
  const char *cmd = argc > 1 ? argv[1] : NULL;
  const char *arg = NULL;
  gboolean follow = FALSE;
  int rc;

  if (!cmd || !strcmp (cmd, "--help") || !strcmp (cmd, "-h"))
    return usage ();

  bus = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, &error);
  if (!bus)
    return dbus_fail (error);

  if (!strcmp (cmd, "templates"))
    rc = cmd_templates ();
  else if (!strcmp (cmd, "init"))
    rc = cmd_init (argc - 2, argv + 2);
  else if (!strcmp (cmd, "list"))
    rc = cmd_list ();
  else if (!strcmp (cmd, "log"))
    rc = cmd_log (argc - 2, argv + 2);
  else if (!strcmp (cmd, "cancel"))
    rc = cmd_cancel (argc > 2 ? argv[2] : NULL);
  else if (!strcmp (cmd, "package"))
    rc = cmd_package (argc - 2, argv + 2);
  else if (!strcmp (cmd, "docs"))
    rc = cmd_docs (argc - 2, argv + 2);
  else if (!strcmp (cmd, "icons"))
    rc = cmd_icons ();
  else if (!strcmp (cmd, "icon"))
    rc = cmd_icon (argc - 2, argv + 2);
  else if (!strcmp (cmd, "install")) {
    if (argc > 3)
      return fail ("install: do not know %s", argv[3]);
    rc = cmd_job_of (PACKAGES, "InstallPackage", argc > 2 ? argv[2] : NULL, TRUE);
  }
  else if (!strcmp (cmd, "check") || !strcmp (cmd, "build") || !strcmp (cmd, "run") || !strcmp (cmd, "jobs")) {
    for (int i = 2; i < argc; i++) {
      if (!strcmp (cmd, "run") && !strcmp (argv[i], "--follow"))
        follow = TRUE;
      else if (!arg)
        arg = argv[i];
      else
        return fail ("%s: do not know %s", cmd, argv[i]);
    }
    if (!strcmp (cmd, "check"))
      rc = cmd_check (arg);
    else if (!strcmp (cmd, "build"))
      rc = cmd_job_of (BUILDS, "StartBuild", arg, TRUE);
    else if (!strcmp (cmd, "run"))
      rc = cmd_job_of (RUNTIME, "Launch", arg, follow);
    else
      rc = cmd_jobs (arg);
  } else {
    g_printerr ("vibe-sdk: no command %s\n", cmd);
    rc = usage ();
  }
  g_object_unref (bus);
  return rc;
}
