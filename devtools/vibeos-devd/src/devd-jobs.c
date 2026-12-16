#define _GNU_SOURCE              /* posix_openpt, ptsname_r */
#include "devd-jobs.h"

#include "devd-caps.h"
#include "devd-db.h"
#include "devd-install.h"
#include "devd-package.h"
#include "devd-paths.h"
#include "devd-project.h"
#include "devd-sandbox.h"

#include <errno.h>
#include <fcntl.h>
#include <glib-unix.h>
#include <glib/gstdio.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <termios.h>
#include <unistd.h>

#define DEFAULT_TIMEOUT_S  900          /* a build gets 15 minutes */
#define KILL_AFTER_S       5            /* SIGTERM, then SIGKILL this much later */
#define LOG_CHUNK          (64 * 1024)
#define LINTIAN_MAX_TAGS   200

typedef enum {
  KIND_BUILD,
  KIND_RUN,
  KIND_PACKAGE,
  KIND_VALIDATE,
  KIND_INSTALL,
  KIND_SESSION,
} Kind;

static const char *const kind_names[] = { "build", "run", "package", "validate", "install", "session" };

/* how a step's process runs: each through the developer sandbox (devd-sandbox.h) */
typedef enum {
  HOW_BUILD,      /* a build's: the project read-only, its build directory writable */
  HOW_FETCH,      /* the project's wraps, with the network, its subprojects/ writable */
  HOW_PREVIEW,    /* the built app, as an installed one runs */
  HOW_PACKAGE,    /* a package's Meson steps: the project read-only, the package's build directory writable */
  HOW_TOOL,       /* a system tool on the package (dpkg-shlibdeps, dpkg-deb, lintian): what the step names */
  HOW_WRAPPED,    /* a coding agent's session: the command is in its sandbox already (devd-sessions.c) */
} How;

typedef struct _Job Job;

typedef enum {
  STEP_DONE,
  STEP_FAILED,    /* the reason in the error */
  STEP_WAIT,      /* it goes on (an install); step_finished ends it */
} StepResult;

typedef StepResult (*StepFunc) (Job *job, GError **error);

typedef struct {
  char     *phase;
  char    **argv;            /* a process, or NULL for devd's own work */
  StepFunc  func;
  How       how;
  char    **ro, **rw;        /* HOW_TOOL: what it sees */
  char     *cwd;             /* NULL: the job's */
} Step;

struct _Job {
  guint        id;
  char        *project;
  Kind         kind;
  GPtrArray   *steps;          /* Step *, made when the job is planned; a step of devd's may add the next */
  guint        step;
  char        *cwd;
  char        *src, *build;    /* the project's directory and its build directory */
  char       **permissions;    /* a run: what its manifest declares */
  char       **usb;            /* a run: the USB devices its manifest lists */
  char        *token;          /* a run: the xdg-activation token for its window (may be NULL) */
  /* a package */
  char        *pkg, *out;      /* its build directory (the project's code writes it) and its out directory (never) */
  char        *deb;            /* the .deb's file name */
  char        *depends;
  GSubprocess *proc;
  DevdInstall *install;
  char        *install_status;
  guint        timeout_id, kill_id;
  gboolean     cancelled, timed_out;
  int          timeout_s;      /* when it is stopped, seconds; 0: a build's (VIBEOS_DEVD_BUILD_TIMEOUT) */
  char        *stopped_by;     /* why it was cancelled: "user", "dev-mode" (a session's) */
  gint64       started;
  /* a terminal (devd_jobs_session's `terminal`): its pty's devd end, and how far into an escape the output is */
  gboolean     terminal;
  int          term_fd;
  guint        term_watch;
  int          term_state;
  gboolean     term_line;      /* the output's line has something on it */
};

static struct {
  DevdJobEvents events;
  gpointer      data;
  GHashTable   *jobs;          /* id -> Job, queued or running */
  GQueue        queue;         /* builds, packages and validations waiting (Job *) */
  Job          *building;      /* the one of them running */
} J;

static void start_job (Job *job);
static char *own_subprojects (const char *src, GError **error);
static void begin_build (Job *job);
static void finish (Job *job, const char *state, int exit_status);

void
devd_jobs_init (const DevdJobEvents *events, gpointer data)
{
  J.events = *events;
  J.data = data;
  if (!J.jobs)
    J.jobs = g_hash_table_new (g_direct_hash, g_direct_equal);
}

static void
step_free (Step *s)
{
  g_free (s->phase);
  g_strfreev (s->argv);
  g_strfreev (s->ro);
  g_strfreev (s->rw);
  g_free (s->cwd);
  g_free (s);
}

static void term_close (Job *job);

static void
job_free (Job *job)
{
  term_close (job);
  g_clear_pointer (&job->steps, g_ptr_array_unref);
  g_clear_object (&job->proc);
  g_clear_pointer (&job->install, devd_install_free);
  if (job->timeout_id)
    g_source_remove (job->timeout_id);
  if (job->kill_id)
    g_source_remove (job->kill_id);
  g_free (job->project);
  g_free (job->cwd);
  g_free (job->src);
  g_free (job->build);
  g_free (job->pkg);
  g_free (job->out);
  g_free (job->deb);
  g_free (job->depends);
  g_free (job->install_status);
  g_free (job->stopped_by);
  g_strfreev (job->permissions);
  g_strfreev (job->usb);
  g_free (job->token);
  g_free (job);
}

guint
devd_jobs_active (void)
{
  return J.jobs ? g_hash_table_size (J.jobs) : 0;
}

static Job *
find_for (const char *project, Kind kind)
{
  GHashTableIter it;
  gpointer key, value;

  g_hash_table_iter_init (&it, J.jobs);
  while (g_hash_table_iter_next (&it, &key, &value)) {
    Job *job = value;

    if (job->kind == kind && !strcmp (job->project, project))
      return job;
  }
  return NULL;
}

static void
log_line (guint id, const char *text)
{
  g_autofree char *path = devd_log_path (id);
  int fd = g_open (path, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0600);

  if (fd >= 0) {
    if (write (fd, text, strlen (text)) < 0)
      g_debug ("cannot write %s: %s", path, g_strerror (errno));
    close (fd);
  }
}

/* whether the job's log is empty or ends a line (or went back to its start, as a progress bar does): a step's
 * command goes on a line of its own */
static gboolean
log_ends_line (guint id)
{
  g_autofree char *path = devd_log_path (id);
  int fd = g_open (path, O_RDONLY | O_CLOEXEC, 0);
  struct stat st;
  char last = '\n';

  if (fd < 0)
    return TRUE;
  if (fstat (fd, &st) == 0 && st.st_size > 0 && pread (fd, &last, 1, st.st_size - 1) != 1)
    last = '\n';
  close (fd);
  return last == '\n' || last == '\r';
}

/* a line of devd's own in the job's log, on a line of its own */
static void
log_note (guint id, const char *fmt, ...) G_GNUC_PRINTF (2, 3);

static void
log_note (guint id, const char *fmt, ...)
{
  va_list ap;
  g_autofree char *text = NULL;
  g_autofree char *line = NULL;

  va_start (ap, fmt);
  text = g_strdup_vprintf (fmt, ap);
  va_end (ap);
  line = g_strdup_printf ("%s%s\n", log_ends_line (id) ? "" : "\n", text);
  log_line (id, line);
}

