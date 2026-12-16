#include "devd-package.h"

#include "devd-paths.h"
#include "devd-project.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_ENTRIES   20000
#define MAX_DEPTH     32
#define MAX_SIZE      ((guint64) 1 << 30)
#define MAX_DESKTOP   (64 * 1024)
#define RECORD_FILE   "package.ini"
#define GROUP         "package"

/* ---- names ----------------------------------------------------------------------------------------------------- */

char *
devd_package_name (const char *app_id)
{
  GString *out;

  if (!app_id || !vd_app_id_is_valid (app_id))
    return NULL;
  out = g_string_new ("localapp-");
  for (const char *p = app_id; *p; p++) {
    if (g_ascii_isupper (*p)) {
      g_string_append_c (out, '+');
      g_string_append_c (out, g_ascii_tolower (*p));
    } else if (*p == '_') {
      g_string_append_c (out, '-');
    } else {
      g_string_append_c (out, *p);
    }
  }
  return g_string_free (out, FALSE);
}

char *
devd_package_arch (GError **error)
{
  static char *arch;
  g_autofree char *out = NULL;
  g_autofree char *err = NULL;
  int status = 0;
  const char *argv[] = { "dpkg", "--print-architecture", NULL };

  if (arch)
    return g_strdup (arch);
  if (!g_spawn_sync (NULL, (char **) argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, &out, &err, &status, NULL) ||
      !g_spawn_check_wait_status (status, NULL) || !out) {
    g_set_error_literal (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED,
                         "dpkg cannot say this system's architecture: a package needs a Debian system");
    return NULL;
  }
  g_strstrip (out);
  for (const char *p = out; *p; p++)
    if (!g_ascii_islower (*p) && !g_ascii_isdigit (*p) && *p != '-') {
      g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "dpkg names an architecture that is not one: %s", out);
      return NULL;
    }
  if (!*out) {
    g_set_error_literal (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "dpkg names no architecture");
    return NULL;
  }
  arch = g_steal_pointer (&out);
  return g_strdup (arch);
}

gboolean
devd_package_check_project (const char *app_id, GError **error)
{
  g_autoptr (GPtrArray) problems = devd_project_validate (app_id, error);
  g_autoptr (VdManifest) m = NULL;

  if (!problems)
    return FALSE;
  if (problems->len) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED,
                 "the project has %u problem%s (check it first): %s", problems->len, problems->len == 1 ? "" : "s",
                 (const char *) problems->pdata[0]);
    return FALSE;
  }
  if (g_str_has_prefix (app_id, "vibeos.")) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED,
                 "%s is in VibeOS's own namespace (vibeos.*): an app of yours needs an id of its own to be packaged",
                 app_id);
    return FALSE;
  }
  m = devd_project_manifest (app_id, error);
  if (!m)
    return FALSE;
  if (m->version && g_str_has_suffix (m->version, "-")) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED,
                 "app.version %s ends with \"-\": a package's version cannot", m->version);
    return FALSE;
  }
  return TRUE;
}

/* ---- the tree -------------------------------------------------------------------------------------------------- */

typedef struct {
  const char *app_id;
  char       *package;
  GPtrArray  *problems;
  GPtrArray  *elf;
  GHashTable *files;          /* relative path -> mode, of the plain files */
  guint64     size;
  guint       entries;
  gboolean    too_big;
  gboolean    made;           /* the tree as devd finished it: its DEBIAN directory is there */
  GHashTable *own_files;      /* what dpkg says this package installed before, read when needed */
} Walk;

static void
problem (Walk *w, const char *where, const char *fmt, ...) G_GNUC_PRINTF (3, 4);

static void
problem (Walk *w, const char *where, const char *fmt, ...)
{
  va_list ap;
  g_autofree char *what = NULL;

  if (w->problems->len >= 50)
    return;
  va_start (ap, fmt);
  what = g_strdup_vprintf (fmt, ap);
  va_end (ap);
  g_ptr_array_add (w->problems, g_strdup_printf ("%s: %s", where, what));
}

/* a component of a path in the package: printable UTF-8 */
static gboolean
name_ok (const char *name)
{
  if (!*name || strlen (name) > 255 || !g_utf8_validate (name, -1, NULL))
    return FALSE;
  for (const char *p = name; *p; p++)
    if ((guchar) *p < 0x20 || *p == 0x7f)
      return FALSE;
  return TRUE;
}

/* `rel` is `prefix` and then at least one more component */
static gboolean
under (const char *rel, const char *prefix)
{
  gsize n = strlen (prefix);

  return !strncmp (rel, prefix, n) && rel[n] == '/' && rel[n + 1];
}

static gboolean
is_one_of (const char *name, const char *id, const char *package, const char *suffix)
{
  g_autofree char *a = g_strconcat (id, suffix, NULL);
  g_autofree char *b = g_strconcat (package, suffix, NULL);

  return !strcmp (name, a) || !strcmp (name, b);
}

