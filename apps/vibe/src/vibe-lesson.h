/* vibe-lesson: Vision help's two-minute lesson by doing (a11y-redesign-r7 §7, F3; in a11y-r8's order). Right after the
 * mode turns on, or when "lesson" is said, Vibe teaches its five controls by having them pressed once each: the volume
 * key's top end (yes) and bottom end (no), holding the screen (what's happening), a practice message that goes nowhere
 * (cancelled, then "sent"), whether colours are seen, power twice (talk: "what time is it"), and last power once
 * (stop), which also darkens and locks the phone: its line closes the lesson. Each step waits 10 s after its line,
 * says it once more, then moves on; "skip" (said after power twice) ends it.
 *
 * It pauses whenever the window says so (vibe_lesson_set_paused (): Vibe not in front, a call, a card, a text offered,
 * the user's own turn, something Vibe announces): no timer, no line and no keys then, and on resuming its step's line
 * again after "Let's go on.". A line of its own cut short moves it on only when the user cut it (the power key's stop,
 * a tap: vibe_lesson_stopping ()); cut by anything else, it is said again when the lesson resumes.
 *
 * It has no model and no tool of its own: the practice card is only drawn and said, never a DictateAction, never
 * logged and never told to the model. The window speaks for it, splits the face for it and gives it the keys. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

typedef struct _VibeLesson VibeLesson;

/* the face's split while a step asks for a yes or a no; the verbs are for one tap on a half ("Send. Double tap…") */
typedef struct {
  const char *summary;
  const char *yes_verb, *yes_word, *yes_line2;
  const char *no_verb, *no_word, *no_line2;
} VibeLessonSplit;

typedef struct {
  /* say `text` (cutting what Vibe was saying); `your_turn`: the "your turn" sound once it is said. FALSE when it was
   * not said: the user's turn is going on (the lesson says it again when it resumes), or it cannot be played (the
   * window then ends the lesson) */
  gboolean (*say)      (gpointer data, const char *text, gboolean your_turn);
  /* the face's split changed (vibe_lesson_get_split ()) */
  void (*split)        (gpointer data);
  /* say what's happening, as holding the face does */
  void (*status)       (gpointer data);
  /* the colours' names said the first time each shows (TRUE), or never (FALSE: "I can't see colours") */
  void (*colour_names) (gpointer data, gboolean on);
  /* the lesson is over (done or skipped): the window frees it, from an idle */
  void (*over)         (gpointer data);
} VibeLessonHooks;

typedef enum {
  VIBE_LESSON_KEY_NOT_TAKEN,    /* not the lesson's: the key does what it does */
  VIBE_LESSON_KEY_RIGHT,        /* the key the step asked for: its sound */
  VIBE_LESSON_KEY_WRONG,        /* taken, not the one asked for: no sound, the step's line again */
} VibeLessonKey;

VibeLesson   *vibe_lesson_new         (const char *language, const VibeLessonHooks *hooks, gpointer data);
void          vibe_lesson_free        (VibeLesson *self);
void          vibe_lesson_start       (VibeLesson *self);

/* the window's view of whether the lesson must wait (see above); TRUE when that changed */
gboolean      vibe_lesson_set_paused  (VibeLesson *self, gboolean paused);
gboolean      vibe_lesson_get_paused  (VibeLesson *self);
/* the volume keys are the lesson's now: a step that asks for one, not paused */
gboolean      vibe_lesson_wants_keys  (VibeLesson *self);
/* the split the current step shows, or NULL */
const VibeLessonSplit *vibe_lesson_get_split (VibeLesson *self);
/* volume up (1) or down (-1), or a half of the face chosen */
VibeLessonKey vibe_lesson_volume      (VibeLesson *self, int direction);
/* the user stops Vibe's speech (the power key once, a tap on the face): called before it is stopped */
void          vibe_lesson_stopping    (VibeLesson *self);
/* the face held: TRUE when the lesson took it (it then asks for the status itself) */
gboolean      vibe_lesson_hold        (VibeLesson *self);
/* the status it asked for (hooks->status) begins to be said: Vibe's quiet after it is its end */
void          vibe_lesson_status_said (VibeLesson *self);
/* a turn the user started was answered and its reply has ended */
void          vibe_lesson_turn_over   (VibeLesson *self);
/* Vibe has gone quiet; `played_out`: what it said was said to its end */
void          vibe_lesson_idle        (VibeLesson *self, gboolean played_out);
/* a turn heard while the lesson runs: TRUE when it was the lesson's ("skip"), and is not to be asked */
gboolean      vibe_lesson_said        (VibeLesson *self, const char *said);

G_END_DECLS
