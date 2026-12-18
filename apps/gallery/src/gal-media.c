/* gal-media (gal-media.h). */
#include "gal-media.h"
#include "gal-exif.h"

#include <gio/gunixmounts.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>

/* ---- an item ---- */

GalMedia *
gal_media_ref (GalMedia *media)
{
  return g_atomic_rc_box_acquire (media);
}

static void
media_clear (gpointer data)
{
  GalMedia *media = data;

  g_free (media->path);
  g_free (media->dir);
  g_free (media->album);
}

void
gal_media_unref (GalMedia *media)
{
  if (media)
    g_atomic_rc_box_release_full (media, media_clear);
}

static const struct {
  const char *ext, *type;
} types[] = {
  { "jpg", "image/jpeg" }, { "jpeg", "image/jpeg" }, { "jpe", "image/jpeg" }, { "png", "image/png" },
  { "webp", "image/webp" }, { "gif", "image/gif" }, { "heic", "image/heif" }, { "heif", "image/heif" },
  { "avif", "image/avif" }, { "bmp", "image/bmp" }, { "tif", "image/tiff" }, { "tiff", "image/tiff" },
  { "jxl", "image/jxl" },
  { "mp4", "video/mp4" }, { "m4v", "video/mp4" }, { "mov", "video/quicktime" }, { "webm", "video/webm" },
  { "mkv", "video/x-matroska" }, { "3gp", "video/3gpp" }, { "avi", "video/x-msvideo" }, { "ogv", "video/ogg" },
};

const char *
gal_media_type_for_name (const char *name)
{
  const char *dot = strrchr (name, '.');

  if (!dot || dot == name)
    return NULL;
  for (guint i = 0; i < G_N_ELEMENTS (types); i++)
    if (!g_ascii_strcasecmp (dot + 1, types[i].ext))
      return types[i].type;
  return NULL;
}

gboolean
gal_media_is_media_name (const char *name)
{
  /* hidden files, and the Camera's half-written ".pending-" ones, are not shown */
  return name[0] != '.' && gal_media_type_for_name (name) != NULL;
}

/* ---- the roots ---- */

static char *
user_dir (GUserDirectory kind, const char *fallback)
{
  const char *dir = g_get_user_special_dir (kind);

  /* no user-dirs entry, or one that is the home folder itself (xdg-user-dirs' way of saying "none") */
  if (!dir || !g_strcmp0 (dir, g_get_home_dir ()))
    return g_build_filename (g_get_home_dir (), fallback, NULL);
  return g_strdup (dir);
}

char **
gal_media_camera_dirs (void)
{
  g_autofree char *pictures = user_dir (G_USER_DIRECTORY_PICTURES, "Pictures");
  g_autofree char *videos = user_dir (G_USER_DIRECTORY_VIDEOS, "Videos");
  GStrvBuilder *b = g_strv_builder_new ();
  char **dirs;

  /* where the Camera app puts what it takes (apps/camera/src/cam-storage.c) */
  g_strv_builder_take (b, g_build_filename (pictures, "Camera", NULL));
  g_strv_builder_take (b, g_build_filename (videos, "Camera", NULL));
  dirs = g_strv_builder_end (b);
  g_strv_builder_unref (b);
  return dirs;
}

static gboolean
is_inside (const char *path, const char *dir)
{
  size_t n = strlen (dir);

  return !strncmp (path, dir, n) && (path[n] == '/' || path[n] == '\0');
}

