/* dev-mock: see dev-mock.h. */
#include "dev-mock.h"

#include <string.h>

#define LOG_CHUNK 1000          /* what one GetJobLog gives: less than devd's 64 KiB, so readers read on */

struct _DevMock {
  GMutex lock;
  GDBusConnection *bus;
  JsonObject *fixture;          /* its "projects" and "jobs" grow as things are asked */
  GPtrArray *calls;             /* "Method args" */
  GPtrArray *doing;
  guint *registered;
  guint n_registered;
  gboolean present;
  gint64 now;
};

static const char *const INTERFACES[] = { "vibeos.Devd1.Projects", "vibeos.Devd1.Builds", "vibeos.Devd1.Runtime",
                                          "vibeos.Devd1.Packages", "vibeos.Devd1.Sessions", NULL };

/* the coding agents' sessions (A13c) as their interface was settled, for as long as DEVD_XML is a devd's from before
 * them: once it has vibeos.Devd1.Sessions, that is what is served */
static const char SESSIONS_XML[] =
  "<node><interface name='vibeos.Devd1.Sessions'>"
  "<method name='GetDevMode'><arg type='a{sv}' name='info' direction='out'/></method>"
  "<signal name='DevModeChanged'><arg type='b' name='enabled'/></signal>"
  "<method name='ListProfiles'><arg type='aa{sv}' name='profiles' direction='out'/></method>"
  "<method name='StartSession'><arg type='s' name='project' direction='in'/><arg type='s' name='profile' direction='in'/>"
  "<arg type='s' name='prompt' direction='in'/><arg type='a{sv}' name='options' direction='in'/>"
  "<arg type='u' name='session' direction='out'/></method>"
  "<method name='StopSession'><arg type='u' name='session' direction='in'/></method>"
  "<method name='GetSession'><arg type='u' name='session' direction='in'/>"
  "<arg type='a{sv}' name='info' direction='out'/></method>"
  "<method name='ListSessions'><arg type='s' name='project' direction='in'/>"
  "<arg type='aa{sv}' name='sessions' direction='out'/></method>"
  "<method name='ReadOutput'><arg type='u' name='session' direction='in'/><arg type='t' name='offset' direction='in'/>"
  "<arg type='ay' name='data' direction='out'/><arg type='t' name='next_offset' direction='out'/></method>"
  "<signal name='SessionChanged'><arg type='u' name='session'/><arg type='s' name='state'/>"
  "<arg type='s' name='stopped_by'/></signal>"
  "<signal name='SessionOutput'><arg type='u' name='session'/><arg type='t' name='size'/></signal>"
  "</interface></node>";

static JsonArray *
array_of (JsonObject *o, const char *name)
{
  if (!json_object_has_member (o, name))
    json_object_set_array_member (o, name, json_array_new ());
  return json_object_get_array_member (o, name);
}

static const char *
string_of (JsonObject *o, const char *name, const char *fallback)
{
  return o && json_object_has_member (o, name) ? json_object_get_string_member (o, name) : fallback;
}

static GVariant *
strv_of (JsonObject *o, const char *name)
{
  GVariantBuilder b;
  JsonArray *a = o && json_object_has_member (o, name) ? json_object_get_array_member (o, name) : NULL;

  g_variant_builder_init (&b, G_VARIANT_TYPE ("as"));
  for (guint i = 0; a && i < json_array_get_length (a); i++)
    g_variant_builder_add (&b, "s", json_array_get_string_element (a, i));
  return g_variant_builder_end (&b);
}

static JsonObject *
project_of (DevMock *self, const char *id)
{
  JsonArray *projects = array_of (self->fixture, "projects");

  for (guint i = 0; i < json_array_get_length (projects); i++)
    {
      JsonObject *p = json_array_get_object_element (projects, i);
      if (!g_strcmp0 (string_of (p, "id", NULL), id))
        return p;
    }
  return NULL;
}

/* job `id` is the jobs' id-th, from 1 */
static JsonObject *
job_of (DevMock *self, guint id)
{
  JsonArray *jobs = array_of (self->fixture, "jobs");

  return id >= 1 && id <= json_array_get_length (jobs) ? json_array_get_object_element (jobs, id - 1) : NULL;
}

static guint
job_new (DevMock *self, const char *project, const char *kind)
{
  JsonArray *jobs = array_of (self->fixture, "jobs");
  JsonObject *job = json_object_new ();

  json_object_set_string_member (job, "project", project);
  json_object_set_string_member (job, "kind", kind);
  json_object_set_string_member (job, "state", "running");
  json_object_set_int_member (job, "exit_status", -1);
  json_object_set_string_member (job, "log", "");
  json_array_add_object_element (jobs, job);
  return json_array_get_length (jobs);
}

static gboolean
project_valid (JsonObject *p)
{
  return !json_object_has_member (p, "problems") || !json_array_get_length (json_object_get_array_member (p,
                                                                                                          "problems"));
}

static void
dict_add (GVariantBuilder *b, const char *key, GVariant *value)
{
  g_variant_builder_add (b, "{sv}", key, value);
}

