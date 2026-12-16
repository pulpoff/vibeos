/* Coding-agent sessions (devd-sessions.h) */
#include "devd-sessions.h"

#include "devd-caps.h"
#include "devd-db.h"
#include "devd-jobs.h"
#include "devd-paths.h"
#include "devd-profiles.h"
#include "devd-project.h"
#include "devd-sandbox.h"

#include <errno.h>
#include <glib/gstdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define SCHEMA             "vibeos.Dictate"
#define KEY                "dev-mode"
#define DEFAULT_TIMEOUT_S  3600       /* an hour */
#define MAX_PROMPT         16384
#define OUTPUT_MS          250        /* SessionOutput at most four times a second */
#define LIST_LIMIT         50
#define KEEP_ENDED         64         /* ended sessions whose callers are still known (and refused) */
#define MAX_CALLERS        4096
#define INSTALL_TIMEOUT_S  900        /* an install: 15 minutes */
#define SIGN_IN_TIMEOUT_S  600        /* a sign-in: 10 minutes, then it is taken as abandoned */
#define MAX_TYPED          4096
#define MAX_LINKS          16
#define MAX_LINK           4096
#define SIGNED_IN_GRACE_US (3 * G_USEC_PER_SEC)   /* a sign-in still running this long after it signed in is stopped */

/* the kinds of session: an agent working on a project, its install, its sign-in */
#define KIND_AGENT   "agent"
#define KIND_INSTALL "install"
#define KIND_SIGN_IN "sign-in"

/* ---- the texts (A13e): what Vibe and App Studio show, as they are ---- */

/* what turning Vibe Dev mode on means: shown before it is turned on the first time, and under the switch */
static const char DISCLOSURE[] =
  "Vibe Dev mode lets Vibe make and change apps for you with a coding agent: a program such as Claude Code, Codex or "
  "OpenCode, which Vibe installs and you sign in to, with your own account. While it works, the agent sends what you "
  "ask, and the files of the project it works on, to the company behind it (Anthropic, OpenAI, DeepSeek or Z.ai: "
  "each agent names its own), under your own account there. VibeOS does not see, keep or pass on your sign-in. The "
  "agent only ever runs in a sandbox, in its own folder and the project's, with the internet but without your other "
  "files, even to install it and sign in; building and trying an app run its code in a sandbox too, and an app is "
  "installed only when you confirm it.";

/* what turning it off does */
static const char SWITCH_OFF[] =
  "Turning Vibe Dev mode off stops every coding agent at once, and Vibe no longer offers to make or change apps. Your "
  "projects, their builds and packages, and the apps you installed stay as they are; so do the agents and their "
  "sign-ins, in their own folders.";

/* ---- state ---- */

typedef struct {
  guint    id;
  char    *project;
  char    *kind;       /* KIND_* */
  char    *profile;
  pid_t    group;      /* its process group, which its bus filter is in; 0 until it has one */
  gboolean ended;
  guint64  size;       /* its output's size, as last told */
  /* a sign-in: the links it wrote, how far its output was looked through, and when it was signed in (0: not yet) */
  GPtrArray *links;
  guint64  scanned;
  GString *carry;
  gint64   signed_in;
  DevdProfile *p;      /* its profile, as it was when it started */
  char    *starter;    /* the unique bus name of who started it: the only one that sees what it writes */
  guint    watch;      /* … watched: a sign-in whose starter leaves is stopped */
  char    *code;       /* the code a device flow shows, once seen */
} Session;

static struct {
  const DevdSessionEvents *events;
  gpointer data;
  GSettings *settings;      /* NULL: there is no key, Vibe Dev mode is off */
  gboolean enabled;
  GHashTable *sessions;     /* id → Session: the running ones and the last ended ones */
  GQueue ended;             /* ids of the ended ones, the oldest first */
  GHashTable *callers;      /* a caller's unique name → its session (0: none) */
  guint output_id;
} S;

static const GDBusErrorEntry error_entries[] = {
  { DEVD_SESSION_ERROR_DEV_MODE_OFF, "vibeos.Devd1.Error.DevModeOff" },
  { DEVD_SESSION_ERROR_NOT_INSTALLED, "vibeos.Devd1.Error.NotInstalled" },
  { DEVD_SESSION_ERROR_BUSY, "vibeos.Devd1.Error.Busy" },
  { DEVD_SESSION_ERROR_NOT_SIGNED_IN, "vibeos.Devd1.Error.NotSignedIn" },
};

GQuark
devd_session_error_quark (void)
{
  static gsize quark = 0;

  g_dbus_error_register_error_domain ("devd-session-error-quark", &quark, error_entries, G_N_ELEMENTS (error_entries));
  return (GQuark) quark;
}

static void
session_free (Session *s)
{
  g_free (s->project);
  g_free (s->kind);
  g_free (s->profile);
  g_clear_pointer (&s->links, g_ptr_array_unref);
  if (s->carry)
    g_string_free (s->carry, TRUE);
  if (s->watch)
    g_bus_unwatch_name (s->watch);
  g_clear_pointer (&s->p, devd_profile_free);
  g_free (s->starter);
  g_free (s->code);
  g_free (s);
}

