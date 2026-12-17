/* dictate-cues: Agent's state cues, a short sound and a short vibration for listening, working, done, failed, your
 * turn and a message, a sound alone for offline and for the tick while it works. Both go through feedbackd, the
 * phone's feedback service, like the shell's: so the phone's sound mode decides, a sound only on "Sound", a vibration
 * on "Sound" and "Vibrate", nothing on "Silent". Each can be switched off in Agent's settings (cue-sounds,
 * cue-haptics). */
#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

typedef enum {
  DICTATE_CUE_LISTENING,        /* the microphone is about to listen */
  DICTATE_CUE_WORKING,          /* the question is sent, the answer is coming */
  DICTATE_CUE_DONE,             /* the answer is over */
  DICTATE_CUE_FAILED,           /* it went wrong: no answer */
  DICTATE_CUE_YOUR_TURN,        /* a yes or no is asked, and Agent waits for it */
  DICTATE_CUE_MESSAGE,          /* a text came, or a call was missed */
  DICTATE_CUE_OFFLINE,          /* the network is gone: the caller plays it once an outage; no vibration */
  DICTATE_CUE_TICK,             /* still working: the caller plays it every 2 s of a long wait; no vibration */
} DictateCue;

/* plays `cue` as `settings` (vibeos.Dictate) allow; it never waits */
void dictate_cue_play (GSettings *settings, DictateCue cue);

G_END_DECLS
