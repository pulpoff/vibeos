/* pod-player: one episode playing, on GStreamer's playbin, and what happens around it.
 *
 * The episode plays from its download when there is one, else streamed (on a network that counts the data only when
 * mobile-streaming allows it or it was allowed once: "blocked" otherwise). Sound only: a video episode plays its
 * sound (the Video Player plays its film). The speed keeps the voice's pitch (scaletempo), per podcast or the app's.
 * It starts where it was left, after the podcast's intro to skip, and stops before its outro.
 *
 * Its position is kept every few seconds while it plays and when it pauses; the time listened is counted for the
 * statistics. Played to its end (or stopped within smart-mark-played seconds of it) it is marked played, leaves the
 * queue, and the next one in the queue plays when continuous playback is on. The sleep timer pauses it after some
 * minutes or at the end of the episode, the sound fading over the last ten seconds.
 *
 * While it plays the phone is kept from suspending (logind's "sleep" inhibitor, the "block" kind, as the Video Player
 * holds it): the screen goes off, the sound goes on. Paused, nothing is held.
 *
 * The sound goes to the sound server with the role "music"; POD_AUDIO_SINK in the environment names another sink
 * (the tests' fakesink). */
#pragma once

#include "pod-store.h"

G_BEGIN_DECLS

typedef enum {
  POD_PLAYER_STOPPED,           /* nothing loaded */
  POD_PLAYER_PAUSED,
  POD_PLAYER_PLAYING,
  POD_PLAYER_BUFFERING,         /* playing, waiting for the stream */
} PodPlayerState;

#define POD_TYPE_PLAYER (pod_player_get_type ())
G_DECLARE_FINAL_TYPE (PodPlayer, pod_player, POD, PLAYER, GObject)

PodPlayer      *pod_player_get_default  (void);

/* plays `episode` (from its position), or carries on with it when it is the one loaded */
void            pod_player_play_episode (PodPlayer *self, PodEpisode *episode);
/* loads it paused, where it was left: the app's start, with the last episode in the mini player */
void            pod_player_load_episode (PodPlayer *self, PodEpisode *episode);
void            pod_player_play         (PodPlayer *self);
void            pod_player_pause        (PodPlayer *self);
void            pod_player_toggle       (PodPlayer *self);
/* nothing loaded any more (its position kept) */
void            pod_player_stop         (PodPlayer *self);
void            pod_player_seek         (PodPlayer *self, gint64 position_ms);
void            pod_player_skip_forward (PodPlayer *self);
void            pod_player_skip_back    (PodPlayer *self);
/* the next in the queue, this one left unplayed where it is (the skip button marks it played: `played`) */
void            pod_player_next         (PodPlayer *self, gboolean played);
void            pod_player_set_speed    (PodPlayer *self, double speed);
double          pod_player_get_speed    (PodPlayer *self);
void            pod_player_set_volume   (PodPlayer *self, double volume);

PodPlayerState  pod_player_get_state    (PodPlayer *self);
gboolean        pod_player_is_playing   (PodPlayer *self);
PodEpisode     *pod_player_get_episode  (PodPlayer *self);
gint64          pod_player_get_position (PodPlayer *self);
gint64          pod_player_get_duration (PodPlayer *self);

/* the chapters known (PodChapter): the feed's, the chapters file's or the download's ID3 tag; NULL for none */
GPtrArray      *pod_player_get_chapters (PodPlayer *self);
/* the chapter playing (an index into the chapters), -1 for none */
int             pod_player_get_chapter  (PodPlayer *self);
void            pod_player_seek_chapter (PodPlayer *self, int index);

/* the sleep timer: `minutes` from now, or (0) at the end of the episode; -1 off */
void            pod_player_set_sleep    (PodPlayer *self, int minutes);
gboolean        pod_player_sleep_active (PodPlayer *self);
/* what is left of it in ms; 0 for the end of the episode */
gint64          pod_player_sleep_left   (PodPlayer *self);
void            pod_player_sleep_extend (PodPlayer *self, int minutes);

/* chapters from JSON as the store keeps them ([{"start", "title", "url", "image"}]) */
GPtrArray      *pod_chapters_from_json  (const char *json);
char           *pod_chapters_to_json    (GPtrArray *chapters);

/* Signals: "state-changed" (); "episode-changed" (); "position" (gint64 ms), a few times a second while it plays and
 * after a seek; "chapters-changed" (); "sleep-changed" (); "blocked" (PodEpisode): not streamed, the network counts
 * the data; "error" (const char *message); "seeked" (gint64 ms) */

G_END_DECLS