/* the command as a shell would take it, for the log: a word with a space or a quote in it (or none at all) quoted */
static char *
command_line (char **argv)
{
  GString *out = g_string_new (NULL);

  for (int i = 0; argv[i]; i++) {
    const char *a = argv[i];

    if (i)
      g_string_append_c (out, ' ');
    if (*a && a[strspn (a, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_@%+=:,./-")] == '\0') {
      g_string_append (out, a);
    } else {
      g_autofree char *quoted = g_shell_quote (a);

      g_string_append (out, quoted);
    }
  }
  return g_string_free (out, FALSE);
}

/* ---- the processes --------------------------------------------------------------------------------------------- */

/* in the step's process, before it becomes the step: its own session (signal_group), and the kernel's first choice
 * when the phone runs out of memory (devd-caps.h) */
static void
new_session (gpointer data)
{
  setsid ();
  devd_caps_in_child ();
}

static void
signal_group (Job *job, int sig)
{
  const char *id = job->proc ? g_subprocess_get_identifier (job->proc) : NULL;

  if (id && atoi (id) > 1)
    kill (-atoi (id), sig);
}

static gboolean
on_kill (gpointer data)
{
  Job *job = data;

  job->kill_id = 0;
  signal_group (job, SIGKILL);
  return G_SOURCE_REMOVE;
}

/* SIGTERM now, SIGKILL if it is still there a moment later */
static void
stop_process (Job *job)
{
  signal_group (job, SIGTERM);
  if (!job->kill_id)
    job->kill_id = g_timeout_add_seconds (KILL_AFTER_S, on_kill, job);
}

static gboolean
on_timeout (gpointer data)
{
  Job *job = data;

  job->timeout_id = 0;
  job->timed_out = TRUE;
  g_free (job->stopped_by);
  job->stopped_by = g_strdup ("timeout");
  stop_process (job);
  return G_SOURCE_REMOVE;
}

/* the step that ended with `status` is done: the next one, or the end */
static void
next_step (Job *job, int status)
{
  if (status == 0 && !job->cancelled && !job->timed_out && job->step + 1 < job->steps->len) {
    job->step++;
    start_job (job);
    return;
  }
  finish (job, NULL, status);
}

/* the job failed for a reason of devd's (not the program's exit status) */
static void
fail (Job *job, const char *message, int exit_status)
{
  log_note (job->id, "%s", message);
  if (J.events.failed)
    J.events.failed (job->id, message, J.data);
  finish (job, "failed", exit_status);
}

static void
on_step_done (GObject *source, GAsyncResult *result, gpointer data)
{
  Job *job = data;
  int status;

  g_subprocess_wait_finish (G_SUBPROCESS (source), result, NULL);
  if (g_subprocess_get_if_exited (job->proc))
    status = g_subprocess_get_exit_status (job->proc);
  else
    status = -g_subprocess_get_term_sig (job->proc);
  g_clear_object (&job->proc);
  if (job->kill_id) {
    g_source_remove (job->kill_id);
    job->kill_id = 0;
  }
  next_step (job, status);
}

/* the step's command, in the sandbox */
static char **
sandboxed (Job *job, Step *step, GError **error)
{
  char **raw = step->argv;

  switch (step->how) {
  case HOW_PREVIEW:
    return devd_sandbox_wrap_run (job->project, raw, job->src, job->build, job->permissions, job->usb, error);
  case HOW_FETCH: {
    g_autofree char *subprojects = own_subprojects (job->src, error);

    return subprojects ? devd_sandbox_wrap_fetch (raw, job->src, subprojects, error) : NULL;
  }
  case HOW_PACKAGE:
    return devd_sandbox_wrap_build (raw, job->src, job->pkg, error);
  case HOW_TOOL:
    return devd_sandbox_wrap_dev (raw, (const char *const *) step->ro, (const char *const *) step->rw,
                                  step->cwd ? step->cwd : job->cwd, FALSE, error);
  case HOW_WRAPPED:
    return g_strdupv (raw);
  case HOW_BUILD:
  default:
    return devd_sandbox_wrap_build (raw, job->src, job->build, error);
  }
}

/* runs the job's current step; a failure to start it ends the job */
/* ---- a terminal's output: the text, without the terminal's escapes ---- */

enum { T_TEXT, T_ESC, T_CSI, T_OSC, T_OSC_ESC, T_SKIP };

static void
term_newline (Job *job, GString *out)
{
  if (job->term_line)
    g_string_append_c (out, '\n');
  job->term_line = FALSE;
}

/* A terminal program redraws: a cursor moved up or home, a line erased or a carriage return start a new line here, so
 * that what was written before stays apart from what comes after (a link is never joined to the next word) */
static void
term_clean (Job *job, const guchar *in, gsize n, GString *out)
{
  for (gsize i = 0; i < n; i++) {
    guchar c = in[i];

    switch (job->term_state) {
    case T_TEXT:
      if (c == 0x1b)
        job->term_state = T_ESC;
      else if (c == '\r' || c == '\n')
        term_newline (job, out);
      else if (c == '\t' || (c >= 0x20 && c != 0x7f)) {
        g_string_append_c (out, (char) c);
        job->term_line = TRUE;
      }
      break;
    case T_ESC:
      job->term_state = c == '[' ? T_CSI : c == ']' ? T_OSC : strchr ("()*+#%", c) ? T_SKIP : T_TEXT;
      break;
    case T_CSI:
      if (c >= 0x40 && c <= 0x7e) {
        if (strchr ("ABEFGHJKSTdf", c))
          term_newline (job, out);
        else if (c == 'C' && job->term_line)
          g_string_append_c (out, ' ');
        job->term_state = T_TEXT;
      }
      break;
    case T_OSC:
      job->term_state = c == 0x07 ? T_TEXT : c == 0x1b ? T_OSC_ESC : T_OSC;
      break;
    case T_OSC_ESC:
      job->term_state = c == '\\' ? T_TEXT : T_OSC;
      break;
    default:
      job->term_state = T_TEXT;
    }
  }
}

/* what the terminal has: into the log, cleaned; FALSE once it is closed (the program and all it started are gone) */
static gboolean
term_read (Job *job)
{
  guchar buf[4096];
  ssize_t n;

  while ((n = read (job->term_fd, buf, sizeof buf)) > 0) {
    g_autoptr (GString) out = g_string_new (NULL);
    g_autofree char *text = NULL;

    term_clean (job, buf, (gsize) n, out);
    if (out->len) {
      text = g_utf8_make_valid (out->str, out->len);
      log_line (job->id, text);
    }
  }
  return n < 0 && (errno == EAGAIN || errno == EINTR);
}

static gboolean
on_term (int fd, GIOCondition condition, gpointer data)
{
  Job *job = data;

  if (term_read (job))
    return G_SOURCE_CONTINUE;
  job->term_watch = 0;
  term_close (job);
  return G_SOURCE_REMOVE;
}

static void
term_close (Job *job)
{
  if (job->term_fd >= 0) {
    term_read (job);
    if (job->term_line)
      log_line (job->id, "\n");
    job->term_line = FALSE;
    close (job->term_fd);
  }
  job->term_fd = -1;
  if (job->term_watch)
    g_source_remove (job->term_watch);
  job->term_watch = 0;
}

/* a pty: its devd end in job->term_fd, the program's end returned (-1 and `error` when there is none) */
static int
term_open (Job *job, GError **error)
{
  struct winsize size = { .ws_row = 50, .ws_col = 1000 };
  char name[128];
  int master = posix_openpt (O_RDWR | O_NOCTTY | O_CLOEXEC), slave = -1;

  if (master < 0 || grantpt (master) != 0 || unlockpt (master) != 0 || ptsname_r (master, name, sizeof name) != 0 ||
      (slave = open (name, O_RDWR | O_NOCTTY | O_CLOEXEC)) < 0) {
    g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno), "cannot make a terminal: %s", g_strerror (errno));
    if (master >= 0)
      close (master);
    return -1;
  }
  ioctl (master, TIOCSWINSZ, &size);
  g_unix_set_fd_nonblocking (master, TRUE, NULL);
  job->term_fd = master;
  job->term_state = T_TEXT;
  job->term_line = FALSE;
  return slave;
}

gboolean
devd_jobs_input (guint id, const char *text, GError **error)
{
  Job *job = g_hash_table_lookup (J.jobs, GUINT_TO_POINTER (id));
  /* as it is, and the Enter key (a carriage return, as a terminal's) at the end */
  g_autofree char *keys = g_str_has_suffix (text, "\n") ? g_strndup (text, strlen (text) - 1) : g_strdup (text);
  g_autofree char *typed = g_strconcat (keys, "\r", NULL);
  gsize left = strlen (typed);
  const char *at = typed;

  if (!job || !job->terminal || job->term_fd < 0 || !job->proc) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS, "job %u is not running on a terminal", id);
    return FALSE;
  }
  while (left) {
    ssize_t n = write (job->term_fd, at, left);

    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0) {
      g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "cannot type into job %u: %s", id,
                   n < 0 ? g_strerror (errno) : "it takes no more");
      return FALSE;
    }
    at += n;
    left -= (gsize) n;
  }
  return TRUE;
}

