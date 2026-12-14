#include "mcp-tools.h"

#include "vd-manifest.h"

#include <gio/gio.h>
#include <string.h>

#define DEVD_NAME        "vibeos.Devd"
#define DEVD_PATH        "/vibeos/Devd"
#define PROJECTS         "vibeos.Devd1.Projects"
#define BUILDS           "vibeos.Devd1.Builds"
#define RUNTIME          "vibeos.Devd1.Runtime"
#define PACKAGES         "vibeos.Devd1.Packages"
#define SDK              "vibeos.Devd1.Sdk"
#define ANDROID          "vibeos.Devd1.Android"
#define CALL_TIMEOUT_MS  60000
#define LOG_DEFAULT      16384
#define LOG_MAX          65536          /* what one vibe_job_logs gives at most */
#define LOG_TAIL         4096           /* what a finished, failed job's status shows of its log */
#define WAIT_MAX_S       30             /* below the 60 s an agent's client waits for a tool by default */
#define POLL_MS          250

G_DEFINE_QUARK (mcp-tools-error-quark, mcp_tools_error)

typedef struct {
  JsonObject *args;
  McpIdle     idle;
  gpointer    idle_data;
  gboolean    cancelled;
  char       *text;               /* the result's text, when it is not its JSON (a log, a document) */
  char       *image;              /* a PNG as base64, to go with it as an image */
} Call;

/* a tool's work: its structured result, or NULL with the reason (a tool error, isError) */
typedef JsonObject *(*ToolFunc) (Call *call, GError **error);

typedef struct {
  const char *name;
  const char *title;
  const char *description;
  const char *schema;             /* its inputSchema, JSON */
  gboolean    read_only, destructive, idempotent;
  ToolFunc    func;
} Tool;

/* ---- devd ------------------------------------------------------------------------------------------------------ */

static GDBusConnection *
bus (GError **error)
{
  static GDBusConnection *connection;

  if (!connection)
    connection = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, error);
  return connection;
}

/* devd's answer, or NULL with its sentence (D-Bus's error names taken off) */
static GVariant *
devd (const char *iface, const char *method, GVariant *params, const char *reply, GError **error)
{
  GDBusConnection *c = bus (error);
  GVariant *result;
  GError *e = NULL;

  if (!c) {
    if (params)
      g_variant_unref (g_variant_ref_sink (params));
    g_prefix_error (error, "the session bus cannot be reached: ");
    return NULL;
  }
  result = g_dbus_connection_call_sync (c, DEVD_NAME, DEVD_PATH, iface, method, params,
                                        reply ? G_VARIANT_TYPE (reply) : NULL, G_DBUS_CALL_FLAGS_NONE,
                                        CALL_TIMEOUT_MS, NULL, &e);
  if (!result) {
    gboolean absent = g_error_matches (e, G_DBUS_ERROR, G_DBUS_ERROR_SERVICE_UNKNOWN) ||
                      g_error_matches (e, G_DBUS_ERROR, G_DBUS_ERROR_NAME_HAS_NO_OWNER) ||
                      g_error_matches (e, G_DBUS_ERROR, G_DBUS_ERROR_SPAWN_SERVICE_NOT_FOUND) ||
                      g_error_matches (e, G_DBUS_ERROR, G_DBUS_ERROR_SPAWN_EXEC_FAILED);

    g_dbus_error_strip_remote_error (e);
    if (absent)
      g_set_error (error, e->domain, e->code, "vibeos-devd cannot be reached (is vibeos-devd installed?): %s",
                   e->message);
    else
      g_propagate_error (error, g_steal_pointer (&e));
    g_clear_error (&e);
  }
  return result;
}

/* ---- JSON ------------------------------------------------------------------------------------------------------ */

/* "exit-status" as "exit_status": the agents' tools name things in snake case */
static char *
key_of (const char *key)
{
  char *k = g_strdup (key);

  g_strdelimit (k, "-", '_');
  return k;
}

/* devd's a{sv} as a JSON object */
static JsonObject *
object_of (GVariant *dict)
{
  JsonObject *o = json_object_new ();
  GVariantIter it;
  const char *key;
  GVariant *value;

  g_variant_iter_init (&it, dict);
  while (g_variant_iter_next (&it, "{&sv}", &key, &value)) {
    g_autofree char *k = key_of (key);

    json_object_set_member (o, k, json_gvariant_serialize (value));
    g_variant_unref (value);
  }
  return o;
}

static JsonArray *
strings_of (const char *const *strv)
{
  JsonArray *a = json_array_new ();

  for (int i = 0; strv && strv[i]; i++)
    json_array_add_string_element (a, strv[i]);
  return a;
}

/* a JSON value's text, for an error: at most 64 characters */
static char *
shown (const char *text)
{
  g_autofree char *valid = g_utf8_make_valid (text, -1);
  g_autofree char *cut = g_utf8_strlen (valid, -1) > 64 ? g_utf8_substring (valid, 0, 64) : g_strdup (valid);

  return g_strescape (cut, NULL);
}

/* ---- arguments ------------------------------------------------------------------------------------------------- */

/* the arguments against the tool's inputSchema: no argument it does not name, each of its type and in its bounds,
 * each it requires there. Only what the schemas here use: string (minLength, maxLength, enum), integer (minimum,
 * maximum), boolean. */