static guint
running (void)
{
  GHashTableIter it;
  Session *s;
  guint n = 0;

  if (!S.sessions)
    return 0;
  g_hash_table_iter_init (&it, S.sessions);
  while (g_hash_table_iter_next (&it, NULL, (gpointer *) &s))
    n += !s->ended;
  return n;
}

static void
stop_all (const char *by)
{
  g_autoptr (GList) all = S.sessions ? g_hash_table_get_values (S.sessions) : NULL;

  for (GList *l = all; l; l = l->next) {
    Session *s = l->data;

    if (!s->ended)
      devd_jobs_stop (s->id, by, NULL);
  }
}

/* ---- Vibe Dev mode ---- */

static gboolean
dev_mode (void)
{
  return S.settings && g_settings_get_boolean (S.settings, KEY);
}

/* the key's value now: told when it changed, and every session stopped when it went off */
static void
check_dev_mode (void)
{
  gboolean enabled = dev_mode ();

  if (enabled == S.enabled)
    return;
  S.enabled = enabled;
  devd_db_audit (enabled ? "dev-mode-on" : "dev-mode-off", NULL, NULL);
  if (!enabled)
    stop_all ("dev-mode");
  if (S.events && S.events->dev_mode_changed)
    S.events->dev_mode_changed (enabled, S.data);
}

static void
on_changed (GSettings *settings, const char *key, gpointer data)
{
  check_dev_mode ();
}

void
devd_sessions_init (const DevdSessionEvents *events, gpointer data)
{
  GSettingsSchemaSource *source = g_settings_schema_source_get_default ();
  g_autoptr (GSettingsSchema) schema = source ? g_settings_schema_source_lookup (source, SCHEMA, TRUE) : NULL;
  g_autoptr (GSettingsSchemaKey) key = NULL;

  S.events = events;
  S.data = data;
  S.sessions = g_hash_table_new_full (NULL, NULL, NULL, (GDestroyNotify) session_free);
  S.callers = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  g_queue_init (&S.ended);
  if (!schema || !g_settings_schema_has_key (schema, KEY))
    return;
  key = g_settings_schema_get_key (schema, KEY);
  if (!g_variant_type_equal (g_settings_schema_key_get_value_type (key), G_VARIANT_TYPE_BOOLEAN))
    return;
  S.settings = g_settings_new_full (schema, NULL, NULL);
  g_signal_connect (S.settings, "changed::" KEY, G_CALLBACK (on_changed), NULL);
  /* read once: some backends tell of changes only to a key that has been read */
  S.enabled = g_settings_get_boolean (S.settings, KEY);
}

void
devd_sessions_shutdown (void)
{
  if (S.output_id)
    g_source_remove (S.output_id);
  S.output_id = 0;
  g_clear_object (&S.settings);
  g_clear_pointer (&S.sessions, g_hash_table_unref);
  g_clear_pointer (&S.callers, g_hash_table_unref);
  g_queue_clear (&S.ended);
}

/* ---- the output, and the key again, while sessions run ---- */

static gboolean
link_char (guchar c)
{
  return g_ascii_isalnum (c) || (c && strchr ("-._~:/?#[]@!$&'()*+,;=%", c));
}

/* the https links in a sign-in's new output, each told once */
static void
scan_links (Session *s)
{
  g_autoptr (GBytes) chunk = NULL;
  guint64 next = s->scanned;
  const char *at, *end;
  gsize n;

  while ((chunk = devd_jobs_log_read (s->id, s->scanned, &next)) && g_bytes_get_size (chunk) > 0) {
    const char *data = g_bytes_get_data (chunk, &n);

    g_string_append_len (s->carry, data, n);
    s->scanned = next;
    g_clear_pointer (&chunk, g_bytes_unref);
  }
  at = s->carry->str;
  end = s->carry->str + s->carry->len;
  while ((at = g_strstr_len (at, end - at, "https://"))) {
    const char *e = at;
    g_autofree char *link = NULL;
    gsize len;

    while (e < end && link_char ((guchar) *e))
      e++;
    if (e == end && !s->ended)
      break;                  /* it may go on: looked at again with what comes next */
    len = e - at;
    while (len > strlen ("https://") && strchr (".,;:)'!?", at[len - 1]))
      len--;
    link = g_strndup (at, len);
    at = e;
    /* only a link to the provider's own sign-in (its SignInDomains): not one to anywhere a program printed */
    if (len <= strlen ("https://") + 3 || len > MAX_LINK || s->links->len >= MAX_LINKS ||
        !s->p || !devd_profile_sign_in_link (s->p, link) ||
        g_ptr_array_find_with_equal_func (s->links, link, g_str_equal, NULL))
      continue;
    g_ptr_array_add (s->links, g_strdup (link));
    if (S.events && S.events->session_link && s->starter)
      S.events->session_link (s->id, link, s->starter, S.data);
  }
  /* what is left to look at again: from the link that may go on, or the last few bytes */
  if (at && at > s->carry->str)
    g_string_erase (s->carry, 0, at - s->carry->str);
  else if (!at && s->carry->len > 8)
    g_string_erase (s->carry, 0, s->carry->len - 8);
  if (s->carry->len > 2 * MAX_LINK)
    g_string_truncate (s->carry, 0);
}

