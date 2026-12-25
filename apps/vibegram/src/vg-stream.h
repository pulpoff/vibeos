/* VgStream: a TDLib file played while it downloads (a video streamed), for GStreamer's playbin.
 *
 * The player's source is an appsrc ("appsrc://") in random-access mode: the demuxer asks for the bytes it needs, at
 * the offsets it needs them, and VgStream answers from the part of the file TDLib has. TDLib downloads a file from an
 * offset on (downloadFile with that offset and no limit) and tells in updateFile how much it has in one piece from
 * there (download_offset, downloaded_prefix_size); the part file, at local.path, has its bytes at their own offsets.
 * When the demuxer asks for bytes that are not there yet, VgStream asks TDLib for the file from there, at the
 * highest priority, and answers when they come: so a seek ahead starts the download where the video now plays, as
 * Telegram's own apps do with a video that supports streaming. The appsrc waits on GStreamer's thread meanwhile;
 * vg_stream_waiting says so (the player shows that it is loading, and pauses until enough is there). Each pull is
 * answered whole, once all of it is there: a demuxer takes a shorter buffer for the end of the file.
 *
 * Made, attached and freed on the main thread; the appsrc's calls come on GStreamer's. */
#pragma once

#include "vg-store.h"

#include <gst/gst.h>

G_BEGIN_DECLS

typedef struct _VgStream VgStream;

/* on the main thread: the file's download moved on, or the stream started or stopped waiting for it */
typedef void (*VgStreamChanged) (gpointer data);

/* `file` as the message has it (the store's newer state is used when there is one) */
VgStream *vg_stream_new       (VgStore *store, const VgFileInfo *file, VgStreamChanged changed, gpointer data);
/* playbin's "source-setup" gives it its appsrc */
void      vg_stream_attach    (VgStream *self, GstElement *appsrc);
/* stops answering (anything waiting is let go) and is freed once GStreamer is done with it; the download it started
 * is cancelled when the file is not all there (what is downloaded stays) */
void      vg_stream_free      (VgStream *self);
/* waiting for TDLib: since when (monotonic µs) in `since`, and at which offset in `offset` */
gboolean  vg_stream_waiting   (VgStream *self, gint64 *since, gint64 *offset);
/* how many bytes from where the demuxer reads now are there in one piece (the whole rest once complete) */
gint64    vg_stream_ahead     (VgStream *self);
/* the part of the file from its start that is there, as a fraction of it (for the seek bar) */
double    vg_stream_fraction  (VgStream *self);
gboolean  vg_stream_complete  (VgStream *self);
/* the bytes answered and the downloads asked for, for the tests */
void      vg_stream_get_stats (VgStream *self, gint64 *bytes, guint *requests);

G_END_DECLS
