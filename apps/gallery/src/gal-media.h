/* gal-media: the photos and videos the Gallery shows, found in the user's folders, newest first, and their albums.
 *
 *   the roots      the user's Pictures, Videos and Downloads (XDG user dirs, $HOME/Pictures and so on without them),
 *                  the Camera app's folders inside them, and a DCIM folder at the top of a mounted card; each searched
 *                  down to GAL_MAX_DEPTH, hidden files and folders, and the Camera's half-written ".pending-" files,
 *                  left out
 *   a photo's time when it was taken: EXIF DateTimeOriginal (with its OffsetTimeOriginal when it has one), else the
 *                  file's modification time (a video, a screenshot)
 *   the cache      what was read from each file (its time and size, the time it was taken) is kept in
 *                  $XDG_CACHE_HOME/vibeos-gallery/media.tsv and used again while the file's time and size are the same:
 *                  a second scan reads no photo
 *   albums         one per folder, named after it, its newest item its cover; the Camera app's two folders (photos
 *                  and videos) are one album, "Camera", the first
 *
 * No GTK: the tests link it alone. The scan runs in a thread (gal_scan does it all at once; GalLibrary is the app's
 * view of it, rescanned when a folder changes). */
#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

#define GAL_MAX_DEPTH 6

typedef struct {
  char   *path;        /* absolute */
  char   *dir;         /* the folder it is in */
  char   *album;       /* the album it is in: its folder, or GAL_ALBUM_CAMERA */
  gint64  taken;       /* when it was taken: Unix time, seconds */
  gint64  mtime;       /* the file's modification time, seconds */
  goffset size;
  gboolean video;
} GalMedia;

#define GAL_ALBUM_CAMERA "camera:"

GalMedia *gal_media_ref   (GalMedia *media);
void      gal_media_unref (GalMedia *media);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (GalMedia, gal_media_unref)

/* "image/jpeg", "video/mp4", … from the name; NULL for a file the Gallery does not show */
const char *gal_media_type_for_name (const char *name);
gboolean    gal_media_is_media_name (const char *name);

/* the folders searched, in order, without one inside another (newly allocated, NULL-terminated) */
char      **gal_media_roots (void);
/* the Camera app's folders: Pictures/Camera and Videos/Camera (newly allocated, NULL-terminated) */
char      **gal_media_camera_dirs (void);

/* ---- the cache ---- */

typedef struct _GalCache GalCache;

GalCache *gal_cache_new  (const char *file);   /* NULL: $XDG_CACHE_HOME/vibeos-gallery/media.tsv */
void      gal_cache_free (GalCache *cache);
gboolean  gal_cache_save (GalCache *cache);
/* how many files were read rather than taken from the cache, since it was made (for the tests) */
guint     gal_cache_get_reads (GalCache *cache);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (GalCache, gal_cache_free)

/* ---- scanning ---- */

/* Every photo and video under `roots` (gal_media_roots () for NULL), newest first (by when they were taken, then by
 * path): a GPtrArray of GalMedia. `dirs`, when given, gets every folder searched (for watching them). */
GPtrArray *gal_scan (const char *const *roots, GalCache *cache, GPtrArray *dirs, GCancellable *cancellable);
/* the same for one folder, not its subfolders (a file opened from another app, before the scan has finished) */
GPtrArray *gal_scan_folder (const char *dir, GalCache *cache);
/* one file's item (NULL for a file that is not a photo or a video, or not there) */
GalMedia  *gal_media_new_for_path (const char *path, GalCache *cache);
/* a file opened with the app: any picture, of a kind the library looks for or not (NULL: not a picture) */
GalMedia  *gal_media_new_for_picture (const char *path);

/* newest first; the order gal_scan sorts in */
int        gal_media_compare (gconstpointer a, gconstpointer b);

/* ---- albums ---- */

typedef struct {
  char      *id;       /* the folder, or GAL_ALBUM_CAMERA */
  char      *name;     /* the folder's name; NULL for the Camera album (the app names it) */
  GPtrArray *items;    /* its GalMedia, newest first */
} GalAlbum;

void       gal_album_free (GalAlbum *album);
/* the albums of `media` (newest first): the Camera album first, then the others by their newest item */
GPtrArray *gal_albums (GPtrArray *media);
/* the items of one album */
GPtrArray *gal_media_filter_album (GPtrArray *media, const char *album);
/* the photos only, or the videos only */
GPtrArray *gal_media_filter_videos (GPtrArray *media, gboolean videos);

/* ---- the kinds asked for (the pick mode, gal-picker.h) ---- */
/* whether `type` ("image/jpeg") is one of `patterns`: types ("image/png"), a kind's every type ("image/" and a star),
 * or every type (a star, or a star, a slash and a star); NULL or empty `patterns` mean pictures, every image/ type, so
 * that a video is never picked unless it is asked for.
 * A NULL `type` (not a photo or a video) matches nothing. */
gboolean   gal_media_type_matches (const char *type, const char *const *patterns);
/* the items whose type (from the name) is one of `patterns` */
GPtrArray *gal_media_filter_types (GPtrArray *media, const char *const *patterns);

G_END_DECLS
