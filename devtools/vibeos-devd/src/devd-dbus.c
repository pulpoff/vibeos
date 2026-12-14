#include "devd-dbus.h"

#include "devd-android.h"

#include "devd-caps.h"
#include "devd-db.h"
#include "devd-docs.h"
#include "devd-jobs.h"
#include "devd-package.h"
#include "devd-project.h"
#include "devd-sandbox.h"
#include "devd-sessions.h"

#include <string.h>

#define IFACE_PROJECTS "vibeos.Devd1.Projects"
#define IFACE_BUILDS   "vibeos.Devd1.Builds"
#define IFACE_RUNTIME  "vibeos.Devd1.Runtime"
#define IFACE_PACKAGES "vibeos.Devd1.Packages"
#define IFACE_SDK      "vibeos.Devd1.Sdk"
#define IFACE_SESSIONS "vibeos.Devd1.Sessions"
#define IFACE_ANDROID  "vibeos.Devd1.Android"

static GDBusConnection *bus;
static GDBusNodeInfo *node;
static GArray *registrations;
static void (*activity) (void);

/* ---- helpers --------------------------------------------------------------------------------------------------- */

static GVariant *
strv_of (GPtrArray *list)
{
  g_autofree const char **v = g_new0 (const char *, list->len + 1);

  for (guint i = 0; i < list->len; i++)
    v[i] = list->pdata[i];
  return g_variant_new_strv (v, (gssize) list->len);
}

static void
add (GVariantBuilder *b, const char *key, GVariant *value)
{
  g_variant_builder_add (b, "{sv}", key, value);
}

static GVariant *
job_info (const DevdJobRow *row)
{
  GVariantBuilder b;

  g_variant_builder_init (&b, G_VARIANT_TYPE ("a{sv}"));
  add (&b, "id", g_variant_new_uint32 (row->id));
  add (&b, "project", g_variant_new_string (row->project));
  add (&b, "kind", g_variant_new_string (row->kind));
  add (&b, "state", g_variant_new_string (row->state));
  add (&b, "exit-status", g_variant_new_int32 (row->exit_status));
  add (&b, "started", g_variant_new_int64 (row->started));
  add (&b, "finished", g_variant_new_int64 (row->finished));
  add (&b, "log-size", g_variant_new_uint64 (devd_jobs_log_size (row->id)));
  return g_variant_new ("(@a{sv})", g_variant_builder_end (&b));
}

static GVariant *
project_info (const char *id, GError **error)
{
  g_autoptr (VdManifest) m = devd_project_manifest (id, error);
  g_autoptr (GPtrArray) problems = NULL;
  g_autofree char *path = NULL;
  g_autofree char *exe = NULL;
  GVariantBuilder b;

  if (!m)
    return NULL;
  problems = devd_project_validate (id, error);
  path = devd_project_path (id, error);
  if (!problems || !path)
    return NULL;
  exe = devd_project_executable (id, NULL);
  g_variant_builder_init (&b, G_VARIANT_TYPE ("a{sv}"));
  add (&b, "id", g_variant_new_string (id));
  add (&b, "name", g_variant_new_string (m->name ? m->name : ""));
  add (&b, "version", g_variant_new_string (m->version ? m->version : ""));
  add (&b, "summary", g_variant_new_string (m->summary ? m->summary : ""));
  add (&b, "path", g_variant_new_string (path));
  add (&b, "executable", g_variant_new_string (exe ? exe : ""));
  add (&b, "built", g_variant_new_boolean (devd_project_is_built (id)));
  add (&b, "valid", g_variant_new_boolean (problems->len == 0));
  add (&b, "permissions", g_variant_new_strv ((const char *const *) m->permissions, -1));
  add (&b, "problems", strv_of (problems));
  /* how its code runs here: in the developer sandbox and with the resource caps, "on", "off" or "missing" */
  add (&b, "sandbox", g_variant_new_string (devd_sandbox_state ()));
  add (&b, "caps", g_variant_new_string (devd_caps_state ()));
  return g_variant_new ("(@a{sv})", g_variant_builder_end (&b));
}

/* ---- the calls ------------------------------------------------------------------------------------------------- */

