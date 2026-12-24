/* The developer's sandbox (vs-dev.h) */
#define _GNU_SOURCE
#include "vs-dev.h"
#include "vs-seccomp.h"

#include <gio/gio.h>
#include <glib-unix.h>
#include <glib/gstdio.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <linux/openat2.h>

#define DEFAULT_MAX_FILE (G_GINT64_CONSTANT (4) << 30)

static void
add (GPtrArray *a, const char *s)
{
  g_ptr_array_add (a, g_strdup (s));
}

static void
add3 (GPtrArray *a, const char *x, const char *y, const char *z)
{
  add (a, x);
  add (a, y);
  add (a, z);
}

/* ---- paths ---- */

gboolean
vs_dev_path_ok (const char *path)
{
  g_auto (GStrv) parts = NULL;
  static const char *const own[] = { "/proc", "/dev", "/sys", "/run", NULL };

  if (!path || path[0] != '/' || !path[1] || strlen (path) > 4000)
    return FALSE;
  for (const char *c = path; *c; c++)
    if ((guchar) *c < 0x20 || *c == 0x7f)
      return FALSE;
  if (g_str_has_suffix (path, "/"))
    return FALSE;
  parts = g_strsplit (path + 1, "/", -1);
  for (int i = 0; parts[i]; i++)
    if (!*parts[i] || !strcmp (parts[i], ".") || !strcmp (parts[i], ".."))
      return FALSE;
  for (int i = 0; own[i]; i++)
    if (!strcmp (path, own[i]) || (g_str_has_prefix (path, own[i]) && path[strlen (own[i])] == '/'))
      return FALSE;
  return TRUE;
}

GPtrArray *
vs_dev_host_root (void)
{
  GPtrArray *root = g_ptr_array_new_with_free_func (g_free);
  static const char *const top[] = { "/bin", "/sbin", "/lib", "/lib64", "/lib32", "/libx32", NULL };

  for (guint i = 0; top[i]; i++) {
    if (g_file_test (top[i], G_FILE_TEST_IS_SYMLINK)) {
      g_ptr_array_add (root, g_strdup (top[i]));
      g_ptr_array_add (root, g_file_read_link (top[i], NULL));
    } else if (g_file_test (top[i], G_FILE_TEST_IS_DIR)) {
      g_ptr_array_add (root, g_strdup (top[i]));
      g_ptr_array_add (root, g_strdup (""));
    }
  }
  g_ptr_array_add (root, NULL);
  return root;
}

/* ---- the environment ---- */

static const char *const pass_names[] = {
  "LANG", "LANGUAGE", "TZ", "TERM", "COLORTERM", "PKG_CONFIG_PATH", "LD_LIBRARY_PATH", "CC", "CXX", "CFLAGS",
  "CXXFLAGS", "CPPFLAGS", "LDFLAGS", "NINJA_STATUS", NULL,
};

static void
env_set (GPtrArray *env, const char *name, const char *value)
{
  g_ptr_array_add (env, g_strconcat (name, "=", value, NULL));
}

GPtrArray *
vs_dev_env (const VsDevSandbox *sb)
{
  GPtrArray *env = g_ptr_array_new_with_free_func (g_free);
  g_autofree char *user = g_path_get_basename (sb->home);

  for (guint i = 0; sb->env && sb->env[i]; i++) {
    const char *eq = strchr (sb->env[i], '=');
    g_autofree char *name = eq ? g_strndup (sb->env[i], eq - sb->env[i]) : NULL;

    if (name && (g_strv_contains (pass_names, name) || g_str_has_prefix (name, "LC_")))
      add (env, sb->env[i]);
  }
  env_set (env, "HOME", sb->home);
  env_set (env, "USER", user);
  env_set (env, "LOGNAME", user);
  env_set (env, "SHELL", "/bin/sh");
  env_set (env, "PATH", "/usr/local/bin:/usr/bin:/bin");
  env_set (env, "TMPDIR", "/tmp");
  /* the caller's settings (--setenv) over what was passed on: one of each name */
  for (guint i = 0; sb->setenv && sb->setenv[i]; i++) {
    const char *eq = strchr (sb->setenv[i], '=');
    g_autofree char *prefix = eq ? g_strndup (sb->setenv[i], eq - sb->setenv[i] + 1) : NULL;

    if (!prefix)
      continue;
    for (guint j = env->len; j > 0; j--)
      if (g_str_has_prefix (env->pdata[j - 1], prefix))
        g_ptr_array_remove_index (env, j - 1);
    add (env, sb->setenv[i]);
  }
  if (sb->bus_socket)
    env_set (env, "DBUS_SESSION_BUS_ADDRESS", "unix:path=" VS_DEV_BUS);
  return env;
}

