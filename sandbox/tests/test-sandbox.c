/* vibeos-sandbox's parts that do not need a running system: the permissions and how they are stored, the app ids,
 * the Exec lines, bubblewrap's and xdg-dbus-proxy's arguments, /.flatpak-info, the files written for a package, and
 * PackageKit's history. */
#include "vs-bwrap.h"
#include "vs-companions.h"
#include "vs-dev.h"
#include "vs-exec.h"
#include "vs-input.h"
#include "vs-perms.h"
#include "vs-registry.h"
#include "vs-seccomp.h"
#include "vs-usb.h"

#include <errno.h>
#include <glib/gstdio.h>
#include <linux/audit.h>
#include <linux/seccomp.h>
#include <stddef.h>
#include <sqlite3.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

/* ---- helpers ---- */

static gboolean
has (GPtrArray *a, const char *s)
{
  for (guint i = 0; i < a->len; i++)
    if (!g_strcmp0 (a->pdata[i], s))
      return TRUE;
  return FALSE;
}

/* `x y z` appear one after the other */
static gboolean
has3 (GPtrArray *a, const char *x, const char *y, const char *z)
{
  for (guint i = 0; i + 2 < a->len; i++)
    if (!g_strcmp0 (a->pdata[i], x) && !g_strcmp0 (a->pdata[i + 1], y) && !g_strcmp0 (a->pdata[i + 2], z))
      return TRUE;
  return FALSE;
}

static guint
g_ptr_array_get_count_of (GPtrArray *a, const char *s)
{
  guint n = 0;

  for (guint i = 0; i < a->len; i++)
    if (!g_strcmp0 (a->pdata[i], s))
      n++;
  return n;
}

static gboolean
has_prefix (GPtrArray *a, const char *prefix)
{
  for (guint i = 0; i < a->len; i++)
    if (a->pdata[i] && g_str_has_prefix (a->pdata[i], prefix))
      return TRUE;
  return FALSE;
}

static void
write_file (const char *root, const char *path, const char *text)
{
  g_autofree char *full = g_build_filename (root, path, NULL);
  g_autofree char *dir = g_path_get_dirname (full);
  g_mkdir_with_parents (dir, 0755);
  g_assert_true (g_file_set_contents (full, text, -1, NULL));
}

static char *
read_file (const char *path)
{
  char *text = NULL;
  g_file_get_contents (path, &text, NULL, NULL);
  return text;
}

/* ---- permissions ---- */

static void
test_perm_defaults (void)
{
  g_autoptr (VsStore) store = vs_store_new_memory ();
  const char *app = "org.example.Game";
  g_assert_cmpint (vs_perm_get (store, app, VS_PERM_NETWORK), ==, VS_GRANT_ALLOW);
  g_assert_cmpint (vs_perm_get (store, app, VS_PERM_LOCATION), ==, VS_GRANT_ASK);
  g_assert_cmpint (vs_perm_get (store, app, VS_PERM_CAMERA), ==, VS_GRANT_ASK);
  g_assert_cmpint (vs_perm_get (store, app, VS_PERM_MICROPHONE), ==, VS_GRANT_ASK);
  g_assert_cmpint (vs_perm_get (store, app, VS_PERM_CONTACTS), ==, VS_GRANT_DENY);
  g_assert_cmpint (vs_perm_get (store, app, VS_PERM_CALENDAR), ==, VS_GRANT_DENY);
  g_assert_cmpint (vs_perm_get (store, app, VS_PERM_PHONE), ==, VS_GRANT_DENY);
  g_assert_cmpint (vs_perm_get (store, app, VS_PERM_SMS), ==, VS_GRANT_DENY);
  g_assert_cmpint (vs_perm_get (store, app, VS_PERM_FILES), ==, VS_GRANT_DENY);
  g_assert_cmpint (vs_perm_get (store, app, VS_PERM_BACKGROUND), ==, VS_GRANT_ALLOW);
  /* what only an app made for VibeOS uses: off until the user turns it on, and nothing asks */
  for (VsPerm p = VS_PERM_WIFI; p <= VS_PERM_USB; p++) {
    g_assert_cmpint (vs_perm_get (store, app, p), ==, VS_GRANT_DENY);
    g_assert_false (vs_perm_can_ask (p));
    g_assert_false (vs_perm_is_live (p));
  }
  g_assert_cmpstr (vs_perm_name (VS_PERM_WIFI), ==, "wifi");
  g_assert_cmpstr (vs_perm_name (VS_PERM_WIFI_SCAN), ==, "wifi-scan");
  g_assert_cmpint (vs_perm_from_name ("wifi-scan"), ==, VS_PERM_WIFI_SCAN);
  g_assert_cmpstr (vs_perm_name (VS_PERM_BLUETOOTH), ==, "bluetooth");
  g_assert_cmpstr (vs_perm_name (VS_PERM_MODEM), ==, "modem");
  g_assert_cmpstr (vs_perm_name (VS_PERM_USB), ==, "usb");
  /* no store at all: the defaults */
  g_assert_cmpint (vs_perm_get (NULL, app, VS_PERM_MICROPHONE), ==, VS_GRANT_ASK);

  for (int i = 0; i < VS_N_PERMS; i++)
    g_assert_cmpint (vs_perm_from_name (vs_perm_name (i)), ==, i);
  g_assert_cmpint (vs_perm_from_name ("lte"), ==, -1);
  g_assert_cmpint (vs_perm_from_name ("Wifi"), ==, -1);
  g_assert_cmpint (vs_grant_from_name ("allow"), ==, VS_GRANT_ALLOW);
  g_assert_cmpint (vs_grant_from_name ("deny"), ==, VS_GRANT_DENY);
  g_assert_cmpint (vs_grant_from_name ("ask"), ==, VS_GRANT_ASK);
  g_assert_cmpint (vs_grant_from_name ("yes"), ==, -1);
}