/* `own`: the caller is in a coding agent's session on that project, and sees no other */
static GVariant *
call_projects (const char *method, GVariant *params, const char *own, GError **error)
{
  if (!strcmp (method, "ListTemplates")) {
    g_auto (GStrv) names = devd_templates_list ();

    return g_variant_new ("(^as)", names);
  }
  if (!strcmp (method, "CreateProject")) {
    const char *template, *id, *name;
    g_autofree char *path = NULL;

    g_variant_get (params, "(&s&s&s)", &template, &id, &name);
    path = devd_project_create (template, id, name, error);
    if (!path)
      return NULL;
    devd_db_audit ("create", id, template);
    return g_variant_new ("(s)", path);
  }
  if (!strcmp (method, "SetIcon")) {
    const char *id, *glyph, *color;

    g_variant_get (params, "(&s&s&s)", &id, &glyph, &color);
    if (!devd_project_set_icon (id, glyph, color, error))
      return NULL;
    devd_db_audit ("icon", id, glyph);
    return g_variant_new ("()");
  }
  if (!strcmp (method, "ListProjects")) {
    g_autoptr (GPtrArray) list = devd_project_list ();
    GVariantBuilder b;

    g_variant_builder_init (&b, G_VARIANT_TYPE ("a(ssss)"));
    for (guint i = 0; i < list->len; i++) {
      DevdProject *p = list->pdata[i];

      if (own && strcmp (p->id, own) != 0)
        continue;
      g_variant_builder_add (&b, "(ssss)", p->id, p->name, p->version, p->path);
    }
    return g_variant_new ("(a(ssss))", &b);
  }
  if (!strcmp (method, "GetProject")) {
    const char *id;

    g_variant_get (params, "(&s)", &id);
    return project_info (id, error);
  }
  if (!strcmp (method, "ValidateProject")) {
    const char *id;
    g_autoptr (GPtrArray) problems = NULL;

    g_variant_get (params, "(&s)", &id);
    problems = devd_project_validate (id, error);
    return problems ? g_variant_new ("(@as)", strv_of (problems)) : NULL;
  }
  g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD, "no method %s", method);
  return NULL;
}

static gboolean
may_see (guint session, const char *sender, GError **error)
{
  if (devd_sessions_may_see (session, sender))
    return TRUE;
  g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_ACCESS_DENIED,
               "%u is a sign-in that another program started: only it reads what it writes", session);
  return FALSE;
}

static GVariant *
call_builds (const char *sender, const char *method, GVariant *params, GError **error)
{
  if (!strcmp (method, "StartBuild")) {
    const char *id;
    guint job;

    g_variant_get (params, "(&s)", &id);
    job = devd_jobs_build (id, error);
    return job ? g_variant_new ("(u)", job) : NULL;
  }
  if (!strcmp (method, "CancelJob")) {
    guint job;

    g_variant_get (params, "(u)", &job);
    return devd_jobs_cancel (job, error) ? g_variant_new ("()") : NULL;
  }
  if (!strcmp (method, "GetJob")) {
    guint job;
    g_autoptr (DevdJobRow) row = NULL;

    g_variant_get (params, "(u)", &job);
    row = devd_db_job_get (job);
    if (!row) {
      g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FILE_NOT_FOUND, "there is no job %u", job);
      return NULL;
    }
    return job_info (row);
  }
  if (!strcmp (method, "ListJobs")) {
    const char *id;
    g_autoptr (GPtrArray) rows = NULL;
    GVariantBuilder b;

    g_variant_get (params, "(&s)", &id);
    rows = devd_db_jobs_of (id, 50);
    g_variant_builder_init (&b, G_VARIANT_TYPE ("a(ussi)"));
    for (guint i = 0; i < rows->len; i++) {
      DevdJobRow *r = rows->pdata[i];

      g_variant_builder_add (&b, "(ussi)", r->id, r->kind, r->state, r->exit_status);
    }
    return g_variant_new ("(a(ussi))", &b);
  }
  if (!strcmp (method, "GetJobLog")) {
    guint job;
    guint64 offset, next;
    g_autoptr (DevdJobRow) row = NULL;
    g_autoptr (GBytes) data = NULL;

    g_variant_get (params, "(ut)", &job, &offset);
    row = devd_db_job_get (job);
    if (!row) {
      g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FILE_NOT_FOUND, "there is no job %u", job);
      return NULL;
    }
    if (!may_see (job, sender, error))
      return NULL;
    data = devd_jobs_log_read (job, offset, &next);
    return g_variant_new ("(@ayt)",
                          g_variant_new_fixed_array (G_VARIANT_TYPE_BYTE, g_bytes_get_data (data, NULL),
                                                     g_bytes_get_size (data), 1), next);
  }
  g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD, "no method %s", method);
  return NULL;
}

