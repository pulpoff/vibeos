/* Which app a socket's traffic is: see du-apps.h. */
#include "du-apps.h"
#include "du-store.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#define DEPTH_MAX     24        /* processes up a chain */
#define GONE_KEPT     2048      /* processes gone, still remembered (a socket a dead parent left to its child) */
#define REFRESH_US    (10 * G_USEC_PER_SEC)

/* the processes that start everything: an app is never one of them, and a chain stops there */
static const char *const STARTERS[] = {
  "systemd", "dbus-daemon", "dbus-broker", "dbus-broker-launch", "gnome-shell", "gnome-session", "gnome-session-binary",
  "gnome-session-service", "kthreadd", "init", "gdm-wayland-session", "gdm-session-worker", NULL,
};
/* programs that run another program, which is then the one that tells the app */
static const char *const INTERPRETERS[] = {
  "python3", "python", "gjs", "gjs-console", "sh", "bash", "dash", "perl", "node", "nodejs", "ruby", "lua", "lua5.4",
  NULL,
};
static const char *const BIN_DIRS[] = { "/usr/local/sbin", "/usr/local/bin", "/usr/sbin", "/usr/bin", "/sbin", "/bin",
                                        "/usr/libexec", "/usr/games", NULL };

typedef struct {
  char *app;
  int   rank;     /* lower is better: 0 a D-Bus service's, 1 a desktop file shown in the lists, 2 one hidden */
} Hit;

typedef struct {
  guint64  start;           /* /proc/PID/stat's start time: a pid used again is another process */
  char    *app;             /* NULL: no app's (the system's) */
  gboolean gone;
} Proc;

struct _DuApps {
  char       *proc, *cgroups;
  char      **data_dirs;
  /* the index of the apps */
  GHashTable *by_path;      /* a program's absolute path -> Hit */
  GHashTable *by_base;      /* a program's file name -> Hit */
  GHashTable *by_unit;      /* a systemd unit's name -> app id */
  GHashTable *by_bus;       /* a D-Bus name -> app id */
  GHashTable *desktop_ids;  /* id -> GINT_TO_POINTER (1 shown, 2 hidden) */
  char       *signature;    /* the folders' times when the index was made */
  gint64      checked;      /* when they were last looked at */
  /* what was seen */
  GHashTable *procs;        /* pid -> Proc */
  GQueue      gone;         /* pids gone, oldest first */
  GHashTable *cgroup_paths; /* cgroup id -> its path */
  gboolean    scanned;      /* the control groups were walked since the last forget_gone */
};

static void
hit_free (Hit *h)
{
  g_free (h->app);
  g_free (h);
}

static void
proc_free (Proc *p)
{
  g_free (p->app);
  g_free (p);
}

static gboolean
in_list (const char *const *list, const char *s)
{
  for (guint i = 0; list[i]; i++)
    if (!strcmp (list[i], s))
      return TRUE;
  return FALSE;
}

/* ---- the index ---- */

static void
hit_put (GHashTable *t, const char *key, const char *app, int rank)
{
  Hit *h = g_hash_table_lookup (t, key);
  if (h && (h->rank < rank || (h->rank == rank && (strlen (h->app) < strlen (app) ||
                                                    (strlen (h->app) == strlen (app) && strcmp (h->app, app) <= 0)))))
    return;
  h = g_new0 (Hit, 1);
  h->app = g_strdup (app);
  h->rank = rank;
  g_hash_table_insert (t, g_strdup (key), h);
}

static char *
find_program (const char *name)
{
  if (g_path_is_absolute (name))
    return g_strdup (name);
  for (guint i = 0; BIN_DIRS[i]; i++) {
    g_autofree char *p = g_build_filename (BIN_DIRS[i], name, NULL);
    if (g_file_test (p, G_FILE_TEST_IS_EXECUTABLE))
      return g_steal_pointer (&p);
  }
  return g_strdup (name);
}

/* the program that tells the app in a command line: past env and its settings, the script an interpreter runs */
static const char *
argv_program (char **argv)
{
  guint i = 0;
  if (!argv || !argv[0])
    return NULL;
  g_autofree char *base0 = g_path_get_basename (argv[0]);
  if (!strcmp (base0, "env"))
    for (i = 1; argv[i] && (strchr (argv[i], '=') || argv[i][0] == '-'); i++)
      ;
  if (!argv[i])
    return NULL;
  g_autofree char *base = g_path_get_basename (argv[i]);
  if (in_list (INTERPRETERS, base) || g_str_has_prefix (base, "python3.")) {
    for (guint j = i + 1; argv[j]; j++) {
      if (argv[j][0] == '-')
        continue;
      return argv[j];
    }
  }
  return argv[i];
}

