/* dictate-tools-dev: Vibe Dev mode's tools (dictate-tools-private.h), through vibeos-devd (vibeos.Devd1 on the session
 * bus, devtools/vibeos-devd/dbus/vibeos.Devd1.xml), which does the work for App Studio, vibe-sdk and the coding
 * agents' MCP server too. Nothing here decides what devd decides: what a project is, whether it can be built or
 * packaged, how its code is sandboxed. Like the other tools, each runs on a thread of its own, synchronously.
 *
 * Reading runs at once: the projects, one project, a job's state and its log (its end, or from an offset, at most
 * LOG_MAX bytes). Creating a project, building, running, packaging and installing one are proposals: a card with what
 * will happen and to which app, as devd describes it (its name and id, the permissions it declares, whether its code
 * runs in the developer sandbox, what is wrong with it), run by its button alone (dictate_action_set_tap_only ()):
 * they run code the user may not have read. Installing hands the package to App Installer through devd, so App
 * Installer shows it once more and asks for the password itself; Vibe never sees that prompt. Asking a coding agent to
 * work on a project (a session, A13c) is a proposal as well: its card shows the agent, the task word for word as it
 * will go, and where the project's files and the task go (the agent's provider, in devd's own sentence); devd starts
 * the session only when Vibe calls it after the tap, and never asks the user itself.
 *
 * What a project says of itself (its manifest's name and summary, its problems, its log) was written by whoever made
 * the project. It is shown as it is, but every character that could hide or reorder the text around it (a control
 * character, a bidi override or isolate, a zero-width space) is shown as U+FFFD, and it is cut to a length. Nothing
 * here submits an app to the market (A13d).
 *
 * An app id and a new app's name are checked with the manifest's own rules (devtools/manifest, vd-manifest.h), the
 * ones devd checks them with: a card offers to create only what devd will create. */
#include "dictate-access.h"
#include "dictate-tools-private.h"
#include "vd-icon.h"
#include "vd-manifest.h"

#include <glib/gi18n.h>
#include <string.h>

#define DEVD_NAME        "vibeos.Devd"
#define DEVD_PATH        "/vibeos/Devd"
#define DEVD_PROJECTS    "vibeos.Devd1.Projects"
#define DEVD_BUILDS      "vibeos.Devd1.Builds"
#define DEVD_RUNTIME     "vibeos.Devd1.Runtime"
#define DEVD_PACKAGES    "vibeos.Devd1.Packages"
#define DEVD_SESSIONS    "vibeos.Devd1.Sessions"
/* below the 10 s a tool is given (dictate-talk.c); devd answers at once, a job runs on after the answer */
#define DEVD_TIMEOUT_MS  8000
#define PROJECTS_MAX     20
#define JOBS_MAX         5
#define PROBLEMS_MAX     5
#define PROBLEMS_SHOWN   2      /* on a card; the rest counted */
#define LOG_DEFAULT      4096
#define LOG_MAX          16384  /* what one dev_job_log gives the model at most */
#define LOG_TAIL         1536   /* of a failed job's log, with its status */
#define APP_NAME_MAX     64     /* the manifest's app.name */
#define TEXT_MAX         200
#define TEMPLATE         "basic-gtk"
#define PROMPT_MAX       2000   /* characters of a coding agent's task: what a card can show whole */
#define AGENTS_MAX       10

/* ---------------- helpers ---------------- */

static JsonNode *
finish (JsonBuilder *b)
{
  json_builder_end_object (b);
  return json_builder_get_root (b);
}

static void
add_string (JsonBuilder *b, const char *name, const char *value)
{
  json_builder_set_member_name (b, name);
  json_builder_add_string_value (b, value);
}

static void
add_int (JsonBuilder *b, const char *name, gint64 value)
{
  json_builder_set_member_name (b, name);
  json_builder_add_int_value (b, value);
}

static void
add_bool (JsonBuilder *b, const char *name, gboolean value)
{
  json_builder_set_member_name (b, name);
  json_builder_add_boolean_value (b, value);
}

/* a project's own text, for the card and the model: valid UTF-8; a control or format character (a bidi embedding,
 * override or isolate, a zero-width space, a soft hyphen) as U+FFFD, except the zero-width joiners some scripts and
 * emoji need; a line break and a tab as a space unless `lines` (a log); at most `max` characters, then "…".
 * *hidden, when given, is set when a character was replaced */
static char *
clean_text (const char *text, glong max, gboolean lines, gboolean *hidden)
{
  g_autofree char *valid = g_utf8_make_valid (text ? text : "", -1);
  GString *out = g_string_new (NULL);
  glong n = 0;

  for (const char *p = valid; *p; p = g_utf8_next_char (p))
    {
      gunichar c = g_utf8_get_char (p);
      GUnicodeType type = g_unichar_type (c);

      if (n == max)
        {
          g_string_append (out, "…");
          break;
        }
      if ((c == '\n' || c == '\t') && lines)
        ;
      else if (c == '\n' || c == '\t' || c == '\r')
        c = ' ';
      else if (type == G_UNICODE_CONTROL || type == G_UNICODE_LINE_SEPARATOR
               || type == G_UNICODE_PARAGRAPH_SEPARATOR
               || (type == G_UNICODE_FORMAT && c != 0x200C && c != 0x200D))
        {
          c = 0xFFFD;
          if (hidden)
            *hidden = TRUE;
        }
      g_string_append_unichar (out, c);
      n++;
    }
  return g_string_free (out, FALSE);
}

static char *
clean (const char *text, glong max)
{
  return clean_text (text, max, FALSE, NULL);
}

/* VibeOS's own namespace: vibeos.* is the system's (devd packages none), top.vibeos.* is for VibeOS and its verified
 * publishers (architecture.md §2) */
static gboolean
vibeos_namespace (const char *id)
{
  return !g_ascii_strncasecmp (id, "vibeos.", 7) || !g_ascii_strncasecmp (id, "top.vibeos.", 11);
}

/* the project the model named: an app id, or NULL with what to tell it */
static const char *
project_arg (JsonObject *args, GError **error)
{
  const char *id = tool_arg_string (args, "project");

  if (!id)
    {
      tool_error (error, "Which project is missing: dev_list_projects gives their ids.");
      return NULL;
    }
  if (!vd_app_id_is_valid (id))
    {
      g_autofree char *shown = clean (id, 64);

      tool_error (error, "\"%s\" is not a project's app id: use one dev_list_projects gives.", shown);
      return NULL;
    }
  return id;
}

/* ---------------- devd ---------------- */

static gboolean
devd_absent (GError *e)
{
  return g_error_matches (e, G_DBUS_ERROR, G_DBUS_ERROR_SERVICE_UNKNOWN)
         || g_error_matches (e, G_DBUS_ERROR, G_DBUS_ERROR_NAME_HAS_NO_OWNER)
         || g_error_matches (e, G_DBUS_ERROR, G_DBUS_ERROR_SPAWN_SERVICE_NOT_FOUND)
         || g_error_matches (e, G_DBUS_ERROR, G_DBUS_ERROR_SPAWN_EXEC_FAILED);
}

/* devd's errors that Vibe answers with a card (devd_call () keeps them apart): the agent is to be installed first, or
 * signed in to */
#define DEVD_NOT_INSTALLED      G_IO_ERROR_NOT_INITIALIZED
#define DEVD_NOT_SIGNED_IN      G_IO_ERROR_NOT_CONNECTED

/* devd's answer, or NULL with its own sentence (its D-Bus error name taken off). `card`: the sentence is for the card
 * (translated where it is Vibe's), else for the model. `on`: the connection to call on (an agent's sign-in, which
 * devd answers on the connection that started it alone), NULL for the session bus as it is now */
static GVariant *
devd_call_on (GDBusConnection *on, const char *interface, const char *method, GVariant *parameters, const char *reply,
              gboolean card, GCancellable *cancellable, GError **error)
{
  g_autoptr (GDBusConnection) bus = on ? g_object_ref (on) : g_bus_get_sync (G_BUS_TYPE_SESSION, cancellable, error);
  g_autoptr (GError) e = NULL;
  GVariant *result;

  if (!bus)
    {
      if (parameters)
        g_variant_unref (g_variant_ref_sink (parameters));
      return NULL;
    }
  result = g_dbus_connection_call_sync (bus, DEVD_NAME, DEVD_PATH, interface, method, parameters,
                                        reply ? G_VARIANT_TYPE (reply) : NULL, G_DBUS_CALL_FLAGS_NONE,
                                        DEVD_TIMEOUT_MS, cancellable, &e);
  if (result)
    return result;
  if (devd_absent (e))
    g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                         card ? _("The developer tools cannot be reached")
                              : "The developer tools (vibeos-devd) cannot be reached: say so.");
  /* a devd from before the coding agents' sessions (A13c) */
  else if (g_error_matches (e, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD)
           || g_error_matches (e, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_INTERFACE))
    g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                         card ? _("The developer tools here cannot do this yet")
                              : "The developer tools here (vibeos-devd) cannot do this yet: say so.");
  else
    {
      g_autofree char *said = NULL, *name = g_dbus_error_get_remote_error (e);

      g_dbus_error_strip_remote_error (e);
      said = clean (e->message, TEXT_MAX);
      /* the agent to install, or to sign in to, first: the cards for those answer it */
      g_set_error_literal (error, G_IO_ERROR, !g_strcmp0 (name, "vibeos.Devd1.Error.NotInstalled") ? DEVD_NOT_INSTALLED
                                              : !g_strcmp0 (name, "vibeos.Devd1.Error.NotSignedIn") ? DEVD_NOT_SIGNED_IN
                                              : G_IO_ERROR_FAILED, said);
    }
  return NULL;
}

static GVariant *
devd_call (const char *interface, const char *method, GVariant *parameters, const char *reply, gboolean card,
           GCancellable *cancellable, GError **error)
{
  return devd_call_on (NULL, interface, method, parameters, reply, card, cancellable, error);
}

static GVariant *
devd (ToolRun *run, const char *interface, const char *method, GVariant *parameters, const char *reply,
      GError **error)
{
  return devd_call (interface, method, parameters, reply, FALSE, tool_run_cancellable (run), error);
}

/* the a{sv} of a reply ("(a{sv})") */
static GVariant *
devd_dict (ToolRun *run, const char *interface, const char *method, GVariant *parameters, GError **error)
{
  g_autoptr (GVariant) reply = devd (run, interface, method, parameters, "(a{sv})", error);

  return reply ? g_variant_get_child_value (reply, 0) : NULL;
}

static const char *
dict_string (GVariant *dict, const char *key)
{
  const char *s = NULL;

  return dict && g_variant_lookup (dict, key, "&s", &s) ? s : "";
}

static gboolean
dict_bool (GVariant *dict, const char *key)
{
  gboolean b = FALSE;

  return dict && g_variant_lookup (dict, key, "b", &b) && b;
}

/* (owned array, its strings the dict's) */
static const char **
dict_strv (GVariant *dict, const char *key)
{
  const char **v = NULL;

  if (!dict || !g_variant_lookup (dict, key, "^a&s", &v))
    v = g_new0 (const char *, 1);
  return v;
}

/* ---------------- what the card shows of a project ---------------- */

/* the sandbox's permissions, in its order, as Settings names them (apps/settings/src/ns-perms.c) */
static const struct {
  const char *name;
  const char *title;
} PERMISSIONS[] = {
  { "network", N_("Network") },
  { "location", N_("Location") },
  { "camera", N_("Camera") },
  { "microphone", N_("Microphone") },
  { "contacts", N_("Contacts") },
  { "calendar", N_("Calendar") },
  { "phone", N_("Phone") },
  { "sms", N_("SMS") },
  { "files", N_("Files and media") },
  { "background", N_("Run in the background") },
  { "wifi", N_("Wi-Fi status") },
  { "wifi-scan", N_("Nearby Wi-Fi networks") },
  { "bluetooth", N_("Bluetooth status") },
  { "modem", N_("Mobile network status") },
  { "usb", N_("USB devices") },
};

/* "Network, Camera", in the sandbox's order, then what is not one of its permissions, quoted; "None". *all: it asks
 * for every one */