static GVariant *
call_runtime (const char *method, GVariant *params, GError **error)
{
  if (!strcmp (method, "Launch")) {
    const char *id, *token;
    guint job;

    g_variant_get (params, "(&s&s)", &id, &token);
    job = devd_jobs_run (id, token, error);
    return job ? g_variant_new ("(u)", job) : NULL;
  }
  if (!strcmp (method, "Screenshot")) {
    const char *id;
    g_autoptr (GBytes) png = NULL;

    g_variant_get (params, "(&s)", &id);
    png = devd_jobs_screenshot (id, error);
    return png ? g_variant_new ("(@ay)", g_variant_new_fixed_array (G_VARIANT_TYPE_BYTE, g_bytes_get_data (png, NULL),
                                                                      g_bytes_get_size (png), 1))
               : NULL;
  }
  g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD, "no method %s", method);
  return NULL;
}

static GVariant *
call_android (const char *method, GVariant *params, GError **error)
{
  if (!strcmp (method, "ListApps"))
    return devd_android_list (error);
  if (!strcmp (method, "Open")) {
    const char *app;
    g_autofree char *screen = NULL;

    g_variant_get (params, "(&s)", &app);
    screen = devd_android_open (app, error);
    return screen ? g_variant_new ("(s)", screen) : NULL;
  }
  if (!strcmp (method, "Screen")) {
    g_autofree char *screen = devd_android_screen (error);

    return screen ? g_variant_new ("(s)", screen) : NULL;
  }
  if (!strcmp (method, "Tap")) {
    const char *button;
    g_autofree char *screen = NULL;

    g_variant_get (params, "(&s)", &button);
    screen = devd_android_tap (button, error);
    return screen ? g_variant_new ("(s)", screen) : NULL;
  }
  if (!strcmp (method, "Type")) {
    const char *button, *text;
    gboolean enter;
    g_autofree char *screen = NULL;

    g_variant_get (params, "(&s&sb)", &button, &text, &enter);
    screen = devd_android_type (button, text, enter, error);
    return screen ? g_variant_new ("(s)", screen) : NULL;
  }
  if (!strcmp (method, "Scroll")) {
    const char *direction;
    g_autofree char *screen = NULL;

    g_variant_get (params, "(&s)", &direction);
    screen = devd_android_scroll (direction, error);
    return screen ? g_variant_new ("(s)", screen) : NULL;
  }
  if (!strcmp (method, "Back")) {
    g_autofree char *screen = devd_android_back (error);

    return screen ? g_variant_new ("(s)", screen) : NULL;
  }
  g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD, "no method %s", method);
  return NULL;
}

static GVariant *
call_packages (const char *method, GVariant *params, GError **error)
{
  const char *id;
  guint job = 0;

  g_variant_get (params, "(&s)", &id);
  if (!strcmp (method, "GetPackage")) {
    g_autofree char *path = devd_project_path (id, error);

    return path ? devd_package_info (id, error) : NULL;
  }
  if (!strcmp (method, "CreatePackage"))
    job = devd_jobs_package (id, error);
  else if (!strcmp (method, "ValidatePackage"))
    job = devd_jobs_validate (id, error);
  else if (!strcmp (method, "InstallPackage"))
    job = devd_jobs_install (id, error);
  else
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD, "no method %s", method);
  return job ? g_variant_new ("(u)", job) : NULL;
}

