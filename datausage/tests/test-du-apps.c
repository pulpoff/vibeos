/* Which app a socket's traffic is (du-apps.h), on a made-up /proc, control group tree and data directories. */
#include "../du-apps.h"
#include "../du-store.h"

#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>

static char *root;

static char *
path (const char *rel)
{
  return g_build_filename (root, rel, NULL);
}

static void
put (const char *rel, const char *text, gssize len)
{
  g_autofree char *p = path (rel);
  g_autofree char *dir = g_path_get_dirname (p);
  g_assert_cmpint (g_mkdir_with_parents (dir, 0755), ==, 0);
  g_autoptr (GError) error = NULL;
  g_assert_true (g_file_set_contents (p, text, len, &error));
}

/* a process: its parent, start time, control group and command line ("\0"-separated, in @argv with spaces) */
static void
proc (guint pid, guint ppid, guint start, const char *cgroup, const char *argv)
{
  g_autofree char *stat = g_strdup_printf ("%u (x y) S %u 1 1 0 -1 0 0 0 0 0 0 0 0 0 20 0 1 0 %u 0 0\n", pid, ppid,
                                           start);
  g_autofree char *s = g_strdup_printf ("proc/%u/stat", pid);
  put (s, stat, -1);
  g_autofree char *cg = g_strdup_printf ("0::%s\n", cgroup);
  g_autofree char *c = g_strdup_printf ("proc/%u/cgroup", pid);
  put (c, cg, -1);
  g_autofree char *cmd = g_strdup (argv);
  gsize len = strlen (cmd) + 1;
  for (char *p = cmd; *p; p++)
    if (*p == ' ')
      *p = '\0';
  g_autofree char *l = g_strdup_printf ("proc/%u/cmdline", pid);
  put (l, cmd, (gssize) len);
  g_autofree char *dir = g_strdup_printf ("cgroups%s", cgroup);
  g_autofree char *full = path (dir);
  g_assert_cmpint (g_mkdir_with_parents (full, 0755), ==, 0);
}

static void
proc_gone (guint pid)
{
  static const char *const files[] = { "stat", "cgroup", "cmdline", NULL };
  for (guint i = 0; files[i]; i++) {
    g_autofree char *rel = g_strdup_printf ("proc/%u/%s", pid, files[i]);
    g_autofree char *p = path (rel);
    g_remove (p);
  }
  g_autofree char *rel = g_strdup_printf ("proc/%u", pid);
  g_autofree char *p = path (rel);
  g_rmdir (p);
}

static guint64
cgroup_id (const char *cgroup)
{
  g_autofree char *rel = g_strdup_printf ("cgroups%s", cgroup);
  g_autofree char *p = path (rel);
  g_assert_cmpint (g_mkdir_with_parents (p, 0755), ==, 0);
  struct stat st;
  g_assert_cmpint (stat (p, &st), ==, 0);
  return st.st_ino;
}

static void
rm_tree (const char *dir)
{
  g_autoptr (GDir) d = g_dir_open (dir, 0, NULL);
  const char *name;
  while (d && (name = g_dir_read_name (d))) {
    g_autofree char *p = g_build_filename (dir, name, NULL);
    if (g_file_test (p, G_FILE_TEST_IS_DIR) && !g_file_test (p, G_FILE_TEST_IS_SYMLINK))
      rm_tree (p);
    else
      g_remove (p);
  }
  g_rmdir (dir);
}

static void
test_cgroup_names (void)
{
  static const char *const cases[][2] = {
    { "/user.slice/user-1000.slice/user@1000.service/app.slice/app-gnome-org.gnome.Maps-1234.scope", "org.gnome.Maps" },
    { "/user.slice/user-1000.slice/user@1000.service/app.slice/app-flatpak-org.mozilla.firefox-77.scope",
      "org.mozilla.firefox" },
    { "/user.slice/user-1000.slice/user@1000.service/app.slice/app-gnome-com.example.my\\x2dapp-9.scope",
      "com.example.my-app" },
    { "/user.slice/user-1000.slice/user@1000.service/app.slice/app-org.gnome.Terminal@a1b2.service",
      "org.gnome.Terminal" },
    { "/user.slice/user-1000.slice/user@1000.service/app.slice/app-gnome-vibeos.Browser@x.service", "vibeos.Browser" },
    { "app-gnome-vibeos.Notes-42.scope", "vibeos.Notes" },
    { "/user.slice/user-1000.slice/user@1000.service/app.slice/app.slice", NULL },
    { "/user.slice/user-1000.slice/user@1000.service/session.slice/dbus.service", NULL },
    { "/user.slice/user-1000.slice/user@1000.service/app.slice/app-dbus\\x2d:1.2\\x2dorg.gnome.Maps.slice", NULL },
    { "/system.slice/NetworkManager.service", NULL },
    { "/user.slice/user-1000.slice/user@1000.service/app.slice/app-x-y-z-1.scope", NULL },
    { "", NULL },
  };
  for (guint i = 0; i < G_N_ELEMENTS (cases); i++) {
    g_autofree char *app = du_apps_cgroup_app (cases[i][0]);
    g_assert_cmpstr (app, ==, cases[i][1]);
  }
  g_assert_null (du_apps_cgroup_app (NULL));
}

