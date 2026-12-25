/* VgStream: a TDLib file streamed to GStreamer (vg-stream.h). */
#include "vg-stream.h"

#include <errno.h>
#include <fcntl.h>
#include <gst/app/gstappsrc.h>
#include <sys/stat.h>
#include <unistd.h>

/* the appsrc's queue (each pull is answered with one buffer of all it asked for, whatever its size) */
#define CHUNK (256 * 1024)

struct _VgStream {
  gatomicrefcount refs;       /* the owner's, the appsrc's callbacks', and each call on its way to the main thread */
  GMutex          lock;
  VgStore        *store;
  int             file_id;
  gint64          size;       /* the whole file's, or 0 when TDLib does not know it yet */
  char           *path;       /* TDLib's (part) file */
  int             fd;
  gboolean        complete, active;
  gint64          download_offset, prefix;
  GstElement     *appsrc;     /* a reference, from attach to free */
  gint64          pos;        /* where the appsrc reads next */
  guint           want;       /* bytes it asked for and has not had (0: nothing asked) */
  gint64          asked;      /* the offset TDLib was last asked to download from (-1: none) */
  gint64          waiting;    /* since when (monotonic µs) the appsrc waits for TDLib, 0: it does not */
  gboolean        stopped;
  gboolean        was_busy;   /* downloading, or downloaded, before the stream: its download is not the stream's */
  int             stalls;     /* how many times a download that stopped short was asked again */
  gulong          file_handler;
  VgStreamChanged changed;
  gpointer        data;
  gboolean        notify_queued;
  gint64          bytes;
  guint           requests;
};

static VgStream *
stream_ref (VgStream *self)
{
  g_atomic_ref_count_inc (&self->refs);
  return self;
}

static void
stream_unref (gpointer data)
{
  VgStream *self = data;

  if (!g_atomic_ref_count_dec (&self->refs))
    return;
  if (self->fd >= 0)
    close (self->fd);
  g_clear_object (&self->store);
  g_free (self->path);
  g_mutex_clear (&self->lock);
  g_free (self);
}

/* ---- on the main thread ---- */

/* `func` on the main thread, later: never at once (g_main_context_invoke runs it in the caller when that is the main
 * thread, which holds the lock that `func` takes) */
static void
to_main (VgStream *self, GSourceFunc func)
{
  GSource *source = g_idle_source_new ();

  g_source_set_priority (source, G_PRIORITY_DEFAULT);
  g_source_set_callback (source, func, stream_ref (self), stream_unref);
  g_source_set_static_name (source, "[vibegram] stream");
  g_source_attach (source, NULL);
  g_source_unref (source);
}

static gboolean
notify_main (gpointer data)
{
  VgStream *self = data;
  gboolean stopped;

  g_mutex_lock (&self->lock);
  self->notify_queued = FALSE;
  stopped = self->stopped;
  g_mutex_unlock (&self->lock);
  if (!stopped && self->changed)
    self->changed (self->data);
  return G_SOURCE_REMOVE;
}

/* with the lock held, from any thread */
static void
queue_notify_locked (VgStream *self)
{
  if (self->notify_queued || self->stopped)
    return;
  self->notify_queued = TRUE;
  to_main (self, notify_main);
}

static gboolean
request_main (gpointer data)
{
  VgStream *self = data;
  JsonObject *req;
  gint64 offset;

  g_mutex_lock (&self->lock);
  offset = self->asked;
  if (self->stopped || offset < 0)
    {
      g_mutex_unlock (&self->lock);
      return G_SOURCE_REMOVE;
    }
  self->requests++;
  g_mutex_unlock (&self->lock);
  /* the rest of the file from there, before anything else TDLib downloads */
  req = vg_req ("downloadFile");
  json_object_set_int_member (req, "file_id", self->file_id);
  json_object_set_int_member (req, "priority", 32);
  json_object_set_int_member (req, "offset", offset);
  json_object_set_int_member (req, "limit", 0);
  json_object_set_boolean_member (req, "synchronous", FALSE);
  vg_td_send (vg_store_get_td (self->store), req, NULL, NULL);
  return G_SOURCE_REMOVE;
}

/* ---- the bytes ---- */

/* how many bytes from `at` TDLib has in one piece, as far as it has said */
static gint64
available_locked (VgStream *self, gint64 at)
{
  if (self->complete)
    return self->size > 0 ? MAX (0, self->size - at) : G_MAXINT64;
  if (at >= self->download_offset && at < self->download_offset + self->prefix)
    return self->download_offset + self->prefix - at;
  return 0;
}

static gboolean
open_locked (VgStream *self)
{
  if (self->fd >= 0)
    return TRUE;
  if (!self->path || !*self->path)
    return FALSE;
  self->fd = open (self->path, O_RDONLY | O_CLOEXEC);
  return self->fd >= 0;
}

