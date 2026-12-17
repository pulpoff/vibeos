/* Reading the kernel's files (info-sysfs.h) */
#include "info-sysfs.h"

#include <errno.h>
#include <gio/gio.h>
#include <stdlib.h>
#include <string.h>

static char *root;

void
info_root_set (const char *path)
{
  g_free (root);
  root = path && *path && strcmp (path, "/") ? g_strdup (path) : NULL;
}

const char *
info_root_get (void)
{
  return root ? root : "/";
}

char *
info_path (const char *path)
{
  return root ? g_build_filename (root, path, NULL) : g_strdup (path);
}

char *
info_read (const char *path)
{
  g_autofree char *full = info_path (path);
  g_autoptr(GFile) file = NULL;
  g_autoptr(GFileInputStream) in = NULL;
  g_autoptr(GByteArray) bytes = g_byte_array_new ();
  guint8 buffer[4096];
  gssize n;
  char *text;

  /* a sysfs file says it is 4096 bytes whatever it holds, and some cannot be read at all (a sensor that is off
   * answers EINVAL or ENODATA): read what there is, as a stream */
  file = g_file_new_for_path (full);
  in = g_file_read (file, NULL, NULL);
  if (!in)
    return NULL;
  while ((n = g_input_stream_read (G_INPUT_STREAM (in), buffer, sizeof buffer, NULL, NULL)) > 0)
    {
      g_byte_array_append (bytes, buffer, n);
      if (bytes->len > 1024 * 1024)
        break;
    }
  if (n < 0 || bytes->len == 0)
    return NULL;
  g_byte_array_append (bytes, (const guint8 *) "", 1);
  text = (char *) g_byte_array_free (g_steal_pointer (&bytes), FALSE);
  g_strchomp (text);
  if (!*text)
    {
      g_free (text);
      return NULL;
    }
  return text;
}

char *
info_read_line (const char *path)
{
  char *text = info_read (path), *nl;

  if (!text)
    return NULL;
  if ((nl = strchr (text, '\n')))
    *nl = '\0';
  g_strstrip (text);
  if (!*text)
    g_clear_pointer (&text, g_free);
  return text;
}

gboolean
info_read_int (const char *path, gint64 *value)
{
  g_autofree char *text = info_read_line (path);
  char *end;
  gint64 v;

  if (!text)
    return FALSE;
  errno = 0;
  v = g_ascii_strtoll (text, &end, 0);
  if (end == text || errno)
    return FALSE;
  *value = v;
  return TRUE;
}

gboolean
info_read_double (const char *path, double *value)
{
  g_autofree char *text = info_read_line (path);
  char *end;
  double v;

  if (!text)
    return FALSE;
  v = g_ascii_strtod (text, &end);
  if (end == text)
    return FALSE;
  *value = v;
  return TRUE;
}

char *
info_readf (const char *format, ...)
{
  g_autofree char *path = NULL;
  va_list args;

  va_start (args, format);
  path = g_strdup_vprintf (format, args);
  va_end (args);
  return info_read_line (path);
}

gboolean
info_read_intf (gint64 *value, const char *format, ...)
{
  g_autofree char *path = NULL;
  va_list args;

  va_start (args, format);
  path = g_strdup_vprintf (format, args);
  va_end (args);
  return info_read_int (path, value);
}

gboolean
info_exists (const char *path)
{
  g_autofree char *full = info_path (path);

  return g_file_test (full, G_FILE_TEST_EXISTS);
}

static int
natural (gconstpointer a, gconstpointer b)
{
  const char *x = *(const char *const *) a, *y = *(const char *const *) b;
  g_autofree char *kx = g_utf8_collate_key_for_filename (x, -1);
  g_autofree char *ky = g_utf8_collate_key_for_filename (y, -1);
  int c = strcmp (kx, ky);

  return c ? c : strcmp (x, y);
}

GPtrArray *
info_dir (const char *path, const char *prefix)
{
  g_autofree char *full = info_path (path);
  g_autoptr(GDir) dir = g_dir_open (full, 0, NULL);
  GPtrArray *names = g_ptr_array_new_with_free_func (g_free);
  const char *name;

  if (!dir)
    return names;
  while ((name = g_dir_read_name (dir)))
    if (!prefix || g_str_has_prefix (name, prefix))
      g_ptr_array_add (names, g_strdup (name));
  g_ptr_array_sort (names, natural);
  return names;
}

char *
info_link (const char *path)
{
  g_autofree char *full = info_path (path);
  g_autofree char *target = g_file_read_link (full, NULL);
  g_autofree char *dir = NULL, *real_dir = NULL, *real_root = NULL;
  const char *base;

  if (!target)
    return NULL;
  if (g_path_is_absolute (target))
    return g_canonicalize_filename (target, "/");
  /* a relative link goes from the directory it is really in: /sys/class/drm/card2 is itself a link into
   * /sys/devices, and card2/device's "../../../18500000.gpu" counts from there */
  dir = g_path_get_dirname (full);
  real_dir = realpath (dir, NULL);
  real_root = root ? realpath (root, NULL) : NULL;
  base = real_dir;
  if (real_dir && real_root)
    {
      gsize n = strlen (real_root);

      base = !strncmp (real_dir, real_root, n) && (real_dir[n] == '/' || !real_dir[n]) ? real_dir + n : NULL;
      if (base && !*base)
        base = "/";
    }
  if (!base)
    {
      g_free (real_dir);
      real_dir = g_path_get_dirname (path);
      base = real_dir;
    }
  return g_canonicalize_filename (target, base);
}

char **
info_read_strv (const char *path)
{
  g_autofree char *full = info_path (path);
  g_autofree char *data = NULL;
  gsize len = 0;
  GPtrArray *out = g_ptr_array_new ();

  if (g_file_get_contents (full, &data, &len, NULL))
    for (gsize i = 0; i < len;)
      {
        gsize n = strnlen (data + i, len - i);
        g_autofree char *item = g_strndup (data + i, n);

        g_strstrip (item);
        if (*item)
          g_ptr_array_add (out, g_steal_pointer (&item));
        i += n + 1;
      }
  g_ptr_array_add (out, NULL);
  return (char **) g_ptr_array_free (out, FALSE);
}

char *
info_keyfile_get (const char *text, const char *key)
{
  gsize n = strlen (key);

  for (const char *line = text; line && *line;)
    {
      const char *end = strchrnul (line, '\n');

      if ((gsize) (end - line) > n && !strncmp (line, key, n) && line[n] == '=')
        {
          g_autofree char *value = g_strndup (line + n + 1, end - line - n - 1);
          gsize len;

          g_strstrip (value);
          len = strlen (value);
          if (len >= 2 && (value[0] == '"' || value[0] == '\'') && value[len - 1] == value[0])
            {
              value[len - 1] = '\0';
              return g_strdup (value + 1);
            }
          return g_steal_pointer (&value);
        }
      line = *end ? end + 1 : end;
    }
  return NULL;
}