static char *
permissions_text (const char *const *declared, gboolean *all)
{
  g_autoptr (GPtrArray) shown = g_ptr_array_new_with_free_func (g_free);
  guint known = 0;

  for (guint i = 0; i < G_N_ELEMENTS (PERMISSIONS); i++)
    if (g_strv_contains (declared, PERMISSIONS[i].name))
      {
        g_ptr_array_add (shown, g_strdup (_(PERMISSIONS[i].title)));
        known++;
      }
  for (guint i = 0; declared[i]; i++)
    {
      gboolean ours = FALSE;

      for (guint j = 0; j < G_N_ELEMENTS (PERMISSIONS) && !ours; j++)
        ours = !strcmp (declared[i], PERMISSIONS[j].name);
      if (!ours)
        {
          g_autofree char *name = clean (declared[i], 32);
          g_ptr_array_add (shown, g_strdup_printf ("“%s”", name));
        }
    }
  *all = known == G_N_ELEMENTS (PERMISSIONS);
  if (!shown->len)
    return g_strdup (_("None"));
  g_ptr_array_add (shown, NULL);
  return g_strjoinv (", ", (char **) shown->pdata);
}

/* a project as devd's GetProject describes it */
typedef struct {
  char *id;                     /* the directory's: what devd acts on */
  char *name;                   /* cleaned; the id when it has none */
  char *version;
  gboolean hidden;              /* its name had characters shown as U+FFFD */
  gboolean built, valid;
  GVariant *dict;
} Project;