char **
gal_media_roots (void)
{
  g_autoptr(GPtrArray) roots = g_ptr_array_new_with_free_func (g_free);
  GList *mounts = g_unix_mount_entries_get (NULL);
  char **out;

  g_ptr_array_add (roots, user_dir (G_USER_DIRECTORY_PICTURES, "Pictures"));
  g_ptr_array_add (roots, user_dir (G_USER_DIRECTORY_VIDEOS, "Videos"));
  g_ptr_array_add (roots, user_dir (G_USER_DIRECTORY_DOWNLOAD, "Downloads"));
  /* a card or a USB stick from a phone or a camera: its DCIM folder */
  for (GList *l = mounts; l; l = l->next)
    {
      const char *top = g_unix_mount_entry_get_mount_path (l->data);

      if (g_str_has_prefix (top, "/media/") || g_str_has_prefix (top, "/run/media/"))
        {
          g_autofree char *dcim = g_build_filename (top, "DCIM", NULL);

          if (g_file_test (dcim, G_FILE_TEST_IS_DIR))
            g_ptr_array_add (roots, g_steal_pointer (&dcim));
        }
    }
  g_list_free_full (mounts, (GDestroyNotify) g_unix_mount_entry_free);
  /* none inside another (Downloads in Pictures), none twice */
  for (guint i = 0; i < roots->len;)
    {
      gboolean inner = FALSE;

      for (guint j = 0; j < roots->len && !inner; j++)
        if (i != j && is_inside (roots->pdata[i], roots->pdata[j])
            && (strcmp (roots->pdata[i], roots->pdata[j]) || j < i))
          inner = TRUE;
      if (inner)
        g_ptr_array_remove_index (roots, i);
      else
        i++;
    }
  g_ptr_array_add (roots, NULL);
  out = (char **) g_ptr_array_steal (roots, NULL);
  return out;
}

/* ---- the cache ---- */

typedef struct {
  gint64 mtime;
  goffset size;
  gint64 taken;
} CacheEntry;

struct _GalCache {
  char       *file;
  GHashTable *entries;   /* path -> CacheEntry */
  GHashTable *seen;      /* the paths asked for since it was loaded: only those are saved */
  GMutex      lock;
  guint       reads;
  gboolean    changed;
};

GalCache *
gal_cache_new (const char *file)
{
  GalCache *cache = g_new0 (GalCache, 1);
  g_autofree char *text = NULL;
  char **lines;

  cache->file = file ? g_strdup (file) : g_build_filename (g_get_user_cache_dir (), "vibeos-gallery", "media.tsv",
                                                           NULL);
  cache->entries = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
  cache->seen = g_hash_table_new (g_str_hash, g_str_equal);
  g_mutex_init (&cache->lock);
  if (!g_file_get_contents (cache->file, &text, NULL, NULL))
    return cache;
  /* "1" on the first line (the format), then: mtime \t size \t taken \t path */
  lines = g_strsplit (text, "\n", -1);
  if (lines[0] && !strcmp (lines[0], "vibeos-gallery-media 1"))
    for (char **l = lines + 1; *l; l++)
      {
        char **f = g_strsplit (*l, "\t", 4);

        if (g_strv_length (f) == 4 && f[3][0] == '/')
          {
            CacheEntry *e = g_new (CacheEntry, 1);

            e->mtime = g_ascii_strtoll (f[0], NULL, 10);
            e->size = g_ascii_strtoll (f[1], NULL, 10);
            e->taken = g_ascii_strtoll (f[2], NULL, 10);
            g_hash_table_replace (cache->entries, g_strdup (f[3]), e);
          }
        g_strfreev (f);
      }
  g_strfreev (lines);
  return cache;
}

void
gal_cache_free (GalCache *cache)
{
  if (!cache)
    return;
  g_hash_table_unref (cache->seen);
  g_hash_table_unref (cache->entries);
  g_mutex_clear (&cache->lock);
  g_free (cache->file);
  g_free (cache);
}

guint
gal_cache_get_reads (GalCache *cache)
{
  return cache->reads;
}

gboolean
gal_cache_save (GalCache *cache)
{
  g_autoptr(GString) out = g_string_new ("vibeos-gallery-media 1\n");
  g_autofree char *dir = g_path_get_dirname (cache->file);
  GHashTableIter iter;
  gpointer key, value;
  gboolean ok;

  g_mutex_lock (&cache->lock);
  if (!cache->changed && g_hash_table_size (cache->seen) == g_hash_table_size (cache->entries))
    {
      g_mutex_unlock (&cache->lock);
      return TRUE;
    }
  /* the files gone since are left out: only what the last scan looked at is kept */
  g_hash_table_iter_init (&iter, cache->entries);
  while (g_hash_table_iter_next (&iter, &key, &value))
    {
      CacheEntry *e = value;

      if (!g_hash_table_contains (cache->seen, key))
        {
          g_hash_table_iter_remove (&iter);
          continue;
        }
      if (strchr (key, '\n') || strchr (key, '\t'))
        continue;
      g_string_append_printf (out, "%" G_GINT64_FORMAT "\t%" G_GINT64_FORMAT "\t%" G_GINT64_FORMAT "\t%s\n",
                              e->mtime, (gint64) e->size, e->taken, (const char *) key);
    }
  cache->changed = FALSE;
  g_mutex_unlock (&cache->lock);
  g_mkdir_with_parents (dir, 0700);
  ok = g_file_set_contents_full (cache->file, out->str, out->len, G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL);
  return ok;
}

