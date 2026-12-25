/* VgPlayer: a video (a video, a GIF, a round video message) played in the app, with GStreamer's playbin into
 * gtk4paintablesink, whose paintable the viewer draws.
 *
 * A downloaded video plays from its file; one that is not plays as it downloads (VgStream), and pauses, loading,
 * when it gets to what is not there yet. The video is decoded by the hardware's decoder where GStreamer has one (the
 * Exynos phones' MFC and the Snapdragons' Venus through V4L2), and by software otherwise: if the hardware's fails,
 * the video starts again where it was with the hardware's decoders left out (VIBEGRAM_VIDEO_SOFTWARE=1 leaves them
 * out from the start). Sound goes out as media (PipeWire's media.role "music"), as Podcasts' does.
 *
 * VIBEGRAM_VIDEO_STATS=1 prints, when a player is freed, which decoder it used and how many frames it showed and
 * dropped. Made, used and freed on the main thread. */
#pragma once

#include "vg-store.h"

#include <gtk/gtk.h>

G_BEGIN_DECLS

typedef struct _VgPlayer VgPlayer;

typedef enum {
  VG_PLAYER_LOADING,          /* not shown yet, or waiting for more of the file */
  VG_PLAYER_PLAYING,
  VG_PLAYER_PAUSED,
  VG_PLAYER_ENDED,
  VG_PLAYER_FAILED,           /* vg_player_get_error says why */
} VgPlayerState;

/* on the main thread: its state, its position or its download changed, or its paintable is a new one */
typedef void (*VgPlayerChanged) (gpointer data);

/* `loop`: from the start again at the end (a GIF); `muted`: no sound at all (a GIF has none) */
VgPlayer      *vg_player_new           (VgStore *store, const VgFileInfo *file, gboolean loop, gboolean muted,
                                        VgPlayerChanged changed, gpointer data);
void           vg_player_free          (VgPlayer *self);
/* what to draw (not a new reference): a new one after the hardware's decoder failed; NULL when nothing can play */
GdkPaintable  *vg_player_get_paintable (VgPlayer *self);
void           vg_player_play          (VgPlayer *self);
void           vg_player_pause         (VgPlayer *self);
void           vg_player_toggle        (VgPlayer *self);
/* to `seconds` from the start */
void           vg_player_seek          (VgPlayer *self, double seconds);
VgPlayerState  vg_player_get_state     (VgPlayer *self);
/* whether it is to play (the play button shows pause): also while it loads */
gboolean       vg_player_get_wanted    (VgPlayer *self);
double         vg_player_get_position  (VgPlayer *self);
double         vg_player_get_duration  (VgPlayer *self);
/* how much of the file from its start is downloaded (0..1) */
double         vg_player_get_downloaded (VgPlayer *self);
/* why it failed, for the user (translated), or NULL */
const char    *vg_player_get_error     (VgPlayer *self);
/* the video decoder's GStreamer name ("v4l2h264dec", "avdec_h264"), once it has one, or NULL */
const char    *vg_player_get_decoder   (VgPlayer *self);
/* frames shown and dropped so far */
void           vg_player_get_frames    (VgPlayer *self, guint64 *rendered, guint64 *dropped);
/* bytes streamed (0 for a file played from the disk), for the tests */
gint64         vg_player_get_streamed  (VgPlayer *self);

G_END_DECLS
