/* vibe-face: Vision help's face (a11y-redesign-r7 §4, F1). While the mode is on, Vibe's window is this one widget
 * instead of its stage: a colour field filling the window, saying Vibe's state by its colour, a 128 dp shape, a big
 * word, line 2 (what to do now) and a slow movement; above, the "Now" strip (the time, the date, the phone's status as
 * icons and short values: Wi-Fi, the mobile network, the battery, Bluetooth and the weather, vibe-face-status.h; and
 * the last event). Once Vibe has said something, a row under the strip keeps the state (the shape at 44 dp in full
 * ink, and the word; the movement only round that shape) and what was said fills the field under it, scrolled where
 * it is longer, with nothing moving under its text. When Vibe waits for a yes or a no, the field splits: the summary on
 * top, then a yes half and a no half, drawn as the Phone app's and the Clock's ringing screens are, with their
 * deliberate double tap.
 *
 * It draws itself in one snapshot (as answer-view.c's vision_snapshot), not as a layout of small widgets: its sizes
 * stay certain at Vision help's 1.3× text. Its one child is the last thing said: a label in a scrolled window. It
 * acts on nothing itself: it says what was touched (the signals) and the window decides. The colours are
 * vibe-band.c's (vibe_band_colour_rgba), the neutral field dark grey in the dark theme and light grey in the light
 * one. */
#pragma once

#include "vibe-band.h"

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* how the field moves (rule 8 of the proposal: one cycle in 2 s or slower, never a flash; none while the system's
 * animations are off; still after 30 s with no new state) */
typedef enum {
  VIBE_FACE_STILL,
  VIBE_FACE_BREATHE,            /* listening: rings breathing outward from the shape, 2 s */
  VIBE_FACE_SWEEP,              /* working: a slow lighter band across the field, 3 s */
  VIBE_FACE_SPEAK,              /* speaking: the field's brightness rising and falling gently, 2 s */
  VIBE_FACE_PULSE,              /* an event (done, not done, a message): one pulse, then still */
} VibeFaceMotion;

#define VIBE_TYPE_FACE (vibe_face_get_type ())
G_DECLARE_FINAL_TYPE (VibeFace, vibe_face, VIBE, FACE, GtkWidget)

GtkWidget *vibe_face_new             (void);

/* the state: the field's colour (VIBE_BAND_NEUTRAL: the theme's grey), its shape (an icon name, drawn at 128 dp in
 * the text's colour), the word ("Listening"), line 2 (NULL: none), the dashed frame of a wait, and the movement */
void       vibe_face_set_state       (VibeFace *self, VibeBandColour colour, const char *icon, const char *word,
                                      const char *line2, gboolean dashed, VibeFaceMotion motion);
VibeBandColour vibe_face_get_colour  (VibeFace *self);

/* the last thing Vibe said, all of it: then it fills the face under the Now strip and the state's row (the shape
 * small, the word), scrolled by a finger where it is longer; NULL: none (the shape, the word and line 2 in the
 * middle) */
void       vibe_face_set_said        (VibeFace *self, const char *text);
/* the last event, in the Now strip under the date ("Sent to Anna · 10:16"); NULL: none */
void       vibe_face_set_note        (VibeFace *self, const char *note);
/* the battery the Now strip shows, from UPower's DisplayDevice: the percentage rounded, and whether it charges;
 * FALSE when UPower gave none (no UPower, no battery), so a spoken status needs no D-Bus query of its own. It is
 * watched whether or not the face is shown. */
gboolean   vibe_face_get_battery     (VibeFace *self, int *percent, gboolean *charging);

/* the decision split: the summary on top (up to 3 lines: who, then what), the yes half in `yes_colour`
 * (VIBE_BAND_WAITING: white) with its shape, word ("Send · Vol +") and line 2 ("Volume up, or say send"), and the
 * no half, white (black in the dark theme) with a thick outline and ✗. A deliberate double tap on a half chooses it
 * ("choose"); a single tap shows it pressed with "Tap again" for 0.5 s and asks for it to be said ("half-tapped"). No
 * tap counts in the first 500 ms after the split appears */
void       vibe_face_set_decision    (VibeFace *self, const char *summary, VibeBandColour yes_colour,
                                      const char *yes_icon, const char *yes_word, const char *yes_line2,
                                      const char *no_word, const char *no_line2);
void       vibe_face_clear_decision  (VibeFace *self);
gboolean   vibe_face_has_decision    (VibeFace *self);

/* Signals (all with no return value):
 *   "talk"            a tap anywhere while the field is not split
 *   "status"          a finger held still for 0.6 s anywhere (split or not): what's happening, what can I do
 *   "half-tapped"     (gboolean yes) one tap on a half of the split
 *   "choose"          (gboolean yes) the deliberate double tap on a half
 *   "summary-tapped"  a tap on the split's summary
 *   "helper"          a double tap on the top right 48 dp corner: a sighted helper wants the normal view
 *   "settings"        two fingers drawn up or down together: Vibe's settings (and so the way out of Vision help)
 *   "repeat"          two fingers tapped together while the field is not split (a screen reader's pause and resume):
 *                     down within 150 ms of each other, both up within 350 ms of the first, each moving under 16 dp
 * A tap is under 400 ms and moves under 16 dp; a double tap's second tap comes within 500 ms (answer-view.c's
 * V_TAP_MS, V_TAP_MOVE, V_DOUBLE_MS, V_SETTLE_MS). Once a second finger has come down, the touch is no "talk" and no
 * "status", however GTK restarts its gesture, until every finger is up. */

G_END_DECLS