static gboolean
check_args (JsonObject *schema, JsonObject *args, GError **error)
{
  JsonObject *props = json_object_get_object_member (schema, "properties");
  JsonArray *required = json_object_has_member (schema, "required") ? json_object_get_array_member (schema, "required")
                                                                     : NULL;
  g_autoptr (GList) names = json_object_get_members (args);

  for (GList *l = names; l; l = l->next) {
    const char *name = l->data;
    JsonObject *prop = json_object_has_member (props, name) ? json_object_get_object_member (props, name) : NULL;
    JsonNode *value = json_object_get_member (args, name);
    const char *type;
    g_autofree char *nm = shown (name);

    if (!prop) {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "there is no argument \"%s\"", nm);
      return FALSE;
    }
    type = json_object_get_string_member (prop, "type");
    if (!strcmp (type, "string")) {
      const char *s;
      glong len;

      if (!JSON_NODE_HOLDS_VALUE (value) || json_node_get_value_type (value) != G_TYPE_STRING) {
        g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "%s is a string", nm);
        return FALSE;
      }
      s = json_node_get_string (value);
      len = g_utf8_strlen (s, -1);
      if ((json_object_has_member (prop, "minLength") && len < json_object_get_int_member (prop, "minLength")) ||
          (json_object_has_member (prop, "maxLength") && len > json_object_get_int_member (prop, "maxLength"))) {
        g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "%s is %" G_GINT64_FORMAT " to %" G_GINT64_FORMAT
                     " characters", nm, json_object_get_int_member_with_default (prop, "minLength", 0),
                     json_object_get_int_member_with_default (prop, "maxLength", G_MAXINT));
        return FALSE;
      }
      if (json_object_has_member (prop, "enum")) {
        JsonArray *choices = json_object_get_array_member (prop, "enum");
        gboolean found = FALSE;

        for (guint i = 0; i < json_array_get_length (choices) && !found; i++)
          found = !strcmp (json_array_get_string_element (choices, i), s);
        if (!found) {
          g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "%s is not one of its choices", nm);
          return FALSE;
        }
      }
    } else if (!strcmp (type, "integer")) {
      gint64 n;

      if (!JSON_NODE_HOLDS_VALUE (value) || json_node_get_value_type (value) != G_TYPE_INT64) {
        g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "%s is a whole number", nm);
        return FALSE;
      }
      n = json_node_get_int (value);
      if ((json_object_has_member (prop, "minimum") && n < json_object_get_int_member (prop, "minimum")) ||
          (json_object_has_member (prop, "maximum") && n > json_object_get_int_member (prop, "maximum"))) {
        g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "%s is %" G_GINT64_FORMAT " to %" G_GINT64_FORMAT,
                     nm, json_object_get_int_member_with_default (prop, "minimum", G_MININT64),
                     json_object_get_int_member_with_default (prop, "maximum", G_MAXINT64));
        return FALSE;
      }
    } else if (!strcmp (type, "boolean")) {
      if (!JSON_NODE_HOLDS_VALUE (value) || json_node_get_value_type (value) != G_TYPE_BOOLEAN) {
        g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "%s is true or false", nm);
        return FALSE;
      }
    }
  }
  for (guint i = 0; required && i < json_array_get_length (required); i++) {
    const char *name = json_array_get_string_element (required, i);

    if (!json_object_has_member (args, name)) {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "%s is required", name);
      return FALSE;
    }
  }
  return TRUE;
}

static const char *
arg_string (Call *call, const char *name, const char *otherwise)
{
  return json_object_has_member (call->args, name) ? json_object_get_string_member (call->args, name) : otherwise;
}

static gint64
arg_int (Call *call, const char *name, gint64 otherwise)
{
  return json_object_has_member (call->args, name) ? json_object_get_int_member (call->args, name) : otherwise;
}

static gboolean
arg_bool (Call *call, const char *name, gboolean otherwise)
{
  return json_object_has_member (call->args, name) ? json_object_get_boolean_member (call->args, name) : otherwise;
}

/* an app id argument (`name`): what vd_app_id_is_valid takes, nothing else (it is never a path) */
static const char *
arg_app_id (Call *call, const char *name, GError **error)
{
  const char *id = arg_string (call, name, NULL);

  if (!id || !vd_app_id_is_valid (id)) {
    g_autofree char *s = shown (id ? id : "");

    g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                 "%s \"%s\" is not an app id (reverse DNS, as top.example.notes)", name, s);
    return NULL;
  }
  return id;
}

/* ---- projects -------------------------------------------------------------------------------------------------- */

static JsonObject *
tool_project_list (Call *call, GError **error)
{
  g_autoptr (GVariant) projects = devd (PROJECTS, "ListProjects", NULL, "(a(ssss))", error);
  g_autoptr (GVariant) templates = projects ? devd (PROJECTS, "ListTemplates", NULL, "(as)", error) : NULL;
  g_autofree const char **names = NULL;
  JsonObject *out;
  JsonArray *list;
  GVariantIter *it;
  const char *id, *name, *version, *path;

  if (!templates)
    return NULL;
  out = json_object_new ();
  list = json_array_new ();
  g_variant_get (projects, "(a(ssss))", &it);
  while (g_variant_iter_next (it, "(&s&s&s&s)", &id, &name, &version, &path)) {
    JsonObject *p = json_object_new ();

    json_object_set_string_member (p, "project", id);
    json_object_set_string_member (p, "name", name);
    json_object_set_string_member (p, "version", version);
    json_object_set_string_member (p, "path", path);
    json_array_add_object_element (list, p);
  }
  g_variant_iter_free (it);
  g_variant_get (templates, "(^a&s)", &names);
  json_object_set_array_member (out, "projects", list);
  json_object_set_array_member (out, "templates", strings_of (names));
  return out;
}

static JsonObject *
tool_project_create (Call *call, GError **error)
{
  const char *id = arg_app_id (call, "app_id", error);
  const char *name = arg_string (call, "name", NULL);
  const char *template = arg_string (call, "template", "basic-gtk");
  g_autoptr (GVariant) reply = NULL;
  const char *path;
  JsonObject *out;

  if (!id)
    return NULL;
  if (!name || !*name) {
    /* the id's last part, as a name: notes for top.example.notes */
    const char *last = strrchr (id, '.');

    name = last ? last + 1 : id;
  }
  reply = devd (PROJECTS, "CreateProject", g_variant_new ("(sss)", template, id, name), "(s)", error);
  if (!reply)
    return NULL;
  g_variant_get (reply, "(&s)", &path);
  out = json_object_new ();
  json_object_set_string_member (out, "project", id);
  json_object_set_string_member (out, "path", path);
  json_object_set_string_member (out, "template", template);
  json_object_set_string_member (out, "next", "edit the files under path with your own file tools, then "
                                 "vibe_project_check and vibe_build_start");
  return out;
}

static JsonObject *
tool_project_info (Call *call, GError **error)
{
  const char *id = arg_app_id (call, "project", error);
  g_autoptr (GVariant) reply = id ? devd (PROJECTS, "GetProject", g_variant_new ("(s)", id), "(a{sv})", error) : NULL;
  g_autoptr (GVariant) dict = reply ? g_variant_get_child_value (reply, 0) : NULL;
  JsonObject *out;

  if (!dict)
    return NULL;
  out = object_of (dict);
  json_object_set_string_member (out, "project", id);
  return out;
}

static JsonObject *
tool_project_icon (Call *call, GError **error)
{
  const char *id = arg_app_id (call, "project", error);
  const char *glyph = arg_string (call, "glyph", NULL), *color = arg_string (call, "color", NULL);
  g_autoptr (GVariant) reply = NULL;
  JsonObject *out;

  if (!id)
    return NULL;
  if (!glyph || !color) {
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "glyph and color are both needed");
    return NULL;
  }
  reply = devd (PROJECTS, "SetIcon", g_variant_new ("(sss)", id, glyph, color), "()", error);
  if (!reply)
    return NULL;
  out = json_object_new ();
  json_object_set_string_member (out, "project", id);
  json_object_set_string_member (out, "icon", glyph);
  json_object_set_string_member (out, "color", color);
  return out;
}

