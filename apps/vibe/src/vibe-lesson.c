/* vibe-lesson: see vibe-lesson.h. */
#include "vibe-lesson.h"
#include "dictate-offline.h"

#include <glib/gi18n.h>
#include <string.h>

#define WAIT_S 10               /* after a step's line: then it is said once more, then the lesson moves on */

typedef enum {
  EXPECT_NOTHING,               /* a line only: the next step once it is said */
  EXPECT_UP,
  EXPECT_DOWN,
  EXPECT_HOLD,                  /* the face held */
  EXPECT_YES_NO,                /* the colours question: either key */
  EXPECT_TURN,                  /* a turn of the user's, answered */
  EXPECT_STOP,                  /* its own line stopped by the user (the power key once): the lesson's end */
} Expect;

typedef enum {
  SPLIT_NONE,
  SPLIT_PRACTICE,               /* the practice message's Send and Cancel */
  SPLIT_COLOURS,                /* Yes and No */
} Split;

#define NONE (-1)

typedef struct {
  /* its line, and what is said after it in the same breath (the practice card, the text to stop), NONE for none */
  int line, then, then2;
  int again, done;
  Expect expect;
  Split split;
  gboolean your_turn;           /* "your turn" once its line is said: a key answers it */
} Step;

/* power once last: it darkens and locks the phone, after which no key or touch reaches Vibe (a11y-r8 P1-1) */
static const Step STEPS[] = {
  { DICTATE_LESSON_INTRO, NONE, NONE, NONE, NONE, EXPECT_NOTHING, SPLIT_NONE, FALSE },
  { DICTATE_LESSON_VOLUME_UP, NONE, NONE, DICTATE_LESSON_VOLUME_UP_AGAIN, DICTATE_LESSON_VOLUME_UP_DONE, EXPECT_UP,
    SPLIT_NONE, FALSE },
  { DICTATE_LESSON_VOLUME_DOWN, NONE, NONE, DICTATE_LESSON_VOLUME_DOWN_AGAIN, DICTATE_LESSON_VOLUME_DOWN_DONE,
    EXPECT_DOWN, SPLIT_NONE, FALSE },
  { DICTATE_LESSON_HOLD, NONE, NONE, DICTATE_LESSON_HOLD_AGAIN, DICTATE_LESSON_HOLD_DONE, EXPECT_HOLD, SPLIT_NONE,
    FALSE },
  { DICTATE_LESSON_PRACTICE, DICTATE_LESSON_PRACTICE_CARD, DICTATE_LESSON_PRACTICE_CANCEL,
    DICTATE_LESSON_PRACTICE_CANCEL_AGAIN, DICTATE_LESSON_PRACTICE_CANCEL_DONE, EXPECT_DOWN, SPLIT_PRACTICE, TRUE },
  { DICTATE_LESSON_PRACTICE_SEND, DICTATE_LESSON_PRACTICE_CARD, NONE, DICTATE_LESSON_PRACTICE_SEND_AGAIN,
    DICTATE_LESSON_PRACTICE_SEND_DONE, EXPECT_UP, SPLIT_PRACTICE, TRUE },
  { DICTATE_LESSON_COLOURS, NONE, NONE, DICTATE_LESSON_COLOURS_AGAIN, NONE, EXPECT_YES_NO, SPLIT_COLOURS, TRUE },
  { DICTATE_LESSON_POWER_TWICE, NONE, NONE, DICTATE_LESSON_POWER_TWICE_AGAIN, DICTATE_LESSON_POWER_TWICE_DONE,
    EXPECT_TURN, SPLIT_NONE, FALSE },
  { DICTATE_LESSON_POWER_ONCE, DICTATE_LESSON_POWER_ONCE_TEXT, NONE, DICTATE_LESSON_POWER_ONCE_AGAIN,
    DICTATE_LESSON_POWER_ONCE_DONE, EXPECT_STOP, SPLIT_NONE, FALSE },
};