static GVariant *
project_info (DevMock *self, JsonObject *p)
{
  GVariantBuilder b;
  const char *id = string_of (p, "id", "");
  g_autofree char *path = g_strdup_printf ("/nonexistent/projects/%s", id);

  g_variant_builder_init (&b, G_VARIANT_TYPE ("a{sv}"));
  dict_add (&b, "id", g_variant_new_string (id));
  dict_add (&b, "name", g_variant_new_string (string_of (p, "name", "")));
  dict_add (&b, "version", g_variant_new_string (string_of (p, "version", "")));
  dict_add (&b, "summary", g_variant_new_string (string_of (p, "summary", "")));
  dict_add (&b, "path", g_variant_new_string (path));
  dict_add (&b, "executable", g_variant_new_string (""));
  dict_add (&b, "built", g_variant_new_boolean (json_object_get_boolean_member_with_default (p, "built", FALSE)));
  dict_add (&b, "valid", g_variant_new_boolean (project_valid (p)));
  dict_add (&b, "permissions", strv_of (p, "permissions"));
  dict_add (&b, "problems", strv_of (p, "problems"));
  dict_add (&b, "sandbox", g_variant_new_string (string_of (self->fixture, "sandbox", "on")));
  dict_add (&b, "caps", g_variant_new_string ("on"));
  return g_variant_new ("(@a{sv})", g_variant_builder_end (&b));
}

static GVariant *
package_info (JsonObject *p)
{
  JsonObject *pkg = json_object_has_member (p, "package") ? json_object_get_object_member (p, "package") : NULL;
  GVariantBuilder b;
  const char *name = string_of (pkg, "package", "");

  g_variant_builder_init (&b, G_VARIANT_TYPE ("a{sv}"));
  dict_add (&b, "package", g_variant_new_string (name));
  dict_add (&b, "version", g_variant_new_string (string_of (pkg, "version", "")));
  dict_add (&b, "architecture", g_variant_new_string (pkg ? "arm64" : ""));
  dict_add (&b, "file", g_variant_new_string (pkg ? "/nonexistent/packages/package.deb" : ""));
  dict_add (&b, "size", g_variant_new_uint64 (pkg ? (guint64) json_object_get_int_member_with_default (pkg, "size", 0)
                                                  : 0));
  dict_add (&b, "sha256", g_variant_new_string (""));
  dict_add (&b, "built", g_variant_new_int64 (0));
  dict_add (&b, "permissions", strv_of (pkg, "permissions"));
  dict_add (&b, "depends", g_variant_new_string (""));
  dict_add (&b, "lintian", g_variant_new_string ("not-run"));
  dict_add (&b, "lintian-tags", strv_of (NULL, NULL));
  dict_add (&b, "valid", g_variant_new_boolean (pkg && json_object_get_boolean_member_with_default (pkg, "valid",
                                                                                                    TRUE)));
  {
    JsonObject *none = json_object_new ();
    GVariant *problems;

    json_object_set_array_member (none, "problems", json_array_new ());
    json_array_add_string_element (json_object_get_array_member (none, "problems"), "no package has been made");
    problems = pkg ? strv_of (pkg, "problems") : strv_of (none, "problems");
    json_object_unref (none);
    dict_add (&b, "problems", problems);
  }
  return g_variant_new ("(@a{sv})", g_variant_builder_end (&b));
}

static GVariant *
job_info (DevMock *self, guint id, JsonObject *job)
{
  GVariantBuilder b;
  const char *state = string_of (job, "state", "running");
  gboolean done = strcmp (state, "running") && strcmp (state, "queued");

  g_variant_builder_init (&b, G_VARIANT_TYPE ("a{sv}"));
  dict_add (&b, "id", g_variant_new_uint32 (id));
  dict_add (&b, "project", g_variant_new_string (string_of (job, "project", "")));
  dict_add (&b, "kind", g_variant_new_string (string_of (job, "kind", "build")));
  dict_add (&b, "state", g_variant_new_string (state));
  dict_add (&b, "exit-status", g_variant_new_int32 ((gint32) json_object_get_int_member_with_default (job,
                                                                                                    "exit_status",
                                                                                                    -1)));
  dict_add (&b, "started", g_variant_new_int64 (self->now - 120));
  dict_add (&b, "finished", g_variant_new_int64 (done ? self->now - 60 : 0));
  dict_add (&b, "log-size", g_variant_new_uint64 (strlen (string_of (job, "log", ""))));
  return g_variant_new ("(@a{sv})", g_variant_builder_end (&b));
}

static void
record (DevMock *self, gboolean doing, const char *format, ...) G_GNUC_PRINTF (3, 4);

static void
record (DevMock *self, gboolean doing, const char *format, ...)
{
  va_list args;
  char *line;

  va_start (args, format);
  line = g_strdup_vprintf (format, args);
  va_end (args);
  g_ptr_array_add (self->calls, g_strdup (line));
  if (doing)
    g_ptr_array_add (self->doing, line);
  else
    g_free (line);
}