static JsonObject *
tool_project_check (Call *call, GError **error)
{
  const char *id = arg_app_id (call, "project", error);
  g_autoptr (GVariant) reply = id ? devd (PROJECTS, "ValidateProject", g_variant_new ("(s)", id), "(as)", error) : NULL;
  g_autofree const char **problems = NULL;
  JsonObject *out;

  if (!reply)
    return NULL;
  g_variant_get (reply, "(^a&s)", &problems);
  out = json_object_new ();
  json_object_set_string_member (out, "project", id);
  json_object_set_boolean_member (out, "valid", !problems[0]);
  json_object_set_array_member (out, "problems", strings_of (problems));
  return out;
}

/* ---- jobs ------------------------------------------------------------------------------------------------------ */

static JsonObject *
job_started (const char *id, GVariant *reply, const char *kind)
{
  JsonObject *out = json_object_new ();
  guint job;

  g_variant_get (reply, "(u)", &job);
  json_object_set_int_member (out, "job", job);
  json_object_set_string_member (out, "project", id);
  json_object_set_string_member (out, "kind", kind);
  json_object_set_string_member (out, "next", "vibe_job_status with wait_seconds until it is finished, "
                                 "vibe_job_logs for its output");
  return out;
}

/* a tool that starts a job of devd's for a project */
static JsonObject *
start_job (Call *call, const char *iface, const char *method, const char *kind, GError **error)
{
  const char *id = arg_app_id (call, "project", error);
  g_autoptr (GVariant) reply = id ? devd (iface, method, g_variant_new ("(s)", id), "(u)", error) : NULL;

  return reply ? job_started (id, reply, kind) : NULL;
}

static JsonObject *
tool_build_start (Call *call, GError **error)
{
  return start_job (call, BUILDS, "StartBuild", "build", error);
}

static JsonObject *
tool_app_launch (Call *call, GError **error)
{
  const char *id = arg_app_id (call, "project", error);
  /* no tap of the user's started this: no activation token to give its window */
  g_autoptr (GVariant) reply = id ? devd (RUNTIME, "Launch", g_variant_new ("(ss)", id, ""), "(u)", error) : NULL;

  return reply ? job_started (id, reply, "run") : NULL;
}

static JsonObject *
tool_app_screenshot (Call *call, GError **error)
{
  const char *id = arg_app_id (call, "project", error);
  g_autoptr (GVariant) reply = id ? devd (RUNTIME, "Screenshot", g_variant_new ("(s)", id), "(ay)", error) : NULL;
  g_autoptr (GVariant) bytes = NULL;
  gsize n = 0;
  gconstpointer p;
  JsonObject *out;

  if (!reply)
    return NULL;
  bytes = g_variant_get_child_value (reply, 0);
  p = g_variant_get_fixed_array (bytes, &n, 1);
  call->image = g_base64_encode (p, n);
  call->text = g_strdup_printf ("The running app's window (a PNG, %" G_GSIZE_FORMAT " bytes): its own widgets only, without "
                                "the on-screen keyboard, which VibeOS draws apart from the app. Look for what is cut "
                                "off, too small to touch, unstyled or out of the theme.", n);
  out = json_object_new ();
  json_object_set_string_member (out, "project", id);
  json_object_set_int_member (out, "bytes", n);
  return out;
}

/* an Android screen, as devd's Android methods return it: the call's structured result (the app's name on its own
 * line) and, in full, call->text (long: the elements an agent reads numbers from) */
static JsonObject *
android_screen_result (const char *screen, GError **error)
{
  const char *colon, *newline;
  JsonObject *out = json_object_new ();

  if (!screen)
    return NULL;
  colon = strchr (screen, ':');
  newline = strchr (screen, '\n');
  if (colon && newline && colon < newline) {
    g_autofree char *name = g_strndup (screen, colon - screen);
    g_autofree char *s = shown (name);

    json_object_set_string_member (out, "app", s);
  }
  return out;
}

static JsonObject *
tool_android_list (Call *call, GError **error)
{
  g_autoptr (GVariant) reply = devd (ANDROID, "ListApps", NULL, "(a(ss))", error);
  g_autoptr (GVariant) apps = NULL;
  GVariantIter iter;
  const char *package, *name;
  JsonArray *array;
  JsonObject *out;

  if (!reply)
    return NULL;
  apps = g_variant_get_child_value (reply, 0);
  array = json_array_new ();
  g_variant_iter_init (&iter, apps);
  while (g_variant_iter_next (&iter, "(&s&s)", &package, &name)) {
    JsonObject *app = json_object_new ();

    json_object_set_string_member (app, "package", package);
    json_object_set_string_member (app, "name", name);
    json_array_add_object_element (array, app);
  }
  out = json_object_new ();
  json_object_set_array_member (out, "apps", array);
  return out;
}

static JsonObject *
tool_android_open (Call *call, GError **error)
{
  const char *app = arg_string (call, "app", NULL);
  g_autoptr (GVariant) reply = NULL;
  const char *screen;
  JsonObject *out;

  if (!app || !*app) {
    g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "app is missing: vibe_android_list has the "
                         "Android apps on the phone");
    return NULL;
  }
  if (!(reply = devd (ANDROID, "Open", g_variant_new ("(s)", app), "(s)", error)))
    return NULL;
  g_variant_get (reply, "(&s)", &screen);
  if (!(out = android_screen_result (screen, error)))
    return NULL;
  call->text = g_strdup (screen);
  return out;
}

static JsonObject *
tool_android_screen (Call *call, GError **error)
{
  g_autoptr (GVariant) reply = devd (ANDROID, "Screen", NULL, "(s)", error);
  const char *screen;
  JsonObject *out;

  if (!reply)
    return NULL;
  g_variant_get (reply, "(&s)", &screen);
  if (!(out = android_screen_result (screen, error)))
    return NULL;
  call->text = g_strdup (screen);
  return out;
}

static JsonObject *
tool_android_tap (Call *call, GError **error)
{
  const char *button = arg_string (call, "button", NULL);
  g_autoptr (GVariant) reply = NULL;
  const char *screen;
  JsonObject *out;

  if (!button || !*button) {
    g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "button is missing: its number on the "
                         "screen last read, or its exact words");
    return NULL;
  }
  if (!(reply = devd (ANDROID, "Tap", g_variant_new ("(s)", button), "(s)", error)))
    return NULL;
  g_variant_get (reply, "(&s)", &screen);
  if (!(out = android_screen_result (screen, error)))
    return NULL;
  call->text = g_strdup (screen);
  return out;
}