gboolean
vs_dev_setenv_ok (const char *name)
{
  static const char *const own[] = { "HOME", "USER", "LOGNAME", "SHELL", "PATH", "TMPDIR", NULL };

  if (!name || !*name || g_ascii_isdigit (*name) || strlen (name) > 128)
    return FALSE;
  for (const char *c = name; *c; c++)
    if (!(g_ascii_isupper (*c) || g_ascii_isdigit (*c) || *c == '_'))
      return FALSE;
  return !g_strv_contains (own, name) && !g_str_has_prefix (name, "DBUS_") && !g_str_has_prefix (name, "LD_");
}

gboolean
vs_dev_bus_call_ok (const char *call)
{
  const char *eq = call ? strchr (call, '=') : NULL;
  g_autofree char *name = eq ? g_strndup (call, eq - call) : NULL;

  if (!name || !g_dbus_is_name (name) || g_dbus_is_unique_name (name) || !eq[1] || strlen (call) > 512)
    return FALSE;
  for (const char *c = eq + 1; *c; c++)
    if (!(g_ascii_isalnum (*c) || strchr ("_.*@/", *c)))
      return FALSE;
  return TRUE;
}

/* ---- bubblewrap ---- */

typedef struct {
  const char *path;
  int         fd;
  gboolean    writable;
} Bind;

static guint
depth_of (const char *path)
{
  guint n = 0;

  for (; *path; path++)
    if (*path == '/')
      n++;
  return n;
}

static int
by_depth (gconstpointer pa, gconstpointer pb)
{
  const Bind *a = pa, *b = pb;
  guint da = depth_of (a->path), db = depth_of (b->path);

  if (da != db)
    return da < db ? -1 : 1;
  /* the same depth: writable first, so that the same path both ways ends read-only */
  return (int) b->writable - (int) a->writable;
}