static GVariant *
call_sdk (const char *method, GVariant *params, GError **error)
{
  if (!strcmp (method, "ListDocs")) {
    g_auto (GStrv) paths = devd_docs_list ();

    return g_variant_new ("(^as)", paths);
  }
  if (!strcmp (method, "SearchDocs")) {
    const char *query;
    guint max;
    g_autoptr (GPtrArray) hits = NULL;
    GVariantBuilder b;

    g_variant_get (params, "(&su)", &query, &max);
    hits = devd_docs_search (query, max, error);
    if (!hits)
      return NULL;
    g_variant_builder_init (&b, G_VARIANT_TYPE ("a(sus)"));
    for (guint i = 0; i < hits->len; i++) {
      DevdDocHit *h = hits->pdata[i];

      g_variant_builder_add (&b, "(sus)", h->path, h->line, h->text);
    }
    return g_variant_new ("(a(sus))", &b);
  }
  if (!strcmp (method, "ReadDoc")) {
    const char *path;
    g_autofree char *text = NULL;

    g_variant_get (params, "(&s)", &path);
    text = devd_docs_read (path, error);
    return text ? g_variant_new ("(s)", text) : NULL;
  }
  g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD, "no method %s", method);
  return NULL;
}

static GVariant *
call_sessions (GDBusConnection *connection, const char *sender, const char *method, GVariant *params, GError **error)
{
  if (!strcmp (method, "GetDevMode"))
    return g_variant_new ("(@a{sv})", devd_sessions_dev_mode ());
  if (!strcmp (method, "ListProfiles"))
    return g_variant_new ("(@aa{sv})", devd_sessions_profiles ());
  if (!strcmp (method, "StartSession")) {
    const char *project, *profile, *prompt;
    g_autoptr (GVariant) options = NULL;
    guint session;

    g_variant_get (params, "(&s&s&s@a{sv})", &project, &profile, &prompt, &options);
    session = devd_sessions_start (project, profile, prompt, options, error);
    return session ? g_variant_new ("(u)", session) : NULL;
  }
  if (!strcmp (method, "InstallAgent") || !strcmp (method, "SignIn")) {
    const char *profile;
    g_autoptr (GVariant) options = NULL;
    guint session;

    g_variant_get (params, "(&s@a{sv})", &profile, &options);
    session = !strcmp (method, "InstallAgent") ? devd_sessions_install (profile, options, error)
                                               : devd_sessions_sign_in (profile, options, connection, sender, error);
    return session ? g_variant_new ("(u)", session) : NULL;
  }
  if (!strcmp (method, "SendInput")) {
    const char *text;
    guint session;

    g_variant_get (params, "(u&s)", &session, &text);
    return devd_sessions_input (session, text, sender, error) ? g_variant_new ("()") : NULL;
  }
  if (!strcmp (method, "StopSession")) {
    guint session;

    g_variant_get (params, "(u)", &session);
    return devd_sessions_stop (session, error) ? g_variant_new ("()") : NULL;
  }
  if (!strcmp (method, "GetSession")) {
    guint session;
    GVariant *info;

    g_variant_get (params, "(u)", &session);
    info = devd_sessions_info (session, sender, error);
    return info ? g_variant_new ("(@a{sv})", info) : NULL;
  }
  if (!strcmp (method, "ListSessions")) {
    const char *project;

    g_variant_get (params, "(&s)", &project);
    if (*project) {
      g_autofree char *path = devd_project_path (project, error);

      if (!path)
        return NULL;
    }
    return g_variant_new ("(@aa{sv})", devd_sessions_list (project, sender));
  }
  if (!strcmp (method, "ReadOutput")) {
    guint session;
    guint64 offset, next;
    g_autoptr (GBytes) data = NULL;

    g_variant_get (params, "(ut)", &session, &offset);
    if (!devd_sessions_is_session (session)) {
      g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FILE_NOT_FOUND, "there is no session %u", session);
      return NULL;
    }
    if (!may_see (session, sender, error))
      return NULL;
    data = devd_jobs_log_read (session, offset, &next);
    return g_variant_new ("(@ayt)",
                          g_variant_new_fixed_array (G_VARIANT_TYPE_BYTE, g_bytes_get_data (data, NULL),
                                                     g_bytes_get_size (data), 1), next);
  }
  g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD, "no method %s", method);
  return NULL;
}

/* ---- a coding agent's calls ------------------------------------------------------------------------------------ */

