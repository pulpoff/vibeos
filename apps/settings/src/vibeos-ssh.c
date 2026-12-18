/*
 * vibeos-ssh on|off: OpenSSH's server on or off for good, through systemd's D-Bus API: VibeOS Settings' SSH switch
 * (Network and internet), run through pkexec. polkit's actions (org.vibeos.ssh.policy, by this program's path and its
 * argument): turning it on asks for the screen lock's PIN or pattern (the shell's prompt; with Swipe nothing, as an
 * install: 45-vibeos-swipe.rules), turning it off asks for nothing in the active local session.
 *
 *   on    the host keys this device lacks are made first: vibeos-ssh-keygen.service where the image has it, else
 *         ssh-keygen -A. Each device's keys are its own, made on it once and kept; an image ships none. Then
 *         ssh.service is started, and only once it runs is it enabled (from then on it starts at every boot): a
 *         server that cannot start (sshd -t refuses its settings) is left off and disabled, as it was.
 *   off   ssh.service and ssh.socket are disabled first (whatever happens next, neither starts at the next boot),
 *         then stopped, the socket first (it would start the server again). Then the logins open already end too,
 *         as Android's USB debugging switch ends adb's shells: ssh.service's KillMode=process leaves each
 *         connection's processes running (a session's, and one still logging in, which would get in), so every
 *         process of OpenSSH's server left gets SIGTERM, and SIGKILL when it is there 5 seconds later. A session
 *         this runs in (vibeos-ssh off over SSH) ends as well: its hangup does not stop this. What a user started
 *         to outlive the session (nohup, a user unit) goes on.
 *
 * sshd listens on every link (Debian's default: no ListenAddress), Wi-Fi, an Ethernet adapter and the USB port alike.
 * Nothing else of the system is touched, and nothing is logged but systemd's own errors.
 *
 * Exit status: 0 done (or it was so already); 1 systemd did not do it (the state is as it was, as far as systemd
 * left it), or a process of OpenSSH's server did not end; 2 there is no OpenSSH server (openssh-server is not
 * installed); 3 a wrong call (not root, not on or off).
 * pkexec itself exits 126 or 127 when polkit refuses.
 *
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include <dirent.h>
#include <gio/gio.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/pidfd.h>
#include <unistd.h>

#define SD          "org.freedesktop.systemd1"
#define SD_PATH     "/org/freedesktop/systemd1"
#define MANAGER     SD ".Manager"
#define SERVICE     "ssh.service"
#define SOCKET      "ssh.socket"
#define KEYGEN_UNIT "vibeos-ssh-keygen.service"
#define KEY         "/etc/ssh/ssh_host_ed25519_key"
#define KEYGEN      "/usr/bin/ssh-keygen"
#define JOB_SECONDS 90
#define TERM_MS     5000   /* what a process of OpenSSH's server gets to end after SIGTERM, */
#define KILL_MS     2000   /* and after SIGKILL */

/* OpenSSH's server: the listener, and (OpenSSH 9.8 and later) each connection's session and log-in processes */
static const char *const server_programs[] = { "/usr/sbin/sshd", "/usr/lib/openssh/sshd-session",
                                               "/usr/lib/openssh/sshd-auth", NULL };

enum { DONE = 0, NOT_DONE = 1, NO_SERVER = 2, WRONG_CALL = 3 };

static GDBusConnection *bus;
static GHashTable *ended;   /* job path -> its result ("done", "failed", ...), from JobRemoved */

static GVariant *
call (const char *method, GVariant *args, const char *reply, GError **error)
{
  return g_dbus_connection_call_sync (bus, SD, SD_PATH, MANAGER, method, args,
                                      reply ? G_VARIANT_TYPE (reply) : NULL, G_DBUS_CALL_FLAGS_NONE, 60000, NULL,
                                      error);
}

/* a unit's LoadState: "loaded", "not-found", "masked", ...; NULL when systemd did not answer */
static char *
load_state (const char *unit)
{
  g_autoptr (GError) err = NULL;
  g_autoptr (GVariant) r = call ("LoadUnit", g_variant_new ("(s)", unit), "(o)", &err);
  if (!r) {
    fprintf (stderr, "vibeos-ssh: %s: %s\n", unit, err->message);
    return NULL;
  }
  const char *path;
  g_variant_get (r, "(&o)", &path);
  g_autoptr (GVariant) v = g_dbus_connection_call_sync (bus, SD, path, "org.freedesktop.DBus.Properties", "Get",
                                                        g_variant_new ("(ss)", SD ".Unit", "LoadState"),
                                                        G_VARIANT_TYPE ("(v)"), G_DBUS_CALL_FLAGS_NONE, 60000, NULL,
                                                        &err);
  if (!v) {
    fprintf (stderr, "vibeos-ssh: %s: %s\n", unit, err->message);
    return NULL;
  }
  g_autoptr (GVariant) s = NULL;
  g_variant_get (v, "(v)", &s);
  return g_variant_is_of_type (s, G_VARIANT_TYPE_STRING) ? g_variant_dup_string (s, NULL) : NULL;
}