static JsonObject *
tool_android_type (Call *call, GError **error)
{
  const char *button = arg_string (call, "button", NULL);
  const char *text = arg_string (call, "text", NULL);
  gboolean enter = arg_bool (call, "enter", FALSE);
  g_autoptr (GVariant) reply = NULL;
  const char *screen;
  JsonObject *out;

  if (!button || !*button || !text) {
    g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "button and text are both needed");
    return NULL;
  }
  if (!(reply = devd (ANDROID, "Type", g_variant_new ("(ssb)", button, text, enter), "(s)", error)))
    return NULL;
  g_variant_get (reply, "(&s)", &screen);
  if (!(out = android_screen_result (screen, error)))
    return NULL;
  call->text = g_strdup (screen);
  return out;
}

static JsonObject *
tool_android_scroll (Call *call, GError **error)
{
  const char *direction = arg_string (call, "direction", "down");
  g_autoptr (GVariant) reply = devd (ANDROID, "Scroll", g_variant_new ("(s)", direction), "(s)", error);
  const char *screen;
  JsonObject *out;

  if (!reply)
    return NULL;
  g_variant_get (reply, "(&s)", &screen);
  if (!(out = android_screen_result (screen, error)))
    return NULL;
  call->text = g_strdup (screen);
  return out;
}

static JsonObject *
tool_android_back (Call *call, GError **error)
{
  g_autoptr (GVariant) reply = devd (ANDROID, "Back", NULL, "(s)", error);
  const char *screen;
  JsonObject *out;

  if (!reply)
    return NULL;
  g_variant_get (reply, "(&s)", &screen);
  if (!(out = android_screen_result (screen, error)))
    return NULL;
  call->text = g_strdup (screen);
  return out;
}

static JsonObject *
tool_package_create (Call *call, GError **error)
{
  return start_job (call, PACKAGES, "CreatePackage", "package", error);
}

static JsonObject *
tool_package_validate (Call *call, GError **error)
{
  return start_job (call, PACKAGES, "ValidatePackage", "validate", error);
}

static JsonObject *
tool_package_install (Call *call, GError **error)
{
  return start_job (call, PACKAGES, "InstallPackage", "install", error);
}

static gboolean
finished (const char *state)
{
  return !strcmp (state, "succeeded") || !strcmp (state, "failed") || !strcmp (state, "cancelled");
}

/* up to `max` bytes of the job's log from `offset`, as text: cut on a character's boundary (the rest comes with the
 * next read), and what is not UTF-8 made so. *next is where the next read starts. */
static char *
read_log (guint job, guint64 offset, gsize max, guint64 *next, GError **error)
{
  g_autoptr (GByteArray) data = g_byte_array_new ();
  guint64 at = offset;
  gsize keep;

  while (data->len < max) {
    g_autoptr (GVariant) reply = devd (BUILDS, "GetJobLog", g_variant_new ("(ut)", job, at), "(ayt)", error);
    g_autoptr (GVariant) bytes = NULL;
    const guint8 *p;
    gsize n;
    guint64 after;

    if (!reply)
      return NULL;
    g_variant_get (reply, "(@ayt)", &bytes, &after);
    p = g_variant_get_fixed_array (bytes, &n, 1);
    if (n == 0)
      break;
    g_byte_array_append (data, p, MIN (n, max - data->len));
    at = after;
  }
  keep = data->len;
  /* a character the read cut in two waits for the next */
  if (keep > 0) {
    gsize start = keep;
    int need;

    while (start > 0 && keep - start < 4 && (data->data[start - 1] & 0xC0) == 0x80)
      start--;
    if (start > 0) {
      guint8 lead = data->data[start - 1];

      need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
      if (lead >= 0xC0 && keep - (start - 1) < (gsize) need)
        keep = start - 1;
    }
  }
  *next = offset + keep;
  return keep ? g_utf8_make_valid ((const char *) data->data, keep) : g_strdup ("");
}

static GVariant *
get_job (guint job, GError **error)
{
  g_autoptr (GVariant) reply = devd (BUILDS, "GetJob", g_variant_new ("(u)", job), "(a{sv})", error);

  return reply ? g_variant_get_child_value (reply, 0) : NULL;
}

static JsonObject *
tool_job_status (Call *call, GError **error)
{
  guint job = (guint) arg_int (call, "job", 0);
  gint64 wait_ms = arg_int (call, "wait_seconds", 0) * 1000;
  gint64 end = g_get_monotonic_time () / 1000 + wait_ms;
  g_autoptr (GVariant) dict = NULL;
  const char *state = "";
  JsonObject *out;

  for (;;) {
    g_clear_pointer (&dict, g_variant_unref);
    if (!(dict = get_job (job, error)))
      return NULL;
    g_variant_lookup (dict, "state", "&s", &state);
    if (finished (state) || g_get_monotonic_time () / 1000 >= end)
      break;
    switch (call->idle (MIN (POLL_MS, end - g_get_monotonic_time () / 1000), call->idle_data)) {
    case MCP_IDLE_CANCELLED:
      call->cancelled = TRUE;
      return NULL;
    case MCP_IDLE_ANSWER:
      end = 0;
      break;
    case MCP_IDLE_WAIT:
    default:
      break;
    }
  }
  out = object_of (dict);
  /* "job" for devd's "id", as the other tools name it; "finished" stays devd's time (0 while it runs) */
  json_object_remove_member (out, "id");
  json_object_set_int_member (out, "job", job);
  json_object_set_boolean_member (out, "done", finished (state));
  /* why it failed is at the end of its log */
  if (!strcmp (state, "failed")) {
    guint64 size = 0, next = 0;
    g_autofree char *tail = NULL;

    g_variant_lookup (dict, "log-size", "t", &size);
    tail = read_log (job, size > LOG_TAIL ? size - LOG_TAIL : 0, LOG_TAIL, &next, NULL);
    if (tail)
      json_object_set_string_member (out, "log_tail", tail);
  }
  return out;
}