static void
start_job (Job *job)
{
  Step *step = job->steps->pdata[job->step];
  g_auto (GStrv) wrapped = NULL;
  g_auto (GStrv) argv = NULL;
  g_autofree char *path = devd_log_path (job->id);
  g_autofree char *dir = devd_logs_dir ();
  g_autofree char *command = NULL;
  g_autofree char *header = NULL;
  g_autoptr (GSubprocessLauncher) launcher = NULL;
  GError *error = NULL;
  int fd;

  if (job->step == 0 && !devd_sandbox_enabled () && job->kind != KIND_INSTALL) {
    log_line (job->id, "[the developer sandbox is off: this runs with your own rights]\n");
    devd_db_audit ("sandbox-off", job->project, kind_names[job->kind]);
  }
  if (job->step == 0 && !devd_caps_enabled () && job->kind != KIND_INSTALL) {
    log_line (job->id, "[the resource limits are off: this may use all of the memory and the processor]\n");
    devd_db_audit ("caps-off", job->project, kind_names[job->kind]);
  }

  /* devd's own work: at once */
  if (step->func) {
    StepResult r = step->func (job, &error);

    if (r == STEP_DONE)
      next_step (job, 0);
    else if (r == STEP_FAILED) {
      g_autofree char *message = g_strdup (error ? error->message : "it failed");

      g_clear_error (&error);
      fail (job, message, 1);
    }
    return;                      /* STEP_WAIT: step_finished goes on */
  }

  /* everything of the project's runs through the developer sandbox (devd-sandbox.h), in a scope with the resource
   * caps (devd-caps.h), or does not run */
  wrapped = sandboxed (job, step, &error);
  if (wrapped) {
    g_autofree char *description = *job->project ? g_strdup_printf ("vibeos-devd job %u: %s of %s (%s)", job->id,
                                                                     kind_names[job->kind], job->project, step->phase)
                                                 : g_strdup_printf ("vibeos-devd job %u: %s (%s)", job->id,
                                                                    kind_names[job->kind], step->phase);

    argv = devd_caps_wrap (wrapped, description, &error);
  }
  if (!argv) {
    log_line (job->id, error->message);
    log_line (job->id, "\n");
    if (J.events.failed)
      J.events.failed (job->id, error->message, J.data);
    g_clear_error (&error);
    finish (job, "failed", 126);
    return;
  }
  command = command_line (argv);
  header = g_strdup_printf ("%s$ %s\n", log_ends_line (job->id) ? "" : "\n", command);

  if (g_mkdir_with_parents (dir, 0700) != 0 ||
      (fd = g_open (path, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0600)) < 0) {
    g_autofree char *message = g_strdup_printf ("cannot write the log %s: %s", path, g_strerror (errno));

    if (J.events.failed)
      J.events.failed (job->id, message, J.data);
    finish (job, "failed", 1);
    return;
  }
  if (write (fd, header, strlen (header)) < 0)
    g_debug ("cannot write %s", path);

  if (job->terminal) {
    int slave = term_open (job, &error);

    close (fd);
    if (slave < 0) {
      g_autofree char *message = g_strdup (error->message);

      g_clear_error (&error);
      fail (job, message, 126);
      return;
    }
    launcher = g_subprocess_launcher_new (G_SUBPROCESS_FLAGS_NONE);
    g_subprocess_launcher_take_stdin_fd (launcher, dup (slave));
    g_subprocess_launcher_take_stdout_fd (launcher, dup (slave));
    g_subprocess_launcher_take_stderr_fd (launcher, slave);
  } else {
    launcher = g_subprocess_launcher_new (G_SUBPROCESS_FLAGS_STDERR_MERGE);
    g_subprocess_launcher_take_stdout_fd (launcher, fd);
    g_subprocess_launcher_set_stdin_file_path (launcher, "/dev/null");
  }
  if (job->token && *job->token)
    g_subprocess_launcher_setenv (launcher, "XDG_ACTIVATION_TOKEN", job->token, TRUE);
  g_subprocess_launcher_set_cwd (launcher, step->cwd ? step->cwd : job->cwd);
  g_subprocess_launcher_set_child_setup (launcher, new_session, NULL, NULL);
  job->proc = g_subprocess_launcher_spawnv (launcher, (const char *const *) argv, &error);
  if (!job->proc) {
    g_autofree char *message = g_strdup_printf ("cannot start %s: %s", argv[0], error->message);

    g_clear_error (&error);
    log_line (job->id, message);
    log_line (job->id, "\n");
    if (J.events.failed)
      J.events.failed (job->id, message, J.data);
    finish (job, "failed", 127);
    return;
  }
  {
    const char *pid = g_subprocess_get_identifier (job->proc);

    if (pid)
      devd_db_job_set_pid (job->id, atoi (pid), devd_process_start (atoi (pid)));
  }
  /* the program's end of the terminal is the program's alone: once it and all it started are gone, devd's end reads
   * nothing more */
  g_clear_object (&launcher);
  if (job->terminal && job->term_fd >= 0)
    job->term_watch = g_unix_fd_add (job->term_fd, G_IO_IN | G_IO_HUP | G_IO_ERR, on_term, job);
  if (J.events.progress && job->steps->len > 1)
    J.events.progress (job->id, step->phase, J.data);
  g_subprocess_wait_async (job->proc, NULL, on_step_done, job);
}

static int
build_timeout (void)
{
  const char *t = g_getenv ("VIBEOS_DEVD_BUILD_TIMEOUT");

  return t ? atoi (t) : DEFAULT_TIMEOUT_S;
}

static void
start_next_build (void)
{
  Job *next;

  if (J.building || !(next = g_queue_pop_head (&J.queue)))
    return;
  begin_build (next);
}

/* The job's state is named when it was stopped, failed to start or timed out; NULL: from the exit status */
static void
finish (Job *job, const char *state, int exit_status)
{
  g_autofree char *footer = NULL;
  g_autofree char *why = NULL;     /* a session's end, for the user */
  const char *final_state = state;
  gint64 now = g_get_real_time () / G_USEC_PER_SEC;
  guint id = job->id;

  term_close (job);              /* (what it wrote last goes first) */
  if (job->timed_out) {
    g_autofree char *message = g_strdup_printf ("the %s ran for more than %d s and was stopped",
                                                job->kind == KIND_SESSION ? "session" : "job",
                                                job->timeout_s > 0 ? job->timeout_s : build_timeout ());

    log_note (id, "%s", message);
    if (J.events.failed)
      J.events.failed (id, message, J.data);
    final_state = job->kind == KIND_SESSION ? "cancelled" : "failed";
    why = g_steal_pointer (&message);
  } else if (job->cancelled && !g_strcmp0 (job->stopped_by, "signed-in")) {
    /* a sign-in that signed in, and whose program did not end by itself */
    final_state = "succeeded";
    why = g_strdup ("signed in");
    log_note (id, "[%s]", why);
  } else if (job->cancelled) {
    final_state = "cancelled";
    if (!g_strcmp0 (job->stopped_by, "dev-mode"))
      why = g_strdup ("Vibe Dev mode was turned off, which stops every coding agent");
    else if (!g_strcmp0 (job->stopped_by, "abandoned"))
      why = g_strdup ("the program that started the sign-in went away");
    else if (job->kind == KIND_SESSION)
      why = g_strdup ("it was stopped");
    if (why && job->kind == KIND_SESSION)
      log_note (id, "[%s]", why);
  } else if (!state && exit_status < 0) {
    /* a signal devd did not send: the resource caps' (devd-caps.h) out-of-memory stop, or another program's */
    g_autofree char *message =
      devd_caps_enabled ()
        ? g_strdup_printf ("the job was stopped by signal %d: a job that uses more memory or more tasks than its limits "
                           "allow is stopped", -exit_status)
        : g_strdup_printf ("the job was stopped by signal %d", -exit_status);

    log_line (id, message);
    log_line (id, "\n");
    if (J.events.failed)
      J.events.failed (id, message, J.data);
    final_state = "failed";
  } else if (!final_state) {
    final_state = exit_status == 0 ? "succeeded" : "failed";
  }
  footer = g_strdup_printf ("%s[%s, exit status %d]\n", log_ends_line (id) ? "" : "\n", final_state, exit_status);
  log_line (id, footer);
  if (job->kind == KIND_SESSION) {
    if (!why && !strcmp (final_state, "failed"))
      why = exit_status > 0 ? g_strdup_printf ("the agent ended with exit status %d", exit_status)
                            : g_strdup ("the agent could not start, or was stopped");
    devd_db_session_end (id, job->cancelled || job->timed_out ? (job->stopped_by ? job->stopped_by : "user") : "",
                         why);
  }
  devd_db_job_update (id, final_state, exit_status, job->started, now);
  devd_db_audit (final_state, job->project, kind_names[job->kind]);

  g_hash_table_remove (J.jobs, GUINT_TO_POINTER (id));
  g_queue_remove (&J.queue, job);
  if (J.building == job)
    J.building = NULL;
  if (J.events.completed)
    J.events.completed (id, final_state, exit_status, J.data);
  job_free (job);
  start_next_build ();
}

