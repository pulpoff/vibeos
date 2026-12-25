/* VgMedia: pictures decoded on workers, cached as textures (vg-media.h). */
#include "vg-media.h"
#include "vg-probe.h"

#include <cairo.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>
#include <jpeglib.h>
#include <webp/decode.h>

#define CACHE_BYTES (96 * 1024 * 1024)
#define WORKERS     2

typedef struct _Job Job;

struct _VgMediaHandle {
  Job         *job;
  VgMediaReady ready;
  gpointer     data;
};

struct _Job {
  VgMedia    *media;          /* weak: the media outlives its jobs (it waits for them) */
  char       *key;
  int         file_id, size;
  char       *path;
  guint64     seq;
  GPtrArray  *handles;        /* VgMediaHandle */
  gint        wanted;         /* atomic: the handles not cancelled */
  GdkTexture *texture;
  double      ms;
  gboolean    downloading;
  gboolean    skipped;        /* no one wanted it when its turn came */
  gboolean    video;          /* a frame of a video on the device (vg_media_get_local) */
};

typedef struct {
  char       *key;
  GdkTexture *texture;
  gsize       bytes;
  GList       link;           /* in lru, data = this */
} Entry;

struct _VgMedia {
  GObject      parent;
  VgStore     *store;
  GThreadPool *pool;
  GThreadPool *video_pool;    /* the videos' frames, one at a time: a GStreamer pipeline each */
  GHashTable  *cache;         /* key -> Entry */
  GQueue       lru;           /* Entry links, most recent first */
  gsize        bytes;
  GHashTable  *jobs;          /* key -> Job, while decoding or downloading */
  GHashTable  *waiting;       /* file id -> GPtrArray of Job, downloading */
  GHashTable  *minis;         /* GBytes -> GdkTexture */
  guint64      seq;
  guint        decodes;
  double       longest_ms;
  GAsyncQueue *done;          /* Job, decoded */
  gint         scheduled;     /* atomic: a deliver is on its way to the main thread */
};

G_DEFINE_FINAL_TYPE (VgMedia, vg_media, G_TYPE_OBJECT)

/* ---- decoding ---- */

struct jpeg_error {
  struct jpeg_error_mgr mgr;
  jmp_buf jump;
  char    message[JMSG_LENGTH_MAX];
};

static void
jpeg_failed (j_common_ptr info)
{
  struct jpeg_error *error = (struct jpeg_error *) info->err;

  error->mgr.format_message (info, error->message);
  longjmp (error->jump, 1);
}

static void
jpeg_quiet (j_common_ptr info, int level)
{
}

static GdkTexture *
decode_jpeg (const guint8 *data, gsize len, int size, GError **error)
{
  struct jpeg_decompress_struct info;
  struct jpeg_error jerr;
  guint8 *volatile pixels = NULL;
  GdkTexture *texture = NULL;
  gsize stride;

  info.err = jpeg_std_error (&jerr.mgr);
  jerr.mgr.error_exit = jpeg_failed;
  jerr.mgr.emit_message = jpeg_quiet;
  if (setjmp (jerr.jump))
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "JPEG: %s", jerr.message);
      jpeg_destroy_decompress (&info);
      g_free (pixels);
      return NULL;
    }
  jpeg_create_decompress (&info);
  jpeg_mem_src (&info, data, len);
  jpeg_read_header (&info, TRUE);
  /* the smallest of libjpeg's scales (1/8 .. 8/8) that is still at least `size` on the longer side */
  info.scale_num = 8;
  info.scale_denom = 8;
  if (size > 0)
    {
      int longer = MAX (info.image_width, info.image_height);

      for (int num = 1; num <= 8; num++)
        if ((longer * num + 7) / 8 >= size || num == 8)
          {
            info.scale_num = num;
            break;
          }
    }
  info.out_color_space = JCS_EXT_RGBX;
  info.dct_method = JDCT_ISLOW;
  info.do_fancy_upsampling = info.scale_num == 8;
  jpeg_start_decompress (&info);
  stride = (gsize) info.output_width * 4;
  pixels = g_malloc (stride * info.output_height);
  while (info.output_scanline < info.output_height)
    {
      JSAMPROW row = pixels + stride * info.output_scanline;

      jpeg_read_scanlines (&info, &row, 1);
    }
  jpeg_finish_decompress (&info);
  {
    GBytes *bytes = g_bytes_new_take (pixels, stride * info.output_height);

    pixels = NULL;
    texture = gdk_memory_texture_new (info.output_width, info.output_height, GDK_MEMORY_R8G8B8X8, bytes, stride);
    g_bytes_unref (bytes);
  }
  jpeg_destroy_decompress (&info);
  return texture;
}

