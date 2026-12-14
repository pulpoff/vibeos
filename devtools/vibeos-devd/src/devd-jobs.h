/* Jobs: a build (Meson configure, then compile), a run of the built program, a package (the project as a .deb,
 * devd-package.h), a package's validation, an install (App Installer's, devd-install.h) and a coding agent's session
 * (devd-sessions.h). Builds, packages and validations go one at a time, in a queue; each job's process is a process
 * group of its own, so stopping it stops what it started. A job's output is a file, read by offset. Its state is in
 * the database, so it outlives the daemon. */
#pragma once

#include <gio/gio.h>
#include <sys/types.h>

G_BEGIN_DECLS

typedef struct {
  void (*started)   (guint job, const char *project, const char *kind, gpointer data);
  void (*progress)  (guint job, const char *phase, gpointer data);
  /* the reason, when it is not the program's exit status; comes before `completed` */
  void (*failed)    (guint job, const char *message, gpointer data);
  /* state: succeeded, failed or cancelled */
  void (*completed) (guint job, const char *state, int exit_status, gpointer data);
} DevdJobEvents;

void     devd_jobs_init       (const DevdJobEvents *events, gpointer data);

/* a build of the project: a new job, or the one already queued or running for it. Errors are G_DBUS_ERROR codes. */
guint    devd_jobs_build      (const char *project, GError **error);
/* the picture of the project's running preview (a PNG), asked of the app itself and waited for up to five seconds;
 * NULL with `error` when it is not running or did not answer. Blocks for that time. */
GBytes  *devd_jobs_screenshot (const char *project, GError **error);
/* the built program, in the real app sandbox, as the installed app would run: a new job, or the one already
 * running; FAILED when it is not built. `token` is an xdg-activation token (may be "" or NULL) that lets its window
 * take the front, as a launch from the shell's own launcher does; one already running keeps its own */
guint    devd_jobs_run        (const char *project, const char *token, GError **error);
/* the project as a .deb: a new job, or the one already queued or running for it */
guint    devd_jobs_package    (const char *project, GError **error);
/* the package made last, checked again (its files and lintian): a new job, or the package's own job when one is
 * queued or running */
guint    devd_jobs_validate   (const char *project, GError **error);
/* the package made last, handed to App Installer, which asks the user: a new job, or the one already running;
 * FAILED when there is no package that can be installed, or one is being made */
guint    devd_jobs_install    (const char *project, GError **error);
gboolean devd_jobs_cancel     (guint job, GError **error);
/* the same, saying who stopped it ("user", "dev-mode"): a session records it */
gboolean devd_jobs_stop       (guint job, const char *by, GError **error);

/* a coding agent's session (devd-sessions.h): `argv` is the whole command, in its sandbox already. The job is made,
 * not started: devd_jobs_session_begin starts it at once (not in the builds' queue), and it is stopped after
 * `timeout_s` (0: never). `what` names it in its log ("agent", "install", "sign-in"). `terminal`: it runs on a
 * terminal of devd's (a pty, 1000 columns, so that a long link is one line), what it writes goes to its output with
 * the terminal's escapes taken out, and devd_jobs_input types into it; otherwise its input is /dev/null. */
guint    devd_jobs_session    (const char *project, const char *what, char **argv, const char *cwd, int timeout_s,
                               gboolean terminal, GError **error);
/* types `text` into a running job's terminal as it is, then the Enter key unless it ends in "\n" (which is sent as
 * the Enter key) */
gboolean devd_jobs_input      (guint job, const char *text, GError **error);
void     devd_jobs_session_begin (guint job);
/* the process group of a running job's process (its leader's pid), 0 when it has none */
pid_t    devd_jobs_process_group (guint job);
/* whether it is queued or running */
gboolean devd_jobs_is_running (guint job);

/* jobs not finished (queued or running): the daemon stays while there are */
guint    devd_jobs_active     (void);
/* stops every job (SIGKILL) and records them as cancelled: the daemon is going */
void     devd_jobs_shutdown   (void);

/* up to 64 KiB of the job's output from `offset`; *next is where to read on */
GBytes  *devd_jobs_log_read   (guint job, guint64 offset, guint64 *next);
/* how long the job's output is now, in bytes */
guint64  devd_jobs_log_size   (guint job);

G_END_DECLS