/* the project a call is about: its first argument when that is a project's id, the job's project when it is a job */
static char *
project_of_call (const char *iface, const char *method, GVariant *params)
{
  if (!strcmp (iface, IFACE_BUILDS) &&
      (!strcmp (method, "CancelJob") || !strcmp (method, "GetJob") || !strcmp (method, "GetJobLog"))) {
    guint job;
    g_autoptr (DevdJobRow) row = NULL;

    g_variant_get_child (params, 0, "u", &job);
    row = devd_db_job_get (job);
    return row ? g_strdup (row->project) : NULL;
  }
  if (g_variant_n_children (params) > 0) {
    g_autoptr (GVariant) first = g_variant_get_child_value (params, 0);

    if (g_variant_is_of_type (first, G_VARIANT_TYPE_STRING))
      return g_variant_dup_string (first, NULL);
  }
  return NULL;
}

/* A call that comes from inside a coding agent's session (through its bus filter) is for its own project only: no
 * Sessions, no new project, nothing of another project's. Its bus filter lets through only the interfaces a session
 * may call; this is the rest of it. FALSE with `error`. */
static gboolean
session_may_call (GDBusConnection *bus, const char *sender, const char *iface, const char *method, GVariant *params,
                  char **own, GError **error)
{
  static const char *const any_project[] = { "ListTemplates", "ListProjects", NULL };
  static const char *const tools[] = { IFACE_PROJECTS, IFACE_BUILDS, IFACE_RUNTIME, IFACE_PACKAGES, IFACE_SDK,
                                       IFACE_ANDROID, NULL };
  g_autofree char *about = NULL;
  gboolean ended;
  guint session = devd_sessions_caller (bus, sender, own, &ended);

  if (session == 0)
    return TRUE;
  if (session == G_MAXUINT) {
    g_set_error_literal (error, G_DBUS_ERROR, G_DBUS_ERROR_ACCESS_DENIED, "vibeos-devd cannot tell who is calling");
    return FALSE;
  }
  if (ended) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_ACCESS_DENIED, "the coding agent's session %u has ended", session);
    return FALSE;
  }
  if (!g_strv_contains (tools, iface) || (!strcmp (iface, IFACE_PROJECTS) && !strcmp (method, "CreateProject")))
    goto denied;
  if (!strcmp (iface, IFACE_SDK) || !strcmp (iface, IFACE_ANDROID)
      || (!strcmp (iface, IFACE_PROJECTS) && g_strv_contains (any_project, method)))
    return TRUE;
  about = project_of_call (iface, method, params);
  /* (a job that is not there: the call says so itself) */
  if (!about && !strcmp (iface, IFACE_BUILDS) && strcmp (method, "StartBuild") && strcmp (method, "ListJobs"))
    return TRUE;
  if (about && !strcmp (about, *own))
    return TRUE;
denied:
  g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_ACCESS_DENIED,
               "a coding agent's session works on its own project only (%s): %s.%s is not for it", *own, iface,
               method);
  return FALSE;
}

static void
on_method_call (GDBusConnection *connection, const char *sender, const char *path, const char *iface,
                const char *method, GVariant *params, GDBusMethodInvocation *invocation, gpointer data)
{
  GError *error = NULL;
  GVariant *result = NULL;
  g_autofree char *own = NULL;

  if (activity)
    activity ();
  if (!session_may_call (connection, sender, iface, method, params, &own, &error))
    result = NULL;
  else if (!strcmp (iface, IFACE_PROJECTS))
    result = call_projects (method, params, own, &error);
  else if (!strcmp (iface, IFACE_BUILDS))
    result = call_builds (sender, method, params, &error);
  else if (!strcmp (iface, IFACE_PACKAGES))
    result = call_packages (method, params, &error);
  else if (!strcmp (iface, IFACE_SDK))
    result = call_sdk (method, params, &error);
  else if (!strcmp (iface, IFACE_SESSIONS))
    result = call_sessions (connection, sender, method, params, &error);
  else if (!strcmp (iface, IFACE_ANDROID))
    result = call_android (method, params, &error);
  else
    result = call_runtime (method, params, &error);

  if (result) {
    g_dbus_method_invocation_return_value (invocation, result);
  } else {
    g_dbus_method_invocation_return_gerror (invocation, error);
    g_error_free (error);
  }
}