static void
index_exec (DuApps *a, const char *exec, const char *app, int rank)
{
  g_auto (GStrv) argv = NULL;
  if (!exec || !g_shell_parse_argv (exec, NULL, &argv, NULL))
    return;
  const char *prog = argv_program (argv);
  if (!prog || prog[0] == '%')
    return;
  g_autofree char *path = find_program (prog);
  g_autofree char *base = g_path_get_basename (prog);
  if (g_path_is_absolute (path))
    hit_put (a->by_path, path, app, rank);
  hit_put (a->by_base, base, app, rank);
}

/* the desktop id a D-Bus name is the app of: the same, or the longest one it starts with ("vibeos.Dialer.Calls" is
 * the Phone's) */
static char *
bus_app (DuApps *a, const char *name)
{
  if (g_hash_table_contains (a->desktop_ids, name))
    return g_strdup (name);
  g_autofree char *n = g_strdup (name);
  char *dot;
  while ((dot = strrchr (n, '.'))) {
    *dot = '\0';
    if (g_hash_table_contains (a->desktop_ids, n))
      return g_strdup (n);
  }
  return NULL;
}

static void
read_desktop_dir (DuApps *a, const char *dir, const char *prefix, GHashTable *seen, GPtrArray *files)
{
  g_autoptr (GDir) d = g_dir_open (dir, 0, NULL);
  const char *name;
  while (d && (name = g_dir_read_name (d))) {
    g_autofree char *path = g_build_filename (dir, name, NULL);
    if (g_file_test (path, G_FILE_TEST_IS_DIR)) {
      g_autofree char *sub = g_strconcat (prefix, name, "-", NULL);
      read_desktop_dir (a, path, sub, seen, files);
      continue;
    }
    if (!g_str_has_suffix (name, ".desktop"))
      continue;
    char *id = g_strndup (name, strlen (name) - strlen (".desktop"));
    char *full = g_strconcat (prefix, id, NULL);
    g_free (id);
    /* the first data directory with the id wins (the user's own over the system's) */
    if (g_hash_table_contains (seen, full)) {
      g_free (full);
      continue;
    }
    g_hash_table_add (seen, full);
    g_ptr_array_add (files, g_strdup (full));
    g_ptr_array_add (files, g_steal_pointer (&path));
  }
}

static char *
folders_signature (DuApps *a)
{
  GString *s = g_string_new (NULL);
  for (guint i = 0; a->data_dirs && a->data_dirs[i]; i++)
    for (guint k = 0; k < 2; k++) {
      g_autofree char *dir = g_build_filename (a->data_dirs[i], k ? "dbus-1/services" : "applications", NULL);
      struct stat st;
      if (stat (dir, &st) == 0)
        g_string_append_printf (s, "%s:%lld.%ld;", dir, (long long) st.st_mtim.tv_sec, st.st_mtim.tv_nsec);
    }
  return g_string_free (s, FALSE);
}

