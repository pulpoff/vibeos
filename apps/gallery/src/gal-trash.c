/* gal-trash (gal-trash.h). */
#include "gal-trash.h"

#include <errno.h>
#include <gio/gunixmounts.h>
#include <glib/gstdio.h>
#include <string.h>
#include <unistd.h>

gboolean
gal_trash_file (const char *path, GCancellable *cancellable, GError **error)
{
  g_autoptr(GFile) file = g_file_new_for_path (path);

  return g_file_trash (file, cancellable, error);
}

/* The trash directories `path` may have gone to (the freedesktop.org Trash specification, as GLib's local trash
 * writes it): the home trash, whose items' Path is absolute, and the top of the file's mount's, whose Path is
 * relative to that top. Each as (trash dir, the top Path is relative to, or NULL). */
static void
trash_dirs (const char *path, GPtrArray *dirs, GPtrArray *tops)
{
  g_autoptr(GUnixMountEntry) mount = g_unix_mount_entry_for (path, NULL);
  const char *top = mount ? g_unix_mount_entry_get_mount_path (mount) : NULL;

  g_ptr_array_add (dirs, g_build_filename (g_get_user_data_dir (), "Trash", NULL));
  g_ptr_array_add (tops, NULL);
  if (top && strcmp (top, "/"))
    {
      g_autofree char *uid = g_strdup_printf ("%u", (guint) getuid ());
      g_autofree char *trash_uid = g_strdup_printf (".Trash-%u", (guint) getuid ());

      g_ptr_array_add (dirs, g_build_filename (top, ".Trash", uid, NULL));
      g_ptr_array_add (tops, g_strdup (top));
      g_ptr_array_add (dirs, g_build_filename (top, trash_uid, NULL));
      g_ptr_array_add (tops, g_strdup (top));
    }
}

/* the original path an info file names, absolute; NULL if it names none */
static char *
info_path (const char *info_file, const char *top, char **date)
{
  g_autoptr(GKeyFile) key = g_key_file_new ();
  g_autofree char *escaped = NULL;
  g_autofree char *unescaped = NULL;

  if (!g_key_file_load_from_file (key, info_file, G_KEY_FILE_NONE, NULL)
      || !(escaped = g_key_file_get_string (key, "Trash Info", "Path", NULL))
      || !(unescaped = g_uri_unescape_string (escaped, NULL)))
    return NULL;
  *date = g_key_file_get_string (key, "Trash Info", "DeletionDate", NULL);
  if (g_path_is_absolute (unescaped))
    return g_steal_pointer (&unescaped);
  return top ? g_build_filename (top, unescaped, NULL) : NULL;
}

gboolean
gal_trash_restore (const char *path, GError **error)
{
  g_autoptr(GPtrArray) dirs = g_ptr_array_new_with_free_func (g_free);
  g_autoptr(GPtrArray) tops = g_ptr_array_new_with_free_func (g_free);
  g_autofree char *best_info = NULL, *best_file = NULL, *best_date = NULL;
  gint64 best_mtime = 0;

  trash_dirs (path, dirs, tops);
  for (guint i = 0; i < dirs->len; i++)
    {
      g_autofree char *info_dir = g_build_filename (dirs->pdata[i], "info", NULL);
      g_autoptr(GDir) d = g_dir_open (info_dir, 0, NULL);
      const char *name;

      while (d && (name = g_dir_read_name (d)))
        {
          g_autofree char *info = NULL, *orig = NULL, *date = NULL, *base = NULL, *file = NULL;
          GStatBuf st;

          if (!g_str_has_suffix (name, ".trashinfo"))
            continue;
          info = g_build_filename (info_dir, name, NULL);
          orig = info_path (info, tops->pdata[i], &date);
          if (!orig || strcmp (orig, path))
            continue;
          base = g_strndup (name, strlen (name) - strlen (".trashinfo"));
          file = g_build_filename (dirs->pdata[i], "files", base, NULL);
          if (g_lstat (file, &st) != 0 || g_stat (info, &st) != 0)
            continue;
          /* the latest deletion: the later date (ISO 8601, so it sorts as text), then the later info file */
          if (!best_info || g_strcmp0 (date, best_date) > 0
              || (!g_strcmp0 (date, best_date) && (gint64) st.st_mtime >= best_mtime))
            {
              g_free (best_info);
              g_free (best_file);
              g_free (best_date);
              best_info = g_steal_pointer (&info);
              best_file = g_steal_pointer (&file);
              best_date = g_steal_pointer (&date);
              best_mtime = st.st_mtime;
            }
        }
    }
  if (!best_info)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "%s is not in the trash", path);
      return FALSE;
    }
  if (g_file_test (path, G_FILE_TEST_EXISTS))
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS, "%s is there again", path);
      return FALSE;
    }
  {
    g_autofree char *parent = g_path_get_dirname (path);

    g_mkdir_with_parents (parent, 0755);
  }
  if (g_rename (best_file, path) != 0)
    {
      int saved = errno;

      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (saved), "Could not put back %s: %s", path,
                   g_strerror (saved));
      return FALSE;
    }
  g_unlink (best_info);
  return TRUE;
}