typedef enum {
  PHASE_LINE,                   /* the step's line is being said */
  PHASE_WAIT,                   /* said: waiting for what the step asks */
  PHASE_STATUS,                 /* the hold's status is being said, the step's "done" line after it */
  PHASE_DONE,                   /* the step's "done" line (or the colours' answer) is being said: the next step after it */
} Phase;

struct _VibeLesson
{
  char *language;
  const VibeLessonHooks *hooks;
  gpointer data;
  guint step;
  Phase phase;
  gboolean again;               /* the step's line was said once more already */
  gboolean saying;              /* a line of the lesson's is being said */
  gboolean muting;              /* Vibe's speech being cut for a new line: the quiet that makes is not the line's end */
  gboolean user_stop;           /* the user is stopping the line being said (vibe_lesson_stopping ()) */
  gboolean paused;
  gboolean interrupted;         /* a line was cut, or not said, or a wait was stopped: the step again on resuming */
  gboolean status_heard;        /* PHASE_STATUS: the status began */
  gboolean finished;
  VibeLessonSplit split;
  char *split_summary, *split_yes_word;
  guint wait_id, resume_id, over_id;
};

static const char *
line (VibeLesson *self, int which)
{
  return dictate_offline_lesson_line (self->language, which);
}

static void
say (VibeLesson *self, const char *text, gboolean your_turn)
{
  self->interrupted = FALSE;
  self->muting = TRUE;
  self->saying = self->hooks->say (self->data, text, your_turn);
  self->muting = FALSE;
  /* the user's turn is on: said again when it is over (or, if it could not be played, the window ends the lesson) */
  if (!self->saying)
    self->interrupted = TRUE;
}

/* the step's line (or its "once more"), with what follows it; after "Let's go on." when resuming */
static void
say_step (VibeLesson *self, gboolean resuming)
{
  const Step *step = &STEPS[self->step];
  g_autoptr (GString) text = g_string_new (NULL);

  if (resuming)
    g_string_append_printf (text, "%s ", line (self, DICTATE_LESSON_RESUME));
  if (self->again && step->again >= 0)
    {
      g_string_append (text, line (self, step->again));
      /* the text to stop is read again after its "once more" */
      if (step->expect == EXPECT_STOP)
        g_string_append_printf (text, " %s", line (self, step->then));
    }
  else
    {
      g_string_append (text, line (self, step->line));
      if (step->then >= 0)
        g_string_append_printf (text, " %s", line (self, step->then));
      if (step->then2 >= 0)
        g_string_append_printf (text, " %s", line (self, step->then2));
    }
  self->phase = PHASE_LINE;
  say (self, text->str, step->your_turn);
}

static void
set_split (VibeLesson *self, Split which)
{
  g_clear_pointer (&self->split_summary, g_free);
  g_clear_pointer (&self->split_yes_word, g_free);
  memset (&self->split, 0, sizeof self->split);
  switch (which)
    {
    case SPLIT_PRACTICE:
      /* as a real message's card shows it (vibe-window.c face_update ()): to whom, then the text */
      self->split_summary = g_strdup_printf ("%s\n“%s”", line (self, DICTATE_LESSON_PRACTICE_NAME),
                                             line (self, DICTATE_LESSON_PRACTICE_TEXT));
      self->split_yes_word = g_strdup_printf (_("%s · Vol +"), _("Send"));
      self->split = (VibeLessonSplit) {
        self->split_summary,
        _("Send"), self->split_yes_word,
        /* TRANSLATORS: Vision help's lesson, under the practice message's Send half */
        _("Volume up"),
        _("Cancel"), _("Cancel · Vol −"),
        /* TRANSLATORS: Vision help's lesson, under the practice message's Cancel half */
        _("Volume down"),
      };
      break;
    case SPLIT_COLOURS:
      self->split = (VibeLessonSplit) {
        /* TRANSLATORS: Vision help's lesson: the question on the face, whose answer is a volume key */
        _("Can you see colours on the screen?"),
        /* TRANSLATORS: Vision help's lesson, the colours question's answer said by one tap on its half */
        _("Yes"),
        /* TRANSLATORS: Vision help's lesson, the half that answers yes, and its key */
        _("Yes · Vol +"), _("Volume up"),
        /* TRANSLATORS: Vision help's lesson, the colours question's answer said by one tap on its half */
        _("No"),
        /* TRANSLATORS: Vision help's lesson, the half that answers no, and its key */
        _("No · Vol −"), _("Volume down"),
      };
      break;
    case SPLIT_NONE:
    default:
      break;
    }
  self->hooks->split (self->data);
}

