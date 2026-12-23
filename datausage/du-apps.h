/* Which app a socket's traffic is (du-apps.c), from the control group the socket is in and the process that opened
 * it (du-bpf.h). An app is its desktop file's id without ".desktop" ("vibeos.Browser"); traffic that is no app's is
 * the system's (@system), the Android container's is @android, and an app's whose process was gone before it could
 * be looked at, in a control group apps share, is @other (du-store.h).
 *
 *  - An app in a control group of its own: GNOME Shell's and Flatpak's scopes (app-gnome-ID-PID.scope,
 *    app-flatpak-ID-N.scope), systemd's own convention for the rest (app-LAUNCHER-ID@N.service), dbus-broker's units
 *    (dbus-:1.2-BUSNAME@N.service), and an app's own user unit that its D-Bus service file names (SystemdService=).
 *  - Otherwise the process and the ones it was started by, up to the one that started the app: VibeOS's apps are
 *    D-Bus activated, and dbus-daemon starts them in its own control group (dbus.service), all together. A process
 *    is an app's when its program is the one an app's desktop file or D-Bus service file runs (Exec=, the script an
 *    interpreter runs), or when it is the sandbox started for an app ("vibeos-sandbox run ID"); a process started by
 *    one (a browser's web and network processes, a sandbox's bwrap) is that app's too. The search stops at the
 *    processes that start everything (systemd, dbus-daemon, gnome-shell, gnome-session).
 *
 * The desktop and D-Bus service files are read from the data directories given (the system's and the user's), again
 * whenever one of their folders changed. /proc and /sys/fs/cgroup can be moved for the tests. */
#pragma once

#include <glib.h>

typedef struct _DuApps DuApps;

/* @proc: "/proc"; @cgroups: "/sys/fs/cgroup"; @data_dirs: where applications/ and dbus-1/services/ are, in the
 * order of XDG_DATA_DIRS (the user's own first) */
DuApps     *du_apps_new          (const char *proc, const char *cgroups, const char *const *data_dirs);
void        du_apps_free         (DuApps *apps);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (DuApps, du_apps_free)
/* the data directories (a new session's user) */
void        du_apps_set_data_dirs (DuApps *apps, const char *const *data_dirs);
/* looks at process @pid now and remembers whose it is, for its counters later (the ring buffer's announcement) */
void        du_apps_note_process (DuApps *apps, guint32 pid);
/* the app traffic counted for control group @cgroup and process @pid (0: not known) is */
const char *du_apps_resolve      (DuApps *apps, guint64 cgroup, guint32 pid);
/* forgets the processes that are gone and whose counters were all resolved (after a drain) */
void        du_apps_forget_gone  (DuApps *apps);

/* the app a control group's path ("/user.slice/.../app-gnome-org.gnome.Maps-1234.scope") names by itself, or NULL;
 * newly allocated (exposed for the tests) */
char       *du_apps_cgroup_app   (const char *path);