/* whether a file (not a directory) may be at `rel` in the package */
static gboolean
allowed (Walk *w, const char *rel)
{
  const char *id = w->app_id, *pkg = w->package;
  g_auto (GStrv) parts = g_strsplit (rel, "/", -1);
  guint n = g_strv_length (parts);
  g_autofree char *own_lib = g_strconcat ("usr/lib/", pkg, NULL);
  g_autofree char *own_libexec = g_strconcat ("usr/libexec/", pkg, NULL);
  g_autofree char *own_data = g_strconcat ("usr/share/", id, NULL);
  g_autofree char *own_data2 = g_strconcat ("usr/share/", pkg, NULL);
  g_autofree char *own_doc = g_strconcat ("usr/share/doc/", pkg, NULL);

  if (n == 3 && !strcmp (parts[0], "usr") && !strcmp (parts[1], "bin"))
    return TRUE;
  if (under (rel, own_lib) || under (rel, own_libexec) || under (rel, own_data) || under (rel, own_data2) ||
      under (rel, own_doc))
    return TRUE;
  if (n == 4 && g_str_has_prefix (rel, "usr/share/applications/"))
    return is_one_of (parts[3], id, id, ".desktop");
  if (n == 4 && g_str_has_prefix (rel, "usr/share/metainfo/"))
    return is_one_of (parts[3], id, id, ".metainfo.xml") || is_one_of (parts[3], id, id, ".appdata.xml");
  if (n == 7 && g_str_has_prefix (rel, "usr/share/icons/hicolor/") && !strcmp (parts[5], "apps"))
    return is_one_of (parts[6], id, id, ".svg") || is_one_of (parts[6], id, id, ".png") ||
           is_one_of (parts[6], id, id, "-symbolic.svg") || is_one_of (parts[6], id, id, "-symbolic.png");
  if (n == 6 && g_str_has_prefix (rel, "usr/share/locale/") && !strcmp (parts[4], "LC_MESSAGES"))
    return is_one_of (parts[5], id, pkg, ".mo");
  if (n == 5 && g_str_has_prefix (rel, "usr/share/glib-2.0/schemas/"))
    return is_one_of (parts[4], id, id, ".gschema.xml");
  return FALSE;
}

/* a link's target, from the link at `rel`: relative, and inside usr/ once resolved by its words */
static gboolean
link_ok (const char *rel, const char *target)
{
  g_autofree char *dir = g_path_get_dirname (rel);
  g_auto (GStrv) parts = NULL;
  g_auto (GStrv) start = NULL;
  GPtrArray *stack;
  gboolean ok;

  if (!*target || g_path_is_absolute (target) || strlen (target) > 1024 || !g_utf8_validate (target, -1, NULL))
    return FALSE;
  stack = g_ptr_array_new ();
  start = g_strsplit (dir, "/", -1);
  for (int i = 0; start[i]; i++)
    if (*start[i] && strcmp (start[i], "."))
      g_ptr_array_add (stack, start[i]);
  parts = g_strsplit (target, "/", -1);
  ok = TRUE;
  for (int i = 0; ok && parts[i]; i++) {
    if (!*parts[i] || !strcmp (parts[i], "."))
      continue;
    if (!strcmp (parts[i], "..")) {
      if (stack->len <= 1)          /* not above usr/ */
        ok = FALSE;
      else
        g_ptr_array_set_size (stack, stack->len - 1);
    } else {
      g_ptr_array_add (stack, parts[i]);
    }
  }
  ok = ok && stack->len >= 1 && !strcmp (stack->pdata[0], "usr");
  g_ptr_array_free (stack, TRUE);
  return ok;
}

/* Whether the system has a program /usr/bin/`name` (or /bin/`name`) that is not this package's own (a version of it
 * installed before). dpkg does not see that /bin and /usr/bin are one directory: a package's usr/bin/<name> would
 * overwrite another package's /bin/<name> without a word, so a program of an app has a name of its own. */
static gboolean
system_has_program (Walk *w, const char *name)
{
  g_autofree char *usr = g_build_filename ("/usr/bin", name, NULL);
  g_autofree char *bin = g_build_filename ("/bin", name, NULL);
  GStatBuf st;

  if (g_lstat (usr, &st) != 0 && g_lstat (bin, &st) != 0)
    return FALSE;
  if (!w->own_files) {
    g_autofree char *list = g_strdup_printf ("/var/lib/dpkg/info/%s.list", w->package);
    g_autofree char *text = NULL;

    w->own_files = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
    if (g_file_get_contents (list, &text, NULL, NULL)) {
      g_auto (GStrv) lines = g_strsplit (text, "\n", -1);

      for (int i = 0; lines[i]; i++)
        if (*lines[i])
          g_hash_table_add (w->own_files, g_strdup (lines[i]));
    }
  }
  return !g_hash_table_contains (w->own_files, usr);
}