static gboolean
over_idle (gpointer data)
{
  VibeLesson *self = data;

  self->over_id = 0;
  self->hooks->over (self->data);
  return G_SOURCE_REMOVE;
}

/* its last line said (or being said): over, the keys given back at once */
static void
finish (VibeLesson *self, const char *text)
{
  g_clear_handle_id (&self->wait_id, g_source_remove);
  g_clear_handle_id (&self->resume_id, g_source_remove);
  set_split (self, SPLIT_NONE);
  if (text)
    say (self, text, FALSE);
  self->finished = TRUE;
  if (!self->over_id)
    self->over_id = g_idle_add (over_idle, self);
}

static void
step_begin (VibeLesson *self, guint step, gboolean resuming)
{
  g_message ("lesson: step %u", step);
  self->step = step;
  self->again = FALSE;
  if (STEPS[step].split != SPLIT_NONE)
    set_split (self, STEPS[step].split);
  say_step (self, resuming);
}

static void
next_step (VibeLesson *self, gboolean resuming)
{
  if (self->step + 1 < G_N_ELEMENTS (STEPS))
    step_begin (self, self->step + 1, resuming);
  else
    finish (self, line (self, DICTATE_LESSON_END));
}

/* what the step asked for was done (`done` its line), or it was passed over (NONE) */
static void
step_done (VibeLesson *self, int done)
{
  g_autofree char *closing = NULL;

  g_clear_handle_id (&self->wait_id, g_source_remove);
  self->interrupted = FALSE;
  if (STEPS[self->step].split != SPLIT_NONE
      && (self->step + 1 >= G_N_ELEMENTS (STEPS) || STEPS[self->step + 1].split != STEPS[self->step].split))
    set_split (self, SPLIT_NONE);
  /* the last step's line closes the lesson, the end's recap with it, the screen dark by then */
  if (self->step + 1 >= G_N_ELEMENTS (STEPS))
    {
      closing = done >= 0 ? g_strdup_printf ("%s %s", line (self, done), line (self, DICTATE_LESSON_END))
                          : g_strdup (line (self, DICTATE_LESSON_END));
      finish (self, closing);
      return;
    }
  if (done < 0)
    {
      next_step (self, FALSE);
      return;
    }
  self->phase = PHASE_DONE;
  say (self, line (self, done), FALSE);
}

static gboolean
on_wait (gpointer data)
{
  VibeLesson *self = data;

  self->wait_id = 0;
  if (self->phase != PHASE_WAIT || self->paused)
    return G_SOURCE_REMOVE;
  /* the step's line once more, then on without it */
  if (!self->again && STEPS[self->step].again >= 0)
    {
      g_message ("lesson: step %u: nothing yet, its line once more", self->step);
      self->again = TRUE;
      say_step (self, FALSE);
      return G_SOURCE_REMOVE;
    }
  g_message ("lesson: step %u: nothing, on to the next", self->step);
  step_done (self, NONE);
  return G_SOURCE_REMOVE;
}

static void
wait (VibeLesson *self)
{
  self->phase = PHASE_WAIT;
  g_clear_handle_id (&self->wait_id, g_source_remove);
  self->wait_id = g_timeout_add_seconds (WAIT_S, on_wait, self);
}