static void
index_build (DuApps *a)
{
  g_hash_table_remove_all (a->by_path);
  g_hash_table_remove_all (a->by_base);
  g_hash_table_remove_all (a->by_unit);
  g_hash_table_remove_all (a->by_bus);
  g_hash_table_remove_all (a->desktop_ids);

  g_autoptr (GHashTable) seen = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  g_autoptr (GPtrArray) files = g_ptr_array_new_with_free_func (g_free);
  for (guint i = 0; a->data_dirs && a->data_dirs[i]; i++) {
    g_autofree char *dir = g_build_filename (a->data_dirs[i], "applications", NULL);
    read_desktop_dir (a, dir, "", seen, files);
  }
  for (guint i = 0; i + 1 < files->len; i += 2) {
    const char *id = files->pdata[i], *path = files->pdata[i + 1];
    g_autoptr (GKeyFile) k = g_key_file_new ();
    if (!g_key_file_load_from_file (k, path, G_KEY_FILE_NONE, NULL))
      continue;
    gboolean hidden = g_key_file_get_boolean (k, G_KEY_FILE_DESKTOP_GROUP, "NoDisplay", NULL) ||
                      g_key_file_get_boolean (k, G_KEY_FILE_DESKTOP_GROUP, "Hidden", NULL);
    g_hash_table_insert (a->desktop_ids, g_strdup (id), GINT_TO_POINTER (hidden ? 2 : 1));
    g_autofree char *exec = g_key_file_get_string (k, G_KEY_FILE_DESKTOP_GROUP, "Exec", NULL);
    index_exec (a, exec, id, hidden ? 2 : 1);
  }
  g_hash_table_remove_all (seen);
  for (guint i = 0; a->data_dirs && a->data_dirs[i]; i++) {
    g_autofree char *dir = g_build_filename (a->data_dirs[i], "dbus-1", "services", NULL);
    g_autoptr (GDir) d = g_dir_open (dir, 0, NULL);
    const char *name;
    while (d && (name = g_dir_read_name (d))) {
      if (!g_str_has_suffix (name, ".service") || g_hash_table_contains (seen, name))
        continue;
      g_hash_table_add (seen, g_strdup (name));
      g_autofree char *path = g_build_filename (dir, name, NULL);
      g_autoptr (GKeyFile) k = g_key_file_new ();
      if (!g_key_file_load_from_file (k, path, G_KEY_FILE_NONE, NULL))
        continue;
      g_autofree char *bus = g_key_file_get_string (k, "D-BUS Service", "Name", NULL);
      g_autofree char *app = bus ? bus_app (a, bus) : NULL;
      if (!app)
        continue;
      g_hash_table_insert (a->by_bus, g_strdup (bus), g_strdup (app));
      g_autofree char *exec = g_key_file_get_string (k, "D-BUS Service", "Exec", NULL);
      /* an app's own D-Bus name over the other services it has (vibeos.Dialer.Calls is the Phone's too) */
      index_exec (a, exec, app, strcmp (bus, app) ? 1 : 0);
      g_autofree char *unit = g_key_file_get_string (k, "D-BUS Service", "SystemdService", NULL);
      if (unit)
        g_hash_table_insert (a->by_unit, g_strdup (unit), g_strdup (app));
    }
  }
}

static void
index_check (DuApps *a)
{
  gint64 now = g_get_monotonic_time ();
  if (a->signature && now - a->checked < REFRESH_US)
    return;
  a->checked = now;
  g_autofree char *sig = folders_signature (a);
  if (!g_strcmp0 (sig, a->signature))
    return;
  g_free (a->signature);
  a->signature = g_steal_pointer (&sig);
  index_build (a);
}

DuApps *
du_apps_new (const char *proc, const char *cgroups, const char *const *data_dirs)
{
  DuApps *a = g_new0 (DuApps, 1);
  a->proc = g_strdup (proc);
  a->cgroups = g_strdup (cgroups);
  a->data_dirs = g_strdupv ((char **) data_dirs);
  a->by_path = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, (GDestroyNotify) hit_free);
  a->by_base = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, (GDestroyNotify) hit_free);
  a->by_unit = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
  a->by_bus = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
  a->desktop_ids = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  a->procs = g_hash_table_new_full (NULL, NULL, NULL, (GDestroyNotify) proc_free);
  a->cgroup_paths = g_hash_table_new_full (g_int64_hash, g_int64_equal, g_free, g_free);
  g_queue_init (&a->gone);
  return a;
}

void
du_apps_free (DuApps *a)
{
  if (!a)
    return;
  g_hash_table_unref (a->by_path);
  g_hash_table_unref (a->by_base);
  g_hash_table_unref (a->by_unit);
  g_hash_table_unref (a->by_bus);
  g_hash_table_unref (a->desktop_ids);
  g_hash_table_unref (a->procs);
  g_hash_table_unref (a->cgroup_paths);
  g_queue_clear (&a->gone);
  g_strfreev (a->data_dirs);
  g_free (a->signature);
  g_free (a->proc);
  g_free (a->cgroups);
  g_free (a);
}

void
du_apps_set_data_dirs (DuApps *a, const char *const *data_dirs)
{
  g_strfreev (a->data_dirs);
  a->data_dirs = g_strdupv ((char **) data_dirs);
  g_clear_pointer (&a->signature, g_free);
}

