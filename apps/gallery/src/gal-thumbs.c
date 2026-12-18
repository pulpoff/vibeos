/* GalThumbs (gal-thumbs.h). */
#include "gal-thumbs.h"
#include "gal-thumb.h"

#define KEEP 320     /* textures kept: a few screens of tiles either way (each a tile's size, ~250 KB at 288 px) */

typedef struct {
  GalMedia   *media;
  int         size;
  gboolean    running;
  gboolean    made;
  GdkTexture *texture;
} Job;

typedef struct {
  char       *path;
  GdkTexture *texture;
  int         size;
  gint64      mtime;
  GList      *link;
} Entry;

struct _GalThumbs {
  GObject      parent;
  GMutex       lock;
  GQueue       pending;     /* Job, the newest last: a worker takes the last */
  GHashTable  *jobs;        /* path -> Job, pending or running */
  GQueue       done;        /* Job, made, to be delivered */
  guint        deliver;
  GThreadPool *pool;
  GHashTable  *cache;       /* path -> Entry */
  GQueue       lru;         /* Entry, the most recently used first */
  guint        made;
};

G_DEFINE_FINAL_TYPE (GalThumbs, gal_thumbs, G_TYPE_OBJECT)

enum { SIG_READY, N_SIGNALS };
static guint signals[N_SIGNALS];

static void
job_free (Job *job)
{
  gal_media_unref (job->media);
  g_clear_object (&job->texture);
  g_free (job);
}

static void
entry_free (Entry *e)
{
  g_free (e->path);
  g_clear_object (&e->texture);
  g_free (e);
}

static GdkTexture *
texture_for (GdkPixbuf *pixbuf)
{
  g_autoptr(GBytes) bytes = g_bytes_new (gdk_pixbuf_read_pixels (pixbuf),
                                         (gsize) gdk_pixbuf_get_rowstride (pixbuf) * (gdk_pixbuf_get_height (pixbuf) - 1)
                                             + gdk_pixbuf_get_width (pixbuf) * gdk_pixbuf_get_n_channels (pixbuf));

  return gdk_memory_texture_new (gdk_pixbuf_get_width (pixbuf), gdk_pixbuf_get_height (pixbuf),
                                 gdk_pixbuf_get_has_alpha (pixbuf) ? GDK_MEMORY_R8G8B8A8 : GDK_MEMORY_R8G8B8, bytes,
                                 gdk_pixbuf_get_rowstride (pixbuf));
}

static gboolean deliver (gpointer data);

/* a worker: the newest job waiting, made into a texture */
static void
work (gpointer token, gpointer data)
{
  GalThumbs *self = data;
  g_autoptr(GdkPixbuf) pixbuf = NULL;
  Job *job;

  g_mutex_lock (&self->lock);
  job = g_queue_pop_tail (&self->pending);
  if (job)
    job->running = TRUE;
  g_mutex_unlock (&self->lock);
  if (!job)
    return;
  pixbuf = gal_thumb_get (job->media->path, job->media->mtime, job->media->video, NULL, &job->made);
  if (pixbuf)
    {
      g_autoptr(GdkPixbuf) square = gal_thumb_square (pixbuf, job->size);

      job->texture = texture_for (square);
    }
  g_mutex_lock (&self->lock);
  g_queue_push_tail (&self->done, job);
  if (!self->deliver)
    self->deliver = g_idle_add_full (G_PRIORITY_DEFAULT_IDLE, deliver, g_object_ref (self), g_object_unref);
  g_mutex_unlock (&self->lock);
}

static void
evict (GalThumbs *self)
{
  while (self->lru.length > KEEP)
    {
      Entry *e = g_queue_pop_tail (&self->lru);

      g_hash_table_remove (self->cache, e->path);
    }
}

static void
store (GalThumbs *self, GalMedia *media, GdkTexture *texture, int size)
{
  Entry *e = g_hash_table_lookup (self->cache, media->path);

  if (e)
    {
      if (e->size > size && e->mtime == media->mtime)
        return;
      g_queue_delete_link (&self->lru, e->link);
      g_hash_table_remove (self->cache, media->path);
    }
  e = g_new0 (Entry, 1);
  e->path = g_strdup (media->path);
  e->texture = g_object_ref (texture);
  e->size = size;
  e->mtime = media->mtime;
  g_queue_push_head (&self->lru, e);
  e->link = self->lru.head;
  g_hash_table_insert (self->cache, e->path, e);
  evict (self);
}

/* in the main loop: the finished jobs' textures into memory, and their tiles told; a few per go, so that a burst of
 * them is spread over frames rather than all uploaded in one */