#define USER  "/user.slice/user-1000.slice/user@1000.service"
#define DBUS  USER "/session.slice/dbus.service"

static void
test_resolve (void)
{
  g_autoptr (GError) error = NULL;
  root = g_dir_make_tmp ("du-apps-XXXXXX", &error);
  g_assert_no_error (error);

  /* the apps: two D-Bus activated ones, one of them a script; a hidden helper; the user's own copy of one */
  put ("sys/applications/vibeos.Browser.desktop",
       "[Desktop Entry]\nType=Application\nName=Browser\nExec=vibeos-browser %U\nDBusActivatable=true\n", -1);
  put ("sys/dbus-1/services/vibeos.Browser.service",
       "[D-BUS Service]\nName=vibeos.Browser\nExec=/usr/bin/vibeos-browser --gapplication-service\n", -1);
  put ("sys/applications/vibeos.Podcasts.desktop",
       "[Desktop Entry]\nType=Application\nName=Podcasts\nExec=vibeos-podcasts\nDBusActivatable=true\n", -1);
  put ("sys/dbus-1/services/vibeos.Podcasts.service",
       "[D-BUS Service]\nName=vibeos.Podcasts\nExec=/usr/bin/python3 -I /usr/share/vibeos-podcasts/podcasts.py "
       "--gapplication-service\n", -1);
  put ("sys/applications/vibeos.Dialer.desktop", "[Desktop Entry]\nType=Application\nName=Phone\nExec=vibeos-dialer\n",
       -1);
  put ("sys/dbus-1/services/vibeos.Dialer.Calls.service",
       "[D-BUS Service]\nName=vibeos.Dialer.Calls\nExec=/usr/libexec/vibeos-dialer-calls\n", -1);
  put ("sys/applications/org.gnome.Maps.desktop", "[Desktop Entry]\nType=Application\nName=Maps\nExec=gnome-maps\n",
       -1);
  put ("sys/applications/vibeos.Notes.desktop", "[Desktop Entry]\nType=Application\nName=Notes\nExec=vibeos-notes\n",
       -1);
  put ("sys/applications/vibeos.Helper.desktop",
       "[Desktop Entry]\nType=Application\nName=Helper\nExec=env FOO=1 vibeos-helper\nNoDisplay=true\n", -1);
  put ("sys/applications/kde/org.kde.thing.desktop", "[Desktop Entry]\nType=Application\nName=T\nExec=kthing\n", -1);
  put ("home/applications/vibeos.Notes.desktop",
       "[Desktop Entry]\nType=Application\nName=Notes\nExec=/home/u/bin/my-notes\n", -1);

  proc (1, 0, 1, "/init.scope", "/sbin/init splash");
  proc (90, 1, 5, "/user.slice/user-1000.slice/user@1000.service/init.scope", "/usr/lib/systemd/systemd --user");
  proc (95, 90, 6, DBUS, "/usr/bin/dbus-daemon --session --address=systemd:");
  proc (100, 90, 10, USER "/app.slice/app-gnome-org.gnome.Maps-1234.scope", "/usr/bin/gnome-maps");
  proc (200, 95, 20, DBUS, "/usr/bin/vibeos-browser --gapplication-service");
  proc (201, 200, 21, DBUS, "/usr/lib/webkitgtk-6.0/WebKitNetworkProcess 7 12");
  proc (202, 201, 22, DBUS, "/usr/lib/webkitgtk-6.0/WebKitWebProcess 8 13");
  proc (300, 95, 30, DBUS, "/usr/bin/python3 -I /usr/share/vibeos-podcasts/podcasts.py --gapplication-service");
  proc (310, 95, 31, DBUS, "/usr/libexec/vibeos-dialer-calls");
  proc (400, 95, 40, DBUS, "/usr/bin/vibeos-sandbox run --declared net vibeos.Notes -- /home/u/bin/my-notes");
  proc (401, 400, 41, DBUS, "bwrap --unshare-pid --die-with-parent /home/u/bin/my-notes");
  proc (500, 1, 50, "/system.slice/NetworkManager.service", "/usr/sbin/NetworkManager --no-daemon");
  proc (600, 95, 60, DBUS, "/usr/libexec/some-service");
  proc (700, 95, 70, DBUS, "/usr/bin/env FOO=1 vibeos-helper");
  proc (710, 95, 71, DBUS, "/home/u/bin/my-notes");
  proc (800, 1, 80, "/lxc.payload.waydroid2", "/init");

  g_autofree char *home = path ("home"), *sys = path ("sys"), *procdir = path ("proc"), *cgs = path ("cgroups");
  const char *const dirs[] = { home, sys, NULL };
  g_autoptr (DuApps) a = du_apps_new (procdir, cgs, dirs);

  guint64 dbus = cgroup_id (DBUS), nm = cgroup_id ("/system.slice/NetworkManager.service");
  guint64 maps = cgroup_id (USER "/app.slice/app-gnome-org.gnome.Maps-1234.scope");
  guint64 lxc = cgroup_id ("/lxc.payload.waydroid2");
  guint64 broker = cgroup_id (USER "/app.slice/dbus-:1.2-vibeos.Browser@0.service");
  guint64 broker_calls = cgroup_id (USER "/app.slice/dbus-:1.2-vibeos.Dialer.Calls@0.service");
  guint64 root_cg = cgroup_id ("/");

  /* by the control group alone, whatever the process */
  g_assert_cmpstr (du_apps_resolve (a, maps, 100), ==, "org.gnome.Maps");
  g_assert_cmpstr (du_apps_resolve (a, maps, 0), ==, "org.gnome.Maps");
  g_assert_cmpstr (du_apps_resolve (a, broker, 0), ==, "vibeos.Browser");
  g_assert_cmpstr (du_apps_resolve (a, broker_calls, 0), ==, "vibeos.Dialer");
  g_assert_cmpstr (du_apps_resolve (a, lxc, 800), ==, DU_APP_ANDROID);
  /* in dbus-daemon's control group, by the process and the ones above it */
  g_assert_cmpstr (du_apps_resolve (a, dbus, 200), ==, "vibeos.Browser");
  g_assert_cmpstr (du_apps_resolve (a, dbus, 202), ==, "vibeos.Browser");
  g_assert_cmpstr (du_apps_resolve (a, dbus, 300), ==, "vibeos.Podcasts");
  g_assert_cmpstr (du_apps_resolve (a, dbus, 310), ==, "vibeos.Dialer");
  g_assert_cmpstr (du_apps_resolve (a, dbus, 401), ==, "vibeos.Notes");
  g_assert_cmpstr (du_apps_resolve (a, dbus, 700), ==, "vibeos.Helper");
  /* the user's own desktop file over the system's */
  g_assert_cmpstr (du_apps_resolve (a, dbus, 710), ==, "vibeos.Notes");
  /* no app's: the system's, the chain stopping at dbus-daemon */
  g_assert_cmpstr (du_apps_resolve (a, dbus, 600), ==, DU_APP_SYSTEM);
  g_assert_cmpstr (du_apps_resolve (a, nm, 500), ==, DU_APP_SYSTEM);
  g_assert_cmpstr (du_apps_resolve (a, root_cg, 0), ==, DU_APP_SYSTEM);
  g_assert_cmpstr (du_apps_resolve (a, 1, 0), ==, DU_APP_SYSTEM);

  /* a process noted at its first socket is still told once it is gone */
  proc (900, 95, 90, DBUS, "/usr/bin/vibeos-podcasts");
  du_apps_note_process (a, 900);
  proc_gone (900);
  g_assert_cmpstr (du_apps_resolve (a, dbus, 900), ==, "vibeos.Podcasts");
  du_apps_forget_gone (a);
  g_assert_cmpstr (du_apps_resolve (a, dbus, 900), ==, "vibeos.Podcasts");
  /* one never seen, gone: an app's in the user's control groups, the system's elsewhere */
  g_assert_cmpstr (du_apps_resolve (a, dbus, 901), ==, DU_APP_OTHER);
  g_assert_cmpstr (du_apps_resolve (a, nm, 902), ==, DU_APP_SYSTEM);
  /* a pid used again by another process */
  proc_gone (300);
  proc (300, 95, 99, DBUS, "/usr/libexec/some-service");
  g_assert_cmpstr (du_apps_resolve (a, dbus, 300), ==, DU_APP_SYSTEM);

  rm_tree (root);
  g_clear_pointer (&root, g_free);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/datausage/apps/cgroup-names", test_cgroup_names);
  g_test_add_func ("/datausage/apps/resolve", test_resolve);
  return g_test_run ();
}