static JsonObject *
tool_job_logs (Call *call, GError **error)
{
  guint job = (guint) arg_int (call, "job", 0);
  gsize max = (gsize) arg_int (call, "max_bytes", LOG_DEFAULT);
  gboolean tail = json_object_has_member (call->args, "tail") && json_object_get_boolean_member (call->args, "tail");
  g_autoptr (GVariant) dict = get_job (job, error);
  guint64 offset = (guint64) arg_int (call, "offset", 0), size = 0, next = 0;
  const char *state = "";
  g_autofree char *text = NULL;
  JsonObject *out;

  if (!dict)
    return NULL;
  g_variant_lookup (dict, "log-size", "t", &size);
  g_variant_lookup (dict, "state", "&s", &state);
  if (tail)
    offset = size > max ? size - max : 0;
  if (!(text = read_log (job, offset, max, &next, error)))
    return NULL;
  /* the tail starts on a character */
  if (tail && offset > 0) {
    const char *p = text;

    while (*p && ((guchar) *p & 0xC0) == 0x80)
      p++;
    offset += p - text;
    memmove (text, p, strlen (p) + 1);
  }
  if (next > size)
    size = next;
  out = json_object_new ();
  json_object_set_int_member (out, "job", job);
  json_object_set_string_member (out, "state", state);
  json_object_set_int_member (out, "offset", (gint64) offset);
  json_object_set_int_member (out, "next_offset", (gint64) next);
  json_object_set_int_member (out, "log_size", (gint64) size);
  json_object_set_boolean_member (out, "more", next < size || !finished (state));
  json_object_set_string_member (out, "text", text);
  call->text = g_strdup_printf ("[job %u (%s): bytes %" G_GUINT64_FORMAT " to %" G_GUINT64_FORMAT " of %" G_GUINT64_FORMAT
                                "; next_offset %" G_GUINT64_FORMAT "%s]\n%s", job, state, offset, next, size, next,
                                next < size ? ", there is more" : finished (state) ? ", the end" : ", it is still running",
                                text);
  return out;
}

static JsonObject *
tool_job_cancel (Call *call, GError **error)
{
  guint job = (guint) arg_int (call, "job", 0);
  g_autoptr (GVariant) reply = devd (BUILDS, "CancelJob", g_variant_new ("(u)", job), NULL, error);
  g_autoptr (GVariant) dict = reply ? get_job (job, error) : NULL;
  const char *state = "";
  JsonObject *out;

  if (!dict)
    return NULL;
  g_variant_lookup (dict, "state", "&s", &state);
  out = json_object_new ();
  json_object_set_int_member (out, "job", job);
  json_object_set_string_member (out, "state", state);
  json_object_set_string_member (out, "note", finished (state) ? "the job has finished"
                                 : "it is being stopped: vibe_job_status shows when it has");
  return out;
}

static JsonObject *
tool_job_list (Call *call, GError **error)
{
  const char *id = arg_app_id (call, "project", error);
  g_autoptr (GVariant) reply = id ? devd (BUILDS, "ListJobs", g_variant_new ("(s)", id), "(a(ussi))", error) : NULL;
  JsonObject *out;
  JsonArray *jobs;
  GVariantIter *it;
  const char *kind, *state;
  guint job;
  gint exit_status;

  if (!reply)
    return NULL;
  out = json_object_new ();
  jobs = json_array_new ();
  g_variant_get (reply, "(a(ussi))", &it);
  while (g_variant_iter_next (it, "(u&s&si)", &job, &kind, &state, &exit_status)) {
    JsonObject *j = json_object_new ();

    json_object_set_int_member (j, "job", job);
    json_object_set_string_member (j, "kind", kind);
    json_object_set_string_member (j, "state", state);
    json_object_set_int_member (j, "exit_status", exit_status);
    json_array_add_object_element (jobs, j);
  }
  g_variant_iter_free (it);
  json_object_set_string_member (out, "project", id);
  json_object_set_array_member (out, "jobs", jobs);
  return out;
}

/* ---- the SDK --------------------------------------------------------------------------------------------------- */

static JsonObject *
tool_sdk_search (Call *call, GError **error)
{
  const char *query = arg_string (call, "query", "");
  guint max = (guint) arg_int (call, "max_results", 20);
  g_autoptr (GVariant) reply = devd (SDK, "SearchDocs", g_variant_new ("(su)", query, max), "(a(sus))", error);
  JsonObject *out;
  JsonArray *hits;
  GVariantIter *it;
  const char *path, *text;
  guint line;

  if (!reply)
    return NULL;
  out = json_object_new ();
  hits = json_array_new ();
  g_variant_get (reply, "(a(sus))", &it);
  while (g_variant_iter_next (it, "(&su&s)", &path, &line, &text)) {
    JsonObject *h = json_object_new ();

    json_object_set_string_member (h, "path", path);
    json_object_set_int_member (h, "line", line);
    json_object_set_string_member (h, "text", text);
    json_array_add_object_element (hits, h);
  }
  g_variant_iter_free (it);
  json_object_set_string_member (out, "query", query);
  json_object_set_array_member (out, "hits", hits);
  return out;
}

static JsonObject *
tool_sdk_read (Call *call, GError **error)
{
  const char *path = arg_string (call, "path", NULL);
  g_autoptr (GVariant) reply = NULL;
  JsonObject *out;

  if (!path) {
    g_autofree const char **paths = NULL;

    if (!(reply = devd (SDK, "ListDocs", NULL, "(as)", error)))
      return NULL;
    g_variant_get (reply, "(^a&s)", &paths);
    out = json_object_new ();
    json_object_set_array_member (out, "documents", strings_of (paths));
    return out;
  }
  /* a path inside the SDK's documents and templates, as devd names them: never absolute, never "..", never empty */
  if (!vd_path_is_safe (path) || !(g_str_has_prefix (path, "docs/") || g_str_has_prefix (path, "templates/"))) {
    g_autofree char *s = shown (path);

    g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                 "path \"%s\" is not a document: docs/<file> or templates/<template>/<file>, as vibe_sdk_read without a "
                 "path lists them", s);
    return NULL;
  }
  if (!(reply = devd (SDK, "ReadDoc", g_variant_new ("(s)", path), "(s)", error)))
    return NULL;
  out = json_object_new ();
  json_object_set_string_member (out, "path", path);
  {
    const char *text;

    g_variant_get (reply, "(&s)", &text);
    json_object_set_string_member (out, "text", text);
    call->text = g_strdup_printf ("[%s]\n%s", path, text);
  }
  return out;
}

static JsonObject *
tool_package_info (Call *call, GError **error)
{
  const char *id = arg_app_id (call, "project", error);
  g_autoptr (GVariant) reply = id ? devd (PACKAGES, "GetPackage", g_variant_new ("(s)", id), "(a{sv})", error) : NULL;
  g_autoptr (GVariant) dict = reply ? g_variant_get_child_value (reply, 0) : NULL;
  JsonObject *out;

  if (!dict)
    return NULL;
  out = object_of (dict);
  json_object_set_string_member (out, "project", id);
  return out;
}

/* ---- the table ------------------------------------------------------------------------------------------------- */

#define PROJECT_ARG \
  "\"project\": {\"type\": \"string\", \"minLength\": 3, \"maxLength\": 255, " \
  "\"description\": \"The project's app id, as top.example.notes\"}"
#define JOB_ARG \
  "\"job\": {\"type\": \"integer\", \"minimum\": 1, \"maximum\": 4294967295, " \
  "\"description\": \"A job id, as a tool that starts one returned it\"}"