GPtrArray *
vs_dev_bwrap_args (const VsDevSandbox *sb)
{
  GPtrArray *a = g_ptr_array_new_with_free_func (g_free);

  add (a, "bwrap");
  /* its own namespaces: user (no new ones inside), processes, System V IPC, hostname, cgroups, and the network's */
  add (a, "--unshare-user");
  if (sb->disable_userns)
    add (a, "--disable-userns");
  add (a, "--unshare-pid");
  add (a, "--unshare-ipc");
  add (a, "--unshare-uts");
  add (a, "--unshare-cgroup-try");
  if (!sb->network)
    add (a, "--unshare-net");
  add (a, "--die-with-parent");
  if (sb->new_session)
    add (a, "--new-session");

  /* the system, read-only */
  add3 (a, "--ro-bind", "/usr", "/usr");
  for (guint i = 0; sb->root && sb->root[i] && sb->root[i + 1]; i += 2) {
    if (*sb->root[i + 1])
      add3 (a, "--symlink", sb->root[i + 1], sb->root[i]);
    else
      add3 (a, "--ro-bind", sb->root[i], sb->root[i]);
  }
  add3 (a, "--ro-bind", "/etc", "/etc");
  /* not the device's identity: an empty file (a device node would not do: a bind mount is nodev in here) */
  if (sb->machine_id_fd >= 0) {
    g_autofree char *fd = g_strdup_printf ("%d", sb->machine_id_fd);

    add3 (a, "--ro-bind-data", fd, "/etc/machine-id");
  }
  if (sb->has_opt)
    add3 (a, "--ro-bind", "/opt", "/opt");

  add (a, "--proc");
  add (a, "/proc");
  add (a, "--dev");
  add (a, "/dev");
  add (a, "--tmpfs");
  add (a, "/tmp");
  add (a, "--dir");
  add (a, "/var");
  add (a, "--tmpfs");
  add (a, "/var/tmp");
  if (sb->network && sb->resolv_conf)
    add3 (a, "--ro-bind", sb->resolv_conf, sb->resolv_conf);
  /* the filtered bus, the only thing of /run; it is the sandbox's own process (vibeos-sandbox's child) that listens,
   * in a directory of its own */
  if (sb->bus_socket)
    add3 (a, "--bind", sb->bus_socket, VS_DEV_BUS);
  if (sb->sync_fd > 2) {
    add (a, "--sync-fd");
    g_ptr_array_add (a, g_strdup_printf ("%d", sb->sync_fd));
  }
  /* no NFC sockets, as in an app's sandbox */
  if (sb->seccomp_fd > 2) {
    add (a, "--seccomp");
    g_ptr_array_add (a, g_strdup_printf ("%d", sb->seccomp_fd));
  }

  /* the home: empty, or the directory it was given; the directories asked for go in after it, so that those under
   * the home (a project in ~/.local/share) are there, and the rest of it is not */
  if (sb->home_fd >= 0) {
    add (a, "--bind-fd");
    g_ptr_array_add (a, g_strdup_printf ("%d", sb->home_fd));
    add (a, sb->home);
  } else {
    add (a, "--tmpfs");
    add (a, sb->home);
  }
  {
    /* a directory inside another is mounted after it, whichever way each is bound, or the outer would cover it; the
     * same one both ways is read-only */
    g_autoptr (GArray) binds = g_array_new (FALSE, FALSE, sizeof (Bind));

    for (guint i = 0; sb->rw && sb->rw[i]; i++) {
      Bind bind = { sb->rw[i], sb->rw_fds[i], TRUE };

      g_array_append_val (binds, bind);
    }
    g_autoptr (GPtrArray) in_home = g_ptr_array_new_with_free_func (g_free);

    for (guint i = 0; sb->ro && sb->ro[i]; i++) {
      Bind bind = { sb->ro[i], sb->ro_fds[i], FALSE };

      g_array_append_val (binds, bind);
    }
    /* the home's own, read-only over it (it is mounted before all of these) */
    for (guint i = 0; sb->ro_home && sb->ro_home[i]; i++) {
      char *path = g_build_filename (sb->home, sb->ro_home[i], NULL);
      Bind bind = { path, sb->ro_home_fds[i], FALSE };

      g_ptr_array_add (in_home, path);
      g_array_append_val (binds, bind);
    }
    g_array_sort (binds, by_depth);
    for (guint i = 0; i < binds->len; i++) {
      Bind *bind = &g_array_index (binds, Bind, i);

      add (a, bind->writable ? "--bind-fd" : "--ro-bind-fd");
      g_ptr_array_add (a, g_strdup_printf ("%d", bind->fd));
      add (a, bind->path);
    }
  }

  add (a, "--clearenv");
  {
    g_autoptr (GPtrArray) env = vs_dev_env (sb);

    for (guint i = 0; i < env->len; i++) {
      const char *e = env->pdata[i];
      const char *eq = strchr (e, '=');

      add (a, "--setenv");
      g_ptr_array_add (a, g_strndup (e, eq - e));
      add (a, eq + 1);
    }
  }
  add (a, "--chdir");
  add (a, sb->chdir ? sb->chdir : sb->home);
  add (a, "--");
  for (guint i = 0; sb->command && sb->command[i]; i++)
    add (a, sb->command[i]);
  return a;
}