static void
project_free (Project *p)
{
  g_free (p->id);
  g_free (p->name);
  g_free (p->version);
  if (p->dict)
    g_variant_unref (p->dict);
  g_free (p);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC (Project, project_free)

static Project *
project_get (ToolRun *run, const char *id, GError **error)
{
  GVariant *dict = devd_dict (run, DEVD_PROJECTS, "GetProject", g_variant_new ("(s)", id), error);
  Project *p;
  const char *name;

  if (!dict)
    return NULL;
  p = g_new0 (Project, 1);
  p->dict = dict;
  p->id = g_strdup (id);
  name = dict_string (dict, "name");
  p->name = *name ? clean_text (name, APP_NAME_MAX, FALSE, &p->hidden) : g_strdup (id);
  p->version = clean (dict_string (dict, "version"), 64);
  p->built = dict_bool (dict, "built");
  p->valid = dict_bool (dict, "valid");
  return p;
}

/* "Name (top.example.notes)", for the model and the action log */
static char *
project_named (Project *p)
{
  return g_strdup_printf ("%s (%s)", p->name, p->id);
}

/* the rows every project card has: the app, its id and version; what is odd about it (its id in VibeOS's own
 * namespace, characters hidden in its name) */
static void
card_project (DictateAction *action, Project *p)
{
  dictate_action_add_field (action, _("App"), p->name);
  dictate_action_add_field (action, _("App id"), p->id);
  if (*p->version)
    dictate_action_add_field (action, _("Version"), p->version);
}

static void
card_notes (DictateAction *action, Project *p, gboolean every_permission)
{
  if (vibeos_namespace (p->id))
    dictate_action_add_field (action, _("Note"), _("Its id is in VibeOS's own namespace"));
  if (p->hidden)
    dictate_action_add_field (action, _("Note"), _("Its name has hidden characters, shown as �"));
  if (every_permission)
    dictate_action_add_field (action, _("Note"), _("It asks for every permission"));
}

/* the first problems, a line each, and how many more */
static char *
problems_text (const char *const *problems)
{
  GString *out = g_string_new (NULL);
  guint n = g_strv_length ((char **) problems);

  for (guint i = 0; i < n && i < PROBLEMS_SHOWN; i++)
    {
      g_autofree char *line = clean (problems[i], 120);
      g_string_append_printf (out, "%s%s", i ? "\n" : "", line);
    }
  if (n > PROBLEMS_SHOWN)
    g_string_append_printf (out, "\n+%u", n - PROBLEMS_SHOWN);
  return g_string_free (out, FALSE);
}

static void
card_problems (DictateAction *action, Project *p)
{
  g_autofree const char **problems = dict_strv (p->dict, "problems");

  if (problems[0])
    {
      g_autofree char *text = problems_text (problems);
      dictate_action_add_field (action, _("Problems"), text);
    }
}

/* how its code runs here (devd's "sandbox": "on", "off" or "missing"); `run`: a preview, with its permissions */
static const char *
sandbox_text (const char *state, gboolean preview)
{
  if (!g_strcmp0 (state, "on"))
    return preview ? _("On: it gets only the permissions above")
                   : _("On: it sees only its own project, and compiles offline");
  if (!g_strcmp0 (state, "off"))
    return _("Off: it runs with all your rights");
  return _("Missing: the developer tools will refuse it");
}

/* for the model: the problems, at most PROBLEMS_MAX, and what is odd */
static void
add_problems (JsonBuilder *b, const char *const *problems)
{
  json_builder_set_member_name (b, "problems");
  json_builder_begin_array (b);
  for (guint i = 0; problems[i] && i < PROBLEMS_MAX; i++)
    {
      g_autofree char *line = clean (problems[i], TEXT_MAX);
      json_builder_add_string_value (b, line);
    }
  json_builder_end_array (b);
}

static void
add_strings (JsonBuilder *b, const char *name, const char *const *list, guint max)
{
  json_builder_set_member_name (b, name);
  json_builder_begin_array (b);
  for (guint i = 0; list[i] && i < max; i++)
    {
      g_autofree char *s = clean (list[i], 32);
      json_builder_add_string_value (b, s);
    }
  json_builder_end_array (b);
}

static void
add_notes (JsonBuilder *b, Project *p, gboolean every_permission)
{
  json_builder_set_member_name (b, "notes");
  json_builder_begin_array (b);
  if (vibeos_namespace (p->id))
    json_builder_add_string_value (b, "Its id is in VibeOS's own namespace (vibeos.* or top.vibeos.*).");
  if (p->hidden)
    json_builder_add_string_value (b, "Its name has hidden characters (controls or bidi overrides), shown as "
                                      "U+FFFD.");
  if (every_permission)
    json_builder_add_string_value (b, "It asks for every permission.");
  json_builder_end_array (b);
}

/* what the model is told of a card: what it shows, and that nothing happens before the tap */
static void
card_status (JsonBuilder *b, const char *what, const char *button, const char *then)
{
  g_autofree char *shown = g_strdup_printf ("A card on the screen with %s and a %s button.", what, button);
  g_autofree char *status = g_strdup_printf ("Not done yet: only when the user taps %s (saying it does not do it). "
                                             "Say in one short sentence what it will do, and to tap %s.%s%s",
                                             button, button, then ? " " : "", then ? then : "");

  add_string (b, "shown", shown);
  add_string (b, "status", status);
}

/* ---------------- what a card does, on its tap ---------------- */

/* the card's sentence for what devd said */
static gboolean
devd_do (const char *interface, const char *method, GVariant *parameters, const char *reply, GError **error)
{
  g_autoptr (GVariant) result = devd_call (interface, method, parameters, reply, TRUE, NULL, error);

  return result != NULL;
}

/* `text`: the template, the name, the icon's glyph and its colour, each on a line of its own */
static gboolean
do_create (const char *id, const char *text, GError **error)
{
  g_auto (GStrv) parts = g_strsplit (text, "\n", 4);

  if (!devd_do (DEVD_PROJECTS, "CreateProject", g_variant_new ("(sss)", parts[0], id, parts[1] ? parts[1] : id),
                "(s)", error))
    return FALSE;
  /* its icon, the glyph and colour the card showed (a template with none has no icon file: nothing to set) */
  if (parts[1] && parts[2] && parts[3])
    {
      g_autoptr (GError) local = NULL;

      if (!devd_do (DEVD_PROJECTS, "SetIcon", g_variant_new ("(sss)", id, parts[2], parts[3]), "()", &local))
        g_debug ("the icon of %s: %s", id, local->message);
    }
  return TRUE;
}

static gboolean
do_build (const char *id, const char *unused, GError **error)
{
  return devd_do (DEVD_BUILDS, "StartBuild", g_variant_new ("(s)", id), "(u)", error);
}

static gboolean
do_run (const char *id, const char *unused, GError **error)
{
  /* no tap of the user's started this: no activation token to give its window */
  return devd_do (DEVD_RUNTIME, "Launch", g_variant_new ("(ss)", id, ""), "(u)", error);
}

static gboolean
do_package (const char *id, const char *unused, GError **error)
{
  return devd_do (DEVD_PACKAGES, "CreatePackage", g_variant_new ("(s)", id), "(u)", error);
}

/* App Installer's own flow: devd checks the package once more and hands it to vibeos.Installer1.InstallFile, which
 * shows it and asks for the password (polkit); devd follows it as an "install" job */
static gboolean
do_install (const char *id, const char *unused, GError **error)
{
  return devd_do (DEVD_PACKAGES, "InstallPackage", g_variant_new ("(s)", id), "(u)", error);
}

/* ---------------- the coding agents ---------------- */

/* devd's profiles (aa{sv}), or NULL with what to tell the model */
static GVariant *
profiles_get (ToolRun *run, GError **error)
{
  g_autoptr (GVariant) reply = devd (run, DEVD_SESSIONS, "ListProfiles", NULL, "(aa{sv})", error);

  return reply ? g_variant_get_child_value (reply, 0) : NULL;
}

/* the coding agent the user chose in Vibe's settings (Coding agent); "" or NULL for none */
static char *
preferred_agent (void)
{
  GSettingsSchemaSource *source = g_settings_schema_source_get_default ();
  g_autoptr (GSettingsSchema) schema = source ? g_settings_schema_source_lookup (source, "vibeos.Dictate", TRUE)
                                              : NULL;
  g_autoptr (GSettings) settings = NULL;

  if (!schema || !g_settings_schema_has_key (schema, "dev-agent"))
    return NULL;
  settings = g_settings_new ("vibeos.Dictate");
  return g_settings_get_string (settings, "dev-agent");
}

/* the profile `id`, or NULL */
static GVariant *
profile_find (GVariant *profiles, const char *id)
{
  for (gsize i = 0; i < g_variant_n_children (profiles); i++)
    {
      GVariant *profile = g_variant_get_child_value (profiles, i);

      if (!g_strcmp0 (dict_string (profile, "id"), id))
        return profile;
      g_variant_unref (profile);
    }
  return NULL;
}

/* "Claude Code (claude-code), Codex (codex)": the installed ones, or every one */
static char *
profiles_named (GVariant *profiles, gboolean installed_only)
{
  g_autoptr (GPtrArray) names = g_ptr_array_new_with_free_func (g_free);

  for (gsize i = 0; i < g_variant_n_children (profiles) && names->len < AGENTS_MAX; i++)
    {
      g_autoptr (GVariant) profile = g_variant_get_child_value (profiles, i);
      g_autofree char *name = clean (dict_string (profile, "name"), 40);

      if (!installed_only || dict_bool (profile, "installed"))
        g_ptr_array_add (names, g_strdup_printf ("%s (%s)", name, dict_string (profile, "id")));
    }
  g_ptr_array_add (names, NULL);
  return g_strjoinv (", ", (char **) names->pdata);
}

static char *agents_needed (GVariant *profiles);

/* the agents, for dev_list_projects: nothing when this devd has none */
static void
add_agents (JsonBuilder *b, ToolRun *run)
{
  g_autoptr (GVariant) profiles = profiles_get (run, NULL);
  g_autofree char *needed = NULL, *preferred = preferred_agent ();

  if (!profiles)
    return;
  json_builder_set_member_name (b, "agents");
  json_builder_begin_array (b);
  for (gsize i = 0; i < g_variant_n_children (profiles) && i < AGENTS_MAX; i++)
    {
      g_autoptr (GVariant) profile = g_variant_get_child_value (profiles, i);
      g_autofree char *name = clean (dict_string (profile, "name"), 40);
      g_autofree char *provider = clean (dict_string (profile, "provider"), 40);

      gboolean signed_in;

      json_builder_begin_object (b);
      add_string (b, "agent", dict_string (profile, "id"));
      add_string (b, "name", name);
      add_string (b, "provider", provider);
      add_bool (b, "installed", dict_bool (profile, "installed"));
      if (!g_strcmp0 (preferred, dict_string (profile, "id")))
        add_bool (b, "users_choice", TRUE);
      /* (a devd that signs in to none does not say) */
      if (g_variant_lookup (profile, "signed-in", "b", &signed_in))
        add_bool (b, "signed_in", signed_in);
      json_builder_end_object (b);
    }
  json_builder_end_array (b);
  if ((needed = agents_needed (profiles)))
    add_string (b, "agents_note", needed);
}

/* ---------------- reading ---------------- */

JsonNode *
tool_dev_list_projects (JsonObject *args, ToolRun *run, GError **error)
{
  g_autoptr (GVariant) projects = devd (run, DEVD_PROJECTS, "ListProjects", NULL, "(a(ssss))", error);
  g_autoptr (GVariant) templates = projects ? devd (run, DEVD_PROJECTS, "ListTemplates", NULL, "(as)", error) : NULL;
  g_autoptr (JsonBuilder) b = json_builder_new ();
  g_autofree const char **names = NULL;
  GVariantIter *it;
  const char *id, *name, *version, *path;
  guint n = 0;

  if (!templates)
    return NULL;
  json_builder_begin_object (b);
  json_builder_set_member_name (b, "projects");
  json_builder_begin_array (b);
  g_variant_get (projects, "(a(ssss))", &it);
  /* (never the directory: the model needs the id, and the path names the user) */
  while (g_variant_iter_next (it, "(&s&s&s&s)", &id, &name, &version, &path))
    if (n++ < PROJECTS_MAX)
      {
        g_autofree char *shown_id = clean (id, 120);
        g_autofree char *shown_name = clean (*name ? name : id, APP_NAME_MAX);
        g_autofree char *shown_version = clean (version, 64);

        json_builder_begin_object (b);
        add_string (b, "project", shown_id);
        add_string (b, "name", shown_name);
        add_string (b, "version", shown_version);
        json_builder_end_object (b);
      }
  g_variant_iter_free (it);
  json_builder_end_array (b);
  add_int (b, "count", n);
  g_variant_get (templates, "(^a&s)", &names);
  add_strings (b, "templates", names, 20);
  add_agents (b, run);
  if (!n)
    add_string (b, "note", "There are no app projects yet: dev_propose_create prepares one.");
  return finish (b);
}

/* the project's jobs, the newest first (devd's ListJobs: id, kind, state, exit status) */
static GVariant *
jobs_of (ToolRun *run, const char *id, GError **error)
{
  g_autoptr (GVariant) reply = devd (run, DEVD_BUILDS, "ListJobs", g_variant_new ("(s)", id), "(a(ussi))", error);

  return reply ? g_variant_get_child_value (reply, 0) : NULL;
}

JsonNode *
tool_dev_project_info (JsonObject *args, ToolRun *run, GError **error)
{
  const char *id = project_arg (args, error);
  g_autoptr (Project) p = id ? project_get (run, id, error) : NULL;
  g_autoptr (GVariant) jobs = NULL, package = NULL;
  g_autoptr (JsonBuilder) b = json_builder_new ();
  g_autofree const char **permissions = NULL, **problems = NULL;
  g_autofree char *summary = NULL;
  gboolean all = FALSE;

  if (!p)
    return NULL;
  permissions = dict_strv (p->dict, "permissions");
  problems = dict_strv (p->dict, "problems");
  summary = clean (dict_string (p->dict, "summary"), 120);
  g_free (permissions_text (permissions, &all));
  json_builder_begin_object (b);
  add_string (b, "project", p->id);
  add_string (b, "name", p->name);
  add_string (b, "version", p->version);
  add_string (b, "summary", summary);
  add_bool (b, "built", p->built);
  add_bool (b, "valid", p->valid);
  add_problems (b, problems);
  add_strings (b, "permissions", permissions, 16);
  add_string (b, "sandbox", dict_string (p->dict, "sandbox"));
  add_string (b, "resource_limits", dict_string (p->dict, "caps"));
  add_notes (b, p, all);
  if ((jobs = jobs_of (run, id, NULL)))
    {
      GVariantIter it;
      const char *kind, *state;
      guint job, n = 0;
      gint exit_status;

      json_builder_set_member_name (b, "jobs");
      json_builder_begin_array (b);
      g_variant_iter_init (&it, jobs);
      while (n++ < JOBS_MAX && g_variant_iter_next (&it, "(u&s&si)", &job, &kind, &state, &exit_status))
        {
          json_builder_begin_object (b);
          add_int (b, "job", job);
          add_string (b, "kind", kind);
          add_string (b, "state", state);
          json_builder_end_object (b);
        }
      json_builder_end_array (b);
    }
  /* its package, once one was made */
  if ((package = devd_dict (run, DEVD_PACKAGES, "GetPackage", g_variant_new ("(s)", id), NULL))
      && *dict_string (package, "file"))
    {
      g_autofree const char **package_problems = dict_strv (package, "problems");
      g_autofree char *version = clean (dict_string (package, "version"), 64);

      json_builder_set_member_name (b, "package");
      json_builder_begin_object (b);
      add_string (b, "name", dict_string (package, "package"));
      add_string (b, "version", version);
      add_bool (b, "can_be_installed", dict_bool (package, "valid"));
      add_problems (b, package_problems);
      json_builder_end_object (b);
    }
  return finish (b);
}

static gboolean
job_finished (const char *state)
{
  return !g_strcmp0 (state, "succeeded") || !g_strcmp0 (state, "failed") || !g_strcmp0 (state, "cancelled");
}

/* the job the model means: `job` when it gave one (it must be the project's), else the project's newest (of `kind`
 * when it gave one); 0 with *none when it has none */
static guint
which_job (JsonObject *args, ToolRun *run, const char *id, gboolean *none, GError **error)
{
  gint64 job = tool_arg_int (args, "job", 0);
  const char *kind = tool_arg_string (args, "kind");
  g_autoptr (GVariant) jobs = jobs_of (run, id, error);
  GVariantIter it;
  const char *k, *state;
  guint j;
  gint exit_status;

  *none = FALSE;
  if (!jobs)
    return 0;
  g_variant_iter_init (&it, jobs);
  while (g_variant_iter_next (&it, "(u&s&si)", &j, &k, &state, &exit_status))
    if (job > 0 ? j == job : !kind || !strcmp (k, kind))
      return j;
  if (job > 0)
    {
      tool_error (error, "There is no job %" G_GINT64_FORMAT " of %s: dev_project_info lists its jobs.", job, id);
      return 0;
    }
  *none = TRUE;
  return 0;
}

/* up to `max` bytes of the job's log from *offset, as text (clean_text's, its lines kept) cut on a character's
 * boundary at its end, and with `align` at its start too (*offset then moves past what was skipped); *next is where
 * the next read starts */
static char *
read_output (ToolRun *run, const char *interface, const char *method, guint job, guint64 *offset, gboolean align,
             gsize max, guint64 *next, GError **error)
{
  g_autoptr (GByteArray) data = g_byte_array_new ();
  guint64 at = *offset;
  gsize keep, skip = 0;

  while (data->len < max)
    {
      g_autoptr (GVariant) reply = devd (run, interface, method, g_variant_new ("(ut)", job, at), "(ayt)", error);
      g_autoptr (GVariant) bytes = NULL;
      const guint8 *p;
      gsize n;
      guint64 after;

      if (!reply)
        return NULL;
      g_variant_get (reply, "(@ayt)", &bytes, &after);
      p = g_variant_get_fixed_array (bytes, &n, 1);
      if (n == 0 || after <= at)
        break;
      g_byte_array_append (data, p, MIN (n, max - data->len));
      at = after;
    }
  keep = data->len;
  /* a character the read cut in two is left for the next */
  if (keep > 0)
    {
      gsize start = keep;

      while (start > 0 && keep - start < 4 && (data->data[start - 1] & 0xC0) == 0x80)
        start--;
      if (start > 0)
        {
          guint8 lead = data->data[start - 1];
          gsize need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;

          if (lead >= 0xC0 && keep - (start - 1) < need)
            keep = start - 1;
        }
    }
  while (align && skip < keep && skip < 3 && (data->data[skip] & 0xC0) == 0x80)
    skip++;
  *next = *offset + keep;
  *offset += skip;
  {
    g_autofree char *text = g_strndup ((const char *) data->data + skip, keep - skip);
    return clean_text (text, G_MAXLONG, TRUE, NULL);
  }
}

/* a job's log (a session's too: it is a job) */
static char *
read_log (ToolRun *run, guint job, guint64 *offset, gboolean align, gsize max, guint64 *next, GError **error)
{
  return read_output (run, DEVD_BUILDS, "GetJobLog", job, offset, align, max, next, error);
}

static void
add_when (JsonBuilder *b, const char *name, gint64 seconds)
{
  if (seconds > 0)
    {
      g_autofree char *when = tool_when (seconds * 1000, TRUE);
      add_string (b, name, when);
    }
}

JsonNode *
tool_dev_job_status (JsonObject *args, ToolRun *run, GError **error)
{
  const char *id = project_arg (args, error);
  g_autoptr (JsonBuilder) b = json_builder_new ();
  g_autoptr (GVariant) dict = NULL;
  gboolean none = FALSE;
  guint job = id ? which_job (args, run, id, &none, error) : 0;
  const char *state, *kind;
  gint32 exit_status = -1;
  gint64 started = 0, finished = 0;
  guint64 size = 0;

  if (!job && !none)
    return NULL;
  if (job && !(dict = devd_dict (run, DEVD_BUILDS, "GetJob", g_variant_new ("(u)", job), error)))
    return NULL;
  json_builder_begin_object (b);
  add_string (b, "project", id);
  if (none)
    {
      add_string (b, "jobs", "none");
      add_string (b, "note", "It has not been built, run, packaged or installed yet.");
      return finish (b);
    }
  state = dict_string (dict, "state");
  kind = dict_string (dict, "kind");
  g_variant_lookup (dict, "exit-status", "i", &exit_status);
  g_variant_lookup (dict, "started", "x", &started);
  g_variant_lookup (dict, "finished", "x", &finished);
  g_variant_lookup (dict, "log-size", "t", &size);
  add_int (b, "job", job);
  add_string (b, "kind", kind);
  add_string (b, "state", state);
  add_bool (b, "done", job_finished (state));
  if (job_finished (state))
    add_int (b, "exit_status", exit_status);
  add_when (b, "started", started);
  add_when (b, "finished", finished);
  add_int (b, "log_size", (gint64) size);
  /* why it failed is at the end of its log */
  if (!strcmp (state, "failed"))
    {
      guint64 from = size > LOG_TAIL ? size - LOG_TAIL : 0, next = 0;
      g_autofree char *tail = read_log (run, job, &from, TRUE, LOG_TAIL, &next, NULL);

      if (tail)
        add_string (b, "log_tail", tail);
    }
  return finish (b);
}

JsonNode *
tool_dev_job_log (JsonObject *args, ToolRun *run, GError **error)
{
  const char *id = project_arg (args, error);
  g_autoptr (JsonBuilder) b = json_builder_new ();
  g_autoptr (GVariant) dict = NULL;
  gboolean none = FALSE;
  guint job = id ? which_job (args, run, id, &none, error) : 0;
  gsize max = (gsize) CLAMP (tool_arg_int (args, "max_bytes", LOG_DEFAULT), 1, LOG_MAX);
  gint64 from = tool_arg_int (args, "offset", -1);
  gboolean tail = from < 0;
  guint64 size = 0, offset, next = 0;
  g_autofree char *text = NULL;
  const char *state;

  if (!job)
    {
      if (none)
        tool_error (error, "%s has no jobs yet, so no log.", id);
      return NULL;
    }
  if (!(dict = devd_dict (run, DEVD_BUILDS, "GetJob", g_variant_new ("(u)", job), error)))
    return NULL;
  g_variant_lookup (dict, "log-size", "t", &size);
  state = dict_string (dict, "state");
  offset = tail ? (size > max ? size - max : 0) : (guint64) from;
  /* the end of the log starts on a character */
  if (!(text = read_log (run, job, &offset, tail, max, &next, error)))
    return NULL;
  if (next > size)
    size = next;
  json_builder_begin_object (b);
  add_string (b, "project", id);
  add_int (b, "job", job);
  add_string (b, "kind", dict_string (dict, "kind"));
  add_string (b, "state", state);
  add_int (b, "offset", (gint64) offset);
  add_int (b, "next_offset", (gint64) next);
  add_int (b, "log_size", (gint64) size);
  add_bool (b, "more", next < size || !job_finished (state));
  add_string (b, "text", text);
  return finish (b);
}

/* ---------------- proposals ---------------- */

/* a project card's start: the project as devd has it, or NULL with what to tell the model; refused before any card
 * when devd would refuse it anyway (no sandbox) */
static Project *
proposal_project (JsonObject *args, ToolRun *run, GError **error)
{
  const char *id = project_arg (args, error);
  Project *p = id ? project_get (run, id, error) : NULL;

  if (p && !g_strcmp0 (dict_string (p->dict, "sandbox"), "missing"))
    {
      tool_error (error, "The developer sandbox (vibeos-sandbox) is not installed, so the developer tools refuse to "
                         "build or run anything: say so.");
      project_free (p);
      return NULL;
    }
  return p;
}

/* the card's model-facing rest: the app, its problems and what is odd about it */
static void
add_project (JsonBuilder *b, Project *p, const char *const *permissions, gboolean all)
{
  g_autofree const char **problems = dict_strv (p->dict, "problems");

  add_string (b, "project", p->id);
  add_string (b, "name", p->name);
  add_string (b, "version", p->version);
  add_problems (b, problems);
  if (permissions)
    add_strings (b, "permissions", permissions, 16);
  add_notes (b, p, all);
}

JsonNode *
tool_dev_propose_create (JsonObject *args, ToolRun *run, GError **error)
{
  const char *name = tool_arg_string (args, "name"), *id = tool_arg_string (args, "app_id");
  const char *template = tool_arg_string (args, "template");
  const char *icon = tool_arg_string (args, "icon"), *color = tool_arg_string (args, "color");
  g_autoptr (GVariant) templates = NULL, projects = NULL, profiles = NULL;
  g_autoptr (JsonBuilder) b = json_builder_new ();
  g_autoptr (DictateAction) action = NULL;
  g_autofree const char **names = NULL;
  g_autofree char *derived = NULL, *text = NULL, *about = NULL, *what = NULL, *created = NULL, *needed = NULL;
  g_autofree char *then = NULL, *after = NULL, *icon_color = NULL, *icon_shown = NULL;
  const char *glyph = NULL;

  if (!name)
    {
      tool_error (error, "The app's name is missing: ask the user what to call it.");
      return NULL;
    }
  /* the manifest's rule for app.name, the one devd's CreateProject checks: 1 to 64 characters, none that hides or
   * reorders text (a zero-width non-joiner or joiner only between two characters that show: a Persian word, an emoji
   * sequence), no quotes, backslashes or < > & */
  if (!vd_app_name_is_valid (name))
    {
      g_autofree char *shown = clean (name, APP_NAME_MAX);

      tool_error (error, "\"%s\" cannot be an app's name: at most 64 characters, none of them hidden, without quotes, "
                         "backslashes, < > or &. Ask the user for another.", shown);
      return NULL;
    }
  if (!id)
    {
      /* top.example. and the name's letters and digits in lower case: top.example.notes */
      GString *last = g_string_new (NULL);

      for (const char *p = name; *p; p++)
        if (g_ascii_isalnum (*p))
          g_string_append_c (last, g_ascii_tolower (*p));
        else if ((*p == ' ' || *p == '-' || *p == '_') && last->len && last->str[last->len - 1] != '_')
          g_string_append_c (last, '_');
      while (last->len && last->str[last->len - 1] == '_')
        g_string_truncate (last, last->len - 1);
      if (!last->len || g_ascii_isdigit (last->str[0]))
        g_string_prepend (last, "app_");
      derived = g_strdup_printf ("top.example.%s", last->str);
      g_string_free (last, TRUE);
      id = derived;
    }
  if (!vd_app_id_is_valid (id))
    {
      g_autofree char *bad = clean (id, 64);

      tool_error (error, "\"%s\" is not an app id: reverse DNS of letters, digits and underscores, as "
                         "top.example.notes.", bad);
      return NULL;
    }
  if (vibeos_namespace (id))
    {
      tool_error (error, "%s is in VibeOS's own namespace: choose another id, as top.example.notes.", id);
      return NULL;
    }
  if (!template)
    template = TEMPLATE;
  if (!(templates = devd (run, DEVD_PROJECTS, "ListTemplates", NULL, "(as)", error))
      || !(projects = devd (run, DEVD_PROJECTS, "ListProjects", NULL, "(a(ssss))", error)))
    return NULL;
  g_variant_get (templates, "(^a&s)", &names);
  if (!g_strv_contains (names, template))
    {
      g_autofree char *bad = clean (template, 40);

      tool_error (error, "There is no template \"%s\": dev_list_projects lists them.", bad);
      return NULL;
    }
  {
    GVariantIter *it;
    const char *pid, *pname, *pversion, *ppath;
    gboolean taken = FALSE;

    g_variant_get (projects, "(a(ssss))", &it);
    while (!taken && g_variant_iter_next (it, "(&s&s&s&s)", &pid, &pname, &pversion, &ppath))
      taken = !strcmp (pid, id);
    g_variant_iter_free (it);
    if (taken)
      {
        tool_error (error, "There is already a project %s: use it (dev_project_info), or ask the user for another "
                           "name.", id);
        return NULL;
      }
  }
  /* the app's icon: a Font Awesome glyph in white on a colour; what the model chose, else the one its name asks for
   * (a tip calculator: the calculator) and the colour its id gives (the same devd makes itself) */
  if (icon && !vd_icon_find (icon))
    {
      g_autofree char *names = vd_icon_names (), *shown_icon = clean (icon, 40);
      g_auto (GStrv) all = g_strsplit (names, "\n", -1);
      g_autofree char *list = g_strjoinv (", ", all);

      tool_error (error, "There is no icon \"%s\". The icons are: %s. Leave icon out to get one that fits the name.",
                  shown_icon, list);
      return NULL;
    }
  if (color && !(icon_color = vd_icon_color_parse (color)))
    {
      g_autofree char *shown_color = clean (color, 20);

      tool_error (error, "\"%s\" is not a colour: use #rrggbb, or red, orange, green, blue, purple, teal, brown, "
                         "gray... Leave color out to get one.", shown_color);
      return NULL;
    }
  {
    const char *default_glyph;
    g_autofree char *default_color = NULL;

    vd_icon_default (name, id, &default_glyph, &default_color);
    glyph = icon ? vd_icon_find (icon)->name : default_glyph;
    if (!icon_color)
      icon_color = g_steal_pointer (&default_color);
  }
  icon_shown = g_strdup_printf ("%s, %s", glyph, icon_color);
  text = g_strdup_printf ("%s\n%s\n%s\n%s", template, name, glyph, icon_color);
  about = g_strdup_printf ("the new app project %s (%s), from the %s template", name, id, template);
  /* TRANSLATORS: on a card, once an app project has been made; %s is its app id: top.example.notes */
  created = g_strdup_printf (_("Created %s"), id);
  action = dictate_action_new ("create an app project", _("New app"), NULL, _("Create"), created, about,
                               do_create, id, text);
  dictate_action_set_tap_only (action);
  dictate_action_set_log (action, "dev_propose_create", NULL);
  /* what the model is to do once it is made: its build, or a coding agent's task, and whether an agent is ready for
   * that, as devd has them now */
  profiles = profiles_get (run, NULL);
  needed = agents_needed (profiles);
  then = g_strdup_printf ("Then propose the next card yourself: its build (dev_propose_build), to try the template's "
                          "app as it is, or, for what the user wants the app to do, a coding agent's task "
                          "(dev_propose_session), asking what that is if you do not know.%s%s",
                          needed ? " " : "", needed ? needed : "");
  dictate_action_set_carry_on (action, then);
  dictate_action_add_field (action, _("New app"), name);
  dictate_action_add_field (action, _("App id"), id);
  dictate_action_add_field (action, _("Template"), template);
  /* TRANSLATORS: a card's row: the app's icon, a Font Awesome glyph's name and the colour behind it: calculator, #43a047 */
  dictate_action_add_field (action, _("Icon"), icon_shown);
  tool_run_propose (run, action);
  what = g_strdup_printf ("the new app project %s (%s), from the %s template, with the icon %s on %s", name, id,
                          template, glyph, icon_color);
  json_builder_begin_object (b);
  add_string (b, "project", id);
  add_string (b, "name", name);
  add_string (b, "template", template);
  if (needed)
    after = g_strdup_printf ("You are told once it is made, and go on from there. The app's code is written by a "
                             "coding agent, which needs setting up first: say that too, now. %s", needed);
  card_status (b, what, "Create", after ? after : "You are told once it is made, and go on from there: its build "
                                                  "(dev_propose_build), or a coding agent's task.");
  return finish (b);
}

/* build, run and package: a project's card */
typedef enum { CARD_BUILD, CARD_RUN, CARD_PACKAGE } CardKind;

static JsonNode *
propose_job (JsonObject *args, ToolRun *run, CardKind kind, GError **error)
{
  g_autoptr (Project) p = proposal_project (args, run, error);
  g_autoptr (JsonBuilder) b = json_builder_new ();
  g_autoptr (DictateAction) action = NULL;
  g_autofree const char **permissions = NULL, **problems = NULL;
  g_autofree char *named = NULL, *about = NULL, *what = NULL, *perms = NULL;
  gboolean all = FALSE;
  const char *button = NULL, *then = NULL, *carry = NULL;

  if (!p)
    return NULL;
  named = project_named (p);
  permissions = dict_strv (p->dict, "permissions");
  problems = dict_strv (p->dict, "problems");
  perms = permissions_text (permissions, &all);
  switch (kind)
    {
    case CARD_BUILD:
      about = g_strdup_printf ("the build of %s: it runs on by itself now, dev_job_status says how it went", named);
      action = dictate_action_new ("build an app", _("Build"), NULL, _("Build"), _("Build started"), about, do_build,
                                   p->id, NULL);
      button = "Build";
      then = "It takes a while: dev_job_status says how it went.";
      carry = "The build runs on by itself and takes a while: say so, and that you can say how it went "
              "(dev_job_status) when asked.";
      break;
    case CARD_RUN:
      if (!p->built)
        {
          tool_error (error, "%s is not built yet: prepare its build first (dev_propose_build).", named);
          return NULL;
        }
      about = g_strdup_printf ("running %s as a preview", named);
      action = dictate_action_new ("run an app", _("Run"), NULL, _("Run"), _("Started"), about, do_run, p->id, NULL);
      button = "Run";
      carry = "Then ask what the user would like changed in it: a change is a coding agent's task "
              "(dev_propose_session).";
      break;
    case CARD_PACKAGE:
      /* devd packages only a valid project, and none of VibeOS's own */
      if (!p->valid)
        {
          g_autofree char *list = g_strjoinv ("; ", (char **) problems);
          g_autofree char *said = clean (list, 400);

          tool_error (error, "%s cannot be packaged until its problems are fixed: %s", named, said);
          return NULL;
        }
      if (!g_ascii_strncasecmp (p->id, "vibeos.", 7))
        {
          tool_error (error, "%s is in VibeOS's own namespace, which is never packaged.", named);
          return NULL;
        }
      about = g_strdup_printf ("making the package of %s: it runs on by itself now, dev_job_status says how it went",
                               named);
      action = dictate_action_new ("package an app", _("Make package"), NULL, _("Make package"),
                                   _("Packaging started"), about, do_package, p->id, NULL);
      button = "Make package";
      then = "Nothing is installed: installing it is a card of its own (dev_propose_install).";
      carry = "Packaging runs on by itself: once dev_job_status says it succeeded, installing it is the next card "
              "(dev_propose_install).";
      break;
    }
  dictate_action_set_tap_only (action);
  dictate_action_set_log (action, kind == CARD_BUILD ? "dev_propose_build"
                                  : kind == CARD_RUN ? "dev_propose_run" : "dev_propose_package", NULL);
  dictate_action_set_carry_on (action, carry);
  card_project (action, p);
  /* a preview gets the permissions it declares; a package declares them for the installed app */
  if (kind != CARD_BUILD)
    dictate_action_add_field (action, _("Permissions"), perms);
  dictate_action_add_field (action, _("Sandbox"), sandbox_text (dict_string (p->dict, "sandbox"), kind == CARD_RUN));
  card_problems (action, p);
  card_notes (action, p, kind != CARD_BUILD && all);
  tool_run_propose (run, action);
  what = g_strdup_printf ("%s of %s", kind == CARD_BUILD ? "the build" : kind == CARD_RUN ? "a preview run"
                                      : "making the package", named);
  json_builder_begin_object (b);
  add_project (b, p, kind != CARD_BUILD ? permissions : NULL, all);
  add_string (b, "sandbox", dict_string (p->dict, "sandbox"));
  card_status (b, what, button, then);
  return finish (b);
}

JsonNode *
tool_dev_propose_build (JsonObject *args, ToolRun *run, GError **error)
{
  return propose_job (args, run, CARD_BUILD, error);
}

JsonNode *
tool_dev_propose_run (JsonObject *args, ToolRun *run, GError **error)
{
  return propose_job (args, run, CARD_RUN, error);
}

JsonNode *
tool_dev_propose_package (JsonObject *args, ToolRun *run, GError **error)
{
  return propose_job (args, run, CARD_PACKAGE, error);
}

JsonNode *
tool_dev_propose_install (JsonObject *args, ToolRun *run, GError **error)
{
  g_autoptr (Project) p = proposal_project (args, run, error);
  g_autoptr (GVariant) package = NULL;
  g_autoptr (JsonBuilder) b = json_builder_new ();
  g_autoptr (DictateAction) action = NULL;
  g_autofree const char **permissions = NULL, **problems = NULL;
  g_autofree char *named = NULL, *about = NULL, *what = NULL, *perms = NULL, *file = NULL, *size = NULL;
  g_autofree char *version = NULL, *name = NULL;
  guint64 bytes = 0;
  gboolean all = FALSE;

  if (!p)
    return NULL;
  named = project_named (p);
  if (!(package = devd_dict (run, DEVD_PACKAGES, "GetPackage", g_variant_new ("(s)", p->id), error)))
    return NULL;
  if (!*dict_string (package, "file"))
    {
      tool_error (error, "%s has no package yet: prepare one first (dev_propose_package).", named);
      return NULL;
    }
  problems = dict_strv (package, "problems");
  if (!dict_bool (package, "valid"))
    {
      g_autofree char *list = g_strjoinv ("; ", (char **) problems);
      g_autofree char *said = clean (list, 400);

      tool_error (error, "%s's package cannot be installed (%s): prepare a new one (dev_propose_package).", named,
                  said);
      return NULL;
    }
  /* what the installed app gets: the permissions its package's desktop file declares */
  permissions = dict_strv (package, "permissions");
  perms = permissions_text (permissions, &all);
  g_variant_lookup (package, "size", "t", &bytes);
  size = g_format_size (bytes);
  name = clean (dict_string (package, "package"), 140);
  version = clean (dict_string (package, "version"), 64);
  file = g_strdup_printf ("%s · %s", name, size);
  about = g_strdup_printf ("handing the package of %s to App Installer, which shows it to the user once more and asks "
                           "for their password", named);
  action = dictate_action_new ("install an app", _("Install"), NULL, _("Install"), _("Handed to App Installer"),
                               about, do_install, p->id, NULL);
  dictate_action_set_tap_only (action);
  dictate_action_set_log (action, "dev_propose_install", NULL);
  dictate_action_set_carry_on (action, "App Installer now shows it once more and asks for the password: say so; "
                                       "that is the user's to answer, never yours.");
  dictate_action_add_field (action, _("App"), p->name);
  dictate_action_add_field (action, _("App id"), p->id);
  if (*version)
    dictate_action_add_field (action, _("Version"), version);
  dictate_action_add_field (action, _("Package"), file);
  dictate_action_add_field (action, _("Permissions"), perms);
  dictate_action_add_field (action, _("Next"), _("App Installer asks you once more, with your password"));
  card_notes (action, p, all);
  tool_run_propose (run, action);
  what = g_strdup_printf ("installing the package of %s", named);
  json_builder_begin_object (b);
  add_string (b, "project", p->id);
  add_string (b, "name", p->name);
  add_string (b, "version", version);
  add_string (b, "package", name);
  add_strings (b, "permissions", permissions, 16);
  add_notes (b, p, all);
  card_status (b, what, "Install", "Then App Installer shows it once more and asks for the password: that is theirs "
                                   "to answer, never yours.");
  return finish (b);
}

/* ---------------- a coding agent's session (A13c) ---------------- */

/* a session as GetSession and ListSessions describe it, for the model, with the end of what the agent wrote */
static void
add_session (JsonBuilder *b, ToolRun *run, GVariant *session)
{
  const char *state = dict_string (session, "state"), *stopped_by = dict_string (session, "stopped-by");
  /* "agent" (a task), "install" or "sign-in" */
  const char *kind = dict_string (session, "kind");
  g_autofree char *project = clean (dict_string (session, "project"), 120);
  g_autofree char *name = clean (dict_string (session, "name"), 40);
  g_autofree char *provider = clean (dict_string (session, "provider"), 40);
  g_autofree char *message = clean (dict_string (session, "message"), TEXT_MAX);
  guint32 id = 0;
  gint32 exit_status = -1;
  gint64 started = 0, finished = 0;
  guint64 size = 0;

  g_variant_lookup (session, "id", "u", &id);
  g_variant_lookup (session, "exit-status", "i", &exit_status);
  g_variant_lookup (session, "started", "x", &started);
  g_variant_lookup (session, "finished", "x", &finished);
  g_variant_lookup (session, "output-size", "t", &size);
  add_int (b, "session", id);
  if (*kind)
    add_string (b, "kind", kind);
  add_string (b, "project", project);
  add_string (b, "agent", name);
  add_string (b, "provider", provider);
  add_string (b, "state", state);
  add_bool (b, "done", job_finished (state));
  /* "user", "dev-mode" (Vibe Dev mode was turned off), "timeout" (an hour; a sign-in's, ten minutes), "signed-in",
   * "abandoned" (a sign-in whose caller left) */
  if (*stopped_by)
    add_string (b, "stopped_by", stopped_by);
  if (*message)
    add_string (b, "message", message);
  if (job_finished (state))
    add_int (b, "exit_status", exit_status);
  add_when (b, "started", started);
  add_when (b, "finished", finished);
  add_int (b, "output_size", (gint64) size);
  /* what a sign-in writes (its page, the code typed back) is never the model's */
  if (!strcmp (kind, "sign-in"))
    add_string (b, "output", "not read out: it is the sign-in's");
  /* what it wrote last: what it is doing now, or how it ended */
  else if (size > 0)
    {
      guint64 from = size > LOG_TAIL ? size - LOG_TAIL : 0, next = 0;
      g_autofree char *tail = read_output (run, DEVD_SESSIONS, "ReadOutput", id, &from, TRUE, LOG_TAIL, &next, NULL);

      if (tail)
        add_string (b, "output_tail", tail);
    }
}

JsonNode *
tool_dev_session_status (JsonObject *args, ToolRun *run, GError **error)
{
  const char *project = tool_arg_string (args, "project");
  gint64 id = tool_arg_int (args, "session", 0);
  g_autoptr (GVariant) session = NULL;
  g_autoptr (JsonBuilder) b = json_builder_new ();

  if (project && !project_arg (args, error))
    return NULL;
  if (id > 0)
    {
      if (id > G_MAXUINT32)
        {
          tool_error (error, "There is no session %" G_GINT64_FORMAT ".", id);
          return NULL;
        }
      if (!(session = devd_dict (run, DEVD_SESSIONS, "GetSession", g_variant_new ("(u)", (guint32) id), error)))
        return NULL;
      if (project && strcmp (dict_string (session, "project"), project))
        {
          tool_error (error, "Session %" G_GINT64_FORMAT " is not one of %s's.", id, project);
          return NULL;
        }
    }
  else
    {
      /* the newest, of the project or of any */
      g_autoptr (GVariant) reply = devd (run, DEVD_SESSIONS, "ListSessions", g_variant_new ("(s)", project ? project : ""),
                                         "(aa{sv})", error);
      g_autoptr (GVariant) list = reply ? g_variant_get_child_value (reply, 0) : NULL;

      if (!list)
        return NULL;
      if (!g_variant_n_children (list))
        {
          json_builder_begin_object (b);
          if (project)
            add_string (b, "project", project);
          add_string (b, "sessions", "none");
          add_string (b, "note", "No coding agent has worked on it yet: dev_propose_session prepares one.");
          return finish (b);
        }
      session = g_variant_get_child_value (list, 0);
    }
  json_builder_begin_object (b);
  add_session (b, run, session);
  add_string (b, "more", "dev_job_log, with the session's number as its job, reads more of what it wrote.");
  return finish (b);
}

/* `text`: the agent's profile, "1" to go on with its last conversation or "0", and the task, each on a line of its
 * own (the task may have more). devd does not ask the user: the card's tap is the asking */
/* the agent the model means: `agent` when it named one, else the one installed when there is only one; NULL with
 * what to tell it */
static GVariant *
which_agent (GVariant *profiles, const char *agent, GError **error)
{
  GVariant *found = NULL;
  guint installed = 0;
  g_autofree char *preferred = preferred_agent ();

  /* none named: the one the user chose in Settings */
  if (!agent && preferred && *preferred && (found = profile_find (profiles, preferred)))
    return found;
  if (agent)
    {
      if (!(found = profile_find (profiles, agent)))
        {
          g_autofree char *all = profiles_named (profiles, FALSE);
          g_autofree char *shown = clean (agent, 40);

          tool_error (error, "There is no coding agent \"%s\": the agents are %s.", shown, all);
        }
      return found;
    }
  for (gsize i = 0; i < g_variant_n_children (profiles); i++)
    {
      g_autoptr (GVariant) profile = g_variant_get_child_value (profiles, i);

      if (dict_bool (profile, "installed") && installed++ == 0)
        found = g_variant_ref (profile);
    }
  if (installed == 1)
    return found;
  g_clear_pointer (&found, g_variant_unref);
  if (installed == 0)
    {
      g_autofree char *all = profiles_named (profiles, FALSE);

      tool_error (error, "No coding agent is installed here. Ask the user which one they want (%s): this tool, with "
                         "that agent, offers its install first.", all);
    }
  else
    {
      g_autofree char *mine = profiles_named (profiles, TRUE);

      tool_error (error, "Which coding agent? Ask the user: %s.", mine);
    }
  return NULL;
}

/* ---------------- a coding agent installed and signed in to, through devd ----------------
 *
 * The agents are installed and signed in to only through devd, in the developer sandbox and in the agent's own home:
 * nobody runs one in the Terminal, and none gets the user's files beyond the sandbox's. Vibe proposes each on a card,
 * and only the card's tap starts it: InstallAgent (the vendor's own installer) and SignIn (the agent's own sign-in,
 * on a terminal of devd's). A sign-in is two cards. Its start; then, once the sign-in has written the page to sign in
 * at (GetSession's links) and it is on one of the provider's own domains (the profile's sign-in-domains, checked here
 * again), that page, opened in the browser by the tap: no other address is ever shown or opened. While Vibe waits
 * for the user to sign in there, the card takes the code the page may give to paste back (sign-in-code), and
 * SendInput types it into the sign-in, which is all it goes to: not the model, the log or the screen again (a sign-in
 * that asks for a key and gives no page, OpenCode's, takes it on its first card). A sign-in that has the user enter a
 * code on the page instead (sign-in-shows-code) has it on the card (GetSession's code). What a sign-in writes is never
 * given to the model. A sign-in is its caller's own: devd answers its GetSession and SendInput only on the connection
 * that called SignIn, and stops it when that connection leaves; so the agent keeps the connection it started it on,
 * and makes every call for it there (agent_start ()). Asking an agent that is still to be installed or signed in to
 * offers those cards first, and the task's card after them. */

#define POLL_MS         200
#define INSTALL_WAIT_S  (15 * 60)       /* a download, and its unpacking */
#define PAGE_WAIT_S     90              /* the agent's start, to the page it writes */
#define SIGN_IN_WAIT_S  (10 * 60)       /* the user, signing in on that page (devd stops a sign-in then as well) */
#define URL_MAX         4096
#define CODE_MAX        512
#define SHOWN_CODE_MAX  32
#define DOMAINS_MAX     8

typedef struct {
  char *profile;                /* its id: claude-code */
  char *name, *provider;        /* as cards show them */
  GStrv domains;                /* its sign-in pages' own domains, checked */
  gboolean code;                /* its sign-in page may give a code to paste back */
  gboolean shows_code;          /* its sign-in has the user enter a code on the page */
  guint32 session;              /* the install or the sign-in, once started */
  char *url, *host;             /* the sign-in page found, and its host */
  char *shown;                  /* the code to enter there (shows_code) */
  gboolean foreign;             /* the sign-in gave links to other sites too, which are never opened */
  GDBusConnection *bus;         /* its install's or sign-in's calls go on it, from the start to the agent's end */
  GMutex lock;
  char *typed;                  /* a code the user typed on the card, until it is sent (under lock) */
  DictateAction *then;          /* the card after it all (the task's, for dev_propose_session); NULL for none */
  DictateAction *card;          /* its sign-in's card, whose line says what goes on (not owned: the card owns this) */
} Agent;

/* a code typed in, gone from memory */
static void
wipe (char **text)
{
  if (*text)
    {
      memset (*text, 0, strlen (*text));
      g_clear_pointer (text, g_free);
    }
}

static void
agent_clear (Agent *a)
{
  g_free (a->profile);
  g_free (a->name);
  g_free (a->provider);
  g_strfreev (a->domains);
  g_free (a->url);
  g_free (a->host);
  g_free (a->shown);
  g_clear_object (&a->bus);
  wipe (&a->typed);
  g_mutex_clear (&a->lock);
  if (a->then)
    dictate_action_unref (a->then);
}

static Agent *
agent_ref (Agent *a)
{
  return g_atomic_rc_box_acquire (a);
}

static void
agent_unref (Agent *a)
{
  g_atomic_rc_box_release_full (a, (GDestroyNotify) agent_clear);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC (Agent, agent_unref)

/* a domain as a profile may name one for its sign-in pages: lower-case letters, digits and hyphens in two or more
 * dot-separated labels, the last with a letter (no address by number) */
static gboolean
domain_ok (const char *d)
{
  gsize n = strlen (d);
  const char *last = strrchr (d, '.');
  gboolean letter = FALSE;

  if (n < 3 || n > 253 || !last || d[0] == '.' || d[0] == '-' || d[n - 1] == '.' || d[n - 1] == '-'
      || strstr (d, "..") || strstr (d, ".-") || strstr (d, "-."))
    return FALSE;
  for (const char *p = d; *p; p++)
    if (!g_ascii_islower (*p) && !g_ascii_isdigit (*p) && *p != '-' && *p != '.')
      return FALSE;
  for (const char *p = last + 1; *p; p++)
    letter |= g_ascii_islower (*p);
  return letter;
}

static Agent *
agent_new (GVariant *profile, DictateAction *then)
{
  Agent *a = g_atomic_rc_box_new0 (Agent);
  g_autofree const char **domains = dict_strv (profile, "sign-in-domains");
  GPtrArray *ok = g_ptr_array_new ();

  g_mutex_init (&a->lock);
  a->profile = g_strdup (dict_string (profile, "id"));
  a->name = clean (dict_string (profile, "name"), 40);
  a->provider = clean (dict_string (profile, "provider"), 40);
  for (guint i = 0; domains[i] && ok->len < DOMAINS_MAX; i++)
    if (domain_ok (domains[i]))
      g_ptr_array_add (ok, g_strdup (domains[i]));
  g_ptr_array_add (ok, NULL);
  a->domains = (GStrv) g_ptr_array_free (ok, FALSE);
  g_variant_lookup (profile, "sign-in-code", "b", &a->code);
  g_variant_lookup (profile, "sign-in-shows-code", "b", &a->shows_code);
  a->then = then ? dictate_action_ref (then) : NULL;
  return a;
}

/* whether the agent is still to be signed in to here: one with a sign-in of its own that has not been done (a devd
 * that signs in to none says neither) */
static gboolean
needs_sign_in (GVariant *profile)
{
  gboolean signed_in = TRUE, can = FALSE;

  g_variant_lookup (profile, "signed-in", "b", &signed_in);
  g_variant_lookup (profile, "can-sign-in", "b", &can);
  return !signed_in && can;
}

/* for the model, when no coding agent is ready to write an app's code (installed, and signed in to when it has a
 * sign-in): each one and what it still needs, and what to do about it; NULL when one is ready */
static char *
agents_needed (GVariant *profiles)
{
  g_autoptr (GString) each = g_string_new (NULL);

  /* (a devd with no agents at all: nothing to set up) */
  if (!profiles || !g_variant_n_children (profiles))
    return NULL;
  for (gsize i = 0; i < g_variant_n_children (profiles) && i < AGENTS_MAX; i++)
    {
      g_autoptr (GVariant) profile = g_variant_get_child_value (profiles, i);
      g_autofree char *name = clean (dict_string (profile, "name"), 40);
      g_autofree char *provider = clean (dict_string (profile, "provider"), 40);
      g_autofree char *id = clean (dict_string (profile, "id"), 40);
      gboolean installed = dict_bool (profile, "installed");

      /* one is ready: the model has nothing to set up */
      if (installed && !needs_sign_in (profile))
        return NULL;
      g_autofree char *account = clean (dict_string (profile, "sign-in"), 160);

      g_string_append_printf (each, "%s%s (id %s%s%s) %s%s%s", each->len ? "; " : "", name, id,
                              *provider ? ", by " : "", provider,
                              installed ? "is installed, but not signed in to"
                                        : dict_bool (profile, "can-install") ? "is not installed"
                                        : "is not installed, and cannot be installed here",
                              *account ? ". Its sign-in: " : "", account);
    }
  return g_strdup_printf ("No coding agent is ready to write an app's code yet: %s. Only a coding agent writes an "
                          "app's code, never you, and each needs the user's own account or key, which Vibe cannot "
                          "give. Say that in two short sentences in the user's language, then list the agents in one "
                          "short line each: its name, who makes it, and the account it needs; no long explanations. "
                          "Ask which one they want. The moment the user names one, your very next action is the tool "
                          "call dev_propose_agent_install (or dev_propose_agent_sign_in when it is installed) with "
                          "that agent's id, and you say nothing before it: the card exists only once that call has "
                          "returned, so never say that a card is ready, or tell the user to press a button, unless "
                          "you made the call in this very turn. The cards after it come on their own.", each->str);
}

/* ---- the page a sign-in gives */

/* `host` is one of `domains`, or below one */
static gboolean
host_is_theirs (const char *host, const char *const *domains)
{
  gsize n = strlen (host);

  for (guint i = 0; domains[i]; i++)
    {
      gsize d = strlen (domains[i]);

      if (!strcmp (host, domains[i])
          || (n > d + 1 && host[n - d - 1] == '.' && !strcmp (host + n - d, domains[i])))
        return TRUE;
    }
  return FALSE;
}

/* a character of a link: printable ASCII, but for what never is in one unescaped (spaces, quotes, angle brackets and
 * the like) */
static gboolean
link_char (char c)
{
  return c > ' ' && c < 0x7F && !strchr ("\"<>\\^`{|}[]'", c);
}

/* `link`, a link the sign-in wrote, if it is a sign-in page on one of `domains`: https, a plain host name (no user, no
 * address by number, no port but 443), nothing a link does not have, at most URL_MAX bytes. A copy, with its host in
 * *host; NULL for another link, and *foreign is set */
static char *
page_of (const char *link, const char *const *domains, char **host, gboolean *foreign)
{
  gsize len = strlen (link), end = 8;
  g_autofree char *name = NULL, *page = NULL;

  /* a full stop or a bracket after a link is the sentence's */
  while (len > 0 && strchr (".,;:!?)", link[len - 1]))
    len--;
  for (gsize i = 0; i < len; i++)
    if (!link_char (link[i]))
      len = 0;
  if (len <= 8 || len > URL_MAX || g_ascii_strncasecmp (link, "https://", 8))
    {
      *foreign = TRUE;
      return NULL;
    }
  while (end < len && link[end] != '/' && link[end] != '?' && link[end] != '#')
    end++;
  name = g_ascii_strdown (link + 8, end - 8);
  if (g_str_has_suffix (name, ":443"))
    name[strlen (name) - 4] = '\0';
  page = g_strndup (link, len);
  if (!domain_ok (name) || !host_is_theirs (name, domains) || !g_uri_is_valid (page, G_URI_FLAGS_NONE, NULL))
    {
      *foreign = TRUE;
      return NULL;
    }
  *host = g_steal_pointer (&name);
  return g_steal_pointer (&page);
}

/* a code as one is typed back, or shown to be entered: one line, of what shows */
static gboolean
code_ok (const char *code, glong most)
{
  glong n;

  if (!code || !g_utf8_validate (code, -1, NULL) || (n = g_utf8_strlen (code, -1)) < 1 || n > most)
    return FALSE;
  for (const char *p = code; *p; p = g_utf8_next_char (p))
    if (vd_char_is_invisible (g_utf8_get_char (p)))
      return FALSE;
  return TRUE;
}

/* ---- devd's sessions for them, on a card's thread */

/* InstallAgent or SignIn, on a connection the agent keeps: devd answers a sign-in only on the connection that started
 * it, and stops it when that one leaves the bus. (The session bus's own is not enough: GLib keeps it only while someone
 * holds it, and a new one has a name of its own) */
static gboolean
agent_start (Agent *a, const char *method, GCancellable *cancellable, GError **error)
{
  g_autoptr (GVariant) reply = NULL;

  if (!a->bus && !(a->bus = g_bus_get_sync (G_BUS_TYPE_SESSION, cancellable, error)))
    return FALSE;
  reply = devd_call_on (a->bus, DEVD_SESSIONS, method, g_variant_new ("(sa{sv})", a->profile, NULL), "(u)", TRUE,
                        cancellable, error);
  if (!reply)
    return FALSE;
  g_variant_get (reply, "(u)", &a->session);
  return TRUE;
}

/* it is stopped: a call of its own, whatever became of the card's (whose cancellable may be cancelled) */
static void
agent_stop (Agent *a)
{
  g_autoptr (GVariant) reply = NULL;

  if (a->session)
    reply = devd_call_on (a->bus, DEVD_SESSIONS, "StopSession", g_variant_new ("(u)", a->session), NULL, TRUE, NULL,
                          NULL);
}

static GVariant *
agent_session (Agent *a, GCancellable *cancellable, GError **error)
{
  g_autoptr (GVariant) reply = devd_call_on (a->bus, DEVD_SESSIONS, "GetSession", g_variant_new ("(u)", a->session),
                                             "(a{sv})", TRUE, cancellable, error);

  return reply ? g_variant_get_child_value (reply, 0) : NULL;
}

/* POLL_MS, or less when the card's Cancel is tapped: FALSE then */
static gboolean
agent_pause (GCancellable *cancellable)
{
  GPollFD fd;

  if (g_cancellable_make_pollfd (cancellable, &fd))
    {
      g_poll (&fd, 1, POLL_MS);
      g_cancellable_release_fd (cancellable);
    }
  else
    g_usleep (POLL_MS * 1000);
  return !g_cancellable_is_cancelled (cancellable);
}

/* the card's Cancel was tapped, or the wait ran out (`late` says so): the session is stopped */
static void
agent_given_up (Agent *a, GCancellable *cancellable, const char *late, GError **error)
{
  agent_stop (a);
  if (g_cancellable_is_cancelled (cancellable))
    g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_CANCELLED, _("Cancelled"));
  else
    g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT, late);
}