/* ---- planning ------------------------------------------------------------------------------------------------- */

static Step *
add_step (Job *job, How how, const char *phase, ...)
{
  GPtrArray *argv = g_ptr_array_new ();
  Step *step = g_new0 (Step, 1);
  va_list ap;
  const char *arg;

  va_start (ap, phase);
  while ((arg = va_arg (ap, const char *)))
    g_ptr_array_add (argv, g_strdup (arg));
  va_end (ap);
  g_ptr_array_add (argv, NULL);
  step->phase = g_strdup (phase);
  step->argv = (char **) g_ptr_array_free (argv, FALSE);
  step->how = how;
  g_ptr_array_add (job->steps, step);
  return step;
}

static void
add_work (Job *job, const char *phase, StepFunc func)
{
  Step *step = g_new0 (Step, 1);

  step->phase = g_strdup (phase);
  step->func = func;
  g_ptr_array_add (job->steps, step);
}

/* a step to come right after the one running (devd's work decides it) */
static Step *
insert_next (Job *job, Step *step)
{
  g_ptr_array_insert (job->steps, job->step + 1, step);
  return step;
}

static Step *
tool_step (const char *phase, char **argv, const char *const *ro, const char *const *rw, const char *cwd)
{
  Step *step = g_new0 (Step, 1);

  step->phase = g_strdup (phase);
  step->argv = argv;
  step->how = HOW_TOOL;
  step->ro = g_strdupv ((char **) ro);
  step->rw = g_strdupv ((char **) rw);
  step->cwd = g_strdup (cwd);
  return step;
}

/* The project's subprojects directory, when it is one of its own: a directory, not a link, whose real path is the
 * project's own followed by "subprojects". The fetch step binds it writable by its path, so it is looked at again right
 * before that step starts. NULL with the reason otherwise. */
static char *
own_subprojects (const char *src, GError **error)
{
  g_autofree char *path = g_build_filename (src, "subprojects", NULL);
  g_autofree char *real_src = realpath (src, NULL);
  g_autofree char *real = realpath (path, NULL);
  g_autofree char *expected = real_src ? g_build_filename (real_src, "subprojects", NULL) : NULL;
  GStatBuf st;

  if (g_lstat (path, &st) != 0 || !S_ISDIR (st.st_mode) || !real || !expected || strcmp (real, expected) != 0) {
    g_set_error_literal (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED,
                         "subprojects is not a directory of the project's own (a link?): Meson's wraps are fetched "
                         "into the project's own subprojects directory only");
    return NULL;
  }
  return g_steal_pointer (&path);
}

/* Whether the project has Meson wraps (subprojects/<name>.wrap): 0 none, 1 some (`dir` is its subprojects directory),
 * -1 a subprojects that is not its own (the reason in `error`) */
static int
wraps_of (const char *src, char **dir, GError **error)
{
  g_autofree char *path = g_build_filename (src, "subprojects", NULL);
  g_autoptr (GDir) d = NULL;
  const char *name;
  GStatBuf st;

  *dir = NULL;
  if (g_lstat (path, &st) != 0)
    return 0;
  if (!(*dir = own_subprojects (src, error)))
    return -1;
  if ((d = g_dir_open (path, 0, NULL)))
    while ((name = g_dir_read_name (d))) {
      g_autofree char *wrap = g_build_filename (path, name, NULL);

      if (g_str_has_suffix (name, ".wrap") && g_lstat (wrap, &st) == 0 && S_ISREG (st.st_mode))
        return 1;
    }
  g_clear_pointer (dir, g_free);
  return 0;
}

/* What a build does now: fetch the wraps when the project has any (with the network; devd-sandbox.h), configure when
 * there is no build directory yet, then compile, both offline. A project without wraps builds as it always has.
 * (devd_jobs_build has refused a subprojects directory that is not the project's own.) */
static void
plan_build (Job *job, const char *src, const char *build)
{
  g_autofree char *ninja = g_build_filename (build, "build.ninja", NULL);
  g_autofree char *subprojects = NULL;
  gboolean wraps = wraps_of (src, &subprojects, NULL) > 0;

  job->cwd = g_strdup (src);
  job->src = g_strdup (src);
  job->build = g_strdup (build);
  if (wraps)
    add_step (job, HOW_FETCH, "fetch", "meson", "subprojects", "download", "--sourcedir", src, NULL);
  if (!g_file_test (ninja, G_FILE_TEST_EXISTS)) {
    if (wraps)
      add_step (job, HOW_BUILD, "configure", "meson", "setup", "--wrap-mode=nodownload", build, src, NULL);
    else
      add_step (job, HOW_BUILD, "configure", "meson", "setup", build, src, NULL);
  }
  add_step (job, HOW_BUILD, "compile", "meson", "compile", "-C", build, NULL);
}

static Job *
job_new (const char *project, Kind kind)
{
  Job *job = g_new0 (Job, 1);

  job->term_fd = -1;
  job->project = g_strdup (project);
  job->kind = kind;
  job->steps = g_ptr_array_new_with_free_func ((GDestroyNotify) step_free);
  job->id = devd_db_job_add (project, kind_names[kind]);
  if (!job->id) {
    job_free (job);
    return NULL;
  }
  g_hash_table_insert (J.jobs, GUINT_TO_POINTER (job->id), job);
  return job;
}

static void
mark_started (Job *job)
{
  job->started = g_get_real_time () / G_USEC_PER_SEC;
  devd_db_job_update (job->id, "running", -1, job->started, 0);
  if (J.events.started)
    J.events.started (job->id, job->project, kind_names[job->kind], J.data);
}

/* a build begins: it is the one running, its clock starts */
static void
begin_build (Job *job)
{
  int timeout = job->timeout_s ? job->timeout_s : build_timeout ();

  J.building = job;
  mark_started (job);
  if (timeout > 0)
    job->timeout_id = g_timeout_add_seconds (timeout, on_timeout, job);
  start_job (job);
}

/* it begins now, or when the build before it is done; `job` may be gone once it has begun */
static void
enqueue (Job *job)
{
  if (J.building)
    g_queue_push_tail (&J.queue, job);
  else
    begin_build (job);
}

