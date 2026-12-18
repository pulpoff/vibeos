/* gt-engine: Getit's BitTorrent engine, libtorrent-rasterbar 2.0 (BSD-3-Clause) behind a C API in GLib's types.
 *
 * One engine is one libtorrent session and the torrents it keeps in a state directory:
 *
 *   STATE/session.dat              the session's own state (the DHT's nodes)
 *   STATE/torrents/ID.resume       each torrent's resume data, its metadata (the info dictionary) in it, and
 *                                  Getit's own keys (getit-*): written atomically after every change that matters
 *
 * A torrent's id is the hex of its v1 info-hash, or of its v2 one for a v2-only torrent, fixed when it is added (a
 * hybrid torrent added from a v2-only magnet keeps its v2 id once its metadata brings the v1 hash).
 *
 * The engine runs on the thread-default main context of the thread that made it: libtorrent's alerts wake it there
 * (a pipe, a GSource), and a tick every 2 s applies the seeding limits, moves finished downloads and saves what
 * changed. Every call is from that thread.
 *
 * What it returns is GVariant, as the daemon puts it on the bus (vibeos.Getit.Daemon1, gt-daemon.c):
 *
 *   a torrent in the list (a{sv}):  id s, name s, state s, progress d, size t (what is wanted), done t,
 *                                   total t (the whole torrent), down u, up u (bytes/s), eta x (s, -1: none),
 *                                   seeds i, peers i, seeds-total i, peers-total i, added x, completed x (Unix
 *                                   s, 0: not yet), ratio d, uploaded t, downloaded t, queue i, error s,
 *                                   error-kind s, save-path s, has-metadata b, sequential b, private b
 *   state:     "checking", "metadata" (a magnet's info being fetched), "downloading", "seeding", "finished"
 *              (all wanted, not seeding), "paused", "queued" (waiting for a slot), "error", "moving"
 *   error-kind: "", "disk-full" (no space, or a file larger than the disk takes), "permission", "other"
 *
 * Every function that takes an id fails with G_IO_ERROR_NOT_FOUND for an id it does not have. */
#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

typedef enum {
  GT_ENCRYPTION_PREFER,     /* encrypted when the peer can, plain otherwise (libtorrent's default) */
  GT_ENCRYPTION_REQUIRE,    /* encrypted connections only */
  GT_ENCRYPTION_OFF,        /* plain connections only */
} GtEncryption;

typedef struct {
  int           download_limit;     /* bytes/s, 0: none */
  int           upload_limit;
  int           max_downloads;      /* the queue: downloading at once, seeding at once, both; -1: no limit */
  int           max_seeds;
  int           max_active;
  int           max_connections;    /* 0: libtorrent's */
  int           port;               /* 0: any free one */
  const char   *listen_host;        /* NULL: every address (the tests: 127.0.0.1) */
  GtEncryption  encryption;
  gboolean      dht, lsd, pex, upnp, utp;
  gboolean      seed;               /* go on seeding once done */
  double        ratio_limit;        /* stop seeding at this ratio, 0: never */
  int           seed_minutes;       /* stop seeding after this long, 0: never */
  const char   *move_to;            /* finished downloads are moved here; NULL or "": they stay */
  gboolean      add_to_top;         /* a new torrent goes first in the queue */
  const char *const *trackers;      /* added to every new torrent that is not private; NULL: none */
} GtSettings;

void gt_settings_init_defaults (GtSettings *settings);

typedef enum {
  GT_EVENT_ADDED,           /* a torrent came into the list */
  GT_EVENT_REMOVED,         /* it went (with its data when it was asked to) */
  GT_EVENT_METADATA,        /* a magnet's metadata arrived: its files are known */
  GT_EVENT_FINISHED,        /* everything wanted is downloaded; text: its name */
  GT_EVENT_ERROR,           /* it stopped on an error; text: the message */
  GT_EVENT_MOVED,           /* its data moved (the finished folder, or asked); text: the new path */
  GT_EVENT_CHANGED,         /* its state changed (paused, resumed, queued, checking) */
} GtEvent;