static GdkTexture *
decode_webp (const guint8 *data, gsize len, int size, GError **error)
{
  WebPDecoderConfig config;
  GBytes *bytes;
  GdkTexture *texture;
  int w, h;

  if (!WebPInitDecoderConfig (&config) || WebPGetFeatures (data, len, &config.input) != VP8_STATUS_OK)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "WebP: not a picture");
      return NULL;
    }
  w = config.input.width;
  h = config.input.height;
  if (size > 0 && MAX (w, h) > size)
    {
      double scale = (double) size / MAX (w, h);

      config.options.use_scaling = 1;
      config.options.scaled_width = MAX (1, (int) (w * scale + 0.5));
      config.options.scaled_height = MAX (1, (int) (h * scale + 0.5));
      w = config.options.scaled_width;
      h = config.options.scaled_height;
    }
  config.output.colorspace = MODE_rgbA;
  if (WebPDecode (data, len, &config) != VP8_STATUS_OK)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "WebP: cannot decode");
      WebPFreeDecBuffer (&config.output);
      return NULL;
    }
  bytes = g_bytes_new (config.output.u.RGBA.rgba, config.output.u.RGBA.size);
  texture = gdk_memory_texture_new (w, h, GDK_MEMORY_R8G8B8A8_PREMULTIPLIED, bytes, config.output.u.RGBA.stride);
  g_bytes_unref (bytes);
  WebPFreeDecBuffer (&config.output);
  return texture;
}

typedef struct {
  const guint8 *data;
  gsize len, at;
} Reader;

static cairo_status_t
read_png (void *closure, unsigned char *out, unsigned int length)
{
  Reader *r = closure;

  if (r->at + length > r->len)
    return CAIRO_STATUS_READ_ERROR;
  memcpy (out, r->data + r->at, length);
  r->at += length;
  return CAIRO_STATUS_SUCCESS;
}

/* a box filter down to at most `size`, for the formats that do not scale while decoding */
static GdkTexture *
surface_texture (cairo_surface_t *surface, int size)
{
  int w = cairo_image_surface_get_width (surface), h = cairo_image_surface_get_height (surface);
  GBytes *bytes;
  GdkTexture *texture;

  if (size > 0 && MAX (w, h) > size)
    {
      double scale = (double) size / MAX (w, h);
      int sw = MAX (1, (int) (w * scale + 0.5)), sh = MAX (1, (int) (h * scale + 0.5));
      cairo_surface_t *small = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, sw, sh);
      cairo_t *cr = cairo_create (small);

      cairo_scale (cr, scale, scale);
      cairo_set_source_surface (cr, surface, 0, 0);
      cairo_pattern_set_filter (cairo_get_source (cr), CAIRO_FILTER_GOOD);
      cairo_paint (cr);
      cairo_destroy (cr);
      texture = surface_texture (small, 0);
      cairo_surface_destroy (small);
      return texture;
    }
  cairo_surface_flush (surface);
  bytes = g_bytes_new (cairo_image_surface_get_data (surface), (gsize) cairo_image_surface_get_stride (surface) * h);
  texture = gdk_memory_texture_new (w, h, GDK_MEMORY_DEFAULT, bytes, cairo_image_surface_get_stride (surface));
  g_bytes_unref (bytes);
  return texture;
}

GdkTexture *
vg_media_decode_bytes (GBytes *data, int size, GError **error)
{
  gsize len;
  const guint8 *p = g_bytes_get_data (data, &len);

  if (len >= 3 && p[0] == 0xFF && p[1] == 0xD8 && p[2] == 0xFF)
    return decode_jpeg (p, len, size, error);
  if (len >= 12 && !memcmp (p, "RIFF", 4) && !memcmp (p + 8, "WEBP", 4))
    return decode_webp (p, len, size, error);
  if (len >= 8 && !memcmp (p, "\x89PNG\r\n\x1a\n", 8))
    {
      Reader reader = { p, len, 0 };
      cairo_surface_t *surface = cairo_image_surface_create_from_png_stream (read_png, &reader);
      GdkTexture *texture = NULL;

      if (cairo_surface_status (surface) == CAIRO_STATUS_SUCCESS)
        texture = surface_texture (surface, size);
      else
        g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "PNG: %s",
                     cairo_status_to_string (cairo_surface_status (surface)));
      cairo_surface_destroy (surface);
      return texture;
    }
  g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, "Not a JPEG, PNG or WebP picture");
  return NULL;
}