static void
set_waiting_locked (VgStream *self, gboolean waiting)
{
  if (waiting == (self->waiting != 0))
    return;
  self->waiting = waiting ? g_get_monotonic_time () : 0;
  queue_notify_locked (self);
}

/* answers what the appsrc asked for once TDLib has all of it; else asks TDLib for the file from there. Lock held.
 *
 * All of it, in one buffer: in random-access mode the demuxer pulls a range (an atom, a frame) and takes a shorter
 * buffer for the end of the file (qtdemux's "short read": the video stopped a second in, at the end of what was
 * downloaded). Only the file's real end is answered short. */
static void
feed_locked (VgStream *self)
{
  GstBuffer *buffer;
  GstMapInfo map;
  gint64 have, need;
  gsize n, got = 0;

  if (self->stopped || !self->want || !self->appsrc)
    return;
  if (self->size > 0 && self->pos >= self->size)
    {
      self->want = 0;
      set_waiting_locked (self, FALSE);
      gst_app_src_end_of_stream (GST_APP_SRC (self->appsrc));
      return;
    }
  need = self->size > 0 ? MIN ((gint64) self->want, self->size - self->pos) : (gint64) self->want;
  have = available_locked (self, self->pos);
  if (have >= need && open_locked (self))
    {
      n = (gsize) need;
      buffer = gst_buffer_new_allocate (NULL, n, NULL);
      gst_buffer_map (buffer, &map, GST_MAP_WRITE);
      while (got < n)
        {
          gssize r = pread (self->fd, map.data + got, n - got, self->pos + (gint64) got);

          if (r < 0 && errno == EINTR)
            continue;
          if (r <= 0)
            break;
          got += r;
        }
      gst_buffer_unmap (buffer, &map);
      /* all of it; or, of a complete file shorter than TDLib said, what there is before its end */
      if (got == n || (got > 0 && self->complete))
        {
          gst_buffer_set_size (buffer, got);
          GST_BUFFER_OFFSET (buffer) = self->pos;
          GST_BUFFER_OFFSET_END (buffer) = self->pos + got;
          self->pos += got;
          self->bytes += got;
          self->want = 0;
          set_waiting_locked (self, FALSE);
          gst_app_src_push_buffer (GST_APP_SRC (self->appsrc), buffer);
          return;
        }
      gst_buffer_unref (buffer);
      if (got == 0 && self->complete)
        {
          /* the file is shorter than TDLib said: it ends here */
          self->want = 0;
          set_waiting_locked (self, FALSE);
          gst_app_src_end_of_stream (GST_APP_SRC (self->appsrc));
          return;
        }
      /* not written yet, or the file moved (TDLib renames it when it is complete): read it again from its path */
      close (self->fd);
      self->fd = -1;
    }
  set_waiting_locked (self, TRUE);
  if (self->complete || self->asked == self->pos)
    return;
  /* what TDLib downloads now goes on from download_offset: a read inside what it has, or just past it, comes by
   * itself; anywhere else (a seek, the index at the end) the download is moved there, at the highest priority. The
   * first wait always asks, so that a download started by something else at a low priority gets the stream's */
  if (self->asked >= 0 && self->active && self->pos >= self->download_offset &&
      self->pos <= self->download_offset + self->prefix)
    return;
  self->asked = self->pos;
  to_main (self, request_main);
}

/* ---- the appsrc's calls, on GStreamer's thread ---- */

static void
need_data (GstAppSrc *src, guint length, gpointer data)
{
  VgStream *self = data;

  g_mutex_lock (&self->lock);
  self->want = length ? length : 64 * 1024;
  feed_locked (self);
  g_mutex_unlock (&self->lock);
}

static gboolean
seek_data (GstAppSrc *src, guint64 offset, gpointer data)
{
  VgStream *self = data;

  g_mutex_lock (&self->lock);
  self->pos = (gint64) offset;
  self->want = 0;
  g_mutex_unlock (&self->lock);
  return TRUE;
}

static void
enough_data (GstAppSrc *src, gpointer data)
{
}

/* ---- the file's progress, on the main thread ---- */

static void
take_file_locked (VgStream *self, const VgFileInfo *file)
{
  if (g_strcmp0 (self->path, file->path) != 0 && file->path && *file->path)
    {
      g_free (self->path);
      self->path = g_strdup (file->path);
      if (self->fd >= 0)
        {
          close (self->fd);
          self->fd = -1;
        }
    }
  if (file->size > 0)
    self->size = file->size;
  /* the download stopped before the end (an error, or a cancel from elsewhere): asked again from where the stream
   * reads, a few times, rather than waited for forever */
  if (self->active && !file->active && !file->complete && self->stalls < 3)
    {
      self->stalls++;
      self->asked = -1;
    }
  self->complete = file->complete;
  self->active = file->active;
  self->download_offset = file->download_offset;
  self->prefix = file->prefix;
}