static int
compare_names (gconstpointer a, gconstpointer b)
{
  return strcmp (*(char *const *) a, *(char *const *) b);
}

static gboolean
is_elf (int dirfd, const char *name)
{
  int fd = openat (dirfd, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
  char magic[4];
  gboolean elf;

  if (fd < 0)
    return FALSE;
  elf = read (fd, magic, 4) == 4 && !memcmp (magic, "\177ELF", 4);
  close (fd);
  return elf;
}

/* the DEBIAN directory devd made: nothing in it but DEBIAN/control, a plain file */
static gboolean
debian_is_devds (int rootfd)
{
  int fd = openat (rootfd, "DEBIAN", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  DIR *d = fd >= 0 ? fdopendir (fd) : NULL;
  struct dirent *e;
  gboolean ok = d != NULL;

  if (!d) {
    if (fd >= 0)
      close (fd);
    return FALSE;
  }
  while (ok && (e = readdir (d))) {
    struct stat st;

    if (!strcmp (e->d_name, ".") || !strcmp (e->d_name, ".."))
      continue;
    ok = !strcmp (e->d_name, "control") && fstatat (dirfd (d), "control", &st, AT_SYMLINK_NOFOLLOW) == 0 &&
         S_ISREG (st.st_mode) && !(st.st_mode & (S_ISUID | S_ISGID | S_ISVTX | S_IWOTH));
  }
  closedir (d);
  return ok;
}

/* the entries of the directory `dirfd` (`rel` in the tree), without following a link */
static void
walk (Walk *w, int dirfd, const char *rel, int depth)
{
  int dup_fd = dup (dirfd);
  DIR *d = dup_fd >= 0 ? fdopendir (dup_fd) : NULL;
  g_autoptr (GPtrArray) names = g_ptr_array_new_with_free_func (g_free);
  struct dirent *e;

  if (!d) {
    if (dup_fd >= 0)
      close (dup_fd);
    problem (w, rel, "cannot be read: %s", g_strerror (errno));
    return;
  }
  while ((e = readdir (d)))
    if (strcmp (e->d_name, ".") && strcmp (e->d_name, ".."))
      g_ptr_array_add (names, g_strdup (e->d_name));
  closedir (d);
  g_ptr_array_sort (names, compare_names);

  for (guint i = 0; i < names->len && !w->too_big; i++) {
    const char *name = names->pdata[i];
    g_autofree char *child = *rel ? g_strconcat (rel, "/", name, NULL) : g_strdup (name);
    struct stat st;

    if (++w->entries > MAX_ENTRIES) {
      problem (w, "the package", "has more than %d files and directories", MAX_ENTRIES);
      w->too_big = TRUE;
      return;
    }
    if (!name_ok (name)) {
      g_autofree char *shown = g_strescape (child, NULL);

      problem (w, shown, "a name that is not printable UTF-8");
      continue;
    }
    if (fstatat (dirfd, name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
      problem (w, child, "cannot be read: %s", g_strerror (errno));
      continue;
    }
    if (!*rel && w->made && !strcmp (name, "DEBIAN") && S_ISDIR (st.st_mode) &&
        !(st.st_mode & (S_ISUID | S_ISGID | S_ISVTX | S_IWOTH)) && debian_is_devds (dirfd))
      continue;
    if (!*rel && !(S_ISDIR (st.st_mode) && !strcmp (name, "usr"))) {
      problem (w, child, "a package installs into /usr only (%s)",
               !strcmp (name, "DEBIAN") ? "its DEBIAN directory is devd's to write: no maintainer scripts"
                                        : "not into the system's other directories");
      continue;
    }
    if (st.st_mode & (S_ISUID | S_ISGID | S_ISVTX))
      problem (w, child, "a set-user-id, set-group-id or sticky mode (%04o)", st.st_mode & 07777);
    else if (!S_ISLNK (st.st_mode) && (st.st_mode & S_IWOTH))
      problem (w, child, "writable by everyone (%04o)", st.st_mode & 07777);

    if (S_ISDIR (st.st_mode)) {
      int fd;

      if (depth + 1 >= MAX_DEPTH) {
        problem (w, child, "more than %d directories deep", MAX_DEPTH);
        continue;
      }
      fd = openat (dirfd, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
      if (fd < 0) {
        problem (w, child, "cannot be read: %s", g_strerror (errno));
        continue;
      }
      walk (w, fd, child, depth + 1);
      close (fd);
    } else if (S_ISREG (st.st_mode)) {
      w->size += (guint64) st.st_size;
      if (w->size > MAX_SIZE && !w->too_big) {
        problem (w, "the package", "is larger than %" G_GUINT64_FORMAT " MiB", MAX_SIZE >> 20);
        w->too_big = TRUE;
      }
      if (!allowed (w, child))
        problem (w, child, "not a place a local app package may install a file (only its own programs, data, desktop "
                 "file, metainfo, icons, translations and settings schema)");
      else if (g_str_has_prefix (child, "usr/bin/") && system_has_program (w, name))
        problem (w, child, "the system has a program of that name already: an app's programs have names of their own");
      g_hash_table_insert (w->files, g_strdup (child), GUINT_TO_POINTER (st.st_mode));
      if (is_elf (dirfd, name))
        g_ptr_array_add (w->elf, g_strdup (child));
    } else if (S_ISLNK (st.st_mode)) {
      char target[1100];
      ssize_t n = readlinkat (dirfd, name, target, sizeof target - 1);

      if (n < 0) {
        problem (w, child, "cannot be read: %s", g_strerror (errno));
        continue;
      }
      target[n] = '\0';
      if (!allowed (w, child))
        problem (w, child, "not a place a local app package may install a file");
      else if (g_str_has_prefix (child, "usr/bin/") && system_has_program (w, name))
        problem (w, child, "the system has a program of that name already: an app's programs have names of their own");
      else if (!link_ok (child, target))
        problem (w, child, "a link that points outside the package's /usr, or not by a relative path");
    } else {
      problem (w, child, "not a file, directory or link (a device, pipe or socket)");
    }
  }
}

/* the tree's desktop file, by a walk that follows no link: its text, NULL with a problem */
static char *
read_desktop (int rootfd, const char *app_id, int *dirfd_out, char **name_out, GError **error)
{
  const char *dirs[] = { "usr", "share", "applications", NULL };
  g_autofree char *name = g_strconcat (app_id, ".desktop", NULL);
  int fd = dup (rootfd);
  int file;
  struct stat st;
  g_autofree char *text = NULL;
  ssize_t n;

  for (int i = 0; fd >= 0 && dirs[i]; i++) {
    int next = openat (fd, dirs[i], O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);

    close (fd);
    fd = next;
  }
  if (fd < 0) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "usr/share/applications/%s is not in the package", name);
    return NULL;
  }
  file = openat (fd, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
  if (file < 0 || fstat (file, &st) != 0 || !S_ISREG (st.st_mode) || st.st_size > MAX_DESKTOP) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED,
                 "usr/share/applications/%s is not in the package as a plain file of at most %d KiB", name,
                 MAX_DESKTOP / 1024);
    if (file >= 0)
      close (file);
    close (fd);
    return NULL;
  }
  text = g_malloc (st.st_size + 1);
  n = read (file, text, st.st_size);
  close (file);
  if (n != st.st_size) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "cannot read usr/share/applications/%s", name);
    close (fd);
    return NULL;
  }
  text[n] = '\0';
  if (dirfd_out)
    *dirfd_out = fd;
  else
    close (fd);
  if (name_out)
    *name_out = g_steal_pointer (&name);
  return g_steal_pointer (&text);
}

