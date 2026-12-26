/* The developer's sandbox: what a project's build, and a coding agent working on a project, run in
 * (docs/developer/architecture.md, A8). Not an installed app's (vs-bwrap.h): no Wayland, no session bus, no portals,
 * no GPU, no sound, nothing of the user's but what is named.
 *
 *   vibeos-sandbox dev [--bind DIR]… [--ro-bind DIR|FILE]… [--home DIR [--ro-home PATH]…] [--chdir DIR] [--network]
 *                      [--max-file-size BYTES] [--setenv NAME VALUE]… [--bus-call NAME=RULE]… -- COMMAND…
 *
 * Inside, the command sees:
 *   /usr, /etc, /opt    the system's, read-only (/etc/machine-id is empty: no device identity for a build to read)
 *   its home            at the user's own path, but an empty temporary directory, or the directory --home names
 *   --bind DIRs         the host's, writable, at the same path; --ro-bind DIRs (or FILEs) the same, read-only
 *   --ro-home PATHs     a directory or file of the --home DIR (PATH relative to it), read-only inside: an agent's
 *                       own program in the agent's own home. PATH is opened beneath DIR without following any link
 *                       (openat2 RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS): what the home holds cannot point it away
 *   /tmp, /var/tmp      its own, empty
 *   /proc, /dev         its own processes only, the basic devices (null, zero, random, a terminal) and nothing else
 *   the network         only with --network (otherwise a loopback of its own, down)
 *   a session bus       only with --bus-call: xdg-dbus-proxy's, at /run/vibeos/bus, which lets through only the
 *                       method calls named (xdg-dbus-proxy's --call=NAME=RULE, with --filter) and their replies
 * and nothing else: not the user's other files, not the rest of /run (no other sockets, no real bus, no agents), no
 * GPU, no cameras, no microphone, no other process, no NFC sockets (the apps' seccomp filter, vs-seccomp.h). It is the
 * user, not root, and cannot make a user namespace of its own where bubblewrap can stop it.
 *
 * The bus filter runs outside, on the caller's session bus, in the caller's process group, listening in a directory
 * of its own ($XDG_RUNTIME_DIR/vibeos-sandbox/dev-bus/<pid>, swept once its sandbox is gone); bubblewrap holds the
 * end of its pipe (--sync-fd), so it leaves when the sandbox ends. Without a session bus, or when the filter does not
 * start, nothing runs. Its process limits: no core files, files of at most --max-file-size bytes (4 GiB).
 *
 * Each directory is bound by a descriptor vibeos-sandbox opens without following a link at its end (O_PATH,
 * O_NOFOLLOW), and bubblewrap binds that descriptor, not the path: a directory swapped for a link after the caller
 * checked it is refused, and one swapped after it was opened does not change what is bound. The directories above it
 * are the caller's to trust (vibeos-devd's own: a project's parent is not in any sandbox). bubblewrap closes the
 * descriptors before the command starts, so nothing inside holds one.
 *
 * It fails closed: the command never runs outside the sandbox. A directory that may not be bound, or no bubblewrap,
 * ends vibeos-sandbox with status 125 and a message; a bubblewrap that cannot make the sandbox (no user namespaces
 * here) says why and ends with its own status 1, as the command's own status would also be. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

typedef struct {
  const char *home;             /* the path HOME is at inside: the user's own */
  int home_fd;                  /* the host directory that is it, writable, by descriptor; -1: an empty temporary one */
  const char *const *rw;        /* host directories bound writable, at the same path */
  const int *rw_fds;            /* … each by a descriptor of it (O_PATH): what is bound is what was opened */
  const char *const *ro;        /* … read-only (directories or files) */
  const int *ro_fds;
  const char *const *ro_home;   /* paths in the home, relative to it, read-only (--ro-home) */
  const int *ro_home_fds;
  const char *chdir;            /* where the command starts; NULL: the home */
  gboolean network;
  const char *resolv_conf;      /* where /etc/resolv.conf points when that is outside /etc: bound with the network */
  gboolean has_opt;
  gboolean disable_userns;      /* bubblewrap can stop the command making user namespaces of its own */
  int machine_id_fd;            /* an open file that is /etc/machine-id inside; -1: the host's stays (tests) */
  gboolean new_session;         /* a session of its own (not when the caller made one already: setsid would fail) */
  const char *const *root;      /* the system's top directories, as vs-bwrap.h's VsSandbox.root */
  const char *const *env;       /* the environment of the caller: only what vs_dev_env passes goes in */
  const char *const *setenv;    /* "NAME=VALUE", set inside as well (vs_dev_setenv_ok names) */
  const char *bus_socket;       /* the filtered session bus's socket on the host, or NULL: no bus */
  int sync_fd;                  /* kept open while the sandbox runs (the bus filter's); 2 or less: none */
  int seccomp_fd;               /* the seccomp filter bubblewrap loads (vs-seccomp.h); 2 or less: none (tests) */
  const char *const *command;
} VsDevSandbox;