/* the code a device flow shows (SignInCodePattern's first group), from the start of its output */
static void
scan_code (Session *s)
{
  g_autoptr (GRegex) re = NULL;
  g_autoptr (GMatchInfo) match = NULL;
  g_autoptr (GBytes) chunk = NULL;
  g_autofree char *text = NULL;
  guint64 next;
  gsize n;
  const char *data;

  if (s->code || !s->p || !s->p->sign_in_shows_code ||
      !(re = g_regex_new (s->p->sign_in_code_pattern, 0, 0, NULL)) ||
      !(chunk = devd_jobs_log_read (s->id, 0, &next)))
    return;
  data = g_bytes_get_data (chunk, &n);
  text = g_utf8_make_valid (data, n);
  if (g_regex_match (re, text, 0, &match)) {
    g_autofree char *code = g_match_info_fetch (match, 1);

    if (code && *code && strlen (code) <= 64)
      s->code = g_steal_pointer (&code);
  }
}

/* a sign-in that has signed in: stopped, when its program does not end by itself */
static void
check_signed_in (Session *s)
{
  g_autofree char *home = devd_agent_home (s->profile);
  gint64 now = g_get_monotonic_time ();

  if (!s->p || !devd_profile_signed_in (s->p, home))
    return;
  if (!s->signed_in)
    s->signed_in = now;
  else if (now - s->signed_in > SIGNED_IN_GRACE_US)
    devd_jobs_stop (s->id, "signed-in", NULL);
}

static gboolean
on_output (gpointer data)
{
  GHashTableIter it;
  Session *s;

  /* the change signal is how the key is watched; this is in case a backend missed one */
  check_dev_mode ();
  if (!S.sessions || !running ()) {
    S.output_id = 0;
    return G_SOURCE_REMOVE;
  }
  g_hash_table_iter_init (&it, S.sessions);
  while (g_hash_table_iter_next (&it, NULL, (gpointer *) &s)) {
    guint64 size;

    if (s->ended)
      continue;
    size = devd_jobs_log_size (s->id);
    if (size != s->size) {
      s->size = size;
      if (S.events && S.events->session_output)
        S.events->session_output (s->id, size, S.data);
    }
    if (!strcmp (s->kind, KIND_SIGN_IN)) {
      scan_links (s);
      scan_code (s);
      check_signed_in (s);
    }
  }
  return G_SOURCE_CONTINUE;
}

/* ---- the texts and the profiles ---- */

static void
add (GVariantBuilder *b, const char *key, GVariant *value)
{
  g_variant_builder_add (b, "{sv}", key, value);
}

GVariant *
devd_sessions_dev_mode (void)
{
  GVariantBuilder b;

  check_dev_mode ();
  g_variant_builder_init (&b, G_VARIANT_TYPE ("a{sv}"));
  add (&b, "enabled", g_variant_new_boolean (S.enabled));
  add (&b, "available", g_variant_new_boolean (S.settings != NULL));
  add (&b, "running", g_variant_new_uint32 (running ()));
  add (&b, "disclosure", g_variant_new_string (DISCLOSURE));
  add (&b, "switch-off", g_variant_new_string (SWITCH_OFF));
  return g_variant_builder_end (&b);
}

static GVariant *
profile_info (const DevdProfile *p)
{
  g_autofree char *home = devd_agent_home (p->id);
  g_autofree char *program = devd_profile_installed (p, home);
  const char *writable[] = { home, NULL };
  GVariantBuilder b;

  g_variant_builder_init (&b, G_VARIANT_TYPE ("a{sv}"));
  add (&b, "id", g_variant_new_string (p->id));
  add (&b, "name", g_variant_new_string (p->name));
  add (&b, "agent", g_variant_new_string (p->agent));
  add (&b, "provider", g_variant_new_string (p->provider));
  add (&b, "model", g_variant_new_string (p->model));
  add (&b, "disclosure", g_variant_new_string (p->disclosure));
  add (&b, "installed", g_variant_new_boolean (program != NULL));
  add (&b, "program", g_variant_new_string (program ? program : ""));
  add (&b, "signed-in", g_variant_new_boolean (program && devd_profile_signed_in (p, home)));
  add (&b, "can-install", g_variant_new_boolean (p->installer != NULL));
  add (&b, "can-sign-in", g_variant_new_boolean (p->sign_in_arguments != NULL));
  add (&b, "sign-in-domains", g_variant_new_strv ((const char *const *) p->sign_in_domains, -1));
  add (&b, "sign-in-code", g_variant_new_boolean (p->sign_in_code));
  add (&b, "sign-in-shows-code", g_variant_new_boolean (p->sign_in_shows_code));
  add (&b, "install-what", g_variant_new_string (p->install_what));
  add (&b, "install-from", g_variant_new_string (p->install_from));
  {
    g_autofree char *to = g_str_has_prefix (home, g_get_home_dir ()) && home[strlen (g_get_home_dir ())] == '/'
                            ? g_strconcat ("~", home + strlen (g_get_home_dir ()), NULL)
                            : g_strdup (home);

    add (&b, "install-to", g_variant_new_string (to));
  }
  add (&b, "install", g_variant_new_string (p->install));
  add (&b, "sign-in", g_variant_new_string (p->sign_in));
  add (&b, "writable", g_variant_new_strv (writable, -1));
  add (&b, "can-continue", g_variant_new_boolean (p->continue_arguments != NULL));
  return g_variant_builder_end (&b);
}