/* back after a pause, or a line cut by something other than the user: the step goes on where it was */
static void
resume (VibeLesson *self)
{
  g_message ("lesson: resumed at step %u", self->step);
  self->interrupted = FALSE;
  switch (self->phase)
    {
    case PHASE_DONE:
      next_step (self, TRUE);
      break;
    case PHASE_STATUS:
      step_done (self, STEPS[self->step].done);
      break;
    case PHASE_LINE:
    case PHASE_WAIT:
    default:
      say_step (self, TRUE);
      break;
    }
}

static gboolean
resume_idle (gpointer data)
{
  VibeLesson *self = data;

  self->resume_id = 0;
  if (!self->paused && self->interrupted && !self->finished)
    resume (self);
  return G_SOURCE_REMOVE;
}

/* once the window has seen what cut the line (it pauses the lesson then, in the same turn of the main loop) */
static void
resume_later (VibeLesson *self)
{
  if (!self->resume_id)
    self->resume_id = g_idle_add (resume_idle, self);
}

VibeLesson *
vibe_lesson_new (const char *language, const VibeLessonHooks *hooks, gpointer data)
{
  VibeLesson *self = g_new0 (VibeLesson, 1);

  self->language = g_strdup (language);
  self->hooks = hooks;
  self->data = data;
  return self;
}

void
vibe_lesson_free (VibeLesson *self)
{
  if (!self)
    return;
  g_clear_handle_id (&self->wait_id, g_source_remove);
  g_clear_handle_id (&self->resume_id, g_source_remove);
  g_clear_handle_id (&self->over_id, g_source_remove);
  g_free (self->split_summary);
  g_free (self->split_yes_word);
  g_free (self->language);
  g_free (self);
}

void
vibe_lesson_start (VibeLesson *self)
{
  step_begin (self, 0, FALSE);
}

gboolean
vibe_lesson_set_paused (VibeLesson *self, gboolean paused)
{
  if (!self || self->finished || paused == self->paused)
    return FALSE;
  g_message ("lesson: %s", paused ? "paused" : "goes on");
  self->paused = paused;
  /* a wait stopped: its line again on resuming (the status's fallback stays: the status is not a pause's) */
  if (paused)
    {
      if (self->phase != PHASE_STATUS)
        {
          if (self->wait_id)
            self->interrupted = TRUE;
          g_clear_handle_id (&self->wait_id, g_source_remove);
        }
    }
  else
    resume_later (self);
  return TRUE;
}

/* only the steps that ask for a key take the keys (a11y-r8 P2-4); the rest of the time they are the volume */
gboolean
vibe_lesson_wants_keys (VibeLesson *self)
{
  Expect expect;

  if (!self || self->finished || self->paused)
    return FALSE;
  expect = STEPS[self->step].expect;
  return expect == EXPECT_UP || expect == EXPECT_DOWN || expect == EXPECT_YES_NO;
}

gboolean
vibe_lesson_get_paused (VibeLesson *self)
{
  return self && self->paused;
}

const VibeLessonSplit *
vibe_lesson_get_split (VibeLesson *self)
{
  return self && self->split.summary ? &self->split : NULL;
}

VibeLessonKey
vibe_lesson_volume (VibeLesson *self, int direction)
{
  const Step *step;

  if (!vibe_lesson_wants_keys (self))
    return VIBE_LESSON_KEY_NOT_TAKEN;
  step = &STEPS[self->step];
  /* its "done" line being said: the key is not the volume, and not an answer either */
  if (self->phase != PHASE_WAIT && self->phase != PHASE_LINE)
    return VIBE_LESSON_KEY_WRONG;
  if (step->expect == EXPECT_YES_NO)
    {
      g_message ("lesson: colours seen: %s", direction > 0 ? "yes" : "no");
      self->hooks->colour_names (self->data, direction > 0);
      step_done (self, direction > 0 ? DICTATE_LESSON_COLOURS_YES : DICTATE_LESSON_COLOURS_NO);
      return VIBE_LESSON_KEY_RIGHT;
    }
  if ((step->expect == EXPECT_UP && direction > 0) || (step->expect == EXPECT_DOWN && direction < 0))
    {
      step_done (self, step->done);
      return VIBE_LESSON_KEY_RIGHT;
    }
  /* the other end of the key: what the step does ask, once more, and no sound that could pass for done */
  g_clear_handle_id (&self->wait_id, g_source_remove);
  self->again = TRUE;
  say_step (self, FALSE);
  return VIBE_LESSON_KEY_WRONG;
}