/* a call to devd failed on the way: the session is stopped, and the error is devd's (or the card's Cancel) */
static void
agent_broke (Agent *a, GCancellable *cancellable, GError **error)
{
  agent_stop (a);
  if (g_cancellable_is_cancelled (cancellable))
    {
      g_clear_error (error);
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_CANCELLED, _("Cancelled"));
    }
}

/* what the user typed on the card, if anything, typed into the sign-in (devd adds the Enter); FALSE with why when
 * devd would not take it while the sign-in still runs */
static gboolean
agent_send_typed (Agent *a, GCancellable *cancellable, GError **error)
{
  g_autoptr (GVariant) reply = NULL, session = NULL;
  char *typed;

  g_mutex_lock (&a->lock);
  typed = g_steal_pointer (&a->typed);
  g_mutex_unlock (&a->lock);
  if (!typed)
    return TRUE;
  reply = devd_call_on (a->bus, DEVD_SESSIONS, "SendInput", g_variant_new ("(us)", a->session, typed), NULL, TRUE,
                        cancellable, error);
  wipe (&typed);
  if (reply)
    return TRUE;
  /* (devd takes none once the sign-in has ended: how it ended is what counts) */
  if ((session = agent_session (a, cancellable, NULL)) && job_finished (dict_string (session, "state")))
    {
      g_clear_error (error);
      return TRUE;
    }
  return FALSE;
}