GVariant *
devd_sessions_profiles (void)
{
  g_autoptr (GPtrArray) all = devd_profiles_load ();
  GVariantBuilder b;

  g_variant_builder_init (&b, G_VARIANT_TYPE ("aa{sv}"));
  for (guint i = 0; i < all->len; i++)
    g_variant_builder_add_value (&b, profile_info (all->pdata[i]));
  return g_variant_builder_end (&b);
}

/* ---- starting one ---- */

static int
session_timeout (void)
{
  const char *t = g_getenv ("VIBEOS_DEVD_SESSION_TIMEOUT");
  int s = t ? atoi (t) : 0;

  return s > 0 ? s : DEFAULT_TIMEOUT_S;
}

/* vibeos-dev-mcp, where the agent's client starts it: a program, at a path that goes into JSON and TOML as it is */
static char *
mcp_server (GError **error)
{
  g_autofree char *path = devd_dev_mcp_path ();
  struct stat st;

  for (const char *c = path; *c; c++)
    if (!(g_ascii_isalnum (*c) || strchr ("/._+-", *c)))
      goto bad;
  if (path[0] != '/' || stat (path, &st) != 0 || !S_ISREG (st.st_mode) || access (path, X_OK) != 0)
    goto bad;
  return g_steal_pointer (&path);
bad:
  g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED,
               "vibeos-dev-mcp, the tools a coding agent builds apps with, is not installed (%s): install the "
               "vibeos-sdk package", path);
  return NULL;
}

static gboolean
system_path (const char *path)
{
  return g_str_has_prefix (path, "/usr/") || g_str_has_prefix (path, "/opt/");
}

/* the gates every kind of session has: Vibe Dev mode on, and no other session running */
static gboolean
may_start (GError **error)
{
  check_dev_mode ();
  if (!S.enabled) {
    g_set_error_literal (error, DEVD_SESSION_ERROR, DEVD_SESSION_ERROR_DEV_MODE_OFF,
                         S.settings ? "Vibe Dev mode is off: turn it on in Vibe's settings to let a coding agent work "
                                      "on a project"
                                    : "Vibe Dev mode is not there (Vibe is not installed), so no coding agent starts");
    return FALSE;
  }
  if (running ()) {
    g_autoptr (GList) all = g_hash_table_get_values (S.sessions);

    for (GList *l = all; l; l = l->next) {
      Session *s = l->data;

      if (s->ended)
        continue;
      if (!strcmp (s->kind, KIND_AGENT))
        g_set_error (error, DEVD_SESSION_ERROR, DEVD_SESSION_ERROR_BUSY,
                     "a coding agent is working already (session %u, on %s): stop it, or wait for it to finish",
                     s->id, s->project);
      else
        g_set_error (error, DEVD_SESSION_ERROR, DEVD_SESSION_ERROR_BUSY,
                     "%s is being %s (session %u): stop it, or wait for it to finish", s->profile,
                     !strcmp (s->kind, KIND_INSTALL) ? "installed" : "signed in to", s->id);
      return FALSE;
    }
  }
  return devd_caps_check (error);
}

/* the agent's own home, made (0700) when it is not there; a link or a file is not one */
static char *
agent_home (const DevdProfile *p, GError **error)
{
  g_autofree char *home = devd_agent_home (p->id);
  GStatBuf st;

  if (g_lstat (home, &st) != 0 && errno == ENOENT && g_mkdir_with_parents (home, 0700) != 0) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "cannot make %s: %s", home, g_strerror (errno));
    return NULL;
  }
  if (g_lstat (home, &st) != 0 || !S_ISDIR (st.st_mode)) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "%s, %s's own home, is not a directory", home, p->name);
    return NULL;
  }
  return g_steal_pointer (&home);
}