static void
not_found (GDBusMethodInvocation *invocation, const char *what, const char *id)
{
  g_dbus_method_invocation_return_error (invocation, G_DBUS_ERROR, G_DBUS_ERROR_FILE_NOT_FOUND, "there is no %s %s",
                                         what, id);
}

/* a job's method for a project: StartBuild, Launch, CreatePackage, ValidatePackage, InstallPackage */
static void
start_job (DevMock *self, GDBusMethodInvocation *invocation, const char *method, const char *id, const char *kind)
{
  JsonObject *p = project_of (self, id);

  record (self, TRUE, "%s %s", method, id);
  if (!p)
    {
      not_found (invocation, "project", id);
      return;
    }
  g_dbus_method_invocation_return_value (invocation, g_variant_new ("(u)", job_new (self, id, kind)));
}

static JsonObject *
profile_of (DevMock *self, const char *id)
{
  JsonArray *profiles = array_of (self->fixture, "profiles");

  for (guint i = 0; i < json_array_get_length (profiles); i++)
    {
      JsonObject *p = json_array_get_object_element (profiles, i);
      if (!g_strcmp0 (string_of (p, "id", NULL), id))
        return p;
    }
  return NULL;
}

static guint
sessions_running (DevMock *self)
{
  JsonArray *jobs = array_of (self->fixture, "jobs");
  guint n = 0;

  for (guint i = 0; i < json_array_get_length (jobs); i++)
    {
      JsonObject *job = json_array_get_object_element (jobs, i);
      n += !g_strcmp0 (string_of (job, "kind", NULL), "session") && !g_strcmp0 (string_of (job, "state", NULL),
                                                                                 "running");
    }
  return n;
}

/* a sign-in is its caller's own: `sender` is not that caller */
static gboolean
not_theirs (JsonObject *job, const char *sender)
{
  return json_object_has_member (job, "owner") && g_strcmp0 (string_of (job, "owner", NULL), sender);
}

/* (`sender`: who asks; a sign-in another caller started is given without its links and code) */
static GVariant *
session_dict (DevMock *self, guint id, JsonObject *job, const char *sender)
{
  GVariantBuilder b;
  const char *state = string_of (job, "state", "running");
  gboolean done = strcmp (state, "running") != 0;

  g_variant_builder_init (&b, G_VARIANT_TYPE ("a{sv}"));
  dict_add (&b, "id", g_variant_new_uint32 (id));
  dict_add (&b, "project", g_variant_new_string (string_of (job, "project", "")));
  dict_add (&b, "profile", g_variant_new_string (string_of (job, "profile", "")));
  dict_add (&b, "name", g_variant_new_string (string_of (job, "name", "")));
  dict_add (&b, "provider", g_variant_new_string (string_of (job, "provider", "")));
  dict_add (&b, "state", g_variant_new_string (state));
  dict_add (&b, "stopped-by", g_variant_new_string (string_of (job, "stopped_by", "")));
  dict_add (&b, "message", g_variant_new_string (string_of (job, "message", "")));
  dict_add (&b, "exit-status", g_variant_new_int32 ((gint32) json_object_get_int_member_with_default (job,
                                                                                                    "exit_status",
                                                                                                    -1)));
  dict_add (&b, "started", g_variant_new_int64 (self->now - 300));
  dict_add (&b, "finished", g_variant_new_int64 (done ? self->now - 30 : 0));
  dict_add (&b, "output-size", g_variant_new_uint64 (strlen (string_of (job, "log", ""))));
  /* a task's ("agent"), an agent's install or its sign-in: what the sign-in wrote, its links and the code it shows */
  dict_add (&b, "kind", g_variant_new_string (string_of (job, "session_kind", "agent")));
  dict_add (&b, "links", not_theirs (job, sender) ? g_variant_new_strv (NULL, 0) : strv_of (job, "links"));
  if (json_object_has_member (job, "code") && !not_theirs (job, sender))
    dict_add (&b, "code", g_variant_new_string (string_of (job, "code", "")));
  return g_variant_builder_end (&b);
}