/* the session at its end, or NULL with error: stopped when the card's Cancel is tapped or `seconds` run out. What the
 * user types on the card meanwhile goes to it */
static GVariant *
agent_wait (Agent *a, guint seconds, const char *late, GCancellable *cancellable, GError **error)
{
  gint64 until = g_get_monotonic_time () + (gint64) seconds * G_USEC_PER_SEC;

  for (;;)
    {
      g_autoptr (GVariant) session = NULL;

      if (!agent_send_typed (a, cancellable, error) || !(session = agent_session (a, cancellable, error)))
        {
          agent_broke (a, cancellable, error);
          return NULL;
        }
      if (job_finished (dict_string (session, "state")))
        return g_steal_pointer (&session);
      if (g_get_monotonic_time () > until || !agent_pause (cancellable))
        {
          agent_given_up (a, cancellable, late, error);
          return NULL;
        }
    }
}

/* a session that did not succeed: devd's sentence for why, or `otherwise` */
static void
agent_failed (GVariant *session, const char *otherwise, GError **error)
{
  g_autofree char *message = clean (dict_string (session, "message"), TEXT_MAX);

  g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED, *message ? message : otherwise);
}

/* the sign-in at its end: what comes after it, or why it failed */
static gboolean
agent_signed_in (Agent *a, GVariant *session, DictateAction **next, GError **error)
{
  if (strcmp (dict_string (session, "state"), "succeeded"))
    {
      /* TRANSLATORS: on a card; %s is a coding agent: Claude Code */
      g_autofree char *failed = g_strdup_printf (_("%s could not sign you in"), a->name);

      agent_failed (session, failed, error);
      return FALSE;
    }
  *next = a->then ? dictate_action_ref (a->then) : NULL;
  return TRUE;
}