static const GDBusInterfaceVTable vtable = { on_method_call, NULL, NULL, { 0 } };

/* ---- the signals ----------------------------------------------------------------------------------------------- */

static void
emit_on (const char *iface, const char *signal, GVariant *params)
{
  if (activity)
    activity ();
  if (bus)
    g_dbus_connection_emit_signal (bus, NULL, DEVD_OBJECT_PATH, iface, signal, params, NULL);
  else
    g_variant_unref (g_variant_ref_sink (params));
}

static void
emit (const char *signal, GVariant *params)
{
  emit_on (IFACE_BUILDS, signal, params);
}

static void
on_started (guint job, const char *project, const char *kind, gpointer data)
{
  emit ("JobStarted", g_variant_new ("(uss)", job, project, kind));
}

static void
on_progress (guint job, const char *phase, gpointer data)
{
  emit ("JobProgress", g_variant_new ("(us)", job, phase));
}

static void
on_failed (guint job, const char *message, gpointer data)
{
  emit ("JobFailed", g_variant_new ("(us)", job, message));
}

static void
on_completed (guint job, const char *state, int exit_status, gpointer data)
{
  emit ("JobCompleted", g_variant_new ("(usi)", job, state, exit_status));
  devd_sessions_job_completed (job, state);
}

const DevdJobEvents *
devd_dbus_job_events (void)
{
  static const DevdJobEvents events = { on_started, on_progress, on_failed, on_completed };

  return &events;
}

static void
on_dev_mode_changed (gboolean enabled, gpointer data)
{
  emit_on (IFACE_SESSIONS, "DevModeChanged", g_variant_new ("(b)", enabled));
}

static void
on_session_changed (guint session, const char *state, const char *stopped_by, gpointer data)
{
  emit_on (IFACE_SESSIONS, "SessionChanged", g_variant_new ("(uss)", session, state, stopped_by));
}

static void
on_session_output (guint session, guint64 size, gpointer data)
{
  emit_on (IFACE_SESSIONS, "SessionOutput", g_variant_new ("(ut)", session, size));
}

/* to its starter only */
static void
on_session_link (guint session, const char *url, const char *to, gpointer data)
{
  GVariant *params = g_variant_ref_sink (g_variant_new ("(us)", session, url));

  if (activity)
    activity ();
  if (bus && to)
    g_dbus_connection_emit_signal (bus, to, DEVD_OBJECT_PATH, IFACE_SESSIONS, "SessionLink", params, NULL);
  g_variant_unref (params);
}

const DevdSessionEvents *
devd_dbus_session_events (void)
{
  static const DevdSessionEvents events = { on_dev_mode_changed, on_session_changed, on_session_output,
                                            on_session_link };

  return &events;
}

/* ---- registering ----------------------------------------------------------------------------------------------- */

gboolean
devd_dbus_register (GDBusConnection *connection, void (*activity_cb) (void), GError **error)
{
  g_autoptr (GBytes) xml = g_resources_lookup_data ("/vibeos/Devd/vibeos.Devd1.xml", 0, error);

  if (!xml)
    return FALSE;
  node = g_dbus_node_info_new_for_xml ((const char *) g_bytes_get_data (xml, NULL), error);
  if (!node)
    return FALSE;
  bus = g_object_ref (connection);
  activity = activity_cb;
  registrations = g_array_new (FALSE, FALSE, sizeof (guint));
  for (guint i = 0; node->interfaces[i]; i++) {
    guint id = g_dbus_connection_register_object (bus, DEVD_OBJECT_PATH, node->interfaces[i], &vtable, NULL, NULL,
                                                  error);

    if (!id)
      return FALSE;
    g_array_append_val (registrations, id);
  }
  return TRUE;
}

void
devd_dbus_unregister (void)
{
  for (guint i = 0; registrations && i < registrations->len; i++)
    g_dbus_connection_unregister_object (bus, g_array_index (registrations, guint, i));
  g_clear_pointer (&registrations, g_array_unref);
  g_clear_pointer (&node, g_dbus_node_info_unref);
  g_clear_object (&bus);
}