#define PROJECT_ONLY \
  "{\"type\": \"object\", \"properties\": {" PROJECT_ARG "}, \"required\": [\"project\"], " \
  "\"additionalProperties\": false}"
#define NOTHING "{\"type\": \"object\", \"properties\": {}, \"additionalProperties\": false}"
#define JOB_TOOL_NOTE \
  " Returns a job id at once; vibe_job_status (with wait_seconds) says when it has finished and how, vibe_job_logs " \
  "gives its output."

static const Tool tools[] = {
  { "vibe_project_list", "List projects",
    "Lists the app projects on this device (each one's app id, name, version and directory) and the templates a new "
    "one can be made from.",
    NOTHING, TRUE, FALSE, TRUE, tool_project_list },
  { "vibe_project_create", "Create a project",
    "Makes a new app project from an SDK template (basic-gtk: a GTK 4 app with libvibeos, a manifest, a Meson build, "
    "desktop file, metainfo and icon). Returns its directory: edit the files there with your own file tools.",
    "{\"type\": \"object\", \"properties\": {"
    "\"app_id\": {\"type\": \"string\", \"minLength\": 3, \"maxLength\": 255, \"description\": \"The new app's id, "
    "reverse DNS, as top.example.notes\"}, "
    "\"name\": {\"type\": \"string\", \"minLength\": 1, \"maxLength\": 64, \"description\": \"The name people see; "
    "the id's last part when left out\"}, "
    "\"template\": {\"type\": \"string\", \"minLength\": 1, \"maxLength\": 40, \"description\": \"A template from "
    "vibe_project_list; basic-gtk when left out\"}}, "
    "\"required\": [\"app_id\"], \"additionalProperties\": false}",
    FALSE, FALSE, FALSE, tool_project_create },
  { "vibe_project_info", "Project details",
    "A project's details: name, version, summary, directory, where its build puts the program, whether it is built "
    "and valid, its declared permissions, its manifest's problems, and whether builds run sandboxed and with "
    "resource limits here.",
    PROJECT_ONLY, TRUE, FALSE, TRUE, tool_project_info },
  { "vibe_project_check", "Check a project",
    "Checks a project's manifest (vibeos-app.yaml) and files: every problem as \"where: what\". No problems means it "
    "is valid. Fix them before building or packaging.",
    PROJECT_ONLY, TRUE, FALSE, TRUE, tool_project_check },
  { "vibe_project_icon", "Set the app's icon",
    "Makes the app's icon (data/<app id>.svg) again: a Font Awesome 4.7 glyph in white on a rounded square of a colour. "
    "A new project already has one by its name; choose the glyph that fits what the app does and a colour that suits "
    "it (a deep one: white must read on it). Glyphs: calculator, calendar, camera, clock-o, cloud, music, headphones, "
    "microphone, film, picture-o, book, pencil, edit, folder, envelope, comment, phone, map-marker, map, compass, "
    "globe, search, star, heart, home, gamepad, trophy, puzzle-piece, flask, lightbulb-o, bell, lock, key, shield, "
    "cog, wrench, bolt, fire, leaf, tree, paw, coffee, cutlery, shopping-cart, credit-card, money, line-chart, "
    "bar-chart, pie-chart, database, rocket, plane, car, bicycle, heartbeat, medkit, user, users, graduation-cap, "
    "language, list, check-square, tag, gift, code, terminal and more: a wrong name answers with every one.",
    "{\"type\": \"object\", \"properties\": {" PROJECT_ARG ", "
    "\"glyph\": {\"type\": \"string\", \"minLength\": 2, \"maxLength\": 40, \"description\": \"A Font Awesome "
    "glyph's name, as calculator or fa-calculator\"}, "
    "\"color\": {\"type\": \"string\", \"minLength\": 3, \"maxLength\": 20, \"description\": \"The square's colour: "
    "#rrggbb (as #1e88e5) or a name (red, orange, green, blue, purple, teal, brown, gray)\"}}, "
    "\"required\": [\"project\", \"glyph\", \"color\"], \"additionalProperties\": false}",
    FALSE, FALSE, TRUE, tool_project_icon },
  { "vibe_build_start", "Build a project",
    "Builds a project with Meson and Ninja in VibeOS's developer sandbox (the project read-only, no network, only its "
    "build directory writable; a project's Meson wraps are fetched in a step of their own first). One build runs at "
    "a time; asking again while one is queued or running returns that job." JOB_TOOL_NOTE,
    PROJECT_ONLY, FALSE, FALSE, TRUE, tool_build_start },
  { "vibe_app_launch", "Run the app",
    "Starts the project's built program as a preview, sandboxed the way an installed app runs, with only the "
    "permissions its manifest declares. The job's log is the program's output; it runs until it exits or "
    "vibe_job_cancel stops it. Build it first." JOB_TOOL_NOTE,
    PROJECT_ONLY, FALSE, FALSE, TRUE, tool_app_launch },
  { "vibe_app_screenshot", "Look at the running app",
    "A picture of the running preview's window (start it with vibe_app_launch and give it a moment to show its first "
    "page). It is drawn by the app itself from its own widgets, so it shows the app and nothing else of the user's "
    "screen, and not the on-screen keyboard. Look at it: is anything cut off, too small to touch, in the wrong "
    "colours, plain GTK instead of libvibeos, or empty? Fix what you see, build and look again.",
    PROJECT_ONLY, TRUE, FALSE, TRUE, tool_app_screenshot },
  { "vibe_job_status", "Job status",
    "A job's state (queued, running, succeeded, failed or cancelled; done once it is one of the last three), exit "
    "status, start and finish times (Unix seconds, 0 while not) and how much output it has (log_size). "
    "wait_seconds (up to 30) waits for it to finish first. A failed job's status has the end of its log.",
    "{\"type\": \"object\", \"properties\": {" JOB_ARG ", "
    "\"wait_seconds\": {\"type\": \"integer\", \"minimum\": 0, \"maximum\": 30, \"description\": \"Wait up to this "
    "long for the job to finish; 0 (the default) answers at once\"}}, "
    "\"required\": [\"job\"], \"additionalProperties\": false}",
    TRUE, FALSE, TRUE, tool_job_status },
  { "vibe_job_logs", "Job output",
    "A job's output (the build's compiler messages, the app's output), read by byte offset: pass the next_offset of "
    "one read as the offset of the next. tail reads the last max_bytes instead.",
    "{\"type\": \"object\", \"properties\": {" JOB_ARG ", "
    "\"offset\": {\"type\": \"integer\", \"minimum\": 0, \"maximum\": 9007199254740991, \"description\": \"Where to "
    "start, in bytes; 0 when left out\"}, "
    "\"max_bytes\": {\"type\": \"integer\", \"minimum\": 1, \"maximum\": 65536, \"description\": \"At most this "
    "much; 16384 when left out\"}, "
    "\"tail\": {\"type\": \"boolean\", \"description\": \"Read the last max_bytes of the output (offset is not "
    "used)\"}}, "
    "\"required\": [\"job\"], \"additionalProperties\": false}",
    TRUE, FALSE, TRUE, tool_job_logs },
  { "vibe_job_cancel", "Stop a job",
    "Stops a queued or running job (a build, a running preview, a package); it ends as cancelled. A finished job is "
    "left as it is.",
    "{\"type\": \"object\", \"properties\": {" JOB_ARG "}, \"required\": [\"job\"], "
    "\"additionalProperties\": false}",
    FALSE, TRUE, TRUE, tool_job_cancel },
  { "vibe_job_list", "List a project's jobs",
    "A project's jobs, the newest first (at most 50): id, kind (build, run, package, validate, install), state and "
    "exit status.",
    PROJECT_ONLY, TRUE, FALSE, TRUE, tool_job_list },
  { "vibe_sdk_search", "Search the SDK",
    "Searches the SDK's documents (the manifest's reference, the agents' guide) and project templates for lines with "
    "every word of the query. Read a whole document with vibe_sdk_read.",
    "{\"type\": \"object\", \"properties\": {"
    "\"query\": {\"type\": \"string\", \"minLength\": 1, \"maxLength\": 200, \"description\": \"Words to find, case "
    "does not matter\"}, "
    "\"max_results\": {\"type\": \"integer\", \"minimum\": 1, \"maximum\": 100, \"description\": \"20 when left "
    "out\"}}, "
    "\"required\": [\"query\"], \"additionalProperties\": false}",
    TRUE, FALSE, TRUE, tool_sdk_search },
  { "vibe_sdk_read", "Read an SDK document or example",
    "Reads one of the SDK's documents (docs/…) or a template's file as an example (templates/basic-gtk/src/main.c). "
    "Without a path it lists them all.",
    "{\"type\": \"object\", \"properties\": {"
    "\"path\": {\"type\": \"string\", \"minLength\": 1, \"maxLength\": 512, \"description\": \"docs/<file> or "
    "templates/<template>/<file>, as the list has it\"}}, "
    "\"additionalProperties\": false}",
    TRUE, FALSE, TRUE, tool_sdk_read },
  { "vibe_package_create", "Package the app",
    "Makes the project into an installable .deb: configured for /usr, compiled and installed into a staging tree in "
    "the developer sandbox; then checked (only the app's own files, in the places an app's files go), its desktop "
    "file given the manifest's permissions (the installed app runs sandboxed with exactly those), and packed with "
    "dpkg-deb; lintian's advice when lintian is installed. The project must be valid." JOB_TOOL_NOTE
    " vibe_package_info has the result.",
    PROJECT_ONLY, FALSE, TRUE, FALSE, tool_package_create },
  { "vibe_package_validate", "Check the package",
    "Checks the package made last again, as it is now: that it is the one made, that the manifest has not changed "
    "since, its files, and lintian's advice." JOB_TOOL_NOTE,
    PROJECT_ONLY, FALSE, FALSE, TRUE, tool_package_validate },
  { "vibe_package_info", "Package details",
    "The package made last: its name, version, architecture, file, size, sha256, declared permissions, the libraries "
    "it depends on, lintian's findings, and whether it can be installed (valid, problems).",
    PROJECT_ONLY, TRUE, FALSE, TRUE, tool_package_info },
  { "vibe_package_install", "Install the package",
    "Hands the package to VibeOS's App Installer, which asks the user to confirm (its sheet, then the password "
    "prompt) and installs it; nothing here can confirm for the user. The job follows App Installer: it succeeds "
    "once installed, fails if refused or it fails, and is cancelled if the user cancels." JOB_TOOL_NOTE,
    PROJECT_ONLY, FALSE, TRUE, FALSE, tool_package_install },
  { "vibe_android_list", "List Android apps",
    "The Android apps installed on the phone (through Waydroid): each one's package and display name. Use this to "
    "find the exact name vibe_android_open takes, before copying an app's interface or flow into a native one.",
    NOTHING, TRUE, FALSE, TRUE, tool_android_list },
  { "vibe_android_open", "Open an Android app",
    "Brings an Android app to the front and reads its screen: a numbered list of what is on it (text, buttons, "
    "switches, text fields). Read an app's screens this way to see how its interface and flow work before building "
    "a VibeOS app that does the same; never to operate the Android app itself, and never a banking, payment or "
    "wallet app.",
    "{\"type\": \"object\", \"properties\": {"
    "\"app\": {\"type\": \"string\", \"minLength\": 1, \"maxLength\": 200, \"description\": \"The app's name, or "
    "close to it, as vibe_android_list has it\"}}, "
    "\"required\": [\"app\"], \"additionalProperties\": false}",
    FALSE, FALSE, FALSE, tool_android_open },
  { "vibe_android_screen", "Read the Android screen again",
    "Re-reads the Android app's current screen (after waiting for something to load, say).",
    NOTHING, TRUE, FALSE, TRUE, tool_android_screen },
  { "vibe_android_tap", "Tap in the Android app",
    "Taps a button, switch or text field on the screen last read: its number, or its exact words. Refused "
    "(PERMISSION_DENIED) for anything that looks like it sends, pays, orders, deletes, calls or confirms something: "
    "that is the user's to tap, in the Android app itself, not an unattended session's.",
    "{\"type\": \"object\", \"properties\": {"
    "\"button\": {\"type\": \"string\", \"minLength\": 1, \"maxLength\": 200, \"description\": \"A number from the "
    "screen last read, or its exact words\"}}, "
    "\"required\": [\"button\"], \"additionalProperties\": false}",
    FALSE, FALSE, FALSE, tool_android_tap },
  { "vibe_android_type", "Type into an Android text field",
    "Types text into the text field \"button\" names. Refused for a password or code field: those are the user's to "
    "type themselves.",
    "{\"type\": \"object\", \"properties\": {"
    "\"button\": {\"type\": \"string\", \"minLength\": 1, \"maxLength\": 200, \"description\": \"The text field's "
    "number or exact words\"}, "
    "\"text\": {\"type\": \"string\", \"minLength\": 1, \"maxLength\": 1000, \"description\": \"What to type\"}, "
    "\"enter\": {\"type\": \"boolean\", \"description\": \"Submit afterwards, where the app takes that\"}}, "
    "\"required\": [\"button\", \"text\"], \"additionalProperties\": false}",
    FALSE, FALSE, FALSE, tool_android_type },
  { "vibe_android_scroll", "Scroll the Android screen",
    "Swipes the Android app's screen up or down and reads what is there afterwards.",
    "{\"type\": \"object\", \"properties\": {"
    "\"direction\": {\"type\": \"string\", \"enum\": [\"up\", \"down\"], \"description\": \"down when left out\"}}, "
    "\"additionalProperties\": false}",
    FALSE, FALSE, FALSE, tool_android_scroll },
  { "vibe_android_back", "Go back in the Android app",
    "The Android app's own Back, as the gesture would: closes a dialog, a keyboard, or the screen under the one "
    "before it.",
    NOTHING, FALSE, FALSE, FALSE, tool_android_back },
};