/* when the file was taken: from the cache while the file is unchanged, else read */
static gint64
taken_for (GalCache *cache, const char *path, const struct stat *st, gboolean video)
{
  gint64 taken = st->st_mtime;
  CacheEntry *e;

  if (cache)
    {
      gpointer key = NULL, value = NULL;

      g_mutex_lock (&cache->lock);
      if (g_hash_table_lookup_extended (cache->entries, path, &key, &value)
          && (e = value)->mtime == st->st_mtime && e->size == st->st_size)
        {
          g_hash_table_add (cache->seen, key);
          taken = e->taken;
          g_mutex_unlock (&cache->lock);
          return taken;
        }
      g_mutex_unlock (&cache->lock);
    }
  /* a video's time is its file's (the Camera names it by the time, and writes it then) */
  if (!video)
    gal_exif_read_taken (path, &taken);
  if (cache)
    {
      char *key = g_strdup (path);

      e = g_new (CacheEntry, 1);
      e->mtime = st->st_mtime;
      e->size = st->st_size;
      e->taken = taken;
      g_mutex_lock (&cache->lock);
      /* (seen holds the old key, which the replace frees) */
      g_hash_table_remove (cache->seen, path);
      g_hash_table_replace (cache->entries, key, e);
      g_hash_table_add (cache->seen, key);
      cache->reads++;
      cache->changed = TRUE;
      g_mutex_unlock (&cache->lock);
    }
  return taken;
}

static char *
album_for_dir (const char *dir, char **camera)
{
  for (char **c = camera; c && *c; c++)
    if (!strcmp (dir, *c))
      return g_strdup (GAL_ALBUM_CAMERA);
  return g_strdup (dir);
}

static GalMedia *
media_new (const char *path, const char *dir, const struct stat *st, GalCache *cache, char **camera)
{
  GalMedia *media;
  const char *type = gal_media_type_for_name (path);

  media = g_atomic_rc_box_new0 (GalMedia);
  media->path = g_strdup (path);
  media->dir = g_strdup (dir);
  media->album = album_for_dir (dir, camera);
  media->video = type && g_str_has_prefix (type, "video/");
  media->mtime = st->st_mtime;
  media->size = st->st_size;
  media->taken = taken_for (cache, path, st, media->video);
  return media;
}

GalMedia *
gal_media_new_for_path (const char *path, GalCache *cache)
{
  g_autofree char *base = g_path_get_basename (path);
  g_autofree char *dir = g_path_get_dirname (path);
  g_auto(GStrv) camera = gal_media_camera_dirs ();
  struct stat st;

  if (!gal_media_is_media_name (base) || g_stat (path, &st) != 0 || !S_ISREG (st.st_mode))
    return NULL;
  return media_new (path, dir, &st, cache, camera);
}

GalMedia *
gal_media_new_for_picture (const char *path)
{
  g_autofree char *dir = g_path_get_dirname (path);
  g_autofree char *type = NULL;
  g_auto(GStrv) camera = NULL;
  struct stat st;

  if (g_stat (path, &st) != 0 || !S_ISREG (st.st_mode))
    return NULL;
  if (!gal_media_type_for_name (path))
    {
      /* a kind of picture the library does not look for (SVG, TGA, OpenEXR…): by its name, or by what it holds */
      g_autofree char *guess = g_content_type_guess (path, NULL, 0, NULL);
      g_autofree char *mime = g_content_type_get_mime_type (guess);

      if (!mime || !g_str_has_prefix (mime, "image/"))
        return NULL;
    }
  camera = gal_media_camera_dirs ();
  return media_new (path, dir, &st, NULL, camera);
}