guint
devd_jobs_build (const char *project, GError **error)
{
  g_autofree char *src = devd_project_path (project, error);
  g_autofree char *build = NULL;
  g_autofree char *meson = NULL;
  g_autofree char *subprojects = NULL;
  Job *job;
  guint id;

  if (!src)
    return 0;
  if ((job = find_for (project, KIND_BUILD)))
    return job->id;
  meson = g_build_filename (src, "meson.build", NULL);
  if (!g_file_test (meson, G_FILE_TEST_IS_REGULAR)) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "%s has no meson.build", project);
    return 0;
  }
  /* nothing is queued that could not run as it must */
  if (!devd_sandbox_check (error) || !devd_caps_check (error))
    return 0;
  if (wraps_of (src, &subprojects, error) < 0)
    return 0;
  build = devd_build_dir (project);
  if (g_mkdir_with_parents (build, 0700) != 0) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "cannot make %s: %s", build, g_strerror (errno));
    return 0;
  }
  if (!(job = job_new (project, KIND_BUILD))) {
    g_set_error_literal (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "cannot record the job in the database");
    return 0;
  }
  id = job->id;
  plan_build (job, src, build);
  devd_db_audit ("build", project, NULL);
  enqueue (job);
  return id;
}

static char *preview_dir (const char *project);

/* the USB devices the manifest lists, those that are ones (a manifest with problems may have others) */
static char **
usb_devices (const VdManifest *m)
{
  GPtrArray *out = g_ptr_array_new ();

  for (guint i = 0; m && m->usb[i]; i++) {
    char *id = vd_usb_id_normalize (m->usb[i]);

    if (id)
      g_ptr_array_add (out, id);
  }
  g_ptr_array_add (out, NULL);
  return (char **) g_ptr_array_free (out, FALSE);
}

guint
devd_jobs_run (const char *project, const char *token, GError **error)
{
  g_autofree char *dir = devd_project_path (project, error);
  g_autofree char *exe = NULL;
  Job *job;
  guint id;

  if (!dir)
    return 0;
  if ((job = find_for (project, KIND_RUN)))
    return job->id;
  if (!devd_sandbox_check (error) || !devd_caps_check (error))
    return 0;
  exe = devd_project_executable (project, error);
  if (!exe)
    return 0;
  if (!g_file_test (exe, G_FILE_TEST_IS_REGULAR) || !g_file_test (exe, G_FILE_TEST_IS_EXECUTABLE)) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "%s is not built: build it first", project);
    return 0;
  }
  if (!(job = job_new (project, KIND_RUN))) {
    g_set_error_literal (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "cannot record the job in the database");
    return 0;
  }
  id = job->id;
  {
    g_autoptr (VdManifest) m = devd_project_manifest (project, NULL);

    job->permissions = m ? g_strdupv (m->permissions) : g_new0 (char *, 1);
    job->usb = usb_devices (m);
  }
  job->src = g_strdup (dir);
  job->build = devd_build_dir (project);
  job->cwd = g_steal_pointer (&dir);
  job->token = token && *token ? g_strdup (token) : NULL;
  /* the folder through which the window gives its picture (Screenshot), there before the app is */
  if (devd_sandbox_enabled ()) {
    g_autofree char *pdir = preview_dir (project);

    g_mkdir_with_parents (pdir, 0700);
  }
  add_step (job, HOW_PREVIEW, "run", exe, NULL);
  devd_db_audit ("run", project, NULL);
  mark_started (job);
  start_job (job);               /* `job` may be gone after this */
  return id;
}

/* where the preview leaves its picture: its own data directory in the sandbox (vibeos-sandbox's layout), the folder
 * libvibeos's windows look for (vibeos-style.c, "the preview's picture") */
static char *
preview_dir (const char *project)
{
  return g_build_filename (g_get_user_data_dir (), "vibeos-sandbox", "data", project, ".local", "share",
                           "vibeos-preview", NULL);
}

GBytes *
devd_jobs_screenshot (const char *project, GError **error)
{
  g_autofree char *dir = devd_project_path (project, error);
  g_autofree char *pdir = NULL, *request = NULL, *shot = NULL, *number = NULL;
  static guint serial;
  gint64 end;

  if (!dir)
    return NULL;
  if (!find_for (project, KIND_RUN)) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FILE_NOT_FOUND, "%s is not running: start it with vibe_app_launch",
                 project);
    return NULL;
  }
  if (!devd_sandbox_enabled ()) {
    g_set_error_literal (error, G_DBUS_ERROR, G_DBUS_ERROR_NOT_SUPPORTED,
                         "a picture of the preview needs the developer sandbox, which is off here");
    return NULL;
  }
  pdir = preview_dir (project);
  if (g_mkdir_with_parents (pdir, 0700) != 0) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "cannot make %s", pdir);
    return NULL;
  }
  /* the pictures of earlier asks go; the number is new each time, so a late old one is not taken for this one's */
  {
    g_autoptr (GDir) d = g_dir_open (pdir, 0, NULL);
    const char *name;

    while (d && (name = g_dir_read_name (d))) {
      g_autofree char *old = g_build_filename (pdir, name, NULL);

      if (g_str_has_prefix (name, "shot-"))
        g_unlink (old);
    }
  }
  number = g_strdup_printf ("%" G_GINT64_FORMAT "%u", g_get_real_time () / 1000, ++serial);
  shot = g_strdup_printf ("%s/shot-%s.png", pdir, number);
  request = g_build_filename (pdir, "request", NULL);
  if (!g_file_set_contents (request, number, -1, NULL)) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "cannot ask the app for its picture");
    return NULL;
  }
  end = g_get_monotonic_time () + 5 * G_USEC_PER_SEC;
  while (g_get_monotonic_time () < end) {
    gchar *data = NULL;
    gsize len = 0;

    if (g_file_get_contents (shot, &data, &len, NULL)) {
      g_unlink (shot);
      /* a PNG, and not more than a phone's screen at three times can be */
      if (len < 8 || len > 8 * 1024 * 1024 || memcmp (data, "\x89PNG", 4) != 0) {
        g_free (data);
        g_set_error_literal (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "the app's picture is not usable");
        return NULL;
      }
      return g_bytes_new_take (data, len);
    }
    g_usleep (50 * 1000);
  }
  g_set_error_literal (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED,
                       "the app did not answer: is its window shown, and made with vibeos_window_new?");
  return NULL;
}

guint
devd_jobs_session (const char *project, const char *what, char **argv, const char *cwd, int timeout_s,
                   gboolean terminal, GError **error)
{
  Step *step;
  Job *job;
  guint id;

  if (!(job = job_new (project, KIND_SESSION))) {
    g_set_error_literal (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "cannot record the job in the database");
    return 0;
  }
  id = job->id;
  job->src = g_strdup (cwd);
  job->cwd = g_strdup (cwd);
  job->timeout_s = timeout_s;
  job->terminal = terminal;
  step = g_new0 (Step, 1);
  step->phase = g_strdup (what);
  step->argv = g_strdupv (argv);
  step->how = HOW_WRAPPED;
  g_ptr_array_add (job->steps, step);
  return id;
}

void
devd_jobs_session_begin (guint id)
{
  Job *job = g_hash_table_lookup (J.jobs, GUINT_TO_POINTER (id));

  if (!job)
    return;
  mark_started (job);
  if (job->timeout_s > 0)
    job->timeout_id = g_timeout_add_seconds (job->timeout_s, on_timeout, job);
  start_job (job);               /* `job` may be gone after this */
}

/* ---- packages (devd-package.h) -------------------------------------------------------------------------------- */

static char *
in_pkg (Job *job, const char *name)
{
  return g_build_filename (job->pkg, name, NULL);
}

static char *
in_out (Job *job, const char *name)
{
  return g_build_filename (job->out, name, NULL);
}

/* the tree the package installs into is made new; the package made before goes (nothing is left that a failed
 * package could be mistaken for) */
static StepResult
work_stage (Job *job, GError **error)
{
  g_autofree char *root = in_pkg (job, "root");
  const char *gone[] = { "package.ini", "lintian", "shlibs", NULL };
  g_autoptr (GDir) d = g_dir_open (job->out, 0, NULL);
  const char *name;

  devd_remove_tree (root);
  while (d && (name = g_dir_read_name (d)))
    if (g_str_has_suffix (name, ".deb")) {
      g_autofree char *path = in_out (job, name);

      devd_remove_tree (path);
    }
  for (int i = 0; gone[i]; i++) {
    g_autofree char *path = in_out (job, gone[i]);

    devd_remove_tree (path);
  }
  if (g_mkdir (root, 0755) != 0) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "cannot make %s: %s", root, g_strerror (errno));
    return STEP_FAILED;
  }
  return STEP_DONE;
}

