/* Running an app in its sandbox, and finding the ones running.
 *
 * vibeos-sandbox stays outside as the sandbox's supervisor: it starts the session bus filter (xdg-dbus-proxy, in a
 * bubblewrap of its own), then the app's bubblewrap, puts in and takes out the game controllers plugged in and out
 * while the app runs (vs-input.h), waits for it, and takes everything away again. Each sandbox is
 * an instance the way Flatpak's are, in $XDG_RUNTIME_DIR/.flatpak/<instance>: "info" (the app's /.flatpak-info),
 * "pid" (the supervisor's) and "bwrapinfo.json" (the sandbox's first process), which is how the portals find the
 * apps running in the background, and how `vibeos-sandbox set` stops an app whose permission was taken away. */
#pragma once

#include <glib.h>
#include <sys/types.h>

G_BEGIN_DECLS

/* runs `argv` as the app: the exit status of the app */
int        vs_run            (const char *app_id, gboolean forward_files, char **argv);

/* What a developer's preview of a project adds (vibeos-devd): the app is not installed, so nothing tells the sandbox
 * what it asked for or where its program is. All NULL: as vs_run. */
typedef struct {
  const char *const *ro_bind;  /* host directories made readable inside, at the same path */
  const char *declared;        /* the permissions the app declared, comma-separated (may be ""): it has no other,
                                * whatever the permission store says, as an installed app has only what its desktop
                                * file asks for */
  const char *usb;             /* the USB devices it declared, comma-separated (vs-usb.h), as an installed app's
                                * X-VibeOS-USB-Devices: they are all it may have of USB, with the usb permission */
  const char *chdir;           /* where it starts */
} VsRunOptions;

int        vs_run_with       (const char *app_id, gboolean forward_files, char **argv, const VsRunOptions *options);

typedef struct {
  char  *instance_id;
  char  *app_id;
  pid_t  pid;          /* the supervisor */
  pid_t  child_pid;    /* the sandbox's first process (bubblewrap's, in the host's process ids) */
} VsInstance;

void       vs_instance_free  (VsInstance *instance);
/* the instances running, of `app_id` or (NULL) all of them; the ones left by a supervisor that is gone are taken
 * away */
GPtrArray *vs_instances      (const char *app_id);
/* stops every instance of `app_id`: how many there were */
int        vs_kill_app       (const char *app_id);

G_END_DECLS
