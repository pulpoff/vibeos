/* vg-storage: how much of Telegram's files VibeGram keeps on the device (Settings > Storage), and which it
 * downloads by itself (Settings > Automatic download).
 *
 * TDLib keeps the files and deletes them, with optimizeStorage (td_api.tl, TDLib 1.8.72):
 *   size            the most the files may take after the run, in bytes;
 *   ttl             a file not opened (its atime) for this many seconds goes;
 *   count           the most files (-1: TDLib's 40000);
 *   immunity_delay  a file made or written to (its mtime) this recently stays, whatever the rest says;
 *   file_types      empty: every type but thumbnails, profile photos, stickers and wallpapers (TDLib keeps those);
 *   exclude_chat_ids  files of these chats stay.
 * Its own optimizer (the option use_storage_optimizer) is off unless set: VibeGram runs optimizeStorage itself, from
 * the settings, at the start, once a day, and when downloads take the files over the limit. A video's part file,
 * streamed, counts and goes like any other (TDLib's scan reads its temp folder, and its database knows the part's
 * type). Files saved or shared out of VibeGram are copies outside TDLib's folder: never touched.
 *
 * TDLib downloads nothing by itself: what downloads is what the app asks for. Its own auto-download settings
 * (setAutoDownloadSettings) are the account's, kept on Telegram's servers, and have no chat kinds: VibeGram does
 * not set them, and decides here, from its own keys, per chat kind (private, groups, channels), per media (photos,
 * videos, files) and per network (Wi-Fi, mobile data). Pictures not downloaded show as their preview (a photo's
 * small size, a video's still), and the whole downloads on a tap. */
#pragma once

#include "vg-store.h"

#include <gio/gio.h>

G_BEGIN_DECLS

/* ---- Settings > Storage, as optimizeStorage's parameters ---- */

/* the limit's unit: a GB as g_format_size (VibeGram's sizes) counts it, so that "2 GB" reads the same everywhere */
#define VG_STORAGE_GB           G_GINT64_CONSTANT (1000000000)
#define VG_STORAGE_LIMIT_MIN    1
#define VG_STORAGE_LIMIT_MAX    10
/* seconds after a file was made or last written to (a download, a stream) that it stays in an automatic run */
#define VG_STORAGE_IMMUNITY     3600
/* thumbnails, avatars and stickers (TDLib's own exceptions) go in a second run of their own: unopened for as long
 * as the rest, and the oldest above this share of the limit (1/10) */
#define VG_STORAGE_SMALL_SHARE  10
/* a day, between automatic runs */
#define VG_STORAGE_PERIOD       (24 * 3600)

typedef struct {
  gint64 size;            /* bytes */
  int    ttl;             /* seconds; G_MAXINT32 for never */
  int    immunity_delay;  /* seconds */
} VgStorageParams;

/* keep-media's choice ("3-days" ... "forever") in seconds; G_MAXINT32 for forever; a week for one not known */
int         vg_storage_keep_seconds     (const char *keep);
/* the automatic run's parameters for a limit (GB, clamped to 1..10) and keep-media's choice */
void        vg_storage_params           (int limit_gb, const char *keep, VgStorageParams *params);
/* Clear cache's: everything TDLib may delete, now */
void        vg_storage_clear_params     (VgStorageParams *params);
/* optimizeStorage with `params`: the media (`small` FALSE: every type but TDLib's exceptions) or the thumbnails,
 * avatars and stickers (`small` TRUE); the files of the `n_exclude` chats in `exclude` stay */
JsonObject *vg_storage_optimize_request (const VgStorageParams *params, gboolean small, const gint64 *exclude,
                                         guint n_exclude, gboolean return_deleted);

/* ---- Settings > Automatic download ---- */

typedef enum {
  VG_AUTO_PHOTOS,
  VG_AUTO_VIDEOS,
  VG_AUTO_FILES,
  VG_AUTO_N_MEDIA
} VgAutoMedia;