/* its ProgramDirs that are there: read-only over its home (the sandbox refuses one with a link on the way) */
static GPtrArray *
program_dirs (const DevdProfile *p, const char *home)
{
  GPtrArray *a = g_ptr_array_new_with_free_func (g_free);

  for (guint i = 0; p->program_dirs[i]; i++) {
    g_autofree char *path = g_build_filename (home, p->program_dirs[i], NULL);
    GStatBuf st;

    if (g_lstat (path, &st) == 0)
      g_ptr_array_add (a, g_strdup (p->program_dirs[i]));
  }
  g_ptr_array_add (a, NULL);
  return a;
}

static GPtrArray *
strv (void)
{
  return g_ptr_array_new_with_free_func (g_free);
}

/* the session of `kind` made and started: `command` in its sandbox, with `home` as the home */
static guint
begin (const char *kind, const char *project, const DevdProfile *p, char **command, const char *home,
       GPtrArray *ro_home, GPtrArray *ro, GPtrArray *rw, const char *chdir, char **env, const char *const *calls,
       int timeout_s, gboolean terminal, GError **error)
{
  g_auto (GStrv) wrapped = NULL;
  Session *s;
  guint id;

  g_ptr_array_add (ro, NULL);
  g_ptr_array_add (rw, NULL);
  wrapped = devd_sandbox_wrap_session (command, home, (const char *const *) ro_home->pdata,
                                       (const char *const *) ro->pdata, (const char *const *) rw->pdata, chdir,
                                       (const char *const *) env, calls, error);
  if (!wrapped)
    return 0;
  if (!(id = devd_jobs_session (project, kind, wrapped, chdir ? chdir : home, timeout_s, terminal, error)))
    return 0;
  devd_db_session_add (id, kind, p->id, p->name, p->provider);
  devd_db_audit (!strcmp (kind, KIND_AGENT) ? "session" : kind, project, p->id);

  s = g_new0 (Session, 1);
  s->id = id;
  s->project = g_strdup (project);
  s->kind = g_strdup (kind);
  s->profile = g_strdup (p->id);
  s->links = g_ptr_array_new_with_free_func (g_free);
  s->carry = g_string_new (NULL);
  g_hash_table_insert (S.sessions, GUINT_TO_POINTER (id), s);
  if (S.events && S.events->session_changed)
    S.events->session_changed (id, "running", "", S.data);
  if (!S.output_id)
    S.output_id = g_timeout_add (OUTPUT_MS, on_output, NULL);
  devd_jobs_session_begin (id);
  /* (it may have ended already: it could not start) */
  s = g_hash_table_lookup (S.sessions, GUINT_TO_POINTER (id));
  if (s && !s->ended)
    s->group = devd_jobs_process_group (id);
  return id;
}

static char **
environment (const DevdProfile *p, const char *mcp)
{
  g_auto (GStrv) own = p ? devd_profile_environment (p, mcp ? mcp : "") : NULL;
  GStrvBuilder *b = g_strv_builder_new ();
  char **env;

  g_strv_builder_add (b, "NO_COLOR=1");
  if (own)
    g_strv_builder_addv (b, (const char **) own);
  env = g_strv_builder_end (b);
  g_strv_builder_unref (b);
  return env;
}

static gboolean
installed (const DevdProfile *p, const char *home, GError **error)
{
  g_autofree char *program = devd_profile_installed (p, home);

  if (!program)
    g_set_error (error, DEVD_SESSION_ERROR, DEVD_SESSION_ERROR_NOT_INSTALLED,
                 "%s is not installed: install it from Vibe (Vibe Dev mode), which installs it in a folder of its own",
                 p->name);
  return program != NULL;
}