/* the desktop file: an application whose program and icon are in the package */
static void
check_desktop (Walk *w, int rootfd)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *text = read_desktop (rootfd, w->app_id, NULL, NULL, &error);
  g_autoptr (GKeyFile) k = g_key_file_new ();
  g_autofree char *where = g_strconcat ("usr/share/applications/", w->app_id, ".desktop", NULL);
  g_autofree char *type = NULL, *exec = NULL, *icon = NULL, *name = NULL;
  g_auto (GStrv) argv = NULL;

  if (!text) {
    problem (w, where, "is not in the package (the app's desktop file is its launcher, named after its id)");
    return;
  }
  if (!g_utf8_validate (text, -1, NULL) || !g_key_file_load_from_data (k, text, -1, G_KEY_FILE_NONE, NULL)) {
    problem (w, where, "is not a desktop file");
    return;
  }
  type = g_key_file_get_string (k, G_KEY_FILE_DESKTOP_GROUP, "Type", NULL);
  exec = g_key_file_get_string (k, G_KEY_FILE_DESKTOP_GROUP, "Exec", NULL);
  icon = g_key_file_get_string (k, G_KEY_FILE_DESKTOP_GROUP, "Icon", NULL);
  name = g_key_file_get_string (k, G_KEY_FILE_DESKTOP_GROUP, "Name", NULL);
  if (g_strcmp0 (type, "Application"))
    problem (w, where, "Type is not Application");
  if (!name || !*name)
    problem (w, where, "has no Name");
  if (g_strcmp0 (icon, w->app_id))
    problem (w, where, "Icon is not the app id, %s", w->app_id);
  if (!exec || !g_shell_parse_argv (exec, NULL, &argv, NULL) || !argv[0]) {
    problem (w, where, "has no Exec line it can run");
  } else {
    g_autofree char *rel = g_path_is_absolute (argv[0]) ? g_strdup (argv[0] + 1)
                                                         : g_strconcat ("usr/bin/", argv[0], NULL);
    gpointer mode;

    if (!g_hash_table_lookup_extended (w->files, rel, NULL, &mode) || !(GPOINTER_TO_UINT (mode) & S_IXUSR))
      problem (w, where, "its Exec program, %s, is not a program the package installs (in /usr/bin)", argv[0]);
  }
}