static StepResult work_control (Job *job, GError **error);
static StepResult work_record (Job *job, GError **error);
static StepResult work_lintian (Job *job, GError **error);

/* the tree as Meson installed it: checked, the app's permissions in its desktop file, the libraries it needs */
static StepResult
work_check (Job *job, GError **error)
{
  g_autofree char *root = in_pkg (job, "root");
  g_autoptr (VdManifest) m = devd_project_manifest (job->project, error);
  g_autoptr (GPtrArray) problems = g_ptr_array_new_with_free_func (g_free);
  g_autoptr (GPtrArray) elf = g_ptr_array_new_with_free_func (g_free);
  g_autoptr (GString) note = g_string_new (NULL);
  g_autofree char *shlibdeps = g_find_program_in_path ("dpkg-shlibdeps");
  g_auto (GStrv) usb = usb_devices (m);
  guint64 size = 0;

  if (!m || !devd_package_check_tree (root, job->project, FALSE, problems, elf, &size, error))
    return STEP_FAILED;
  if (problems->len) {
    for (guint i = 0; i < problems->len; i++)
      log_note (job->id, "problem: %s", (const char *) problems->pdata[i]);
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "the package's files have %u problem%s: %s",
                 problems->len, problems->len == 1 ? "" : "s", (const char *) problems->pdata[0]);
    return STEP_FAILED;
  }
  if (!devd_package_set_permissions (root, job->project, m->permissions, usb, note, error) ||
      !devd_package_make_debian (root, error))
    return STEP_FAILED;
  if (note->len)
    log_line (job->id, note->str);
  {
    g_autofree char *list = g_strjoinv (" ", m->permissions);

    log_note (job->id, "[the desktop file declares the permissions: %s]", *list ? list : "none");
    if (usb[0]) {
      g_autofree char *devices = g_strjoinv (" ", usb);

      log_note (job->id, "[and the USB devices: %s]", devices);
    }
  }

  /* the libraries the programs need, from the packages installed here (dpkg-dev's dpkg-shlibdeps) */
  if (elf->len && shlibdeps) {
    g_autofree char *dir = in_out (job, "shlibs");
    g_autofree char *debian = g_build_filename (dir, "debian", NULL);
    g_autofree char *control = g_build_filename (debian, "control", NULL);
    g_autofree char *stub = g_strdup_printf ("Source: %s\n\nPackage: %s\nArchitecture: any\n",
                                             job->deb, job->deb);
    g_autofree char *substvars = g_build_filename (dir, "substvars", NULL);
    g_autofree char *own_lib = NULL;
    g_autofree char *pkgname = devd_package_name (job->project);
    GPtrArray *argv = g_ptr_array_new ();
    const char *ro[] = { root, "/var/lib/dpkg", NULL };
    const char *rw[] = { dir, NULL };

    if (g_mkdir_with_parents (debian, 0700) != 0 || !g_file_set_contents (control, stub, -1, error))
      return STEP_FAILED;
    g_ptr_array_add (argv, g_strdup ("dpkg-shlibdeps"));
    g_ptr_array_add (argv, g_strdup_printf ("-T%s", substvars));
    own_lib = g_build_filename (root, "usr", "lib", pkgname, NULL);
    if (g_file_test (own_lib, G_FILE_TEST_IS_DIR))
      g_ptr_array_add (argv, g_strdup_printf ("-l%s", own_lib));
    g_ptr_array_add (argv, g_strdup ("--ignore-missing-info"));
    for (guint i = 0; i < elf->len; i++)
      g_ptr_array_add (argv, g_strdup_printf ("-e%s/%s", root, (const char *) elf->pdata[i]));
    g_ptr_array_add (argv, NULL);
    insert_next (job, tool_step ("depends", (char **) g_ptr_array_free (argv, FALSE), ro, rw, dir));
    /* runs after it (insert_next puts it first, then this one before it) */
    {
      Step *s = g_new0 (Step, 1);

      s->phase = g_strdup ("control");
      s->func = work_control;
      g_ptr_array_insert (job->steps, job->step + 2, s);
    }
  } else {
    Step *s = g_new0 (Step, 1);

    if (elf->len)
      log_note (job->id, "[dpkg-shlibdeps is not installed (dpkg-dev): the package names no libraries it needs]");
    s->phase = g_strdup ("control");
    s->func = work_control;
    insert_next (job, s);
  }
  return STEP_DONE;
}

/* DEBIAN/control, then dpkg-deb, a system tool that sees the tree read-only and writes the out directory only */
static StepResult
work_control (Job *job, GError **error)
{
  g_autofree char *root = in_pkg (job, "root");
  g_autofree char *substvars = g_build_filename (job->out, "shlibs", "substvars", NULL);
  g_autoptr (VdManifest) m = devd_project_manifest (job->project, error);
  g_autoptr (GPtrArray) problems = g_ptr_array_new_with_free_func (g_free);
  g_autoptr (GPtrArray) elf = g_ptr_array_new_with_free_func (g_free);
  g_autofree char *arch = devd_package_arch (error);
  g_autofree char *depends = NULL;
  g_autofree char *deb = NULL;
  g_autofree char *dpkg_deb = NULL;
  guint64 size = 0;
  const char *ro[] = { root, NULL };
  const char *rw[] = { job->out, NULL };
  char **argv;
  Step *s;

  if (!m || !arch || !devd_package_check_tree (root, job->project, TRUE, problems, elf, &size, error))
    return STEP_FAILED;
  if (problems->len) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "the package's files changed under it: %s",
                 (const char *) problems->pdata[0]);
    return STEP_FAILED;
  }
  if (!(depends = devd_package_read_depends (substvars, error)))
    return STEP_FAILED;
  if (!devd_package_write_control (root, m, job->project, arch, depends, size, error))
    return STEP_FAILED;
  job->depends = g_steal_pointer (&depends);
  g_free (job->deb);
  {
    g_autofree char *name = devd_package_name (job->project);

    job->deb = g_strdup_printf ("%s_%s_%s.deb", name, m->version, arch);
  }
  deb = in_out (job, job->deb);
  dpkg_deb = g_find_program_in_path ("dpkg-deb");
  argv = g_new0 (char *, 6);
  argv[0] = g_strdup (dpkg_deb ? dpkg_deb : "dpkg-deb");
  argv[1] = g_strdup ("--root-owner-group");
  argv[2] = g_strdup ("--build");
  argv[3] = g_strdup (root);
  argv[4] = g_strdup (deb);
  insert_next (job, tool_step ("deb", argv, ro, rw, job->out));
  s = g_new0 (Step, 1);
  s->phase = g_strdup ("record");
  s->func = work_record;
  g_ptr_array_insert (job->steps, job->step + 2, s);
  return STEP_DONE;
}

static DevdPackageRecord *
record_of (Job *job, VdManifest *m, GError **error)
{
  g_autofree char *path = in_out (job, job->deb);
  g_autofree char *arch = devd_package_arch (error);
  DevdPackageRecord *r;
  guint64 size = 0;
  char *sha;

  if (!arch || !(sha = devd_package_sha256 (path, &size, error)))
    return NULL;
  r = g_new0 (DevdPackageRecord, 1);
  r->name = devd_package_name (job->project);
  r->version = g_strdup (m->version);
  r->arch = g_steal_pointer (&arch);
  r->file = g_strdup (job->deb);
  r->sha256 = sha;
  r->size = size;
  r->built = g_get_real_time () / G_USEC_PER_SEC;
  r->depends = g_strdup (job->depends ? job->depends : "");
  r->permissions = g_strdupv (m->permissions);
  r->usb = usb_devices (m);
  r->lintian_tags = g_new0 (char *, 1);
  r->problems = g_new0 (char *, 1);
  return r;
}