static GVariant *
profile_dict (JsonObject *p)
{
  GVariantBuilder b;

  g_variant_builder_init (&b, G_VARIANT_TYPE ("a{sv}"));
  dict_add (&b, "id", g_variant_new_string (string_of (p, "id", "")));
  dict_add (&b, "name", g_variant_new_string (string_of (p, "name", "")));
  dict_add (&b, "agent", g_variant_new_string (string_of (p, "agent", "")));
  dict_add (&b, "provider", g_variant_new_string (string_of (p, "provider", "")));
  dict_add (&b, "model", g_variant_new_string (string_of (p, "model", "")));
  dict_add (&b, "disclosure", g_variant_new_string (string_of (p, "disclosure", "")));
  dict_add (&b, "installed", g_variant_new_boolean (json_object_get_boolean_member_with_default (p, "installed",
                                                                                                FALSE)));
  dict_add (&b, "program", g_variant_new_string (string_of (p, "program", "")));
  dict_add (&b, "install", g_variant_new_string (string_of (p, "install", "")));
  dict_add (&b, "sign-in", g_variant_new_string (string_of (p, "sign-in", "")));
  dict_add (&b, "writable", strv_of (p, "writable"));
  dict_add (&b, "can-continue", g_variant_new_boolean (json_object_get_boolean_member_with_default (p, "can-continue",
                                                                                                   FALSE)));
  /* an agent's install and sign-in through devd, only where the fixture has them (a profile without them is a devd's
   * that does neither) */
  for (guint i = 0; i < 5; i++)
    {
      static const char *const KEYS[] = { "signed-in", "can-install", "can-sign-in", "sign-in-code",
                                          "sign-in-shows-code" };

      if (json_object_has_member (p, KEYS[i]))
        dict_add (&b, KEYS[i], g_variant_new_boolean (json_object_get_boolean_member (p, KEYS[i])));
    }
  if (json_object_has_member (p, "sign-in-domains"))
    dict_add (&b, "sign-in-domains", strv_of (p, "sign-in-domains"));
  for (guint i = 0; i < 3; i++)
    {
      static const char *const KEYS[] = { "install-what", "install-from", "install-to" };

      if (json_object_has_member (p, KEYS[i]))
        dict_add (&b, KEYS[i], g_variant_new_string (string_of (p, KEYS[i], "")));
    }
  return g_variant_builder_end (&b);
}

static void devd_error (GDBusMethodInvocation *invocation, const char *name, const char *message);

/* InstallAgent or SignIn (`method`), as the fixture's profile says: an install ends at once, as "install_result"
 * (default succeeded, the agent then installed); a sign-in runs with "sign_in_output" as its output, "sign_in_links"
 * as its links and "sign_in_shown_code" as the code it shows, and ends as "sign_in_ends" (succeeded, or failed) after
 * that many of its GetSession ("sign_in_polls", default never), or once SendInput gives it "sign_in_code" (else it
 * fails) */
static void
start_agent (DevMock *self, GDBusMethodInvocation *invocation, const char *method, const char *profile)
{
  gboolean install = !strcmp (method, "InstallAgent");
  JsonObject *p = profile_of (self, profile), *job;
  guint id;

  record (self, TRUE, "%s %s", method, profile);
  if (!json_object_get_boolean_member_with_default (self->fixture, "dev_mode", TRUE))
    devd_error (invocation, "vibeos.Devd1.Error.DevModeOff", "Vibe Dev mode is off");
  else if (!p)
    devd_error (invocation, "org.freedesktop.DBus.Error.InvalidArgs", "there is no such agent");
  else if (!install && !json_object_get_boolean_member_with_default (p, "installed", FALSE))
    devd_error (invocation, "vibeos.Devd1.Error.NotInstalled", "it is not installed");
  else if (!json_object_get_boolean_member_with_default (p, install ? "can-install" : "can-sign-in", FALSE))
    devd_error (invocation, "org.freedesktop.DBus.Error.NotSupported", install ? "it has no installer"
                                                                               : "it has no sign-in of its own");
  else if (sessions_running (self))
    devd_error (invocation, "vibeos.Devd1.Error.Busy", "another session is running");
  else
    {
      id = job_new (self, "", "session");
      job = job_of (self, id);
      json_object_set_string_member (job, "session_kind", install ? "install" : "sign-in");
      json_object_set_string_member (job, "profile", profile);
      json_object_set_string_member (job, "name", string_of (p, "name", ""));
      json_object_set_string_member (job, "provider", string_of (p, "provider", ""));
      if (install)
        {
          const char *result = string_of (p, "install_result", "succeeded");

          json_object_set_string_member (job, "state", result);
          json_object_set_string_member (job, "message", string_of (p, "install_message", ""));
          json_object_set_string_member (job, "log", "Installing…\n");
          if (!strcmp (result, "succeeded"))
            json_object_set_boolean_member (p, "installed", TRUE);
        }
      else
        {
          json_object_set_string_member (job, "state", "running");
          json_object_set_string_member (job, "owner", g_dbus_method_invocation_get_sender (invocation));
          json_object_set_string_member (job, "log", string_of (p, "sign_in_output", ""));
          if (json_object_has_member (p, "sign_in_links"))
            json_object_set_array_member (job, "links",
                                          json_array_ref (json_object_get_array_member (p, "sign_in_links")));
          if (json_object_has_member (p, "sign_in_shown_code"))
            json_object_set_string_member (job, "code", string_of (p, "sign_in_shown_code", ""));
          json_object_set_int_member (job, "polls", json_object_get_int_member_with_default (p, "sign_in_polls", -1));
        }
      g_dbus_method_invocation_return_value (invocation, g_variant_new ("(u)", id));
    }
}

/* a sign-in's end: succeeded (the agent then signed in to) or failed */
static void
sign_in_end (DevMock *self, JsonObject *job, const char *state, const char *message)
{
  JsonObject *p = profile_of (self, string_of (job, "profile", ""));

  json_object_set_string_member (job, "state", state);
  json_object_set_string_member (job, "message", message);
  if (p && !strcmp (state, "succeeded"))
    {
      json_object_set_boolean_member (p, "signed-in", TRUE);
      json_object_set_string_member (job, "stopped_by", "signed-in");
    }
}