typedef struct _GtEngine GtEngine;

typedef void (*GtEngineEventFunc) (GtEngine *engine, GtEvent event, const char *id, const char *text, gpointer data);

/* the engine with the torrents STATE holds, each as it was left (paused ones paused) */
GtEngine *gt_engine_new            (const char *state_dir, const GtSettings *settings, GError **error);
void      gt_engine_set_event_func (GtEngine *self, GtEngineEventFunc func, gpointer data);
void      gt_engine_apply_settings (GtEngine *self, const GtSettings *settings);
/* saves every torrent's resume data, waiting for it at most `timeout_ms`; then the engine can be freed */
void      gt_engine_save_all       (GtEngine *self, int timeout_ms);
void      gt_engine_free           (GtEngine *self);

/* ---- adding --------------------------------------------------------------------------------------------------- */

/* What a .torrent holds (a{sv}): name s, size t, files a(st) (path, size; pad files left out), comment s,
 * creator s, created x, private b, pieces i, piece-length i, v1 s, v2 s (the info-hashes' hex, "" without),
 * trackers as, id s, magnet s. G_IO_ERROR_INVALID_DATA for anything that is not a torrent. */
GVariant *gt_engine_inspect        (GBytes *torrent, GError **error);

/* options (a{sv}, may be NULL): save-path s (else the user's Downloads), wanted ab (one per file, every file
 * without it), sequential b, first-last b, paused b, seeding b (the files are there complete: Create's own, not
 * checked again). Returns the new torrent's id; G_IO_ERROR_EXISTS when it is in
 * the list already (`existing`, when given, gets its id) */
char     *gt_engine_add            (GtEngine *self, GBytes *torrent, GVariant *options, char **existing,
                                    GError **error);
/* A magnet link: added at once with `options` (every file wanted once its metadata comes), or with `preview` as a
 * hidden torrent that only fetches the metadata (not in the list, not saved, nothing downloaded) until
 * gt_engine_confirm makes it one with the options chosen then, or gt_engine_cancel drops it. */
char     *gt_engine_add_magnet     (GtEngine *self, const char *uri, GVariant *options, gboolean preview,
                                    char **existing, GError **error);
gboolean  gt_engine_confirm        (GtEngine *self, const char *id, GVariant *options, GError **error);
gboolean  gt_engine_cancel         (GtEngine *self, const char *id, GError **error);
/* a torrent's metadata as gt_engine_inspect gives it (a preview's, once it came), with has-metadata b */
GVariant *gt_engine_info           (GtEngine *self, const char *id, GError **error);

/* ---- the list and one torrent --------------------------------------------------------------------------------- */

/* every torrent in the list, in the order they were added (aa{sv}, above) */
GVariant *gt_engine_list           (GtEngine *self);
/* the session (a{sv}): down u, up u (bytes/s), downloaded t, uploaded t (this session), count i, finished i,
 * active i (downloading or seeding), downloading i, port i (listening, 0: not), incoming b (a peer came in),
 * dht b (running), paused b (the whole session: Wi-Fi only, the battery) */
GVariant *gt_engine_totals         (GtEngine *self);
/* the list's dictionary and more (a{sv}): comment s, creator s, created x, pieces i, have-pieces i, piece-length i,
 * v1 s, v2 s, files i, availability d, active x, seeding x (s), wasted t, last-complete x, first-last b,
 * down-limit i, up-limit i (bytes/s, -1 or 0: none), magnet s, connections i, current-tracker s */
GVariant *gt_engine_details        (GtEngine *self, const char *id, GError **error);
/* its files (a(sttib)): path (in the torrent, its folder first), size, done, priority (0 skip, 1 low, 4 normal,
 * 7 high), and whether the file is on disk complete */