/* lintian, where it is installed: a step that writes what it found into the out directory, and the work after it */
static void
plan_lintian (Job *job, guint at)
{
  g_autofree char *lintian = g_find_program_in_path ("lintian");
  g_autofree char *deb = in_out (job, job->deb);
  g_autofree char *dir = in_out (job, "lintian");
  g_autofree char *found = g_build_filename (dir, "lintian.txt", NULL);
  /* the package read-only, and only a directory for its findings writable: the record beside the package is devd's */
  const char *ro[] = { job->out, NULL };
  const char *rw[] = { dir, NULL };
  char **argv;
  Step *s;

  if (!lintian) {
    log_note (job->id, "[lintian is not installed: only devd's own checks ran]");
    return;
  }
  if (g_mkdir_with_parents (dir, 0700) != 0) {
    log_note (job->id, "[lintian did not run: cannot make %s: %s]", dir, g_strerror (errno));
    return;
  }
  /* sh -c's $1 is lintian, $2 the package, $3 where its findings go; they are shown in the log too */
  {
    const char *const words[] = { "sh", "-c", "\"$1\" \"$2\" > \"$3\" 2>&1; cat \"$3\"", "sh", lintian, deb, found,
                                  NULL };

    argv = g_strdupv ((char **) words);
  }
  g_ptr_array_insert (job->steps, at, tool_step ("lintian", argv, ro, rw, dir));
  s = g_new0 (Step, 1);
  s->phase = g_strdup ("lintian-record");
  s->func = work_lintian;
  g_ptr_array_insert (job->steps, at + 1, s);
}

static StepResult
work_record (Job *job, GError **error)
{
  g_autoptr (VdManifest) m = devd_project_manifest (job->project, error);
  g_autoptr (DevdPackageRecord) r = NULL;
  g_autofree char *path = NULL;

  if (!m || !(r = record_of (job, m, error)) || !devd_package_record_save (job->project, r, error))
    return STEP_FAILED;
  path = in_out (job, job->deb);
  log_note (job->id, "[made %s: %s, %" G_GUINT64_FORMAT " bytes, sha256 %s]", r->name, path, r->size, r->sha256);
  plan_lintian (job, job->step + 1);
  return STEP_DONE;
}

/* what lintian said, in the record: advice (a local package is not one of Debian's: it has no copyright file or
 * changelog, for one) */
static StepResult
work_lintian (Job *job, GError **error)
{
  g_autofree char *found = g_build_filename (job->out, "lintian", "lintian.txt", NULL);
  g_autofree char *text = NULL;
  g_auto (GStrv) lines = NULL;
  g_autoptr (DevdPackageRecord) r = devd_package_record_load (job->project);
  GPtrArray *tags = g_ptr_array_new ();
  guint errors = 0, warnings = 0;
  gsize len = 0;

  if (!r) {
    g_ptr_array_free (tags, TRUE);
    g_set_error_literal (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "the package's record is gone");
    return STEP_FAILED;
  }
  if (g_file_get_contents (found, &text, &len, NULL) && len <= 4 * 1024 * 1024 && g_utf8_validate (text, len, NULL)) {
    lines = g_strsplit (text, "\n", -1);
    for (int i = 0; lines[i] && tags->len < LINTIAN_MAX_TAGS; i++) {
      const char *l = lines[i];

      if (strlen (l) > 3 && strchr ("EWIPXCO", l[0]) && l[1] == ':' && l[2] == ' ') {
        g_ptr_array_add (tags, g_strndup (l, 300));
        errors += l[0] == 'E';
        warnings += l[0] == 'W';
      }
    }
  }
  g_ptr_array_add (tags, NULL);
  g_strfreev (r->lintian_tags);
  r->lintian_tags = (char **) g_ptr_array_free (tags, FALSE);
  g_free (r->lintian);
  r->lintian = g_strdup ("ran");
  if (!devd_package_record_save (job->project, r, error))
    return STEP_FAILED;
  log_note (job->id, "[lintian: %u error%s, %u warning%s, as advice: a local package is not one of Debian's]",
            errors, errors == 1 ? "" : "s", warnings, warnings == 1 ? "" : "s");
  return STEP_DONE;
}

/* the package's directories, made when they are not there */
static gboolean
package_dirs (Job *job, GError **error)
{
  job->pkg = devd_package_build_dir (job->project);
  job->out = devd_package_out_dir (job->project);
  if (g_mkdir_with_parents (job->pkg, 0700) != 0 || g_mkdir_with_parents (job->out, 0700) != 0) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "cannot make the package's directories: %s",
                 g_strerror (errno));
    return FALSE;
  }
  return TRUE;
}

static Job *
package_job_of (const char *project)
{
  Job *job = find_for (project, KIND_PACKAGE);

  return job ? job : find_for (project, KIND_VALIDATE);
}

guint
devd_jobs_package (const char *project, GError **error)
{
  g_autofree char *src = devd_project_path (project, error);
  g_autofree char *subprojects = NULL;
  g_autofree char *arch = NULL;
  g_autofree char *build = NULL;
  g_autofree char *ninja = NULL;
  g_autofree char *root = NULL;
  Job *job;
  guint id;
  int wraps;

  if (!src)
    return 0;
  if ((job = find_for (project, KIND_PACKAGE)))
    return job->id;
  if ((job = find_for (project, KIND_INSTALL))) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "%s is being installed (job %u): wait for it", project,
                 job->id);
    return 0;
  }
  if (!devd_package_check_project (project, error) || !(arch = devd_package_arch (error)))
    return 0;
  if (!devd_sandbox_check (error) || !devd_caps_check (error))
    return 0;
  if ((wraps = wraps_of (src, &subprojects, error)) < 0)
    return 0;
  if (!(job = job_new (project, KIND_PACKAGE))) {
    g_set_error_literal (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "cannot record the job in the database");
    return 0;
  }
  id = job->id;
  if (!package_dirs (job, error)) {
    finish (job, "failed", 1);
    return 0;
  }
  job->cwd = g_strdup (src);
  job->src = g_strdup (src);
  job->deb = devd_package_name (project);      /* the stub's name, until there is a version */
  build = in_pkg (job, "build");
  root = in_pkg (job, "root");
  ninja = g_build_filename (build, "build.ninja", NULL);
  /* the same steps as a build, in a build directory of the package's own, for /usr */
  if (wraps > 0)
    add_step (job, HOW_FETCH, "fetch", "meson", "subprojects", "download", "--sourcedir", src, NULL);
  if (!g_file_test (ninja, G_FILE_TEST_EXISTS)) {
    if (wraps > 0)
      add_step (job, HOW_PACKAGE, "configure", "meson", "setup", "--prefix=/usr", "--wrap-mode=nodownload", build, src,
                NULL);
    else
      add_step (job, HOW_PACKAGE, "configure", "meson", "setup", "--prefix=/usr", build, src, NULL);
  }
  add_step (job, HOW_PACKAGE, "compile", "meson", "compile", "-C", build, NULL);
  add_work (job, "stage", work_stage);
  add_step (job, HOW_PACKAGE, "install", "meson", "install", "-C", build, "--no-rebuild", "--destdir", root, NULL);
  /* from here on nothing of the project's runs: devd's checks, then the system's own tools */
  add_work (job, "check", work_check);
  devd_db_audit ("package", project, NULL);
  enqueue (job);
  return id;
}

