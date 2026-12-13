#include "devd-project.h"

#include "devd-paths.h"
#include "vd-icon.h"

#include <glib/gstdio.h>
#include <gio/gio.h>
#include <string.h>
#include <errno.h>

void
devd_project_free (DevdProject *p)
{
  if (!p)
    return;
  g_free (p->id);
  g_free (p->name);
  g_free (p->version);
  g_free (p->path);
  g_free (p);
}

void
devd_remove_tree (const char *path)
{
  if (g_file_test (path, G_FILE_TEST_IS_DIR) && !g_file_test (path, G_FILE_TEST_IS_SYMLINK)) {
    g_autoptr (GDir) dir = g_dir_open (path, 0, NULL);
    const char *name;

    while (dir && (name = g_dir_read_name (dir))) {
      g_autofree char *child = g_build_filename (path, name, NULL);

      devd_remove_tree (child);
    }
    g_rmdir (path);
  } else {
    g_unlink (path);
  }
}

/* ---- templates ------------------------------------------------------------------------------------------------- */

static gboolean
template_name_is_valid (const char *name)
{
  if (!name || !*name || strlen (name) > 40)
    return FALSE;
  for (const char *p = name; *p; p++)
    if (!g_ascii_islower (*p) && !g_ascii_isdigit (*p) && *p != '-')
      return FALSE;
  return TRUE;
}

static int
compare_strings (gconstpointer a, gconstpointer b)
{
  return strcmp (*(char *const *) a, *(char *const *) b);
}

char **
devd_templates_list (void)
{
  g_autofree char *root = devd_templates_dir ();
  g_autoptr (GDir) dir = g_dir_open (root, 0, NULL);
  GPtrArray *names = g_ptr_array_new_with_free_func (g_free);
  const char *name;

  while (dir && (name = g_dir_read_name (dir))) {
    g_autofree char *path = g_build_filename (root, name, NULL);

    if (template_name_is_valid (name) && g_file_test (path, G_FILE_TEST_IS_DIR))
      g_ptr_array_add (names, g_strdup (name));
  }
  g_ptr_array_sort (names, compare_strings);
  g_ptr_array_add (names, NULL);
  return (char **) g_ptr_array_free (names, FALSE);
}

/* the template's @APP_...@ placeholders, in text and in file names */
typedef struct {
  const char *token;
  char       *value;
} Subst;

static char *
substitute (const char *text, gsize len, const Subst *pairs, guint n)
{
  GString *out = g_string_sized_new (len);

  for (gsize i = 0; i < len; ) {
    gboolean done = FALSE;

    if (text[i] == '@')
      for (guint k = 0; k < n && !done; k++) {
        gsize tl = strlen (pairs[k].token);

        if (i + tl <= len && !memcmp (text + i, pairs[k].token, tl)) {
          g_string_append (out, pairs[k].value);
          i += tl;
          done = TRUE;
        }
      }
    if (!done)
      g_string_append_c (out, text[i++]);
  }
  return g_string_free (out, FALSE);
}

static gboolean
copy_tree (const char *from, const char *to, const Subst *pairs, guint n, GError **error)
{
  g_autoptr (GDir) dir = g_dir_open (from, 0, error);
  const char *name;

  if (!dir)
    return FALSE;
  if (g_mkdir_with_parents (to, 0755) != 0) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "cannot make %s: %s", to, g_strerror (errno));
    return FALSE;
  }
  while ((name = g_dir_read_name (dir))) {
    g_autofree char *src = g_build_filename (from, name, NULL);
    /* a template's .gitignore is kept as gitignore: Debian's source packages leave out every .gitignore (dpkg-source's
     * default), and the template would arrive without it */
    g_autofree char *new_name = !strcmp (name, "gitignore") ? g_strdup (".gitignore")
                                                             : substitute (name, strlen (name), pairs, n);
    g_autofree char *dst = g_build_filename (to, new_name, NULL);
    GStatBuf st;

    /* a link in a template is not followed (and a template has none) */
    if (g_lstat (src, &st) != 0 || S_ISLNK (st.st_mode))
      continue;
    if (S_ISDIR (st.st_mode)) {
      if (!copy_tree (src, dst, pairs, n, error))
        return FALSE;
    } else if (S_ISREG (st.st_mode)) {
      g_autofree char *data = NULL;
      g_autofree char *out = NULL;
      gsize len;

      if (!g_file_get_contents (src, &data, &len, error))
        return FALSE;
      /* text is substituted; anything with a NUL in it is copied as it is */
      out = memchr (data, 0, len) ? NULL : substitute (data, len, pairs, n);
      if (!g_file_set_contents (dst, out ? out : data, out ? (gssize) strlen (out) : (gssize) len, error))
        return FALSE;
      g_chmod (dst, (st.st_mode & S_IXUSR) ? 0755 : 0644);
    }
  }
  return TRUE;
}

/* a new project's icon: the template's data/<app id>.svg replaced by a Font Awesome glyph, the one the app's name asks
 * for ("Tip calculator": the calculator) or one by its id, white on a colour of the palette (vd-icon.h). A template
 * without that file is left as it is */