/* the page to sign in at in what the sign-in has written so far (its links, as devd found them), with the code to
 * enter there when it has the user enter one: TRUE once there */
static gboolean
agent_page (Agent *a, GVariant *session)
{
  g_autofree const char **links = dict_strv (session, "links");

  /* the first on the provider's own sites; any other is never shown or opened, and the card says there were some */
  for (guint i = 0; links[i]; i++)
    {
      g_autofree char *host = NULL;
      g_autofree char *page = page_of (links[i], (const char *const *) a->domains, &host, &a->foreign);

      if (page && !a->url)
        {
          a->url = g_steal_pointer (&page);
          a->host = g_steal_pointer (&host);
        }
    }
  if (a->shows_code && !a->shown && code_ok (dict_string (session, "code"), SHOWN_CODE_MAX))
    a->shown = g_strdup (dict_string (session, "code"));
  return a->url && (!a->shows_code || a->shown);
}

/* what the user typed on the page's card: a code for the sign-in, taken by the sign-in's step (agent_wait ()) */
static gboolean
agent_typed (gpointer data, const char *text, GError **error)
{
  Agent *a = data;
  char *code = g_strstrip (g_strdup (text ? text : ""));

  if (!code_ok (code, CODE_MAX))
    {
      wipe (&code);
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, _("That is not a sign-in code"));
      return FALSE;
    }
  g_mutex_lock (&a->lock);
  wipe (&a->typed);
  a->typed = code;
  g_mutex_unlock (&a->lock);
  return TRUE;
}