GdkTexture *
vg_media_decode (const char *path, int size, GError **error)
{
  g_autoptr (GMappedFile) file = g_mapped_file_new (path, FALSE, error);
  g_autoptr (GBytes) bytes = NULL;

  if (!file)
    return NULL;
  bytes = g_mapped_file_get_bytes (file);
  return vg_media_decode_bytes (bytes, size, error);
}

/* ---- the cache ---- */

static void
entry_free (gpointer data)
{
  Entry *entry = data;

  g_free (entry->key);
  g_object_unref (entry->texture);
  g_free (entry);
}

static GdkTexture *
cache_get (VgMedia *self, const char *key)
{
  Entry *entry = g_hash_table_lookup (self->cache, key);

  if (!entry)
    return NULL;
  g_queue_unlink (&self->lru, &entry->link);
  g_queue_push_head_link (&self->lru, &entry->link);
  return entry->texture;
}

static void
cache_put (VgMedia *self, const char *key, GdkTexture *texture)
{
  Entry *entry;

  if (g_hash_table_contains (self->cache, key))
    return;
  entry = g_new0 (Entry, 1);
  entry->key = g_strdup (key);
  entry->texture = g_object_ref (texture);
  entry->bytes = (gsize) gdk_texture_get_width (texture) * gdk_texture_get_height (texture) * 4;
  entry->link.data = entry;
  g_hash_table_insert (self->cache, entry->key, entry);
  g_queue_push_head_link (&self->lru, &entry->link);
  self->bytes += entry->bytes;
  /* the least used out, past the budget (textures still shown stay alive with their rows) */
  while (self->bytes > CACHE_BYTES && self->lru.length > 1)
    {
      Entry *old = g_queue_peek_tail (&self->lru);

      g_queue_unlink (&self->lru, &old->link);
      self->bytes -= old->bytes;
      g_hash_table_remove (self->cache, old->key);
    }
}

/* ---- jobs ---- */

static void
job_free (Job *job)
{
  g_free (job->key);
  g_free (job->path);
  g_ptr_array_unref (job->handles);
  g_clear_object (&job->texture);
  g_free (job);
}

static gboolean deliver (gpointer data);

static void
decode_job (gpointer data, gpointer user_data)
{
  Job *job = data;
  VgMedia *self = user_data;

  if (g_atomic_int_get (&job->wanted) > 0)
    {
      g_autoptr (GError) error = NULL;
      gint64 start = g_get_monotonic_time ();

      if (job->video)
        {
          int w, h, duration;

          job->texture = vg_probe_video (job->path, job->size, &w, &h, &duration, &error);
          if (job->texture)
            g_object_set_data (G_OBJECT (job->texture), "vg-duration", GINT_TO_POINTER (duration));
        }
      else
        job->texture = vg_media_decode (job->path, job->size, &error);
      job->ms = (g_get_monotonic_time () - start) / 1000.0;
      /* not the path, nor the error's text (it may have the path in it): a document's file keeps its own name */
      if (!job->texture)
        g_debug ("A picture could not be decoded (%s %d)", g_quark_to_string (error->domain), error->code);
    }
  else
    job->skipped = TRUE;
  g_async_queue_push (self->done, job);
  if (g_atomic_int_compare_and_exchange (&self->scheduled, 0, 1))
    g_idle_add_full (G_PRIORITY_DEFAULT_IDLE, deliver, g_object_ref (self), g_object_unref);
}

/* the decoded jobs handed to their rows, on the main thread */
static void
start_decode (VgMedia *self, Job *job)
{
  job->downloading = FALSE;
  job->skipped = FALSE;
  job->seq = ++self->seq;
  g_thread_pool_push (job->video ? self->video_pool : self->pool, job, NULL);
}

static gboolean
deliver (gpointer data)
{
  VgMedia *self = data;
  Job *job;
  gint64 until = g_get_monotonic_time () + 3000;

  g_atomic_int_set (&self->scheduled, 0);
  while ((job = g_async_queue_try_pop (self->done)))
    {
      if (job->skipped && job->handles->len)
        {
          /* asked for again after its turn was skipped */
          start_decode (self, job);
          continue;
        }
      g_hash_table_steal (self->jobs, job->key);
      if (job->texture)
        {
          self->decodes++;
          self->longest_ms = MAX (self->longest_ms, job->ms);
          cache_put (self, job->key, job->texture);
        }
      /* the handles left are those not cancelled (vg_media_cancel takes its own out) */
      for (guint i = 0; i < job->handles->len; i++)
        {
          VgMediaHandle *handle = job->handles->pdata[i];

          handle->ready (job->texture, handle->data);
          g_free (handle);
        }
      g_ptr_array_set_size (job->handles, 0);
      job_free (job);
      if (g_get_monotonic_time () > until)
        return g_atomic_int_compare_and_exchange (&self->scheduled, 0, 1) ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
    }
  return G_SOURCE_REMOVE;
}