GVariant *gt_engine_files          (GtEngine *self, const char *id, GError **error);
/* its trackers (aa{sv}): url s, tier i, status s ("working", "updating", "error", "waiting"), message s, seeds i,
 * peers i, downloaded i (-1: not known), next x (s to the next announce) */
GVariant *gt_engine_trackers       (GtEngine *self, const char *id, GError **error);
/* the peers connected (aa{sv}): address s, client s, down u, up u, progress d, downloaded t, uploaded t, seed b,
 * encrypted b, utp b, incoming b, source s ("tracker", "dht", "pex", "lsd", "incoming", "") */
GVariant *gt_engine_peers          (GtEngine *self, const char *id, GError **error);
/* one byte per piece: 0 missing, 1 being downloaded, 2 have */
GBytes   *gt_engine_pieces         (GtEngine *self, const char *id, GError **error);
char     *gt_engine_magnet         (GtEngine *self, const char *id, GError **error);
/* the data's path: save path / name, what Files shows for it */
char     *gt_engine_data_path      (GtEngine *self, const char *id, GError **error);

/* ---- acting --------------------------------------------------------------------------------------------------- */

gboolean  gt_engine_pause          (GtEngine *self, const char *id, GError **error);
gboolean  gt_engine_resume         (GtEngine *self, const char *id, GError **error);
void      gt_engine_pause_all      (GtEngine *self);
void      gt_engine_resume_all     (GtEngine *self);
gboolean  gt_engine_remove         (GtEngine *self, const char *id, gboolean with_data, GError **error);
gboolean  gt_engine_recheck        (GtEngine *self, const char *id, GError **error);
gboolean  gt_engine_reannounce     (GtEngine *self, const char *id, GError **error);
/* one priority per file (ai) */
gboolean  gt_engine_set_priorities (GtEngine *self, const char *id, GVariant *priorities, GError **error);
gboolean  gt_engine_set_sequential (GtEngine *self, const char *id, gboolean on, GError **error);
gboolean  gt_engine_set_first_last (GtEngine *self, const char *id, gboolean on, GError **error);
/* bytes/s, 0: none */
gboolean  gt_engine_set_limits     (GtEngine *self, const char *id, int down, int up, GError **error);
gboolean  gt_engine_move           (GtEngine *self, const char *id, const char *path, GError **error);
gboolean  gt_engine_add_trackers   (GtEngine *self, const char *id, const char *const *urls, GError **error);
gboolean  gt_engine_remove_trackers (GtEngine *self, const char *id, const char *const *urls, GError **error);
/* "1.2.3.4:6881" or "[::1]:6881" */
gboolean  gt_engine_add_peer       (GtEngine *self, const char *id, const char *address, GError **error);

/* the whole session paused (Wi-Fi only, the battery) or going again; each torrent keeps its own state */
void      gt_engine_set_session_paused (GtEngine *self, gboolean paused);
/* a torrent is downloading or seeding (or waiting to), not paused */
gboolean  gt_engine_has_active     (GtEngine *self);
gboolean  gt_engine_has_downloading (GtEngine *self);
/* without a session: whether STATE has a torrent that was left going (not paused, not done with seeding off) */
gboolean  gt_engine_state_has_active (const char *state_dir);

/* ---- making a .torrent ---------------------------------------------------------------------------------------- */

typedef void (*GtCreateProgress) (double fraction, gpointer data);

/* the .torrent of a file or folder: options (a{sv}, may be NULL): trackers as, web-seeds as, comment s, private b,
 * kind s ("hybrid", the default, "v1" or "v2"), piece-length i (0: chosen by size). `progress` is called from the
 * calling thread as the pieces are hashed; `cancellable` stops it. */
GBytes   *gt_engine_create_torrent (const char *path, GVariant *options, GtCreateProgress progress, gpointer data,
                                    GCancellable *cancellable, GError **error);

G_END_DECLS