/* ---- the cards, and what their taps do */

/* the card after it, by its title ("Sign in to Claude Code", "Ask Claude Code") */
static void
card_then (DictateAction *action, Agent *a)
{
  if (a->then)
    dictate_action_add_field (action, _("Then"), dictate_action_get_title (a->then));
}

/* what the model is to do once an agent's install or sign-in has ended with no card after it: the agent is ready */
#define AGENT_READY_THEN "Then propose the agent's task (dev_propose_session) for what the user wants the app to do, " \
                         "asking what that is if you do not know (dev_list_projects has the projects)."

/* Install: devd installs the agent with its vendor's installer, in the sandbox; then its sign-in, or the task */
static gboolean
step_install (gpointer data, GCancellable *cancellable, DictateAction **next, GError **error)
{
  Agent *a = data;
  g_autoptr (GVariant) end = NULL;

  if (!agent_start (a, "InstallAgent", cancellable, error)
      || !(end = agent_wait (a, INSTALL_WAIT_S, _("The install took too long, and was stopped"), cancellable, error)))
    return FALSE;
  if (strcmp (dict_string (end, "state"), "succeeded"))
    {
      /* TRANSLATORS: on a card; %s is a coding agent: Claude Code */
      g_autofree char *failed = g_strdup_printf (_("%s could not be installed"), a->name);

      agent_failed (end, failed, error);
      return FALSE;
    }
  *next = a->then ? dictate_action_ref (a->then) : NULL;
  return TRUE;
}

/* A7: the sign-in's page, once the agent has written it: the browser opens it at once (the card's tap was for all of
 * it, and the card said what opens), the card's line says what to do there, and Vibe waits for the user to sign in,
 * typing into the sign-in the code the page may give. One card, so none is left untapped holding devd's one sign-in */
static gboolean
agent_open_page (Agent *a, GCancellable *cancellable, DictateAction **next, GError **error)
{
  g_autoptr (GError) failed = NULL;
  g_autoptr (GVariant) end = NULL;
  g_autofree char *line = NULL;

  if (a->shown)
    /* TRANSLATORS: on a card while it waits; %s is a code, then the sign-in page's site: auth.openai.com */
    line = g_strdup_printf (_("Enter the code %s on %s. Vibe goes on by itself once you have"), a->shown, a->host);
  else if (a->code)
    /* TRANSLATORS: on a card while it waits; %s is the sign-in page's site: claude.ai */
    line = g_strdup_printf (_("Sign in on %s. If the page then shows a code, paste it here"), a->host);
  else
    /* TRANSLATORS: on a card while it waits; %s is the sign-in page's site: claude.ai */
    line = g_strdup_printf (_("Sign in on %s, and Vibe goes on by itself"), a->host);
  if (a->foreign)
    {
      g_autofree char *with = g_strdup_printf ("%s. %s", line, _("It also gave links to other sites, which Vibe does "
                                                                 "not open"));

      g_free (line), line = g_steal_pointer (&with);
    }
  if (a->card)
    dictate_action_set_progress (a->card, line);
  if (!g_app_info_launch_default_for_uri (a->url, NULL, &failed))
    {
      g_message ("dev: the sign-in page did not open: %s", failed->message);
      agent_stop (a);
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED, _("The browser could not open the page"));
      return FALSE;
    }
  if (!(end = agent_wait (a, SIGN_IN_WAIT_S, _("The sign-in took too long, and was stopped"), cancellable, error)))
    return FALSE;
  return agent_signed_in (a, end, next, error);
}

/* Sign in: devd starts the agent's own sign-in in the sandbox; then its page, once the agent has written it */
static gboolean
step_sign_in (gpointer data, GCancellable *cancellable, DictateAction **next, GError **error)
{
  Agent *a = data;
  /* one that takes a code or a key may give no page at all, and wait for it as long as for a sign-in */
  gint64 until = g_get_monotonic_time () + (gint64) (a->code ? SIGN_IN_WAIT_S : PAGE_WAIT_S) * G_USEC_PER_SEC;

  if (!agent_start (a, "SignIn", cancellable, error))
    return FALSE;
  for (;;)
    {
      g_autoptr (GVariant) session = NULL;
      const char *state;

      if (!agent_send_typed (a, cancellable, error) || !(session = agent_session (a, cancellable, error)))
        {
          agent_broke (a, cancellable, error);
          return FALSE;
        }
      if (agent_page (a, session))
        return agent_open_page (a, cancellable, next, error);
      /* it ended with no page: signed in from before, or it failed (giving only links elsewhere, maybe) */
      state = dict_string (session, "state");
      if (job_finished (state) && (!strcmp (state, "succeeded") || !a->foreign))
        return agent_signed_in (a, session, next, error);
      if (job_finished (state) || g_get_monotonic_time () > until || !agent_pause (cancellable))
        {
          /* TRANSLATORS: on a card; %s is a coding agent: Claude Code */
          g_autofree char *none = g_strdup_printf (a->foreign ? _("%s gave no sign-in page on its own sites, only "
                                                                  "links elsewhere, which Vibe does not open")
                                                              : _("%s gave no sign-in page"), a->name);

          agent_given_up (a, cancellable, a->code && !a->foreign ? _("The sign-in took too long, and was stopped")
                                                                 : none, error);
          return FALSE;
        }
    }
}

/* a field for one of devd's texts on a card, when it has the text */
static void
add_text_field (DictateAction *action, const char *label, GVariant *profile, const char *key)
{
  g_autofree char *text = clean (dict_string (profile, key), TEXT_MAX);

  if (*text)
    dictate_action_add_field (action, label, text);
}

static DictateAction *
install_card (Agent *a, GVariant *profile)
{
  /* TRANSLATORS: a card's title; %s is a coding agent: Claude Code */
  g_autofree char *title = g_strdup_printf (_("Install %s"), a->name);
  g_autofree char *about = g_strdup_printf ("installing %s with its maker's own installer, into a folder of its own "
                                            "in the developer sandbox%s", a->name,
                                            a->then ? ": the next card comes on its own once it has" : "");
  DictateAction *action = dictate_action_new_step ("install a coding agent", title, _("Install"), _("Installed"),
                                                   about, step_install, agent_ref (a),
                                                   (GDestroyNotify) agent_unref);

  dictate_action_set_tap_only (action);
  dictate_action_set_log (action, "dev_propose_agent_install", NULL);
  dictate_action_set_carry_on (action, AGENT_READY_THEN);
  dictate_action_set_running (action, _("Installing…"));
  dictate_action_add_field (action, _("Agent"), a->name);
  /* what is downloaded, from whom, and where it goes, in devd's words (its sentence for all of it, from a devd that
   * does not say item by item) */
  add_text_field (action, _("Downloads"), profile, "install-what");
  add_text_field (action, _("From"), profile, "install-from");
  if (!*dict_string (profile, "install-what"))
    add_text_field (action, _("What it does"), profile, "install");
  add_text_field (action, _("Goes to"), profile, "install-to");
  card_then (action, a);
  return action;
}

static DictateAction *
sign_in_card (Agent *a, GVariant *profile)
{
  /* TRANSLATORS: a card's title; %s is a coding agent: Claude Code */
  g_autofree char *title = g_strdup_printf (_("Sign in to %s"), a->name);
  /* TRANSLATORS: on a card; %s is a coding agent's provider: Anthropic */
  g_autofree char *account = g_strdup_printf (_("Your %s account"), a->provider);
  g_autofree char *pages = g_strjoinv (", ", a->domains);
  /* TRANSLATORS: on a card, where a coding agent's sign-in is kept; %s is the agent: Claude Code */
  g_autofree char *kept = g_strdup_printf (_("In the developer sandbox, for %s alone"), a->name);
  g_autofree char *about = g_strdup_printf ("signing in to %s with the user's %s account: at the tap its sign-in page, "
                                            "on the provider's own site, opens in the browser, and Vibe waits for the "
                                            "user to sign in there%s", a->name, a->provider,
                                            a->code ? " (a code or key it asks for is typed in on the card, and never "
                                                      "comes to you)" : "");
  DictateAction *action = dictate_action_new_step ("sign in to a coding agent", title, _("Sign in"), _("Signed in"),
                                                   about, step_sign_in, agent_ref (a),
                                                   (GDestroyNotify) agent_unref);

  a->card = action;

  dictate_action_set_tap_only (action);
  dictate_action_set_log (action, "dev_propose_agent_sign_in", NULL);
  dictate_action_set_carry_on (action, AGENT_READY_THEN);
  dictate_action_set_running (action, _("Starting the sign-in…"));
  /* (the agent is in the title; what the profile says it does is the install card's: this one is short enough to see
   * whole, ui-b1 #3) */
  dictate_action_add_field (action, _("Account"), account);
  /* TRANSLATORS: on a card, the only sites a sign-in may open: "claude.ai, anthropic.com" */
  dictate_action_add_field (action, _("Opens only"), pages);
  dictate_action_add_field (action, _("Your sign-in stays"), kept);
  /* TRANSLATORS: on a card, a label: what happens once its Sign in is tapped */
  dictate_action_add_field (action, _("How"), a->code ? _("Its page opens in the browser: sign in there. If it then "
                                                          "shows a code, or asks for a key, paste it here")
                                            : a->shows_code ? _("Its page opens in the browser, and this card shows "
                                                                "the code to enter there")
                                            : _("Its page opens in the browser: sign in there, and Vibe goes on by "
                                                "itself"));
  card_then (action, a);
  /* a sign-in that asks for a code or a key may give no page to open first: it is typed in here then */
  if (a->code)
    dictate_action_set_input (action, _("Code"), _("Paste the code or key it asks for"), _("Send code"),
                              agent_typed);
  return action;
}

/* the first of the cards an agent needs before `then` (the task's card, or NULL): its install, its sign-in, as far as
 * it needs them, the one handing on to the other; NULL when it needs neither, or one Vibe cannot offer (`error` says,
 * for the model) */
static DictateAction *
agent_steps (GVariant *profile, DictateAction *then, GError **error)
{
  g_autofree char *name = clean (dict_string (profile, "name"), 40);
  g_autoptr (DictateAction) sign_in = NULL;

  if (needs_sign_in (profile))
    {
      g_autoptr (Agent) a = agent_new (profile, then);

      if (!a->domains[0])
        {
          tool_error (error, "%s cannot be signed in to from Vibe: there is no sign-in page of its provider's that "
                             "Vibe may open. Say so.", name);
          return NULL;
        }
      sign_in = sign_in_card (a, profile);
    }
  if (!dict_bool (profile, "installed"))
    {
      g_autoptr (Agent) a = NULL;

      if (!dict_bool (profile, "can-install"))
        {
          tool_error (error, "%s is not installed, and the developer tools here cannot install it: say so.", name);
          return NULL;
        }
      a = agent_new (profile, sign_in ? sign_in : then);
      return install_card (a, profile);
    }
  if (!sign_in)
    tool_error (error, "%s is installed and signed in to already.", name);
  return g_steal_pointer (&sign_in);
}