gboolean
devd_package_check_tree (const char *root, const char *app_id, gboolean made, GPtrArray *problems, GPtrArray *elf,
                         guint64 *size, GError **error)
{
  int rootfd = open (root, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  Walk w = { 0 };
  gboolean icon = FALSE, metainfo = FALSE;
  GHashTableIter it;
  gpointer key;

  if (rootfd < 0) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "cannot read the package's tree %s: %s", root,
                 g_strerror (errno));
    return FALSE;
  }
  w.app_id = app_id;
  w.made = made;
  w.package = devd_package_name (app_id);
  w.problems = problems;
  w.elf = elf;
  w.files = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  walk (&w, rootfd, "", 0);
  if (!w.too_big) {
    check_desktop (&w, rootfd);
    g_hash_table_iter_init (&it, w.files);
    while (g_hash_table_iter_next (&it, &key, NULL)) {
      if (g_str_has_prefix (key, "usr/share/icons/hicolor/"))
        icon = TRUE;
      if (g_str_has_prefix (key, "usr/share/metainfo/"))
        metainfo = TRUE;
    }
    if (!icon)
      problem (&w, "usr/share/icons/hicolor", "no icon named after the app id (%s.svg or .png)", app_id);
    if (!metainfo)
      problem (&w, "usr/share/metainfo", "no %s.metainfo.xml (the app's AppStream entry)", app_id);
  }
  if (size)
    *size = w.size;
  close (rootfd);
  g_hash_table_unref (w.files);
  g_clear_pointer (&w.own_files, g_hash_table_unref);
  g_free (w.package);
  return TRUE;
}

gboolean
devd_package_set_permissions (const char *root, const char *app_id, char **permissions, char **usb, GString *note,
                              GError **error)
{
  int rootfd = open (root, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  int dirfd = -1, out;
  g_autofree char *name = NULL;
  g_autofree char *text = NULL;
  g_autofree char *tmp = NULL;
  g_autofree char *before = NULL;
  g_autofree char *usb_before = NULL;
  g_autofree char *data = NULL;
  g_autoptr (GKeyFile) k = g_key_file_new ();
  gsize len;
  gboolean ok;

  if (rootfd < 0) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "cannot read %s: %s", root, g_strerror (errno));
    return FALSE;
  }
  text = read_desktop (rootfd, app_id, &dirfd, &name, error);
  close (rootfd);
  if (!text)
    return FALSE;
  if (!g_key_file_load_from_data (k, text, -1, G_KEY_FILE_KEEP_COMMENTS | G_KEY_FILE_KEEP_TRANSLATIONS, error)) {
    close (dirfd);
    return FALSE;
  }
  before = g_key_file_get_value (k, G_KEY_FILE_DESKTOP_GROUP, "X-VibeOS-Permissions", NULL);
  g_key_file_set_string_list (k, G_KEY_FILE_DESKTOP_GROUP, "X-VibeOS-Permissions",
                              (const char *const *) permissions, g_strv_length (permissions));
  usb_before = g_key_file_get_value (k, G_KEY_FILE_DESKTOP_GROUP, "X-VibeOS-USB-Devices", NULL);
  if (usb && usb[0])
    g_key_file_set_string_list (k, G_KEY_FILE_DESKTOP_GROUP, "X-VibeOS-USB-Devices", (const char *const *) usb,
                                g_strv_length (usb));
  else
    g_key_file_remove_key (k, G_KEY_FILE_DESKTOP_GROUP, "X-VibeOS-USB-Devices", NULL);
  data = g_key_file_to_data (k, &len, NULL);
  if (before && note) {
    g_autofree char *now = g_key_file_get_value (k, G_KEY_FILE_DESKTOP_GROUP, "X-VibeOS-Permissions", NULL);

    if (strcmp (before, now))
      g_string_append_printf (note, "[the desktop file said X-VibeOS-Permissions=%s; the manifest's are %s]\n",
                              before, *now ? now : "none");
  }
  if (usb_before && note) {
    g_autofree char *now = g_key_file_get_value (k, G_KEY_FILE_DESKTOP_GROUP, "X-VibeOS-USB-Devices", NULL);

    if (g_strcmp0 (usb_before, now))
      g_string_append_printf (note, "[the desktop file said X-VibeOS-USB-Devices=%s; the manifest's are %s]\n",
                              usb_before, now ? now : "none");
  }
  /* a new file beside it, then in its place: nothing is written through a link */
  tmp = g_strconcat (name, ".devd-new", NULL);
  out = openat (dirfd, tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
  ok = out >= 0 && write (out, data, len) == (ssize_t) len;
  if (out >= 0)
    ok = (fchmod (out, 0644) == 0) && (close (out) == 0) && ok;
  ok = ok && renameat (dirfd, tmp, dirfd, name) == 0;
  if (!ok) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "cannot write usr/share/applications/%s: %s", name,
                 g_strerror (errno));
    if (out >= 0)
      unlinkat (dirfd, tmp, 0);
  }
  close (dirfd);
  return ok;
}