static gboolean
deliver (gpointer data)
{
  GalThumbs *self = data;
  gboolean more, idle;

  for (int n = 0; n < 12; n++)
    {
      Job *job;

      g_mutex_lock (&self->lock);
      job = g_queue_pop_head (&self->done);
      if (job)
        g_hash_table_remove (self->jobs, job->media->path);
      g_mutex_unlock (&self->lock);
      if (!job)
        break;
      if (job->made)
        self->made++;
      if (job->texture)
        {
          store (self, job->media, job->texture, job->size);
          g_signal_emit (self, signals[SIG_READY], 0, job->media->path);
        }
      job_free (job);
    }
  g_mutex_lock (&self->lock);
  more = self->done.length > 0;
  if (!more)
    self->deliver = 0;
  idle = !more && self->pending.length == 0 && g_hash_table_size (self->jobs) == 0;
  g_mutex_unlock (&self->lock);
  /* G_MESSAGES_DEBUG=vibeos-gallery: when the thumbnails asked for are all there, and how many were made */
  if (idle)
    g_debug ("thumbnails: none waiting; %u made so far, %u in memory", self->made, g_hash_table_size (self->cache));
  return more ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
}

GdkTexture *
gal_thumbs_lookup (GalThumbs *self, GalMedia *media)
{
  Entry *e = g_hash_table_lookup (self->cache, media->path);

  if (!e)
    return NULL;
  if (e->mtime != media->mtime)
    {
      g_queue_delete_link (&self->lru, e->link);
      g_hash_table_remove (self->cache, media->path);
      return NULL;
    }
  /* the most recently used first */
  g_queue_unlink (&self->lru, e->link);
  g_queue_push_head_link (&self->lru, e->link);
  return e->texture;
}

void
gal_thumbs_request (GalThumbs *self, GalMedia *media, int size)
{
  Entry *e = g_hash_table_lookup (self->cache, media->path);
  Job *job;

  if (e && e->size >= size && e->mtime == media->mtime)
    return;
  g_mutex_lock (&self->lock);
  job = g_hash_table_lookup (self->jobs, media->path);
  if (job)
    {
      /* asked again: the newest again, at the larger size */
      if (!job->running)
        {
          g_queue_remove (&self->pending, job);
          g_queue_push_tail (&self->pending, job);
          job->size = MAX (job->size, size);
        }
      g_mutex_unlock (&self->lock);
      return;
    }
  job = g_new0 (Job, 1);
  job->media = gal_media_ref (media);
  job->size = size;
  g_hash_table_insert (self->jobs, job->media->path, job);
  g_queue_push_tail (&self->pending, job);
  g_mutex_unlock (&self->lock);
  g_thread_pool_push (self->pool, GINT_TO_POINTER (1), NULL);
}

void
gal_thumbs_cancel (GalThumbs *self, GalMedia *media)
{
  Job *job;

  g_mutex_lock (&self->lock);
  job = g_hash_table_lookup (self->jobs, media->path);
  if (job && !job->running)
    {
      g_queue_remove (&self->pending, job);
      g_hash_table_remove (self->jobs, media->path);
      job_free (job);
    }
  g_mutex_unlock (&self->lock);
}

void
gal_thumbs_forget (GalThumbs *self, const char *path)
{
  Entry *e = g_hash_table_lookup (self->cache, path);

  if (e)
    {
      g_queue_delete_link (&self->lru, e->link);
      g_hash_table_remove (self->cache, path);
    }
}

guint
gal_thumbs_get_made (GalThumbs *self)
{
  return self->made;
}

static void
gal_thumbs_finalize (GObject *object)
{
  GalThumbs *self = GAL_THUMBS (object);

  /* (the default one lives as long as the process; this is for the tests' own) */
  g_thread_pool_free (self->pool, TRUE, TRUE);
  g_queue_clear_full (&self->pending, (GDestroyNotify) job_free);
  g_queue_clear_full (&self->done, (GDestroyNotify) job_free);
  g_hash_table_unref (self->jobs);
  g_queue_clear (&self->lru);
  g_hash_table_unref (self->cache);
  g_mutex_clear (&self->lock);
  G_OBJECT_CLASS (gal_thumbs_parent_class)->finalize (object);
}

static void
gal_thumbs_class_init (GalThumbsClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = gal_thumbs_finalize;
  signals[SIG_READY] = g_signal_new ("ready", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                     G_TYPE_NONE, 1, G_TYPE_STRING);
}

static void
gal_thumbs_init (GalThumbs *self)
{
  /* a few decoders at once, never all the cores: the UI keeps one */
  int threads = CLAMP ((int) g_get_num_processors () / 2, 2, 4);

  g_mutex_init (&self->lock);
  self->jobs = g_hash_table_new (g_str_hash, g_str_equal);
  self->cache = g_hash_table_new_full (g_str_hash, g_str_equal, NULL, (GDestroyNotify) entry_free);
  self->pool = g_thread_pool_new (work, self, threads, FALSE, NULL);
}

GalThumbs *
gal_thumbs_get_default (void)
{
  static GalThumbs *thumbs;

  if (!thumbs)
    thumbs = g_object_new (GAL_TYPE_THUMBS, NULL);
  return thumbs;
}
