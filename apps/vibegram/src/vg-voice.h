/* VgVoice: the voice messages and audio files played, one at a time, with GStreamer's playbin, out of the speaker as
 * media (PipeWire's media.role "music", as Podcasts' sound). Playing one that is not downloaded yet downloads it
 * first and plays it when it is there; one played is marked as heard. "changed" (gint64 chat, gint64 message) when one
 * starts, pauses, stops or moves on (several times a second while playing), for its bubble to draw again; "ended"
 * when one played to its end, for its chat to play the next one not heard yet.
 *
 * Its log has the steps (asked, downloading, playing, ended) and GStreamer's error codes, never a file's name. */
#pragma once

#include "vg-store.h"

#include <gst/gst.h>

G_BEGIN_DECLS

#ifndef VG_VOICE_TYPEDEF
#define VG_VOICE_TYPEDEF
typedef struct _VgVoice VgVoice;
#endif

VgVoice *vg_voice_new       (VgStore *store);
void     vg_voice_free      (VgVoice *self);
/* plays `message`, or pauses or resumes it when it is the one playing */
void     vg_voice_toggle    (VgVoice *self, VgMessage *message);
/* `message` from `fraction` (0..1) of its length: a tap on its waveform. Starts it if it is not the one playing */
void     vg_voice_seek      (VgVoice *self, VgMessage *message, double fraction);
void     vg_voice_stop      (VgVoice *self);
/* 0 not this one, 1 playing (or downloading to play), 2 paused; `progress` 0..1 */
int      vg_voice_state     (VgVoice *self, gint64 chat, gint64 message, double *progress);
/* the one playing (or paused, or downloading to play): its state as vg_voice_state's, 0 when there is none */
int      vg_voice_current   (VgVoice *self, gint64 *chat, gint64 *message, double *progress);
/* why the last one could not be played (translated, for a toast), taken: NULL when nothing failed since */
char    *vg_voice_take_error (VgVoice *self, gint64 chat);
/* "changed" callbacks: called with the chat and the message */
typedef void (*VgVoiceChanged) (gint64 chat, gint64 message, gpointer data);
/* "ended": TRUE when it played something next */
typedef gboolean (*VgVoiceEnded) (gint64 chat, gint64 message, gpointer data);
gulong   vg_voice_connect   (VgVoice *self, VgVoiceChanged changed, VgVoiceEnded ended, gpointer data);
void     vg_voice_disconnect (VgVoice *self, gulong id);

/* the sink VibeGram's sound goes out through: PipeWire's (pulsesink) with media.role "music" and the app's name;
 * VIBEGRAM_AUDIO_SINK names another (the tests' fakesink) */
GstElement *vg_audio_sink_new (void);

G_END_DECLS