/* ---- control groups ---- */

/* systemd's \xNN escapes undone */
static char *
unescape (const char *s, gsize len)
{
  GString *out = g_string_sized_new (len);
  for (gsize i = 0; i < len; i++) {
    if (s[i] == '\\' && i + 3 < len && s[i + 1] == 'x' && g_ascii_isxdigit (s[i + 2]) && g_ascii_isxdigit (s[i + 3])) {
      g_string_append_c (out, (char) (g_ascii_xdigit_value (s[i + 2]) * 16 + g_ascii_xdigit_value (s[i + 3])));
      i += 3;
    } else {
      g_string_append_c (out, s[i]);
    }
  }
  return g_string_free (out, FALSE);
}

/* "[LAUNCHER-]ID": the id; the parts are split at an unescaped "-" (systemd writes an id's own as \x2d) */
static char *
launcher_id (const char *s, gsize len)
{
  const char *dash = memchr (s, '-', len);
  if (dash && !memchr (dash + 1, '-', len - (gsize) (dash + 1 - s)))
    return unescape (dash + 1, len - (gsize) (dash + 1 - s));
  if (dash)
    return NULL;
  return unescape (s, len);
}

char *
du_apps_cgroup_app (const char *path)
{
  const char *name = path ? strrchr (path, '/') : NULL;
  name = name ? name + 1 : path;
  if (!name || !g_str_has_prefix (name, "app-"))
    return NULL;
  const char *rest = name + strlen ("app-");
  if (g_str_has_suffix (rest, ".scope")) {
    /* app-[LAUNCHER-]ID-RANDOM.scope */
    gsize len = strlen (rest) - strlen (".scope");
    const char *dash = NULL;
    for (gsize i = len; i-- > 0;)
      if (rest[i] == '-') {
        dash = rest + i;
        break;
      }
    if (!dash || dash == rest)
      return NULL;
    return launcher_id (rest, (gsize) (dash - rest));
  }
  if (g_str_has_suffix (rest, ".service")) {
    /* app-[LAUNCHER-]ID[@RANDOM].service */
    gsize len = strlen (rest) - strlen (".service");
    const char *at = memchr (rest, '@', len);
    return launcher_id (rest, at ? (gsize) (at - rest) : len);
  }
  return NULL;
}

/* the app a control group's path is the app's, through the index for the units */
static char *
cgroup_path_app (DuApps *a, const char *path)
{
  char *app = du_apps_cgroup_app (path);
  if (app)
    return app;
  const char *name = strrchr (path, '/');
  name = name ? name + 1 : path;
  /* dbus-broker's: dbus-:1.2-org.gnome.Maps@0.service */
  if (g_str_has_prefix (name, "dbus-:") && g_str_has_suffix (name, ".service")) {
    const char *bus = strchr (name + strlen ("dbus-:"), '-');
    const char *at = bus ? strrchr (bus, '@') : NULL;
    if (bus && at) {
      g_autofree char *n = unescape (bus + 1, (gsize) (at - bus - 1));
      const char *mapped = g_hash_table_lookup (a->by_bus, n);
      return mapped ? g_strdup (mapped) : bus_app (a, n);
    }
  }
  /* an app's own user unit (its D-Bus service file's SystemdService=) */
  if (strstr (path, "/user@")) {
    const char *mapped = g_hash_table_lookup (a->by_unit, name);
    if (mapped)
      return g_strdup (mapped);
  }
  return NULL;
}

/* the Android container's control groups (Waydroid's LXC, or a machine) */
static gboolean
container_path (const char *path)
{
  return g_str_has_prefix (path, "/lxc.payload") || g_str_has_prefix (path, "/machine.slice") ||
         strstr (path, "waydroid") != NULL;
}

static void
note_cgroup (DuApps *a, const char *path)
{
  g_autofree char *dir = g_build_filename (a->cgroups, path, NULL);
  struct stat st;
  if (stat (dir, &st) < 0)
    return;
  guint64 id = st.st_ino;
  if (!g_hash_table_contains (a->cgroup_paths, &id))
    g_hash_table_insert (a->cgroup_paths, g_memdup2 (&id, sizeof (id)), g_strdup (path));
}