/* ---- running ---- */

static gboolean
bwrap_has (const char *option)
{
  g_autofree char *help = NULL;

  if (!g_spawn_command_line_sync ("bwrap --help", &help, NULL, NULL, NULL))
    return FALSE;
  return strstr (help, option) != NULL;
}

/* a descriptor of `path` for bubblewrap to bind (inherited across the exec), opened without following a link at its
 * end: a directory, or (`file_ok`) a regular file; -1 and a message otherwise */
static int
open_bind (const char *path, gboolean file_ok)
{
  struct stat st;
  int fd = open (path, O_PATH | O_NOFOLLOW);

  if (fd < 0) {
    g_printerr ("vibeos-sandbox: dev: %s: %s\n", path, g_strerror (errno));
    return -1;
  }
  if (fstat (fd, &st) == 0 && (S_ISDIR (st.st_mode) || (file_ok && S_ISREG (st.st_mode))))
    return fd;
  if (S_ISLNK (st.st_mode))
    g_printerr ("vibeos-sandbox: dev: %s is a link, not a directory\n", path);
  else
    g_printerr ("vibeos-sandbox: dev: %s is not a directory\n", path);
  close (fd);
  return -1;
}

gboolean
vs_dev_home_path_ok (const char *path)
{
  g_auto (GStrv) parts = NULL;

  if (!path || !*path || path[0] == '/' || g_str_has_suffix (path, "/") || strlen (path) > 1024)
    return FALSE;
  for (const char *c = path; *c; c++)
    if ((guchar) *c < 0x20 || *c == 0x7f)
      return FALSE;
  parts = g_strsplit (path, "/", -1);
  for (int i = 0; parts[i]; i++)
    if (!*parts[i] || !strcmp (parts[i], ".") || !strcmp (parts[i], ".."))
      return FALSE;
  return TRUE;
}

/* a descriptor of `path` beneath the home's descriptor, no link followed anywhere on the way (a link in the home is
 * the home's own, and may point anywhere): a directory or a regular file; -1 and a message otherwise */
static int
open_in_home (int home_fd, const char *path)
{
  struct open_how how = { .flags = O_PATH | O_NOFOLLOW,
                          .resolve = RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS | RESOLVE_NO_MAGICLINKS };
  struct stat st;
  int fd = (int) syscall (SYS_openat2, home_fd, path, &how, sizeof how);

  if (fd < 0) {
    g_printerr ("vibeos-sandbox: dev: %s in the home: %s\n", path,
                errno == ELOOP || errno == EXDEV ? "a link is on the way" : g_strerror (errno));
    return -1;
  }
  if (fstat (fd, &st) == 0 && (S_ISDIR (st.st_mode) || S_ISREG (st.st_mode)))
    return fd;
  g_printerr ("vibeos-sandbox: dev: %s in the home %s\n", path,
              S_ISLNK (st.st_mode) ? "is a link: a link is on the way" : "is not a directory or a file");
  close (fd);
  return -1;
}

static int *
open_binds (const char *const *paths, gboolean file_ok)
{
  guint n = paths ? g_strv_length ((char **) paths) : 0;
  int *fds = g_new (int, n + 1);

  for (guint i = 0; i < n; i++)
    if ((fds[i] = open_bind (paths[i], file_ok)) < 0) {
      for (guint j = 0; j < i; j++)
        close (fds[j]);
      g_free (fds);
      return NULL;
    }
  fds[n] = -1;
  return fds;
}

/* ---- the bus filter ---- */

/* the directory the filters' sockets are in: $XDG_RUNTIME_DIR/vibeos-sandbox/dev-bus, one directory per sandbox,
 * named for its process (bubblewrap's, once vibeos-sandbox has become it) */
static char *
bus_dirs (void)
{
  return g_build_filename (g_get_user_runtime_dir (), "vibeos-sandbox", "dev-bus", NULL);
}