char *
devd_package_read_depends (const char *substvars, GError **error)
{
  g_autofree char *text = NULL;
  g_auto (GStrv) lines = NULL;
  gsize len;

  if (!g_file_get_contents (substvars, &text, &len, NULL))
    return g_strdup ("");
  if (len > 64 * 1024) {
    g_set_error_literal (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "dpkg-shlibdeps wrote too much");
    return NULL;
  }
  lines = g_strsplit (text, "\n", -1);
  for (int i = 0; lines[i]; i++) {
    const char *value;

    if (!g_str_has_prefix (lines[i], "shlibs:Depends="))
      continue;
    value = lines[i] + strlen ("shlibs:Depends=");
    if (strlen (value) > 4096 || value[strspn (value, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"
                                                     "0123456789 ,|()<>=.+~:-_")]) {
      g_set_error_literal (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED,
                           "dpkg-shlibdeps wrote a dependency that is not one");
      return NULL;
    }
    return g_strdup (value);
  }
  return g_strdup ("");
}

/* text for a control field: one line, no control characters */
static char *
field_line (const char *text)
{
  GString *out = g_string_new (NULL);

  for (const char *p = text ? text : ""; *p; p++)
    g_string_append_c (out, (guchar) *p < 0x20 || *p == 0x7f ? ' ' : *p);
  return g_strstrip (g_string_free (out, FALSE));
}

gboolean
devd_package_write_control (const char *root, const VdManifest *m, const char *app_id, const char *arch,
                            const char *depends, guint64 size, GError **error)
{
  g_autofree char *name = devd_package_name (app_id);
  g_autofree char *maintainer = field_line (m->publisher_name && *m->publisher_name ? m->publisher_name
                                                                                    : "Local developer");
  g_autofree char *summary = field_line (m->summary);
  GString *control = g_string_new (NULL);
  g_autofree char *text = NULL;
  int rootfd, dirfd = -1, out = -1;
  gboolean ok = FALSE;
  gsize len;

  g_string_append_printf (control, "Package: %s\nVersion: %s\nArchitecture: %s\n", name, m->version, arch);
  /* the address is not a person's: a local package has no maintainer to write to */
  g_string_append_printf (control, "Maintainer: %s <local@localhost>\n", maintainer);
  g_string_append_printf (control, "Installed-Size: %" G_GUINT64_FORMAT "\n", (size + 1023) / 1024);
  if (depends && *depends)
    g_string_append_printf (control, "Depends: %s\n", depends);
  g_string_append (control, "Section: misc\nPriority: optional\n");
  g_string_append_printf (control, "X-VibeOS-App-Id: %s\nX-VibeOS-Local: yes\n", app_id);
  g_string_append_printf (control, "Description: %s\n", *summary ? summary : m->name);
  if (m->description && *m->description) {
    g_auto (GStrv) lines = g_strsplit (m->description, "\n", -1);
    int last = g_strv_length (lines);

    while (last > 0 && !*g_strstrip (lines[last - 1]))
      last--;
    for (int i = 0; i < last; i++) {
      g_autofree char *line = field_line (lines[i]);

      g_string_append_printf (control, " %s\n", *line ? line : ".");
    }
  } else {
    g_string_append_printf (control, " %s, an app made with the VibeOS SDK and packaged on this device.\n", m->name);
  }
  text = g_string_free (control, FALSE);
  len = strlen (text);

  rootfd = open (root, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (rootfd >= 0 && (mkdirat (rootfd, "DEBIAN", 0755) == 0 || errno == EEXIST) &&
      (dirfd = openat (rootfd, "DEBIAN", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)) >= 0 &&
      fchmod (dirfd, 0755) == 0 &&
      (out = openat (dirfd, "control", O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644)) >= 0 &&
      write (out, text, len) == (ssize_t) len && fchmod (out, 0644) == 0)
    ok = TRUE;
  if (!ok)
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "cannot write the package's DEBIAN/control: %s",
                 g_strerror (errno));
  if (out >= 0)
    close (out);
  if (dirfd >= 0)
    close (dirfd);
  if (rootfd >= 0)
    close (rootfd);
  return ok;
}