guint
devd_sessions_start (const char *project, const char *profile, const char *prompt, GVariant *options, GError **error)
{
  /* devd's tools, by interface and on devd's object only: never Sessions */
  static const char *const calls[] = {
    "vibeos.Devd=vibeos.Devd1.Projects.*@/vibeos/Devd", "vibeos.Devd=vibeos.Devd1.Builds.*@/vibeos/Devd",
    "vibeos.Devd=vibeos.Devd1.Runtime.*@/vibeos/Devd", "vibeos.Devd=vibeos.Devd1.Packages.*@/vibeos/Devd",
    "vibeos.Devd=vibeos.Devd1.Sdk.*@/vibeos/Devd", "vibeos.Devd=vibeos.Devd1.Android.*@/vibeos/Devd", NULL,
  };
  g_autoptr (DevdProfile) p = NULL;
  g_autoptr (GPtrArray) ro_home = NULL;
  g_autoptr (GPtrArray) ro = strv ();
  g_autoptr (GPtrArray) rw = strv ();
  g_autofree char *dir = NULL;
  g_autofree char *home = NULL;
  g_autofree char *mcp = NULL;
  g_autofree char *text = NULL;
  g_auto (GStrv) command = NULL;
  g_auto (GStrv) env = NULL;
  gboolean continue_ = FALSE;

  check_dev_mode ();
  if (!S.enabled)
    return may_start (error);
  if (options)
    g_variant_lookup (options, "continue", "b", &continue_);
  if (!*prompt || strlen (prompt) > MAX_PROMPT) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS, "a prompt is 1 to %d bytes of text", MAX_PROMPT);
    return 0;
  }
  if (!(dir = devd_project_path (project, error)) || !(p = devd_profile_get (profile, error)))
    return 0;
  if (!may_start (error))
    return 0;
  if (continue_ && !p->continue_arguments) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS, "%s cannot go on with a conversation", p->name);
    return 0;
  }
  if (!(home = agent_home (p, error)) || !installed (p, home, error))
    return 0;
  if (p->signed_in[0] && !devd_profile_signed_in (p, home)) {
    g_set_error (error, DEVD_SESSION_ERROR, DEVD_SESSION_ERROR_NOT_SIGNED_IN,
                 "%s is not signed in: sign in to it from Vibe (Vibe Dev mode) first", p->name);
    return 0;
  }
  if (!(mcp = mcp_server (error)))
    return 0;

  ro_home = program_dirs (p, home);
  if (!system_path (mcp))
    g_ptr_array_add (ro, g_strdup (mcp));
  g_ptr_array_add (rw, g_strdup (dir));
  env = environment (p, mcp);
  /* what every session is told before the task: where the rules are and what "done" means. The project's AGENTS.md
   * says the same; an older project's copy may lack the newer parts, so the SDK's documents, which are current, are
   * named here. (A prompt is an argument of its own: this text does not start with "-".) */
  text = g_strconcat ("You are making a native app for VibeOS, a phone operating system, in the current directory. "
                      "Before you write code, read AGENTS.md here and the SDK documents ui.md and agents.md "
                      "(vibe_sdk_read), and look at how VibeOS's own apps are built "
                      "(https://github.com/pulpoff/vibeos/tree/main/apps) and use libvibeos's widgets "
                      "(/usr/include/vibeos-1/*.h) rather than plain GTK ones. The app must fit a phone (about 360 x "
                      "760 dp), be usable with a finger over the on-screen keyboard, follow the theme and keep its data "
                      "in the user's data directory. Every app has the \u22ee menu at the top right of its first screen with About in "
                      "it (vibeos_menu_append_about: the name, the icon and one line about the app). To base an app on an "
                      "existing Android app's interface and flow, read it first with the vibe_android_* tools; never tap, "
                      "type into or scroll a button that sends, pays, deletes or confirms something (it is refused anyway: "
                      "that is the user's to do themselves, in the Android app). Build and run it with the vibe_* tools, "
                      "look at the screenshot vibe_app_screenshot gives you, and fix every problem you find before you stop. "
                      "Finish with a short summary of what the app does and what you checked.\n\nThe task:\n",
                      prompt, NULL);
  command = devd_profile_command (p, text, mcp, continue_);
  return begin (KIND_AGENT, project, p, command, home, ro_home, ro, rw, dir, env, calls, session_timeout (), FALSE,
                error);
}

guint
devd_sessions_install (const char *profile, GVariant *options, GError **error)
{
  static const char *const no_calls[] = { NULL };
  g_autoptr (DevdProfile) p = NULL;
  g_autoptr (GPtrArray) none = strv ();
  g_autoptr (GPtrArray) ro = strv ();
  g_autoptr (GPtrArray) rw = strv ();
  g_autofree char *home = NULL;
  g_autofree char *agents = devd_agents_dir ();
  g_auto (GStrv) command = NULL;
  g_auto (GStrv) env = NULL;

  if (!(p = devd_profile_get (profile, error)) || !may_start (error))
    return 0;
  if (!(command = devd_profile_installer (p))) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_NOT_SUPPORTED, "%s has no installer", p->name);
    return 0;
  }
  if (!(home = agent_home (p, error)))
    return 0;
  /* the installer's own files (a script of the SDK's) */
  if (!system_path (agents))
    g_ptr_array_add (ro, g_strdup (agents));
  g_ptr_array_add (none, NULL);
  env = environment (NULL, NULL);
  return begin (KIND_INSTALL, "", p, command, home, none, ro, rw, NULL, env, no_calls, INSTALL_TIMEOUT_S, FALSE,
                error);
}

/* the one that started a sign-in left the bus: nobody is there to finish it */
static void
on_starter_gone (GDBusConnection *bus, const char *name, gpointer data)
{
  guint id = GPOINTER_TO_UINT (data);
  Session *s = S.sessions ? g_hash_table_lookup (S.sessions, data) : NULL;

  if (s && !s->ended && devd_jobs_is_running (id))
    devd_jobs_stop (id, "abandoned", NULL);
}