/* the sockets of sandboxes that are gone: a socket left at a path makes the next filter there fail. One named for
 * this process is gone too: an earlier sandbox that had its pid. */
static void
sweep_buses (const char *dirs)
{
  g_autoptr (GDir) d = g_dir_open (dirs, 0, NULL);
  const char *name;

  while (d && (name = g_dir_read_name (d))) {
    g_autofree char *proc = g_strdup_printf ("/proc/%s", name);
    g_autofree char *dir = g_build_filename (dirs, name, NULL);
    g_autofree char *socket = g_build_filename (dir, "bus", NULL);
    const char *c = name;

    for (; *c && g_ascii_isdigit (*c); c++)
      ;
    if (*c || !*name || (atoi (name) != getpid () && g_file_test (proc, G_FILE_TEST_EXISTS)))
      continue;
    g_unlink (socket);
    g_rmdir (dir);
  }
}

static gboolean
wait_ready (int fd, int timeout_ms)
{
  struct pollfd p = { .fd = fd, .events = POLLIN };
  char c;

  return poll (&p, 1, timeout_ms) == 1 && read (fd, &c, 1) == 1;
}

/* xdg-dbus-proxy on the caller's session bus, letting through only `calls`, listening on `socket`; *sync is the end
 * of its pipe that keeps it there (it leaves when that closes). FALSE with a message on stderr. */
static gboolean
start_bus_filter (const char *const *calls, const char *socket, int *sync)
{
  const char *address = g_getenv ("DBUS_SESSION_BUS_ADDRESS");
  g_autoptr (GPtrArray) argv = g_ptr_array_new_with_free_func (g_free);
  g_autoptr (GSubprocessLauncher) l = NULL;
  g_autoptr (GSubprocess) proxy = NULL;
  g_autoptr (GError) error = NULL;
  int p[2];

  if (!address || !*address) {
    g_printerr ("vibeos-sandbox: dev: --bus-call: there is no session bus\n");
    return FALSE;
  }
  if (!g_unix_open_pipe (p, FD_CLOEXEC, &error)) {
    g_printerr ("vibeos-sandbox: dev: %s\n", error->message);
    return FALSE;
  }
  add (argv, "xdg-dbus-proxy");
  add (argv, "--fd=3");
  add (argv, address);
  add (argv, socket);
  add (argv, "--filter");
  for (guint i = 0; calls[i]; i++)
    g_ptr_array_add (argv, g_strconcat ("--call=", calls[i], NULL));
  g_ptr_array_add (argv, NULL);
  l = g_subprocess_launcher_new (G_SUBPROCESS_FLAGS_NONE);
  g_subprocess_launcher_take_fd (l, p[1], 3);
  proxy = g_subprocess_launcher_spawnv (l, (const char *const *) argv->pdata, &error);
  if (!proxy) {
    g_printerr ("vibeos-sandbox: dev: xdg-dbus-proxy: %s\n", error->message);
    close (p[0]);
    return FALSE;
  }
  if (!wait_ready (p[0], 10000)) {
    g_printerr ("vibeos-sandbox: dev: xdg-dbus-proxy did not start\n");
    g_subprocess_force_exit (proxy);
    close (p[0]);
    return FALSE;
  }
  /* bubblewrap keeps it open while the sandbox runs (--sync-fd): across the exec */
  fcntl (p[0], F_SETFD, 0);
  *sync = p[0];
  return TRUE;
}

/* a machine id for this sandboxed home: the same each time, and not the device's. D-Bus needs one that is not
 * empty to resolve the session bus at all (an unwritten memfd left dev sessions with no working bus) */