static void
devd_error (GDBusMethodInvocation *invocation, const char *name, const char *message)
{
  g_dbus_method_invocation_return_dbus_error (invocation, name, message);
}

/* vibeos.Devd1.Sessions: TRUE when `method` was one of its */
static gboolean
on_session_call (DevMock *self, const char *method, GVariant *params, GDBusMethodInvocation *invocation)
{
  if (!strcmp (method, "GetDevMode"))
    {
      GVariantBuilder b;

      record (self, FALSE, "GetDevMode");
      g_variant_builder_init (&b, G_VARIANT_TYPE ("a{sv}"));
      dict_add (&b, "enabled", g_variant_new_boolean (json_object_get_boolean_member_with_default (self->fixture,
                                                                                                   "dev_mode", TRUE)));
      dict_add (&b, "available", g_variant_new_boolean (TRUE));
      dict_add (&b, "running", g_variant_new_uint32 (sessions_running (self)));
      dict_add (&b, "disclosure", g_variant_new_string (string_of (self->fixture, "disclosure", "")));
      dict_add (&b, "switch-off", g_variant_new_string (string_of (self->fixture, "switch_off", "")));
      g_dbus_method_invocation_return_value (invocation, g_variant_new ("(@a{sv})", g_variant_builder_end (&b)));
    }
  else if (!strcmp (method, "ListProfiles"))
    {
      JsonArray *profiles = array_of (self->fixture, "profiles");
      GVariantBuilder b;

      record (self, FALSE, "ListProfiles");
      g_variant_builder_init (&b, G_VARIANT_TYPE ("aa{sv}"));
      for (guint i = 0; i < json_array_get_length (profiles); i++)
        g_variant_builder_add_value (&b, profile_dict (json_array_get_object_element (profiles, i)));
      g_dbus_method_invocation_return_value (invocation, g_variant_new ("(aa{sv})", &b));
    }
  else if (!strcmp (method, "InstallAgent") || !strcmp (method, "SignIn"))
    {
      const char *profile;

      g_variant_get (params, "(&s@a{sv})", &profile, NULL);
      start_agent (self, invocation, method, profile);
    }
  else if (!strcmp (method, "StartSession"))
    {
      const char *project, *profile, *prompt;
      g_autoptr (GVariant) options = NULL;
      gboolean go_on = FALSE;
      JsonObject *p;

      g_variant_get (params, "(&s&s&s@a{sv})", &project, &profile, &prompt, &options);
      g_variant_lookup (options, "continue", "b", &go_on);
      record (self, TRUE, "StartSession %s %s continue=%d %s", project, profile, go_on, prompt);
      p = profile_of (self, profile);
      if (!json_object_get_boolean_member_with_default (self->fixture, "dev_mode", TRUE))
        devd_error (invocation, "vibeos.Devd1.Error.DevModeOff", "Vibe Dev mode is off");
      else if (!project_of (self, project))
        not_found (invocation, "project", project);
      else if (!p)
        devd_error (invocation, "vibeos.Devd1.Error.InvalidArgs", "there is no such agent");
      else if (!json_object_get_boolean_member_with_default (p, "installed", FALSE))
        devd_error (invocation, "vibeos.Devd1.Error.NotInstalled", string_of (p, "install", ""));
      else if (json_object_has_member (p, "signed-in") && !json_object_get_boolean_member (p, "signed-in"))
        devd_error (invocation, "vibeos.Devd1.Error.NotSignedIn",
                    "It is not signed in: sign in to it from Vibe (Vibe Dev mode) first");
      else if (sessions_running (self))
        devd_error (invocation, "vibeos.Devd1.Error.Busy", "another session is running");
      else
        {
          guint id = job_new (self, project, "session");
          JsonObject *job = job_of (self, id);

          json_object_set_string_member (job, "profile", profile);
          json_object_set_string_member (job, "name", string_of (p, "name", ""));
          json_object_set_string_member (job, "provider", string_of (p, "provider", ""));
          g_dbus_method_invocation_return_value (invocation, g_variant_new ("(u)", id));
        }
    }
  else if (!strcmp (method, "StopSession") || !strcmp (method, "GetSession"))
    {
      guint n;
      JsonObject *job;

      g_variant_get (params, "(u)", &n);
      job = job_of (self, n);
      record (self, !strcmp (method, "StopSession"), "%s %u", method, n);
      if (!job || g_strcmp0 (string_of (job, "kind", NULL), "session"))
        g_dbus_method_invocation_return_error (invocation, G_DBUS_ERROR, G_DBUS_ERROR_FILE_NOT_FOUND,
                                               "there is no session %u", n);
      else if (!strcmp (method, "GetSession") && not_theirs (job, g_dbus_method_invocation_get_sender (invocation)))
        devd_error (invocation, "org.freedesktop.DBus.Error.AccessDenied", "that sign-in is another caller's");
      else if (!strcmp (method, "GetSession"))
        {
          /* a sign-in that ends after so many looks at it */
          gint64 polls = json_object_get_int_member_with_default (job, "polls", -1);

          if (polls > 0 && !g_strcmp0 (string_of (job, "state", NULL), "running"))
            {
              JsonObject *p = profile_of (self, string_of (job, "profile", ""));

              json_object_set_int_member (job, "polls", --polls);
              if (polls == 0)
                sign_in_end (self, job, string_of (p, "sign_in_ends", "succeeded"),
                             string_of (p, "sign_in_message", ""));
            }
          g_dbus_method_invocation_return_value (invocation,
                                                 g_variant_new ("(@a{sv})",
                                                                session_dict (self, n, job,
                                                                              g_dbus_method_invocation_get_sender (
                                                                                invocation))));
        }
      else
        {
          json_object_set_string_member (job, "state", "cancelled");
          json_object_set_string_member (job, "stopped_by", "user");
          g_dbus_method_invocation_return_value (invocation, NULL);
        }
    }
  else if (!strcmp (method, "SendInput"))
    {
      /* what the user typed back, to a running sign-in (devd adds the Enter) */
      guint n;
      const char *text;
      JsonObject *job, *p;

      g_variant_get (params, "(u&s)", &n, &text);
      job = job_of (self, n);
      record (self, TRUE, "SendInput %u %s", n, text);
      p = job ? profile_of (self, string_of (job, "profile", "")) : NULL;
      if (!job || g_strcmp0 (string_of (job, "session_kind", NULL), "sign-in")
          || g_strcmp0 (string_of (job, "state", NULL), "running"))
        devd_error (invocation, "org.freedesktop.DBus.Error.InvalidArgs", "no sign-in is waiting for that");
      else if (not_theirs (job, g_dbus_method_invocation_get_sender (invocation)))
        devd_error (invocation, "org.freedesktop.DBus.Error.AccessDenied", "that sign-in is another caller's");
      else
        {
          if (!strcmp (text, string_of (p, "sign_in_code", "")))
            sign_in_end (self, job, "succeeded", "");
          else
            sign_in_end (self, job, "failed", "That code was not accepted");
          g_dbus_method_invocation_return_value (invocation, NULL);
        }
    }
  else if (!strcmp (method, "ListSessions"))
    {
      JsonArray *jobs = array_of (self->fixture, "jobs");
      const char *project;
      GVariantBuilder b;

      g_variant_get (params, "(&s)", &project);
      record (self, FALSE, "ListSessions %s", project);
      g_variant_builder_init (&b, G_VARIANT_TYPE ("aa{sv}"));
      for (guint i = json_array_get_length (jobs); i > 0; i--)
        {
          JsonObject *job = json_array_get_object_element (jobs, i - 1);

          if (!g_strcmp0 (string_of (job, "kind", NULL), "session")
              && (!*project || !g_strcmp0 (string_of (job, "project", NULL), project)))
            g_variant_builder_add_value (&b, session_dict (self, i, job,
                                                           g_dbus_method_invocation_get_sender (invocation)));
        }
      g_dbus_method_invocation_return_value (invocation, g_variant_new ("(aa{sv})", &b));
    }
  else
    return FALSE;
  return TRUE;
}