DictateAction *
dictate_dev_agent_card (GVariant *profile, GError **error)
{
  return agent_steps (profile, NULL, error);
}

/* the cards before `then`, the first proposed, and said to the model in `b`. FALSE with what to tell the model when
 * it needs one Vibe cannot offer */
static gboolean
propose_steps (ToolRun *run, GVariant *profile, DictateAction *then, JsonBuilder *b, GError **error)
{
  g_autofree char *name = clean (dict_string (profile, "name"), 40);
  g_autofree char *provider = clean (dict_string (profile, "provider"), 40);
  g_autoptr (DictateAction) first = agent_steps (profile, then, error);
  gboolean installed = dict_bool (profile, "installed"), sign_in = needs_sign_in (profile);
  g_autofree char *what = NULL, *after = NULL;

  if (!first)
    return FALSE;
  what = !installed ? g_strdup_printf ("installing %s with its maker's own installer, into a folder of its own in the "
                                       "developer sandbox", name)
                    : g_strdup_printf ("signing in to %s with the user's %s account", name, provider);
  after = g_strdup_printf ("%s%s%s", !installed && sign_in
                                       ? "Once it is installed, the card for signing in to it comes on its own. " : "",
                           sign_in ? "Signing in opens the provider's sign-in page in the browser, on a card of its "
                                     "own; a code the page gives is typed in by the user on that card and never comes "
                                     "to you, so never ask for it. " : "",
                           then ? "The task's card comes on its own after them." : "");
  tool_run_propose (run, first);
  add_string (b, "agent", dict_string (profile, "id"));
  add_string (b, "agent_name", name);
  add_string (b, "provider", provider);
  add_bool (b, "installed", installed);
  add_bool (b, "signed_in", !sign_in);
  card_status (b, what, dictate_action_get_button (first), *after ? after : NULL);
  return TRUE;
}

/* the agent the model named, as devd has it (*profiles its list); NULL with what to tell the model */
static GVariant *
named_agent (JsonObject *args, ToolRun *run, GVariant **profiles, GError **error)
{
  const char *agent = tool_arg_string (args, "agent");

  if (!(*profiles = profiles_get (run, error)))
    return NULL;
  if (!agent)
    {
      g_autofree char *all = profiles_named (*profiles, FALSE);

      tool_error (error, "Which coding agent? Ask the user: %s.", all);
      return NULL;
    }
  return which_agent (*profiles, agent, error);
}

JsonNode *
tool_dev_propose_agent_install (JsonObject *args, ToolRun *run, GError **error)
{
  g_autoptr (GVariant) profiles = NULL, profile = named_agent (args, run, &profiles, error);
  g_autoptr (JsonBuilder) b = json_builder_new ();

  if (!profile)
    return NULL;
  if (dict_bool (profile, "installed"))
    {
      g_autofree char *name = clean (dict_string (profile, "name"), 40);

      tool_error (error, "%s is installed already%s", name,
                  needs_sign_in (profile) ? ", but not signed in to: dev_propose_agent_sign_in does that." : ".");
      return NULL;
    }
  json_builder_begin_object (b);
  if (!propose_steps (run, profile, NULL, b, error))
    return NULL;
  return finish (b);
}

JsonNode *
tool_dev_propose_agent_sign_in (JsonObject *args, ToolRun *run, GError **error)
{
  g_autoptr (GVariant) profiles = NULL, profile = named_agent (args, run, &profiles, error);
  g_autoptr (JsonBuilder) b = json_builder_new ();

  if (!profile)
    return NULL;
  if (!needs_sign_in (profile))
    {
      g_autofree char *name = clean (dict_string (profile, "name"), 40);

      tool_error (error, "%s needs no sign-in here%s", name,
                  dict_bool (profile, "installed") ? ": it is signed in to already, or has no sign-in of its own."
                                                   : ", or not yet: dev_propose_agent_install installs it first.");
      return NULL;
    }
  /* one not installed yet: its install first, then the sign-in */
  json_builder_begin_object (b);
  if (!propose_steps (run, profile, NULL, b, error))
    return NULL;
  return finish (b);
}

/* ---- the task's own card */

typedef struct {
  char *project, *profile, *task;
  gboolean go_on;
} Ask;

static void
ask_free (Ask *ask)
{
  g_free (ask->project);
  g_free (ask->profile);
  g_free (ask->task);
  g_free (ask);
}

/* Ask: devd starts the session. When devd finds the agent not installed or not signed in to after all (it changed
 * since the card was made), the card fails saying so, and the cards for that come next */
static gboolean
step_ask (gpointer data, GCancellable *cancellable, DictateAction **next, GError **error)
{
  Ask *ask = data;
  GVariantBuilder options;
  g_autoptr (GVariant) reply = NULL, profiles = NULL;

  g_message ("action: asking the agent (devd StartSession)");
  g_variant_builder_init (&options, G_VARIANT_TYPE_VARDICT);
  if (ask->go_on)
    g_variant_builder_add (&options, "{sv}", "continue", g_variant_new_boolean (TRUE));
  reply = devd_call (DEVD_SESSIONS, "StartSession", g_variant_new ("(sssa{sv})", ask->project, ask->profile, ask->task,
                                                                   &options), "(u)", TRUE, cancellable, error);
  if (reply)
    return TRUE;
  g_message ("action: devd StartSession failed: %s", *error ? (*error)->message : "?");
  if ((g_error_matches (*error, G_IO_ERROR, DEVD_NOT_INSTALLED) || g_error_matches (*error, G_IO_ERROR,
                                                                                    DEVD_NOT_SIGNED_IN))
      && (profiles = devd_call (DEVD_SESSIONS, "ListProfiles", NULL, "(aa{sv})", TRUE, cancellable, NULL)))
    {
      g_autoptr (GVariant) list = g_variant_get_child_value (profiles, 0);
      g_autoptr (GVariant) profile = profile_find (list, ask->profile);

      if (profile)
        *next = agent_steps (profile, NULL, NULL);
    }
  return FALSE;
}

/* the card that asks a coding agent to work on a project: the agent, the task word for word, and where the project's
 * files and the task go. Its tap starts the session (devd never asks the user itself) */
static DictateAction *
ask_card (Project *p, GVariant *profile, const char *task, gboolean go_on)
{
  g_autofree char *name = clean (dict_string (profile, "name"), 40);
  g_autofree char *provider = clean (dict_string (profile, "provider"), 40);
  g_autofree char *named = project_named (p);
  g_autofree char *disclosure = NULL, *sent_to = NULL, *title = NULL, *about = NULL;
  DictateAction *action;
  Ask *ask;

  /* where the project and the task go: the agent's provider, in devd's own words (A13e) */
  disclosure = clean (dict_string (profile, "disclosure"), 300);
  /* TRANSLATORS: on the card asking a coding agent, when the agent has no sentence of its own; %s is its provider:
   * Anthropic */
  sent_to = *disclosure ? g_strdup (disclosure) : g_strdup_printf (_("%s gets this app's files and the task"),
                                                                   provider);
  /* TRANSLATORS: a card's title; %s is a coding agent: Claude Code */
  title = g_strdup_printf (_("Ask %s"), name);
  about = g_strdup_printf ("asking %s (%s) to work on %s: it works on its own now, dev_session_status says how it "
                           "goes", name, provider, named);
  ask = g_new0 (Ask, 1);
  ask->project = g_strdup (p->id);
  ask->profile = g_strdup (dict_string (profile, "id"));
  ask->task = g_strdup (task);
  ask->go_on = go_on;
  action = dictate_action_new_step ("ask a coding agent", title, _("Ask"), _("Started"), about, step_ask, ask,
                                    (GDestroyNotify) ask_free);
  dictate_action_set_tap_only (action);
  dictate_action_set_log (action, "dev_propose_session", NULL);
  dictate_action_set_carry_on (action, "The agent works on its own now: say so, and that you can say how it goes "
                                       "(dev_session_status) when asked; once it has finished, its build is the next "
                                       "card (dev_propose_build).");
  dictate_action_add_field (action, _("Agent"), name);
  dictate_action_add_field (action, _("App"), p->name);
  dictate_action_add_field (action, _("App id"), p->id);
  dictate_action_add_field (action, _("Task"), task);
  if (go_on)
    dictate_action_add_field (action, _("Goes on"), _("With its last conversation about this app"));
  dictate_action_add_field (action, _("Sent to"), sent_to);
  dictate_action_add_field (action, _("Can change"),
                            !g_strcmp0 (dict_string (p->dict, "sandbox"), "on")
                              ? _("This app's files and the agent's own settings, nothing else of yours")
                              : _("Anything of yours: the sandbox is off"));
  card_notes (action, p, FALSE);
  return action;
}

JsonNode *
tool_dev_propose_session (JsonObject *args, ToolRun *run, GError **error)
{
  const char *task = tool_arg_string (args, "task");
  gboolean go_on = tool_arg_bool (args, "continue", FALSE);
  g_autoptr (Project) p = NULL;
  g_autoptr (GVariant) profiles = NULL, profile = NULL, mode = NULL;
  g_autoptr (JsonBuilder) b = json_builder_new ();
  g_autoptr (DictateAction) action = NULL;
  g_autofree char *shown = NULL, *named = NULL, *name = NULL, *provider = NULL, *what = NULL;
  gboolean hidden = FALSE, ready;
  guint32 running = 0;

  if (!task)
    {
      tool_error (error, "What the agent should do is missing: ask the user.");
      return NULL;
    }
  /* the card shows the task whole, as it will go: nothing in it the card would show otherwise */
  shown = clean_text (task, PROMPT_MAX, TRUE, &hidden);
  if (hidden || strcmp (shown, task))
    {
      tool_error (error, "The task is longer than %d characters or has characters a card cannot show: write it "
                         "again, shorter and in plain text.", PROMPT_MAX);
      return NULL;
    }
  if (!(p = proposal_project (args, run, error)) || !(profiles = profiles_get (run, error))
      || !(profile = which_agent (profiles, tool_arg_string (args, "agent"), error)))
    return NULL;
  named = project_named (p);
  name = clean (dict_string (profile, "name"), 40);
  provider = clean (dict_string (profile, "provider"), 40);
  /* an agent still to be installed or signed in to: those cards first, and this one after them */
  ready = dict_bool (profile, "installed") && !needs_sign_in (profile);
  if (!dict_bool (profile, "installed") && !dict_bool (profile, "can-install"))
    {
      tool_error (error, "%s is not installed, and the developer tools here cannot install it: say so.", name);
      return NULL;
    }
  if (go_on && !dict_bool (profile, "can-continue"))
    {
      tool_error (error, "%s cannot go on with its last conversation: leave continue out.", name);
      return NULL;
    }
  /* one session at a time, and only while devd sees Vibe Dev mode on (it reads the same switch) */
  if (!(mode = devd_dict (run, DEVD_SESSIONS, "GetDevMode", NULL, error)))
    return NULL;
  g_variant_lookup (mode, "running", "u", &running);
  if (running)
    {
      tool_error (error, "A coding agent is working already, and only one works at a time: dev_session_status says how "
                         "it goes.");
      return NULL;
    }
  if (!dict_bool (mode, "enabled"))
    {
      tool_error (error, "The developer tools see Vibe Dev mode as off: say so.");
      return NULL;
    }
  action = ask_card (p, profile, task, go_on);
  json_builder_begin_object (b);
  add_string (b, "project", p->id);
  add_string (b, "name", p->name);
  add_bool (b, "continue", go_on);
  add_notes (b, p, FALSE);
  if (!ready)
    {
      if (!propose_steps (run, profile, action, b, error))
        return NULL;
      return finish (b);
    }
  tool_run_propose (run, action);
  what = g_strdup_printf ("asking %s to work on %s, the task, and that the app's files and the task go to %s", name,
                          named, provider);
  add_string (b, "agent", dict_string (profile, "id"));
  add_string (b, "agent_name", name);
  add_string (b, "provider", provider);
  card_status (b, what, "Ask", "Then it works on its own, for up to an hour: dev_session_status says how it goes. You "
                               "cannot see or change its work as it goes.");
  return finish (b);
}