/* in which chats: each takes in the ones before it */
typedef enum {
  VG_AUTO_NEVER,
  VG_AUTO_PRIVATE,       /* private chats */
  VG_AUTO_GROUPS,        /* and groups */
  VG_AUTO_ALL,           /* and channels */
  VG_AUTO_N_LEVELS
} VgAutoLevel;

/* the keys' choices, in VgAutoLevel's order */
extern const char *const vg_storage_auto_choices[VG_AUTO_N_LEVELS];

/* the key of `media` on mobile data (`metered`) or on Wi-Fi: "download-photos-wifi" ... */
const char  *vg_storage_auto_key      (VgAutoMedia media, gboolean metered);
VgAutoLevel  vg_storage_auto_level    (const char *choice);
/* the largest file of `media` that downloads by itself (videos and files; photos have none: G_MAXINT64) */
gint64       vg_storage_auto_max_size (VgAutoMedia media, gboolean metered);
/* whether a file of `media`, `size` bytes (0: not known), in a chat of `chat` kind downloads by itself at `level` */
gboolean     vg_storage_auto_allows   (VgAutoLevel level, VgChatKind chat, VgAutoMedia media, gint64 size,
                                       gboolean metered);
/* the same with `settings`' keys, on the network the device is on now (GNetworkMonitor's network-metered) */
gboolean     vg_storage_auto_download (GSettings *settings, VgChatKind chat, VgAutoMedia media, gint64 size);
/* whether the device is on mobile data now; VIBEGRAM_METERED=1 or 0 says instead (the tests) */
gboolean     vg_storage_metered       (void);

/* ---- the runner ---- */

#define VG_TYPE_STORAGE (vg_storage_get_type ())
G_DECLARE_FINAL_TYPE (VgStorage, vg_storage, VG, STORAGE, GObject)

/* what the files take, by kind; total includes the rest (thumbnails, avatars, stickers) */
typedef struct {
  gint64 total, photos, videos, voice, files, other;
} VgStorageUsage;

/* `usage` NULL when TDLib could not say */
typedef void (*VgStorageUsageReady) (const VgStorageUsage *usage, gpointer owner);
/* `freed` bytes, -1 when the run failed */
typedef void (*VgStorageCleared)    (gint64 freed, gpointer owner);

/* runs optimizeStorage from `settings` once signed in, a day after, and when downloads take the files over the
 * limit; again when the limit or keep-media changes. The first one made is the default */
VgStorage *vg_storage_new         (VgStore *store, GSettings *settings);
VgStorage *vg_storage_get_default (void);
/* the files of a chat in use (open, playing) stay until it is released: counted, chat id 0 is ignored */
void       vg_storage_hold        (VgStorage *self, gint64 chat_id);
void       vg_storage_release     (VgStorage *self, gint64 chat_id);
/* what the files take: `exact` FALSE is TDLib's running count (getStorageStatisticsFast, at once, the total only),
 * TRUE a scan of the files (getStorageStatistics, by kind). `ready` with `owner` (a GObject, held weakly) */
void       vg_storage_get_usage   (VgStorage *self, gboolean exact, VgStorageUsageReady ready, gpointer owner);
/* Clear cache: every file TDLib may delete but the held chats', and the bytes freed to `done` */
void       vg_storage_clear       (VgStorage *self, VgStorageCleared done, gpointer owner);
/* an automatic run now (after the settings changed: they are watched already) */
void       vg_storage_optimize    (VgStorage *self);
/* the limit in bytes, from the settings */
gint64     vg_storage_get_limit   (VgStorage *self);
/* automatic runs done, for the tests */
guint      vg_storage_get_runs    (VgStorage *self);

/* TDLib's file type ("fileTypePhoto" ...) counted into `usage` */
void       vg_storage_usage_add   (VgStorageUsage *usage, const char *file_type, gint64 size);

G_END_DECLS