static void
on_call (GDBusConnection *bus, const char *sender, const char *path, const char *interface, const char *method,
         GVariant *params, GDBusMethodInvocation *invocation, gpointer data)
{
  DevMock *self = data;
  const char *id = NULL;

  g_mutex_lock (&self->lock);
  if (g_variant_is_of_type (params, G_VARIANT_TYPE ("(s)")))
    g_variant_get (params, "(&s)", &id);
  /* Launch: the project, then its activation token (unused here) */
  else if (g_variant_is_of_type (params, G_VARIANT_TYPE ("(ss)")))
    g_variant_get (params, "(&s&s)", &id, NULL);

  if (on_session_call (self, method, params, invocation))
    ;
  else if (!strcmp (method, "ListTemplates"))
    {
      record (self, FALSE, "ListTemplates");
      g_dbus_method_invocation_return_value (invocation, g_variant_new ("(@as)", strv_of (self->fixture,
                                                                                          "templates")));
    }
  else if (!strcmp (method, "CreateProject"))
    {
      const char *template, *name;
      JsonObject *p;
      g_autoptr (GVariant) templates = strv_of (self->fixture, "templates");
      g_autofree const char **names = g_variant_get_strv (templates, NULL);

      g_variant_get (params, "(&s&s&s)", &template, &id, &name);
      record (self, TRUE, "CreateProject %s %s %s", template, id, name);
      if (!g_strv_contains (names, template))
        g_dbus_method_invocation_return_error (invocation, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS,
                                               "there is no template %s", template);
      else if (project_of (self, id))
        g_dbus_method_invocation_return_error (invocation, G_DBUS_ERROR, G_DBUS_ERROR_FILE_EXISTS,
                                               "there is already a project %s", id);
      else
        {
          g_autofree char *dir = g_strdup_printf ("/nonexistent/projects/%s", id);

          p = json_object_new ();
          json_object_set_string_member (p, "id", id);
          json_object_set_string_member (p, "name", name);
          json_object_set_string_member (p, "version", "0.1.0");
          json_object_set_array_member (p, "permissions", json_array_new ());
          json_array_add_object_element (array_of (self->fixture, "projects"), p);
          g_dbus_method_invocation_return_value (invocation, g_variant_new ("(s)", dir));
        }
    }
  else if (!strcmp (method, "ListProjects"))
    {
      JsonArray *projects = array_of (self->fixture, "projects");
      GVariantBuilder b;

      record (self, FALSE, "ListProjects");
      g_variant_builder_init (&b, G_VARIANT_TYPE ("a(ssss)"));
      for (guint i = 0; i < json_array_get_length (projects); i++)
        {
          JsonObject *p = json_array_get_object_element (projects, i);
          g_autofree char *dir = g_strdup_printf ("/nonexistent/projects/%s", string_of (p, "id", ""));

          g_variant_builder_add (&b, "(ssss)", string_of (p, "id", ""), string_of (p, "name", ""),
                                 string_of (p, "version", ""), dir);
        }
      g_dbus_method_invocation_return_value (invocation, g_variant_new ("(a(ssss))", &b));
    }
  else if (!strcmp (method, "GetProject") || !strcmp (method, "ValidateProject") || !strcmp (method, "GetPackage"))
    {
      JsonObject *p = project_of (self, id);

      record (self, FALSE, "%s %s", method, id);
      if (!p)
        not_found (invocation, "project", id);
      else if (!strcmp (method, "GetProject"))
        g_dbus_method_invocation_return_value (invocation, project_info (self, p));
      else if (!strcmp (method, "GetPackage"))
        g_dbus_method_invocation_return_value (invocation, package_info (p));
      else
        g_dbus_method_invocation_return_value (invocation, g_variant_new ("(@as)", strv_of (p, "problems")));
    }
  else if (!strcmp (method, "StartBuild"))
    start_job (self, invocation, method, id, "build");
  else if (!strcmp (method, "Launch"))
    start_job (self, invocation, method, id, "run");
  else if (!strcmp (method, "CreatePackage"))
    start_job (self, invocation, method, id, "package");
  else if (!strcmp (method, "ValidatePackage"))
    start_job (self, invocation, method, id, "validate");
  else if (!strcmp (method, "InstallPackage"))
    start_job (self, invocation, method, id, "install");
  else if (!strcmp (method, "ListJobs"))
    {
      JsonArray *jobs = array_of (self->fixture, "jobs");
      GVariantBuilder b;

      record (self, FALSE, "ListJobs %s", id);
      g_variant_builder_init (&b, G_VARIANT_TYPE ("a(ussi)"));
      /* the newest first */
      for (guint i = json_array_get_length (jobs); i > 0; i--)
        {
          JsonObject *job = json_array_get_object_element (jobs, i - 1);

          if (!g_strcmp0 (string_of (job, "project", NULL), id))
            g_variant_builder_add (&b, "(ussi)", i, string_of (job, "kind", "build"), string_of (job, "state", ""),
                                   (gint32) json_object_get_int_member_with_default (job, "exit_status", -1));
        }
      g_dbus_method_invocation_return_value (invocation, g_variant_new ("(a(ussi))", &b));
    }
  else if (!strcmp (method, "GetJob") || !strcmp (method, "CancelJob"))
    {
      guint n;
      JsonObject *job;

      g_variant_get (params, "(u)", &n);
      job = job_of (self, n);
      record (self, !strcmp (method, "CancelJob"), "%s %u", method, n);
      if (!job)
        g_dbus_method_invocation_return_error (invocation, G_DBUS_ERROR, G_DBUS_ERROR_FILE_NOT_FOUND,
                                               "there is no job %u", n);
      else if (!strcmp (method, "GetJob"))
        g_dbus_method_invocation_return_value (invocation, job_info (self, n, job));
      else
        g_dbus_method_invocation_return_value (invocation, NULL);
    }
  else if (!strcmp (method, "GetJobLog") || !strcmp (method, "ReadOutput"))
    {
      guint n;
      guint64 offset;
      JsonObject *job;

      g_variant_get (params, "(ut)", &n, &offset);
      job = job_of (self, n);
      record (self, FALSE, "%s %u %" G_GUINT64_FORMAT, method, n, offset);
      if (!job)
        g_dbus_method_invocation_return_error (invocation, G_DBUS_ERROR, G_DBUS_ERROR_FILE_NOT_FOUND,
                                               "there is no job %u", n);
      else if (not_theirs (job, g_dbus_method_invocation_get_sender (invocation)))
        devd_error (invocation, "org.freedesktop.DBus.Error.AccessDenied", "that sign-in is another caller's");
      else
        {
          const char *log = string_of (job, "log", "");
          gsize size = strlen (log), from = MIN (offset, size), len = MIN (size - from, LOG_CHUNK);

          g_dbus_method_invocation_return_value (invocation,
                                                 g_variant_new ("(@ayt)",
                                                                g_variant_new_fixed_array (G_VARIANT_TYPE_BYTE,
                                                                                           log + from, len, 1),
                                                                (guint64) (from + len)));
        }
    }
  else
    g_dbus_method_invocation_return_error (invocation, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD, "no method %s",
                                           method);
  g_mutex_unlock (&self->lock);
}