static void
scan_cgroups (DuApps *a, const char *rel, int depth)
{
  g_autofree char *dir = g_build_filename (a->cgroups, rel, NULL);
  g_autoptr (GDir) d = g_dir_open (dir, 0, NULL);
  const char *name;
  note_cgroup (a, rel);
  while (d && depth < 16 && (name = g_dir_read_name (d))) {
    g_autofree char *p = g_build_filename (dir, name, NULL);
    struct stat st;
    if (lstat (p, &st) < 0 || !S_ISDIR (st.st_mode))
      continue;
    g_autofree char *sub = g_build_filename (rel, name, NULL);
    scan_cgroups (a, sub, depth + 1);
  }
}

static const char *
cgroup_path (DuApps *a, guint64 id)
{
  const char *p = g_hash_table_lookup (a->cgroup_paths, &id);
  if (!p && !a->scanned) {
    a->scanned = TRUE;
    scan_cgroups (a, "/", 0);
    p = g_hash_table_lookup (a->cgroup_paths, &id);
  }
  return p;
}

/* ---- processes ---- */

static gboolean
read_stat (DuApps *a, guint32 pid, guint32 *ppid, guint64 *start)
{
  g_autofree char *path = g_strdup_printf ("%s/%u/stat", a->proc, pid);
  g_autofree char *text = NULL;
  if (!g_file_get_contents (path, &text, NULL, NULL))
    return FALSE;
  const char *close = strrchr (text, ')');
  if (!close)
    return FALSE;
  g_auto (GStrv) f = g_strsplit (close + 2, " ", 0);
  /* after the name: state, ppid, ... and the start time 22nd of all */
  if (g_strv_length (f) < 20)
    return FALSE;
  *ppid = (guint32) g_ascii_strtoull (f[1], NULL, 10);
  *start = g_ascii_strtoull (f[19], NULL, 10);
  return TRUE;
}

static char **
read_cmdline (DuApps *a, guint32 pid)
{
  g_autofree char *path = g_strdup_printf ("%s/%u/cmdline", a->proc, pid);
  g_autofree char *text = NULL;
  gsize len = 0;
  if (!g_file_get_contents (path, &text, &len, NULL) || !len)
    return NULL;
  GPtrArray *argv = g_ptr_array_new ();
  for (gsize i = 0; i < len;) {
    gsize n = strnlen (text + i, len - i);
    g_ptr_array_add (argv, g_strndup (text + i, n));
    i += n + 1;
  }
  g_ptr_array_add (argv, NULL);
  return (char **) g_ptr_array_free (argv, FALSE);
}

static char *
read_cgroup (DuApps *a, guint32 pid)
{
  g_autofree char *path = g_strdup_printf ("%s/%u/cgroup", a->proc, pid);
  g_autofree char *text = NULL;
  if (!g_file_get_contents (path, &text, NULL, NULL))
    return NULL;
  g_auto (GStrv) lines = g_strsplit (text, "\n", -1);
  for (guint i = 0; lines[i]; i++)
    if (g_str_has_prefix (lines[i], "0::"))
      return g_strdup (lines[i] + 3);
  return NULL;
}

/* "vibeos-sandbox run [--OPTION [VALUE]]... ID -- COMMAND": ID */
static char *
sandbox_app (char **argv)
{
  g_autofree char *base = g_path_get_basename (argv[0]);
  if (strcmp (base, "vibeos-sandbox") || !argv[1] || strcmp (argv[1], "run"))
    return NULL;
  static const char *const WITH_VALUE[] = { "--ro-bind", "--declared", "--usb", "--chdir", NULL };
  for (guint i = 2; argv[i]; i++) {
    if (!strcmp (argv[i], "--"))
      return NULL;
    if (argv[i][0] == '-') {
      if (in_list (WITH_VALUE, argv[i]) && argv[i + 1])
        i++;
      continue;
    }
    return g_strdup (argv[i]);
  }
  return NULL;
}

static char *
program_app (DuApps *a, char **argv)
{
  char *sandboxed = sandbox_app (argv);
  if (sandboxed)
    return sandboxed;
  const char *prog = argv_program (argv);
  if (!prog)
    return NULL;
  Hit *h = g_hash_table_lookup (a->by_path, prog);
  if (!h && !g_path_is_absolute (prog)) {
    g_autofree char *path = find_program (prog);
    h = g_hash_table_lookup (a->by_path, path);
  }
  if (!h) {
    g_autofree char *base = g_path_get_basename (prog);
    h = g_hash_table_lookup (a->by_base, base);
  }
  return h ? g_strdup (h->app) : NULL;
}