/* newest first */
static int
by_seq (gconstpointer a, gconstpointer b, gpointer data)
{
  const Job *x = a, *y = b;

  return x->seq < y->seq ? 1 : x->seq > y->seq ? -1 : 0;
}

static void
on_file (VgStore *store, int id, gpointer data)
{
  VgMedia *self = data;
  const VgFileInfo *file = vg_store_get_file (store, id);
  GPtrArray *jobs;

  if (!file || !file->complete || !*file->path)
    return;
  jobs = g_hash_table_lookup (self->waiting, GINT_TO_POINTER (id));
  if (!jobs)
    return;
  g_hash_table_steal (self->waiting, GINT_TO_POINTER (id));
  for (guint i = 0; i < jobs->len; i++)
    {
      Job *job = jobs->pdata[i];

      job->path = g_strdup (file->path);
      start_decode (self, job);
    }
  g_ptr_array_unref (jobs);
}

void
vg_media_download (VgMedia *self, int file_id, int priority)
{
  JsonObject *req;

  if (!file_id)
    return;
  req = vg_req ("downloadFile");
  json_object_set_int_member (req, "file_id", file_id);
  json_object_set_int_member (req, "priority", CLAMP (priority, 1, 32));
  json_object_set_int_member (req, "offset", 0);
  json_object_set_int_member (req, "limit", 0);
  json_object_set_boolean_member (req, "synchronous", FALSE);
  vg_td_send (vg_store_get_td (self->store), req, NULL, NULL);
}

GdkTexture *
vg_media_get (VgMedia *self, const VgFileInfo *file, int size, int priority, VgMediaReady ready, gpointer data,
              VgMediaHandle **handle_out)
{
  g_autofree char *key = NULL;
  const VgFileInfo *known;
  GdkTexture *texture;
  VgMediaHandle *handle;
  Job *job;

  *handle_out = NULL;
  if (!file || !file->id)
    return NULL;
  key = g_strdup_printf ("%d:%d", file->id, size);
  texture = cache_get (self, key);
  if (texture)
    return texture;
  handle = g_new0 (VgMediaHandle, 1);
  handle->ready = ready;
  handle->data = data;
  *handle_out = handle;
  job = g_hash_table_lookup (self->jobs, key);
  if (job)
    {
      handle->job = job;
      g_ptr_array_add (job->handles, handle);
      g_atomic_int_inc (&job->wanted);
      /* asked again: to the front of the queue */
      if (!job->downloading && job->texture == NULL)
        job->seq = ++self->seq;
      return NULL;
    }
  job = g_new0 (Job, 1);
  job->media = self;
  job->key = g_steal_pointer (&key);
  job->file_id = file->id;
  job->size = size;
  job->handles = g_ptr_array_new ();
  g_ptr_array_add (job->handles, handle);
  job->wanted = 1;
  handle->job = job;
  g_hash_table_insert (self->jobs, job->key, job);
  known = vg_store_get_file (self->store, file->id);
  if (!known || (known->downloaded < file->downloaded))
    known = file;
  if (known->complete && *known->path && g_file_test (known->path, G_FILE_TEST_EXISTS))
    {
      job->path = g_strdup (known->path);
      start_decode (self, job);
    }
  else
    {
      GPtrArray *jobs = g_hash_table_lookup (self->waiting, GINT_TO_POINTER (file->id));

      if (!jobs)
        {
          jobs = g_ptr_array_new ();
          g_hash_table_insert (self->waiting, GINT_TO_POINTER (file->id), jobs);
        }
      g_ptr_array_add (jobs, job);
      job->downloading = TRUE;
      vg_media_download (self, file->id, priority);
    }
  return NULL;
}

GdkTexture *
vg_media_get_local (VgMedia *self, const char *path, gint64 mtime, gboolean video, int size, VgMediaReady ready,
                    gpointer data, VgMediaHandle **handle_out)
{
  g_autofree char *key = g_strdup_printf ("local:%" G_GINT64_FORMAT ":%d:%s", mtime, size, path);
  GdkTexture *texture;
  VgMediaHandle *handle;
  Job *job;

  *handle_out = NULL;
  texture = cache_get (self, key);
  if (texture)
    return texture;
  handle = g_new0 (VgMediaHandle, 1);
  handle->ready = ready;
  handle->data = data;
  *handle_out = handle;
  job = g_hash_table_lookup (self->jobs, key);
  if (job)
    {
      handle->job = job;
      g_ptr_array_add (job->handles, handle);
      g_atomic_int_inc (&job->wanted);
      job->seq = ++self->seq;
      return NULL;
    }
  job = g_new0 (Job, 1);
  job->media = self;
  job->key = g_steal_pointer (&key);
  job->size = size;
  job->path = g_strdup (path);
  job->video = video;
  job->handles = g_ptr_array_new ();
  g_ptr_array_add (job->handles, handle);
  job->wanted = 1;
  handle->job = job;
  g_hash_table_insert (self->jobs, job->key, job);
  start_decode (self, job);
  return NULL;
}