int
gal_media_compare (gconstpointer a, gconstpointer b)
{
  const GalMedia *x = *(GalMedia *const *) a, *y = *(GalMedia *const *) b;

  if (x->taken != y->taken)
    return x->taken > y->taken ? -1 : 1;
  /* the Camera's names are its times to the millisecond: the later name is the later photo */
  return -strcmp (x->path, y->path);
}

static void
scan_dir (const char *dir, int depth, GalCache *cache, char **camera, GPtrArray *out, GPtrArray *dirs,
          GHashTable *visited, GCancellable *cancellable)
{
  g_autoptr(GDir) d = NULL;
  g_autoptr(GPtrArray) subdirs = NULL;
  const char *name;
  struct stat st;
  g_autofree char *key = NULL;

  if (g_cancellable_is_cancelled (cancellable) || g_stat (dir, &st) != 0 || !S_ISDIR (st.st_mode))
    return;
  /* a folder reached twice (a link to it, a bind mount) is searched once */
  key = g_strdup_printf ("%" G_GUINT64_FORMAT ":%" G_GUINT64_FORMAT, (guint64) st.st_dev, (guint64) st.st_ino);
  if (!g_hash_table_add (visited, g_steal_pointer (&key)))
    return;
  if (!(d = g_dir_open (dir, 0, NULL)))
    return;
  if (dirs)
    g_ptr_array_add (dirs, g_strdup (dir));
  subdirs = g_ptr_array_new_with_free_func (g_free);
  while ((name = g_dir_read_name (d)))
    {
      g_autofree char *path = NULL;

      if (name[0] == '.')
        continue;
      path = g_build_filename (dir, name, NULL);
      if (gal_media_type_for_name (name))
        {
          if (g_stat (path, &st) == 0 && S_ISREG (st.st_mode) && st.st_size > 0)
            g_ptr_array_add (out, media_new (path, dir, &st, cache, camera));
        }
      else if (depth < GAL_MAX_DEPTH && g_stat (path, &st) == 0 && S_ISDIR (st.st_mode))
        g_ptr_array_add (subdirs, g_steal_pointer (&path));
    }
  for (guint i = 0; i < subdirs->len; i++)
    scan_dir (subdirs->pdata[i], depth + 1, cache, camera, out, dirs, visited, cancellable);
}

GPtrArray *
gal_scan (const char *const *roots, GalCache *cache, GPtrArray *dirs, GCancellable *cancellable)
{
  GPtrArray *out = g_ptr_array_new_with_free_func ((GDestroyNotify) gal_media_unref);
  g_auto(GStrv) own = roots ? NULL : gal_media_roots ();
  g_auto(GStrv) camera = gal_media_camera_dirs ();
  g_autoptr(GHashTable) visited = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);

  /* a new full scan: what it does not find again is dropped from the cache when it is saved */
  if (cache)
    {
      g_mutex_lock (&cache->lock);
      g_hash_table_remove_all (cache->seen);
      g_mutex_unlock (&cache->lock);
    }
  for (const char *const *r = roots ? roots : (const char *const *) own; *r; r++)
    scan_dir (*r, 0, cache, camera, out, dirs, visited, cancellable);
  g_ptr_array_sort (out, gal_media_compare);
  return out;
}

GPtrArray *
gal_scan_folder (const char *dir, GalCache *cache)
{
  GPtrArray *out = g_ptr_array_new_with_free_func ((GDestroyNotify) gal_media_unref);
  g_auto(GStrv) camera = gal_media_camera_dirs ();
  g_autoptr(GDir) d = g_dir_open (dir, 0, NULL);
  const char *name;

  while (d && (name = g_dir_read_name (d)))
    {
      g_autofree char *path = g_build_filename (dir, name, NULL);
      struct stat st;

      if (gal_media_is_media_name (name) && g_stat (path, &st) == 0 && S_ISREG (st.st_mode) && st.st_size > 0)
        g_ptr_array_add (out, media_new (path, dir, &st, cache, camera));
    }
  g_ptr_array_sort (out, gal_media_compare);
  return out;
}

/* ---- albums ---- */