#define VS_DEV_BUS "/run/vibeos/bus"

/* what `vibeos-sandbox dev` is asked for */
typedef struct {
  const char *const *rw;        /* --bind */
  const char *const *ro;        /* --ro-bind */
  const char *home_dir;         /* --home */
  const char *const *ro_home;   /* --ro-home, relative to home_dir */
  const char *chdir;            /* --chdir */
  gboolean network;
  gint64 max_file_size;         /* 0: the default */
  const char *const *setenv;    /* --setenv, as "NAME=VALUE" */
  const char *const *bus_calls; /* --bus-call, "NAME=RULE" */
} VsDevOptions;

/* bubblewrap's arguments, the program first ("bwrap"). Nothing here looks at the system. */
GPtrArray *vs_dev_bwrap_args (const VsDevSandbox *sb);
/* the environment inside, "NAME=value" each: HOME, USER, a fixed PATH and TMPDIR, and from the caller's the
 * language, terminal and compiler settings (LANG, LC_*, TERM, PKG_CONFIG_PATH, LD_LIBRARY_PATH, CC, CFLAGS…); then
 * what --setenv names, and the bus's address when there is one */
GPtrArray *vs_dev_env        (const VsDevSandbox *sb);
/* whether --setenv may set `name`: A-Z, 0-9 and _, not a digit first, and none of what the sandbox sets itself
 * (HOME, USER, LOGNAME, SHELL, PATH, TMPDIR), the bus's (DBUS_*) or the dynamic linker's (LD_*) */
gboolean   vs_dev_setenv_ok  (const char *name);
/* whether a --bus-call is NAME=RULE with a well-known bus name and a rule of xdg-dbus-proxy's ([METHOD][@PATH]) */
gboolean   vs_dev_bus_call_ok (const char *call);

/* whether a host directory may be bound in: absolute, written out (no "..", ".", "//" or a closing "/"), not "/", and
 * not /proc, /dev, /sys or /run (or under them), which the sandbox makes its own way. Not that it exists. */
gboolean   vs_dev_path_ok    (const char *path);
/* whether an --ro-home PATH is one: relative, written out (no "..", ".", "//", closing "/"), no control characters */
gboolean   vs_dev_home_path_ok (const char *path);

/* the system's top directories as vs_dev_bwrap_args wants them in `root` (the host's /bin, /lib… as links or
 * directories): NULL-terminated pairs, a path and its link target or "" */
GPtrArray *vs_dev_host_root  (void);

/* Starts the command in the sandbox by becoming bubblewrap (so the caller's signals and process group reach it, and
 * it ends with the caller; the bus filter, when there is one, is in the same process group and leaves when the
 * sandbox ends). Returns only on a failure to start, 125, with the reason on stderr. */
int        vs_dev_run        (const VsDevOptions *options, char **command);

G_END_DECLS
