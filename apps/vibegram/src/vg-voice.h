/* VgVoice: the voice notes played, one at a time, with GStreamer's playbin. Playing one that is not downloaded yet
 * downloads it first and plays it when it is there. "changed" (gint64 chat, gint64 message) when one starts, pauses,
 * stops or moves on (several times a second while playing), for its bubble to draw again. */
#pragma once

#include "vg-store.h"

G_BEGIN_DECLS

VgVoice *vg_voice_new       (VgStore *store);
void     vg_voice_free      (VgVoice *self);
/* plays `message`, or pauses or resumes it when it is the one playing */
void     vg_voice_toggle    (VgVoice *self, VgMessage *message);
void     vg_voice_stop      (VgVoice *self);
/* 0 not this one, 1 playing, 2 paused; `progress` 0..1 */
int      vg_voice_state     (VgVoice *self, gint64 chat, gint64 message, double *progress);
/* "changed" callbacks: called with the chat and the message */
typedef void (*VgVoiceChanged) (gint64 chat, gint64 message, gpointer data);
gulong   vg_voice_connect   (VgVoice *self, VgVoiceChanged changed, gpointer data);
void     vg_voice_disconnect (VgVoice *self, gulong id);

G_END_DECLS