void
gal_album_free (GalAlbum *album)
{
  g_free (album->id);
  g_free (album->name);
  g_ptr_array_unref (album->items);
  g_free (album);
}

static int
album_compare (gconstpointer a, gconstpointer b)
{
  const GalAlbum *x = *(GalAlbum *const *) a, *y = *(GalAlbum *const *) b;
  gboolean xc = !strcmp (x->id, GAL_ALBUM_CAMERA), yc = !strcmp (y->id, GAL_ALBUM_CAMERA);
  int newest;

  if (xc != yc)
    return xc ? -1 : 1;
  /* the album with the newest item first */
  newest = gal_media_compare (&x->items->pdata[0], &y->items->pdata[0]);
  return newest ? newest : g_utf8_collate (x->name, y->name);
}

GPtrArray *
gal_albums (GPtrArray *media)
{
  g_autoptr(GHashTable) by_id = g_hash_table_new (g_str_hash, g_str_equal);
  GPtrArray *albums = g_ptr_array_new_with_free_func ((GDestroyNotify) gal_album_free);

  /* media is newest first, so each album's items are too */
  for (guint i = 0; i < media->len; i++)
    {
      GalMedia *m = media->pdata[i];
      GalAlbum *album = g_hash_table_lookup (by_id, m->album);

      if (!album)
        {
          album = g_new0 (GalAlbum, 1);
          album->id = g_strdup (m->album);
          album->name = strcmp (m->album, GAL_ALBUM_CAMERA) ? g_path_get_basename (m->dir) : NULL;
          album->items = g_ptr_array_new_with_free_func ((GDestroyNotify) gal_media_unref);
          g_hash_table_insert (by_id, album->id, album);
          g_ptr_array_add (albums, album);
        }
      g_ptr_array_add (album->items, gal_media_ref (m));
    }
  g_ptr_array_sort (albums, album_compare);
  return albums;
}

GPtrArray *
gal_media_filter_album (GPtrArray *media, const char *album)
{
  GPtrArray *out = g_ptr_array_new_with_free_func ((GDestroyNotify) gal_media_unref);

  for (guint i = 0; i < media->len; i++)
    if (!strcmp (((GalMedia *) media->pdata[i])->album, album))
      g_ptr_array_add (out, gal_media_ref (media->pdata[i]));
  return out;
}

GPtrArray *
gal_media_filter_videos (GPtrArray *media, gboolean videos)
{
  GPtrArray *out = g_ptr_array_new_with_free_func ((GDestroyNotify) gal_media_unref);

  for (guint i = 0; i < media->len; i++)
    if (((GalMedia *) media->pdata[i])->video == videos)
      g_ptr_array_add (out, gal_media_ref (media->pdata[i]));
  return out;
}

/* ---- the kinds asked for ---- */

static gboolean
pattern_matches (const char *type, const char *pattern)
{
  size_t n = strlen (pattern);

  if (!strcmp (pattern, "*/*") || !strcmp (pattern, "*"))
    return TRUE;
  /* a kind and a star ("image/" and "*"): every type of that kind */
  if (n >= 2 && pattern[n - 1] == '*' && pattern[n - 2] == '/')
    return !g_ascii_strncasecmp (type, pattern, n - 1);
  return !g_ascii_strcasecmp (type, pattern);
}

gboolean
gal_media_type_matches (const char *type, const char *const *patterns)
{
  static const char *const pictures[] = { "image/*", NULL };

  if (!type)
    return FALSE;
  if (!patterns || !patterns[0])
    patterns = pictures;
  for (const char *const *p = patterns; *p; p++)
    if (pattern_matches (type, *p))
      return TRUE;
  return FALSE;
}

GPtrArray *
gal_media_filter_types (GPtrArray *media, const char *const *patterns)
{
  GPtrArray *out = g_ptr_array_new_with_free_func ((GDestroyNotify) gal_media_unref);

  for (guint i = 0; media && i < media->len; i++)
    {
      GalMedia *m = media->pdata[i];
      g_autofree char *base = g_path_get_basename (m->path);

      if (gal_media_type_matches (gal_media_type_for_name (base), patterns))
        g_ptr_array_add (out, gal_media_ref (m));
    }
  return out;
}
