/* Pictures read in a thread (nt-thumbs.h). */
#include "nt-thumbs.h"

#define KEEP 48

typedef struct {
  char *path;
  int size;
  NtThumbReady ready;
  gpointer data;
} Request;

static GHashTable *cache;       /* "size:path" -> GdkTexture */
static GQueue order = G_QUEUE_INIT;   /* the keys, the newest last */

static char *
key_of (const char *path, int size)
{
  return g_strdup_printf ("%d:%s", size, path);
}

static void
keep (const char *key, GdkTexture *texture)
{
  if (!cache)
    cache = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_object_unref);
  if (!g_hash_table_contains (cache, key))
    g_queue_push_tail (&order, g_strdup (key));
  g_hash_table_replace (cache, g_strdup (key), g_object_ref (texture));
  while (g_queue_get_length (&order) > KEEP)
    {
      g_autofree char *old = g_queue_pop_head (&order);

      g_hash_table_remove (cache, old);
    }
}

static void
request_free (Request *r)
{
  g_free (r->path);
  g_free (r);
}

static void
load_thread (GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  Request *r = data;
  g_autoptr(GError) error = NULL;
  g_autoptr(GdkPixbuf) pixbuf = NULL, turned = NULL;

  if (r->size > 0)
    pixbuf = gdk_pixbuf_new_from_file_at_scale (r->path, r->size, r->size, TRUE, &error);
  else
    pixbuf = gdk_pixbuf_new_from_file (r->path, &error);
  if (!pixbuf)
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }
  /* a photo's EXIF orientation */
  turned = gdk_pixbuf_apply_embedded_orientation (pixbuf);
  g_task_return_pointer (task, gdk_texture_new_for_pixbuf (turned ? turned : pixbuf), g_object_unref);
}

static void
on_loaded (GObject *source, GAsyncResult *result, gpointer data)
{
  Request *r = g_task_get_task_data (G_TASK (result));
  g_autoptr(GdkTexture) texture = g_task_propagate_pointer (G_TASK (result), NULL);

  if (g_task_had_error (G_TASK (result)) && g_cancellable_is_cancelled (g_task_get_cancellable (G_TASK (result))))
    return;
  if (texture)
    {
      g_autofree char *key = key_of (r->path, r->size);

      keep (key, texture);
    }
  if (!g_cancellable_is_cancelled (g_task_get_cancellable (G_TASK (result))))
    r->ready (texture, r->data);
}

void
nt_thumb_load (const char *path, int size, GCancellable *cancellable, NtThumbReady ready, gpointer data)
{
  g_autofree char *key = key_of (path, size);
  GdkTexture *kept = cache ? g_hash_table_lookup (cache, key) : NULL;
  Request *r;
  GTask *task;

  if (kept)
    {
      ready (kept, data);
      return;
    }
  r = g_new0 (Request, 1);
  r->path = g_strdup (path);
  r->size = size;
  r->ready = ready;
  r->data = data;
  task = g_task_new (NULL, cancellable, on_loaded, NULL);
  g_task_set_task_data (task, r, (GDestroyNotify) request_free);
  g_task_set_return_on_cancel (task, TRUE);
  g_task_run_in_thread (task, load_thread);
  g_object_unref (task);
}

void
nt_thumb_forget (const char *path)
{
  GList *l = order.head;

  while (l)
    {
      GList *next = l->next;
      const char *key = l->data;
      const char *colon = strchr (key, ':');

      if (colon && !g_strcmp0 (colon + 1, path))
        {
          g_hash_table_remove (cache, key);
          g_free (l->data);
          g_queue_delete_link (&order, l);
        }
      l = next;
    }
}

gboolean
nt_thumb_size (const char *path, int *width, int *height)
{
  return gdk_pixbuf_get_file_info (path, width, height) != NULL;
}