static gboolean
name_request (GDBusConnection *bus, gboolean own)
{
  g_autoptr (GVariant) reply = g_dbus_connection_call_sync (bus, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                                            "org.freedesktop.DBus", own ? "RequestName" : "ReleaseName",
                                                            own ? g_variant_new ("(su)", "vibeos.Devd", 4)
                                                                : g_variant_new ("(s)", "vibeos.Devd"),
                                                            G_VARIANT_TYPE ("(u)"), G_DBUS_CALL_FLAGS_NONE, -1, NULL,
                                                            NULL);
  guint32 result = 0;

  if (reply)
    g_variant_get (reply, "(u)", &result);
  /* RequestName: 1, the primary owner (anything else: not a private bus); ReleaseName: 1, released */
  return result == 1;
}

DevMock *
dev_mock_new (GDBusConnection *bus, JsonObject *fixture)
{
  DevMock *self = g_new0 (DevMock, 1);
  static const GDBusInterfaceVTable vtable = { on_call };
  g_autofree char *xml = NULL;
  g_autoptr (GError) error = NULL;
  g_autoptr (GDBusNodeInfo) node = NULL, sessions = NULL;

  g_mutex_init (&self->lock);
  self->bus = g_object_ref (bus);
  /* a deep copy: what the calls change is the stand-in's, the fixture stays as it was */
  if (fixture)
    {
      g_autoptr (JsonNode) given = json_node_init_object (json_node_alloc (), fixture);
      g_autofree char *text = json_to_string (given, FALSE);
      g_autoptr (JsonNode) again = json_from_string (text, NULL);

      self->fixture = json_object_ref (json_node_get_object (again));
    }
  else
    self->fixture = json_object_new ();
  self->calls = g_ptr_array_new_with_free_func (g_free);
  self->doing = g_ptr_array_new_with_free_func (g_free);
  self->now = g_get_real_time () / G_USEC_PER_SEC;
  /* devd's own interface file: what devd answers is what is served */
  if (!g_file_get_contents (DEVD_XML, &xml, NULL, &error) || !(node = g_dbus_node_info_new_for_xml (xml, &error)))
    g_error ("dev-mock: %s: %s", DEVD_XML, error->message);
  self->registered = g_new0 (guint, g_strv_length ((char **) INTERFACES));
  if (!g_dbus_node_info_lookup_interface (node, "vibeos.Devd1.Sessions"))
    sessions = g_dbus_node_info_new_for_xml (SESSIONS_XML, NULL);
  for (guint i = 0; INTERFACES[i]; i++)
    {
      GDBusInterfaceInfo *info = g_dbus_node_info_lookup_interface (node, INTERFACES[i]);

      if (!info && sessions)
        info = g_dbus_node_info_lookup_interface (sessions, INTERFACES[i]);

      if (!info)
        g_error ("dev-mock: %s has no %s", DEVD_XML, INTERFACES[i]);
      if (!(self->registered[i] = g_dbus_connection_register_object (bus, "/vibeos/Devd", info, &vtable, self, NULL,
                                                                     &error)))
        g_error ("dev-mock: %s: %s", INTERFACES[i], error->message);
      self->n_registered++;
    }
  dev_mock_set_present (self, TRUE);
  return self;
}