/* the package made last, as it is: its files checked again, lintian */
static StepResult
work_validate (Job *job, GError **error)
{
  g_autoptr (DevdPackageRecord) r = devd_package_record_load (job->project);
  g_autoptr (GPtrArray) problems = NULL;
  g_autoptr (GPtrArray) elf = g_ptr_array_new_with_free_func (g_free);
  g_autofree char *root = in_pkg (job, "root");
  guint64 size;

  if (!r) {
    g_set_error_literal (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "there is no package: make one first");
    return STEP_FAILED;
  }
  /* the problems of the package as it is now; those its last check found are not carried over */
  g_strfreev (r->problems);
  r->problems = g_new0 (char *, 1);
  if (!devd_package_record_save (job->project, r, error))
    return STEP_FAILED;
  problems = devd_package_problems (job->project);
  if (!g_file_test (root, G_FILE_TEST_IS_DIR))
    g_ptr_array_add (problems, g_strdup ("package: the tree it was made from is gone: make it again"));
  else if (!devd_package_check_tree (root, job->project, TRUE, problems, elf, &size, error))
    return STEP_FAILED;
  if (problems->len) {
    g_ptr_array_add (problems, NULL);
    g_strfreev (r->problems);
    r->problems = g_strdupv ((char **) problems->pdata);
    g_ptr_array_remove_index (problems, problems->len - 1);
    devd_package_record_save (job->project, r, NULL);
    for (guint i = 0; i < problems->len; i++)
      log_note (job->id, "problem: %s", (const char *) problems->pdata[i]);
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "the package has %u problem%s: %s", problems->len,
                 problems->len == 1 ? "" : "s", (const char *) problems->pdata[0]);
    return STEP_FAILED;
  }
  g_free (job->deb);
  job->deb = g_strdup (r->file);
  log_note (job->id, "[%s: devd's checks found no problem]", r->file);
  plan_lintian (job, job->step + 1);
  return STEP_DONE;
}

guint
devd_jobs_validate (const char *project, GError **error)
{
  g_autofree char *src = devd_project_path (project, error);
  g_autoptr (DevdPackageRecord) r = NULL;
  Job *job;
  guint id;

  if (!src)
    return 0;
  if ((job = package_job_of (project)))
    return job->id;
  if (!(r = devd_package_record_load (project))) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "%s has no package: make one first", project);
    return 0;
  }
  if (!devd_sandbox_check (error) || !devd_caps_check (error))
    return 0;
  if (!(job = job_new (project, KIND_VALIDATE))) {
    g_set_error_literal (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "cannot record the job in the database");
    return 0;
  }
  id = job->id;
  if (!package_dirs (job, error)) {
    finish (job, "failed", 1);
    return 0;
  }
  job->cwd = g_strdup (job->out);
  job->src = g_strdup (src);
  add_work (job, "check", work_validate);
  devd_db_audit ("validate", project, NULL);
  enqueue (job);
  return id;
}

/* ---- installs (devd-install.h) -------------------------------------------------------------------------------- */

static void
on_install_progress (const char *status, int percent, gpointer data)
{
  Job *job = data;

  if (!g_strcmp0 (status, job->install_status))
    return;
  g_free (job->install_status);
  job->install_status = g_strdup (status);
  log_note (job->id, "[App Installer: %s]", status);
  if (J.events.progress)
    J.events.progress (job->id, status, J.data);
}

static void
on_install_done (const char *result, const char *message, gpointer data)
{
  Job *job = data;

  log_note (job->id, "[App Installer: %s] %s", result, message);
  if (!strcmp (result, "done")) {
    finish (job, NULL, 0);
  } else if (!strcmp (result, "cancelled")) {
    job->cancelled = TRUE;
    finish (job, "cancelled", -1);
  } else {
    g_autofree char *text = g_strdup_printf ("App Installer: %s: %s", result, *message ? message : "no reason given");

    if (J.events.failed)
      J.events.failed (job->id, text, J.data);
    finish (job, "failed", 1);
  }
}

static StepResult
work_install (Job *job, GError **error)
{
  g_autoptr (DevdPackageRecord) r = devd_package_record_load (job->project);
  g_autoptr (GPtrArray) problems = devd_package_problems (job->project);
  g_autofree char *path = NULL;

  if (!r || problems->len) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "the package cannot be installed: %s",
                 problems->len ? (const char *) problems->pdata[0] : "there is none");
    return STEP_FAILED;
  }
  path = devd_package_record_path (job->project, r);
  log_note (job->id, "[asking App Installer to install %s %s (%s): it asks you to confirm]", r->name, r->version,
            path);
  job->install = devd_install_start (path, on_install_progress, on_install_done, job, error);
  return job->install ? STEP_WAIT : STEP_FAILED;
}

guint
devd_jobs_install (const char *project, GError **error)
{
  g_autofree char *src = devd_project_path (project, error);
  g_autoptr (GPtrArray) problems = NULL;
  Job *job;
  guint id;

  if (!src)
    return 0;
  if ((job = find_for (project, KIND_INSTALL)))
    return job->id;
  if ((job = package_job_of (project))) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "the package of %s is being made or checked (job %u): "
                 "wait for it", project, job->id);
    return 0;
  }
  problems = devd_package_problems (project);
  if (problems->len) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "the package cannot be installed: %s",
                 (const char *) problems->pdata[0]);
    return 0;
  }
  if (!(job = job_new (project, KIND_INSTALL))) {
    g_set_error_literal (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "cannot record the job in the database");
    return 0;
  }
  id = job->id;
  job->src = g_strdup (src);
  job->cwd = g_strdup (src);
  add_work (job, "install", work_install);
  devd_db_audit ("install", project, NULL);
  mark_started (job);
  start_job (job);               /* `job` may be gone after this */
  return id;
}

/* ---- the rest ------------------------------------------------------------------------------------------------- */

gboolean
devd_jobs_cancel (guint id, GError **error)
{
  return devd_jobs_stop (id, "user", error);
}

pid_t
devd_jobs_process_group (guint id)
{
  Job *job = J.jobs ? g_hash_table_lookup (J.jobs, GUINT_TO_POINTER (id)) : NULL;
  const char *pid = job && job->proc ? g_subprocess_get_identifier (job->proc) : NULL;

  return pid ? (pid_t) atoi (pid) : 0;
}

gboolean
devd_jobs_is_running (guint id)
{
  return J.jobs && g_hash_table_contains (J.jobs, GUINT_TO_POINTER (id));
}

gboolean
devd_jobs_stop (guint id, const char *by, GError **error)
{
  Job *job = J.jobs ? g_hash_table_lookup (J.jobs, GUINT_TO_POINTER (id)) : NULL;

  if (!job) {
    g_autoptr (DevdJobRow) row = devd_db_job_get (id);

    if (!row)
      g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FILE_NOT_FOUND, "there is no job %u", id);
    return row != NULL;           /* a finished job: nothing to stop */
  }
  job->cancelled = TRUE;
  if (!job->stopped_by)
    job->stopped_by = g_strdup (by);
  if (job->proc)
    stop_process (job);
  else if (job->install)
    devd_install_cancel (job->install);   /* App Installer's Finished ends it */
  else
    finish (job, "cancelled", -1);   /* queued: never started */
  return TRUE;
}

void
devd_jobs_shutdown (void)
{
  GList *ids;

  if (!J.jobs)
    return;
  ids = g_hash_table_get_keys (J.jobs);
  for (GList *l = ids; l; l = l->next) {
    Job *job = g_hash_table_lookup (J.jobs, l->data);

    if (!job)
      continue;
    job->cancelled = TRUE;
    signal_group (job, SIGKILL);
    if (job->install)
      log_line (job->id, "[the daemon stopped: App Installer goes on with the install by itself]\n");
    else
      log_line (job->id, "[the daemon stopped]\n");
    if (job->kind == KIND_SESSION)
      devd_db_session_end (job->id, "", "vibeos-devd stopped, and the session with it");
    devd_db_job_update (job->id, "cancelled", -1, job->started, g_get_real_time () / G_USEC_PER_SEC);
  }
  g_list_free (ids);
}

GBytes *
devd_jobs_log_read (guint id, guint64 offset, guint64 *next)
{
  g_autofree char *path = devd_log_path (id);
  g_autofree guint8 *buffer = g_malloc (LOG_CHUNK);
  int fd = g_open (path, O_RDONLY | O_CLOEXEC, 0);
  ssize_t n = 0;

  if (fd >= 0) {
    n = pread (fd, buffer, LOG_CHUNK, (off_t) offset);
    close (fd);
  }
  if (n < 0)
    n = 0;
  *next = offset + (guint64) n;
  return g_bytes_new (buffer, (gsize) n);
}

guint64
devd_jobs_log_size (guint id)
{
  g_autofree char *path = devd_log_path (id);
  GStatBuf st;

  return g_stat (path, &st) == 0 ? (guint64) st.st_size : 0;
}