static const Tool *
find_tool (const char *name)
{
  for (guint i = 0; i < G_N_ELEMENTS (tools); i++)
    if (!strcmp (tools[i].name, name))
      return &tools[i];
  return NULL;
}

static JsonObject *
schema_of (const Tool *t)
{
  g_autoptr (JsonNode) node = json_from_string (t->schema, NULL);

  g_assert (node && JSON_NODE_HOLDS_OBJECT (node));
  return json_object_ref (json_node_get_object (node));
}

JsonArray *
mcp_tools_list (void)
{
  JsonArray *list = json_array_new ();

  for (guint i = 0; i < G_N_ELEMENTS (tools); i++) {
    const Tool *t = &tools[i];
    JsonObject *o = json_object_new ();
    JsonObject *hints = json_object_new ();

    json_object_set_string_member (o, "name", t->name);
    json_object_set_string_member (o, "title", t->title);
    json_object_set_string_member (o, "description", t->description);
    json_object_set_object_member (o, "inputSchema", schema_of (t));
    json_object_set_boolean_member (hints, "readOnlyHint", t->read_only);
    if (!t->read_only) {
      json_object_set_boolean_member (hints, "destructiveHint", t->destructive);
      json_object_set_boolean_member (hints, "idempotentHint", t->idempotent);
    }
    json_object_set_boolean_member (hints, "openWorldHint", FALSE);
    json_object_set_object_member (o, "annotations", hints);
    json_array_add_object_element (list, o);
  }
  return list;
}