gboolean
devd_package_make_debian (const char *root, GError **error)
{
  int rootfd = open (root, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  gboolean ok = rootfd >= 0 && mkdirat (rootfd, "DEBIAN", 0755) == 0;

  if (!ok)
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "cannot make the package's DEBIAN directory: %s",
                 g_strerror (errno));
  if (rootfd >= 0)
    close (rootfd);
  return ok;
}

/* ---- the record ------------------------------------------------------------------------------------------------ */

void
devd_package_record_free (DevdPackageRecord *r)
{
  if (!r)
    return;
  g_free (r->name);
  g_free (r->version);
  g_free (r->arch);
  g_free (r->file);
  g_free (r->sha256);
  g_free (r->depends);
  g_free (r->lintian);
  g_strfreev (r->permissions);
  g_strfreev (r->usb);
  g_strfreev (r->lintian_tags);
  g_strfreev (r->problems);
  g_free (r);
}

static char **
list_or_empty (GKeyFile *k, const char *key)
{
  char **v = g_key_file_get_string_list (k, GROUP, key, NULL, NULL);

  return v ? v : g_new0 (char *, 1);
}

DevdPackageRecord *
devd_package_record_load (const char *app_id)
{
  g_autofree char *dir = devd_package_out_dir (app_id);
  g_autofree char *path = g_build_filename (dir, RECORD_FILE, NULL);
  g_autoptr (GKeyFile) k = g_key_file_new ();
  DevdPackageRecord *r;

  if (!g_key_file_load_from_file (k, path, G_KEY_FILE_NONE, NULL))
    return NULL;
  r = g_new0 (DevdPackageRecord, 1);
  r->name = g_key_file_get_string (k, GROUP, "name", NULL);
  r->version = g_key_file_get_string (k, GROUP, "version", NULL);
  r->arch = g_key_file_get_string (k, GROUP, "architecture", NULL);
  r->file = g_key_file_get_string (k, GROUP, "file", NULL);
  r->sha256 = g_key_file_get_string (k, GROUP, "sha256", NULL);
  r->depends = g_key_file_get_string (k, GROUP, "depends", NULL);
  r->lintian = g_key_file_get_string (k, GROUP, "lintian", NULL);
  r->size = g_key_file_get_uint64 (k, GROUP, "size", NULL);
  r->built = g_key_file_get_int64 (k, GROUP, "built", NULL);
  r->permissions = list_or_empty (k, "permissions");
  r->usb = list_or_empty (k, "usb");
  r->lintian_tags = list_or_empty (k, "lintian-tags");
  r->problems = list_or_empty (k, "problems");
  if (!r->name || !r->version || !r->arch || !r->file || !r->sha256 || strchr (r->file, '/') || !*r->file) {
    devd_package_record_free (r);
    return NULL;
  }
  return r;
}

static void
set_list (GKeyFile *k, const char *key, char **list)
{
  g_key_file_set_string_list (k, GROUP, key, (const char *const *) (list ? list : (char *[]) { NULL }),
                              list ? g_strv_length (list) : 0);
}

gboolean
devd_package_record_save (const char *app_id, const DevdPackageRecord *r, GError **error)
{
  g_autofree char *dir = devd_package_out_dir (app_id);
  g_autofree char *path = g_build_filename (dir, RECORD_FILE, NULL);
  g_autoptr (GKeyFile) k = g_key_file_new ();

  g_key_file_set_string (k, GROUP, "name", r->name);
  g_key_file_set_string (k, GROUP, "version", r->version);
  g_key_file_set_string (k, GROUP, "architecture", r->arch);
  g_key_file_set_string (k, GROUP, "file", r->file);
  g_key_file_set_string (k, GROUP, "sha256", r->sha256);
  g_key_file_set_string (k, GROUP, "depends", r->depends ? r->depends : "");
  g_key_file_set_string (k, GROUP, "lintian", r->lintian ? r->lintian : "not-run");
  g_key_file_set_uint64 (k, GROUP, "size", r->size);
  g_key_file_set_int64 (k, GROUP, "built", r->built);
  set_list (k, "permissions", r->permissions);
  set_list (k, "usb", r->usb);
  set_list (k, "lintian-tags", r->lintian_tags);
  set_list (k, "problems", r->problems);
  return g_key_file_save_to_file (k, path, error);
}

char *
devd_package_record_path (const char *app_id, const DevdPackageRecord *r)
{
  g_autofree char *dir = devd_package_out_dir (app_id);

  return g_build_filename (dir, r->file, NULL);
}