guint
devd_sessions_sign_in (const char *profile, GVariant *options, GDBusConnection *bus, const char *starter,
                       GError **error)
{
  static const char *const no_calls[] = { NULL };
  g_autoptr (DevdProfile) p = NULL;
  g_autoptr (GPtrArray) ro_home = NULL;
  g_autoptr (GPtrArray) ro = strv ();
  g_autoptr (GPtrArray) rw = strv ();
  g_autofree char *home = NULL;
  g_auto (GStrv) command = NULL;
  g_auto (GStrv) env = NULL;
  Session *s;
  guint id;

  if (!(p = devd_profile_get (profile, error)) || !may_start (error))
    return 0;
  if (!(command = devd_profile_sign_in (p))) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_NOT_SUPPORTED, "%s has no sign-in of its own", p->name);
    return 0;
  }
  if (!(home = agent_home (p, error)) || !installed (p, home, error))
    return 0;
  ro_home = program_dirs (p, home);
  env = environment (p, NULL);
  id = begin (KIND_SIGN_IN, "", p, command, home, ro_home, ro, rw, NULL, env, no_calls, SIGN_IN_TIMEOUT_S, TRUE,
              error);
  if (id && (s = g_hash_table_lookup (S.sessions, GUINT_TO_POINTER (id)))) {
    s->p = g_steal_pointer (&p);
    s->starter = g_strdup (starter);
    if (!s->ended && bus && starter)
      s->watch = g_bus_watch_name_on_connection (bus, starter, G_BUS_NAME_WATCHER_FLAGS_NONE, NULL, on_starter_gone,
                                                 GUINT_TO_POINTER (id), NULL);
  }
  return id;
}

gboolean
devd_sessions_may_see (guint session, const char *sender)
{
  g_autoptr (DevdSessionRow) row = devd_db_session_get (session);
  Session *s;

  if (!row || strcmp (row->kind, KIND_SIGN_IN) != 0)
    return TRUE;
  s = S.sessions ? g_hash_table_lookup (S.sessions, GUINT_TO_POINTER (session)) : NULL;
  return s && s->starter && sender && !strcmp (s->starter, sender);
}

gboolean
devd_sessions_input (guint session, const char *text, const char *sender, GError **error)
{
  Session *s = S.sessions ? g_hash_table_lookup (S.sessions, GUINT_TO_POINTER (session)) : NULL;

  if (s && !s->ended && !strcmp (s->kind, KIND_SIGN_IN) && !devd_sessions_may_see (session, sender)) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_ACCESS_DENIED,
                 "session %u is a sign-in that another program started: only it types into it", session);
    return FALSE;
  }
  if (!s || s->ended || strcmp (s->kind, KIND_SIGN_IN) != 0) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS,
                 "session %u is not a sign-in that is running: only a sign-in takes what is typed", session);
    return FALSE;
  }
  if (!*text || strlen (text) > MAX_TYPED || !g_utf8_validate (text, -1, NULL)) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS, "what is typed is 1 to %d bytes of text",
                 MAX_TYPED);
    return FALSE;
  }
  return devd_jobs_input (session, text, error);
}

gboolean
devd_sessions_stop (guint session, GError **error)
{
  g_autoptr (DevdSessionRow) row = devd_db_session_get (session);

  if (!row) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FILE_NOT_FOUND, "there is no session %u", session);
    return FALSE;
  }
  if (devd_jobs_is_running (session))
    devd_jobs_stop (session, "user", NULL);
  return TRUE;
}

gboolean
devd_sessions_is_session (guint job)
{
  g_autoptr (DevdSessionRow) row = devd_db_session_get (job);

  return row != NULL;
}

/* ---- its end ---- */

static void
forget_ended (void)
{
  while (g_queue_get_length (&S.ended) > KEEP_ENDED) {
    gpointer id = g_queue_pop_head (&S.ended);

    g_hash_table_remove (S.sessions, id);
  }
}

void
devd_sessions_job_completed (guint job, const char *state)
{
  Session *s = S.sessions ? g_hash_table_lookup (S.sessions, GUINT_TO_POINTER (job)) : NULL;
  g_autoptr (DevdSessionRow) row = NULL;
  guint64 size;

  if (!s || s->ended)
    return;
  s->ended = TRUE;
  if (s->watch)
    g_bus_unwatch_name (s->watch);
  s->watch = 0;
  if (!strcmp (s->kind, KIND_SIGN_IN)) {
    scan_links (s);
    scan_code (s);
  }
  g_queue_push_tail (&S.ended, GUINT_TO_POINTER (job));
  size = devd_jobs_log_size (job);
  if (size != s->size && S.events && S.events->session_output)
    S.events->session_output (job, size, S.data);
  s->size = size;
  row = devd_db_session_get (job);
  if (S.events && S.events->session_changed)
    S.events->session_changed (job, state, row ? row->stopped_by : "", S.data);
  forget_ended ();
}

/* ---- what is asked of one ---- */