static void
on_file (VgStore *store, int id, gpointer data)
{
  VgStream *self = data;
  const VgFileInfo *file;

  if (id != self->file_id || !(file = vg_store_get_file (store, id)))
    return;
  g_mutex_lock (&self->lock);
  take_file_locked (self, file);
  feed_locked (self);
  queue_notify_locked (self);
  g_mutex_unlock (&self->lock);
}

/* ---- the stream ---- */

VgStream *
vg_stream_new (VgStore *store, const VgFileInfo *file, VgStreamChanged changed, gpointer data)
{
  VgStream *self = g_new0 (VgStream, 1);
  const VgFileInfo *known = vg_store_get_file (store, file->id);

  g_atomic_ref_count_init (&self->refs);
  g_mutex_init (&self->lock);
  self->store = g_object_ref (store);
  self->file_id = file->id;
  self->fd = -1;
  self->asked = -1;
  self->changed = changed;
  self->data = data;
  take_file_locked (self, file);
  if (known)
    take_file_locked (self, known);
  if (self->complete && (!self->path || !g_file_test (self->path, G_FILE_TEST_EXISTS)))
    {
      /* downloaded once, deleted since (TDLib's updateFile not here yet): downloaded again, not waited on forever */
      self->complete = FALSE;
      self->download_offset = self->prefix = 0;
    }
  self->was_busy = self->active || self->complete;
  self->stalls = 0;
  self->file_handler = g_signal_connect (store, "file-changed", G_CALLBACK (on_file), self);
  return self;
}

void
vg_stream_attach (VgStream *self, GstElement *appsrc)
{
  GstAppSrcCallbacks callbacks = { need_data, enough_data, seek_data };

  g_mutex_lock (&self->lock);
  g_set_object (&self->appsrc, appsrc);
  self->pos = 0;
  self->want = 0;
  g_mutex_unlock (&self->lock);
  g_object_set (appsrc, "stream-type", GST_APP_STREAM_TYPE_RANDOM_ACCESS, "format", GST_FORMAT_BYTES,
                "max-bytes", (guint64) (2 * CHUNK), "block", FALSE, NULL);
  if (self->size > 0)
    g_object_set (appsrc, "size", self->size, NULL);
  gst_app_src_set_callbacks (GST_APP_SRC (appsrc), &callbacks, stream_ref (self), stream_unref);
}

void
vg_stream_free (VgStream *self)
{
  GstElement *appsrc;
  gboolean cancel;

  if (!self)
    return;
  g_signal_handler_disconnect (self->store, self->file_handler);
  g_mutex_lock (&self->lock);
  self->stopped = TRUE;
  self->want = 0;
  appsrc = g_steal_pointer (&self->appsrc);
  cancel = self->requests > 0 && !self->complete && !self->was_busy;
  g_mutex_unlock (&self->lock);
  /* a video closed before its end: the rest is not downloaded behind it (a channel's videos swiped through would
   * each download whole). What is there stays, for the next time; a download something else started goes on */
  if (cancel)
    {
      JsonObject *req = vg_req ("cancelDownloadFile");

      json_object_set_int_member (req, "file_id", self->file_id);
      json_object_set_boolean_member (req, "only_if_pending", FALSE);
      vg_td_send (vg_store_get_td (self->store), req, NULL, NULL);
    }
  /* nothing more comes: the source ends, and a pull that waits returns */
  if (appsrc)
    {
      gst_app_src_end_of_stream (GST_APP_SRC (appsrc));
      gst_object_unref (appsrc);
    }
  stream_unref (self);
}

gboolean
vg_stream_waiting (VgStream *self, gint64 *since, gint64 *offset)
{
  gboolean waiting;

  g_mutex_lock (&self->lock);
  waiting = self->waiting != 0;
  if (since)
    *since = self->waiting;
  if (offset)
    *offset = self->pos;
  g_mutex_unlock (&self->lock);
  return waiting;
}

gint64
vg_stream_ahead (VgStream *self)
{
  gint64 ahead;

  g_mutex_lock (&self->lock);
  ahead = available_locked (self, self->pos);
  g_mutex_unlock (&self->lock);
  return ahead;
}

double
vg_stream_fraction (VgStream *self)
{
  double fraction = 0;

  g_mutex_lock (&self->lock);
  if (self->complete)
    fraction = 1;
  else if (self->size > 0 && self->download_offset == 0)
    fraction = CLAMP ((double) self->prefix / self->size, 0, 1);
  g_mutex_unlock (&self->lock);
  return fraction;
}

gboolean
vg_stream_complete (VgStream *self)
{
  gboolean complete;

  g_mutex_lock (&self->lock);
  complete = self->complete;
  g_mutex_unlock (&self->lock);
  return complete;
}

void
vg_stream_get_stats (VgStream *self, gint64 *bytes, guint *requests)
{
  g_mutex_lock (&self->lock);
  if (bytes)
    *bytes = self->bytes;
  if (requests)
    *requests = self->requests;
  g_mutex_unlock (&self->lock);
}
