/* vg-probe: what VibeGram reads from a file on the device before sending it (vg-attach.h), on any thread but the
 * main one: a picture's size, a video's size, length and a frame of it, a sound's length and its title and performer.
 *
 * A picture's size is read from its header (JPEG, PNG, WebP), without decoding it. A video's frame is GStreamer's,
 * decoded in software (one frame does not need the phone's hardware decoder, and a software one cannot wedge it),
 * turned upright by its rotation, then made smaller with cairo. A sound's length and tags are GStreamer's
 * discoverer's. Nothing is changed in the file, and nothing is sent anywhere. */
#pragma once

#include <gdk/gdk.h>

G_BEGIN_DECLS

/* JPEG, PNG or WebP: its size in pixels; FALSE when it is none of them */
gboolean    vg_probe_picture    (const char *path, int *width, int *height);
/* a frame of the video (at most `size` px on its longer side), its size upright and its length in seconds; NULL with
 * `error` when it cannot be decoded. The frame is from a second in (the first is often black), or from the start of a
 * shorter one */
GdkTexture *vg_probe_video      (const char *path, int size, int *width, int *height, int *duration, GError **error);
/* a sound's length in seconds, and its title and performer (artist) from its tags ("" when it has none); FALSE when
 * GStreamer cannot read it */
gboolean    vg_probe_audio      (const char *path, int *duration, char **title, char **performer);
/* `texture` as a JPEG file at `path` (a video's thumbnail: Telegram's are JPEGs of 320 px at most) */
gboolean    vg_probe_write_jpeg (GdkTexture *texture, const char *path, int quality, GError **error);

G_END_DECLS
