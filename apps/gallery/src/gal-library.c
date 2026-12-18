/* GalLibrary (gal-library.h). */
#include "gal-library.h"

#include <gio/gunixmounts.h>
#include <string.h>

#define SETTLE_MS    500
#define MAX_WATCHED  1000     /* folders watched at most (inotify's watches are a shared limit) */

struct _GalLibrary {
  GObject           parent;
  GPtrArray        *media;
  GalCache         *cache;
  GHashTable       *monitors;     /* folder -> GFileMonitor */
  GUnixMountMonitor *mounts;
  GCancellable     *cancellable;
  gboolean          scanning, again;
  guint             settle;
  gint64            scan_started;
};

G_DEFINE_FINAL_TYPE (GalLibrary, gal_library, G_TYPE_OBJECT)

enum { SIG_CHANGED, N_SIGNALS };
static guint signals[N_SIGNALS];

typedef struct {
  GPtrArray *media;
  GPtrArray *dirs;
  char     **roots;
} Scan;

static void
scan_free (Scan *scan)
{
  g_clear_pointer (&scan->media, g_ptr_array_unref);
  g_clear_pointer (&scan->dirs, g_ptr_array_unref);
  g_strfreev (scan->roots);
  g_free (scan);
}

static void
scan_thread (GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  GalLibrary *self = source;
  Scan *scan = g_new0 (Scan, 1);

  scan->roots = gal_media_roots ();
  scan->dirs = g_ptr_array_new_with_free_func (g_free);
  scan->media = gal_scan ((const char *const *) scan->roots, self->cache, scan->dirs, cancellable);
  gal_cache_save (self->cache);
  g_task_return_pointer (task, scan, (GDestroyNotify) scan_free);
}

static void start_scan (GalLibrary *self);

static gboolean
on_settled (gpointer data)
{
  GalLibrary *self = data;

  self->settle = 0;
  start_scan (self);
  return G_SOURCE_REMOVE;
}

static void
schedule (GalLibrary *self)
{
  g_clear_handle_id (&self->settle, g_source_remove);
  self->settle = g_timeout_add (SETTLE_MS, on_settled, self);
}

static void
on_dir_changed (GFileMonitor *monitor, GFile *file, GFile *other, GFileMonitorEvent event, gpointer data)
{
  GalLibrary *self = data;
  g_autofree char *name = g_file_get_basename (file);
  const char *root = g_object_get_data (G_OBJECT (monitor), "gal-root-parent");

  switch (event)
    {
    case G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT:
    case G_FILE_MONITOR_EVENT_DELETED:
    case G_FILE_MONITOR_EVENT_CREATED:
    case G_FILE_MONITOR_EVENT_MOVED_IN:
    case G_FILE_MONITOR_EVENT_MOVED_OUT:
    case G_FILE_MONITOR_EVENT_RENAMED:
      break;
    default:
      return;
    }
  /* in a folder searched from's parent (the home folder), only that folder made or gone counts */
  if (root)
    {
      g_autofree char *path = g_file_get_path (file);

      if (!path || !g_strv_contains ((const char *const *) g_object_get_data (G_OBJECT (monitor), "gal-roots"), path))
        return;
    }
  /* the Camera's file while it writes it: the rename that ends it counts */
  else if (name && name[0] == '.' && event != G_FILE_MONITOR_EVENT_RENAMED)
    return;
  schedule (self);
}

static void
watch (GalLibrary *self, GHashTable *keep, const char *dir, char **roots_of_parent)
{
  GFileMonitor *monitor = g_hash_table_lookup (self->monitors, dir);

  if (!monitor)
    {
      g_autoptr(GFile) file = g_file_new_for_path (dir);

      if (g_hash_table_size (self->monitors) >= MAX_WATCHED)
        return;
      monitor = g_file_monitor_directory (file, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);
      if (!monitor)
        return;
      if (roots_of_parent)
        {
          g_object_set_data (G_OBJECT (monitor), "gal-root-parent", GINT_TO_POINTER (1));
          g_object_set_data_full (G_OBJECT (monitor), "gal-roots", g_strdupv (roots_of_parent),
                                  (GDestroyNotify) g_strfreev);
        }
      g_signal_connect (monitor, "changed", G_CALLBACK (on_dir_changed), self);
      g_hash_table_insert (self->monitors, g_strdup (dir), monitor);
    }
  g_hash_table_add (keep, (gpointer) dir);
}

