/* VgMedia: the pictures VibeGram shows (avatars, photos, video stills, stickers), as GPU textures, decoded off the main
 * thread and kept in a cache.
 *
 * A row asks for a file's picture at the size it draws it: when the texture is in the cache it has it at once;
 * otherwise it gets a handle, and later the texture, on the main thread. Asking downloads the file first when TDLib
 * does not have it yet. A row that is bound to something else cancels its handle: a decode not started yet is dropped,
 * so that a fast fling through a long chat does not leave a queue of pictures no one sees. The newest requests are
 * decoded first (they are the rows on screen).
 *
 * JPEG (what TDLib's photos, avatars and stills are) is decoded with libjpeg, at the smallest of its scales that is
 * still at least the size asked for; WebP (stickers) with libwebp, scaled while decoding; PNG with cairo. GTK's own
 * image loading is not used, so that no loader process is ever waited on. */
#pragma once

#include "vg-store.h"

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define VG_TYPE_MEDIA (vg_media_get_type ())
G_DECLARE_FINAL_TYPE (VgMedia, vg_media, VG, MEDIA, GObject)

typedef struct _VgMediaHandle VgMediaHandle;
typedef void (*VgMediaReady) (GdkTexture *texture, gpointer data);

/* download priorities: the higher, the sooner */
#define VG_MEDIA_AVATAR  8
#define VG_MEDIA_PICTURE 16
#define VG_MEDIA_STICKER 12

VgMedia    *vg_media_new        (VgStore *store);
/* `file`'s picture at most `size` px on its longer side (0: as it is). The texture (not a new reference) when it is in
 * the cache; else NULL, and `ready` is called with it later, unless `handle` is cancelled first. `handle` (set only
 * when NULL is returned) must be cancelled when the texture is no longer wanted, and is freed after `ready` */
GdkTexture *vg_media_get        (VgMedia *self, const VgFileInfo *file, int size, int priority, VgMediaReady ready,
                                 gpointer data, VgMediaHandle **handle);
/* a picture on the device (the attach gallery's tiles): `path`'s at most `size` px on its longer side, or a frame of
 * it when `video` (vg-probe.h), cached by its path, its modification time and the size, as vg_media_get's. Videos are
 * decoded one at a time; a video's texture has its length in seconds as its object data "vg-duration" */
GdkTexture *vg_media_get_local  (VgMedia *self, const char *path, gint64 mtime, gboolean video, int size,
                                 VgMediaReady ready, gpointer data, VgMediaHandle **handle);
/* the request dropped, and *handle set to NULL; nothing when it is NULL */
void        vg_media_cancel     (VgMediaHandle **handle);
/* starts a download that something else waits for (a voice note) */
void        vg_media_download   (VgMedia *self, int file_id, int priority);
/* a minithumbnail (a tiny JPEG) as a texture, decoded now (it is a few hundred bytes), cached by its bytes */
GdkTexture *vg_media_mini       (VgMedia *self, GBytes *jpeg);
/* how many textures and bytes are cached, decodes done and their longest time, for the statistics */
void        vg_media_get_stats  (VgMedia *self, guint *textures, gsize *bytes, guint *decodes, double *longest_ms);

/* the decode itself, on any thread: `path`'s picture at most `size` px on its longer side */
GdkTexture *vg_media_decode     (const char *path, int size, GError **error);
GdkTexture *vg_media_decode_bytes (GBytes *bytes, int size, GError **error);

G_END_DECLS