static JsonObject *
text_result (const char *text, JsonObject *structured, gboolean is_error)
{
  JsonObject *out = json_object_new ();
  JsonArray *content = json_array_new ();
  JsonObject *block = json_object_new ();

  json_object_set_string_member (block, "type", "text");
  json_object_set_string_member (block, "text", text);
  json_array_add_object_element (content, block);
  json_object_set_array_member (out, "content", content);
  if (structured)
    json_object_set_object_member (out, "structuredContent", structured);
  if (is_error)
    json_object_set_boolean_member (out, "isError", TRUE);
  return out;
}

JsonObject *
mcp_tools_call (const char *name, JsonObject *arguments, McpIdle idle, gpointer idle_data, gboolean *cancelled,
                GError **error)
{
  const Tool *t = find_tool (name);
  g_autoptr (JsonObject) schema = NULL;
  g_autoptr (JsonObject) args = arguments ? json_object_ref (arguments) : json_object_new ();
  Call call = { 0 };
  GError *e = NULL;
  JsonObject *structured;
  JsonObject *out;

  *cancelled = FALSE;
  if (!t) {
    g_autofree char *s = shown (name);

    if (g_str_has_prefix (name, "vibe_market_"))
      g_set_error (error, MCP_TOOLS_ERROR, MCP_TOOLS_ERROR_UNKNOWN_TOOL,
                   "there is no tool %s: publishing to the App Market is not part of the SDK yet, and nothing was "
                   "sent anywhere", s);
    else
      g_set_error (error, MCP_TOOLS_ERROR, MCP_TOOLS_ERROR_UNKNOWN_TOOL, "there is no tool %s", s);
    return NULL;
  }
  schema = schema_of (t);
  if (!check_args (schema, args, &e)) {
    g_autofree char *text = g_strdup_printf ("%s: %s", t->name, e->message);

    g_clear_error (&e);
    return text_result (text, NULL, TRUE);
  }
  call.args = args;
  call.idle = idle;
  call.idle_data = idle_data;
  structured = t->func (&call, &e);
  if (call.cancelled) {
    *cancelled = TRUE;
    g_clear_error (&e);
    g_free (call.text);
    g_free (call.image);
    return NULL;
  }
  if (!structured) {
    g_autofree char *text = g_strdup_printf ("%s: %s", t->name, e ? e->message : "it failed");

    g_clear_error (&e);
    g_free (call.text);
    g_free (call.image);
    return text_result (text, NULL, TRUE);
  }
  if (call.text) {
    out = text_result (call.text, structured, FALSE);
  } else {
    g_autoptr (JsonNode) node = json_node_init_object (json_node_alloc (), structured);
    g_autofree char *json = json_to_string (node, TRUE);

    out = text_result (json, structured, FALSE);
  }
  if (call.image) {
    JsonObject *block = json_object_new ();

    json_object_set_string_member (block, "type", "image");
    json_object_set_string_member (block, "data", call.image);
    json_object_set_string_member (block, "mimeType", "image/png");
    json_array_add_object_element (json_object_get_array_member (out, "content"), block);
  }
  g_free (call.image);
  g_free (call.text);
  return out;
}

const char *
mcp_tools_instructions (void)
{
  return "VibeOS developer tools: make, check, build, run, package and install VibeOS apps (C, GTK 4, libvibeos, "
         "Meson) on this device, through vibeos-devd. A project is a directory named after its app id; "
         "vibe_project_create makes one and vibe_project_info gives its path. Edit its files there with your own "
         "file tools: these tools never write a project's files, but its icon (vibe_project_icon: a Font Awesome "
         "glyph on a colour; every new app has one already, make it fit the app). The usual loop: vibe_project_check, "
         "vibe_build_start, then vibe_job_status with wait_seconds and vibe_job_logs until it has finished; "
         "vibe_app_launch to run it and vibe_app_screenshot to look at it; vibe_package_create, vibe_package_info and vibe_package_install to install it "
         "(the user confirms in App Installer). Builds, previews and packages run in a sandbox without the network "
         "and with only the permissions the manifest (vibeos-app.yaml) declares. To base an app on an existing "
         "Android app's interface and flow, read it with vibe_android_list, vibe_android_open and vibe_android_screen "
         "first; vibe_android_tap, vibe_android_type and vibe_android_scroll are refused on anything that looks like "
         "it sends, pays, deletes, calls or confirms something, which is the user's to do themselves. The SDK's "
         "documents: vibe_sdk_read and vibe_sdk_search; read docs/agents.md, docs/ui.md and docs/manifest.md first.";
}