static GVariant *
info (guint id, const char *sender)
{
  g_autoptr (DevdSessionRow) row = devd_db_session_get (id);
  g_autoptr (DevdJobRow) job = row ? devd_db_job_get (id) : NULL;
  GVariantBuilder b;

  if (!job)
    return NULL;
  g_variant_builder_init (&b, G_VARIANT_TYPE ("a{sv}"));
  add (&b, "id", g_variant_new_uint32 (id));
  add (&b, "kind", g_variant_new_string (row->kind));
  add (&b, "project", g_variant_new_string (job->project));
  add (&b, "profile", g_variant_new_string (row->profile));
  add (&b, "name", g_variant_new_string (row->name));
  add (&b, "provider", g_variant_new_string (row->provider));
  /* (queued only for the moment between being made and being started) */
  add (&b, "state", g_variant_new_string (!strcmp (job->state, "queued") ? "running" : job->state));
  add (&b, "stopped-by", g_variant_new_string (row->stopped_by));
  add (&b, "message", g_variant_new_string (row->message));
  add (&b, "exit-status", g_variant_new_int32 (job->exit_status));
  add (&b, "started", g_variant_new_int64 (job->started));
  add (&b, "finished", g_variant_new_int64 (job->finished));
  add (&b, "output-size", g_variant_new_uint64 (devd_jobs_log_size (id)));
  {
    Session *s = S.sessions ? g_hash_table_lookup (S.sessions, GUINT_TO_POINTER (id)) : NULL;
    gboolean own = devd_sessions_may_see (id, sender);
    GVariantBuilder links;

    /* a sign-in's links and code are its starter's only */
    g_variant_builder_init (&links, G_VARIANT_TYPE ("as"));
    for (guint i = 0; own && s && s->links && i < s->links->len; i++)
      g_variant_builder_add (&links, "s", (const char *) s->links->pdata[i]);
    add (&b, "links", g_variant_builder_end (&links));
    add (&b, "code", g_variant_new_string (own && s && s->code ? s->code : ""));
  }
  return g_variant_builder_end (&b);
}

GVariant *
devd_sessions_info (guint session, const char *sender, GError **error)
{
  GVariant *v;

  if (!devd_sessions_may_see (session, sender)) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_ACCESS_DENIED,
                 "session %u is a sign-in that another program started: only it sees it", session);
    return NULL;
  }
  v = info (session, sender);
  if (!v)
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FILE_NOT_FOUND, "there is no session %u", session);
  return v;
}

GVariant *
devd_sessions_list (const char *project, const char *sender)
{
  g_autoptr (GArray) ids = devd_db_sessions_of (project && *project ? project : NULL, LIST_LIMIT);
  GVariantBuilder b;

  g_variant_builder_init (&b, G_VARIANT_TYPE ("aa{sv}"));
  for (guint i = 0; i < ids->len; i++) {
    GVariant *v = info (g_array_index (ids, guint, i), sender);

    if (v)
      g_variant_builder_add_value (&b, v);
  }
  return g_variant_builder_end (&b);
}

/* ---- who is calling ---- */

static Session *
session_of_group (pid_t group)
{
  GHashTableIter it;
  Session *s;

  if (group <= 1 || !S.sessions)
    return NULL;
  g_hash_table_iter_init (&it, S.sessions);
  while (g_hash_table_iter_next (&it, NULL, (gpointer *) &s))
    if (s->group == group)
      return s;
  return NULL;
}

/* A session's calls come through its bus filter, xdg-dbus-proxy, which vibeos-sandbox started in the session's
 * process group (the job's: devd made it a group of its own); nothing in the sandbox can move it out of that group. */
guint
devd_sessions_caller (GDBusConnection *bus, const char *sender, char **project, gboolean *ended)
{
  gpointer cached;
  Session *s;
  guint id;

  *project = NULL;
  *ended = FALSE;
  if (!sender || !S.callers)
    return G_MAXUINT;
  if (g_hash_table_lookup_extended (S.callers, sender, NULL, &cached)) {
    id = GPOINTER_TO_UINT (cached);
    if (!id)
      return 0;
    s = g_hash_table_lookup (S.sessions, GUINT_TO_POINTER (id));
  } else {
    g_autoptr (GVariant) reply = g_dbus_connection_call_sync (bus, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                                              "org.freedesktop.DBus", "GetConnectionUnixProcessID",
                                                              g_variant_new ("(s)", sender), G_VARIANT_TYPE ("(u)"),
                                                              G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL);
    guint32 pid = 0;
    pid_t group;

    if (!reply)
      return G_MAXUINT;
    g_variant_get (reply, "(u)", &pid);
    group = pid > 0 ? getpgid ((pid_t) pid) : -1;
    if (group < 0)
      return G_MAXUINT;
    s = session_of_group (group);
    if (g_hash_table_size (S.callers) >= MAX_CALLERS) {
      /* the ones of no session go; a session's would be found again by its group, which an ended session keeps */
      GHashTableIter it;

      g_hash_table_iter_init (&it, S.callers);
      while (g_hash_table_iter_next (&it, NULL, &cached))
        if (!cached)
          g_hash_table_iter_remove (&it);
    }
    g_hash_table_insert (S.callers, g_strdup (sender), GUINT_TO_POINTER (s ? s->id : 0));
    if (!s)
      return 0;
    id = s->id;
  }
  /* a session that ended long ago is forgotten: still a session's caller, and refused */
  *ended = !s || s->ended;
  *project = s ? g_strdup (s->project) : NULL;
  return id;
}