/* whose process @pid is: an app id, or NULL for none; FALSE if it is not there */
static gboolean
look_at (DuApps *a, guint32 pid, guint64 *start, char **app)
{
  guint32 ppid;
  *app = NULL;
  if (!read_stat (a, pid, &ppid, start))
    return FALSE;
  g_autofree char *cg = read_cgroup (a, pid);
  if (cg) {
    note_cgroup (a, cg);
    *app = cgroup_path_app (a, cg);
    if (*app)
      return TRUE;
  }
  guint32 p = pid;
  for (int depth = 0; depth < DEPTH_MAX && p > 1; depth++) {
    g_auto (GStrv) argv = read_cmdline (a, p);
    guint64 s;
    if (!argv || !argv[0])
      break;
    g_autofree char *base = g_path_get_basename (argv[0]);
    if (in_list (STARTERS, base))
      break;
    *app = program_app (a, argv);
    if (*app)
      return TRUE;
    if (!read_stat (a, p, &ppid, &s))
      break;
    p = ppid;
  }
  return TRUE;
}

static Proc *
proc_note (DuApps *a, guint32 pid)
{
  guint64 start;
  char *app;
  if (!look_at (a, pid, &start, &app))
    return NULL;
  Proc *p = g_new0 (Proc, 1);
  p->start = start;
  p->app = app;
  g_hash_table_insert (a->procs, GUINT_TO_POINTER (pid), p);
  return p;
}

void
du_apps_note_process (DuApps *a, guint32 pid)
{
  if (!pid)
    return;
  index_check (a);
  proc_note (a, pid);
}

const char *
du_apps_resolve (DuApps *a, guint64 cgroup, guint32 pid)
{
  index_check (a);
  const char *path = cgroup_path (a, cgroup);
  g_autofree char *cg_app = path ? cgroup_path_app (a, path) : NULL;
  if (cg_app) {
    /* an interned copy: the caller does not free it */
    return g_intern_string (cg_app);
  }
  if (path && container_path (path))
    return DU_APP_ANDROID;
  if (pid) {
    Proc *p = g_hash_table_lookup (a->procs, GUINT_TO_POINTER (pid));
    if (p && !p->gone) {
      /* the same process still? */
      guint32 ppid;
      guint64 start;
      if (!read_stat (a, pid, &ppid, &start)) {
        p->gone = TRUE;
        g_queue_push_tail (&a->gone, GUINT_TO_POINTER (pid));
      } else if (start != p->start) {
        p = proc_note (a, pid);
      }
    } else if (!p) {
      p = proc_note (a, pid);
    }
    if (p)
      return p->app ? g_intern_string (p->app) : DU_APP_SYSTEM;
  }
  /* not known: a process in a user's control group was an app's, most likely (dbus-daemon's own and the shell's do
   * little of their own); the system's elsewhere */
  if (path && g_str_has_prefix (path, "/user.slice/") && strstr (path, "/user@"))
    return DU_APP_OTHER;
  return DU_APP_SYSTEM;
}

void
du_apps_forget_gone (DuApps *a)
{
  a->scanned = FALSE;
  while (g_queue_get_length (&a->gone) > GONE_KEPT) {
    guint32 pid = GPOINTER_TO_UINT (g_queue_pop_head (&a->gone));
    Proc *p = g_hash_table_lookup (a->procs, GUINT_TO_POINTER (pid));
    if (p && p->gone)
      g_hash_table_remove (a->procs, GUINT_TO_POINTER (pid));
  }
  /* the processes noted but never resolved since, and gone: marked, to be forgotten in time */
  GHashTableIter it;
  gpointer key;
  Proc *p;
  g_hash_table_iter_init (&it, a->procs);
  while (g_hash_table_iter_next (&it, &key, (gpointer *) &p)) {
    if (p->gone)
      continue;
    g_autofree char *dir = g_strdup_printf ("%s/%u", a->proc, GPOINTER_TO_UINT (key));
    if (!g_file_test (dir, G_FILE_TEST_IS_DIR)) {
      p->gone = TRUE;
      g_queue_push_tail (&a->gone, key);
    }
  }
}