static gboolean
loaded (const char *unit)
{
  g_autofree char *state = load_state (unit);
  return !g_strcmp0 (state, "loaded");
}

static void
job_removed (GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *signal,
             GVariant *params, gpointer data)
{
  guint32 id;
  const char *job, *unit, *result;
  if (!g_variant_is_of_type (params, G_VARIANT_TYPE ("(uoss)")))
    return;
  g_variant_get (params, "(u&o&s&s)", &id, &job, &unit, &result);
  g_hash_table_replace (ended, g_strdup (job), g_strdup (result));
}

static gboolean
too_long (gpointer late)
{
  *(gboolean *) late = TRUE;
  return G_SOURCE_REMOVE;
}

/* `method` (StartUnit or StopUnit) on `unit`, and its job waited for: TRUE when it ended "done" */
static gboolean
job (const char *method, const char *unit)
{
  g_autoptr (GError) err = NULL;
  g_autoptr (GVariant) r = call (method, g_variant_new ("(ss)", unit, "replace"), "(o)", &err);
  if (!r) {
    fprintf (stderr, "vibeos-ssh: %s %s: %s\n", method, unit, err->message);
    return FALSE;
  }
  const char *path;
  g_variant_get (r, "(&o)", &path);
  /* JobRemoved may have come before the answer: it waits in the table */
  gboolean late = FALSE;
  guint timer = g_timeout_add_seconds (JOB_SECONDS, too_long, &late);
  while (!g_hash_table_contains (ended, path) && !late)
    g_main_context_iteration (NULL, TRUE);
  if (!late)
    g_source_remove (timer);
  const char *result = g_hash_table_lookup (ended, path);
  if (g_strcmp0 (result, "done")) {
    fprintf (stderr, "vibeos-ssh: %s %s: %s\n", method, unit, result ? result : "no answer from systemd");
    return FALSE;
  }
  return TRUE;
}

/* EnableUnitFiles or DisableUnitFiles, then Reload as systemctl does */
static gboolean
unit_files (gboolean enable, const char *const *units)
{
  g_autoptr (GError) err = NULL;
  g_autoptr (GVariant) r = NULL;
  if (enable)
    r = call ("EnableUnitFiles", g_variant_new ("(^asbb)", units, FALSE, FALSE), NULL, &err);
  else
    r = call ("DisableUnitFiles", g_variant_new ("(^asb)", units, FALSE), NULL, &err);
  g_autoptr (GVariant) reloaded = r ? call ("Reload", NULL, NULL, &err) : NULL;
  if (!reloaded) {
    fprintf (stderr, "vibeos-ssh: %s %s: %s\n", enable ? "enable" : "disable", units[0], err->message);
    return FALSE;
  }
  return TRUE;
}

/* the host keys this device lacks, made on it */
static gboolean
host_keys (void)
{
  if (g_file_test (KEY, G_FILE_TEST_EXISTS))
    return TRUE;
  if (loaded (KEYGEN_UNIT))
    return job ("StartUnit", KEYGEN_UNIT);
  const char *argv[] = { KEYGEN, "-A", NULL };
  int status = -1;
  g_autoptr (GError) err = NULL;
  if (!g_spawn_sync (NULL, (char **) argv, NULL, G_SPAWN_STDOUT_TO_DEV_NULL, NULL, NULL, NULL, NULL, &status, &err) ||
      !g_spawn_check_wait_status (status, &err)) {
    fprintf (stderr, "vibeos-ssh: ssh-keygen -A: %s\n", err->message);
    return FALSE;
  }
  return TRUE;
}

/* whether process `pid` runs one of OpenSSH's server programs (one an upgrade replaced meanwhile too: "... (deleted)") */
static gboolean
server_program (long pid)
{
  char link[64], exe[PATH_MAX];
  snprintf (link, sizeof link, "/proc/%ld/exe", pid);
  ssize_t n = readlink (link, exe, sizeof exe - 1);
  if (n <= 0)
    return FALSE;   /* gone, ended (a zombie has no program), or a kernel thread */
  exe[n] = 0;
  if (g_str_has_suffix (exe, " (deleted)"))
    exe[n - strlen (" (deleted)")] = 0;
  return g_strv_contains (server_programs, exe);
}

/* pidfds of the processes of OpenSSH's server running now. Each pidfd is opened before its program is read, so a
 * process id used again by another program meanwhile is never signalled: the pidfd stays the one it was opened for. */