void
dev_mock_set_present (DevMock *self, gboolean present)
{
  g_mutex_lock (&self->lock);
  if (self->present != present)
    {
      if (!name_request (self->bus, present) && present)
        g_error ("dev-mock: vibeos.Devd is someone else's on this bus: not a private bus");
      self->present = present;
    }
  g_mutex_unlock (&self->lock);
}

char *
dev_mock_calls (DevMock *self, gboolean doing_only)
{
  GPtrArray *list;
  char *joined;

  g_mutex_lock (&self->lock);
  list = doing_only ? self->doing : self->calls;
  g_ptr_array_add (list, NULL);
  joined = g_strjoinv ("\n", (char **) list->pdata);
  g_ptr_array_remove_index (list, list->len - 1);
  g_mutex_unlock (&self->lock);
  return joined;
}

void
dev_mock_forget (DevMock *self)
{
  g_mutex_lock (&self->lock);
  g_ptr_array_set_size (self->calls, 0);
  g_ptr_array_set_size (self->doing, 0);
  g_mutex_unlock (&self->lock);
}

void
dev_mock_free (DevMock *self)
{
  dev_mock_set_present (self, FALSE);
  for (guint i = 0; i < self->n_registered; i++)
    g_dbus_connection_unregister_object (self->bus, self->registered[i]);
  g_free (self->registered);
  g_object_unref (self->bus);
  json_object_unref (self->fixture);
  g_ptr_array_unref (self->calls);
  g_ptr_array_unref (self->doing);
  g_mutex_clear (&self->lock);
  g_free (self);
}