char *
devd_package_sha256 (const char *path, guint64 *size, GError **error)
{
  int fd = open (path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
  g_autoptr (GChecksum) sum = g_checksum_new (G_CHECKSUM_SHA256);
  guint8 buffer[64 * 1024];
  guint64 total = 0;
  struct stat st;
  ssize_t n;

  if (fd < 0 || fstat (fd, &st) != 0 || !S_ISREG (st.st_mode)) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "%s is not a plain file", path);
    if (fd >= 0)
      close (fd);
    return NULL;
  }
  while ((n = read (fd, buffer, sizeof buffer)) > 0) {
    g_checksum_update (sum, buffer, n);
    total += (guint64) n;
  }
  close (fd);
  if (n < 0) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "cannot read %s", path);
    return NULL;
  }
  if (size)
    *size = total;
  return g_strdup (g_checksum_get_string (sum));
}

static gboolean
same_strv (char **a, char **b)
{
  guint n = g_strv_length (a);

  if (n != g_strv_length (b))
    return FALSE;
  for (guint i = 0; i < n; i++)
    if (!g_strv_contains ((const char *const *) b, a[i]))
      return FALSE;
  return TRUE;
}

GPtrArray *
devd_package_problems (const char *app_id)
{
  GPtrArray *problems = g_ptr_array_new_with_free_func (g_free);
  g_autoptr (DevdPackageRecord) r = devd_package_record_load (app_id);
  g_autoptr (VdManifest) m = devd_project_manifest (app_id, NULL);
  g_autofree char *path = NULL;
  g_autofree char *sha = NULL;

  if (!r) {
    g_ptr_array_add (problems, g_strdup ("package: not made yet"));
    return problems;
  }
  for (int i = 0; r->problems[i]; i++)
    g_ptr_array_add (problems, g_strdup (r->problems[i]));
  path = devd_package_record_path (app_id, r);
  sha = devd_package_sha256 (path, NULL, NULL);
  if (!sha)
    g_ptr_array_add (problems, g_strdup_printf ("%s: is gone", r->file));
  else if (strcmp (sha, r->sha256))
    g_ptr_array_add (problems, g_strdup_printf ("%s: changed since it was made: make the package again", r->file));
  if (m && m->version && strcmp (m->version, r->version))
    g_ptr_array_add (problems, g_strdup_printf ("package: made from version %s; the manifest has %s now: make it "
                                                "again", r->version, m->version));
  if (m && !same_strv (m->permissions, r->permissions))
    g_ptr_array_add (problems, g_strdup ("package: made with other permissions than the manifest declares now: make "
                                         "it again"));
  if (m && !same_strv (m->usb, r->usb))
    g_ptr_array_add (problems, g_strdup ("package: made with other USB devices than the manifest lists now: make it "
                                         "again"));
  return problems;
}

static GVariant *
strv_of (GPtrArray *list)
{
  g_autofree const char **v = g_new0 (const char *, list->len + 1);

  for (guint i = 0; i < list->len; i++)
    v[i] = list->pdata[i];
  return g_variant_new_strv (v, (gssize) list->len);
}

GVariant *
devd_package_info (const char *app_id, GError **error)
{
  g_autoptr (VdManifest) m = devd_project_manifest (app_id, error);
  g_autoptr (DevdPackageRecord) r = NULL;
  g_autoptr (GPtrArray) problems = NULL;
  g_autofree char *name = NULL;
  g_autofree char *arch = NULL;
  g_autofree char *path = NULL;
  GVariantBuilder b;

  if (!m)
    return NULL;
  name = devd_package_name (app_id);
  r = devd_package_record_load (app_id);
  arch = r ? g_strdup (r->arch) : devd_package_arch (NULL);
  problems = devd_package_problems (app_id);
  path = r ? devd_package_record_path (app_id, r) : NULL;
  g_variant_builder_init (&b, G_VARIANT_TYPE ("a{sv}"));
#define ADD(key, value) g_variant_builder_add (&b, "{sv}", key, value)
  ADD ("package", g_variant_new_string (name));
  ADD ("version", g_variant_new_string (r ? r->version : (m->version ? m->version : "")));
  ADD ("architecture", g_variant_new_string (arch ? arch : ""));
  ADD ("file", g_variant_new_string (path && g_file_test (path, G_FILE_TEST_IS_REGULAR) ? path : ""));
  ADD ("size", g_variant_new_uint64 (r ? r->size : 0));
  ADD ("sha256", g_variant_new_string (r ? r->sha256 : ""));
  ADD ("built", g_variant_new_int64 (r ? r->built : 0));
  ADD ("permissions", g_variant_new_strv ((const char *const *) (r ? r->permissions : m->permissions), -1));
  ADD ("depends", g_variant_new_string (r && r->depends ? r->depends : ""));
  ADD ("lintian", g_variant_new_string (r && r->lintian ? r->lintian : "not-run"));
  ADD ("lintian-tags", g_variant_new_strv ((const char *const *) (r ? r->lintian_tags : (char *[]) { NULL }), -1));
  ADD ("valid", g_variant_new_boolean (problems->len == 0));
  ADD ("problems", strv_of (problems));
#undef ADD
  return g_variant_new ("(@a{sv})", g_variant_builder_end (&b));
}