void
vibe_lesson_stopping (VibeLesson *self)
{
  if (self && self->saying)
    self->user_stop = TRUE;
}

/* the status the hold asked for never began (Vibe could not say it then): the step goes on without it */
static gboolean
on_status_late (gpointer data)
{
  VibeLesson *self = data;

  self->wait_id = 0;
  if (self->phase == PHASE_STATUS && !self->status_heard)
    step_done (self, STEPS[self->step].done);
  return G_SOURCE_REMOVE;
}

gboolean
vibe_lesson_hold (VibeLesson *self)
{
  /* outside its step, the hold is the usual status */
  if (!self || self->finished || self->paused || STEPS[self->step].expect != EXPECT_HOLD)
    return FALSE;
  if (self->phase != PHASE_WAIT && self->phase != PHASE_LINE)
    return TRUE;
  g_clear_handle_id (&self->wait_id, g_source_remove);
  self->phase = PHASE_STATUS;
  self->status_heard = FALSE;
  self->saying = FALSE;
  self->wait_id = g_timeout_add_seconds (WAIT_S, on_status_late, self);
  self->hooks->status (self->data);
  return TRUE;
}

void
vibe_lesson_status_said (VibeLesson *self)
{
  if (self && self->phase == PHASE_STATUS)
    self->status_heard = TRUE;
}

void
vibe_lesson_turn_over (VibeLesson *self)
{
  if (!self || self->finished || STEPS[self->step].expect != EXPECT_TURN)
    return;
  if (self->phase == PHASE_WAIT || self->phase == PHASE_LINE)
    step_done (self, STEPS[self->step].done);
}

void
vibe_lesson_idle (VibeLesson *self, gboolean played_out)
{
  const Step *step;
  gboolean stopped;

  if (!self || self->muting || self->finished)
    return;
  step = &STEPS[self->step];
  if (self->phase == PHASE_STATUS)
    {
      /* the status said (or cut): the step's own "done" line after it. Not the lesson's own line ending or cut while
       * the status was being made */
      if (self->status_heard)
        step_done (self, step->done);
      return;
    }
  if (!self->saying)
    return;
  self->saying = FALSE;
  stopped = self->user_stop;
  self->user_stop = FALSE;
  /* power once stopped the text: the lesson's last step, done (the phone darkens and locks with it) */
  if (step->expect == EXPECT_STOP && self->phase == PHASE_LINE && stopped)
    {
      step_done (self, step->done);
      return;
    }
  /* cut by something else (a call, a card, the user's turn): said again when the lesson goes on; a line that ended
   * while the lesson was paused, the same */
  if ((!played_out && !stopped) || self->paused)
    {
      self->interrupted = TRUE;
      resume_later (self);
      return;
    }
  switch (self->phase)
    {
    case PHASE_DONE:
      next_step (self, FALSE);
      return;
    case PHASE_LINE:
      if (step->expect == EXPECT_NOTHING)
        next_step (self, FALSE);
      /* the text read to its end, not stopped: once more, then the lesson ends without it */
      else if (step->expect == EXPECT_STOP)
        {
          self->phase = PHASE_WAIT;
          on_wait (self);
        }
      else
        wait (self);
      return;
    case PHASE_WAIT:
    case PHASE_STATUS:
    default:
      return;
    }
}

gboolean
vibe_lesson_said (VibeLesson *self, const char *said)
{
  if (!self || self->finished || !dictate_offline_lesson_skip_word (self->language, said))
    return FALSE;
  g_message ("lesson: skipped");
  finish (self, line (self, DICTATE_LESSON_SKIPPED));
  return TRUE;
}