static gboolean
default_icon (const char *dir, const char *app_id, const char *name, GError **error)
{
  g_autofree char *file = g_strdup_printf ("%s/data/%s.svg", dir, app_id);
  g_autofree char *svg = NULL, *color = NULL;
  const char *glyph;

  if (!g_file_test (file, G_FILE_TEST_IS_REGULAR))
    return TRUE;
  vd_icon_default (name, app_id, &glyph, &color);
  svg = vd_icon_svg (glyph, color, error);
  return svg && g_file_set_contents (file, svg, -1, error);
}

gboolean
devd_project_set_icon (const char *app_id, const char *glyph, const char *color, GError **error)
{
  g_autofree char *dir = devd_project_path (app_id, error);
  g_autofree char *file = NULL, *svg = NULL;
  GError *local = NULL;

  if (!dir)
    return FALSE;
  file = g_strdup_printf ("%s/data/%s.svg", dir, app_id);
  if (!g_file_test (file, G_FILE_TEST_IS_REGULAR) || g_file_test (file, G_FILE_TEST_IS_SYMLINK)) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FILE_NOT_FOUND, "the project has no data/%s.svg", app_id);
    return FALSE;
  }
  if (!(svg = vd_icon_svg (glyph, color, &local))) {
    g_set_error_literal (error, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS, local->message);
    g_clear_error (&local);
    return FALSE;
  }
  if (!g_file_set_contents (file, svg, -1, &local)) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "cannot write the icon: %s", local->message);
    g_clear_error (&local);
    return FALSE;
  }
  return TRUE;
}

char *
devd_project_create (const char *template, const char *app_id, const char *name, GError **error)
{
  g_autofree char *templates = devd_templates_dir ();
  g_autofree char *source = NULL;
  g_autofree char *projects = devd_projects_dir ();
  g_autofree char *dest = NULL;
  g_autofree char *tmp = NULL;
  g_autofree char *path = NULL;
  g_autofree char *last = NULL;
  g_autofree char *exe = NULL;
  GError *local = NULL;
  Subst pairs[5];

  if (!template_name_is_valid (template)) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS, "\"%s\" is not the name of a template", template);
    return NULL;
  }
  source = g_build_filename (templates, template, NULL);
  if (!g_file_test (source, G_FILE_TEST_IS_DIR)) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS, "there is no template \"%s\"", template);
    return NULL;
  }
  if (!vd_app_id_is_valid (app_id)) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS,
                 "\"%s\" is not an app id: dotted parts of letters, digits and underscores, at least two, none "
                 "starting with a digit, like top.example.notes", app_id);
    return NULL;
  }
  if (!vd_app_name_is_valid (name)) {
    g_set_error_literal (error, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS,
                         "the name must be 1 to 64 characters, without quotes, backslashes, < > & or control or "
                         "invisible formatting characters");
    return NULL;
  }

  dest = g_build_filename (projects, app_id, NULL);
  if (g_file_test (dest, G_FILE_TEST_EXISTS) || g_file_test (dest, G_FILE_TEST_IS_SYMLINK)) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FILE_EXISTS, "there is a project %s already", app_id);
    return NULL;
  }
  if (g_mkdir_with_parents (projects, 0755) != 0) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "cannot make %s: %s", projects, g_strerror (errno));
    return NULL;
  }

  last = g_strdup (strrchr (app_id, '.') + 1);
  exe = g_ascii_strdown (last, -1);
  pairs[0] = (Subst) { "@APP_ID@", g_strdup (app_id) };
  pairs[1] = (Subst) { "@APP_NAME@", g_strdup (name) };
  pairs[2] = (Subst) { "@APP_EXE@", exe };
  pairs[3] = (Subst) { "@APP_PATH@", vd_app_id_to_path (app_id) };
  pairs[4] = (Subst) { "@APP_VERSION@", g_strdup ("0.1.0") };

  /* made beside the project and moved into place, so a failed copy leaves nothing a later list would show */
  tmp = g_strdup_printf ("%s/.new-%s-%u", projects, app_id, g_random_int ());
  if (!copy_tree (source, tmp, pairs, G_N_ELEMENTS (pairs), &local)) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "cannot copy the template: %s", local->message);
    g_clear_error (&local);
    devd_remove_tree (tmp);
  } else if (!default_icon (tmp, app_id, name, &local)) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "cannot make the icon: %s", local->message);
    g_clear_error (&local);
    devd_remove_tree (tmp);
  } else if (g_rename (tmp, dest) != 0) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "cannot make %s: %s", dest, g_strerror (errno));
    devd_remove_tree (tmp);
  } else {
    path = g_strdup (dest);
  }
  g_free (pairs[0].value);
  g_free (pairs[1].value);
  g_free (pairs[3].value);
  g_free (pairs[4].value);
  return g_steal_pointer (&path);
}

/* ---- projects -------------------------------------------------------------------------------------------------- */

char *
devd_project_path (const char *app_id, GError **error)
{
  char *path;

  if (!vd_app_id_is_valid (app_id)) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS, "\"%s\" is not an app id", app_id);
    return NULL;
  }
  path = devd_project_dir (app_id);
  if (!g_file_test (path, G_FILE_TEST_IS_DIR) || g_file_test (path, G_FILE_TEST_IS_SYMLINK)) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FILE_NOT_FOUND, "there is no project %s", app_id);
    g_free (path);
    return NULL;
  }
  return path;
}