static void
test_perm_store (void)
{
  g_autoptr (VsStore) store = vs_store_new_memory ();
  g_autoptr (GError) error = NULL;
  const char *app = "org.example.Map";

  /* the location portal's own entry */
  g_assert_true (vs_perm_set (store, app, VS_PERM_LOCATION, VS_GRANT_ALLOW, &error));
  g_auto (GStrv) loc = store->get (store, "location", "location", app, NULL);
  g_assert_cmpstr (loc[0], ==, "EXACT");
  g_assert_cmpint (vs_perm_get (store, app, VS_PERM_LOCATION), ==, VS_GRANT_ALLOW);
  g_assert_true (vs_perm_set (store, app, VS_PERM_LOCATION, VS_GRANT_DENY, &error));
  g_auto (GStrv) none = store->get (store, "location", "location", app, NULL);
  g_assert_cmpstr (none[0], ==, "NONE");
  g_assert_cmpint (vs_perm_get (store, app, VS_PERM_LOCATION), ==, VS_GRANT_DENY);
  /* asking again: no entry */
  g_assert_true (vs_perm_set (store, app, VS_PERM_LOCATION, VS_GRANT_ASK, &error));
  g_assert_null (store->get (store, "location", "location", app, NULL));
  g_assert_cmpint (vs_perm_get (store, app, VS_PERM_LOCATION), ==, VS_GRANT_ASK);
  /* what the portal writes when the user allows it in its dialog: an accuracy, then a time */
  const char *city[] = { "CITY", "1763400000", NULL };
  store->set (store, "location", "location", app, city, NULL);
  g_assert_cmpint (vs_perm_get (store, app, VS_PERM_LOCATION), ==, VS_GRANT_ALLOW);

  /* the camera portal's */
  g_assert_true (vs_perm_set (store, app, VS_PERM_CAMERA, VS_GRANT_ALLOW, &error));
  g_auto (GStrv) cam = store->get (store, "devices", "camera", app, NULL);
  g_assert_cmpstr (cam[0], ==, "yes");
  g_assert_true (vs_perm_set (store, app, VS_PERM_CAMERA, VS_GRANT_ASK, &error));
  g_assert_cmpint (vs_perm_get (store, app, VS_PERM_CAMERA), ==, VS_GRANT_ASK);

  /* the microphone: yes, no, and ask again (the shell asks when the app first records) */
  g_assert_true (vs_perm_set (store, app, VS_PERM_MICROPHONE, VS_GRANT_ALLOW, &error));
  g_auto (GStrv) mic = store->get (store, VS_STORE_TABLE, "microphone", app, NULL);
  g_assert_cmpstr (mic[0], ==, "yes");
  g_assert_true (vs_perm_set (store, app, VS_PERM_MICROPHONE, VS_GRANT_ASK, &error));
  g_auto (GStrv) mic_ask = store->get (store, VS_STORE_TABLE, "microphone", app, NULL);
  g_assert_cmpstr (mic_ask[0], ==, "ask");
  g_assert_cmpint (vs_perm_get (store, app, VS_PERM_MICROPHONE), ==, VS_GRANT_ASK);
  g_assert_true (vs_perm_set (store, app, VS_PERM_MICROPHONE, VS_GRANT_DENY, &error));
  g_assert_cmpint (vs_perm_get (store, app, VS_PERM_MICROPHONE), ==, VS_GRANT_DENY);
  g_assert_true (vs_perm_set (store, app, VS_PERM_MICROPHONE, VS_GRANT_ALLOW, &error));

  /* the others in our table, and no question for them */
  g_assert_false (vs_perm_set (store, app, VS_PERM_CONTACTS, VS_GRANT_ASK, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
  g_clear_error (&error);
  g_assert_true (vs_perm_set (store, app, VS_PERM_NETWORK, VS_GRANT_DENY, &error));
  g_assert_cmpint (vs_perm_get (store, app, VS_PERM_NETWORK), ==, VS_GRANT_DENY);
  g_assert_true (vs_perm_set (store, app, VS_PERM_USB, VS_GRANT_ALLOW, &error));
  g_auto (GStrv) usb = store->get (store, VS_STORE_TABLE, "usb", app, NULL);
  g_assert_cmpstr (usb[0], ==, "yes");
  g_assert_false (vs_perm_set (store, app, VS_PERM_MODEM, VS_GRANT_ASK, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
  g_clear_error (&error);
  /* an "ask" where nothing asks means no */
  const char *ask[] = { "ask", NULL };
  store->set (store, VS_STORE_TABLE, "sms", app, ask, NULL);
  g_assert_cmpint (vs_perm_get (store, app, VS_PERM_SMS), ==, VS_GRANT_DENY);
  /* the background portal's */
  g_assert_true (vs_perm_set (store, app, VS_PERM_BACKGROUND, VS_GRANT_ASK, &error));
  g_auto (GStrv) bg = store->get (store, "background", "background", app, NULL);
  g_assert_cmpstr (bg[0], ==, "ask");
  /* another app is not touched */
  g_assert_cmpint (vs_perm_get (store, "org.example.Other", VS_PERM_MICROPHONE), ==, VS_GRANT_ASK);

  VsGrants grants;
  vs_grants_load (store, app, &grants);
  g_assert_true (vs_grants_allowed (&grants, VS_PERM_MICROPHONE));
  g_assert_false (vs_grants_allowed (&grants, VS_PERM_NETWORK));
  g_assert_false (vs_grants_allowed (&grants, VS_PERM_CAMERA));

  /* uninstalled: out of every table, the portals' too; the other app keeps its own */
  const char *yes[] = { "yes", NULL };
  store->set (store, "notifications", "notification", app, yes, NULL);
  store->set (store, "documents", "doc1", app, (const char *[]) { "read", "write", NULL }, NULL);
  store->set (store, "documents", "doc1", "org.example.Other", (const char *[]) { "read", NULL }, NULL);
  store->set (store, "documents", "doc2", app, (const char *[]) { "read", NULL }, NULL);
  vs_perm_set (store, "org.example.Other", VS_PERM_MICROPHONE, VS_GRANT_ALLOW, NULL);
  store->set (store, VS_ASK_TABLE, "microphone", app, ask, NULL);
  g_assert_true (vs_perm_forget (store, app, &error));
  g_assert_no_error (error);
  const char *tables[][2] = { { "location", "location" }, { "devices", "camera" }, { VS_STORE_TABLE, "microphone" },
                              { VS_ASK_TABLE, "microphone" }, { VS_STORE_TABLE, "network" }, { VS_STORE_TABLE, "sms" },
                              { "background", "background" }, { "notifications", "notification" },
                              { "documents", "doc1" }, { "documents", "doc2" } };
  for (guint i = 0; i < G_N_ELEMENTS (tables); i++) {
    g_auto (GStrv) left = store->get (store, tables[i][0], tables[i][1], app, NULL);
    g_assert_null (left);
  }
  g_auto (GStrv) others = store->get (store, "documents", "doc1", "org.example.Other", NULL);
  g_assert_cmpstr (others[0], ==, "read");
  g_assert_cmpint (vs_perm_get (store, "org.example.Other", VS_PERM_MICROPHONE), ==, VS_GRANT_ALLOW);
  /* again: nothing left to take */
  g_assert_true (vs_perm_forget (store, app, &error));
}

/* ---- names ---- */

static void
test_app_ids (void)
{
  g_assert_true (vs_is_valid_app_id ("org.gnome.Mines"));
  g_assert_true (vs_is_valid_app_id ("org.example.app-name"));
  g_assert_true (vs_is_valid_app_id ("io.github.foo_bar.Baz"));
  g_assert_false (vs_is_valid_app_id ("firefox-esr"));
  g_assert_false (vs_is_valid_app_id ("org.foo-bar.Baz"));
  g_assert_false (vs_is_valid_app_id ("org..Foo"));
  g_assert_false (vs_is_valid_app_id (".org.Foo"));
  g_assert_false (vs_is_valid_app_id ("org.Foo."));
  g_assert_false (vs_is_valid_app_id ("org.Foo Bar"));
  g_assert_false (vs_is_valid_app_id (""));

  g_assert_true (vs_is_valid_bus_name ("org.gnome.Mines"));
  g_assert_true (vs_is_valid_bus_name ("org.mpris.MediaPlayer2.foo-bar"));
  g_assert_false (vs_is_valid_bus_name ("org.2048.Game"));
  g_assert_false (vs_is_valid_bus_name ("single"));
  g_assert_false (vs_is_valid_bus_name (":1.42"));

  gboolean renamed = TRUE;
  g_autofree char *mines = vs_app_id_for ("org.gnome.Mines.desktop", &renamed);
  g_assert_cmpstr (mines, ==, "org.gnome.Mines");
  g_assert_false (renamed);
  g_autofree char *ff = vs_app_id_for ("firefox-esr.desktop", &renamed);
  g_assert_cmpstr (ff, ==, "vibeos.app.firefox-esr");
  g_assert_true (renamed);
  g_autofree char *num = vs_app_id_for ("2048.desktop", &renamed);
  g_assert_cmpstr (num, ==, "vibeos.app._2048");
  g_assert_true (vs_is_valid_app_id (num) && vs_is_valid_bus_name (num));
  g_autofree char *dash = vs_app_id_for ("org.foo-bar.Baz.desktop", &renamed);
  g_assert_cmpstr (dash, ==, "vibeos.app.org_foo-bar_Baz");
  g_assert_true (renamed);
  g_autofree char *digit = vs_app_id_for ("org.2048.Game.desktop", &renamed);
  g_assert_true (renamed);
  g_assert_true (vs_is_valid_bus_name (digit));

  g_assert_true (vs_package_is_system ("vibeos-settings"));
  g_assert_true (vs_package_is_system ("gnome-shell"));
  g_assert_false (vs_package_is_system ("gnome-mines"));
}

/* ---- Exec lines ---- */

static void
test_exec_wrap (void)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *a = vs_exec_wrap ("foo --new %U", "/usr/bin/vibeos-sandbox", "org.example.Foo", TRUE, &error);
  g_assert_cmpstr (a, ==, "/usr/bin/vibeos-sandbox run --file-forwarding org.example.Foo -- foo --new @@u %U @@");
  g_autofree char *b = vs_exec_wrap ("\"/opt/My App/run\" %f --title=\"a b\" %i %c %k", "/usr/bin/vibeos-sandbox",
                                     "vibeos.app.myapp", TRUE, &error);
  g_assert_cmpstr (b, ==, "/usr/bin/vibeos-sandbox run --file-forwarding vibeos.app.myapp -- \"/opt/My App/run\" @@ %f @@ "
                          "\"--title=a b\" %i %c %k");
  /* deprecated codes go, as GIO drops them */
  g_autofree char *c = vs_exec_wrap ("foo %d %m %F", "/usr/bin/vibeos-sandbox", "org.example.Foo", TRUE, &error);
  g_assert_cmpstr (c, ==, "/usr/bin/vibeos-sandbox run --file-forwarding org.example.Foo -- foo @@ %F @@");
  /* a D-Bus service: no forwarding */
  g_autofree char *d = vs_exec_wrap ("/usr/bin/foo --gapplication-service", "/usr/bin/vibeos-sandbox", "org.example.Foo",
                                     FALSE, &error);
  g_assert_cmpstr (d, ==, "/usr/bin/vibeos-sandbox run org.example.Foo -- /usr/bin/foo --gapplication-service");
  /* what needs quoting gets it, and comes back the same */
  g_autofree char *e = vs_exec_wrap ("sh -c 'echo $HOME'", "/usr/bin/vibeos-sandbox", "org.example.Foo", FALSE, &error);
  g_auto (GStrv) argv = NULL;
  g_assert_true (g_shell_parse_argv (e, NULL, &argv, NULL));
  g_assert_cmpstr (argv[4], ==, "sh");
  g_assert_cmpstr (argv[6], ==, "echo $HOME");
  g_assert_null (vs_exec_wrap ("foo \"unterminated", "/usr/bin/vibeos-sandbox", "org.example.Foo", FALSE, NULL));
}

static char *
map_doc (const char *arg, gboolean uri, gpointer data)
{
  if (!strcmp (arg, "/secret"))
    return NULL;
  return g_strdup_printf ("%s:%s", uri ? "uri" : "path", arg);
}

static void
test_exec_forward (void)
{
  const char *argv[] = { "foo", "--new", "@@u", "file:///a", "http://b", "@@", "@@", "/c", "/secret", "@@", "--x", NULL };
  g_auto (GStrv) out = vs_exec_forward (argv, map_doc, NULL);
  const char *want[] = { "foo", "--new", "uri:file:///a", "uri:http://b", "path:/c", "--x", NULL };
  g_assert_cmpstrv (out, want);
  /* nothing opened: the markers go */
  const char *none[] = { "foo", "@@u", "@@", NULL };
  g_auto (GStrv) bare = vs_exec_forward (none, map_doc, NULL);
  const char *want_bare[] = { "foo", NULL };
  g_assert_cmpstrv (bare, want_bare);
}

/* ---- the sandbox's command lines ---- */

static const char *const test_env[] = {
  "LANG=de_DE.UTF-8", "SSH_AUTH_SOCK=/run/user/1000/openssh_agent", "DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus",
  "WAYLAND_DISPLAY=wayland-0", "XDG_CURRENT_DESKTOP=GNOME", "GDK_SCALE=2", "PATH=/home/user/bin:/usr/bin",
  "GTK_USE_PORTAL=0", "SPONGY_DENSITY=3", "HOME=/home/user", "XAUTHORITY=/run/user/1000/.mutter-Xwaylandauth",
  "LD_PRELOAD=/evil.so", NULL,
};

static void
fill (VsSandbox *sb)
{
  static const char *const root[] = { "/bin", "usr/bin", "/lib", "usr/lib", "/sbin", "", NULL };
  static const char *const user_dirs[] = { "/home/user/Documents", "/home/user/Pictures", NULL };
  static const char *const media[] = { "/media/user", NULL };
  static const char *const gpu[] = { "/dev/dri", NULL };
  static const char *const cams[] = { "/dev/video0", "/dev/media0", NULL };
  static const char *const controllers[] = { "/dev/input/event7", "/dev/input/js0", NULL };
  static const char *const home_files[] = { "/home/user/.config/gtk-4.0/gtk.css", NULL };
  static const char *const own[] = { "org.example.Foo.Helper", "org.example.Other", "not a name", NULL };
  static const char *const command[] = { "foo", "--bar", NULL };
  memset (sb, 0, sizeof *sb);
  sb->app_id = "org.example.Foo";
  sb->package = "foo-player";
  sb->instance_id = "1234";
  sb->home = "/home/user";
  sb->app_home = "/home/user/.local/share/vibeos-sandbox/data/foo";
  sb->runtime_dir = "/run/user/1000";
  sb->user_name = "user";
  sb->wayland = "/run/user/1000/wayland-0";
  sb->pipewire = "/run/user/1000/pipewire-0";
  sb->pulse = "/run/user/1000/pulse/native";
  sb->a11y = "/run/user/1000/at-spi/bus";
  sb->bus_proxy = "/run/user/1000/.vibeos-sandbox/1234/bus";
  sb->documents = "/run/user/1000/doc/by-app/org.example.Foo";
  sb->resolv_conf = "/run/systemd/resolve/stub-resolv.conf";
  sb->fontconfig_cache = "/var/cache/fontconfig";
  sb->root = root;
  sb->user_dirs = user_dirs;
  sb->media_dirs = media;
  sb->gpu_devices = gpu;
  sb->camera_devices = cams;
  sb->controller_devices = controllers;
  sb->home_files = home_files;
  sb->disable_userns = TRUE;
  sb->own_names = own;
  sb->env = test_env;
  sb->flatpak_info_fd = 3;
  sb->machine_id_fd = 4;
  sb->info_fd = 5;
  sb->block_fd = 6;
  sb->seccomp_fd = 7;
  sb->command = command;
  for (int i = 0; i < VS_N_PERMS; i++)
    sb->grants.grant[i] = vs_perm_default (i);
}

static int index_of (GPtrArray *a, const char *s);

static void
test_bwrap_defaults (void)
{
  VsSandbox sb;
  fill (&sb);
  g_autoptr (GPtrArray) a = vs_bwrap_args (&sb);
  g_assert_cmpstr (a->pdata[0], ==, "bwrap");
  /* namespaces; the network is shared by default */
  g_assert_true (has (a, "--unshare-user") && has (a, "--disable-userns") && has (a, "--unshare-pid")
                 && has (a, "--unshare-ipc") && has (a, "--die-with-parent") && has (a, "--new-session"));
  g_assert_false (has (a, "--unshare-net"));
  g_assert_false (has (a, "--unshare-all"));
  g_assert_true (has3 (a, "--ro-bind", "/run/systemd/resolve/stub-resolv.conf", "/run/systemd/resolve/stub-resolv.conf"));
  /* the system read-only, the symlinks as on the host */
  g_assert_true (has3 (a, "--ro-bind", "/usr", "/usr"));
  g_assert_true (has3 (a, "--ro-bind", "/etc", "/etc"));
  g_assert_true (has3 (a, "--symlink", "usr/bin", "/bin"));
  g_assert_true (has3 (a, "--ro-bind", "/sbin", "/sbin"));
  g_assert_true (has3 (a, "--ro-bind-data", "4", "/etc/machine-id"));
  g_assert_false (has3 (a, "--ro-bind", "/", "/"));
  g_assert_false (has3 (a, "--bind", "/", "/"));
  /* its own home where the user's is, and the user's files only those read through */
  g_assert_true (has3 (a, "--bind", "/home/user/.local/share/vibeos-sandbox/data/foo", "/home/user"));
  g_assert_true (has3 (a, "--ro-bind", "/home/user/.config/gtk-4.0/gtk.css", "/home/user/.config/gtk-4.0/gtk.css"));
  g_assert_false (has (a, "/home/user/Documents"));
  g_assert_false (has (a, "/media/user"));
  /* the sockets, and the filtered bus where the bus is */
  g_assert_true (has3 (a, "--ro-bind", "/run/user/1000/wayland-0", "/run/user/1000/wayland-0"));
  g_assert_true (has3 (a, "--ro-bind", "/run/user/1000/pipewire-0", "/run/user/1000/pipewire-0"));
  g_assert_false (has (a, "/run/user/1000/pipewire-0-manager"));
  g_assert_true (has3 (a, "--ro-bind", "/run/user/1000/.vibeos-sandbox/1234/bus", "/run/user/1000/bus"));
  g_assert_true (has3 (a, "--ro-bind", "/run/user/1000/at-spi/bus", "/run/user/1000/at-spi/bus"));
  g_assert_true (has3 (a, "--bind", "/run/user/1000/doc/by-app/org.example.Foo", "/run/user/1000/doc"));
  g_assert_true (has3 (a, "--ro-bind-data", "3", "/.flatpak-info"));
  g_assert_true (has3 (a, "--tmpfs", "/tmp", "--dir") || has (a, "/tmp"));
  /* the GPU, no camera without the permission, never the sound cards */
  g_assert_true (has3 (a, "--dev-bind", "/dev/dri", "/dev/dri"));
  g_assert_false (has (a, "/dev/video0"));
  g_assert_false (has_prefix (a, "/dev/snd"));
  /* the game controllers without a permission, and of /dev/input only them: in a /dev/input of its own (a mount, so
   * the app cannot move them), there without one too, and the directory those plugged in later go in */
  g_assert_true (has3 (a, "--dev-bind-try", "/dev/input/event7", "/dev/input/event7"));
  g_assert_true (has3 (a, "--dev-bind-try", "/dev/input/js0", "/dev/input/js0"));
  for (guint i = 1; i < a->len; i++) {
    if (!a->pdata[i] || !g_str_has_prefix (a->pdata[i], "/dev/input"))
      continue;
    if (!g_strcmp0 (a->pdata[i], "/dev/input"))
      g_assert_cmpstr (a->pdata[i - 1], ==, "--tmpfs");
    else
      g_assert_true (!g_strcmp0 (a->pdata[i], "/dev/input/event7") || !g_strcmp0 (a->pdata[i], "/dev/input/js0"));
  }
  g_assert_true (has (a, VS_INPUT_HOTPLUG_DIR));
  {
    /* the directories before the nodes, and the nodes after /dev */
    int dev = -1, input = -1, hotplug = -1, event7 = -1;
    for (guint i = 0; i < a->len; i++) {
      if (dev < 0 && !g_strcmp0 (a->pdata[i], "--dev"))
        dev = i;
      if (input < 0 && !g_strcmp0 (a->pdata[i], "/dev/input"))
        input = i;
      if (hotplug < 0 && !g_strcmp0 (a->pdata[i], VS_INPUT_HOTPLUG_DIR))
        hotplug = i;
      if (event7 < 0 && !g_strcmp0 (a->pdata[i], "/dev/input/event7"))
        event7 = i;
    }
    g_assert_cmpint (dev, >=, 0);
    g_assert_cmpint (dev, <, input);
    g_assert_cmpint (input, <, event7);
    g_assert_cmpint (hotplug, <, event7);
    g_assert_cmpstr (a->pdata[hotplug - 1], ==, "--tmpfs");
  }
  /* which device this is (/proc/device-tree links to /sys/firmware/devicetree/base): the model and the compatible
   * list, read-only, and nothing else of /sys/firmware */
  g_assert_true (has3 (a, "--ro-bind-try", "/sys/firmware/devicetree/base/compatible",
                       "/sys/firmware/devicetree/base/compatible"));
  g_assert_true (has3 (a, "--ro-bind-try", "/sys/firmware/devicetree/base/model",
                       "/sys/firmware/devicetree/base/model"));
  guint firmware = 0;
  for (guint i = 0; i < a->len; i++)
    if (g_str_has_prefix (a->pdata[i], "/sys/firmware"))
      firmware++;
  g_assert_cmpuint (firmware, ==, 4);
  for (guint i = 0; i + 1 < a->len; i++)
    if (!g_strcmp0 (a->pdata[i], "--ro-bind-try") && g_str_has_prefix (a->pdata[i + 1], "/sys/firmware"))
      g_assert_true (g_str_has_suffix (a->pdata[i + 1], "/compatible") || g_str_has_suffix (a->pdata[i + 1], "/model"));
  /* the instance's pipes */
  g_assert_true (has (a, "--info-fd") && has (a, "--block-fd"));
  /* the seccomp filter (no NFC sockets), before the command */
  int seccomp = index_of (a, "--seccomp");
  g_assert_cmpint (seccomp, >, 0);
  g_assert_cmpstr (a->pdata[seccomp + 1], ==, "7");
  g_assert_cmpint (seccomp, <, index_of (a, "--"));
  /* the command last, after -- */
  g_assert_cmpstr (a->pdata[a->len - 3], ==, "--");
  g_assert_cmpstr (a->pdata[a->len - 2], ==, "foo");
  g_assert_cmpstr (a->pdata[a->len - 1], ==, "--bar");
  /* nothing of the system bus */
  g_assert_false (has_prefix (a, "/run/dbus"));
  g_assert_false (has_prefix (a, "/var/run/dbus"));
}

/* the filter on this kernel, in a child: socket() of the domain it names fails with the error it names, the others
 * work. The kernel here may have no NFC (EAFNOSUPPORT either way), so the program is tried on AF_UNIX too, which every
 * kernel has; and the sandbox's own one is what bubblewrap gets, byte for byte. qemu-user takes no filter (a build of
 * another architecture's): skipped there */
static int
socket_errno (int domain, int type)
{
  int fd = socket (domain, type | SOCK_CLOEXEC, 0);
  if (fd < 0)
    return errno;
  close (fd);
  return 0;
}

/* in a child of its own: 0 the checks held, 77 no filter can be loaded here, else the failed check's number */
static int
try_filter (int domain)
{
  pid_t pid = fork ();
  g_assert_cmpint (pid, >=, 0);
  if (pid == 0) {
    gsize n;
    const struct sock_filter *p = vs_seccomp_program (domain, EAFNOSUPPORT, &n);
    struct sock_fprog prog = { .len = n, .filter = (struct sock_filter *) p };
    if (prctl (PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0 || prctl (PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &prog) != 0)
      _exit (77);
    if (socket_errno (domain, SOCK_STREAM) != EAFNOSUPPORT)
      _exit (1);
    if (socket_errno (domain, SOCK_SEQPACKET) != EAFNOSUPPORT)
      _exit (2);
    if (domain != AF_UNIX && socket_errno (AF_UNIX, SOCK_STREAM) != 0)
      _exit (3);
    if (socket_errno (AF_INET, SOCK_DGRAM) == EAFNOSUPPORT)
      _exit (4);
    int fds[2];
    if (pipe (fds) != 0)
      _exit (5);
    _exit (0);
  }
  int status = 0;
  g_assert_cmpint (waitpid (pid, &status, 0), ==, pid);
  g_assert_true (WIFEXITED (status));
  return WEXITSTATUS (status);
}

static void
test_seccomp (void)
{
  g_assert_cmpint (socket_errno (AF_UNIX, SOCK_STREAM), ==, 0);
  int unix_result = try_filter (AF_UNIX);
  if (unix_result == 77) {
    g_test_skip ("no seccomp filter can be loaded here");
  } else {
    g_assert_cmpint (unix_result, ==, 0);
    g_assert_cmpint (try_filter (AF_NFC), ==, 0);
  }
  /* this process is untouched */
  g_assert_cmpint (socket_errno (AF_UNIX, SOCK_STREAM), ==, 0);

  /* what bubblewrap reads: the AF_NFC program, whole, at the memfd's start */
  gsize n;
  const struct sock_filter *p = vs_seccomp_program (AF_NFC, EAFNOSUPPORT, &n);
  g_assert_cmpuint (p[n - 1].k, ==, SECCOMP_RET_ERRNO | EAFNOSUPPORT);
  int fd = vs_seccomp_memfd ();
  g_assert_cmpint (fd, >=, 0);
  g_autofree struct sock_filter *got = g_new0 (struct sock_filter, n + 1);
  g_assert_cmpint (read (fd, got, (n + 1) * sizeof *got), ==, (gssize) (n * sizeof *got));
  g_assert_cmpmem (got, n * sizeof *got, p, n * sizeof *p);
  close (fd);
}

/* the program as the kernel runs it, on calls made up: of this architecture, of its 32-bit one and of another. A
 * call's number means another call on another ABI (arm64's 281 is execveat, AArch32's socket), so a number is matched
 * only on the architecture it is socket() on, and every other architecture passes untouched */
#if defined(__aarch64__)
#define T_NATIVE AUDIT_ARCH_AARCH64
#define T_COMPAT AUDIT_ARCH_ARM
#define T_COMPAT_SOCKET 281
#elif defined(__x86_64__)
#define T_NATIVE AUDIT_ARCH_X86_64
#define T_COMPAT AUDIT_ARCH_I386
#define T_COMPAT_SOCKET 359
#endif

static guint32
run_filter (const struct sock_filter *p, gsize n, guint32 arch, guint32 nr, guint64 arg0)
{
  struct seccomp_data d = { .nr = (int) nr, .arch = arch, .args = { arg0 } };
  guint32 acc = 0;
  for (gsize pc = 0; pc < n; pc++) {
    const struct sock_filter *f = &p[pc];
    switch (f->code) {
    case BPF_LD | BPF_W | BPF_ABS:
      g_assert_cmpuint (f->k + 4, <=, sizeof d);
      memcpy (&acc, (const char *) &d + f->k, 4);
      break;
    case BPF_ALU | BPF_AND | BPF_K:
      acc &= f->k;
      break;
    case BPF_JMP | BPF_JEQ | BPF_K:
      pc += acc == f->k ? f->jt : f->jf;
      break;
    case BPF_RET | BPF_K:
      return f->k;
    default:
      g_assert_not_reached ();
    }
  }
  g_assert_not_reached ();
  return 0;
}

static void
test_seccomp_arch (void)
{
  gsize n;
  const struct sock_filter *p = vs_seccomp_program (AF_NFC, EAFNOSUPPORT, &n);
  const guint32 deny = SECCOMP_RET_ERRNO | EAFNOSUPPORT, allow = SECCOMP_RET_ALLOW;
  /* this architecture's socket(): AF_NFC denied, the rest allowed */
  g_assert_cmpuint (run_filter (p, n, T_NATIVE, __NR_socket, AF_NFC), ==, deny);
  g_assert_cmpuint (run_filter (p, n, T_NATIVE, __NR_socket, AF_UNIX), ==, allow);
  g_assert_cmpuint (run_filter (p, n, T_NATIVE, __NR_socket, AF_INET), ==, allow);
  /* the domain is an int: only the argument's low half counts, as the kernel's socket() reads it */
  g_assert_cmpuint (run_filter (p, n, T_NATIVE, __NR_socket, (G_GUINT64_CONSTANT (1) << 32) | AF_NFC), ==, deny);
  /* other calls with the same first argument */
  g_assert_cmpuint (run_filter (p, n, T_NATIVE, __NR_socketpair, AF_NFC), ==, allow);
  g_assert_cmpuint (run_filter (p, n, T_NATIVE, __NR_close, AF_NFC), ==, allow);
  /* the 32-bit socket()'s number on this architecture is another call */
  g_assert_cmpuint (run_filter (p, n, T_NATIVE, T_COMPAT_SOCKET, AF_NFC), ==, allow);
  /* the 32-bit ABI: its own socket() number only */
  g_assert_cmpuint (run_filter (p, n, T_COMPAT, T_COMPAT_SOCKET, AF_NFC), ==, deny);
  g_assert_cmpuint (run_filter (p, n, T_COMPAT, T_COMPAT_SOCKET, AF_UNIX), ==, allow);
  g_assert_cmpuint (run_filter (p, n, T_COMPAT, __NR_socket, AF_NFC), ==, allow);
  /* an architecture it does not know: everything passes, whatever the number */
  for (guint32 nr = 0; nr < 1024; nr++) {
    g_assert_cmpuint (run_filter (p, n, AUDIT_ARCH_PPC64LE, nr, AF_NFC), ==, allow);
    g_assert_cmpuint (run_filter (p, n, AUDIT_ARCH_RISCV64, nr, AF_NFC), ==, allow);
  }
#if defined(__x86_64__)
  /* x32's socket() is x86_64's with the x32 bit */
  g_assert_cmpuint (run_filter (p, n, T_NATIVE, __NR_socket | 0x40000000, AF_NFC), ==, deny);
#endif
  /* of every call of the two ABIs it knows, only socket() is ever denied */
  for (guint32 nr = 0; nr < 1024; nr++) {
    if (nr != __NR_socket)
      g_assert_cmpuint (run_filter (p, n, T_NATIVE, nr, AF_NFC), ==, allow);
    if (nr != T_COMPAT_SOCKET)
      g_assert_cmpuint (run_filter (p, n, T_COMPAT, nr, AF_NFC), ==, allow);
  }
}

static int
index_of (GPtrArray *a, const char *s)
{
  for (guint i = 0; i < a->len; i++)
    if (!g_strcmp0 (a->pdata[i], s))
      return i;
  return -1;
}

/* the sandbox's flatpak-spawn over /usr/bin: glycin (GTK's and GdkPixbuf's images) starts its decoders with
 * flatpak-spawn where /.flatpak-info is, looking in /bin and /usr/bin only, and LibreOffice's GTK 3 window aborted on
 * its first icon without it (12-19). Read-only, the stand-in's directory the upper layer, after /usr is bound; none
 * where it cannot be */
static void
test_bwrap_spawn (void)
{
  VsSandbox sb;
  fill (&sb);
  sb.spawn_dir = "/usr/libexec/vibeos-sandbox/bin";
  g_autoptr (GPtrArray) a = vs_bwrap_args (&sb);
  int usr = -1, overlay = -1;
  for (guint i = 0; i + 2 < a->len; i++) {
    if (usr < 0 && !g_strcmp0 (a->pdata[i], "--ro-bind") && !g_strcmp0 (a->pdata[i + 1], "/usr"))
      usr = i;
    if (overlay < 0 && !g_strcmp0 (a->pdata[i], "--overlay-src"))
      overlay = i;
  }
  g_assert_cmpint (usr, >=, 0);
  g_assert_cmpint (overlay, >, usr);
  g_assert_cmpstr (a->pdata[overlay + 1], ==, "/usr/bin");
  g_assert_cmpstr (a->pdata[overlay + 2], ==, "--overlay-src");
  g_assert_cmpstr (a->pdata[overlay + 3], ==, "/usr/libexec/vibeos-sandbox/bin");
  g_assert_cmpstr (a->pdata[overlay + 4], ==, "--ro-overlay");
  g_assert_cmpstr (a->pdata[overlay + 5], ==, "/usr/bin");
  g_assert_false (has (a, "--tmp-overlay"));
  g_assert_false (has (a, "--overlay"));
  /* nothing of it where it cannot be */
  sb.spawn_dir = NULL;
  g_autoptr (GPtrArray) b = vs_bwrap_args (&sb);
  g_assert_false (has (b, "--overlay-src"));
  g_assert_false (has (b, "--ro-overlay"));
  g_assert_false (has (b, "/usr/libexec/vibeos-sandbox/bin"));
}

static void
test_bwrap_usb (void)
{
  static const char *const usb[] = { "/dev/bus/usb/001/006", "/dev/bus/usb/003/012", NULL };
  VsSandbox sb;
  fill (&sb);
  /* none by default */
  g_autoptr (GPtrArray) a = vs_bwrap_args (&sb);
  g_assert_false (has_prefix (a, "/dev/bus"));
  g_assert_false (has (a, VS_USB_HOTPLUG_DIR));
  /* devices declared, the permission not given */
  sb.usb = TRUE;
  sb.usb_devices = usb;
  g_autoptr (GPtrArray) b = vs_bwrap_args (&sb);
  g_assert_false (has_prefix (b, "/dev/bus"));
  g_assert_false (has (b, VS_USB_HOTPLUG_DIR));
  /* given: a /dev/bus/usb of its own (a mount, so the app cannot move them) with those nodes, each alone, and the
   * directory those plugged in later go in; nothing else of /dev/bus */
  sb.grants.grant[VS_PERM_USB] = VS_GRANT_ALLOW;
  g_autoptr (GPtrArray) c = vs_bwrap_args (&sb);
  g_assert_true (has3 (c, "--dev-bind-try", "/dev/bus/usb/001/006", "/dev/bus/usb/001/006"));
  g_assert_true (has3 (c, "--dev-bind-try", "/dev/bus/usb/003/012", "/dev/bus/usb/003/012"));
  for (guint i = 1; i < c->len; i++) {
    if (!g_str_has_prefix (c->pdata[i], "/dev/bus"))
      continue;
    if (!g_strcmp0 (c->pdata[i], VS_USB_DIR))
      g_assert_cmpstr (c->pdata[i - 1], ==, "--tmpfs");
    else
      g_assert_true (g_strv_contains (usb, c->pdata[i]));
  }
  int dev = index_of (c, "--dev"), dir = index_of (c, VS_USB_DIR), hotplug = index_of (c, VS_USB_HOTPLUG_DIR);
  int node = index_of (c, "/dev/bus/usb/001/006");
  g_assert_cmpint (dev, >=, 0);
  g_assert_cmpint (dev, <, dir);
  g_assert_cmpint (dir, <, node);
  g_assert_cmpint (hotplug, <, node);
  g_assert_cmpstr (c->pdata[hotplug - 1], ==, "--tmpfs");
  /* none plugged in now: the directories still, for those plugged in later */
  sb.usb_devices = NULL;
  g_autoptr (GPtrArray) d = vs_bwrap_args (&sb);
  g_assert_true (has (d, VS_USB_DIR) && has (d, VS_USB_HOTPLUG_DIR));
  /* the permission, and nothing declared */
  sb.usb = FALSE;
  g_autoptr (GPtrArray) e = vs_bwrap_args (&sb);
  g_assert_false (has_prefix (e, "/dev/bus"));
}

/* the USB devices an app may declare, and which of those udev reports it has */
static void
test_usb_ids (void)
{
  g_assert_true (vs_usb_id_valid ("1d50:6089"));
  g_assert_true (vs_usb_id_valid ("1D50:60AF"));
  g_assert_true (vs_usb_id_valid ("0483:*"));
  const char *const bad[] = { "", "1d50", "1d50:", "1d50:608", "1d50:60899", "1d5g:6089", "1d50-6089", "*:6089", "*:*",
                              " 1d50:6089", "1d50:6089 ", "1d50:*x", "1d50:60*9", NULL };
  for (guint i = 0; bad[i]; i++)
    g_assert_false (vs_usb_id_valid (bad[i]));
  g_assert_false (vs_usb_id_valid (NULL));

  /* clean: trimmed, lower case, each once, only the valid ones */
  const char *const listed[] = { " 1D50:6089 ", "1d50:6089", "teleport", "0483:*", "", NULL };
  g_auto (GStrv) clean = vs_usb_ids_clean (listed);
  g_assert_cmpuint (g_strv_length (clean), ==, 2);
  g_assert_cmpstr (clean[0], ==, "1d50:6089");
  g_assert_cmpstr (clean[1], ==, "0483:*");
  g_assert_null (vs_usb_ids_clean ((const char *const[]) { "nope", NULL }));
  g_assert_null (vs_usb_ids_clean (NULL));
  g_autoptr (GPtrArray) many = g_ptr_array_new_with_free_func (g_free);
  for (int i = 0; i < 40; i++)
    g_ptr_array_add (many, g_strdup_printf ("1d50:%04x", i));
  g_ptr_array_add (many, NULL);
  g_auto (GStrv) capped = vs_usb_ids_clean ((const char *const *) many->pdata);
  g_assert_cmpuint (g_strv_length (capped), ==, VS_USB_MAX_IDS);

  /* match: the vendor and the product as /sys has them, a vendor's every product with * */
  g_assert_true (vs_usb_ids_match ((const char *const *) clean, "1d50", "6089"));
  g_assert_true (vs_usb_ids_match ((const char *const *) clean, "1D50", "6089"));
  g_assert_false (vs_usb_ids_match ((const char *const *) clean, "1d50", "608a"));
  g_assert_true (vs_usb_ids_match ((const char *const *) clean, "0483", "5740"));
  g_assert_false (vs_usb_ids_match ((const char *const *) clean, "0484", "5740"));
  g_assert_false (vs_usb_ids_match ((const char *const *) clean, NULL, "6089"));
  g_assert_false (vs_usb_ids_match ((const char *const *) clean, "1d50", NULL));
  g_assert_false (vs_usb_ids_match ((const char *const *) clean, "1d5", "6089"));
  g_assert_false (vs_usb_ids_match (NULL, "1d50", "6089"));

  /* their nodes: usbfs's, and nothing else */
  g_assert_true (vs_usb_is_node ("/dev/bus/usb/001/006"));
  g_assert_true (vs_usb_is_node ("/dev/bus/usb/003/127"));
  const char *const not_nodes[] = { "/dev/bus/usb/001/06", "/dev/bus/usb/001", "/dev/bus/usb/../usb/001/006",
                                    "/dev/bus/usb/001/006/x", "/dev/bus/usb/00a/006", "/dev/usb/001/006",
                                    "/dev/bus/usb/001//06", "/dev/hidraw0", NULL };
  for (guint i = 0; not_nodes[i]; i++)
    g_assert_false (vs_usb_is_node (not_nodes[i]));
  g_assert_false (vs_usb_is_node (NULL));
}

/* which of the devices udev reports the sandbox has: game controllers' event and js nodes, nothing else */
static void
test_controllers (void)
{
  g_assert_true (vs_input_is_controller ("/dev/input/event7", "1"));
  g_assert_true (vs_input_is_controller ("/dev/input/event12", "1"));
  g_assert_true (vs_input_is_controller ("/dev/input/js0", "1"));
  /* not a controller: a keyboard, the touch screen, the power and volume keys have no ID_INPUT_JOYSTICK */
  g_assert_false (vs_input_is_controller ("/dev/input/event3", NULL));
  g_assert_false (vs_input_is_controller ("/dev/input/event3", "0"));
  g_assert_false (vs_input_is_controller ("/dev/input/event3", ""));
  g_assert_false (vs_input_is_controller ("/dev/input/event3", "1 "));
  /* a controller's other nodes, or not in /dev/input */
  g_assert_false (vs_input_is_controller ("/dev/input/mouse0", "1"));
  g_assert_false (vs_input_is_controller ("/dev/input/mice", "1"));
  g_assert_false (vs_input_is_controller ("/dev/input/by-id/usb-Pad-event-joystick", "1"));
  g_assert_false (vs_input_is_controller ("/dev/hidraw0", "1"));
  g_assert_false (vs_input_is_controller ("/dev/js0", "1"));
  g_assert_false (vs_input_is_controller ("/dev/input/../snd/event1", "1"));
  g_assert_false (vs_input_is_controller ("/dev/input/event", "1"));
  g_assert_false (vs_input_is_controller ("/dev/input/js", "1"));
  g_assert_false (vs_input_is_controller ("/dev/input/event7x", "1"));
  g_assert_false (vs_input_is_controller ("/dev/input/event7/", "1"));
  g_assert_false (vs_input_is_controller ("/dev/input/jsx0", "1"));
  g_assert_false (vs_input_is_controller (NULL, "1"));
}

static void
test_bwrap_grants (void)
{
  VsSandbox sb;
  fill (&sb);
  sb.grants.grant[VS_PERM_NETWORK] = VS_GRANT_DENY;
  sb.grants.grant[VS_PERM_CAMERA] = VS_GRANT_ALLOW;
  sb.grants.grant[VS_PERM_FILES] = VS_GRANT_ALLOW;
  sb.disable_userns = FALSE;
  g_autoptr (GPtrArray) a = vs_bwrap_args (&sb);
  g_assert_true (has (a, "--unshare-net"));
  g_assert_false (has (a, "/run/systemd/resolve/stub-resolv.conf"));
  g_assert_false (has (a, "--disable-userns"));
  g_assert_true (has3 (a, "--dev-bind", "/dev/video0", "/dev/video0"));
  g_assert_true (has3 (a, "--dev-bind", "/dev/media0", "/dev/media0"));
  g_assert_true (has3 (a, "--bind", "/home/user/Documents", "/home/user/Documents"));
  g_assert_true (has3 (a, "--bind", "/media/user", "/media/user"));
  /* the shared folders come after the home, which they are in */
  guint home = 0, docs = 0;
  for (guint i = 0; i < a->len; i++) {
    if (!g_strcmp0 (a->pdata[i], "/home/user/.local/share/vibeos-sandbox/data/foo"))
      home = i;
    if (!g_strcmp0 (a->pdata[i], "/home/user/Documents"))
      docs = i;
  }
  g_assert_cmpuint (home, <, docs);
  /* "ask" is not "allowed": the camera ask goes through the portal, without the devices */
  sb.grants.grant[VS_PERM_CAMERA] = VS_GRANT_ASK;
  g_autoptr (GPtrArray) b = vs_bwrap_args (&sb);
  g_assert_false (has (b, "/dev/video0"));
}

static const char *
env_value (GPtrArray *env, const char *name)
{
  gsize n = strlen (name);
  for (guint i = 0; i < env->len; i++)
    if (!strncmp (env->pdata[i], name, n) && ((char *) env->pdata[i])[n] == '=')
      return (char *) env->pdata[i] + n + 1;
  return NULL;
}

static void
test_environment (void)
{
  VsSandbox sb;
  fill (&sb);
  g_autoptr (GPtrArray) env = vs_sandbox_env (&sb);
  g_assert_cmpstr (env_value (env, "LANG"), ==, "de_DE.UTF-8");
  g_assert_cmpstr (env_value (env, "GDK_SCALE"), ==, "2");
  g_assert_cmpstr (env_value (env, "SPONGY_DENSITY"), ==, "3");
  g_assert_cmpstr (env_value (env, "XDG_CURRENT_DESKTOP"), ==, "GNOME");
  g_assert_null (env_value (env, "SSH_AUTH_SOCK"));
  g_assert_null (env_value (env, "XAUTHORITY"));
  g_assert_null (env_value (env, "LD_PRELOAD"));
  g_assert_null (env_value (env, "DISPLAY"));
  g_assert_cmpstr (env_value (env, "DBUS_SESSION_BUS_ADDRESS"), ==, "unix:path=/run/user/1000/bus");
  g_assert_cmpstr (env_value (env, "HOME"), ==, "/home/user");
  g_assert_cmpstr (env_value (env, "XDG_RUNTIME_DIR"), ==, "/run/user/1000");
  g_assert_cmpstr (env_value (env, "XDG_CONFIG_HOME"), ==, "/home/user/.config");
  g_assert_cmpstr (env_value (env, "GSETTINGS_BACKEND"), ==, "keyfile");
  g_assert_cmpstr (env_value (env, "GTK_USE_PORTAL"), ==, "1");
  g_assert_cmpstr (env_value (env, "GIO_USE_VFS"), ==, "local");
  g_assert_cmpstr (env_value (env, "QT_QPA_PLATFORM"), ==, "wayland;xcb");
  g_assert_cmpstr (env_value (env, "PATH"), ==, "/usr/local/bin:/usr/bin:/bin:/usr/local/games:/usr/games");
  /* AT-SPI, bind-mounted at its usual runtime-dir path: the bridge is told its address directly, not left to ask
   * org.a11y.Bus over the filtered session bus (which does not allow it) */
  g_assert_cmpstr (env_value (env, "AT_SPI_BUS_ADDRESS"), ==, "unix:path=/run/user/1000/at-spi/bus");
  g_assert_null (env_value (env, "NO_AT_BRIDGE"));
  {
    VsSandbox no_a11y;
    fill (&no_a11y);
    no_a11y.a11y = NULL;
    g_autoptr (GPtrArray) env2 = vs_sandbox_env (&no_a11y);
    g_assert_null (env_value (env2, "AT_SPI_BUS_ADDRESS"));
    g_assert_cmpstr (env_value (env2, "NO_AT_BRIDGE"), ==, "1");
  }
  /* bubblewrap's --setenv for each, after --clearenv */
  g_autoptr (GPtrArray) a = vs_bwrap_args (&sb);
  g_assert_true (has (a, "--clearenv"));
  g_assert_true (has3 (a, "--setenv", "GSETTINGS_BACKEND", "keyfile"));
}

/* the app's environment from its record (companions.conf): set unless the launcher's has it, toolkit settings only */
static void
test_app_environment (void)
{
  static const char *const app_env[] = {
    "SAL_USE_VCLPLUGIN=gtk3", "QT_QPA_PLATFORM=wayland", "GDK_BACKEND=wayland", "HOME=/elsewhere",
    "DBUS_SESSION_BUS_ADDRESS=unix:path=/tmp/x", "GTK_USE_PORTAL=0", "=x", "NOEQUALS", NULL,
  };
  VsSandbox sb;
  fill (&sb);
  sb.app_env = app_env;
  g_autoptr (GPtrArray) env = vs_sandbox_env (&sb);
  g_assert_cmpstr (env_value (env, "SAL_USE_VCLPLUGIN"), ==, "gtk3");
  /* over the sandbox's own default for Qt */
  g_assert_cmpstr (env_value (env, "QT_QPA_PLATFORM"), ==, "wayland");
  g_assert_cmpstr (env_value (env, "GDK_BACKEND"), ==, "wayland");
  /* never what the sandbox decides */
  g_assert_cmpstr (env_value (env, "HOME"), ==, "/home/user");
  g_assert_cmpstr (env_value (env, "DBUS_SESSION_BUS_ADDRESS"), ==, "unix:path=/run/user/1000/bus");
  g_assert_cmpstr (env_value (env, "GTK_USE_PORTAL"), ==, "1");
  g_assert_null (env_value (env, ""));

  /* the launcher's own choice (someone trying LibreOffice's Qt plugin from a terminal) is kept */
  g_autoptr (GPtrArray) launcher = g_ptr_array_new ();
  for (guint i = 0; test_env[i]; i++)
    g_ptr_array_add (launcher, (gpointer) test_env[i]);
  g_ptr_array_add (launcher, "SAL_USE_VCLPLUGIN=qt6");
  g_ptr_array_add (launcher, NULL);
  sb.env = (const char *const *) launcher->pdata;
  g_autoptr (GPtrArray) env2 = vs_sandbox_env (&sb);
  g_assert_cmpstr (env_value (env2, "SAL_USE_VCLPLUGIN"), ==, "qt6");
  g_assert_cmpstr (env_value (env2, "GDK_BACKEND"), ==, "wayland");

  /* none: as before */
  fill (&sb);
  g_autoptr (GPtrArray) env3 = vs_sandbox_env (&sb);
  g_assert_null (env_value (env3, "SAL_USE_VCLPLUGIN"));
  g_assert_cmpstr (env_value (env3, "QT_QPA_PLATFORM"), ==, "wayland;xcb");
}

/* ---- what an app needs here: companions.conf ---- */

/* the shipped rules (VIBEOS_SANDBOX_COMPANIONS, the source tree's, as meson runs the test) */
static GKeyFile *
shipped_rules (void)
{
  if (!g_getenv ("VIBEOS_SANDBOX_COMPANIONS"))
    return NULL;
  return vs_companions_load (NULL);
}

static gboolean
has_item (GPtrArray *a, const char *item)
{
  return g_ptr_array_find_with_equal_func (a, item, g_str_equal, NULL);
}

static void
test_depends_names (void)
{
  g_auto (GStrv) a = vs_depends_names ("libc6 (>= 2.38), libgtk-3-0t64 (>= 3.24) | libgtk-3-0, python3:any, "
                                       "foo [arm64], bar <!nocheck>,  ");
  const char *const want[] = { "libc6", "libgtk-3-0t64", "libgtk-3-0", "python3", "foo", "bar", NULL };
  g_assert_cmpstrv (a, want);
  g_auto (GStrv) b = vs_depends_names ("");
  g_assert_cmpuint (g_strv_length (b), ==, 0);
  g_auto (GStrv) c = vs_depends_names (NULL);
  g_assert_cmpuint (g_strv_length (c), ==, 0);
}

static void
test_companions_rules (void)
{
  g_autoptr (GKeyFile) rules = shipped_rules ();
  if (!rules) {
    g_test_skip ("no VIBEOS_SANDBOX_COMPANIONS");
    return;
  }
  /* LibreOffice: its GTK 3 plugin, and told to use it on Wayland */
  const char *const writer[] = { "libreoffice-core", "libc6", NULL };
  g_autoptr (VsNeeds) lo = vs_needs_for (rules, "libreoffice-writer", writer);
  g_assert_cmpuint (lo->install->len, ==, 1);
  g_assert_cmpstr (lo->install->pdata[0], ==, "libreoffice-gtk3");
  g_assert_true (has_item (lo->env, "SAL_USE_VCLPLUGIN=gtk3"));
  g_assert_true (has_item (lo->env, "GDK_BACKEND=wayland"));
  g_assert_null (lo->x11_only);
  /* the plugin's own package needs nothing besides itself */
  const char *const plugin[] = { "libreoffice-core", "libgtk-3-0t64", NULL };
  g_autoptr (VsNeeds) gtk3plugin = vs_needs_for (rules, "libreoffice-gtk3", plugin);
  g_assert_cmpuint (gtk3plugin->install->len, ==, 0);
  /* Qt 6 and Qt 5: their Wayland plugins */
  const char *const kcalc[] = { "libqt6gui6", "libkf6coreaddons6", NULL };
  g_autoptr (VsNeeds) qt6 = vs_needs_for (rules, "kcalc", kcalc);
  g_assert_true (has_item (qt6->install, "qt6-wayland"));
  g_assert_true (has_item (qt6->env, "QT_QPA_PLATFORM=wayland"));
  const char *const juffed[] = { "libqt5gui5t64", "libqscintilla2-qt5-15", NULL };
  g_autoptr (VsNeeds) qt5 = vs_needs_for (rules, "juffed", juffed);
  g_assert_true (has_item (qt5->install, "qtwayland5"));
  /* GTK 3 and 4: nothing */
  const char *const pad[] = { "libgtk-3-0t64", "libc6", NULL };
  g_autoptr (VsNeeds) gtk3 = vs_needs_for (rules, "mousepad", pad);
  g_assert_cmpuint (gtk3->install->len + gtk3->env->len, ==, 0);
  g_assert_null (gtk3->x11_only);
  /* GTK 2 and Tk alone: X11 only */
  const char *const gtk2_app[] = { "libgtk2.0-0t64", "libc6", NULL };
  g_autoptr (VsNeeds) gtk2 = vs_needs_for (rules, "gtk2app", gtk2_app);
  g_assert_cmpstr (gtk2->x11_only, ==, "GTK 2");
  g_assert_cmpuint (gtk2->install->len, ==, 0);
  const char *const tk_app[] = { "python3-tk", "python3", NULL };
  g_autoptr (VsNeeds) tk = vs_needs_for (rules, "tkapp", tk_app);
  g_assert_cmpstr (tk->x11_only, ==, "Tk");
  /* GTK 2 next to GTK 3 (a plugin of it): runs */
  const char *const both_app[] = { "libgtk2.0-0t64", "libgtk-3-0t64", NULL };
  g_autoptr (VsNeeds) both = vs_needs_for (rules, "bothapp", both_app);
  g_assert_null (both->x11_only);
  /* nothing known, or no rules at all: nothing */
  g_autoptr (VsNeeds) none = vs_needs_for (rules, "cli-tool", NULL);
  g_assert_cmpuint (none->install->len + none->env->len, ==, 0);
  g_assert_null (none->x11_only);
  g_autoptr (GKeyFile) empty = g_key_file_new ();
  g_autoptr (VsNeeds) no_rules = vs_needs_for (empty, "libreoffice-writer", writer);
  g_assert_cmpuint (no_rules->install->len, ==, 0);
}

static void
test_proxy_rules (void)
{
  VsSandbox sb;
  fill (&sb);
  g_autoptr (GPtrArray) r = vs_proxy_rules (&sb);
  g_assert_cmpstr (r->pdata[0], ==, "--filter");
  g_assert_true (has (r, "--own=org.example.Foo"));
  g_assert_true (has (r, "--own=org.example.Foo.*"));
  g_assert_true (has (r, "--own=org.example.Foo.Helper"));
  g_assert_true (has (r, "--own=org.example.Other"));
  g_assert_false (has (r, "--own=not a name"));
  g_assert_false (has (r, "--own=org.mpris.MediaPlayer2.*"));
  g_assert_true (has (r, "--own=org.mpris.MediaPlayer2.org.example.Foo"));
  g_assert_true (has (r, "--own=org.mpris.MediaPlayer2.Foo"));
  g_assert_true (has (r, "--own=org.mpris.MediaPlayer2.Foo.*"));
  g_assert_true (has (r, "--own=org.mpris.MediaPlayer2.foo-player"));
  g_assert_true (has (r, "--talk=org.freedesktop.portal.*"));
  g_assert_true (has (r, "--talk=org.freedesktop.Notifications"));
  g_assert_true (has (r, "--talk=org.unifiedpush.Distributor.*"));
  /* "Open Settings": starting, showing and opening a page of Settings, and no more of it */
  g_assert_true (has (r, "--call=vibeos.Settings=org.gtk.Application.Activate@/vibeos/Settings"));
  g_assert_true (has (r, "--call=vibeos.Settings=org.gtk.Actions.Activate@/vibeos/Settings"));
  g_assert_true (has (r, "--call=org.gnome.Settings=org.gtk.Application.Open@/org/gnome/Settings"));
  g_assert_false (has (r, "--talk=vibeos.Settings"));
  g_assert_false (has (r, "--talk=org.gnome.Settings"));
  /* "Choose from Gallery": the Gallery's pick mode, and no more of it */
  g_assert_true (has (r, "--call=vibeos.Gallery=vibeos.Gallery.Picker1.Pick@/vibeos/Gallery"));
  g_assert_true (has (r, "--call=vibeos.Gallery=vibeos.Gallery.Picker1.Cancel@/vibeos/Gallery"));
  g_assert_false (has (r, "--talk=vibeos.Gallery"));
  g_assert_false (has (r, "--call=vibeos.Gallery=org.gtk.Application.Open@/vibeos/Gallery"));
  /* nothing of the user's data by default */
  g_assert_false (has_prefix (r, "--talk=org.gnome.evolution"));
  g_assert_false (has_prefix (r, "--talk=vibeos."));
  g_assert_false (has_prefix (r, "--see="));
  for (guint i = 0; i < r->len; i++) {
    const char *rule = r->pdata[i];
    g_assert_null (strstr (rule, "ModemManager"));
    g_assert_null (strstr (rule, "ca.desrt.dconf"));
    g_assert_null (strstr (rule, "org.gnome.Shell"));
    g_assert_null (strstr (rule, "org.freedesktop.secrets"));
    g_assert_null (strstr (rule, "org.gtk.vfs"));
    g_assert_null (strstr (rule, "org.a11y"));
    g_assert_null (strstr (rule, "org.freedesktop.impl.portal"));
    g_assert_false (!strcmp (rule, "--talk=*") || !strcmp (rule, "--own=*"));
  }

  sb.grants.grant[VS_PERM_CONTACTS] = VS_GRANT_ALLOW;
  g_autoptr (GPtrArray) c = vs_proxy_rules (&sb);
  g_assert_true (has (c, "--talk=org.gnome.evolution.dataserver.AddressBook10"));
  g_assert_true (has (c, "--talk=org.gnome.evolution.dataserver.Sources5"));
  g_assert_false (has (c, "--talk=org.gnome.evolution.dataserver.Calendar8"));

  sb.grants.grant[VS_PERM_CONTACTS] = VS_GRANT_DENY;
  sb.grants.grant[VS_PERM_CALENDAR] = VS_GRANT_ALLOW;
  sb.grants.grant[VS_PERM_PHONE] = VS_GRANT_ALLOW;
  sb.grants.grant[VS_PERM_SMS] = VS_GRANT_ALLOW;
  g_autoptr (GPtrArray) d = vs_proxy_rules (&sb);
  g_assert_true (has (d, "--talk=org.gnome.evolution.dataserver.Calendar8"));
  g_assert_false (has (d, "--talk=org.gnome.evolution.dataserver.AddressBook10"));
  g_assert_true (has (d, "--talk=vibeos.Dialer.Calls"));
  g_assert_true (has (d, "--talk=vibeos.Messaging.Sms"));
  g_assert_false (has_prefix (d, "--talk=vibeos.Device."));

  /* Wi-Fi, Bluetooth and the mobile network: each its own name, as it is allowed, and never the system's services */
  sb.grants.grant[VS_PERM_WIFI] = VS_GRANT_ALLOW;
  sb.grants.grant[VS_PERM_MODEM] = VS_GRANT_ALLOW;
  g_autoptr (GPtrArray) e = vs_proxy_rules (&sb);
  g_assert_true (has (e, "--talk=vibeos.Device.Wifi"));
  g_assert_true (has (e, "--talk=vibeos.Device.Modem"));
  g_assert_false (has (e, "--talk=vibeos.Device.Bluetooth"));
  g_assert_false (has (e, "--talk=vibeos.Device.*"));
  /* the networks around: not with the Wi-Fi's status, only with their own permission */
  g_assert_false (has (e, "--talk=vibeos.Device.WifiScan"));
  sb.grants.grant[VS_PERM_WIFI_SCAN] = VS_GRANT_ALLOW;
  g_autoptr (GPtrArray) e2 = vs_proxy_rules (&sb);
  g_assert_true (has (e2, "--talk=vibeos.Device.WifiScan"));
  sb.grants.grant[VS_PERM_BLUETOOTH] = VS_GRANT_ALLOW;
  g_autoptr (GPtrArray) f = vs_proxy_rules (&sb);
  g_assert_true (has (f, "--talk=vibeos.Device.Bluetooth"));
  for (guint i = 0; i < f->len; i++) {
    g_assert_null (strstr (f->pdata[i], "NetworkManager"));
    g_assert_null (strstr (f->pdata[i], "bluez"));
    g_assert_null (strstr (f->pdata[i], "ModemManager"));
  }

  g_autoptr (GPtrArray) p = vs_proxy_bwrap_args ("/run/user/1000/.vibeos-sandbox/1234", 7, "unix:path=/run/user/1000/bus",
                                                 "/run/user/1000/.vibeos-sandbox/1234/bus", 8, sb.root);
  g_assert_true (has3 (p, "--ro-bind", "/run/user/1000/bus", "/run/user/1000/bus"));
  g_assert_true (has3 (p, "--symlink", "usr/lib", "/lib"));
  g_assert_false (has3 (p, "--ro-bind", "/", "/"));
  g_assert_false (has_prefix (p, "/home"));
  g_assert_true (has3 (p, "--ro-bind-data", "7", "/.flatpak-info"));
  g_assert_true (has3 (p, "--bind", "/run/user/1000/.vibeos-sandbox/1234", "/run/user/1000/.vibeos-sandbox/1234"));
  g_assert_true (has (p, "xdg-dbus-proxy") && has (p, "--fd=8") && has (p, "--die-with-parent"));
  g_assert_cmpstr (p->pdata[p->len - 1], ==, "/run/user/1000/.vibeos-sandbox/1234/bus");

  /* as dbus-daemon gives it to the services it starts */
  g_autoptr (GPtrArray) q = vs_proxy_bwrap_args ("/run/user/1000/.vibeos-sandbox/1234", 7,
                                                 "unix:path=/run/user/1000/bus,guid=5492a5b6bbb0b71ac34b7a8f6afc6365",
                                                 "/run/user/1000/.vibeos-sandbox/1234/bus", 8, sb.root);
  g_assert_true (has3 (q, "--ro-bind", "/run/user/1000/bus", "/run/user/1000/bus"));
  const struct { const char *address, *path; } addresses[] = {
    { "unix:path=/run/user/1000/bus", "/run/user/1000/bus" },
    { "unix:guid=abc,path=/tmp/a%20b", "/tmp/a b" },
    { "unix:path=/run/a;unix:path=/run/b", "/run/a" },
    { "unix:abstract=/tmp/dbus-x", NULL },
    { "tcp:host=localhost,port=1", NULL },
    { "unix:path=relative", NULL },
    { "unix:path=/a%00b", NULL },
  };
  for (guint i = 0; i < G_N_ELEMENTS (addresses); i++) {
    g_autofree char *path = vs_bus_socket_path (addresses[i].address);
    g_assert_cmpstr (path, ==, addresses[i].path);
  }
}

static void
test_flatpak_info (void)
{
  VsSandbox sb;
  fill (&sb);
  g_autofree char *text = vs_flatpak_info (&sb);
  g_autoptr (GKeyFile) k = g_key_file_new ();
  g_assert_true (g_key_file_load_from_data (k, text, -1, G_KEY_FILE_NONE, NULL));
  g_autofree char *name = g_key_file_get_string (k, "Application", "name", NULL);
  g_autofree char *inst = g_key_file_get_string (k, "Instance", "instance-id", NULL);
  g_autofree char *shared = g_key_file_get_string (k, "Context", "shared", NULL);
  g_autofree char *devices = g_key_file_get_string (k, "Context", "devices", NULL);
  g_autofree char *sockets = g_key_file_get_string (k, "Context", "sockets", NULL);
  g_assert_cmpstr (name, ==, "org.example.Foo");
  g_assert_cmpstr (inst, ==, "1234");
  g_assert_cmpstr (shared, ==, "network;");
  g_assert_nonnull (strstr (sockets, "a11y;"));
  g_assert_null (strstr (devices, "all"));
  g_assert_false (g_key_file_has_key (k, "Context", "filesystems", NULL));

  sb.grants.grant[VS_PERM_NETWORK] = VS_GRANT_DENY;
  sb.grants.grant[VS_PERM_FILES] = VS_GRANT_ALLOW;
  g_autofree char *text2 = vs_flatpak_info (&sb);
  g_autoptr (GKeyFile) k2 = g_key_file_new ();
  g_assert_true (g_key_file_load_from_data (k2, text2, -1, G_KEY_FILE_NONE, NULL));
  g_autofree char *shared2 = g_key_file_get_string (k2, "Context", "shared", NULL);
  g_assert_cmpstr (shared2, ==, "");
  g_assert_true (g_key_file_has_key (k2, "Context", "filesystems", NULL));
}

/* ---- the files written for a package ---- */

typedef struct {
  char   *tmp;
  VsDirs *dirs;
} Tree;

static const char status_text[] =
  "Package: gnome-mines\nStatus: install ok installed\nVersion: 1:48.1-1\nArchitecture: arm64\nDescription: x\n\n"
  "Package: firefox-esr\nStatus: install ok installed\nVersion: 140.5-1\nArchitecture: arm64\n\n"
  "Package: libfoo1\nStatus: install ok installed\nMulti-Arch: same\nVersion: 2.0\nArchitecture: arm64\n\n"
  "Package: gone-app\nStatus: deinstall ok config-files\nVersion: 1.0\nArchitecture: arm64\n\n"
  "Package: purged-app\nStatus: purge ok not-installed\nArchitecture: arm64\n\n"
  "Package: unpacking-app\nStatus: install reinstreq half-installed\nVersion: 2.0\nArchitecture: arm64\n\n"
  "Package: removing-app\nStatus: deinstall reinstreq half-installed\nVersion: 2.0\nArchitecture: arm64\n\n"
  "Package: unpacked-app\nStatus: install ok unpacked\nVersion: 2.0\nArchitecture: arm64\n\n"
  "Package: triggered-app\nStatus: install ok triggers-pending\nVersion: 2.0\nArchitecture: arm64\n\n"
  "Package: libbar1\nStatus: install ok installed\nMulti-Arch: same\nVersion: 2.0\nArchitecture: arm64\n\n"
  "Package: libbar1\nStatus: deinstall ok config-files\nMulti-Arch: same\nVersion: 1.0\nArchitecture: armhf\n\n"
  "Package: vibeos-files\nStatus: install ok installed\nVersion: 1:0.1.1\nArchitecture: arm64\n";

static void
tree_setup (Tree *t, gconstpointer data)
{
  t->tmp = g_dir_make_tmp ("vibeos-sandbox-XXXXXX", NULL);
  g_assert_nonnull (t->tmp);
  t->dirs = g_new0 (VsDirs, 1);
  t->dirs->data_home = g_build_filename (t->tmp, "home/.local/share", NULL);
  t->dirs->config_home = g_build_filename (t->tmp, "home/.config", NULL);
  t->dirs->sysroot = g_build_filename (t->tmp, "root", NULL);
  t->dirs->dpkg_admin = g_build_filename (t->tmp, "root/var/lib/dpkg", NULL);
  t->dirs->packagekit_db = g_build_filename (t->tmp, "root/var/lib/PackageKit/transactions.db", NULL);
  t->dirs->launcher = g_strdup ("/usr/bin/vibeos-sandbox");

  g_autofree char *root = g_strdup (t->dirs->sysroot);
  write_file (root, "var/lib/dpkg/status", status_text);
  write_file (root, "var/lib/dpkg/info/gnome-mines.list",
              "/.\n/usr\n/usr/games/gnome-mines\n/usr/share/applications\n/usr/share/applications/org.gnome.Mines.desktop\n"
              "/usr/share/dbus-1/services/org.gnome.Mines.service\n/usr/share/doc/gnome-mines/copyright\n"
              "/etc/xdg/autostart/org.gnome.Mines-daemon.desktop\n/usr/lib/systemd/user/mines-helper.service\n"
              "/usr/lib/systemd/user/sub/ignored.service\n");
  write_file (root, "usr/share/applications/org.gnome.Mines.desktop",
              "[Desktop Entry]\nType=Application\nName=Mines\nName[de]=Minen\nExec=gnome-mines %U\n"
              "DBusActivatable=true\nIcon=org.gnome.Mines\nActions=new;\n\n"
              "[Desktop Action new]\nName=New game\nExec=gnome-mines --new\n");
  write_file (root, "usr/share/dbus-1/services/org.gnome.Mines.service",
              "[D-BUS Service]\nName=org.gnome.Mines\nExec=/usr/games/gnome-mines --gapplication-service\n"
              "SystemdService=mines-helper.service\n");
  write_file (root, "etc/xdg/autostart/org.gnome.Mines-daemon.desktop",
              "[Desktop Entry]\nType=Application\nName=Mines daemon\nExec=gnome-mines --daemon\n");
  write_file (root, "usr/lib/systemd/user/mines-helper.service", "[Service]\nExecStart=/bin/true\n");
  write_file (root, "var/lib/dpkg/info/firefox-esr.list",
              "/usr/share/applications/firefox-esr.desktop\n/usr/lib/firefox-esr/firefox-esr\n");
  write_file (root, "usr/share/applications/firefox-esr.desktop",
              "[Desktop Entry]\nType=Application\nName=Firefox ESR\nExec=/usr/lib/firefox-esr/firefox-esr %u\n"
              "MimeType=text/html;\n");
  write_file (root, "var/lib/dpkg/info/libfoo1:arm64.list", "/usr/lib/aarch64-linux-gnu/libfoo.so.1\n");
}

static void
tree_teardown (Tree *t, gconstpointer data)
{
  g_autofree char *cmd = g_strdup_printf ("rm -rf '%s'", t->tmp);
  g_assert_cmpint (system (cmd), ==, 0);
  vs_dirs_free (t->dirs);
  g_free (t->tmp);
}

static VsPackage *
scan (Tree *t, const char *name)
{
  g_autoptr (GHashTable) installed = vs_dpkg_installed (t->dirs, NULL);
  g_assert_nonnull (installed);
  return vs_package_scan (t->dirs, g_hash_table_lookup (installed, name), NULL);
}

static char *
home_path (Tree *t, const char *rel)
{
  return g_build_filename (t->tmp, "home", rel, NULL);
}

static void
test_dpkg (Tree *t, gconstpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GHashTable) installed = vs_dpkg_installed (t->dirs, &error);
  g_assert_no_error (error);
  g_assert_true (g_hash_table_contains (installed, "gnome-mines"));
  g_assert_true (g_hash_table_contains (installed, "libfoo1"));
  g_assert_false (g_hash_table_contains (installed, "gone-app"));
  VsDpkgPackage *mines = g_hash_table_lookup (installed, "gnome-mines");
  g_assert_cmpstr (mines->version, ==, "1:48.1-1");
  g_assert_cmpstr (mines->arch, ==, "arm64");
  g_auto (GStrv) files = vs_dpkg_files (t->dirs, g_hash_table_lookup (installed, "libfoo1"));
  g_assert_cmpstr (files[0], ==, "/usr/lib/aarch64-linux-gnu/libfoo.so.1");

  g_autoptr (VsPackage) lib = scan (t, "libfoo1");
  g_assert_null (lib);
  g_autoptr (GError) missing = NULL;
  g_assert_null (vs_package_scan (t->dirs, NULL, &missing));
  g_assert_nonnull (missing);

  g_autoptr (VsPackage) p = scan (t, "gnome-mines");
  g_assert_nonnull (p);
  g_assert_cmpuint (p->apps->len, ==, 1);
  VsApp *app = p->apps->pdata[0];
  g_assert_cmpstr (app->app_id, ==, "org.gnome.Mines");
  g_assert_false (app->renamed);
  g_assert_cmpuint (p->services->len, ==, 1);
  g_assert_cmpstr (p->bus_names->pdata[0], ==, "org.gnome.Mines");
  g_assert_cmpuint (p->autostart->len, ==, 1);
  g_assert_cmpuint (p->units->len, ==, 1);
  g_assert_cmpstr (p->units->pdata[0], ==, "mines-helper.service");
}

static void
test_dpkg_states (Tree *t, gconstpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GHashTable) states = vs_dpkg_states (t->dirs, &error);
  g_assert_no_error (error);
  g_assert_cmpint (vs_dpkg_state (states, "gnome-mines"), ==, VS_DPKG_INSTALLED);
  /* only its configuration files left, purged, or never there: gone */
  g_assert_cmpint (vs_dpkg_state (states, "gone-app"), ==, VS_DPKG_GONE);
  g_assert_cmpint (vs_dpkg_state (states, "purged-app"), ==, VS_DPKG_GONE);
  g_assert_cmpint (vs_dpkg_state (states, "never-there"), ==, VS_DPKG_GONE);
  /* dpkg in the middle of it (an update unpacks, a removal takes the files away first): neither */
  g_assert_cmpint (vs_dpkg_state (states, "unpacking-app"), ==, VS_DPKG_CHANGING);
  g_assert_cmpint (vs_dpkg_state (states, "removing-app"), ==, VS_DPKG_CHANGING);
  g_assert_cmpint (vs_dpkg_state (states, "unpacked-app"), ==, VS_DPKG_CHANGING);
  g_assert_cmpint (vs_dpkg_state (states, "triggered-app"), ==, VS_DPKG_CHANGING);
  /* one architecture installed is installed */
  g_assert_cmpint (vs_dpkg_state (states, "libbar1"), ==, VS_DPKG_INSTALLED);
  g_assert_cmpint (vs_dpkg_state (NULL, "gnome-mines"), ==, VS_DPKG_GONE);
}

/* the paragraphs of dpkg's status: a blank line may hold white space, several may follow each other, the last
 * paragraph may have no newline; and a big status is read in one pass, not in time growing with the square of its
 * size (a phone's 1500 packages, 1.5 MB, took the regex ~2.5 s at each session start) */
static void
test_dpkg_paragraphs (Tree *t, gconstpointer data)
{
  g_autofree char *root = g_strdup (t->dirs->sysroot);
  write_file (root, "var/lib/dpkg/status",
              "\n\nPackage: first\nStatus: install ok installed\nVersion: 1\nDescription: x\n more\n .\n"
              " \t \n"
              "Package: second\nStatus: install ok installed\nVersion: 2\n\n\n\n"
              "Package: gone\nStatus: deinstall ok config-files\nVersion: 3\n  \n"
              "Package: last\nStatus: install ok installed\nVersion: 4");
  g_autoptr (GHashTable) installed = vs_dpkg_installed (t->dirs, NULL);
  g_autoptr (GHashTable) states = vs_dpkg_states (t->dirs, NULL);
  g_assert_nonnull (installed);
  g_assert_cmpuint (g_hash_table_size (installed), ==, 3);
  g_assert_cmpstr (((VsDpkgPackage *) g_hash_table_lookup (installed, "first"))->version, ==, "1");
  g_assert_cmpstr (((VsDpkgPackage *) g_hash_table_lookup (installed, "second"))->version, ==, "2");
  g_assert_cmpstr (((VsDpkgPackage *) g_hash_table_lookup (installed, "last"))->version, ==, "4");
  g_assert_cmpint (vs_dpkg_state (states, "gone"), ==, VS_DPKG_GONE);
  g_assert_cmpint (vs_dpkg_state (states, "last"), ==, VS_DPKG_INSTALLED);

  g_autoptr (GString) big = g_string_new (NULL);
  for (guint i = 0; i < 6000; i++) {
    g_string_append_printf (big, "Package: pkg%u\nStatus: install ok installed\nVersion: %u\nArchitecture: arm64\n"
                                 "Description: a package\n", i, i);
    for (guint j = 0; j < 12; j++)
      g_string_append (big, " a line of its long description, as dpkg keeps them in its status file for each\n");
    g_string_append_c (big, '\n');
  }
  write_file (root, "var/lib/dpkg/status", big->str);
  gint64 t0 = g_get_monotonic_time ();
  g_autoptr (GHashTable) many = vs_dpkg_installed (t->dirs, NULL);
  g_autoptr (GHashTable) many_states = vs_dpkg_states (t->dirs, NULL);
  gint64 us = g_get_monotonic_time () - t0;
  g_assert_cmpuint (g_hash_table_size (many), ==, 6000);
  g_assert_cmpint (vs_dpkg_state (many_states, "pkg5999"), ==, VS_DPKG_INSTALLED);
  /* 6.5 MB: one pass takes a fraction of a second, also emulated; the regex took half a minute on a desktop */
  g_assert_cmpint (us, <, 10 * G_USEC_PER_SEC);
}

static void
test_requests (Tree *t, gconstpointer data)
{
  g_autofree char *root = g_strdup (t->dirs->sysroot);
  VsApp app = { 0 };
  /* no key: it may be given any of them but those only an app made for VibeOS uses */
  app.source = g_build_filename (root, "usr/share/applications/org.gnome.Mines.desktop", NULL);
  g_assert_cmpuint (vs_app_requests (&app), ==, VS_REQUESTS_ALL);
  g_assert_true (vs_app_requests (&app) & (1u << VS_PERM_CONTACTS));
  for (VsPerm p = VS_PERM_WIFI; p <= VS_PERM_USB; p++)
    g_assert_false (vs_app_requests (&app) & (1u << p));
  g_assert_false (vs_app_declares (&app));
  g_assert_null (vs_app_usb_ids (&app));
  g_free (app.source);
  /* Wi-Fi's status, and USB without a device declared: no USB */
  write_file (root, "usr/share/applications/meter.desktop",
              "[Desktop Entry]\nType=Application\nName=Meter\nExec=meter\n" VS_REQUESTS_KEY "=wifi;usb;\n");
  app.source = g_build_filename (root, "usr/share/applications/meter.desktop", NULL);
  g_assert_cmpuint (vs_app_requests (&app), ==, 1u << VS_PERM_WIFI);
  g_assert_null (vs_app_usb_ids (&app));
  g_free (app.source);
  /* USB with its devices, the valid ones, in lower case */
  write_file (root, "usr/share/applications/flasher.desktop",
              "[Desktop Entry]\nType=Application\nName=Flasher\nExec=flasher\n" VS_REQUESTS_KEY "=usb;\n"
              VS_USB_KEY "=1D50:6089;teleport;0483:*;\n");
  app.source = g_build_filename (root, "usr/share/applications/flasher.desktop", NULL);
  g_assert_cmpuint (vs_app_requests (&app), ==, 1u << VS_PERM_USB);
  g_auto (GStrv) ids = vs_app_usb_ids (&app);
  g_assert_cmpuint (g_strv_length (ids), ==, 2);
  g_assert_cmpstr (ids[0], ==, "1d50:6089");
  g_assert_cmpstr (ids[1], ==, "0483:*");
  g_free (app.source);
  write_file (root, "usr/share/applications/game.desktop",
              "[Desktop Entry]\nType=Application\nName=Game\nExec=game\n"
              VS_REQUESTS_KEY "=network; camera ;teleport;\n");
  app.source = g_build_filename (root, "usr/share/applications/game.desktop", NULL);
  g_assert_cmpuint (vs_app_requests (&app), ==, (1u << VS_PERM_NETWORK) | (1u << VS_PERM_CAMERA));
  g_assert_true (vs_app_declares (&app));
  g_free (app.source);
  /* the key, and nothing in it: it asks for nothing */
  write_file (root, "usr/share/applications/quiet.desktop",
              "[Desktop Entry]\nType=Application\nName=Quiet\nExec=quiet\n" VS_REQUESTS_KEY "=\n");
  app.source = g_build_filename (root, "usr/share/applications/quiet.desktop", NULL);
  g_assert_cmpuint (vs_app_requests (&app), ==, 0);
  g_free (app.source);
  /* a file that is not there: no limits it could name */
  app.source = g_build_filename (root, "nothing.desktop", NULL);
  g_assert_cmpuint (vs_app_requests (&app), ==, VS_REQUESTS_ALL);
  g_free (app.source);
}

static void
test_data_remove (Tree *t, gconstpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *home = vs_app_data_dir (t->dirs, "gnome-mines");
  g_autofree char *other = vs_app_data_dir (t->dirs, "firefox-esr");
  g_autofree char *outside = g_build_filename (t->tmp, "outside", NULL);
  write_file (home, ".local/share/gnome-mines/scores", "1");
  write_file (home, ".config/gnome-mines/settings.ini", "x");
  write_file (other, "keep", "1");
  write_file (outside, "precious", "1");
  /* links out of it are taken away, never followed */
  g_autofree char *to_file = g_build_filename (outside, "precious", NULL);
  g_autofree char *link1 = g_build_filename (home, "file-link", NULL);
  g_autofree char *link2 = g_build_filename (home, ".local/dir-link", NULL);
  g_assert_cmpint (symlink (to_file, link1), ==, 0);
  g_assert_cmpint (symlink (outside, link2), ==, 0);

  g_assert_true (vs_app_data_remove (t->dirs, "gnome-mines", &error));
  g_assert_no_error (error);
  g_assert_false (g_file_test (home, G_FILE_TEST_EXISTS));
  g_assert_true (g_file_test (to_file, G_FILE_TEST_IS_REGULAR));
  g_autofree char *kept = g_build_filename (other, "keep", NULL);
  g_assert_true (g_file_test (kept, G_FILE_TEST_IS_REGULAR));
  /* nothing there: done */
  g_assert_true (vs_app_data_remove (t->dirs, "gnome-mines", &error));

  /* only a name in data/ */
  const char *bad[] = { "", ".", "..", "../packages", "a/b", NULL };
  for (guint i = 0; bad[i]; i++) {
    g_autoptr (GError) e = NULL;
    g_assert_false (vs_app_data_remove (t->dirs, bad[i], &e));
    g_assert_error (e, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT);
  }
  g_assert_false (vs_app_data_remove (t->dirs, NULL, NULL));
  g_assert_true (g_file_test (kept, G_FILE_TEST_IS_REGULAR));

  /* data/ itself a link: not followed */
  g_autofree char *data_dir = g_path_get_dirname (other);
  g_autofree char *moved = g_build_filename (t->tmp, "moved-data", NULL);
  g_assert_cmpint (g_rename (data_dir, moved), ==, 0);
  g_assert_cmpint (symlink (moved, data_dir), ==, 0);
  g_autoptr (GError) linked = NULL;
  g_assert_false (vs_app_data_remove (t->dirs, "firefox-esr", &linked));
  g_assert_nonnull (linked);
  g_autofree char *moved_keep = g_build_filename (moved, "firefox-esr", "keep", NULL);
  g_assert_true (g_file_test (moved_keep, G_FILE_TEST_IS_REGULAR));
}

static void
test_cache_clear (Tree *t, gconstpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *home = vs_app_data_dir (t->dirs, "gnome-mines");
  g_autofree char *outside = g_build_filename (t->tmp, "outside", NULL);
  write_file (home, ".cache/gnome-mines/thumbs/1.png", "1");
  write_file (home, ".config/gnome-mines/settings.ini", "x");
  write_file (outside, "precious", "1");
  g_autofree char *to_file = g_build_filename (outside, "precious", NULL);
  g_autofree char *link = g_build_filename (home, ".cache/out", NULL);
  g_assert_cmpint (symlink (outside, link), ==, 0);

  /* the cache goes, the rest of the home stays, and nothing a link points at */
  g_assert_true (vs_app_cache_clear (t->dirs, "gnome-mines", &error));
  g_assert_no_error (error);
  g_autofree char *cache = g_build_filename (home, ".cache", NULL);
  g_autofree char *settings = g_build_filename (home, ".config/gnome-mines/settings.ini", NULL);
  g_assert_false (g_file_test (cache, G_FILE_TEST_EXISTS));
  g_assert_true (g_file_test (settings, G_FILE_TEST_IS_REGULAR));
  g_assert_true (g_file_test (to_file, G_FILE_TEST_IS_REGULAR));
  /* no cache, or no home: nothing to do */
  g_assert_true (vs_app_cache_clear (t->dirs, "gnome-mines", &error));
  g_assert_true (vs_app_cache_clear (t->dirs, "firefox-esr", &error));
  g_assert_no_error (error);

  /* .cache a link out of the home: the link goes, not what it points at */
  g_assert_cmpint (symlink (outside, cache), ==, 0);
  g_assert_true (vs_app_cache_clear (t->dirs, "gnome-mines", &error));
  g_assert_no_error (error);
  g_assert_false (g_file_test (cache, G_FILE_TEST_EXISTS));
  g_assert_true (g_file_test (to_file, G_FILE_TEST_IS_REGULAR));

  /* the home itself a link: refused */
  g_autofree char *moved = g_build_filename (t->tmp, "moved-home", NULL);
  write_file (outside, ".cache/keep", "1");
  g_assert_cmpint (g_rename (home, moved), ==, 0);
  g_assert_cmpint (symlink (outside, home), ==, 0);
  g_autoptr (GError) linked = NULL;
  g_assert_false (vs_app_cache_clear (t->dirs, "gnome-mines", &linked));
  g_assert_nonnull (linked);
  g_autofree char *kept = g_build_filename (outside, ".cache/keep", NULL);
  g_assert_true (g_file_test (kept, G_FILE_TEST_IS_REGULAR));

  const char *bad[] = { "", ".", "..", "a/b", NULL };
  for (guint i = 0; bad[i]; i++) {
    g_autoptr (GError) e = NULL;
    g_assert_false (vs_app_cache_clear (t->dirs, bad[i], &e));
    g_assert_error (e, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT);
  }
}

static void
test_registry_write (Tree *t, gconstpointer data)
{
  g_autoptr (GError) error = NULL;
  /* a file of the user's own where the app's goes */
  g_autofree char *apps = home_path (t, ".local/share/applications");
  g_mkdir_with_parents (apps, 0755);
  g_autofree char *desktop = g_build_filename (apps, "org.gnome.Mines.desktop", NULL);
  g_assert_true (g_file_set_contents (desktop, "[Desktop Entry]\nType=Application\nName=My mines\nExec=mine\n", -1, NULL));

  g_autoptr (VsPackage) p = scan (t, "gnome-mines");
  p->origin = g_strdup ("store");
  VsChanges changes = { 0 };
  g_assert_true (vs_registry_write (t->dirs, p, FALSE, &changes, &error));
  g_assert_no_error (error);
  g_assert_true (changes.apps && changes.services && changes.units);

  /* the desktop file: through the sandbox, files forwarded, not D-Bus activated, translations kept */
  g_autoptr (GKeyFile) k = g_key_file_new ();
  g_assert_true (g_key_file_load_from_file (k, desktop, G_KEY_FILE_KEEP_TRANSLATIONS, NULL));
  g_autofree char *exec = g_key_file_get_string (k, "Desktop Entry", "Exec", NULL);
  g_assert_cmpstr (exec, ==, "/usr/bin/vibeos-sandbox run --file-forwarding org.gnome.Mines -- gnome-mines @@u %U @@");
  g_autofree char *action = g_key_file_get_string (k, "Desktop Action new", "Exec", NULL);
  g_assert_cmpstr (action, ==, "/usr/bin/vibeos-sandbox run --file-forwarding org.gnome.Mines -- gnome-mines --new");
  g_assert_false (g_key_file_has_key (k, "Desktop Entry", "DBusActivatable", NULL));
  g_autofree char *mark = g_key_file_get_string (k, "Desktop Entry", VS_MARK_KEY, NULL);
  g_assert_cmpstr (mark, ==, "org.gnome.Mines");
  g_autofree char *source = g_key_file_get_string (k, "Desktop Entry", VS_SOURCE_KEY, NULL);
  g_assert_true (g_str_has_suffix (source, "/usr/share/applications/org.gnome.Mines.desktop"));
  g_autofree char *de = g_key_file_get_locale_string (k, "Desktop Entry", "Name", "de", NULL);
  g_assert_cmpstr (de, ==, "Minen");
  /* the user's own kept */
  g_autofree char *saved = g_strconcat (desktop, ".vibeos-sandbox-saved", NULL);
  g_autofree char *saved_text = read_file (saved);
  g_assert_nonnull (strstr (saved_text, "My mines"));

  /* the D-Bus service: through the sandbox, not systemd's */
  g_autofree char *service = home_path (t, ".local/share/dbus-1/services/org.gnome.Mines.service");
  g_autoptr (GKeyFile) s = g_key_file_new ();
  g_assert_true (g_key_file_load_from_file (s, service, G_KEY_FILE_NONE, NULL));
  g_autofree char *sexec = g_key_file_get_string (s, "D-BUS Service", "Exec", NULL);
  g_assert_cmpstr (sexec, ==, "/usr/bin/vibeos-sandbox run org.gnome.Mines -- /usr/games/gnome-mines --gapplication-service");
  g_assert_false (g_key_file_has_key (s, "D-BUS Service", "SystemdService", NULL));
  g_autofree char *sname = g_key_file_get_string (s, "D-BUS Service", "Name", NULL);
  g_assert_cmpstr (sname, ==, "org.gnome.Mines");

  /* the autostart entry: hidden */
  g_autofree char *autostart = home_path (t, ".config/autostart/org.gnome.Mines-daemon.desktop");
  g_autoptr (GKeyFile) as = g_key_file_new ();
  g_assert_true (g_key_file_load_from_file (as, autostart, G_KEY_FILE_NONE, NULL));
  g_assert_true (g_key_file_get_boolean (as, "Desktop Entry", "Hidden", NULL));

  /* the user unit: masked */
  g_autofree char *unit = home_path (t, ".config/systemd/user/mines-helper.service");
  g_autofree char *target = g_file_read_link (unit, NULL);
  g_assert_cmpstr (target, ==, "/dev/null");

  /* written again: nothing changes */
  VsChanges again = { 0 };
  g_assert_true (vs_registry_write (t->dirs, p, FALSE, &again, &error));
  g_assert_false (again.apps || again.services || again.units);

  /* allowed in the background: the autostart entry runs, sandboxed */
  g_assert_true (vs_registry_write (t->dirs, p, TRUE, &again, &error));
  g_autoptr (GKeyFile) as2 = g_key_file_new ();
  g_assert_true (g_key_file_load_from_file (as2, autostart, G_KEY_FILE_NONE, NULL));
  g_assert_false (g_key_file_get_boolean (as2, "Desktop Entry", "Hidden", NULL));
  g_autofree char *aexec = g_key_file_get_string (as2, "Desktop Entry", "Exec", NULL);
  g_assert_cmpstr (aexec, ==, "/usr/bin/vibeos-sandbox run org.gnome.Mines -- gnome-mines --daemon");

  /* the record */
  g_autoptr (VsPackage) loaded = vs_registry_load (t->dirs, "gnome-mines");
  g_assert_nonnull (loaded);
  g_assert_cmpstr (loaded->origin, ==, "store");
  g_assert_cmpstr (loaded->version, ==, "1:48.1-1");
  g_assert_cmpuint (loaded->apps->len, ==, 1);
  g_assert_cmpstr (((VsApp *) loaded->apps->pdata[0])->app_id, ==, "org.gnome.Mines");
  g_assert_cmpuint (loaded->written->len, ==, 3);
  g_assert_cmpuint (loaded->masked->len, ==, 1);
  g_autoptr (VsPackage) found = vs_registry_find_app (t->dirs, "org.gnome.Mines");
  g_assert_nonnull (found);
  g_assert_cmpstr (found->name, ==, "gnome-mines");
  g_assert_null (vs_registry_find_app (t->dirs, "org.gnome.Chess"));
  g_autoptr (GPtrArray) names = vs_registry_list (t->dirs);
  g_assert_cmpuint (names->len, ==, 1);

  /* removed: everything goes, the user's own file comes back, the app's data stays */
  g_autofree char *data_dir = vs_app_data_dir (t->dirs, "gnome-mines");
  g_mkdir_with_parents (data_dir, 0700);
  VsChanges removed = { 0 };
  g_assert_true (vs_registry_remove (t->dirs, "gnome-mines", &removed, &error));
  g_assert_true (removed.apps && removed.services && removed.units);
  g_autofree char *back = read_file (desktop);
  g_assert_nonnull (strstr (back, "My mines"));
  g_assert_false (g_file_test (saved, G_FILE_TEST_EXISTS));
  g_assert_false (g_file_test (service, G_FILE_TEST_EXISTS));
  g_assert_false (g_file_test (autostart, G_FILE_TEST_EXISTS));
  g_assert_false (g_file_test (unit, G_FILE_TEST_IS_SYMLINK));
  g_assert_true (g_file_test (data_dir, G_FILE_TEST_IS_DIR));
  g_assert_null (vs_registry_load (t->dirs, "gnome-mines"));
  g_assert_false (vs_registry_remove (t->dirs, "gnome-mines", NULL, NULL));
}

static void
test_registry_renamed (Tree *t, gconstpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (VsPackage) p = scan (t, "firefox-esr");
  g_assert_nonnull (p);
  VsApp *app = p->apps->pdata[0];
  g_assert_cmpstr (app->app_id, ==, "vibeos.app.firefox-esr");
  g_assert_true (app->renamed);
  g_assert_true (vs_registry_write (t->dirs, p, FALSE, NULL, &error));
  g_assert_no_error (error);

  /* shows under the new id; its own still opens it, sandboxed, unseen */
  g_autofree char *shown = home_path (t, ".local/share/applications/vibeos.app.firefox-esr.desktop");
  g_autofree char *hidden = home_path (t, ".local/share/applications/firefox-esr.desktop");
  g_autoptr (GKeyFile) k = g_key_file_new ();
  g_assert_true (g_key_file_load_from_file (k, shown, G_KEY_FILE_NONE, NULL));
  g_autofree char *exec = g_key_file_get_string (k, "Desktop Entry", "Exec", NULL);
  g_assert_cmpstr (exec, ==, "/usr/bin/vibeos-sandbox run --file-forwarding vibeos.app.firefox-esr -- "
                             "/usr/lib/firefox-esr/firefox-esr @@u %u @@");
  g_assert_false (g_key_file_get_boolean (k, "Desktop Entry", "NoDisplay", NULL));
  g_assert_false (g_key_file_has_key (k, "Desktop Entry", "MimeType", NULL));
  g_autoptr (GKeyFile) h = g_key_file_new ();
  g_assert_true (g_key_file_load_from_file (h, hidden, G_KEY_FILE_NONE, NULL));
  g_assert_false (g_key_file_get_boolean (h, "Desktop Entry", "Hidden", NULL));
  g_assert_true (g_key_file_get_boolean (h, "Desktop Entry", "NoDisplay", NULL));
  g_autofree char *hexec = g_key_file_get_string (h, "Desktop Entry", "Exec", NULL);
  g_assert_cmpstr (hexec, ==, exec);
  g_assert_true (g_key_file_has_key (h, "Desktop Entry", "MimeType", NULL));

  g_assert_true (vs_registry_remove (t->dirs, "firefox-esr", NULL, &error));
  g_assert_false (g_file_test (shown, G_FILE_TEST_EXISTS));
  g_assert_false (g_file_test (hidden, G_FILE_TEST_EXISTS));
}

static void
test_registry_update (Tree *t, gconstpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (VsPackage) p = scan (t, "gnome-mines");
  g_assert_true (vs_registry_write (t->dirs, p, FALSE, NULL, &error));
  /* the new version has no D-Bus service and no user unit any more */
  g_autofree char *root = g_strdup (t->dirs->sysroot);
  write_file (root, "var/lib/dpkg/info/gnome-mines.list", "/usr/share/applications/org.gnome.Mines.desktop\n");
  g_autoptr (VsPackage) q = scan (t, "gnome-mines");
  VsChanges changes = { 0 };
  g_assert_true (vs_registry_write (t->dirs, q, FALSE, &changes, &error));
  g_assert_true (changes.services && changes.units);
  g_autofree char *service = home_path (t, ".local/share/dbus-1/services/org.gnome.Mines.service");
  g_autofree char *unit = home_path (t, ".config/systemd/user/mines-helper.service");
  g_assert_false (g_file_test (service, G_FILE_TEST_EXISTS));
  g_assert_false (g_file_test (unit, G_FILE_TEST_IS_SYMLINK));
  g_autoptr (VsPackage) loaded = vs_registry_load (t->dirs, "gnome-mines");
  g_assert_cmpuint (loaded->written->len, ==, 1);
  /* the origin stays */
  g_assert_cmpstr (loaded->origin, ==, "store");
}

static void
exec_sql (sqlite3 *db, const char *sql)
{
  char *err = NULL;
  if (sqlite3_exec (db, sql, NULL, NULL, &err) != SQLITE_OK)
    g_error ("%s: %s", sql, err);
}

/* LibreOffice Writer installed in the tree, in VERSION (and its GTK 3 plugin with `plugin`), and rules for it in
 * VIBEOS_SANDBOX_COMPANIONS: the shipped rules' path, to be put back with rules_done */
static const char lo_rules[] =
  "[LibreOffice]\nMatch=libreoffice-core\nInstall=libreoffice-gtk3\n"
  "Environment=SAL_USE_VCLPLUGIN=gtk3;GDK_BACKEND=wayland\n";

static void
write_lo (Tree *t, const char *version, gboolean plugin)
{
  g_autofree char *root = g_strdup (t->dirs->sysroot);
  g_autofree char *status = g_strdup_printf ("%s\n"
                                             "Package: libreoffice-writer\nStatus: install ok installed\n"
                                             "Version: %s\nArchitecture: arm64\nPre-Depends: dpkg (>= 1.15)\n"
                                             "Depends: libreoffice-core (= %s), libc6 (>= 2.38) | libc6.1\n"
                                             "Description: x\n%s", status_text, version, version,
                                             plugin ? "\nPackage: libreoffice-gtk3\nStatus: install ok installed\n"
                                                      "Version: 4:26.8.0-1\nArchitecture: arm64\n" : "");
  write_file (root, "var/lib/dpkg/status", status);
  write_file (root, "var/lib/dpkg/info/libreoffice-writer.list", "/usr/share/applications/writer.desktop\n");
  write_file (root, "usr/share/applications/writer.desktop",
              "[Desktop Entry]\nType=Application\nName=Writer\nExec=/usr/bin/libreoffice --writer %U\n");
}

static char *
use_rules (Tree *t)
{
  char *shipped = g_strdup (g_getenv ("VIBEOS_SANDBOX_COMPANIONS"));
  g_autofree char *rules_path = g_build_filename (t->tmp, "companions.conf", NULL);
  g_assert_true (g_file_set_contents (rules_path, lo_rules, -1, NULL));
  g_setenv ("VIBEOS_SANDBOX_COMPANIONS", rules_path, TRUE);
  return shipped;
}

static void
rules_done (char *shipped)
{
  if (shipped)
    g_setenv ("VIBEOS_SANDBOX_COMPANIONS", shipped, TRUE);
  else
    g_unsetenv ("VIBEOS_SANDBOX_COMPANIONS");
  g_free (shipped);
}

/* an app's record keeps what its toolkit needs here; vibeos-sandbox sync finds what is missing, asked for once a
 * version */
static void
test_registry_companions (Tree *t, gconstpointer data)
{
  char *shipped = use_rules (t);
  write_lo (t, "4:26.8.0-1", FALSE);

  g_autoptr (GHashTable) installed = vs_dpkg_installed (t->dirs, NULL);
  const VsDpkgPackage *d = g_hash_table_lookup (installed, "libreoffice-writer");
  g_assert_nonnull (d);
  const char *const depends[] = { "dpkg", "libreoffice-core", "libc6", "libc6.1", NULL };
  g_assert_cmpstrv (d->depends, depends);

  /* the record: its environment */
  g_autoptr (VsPackage) p = vs_package_scan (t->dirs, d, NULL);
  g_assert_nonnull (p);
  g_assert_true (has_item (p->env, "SAL_USE_VCLPLUGIN=gtk3"));
  VsChanges changes = { 0 };
  g_assert_true (vs_registry_write (t->dirs, p, FALSE, &changes, NULL));
  g_autoptr (VsPackage) loaded = vs_registry_load (t->dirs, "libreoffice-writer");
  g_assert_nonnull (loaded);
  g_assert_cmpuint (loaded->env->len, ==, 2);
  g_assert_true (has_item (loaded->env, "GDK_BACKEND=wayland"));
  /* an app without a rule: none */
  g_autoptr (VsPackage) mines = scan (t, "gnome-mines");
  g_assert_cmpuint (mines->env->len, ==, 0);

  /* what sync asks App Installer for */
  g_autoptr (GKeyFile) rules = vs_companions_load (t->dirs);
  g_autoptr (GPtrArray) missing = vs_companions_missing (t->dirs, rules, installed);
  g_assert_cmpuint (missing->len, ==, 1);
  VsMissing *m = missing->pdata[0];
  g_assert_cmpstr (m->companion, ==, "libreoffice-gtk3");
  g_assert_cmpstr (m->package, ==, "libreoffice-writer");
  g_assert_cmpstr (m->version, ==, "4:26.8.0-1");
  g_assert_false (vs_companion_asked (t->dirs, m));
  vs_companion_mark (t->dirs, m);
  g_assert_true (vs_companion_asked (t->dirs, m));
  /* the app updated: asked again */
  VsMissing updated = { .companion = m->companion, .package = m->package, .version = "4:26.8.1-1" };
  g_assert_false (vs_companion_asked (t->dirs, &updated));

  /* once it is installed: nothing missing */
  write_lo (t, "4:26.8.0-1", TRUE);
  g_autoptr (GHashTable) installed2 = vs_dpkg_installed (t->dirs, NULL);
  g_autoptr (GPtrArray) missing2 = vs_companions_missing (t->dirs, rules, installed2);
  g_assert_cmpuint (missing2->len, ==, 0);
  /* not registered (not sandboxed by VibeOS): not asked for */
  g_autofree char *record = g_build_filename (t->dirs->data_home, "vibeos-sandbox", "packages", "libreoffice-writer", NULL);
  g_assert_cmpint (g_unlink (record), ==, 0);
  g_autoptr (GPtrArray) missing3 = vs_companions_missing (t->dirs, rules, installed);
  g_assert_cmpuint (missing3->len, ==, 0);
  rules_done (shipped);
}

/* a stand-in App Installer on a test bus, in a thread of its own (vs_companions_ask's call waits for the answer) */
typedef struct {
  char         *address;
  GMainContext *context;
  GMainLoop    *loop;
  GMutex        lock;
  GCond         cond;
  gboolean      up;
  GPtrArray    *asked;      /* char *: what InstallPackage was asked for */
} FakeInstaller;

static const char installer_xml[] =
  "<node><interface name='vibeos.Installer1'><method name='InstallPackage'>"
  "<arg name='name' type='s' direction='in'/><arg name='options' type='a{sv}' direction='in'/>"
  "<arg name='id' type='u' direction='out'/></method></interface></node>";

static void
fake_install (GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *method,
              GVariant *params, GDBusMethodInvocation *invocation, gpointer data)
{
  FakeInstaller *f = data;
  const char *name;
  g_variant_get (params, "(&s@a{sv})", &name, NULL);
  g_mutex_lock (&f->lock);
  g_ptr_array_add (f->asked, g_strdup (name));
  guint id = f->asked->len;
  g_mutex_unlock (&f->lock);
  g_dbus_method_invocation_return_value (invocation, g_variant_new ("(u)", id));
}

static gpointer
fake_installer (gpointer data)
{
  static const GDBusInterfaceVTable vtable = { fake_install, NULL, NULL, { 0 } };
  FakeInstaller *f = data;
  g_main_context_push_thread_default (f->context);
  g_autoptr (GDBusConnection) c = g_dbus_connection_new_for_address_sync (
      f->address, G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION, NULL,
      NULL, NULL);
  g_assert_nonnull (c);
  g_autoptr (GDBusNodeInfo) info = g_dbus_node_info_new_for_xml (installer_xml, NULL);
  g_assert_cmpuint (g_dbus_connection_register_object (c, "/vibeos/Installer", info->interfaces[0], &vtable, f, NULL,
                                                       NULL), >, 0);
  g_autoptr (GVariant) r = g_dbus_connection_call_sync (c, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                                        "org.freedesktop.DBus", "RequestName",
                                                        g_variant_new ("(su)", "vibeos.Installer", 4),
                                                        G_VARIANT_TYPE ("(u)"), G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL);
  g_assert_nonnull (r);
  g_mutex_lock (&f->lock);
  f->up = TRUE;
  g_cond_signal (&f->cond);
  g_mutex_unlock (&f->lock);
  g_main_loop_run (f->loop);
  g_main_context_pop_thread_default (f->context);
  return NULL;
}

static gboolean
quit_loop (gpointer loop)
{
  g_main_loop_quit (loop);
  return G_SOURCE_REMOVE;
}

/* after apt (sync --wait): App Installer asked for what a sandboxed app is missing, once a version of the app, and
 * again when it was not reached */
static void
test_companions_ask (Tree *t, gconstpointer data)
{
  g_autofree char *daemon = g_find_program_in_path ("dbus-daemon");
  if (!daemon) {
    g_test_skip ("no dbus-daemon");
    return;
  }
  char *shipped = use_rules (t);
  write_lo (t, "4:26.8.0-1", FALSE);
  g_autoptr (GHashTable) installed = vs_dpkg_installed (t->dirs, NULL);
  g_autoptr (VsPackage) p = vs_package_scan (t->dirs, g_hash_table_lookup (installed, "libreoffice-writer"), NULL);
  VsChanges changes = { 0 };
  g_assert_true (vs_registry_write (t->dirs, p, FALSE, &changes, NULL));

  g_autoptr (GTestDBus) bus = g_test_dbus_new (G_TEST_DBUS_NONE);
  g_test_dbus_up (bus);
  FakeInstaller f = { 0 };
  f.address = g_strdup (g_test_dbus_get_bus_address (bus));
  f.asked = g_ptr_array_new_with_free_func (g_free);
  g_autoptr (GDBusConnection) c = g_dbus_connection_new_for_address_sync (
      f.address, G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION, NULL,
      NULL, NULL);
  g_assert_nonnull (c);

  /* App Installer not there: nothing marked, so asked at the next sync */
  g_assert_cmpuint (vs_companions_ask (t->dirs, c), ==, 0);
  f.context = g_main_context_new ();
  f.loop = g_main_loop_new (f.context, FALSE);
  GThread *thread = g_thread_new ("fake-installer", fake_installer, &f);
  g_mutex_lock (&f.lock);
  while (!f.up)
    g_cond_wait (&f.cond, &f.lock);
  g_mutex_unlock (&f.lock);
  g_assert_cmpuint (vs_companions_ask (t->dirs, c), ==, 1);
  g_assert_cmpuint (f.asked->len, ==, 1);
  g_assert_cmpstr (f.asked->pdata[0], ==, "libreoffice-gtk3");
  /* the next sync (another dpkg run, the user said no): not again for this version */
  g_assert_cmpuint (vs_companions_ask (t->dirs, c), ==, 0);
  /* the app updated: asked again */
  write_lo (t, "4:26.8.1-1", FALSE);
  g_assert_cmpuint (vs_companions_ask (t->dirs, c), ==, 1);
  /* installed: nothing to ask */
  write_lo (t, "4:26.8.1-1", TRUE);
  g_assert_cmpuint (vs_companions_ask (t->dirs, c), ==, 0);
  g_assert_cmpuint (f.asked->len, ==, 2);

  g_main_context_invoke (f.context, quit_loop, f.loop);
  g_thread_join (thread);
  g_main_loop_unref (f.loop);
  g_main_context_unref (f.context);
  g_ptr_array_unref (f.asked);
  g_free (f.address);
  g_object_unref (c);
  c = NULL;
  g_test_dbus_down (bus);
  rules_done (shipped);
}

static void
test_history (Tree *t, gconstpointer data)
{
  g_autofree char *dir = g_path_get_dirname (t->dirs->packagekit_db);
  g_mkdir_with_parents (dir, 0755);
  sqlite3 *db = NULL;
  g_assert_cmpint (sqlite3_open (t->dirs->packagekit_db, &db), ==, SQLITE_OK);
  exec_sql (db, "CREATE TABLE transactions (transaction_id TEXT PRIMARY KEY,timespec TEXT,duration INTEGER,"
                "succeeded INTEGER DEFAULT 0,role TEXT,data TEXT,description TEXT,uid INTEGER DEFAULT 0,cmdline TEXT)");
  /* as PackageKit's apt backend records it: every step of each package; libglib only had its triggers run */
  exec_sql (db, "INSERT INTO transactions VALUES ('/1', '2026-11-01', 1, 1, 'install-packages', "
                "'downloading\tlibfoo1;2.0;arm64;debian\tFoo\n"
                "preparing\tgnome-mines;1:48.1-1;arm64;debian\tMines\ndecompressing\tgnome-mines;1:48.1-1;arm64;debian\tMines\n"
                "installing\tgnome-mines;1:48.1-1;arm64;debian\tMines\n"
                "preparing\tlibfoo1;2.0;arm64;debian\tFoo\ndecompressing\tlibfoo1;2.0;arm64;debian\tFoo\n"
                "installing\tlibfoo1;2.0;arm64;debian\tFoo\npreparing\tgnome-mines;1:48.1-1;arm64;debian\tMines\n"
                "installing\tgnome-mines;1:48.1-1;arm64;debian\tMines\n"
                "installing\tlibglib2.0-0t64;2.90;arm64;debian\tGLib', '', 1000, "
                "'/usr/bin/vibeos-installer --gapplication-service')");
  exec_sql (db, "INSERT INTO transactions VALUES ('/2', '2026-11-02', 1, 0, 'install-packages', "
                "'preparing\tfailed-app;1;arm64;debian\tx\ninstalling\tfailed-app;1;arm64;debian\tx', '', 1000, "
                "'/usr/bin/vibeos-installer')");
  exec_sql (db, "INSERT INTO transactions VALUES ('/3', '2026-11-03', 1, 1, 'install-packages', "
                "'decompressing\tfrom-gnome-software;1;arm64;debian\tx\ninstalling\tfrom-gnome-software;1;arm64;debian\tx', "
                "'', 1000, '/usr/bin/gnome-software')");
  exec_sql (db, "INSERT INTO transactions VALUES ('/4', '2026-11-04', 1, 1, 'update-packages', "
                "'updating\tother;2;arm64;debian\tx\npreparing\tnewdep;1;arm64;debian\tx\ninstalling\tnewdep;1;arm64;debian\tx', "
                "'', 1000, '/usr/bin/vibeos-installer')");
  exec_sql (db, "INSERT INTO transactions VALUES ('/5', '2026-11-05', 1, 1, 'install-files', "
                "'preparing\tfrom-deb;1;arm64;local\tx\ninstalling\tfrom-deb;1;arm64;local\tx\n"
                "preparing\tupdated-dep;3;arm64;debian\tx\nupdating\tupdated-dep;3;arm64;debian\tx\n"
                "installing\tupdated-dep;3;arm64;debian\tx', '', 1000, '/usr/bin/vibeos-installer')");
  exec_sql (db, "INSERT INTO transactions VALUES ('/6', '2026-11-06', 1, 1, 'install-packages', NULL, '', 0, "
                "'/usr/bin/vibeos-installer')");
  sqlite3_close (db);

  g_autoptr (GError) error = NULL;
  g_auto (GStrv) names = vs_history_installed (t->dirs, "vibeos-installer", &error);
  g_assert_no_error (error);
  const char *want[] = { "gnome-mines", "libfoo1", "from-deb", NULL };
  g_assert_cmpstrv (names, want);
  g_auto (GStrv) pk = vs_history_installed (t->dirs, "gnome-software", &error);
  const char *want_pk[] = { "from-gnome-software", NULL };
  g_assert_cmpstrv (pk, want_pk);

  g_free (t->dirs->packagekit_db);
  t->dirs->packagekit_db = g_build_filename (t->tmp, "nothing.db", NULL);
  g_auto (GStrv) none = vs_history_installed (t->dirs, "vibeos-installer", &error);
  g_assert_null (none);
  g_assert_nonnull (error);
}


/* ---- the developer's sandbox ---- */

static int
index_of3 (GPtrArray *a, const char *x, const char *y, const char *z)
{
  for (guint i = 0; i + 2 < a->len; i++)
    if (!g_strcmp0 (a->pdata[i], x) && !g_strcmp0 (a->pdata[i + 1], y) && !g_strcmp0 (a->pdata[i + 2], z))
      return (int) i;
  return -1;
}

static int
index_of2 (GPtrArray *a, const char *x, const char *y)
{
  for (guint i = 0; i + 1 < a->len; i++)
    if (!g_strcmp0 (a->pdata[i], x) && !g_strcmp0 (a->pdata[i + 1], y))
      return (int) i;
  return -1;
}

static void
test_dev_args (void)
{
  const char *rw[] = { "/home/u/.cache/vibeos/devd/build/top.example.a", NULL };
  const char *ro[] = { "/home/u/.local/share/vibeos/projects/top.example.a", NULL };
  const char *root[] = { "/bin", "usr/bin", "/lib", "usr/lib", NULL };
  const char *env[] = { "LANG=C.UTF-8", "TERM=xterm", "PKG_CONFIG_PATH=/opt/x/pkgconfig", "LC_ALL=C",
                        "SSH_AUTH_SOCK=/run/user/1000/keyring/ssh", "DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus",
                        "WAYLAND_DISPLAY=wayland-0", "XDG_RUNTIME_DIR=/run/user/1000", "GNUPGHOME=/home/u/.gnupg",
                        "AWS_SECRET_ACCESS_KEY=hunter2", "HOME=/home/u", NULL };
  const char *command[] = { "meson", "compile", "-C", "/home/u/.cache/vibeos/devd/build/top.example.a", NULL };
  const int rw_fds[] = { 11, -1 };
  const int ro_fds[] = { 12, -1 };
  VsDevSandbox sb = { 0 };

  sb.home = "/home/u";
  sb.home_fd = -1;
  sb.rw = rw;
  sb.rw_fds = rw_fds;
  sb.ro = ro;
  sb.ro_fds = ro_fds;
  sb.root = root;
  sb.env = env;
  sb.command = command;
  sb.machine_id_fd = 9;
  sb.seccomp_fd = 10;
  sb.new_session = TRUE;
  sb.has_opt = TRUE;
  sb.chdir = ro[0];

  g_autoptr (GPtrArray) a = vs_dev_bwrap_args (&sb);
  g_assert_cmpstr (a->pdata[0], ==, "bwrap");
  for (const char *flag[] = { "--unshare-user", "--unshare-pid", "--unshare-ipc", "--unshare-net", "--die-with-parent",
                              "--new-session", "--clearenv", NULL }, **f = flag; *f; f++)
    g_assert_true (has (a, *f));
  g_assert_true (has3 (a, "--ro-bind", "/usr", "/usr"));
  g_assert_true (has3 (a, "--ro-bind", "/etc", "/etc"));
  g_assert_true (has3 (a, "--ro-bind", "/opt", "/opt"));
  g_assert_true (has3 (a, "--symlink", "usr/bin", "/bin"));
  g_assert_true (has3 (a, "--ro-bind-data", "9", "/etc/machine-id"));
  /* the apps' seccomp filter (no NFC sockets), before the command */
  g_assert_cmpint (index_of2 (a, "--seccomp", "10"), >, 0);
  g_assert_cmpint (index_of2 (a, "--seccomp", "10"), <, index_of (a, "--"));
  /* the directories by the descriptors opened for them, never by their paths */
  g_assert_true (has3 (a, "--bind-fd", "11", rw[0]));
  g_assert_true (has3 (a, "--ro-bind-fd", "12", ro[0]));
  g_assert_false (has3 (a, "--bind", rw[0], rw[0]));
  g_assert_false (has3 (a, "--ro-bind", ro[0], ro[0]));
  /* the empty home is a tmpfs, made before the directories that are under it are bound in */
  g_assert_cmpint (index_of2 (a, "--tmpfs", "/home/u"), >=, 0);
  g_assert_cmpint (index_of2 (a, "--tmpfs", "/home/u"), <, index_of3 (a, "--ro-bind-fd", "12", ro[0]));
  g_assert_cmpint (index_of2 (a, "--tmpfs", "/home/u"), <, index_of3 (a, "--bind-fd", "11", rw[0]));
  /* none of the host's run directory, sockets, GPU, cameras, sound, display, nor the user's own directories */
  g_assert_false (has_prefix (a, "/run"));
  g_assert_false (has_prefix (a, "/dev/dri"));
  g_assert_false (has_prefix (a, "/dev/video"));
  g_assert_false (has_prefix (a, "/dev/snd"));
  g_assert_false (has_prefix (a, "/dev/input"));
  g_assert_false (has_prefix (a, "/sys"));
  g_assert_false (has (a, "--share-net"));
  /* only the named directories are bound from under the user's home */
  for (guint i = 0; i + 2 < a->len; i++) {
    if ((!g_strcmp0 (a->pdata[i], "--bind") || !g_strcmp0 (a->pdata[i], "--ro-bind")))
      g_assert_false (g_str_has_prefix (a->pdata[i + 1], "/home/u"));
    if ((!g_strcmp0 (a->pdata[i], "--bind-fd") || !g_strcmp0 (a->pdata[i], "--ro-bind-fd")))
      g_assert_true (!g_strcmp0 (a->pdata[i + 2], rw[0]) || !g_strcmp0 (a->pdata[i + 2], ro[0]));
  }
  /* it starts in the project, and the command comes last, after "--" */
  g_assert_true (has3 (a, "--chdir", ro[0], "--"));
  g_assert_cmpstr (a->pdata[a->len - 1], ==, command[3]);
  g_assert_cmpstr (a->pdata[a->len - 4], ==, "meson");

  /* the environment: what a build needs, none of the user's secrets or sockets */
  g_autoptr (GPtrArray) e = vs_dev_env (&sb);
  g_assert_true (has (e, "LANG=C.UTF-8"));
  g_assert_true (has (e, "TERM=xterm"));
  g_assert_true (has (e, "LC_ALL=C"));
  g_assert_true (has (e, "PKG_CONFIG_PATH=/opt/x/pkgconfig"));
  g_assert_true (has (e, "HOME=/home/u"));
  g_assert_true (has (e, "USER=u"));
  g_assert_true (has (e, "PATH=/usr/local/bin:/usr/bin:/bin"));
  g_assert_true (has (e, "TMPDIR=/tmp"));
  g_assert_false (has_prefix (e, "SSH_AUTH_SOCK"));
  g_assert_false (has_prefix (e, "DBUS_"));
  g_assert_false (has_prefix (e, "WAYLAND"));
  g_assert_false (has_prefix (e, "XDG_RUNTIME_DIR"));
  g_assert_false (has_prefix (e, "GNUPGHOME"));
  g_assert_false (has_prefix (e, "AWS_"));
  g_assert_cmpint (g_ptr_array_get_count_of (e, "HOME=/home/u"), ==, 1);

  /* the network: loopback only by default; with it, the resolver too */
  sb.network = TRUE;
  sb.resolv_conf = "/run/systemd/resolve/stub-resolv.conf";
  g_autoptr (GPtrArray) n = vs_dev_bwrap_args (&sb);
  g_assert_false (has (n, "--unshare-net"));
  g_assert_true (has3 (n, "--ro-bind", sb.resolv_conf, sb.resolv_conf));
  sb.network = FALSE;
  g_autoptr (GPtrArray) m = vs_dev_bwrap_args (&sb);
  g_assert_true (has (m, "--unshare-net"));
  g_assert_false (has (m, sb.resolv_conf));

  /* a home of its own directory, and no session when the caller has one */
  sb.home_fd = 13;
  sb.new_session = FALSE;
  sb.disable_userns = TRUE;
  g_autoptr (GPtrArray) h = vs_dev_bwrap_args (&sb);
  g_assert_true (has3 (h, "--bind-fd", "13", "/home/u"));
  g_assert_cmpint (index_of2 (h, "--tmpfs", "/home/u"), <, 0);
  g_assert_false (has (h, "--new-session"));
  g_assert_true (has (h, "--disable-userns"));
}

static void
test_dev_bind_order (void)
{
  /* the inner directory after the outer, whichever way each is bound */
  const char *rw1[] = { "/a/b/c", NULL };
  const char *ro1[] = { "/a/b", NULL };
  const int fd1[] = { 21, -1 }, fd2[] = { 22, -1 };
  VsDevSandbox sb = { 0 };
  sb.home = "/home/u";
  sb.home_fd = -1;
  sb.machine_id_fd = -1;
  sb.rw = rw1;
  sb.rw_fds = fd1;
  sb.ro = ro1;
  sb.ro_fds = fd2;
  g_autoptr (GPtrArray) a = vs_dev_bwrap_args (&sb);
  g_assert_false (has (a, "--seccomp"));
  g_assert_cmpint (index_of3 (a, "--ro-bind-fd", "22", "/a/b"), >=, 0);
  g_assert_cmpint (index_of3 (a, "--ro-bind-fd", "22", "/a/b"), <, index_of3 (a, "--bind-fd", "21", "/a/b/c"));

  const char *rw2[] = { "/a/b", NULL };
  const char *ro2[] = { "/a/b/c", NULL };
  sb.rw = rw2;
  sb.ro = ro2;
  g_autoptr (GPtrArray) b = vs_dev_bwrap_args (&sb);
  g_assert_cmpint (index_of3 (b, "--bind-fd", "21", "/a/b"), <, index_of3 (b, "--ro-bind-fd", "22", "/a/b/c"));

  /* the same directory both ways is read-only */
  const char *rw3[] = { "/a/b", NULL };
  const char *ro3[] = { "/a/b", NULL };
  sb.rw = rw3;
  sb.ro = ro3;
  g_autoptr (GPtrArray) c = vs_dev_bwrap_args (&sb);
  g_assert_cmpint (index_of3 (c, "--bind-fd", "21", "/a/b"), <, index_of3 (c, "--ro-bind-fd", "22", "/a/b"));
  g_assert_cmpint (index_of2 (c, "--tmpfs", "/home/u"), <, index_of3 (c, "--bind-fd", "21", "/a/b"));
}

static void
test_dev_session (void)
{
  /* a coding agent's session: settings of its own, and the filtered bus, the only thing of /run */
  const char *rw[] = { "/home/u/.local/share/vibeos/projects/top.example.a", "/home/u/.agent", NULL };
  const int rw_fds[] = { 11, 12, -1 };
  const char *env[] = { "LANG=C.UTF-8", "TERM=xterm", "DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus",
                        "HOME=/home/u", NULL };
  const char *setenv[] = { "NO_COLOR=1", "TERM=dumb", "AGENT_CONFIG={\"mcp\":[\"/usr/libexec/vibeos-dev-mcp\"]}",
                           NULL };
  const char *command[] = { "agent", "-p", "make an app", NULL };
  VsDevSandbox sb = { 0 };

  sb.home = "/home/u";
  sb.home_fd = -1;
  sb.machine_id_fd = -1;
  sb.rw = rw;
  sb.rw_fds = rw_fds;
  sb.env = env;
  sb.setenv = setenv;
  sb.command = command;
  sb.network = TRUE;
  sb.bus_socket = "/run/user/1000/vibeos-sandbox/dev-bus/77/bus";
  sb.sync_fd = 14;

  g_autoptr (GPtrArray) a = vs_dev_bwrap_args (&sb);
  g_assert_true (has3 (a, "--bind", sb.bus_socket, VS_DEV_BUS));
  g_assert_cmpint (index_of2 (a, "--sync-fd", "14"), >=, 0);
  g_assert_false (has (a, "--unshare-net"));
  /* of /run, the bus filter's socket only */
  {
    guint run = 0;

    for (guint i = 0; i < a->len; i++)
      run += g_str_has_prefix (a->pdata[i], "/run");
    g_assert_cmpuint (run, ==, 2);
  }
  g_autoptr (GPtrArray) e = vs_dev_env (&sb);
  g_assert_true (has (e, "NO_COLOR=1"));
  g_assert_true (has (e, setenv[2]));
  g_assert_true (has (e, "TERM=dumb"));
  g_assert_false (has (e, "TERM=xterm"));
  g_assert_true (has (e, "DBUS_SESSION_BUS_ADDRESS=unix:path=" VS_DEV_BUS));
  g_assert_false (has (e, env[2]));
  g_assert_true (has (e, "HOME=/home/u"));

  /* without a bus, none, and nothing kept open */
  sb.bus_socket = NULL;
  sb.sync_fd = -1;
  g_autoptr (GPtrArray) n = vs_dev_bwrap_args (&sb);
  g_assert_false (has (n, "--sync-fd"));
  g_assert_false (has_prefix (n, "/run"));
  g_autoptr (GPtrArray) ne = vs_dev_env (&sb);
  g_assert_false (has_prefix (ne, "DBUS_"));

  /* what --setenv may set: not the sandbox's own, the bus's or the dynamic linker's */
  for (const char *ok[] = { "NO_COLOR", "OPENCODE_CONFIG_CONTENT", "A1_B", "_X", NULL }, **n = ok; *n; n++)
    g_assert_true (vs_dev_setenv_ok (*n));
  for (const char *bad[] = { "", "1A", "home", "HOME", "USER", "LOGNAME", "SHELL", "PATH", "TMPDIR",
                             "DBUS_SESSION_BUS_ADDRESS", "DBUS_X", "LD_PRELOAD", "LD_LIBRARY_PATH", "A-B", "A=B",
                             "A B", "Ä", NULL }, **n = bad; *n; n++)
    g_assert_false (vs_dev_setenv_ok (*n));
  g_assert_false (vs_dev_setenv_ok (NULL));

  /* what --bus-call lets through: NAME=RULE, a well-known name, a rule of xdg-dbus-proxy's */
  for (const char *ok[] = { "vibeos.Devd=vibeos.Devd1.Projects.*@/vibeos/Devd", "org.example.X=*",
                            "org.example.X=org.example.X1.Get", "org.example.X=@/org/example/*", NULL },
                  **c = ok; *c; c++)
    g_assert_true (vs_dev_bus_call_ok (*c));
  for (const char *bad[] = { ":1.5=*", "vibeos.Devd=", "=x", "vibeos.Devd", "vibeos=*", "vibeos.Devd=a b",
                             "vibeos.Devd=x;y", "vibeos.Devd=x\ny", "vibeos.Devd=--talk=org.x", NULL },
                  **c = bad; *c; c++)
    g_assert_false (vs_dev_bus_call_ok (*c));
  g_assert_false (vs_dev_bus_call_ok (NULL));
}

static void
test_dev_paths (void)
{
  g_assert_true (vs_dev_path_ok ("/home/u/.local/share/vibeos/projects/top.example.a"));
  g_assert_true (vs_dev_path_ok ("/a"));
  g_assert_true (vs_dev_path_ok ("/opt/prefix/lib"));
  g_assert_true (vs_dev_path_ok ("/runner/x"));      /* /run is a directory, not a prefix of a name */
  g_assert_false (vs_dev_path_ok (NULL));
  g_assert_false (vs_dev_path_ok (""));
  g_assert_false (vs_dev_path_ok ("/"));
  g_assert_false (vs_dev_path_ok ("relative/path"));
  g_assert_false (vs_dev_path_ok ("/a/../etc"));
  g_assert_false (vs_dev_path_ok ("/a/./b"));
  g_assert_false (vs_dev_path_ok ("/a//b"));
  g_assert_false (vs_dev_path_ok ("/a/b/"));
  g_assert_false (vs_dev_path_ok ("/a\nb"));
  for (const char *own[] = { "/proc", "/proc/1", "/dev", "/dev/shm", "/sys", "/sys/class", "/run", "/run/user/1000",
                             NULL }, **p = own; *p; p++)
    g_assert_false (vs_dev_path_ok (*p));
}

static void
test_dev_host_root (void)
{
  g_autoptr (GPtrArray) root = vs_dev_host_root ();

  g_assert_cmpuint (root->len % 2, ==, 1);                 /* pairs and the NULL */
  g_assert_null (root->pdata[root->len - 1]);
  for (guint i = 0; i + 1 < root->len; i += 2)
    g_assert_nonnull (root->pdata[i + 1]);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/perms/defaults", test_perm_defaults);
  g_test_add_func ("/perms/store", test_perm_store);
  g_test_add_func ("/names/app-ids", test_app_ids);
  g_test_add_func ("/exec/wrap", test_exec_wrap);
  g_test_add_func ("/exec/forward", test_exec_forward);
  g_test_add_func ("/bwrap/defaults", test_bwrap_defaults);
  g_test_add_func ("/bwrap/grants", test_bwrap_grants);
  g_test_add_func ("/bwrap/controllers", test_controllers);
  g_test_add_func ("/bwrap/usb", test_bwrap_usb);
  g_test_add_func ("/bwrap/spawn", test_bwrap_spawn);
  g_test_add_func ("/bwrap/seccomp", test_seccomp);
  g_test_add_func ("/bwrap/seccomp-arch", test_seccomp_arch);
  g_test_add_func ("/usb/ids", test_usb_ids);
  g_test_add_func ("/bwrap/env", test_environment);
  g_test_add_func ("/bwrap/app-env", test_app_environment);
  g_test_add_func ("/companions/depends-names", test_depends_names);
  g_test_add_func ("/companions/rules", test_companions_rules);
  g_test_add_func ("/dev/args", test_dev_args);
  g_test_add_func ("/dev/bind-order", test_dev_bind_order);
  g_test_add_func ("/dev/session", test_dev_session);
  g_test_add_func ("/dev/paths", test_dev_paths);
  g_test_add_func ("/dev/host-root", test_dev_host_root);
  g_test_add_func ("/proxy/rules", test_proxy_rules);
  g_test_add_func ("/flatpak-info", test_flatpak_info);
  g_test_add ("/registry/dpkg", Tree, NULL, tree_setup, test_dpkg, tree_teardown);
  g_test_add ("/registry/dpkg-states", Tree, NULL, tree_setup, test_dpkg_states, tree_teardown);
  g_test_add ("/registry/dpkg-paragraphs", Tree, NULL, tree_setup, test_dpkg_paragraphs, tree_teardown);
  g_test_add ("/registry/requests", Tree, NULL, tree_setup, test_requests, tree_teardown);
  g_test_add ("/registry/data-remove", Tree, NULL, tree_setup, test_data_remove, tree_teardown);
  g_test_add ("/registry/cache-clear", Tree, NULL, tree_setup, test_cache_clear, tree_teardown);
  g_test_add ("/registry/write", Tree, NULL, tree_setup, test_registry_write, tree_teardown);
  g_test_add ("/registry/renamed", Tree, NULL, tree_setup, test_registry_renamed, tree_teardown);
  g_test_add ("/registry/update", Tree, NULL, tree_setup, test_registry_update, tree_teardown);
  g_test_add ("/registry/companions", Tree, NULL, tree_setup, test_registry_companions, tree_teardown);
  g_test_add ("/companions/ask", Tree, NULL, tree_setup, test_companions_ask, tree_teardown);
  g_test_add ("/history", Tree, NULL, tree_setup, test_history, tree_teardown);
  return g_test_run ();
}