static GArray *
server_processes (void)
{
  GArray *fds = g_array_new (FALSE, FALSE, sizeof (int));
  DIR *proc = opendir ("/proc");
  struct dirent *e;
  while (proc && (e = readdir (proc))) {
    char *end;
    long pid = strtol (e->d_name, &end, 10);
    if (*end || pid <= 0 || pid == getpid ())
      continue;
    int fd = pidfd_open (pid, 0);
    if (fd < 0)
      continue;
    if (server_program (pid))
      g_array_append_val (fds, fd);
    else
      close (fd);
  }
  if (proc)
    closedir (proc);
  return fds;
}

/* `sig` to each of `fds`, then up to `ms` for them to end: the pidfds of the ones that ended are closed and dropped */
static void
signal_and_wait (GArray *fds, int sig, int ms)
{
  for (guint i = 0; i < fds->len; i++)
    pidfd_send_signal (g_array_index (fds, int, i), sig, NULL, 0);
  gint64 until = g_get_monotonic_time () + (gint64) ms * 1000;
  while (fds->len) {
    gint64 left = (until - g_get_monotonic_time ()) / 1000;
    if (left <= 0)
      break;
    g_autofree struct pollfd *p = g_new0 (struct pollfd, fds->len);
    for (guint i = 0; i < fds->len; i++)
      p[i] = (struct pollfd) { .fd = g_array_index (fds, int, i), .events = POLLIN };
    if (poll (p, fds->len, (int) left) < 0)
      continue;   /* EINTR */
    for (guint i = fds->len; i-- > 0;)
      if (p[i].revents) {   /* a pidfd is readable once its process has ended */
        close (p[i].fd);
        g_array_remove_index (fds, i);
      }
  }
}

static void
close_all (GArray *fds)
{
  for (guint i = 0; i < fds->len; i++)
    close (g_array_index (fds, int, i));
  g_array_free (fds, TRUE);
}

/* the logins open, ended: run with the server stopped, so that none comes in meanwhile. Each round looks again: a
 * session's process may have started another (a log-in process its session one) after the last look. */
static gboolean
end_logins (void)
{
  /* the session this may run in (off over SSH) hangs up its terminal: this goes on to the end */
  signal (SIGHUP, SIG_IGN);
  GArray *fds = server_processes ();
  signal_and_wait (fds, SIGTERM, TERM_MS);
  close_all (fds);
  fds = server_processes ();
  signal_and_wait (fds, SIGKILL, KILL_MS);
  close_all (fds);
  fds = server_processes ();
  guint left = fds->len;
  close_all (fds);
  if (left)
    fprintf (stderr, "vibeos-ssh: %u processes of OpenSSH's server did not end\n", left);
  return !left;
}

static int
turn_on (void)
{
  if (!loaded (SERVICE))
    return NO_SERVER;
  if (!host_keys () || !job ("StartUnit", SERVICE))
    return NOT_DONE;
  const char *units[] = { SERVICE, NULL };
  if (!unit_files (TRUE, units)) {
    /* running but not enabled would be on until the next boot only: off again, as it was */
    job ("StopUnit", SERVICE);
    return NOT_DONE;
  }
  return DONE;
}

static int
turn_off (void)
{
  gboolean service = loaded (SERVICE), socket = loaded (SOCKET);
  if (!service && !socket)
    return NO_SERVER;
  const char *units[3] = { NULL };
  int n = 0;
  if (service)
    units[n++] = SERVICE;
  if (socket)
    units[n++] = SOCKET;
  if (!unit_files (FALSE, units))
    return NOT_DONE;
  gboolean ok = TRUE;
  if (socket)
    ok = job ("StopUnit", SOCKET);
  if (service)
    ok = job ("StopUnit", SERVICE) && ok;
  ok = end_logins () && ok;
  return ok ? DONE : NOT_DONE;
}

int
main (int argc, char **argv)
{
  gboolean on = argc == 2 && !strcmp (argv[1], "on"), off = argc == 2 && !strcmp (argv[1], "off");
  if (!on && !off) {
    fprintf (stderr, "usage: %s on|off (run by VibeOS Settings through pkexec)\n", argv[0]);
    return WRONG_CALL;
  }
  if (geteuid () != 0) {
    fprintf (stderr, "vibeos-ssh: root only (VibeOS Settings runs it through pkexec)\n");
    return WRONG_CALL;
  }
  g_autoptr (GError) err = NULL;
  bus = g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, &err);
  if (!bus) {
    fprintf (stderr, "vibeos-ssh: the system bus: %s\n", err->message);
    return NOT_DONE;
  }
  ended = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
  g_dbus_connection_signal_subscribe (bus, SD, MANAGER, "JobRemoved", SD_PATH, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
                                      job_removed, NULL, NULL);
  /* systemd sends its job signals only to a bus that has asked for them */
  g_autoptr (GVariant) sub = call ("Subscribe", NULL, NULL, &err);
  if (!sub) {
    fprintf (stderr, "vibeos-ssh: Subscribe: %s\n", err->message);
    return NOT_DONE;
  }
  return on ? turn_on () : turn_off ();
}