VdManifest *
devd_project_manifest (const char *app_id, GError **error)
{
  g_autofree char *dir = devd_project_path (app_id, error);
  g_autofree char *file = NULL;
  GError *local = NULL;
  VdManifest *m;

  if (!dir)
    return NULL;
  file = g_build_filename (dir, VD_MANIFEST_FILE, NULL);
  m = vd_manifest_load (file, &local);
  if (!m) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "%s: %s", VD_MANIFEST_FILE, local->message);
    g_clear_error (&local);
  }
  return m;
}

static int
compare_projects (gconstpointer a, gconstpointer b)
{
  return strcmp ((*(DevdProject *const *) a)->id, (*(DevdProject *const *) b)->id);
}

GPtrArray *
devd_project_list (void)
{
  GPtrArray *list = g_ptr_array_new_with_free_func ((GDestroyNotify) devd_project_free);
  g_autofree char *root = devd_projects_dir ();
  g_autoptr (GDir) dir = g_dir_open (root, 0, NULL);
  const char *name;

  while (dir && (name = g_dir_read_name (dir))) {
    g_autofree char *path = NULL;
    g_autoptr (VdManifest) m = NULL;
    DevdProject *p;

    if (!vd_app_id_is_valid (name) || !(path = devd_project_path (name, NULL)))
      continue;
    m = devd_project_manifest (name, NULL);
    p = g_new0 (DevdProject, 1);
    p->id = g_strdup (name);
    p->name = g_strdup (m && m->name ? m->name : "");
    p->version = g_strdup (m && m->version ? m->version : "");
    p->path = g_steal_pointer (&path);
    g_ptr_array_add (list, p);
  }
  g_ptr_array_sort (list, compare_projects);
  return list;
}

/* a file the manifest names: there, and a plain file of the project's (not a link out of it) */
static void
check_file (GPtrArray *problems, const char *dir, const char *where, const char *rel)
{
  g_autofree char *path = g_build_filename (dir, rel, NULL);
  GStatBuf st;

  if (g_lstat (path, &st) != 0)
    g_ptr_array_add (problems, g_strdup_printf ("%s: %s is not in the project", where, rel));
  else if (!S_ISREG (st.st_mode))
    g_ptr_array_add (problems, g_strdup_printf ("%s: %s is not a plain file", where, rel));
}

GPtrArray *
devd_project_validate (const char *app_id, GError **error)
{
  g_autofree char *dir = devd_project_path (app_id, error);
  g_autoptr (VdManifest) m = NULL;
  g_autofree char *file = NULL;
  g_autofree char *meson = NULL;
  GPtrArray *problems;
  GError *local = NULL;

  if (!dir)
    return NULL;
  problems = g_ptr_array_new_with_free_func (g_free);
  file = g_build_filename (dir, VD_MANIFEST_FILE, NULL);
  m = vd_manifest_load (file, &local);
  if (!m) {
    g_ptr_array_add (problems, g_strdup_printf ("%s: %s", VD_MANIFEST_FILE, local->message));
    g_clear_error (&local);
  } else {
    for (guint i = 0; i < m->problems->len; i++)
      g_ptr_array_add (problems, g_strdup (m->problems->pdata[i]));
    if (m->id && strcmp (m->id, app_id))
      g_ptr_array_add (problems, g_strdup_printf ("app.id: %s is not the project's directory name, %s", m->id, app_id));
    if (m->icon)
      check_file (problems, dir, "market.icon", m->icon);
    for (int i = 0; m->screenshots[i]; i++)
      if (vd_path_is_safe (m->screenshots[i]))
        check_file (problems, dir, "market.screenshots", m->screenshots[i]);
  }
  meson = g_build_filename (dir, "meson.build", NULL);
  if (!g_file_test (meson, G_FILE_TEST_IS_REGULAR))
    g_ptr_array_add (problems, g_strdup ("meson.build: is not in the project"));
  return problems;
}

char *
devd_project_executable (const char *app_id, GError **error)
{
  g_autoptr (VdManifest) m = devd_project_manifest (app_id, error);
  g_autofree char *rel = NULL;
  g_autofree char *build = NULL;

  if (!m)
    return NULL;
  if (m->id && strcmp (m->id, app_id)) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "%s names %s, not %s", VD_MANIFEST_FILE, m->id, app_id);
    return NULL;
  }
  rel = vd_manifest_executable (m);
  if (!rel) {
    g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "%s does not say where the program is", VD_MANIFEST_FILE);
    return NULL;
  }
  build = devd_build_dir (app_id);
  return g_build_filename (build, rel, NULL);
}

gboolean
devd_project_is_built (const char *app_id)
{
  g_autofree char *exe = devd_project_executable (app_id, NULL);

  return exe && g_file_test (exe, G_FILE_TEST_IS_REGULAR) && g_file_test (exe, G_FILE_TEST_IS_EXECUTABLE);
}
