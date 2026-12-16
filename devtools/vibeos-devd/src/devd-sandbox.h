/* The developer sandbox around a project's code (docs/developer/architecture.md, A8): a build's processes and a
 * preview of the built app run through vibeos-sandbox, never directly.
 *
 * A build sees the project read-only, its own build directory writable, the system's programs and libraries, an
 * empty home and /tmp, and no network, no session, no other file of the user's (vibeos-sandbox dev, sandbox/src/vs-dev.h).
 * A project with Meson wraps gets a fetch step before it: Meson's own download of the wraps (meson subprojects
 * download, no project code), with the network, the project read-only but for its subprojects/ directory, and nothing
 * else of the build's; the build after it stays offline.
 * A preview is the app as an installed one runs: vibeos-sandbox run, with the project and its build readable, the
 * permissions its manifest declares and no others, and of USB devices only those its manifest lists.
 *
 * It fails closed: with the sandbox asked for (the default) and not there, the job is refused with the reason, and
 * nothing runs outside it. Only the daemon's own environment turns it off, VIBEOS_DEVD_SANDBOX=off, which is for a
 * developer who knows the project's code is their own; a caller on the bus cannot. It is then in the audit trail and
 * at the top of every job's log. VIBEOS_SANDBOX names the vibeos-sandbox program (the build tree's, in tests);
 * VIBEOS_DEVD_SANDBOX_RO adds read-only directories to a build's, colon-separated (a library prefix outside /usr). */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

/* the sandbox is asked for (VIBEOS_DEVD_SANDBOX is not "off") */
gboolean devd_sandbox_enabled (void);
/* "on", "off" or "missing" (asked for, and vibeos-sandbox is not there), for a project's info */
const char *devd_sandbox_state (void);
/* FALSE, with the reason in `error` (G_DBUS_ERROR_FAILED), when the sandbox is asked for and not there */
gboolean devd_sandbox_check (GError **error);

/* `argv` for a build step, to be run in the sandbox: a new vector, or a copy of `argv` when the sandbox is off.
 * NULL with `error` (G_DBUS_ERROR_FAILED) when it is asked for and not there. */
char   **devd_sandbox_wrap_build (char **argv, const char *project_dir, const char *build_dir, GError **error);
/* the same for the fetch step: the network on, `subprojects_dir` (the project's own, a real directory) writable */
char   **devd_sandbox_wrap_fetch (char **argv, const char *project_dir, const char *subprojects_dir, GError **error);
/* the same with the directories named: `ro` read-only, `rw` writable (NULL-terminated, either NULL), starting in
 * `chdir` (NULL: the home), the network or not. A package's steps (devd-package.h) run so. */
char   **devd_sandbox_wrap_dev   (char **argv, const char *const *ro, const char *const *rw, const char *chdir,
                                  gboolean network, GError **error);
/* the same for a coding agent's session (devd-sessions.h): `home` the home (writable; NULL: an empty one), with
 * `ro_home` (paths relative to it) read-only in it, `ro` read-only, `rw` writable, starting in `chdir`, the network
 * on, `env` set in it (NAME=VALUE), and a session bus that lets through only `bus_calls` (NAME=RULE, xdg-dbus-proxy's;
 * none: no bus at all). Never without the sandbox: when it is off (VIBEOS_DEVD_SANDBOX=off) or missing, NULL with
 * `error` (G_DBUS_ERROR_FAILED). */
char   **devd_sandbox_wrap_session (char **argv, const char *home, const char *const *ro_home,
                                    const char *const *ro, const char *const *rw, const char *chdir,
                                    const char *const *env, const char *const *bus_calls, GError **error);
/* the same for a preview of the built program `argv` (as the app `app_id`, with `permissions` declared, and the USB
 * devices `usb` lists, "1d50:6089" or "1d50:*": NULL or empty for none) */
char   **devd_sandbox_wrap_run   (const char *app_id, char **argv, const char *project_dir, const char *build_dir,
                                  char **permissions, char **usb, GError **error);

G_END_DECLS