static char *
dev_machine_id_for (const char *home_dir)
{
  g_autofree char *host = NULL;
  g_file_get_contents ("/etc/machine-id", &host, NULL, NULL);
  g_autofree char *seed = g_strconcat (host ? g_strstrip (host) : "", "\nvibeos-sandbox-dev\n",
                                       home_dir ? home_dir : "", NULL);
  g_autofree char *sum = g_compute_checksum_for_string (G_CHECKSUM_SHA256, seed, -1);
  return g_strdup_printf ("%.32s\n", sum);
}

int
vs_dev_run (const VsDevOptions *o, char **command)
{
  const char *const *rw = o->rw, *const *ro = o->ro;
  const char *home_dir = o->home_dir, *chdir_to = o->chdir;
  g_autofree char *bus_socket = NULL;
  int sync = -1;
  g_autofree char *resolv_real = realpath ("/etc/resolv.conf", NULL);
  g_autoptr (GPtrArray) root = vs_dev_host_root ();
  g_autoptr (GPtrArray) args = NULL;
  VsDevSandbox sb = { 0 };
  struct rlimit lim;
  const char *const *lists[] = { rw, ro, NULL };
  g_autofree int *rw_fds = NULL;
  g_autofree int *ro_fds = NULL;
  g_autofree int *ro_home_fds = NULL;
  guint n_ro_home = o->ro_home ? g_strv_length ((char **) o->ro_home) : 0;
  int machine_id, home_fd = -1;

  if (!command || !command[0]) {
    g_printerr ("vibeos-sandbox: dev: no command\n");
    return 125;
  }
  for (int l = 0; lists[l]; l++)
    for (guint i = 0; lists[l][i]; i++) {
      if (!vs_dev_path_ok (lists[l][i])) {
        g_printerr ("vibeos-sandbox: dev: %s cannot be bound in\n", lists[l][i]);
        return 125;
      }
    }
  if (home_dir && !vs_dev_path_ok (home_dir)) {
    g_printerr ("vibeos-sandbox: dev: %s cannot be the home\n", home_dir);
    return 125;
  }
  if (chdir_to && !vs_dev_path_ok (chdir_to)) {
    g_printerr ("vibeos-sandbox: dev: %s cannot be the working directory\n", chdir_to);
    return 125;
  }
  /* what is bound is what is opened here, whatever the paths are by the time bubblewrap mounts them */
  if (!(rw_fds = open_binds (rw, FALSE)) || !(ro_fds = open_binds (ro, TRUE)))
    return 125;
  if (home_dir && (home_fd = open_bind (home_dir, FALSE)) < 0)
    return 125;
  if (n_ro_home && home_fd < 0) {
    g_printerr ("vibeos-sandbox: dev: --ro-home is a path in the --home DIR, and there is none\n");
    return 125;
  }
  ro_home_fds = g_new (int, n_ro_home + 1);
  for (guint i = 0; i < n_ro_home; i++) {
    if (!vs_dev_home_path_ok (o->ro_home[i])) {
      g_printerr ("vibeos-sandbox: dev: %s is not a path in the home\n", o->ro_home[i]);
      return 125;
    }
    if ((ro_home_fds[i] = open_in_home (home_fd, o->ro_home[i])) < 0)
      return 125;
  }
  ro_home_fds[n_ro_home] = -1;
  for (guint i = 0; o->setenv && o->setenv[i]; i++) {
    const char *eq = strchr (o->setenv[i], '=');
    g_autofree char *name = eq ? g_strndup (o->setenv[i], eq - o->setenv[i]) : NULL;

    if (!vs_dev_setenv_ok (name)) {
      g_printerr ("vibeos-sandbox: dev: --setenv cannot set %s\n", name ? name : o->setenv[i]);
      return 125;
    }
  }
  for (guint i = 0; o->bus_calls && o->bus_calls[i]; i++)
    if (!vs_dev_bus_call_ok (o->bus_calls[i])) {
      g_printerr ("vibeos-sandbox: dev: %s is not a bus call to let through (NAME=RULE)\n", o->bus_calls[i]);
      return 125;
    }
  if (o->bus_calls && o->bus_calls[0]) {
    g_autofree char *dirs = bus_dirs ();
    g_autofree char *pid = g_strdup_printf ("%d", getpid ());
    g_autofree char *dir = g_build_filename (dirs, pid, NULL);

    if (g_mkdir_with_parents (dirs, 0700) != 0) {
      g_printerr ("vibeos-sandbox: dev: %s: %s\n", dirs, g_strerror (errno));
      return 125;
    }
    sweep_buses (dirs);
    if (g_mkdir (dir, 0700) != 0) {
      g_printerr ("vibeos-sandbox: dev: %s: %s\n", dir, g_strerror (errno));
      return 125;
    }
    bus_socket = g_build_filename (dir, "bus", NULL);
    if (!start_bus_filter (o->bus_calls, bus_socket, &sync))
      return 125;
  }

  /* bubblewrap reads it from this descriptor, which it inherits across the exec */
  {
    g_autofree char *id = dev_machine_id_for (home_dir);
    gsize id_len = strlen (id);

    machine_id = memfd_create ("machine-id", 0);
    if (machine_id < 0 || write (machine_id, id, id_len) != (ssize_t) id_len
        || lseek (machine_id, 0, SEEK_SET) < 0) {
      g_printerr ("vibeos-sandbox: dev: %s\n", g_strerror (errno));
      return 125;
    }
  }
  sb.machine_id_fd = machine_id;
  /* the seccomp filter, from a descriptor bubblewrap inherits too (F_DUPFD: above 2, and not closed by the exec) */
  {
    int filter = vs_seccomp_memfd ();

    sb.seccomp_fd = filter >= 0 ? fcntl (filter, F_DUPFD, 3) : -1;
    if (sb.seccomp_fd < 0) {
      g_printerr ("vibeos-sandbox: dev: %s\n", g_strerror (errno));
      return 125;
    }
    close (filter);
  }
  sb.home = g_get_home_dir ();
  sb.home_fd = home_fd;
  sb.rw = rw;
  sb.rw_fds = rw_fds;
  sb.ro = ro;
  sb.ro_fds = ro_fds;
  sb.ro_home = n_ro_home ? o->ro_home : NULL;
  sb.ro_home_fds = ro_home_fds;
  sb.chdir = chdir_to;
  sb.network = o->network;
  sb.setenv = o->setenv;
  sb.bus_socket = bus_socket;
  sb.sync_fd = sync;
  sb.resolv_conf = resolv_real && !g_str_has_prefix (resolv_real, "/etc/") && !g_str_has_prefix (resolv_real, "/usr/")
                     ? resolv_real : NULL;
  sb.has_opt = g_file_test ("/opt", G_FILE_TEST_IS_DIR);
  sb.disable_userns = bwrap_has ("--disable-userns");
  /* a caller that made its own session (vibeos-devd does, so that it can stop the whole group) leaves bubblewrap
   * nothing to make: setsid fails for a session leader */
  sb.new_session = getsid (0) != getpid ();
  sb.root = (const char *const *) root->pdata;
  {
    g_auto (GStrv) env = g_get_environ ();

    sb.env = (const char *const *) env;
    sb.command = (const char *const *) command;
    args = vs_dev_bwrap_args (&sb);
  }
  g_ptr_array_add (args, NULL);

  /* limits that bubblewrap and everything in it inherit: no core files (they hold the memory of what crashed), and
   * files of a size no build needs more of */
  lim.rlim_cur = lim.rlim_max = 0;
  setrlimit (RLIMIT_CORE, &lim);
  lim.rlim_cur = lim.rlim_max = (rlim_t) (o->max_file_size > 0 ? o->max_file_size : DEFAULT_MAX_FILE);
  setrlimit (RLIMIT_FSIZE, &lim);

  execvp ("bwrap", (char *const *) args->pdata);
  g_printerr ("vibeos-sandbox: dev: cannot run bubblewrap: %s\n", g_strerror (errno));
  return 125;
}