void
vg_media_cancel (VgMediaHandle **handle_ptr)
{
  VgMediaHandle *handle = *handle_ptr;

  if (!handle)
    return;
  *handle_ptr = NULL;
  g_atomic_int_add (&handle->job->wanted, -1);
  g_ptr_array_remove_fast (handle->job->handles, handle);
  g_free (handle);
}

GdkTexture *
vg_media_mini (VgMedia *self, GBytes *jpeg)
{
  GdkTexture *texture;

  if (!jpeg)
    return NULL;
  texture = g_hash_table_lookup (self->minis, jpeg);
  if (texture)
    return texture;
  texture = vg_media_decode_bytes (jpeg, 0, NULL);
  if (!texture)
    return NULL;
  if (g_hash_table_size (self->minis) > 2000)
    g_hash_table_remove_all (self->minis);
  g_hash_table_insert (self->minis, g_bytes_ref (jpeg), texture);
  return texture;
}

void
vg_media_get_stats (VgMedia *self, guint *textures, gsize *bytes, guint *decodes, double *longest_ms)
{
  *textures = g_hash_table_size (self->cache);
  *bytes = self->bytes;
  *decodes = self->decodes;
  *longest_ms = self->longest_ms;
}

/* ---- the object ---- */

static void
vg_media_dispose (GObject *object)
{
  VgMedia *self = VG_MEDIA (object);

  if (self->pool)
    {
      g_thread_pool_free (self->pool, TRUE, TRUE);
      self->pool = NULL;
    }
  if (self->video_pool)
    {
      g_thread_pool_free (self->video_pool, TRUE, TRUE);
      self->video_pool = NULL;
    }
  if (self->store)
    g_signal_handlers_disconnect_by_data (self->store, self);
  g_clear_object (&self->store);
  G_OBJECT_CLASS (vg_media_parent_class)->dispose (object);
}

static void
vg_media_finalize (GObject *object)
{
  VgMedia *self = VG_MEDIA (object);
  Job *job;

  while ((job = g_async_queue_try_pop (self->done)))
    {
      for (guint i = 0; i < job->handles->len; i++)
        g_free (job->handles->pdata[i]);
      g_hash_table_steal (self->jobs, job->key);
      job_free (job);
    }
  g_async_queue_unref (self->done);
  g_hash_table_unref (self->waiting);
  g_hash_table_unref (self->jobs);
  g_hash_table_unref (self->cache);
  g_hash_table_unref (self->minis);
  G_OBJECT_CLASS (vg_media_parent_class)->finalize (object);
}

static void
vg_media_class_init (VgMediaClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = vg_media_dispose;
  G_OBJECT_CLASS (klass)->finalize = vg_media_finalize;
}

static void
vg_media_init (VgMedia *self)
{
  self->cache = g_hash_table_new_full (g_str_hash, g_str_equal, NULL, entry_free);
  self->jobs = g_hash_table_new (g_str_hash, g_str_equal);
  self->waiting = g_hash_table_new_full (g_direct_hash, g_direct_equal, NULL, (GDestroyNotify) g_ptr_array_unref);
  self->minis = g_hash_table_new_full (g_bytes_hash, g_bytes_equal, (GDestroyNotify) g_bytes_unref, g_object_unref);
  self->done = g_async_queue_new ();
  self->pool = g_thread_pool_new (decode_job, self, WORKERS, FALSE, NULL);
  g_thread_pool_set_sort_function (self->pool, by_seq, NULL);
  self->video_pool = g_thread_pool_new (decode_job, self, 1, FALSE, NULL);
  g_thread_pool_set_sort_function (self->video_pool, by_seq, NULL);
}

VgMedia *
vg_media_new (VgStore *store)
{
  VgMedia *self = g_object_new (VG_TYPE_MEDIA, NULL);

  self->store = g_object_ref (store);
  g_signal_connect (store, "file-changed", G_CALLBACK (on_file), self);
  return self;
}