static void
watch_all (GalLibrary *self, Scan *scan)
{
  g_autoptr(GHashTable) keep = g_hash_table_new (g_str_hash, g_str_equal);
  g_autoptr(GPtrArray) parents = g_ptr_array_new_with_free_func (g_free);
  GHashTableIter iter;
  gpointer key, value;

  for (guint i = 0; i < scan->dirs->len; i++)
    watch (self, keep, scan->dirs->pdata[i], NULL);
  /* a folder searched from that is not there yet: its parent, for when it is made */
  for (char **r = scan->roots; *r; r++)
    if (!g_file_test (*r, G_FILE_TEST_IS_DIR))
      {
        char *parent = g_path_get_dirname (*r);

        if (g_file_test (parent, G_FILE_TEST_IS_DIR) && !g_ptr_array_find_with_equal_func (parents, parent,
                                                                                            g_str_equal, NULL))
          g_ptr_array_add (parents, parent);
        else
          g_free (parent);
      }
  for (guint i = 0; i < parents->len; i++)
    {
      GFileMonitor *old = g_hash_table_lookup (self->monitors, parents->pdata[i]);

      /* (a parent watched as a folder of photos already sees everything in it) */
      if (old && !g_object_get_data (G_OBJECT (old), "gal-root-parent"))
        {
          g_hash_table_add (keep, parents->pdata[i]);
          continue;
        }
      watch (self, keep, parents->pdata[i], scan->roots);
    }
  g_hash_table_iter_init (&iter, self->monitors);
  while (g_hash_table_iter_next (&iter, &key, &value))
    if (!g_hash_table_contains (keep, key))
      {
        g_file_monitor_cancel (value);
        g_signal_handlers_disconnect_by_data (value, self);
        g_hash_table_iter_remove (&iter);
      }
}

static void
on_scanned (GObject *source, GAsyncResult *result, gpointer data)
{
  GalLibrary *self = GAL_LIBRARY (source);
  Scan *scan = g_task_propagate_pointer (G_TASK (result), NULL);

  self->scanning = FALSE;
  if (scan && !g_cancellable_is_cancelled (self->cancellable))
    {
      g_clear_pointer (&self->media, g_ptr_array_unref);
      self->media = g_steal_pointer (&scan->media);
      watch_all (self, scan);
      /* G_MESSAGES_DEBUG=vibeos-gallery: what a scan costs, on a phone with its owner's library */
      g_debug ("scan: %u items, %u folders, %.0f ms", self->media->len, scan->dirs->len,
               (g_get_monotonic_time () - self->scan_started) / 1000.0);
      g_signal_emit (self, signals[SIG_CHANGED], 0);
    }
  g_clear_pointer (&scan, scan_free);
  if (self->again)
    {
      self->again = FALSE;
      start_scan (self);
    }
}

static void
start_scan (GalLibrary *self)
{
  g_autoptr(GTask) task = NULL;

  /* one at a time: a change during a scan scans again after it */
  if (self->scanning)
    {
      self->again = TRUE;
      return;
    }
  self->scanning = TRUE;
  self->scan_started = g_get_monotonic_time ();
  task = g_task_new (self, self->cancellable, on_scanned, NULL);
  g_task_set_name (task, "gallery scan");
  g_task_run_in_thread (task, scan_thread);
}

static void
on_mounts_changed (GUnixMountMonitor *monitor, gpointer data)
{
  schedule (data);
}

GPtrArray *
gal_library_get_media (GalLibrary *self)
{
  return self->media;
}

void
gal_library_refresh (GalLibrary *self)
{
  schedule (self);
}

void
gal_library_remove (GalLibrary *self, GPtrArray *paths)
{
  g_autoptr(GPtrArray) media = NULL;
  g_autoptr(GHashTable) gone = NULL;

  if (!self->media || !paths->len)
    return;
  gone = g_hash_table_new (g_str_hash, g_str_equal);
  for (guint i = 0; i < paths->len; i++)
    g_hash_table_add (gone, paths->pdata[i]);
  media = g_ptr_array_new_with_free_func ((GDestroyNotify) gal_media_unref);
  for (guint i = 0; i < self->media->len; i++)
    if (!g_hash_table_contains (gone, ((GalMedia *) self->media->pdata[i])->path))
      g_ptr_array_add (media, gal_media_ref (self->media->pdata[i]));
  if (media->len == self->media->len)
    return;
  /* a new array: whoever holds the old one keeps it as it was */
  g_ptr_array_unref (self->media);
  self->media = g_steal_pointer (&media);
  g_signal_emit (self, signals[SIG_CHANGED], 0);
}

static void
gal_library_dispose (GObject *object)
{
  GalLibrary *self = GAL_LIBRARY (object);

  g_cancellable_cancel (self->cancellable);
  g_clear_handle_id (&self->settle, g_source_remove);
  if (self->mounts)
    g_signal_handlers_disconnect_by_data (self->mounts, self);
  g_clear_object (&self->mounts);
  g_clear_pointer (&self->monitors, g_hash_table_unref);
  G_OBJECT_CLASS (gal_library_parent_class)->dispose (object);
}

static void
gal_library_class_init (GalLibraryClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = gal_library_dispose;
  signals[SIG_CHANGED] = g_signal_new ("changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                       G_TYPE_NONE, 0);
}

static void
gal_library_init (GalLibrary *self)
{
  self->cache = gal_cache_new (NULL);
  self->cancellable = g_cancellable_new ();
  self->monitors = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_object_unref);
  self->mounts = g_unix_mount_monitor_get ();
  g_signal_connect (self->mounts, "mounts-changed", G_CALLBACK (on_mounts_changed), self);
  start_scan (self);
}

GalLibrary *
gal_library_get_default (void)
{
  static GalLibrary *library;

  /* the app's one, for its whole life (the scan thread uses its cache) */
  if (!library)
    library = g_object_new (GAL_TYPE_LIBRARY, NULL);
  return library;
}
