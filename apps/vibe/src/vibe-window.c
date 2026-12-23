/* Vibe's window: see vibe-window.h.
 *
 * It hears with Dictate's speech code (apps/dictate/src: the engine, the models and their downloads), in the language
 * Vibe's settings have (GSettings vibeos.Dictate language, which Dictate's language button shares): the user's
 * choice while its model is installed, else the first of the user's languages with one, else English.
 *
 * The page is Talk, a conversation: what the user says is a bubble on the right, the model's reply (dictate-talk.h)
 * one on the left, written as it comes and spoken sentence by sentence. The engine listens for one turn (dictate_engine_set_turns: voice activity detection
 * finds where the user has finished) and what they said goes to the model; once the reply has been spoken it
 * listens again. While it listens or a reply is written or spoken, the FAB is a stop square and stops all of it: the
 * reply ends where it is, what was heard and not yet sent is dropped, and nothing listens until the next tap.
 *
 * Or the user types, in the field under the conversation: a typed turn goes the way a heard one does (the same model,
 * tools and cards) and shows as the user's line, but its reply is only written, with no cue, and Vibe does not listen
 * after it; the next spoken turn is spoken to as before. A touch on the field stops listening or speaking first, as
 * the stop square does. The keyboard is the user's to open: nothing focuses the field, and listening (a tap, the
 * power key held) closes it.
 *
 * A call that rings is said ("Call from Anna. Answer or decline?") when the app says so (vibe-main.c,
 * dictate_calls_may_announce ()), and then Agent listens once for what to do, whether or not the window is on the
 * screen; a window made only for that (never shown) closes once the call has stopped ringing and all is quiet. */
#include "vibe-window.h"
#include "dictate-vision.h"
#include "dictate-calls.h"
#include "dictate-cues.h"
#include "dictate-download-dialog.h"
#include "dictate-enroll.h"
#include "dictate-engine.h"
#include "dictate-env.h"
#include "dictate-handsfree.h"
#include "dictate-history.h"
#include "dictate-memory.h"
#include "dictate-models.h"
#include "dictate-onboarding.h"
#include "dictate-output.h"
#include "dictate-owner.h"
#include "dictate-settings.h"
#include "dictate-projects-page.h"
#include "dictate-stage.h"
#include "dictate-talk.h"
#include "dictate-text.h"
#include "dictate-codes.h"
#include "dictate-lock.h"
#include "vibe-band.h"
#include "vibe-face.h"
#include "vibe-lesson.h"
#include "vibe-watchdog.h"
#include "dictate-offline.h"
#include "dictate-tools.h"
#include "dictate-voicematch.h"

#include <errno.h>
#include <string.h>
#include <glib/gi18n.h>
#include <json-glib/json-glib.h>
#include <vibeos.h>
#include <spongy-gtk.h>

#define COLUMN_MAX      640     /* on a wider window the conversation keeps to a column this wide, in the middle */

typedef struct {
  GtkWidget *window;
  GtkWidget *pages, *marker;    /* the conversation and the pages over it (Agent's Settings); Back's marker */
  DictateEnv *env;              /* what is there to use: audio, microphone, network */
  char *notice_shown;           /* the notice as last shown, for the log */
  VibeosSnackbar *snackbar;
  GSettings *settings;
  /* a new language from Settings while the window is open (vibeos.Locale.Changed): the session's languages as it set
   * them, which this process's environment keeps the old ones of until it starts again; NULL until then */
  GDBusConnection *locale_bus;
  guint locale_sub;
  char **session_languages;
  DictateEngine *engine;
  DictateHandsFree *hands_free; /* the car's or the headset's hands-free profile held through a conversation */
  guint inhibit;                /* the phone kept awake and its screen on while listening */
  char *speaking;               /* the language of the turn going on, for its casing */
  gboolean close_when_idle;     /* closed while listening: it closes once the last words are in */
  gboolean restart_when_idle;   /* the language changed while listening: listening goes on in the new one */
  gboolean drop_when_idle;      /* stopped by the user while listening: what was heard is not sent */
  GtkWidget *stage;
  DictateTalk *talk;
  GString *heard;               /* the user's finished sentences so far */
  char *said;                   /* and the one being spoken */
  /* the exchange on the screen: what was said and its speech, the reply so far, what became of it */
  char *ex_said;
  GBytes *ex_audio;
  GString *ex_reply;
  char *ex_note;
  gboolean ex_refused;          /* not carried out for the voice */
  guint ex_refused_reason;      /* why: DictateTalk's "refused" reason */
  gboolean ex_record_again;     /* refused as unchecked, and a new sample would let it be checked */
  gboolean ex_model_gone;       /* refused as unchecked, and Voice match's model is not installed */
  gboolean ex_done, ex_undo;    /* something was done in it, and can be undone */
  gboolean ex_typed;            /* the user typed it: its replies are written, not spoken */
  char *ex_access;              /* it needed what this access-* switch keeps off */
  guint intro_id;               /* the introduction about to be shown */
  GtkWidget *intro;             /* and shown (weak) */
  guint unseen_id;              /* out of sight: the window closes when this fires with nothing going on */
  guint refusals;               /* commands not carried out for the voice, one after the other */
  gboolean ex_opened;           /* I5: an app was opened in this exchange, and is over Vibe now */
  gboolean ex_android;          /* an Android app was used in it, and may be over Vibe when the reply ends */
  DictateSubject ex_subject;    /* what its last tool was about (calls, messages, time): Vision help's colour */
  guint message_keys_id;        /* the volume keys given back 30 s after a new text was said */
  guint colours_pending;        /* Vision help's colours shown but not yet named (1 << DictateColourLine) */
  /* the quiet-moment queue (a11y-redesign-r7 rule 5, F5): one line per quiet moment, never fed by Vibe's own words.
   * quiet_saying: its line is being said, and no colour seen meanwhile is one to name; quiet_spent: one was said, and
   * the next colour waits for the user to do something (a turn, a key on a card) */
  gboolean quiet_saying, quiet_spent;
  guint colours_id;             /* the next quiet moment: a text held back, else a colour named */
  /* a text that came while Vibe was busy (a11y-r6 P1-2): said at the next quiet moment, within 10 minutes */
  gint64 pending_id, pending_at;
  char *pending_from, *pending_text;
  gboolean pending_busy;        /* a call or a card meant it: "While you were busy, …" */
  DictateSubject announce_subject; /* what Vibe is saying of its own accord (a text, a missed call): the band's colour
                                    * while it speaks (ui-r4 P1-1) */
  gint64 reply_keep_until;      /* a reply notified and not looked at: the window stays until then (monotonic time) */
  char **ex_suggestions;        /* K2: replies to tap under the answer */
  char *ex_person;              /* the initials of whom the answer is about, for the orb */
  gboolean ex_choices;          /* F1: rows to pick from are in the middle */
  gboolean help, help_offline;  /* G4: what can be said, on the screen (offline: the fixed commands) */
  guint countdown_s, countdown_id; /* K5: the card goes by itself after so many seconds, and its tick */
  gint64 countdown_end;         /* when, monotonic us (0: not counting yet) */
  guint reply_flags;            /* "reply-info"'s (dictate-pending.h) */
  gboolean answering;           /* its reply is under way */
  gboolean silence;             /* a turn asked for ended with nothing said */
  GtkWidget *card;              /* a proposed action on the screen, until it is settled */
  GPtrArray *history;           /* the earlier exchanges (DictateHistoryEntry), oldest first */
  GCancellable *confirming;     /* the lock screen asked for the PIN */
  gboolean stopping_reply;      /* the user stopped the reply: it does not listen again on its own */
  gulong vision_watch;          /* Vision help turned on or off (dictate-vision.h) */
  gboolean volume_keys;         /* the shell passes the volume keys to Vibe (sync_volume_keys ()) */
  /* a11y-r3 item 6, Vision help: the waiting card read back from its own fields (read_back ()), and when that ended;
   * the keys act only after it (an early press buzzes), and a card read more than 60 s ago, or carried on, is read
   * again on the first volume up */
  DictateAction *read_action;
  gboolean reading_back;
  gint64 read_at;
  guint read_back_id;           /* the read-back, due once the reply's end has been handled */
  gint64 tapped_at;             /* its button's first tap, which only read it (on_card_do ()); the card (no ref: only
                                 * compared) */
  DictateAction *tapped_action;
  gboolean speak_pending;       /* replies to stop being spoken once this one has been: Vision help just turned off */
  gboolean reply_failed;        /* the reply going on failed: its end is no "done" */
  DictateTalkState talk_state;  /* the last one seen */
  guint ringing;                /* the call being announced, while it rings */
  gboolean alarm_on;            /* the Clock's alarm or a timer rings (normal-r1 P2-1) */
  char *ringing_found;          /* what get_current_call said of it, and since when it rang (Unix ms): for "Missed
                                 * call from Anna" in Vision help (a11y-r3 item 11) */
  gint64 ringing_since;
  gint64 ringing_created;       /* the ringing call's start, as the Phone logs it (Unix ms); 0 unknown */
  gint64 message_id;            /* a11y-r3 item 10: the new text last said (bugle_db), 0 none; read on request */
  gint64 message_at;            /* when (monotonic): "read it" and volume up are about it for 2 minutes */
  int message_listen;           /* MessageTurn: listen once what was said about a text has been played */
  int message_turn_next;        /* the listen talk_listen () starts next is that one; any other clears it */
  int message_turn;             /* the listen going on is one Vibe opened after a text (arch-a11y-b5 P1-h) */
  guint message_expire_id;      /* its 2 minutes: Vibe's hidden window stays for them */
  guint missed_id;              /* the call log looked at a moment after the ringing stopped */
  gboolean announcing;          /* the announcement is being said: then Agent listens for the answer */
  gboolean answer_listening;    /* and listens for it */
  gboolean held;                /* the power key is held (vibe_window_hold): no pause ends the turn */
  gboolean calls_any;           /* a call of any state, announced by Vibe or not (vibe_window_calls_changed) */
  gboolean hold_turn;           /* the last turn was the power key's: no listening again after the reply */
  guint listen_wait_id;         /* a power-key listen waiting for the audio to start (listen_when_audio): its limit */
  GCancellable *caller;         /* the caller being looked up */
  /* F3: the call going on (or on hold, or being placed), shown when nothing else is */
  guint call_on;                /* its id; 0 for none */
  gint64 call_connected;        /* when it was answered, Unix ms; 0 not yet */
  DictateCallState call_state;
  char *call_info;              /* get_current_call's result for it */
  GCancellable *call_fetch;     /* that being asked */
  guint call_tick_id;           /* the length shown, by the second */
  GtkWidget *call_banner;       /* the call over an exchange, under the bar (weak) */
  GtkWidget *call_banner_text;  /* its "On a call · 02:41" (weak) */
  char *call_banner_key;        /* what the banner shows (name, mute, hold): built again only when that changes */
  GtkWidget *back_probe;        /* in full screen: the Back button the shell's gesture finds (nobody sees or touches it) */
  /* a11y-redesign-r7 F1: in Vision help the window is the face, not the stage; a sighted helper's double tap on its
   * corner shows the stage for 2 minutes */
  GtkWidget *views, *face;
  gboolean face_full;           /* the window put in full screen for the face (left again with it) */
  guint page_depth;             /* the pages' depth as last seen: back from Settings to the face is said (r9 P2-3) */
  gboolean going_home;          /* face_home taking the pages off: it says "Home." itself */
  guint helper_id;
  char *face_decision;          /* the split on the face, as last set: set again only when it changes */
  char *face_spoken;            /* under the face's field: what Vibe said of its own (the status, the lesson's lines) */
  char *message_who;            /* who the new text last said is from, as said: the face's split */
  /* F4: the sounds of Vision help: the listen after a read-back starts with "your turn"; the soft tick while Vibe
   * works; "offline" once an outage */
  gboolean your_turn_next, offline_cued;
  guint tick_id;
  GCancellable *status_fetch;   /* F2: the counts for the status being read */
  /* F3: the two-minute lesson, while it runs; due once Vibe is in front and quiet, after Vision help turned on */
  VibeLesson *lesson;
  gboolean lesson_pending, vision_was;
  gboolean lesson_cue;          /* "your turn" once the lesson's line is said */
  gboolean face_saying;         /* face_say () is cutting what was said: that quiet is not for the lesson */
  gboolean lesson_speaking;     /* the lesson's own line is being said: no pause for it */
  gboolean lesson_status;       /* the status the lesson asked for: its own speech too */
  guint lesson_pause_id;        /* the lesson paused 2 minutes: over */
} Window;

/* --- what the screen shows */

static void vibe_show (Window *self);

/* what is missing, said at the top: the audio not started or no microphone (the microphone looks off, and a tap on it
 * looks again), and, for a model on a server, no network */
static void
show_notices (Window *self)
{
  const char *audio = dictate_env_audio_notice (self->env);
  const char *network = NULL;
  g_autofree char *text = NULL;

  if (self->talk && !dictate_env_online (self->env) && dictate_talk_needs_network (self->talk))
    /* TRANSLATORS: a notice at the top of Vibe's window when the phone is offline and Vibe's questions go to a server:
     * only the basic commands work until the network is back */
    network = _("No internet connection");
  if (audio || network)
    text = g_strjoin ("\n", audio ? audio : network, audio && network ? network : NULL, NULL);
  if (g_strcmp0 (text, self->notice_shown))
    {
      g_message ("window: notice: %s", text ? text : "none");
      g_free (self->notice_shown);
      self->notice_shown = g_strdup (text);
    }
  dictate_stage_set_notice (DICTATE_STAGE (self->stage), text);
}

/* the microphone asked for: FALSE when it cannot be used, with the notice said as the snackbar; what may have changed
 * unseen is looked at again first */
static gboolean
audio_blocked (Window *self)
{
  const char *notice;

  dictate_env_recheck (self->env);
  notice = dictate_env_audio_notice (self->env);
  show_notices (self);
  if (!notice)
    return FALSE;
  g_message ("window: the microphone is not used: %s", notice);
  vibeos_snackbar_show (self->snackbar, notice, NULL, NULL, NULL, VIBEOS_SNACKBAR_LONG);
  return TRUE;
}

static void talk_listen (Window *self);
static void show_state (Window *self);
static void maybe_close (Window *self);

/* A listen the power key asks for while the audio has not started yet waits for it, up to LISTEN_WAIT_S, instead of
 * failing at once. Agent started for the key (a double press or a hold on a locked phone, D-Bus activation) gets the
 * key's "hold" a moment after it starts, before GStreamer is up (dictate-env.h: nothing is waited for at start), and
 * the listen was given up with "Audio unavailable" and never tried again: the key did nothing (S10e, 12-23). The
 * listen starts from on_env_changed once nothing is missing; a hold given up, or the limit reached, drops it (the
 * limit says what is missing, as a listen that cannot start does). Only for the key: a tap on the microphone is
 * answered at once, as before. */
#define LISTEN_WAIT_S 15

static gboolean
on_listen_wait_over (gpointer data)
{
  Window *self = data;

  self->listen_wait_id = 0;
  g_message ("window: the audio has not started in %d s: the power key's listen is given up", LISTEN_WAIT_S);
  /* what is missing, said as a listen that cannot start says it */
  audio_blocked (self);
  show_state (self);
  maybe_close (self);
  return G_SOURCE_REMOVE;
}

/* the power key's listen: now, or once the audio has started */
static void
listen_when_audio (Window *self)
{
  if (!dictate_env_audio_ready (self->env))
    {
      if (!self->listen_wait_id)
        {
          g_message ("window: the power key's listen waits for the audio to start");
          self->listen_wait_id = g_timeout_add_seconds (LISTEN_WAIT_S, on_listen_wait_over, self);
        }
      return;
    }
  g_clear_handle_id (&self->listen_wait_id, g_source_remove);
  talk_listen (self);
}

static void
on_env_changed (DictateEnv *env, Window *self)
{
  show_notices (self);
  if (self->listen_wait_id && dictate_env_audio_ready (env))
    {
      g_message ("window: the audio has started: the power key's listen starts");
      g_clear_handle_id (&self->listen_wait_id, g_source_remove);
      if (dictate_engine_get_state (self->engine) == DICTATE_IDLE)
        talk_listen (self);
      /* still the key's turn, as vibe_window_hold marks it after a listen started at once */
      self->hold_turn = TRUE;
      show_state (self);
    }
}

static void
show_state (Window *self)
{
  vibe_show (self);
}

static void talk_heard (Window *self, char **finished, const char *partial);

static void
on_text (DictateEngine *engine, char **finished, const char *partial, Window *self)
{
  talk_heard (self, finished, partial);
}

/* --- the language */

static void
show_language (Window *self)
{
  /* Vibe's settings say it (Vibe has no language button: its settings have the language) */
  if (g_object_get_data (G_OBJECT (self->window), "dictate-settings-page"))
    dictate_settings_page_refresh (g_object_get_data (G_OBJECT (self->window), "dictate-settings-page"));
}

/* The language is now `code`. Every path that changes it comes here, so that all three follow it at once, in the
 * running window: listening (the engine loads that language's model at its next start, Moonshine or Vosk), the
 * reply (Agent's model is told to answer in it with its next question: dictate-talk.c rebuilds its prompt when the
 * language a question comes with changes) and the voice (Agent's for that language, loaded now). */
static void
language_changed (Window *self, const char *code)
{
  DictateState state;

  if (g_strcmp0 (code, dictate_engine_get_language (self->engine)) == 0)
    {
      show_language (self);
      return;
    }
  g_message ("language: now %s", code);
  dictate_engine_set_language (self->engine, code);
  show_language (self);
  /* Agent's voice for it loads now, while nothing is said: its first reply is sooner */
  if (self->talk && dictate_talk_get_state (self->talk) == DICTATE_TALK_IDLE)
    dictate_talk_prepare (self->talk, code);
  /* listening: what was said goes in in the old language, then listening goes on in the new one */
  state = dictate_engine_get_state (self->engine);
  if (state == DICTATE_STARTING || state == DICTATE_LISTENING)
    {
      self->restart_when_idle = TRUE;
      dictate_engine_stop (self->engine);
    }
}

/* the language to listen in, as the models installed now allow: the chosen one, or the default when its model has
 * gone or none is chosen: the session's (the one Settings set last, while the window is open) */
static void
choose_language (Window *self)
{
  g_autofree char *chosen = g_settings_get_string (self->settings, "language");
  g_autoptr (DictateModel) model = *chosen ? dictate_model_find (chosen) : NULL;
  g_autofree char *code = model ? g_strdup (chosen)
                                : dictate_language_default_in ((const char *const *) self->session_languages);

  language_changed (self, code);
}

/* The language picked changed: here, or in Settings, which resets it with a new language (ns-system.c,
 * switch_language) so that the open window takes the session's at once, listening, voice and replies together */
static void
on_language_key (GSettings *settings, const char *key, Window *self)
{
  choose_language (self);
}

/* the languages gettext takes from @env (vibeos.Locale.Changed's NAME=VALUE; an empty VALUE is unset), first first:
 * LANGUAGE's, then the messages' locale (LC_ALL, else LC_MESSAGES, else LANG); NULL without a LANG, which no session
 * lacks */
static char **
session_languages_of (const char *const *env)
{
  const char *language = NULL, *all = NULL, *messages = NULL, *lang = NULL;

  for (guint i = 0; env && env[i]; i++)
    {
      const char *eq = strchr (env[i], '=');
      g_autofree char *name = eq && eq[1] ? g_strndup (env[i], eq - env[i]) : NULL;

      if (!name)
        continue;
      if (!strcmp (name, "LANGUAGE"))
        language = eq + 1;
      else if (!strcmp (name, "LC_ALL"))
        all = eq + 1;
      else if (!strcmp (name, "LC_MESSAGES"))
        messages = eq + 1;
      else if (!strcmp (name, "LANG"))
        lang = eq + 1;
    }
  if (!lang)
    return NULL;

  g_autoptr (GStrvBuilder) b = g_strv_builder_new ();
  g_auto (GStrv) listed = g_strsplit (language ? language : "", ":", -1);

  for (guint i = 0; listed[i]; i++)
    if (*listed[i])
      g_strv_builder_add (b, listed[i]);
  g_strv_builder_add (b, all ? all : messages ? messages : lang);
  return g_strv_builder_end (b);
}

/* Settings set a new language (vibeos-locale.h): the window listens and speaks in it at once, unless a language is
 * picked in Vibe itself (which Settings resets with the change). Vibe itself starts over in it once its window is
 * gone (vibe-main.c), as Dictate does when it next opens. */
static void
on_session_language (GDBusConnection *bus, const char *sender, const char *path, const char *iface,
                     const char *signal, GVariant *params, gpointer data)
{
  Window *self = data;
  g_autofree const char **env = NULL;
  char **languages;

  if (!g_variant_is_of_type (params, G_VARIANT_TYPE ("(as)")))
    return;
  g_variant_get (params, "(^a&s)", &env);
  if (!(languages = session_languages_of (env)))
    return;
  g_strfreev (self->session_languages);
  self->session_languages = languages;
  choose_language (self);
}

/* the language chosen, with its model (and Agent's voice) on the phone: already there, or downloaded just now */
static void
on_language_ready (const char *language, gpointer data)
{
  Window *self = data;

  g_settings_set_string (self->settings, "language", language);
  language_changed (self, language);
}

static void
set_inhibit (Window *self, gboolean on)
{
  GtkApplication *app = gtk_window_get_application (GTK_WINDOW (self->window));

  /* the conversation on or over, for a car's or a headset's hands-free profile (dictate-handsfree.h) */
  dictate_hands_free_set_busy (self->hands_free, on);

  if (on && !self->inhibit && app)
    self->inhibit = gtk_application_inhibit (app, GTK_WINDOW (self->window),
                                             GTK_APPLICATION_INHIBIT_IDLE | GTK_APPLICATION_INHIBIT_SUSPEND,
                                             _("Dictating"));
  else if (!on && self->inhibit)
    {
      if (app)
        gtk_application_uninhibit (app, self->inhibit);
      self->inhibit = 0;
    }
}

/* --- Vibe: the conversation on the stage (dictate-stage.h) */

static void talk_listen (Window *self);
static gboolean message_waiting (Window *self);
static void message_read (Window *self);

/* a listen Vibe opens by itself after a text (a11y-r3 item 10): only what it asked for is taken from it; the rest is
 * dropped on the phone, never the model's: the phone may be in a pocket (arch-a11y-b5 P1-h) */
typedef enum {
  MESSAGE_TURN_NONE,
  MESSAGE_TURN_ANNOUNCED,       /* "New message from Anna. Say read it": "read it", or "yes" */
  MESSAGE_TURN_CODE,            /* the code warning: "read me the code" */
  MESSAGE_TURN_READ,            /* "Anna says: …" was read out: a reply to it goes to the model */
} MessageTurn;
static void maybe_close (Window *self);
static void vibe_show (Window *self);
static gboolean asks_for_help (const char *said);
static void band_update (Window *self);
static gboolean card_waiting (Window *self);
static void message_say (Window *self, gint64 id, const char *from, const char *text, gboolean later);
static void vibe_help (Window *self, gboolean offline);

/* a proposed action's card (below): the action, and the line that says what became of it */
typedef struct {
  DictateAction *action;
  GtkWidget *state;             /* what became of it */
  GtkWidget *go;                /* its button, while it is on the stage (weak) */
  GtkWidget *entry;             /* its field to type in while it runs (a sign-in code), NULL for none */
  GtkWidget *entry_label;       /* over it */
  GtkWidget *entry_row;         /* the field and its Send, in a row of their own in the card */
  GtkWidget *send;              /* what was typed goes with it (weak) */
  GCancellable *stop;           /* a step that waits (dictate_action_can_stop ()): its Cancel stops it */
  gboolean carried;             /* U1: moved on into a newer exchange: only a tap runs it now, no "send", no countdown */
  DictateHistoryEntry *from;    /* B1-6: carried, the exchange it came with, where its fate is written (an identity:
                                 * looked for in the history before it is used) */
  GtkWidget *window;            /* (weak) its window, for a step that ends after a newer card took its place */
} Card;

static void face_sync (Window *self);
static void face_status (Window *self);
static void on_face_status (Window *self);
static void face_home (Window *self);
static void talk_quiet (Window *self, gboolean writing_too);
static void on_stage_tapped (DictateStage *stage, Window *self);
static void lesson_maybe_start (Window *self);
static void lesson_over (gpointer data);
static gboolean lesson_paused (Window *self);
static gboolean user_turn (Window *self);
static gboolean lesson_pause_over (gpointer data);
static void face_update (Window *self, VibeBandColour colour, const char *icon, const char *word, const char *line2,
                         gboolean dashed, VibeFaceMotion motion, Card *card);

static void read_back_after (Window *self, Card *card, const char *first);

static void read_back (Window *self, Card *card);

static void card_stop (Card *card);

static void countdown_stop (Window *self);
static void countdown_wait (Window *self);
static gboolean card_said (Window *self, const char *said, GBytes *audio);
static void card_hint (Window *self);
static void card_input_update (Window *self);
static void on_speak_changed (GSettings *settings, const char *key, Window *self);
static void sync_volume_keys (Window *self);
static void on_card_cancel (VibeosPressable *button, GtkWidget *widget);

/* B1-6: a carried card's fate, on the exchange it came with ("Sign in to Claude Code: Cancelled"), kept for the next
 * start; FALSE when it was not carried (its fate is the exchange's on the screen) */
static gboolean
card_note_from (Window *self, Card *card, const char *state)
{
  guint at;

  if (!card->from || !g_ptr_array_find (self->history, card->from, &at))
    return FALSE;
  g_free (card->from->note);
  card->from->note = g_strdup_printf ("%s: %s", dictate_action_get_title (card->action), state);
  dictate_history_save (self->history);
  card->from = NULL;
  return TRUE;
}

/* the card on the screen goes from it without the user's tap or Cancel (`why`, for the model and the action log): a
 * newer card in its place, a call, the conversation cleared. Nothing of it runs; a step already running goes on out
 * of sight, and says how it ended in the snackbar (on_card_done ()) */
static void
card_drop (Window *self, const char *why)
{
  Card *card;

  if (!self->card)
    return;
  card = g_object_get_data (G_OBJECT (self->card), "dictate-card");
  countdown_stop (self);
  if (dictate_action_is_waiting (card->action))
    {
      g_message ("window: a card dropped: %s", why);
      dictate_action_drop (card->action, why);
      if (!card_note_from (self, card, _("Not carried out")))
        {
          g_free (self->ex_note);
          self->ex_note = g_strdup (_("Not carried out"));
        }
    }
  else if (card->entry && dictate_action_is_running (card->action))
    {
      /* B1-4: a step that needs its field (a sign-in's code) cannot go on out of sight: it is stopped, which frees
       * devd's one sign-in at once, and the snackbar says so (a step with no field, an install, goes on) */
      g_autofree char *line = NULL;

      g_message ("window: a running card with a field stopped: %s", why);
      card_stop (card);
      card_note_from (self, card, _("Cancelled"));
      /* TRANSLATORS: a snackbar; %s is a card's title: Sign in to Claude Code */
      line = g_strdup_printf (_("Stopped: %s"), dictate_action_get_title (card->action));
      vibeos_snackbar_show (self->snackbar, line, NULL, NULL, NULL, VIBEOS_SNACKBAR_LONG);
    }
  self->card = NULL;
  card_input_update (self);
  /* the keys were the card's: back to the volume at once (tests/test-volume-keys.c) */
  sync_volume_keys (self);
}

/* A6b: while a card takes what is typed (a sign-in code), its own field is the one to type in, focused: "Type to
 * Vibe" goes, so what is typed there never reaches the model or the conversation's history */
static void
card_input_update (Window *self)
{
  Card *card = self->card ? g_object_get_data (G_OBJECT (self->card), "dictate-card") : NULL;
  gboolean input = card && card->entry_row && gtk_widget_get_visible (card->entry_row);

  dictate_stage_set_typing (DICTATE_STAGE (self->stage), !input);
  if (input && !gtk_widget_has_focus (card->entry))
    gtk_widget_grab_focus (card->entry);
}

/* the exchange on the screen goes up among the earlier ones, and the page is new. U1: a card still there is not
 * dropped by new words: it goes on with the new exchange, its buttons as they were, and only its tap runs it now (its
 * countdown stops: nothing goes by itself once the user has said something else). A step that runs goes on */
static void
vibe_archive (Window *self)
{
  DictateHistoryEntry *entry;
  g_autoptr (GtkWidget) carried = NULL;
  g_autoptr (GPtrArray) buttons = NULL;

  /* a locked phone: no card goes on to what is asked there (a card waiting is dropped, a step that runs goes on) */
  if (self->card && dictate_talk_get_locked (self->talk))
    card_drop (self, "the phone was locked when the user spoke again");
  if (self->card)
    {
      Card *card = g_object_get_data (G_OBJECT (self->card), "dictate-card");

      countdown_wait (self);
      card->carried = TRUE;
      /* Vision help: read again before the key does it (a11y-r3 §1.15); a read-back cut by the new turn is not
       * the one the keys wait for (arch-a11y-b4 P1-f) */
      self->read_at = 0;
      self->reading_back = FALSE;
      carried = g_object_ref (self->card);
      buttons = dictate_stage_steal_buttons (DICTATE_STAGE (self->stage));
      self->card = NULL;
      g_message ("window: a new exchange: the card goes on with it");
    }
  if (self->ex_said || self->ex_reply->len)
    {
      entry = g_new0 (DictateHistoryEntry, 1);
      entry->said = g_strdup (self->ex_said);
      entry->reply = g_strdup (self->ex_reply->str);
      entry->note = g_strdup (self->ex_note);
      entry->refused = self->ex_refused;
      g_ptr_array_add (self->history, entry);
      dictate_stage_add_past (DICTATE_STAGE (self->stage), entry->said, entry->reply, entry->note);
      dictate_history_save (self->history);
      /* B1-6: its fate goes on this exchange, whichever is on the screen by then */
      if (carried)
        {
          Card *card = g_object_get_data (G_OBJECT (carried), "dictate-card");

          if (!card->from)
            card->from = entry;
        }
    }
  g_clear_pointer (&self->ex_said, g_free);
  g_string_truncate (self->ex_reply, 0);
  g_clear_pointer (&self->ex_note, g_free);
  g_clear_pointer (&self->ex_audio, g_bytes_unref);
  g_clear_pointer (&self->ex_access, g_free);
  self->ex_refused = self->ex_done = self->ex_undo = self->silence = self->help = self->ex_opened = FALSE;
  self->ex_android = FALSE;
  self->ex_subject = DICTATE_SUBJECT_NONE;
  self->ex_typed = FALSE;
  g_clear_pointer (&self->ex_suggestions, g_strfreev);
  g_clear_pointer (&self->ex_person, g_free);
  self->ex_choices = FALSE;
  self->reply_flags = 0;
  dictate_stage_reset (DICTATE_STAGE (self->stage));
  if (carried)
    {
      self->card = carried;
      dictate_stage_set_middle (DICTATE_STAGE (self->stage), carried);
      dictate_stage_put_buttons (DICTATE_STAGE (self->stage), buttons);
      card_hint (self);
      card_input_update (self);
    }
}

/* the earlier exchanges, as they were when the app last closed: on the screen, and the model told of them */
static void
vibe_restore (Window *self)
{
  g_autoptr (GArray) exchanges = g_array_new (FALSE, FALSE, sizeof (DictateExchange));

  g_ptr_array_unref (self->history);
  self->history = dictate_history_load ();
  for (guint i = 0; i < self->history->len; i++)
    {
      DictateHistoryEntry *entry = self->history->pdata[i];

      dictate_stage_add_past (DICTATE_STAGE (self->stage), entry->said, entry->reply, entry->note);
      if (!entry->refused && entry->said && entry->reply)
        g_array_append_val (exchanges, ((DictateExchange) { entry->said, entry->reply, entry->note }));
    }
  if (exchanges->len)
    dictate_talk_restore (self->talk, (DictateExchange *) exchanges->data, exchanges->len);
}

/* what the user has said so far, as it reads */
static char *
talk_said (Window *self)
{
  if (self->said && *self->said)
    {
      g_autofree char *tidy = dictate_text_tidy (self->said, dictate_text_ends_sentence (self->heard->str),
                                                 self->speaking);
      return self->heard->len ? g_strconcat (self->heard->str, " ", tidy, NULL) : g_steal_pointer (&tidy);
    }
  return g_strdup (self->heard->str);
}

static void
talk_heard (Window *self, char **finished, const char *partial)
{
  g_autofree char *tidy_partial = NULL;

  for (guint i = 0; finished[i]; i++)
    {
      g_autofree char *tidy = dictate_text_tidy (finished[i], dictate_text_ends_sentence (self->heard->str),
                                                 self->speaking);
      if (self->heard->len)
        g_string_append_c (self->heard, ' ');
      g_string_append (self->heard, tidy);
    }
  g_free (self->said);
  self->said = g_strdup (partial);
  if (!self->heard->len && !(partial && *partial))
    return;
  /* words over a card: its countdown stops; they may be "send" or "cancel", so its exchange stays until they end */
  if (self->card)
    countdown_wait (self);
  /* the first words of a new turn: the exchange that was on the screen goes up */
  else if (self->ex_said || self->ex_reply->len)
    vibe_archive (self);
  if (partial && *partial)
    tidy_partial = dictate_text_tidy (partial, dictate_text_ends_sentence (self->heard->str), self->speaking);
  dictate_stage_set_who (DICTATE_STAGE (self->stage), self->held ? _("Listening while you hold") : _("Listening"),
                         FALSE);
  dictate_stage_set_heard (DICTATE_STAGE (self->stage), self->heard->str, tidy_partial);
}

/* the user stopped the listening: what was heard is not sent */
static void
talk_drop (Window *self)
{
  g_string_truncate (self->heard, 0);
  g_clear_pointer (&self->said, g_free);
  if (!self->ex_said && !self->ex_reply->len)
    dictate_stage_reset (DICTATE_STAGE (self->stage));
}

/* `text` to the model, with the turn's speech for the voice match when there is one */
static void
vibe_ask (Window *self, const char *text, GBytes *audio, DictateAskFlags flags)
{
  const char *language = dictate_engine_get_language (self->engine);

  self->answering = TRUE;
  self->reply_failed = FALSE;
  dictate_orb_set_look (dictate_stage_get_orb (DICTATE_STAGE (self->stage)), DICTATE_ORB_WORKING, NULL);
  /* TRANSLATORS: the hint under Vibe's orb while the model works on an answer, until a tool says what it does
   * (normal-r1 P2-6) */
  dictate_stage_set_hint (DICTATE_STAGE (self->stage), _("Working…"));
  /* (a typed turn is a quiet one) */
  if (!(flags & DICTATE_ASK_WRITTEN))
    dictate_cue_play (self->settings, DICTATE_CUE_WORKING);
  dictate_talk_ask_full (self->talk, language, text, audio, flags);
}

/* the exchange on the screen asked again, as it was said: Try again, or the PIN given for it */
static void
vibe_ask_again (Window *self, DictateAskFlags flags)
{
  g_autofree char *said = g_strdup (self->ex_said);
  g_autoptr (GBytes) audio = self->ex_audio ? g_bytes_ref (self->ex_audio) : NULL;

  if (!said)
    return;
  g_string_truncate (self->ex_reply, 0);
  g_clear_pointer (&self->ex_note, g_free);
  g_clear_pointer (&self->ex_access, g_free);
  self->ex_refused = self->ex_done = self->ex_undo = self->help = self->ex_opened = FALSE;
  self->ex_android = FALSE;
  self->ex_subject = DICTATE_SUBJECT_NONE;
  g_clear_pointer (&self->ex_suggestions, g_strfreev);
  g_clear_pointer (&self->ex_person, g_free);
  self->ex_choices = FALSE;
  self->reply_flags = 0;
  dictate_stage_set_middle (DICTATE_STAGE (self->stage), NULL);
  dictate_stage_set_who (DICTATE_STAGE (self->stage), NULL, FALSE);
  dictate_stage_set_text (DICTATE_STAGE (self->stage), NULL, NULL);
  dictate_stage_set_written (DICTATE_STAGE (self->stage), NULL);
  dictate_stage_clear_buttons (DICTATE_STAGE (self->stage));
  vibe_ask (self, said, audio, flags | (self->ex_typed ? DICTATE_ASK_WRITTEN : 0));
  show_state (self);
}

/* listening has ended: what was said goes to the model; with nothing said after a tap, Vibe says it heard nothing */
/* `said` asked as a new exchange: the one on the screen goes up among the earlier ones */
static void
vibe_send (Window *self, const char *said, GBytes *audio, DictateAskFlags flags)
{
  if (self->ex_said || self->ex_reply->len)
    vibe_archive (self);
  self->quiet_spent = FALSE;
  g_clear_pointer (&self->face_spoken, g_free);
  self->ex_said = g_strdup (said);
  self->ex_audio = audio ? g_bytes_ref (audio) : NULL;
  self->ex_typed = (flags & DICTATE_ASK_WRITTEN) != 0;
  dictate_stage_set_said (DICTATE_STAGE (self->stage), said);
  dictate_stage_set_who (DICTATE_STAGE (self->stage), NULL, FALSE);
  dictate_stage_set_text (DICTATE_STAGE (self->stage), NULL, NULL);
  if (asks_for_help (said))
    {
      vibe_help (self, FALSE);
      return;
    }
  vibe_ask (self, said, audio, flags);
}

static void
talk_send (Window *self)
{
  g_autofree char *said = talk_said (self);
  g_autoptr (GBytes) audio = dictate_engine_take_turn_audio (self->engine);

  g_string_truncate (self->heard, 0);
  g_clear_pointer (&self->said, g_free);
  /* a card waits: nothing said leaves it as it is; "send" and "cancel" are its */
  if (self->card && (!*g_strstrip (said) || card_said (self, said, audio)))
    {
      vibe_show (self);
      return;
    }
  /* a11y-r3 item 10: "read it" after a new text was said (a card's own words first); "yes" only right after it */
  {
    MessageTurn turn = self->message_turn;
    const char *language = dictate_engine_get_language (self->engine);

    self->message_turn = MESSAGE_TURN_NONE;
    if (message_waiting (self)
        && dictate_offline_message_read_word (language, said, turn == MESSAGE_TURN_ANNOUNCED))
      {
        message_read (self);
        vibe_show (self);
        return;
      }
    /* the listens Vibe opened itself after a text take nothing else, but "read me the code" after its warning and a
     * reply after the text was read (arch-a11y-b5 P1-h) */
    if ((turn == MESSAGE_TURN_ANNOUNCED || (turn == MESSAGE_TURN_CODE && !dictate_offline_code_asked (language, said)))
        && *g_strstrip (said))
      {
        g_message ("window: heard after a text was announced, not asked for: dropped");
        /* heard and not taken: the failed sound says so, not silence (arch-a11y-b6 P2-d) */
        dictate_cue_play (self->settings, DICTATE_CUE_FAILED);
        vibe_show (self);
        return;
      }
  }
  /* a11y-redesign-r7 F2, F6: in Vision help "what's happening" and "go home" are the phone's own, as holding the face
   * is; out of it they are the model's */
  if (self->lesson && *said && vibe_lesson_said (self->lesson, said))
    return;
  if (dictate_vision_help () && *said)
    switch (dictate_offline_speech_command (dictate_engine_get_language (self->engine), said))
      {
      case DICTATE_SPEECH_LESSON:
        g_message ("window: \"lesson\" said");
        self->lesson_pending = TRUE;
        lesson_maybe_start (self);
        return;
      case DICTATE_SPEECH_STATUS:
        g_message ("window: \"what's happening\" said: the status");
        on_face_status (self);
        return;
      case DICTATE_SPEECH_HOME:
        g_message ("window: \"go home\" said");
        face_home (self);
        return;
      default:
        break;
      }
  if (!*g_strstrip (said))
    {
      /* listening on after a reply, the reply stays; a turn of its own asked for, it heard nothing */
      self->silence = !self->ex_said && !self->ex_reply->len && !self->hold_turn;
      if (!self->ex_said && !self->ex_reply->len)
        dictate_stage_reset (DICTATE_STAGE (self->stage));
      return;
    }
  vibe_send (self, said, audio, DICTATE_ASK_NONE);
}

/* listening for a turn, whose end is found in what is said: a tap's, or the power key's, which no pause ends while
 * the key is held (vibe_window_hold) */
static void
talk_listen (Window *self)
{
  g_autofree char *reason = NULL;

  self->message_turn = self->message_turn_next;
  self->message_turn_next = MESSAGE_TURN_NONE;
  if (audio_blocked (self))
    {
      show_state (self);
      return;
    }
  choose_language (self);
  if (!dictate_engine_available (self->engine, &reason) ||
      !dictate_talk_available (self->talk, dictate_engine_get_language (self->engine), &reason))
    {
      vibeos_snackbar_show (self->snackbar, reason, NULL, NULL, NULL, VIBEOS_SNACKBAR_LONG);
      show_state (self);
      return;
    }
  g_string_truncate (self->heard, 0);
  g_clear_pointer (&self->said, g_free);
  /* listening: the keyboard goes */
  dictate_stage_release_field (DICTATE_STAGE (self->stage));
  g_free (self->speaking);
  self->speaking = g_strdup (dictate_engine_get_language (self->engine));
  self->silence = FALSE;
  /* a turn of its own, from the start: the screen is the listening one at once */
  if (!self->ex_said && !self->ex_reply->len)
    {
      dictate_stage_reset (DICTATE_STAGE (self->stage));
      dictate_stage_set_who (DICTATE_STAGE (self->stage), _("Listening"), FALSE);
    }
  /* the cue plays while the microphone opens: it is over before the first words are heard. After a read-back it is
   * "your turn" (a11y-redesign-r7 §8.1): the keys and the words both answer it */
  dictate_cue_play (self->settings, self->your_turn_next ? DICTATE_CUE_YOUR_TURN : DICTATE_CUE_LISTENING);
  self->your_turn_next = FALSE;
  self->hold_turn = FALSE;
  dictate_engine_set_turns (self->engine, TRUE);
  dictate_engine_set_held (self->engine, self->held);
  dictate_engine_start (self->engine);
}

static void
on_talk_reply (DictateTalk *talk, const char *text, Window *self)
{
  if (!self->answering && !self->announcing)
    return;
  g_string_assign (self->ex_reply, text);
  /* a reply in this voice: the earlier refusals are over */
  if (!self->ex_refused)
    self->refusals = 0;
  dictate_stage_set_who (DICTATE_STAGE (self->stage),
                         !dictate_talk_get_speak (self->talk) || self->ex_typed ? _("Vibe writes")
                         : self->reply_flags & DICTATE_REPLY_PRIVATE_SPEAKER ? _("Vibe says · on the speaker")
                         : _("Vibe says"), FALSE);
  dictate_stage_set_reply (DICTATE_STAGE (self->stage), text);
  if (*text)
    dictate_stage_set_hint (DICTATE_STAGE (self->stage), NULL);
}

/* a tool runs: what it does ("Checking your calendar…") at the bottom, until the reply writes */
static void
on_talk_status (DictateTalk *talk, const char *text, Window *self)
{
  if (self->answering && !self->ex_reply->len)
    dictate_stage_set_hint (DICTATE_STAGE (self->stage), text);
}

/* ---- a proposed action: a card with exactly what will happen, and its button; nothing runs without the tap ---- */

static void
card_free (gpointer data)
{
  Card *card = data;
  g_clear_weak_pointer (&card->go);
  g_clear_weak_pointer (&card->send);
  g_clear_weak_pointer (&card->window);
  dictate_action_watch (card->action, NULL, NULL);
  dictate_action_unref (card->action);
  g_clear_object (&card->stop);
  g_free (card);
}

/* a step that waits is stopped (it ends as cancelled, leaving nothing of it running) */
static void
card_stop (Card *card)
{
  if (card->stop)
    g_cancellable_cancel (card->stop);
}

static void
countdown_stop (Window *self)
{
  g_clear_handle_id (&self->countdown_id, g_source_remove);
  self->countdown_s = 0;
  self->countdown_end = 0;
  dictate_stage_set_progress (DICTATE_STAGE (self->stage), -1);
}

/* "three": the seconds left, as the countdown says them */
static char *
countdown_words (guint left)
{
  static const char *const WORDS[] = {
    /* TRANSLATORS: the seconds left of a countdown, in "Sending in %s…" */
    N_("one"), N_("two"), N_("three"), N_("four"), N_("five"),
    N_("six"), N_("seven"), N_("eight"), N_("nine"), N_("ten"),
  };

  return left >= 1 && left <= G_N_ELEMENTS (WORDS) ? g_strdup (_(WORDS[left - 1])) : g_strdup_printf ("%u", left);
}

static void card_go (Window *self);

static gboolean
countdown_tick (gpointer data)
{
  Window *self = data;
  Card *card = self->card ? g_object_get_data (G_OBJECT (self->card), "dictate-card") : NULL;
  gint64 now = g_get_monotonic_time (), total = (gint64) self->countdown_s * G_USEC_PER_SEC;
  gint64 left = self->countdown_end - now;
  g_autofree char *words = NULL, *who = NULL;
  const char *go;

  /* the window gone from the foreground in the countdown, or the phone locked meanwhile (arch-a11y-b2): nothing goes
   * by itself unseen; the card waits */
  /* nor while a call rings or goes on: the user is busy with the phone, a heads-up keeps Vibe in front (normal-r1
   * P1-1) */
  if (card && (!gtk_widget_get_mapped (self->window) || !gtk_window_is_active (GTK_WINDOW (self->window))
               || dictate_talk_get_locked (self->talk) || self->ringing || self->calls_any || self->alarm_on))
    {
      self->countdown_id = 0;
      countdown_wait (self);
      return G_SOURCE_REMOVE;
    }
  if (!card || left <= 0)
    {
      self->countdown_id = 0;
      if (card)
        card_go (self);
      return G_SOURCE_REMOVE;
    }
  words = countdown_words ((guint) ((left + G_USEC_PER_SEC - 1) / G_USEC_PER_SEC));
  go = dictate_action_get_button (card->action);
  /* the action's own verb where it has one: "Sending in three…", "Calling in three…" (`go` is the button's label, so
   * it is compared with the same string in the same context) */
  if (!g_strcmp0 (go, _("Send")))
    /* TRANSLATORS: over a message that is sent by itself when the countdown ends; %s is "three" */
    who = g_strdup_printf (_("Sending in %s…"), words);
  else if (!g_strcmp0 (go, C_("button: place a call", "Call")))
    /* TRANSLATORS: over a call that is placed by itself when the countdown ends; %s is "three" */
    who = g_strdup_printf (_("Calling in %s…"), words);
  else
    /* TRANSLATORS: over an action that goes ahead by itself when the countdown ends; %s is "three" */
    who = g_strdup_printf (_("Going ahead in %s…"), words);
  dictate_stage_set_who (DICTATE_STAGE (self->stage), who, FALSE);
  dictate_stage_set_progress (DICTATE_STAGE (self->stage), 1.0 - (double) left / (double) total);
  return G_SOURCE_CONTINUE;
}

/* the line under a card: what ends the countdown, or what it waits for; while Vibe listens, what may be said */
static void
card_hint (Window *self)
{
  Card *card = self->card ? g_object_get_data (G_OBJECT (self->card), "dictate-card") : NULL;
  DictateState state = dictate_engine_get_state (self->engine);
  gboolean listening = state == DICTATE_STARTING || state == DICTATE_LISTENING;
  g_autofree char *hint = NULL;

  if (!card)
    return;
  if (self->countdown_s)
    dictate_stage_set_hint (DICTATE_STAGE (self->stage), listening ? _("Say “cancel” to stop")
                                                                   : _("Tap Cancel to stop it"));
  else if (listening && (dictate_action_get_tap_only (card->action) || card->carried))
    {
      /* TRANSLATORS: under a proposed action only its button runs (building, running or installing an app), while
       * Vibe listens; %s is the button's label */
      hint = g_strdup_printf (_("Tap “%s” to go ahead, or say “cancel”"), dictate_action_get_button (card->action));
      dictate_stage_set_hint (DICTATE_STAGE (self->stage), hint);
    }
  else if (listening)
    dictate_stage_set_hint (DICTATE_STAGE (self->stage), _("Say “send” or “cancel”"));
  else
    {
      /* TRANSLATORS: under a proposed action; %s is its button's label ("Send") */
      hint = g_strdup_printf (_("Nothing happens until you tap “%s”"), dictate_action_get_button (card->action));
      dictate_stage_set_hint (DICTATE_STAGE (self->stage), hint);
    }
}

/* the countdown stopped before its end (speech, a touch, the window leaving the foreground): the card waits, its
 * button the action's own again */
static void
countdown_wait (Window *self)
{
  Card *card = self->card ? g_object_get_data (G_OBJECT (self->card), "dictate-card") : NULL;

  if (!card || !self->countdown_s)
    return;
  g_message ("window: the countdown stopped: the card waits");
  countdown_stop (self);
  dictate_stage_set_who (DICTATE_STAGE (self->stage), _("Vibe says"), FALSE);
  /* (a button with its key, in Vision help, has no countdown and so no label to set back) */
  if (card->go && GTK_IS_LABEL (vibeos_pressable_get_child (VIBEOS_PRESSABLE (card->go))))
    {
      gtk_label_set_label (GTK_LABEL (vibeos_pressable_get_child (VIBEOS_PRESSABLE (card->go))),
                           dictate_action_get_button (card->action));
      gtk_accessible_update_property (GTK_ACCESSIBLE (card->go), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                      dictate_action_get_button (card->action), -1);
    }
  card_hint (self);
}

/* the read-back spoken (or none to hear): the seconds start, with the window in the foreground */
static void
countdown_start (Window *self)
{
  if (!self->card || !self->countdown_s || self->countdown_end)
    return;
  /* the read-back failed, or the window is not in front: what would go was not heard or seen, so it waits */
  /* a call ringing or going on: the same (normal-r1 P1-1). And a card only written (typed, or Speak the replies off):
   * nobody heard it, and 3 s is too short to find and read its recipient with low vision or large text, so it
   * waits for Send (normal-r1 P1-4) */
  if (self->reply_failed || !gtk_widget_get_mapped (self->window)
      || !gtk_window_is_active (GTK_WINDOW (self->window)) || self->ringing || self->calls_any || self->alarm_on
      || self->ex_typed || !dictate_talk_get_speak (self->talk))
    {
      countdown_wait (self);
      return;
    }
  self->countdown_end = g_get_monotonic_time () + (gint64) self->countdown_s * G_USEC_PER_SEC;
  countdown_tick (self);
  if (self->countdown_end)
    self->countdown_id = g_timeout_add (100, countdown_tick, self);
}

/* the card's outcome: on it, in the exchange's history, and the orb's ✓ when it was done */
static void
card_settle (Window *self, GtkWidget *widget, const char *state, gboolean done)
{
  Card *card = g_object_get_data (G_OBJECT (widget), "dictate-card");

  gtk_label_set_text (GTK_LABEL (card->state), state);
  gtk_widget_set_visible (card->state, TRUE);
  /* B1-6: carried, its fate is the exchange's it came with, not the one on the screen */
  if (!card_note_from (self, card, state) && self->card == widget)
    {
      g_free (self->ex_note);
      self->ex_note = g_strdup (state);
    }
  if (self->card != widget)
    return;
  countdown_stop (self);
  self->card = NULL;
  self->ex_done = done;
  dictate_stage_clear_buttons (DICTATE_STAGE (self->stage));
  card_input_update (self);
  vibe_show (self);
}

/* a card that carries the conversation on (a step of making an app) has run, with no card after it: its exchange
 * goes up with its outcome on it, and Vibe says what came of it and proposes what comes next, unasked
 * (dictate_talk_carry_on ()). Not while the user speaks: what came of it is told with their words then */
static void
vibe_carry_on (Window *self, DictateAction *action)
{
  gboolean typed;

  if (dictate_engine_get_state (self->engine) != DICTATE_IDLE || self->heard->len)
    {
      g_message ("window: a card has run while the user speaks: it is told with their words");
      return;
    }
  typed = self->ex_typed;
  vibe_archive (self);
  /* in a typed exchange, written on */
  self->ex_typed = typed;
  self->answering = TRUE;
  self->reply_failed = FALSE;
  dictate_orb_set_look (dictate_stage_get_orb (DICTATE_STAGE (self->stage)), DICTATE_ORB_WORKING, NULL);
  if (!typed)
    dictate_cue_play (self->settings, DICTATE_CUE_WORKING);
  dictate_talk_carry_on (self->talk, dictate_engine_get_language (self->engine), action,
                         typed ? DICTATE_ASK_WRITTEN : DICTATE_ASK_NONE);
  show_state (self);
}

static void
on_card_done (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GtkWidget) widget = data;
  Card *card = g_object_get_data (G_OBJECT (widget), "dictate-card");
  GtkRoot *root = gtk_widget_get_root (widget);
  /* (one a newer card took the place of is on no window now: its own, then) */
  GObject *window = root ? G_OBJECT (root) : card->window ? G_OBJECT (card->window) : NULL;
  Window *self = window ? g_object_get_data (window, "dictate-window") : NULL;
  g_autoptr (GError) error = NULL;
  g_autofree char *done = dictate_action_run_finish (card->action, result, &error);
  /* a step's next card (the sign-in page after the sign-in started; the agent's install when asking it found it not
   * installed), shown while this one was still the one there, and not after the user cancelled it */
  g_autoptr (DictateAction) next = !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED)
                                     ? dictate_action_take_next (card->action) : NULL;
  gboolean current = self && self->card == widget;

  /* its field is for nothing now */
  if (card->entry)
    {
      gtk_editable_set_text (GTK_EDITABLE (card->entry), "");
      gtk_widget_set_visible (card->entry_row, FALSE);
      gtk_widget_set_visible (card->entry_label, FALSE);
    }
  if (card->send)
    gtk_widget_set_sensitive (card->send, FALSE);
  if (!self)
    return;
  card_settle (self, widget, done ? done : g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED) ? _("Cancelled")
                                                                                                   : error->message,
               done != NULL);
  /* Vision help turned off by its card: said once more, though Vibe's speech now follows the user's own setting
   * (a11y-r5 #9): how to get it back. The speaker goes back to that setting once it is said (speak_pending) */
  if (current && done && !g_strcmp0 (dictate_action_get_tool (card->action), "set_vision_help")
      && !dictate_vision_help ())
    {
      const char *language = dictate_engine_get_language (self->engine);

      /* (a speak_pending set as the key changed would otherwise lose this line: arch-a11y-b6 P2-b) */
      self->speak_pending = FALSE;
      dictate_talk_set_speak (self->talk, TRUE);
      if (dictate_talk_announce (self->talk, language,
                                 dictate_offline_vision_line (language, dictate_vision_way_back ())))
        self->speak_pending = TRUE;
      else
        on_speak_changed (self->settings, "talk-speak", self);
    }
  /* Vision help (a11y-r4): what became of it is said, not only shown; a call says nothing (its screen and ringing
   * tone take over) */
  else if (current && dictate_vision_help () && !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED)
           && (!done || !dictate_action_get_outward (card->action) || !g_str_has_suffix (done, "…")))
    {
      const char *tool = dictate_action_get_tool (card->action);
      /* a failure in words, never the system's error text (a11y-r5 #10): that stays on the screen and in the log */
      const char *said = done ? done
                         : !g_strcmp0 (tool, "propose_message") ? _("The message wasn't sent.")
                         : !g_strcmp0 (tool, "propose_call") || !g_strcmp0 (tool, "call_emergency")
                           ? _("The call didn't start.")
                         : _("That didn't work.");

      dictate_talk_announce (self->talk, dictate_engine_get_language (self->engine), said);
    }
  /* a step that ran on after a newer card took its place: how it ended, where it can be seen */
  if (!current && !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    vibeos_snackbar_show (self->snackbar, done ? done : error->message, NULL, NULL, NULL, VIBEOS_SNACKBAR_LONG);
  if (current && next)
    dictate_talk_propose_next (self->talk, next);
  /* the last of the steps for now (made, built, signed in, or failed): Vibe goes on by itself */
  else if (current && dictate_action_get_carries_on (card->action))
    vibe_carry_on (self, card->action);
}

/* the card's buttons go insensitive while it runs, but for the Cancel of a step that waits; its line says what goes
 * on */
static void
card_running (Window *self, GtkWidget *widget)
{
  Card *card = g_object_get_data (G_OBJECT (widget), "dictate-card");
  const char *running = dictate_action_get_running (card->action);

  if (self && self->card == widget)
    countdown_stop (self);
  if (card->go)
    gtk_widget_set_sensitive (card->stop ? card->go : gtk_widget_get_parent (card->go), FALSE);
  /* a card that takes what is typed while it runs (a sign-in code): its field, and the button to send it, in place of
   * the one tapped */
  if (card->entry)
    {
      gtk_widget_set_visible (card->entry_label, TRUE);
      gtk_widget_set_visible (card->entry_row, TRUE);
      if (card->go)
        gtk_widget_set_visible (card->go, FALSE);
    }
  if (running)
    {
      gtk_label_set_text (GTK_LABEL (card->state), running);
      gtk_widget_set_visible (card->state, TRUE);
    }
  if (self && self->card == widget)
    card_input_update (self);
}

/* a step's line changed as it runs (the sign-in's page opened: "Waiting for you to sign in…") */
static void
on_card_progress (DictateAction *action, gpointer data)
{
  Card *card = g_object_get_data (G_OBJECT (data), "dictate-card");
  const char *running = dictate_action_get_running (action);

  gtk_label_set_text (GTK_LABEL (card->state), running ? running : "");
  gtk_widget_set_visible (card->state, running && *running);
}

/* its button: Send, or "Send now" in the countdown */
static void
on_card_do (VibeosPressable *button, GtkWidget *widget)
{
  Card *card = g_object_get_data (G_OBJECT (widget), "dictate-card");
  GtkRoot *root = gtk_widget_get_root (widget);
  Window *self = root ? g_object_get_data (G_OBJECT (root), "dictate-window") : NULL;

  /* Vision help (a11y-r3 §1.16): a tap on the button reads the card, a second within half a second does it; a hand
   * finding its way over the screen sends nothing */
  if (button && self && dictate_vision_help () && dictate_action_is_waiting (card->action))
    {
      gint64 now = g_get_monotonic_time ();

      if (!self->tapped_at || self->tapped_action != card->action || now - self->tapped_at > G_USEC_PER_SEC / 2)
        {
          g_message ("window: the card's button tapped once (Vision help): read");
          self->tapped_at = now;
          self->tapped_action = card->action;
          if (!self->reading_back)
            read_back (self, card);
          return;
        }
      g_message ("window: the card's button tapped twice (Vision help): done");
      self->tapped_at = 0;
      self->stopping_reply = TRUE;
      dictate_talk_stop (self->talk);
      self->stopping_reply = FALSE;
      self->reading_back = FALSE;
      /* the lock rule, as for volume up (a11y-r5 note) */
      if (dictate_talk_get_locked (self->talk) && !dictate_action_locked_ok (card->action))
        {
          const char *line = _("Unlock your phone and ask again.");

          card_drop (self, "the phone is locked");
          dictate_stage_set_reply (DICTATE_STAGE (self->stage), line);
          dictate_talk_announce (self->talk, dictate_engine_get_language (self->engine), line);
          return;
        }
    }
  g_message ("window: the card's button tapped");
  card_running (root ? g_object_get_data (G_OBJECT (root), "dictate-window") : NULL, widget);
  dictate_action_run (card->action, card->stop, on_card_done, g_object_ref (widget));
  /* it runs, and waits for nothing more: the keys are the volume's again while it does (an install takes minutes),
   * not swallowed by a card that no longer takes them (tests/test-volume-keys.c) */
  if (self)
    sync_volume_keys (self);
}

/* what was typed in the field, while the card runs: to the step, and nowhere else; the field is emptied, and the
 * card's line says why when the step does not take it */
static void
on_card_send (VibeosPressable *button, GtkWidget *widget)
{
  Card *card = g_object_get_data (G_OBJECT (widget), "dictate-card");
  g_autofree char *typed = g_strdup (gtk_editable_get_text (GTK_EDITABLE (card->entry)));
  g_autoptr (GError) error = NULL;
  const char *running = dictate_action_get_running (card->action);

  g_strstrip (typed);
  if (!*typed || !dictate_action_is_running (card->action))
    {
      memset (typed, 0, strlen (typed));
      return;
    }
  dictate_action_send_input (card->action, typed, &error);
  memset (typed, 0, strlen (typed));
  gtk_editable_set_text (GTK_EDITABLE (card->entry), "");
  gtk_label_set_text (GTK_LABEL (card->state), error ? error->message : running ? running : "");
}

/* its button is for something only once something is typed in the field */
static void
on_card_typed (GtkEditable *entry, GtkWidget *widget)
{
  Card *card = g_object_get_data (G_OBJECT (widget), "dictate-card");
  g_autofree char *typed = g_strdup (gtk_editable_get_text (entry));

  if (card->send)
    gtk_widget_set_sensitive (card->send, *g_strstrip (typed) != '\0' && dictate_action_is_running (card->action));
  memset (typed, 0, strlen (typed));
}

/* Enter in the field: its button */
static void
on_card_entered (GtkEntry *entry, GtkWidget *widget)
{
  Card *card = g_object_get_data (G_OBJECT (widget), "dictate-card");

  if (card->send && gtk_widget_get_sensitive (card->send))
    on_card_send (NULL, widget);
}

/* the countdown ran out */
static void
card_go (Window *self)
{
  Card *card = g_object_get_data (G_OBJECT (self->card), "dictate-card");
  GtkWidget *widget = self->card;

  g_message ("window: the countdown ran out: the action goes ahead");
  card_running (self, widget);
  dictate_action_run_by (card->action, DICTATE_ACTION_BY_COUNTDOWN, NULL, on_card_done, g_object_ref (widget));
  sync_volume_keys (self);
}

/* "send" said to it: run once the voice has passed its check (dictate_talk_confirm_async) */
static void
on_card_confirmed (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GtkWidget) widget = data;
  Card *card = g_object_get_data (G_OBJECT (widget), "dictate-card");
  GtkRoot *root = gtk_widget_get_root (widget);
  Window *self = root ? g_object_get_data (G_OBJECT (root), "dictate-window") : NULL;
  g_autoptr (GError) error = NULL;
  g_autofree char *done = NULL;

  if (!self)
    return;
  done = dictate_talk_confirm_finish (self->talk, result, &error);
  /* not the owner's voice ("refused" said why): the card is still there, and waits for the tap */
  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED) && self->card == widget)
    {
      if (card->go)
        gtk_widget_set_sensitive (gtk_widget_get_parent (card->go), TRUE);
      card_hint (self);
      return;
    }
  card_settle (self, widget, done ? done : error->message, done != NULL);
}

/* --- the volume keys in Vision help (a11y-r3 item 4): while a card waits, up does it and down cancels it, as its
 * buttons do; the shell passes them on while Vibe is in front (extension/service.js TakeVolumeKeys), and otherwise
 * they change the volume */

/* a11y-r3 item 10: a text said a moment ago, its words not yet asked for */
static gboolean
message_waiting (Window *self)
{
  return self->message_id && g_get_monotonic_time () - self->message_at < 2 * 60 * G_USEC_PER_SEC;
}


/* a card on the screen that waits for the user's yes or no */
static gboolean
card_waiting (Window *self)
{
  Card *card = self->card ? g_object_get_data (G_OBJECT (self->card), "dictate-card") : NULL;

  return card && dictate_action_is_waiting (card->action);
}

/* the volume keys read it for 30 s only, "read it" said for 2 minutes: someone changing the volume a minute later
 * gets no message read out (a11y-r5 P2) */
#define MESSAGE_KEYS_S 30

static gboolean
message_keys (Window *self)
{
  return self->message_id && g_get_monotonic_time () - self->message_at < MESSAGE_KEYS_S * G_USEC_PER_SEC;
}

static gboolean
message_keys_over (gpointer data)
{
  Window *self = data;

  self->message_keys_id = 0;
  sync_volume_keys (self);
  band_update (self);
  return G_SOURCE_REMOVE;
}

/* who a text is from, as it is said: the name, a company's ("DHL"), or a number's last four digits */
static char *
message_who (const char *language, const char *from)
{
  GString *digits = g_string_new (NULL);
  g_autofree char *tail = NULL;
  gsize n;

  for (const char *p = from ? from : ""; *p; p = g_utf8_next_char (p))
    if (g_unichar_isalpha (g_utf8_get_char (p)))
      {
        g_string_free (digits, TRUE);
        return g_strdup (from);
      }
    else if (g_ascii_isdigit (*p))
      g_string_append_c (digits, *p);
  n = digits->len;
  tail = g_strdup (digits->str + (n > 4 ? n - 4 : 0));
  g_string_truncate (digits, 0);
  for (const char *p = tail; *p; p++)
    g_string_append_printf (digits, p == tail ? "%c" : " %c", *p);
  {
    char *who = g_strdup_printf (dictate_offline_message_line (language, DICTATE_MESSAGE_NUMBER), digits->str);

    g_string_free (digits, TRUE);
    return who;
  }
}

static void sync_volume_keys (Window *self);

/* "read it", or volume up: the text said last, read out; only on an unlocked phone */
static void
message_read (Window *self)
{
  const char *language = dictate_engine_get_language (self->engine);
  g_autofree char *from = NULL;
  g_autofree char *text = NULL;
  g_autofree char *line = NULL;

  if (!g_settings_get_boolean (self->settings, "access-messages"))
    line = g_strdup (dictate_offline_code_line (language, DICTATE_CODE_NO_ACCESS));
  else if (dictate_lock_locked ())
    line = g_strdup (dictate_offline_message_line (language, DICTATE_MESSAGE_LOCKED));
  else if (!(text = dictate_tools_message_text (self->message_id, &from)))
    line = g_strdup (dictate_offline_message_line (language, DICTATE_MESSAGE_GONE));
  else
    {
      g_autofree char *who = message_who (language, from);
      /* a code in it stays hidden: "read me the code" reads it, with its warning */
      g_autofree char *hidden = dictate_codes_hide (text);

      line = g_strdup_printf (dictate_offline_message_line (language, DICTATE_MESSAGE_SAYS), who, hidden);
      self->message_id = 0;
      g_clear_handle_id (&self->message_expire_id, g_source_remove);
      band_update (self);
      /* "reply …" next is about it: the model is told whose text was read (never its words); a11y-r5 #6 */
      {
        g_autofree char *context = g_strdup_printf ("Vibe has just read out to the user a new text message from %s "
                                                    "(get_messages has it); \"reply\" means to that conversation",
                                                    from);

        /* a note of its own, not the call's context slot (arch-a11y-b6 P1-j) */
        dictate_talk_set_note (self->talk, context, 2 * 60);
      }
    }
  g_message ("window: the new text asked for: %s", text ? "read" : "not read");
  dictate_stage_set_who (DICTATE_STAGE (self->stage), _("Vibe says"), FALSE);
  dictate_stage_set_reply (DICTATE_STAGE (self->stage), line);
  /* read: Vibe listens once, for a reply (a11y-r5 #6) */
  self->message_listen = text && dictate_setting_on (self->settings, "talk-listen-again") ? MESSAGE_TURN_READ
                                                                                          : MESSAGE_TURN_NONE;
  if (!dictate_talk_announce (self->talk, language, line))
    self->message_listen = MESSAGE_TURN_NONE;
  sync_volume_keys (self);
}

static gboolean
message_expire (gpointer data)
{
  Window *self = data;

  self->message_expire_id = 0;
  self->message_id = 0;
  band_update (self);
  sync_volume_keys (self);
  maybe_close (self);
  return G_SOURCE_REMOVE;
}

void
vibe_window_announce_message (GtkWidget *window, gint64 id, const char *from, const char *text)
{
  Window *self = g_object_get_data (G_OBJECT (window), "dictate-window");

  if (!self || !self->talk)
    return;
  /* not over the user, a call, a card waiting to be decided or the lesson: held, and said at the next quiet moment
   * (a11y-r6 P1-2, a11y-r8 P1-2) */
  if ((self->lesson && !vibe_lesson_get_paused (self->lesson))
      || dictate_engine_get_state (self->engine) != DICTATE_IDLE
      || dictate_talk_get_state (self->talk) != DICTATE_TALK_IDLE || self->hold_turn || self->ringing || self->reading_back
      || self->call_on || self->calls_any || card_waiting (self))
    {
      gboolean busy = self->ringing || self->call_on || self->calls_any || card_waiting (self) || self->lesson != NULL;

      g_message ("window: a new text while Vibe is busy: said later");
      self->pending_busy = (self->pending_id && self->pending_busy) || busy;
      self->pending_id = id;
      self->pending_at = g_get_monotonic_time ();
      g_free (self->pending_from), self->pending_from = g_strdup (from);
      g_free (self->pending_text), self->pending_text = g_strdup (text);
      return;
    }
  message_say (self, id, from, text, FALSE);
}

/* the new text said: who sent it, and how to hear it (or, for a code, the warning) */
static void
message_say (Window *self, gint64 id, const char *from, const char *text, gboolean later)
{
  const char *language;
  g_autofree char *who = NULL;
  g_autofree char *code = NULL;
  g_autofree char *line = NULL;
  gboolean keys;

  language = dictate_engine_get_language (self->engine);
  who = message_who (language, from);
  code = dictate_codes_find (text);
  keys = gtk_window_is_active (GTK_WINDOW (self->window));
  if (code)
    line = g_strdup_printf (dictate_offline_message_line (language, DICTATE_MESSAGE_CODE), who);
  else if (later)
    line = g_strdup_printf (dictate_offline_message_line (language, DICTATE_MESSAGE_BUSY), who);
  else
    line = g_strdup_printf (dictate_offline_message_line (language, keys ? DICTATE_MESSAGE_NEW_KEYS
                                                                         : DICTATE_MESSAGE_NEW_VOICE), who);
  /* a code: the warning only; its digits by "read me the code" (dictate-talk.c answer_code ()) */
  self->message_id = code ? 0 : id;
  self->message_at = g_get_monotonic_time ();
  g_clear_handle_id (&self->message_expire_id, g_source_remove);
  if (self->message_id)
    self->message_expire_id = g_timeout_add_seconds (2 * 60, message_expire, self);
  g_clear_handle_id (&self->message_keys_id, g_source_remove);
  if (self->message_id)
    self->message_keys_id = g_timeout_add_seconds (MESSAGE_KEYS_S, message_keys_over, self);
  /* by voice when Vibe is not in front; after the code warning always, for "read me the code" (a11y-r5 #7) */
  self->message_listen = !dictate_setting_on (self->settings, "talk-listen-again") ? MESSAGE_TURN_NONE
                         : code ? MESSAGE_TURN_CODE : !keys || later ? MESSAGE_TURN_ANNOUNCED : MESSAGE_TURN_NONE;
  dictate_stage_set_who (DICTATE_STAGE (self->stage), _("Vibe says"), FALSE);
  dictate_stage_set_reply (DICTATE_STAGE (self->stage), line);
  g_free (self->message_who);
  self->message_who = g_strdup (who);
  self->announce_subject = DICTATE_SUBJECT_MESSAGES;
  /* a11y-redesign-r7 §8.1: the message chime and its two long buzzes, before the words */
  if (dictate_vision_help ())
    dictate_cue_play (self->settings, DICTATE_CUE_MESSAGE);
  if (!dictate_talk_announce (self->talk, language, line))
    {
      self->message_listen = MESSAGE_TURN_NONE;
      self->announce_subject = DICTATE_SUBJECT_NONE;
    }
  band_update (self);
  sync_volume_keys (self);
}

static void
sync_volume_keys (Window *self)
{
  GtkApplication *app = gtk_window_get_application (GTK_WINDOW (self->window));
  GDBusConnection *bus = app ? g_application_get_dbus_connection (G_APPLICATION (app)) : NULL;
  Card *card = self->card ? g_object_get_data (G_OBJECT (self->card), "dictate-card") : NULL;
  /* a card or a new text: up and down are yes and no; a quiet-moment line: either cuts it (a11y-redesign-r7 rule 5) */
  /* not under a page (Settings over the face): a key pressed there is the volume's, never a yes to the card below it
   * (a11y-r9 P1-1) */
  gboolean take = ((card && dictate_action_is_waiting (card->action)) || message_keys (self) || self->quiet_saying
                   || vibe_lesson_wants_keys (self->lesson))
                  && dictate_vision_help () && gtk_window_is_active (GTK_WINDOW (self->window))
                  && (!self->pages || vibeos_page_stack_get_depth (VIBEOS_PAGE_STACK (self->pages)) == 1)
                  /* a call ringing (announced or not) or going on: a press is for the ring or the call's volume,
                   * never a yes to the card (normal-r1 P1-1) */
                  && !self->ringing && !self->calls_any && !self->alarm_on;

  if (take == self->volume_keys)
    return;
  self->volume_keys = take;
  g_message ("window: the volume keys %s", take ? "taken for the card" : "given back");
  if (bus)
    g_dbus_connection_call (bus, "vibeos.Shell", "/vibeos/Shell", "vibeos.Shell", "TakeVolumeKeys",
                            g_variant_new ("(sb)", g_application_get_application_id (G_APPLICATION (app)), take),
                            NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
}

/* a11y-r3 item 6: what the card will do, as its tool says it ("Text message to Kim Novak, mobile, ending in 4 5 6 7.
 * It says: I'm late."), else from its own fields (what the model said of it may differ); then the keys, or, with
 * Vibe's window not in front (the keys reach it only then), the words */
static char *
read_back_text (Window *self, Card *card)
{
  const char *spoken = dictate_action_get_spoken (card->action), *keys = dictate_action_get_keys (card->action);
  GString *text = g_string_new (NULL);

  if (spoken)
    g_string_append (text, spoken);
  else
    {
      const DictateActionField *fields = dictate_action_get_fields (card->action);
      const char *const *lines = dictate_action_get_lines (card->action);

      g_string_append_printf (text, "%s.", dictate_action_get_title (card->action));
      if (fields)
        for (guint i = 0; fields[i].label; i++)
          g_string_append_printf (text, " %s: %s.", fields[i].label, fields[i].value ? fields[i].value : "");
      else
        for (guint i = 0; lines && lines[i]; i++)
          g_string_append_printf (text, " %s.", lines[i]);
    }
  g_string_append_c (text, ' ');
  if (!gtk_window_is_active (GTK_WINDOW (self->window)))
    {
      g_autofree char *verb = g_utf8_strdown (dictate_action_get_button (card->action), -1);

      /* TRANSLATORS: Vision help, after a proposed action is read back while the volume keys cannot reach Vibe; %s is
       * its button's label in lower case ("send", "call") */
      g_string_append_printf (text, _("Say “%s”, or “cancel”."), verb);
    }
  else
    g_string_append (text, keys ? keys : _("Press volume up to do it, or volume down to cancel."));
  return g_string_free (text, FALSE);
}

static gboolean
read_back_idle (gpointer data)
{
  Window *self = data;
  Card *card = self->card ? g_object_get_data (G_OBJECT (self->card), "dictate-card") : NULL;

  self->read_back_id = 0;
  /* not into a turn the user has started meanwhile (held, tapped, push-to-talk): the keys then read it first */
  if (card && dictate_action_is_waiting (card->action) && self->read_action != card->action
      && dictate_talk_get_state (self->talk) == DICTATE_TALK_IDLE
      && dictate_engine_get_state (self->engine) == DICTATE_IDLE && !self->hold_turn)
    read_back (self, card);
  return G_SOURCE_REMOVE;
}

static void
read_back (Window *self, Card *card)
{
  read_back_after (self, card, NULL);
}

/* the same, with a line before it ("Louder.") */
static void
read_back_after (Window *self, Card *card, const char *first)
{
  g_autofree char *card_text = read_back_text (self, card);
  g_autofree char *text = first ? g_strdup_printf ("%s %s", first, card_text) : g_steal_pointer (&card_text);

  g_message ("window: the card is read back");
  if (self->read_action != card->action)
    {
      g_clear_pointer (&self->read_action, dictate_action_unref);
      self->read_action = dictate_action_ref (card->action);
    }
  self->read_at = 0;
  /* whatever is being said is cut by Vibe here, not by the user: its end is not the read-back's (P1-f) */
  self->stopping_reply = TRUE;
  dictate_talk_stop (self->talk);
  self->stopping_reply = FALSE;
  /* no voice to say it with: the keys are not held up waiting for its end (arch-a11y-b4 P2-e) */
  self->reading_back = dictate_talk_announce (self->talk, dictate_engine_get_language (self->engine), text);
  if (!self->reading_back)
    vibeos_snackbar_show (self->snackbar, _("The answer could not be played"), NULL, NULL, NULL,
                          VIBEOS_SNACKBAR_LONG);
}

void
vibe_window_volume_key (GtkWidget *window, int direction)
{
  Window *self = g_object_get_data (G_OBJECT (window), "dictate-window");
  Card *card = self && self->card ? g_object_get_data (G_OBJECT (self->card), "dictate-card") : NULL;

  /* one already on its way when a page opened: the keys were given back for it (sync_volume_keys) */
  if (self && self->pages && vibeos_page_stack_get_depth (VIBEOS_PAGE_STACK (self->pages)) > 1)
    {
      g_message ("window: a volume key under a page: left");
      return;
    }
  /* the lesson's keys, after a real card's or a text's (it is paused then anyway): the key it asked for sounds as on
   * a card, up "done" and down "not done"; the other gets only its line again (a11y-r8 P1-5) */
  if (self && self->lesson && (!card || !dictate_action_is_waiting (card->action)) && !message_keys (self))
    switch (vibe_lesson_volume (self->lesson, direction))
      {
      case VIBE_LESSON_KEY_RIGHT:
        dictate_cue_play (self->settings, direction > 0 ? DICTATE_CUE_DONE : DICTATE_CUE_FAILED);
        return;
      case VIBE_LESSON_KEY_WRONG:
        return;
      case VIBE_LESSON_KEY_NOT_TAKEN:
      default:
        break;
      }
  if (self && self->quiet_saying && (!card || !dictate_action_is_waiting (card->action)) && !message_keys (self))
    {
      g_message ("window: a volume key cuts the quiet-moment line");
      self->stopping_reply = TRUE;
      dictate_talk_stop (self->talk);
      self->stopping_reply = FALSE;
      return;
    }
  if (self && (!card || !dictate_action_is_waiting (card->action)) && message_keys (self))
    {
      /* a11y-r3 item 10: up reads the new text, down lets it be */
      if (direction > 0)
        message_read (self);
      else
        {
          g_message ("window: volume down: the new text is left");
          self->message_id = 0;
          g_clear_handle_id (&self->message_expire_id, g_source_remove);
          band_update (self);
          self->stopping_reply = TRUE;
          dictate_talk_stop (self->talk);
          self->stopping_reply = FALSE;
          sync_volume_keys (self);
        }
      return;
    }
  if (!card || !dictate_action_is_waiting (card->action))
    {
      /* nothing here takes a key: they go back to the volume (the next press is the volume's) */
      if (self)
        sync_volume_keys (self);
      return;
    }
  if (direction < 0)
    {
      g_message ("window: volume down: the card is cancelled");
      countdown_stop (self);
      on_card_cancel (NULL, self->card);
      return;
    }
  /* still being read back: too early */
  if (self->reading_back)
    {
      g_message ("window: volume up before the read-back's end: not taken");
      dictate_cue_play (self->settings, DICTATE_CUE_FAILED);
      return;
    }
  /* not read back (cut short), carried on into a newer exchange, or read a while ago: read again, the next press
   * does it */
  if (self->read_action != card->action || !self->read_at
      || g_get_monotonic_time () - self->read_at > 60 * G_USEC_PER_SEC)
    {
      read_back (self, card);
      return;
    }
  /* a card only a tap runs (Dev mode, saving a file, an Android app's): in Vision help, the key is that tap
   * (a11y-r3 §1.14) */
  if (dictate_talk_get_locked (self->talk) && !dictate_action_locked_ok (card->action))
    {
      const char *line = _("Unlock your phone and ask again.");

      card_drop (self, "the phone is locked");
      dictate_stage_set_reply (DICTATE_STAGE (self->stage), line);
      dictate_talk_announce (self->talk, dictate_engine_get_language (self->engine), line);
      return;
    }
  g_message ("window: volume up: the card goes ahead");
  countdown_stop (self);
  on_card_do (NULL, self->card);
}

/* Vision help: `said` has the card's own verb (its button's label, "Send", "Call"), within 8 s of its read-back.
 * Otherwise what to say is said (or, after 8 s, the card read again), and the card waits */
static gboolean
said_verb (Window *self, Card *card, const char *said)
{
  const char *language = dictate_engine_get_language (self->engine);
  g_autofree char *verb = dictate_offline_normalize (language, dictate_action_get_button (card->action));
  g_autofree char *heard = dictate_offline_normalize (language, said);
  g_autofree char *spaced = g_strdup_printf (" %s ", heard);
  g_autofree char *wanted = g_strdup_printf (" %s ", verb);
  g_autofree char *line = NULL;
  g_autofree char *lower = NULL;

  if (self->read_action == card->action && self->read_at
      && g_get_monotonic_time () - self->read_at <= 8 * G_USEC_PER_SEC && *verb && strstr (spaced, wanted))
    return TRUE;
  if (self->read_action != card->action || !self->read_at
      || g_get_monotonic_time () - self->read_at > 8 * G_USEC_PER_SEC)
    {
      g_message ("window: \"send\" said to a card read a while ago (Vision help): read again");
      read_back (self, card);
      return FALSE;
    }
  g_message ("window: a \"yes\" said to a message or a call (Vision help): its verb is asked for");
  lower = g_utf8_strdown (dictate_action_get_button (card->action), -1);
  /* TRANSLATORS: Vision help, when "yes" is said to a message or call waiting to go; %s is its button's label in lower
   * case ("send", "call") */
  line = g_strdup_printf (_("Say “%s”, or press volume up."), lower);
  dictate_talk_announce (self->talk, language, line);
  return FALSE;
}

/* a turn said while a card waits: "send" or "cancel" are its, anything else goes to the model (and the card with
 * the exchange) */
/* "louder" or "quieter" said to a waiting card in Vision help: the media volume (Vibe's voice), as the offline
 * command does it (dictate-talk.c), from a thread */
static void
card_volume_thread (GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  guint bits = GPOINTER_TO_UINT (data);
  DictateToolContext ctx = { bits >> 1, NULL, NULL, NULL, FALSE, FALSE };

  g_task_return_pointer (task, dictate_tools_run ("set_volume", bits & 1 ? "{\"change\": \"up\"}"
                                                                          : "{\"change\": \"down\"}",
                                                  &ctx, 5000),
                         g_free);
}

static void
on_card_volume (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GtkWidget) window = data;
  Window *self = g_object_get_data (G_OBJECT (window), "dictate-window");
  gboolean up = GPOINTER_TO_UINT (g_task_get_task_data (G_TASK (result))) & 1;
  g_autofree char *done = g_task_propagate_pointer (G_TASK (result), NULL);
  Card *card = self && self->card ? g_object_get_data (G_OBJECT (self->card), "dictate-card") : NULL;
  const char *language;
  DictateSpeechLine line;

  if (!card || !dictate_action_is_waiting (card->action))
    return;
  language = dictate_engine_get_language (self->engine);
  line = !done || strstr (done, "\"error\"") ? DICTATE_SPEECH_NO_VOLUME
         : up ? DICTATE_SPEECH_LOUDER_LINE
         : strstr (done, "\"floor\"") ? DICTATE_SPEECH_QUIETEST : DICTATE_SPEECH_QUIETER_LINE;
  /* the line, then the card as when it came: its keys act again at once */
  read_back_after (self, card, dictate_offline_speech_line (language, line));
}

static gboolean
card_said (Window *self, const char *said, GBytes *audio)
{
  Card *card = g_object_get_data (G_OBJECT (self->card), "dictate-card");
  GtkWidget *widget = self->card;

  /* Vision help (a11y-r4): with a card waiting, "repeat" and "what's waiting" read it again (and the keys then act
   * at once), and "volume up" said is the key's name, not a wish for a louder voice */
  if (dictate_vision_help () && dictate_action_is_waiting (card->action))
    switch (dictate_offline_speech_command (dictate_engine_get_language (self->engine), said))
      {
      case DICTATE_SPEECH_REPEAT:
      case DICTATE_SPEECH_WAITING:
      /* "what's happening" with a card waiting: the card again (a11y-redesign-r7 §2.8) */
      case DICTATE_SPEECH_STATUS:
        g_message ("window: \"repeat\" said to a card (Vision help): read again");
        read_back (self, card);
        return TRUE;
      case DICTATE_SPEECH_LOUDER:
      case DICTATE_SPEECH_QUIETER:
        /* the key's name ("volume up"), not "louder", which changes the volume (arch-a11y-b5 P2-h) */
        {
          g_autofree char *folded = g_utf8_casefold (said, -1);

          /* "louder": done here, and the card read again, never carried off by a turn (arch-a11y-b6 P2-a) */
          if (!strstr (folded, "volum") && !strstr (folded, "lautst") && !strstr (folded, "громкост"))
            {
              GTask *task = g_task_new (NULL, NULL, on_card_volume, g_object_ref (self->window));
              gboolean up = dictate_offline_speech_command (dictate_engine_get_language (self->engine), said)
                            == DICTATE_SPEECH_LOUDER;

              g_message ("window: \"%s\" said to a card (Vision help): the volume, then the card again",
                         up ? "louder" : "quieter");
              g_task_set_task_data (task, GUINT_TO_POINTER ((dictate_tools_areas (self->settings) << 1) | up), NULL);
              g_task_run_in_thread (task, card_volume_thread);
              g_object_unref (task);
              return TRUE;
            }
        }
        g_message ("window: \"volume\" said to a card (Vision help): the keys are explained");
        dictate_talk_announce (self->talk, dictate_engine_get_language (self->engine),
                               /* TRANSLATORS: Vision help, when "volume up" is said while something waits to be
                                * done */
                               _("Press the volume up key on the side of the phone to do it, or the volume down key "
                                 "to cancel."));
        return TRUE;
      default:
        break;
      }
  switch (dictate_offline_confirm_word (dictate_engine_get_language (self->engine), said))
    {
    case DICTATE_CONFIRM_WORD_CONFIRM:
      /* plan 2.1: the phone locked (with a PIN or pattern) since the card came: what it would do does not go, but
       * what a locked phone may (Vision help off); the fixed line says so, and nothing is tried again by itself */
      if (dictate_talk_get_locked (self->talk) && !dictate_action_locked_ok (card->action))
        {
          const char *line = _("Unlock your phone and ask again.");

          g_message ("window: \"send\" said to a card on a locked phone: dropped");
          card_drop (self, "the phone is locked");
          dictate_stage_set_reply (DICTATE_STAGE (self->stage), line);
          dictate_talk_announce (self->talk, dictate_engine_get_language (self->engine), line);
          return TRUE;
        }
      if (dictate_action_get_tap_only (card->action) || card->carried)
        {
          /* a card only its button runs (or one carried on from an earlier exchange): "yes" does not, and goes to no
           * one; the card says so and waits */
          g_message ("window: \"send\" said to a card only a tap runs: it waits");
          card_hint (self);
          return TRUE;
        }
      /* Vision help (a11y-r3 §1.13): a message or a call goes by its own verb ("send", "call"), said within 8 s of
       * its read-back, never by a "yes" heard in passing; a while after, it is read again first */
      if (dictate_vision_help () && dictate_action_get_outward (card->action) && !said_verb (self, card, said))
        return TRUE;
      g_message ("window: \"send\" said to the card");
      card_running (self, widget);
      dictate_talk_confirm_async (self->talk, card->action, audio, DICTATE_ASK_NONE, NULL, on_card_confirmed,
                                  g_object_ref (widget));
      return TRUE;
    case DICTATE_CONFIRM_WORD_CANCEL:
      g_message ("window: \"cancel\" said to the card");
      countdown_stop (self);
      dictate_action_cancel (card->action);
      card_stop (card);
      dictate_stage_set_who (DICTATE_STAGE (self->stage), _("Vibe says"), FALSE);
      card_settle (self, widget, _("Cancelled"), FALSE);
      /* said as volume down says it (a11y-r5 #11) */
      if (dictate_vision_help ())
        dictate_talk_announce (self->talk, dictate_engine_get_language (self->engine),
                               _("Cancelled. Nothing was done."));
      return TRUE;
    default:
      return FALSE;
    }
}

static void
on_card_cancel (VibeosPressable *button, GtkWidget *widget)
{
  Card *card = g_object_get_data (G_OBJECT (widget), "dictate-card");
  GtkRoot *root = gtk_widget_get_root (widget);
  Window *self = root ? g_object_get_data (G_OBJECT (root), "dictate-window") : NULL;

  dictate_action_cancel (card->action);
  card_stop (card);
  if (self)
    {
      /* the countdown was stopped in time: what was not done is said */
      if (self->card == widget && self->countdown_s)
        dictate_stage_set_who (DICTATE_STAGE (self->stage), _("Vibe says"), FALSE);
      card_settle (self, widget, _("Cancelled"), FALSE);
      /* Vision help (a11y-r4): said, so a key pressed is never in doubt */
      if (dictate_vision_help ())
        dictate_talk_announce (self->talk, dictate_engine_get_language (self->engine),
                               /* TRANSLATORS: Vision help, said when a proposed action is cancelled */
                               _("Cancelled. Nothing was done."));
    }
}

static GtkWidget *
card_line (const char *text, const char *css)
{
  GtkWidget *label = gtk_label_new (text);

  gtk_label_set_wrap (GTK_LABEL (label), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (label), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_widget_add_css_class (label, css);
  return label;
}

static void
on_talk_propose (DictateTalk *talk, DictateAction *action, Window *self)
{
  DictateStage *stage = DICTATE_STAGE (self->stage);
  GtkWidget *widget = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  const DictateActionField *fields = dictate_action_get_fields (action);
  gboolean destructive = dictate_action_get_destructive (action);
  const char *go = dictate_action_get_button (action);
  GtkWidget *cancel, *button;
  Card *card = g_new0 (Card, 1);

  /* one proposal on the screen at a time: a newer one takes the place of one not tapped (a step already running goes
   * on, out of sight) */
  card_drop (self, "a newer card replaced it");
  card->action = dictate_action_ref (action);
  if (dictate_action_can_stop (action))
    card->stop = g_cancellable_new ();
  gtk_widget_add_css_class (widget, "dictate-stage-card");
  if (fields && fields[0].label)
    /* field by field: "Message to" / "Kim Novak", "Text" / "“I'm running late.”" */
    for (guint i = 0; fields[i].label; i++)
      {
        GtkWidget *label = card_line (fields[i].label, "dictate-stage-card-label");

        if (i)
          gtk_widget_add_css_class (label, "dictate-stage-card-next");
        gtk_box_append (GTK_BOX (widget), label);
        gtk_box_append (GTK_BOX (widget), card_line (fields[i].value, "dictate-stage-card-value"));
      }
  else
    {
      /* what the action is, then each thing it will do */
      const char *const *lines = dictate_action_get_lines (action);

      gtk_box_append (GTK_BOX (widget), card_line (dictate_action_get_title (action), "dictate-stage-card-label"));
      for (guint i = 0; lines && lines[i]; i++)
        gtk_box_append (GTK_BOX (widget), card_line (lines[i], "dictate-stage-card-value"));
    }
  if (dictate_action_get_input_label (action))
    {
      /* a field to type in while it runs: a sign-in code. What is typed goes to the step only
       * (dictate_action_send_input ()); it shows once the card runs */
      card->entry_label = card_line (dictate_action_get_input_label (action), "dictate-stage-card-label");
      gtk_widget_add_css_class (card->entry_label, "dictate-stage-card-next");
      gtk_widget_set_visible (card->entry_label, FALSE);
      gtk_box_append (GTK_BOX (widget), card->entry_label);
      card->entry_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
      gtk_widget_set_visible (card->entry_row, FALSE);
      card->entry = gtk_entry_new ();
      gtk_widget_set_hexpand (card->entry, TRUE);
      gtk_widget_add_css_class (card->entry, "vibeos-entry");
      gtk_entry_set_placeholder_text (GTK_ENTRY (card->entry), dictate_action_get_input_hint (action));
      gtk_entry_set_input_hints (GTK_ENTRY (card->entry), GTK_INPUT_HINT_NO_SPELLCHECK | GTK_INPUT_HINT_NO_EMOJI
                                                          | GTK_INPUT_HINT_PRIVATE);
      gtk_accessible_update_property (GTK_ACCESSIBLE (card->entry), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                      dictate_action_get_input_label (action), -1);
      gtk_box_append (GTK_BOX (card->entry_row), card->entry);
      gtk_box_append (GTK_BOX (widget), card->entry_row);
    }
  card->state = card_line (NULL, "dictate-stage-card-state");
  gtk_widget_set_visible (card->state, FALSE);
  gtk_box_append (GTK_BOX (widget), card->state);
  g_object_set_data_full (G_OBJECT (widget), "dictate-card", card, card_free);
  g_set_weak_pointer (&card->window, self->window);
  dictate_action_watch (action, on_card_progress, widget);

  self->card = widget;
  dictate_stage_set_middle (stage, widget);
  dictate_stage_clear_buttons (stage);
  self->countdown_s = dictate_action_get_countdown (action);
  /* Vision help: the buttons stacked as the volume rocker, the action on top, each with its key (ui-r4 P1-2) */
  if (dictate_vision_help () && !self->countdown_s)
    {
      g_autofree char *verb = g_utf8_strdown (dictate_action_get_button (action), -1);
      /* TRANSLATORS: Vision help, a card's button with the volume key that does it: "Send · Vol +"; %s the
       * button's word */
      g_autofree char *top = g_strdup_printf (_("%s · Vol +"), go);
      /* TRANSLATORS: Vision help, under a card's button; %s is its word in lower case ("send", "call") */
      g_autofree char *top_line = g_strdup_printf (_("Volume up, or say %s"), verb);

      button = dictate_stage_add_button (stage, go, destructive ? DICTATE_STAGE_BUTTON_DANGER
                                                                : DICTATE_STAGE_BUTTON_PRIMARY);
      cancel = dictate_stage_add_button (stage, _("Cancel"), DICTATE_STAGE_BUTTON);
      dictate_stage_set_buttons_stacked (stage, TRUE);
      dictate_stage_button_set_key (stage, button, top, top_line);
      /* TRANSLATORS: Vision help, the card's Cancel button with the volume key that does it */
      dictate_stage_button_set_key (stage, cancel, _("Cancel · Vol −"),
                                    /* TRANSLATORS: Vision help, under the card's Cancel button */
                                    _("Volume down, or say cancel"));
    }
  else if (self->countdown_s)
    {
      cancel = dictate_stage_add_button (stage, _("Cancel"), DICTATE_STAGE_BUTTON);
      /* K5: it goes by itself; the button does it now, with the action's own verb where it has one */
      button = dictate_stage_add_button (stage, !g_strcmp0 (go, _("Send")) ? _("Send now")
                                                : !g_strcmp0 (go, C_("button: place a call", "Call")) ? _("Call now")
                                                : _("Do it now"),
                                         DICTATE_STAGE_BUTTON_PRIMARY);
    }
  else
    {
      cancel = dictate_stage_add_button (stage, _("Cancel"), DICTATE_STAGE_BUTTON);
      button = dictate_stage_add_button (stage, go, destructive ? DICTATE_STAGE_BUTTON_DANGER
                                                                : DICTATE_STAGE_BUTTON_PRIMARY);
    }
  g_set_weak_pointer (&card->go, button);
  card_hint (self);
  g_signal_connect_object (button, "clicked", G_CALLBACK (on_card_do), widget, 0);
  if (card->entry)
    {
      /* its Send beside the field, in the card (ui.md rule 3), not with the page's buttons */
      GtkWidget *send = dictate_stage_button_new (stage, dictate_action_get_input_button (action),
                                                  DICTATE_STAGE_BUTTON_PRIMARY);

      gtk_widget_set_hexpand (send, FALSE);
      gtk_widget_set_sensitive (send, FALSE);
      gtk_box_append (GTK_BOX (card->entry_row), send);
      g_set_weak_pointer (&card->send, send);
      g_signal_connect_object (send, "clicked", G_CALLBACK (on_card_send), widget, 0);
      g_signal_connect_object (card->entry, "changed", G_CALLBACK (on_card_typed), widget, 0);
      g_signal_connect_object (card->entry, "activate", G_CALLBACK (on_card_entered), widget, 0);
    }
  g_signal_connect_object (cancel, "clicked", G_CALLBACK (on_card_cancel), widget, 0);
  /* a call announced with the window not on the screen ("decline and text…"): the card needs it */
  if (!gtk_widget_get_visible (self->window))
    gtk_window_present (GTK_WINDOW (self->window));
  /* nothing to hear first (the reply is only written, or already said): the seconds start now */
  if (dictate_talk_get_state (self->talk) == DICTATE_TALK_IDLE)
    countdown_start (self);
}

/* ---- what the model side tells besides the reply (dictate-talk.h) ---- */

static void update_seen (Window *self);

/* ---- the reply as a notification: an Android app Vibe used stays in front, and the reply is behind it ---- */

#define REPLY_NOTIFICATION "reply"
#define REPLY_KEEP_S       600   /* a closed window would open empty: how long it waits for the tap on the notification */

/* `text` notified, when this exchange used an Android app and Vibe is not in front. A tap on it opens Vibe on the
 * conversation, so the window is not closed for being out of sight until it was looked at, or for REPLY_KEEP_S.
 * (The lock screen shows only an app's icon: nothing of the text) */
static void
notify_unseen (Window *self, const char *text)
{
  GtkApplication *app = gtk_window_get_application (GTK_WINDOW (self->window));
  g_autoptr (GNotification) notification = NULL;

  if (!self->ex_android || !app || !text || !*text || gtk_window_is_active (GTK_WINDOW (self->window)))
    return;
  g_message ("window: not in front: the reply is notified");
  notification = g_notification_new ("Vibe");
  g_notification_set_body (notification, text);
  g_notification_set_priority (notification, G_NOTIFICATION_PRIORITY_HIGH);
  g_application_send_notification (G_APPLICATION (app), REPLY_NOTIFICATION, notification);
  self->reply_keep_until = g_get_monotonic_time () + REPLY_KEEP_S * G_USEC_PER_SEC;
}

/* the window left the foreground (another app, the screen off): a countdown stops, and the card waits */
static void
on_window_active (GtkWindow *window, GParamSpec *pspec, Window *self)
{
  GtkApplication *app = gtk_window_get_application (window);

  if (!gtk_window_is_active (window))
    countdown_wait (self);
  else
    {
      self->reply_keep_until = 0;
      if (app)
        g_application_withdraw_notification (G_APPLICATION (app), REPLY_NOTIFICATION);
    }
  update_seen (self);
  sync_volume_keys (self);
  band_update (self);
  lesson_maybe_start (self);
}

/* the voice did not match for what was asked: nothing ran, and what Vibe said of it is on the screen */
static void
on_talk_refused (DictateTalk *talk, guint reason, double score, double needed, const char *line, Window *self)
{
  /* "send" said to a card in a voice not the owner's: the card stays, and waits for the tap */
  if (self->card)
    {
      if (reason != DICTATE_REFUSED_UNCHECKED)
        self->refusals++;
      dictate_stage_set_who (DICTATE_STAGE (self->stage), _("Not carried out"), TRUE);
      dictate_stage_set_reply (DICTATE_STAGE (self->stage), line ? line : "");
      card_hint (self);
      return;
    }
  /* nothing more comes for this turn: what it showed so far goes */
  self->ex_refused = TRUE;
  self->ex_refused_reason = reason;
  /* a voice that could not be checked is no sign of another voice: it does not count toward G3's three. Where a model
   * runs and the sample was made for another (an update), a new sample is the way through. stale () needs the model's
   * id, which the turn's check has as a rule already worked out and dictate-voicematch.c keeps */
  self->ex_model_gone = reason == DICTATE_REFUSED_UNCHECKED && !dictate_voice_match_ready ();
  self->ex_record_again = reason == DICTATE_REFUSED_UNCHECKED && !self->ex_model_gone && dictate_voice_match_stale ();
  if (reason != DICTATE_REFUSED_UNCHECKED)
    self->refusals++;
  self->ex_choices = self->ex_opened = FALSE;
  g_clear_pointer (&self->ex_suggestions, g_strfreev);
  g_clear_pointer (&self->ex_person, g_free);
  dictate_stage_set_middle (DICTATE_STAGE (self->stage), NULL);
  dictate_stage_set_written (DICTATE_STAGE (self->stage), NULL);
  g_free (self->ex_note);
  self->ex_note = g_strdup (_("Not carried out"));
  g_string_assign (self->ex_reply, line ? line : "");
  dictate_stage_set_said (DICTATE_STAGE (self->stage), NULL);
  vibe_show (self);
}

/* something was done in this reply: the ✓, and Undo when it can be undone */
static void
on_talk_acted (DictateTalk *talk, gboolean can_undo, Window *self)
{
  self->ex_done = TRUE;
  self->ex_undo = can_undo;
}

static void
on_talk_reply_info (DictateTalk *talk, guint flags, Window *self)
{
  self->reply_flags = flags;
  /* a11y-redesign-r7 §2.9: its low tone once an outage, before the first offline reply */
  if ((flags & DICTATE_REPLY_OFFLINE) && !self->offline_cued && dictate_vision_help ())
    dictate_cue_play (self->settings, DICTATE_CUE_OFFLINE);
  self->offline_cued = (flags & DICTATE_REPLY_OFFLINE) != 0;
}

/* I5: an app opened for this reply (the tool's result names it): the way back to Vibe is said under the reply */
static void
on_talk_tool (DictateTalk *talk, const char *name, const char *arguments, const char *result, double ms, Window *self)
{
  if (self->answering && !g_strcmp0 (name, "open_app") && result && strstr (result, "\"opened\""))
    self->ex_opened = TRUE;
  if (self->answering && g_str_has_prefix (name, "android_"))
    self->ex_android = TRUE;
  if (self->answering && dictate_tools_subject (name))
    self->ex_subject = dictate_tools_subject (name);
}

/* a tap on a suggestion or a choice: its label asked, as if said */
static void
on_tapped_reply (VibeosPressable *button, Window *self)
{
  g_autofree char *label = g_strdup (g_object_get_data (G_OBJECT (button), "dictate-label"));

  if (dictate_talk_get_state (self->talk) != DICTATE_TALK_IDLE || self->card)
    return;
  vibe_send (self, label, NULL, DICTATE_ASK_TAPPED);
  show_state (self);
}

/* K2: replies the user may tap, under the answer once it is over (vibe_show) */
static void
on_talk_suggestions (DictateTalk *talk, const char *const *labels, Window *self)
{
  if (!self->answering)
    return;
  g_strfreev (self->ex_suggestions);
  self->ex_suggestions = g_strdupv ((char **) labels);
}

/* F1: Vibe asks which one: the rows to pick from, in the middle; a tap asks the row's label */
static void
on_talk_choices (DictateTalk *talk, const char *const *rows, Window *self)
{
  GtkWidget *list = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);

  if (!self->answering || self->card)
    {
      g_object_ref_sink (list);
      g_object_unref (list);
      return;
    }
  gtk_widget_add_css_class (list, "dictate-help");
  gtk_widget_set_valign (list, GTK_ALIGN_CENTER);
  for (guint i = 0; rows && rows[i]; i += 2)
    {
      const char *detail = rows[i + 1];
      GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *title = gtk_label_new (rows[i]);
      GtkWidget *row = vibeos_pressable_new (box);

      gtk_widget_add_css_class (title, "dictate-help-title");
      gtk_label_set_xalign (GTK_LABEL (title), 0);
      gtk_label_set_wrap (GTK_LABEL (title), TRUE);
      gtk_box_append (GTK_BOX (box), title);
      if (detail && *detail)
        {
          GtkWidget *under = gtk_label_new (detail);

          gtk_widget_add_css_class (under, "dictate-help-examples");
          gtk_label_set_xalign (GTK_LABEL (under), 0);
          gtk_box_append (GTK_BOX (box), under);
        }
      gtk_widget_add_css_class (row, "dictate-help-group");
      vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (row), VIBEOS_RIPPLE_BOUNDED, 20);
      g_object_set_data_full (G_OBJECT (row), "dictate-label", g_strdup (rows[i]), g_free);
      g_signal_connect (row, "clicked", G_CALLBACK (on_tapped_reply), self);
      gtk_box_append (GTK_BOX (list), row);
      if (!detail)
        break;
    }
  dictate_stage_set_middle (DICTATE_STAGE (self->stage), list);
  self->ex_choices = TRUE;
}

/* what a reading tool found, as a card over the answer; each time the whole of it, in place of the last */
static void
on_talk_facts (DictateTalk *talk, const char *const *rows, Window *self)
{
  GtkWidget *facts = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);

  if (!self->answering || self->card)
    {
      g_object_ref_sink (facts);
      g_object_unref (facts);
      return;
    }
  gtk_widget_add_css_class (facts, "dictate-stage-card");
  for (guint i = 0; rows && rows[i] && rows[i + 1]; i += 2)
    {
      GtkWidget *label = card_line (rows[i], "dictate-stage-card-label");

      if (i)
        gtk_widget_add_css_class (label, "dictate-stage-card-next");
      gtk_box_append (GTK_BOX (facts), label);
      gtk_box_append (GTK_BOX (facts), card_line (rows[i + 1], "dictate-stage-card-value"));
    }
  dictate_stage_set_middle (DICTATE_STAGE (self->stage), facts);
}

/* the contact the answer is about: their initials in the orb */
static void
on_talk_person (DictateTalk *talk, const char *name, Window *self)
{
  g_auto (GStrv) words = name ? g_strsplit_set (name, " -", -1) : NULL;
  GString *initials = g_string_new (NULL);

  if (!self->answering)
    {
      g_string_free (initials, TRUE);
      return;
    }
  for (guint w = 0; words && words[w] && g_utf8_strlen (initials->str, -1) < 2; w++)
    if (*words[w] && g_unichar_isalpha (g_utf8_get_char (words[w])))
      g_string_append_unichar (initials, g_unichar_toupper (g_utf8_get_char (words[w])));
  g_free (self->ex_person);
  self->ex_person = g_string_free (initials, initials->len == 0);
  if (self->ex_person && !self->ex_done)
    dictate_orb_set_look (dictate_stage_get_orb (DICTATE_STAGE (self->stage)), DICTATE_ORB_CALLER, self->ex_person);
}

/* holding the power key talks to Vibe (the shell's power-key-hold is 'vibe': Settings > System > Gestures > Press &
 * hold power button, the power menu unless Vibe is picked), so it is the way back from an app */
static gboolean
hold_comes_back (void)
{
  GSettingsSchemaSource *source = g_settings_schema_source_get_default ();
  g_autoptr (GSettingsSchema) schema = source ? g_settings_schema_source_lookup (source, "vibeos.Shell", TRUE) : NULL;
  g_autoptr (GSettings) shell = NULL;
  g_autofree char *hold = NULL;

  if (!schema || !g_settings_schema_has_key (schema, "power-key-hold"))
    return FALSE;
  shell = g_settings_new ("vibeos.Shell");
  hold = g_settings_get_string (shell, "power-key-hold");
  return g_str_equal (hold, "vibe");
}

/* names and texts written, not spoken (private mode on the speaker) */
static void
on_talk_written (DictateTalk *talk, const char *const *lines, Window *self)
{
  dictate_stage_set_written (DICTATE_STAGE (self->stage), lines);
}

/* C2: what was asked needs something whose switch is off: it can be turned on from here */
static void
on_access_on (VibeosPressable *button, Window *self)
{
  const char *key = g_object_get_data (G_OBJECT (button), "dictate-access");

  g_settings_set_boolean (self->settings, key, TRUE);
  dictate_stage_clear_buttons (DICTATE_STAGE (self->stage));
  /* and what was asked, asked again: the tap is the user's (the phone is unlocked in their hand) */
  vibe_ask_again (self, DICTATE_ASK_TAPPED);
}

static void
on_access_off (VibeosPressable *button, Window *self)
{
  g_clear_pointer (&self->ex_access, g_free);
  show_state (self);
}

static void
on_talk_no_access (DictateTalk *talk, const char *key, Window *self)
{
  g_free (self->ex_access);
  self->ex_access = g_strdup (key);
}

/* ---- the screen's own buttons ---- */

static void
on_undo (VibeosPressable *button, Window *self)
{
  if (dictate_talk_get_state (self->talk) != DICTATE_TALK_IDLE)
    return;
  vibe_archive (self);
  /* TRANSLATORS: what the Undo button asks Vibe, as if said; Vibe's undo tool answers it */
  self->ex_said = g_strdup (C_("vibe asked", "Undo that."));
  dictate_stage_set_said (DICTATE_STAGE (self->stage), self->ex_said);
  vibe_ask (self, self->ex_said, NULL, DICTATE_ASK_TAPPED);
  show_state (self);
}

static void
on_try_again (VibeosPressable *button, Window *self)
{
  if (dictate_talk_get_state (self->talk) == DICTATE_TALK_IDLE)
    vibe_ask_again (self, DICTATE_ASK_NONE);
}

static void
on_owner_confirmed (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GtkWidget) window = data;
  Window *self = g_object_get_data (G_OBJECT (window), "dictate-window");
  g_autoptr (GError) error = NULL;
  gboolean confirmed = dictate_owner_confirm_finish (result, &error);

  if (!self)
    return;
  g_clear_object (&self->confirming);
  if (error)
    {
      if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        g_warning ("window: the lock screen could not be asked: %s", error->message);
      return;
    }
  /* the PIN given for this one command: it is asked again, without the voice check */
  if (confirmed && self->ex_refused)
    vibe_ask_again (self, DICTATE_ASK_OWNER_CONFIRMED);
}

static void
on_unlock_pin (VibeosPressable *button, Window *self)
{
  if (self->confirming)
    return;
  self->confirming = g_cancellable_new ();
  dictate_owner_confirm_async ("vibeos.Agent", self->confirming, on_owner_confirmed, g_object_ref (self->window));
}

/* --- G3: the voice not recognised three times running: a new sample offered, behind the owner's PIN */

static void
on_reenrolled (gboolean saved, gpointer data)
{
  Window *self = data;

  vibeos_page_stack_pop (VIBEOS_PAGE_STACK (self->pages));
  if (saved)
    {
      self->refusals = 0;
      vibe_archive (self);
      show_state (self);
    }
}

static void
reenroll (Window *self)
{
  GtkWidget *enroll = dictate_enroll_new (self->settings, self->talk, NULL, dictate_engine_get_language (self->engine),
                                          _("Cancel"), on_reenrolled, self);

  vibeos_page_stack_push (VIBEOS_PAGE_STACK (self->pages), enroll);
  dictate_enroll_start (enroll);
}

static void
on_reenroll_confirmed (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GtkWidget) window = data;
  Window *self = g_object_get_data (G_OBJECT (window), "dictate-window");
  g_autoptr (GError) error = NULL;
  gboolean confirmed = dictate_owner_confirm_finish (result, &error);

  if (!self)
    return;
  g_clear_object (&self->confirming);
  if (error && !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    g_warning ("window: the lock screen could not be asked: %s", error->message);
  if (confirmed)
    reenroll (self);
}

static void
on_reenroll (VibeosPressable *button, Window *self)
{
  if (self->confirming)
    return;
  /* someone else's voice must not replace the owner's: the PIN first, where the phone has one */
  if (!dictate_owner_has_secret ())
    {
      reenroll (self);
      return;
    }
  self->confirming = g_cancellable_new ();
  dictate_owner_confirm_async ("vibeos.Agent", self->confirming, on_reenroll_confirmed, g_object_ref (self->window));
}

static void
on_not_now (VibeosPressable *button, Window *self)
{
  self->refusals = 0;
  vibe_show (self);
}

/* --- G4: what can be said, by kind: only kinds whose tools are there and switched on; offline, the fixed commands
 * (dictate-offline.h) */

static const struct { const char *area, *title, *examples; } HELP[] = {
  { "access-calls", N_("Calls and messages"), N_("“Call Kim” · “Read my messages”") },
  { "access-alarms", N_("Time and alarms"), N_("“Wake me at 6:30” · “Timer, ten minutes”") },
  { "access-settings", N_("This phone"), N_("“Turn on Wi-Fi” · “How's the battery?”") },
  { "access-location", N_("Around me"), N_("“Take me home” · “What's the weather?”") },
};

static const struct { const char *title, *examples; } HELP_OFFLINE[] = {
  { N_("Calls and messages"), N_("“Call Kim” · “Read my messages”") },
  { N_("Time and alarms"), N_("“What time is it?” · “Timer, ten minutes”") },
  { N_("This phone"), N_("“Turn on Wi-Fi” · “How's the battery?”") },
  { N_("What I just did"), N_("“Undo” · “What did you just do?”") },
};

static GtkWidget *
help_group (const char *title, const char *examples)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *t = gtk_label_new (title), *e = gtk_label_new (examples);

  gtk_widget_add_css_class (box, "dictate-help-group");
  gtk_widget_add_css_class (t, "dictate-help-title");
  gtk_widget_add_css_class (e, "dictate-help-examples");
  gtk_label_set_xalign (GTK_LABEL (t), 0);
  gtk_label_set_xalign (GTK_LABEL (e), 0);
  gtk_label_set_wrap (GTK_LABEL (e), TRUE);
  gtk_box_append (GTK_BOX (box), t);
  gtk_box_append (GTK_BOX (box), e);
  return box;
}

static void
vibe_show_help (Window *self)
{
  DictateStage *stage = DICTATE_STAGE (self->stage);
  GtkWidget *groups;

  if (self->card)
    {
      Card *card = g_object_get_data (G_OBJECT (self->card), "dictate-card");

      /* a step that runs keeps its card on the screen: the help's line alone */
      if (!dictate_action_is_waiting (card->action))
        {
          dictate_stage_set_reply (stage, self->ex_reply->str);
          card_hint (self);
          return;
        }
      card_drop (self, "the user asked what they can say instead");
    }
  groups = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);

  gtk_widget_add_css_class (groups, "dictate-help");
  gtk_widget_set_valign (groups, GTK_ALIGN_CENTER);
  if (self->help_offline)
    for (guint i = 0; i < G_N_ELEMENTS (HELP_OFFLINE); i++)
      gtk_box_append (GTK_BOX (groups), help_group (_(HELP_OFFLINE[i].title), _(HELP_OFFLINE[i].examples)));
  else
    for (guint i = 0; i < G_N_ELEMENTS (HELP); i++)
      if (dictate_tools_area_has_tools (HELP[i].area) && g_settings_get_boolean (self->settings, HELP[i].area))
        gtk_box_append (GTK_BOX (groups), help_group (_(HELP[i].title), _(HELP[i].examples)));
  dictate_stage_clear_buttons (stage);
  dictate_stage_set_middle (stage, groups);
  dictate_orb_set_look (dictate_stage_get_orb (stage), DICTATE_ORB_REST, NULL);
  dictate_stage_set_who (stage, _("Vibe says"), FALSE);
  dictate_stage_set_reply (stage, self->ex_reply->str);
  dictate_stage_set_hint (stage, self->help_offline ? _("No connection · basic commands only")
                                                    : _("Tap anywhere and speak, or just try a command"));
}

/* the help asked for: on the screen, not asked of the model; its line spoken */
static void
vibe_help (Window *self, gboolean offline)
{
  self->help = TRUE;
  self->help_offline = offline;
  g_string_assign (self->ex_reply, offline ? _("Without my model, these still work.")
                                           : _("Here are some things you can say."));
  vibe_show_help (self);
  if (dictate_talk_get_speak (self->talk) && !self->ex_typed
      && dictate_talk_get_state (self->talk) == DICTATE_TALK_IDLE)
    {
      const char *language = dictate_engine_get_language (self->engine);
      /* Vision help: the chips can't be seen, so what they hold is said, and the keys after it (a11y-r3 §2) */
      g_autofree char *said = dictate_vision_help ()
                              ? g_strdup_printf ("%s %s %s",
                                                 dictate_offline_speech_line (language, DICTATE_SPEECH_HELP_KEYS),
                                                 dictate_offline_speech_line (language, DICTATE_SPEECH_HELP_LINE),
                                                 dictate_offline_speech_line (language, DICTATE_SPEECH_HELP_RINGS))
                              : g_strdup (self->ex_reply->str);

      self->answering = TRUE;
      dictate_talk_announce (self->talk, language, said);
    }
}

/* C4's "What can I do?" */
static void
on_what_can_i_do (VibeosPressable *button, Window *self)
{
  vibe_archive (self);
  /* TRANSLATORS: what the button asks Vibe, as if said */
  self->ex_said = g_strdup (C_("vibe asked", "What can I do?"));
  dictate_stage_set_said (DICTATE_STAGE (self->stage), self->ex_said);
  vibe_help (self, TRUE);
}

/* "What can I say?" said, and nothing else: answered on the phone */
static gboolean
asks_for_help (const char *said)
{
  /* TRANSLATORS: what a user says to hear what Vibe can do, alternatives separated by "|", lower case, without
   * punctuation; only the whole sentence counts */
  g_auto (GStrv) each = g_strsplit (_("what can i say|what can you do|what can i ask|help"), "|", -1);
  g_autofree char *down = g_utf8_strdown (said, -1);
  GString *bare = g_string_new (NULL);

  for (const char *c = down; *c; c = g_utf8_next_char (c))
    {
      gunichar u = g_utf8_get_char (c);

      if (g_unichar_isalnum (u) || u == ' ' || u == '\'')
        g_string_append_unichar (bare, u);
    }
  g_strstrip (bare->str);
  for (guint i = 0; each[i]; i++)
    if (!g_strcmp0 (bare->str, each[i]))
      {
        g_string_free (bare, TRUE);
        return TRUE;
      }
  g_string_free (bare, TRUE);
  return FALSE;
}

/* --- F3: in a call, Vibe's stage is the call's: who it is with, for how long, and Mute, Hold and Hang up, which
 * call_control does at once, as when said */

static void
call_info_thread (GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  /* the name is written, not said: asked without private mode's withholding */
  DictateToolContext ctx = { GPOINTER_TO_UINT (data), NULL, NULL, NULL, FALSE, FALSE };

  g_task_return_pointer (task, dictate_tools_run ("get_current_call", "{}", &ctx, 5000), g_free);
}

static void
on_call_info (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GtkWidget) window = data;
  Window *self = g_object_get_data (G_OBJECT (window), "dictate-window");
  GCancellable *cancellable = g_task_get_cancellable (G_TASK (result));
  g_autofree char *found = g_task_propagate_pointer (G_TASK (result), NULL);

  if (!self || g_cancellable_is_cancelled (cancellable) || !self->call_on)
    return;
  if (self->call_fetch == cancellable)
    g_clear_object (&self->call_fetch);
  g_free (self->call_info);
  self->call_info = g_steal_pointer (&found);
  vibe_show (self);
}

static void
call_fetch (Window *self)
{
  g_autoptr (GTask) task = NULL;

  if (self->call_fetch)
    g_cancellable_cancel (self->call_fetch);
  g_clear_object (&self->call_fetch);
  self->call_fetch = g_cancellable_new ();
  task = g_task_new (NULL, self->call_fetch, on_call_info, g_object_ref (self->window));
  g_task_set_task_data (task, GUINT_TO_POINTER (dictate_tools_areas (self->settings)), NULL);
  g_task_run_in_thread (task, call_info_thread);
}

/* what get_current_call says of the call going on: its name (a contact's; else what kind of number), its initials,
 * and how the phone is set for it */
typedef struct {
  char *name, *initials;
  gboolean muted, speaker, can_hold, read;
} CallInfo;

static void
call_info_parse (const char *found, CallInfo *info)
{
  g_autoptr (JsonNode) root = found ? json_from_string (found, NULL) : NULL;
  JsonObject *o = root && JSON_NODE_HOLDS_OBJECT (root) ? json_node_get_object (root) : NULL;
  JsonArray *calls = o && json_object_has_member (o, "calls") ? json_object_get_array_member (o, "calls") : NULL;
  GString *initials = g_string_new (NULL);

  memset (info, 0, sizeof *info);
  for (guint i = 0; calls && i < json_array_get_length (calls) && !info->name; i++)
    {
      JsonObject *c = json_array_get_object_element (calls, i);
      const char *state = c ? json_object_get_string_member_with_default (c, "state", "") : "";
      const char *with = c ? json_object_get_string_member_with_default (c, "with", NULL) : NULL;
      g_auto (GStrv) words = NULL;

      if (!c || g_str_has_prefix (state, "ringing") || !strcmp (state, "ending"))
        continue;
      if (!json_object_get_boolean_member_with_default (c, "in_contacts", FALSE) || !with)
        {
          info->name = g_strdup (json_object_get_boolean_member_with_default (c, "private_number", FALSE)
                                 ? _("Private number") : _("Unknown number"));
          continue;
        }
      info->name = g_strdup (with);
      words = g_strsplit_set (with, " -", -1);
      for (guint w = 0; words[w] && g_utf8_strlen (initials->str, -1) < 2; w++)
        if (*words[w] && g_unichar_isalpha (g_utf8_get_char (words[w])))
          g_string_append_unichar (initials, g_unichar_toupper (g_utf8_get_char (words[w])));
    }
  info->initials = g_string_free (initials, initials->len == 0);
  info->read = o != NULL;
  if (o)
    {
      info->muted = json_object_get_boolean_member_with_default (o, "microphone_muted", FALSE);
      info->speaker = json_object_get_boolean_member_with_default (o, "speaker_on", FALSE);
      info->can_hold = json_object_get_boolean_member_with_default (o, "can_hold", FALSE);
    }
}

/* the call's stage is the one on the screen: nothing else is going on */
static gboolean
call_showing (Window *self)
{
  return self->call_on && !self->ringing && !self->ex_said && !self->ex_reply->len && !self->card && !self->silence
         && !self->help && dictate_engine_get_state (self->engine) == DICTATE_IDLE
         && dictate_talk_get_state (self->talk) == DICTATE_TALK_IDLE;
}

/* "On a call · 02:41", "On hold", "Calling…" */
static char *
call_status (Window *self)
{
  if (self->call_state == DICTATE_CALL_DIALING || self->call_state == DICTATE_CALL_CONNECTING)
    return g_strdup (_("Calling…"));
  if (self->call_state == DICTATE_CALL_ONHOLD)
    return g_strdup (_("On hold"));
  if (self->call_connected > 0)
    {
      gint64 s = MAX (0, (g_get_real_time () / 1000 - self->call_connected) / 1000);
      g_autofree char *length = s >= 3600 ? g_strdup_printf ("%d:%02d:%02d", (int) (s / 3600), (int) (s / 60 % 60),
                                                             (int) (s % 60))
                                          : g_strdup_printf ("%02d:%02d", (int) (s / 60), (int) (s % 60));

      /* TRANSLATORS: over the name of whom the call is with; %s is how long it has gone on: 02:41 or 1:02:41 */
      return g_strdup_printf (_("On a call · %s"), length);
    }
  return g_strdup (_("On a call"));
}

/* the call's line, by the second: over the call's stage, or in the banner over an exchange */
static gboolean
call_tick (gpointer data)
{
  Window *self = data;
  g_autofree char *status = NULL;

  if (!self->call_on)
    {
      self->call_tick_id = 0;
      return G_SOURCE_REMOVE;
    }
  status = call_status (self);
  if (call_showing (self))
    dictate_stage_set_who (DICTATE_STAGE (self->stage), status, FALSE);
  else if (self->call_banner_text)
    gtk_label_set_text (GTK_LABEL (self->call_banner_text), status);
  return G_SOURCE_CONTINUE;
}

static void
on_call_control_done (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GtkWidget) window = data;
  Window *self = g_object_get_data (G_OBJECT (window), "dictate-window");
  g_autofree char *outcome = g_task_propagate_pointer (G_TASK (result), NULL);

  /* how the phone is set for the call now (muted, on hold); the banner is built again either way, its pressed button
   * pressable again */
  if (self && self->call_on)
    {
      g_clear_pointer (&self->call_banner_key, g_free);
      call_fetch (self);
    }
}

typedef struct {
  guint32 areas;
  char *arguments;
} CallControl;

static void
call_control_free (gpointer data)
{
  CallControl *c = data;

  g_free (c->arguments);
  g_free (c);
}

static void
call_control_thread (GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  CallControl *c = data;
  DictateToolContext ctx = { c->areas, NULL, NULL, NULL, FALSE, FALSE };

  g_task_return_pointer (task, dictate_tools_run ("call_control", c->arguments, &ctx, 5000), g_free);
}

static void
on_call_control (GtkWidget *button, Window *self)
{
  CallControl *c = g_new0 (CallControl, 1);
  g_autoptr (GTask) task = g_task_new (NULL, NULL, on_call_control_done, g_object_ref (self->window));

  c->areas = dictate_tools_areas (self->settings);
  c->arguments = g_strdup_printf ("{\"action\":\"%s\"}", (const char *) g_object_get_data (G_OBJECT (button),
                                                                                         "dictate-call-action"));
  g_task_set_task_data (task, c, call_control_free);
  g_task_run_in_thread (task, call_control_thread);
  gtk_widget_set_sensitive (GTK_WIDGET (button), FALSE);
}

static void
call_control_button (Window *self, const char *label, DictateStageButtonKind kind, const char *action)
{
  GtkWidget *button = dictate_stage_add_button (DICTATE_STAGE (self->stage), label, kind);

  g_object_set_data (G_OBJECT (button), "dictate-call-action", (gpointer) action);
  g_signal_connect (button, "clicked", G_CALLBACK (on_call_control), self);
}

static void
vibe_show_call (Window *self)
{
  DictateStage *stage = DICTATE_STAGE (self->stage);
  CallInfo info;

  call_info_parse (self->call_info, &info);
  dictate_orb_set_look (dictate_stage_get_orb (stage), DICTATE_ORB_CALLER, info.initials);
  dictate_stage_set_text (stage, info.name ? info.name : "",
                          !info.read ? NULL : info.speaker ? _("Speaker is on.") : NULL);
  dictate_stage_clear_buttons (stage);
  if (info.read)
    {
      call_control_button (self, info.muted ? _("Unmute") : _("Mute"), DICTATE_STAGE_BUTTON,
                           info.muted ? "unmute" : "mute");
      if (info.can_hold && self->call_state != DICTATE_CALL_DIALING && self->call_state != DICTATE_CALL_CONNECTING)
        call_control_button (self, self->call_state == DICTATE_CALL_ONHOLD ? _("Resume") : _("Hold"),
                             DICTATE_STAGE_BUTTON, self->call_state == DICTATE_CALL_ONHOLD ? "resume" : "hold");
    }
  call_control_button (self, _("Hang up"), DICTATE_STAGE_BUTTON_DANGER, "hang_up");
  dictate_stage_set_hint (stage, info.can_hold ? _("Tap anywhere and say “mute”, “hold”, “speaker” or “hang up”")
                                               : _("Tap anywhere and say “mute”, “speaker” or “hang up”"));
  call_tick (self);
  g_free (info.name);
  g_free (info.initials);
}

/* a small button of the banner, doing what call_control does: every app's tonal button, Hang up in the error
 * colours */
static GtkWidget *
call_banner_button (Window *self, const char *label, const char *css, const char *action)
{
  GtkWidget *text = gtk_label_new (label), *button = gtk_button_new ();

  gtk_label_set_ellipsize (GTK_LABEL (text), PANGO_ELLIPSIZE_END);
  gtk_button_set_child (GTK_BUTTON (button), text);
  gtk_widget_add_css_class (button, "vibeos-tonal-button");
  if (css)
    gtk_widget_add_css_class (button, css);
  gtk_widget_set_focus_on_click (button, FALSE);
  gtk_widget_set_hexpand (button, TRUE);
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  g_object_set_data (G_OBJECT (button), "dictate-call-action", (gpointer) action);
  g_signal_connect (button, "clicked", G_CALLBACK (on_call_control), self);
  return button;
}

/* F3 over an exchange: while something is asked or answered in a call, the call stays on top, under the bar: who it
 * is with, how long, and Mute, Hold and Hang up; the exchange is under it. Over the call's own stage, none */
static void
call_banner_update (Window *self)
{
  DictateStage *stage = DICTATE_STAGE (self->stage);
  GtkWidget *banner, *row, *name;
  g_autofree char *status = NULL, *key = NULL;
  CallInfo info;

  if (!self->call_on || self->ringing || call_showing (self))
    {
      dictate_stage_set_banner (stage, NULL);
      g_clear_pointer (&self->call_banner_key, g_free);
      return;
    }
  call_info_parse (self->call_info, &info);
  key = g_strdup_printf ("%s|%d|%d|%d|%d|%d", info.name ? info.name : "", info.read, info.muted, info.can_hold,
                         self->call_state, self->call_banner != NULL);
  if (self->call_banner && !g_strcmp0 (key, self->call_banner_key))
    {
      g_free (info.name);
      g_free (info.initials);
      return;
    }
  g_free (self->call_banner_key);
  self->call_banner_key = g_steal_pointer (&key);
  banner = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_add_css_class (banner, "dictate-call-banner");
  /* TRANSLATORS: over a call whose person has no name to show (a noun) */
  name = gtk_label_new (info.name ? info.name : C_("name of a call with no contact", "Call"));
  gtk_widget_add_css_class (name, "dictate-call-banner-name");
  gtk_label_set_xalign (GTK_LABEL (name), 0);
  gtk_label_set_ellipsize (GTK_LABEL (name), PANGO_ELLIPSIZE_END);
  status = call_status (self);
  row = gtk_label_new (status);
  gtk_widget_add_css_class (row, "dictate-call-banner-status");
  gtk_label_set_xalign (GTK_LABEL (row), 0);
  {
    GtkWidget *top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);

    gtk_widget_set_hexpand (name, TRUE);
    gtk_box_append (GTK_BOX (top), name);
    gtk_box_append (GTK_BOX (top), row);
    gtk_box_append (GTK_BOX (banner), top);
  }
  row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_box_set_homogeneous (GTK_BOX (row), TRUE);
  if (info.read)
    {
      gtk_box_append (GTK_BOX (row), call_banner_button (self, info.muted ? _("Unmute") : _("Mute"), NULL,
                                                         info.muted ? "unmute" : "mute"));
      if (info.can_hold && self->call_state != DICTATE_CALL_DIALING && self->call_state != DICTATE_CALL_CONNECTING)
        gtk_box_append (GTK_BOX (row),
                        call_banner_button (self, self->call_state == DICTATE_CALL_ONHOLD ? _("Resume") : _("Hold"),
                                            NULL, self->call_state == DICTATE_CALL_ONHOLD ? "resume" : "hold"));
    }
  gtk_box_append (GTK_BOX (row), call_banner_button (self, _("Hang up"), "dictate-call-banner-danger", "hang_up"));
  gtk_box_append (GTK_BOX (banner), row);
  dictate_stage_set_banner (stage, banner);
  g_set_weak_pointer (&self->call_banner, banner);
  g_set_weak_pointer (&self->call_banner_text, gtk_widget_get_last_child (gtk_widget_get_first_child (banner)));
  g_free (info.name);
  g_free (info.initials);
}

/* B1: the day's greeting and date, as the clock has them */
static void
vibe_show_idle (Window *self)
{
  DictateStage *stage = DICTATE_STAGE (self->stage);
  g_autoptr (GDateTime) now = g_date_time_new_now_local ();
  int hour = g_date_time_get_hour (now);
  /* TRANSLATORS: the date under Vibe's greeting, a g_date_time_format () string: "Tuesday 24 November" */
  g_autofree char *date = g_date_time_format (now, _("%A %e %B"));
  g_autofree char *quiet = g_settings_get_string (self->settings, "quiet-hours");

  if (call_showing (self))
    {
      vibe_show_call (self);
      return;
    }
  dictate_orb_set_look (dictate_stage_get_orb (stage), DICTATE_ORB_REST, NULL);
  dictate_stage_clear_buttons (stage);
  dictate_stage_set_hint (stage, _("Tap anywhere and speak"));
  if (dictate_calls_quiet_now (self->settings))
    {
      /* C6: quiet hours, until their end */
      const char *dash = strchr (quiet, '-');
      /* TRANSLATORS: over "I'm keeping quiet."; %s is when the quiet hours end: 07:00 */
      g_autofree char *who = g_strdup_printf (_("Quiet hours · until %s"), dash ? dash + 1 : "");
      gboolean calls = dictate_setting_on (self->settings, "announce-calls")
                       && g_settings_get_boolean (self->settings, "quiet-calls");

      dictate_orb_set_look (dictate_stage_get_orb (stage), DICTATE_ORB_DIM, NULL);
      dictate_stage_set_who (stage, who, FALSE);
      dictate_stage_set_text (stage, _("I'm keeping quiet."),
                              calls ? _("I won't speak or play sounds on my own. Calls are still announced. Ask me "
                                        "anything and I'll answer.")
                                    : _("I won't speak or play sounds on my own. Ask me anything and I'll answer."));
      return;
    }
  dictate_stage_set_who (stage, NULL, FALSE);
  dictate_stage_set_text (stage, hour < 5 || hour >= 18 ? _("Good evening.")
                                 : hour < 12 ? _("Good morning.") : _("Good afternoon."),
                          g_strstrip (date));
}

/* a11y-r3 item 13 (ui-r3-settings.md §3): Vision help's colour band and frame, from what the window shows now;
 * the first that applies: a call ringing, listening, not done, waiting for the user, done, working or speaking (in
 * the subject's colour), idle */
static void colours_note (Window *self, VibeBandColour colour, gboolean quiet);

static void
band_update (Window *self)
{
  static const VibeBandColour SUBJECTS[] = {
    [DICTATE_SUBJECT_NONE] = VIBE_BAND_NEUTRAL, [DICTATE_SUBJECT_CALLS] = VIBE_BAND_CALLS,
    [DICTATE_SUBJECT_MESSAGES] = VIBE_BAND_MESSAGES, [DICTATE_SUBJECT_TIME] = VIBE_BAND_TIME,
  };
  DictateStage *stage = DICTATE_STAGE (self->stage);
  DictateState state = dictate_engine_get_state (self->engine);
  DictateTalkState talk = dictate_talk_get_state (self->talk);
  Card *card = self->card ? g_object_get_data (G_OBJECT (self->card), "dictate-card") : NULL;
  gboolean waiting = card && dictate_action_is_waiting (card->action);
  gboolean front = gtk_window_is_active (GTK_WINDOW (self->window));
  VibeBandColour colour, subject = SUBJECTS[self->ex_subject];
  const char *icon, *word, *line2 = NULL;
  g_autofree char *said_line = NULL;
  gboolean dashed = FALSE;
  VibeFaceMotion motion = VIBE_FACE_STILL;

  face_sync (self);
  if (self->lesson && vibe_lesson_set_paused (self->lesson, lesson_paused (self)))
    {
      sync_volume_keys (self);
      /* paused long (the phone locked by power once, another app): the lesson ends rather than waits for ever, but
       * not for a call (a11y-r8 round 2) */
      g_clear_handle_id (&self->lesson_pause_id, g_source_remove);
      if (vibe_lesson_get_paused (self->lesson))
        self->lesson_pause_id = g_timeout_add_seconds (2 * 60, lesson_pause_over, self);
    }
  if (!dictate_vision_help ())
    {
      dictate_stage_set_band (stage, FALSE, VIBE_BAND_NEUTRAL, NULL, NULL, NULL, FALSE);
      return;
    }
  if (card && dictate_tools_subject (dictate_action_get_tool (card->action)))
    subject = SUBJECTS[dictate_tools_subject (dictate_action_get_tool (card->action))];
  if (self->ringing)
    {
      colour = VIBE_BAND_CALLS, icon = "vibe-band-call-symbolic";
      /* TRANSLATORS: Vision help's colour band, a call ringing */
      word = _("Incoming call");
      line2 = _("Say answer or decline");
    }
  else if (state == DICTATE_STARTING || state == DICTATE_LISTENING || state == DICTATE_STOPPING)
    {
      colour = VIBE_BAND_LISTENING, icon = "dictate-mic-symbolic";
      /* TRANSLATORS: Vision help's colour band: the microphone is open */
      word = _("Listening");
      /* TRANSLATORS: Vision help's face, under "Listening" */
      line2 = _("Say what you need");
      motion = VIBE_FACE_BREATHE;
    }
  else if (self->ex_refused || self->reply_failed || self->silence)
    {
      colour = VIBE_BAND_NOT_DONE, icon = "dictate-close-symbolic";
      /* TRANSLATORS: Vision help's colour band */
      word = self->silence ? _("Didn't hear") : _("Not done");
      motion = VIBE_FACE_PULSE;
    }
  else if (waiting)
    {
      colour = subject != VIBE_BAND_NEUTRAL ? subject : VIBE_BAND_WAITING, icon = "vibe-band-keys-symbolic";
      /* TRANSLATORS: Vision help's colour band: a card waits for the user's yes or no */
      word = _("Waiting for you");
      if (!front)
        {
          g_autofree char *verb = g_utf8_strdown (dictate_action_get_button (card->action), -1);

          /* the card's own verb, as its read-back says it (ui-r4 P1-3) */
          g_free (said_line), said_line = g_strdup_printf (_("Say “%s”, or “cancel”."), verb);
          line2 = said_line;
        }
      else
        line2 = dictate_action_get_keys (card->action) ? dictate_action_get_keys (card->action)
                : _("Press volume up to do it, or volume down to cancel.");
      dashed = TRUE;
      colours_note (self, VIBE_BAND_WAITING, FALSE);
    }
  else if (self->ex_done && talk == DICTATE_TALK_IDLE)
    {
      colour = VIBE_BAND_DONE, icon = "dictate-check-symbolic";
      /* TRANSLATORS: Vision help's colour band */
      word = _("Done");
      motion = VIBE_FACE_PULSE;
    }
  else if (talk == DICTATE_TALK_THINKING)
    {
      colour = subject != VIBE_BAND_NEUTRAL ? subject : VIBE_BAND_WORKING, icon = "vibe-band-working-symbolic";
      /* TRANSLATORS: Vision help's colour band */
      word = _("Working");
      /* TRANSLATORS: Vision help's face, under "Working" */
      line2 = _("One moment");
      motion = VIBE_FACE_SWEEP;
    }
  else if (talk == DICTATE_TALK_SPEAKING && self->announce_subject == DICTATE_SUBJECT_MESSAGES)
    {
      /* a new text said: orange, not violet (ui-r4 P1-1) */
      colour = VIBE_BAND_MESSAGES, icon = "vibe-band-message-symbolic";
      word = _("New message");
      line2 = front && message_keys (self) ? _("Press volume up to hear it") : _("Say read it to hear it");
      motion = VIBE_FACE_PULSE;
    }
  else if (talk == DICTATE_TALK_SPEAKING && self->announce_subject == DICTATE_SUBJECT_CALLS)
    {
      colour = VIBE_BAND_CALLS, icon = "vibe-band-call-symbolic";
      /* TRANSLATORS: Vision help's colour band, while a missed call is said */
      word = _("Missed call");
      line2 = _("Press the power button once to stop me");
      motion = VIBE_FACE_PULSE;
    }
  else if (talk == DICTATE_TALK_SPEAKING)
    {
      colour = subject != VIBE_BAND_NEUTRAL ? subject : VIBE_BAND_SPEAKING, icon = "dictate-speak-symbolic";
      /* TRANSLATORS: Vision help's colour band */
      word = _("Speaking");
      line2 = _("Press the power button once to stop me");
      motion = VIBE_FACE_SPEAK;
    }
  else if (self->call_on)
    {
      colour = VIBE_BAND_CALLS, icon = "vibe-band-call-symbolic";
      /* TRANSLATORS: Vision help's colour band and face: a call is going on */
      word = _("In a call");
      /* TRANSLATORS: Vision help's face, under "In a call" */
      line2 = _("Press the power button once to hang up");
    }
  else if (message_waiting (self))
    {
      colour = VIBE_BAND_MESSAGES, icon = "vibe-band-message-symbolic";
      /* TRANSLATORS: Vision help's colour band */
      word = _("New message");
      line2 = front && message_keys (self) ? _("Press volume up to hear it") : _("Say read it to hear it");
    }
  else if (dictate_calls_quiet_now (self->settings))
    {
      colour = VIBE_BAND_NEUTRAL, icon = "vibe-band-quiet-symbolic";
      /* TRANSLATORS: Vision help's colour band */
      word = _("Quiet hours");
      /* TRANSLATORS: Vision help's face, under "Quiet hours": Vibe says nothing unasked */
      line2 = _("I won't speak on my own");
    }
  else if (self->reply_flags & DICTATE_REPLY_OFFLINE)
    {
      colour = VIBE_BAND_NEUTRAL, icon = "vibe-band-offline-symbolic";
      /* TRANSLATORS: Vision help's colour band: no connection to the model */
      word = _("Offline");
      /* TRANSLATORS: Vision help's face, under "Offline": what still works without the network */
      line2 = _("Time, alarms, calls and texts still work");
    }
  else
    {
      colour = VIBE_BAND_NEUTRAL, icon = "dictate-mic-symbolic";
      /* TRANSLATORS: Vision help's colour band: Vibe waits to be talked to */
      word = _("Ready");
      /* TRANSLATORS: Vision help's face, under "Ready": the face itself is tapped to talk */
      line2 = _("Tap the screen, or press power twice, to talk");
    }
  dictate_stage_set_band (stage, TRUE, colour, icon, word, line2, dashed);
  face_update (self, colour, icon, word, line2, dashed, motion, waiting ? card : NULL);
  /* the colours after an exchange (done, not done, ready) are the quiet ones, when the new ones are named */
  colours_note (self, colour, colour == VIBE_BAND_DONE || colour == VIBE_BAND_NOT_DONE
                              || colour == VIBE_BAND_NEUTRAL);
}

/* --- a11y-redesign-r7 F1, F2: Vision help's face, and what holding it says */

static void probe_sync (Window *self);

/* the face in Vision help, unless a helper asked for the stage */
static void
face_sync (Window *self)
{
  gboolean face = dictate_vision_help () && !self->helper_id;

  if (!self->views)
    return;
  gtk_stack_set_visible_child (GTK_STACK (self->views), face ? self->face : self->stage);
  /* the face has the whole screen (its own time and battery in place of the status bar); a window already in full
   * screen by the user's choice stays so after it */
  if (face && !self->face_full && !gtk_window_is_fullscreen (GTK_WINDOW (self->window)))
    {
      self->face_full = TRUE;
      gtk_window_fullscreen (GTK_WINDOW (self->window));
    }
  else if (!face && self->face_full)
    {
      self->face_full = FALSE;
      gtk_window_unfullscreen (GTK_WINDOW (self->window));
    }
  /* a decision set again when the face comes back: its first 500 ms take no tap again */
  if (!face)
    g_clear_pointer (&self->face_decision, g_free);
  probe_sync (self);
}

static void
face_update (Window *self, VibeBandColour colour, const char *icon, const char *word, const char *line2,
             gboolean dashed, VibeFaceMotion motion, Card *card)
{
  VibeFace *face = VIBE_FACE (self->face);
  g_autofree char *summary = NULL, *yes_word = NULL, *yes_line2 = NULL, *key = NULL;
  const char *no_word = NULL, *no_line2 = NULL;

  if (!face)
    return;
  vibe_face_set_state (face, colour, icon, word, line2, dashed, motion);
  /* the face's text: Vibe's own line (the status) or the whole reply, scrolled there when it is long */
  if (self->face_spoken)
    vibe_face_set_said (face, self->face_spoken);
  else if (self->ex_reply->len)
    vibe_face_set_said (face, self->ex_reply->str);
  else
    vibe_face_set_said (face, NULL);

  if (card)
    {
      /* the card as its rows say it ("Anna Weber, mobile", "“I'm late”"): the 3 lines are for what it will do, the
       * yes half says the verb; a card of one row ("Call", "Anna, mobile") keeps its title (a11y-r8 P2-13) */
      const char *const *lines = dictate_action_get_lines (card->action);
      const char *go = dictate_action_get_button (card->action);
      g_autofree char *verb = g_utf8_strdown (go, -1);
      GString *text = g_string_new (NULL);

      if (!lines || !lines[0] || !lines[1])
        g_string_append (text, dictate_action_get_title (card->action));
      for (guint i = 0; lines && lines[i]; i++)
        g_string_append_printf (text, "%s%s", text->len ? "\n" : "", lines[i]);
      summary = g_string_free (text, FALSE);
      yes_word = g_strdup_printf (_("%s · Vol +"), go);
      yes_line2 = g_strdup_printf (_("Volume up, or say %s"), verb);
      no_word = _("Cancel · Vol −");
      no_line2 = _("Volume down, or say cancel");
    }
  else if (message_keys (self) && self->message_who && gtk_window_is_active (GTK_WINDOW (self->window)))
    {
      /* TRANSLATORS: Vision help's face, a new text offered; %s who it is from */
      summary = g_strdup_printf (_("New message\n%s"), self->message_who);
      /* TRANSLATORS: Vision help's face: the half that reads a new text, and its volume key */
      yes_word = g_strdup (_("Hear it · Vol +"));
      /* TRANSLATORS: Vision help's face, under "Hear it · Vol +" */
      yes_line2 = g_strdup (_("Volume up, or say read it"));
      /* TRANSLATORS: Vision help's face: the half that leaves a new text for later */
      no_word = _("Later · Vol −");
      /* TRANSLATORS: Vision help's face, under "Later · Vol −" */
      no_line2 = _("Volume down");
    }
  else if (vibe_lesson_get_split (self->lesson))
    {
      const VibeLessonSplit *split = vibe_lesson_get_split (self->lesson);

      summary = g_strdup (split->summary);
      yes_word = g_strdup (split->yes_word);
      yes_line2 = g_strdup (split->yes_line2);
      no_word = split->no_word;
      no_line2 = split->no_line2;
    }
  if (!summary)
    {
      if (vibe_face_has_decision (face))
        vibe_face_clear_decision (face);
      g_clear_pointer (&self->face_decision, g_free);
      return;
    }
  key = g_strdup_printf ("%d\n%s\n%s", colour, summary, yes_word);
  if (!g_strcmp0 (key, self->face_decision))
    return;
  g_free (self->face_decision);
  self->face_decision = g_steal_pointer (&key);
  vibe_face_set_decision (face, summary, card ? colour : self->lesson ? VIBE_BAND_WAITING : VIBE_BAND_MESSAGES,
                          card || self->lesson ? "dictate-check-symbolic" : "vibe-band-message-symbolic", yes_word,
                          yes_line2, no_word, no_line2);
}

/* a line of Vibe's own, asked from the face: whatever is said or heard stops first (no listening again after it),
 * and the line stays under the field */
/* `lesson_own`: said for the lesson (a half's hint in its practice, the status its hold step asked for), which does
 * not pause it (a11y-r8 round 2) */
static void
face_say_full (Window *self, const char *text, gboolean lesson_own)
{
  /* what it cuts is not the end of a lesson's line */
  self->face_saying = TRUE;
  talk_quiet (self, TRUE);
  self->stopping_reply = TRUE;
  dictate_talk_stop (self->talk);
  self->stopping_reply = FALSE;
  self->face_saying = FALSE;
  if (self->lesson)
    vibe_lesson_status_said (self->lesson);
  g_free (self->face_spoken);
  self->face_spoken = g_strdup (text);
  /* asked for: no colour named after it */
  self->quiet_spent = TRUE;
  self->lesson_speaking = lesson_own && self->lesson;
  if (!dictate_talk_announce (self->talk, dictate_engine_get_language (self->engine), text))
    vibeos_snackbar_show (self->snackbar, _("The answer could not be played"), NULL, NULL, NULL,
                          VIBEOS_SNACKBAR_LONG);
  band_update (self);
}

static void
face_say (Window *self, const char *text)
{
  gboolean lesson_own = self->lesson_status;

  self->lesson_status = FALSE;
  face_say_full (self, text, lesson_own);
}

/* the time as it is said: the 12-hour clock where the phone shows one */
static char *
time_spoken (void)
{
  GSettingsSchemaSource *source = g_settings_schema_source_get_default ();
  g_autoptr (GSettingsSchema) schema = source ? g_settings_schema_source_lookup (source, "org.gnome.desktop.interface",
                                                                                 TRUE)
                                              : NULL;
  g_autoptr (GDateTime) now = g_date_time_new_now_local ();
  gboolean twelve = FALSE;
  char *text;

  if (schema && g_settings_schema_has_key (schema, "clock-format"))
    {
      g_autoptr (GSettings) iface = g_settings_new ("org.gnome.desktop.interface");
      g_autofree char *format = g_settings_get_string (iface, "clock-format");

      twelve = g_str_equal (format, "12h");
    }
  text = g_date_time_format (now, twelve ? "%l:%M %p" : "%H:%M");
  return g_strchug (text);
}

typedef struct {
  gboolean calls, messages;     /* Vibe's access switches */
  int missed, unread;
} StatusCounts;

static void
status_counts_thread (GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  StatusCounts *counts = data;

  dictate_tools_count_missed (counts->calls, counts->messages, &counts->missed, &counts->unread);
  g_task_return_boolean (task, TRUE);
}

/* "Ready. It's 3:40. Battery 52 percent. New messages: 2. Press the power button twice to talk." No names: a locked
 * phone says the same */
static void
on_status_counts (GObject *source, GAsyncResult *result, gpointer data)
{
  GTask *task = G_TASK (result);
  Window *self = data;
  StatusCounts *counts = g_task_get_task_data (task);
  const char *language;
  g_autoptr (GString) text = NULL;
  g_autofree char *time = NULL;
  int percent;
  gboolean charging;

  if (g_cancellable_is_cancelled (g_task_get_cancellable (task)))
    return;
  g_clear_object (&self->status_fetch);
  /* a call rang or the user began to talk while the counts were read: the status is not said over them */
  if (self->ringing || self->call_on || self->announcing || user_turn (self))
    {
      self->lesson_status = FALSE;
      return;
    }
  language = dictate_engine_get_language (self->engine);
  time = time_spoken ();
  text = g_string_new (dictate_offline_status_line (language, DICTATE_STATUS_READY));
  g_string_append_c (text, ' ');
  if (vibe_face_get_battery (VIBE_FACE (self->face), &percent, &charging))
    g_string_append_printf (text, dictate_offline_status_line (language, charging ? DICTATE_STATUS_TIME_BATTERY_CHARGING
                                                                                  : DICTATE_STATUS_TIME_BATTERY),
                            time, percent);
  else
    g_string_append_printf (text, dictate_offline_status_line (language, DICTATE_STATUS_TIME_ONLY), time);
  if (counts->unread > 0)
    {
      g_string_append_c (text, ' ');
      g_string_append_printf (text, dictate_offline_status_line (language, DICTATE_STATUS_MESSAGES), counts->unread);
    }
  if (counts->missed > 0)
    {
      g_string_append_c (text, ' ');
      g_string_append_printf (text, dictate_offline_status_line (language, DICTATE_STATUS_MISSED), counts->missed);
    }
  if (dictate_calls_quiet_now (self->settings))
    {
      g_string_append_printf (text, " %s", dictate_offline_status_line (language, DICTATE_STATUS_QUIET_HOURS));
      if (dictate_setting_on (self->settings, "quiet-calls"))
        g_string_append_printf (text, " %s", dictate_offline_status_line (language, DICTATE_STATUS_QUIET_CALLS));
    }
  if ((self->reply_flags & DICTATE_REPLY_OFFLINE) || !dictate_env_online (self->env))
    g_string_append_printf (text, " %s", dictate_offline_status_line (language, DICTATE_STATUS_OFFLINE));
  g_string_append_printf (text, " %s", dictate_offline_status_line (language, DICTATE_STATUS_TALK_HINT));
  g_message ("window: the status said (%d unread, %d missed)", counts->unread, counts->missed);
  face_say (self, text->str);
}

/* what's happening, and what can be done now (a11y-redesign-r7 §2.8, §7.3): the face held, or "what's happening" */
static void
face_status (Window *self)
{
  Card *card = self->card ? g_object_get_data (G_OBJECT (self->card), "dictate-card") : NULL;
  const char *language = dictate_engine_get_language (self->engine);
  StatusCounts *counts;
  GTask *task;

  /* listening: the face and its sound say so, and the words would go into the microphone */
  if (dictate_engine_get_state (self->engine) != DICTATE_IDLE)
    return;
  g_message ("window: the status asked");
  if (self->ringing && self->ringing_found)
    {
      g_autofree char *call = dictate_calls_announce_text (language, self->ringing_found);

      if (call)
        {
          face_say (self, call);
          return;
        }
    }
  if (self->call_on)
    {
      face_say (self, dictate_offline_status_line (language, DICTATE_STATUS_IN_CALL));
      return;
    }
  /* the card again, its keys armed again by the read-back's end */
  if (card && dictate_action_is_waiting (card->action))
    {
      read_back (self, card);
      return;
    }
  if (message_keys (self) && self->message_who)
    {
      g_autofree char *line = g_strdup_printf (dictate_offline_message_line (language, DICTATE_MESSAGE_NEW_KEYS),
                                               self->message_who);

      face_say (self, line);
      return;
    }
  /* a reply still being thought: words now would end it; the tick says Vibe works */
  if (dictate_talk_get_state (self->talk) == DICTATE_TALK_THINKING)
    {
      dictate_cue_play (self->settings, DICTATE_CUE_TICK);
      return;
    }
  if (self->status_fetch)
    g_cancellable_cancel (self->status_fetch);
  g_clear_object (&self->status_fetch);
  self->status_fetch = g_cancellable_new ();
  counts = g_new0 (StatusCounts, 1);
  counts->calls = dictate_setting_on (self->settings, "access-calls");
  counts->messages = dictate_setting_on (self->settings, "access-messages");
  task = g_task_new (NULL, self->status_fetch, on_status_counts, self);
  g_task_set_task_data (task, counts, g_free);
  g_task_run_in_thread (task, status_counts_thread);
  g_object_unref (task);
}

/* a page over the face (Settings, from two fingers): a tap or a hold still finishing on the face below is not one
 * (GTK restarts the face's drag when one of two fingers lifts first: a11y-r9 P2-1) */
static gboolean
face_covered (Window *self)
{
  return self->pages && vibeos_page_stack_get_depth (VIBEOS_PAGE_STACK (self->pages)) > 1;
}

static void
on_face_talk (Window *self)
{
  if (face_covered (self))
    return;
  if (dictate_talk_get_state (self->talk) != DICTATE_TALK_IDLE)
    vibe_lesson_stopping (self->lesson);
  on_stage_tapped (DICTATE_STAGE (self->stage), self);
}

/* one tap on a half: what it does, said; the double tap does it (the face shows it pressed meanwhile) */
static void
on_face_half_tapped (VibeFace *face, gboolean yes, Window *self)
{
  Card *card = self->card ? g_object_get_data (G_OBJECT (self->card), "dictate-card") : NULL;
  g_autofree char *line = NULL;

  /* the read-back goes on: the keys and the halves act from its end */
  if (self->reading_back)
    return;
  if (card && dictate_action_is_waiting (card->action))
    /* TRANSLATORS: Vision help's face, one tap on the half that does a card; %s its button's word ("Send") */
    line = yes ? g_strdup_printf (_("%s. Double tap, or press volume up."), dictate_action_get_button (card->action))
               /* TRANSLATORS: Vision help's face, one tap on the half that cancels a card */
               : g_strdup (_("Cancel. Double tap, or press volume down."));
  else if (message_keys (self))
    /* TRANSLATORS: Vision help's face, one tap on a half of a new text's offer */
    line = g_strdup (yes ? _("Hear it. Double tap, or press volume up.")
                         : _("Later. Double tap, or press volume down."));
  else if (vibe_lesson_get_split (self->lesson))
    {
      const VibeLessonSplit *split = vibe_lesson_get_split (self->lesson);

      /* TRANSLATORS: Vision help's lesson, one tap on a half of its practice or question; %s that half's word
       * ("Send", "Yes", "No") */
      line = yes ? g_strdup_printf (_("%s. Double tap, or press volume up."), split->yes_verb)
                 : g_strdup_printf (_("%s. Double tap, or press volume down."), split->no_verb);
      /* the lesson's own hint: its double tap still reaches it */
      face_say_full (self, line, TRUE);
      return;
    }
  if (line)
    face_say (self, line);
}

/* the deliberate double tap on a half: as the volume key, with all its checks (the read-back heard first) */
static void
on_face_choose (VibeFace *face, gboolean yes, Window *self)
{
  g_message ("window: a half of the face chosen: %s", yes ? "yes" : "no");
  vibe_window_volume_key (self->window, yes ? 1 : -1);
}

static void
on_face_summary (Window *self)
{
  Card *card = self->card ? g_object_get_data (G_OBJECT (self->card), "dictate-card") : NULL;

  if (card && dictate_action_is_waiting (card->action))
    read_back (self, card);
  else
    face_status (self);
}

static gboolean
helper_over (gpointer data)
{
  Window *self = data;

  self->helper_id = 0;
  g_message ("window: the helper's 2 minutes are over: the face again");
  band_update (self);
  return G_SOURCE_REMOVE;
}

/* a notice with a button stays long enough to reach the button, by touch or by a screen reader's swipes */
#define ACTION_NOTICE_MS 6000

/* the snackbar's "Back to the face": the helper done before the 2 minutes are (normal-r1 P2-12) */
static void
on_helper_back (gpointer data)
{
  Window *self = data;

  g_message ("window: the helper went back to the face");
  face_home (self);
}

/* a touch or a key in the helper's view: the 2 minutes start again, so it is never taken away mid-task (normal-r1
 * P2-12) */
static gboolean
on_helper_touch (GtkEventControllerLegacy *legacy, GdkEvent *event, Window *self)
{
  GdkEventType type = gdk_event_get_event_type (event);

  if (self->helper_id && (type == GDK_BUTTON_PRESS || type == GDK_TOUCH_BEGIN || type == GDK_KEY_PRESS))
    {
      g_source_remove (self->helper_id);
      self->helper_id = g_timeout_add_seconds (2 * 60, helper_over, self);
    }
  return FALSE;
}

/* the corner's double tap: a sighted helper sees the conversation and its buttons for 2 minutes */
static void
on_face_helper (Window *self)
{
  g_clear_handle_id (&self->helper_id, g_source_remove);
  self->helper_id = g_timeout_add_seconds (2 * 60, helper_over, self);
  g_message ("window: the face's corner: the normal view for a helper, 2 minutes");
  /* said too: a double tap there by chance is not a silent change of screen (a11y-r8 P2-14) */
  /* TRANSLATORS: said when a helper opens Vibe's normal view from Vision help's face */
  face_say (self, _("The normal view, for a helper, for 2 minutes. Say go home to come back."));
  /* TRANSLATORS: a notice when a helper opens Vibe's normal view from Vision help's face; its 2 minutes start again
   * with each touch */
  vibeos_snackbar_show (self->snackbar, _("The normal view, for 2 minutes after the last touch"),
                        /* TRANSLATORS: the button on that notice, back to Vision help's face at once */
                        _("Back to the face"), on_helper_back, self, ACTION_NOTICE_MS);
}

/* Two fingers tapped on the face: a screen reader's pause and resume. Vibe speaking (or about to) stops; quiet, what
 * it said last comes again, a waiting card's question first. The swipe stays Settings (the owner, 12-17), so a
 * reader's habit for "read it" has this one. Not over a call, its ringing or the user's own turn */
static void
on_face_repeat (Window *self)
{
  Card *card = self->card ? g_object_get_data (G_OBJECT (self->card), "dictate-card") : NULL;

  if (face_covered (self) || self->ringing || self->call_on || user_turn (self))
    return;
  if (dictate_talk_get_state (self->talk) != DICTATE_TALK_IDLE)
    {
      g_message ("window: two fingers tapped on the face: quiet");
      vibe_lesson_stopping (self->lesson);
      self->stopping_reply = TRUE;
      dictate_talk_stop (self->talk);
      self->stopping_reply = FALSE;
      return;
    }
  if (card && dictate_action_is_waiting (card->action))
    {
      g_message ("window: two fingers tapped on the face: the card again");
      read_back (self, card);
      return;
    }
  g_message ("window: two fingers tapped on the face: said again");
  dictate_talk_repeat (self->talk, dictate_engine_get_language (self->engine));
}

static void open_settings (gpointer data);

/* two fingers drawn up or down on the face: Vibe's settings over it (where Vision help is turned off), said so */
static void
on_face_settings (Window *self)
{
  if (face_covered (self))
    return;
  /* not over a question (a card or a new text: its keys would answer it from inside Settings) nor a ringing call
   * (a11y-r9 P1-1); the lesson's practice questions pause under a page, so they let it open */
  if (self->ringing || (self->face_decision && !vibe_lesson_get_split (self->lesson)))
    {
      g_message ("window: two fingers on the face: no settings over a question");
      if (!self->ringing)
        /* TRANSLATORS: said when Settings is asked for while Vision help's face waits for a yes or a no */
        face_say (self, _("Answer the question first"));
      return;
    }
  g_message ("window: two fingers on the face: settings");
  open_settings (self);
  /* and the way back, which the face's gesture is not (a11y-r9 P2-3) */
  /* TRANSLATORS: said when two fingers drawn on Vision help's face open Vibe's settings */
  face_say (self, _("Settings. Swipe in from the side to go back."));
}

/* F6: "go home": Vibe's face in front (no helper's view), and said so */
static void
face_home (Window *self)
{
  g_clear_handle_id (&self->helper_id, g_source_remove);
  /* Settings left open over the face goes too (a11y-r9 P2-3) */
  self->going_home = TRUE;
  vibeos_page_stack_pop_to_root (VIBEOS_PAGE_STACK (self->pages));
  self->going_home = FALSE;
  gtk_window_present (GTK_WINDOW (self->window));
  face_say (self, dictate_offline_status_line (dictate_engine_get_language (self->engine), DICTATE_STATUS_HOME));
}

/* the face held, or "what's happening" said: the lesson's step, when it asks for it, else the status */
static void
on_face_status (Window *self)
{
  if (face_covered (self))
    return;
  if (self->lesson && vibe_lesson_hold (self->lesson))
    return;
  face_status (self);
}

/* --- F3: the lesson's hooks (vibe-lesson.h) */

/* the user's own turn: listening, or its answer under way (the lesson never speaks into it, a11y-r8 P1-3) */
static gboolean
user_turn (Window *self)
{
  return dictate_engine_get_state (self->engine) != DICTATE_IDLE || self->answering;
}

/* what the lesson waits for (a11y-r8 P1-2): Vibe not in front, a call, a card, a text offered, the user's turn, or
 * something Vibe says that is not the lesson's */
static gboolean
lesson_paused (Window *self)
{
  return !gtk_window_is_active (GTK_WINDOW (self->window)) || self->ringing || self->call_on || self->calls_any
         || card_waiting (self) || message_keys (self) || self->announcing || user_turn (self)
         || vibeos_page_stack_get_depth (VIBEOS_PAGE_STACK (self->pages)) > 1
         || (dictate_talk_get_state (self->talk) != DICTATE_TALK_IDLE && !self->lesson_speaking);
}

static gboolean
lesson_pause_over (gpointer data)
{
  Window *self = data;

  self->lesson_pause_id = 0;
  if (!self->lesson || !vibe_lesson_get_paused (self->lesson))
    return G_SOURCE_REMOVE;
  if (self->ringing || self->call_on || self->calls_any)
    {
      self->lesson_pause_id = g_timeout_add_seconds (2 * 60, lesson_pause_over, self);
      return G_SOURCE_REMOVE;
    }
  g_message ("window: the lesson was paused 2 minutes: over");
  lesson_over (self);
  return G_SOURCE_REMOVE;
}

static gboolean
lesson_end_idle (gpointer data)
{
  Window *self = data;

  if (self->lesson)
    lesson_over (self);
  return G_SOURCE_REMOVE;
}

static gboolean
lesson_say (gpointer data, const char *text, gboolean your_turn)
{
  Window *self = data;

  /* never over the user's turn, nor a call's ring or its announcement (a11y-r8 round 3) */
  if (user_turn (self) || self->ringing || self->call_on || self->announcing)
    return FALSE;
  self->stopping_reply = TRUE;
  dictate_talk_stop (self->talk);
  self->stopping_reply = FALSE;
  g_free (self->face_spoken);
  self->face_spoken = g_strdup (text);
  self->lesson_cue = your_turn;
  /* its own speech: not a pause (set before the state changes it brings) */
  self->lesson_speaking = TRUE;
  if (!dictate_talk_announce (self->talk, dictate_engine_get_language (self->engine), text))
    {
      /* no voice: a lesson that can't be heard ends, its keys given back (a11y-r8 P2-15) */
      self->lesson_speaking = FALSE;
      g_idle_add (lesson_end_idle, self);
      return FALSE;
    }
  sync_volume_keys (self);
  band_update (self);
  return TRUE;
}

static void
lesson_split (gpointer data)
{
  Window *self = data;

  g_clear_pointer (&self->face_decision, g_free);
  band_update (self);
}

/* the hold step's status: the lesson's own line, maybe still being made, stops first, or the status would only tick
 * (a11y-r8 round 2) */
static void
lesson_status (gpointer data)
{
  Window *self = data;

  self->face_saying = TRUE;
  self->stopping_reply = TRUE;
  dictate_talk_stop (self->talk);
  self->stopping_reply = FALSE;
  self->face_saying = FALSE;
  self->lesson_status = TRUE;
  face_status (self);
  /* said at once, or not at all (a card read again, the tick): only the counts' status is still to come */
  if (!self->status_fetch)
    self->lesson_status = FALSE;
}

/* the colours' names in vision-colours-told, by DictateColourLine */
static const char *const COLOUR_KEYS[] = {
  "listening", "working", "speaking", "not-done", "waiting", "calls", "messages", "time", "done", NULL,
};

/* "I can't see colours": none is ever named (all of them told) */
static void
lesson_colour_names (gpointer data, gboolean on)
{
  Window *self = data;

  if (on)
    return;
  g_settings_set_strv (self->settings, "vision-colours-told", (const char *const *) COLOUR_KEYS);
  self->colours_pending = 0;
}

static void
lesson_over (gpointer data)
{
  Window *self = data;

  g_message ("window: the lesson is over");
  g_clear_pointer (&self->lesson, vibe_lesson_free);
  g_clear_handle_id (&self->lesson_pause_id, g_source_remove);
  self->lesson_status = FALSE;
  /* the quiet after the lesson's last line is Vibe's own: no colour named in it */
  self->quiet_spent = TRUE;
  sync_volume_keys (self);
  band_update (self);
}

static const VibeLessonHooks LESSON_HOOKS = {
  lesson_say, lesson_split, lesson_status, lesson_colour_names, lesson_over,
};

/* the lesson, when due: Vibe in front (its keys reach it only then) and nothing else going on */
static void
lesson_maybe_start (Window *self)
{
  if (!self->lesson_pending || self->lesson || !dictate_vision_help ()
      || !gtk_window_is_active (GTK_WINDOW (self->window))
      || dictate_engine_get_state (self->engine) != DICTATE_IDLE
      || dictate_talk_get_state (self->talk) != DICTATE_TALK_IDLE || self->ringing || self->call_on
      || self->calls_any || card_waiting (self))
    return;
  self->lesson_pending = FALSE;
  g_message ("window: the lesson starts");
  g_clear_handle_id (&self->helper_id, g_source_remove);
  self->lesson = vibe_lesson_new (dictate_engine_get_language (self->engine), &LESSON_HOOKS, self);
  sync_volume_keys (self);
  vibe_lesson_start (self->lesson);
}


/* the order they are named in, two at a time at most: the subjects' first (a11y-r6 P2) */
static const DictateColourLine COLOUR_ORDER[] = {
  DICTATE_COLOUR_CALLS, DICTATE_COLOUR_MESSAGES, DICTATE_COLOUR_TIME, DICTATE_COLOUR_WAITING, DICTATE_COLOUR_DONE,
  DICTATE_COLOUR_NOT_DONE, DICTATE_COLOUR_LISTENING, DICTATE_COLOUR_WORKING, DICTATE_COLOUR_SPEAKING,
};
#define COLOURS_AT_ONCE 1
#define PENDING_KEEP_S  (10 * 60)

/* a quiet moment: nothing said, no card, call or microphone. A text that came while Vibe was busy is said first
 * (a11y-r6 P1-2); else a colour the band showed for the first time is named, once (ui-r3-settings.md §3.5). One line
 * a moment, and after it no colour until the user does something: the quiet after Vibe's own line is not one to fill
 * (a11y-redesign-r7 rule 5) */
static gboolean
colours_tell (gpointer data)
{
  Window *self = data;
  const char *language = dictate_engine_get_language (self->engine);
  g_auto (GStrv) told = g_settings_get_strv (self->settings, "vision-colours-told");
  g_autoptr (GStrvBuilder) all = g_strv_builder_new ();
  g_autoptr (GString) said = g_string_new (NULL);
  g_auto (GStrv) now = NULL;

  guint named = 0;

  self->colours_id = 0;
  if (!dictate_vision_help () || (!self->colours_pending && !self->pending_id))
    return G_SOURCE_REMOVE;
  if (dictate_engine_get_state (self->engine) != DICTATE_IDLE
      || dictate_talk_get_state (self->talk) != DICTATE_TALK_IDLE || self->hold_turn || self->reading_back
      || self->ringing || self->call_on || self->calls_any || card_waiting (self) || message_waiting (self)
      || (self->lesson && !vibe_lesson_get_paused (self->lesson)))
    return G_SOURCE_REMOVE;   /* the band's next quiet colour tries again */
  if (self->pending_id)
    {
      gint64 id = self->pending_id;
      g_autofree char *from = g_steal_pointer (&self->pending_from);
      g_autofree char *text = g_steal_pointer (&self->pending_text);
      gboolean busy = self->pending_busy;

      self->pending_id = 0;
      /* still wanted: within 10 minutes, Messages allowed, not in quiet hours */
      if (g_get_monotonic_time () - self->pending_at < PENDING_KEEP_S * G_USEC_PER_SEC
          && g_settings_get_boolean (self->settings, "access-messages") && !dictate_calls_quiet_now (self->settings))
        {
          g_message ("window: the text held back while busy: said now");
          self->quiet_spent = TRUE;
          message_say (self, id, from, text, busy);
          return G_SOURCE_REMOVE;
        }
      g_message ("window: the text held back while busy: dropped (too old, no access or quiet hours)");
      maybe_close (self);
    }
  /* the colours only where they are seen: Vibe in front (a11y-r6 P2, arch-a11y-b6 P2-c); they stay to be named */
  if (!self->colours_pending || self->quiet_spent || !gtk_widget_get_mapped (self->window)
      || !gtk_window_is_active (GTK_WINDOW (self->window)))
    return G_SOURCE_REMOVE;
  g_strv_builder_addv (all, (const char **) told);
  for (guint i = 0; i < G_N_ELEMENTS (COLOUR_ORDER); i++)
    {
      DictateColourLine c = COLOUR_ORDER[i];

      if (!(self->colours_pending & (1u << c)))
        continue;
      if (g_strv_contains ((const char *const *) told, COLOUR_KEYS[c]))
        self->colours_pending &= ~(1u << c);
      else if (named < COLOURS_AT_ONCE)
        {
          if (said->len)
            g_string_append_c (said, ' ');
          g_string_append (said, dictate_offline_colour_line (language, c));
          g_strv_builder_add (all, COLOUR_KEYS[c]);
          self->colours_pending &= ~(1u << c);
          named++;
        }
    }
  if (!said->len)
    return G_SOURCE_REMOVE;
  g_message ("window: Vision help's colours named: %s", said->str);
  if (dictate_talk_announce (self->talk, language, said->str))
    {
      self->quiet_saying = self->quiet_spent = TRUE;
      sync_volume_keys (self);
      now = g_strv_builder_end (all);
      g_settings_set_strv (self->settings, "vision-colours-told", (const char *const *) now);
    }
  return G_SOURCE_REMOVE;
}

/* the colour now on the band, for colours_tell () */
static void
colours_note (Window *self, VibeBandColour colour, gboolean quiet)
{
  static const int LINE[] = {
    [VIBE_BAND_NEUTRAL] = -1, [VIBE_BAND_LISTENING] = DICTATE_COLOUR_LISTENING,
    [VIBE_BAND_WORKING] = DICTATE_COLOUR_WORKING, [VIBE_BAND_SPEAKING] = DICTATE_COLOUR_SPEAKING,
    [VIBE_BAND_DONE] = DICTATE_COLOUR_DONE, [VIBE_BAND_NOT_DONE] = DICTATE_COLOUR_NOT_DONE,
    [VIBE_BAND_WAITING] = DICTATE_COLOUR_WAITING, [VIBE_BAND_CALLS] = DICTATE_COLOUR_CALLS,
    [VIBE_BAND_MESSAGES] = DICTATE_COLOUR_MESSAGES, [VIBE_BAND_TIME] = DICTATE_COLOUR_TIME,
  };

  /* what shows while a quiet-moment line is said (its violet, its done) is Vibe's own doing: none to name */
  if (colour < G_N_ELEMENTS (LINE) && LINE[colour] >= 0 && !self->quiet_saying)
    self->colours_pending |= 1u << LINE[colour];
  if (quiet && self->quiet_saying)
    {
      self->quiet_saying = FALSE;
      sync_volume_keys (self);
    }
  /* a waiting card's frame is white, whatever its subject */
  if (quiet && (self->pending_id || (self->colours_pending && !self->quiet_spent)) && !self->colours_id)
    self->colours_id = g_timeout_add_seconds (2, colours_tell, self);
}

/* the stage as things are now: the orb, the buttons, and the line at the bottom (and Vision help's band) */
static void vibe_show_stage (Window *self);

static void
vibe_show (Window *self)
{
  vibe_show_stage (self);
  band_update (self);
}

static void
vibe_show_stage (Window *self)
{
  DictateStage *stage = DICTATE_STAGE (self->stage);
  DictateOrb *orb = dictate_stage_get_orb (stage);
  DictateState state = dictate_engine_get_state (self->engine);
  DictateTalkState talk = dictate_talk_get_state (self->talk);
  gboolean shown = self->ex_said || self->ex_reply->len;

  sync_volume_keys (self);

  call_banner_update (self);
  if (state == DICTATE_STARTING || state == DICTATE_LISTENING || state == DICTATE_STOPPING)
    {
      dictate_orb_set_look (orb, DICTATE_ORB_LISTENING, NULL);
      if (self->ringing && self->answer_listening)
        dictate_stage_set_hint (stage, _("Say “answer” or “decline”"));
      else if (self->card)
        card_hint (self);
      else if (self->held)
        dictate_stage_set_hint (stage, _("Release the side button when you have finished"));
      else if (shown)
        dictate_stage_set_hint (stage, _("Listening for your answer…"));
      else
        /* TRANSLATORS: the hint under Vibe's orb while it listens: the state in a word, readable from across a room
         * (normal-r1 P2-6) */
        dictate_stage_set_hint (stage, _("Listening… Tap to stop"));
      return;
    }
  if (self->ringing && self->announcing)
    return;
  if (talk == DICTATE_TALK_THINKING)
    {
      dictate_orb_set_look (orb, DICTATE_ORB_WORKING, NULL);
      return;
    }
  if (talk == DICTATE_TALK_SPEAKING)
    {
      dictate_orb_set_look (orb, self->ex_done ? DICTATE_ORB_DONE : self->ex_person ? DICTATE_ORB_CALLER
                                                                                    : DICTATE_ORB_REST,
                            self->ex_person);
      dictate_stage_set_hint (stage, _("Tap to stop"));
      return;
    }
  if (self->silence)
    {
      /* G1: a turn asked for, and nothing said in it */
      dictate_orb_set_look (orb, DICTATE_ORB_DIM, NULL);
      dictate_stage_set_who (stage, _("Vibe says"), FALSE);
      dictate_stage_set_text (stage, _("I didn't hear anything."), _("Hold the phone a little closer, or speak up."));
      dictate_stage_set_hint (stage, _("Tap anywhere to try again"));
      return;
    }
  if (!shown)
    {
      vibe_show_idle (self);
      return;
    }
  if (self->card)
    {
      card_hint (self);
      return;
    }
  if (self->help)
    {
      vibe_show_help (self);
      return;
    }
  dictate_stage_clear_buttons (stage);
  if (self->ex_refused && self->ex_refused_reason == DICTATE_REFUSED_UNCHECKED)
    {
      /* reason 2: a sample, and the voice could not be checked against it. Saying it again is refused the same way;
       * the PIN lets this one command through, and a new sample, where one can be made, the ones after it */
      g_autofree char *headline = NULL, *rest = NULL;

      dictate_stage_split_reply (self->ex_reply->str, &headline, &rest);
      dictate_orb_set_look (orb, DICTATE_ORB_REFUSED, NULL);
      dictate_stage_set_who (stage, _("Not carried out"), TRUE);
      dictate_stage_set_text (stage, *headline ? headline : _("I can't check your voice right now."),
                              self->ex_record_again
                              ? _("Voice match was updated since your voice was recorded. Record it again and I "
                                  "can check it.")
                              : self->ex_model_gone
                              ? _("The voice model is not installed any more, so I can't tell your voice from "
                                  "anyone else's.")
                              /* the model is there and the sample made for it, and the check failed to run */
                              : _("Voice match couldn't run just now, so I can't tell your voice from anyone "
                                  "else's."));
      /* beside "Record again", half the width: the shorter label (the longer one is cut there) */
      if (dictate_owner_has_secret ())
        g_signal_connect (dictate_stage_add_button (stage, self->ex_record_again ? _("Use PIN instead")
                                                                                 : _("Unlock with PIN instead"),
                                                    DICTATE_STAGE_BUTTON),
                          "clicked", G_CALLBACK (on_unlock_pin), self);
      if (self->ex_record_again)
        g_signal_connect (dictate_stage_add_button (stage, _("Record again"), DICTATE_STAGE_BUTTON_PRIMARY),
                          "clicked", G_CALLBACK (on_reenroll), self);
      dictate_stage_set_hint (stage, dictate_owner_has_secret ()
                              ? _("Until voices can be checked, commands like this one need your PIN")
                              : _("Until voices can be checked, commands like this one are not carried out"));
      return;
    }
  if (self->ex_refused && self->refusals >= 3 && dictate_voice_match_ready ())
    {
      /* G3: three in a row; the voice may have changed (a cold, another microphone) */
      dictate_orb_set_look (orb, DICTATE_ORB_REFUSED, NULL);
      dictate_stage_set_who (stage, _("Third try not recognised"), TRUE);
      dictate_stage_set_text (stage, _("Has your voice changed?"),
                              dictate_owner_has_secret ()
                              ? _("A cold or a new microphone can do that. Enter your PIN and I'll learn it again.")
                              : _("A cold or a new microphone can do that. Record your voice again and I'll learn "
                                  "it."));
      g_signal_connect (dictate_stage_add_button (stage, _("Not now"), DICTATE_STAGE_BUTTON), "clicked",
                        G_CALLBACK (on_not_now), self);
      g_signal_connect (dictate_stage_add_button (stage, dictate_owner_has_secret () ? _("Enter PIN")
                                                                                   : _("Record again"),
                                                  DICTATE_STAGE_BUTTON_PRIMARY), "clicked",
                        G_CALLBACK (on_reenroll), self);
      dictate_stage_set_hint (stage, _("Until then, commands in this voice are not carried out"));
      return;
    }
  if (self->ex_refused)
    {
      /* C1: not carried out for the voice */
      g_autofree char *headline = NULL, *rest = NULL;

      dictate_stage_split_reply (self->ex_reply->str, &headline, &rest);
      dictate_orb_set_look (orb, DICTATE_ORB_REFUSED, NULL);
      dictate_stage_set_who (stage, _("Not carried out"), TRUE);
      dictate_stage_set_text (stage, *headline ? headline : _("That didn't sound like my owner."),
                              *rest ? rest : _("I only take commands from the voice I was taught. Try again, "
                                               "closer to the phone."));
      /* the lock screen's own PIN, never the voice, lets it through: only where the phone has one */
      if (dictate_owner_has_secret ())
        g_signal_connect (dictate_stage_add_button (stage, _("Unlock with PIN instead"), DICTATE_STAGE_BUTTON),
                          "clicked", G_CALLBACK (on_unlock_pin), self);
      dictate_stage_set_hint (stage, _("Tap anywhere to try again"));
      return;
    }
  if (self->ex_access)
    {
      GtkWidget *on;

      dictate_orb_set_look (orb, DICTATE_ORB_DIM, NULL);
      g_signal_connect (dictate_stage_add_button (stage, _("Leave it off"), DICTATE_STAGE_BUTTON), "clicked",
                        G_CALLBACK (on_access_off), self);
      on = dictate_stage_add_button (stage, _("Turn on"), DICTATE_STAGE_BUTTON_TONAL);
      g_object_set_data_full (G_OBJECT (on), "dictate-access", g_strdup (self->ex_access), g_free);
      g_signal_connect (on, "clicked", G_CALLBACK (on_access_on), self);
      dictate_stage_set_hint (stage, NULL);
      return;
    }
  if (self->reply_flags & DICTATE_REPLY_OFFLINE)
    {
      /* C4: the model could not be reached; the fixed commands answered */
      dictate_orb_set_look (orb, DICTATE_ORB_DIM, NULL);
      g_signal_connect (dictate_stage_add_button (stage, _("Try again"), DICTATE_STAGE_BUTTON), "clicked",
                        G_CALLBACK (on_try_again), self);
      g_signal_connect (dictate_stage_add_button (stage, _("What can I do?"), DICTATE_STAGE_BUTTON_TONAL), "clicked",
                        G_CALLBACK (on_what_can_i_do), self);
      dictate_stage_set_hint (stage, _("No connection · basic commands only"));
      return;
    }
  dictate_orb_set_look (orb, self->ex_done ? DICTATE_ORB_DONE : self->ex_person ? DICTATE_ORB_CALLER
                                                                                : DICTATE_ORB_REST,
                        self->ex_person);
  /* K2: replies to tap, three at most, the last the likeliest ("Text her", "Call back") */
  for (guint i = 0; self->ex_suggestions && self->ex_suggestions[i] && i < 3; i++)
    {
      gboolean last = !self->ex_suggestions[i + 1] || i == 2;
      GtkWidget *button = dictate_stage_add_button (stage, self->ex_suggestions[i],
                                                    last ? DICTATE_STAGE_BUTTON_PRIMARY : DICTATE_STAGE_BUTTON);

      g_object_set_data_full (G_OBJECT (button), "dictate-label", g_strdup (self->ex_suggestions[i]), g_free);
      g_signal_connect (button, "clicked", G_CALLBACK (on_tapped_reply), self);
    }
  if (self->ex_undo)
    {
      g_signal_connect (dictate_stage_add_button (stage, _("Undo"), DICTATE_STAGE_BUTTON), "clicked",
                        G_CALLBACK (on_undo), self);
      dictate_stage_set_hint (stage, _("Say “undo” to take it back"));
      return;
    }
  if (self->ex_choices)
    dictate_stage_set_hint (stage, _("Say which one, or tap it"));
  else if (self->ex_opened && hold_comes_back ())
    dictate_stage_set_hint (stage, _("Hold the side button to come back"));
  else if (self->reply_flags & DICTATE_REPLY_PRIVATE_SPEAKER)
    dictate_stage_set_hint (stage, _("Private mode is on"));
  else if (!dictate_talk_get_speak (self->talk))
    /* J5: Speak the replies is off */
    dictate_stage_set_hint (stage, _("Speech is off · replies are only written"));
  else
    dictate_stage_set_hint (stage, _("Tap anywhere and speak"));
}

static gboolean
working_tick (gpointer data)
{
  Window *self = data;

  if (dictate_talk_get_state (self->talk) != DICTATE_TALK_THINKING || !dictate_vision_help ())
    {
      self->tick_id = 0;
      return G_SOURCE_REMOVE;
    }
  dictate_cue_play (self->settings, DICTATE_CUE_TICK);
  return G_SOURCE_CONTINUE;
}

static void
on_talk_state (DictateTalk *talk, Window *self)
{
  DictateTalkState state = dictate_talk_get_state (talk), was = self->talk_state;
  gboolean answered = self->answering && !self->announcing;

  self->talk_state = state;
  if (state == DICTATE_TALK_IDLE)
    {
      self->announce_subject = DICTATE_SUBJECT_NONE;
      self->lesson_speaking = FALSE;
    }
  /* a11y-redesign-r7 §2.6: a slow answer is not a dead phone: a soft tick every 2 s, from 2 s on */
  if (state == DICTATE_TALK_THINKING && dictate_vision_help () && !self->tick_id)
    self->tick_id = g_timeout_add_seconds (2, working_tick, self);
  else if (state != DICTATE_TALK_THINKING)
    g_clear_handle_id (&self->tick_id, g_source_remove);
  set_inhibit (self, state != DICTATE_TALK_IDLE || dictate_engine_get_state (self->engine) != DICTATE_IDLE);
  /* K5: the card read back; its countdown starts once Vibe has finished saying it */
  if (state == DICTATE_TALK_IDLE)
    countdown_start (self);
  /* a11y-r3 item 6: in Vision help, a new card is read back from its fields once the reply is over; the keys act
   * from that read-back's end */
  /* a11y-r3 item 10: the new text's announcement played to its end: Vibe listens for "read it" */
  if (state == DICTATE_TALK_IDLE && self->message_listen)
    {
      MessageTurn turn = self->message_listen;

      self->message_listen = MESSAGE_TURN_NONE;
      if (dictate_talk_played_out (talk) && !self->stopping_reply
          && (turn != MESSAGE_TURN_ANNOUNCED || message_waiting (self))
          && dictate_engine_get_state (self->engine) == DICTATE_IDLE && !self->hold_turn)
        {
          self->message_turn_next = turn;
          talk_listen (self);
        }
    }
  if (state == DICTATE_TALK_IDLE && self->reading_back)
    {
      /* played to its very end; or speech is off, and it was written (arch-a11y-b4 P1-f) */
      gboolean heard = !self->stopping_reply && (dictate_talk_played_out (talk) || !dictate_talk_get_speak (talk));

      self->reading_back = FALSE;
      self->read_at = heard ? g_get_monotonic_time () : 0;
      /* read to its end: the user's turn, for "send" or "cancel"; Vibe's window shown or not (a power-key start on a
       * locked phone has none), since it says "Say send, or cancel" then (a11y-r5 #3) */
      if (heard && dictate_engine_get_state (self->engine) == DICTATE_IDLE && !self->hold_turn
          && dictate_setting_on (self->settings, "talk-listen-again") && !self->call_on && !self->calls_any)
        {
          self->your_turn_next = TRUE;
          talk_listen (self);
        }
      else if (heard)
        dictate_cue_play (self->settings, DICTATE_CUE_YOUR_TURN);
    }
  else if (state == DICTATE_TALK_IDLE && dictate_vision_help () && self->card && !self->ringing
           && !self->read_back_id)
    {
      Card *card = g_object_get_data (G_OBJECT (self->card), "dictate-card");

      /* once this handler is over: the read-back's own state changes come back here */
      if (card && dictate_action_is_waiting (card->action) && self->read_action != card->action && !card->carried)
        self->read_back_id = g_idle_add (read_back_idle, self);
    }
  if (state == DICTATE_TALK_IDLE && self->speak_pending)
    on_speak_changed (self->settings, "talk-speak", self);
  if (state == DICTATE_TALK_IDLE && (self->answering || self->announcing))
    {
      gboolean announced = self->announcing;

      self->answering = FALSE;
      self->announcing = FALSE;
      if (!announced && !self->stopping_reply)
        notify_unseen (self, self->ex_reply->str);
      /* not spoken (speech off, or a typed turn): a screen reader reads the finished reply once (normal-r1 P2-13) */
      if (!announced && !self->stopping_reply && (!dictate_talk_get_speak (self->talk) || self->ex_typed))
        dictate_stage_announce_reply (DICTATE_STAGE (self->stage));
      /* a card is read back next (Vision help): the mic and the done cue wait for its end, or the read-back would
       * go into the mic as the user's turn (arch-a11y-b4 P1-e) */
      if (self->read_back_id)
        ;
      /* a call announced, still ringing: Vibe listens for what to do with it, on the screen or not */
      else if (announced && was == DICTATE_TALK_SPEAKING && !self->stopping_reply && self->ringing
          && dictate_engine_get_state (self->engine) == DICTATE_IDLE)
        {
          talk_listen (self);
          self->answer_listening = TRUE;
        }
      /* spoken to its end: the user's turn (whose cue says it is over) */
      /* (not in a call, nor over a ringing one: the mic would take what is said to the caller, or the ring, as a
       * turn, and the reply would be spoken into the call: normal-r1 P1-2) */
      else if (was == DICTATE_TALK_SPEAKING && !self->stopping_reply && !self->hold_turn && !self->lesson &&
               !(self->lesson_pending && gtk_window_is_active (GTK_WINDOW (self->window))) &&
               !self->ex_refused && !self->ex_typed && !self->call_on && !self->calls_any && !self->ringing &&
               !self->alarm_on && !face_covered (self) &&
               dictate_setting_on (self->settings, "talk-listen-again") &&
               dictate_engine_get_state (self->engine) == DICTATE_IDLE && gtk_widget_get_mapped (self->window))
        talk_listen (self);
      else if (was != DICTATE_TALK_IDLE && !self->stopping_reply && !self->reply_failed && !self->ex_typed)
        dictate_cue_play (self->settings, self->ex_refused ? DICTATE_CUE_FAILED : DICTATE_CUE_DONE);
    }
  /* F3: the lesson goes on from Vibe's quiet: its own line said, or the user's turn answered */
  if (state == DICTATE_TALK_IDLE && was != DICTATE_TALK_IDLE && self->lesson && !self->face_saying)
    {
      gboolean played = dictate_talk_played_out (talk);

      if (self->lesson_cue && played)
        dictate_cue_play (self->settings, DICTATE_CUE_YOUR_TURN);
      self->lesson_cue = FALSE;
      if (answered)
        vibe_lesson_turn_over (self->lesson);
      else
        vibe_lesson_idle (self->lesson, played);
    }
  else if (state == DICTATE_TALK_IDLE && self->lesson_pending)
    lesson_maybe_start (self);
  show_state (self);
  maybe_close (self);
}

static void
on_talk_error (DictateTalk *talk, const char *message, Window *self)
{
  /* told before the reply ends (dictate-talk.c): its end then plays no "done" */
  self->reply_failed = TRUE;
  dictate_cue_play (self->settings, DICTATE_CUE_FAILED);
  vibeos_snackbar_show (self->snackbar, message, NULL, NULL, NULL, VIBEOS_SNACKBAR_LONG);
  if (self->answering)
    notify_unseen (self, message);
}

/* the server had too many questions: its reply says so, and the cue is the failed one */
static void
on_talk_busy (DictateTalk *talk, Window *self)
{
  self->reply_failed = TRUE;
  dictate_cue_play (self->settings, DICTATE_CUE_FAILED);
}

/* A tap anywhere on the stage, as the FAB was: idle, it listens; listening, it stops, and the words so far are
 * dropped (not sent); while Vibe speaks it stops speaking at once (the reply goes on being written); while the model
 * is still at it, the reply stops where it is. */
static void talk_quiet (Window *self, gboolean writing_too);

static void
talk_mic (Window *self)
{
  DictateState state = dictate_engine_get_state (self->engine);
  DictateTalkState talk = dictate_talk_get_state (self->talk);

  if (talk == DICTATE_TALK_IDLE && state == DICTATE_IDLE)
    {
      talk_listen (self);
      show_state (self);
      return;
    }
  talk_quiet (self, TRUE);
}

/* the stop square's: listening and speaking stop, what was heard is dropped, and (`writing_too`) a reply still being
 * written ends there; else it goes on, written */
static void
talk_quiet (Window *self, gboolean writing_too)
{
  DictateState state = dictate_engine_get_state (self->engine);
  DictateTalkState talk = dictate_talk_get_state (self->talk);

  if (talk == DICTATE_TALK_IDLE && state == DICTATE_IDLE)
    return;
  self->stopping_reply = TRUE;
  if (talk == DICTATE_TALK_SPEAKING)
    dictate_talk_hush (self->talk);
  else if (talk == DICTATE_TALK_THINKING && writing_too)
    dictate_talk_stop (self->talk);
  self->stopping_reply = FALSE;
  if (state == DICTATE_STARTING || state == DICTATE_LISTENING)
    {
      self->drop_when_idle = TRUE;
      dictate_engine_stop (self->engine);
    }
  show_state (self);
}

/* a new conversation: all of it goes from the screen and the phone, and the model forgets it */
static void
talk_clear (Window *self)
{
  self->stopping_reply = TRUE;
  dictate_talk_reset (self->talk);
  self->stopping_reply = FALSE;
  if (dictate_engine_get_state (self->engine) != DICTATE_IDLE)
    {
      self->drop_when_idle = TRUE;
      dictate_engine_stop (self->engine);
    }
  if (self->card)
    {
      /* all of the conversation goes: a step it started stops too */
      card_stop (g_object_get_data (G_OBJECT (self->card), "dictate-card"));
      card_drop (self, "the user cleared the conversation");
    }
  g_clear_pointer (&self->ex_said, g_free);
  g_string_truncate (self->ex_reply, 0);
  g_clear_pointer (&self->ex_note, g_free);
  g_clear_pointer (&self->ex_audio, g_bytes_unref);
  g_clear_pointer (&self->ex_access, g_free);
  self->ex_refused = self->ex_done = self->ex_undo = self->silence = self->answering = self->help = self->ex_opened = FALSE;
  self->ex_android = FALSE;
  self->ex_subject = DICTATE_SUBJECT_NONE;
  self->ex_typed = FALSE;
  g_clear_pointer (&self->ex_suggestions, g_strfreev);
  g_clear_pointer (&self->ex_person, g_free);
  self->ex_choices = FALSE;
  g_ptr_array_set_size (self->history, 0);
  dictate_history_clear ();
  dictate_memory_drop_pending ();
  dictate_stage_clear_past (DICTATE_STAGE (self->stage));
  dictate_stage_reset (DICTATE_STAGE (self->stage));
  show_state (self);
}

static void
on_clear_conversation (VibeosDialog *dialog, int response, Window *self)
{
  if (response == VIBEOS_RESPONSE_OK)
    talk_clear (self);
}

/* asked first: from Settings, or a long press on the conversation */
static void
vibe_ask_clear (gpointer data)
{
  Window *self = data;
  VibeosDialog *dialog = vibeos_dialog_new (_("Clear the conversation?"));

  vibeos_dialog_set_message (dialog, _("All of the conversation is deleted from the phone, and Vibe forgets it."));
  vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (dialog, _("Clear"), VIBEOS_RESPONSE_OK);
  g_signal_connect (dialog, "response", G_CALLBACK (on_clear_conversation), self);
  vibeos_dialog_present (dialog, self->window);
}

static gboolean
vibe_has_conversation (gpointer data)
{
  Window *self = data;

  return self->history->len || self->ex_said || self->ex_reply->len;
}

static void
on_stage_tapped (DictateStage *stage, Window *self)
{
  /* a touch on the conversation puts the keyboard away */
  dictate_stage_release_field (stage);
  /* a touch in a countdown stops it: the card waits */
  if (self->countdown_s)
    {
      countdown_wait (self);
      return;
    }
  talk_mic (self);
}

/* a touch on the field to type in: listening and speaking stop first, as for the stop square, but a reply still
 * being written goes on (written), and a countdown waits */
static void
on_stage_field_pressed (DictateStage *stage, Window *self)
{
  if (self->countdown_s)
    countdown_wait (self);
  talk_quiet (self, FALSE);
}

/* a turn typed: as one heard (talk_send ()), with "send" and "cancel" a waiting card's, but its reply only written */
static void
on_stage_typed (DictateStage *stage, const char *text, Window *self)
{
  g_autofree char *said = g_strstrip (g_strdup (text));

  if (!*said)
    return;
  g_message ("window: a turn typed");
  talk_quiet (self, TRUE);
  /* words still being recognised are dropped too: the typed turn is the user's */
  if (dictate_engine_get_state (self->engine) != DICTATE_IDLE)
    self->drop_when_idle = TRUE;
  if (self->card && card_said (self, said, NULL))
    {
      vibe_show (self);
      return;
    }
  vibe_send (self, said, NULL, DICTATE_ASK_TAPPED | DICTATE_ASK_WRITTEN);
  show_state (self);
}

static void
on_state_changed (DictateEngine *engine, Window *self)
{
  DictateState state = dictate_engine_get_state (engine);

  set_inhibit (self, state != DICTATE_IDLE || dictate_talk_get_state (self->talk) != DICTATE_TALK_IDLE);
  if (state == DICTATE_IDLE)
    {
      self->answer_listening = FALSE;
      if (self->close_when_idle)
        {
          gtk_window_destroy (GTK_WINDOW (self->window));
          return;
        }
      if (self->restart_when_idle)
        {
          /* the language changed while listening: what was said is dropped, listening goes on in the new one */
          self->restart_when_idle = FALSE;
          talk_listen (self);
          return;
        }
      if (self->drop_when_idle)
        {
          self->drop_when_idle = FALSE;
          talk_drop (self);
          show_state (self);
          return;
        }
      talk_send (self);
      maybe_close (self);
      /* the mode turned on by voice: the listen after its reply heard nothing, and the lesson is due (a11y-r8 P1-4) */
      lesson_maybe_start (self);
    }
  show_state (self);
}

static void
on_error (DictateEngine *engine, const char *message, Window *self)
{
  vibeos_snackbar_show (self->snackbar, message, NULL, NULL, NULL, VIBEOS_SNACKBAR_LONG);
}

void
vibe_window_toggle (GtkWidget *window)
{
  Window *self = g_object_get_data (G_OBJECT (window), "dictate-window");

  if (!self)
    return;
  /* push-to-talk while Agent answers: it stops at once and listens, the user wants to speak */
  if (dictate_talk_get_state (self->talk) != DICTATE_TALK_IDLE
      && dictate_engine_get_state (self->engine) == DICTATE_IDLE)
    {
      self->stopping_reply = TRUE;
      dictate_talk_stop (self->talk);
      self->stopping_reply = FALSE;
      talk_listen (self);
      show_state (self);
      return;
    }
  talk_mic (self);
}

/* the power key pressed once in Vision help (vibe-main.c "quiet"): speaking, listening and writing stop */
void
vibe_window_quiet (GtkWidget *window)
{
  Window *self = g_object_get_data (G_OBJECT (window), "dictate-window");

  if (!self || !self->talk)
    return;
  g_message ("window: the power key: quiet");
  vibe_lesson_stopping (self->lesson);
  talk_quiet (self, TRUE);
  show_state (self);
}

/* V3: Vibe opened in Vision help (the power button pressed twice, its icon): it listens at once, there being no
 * screen to find the microphone on. Not while it listens already; a reply being said stops, as a tap would */
void
vibe_window_listen (GtkWidget *window)
{
  Window *self = g_object_get_data (G_OBJECT (window), "dictate-window");

  if (!self)
    return;
  /* already listening, after a new text was said: the user's own press makes the turn theirs, so what they say
   * goes on to the model and is not dropped as a reply to the announcement (arch-a11y-b6 P2-d) */
  if (dictate_engine_get_state (self->engine) != DICTATE_IDLE)
    {
      if (self->message_turn != MESSAGE_TURN_NONE)
        g_message ("window: the power key during the listen after a new text: the turn is the user's");
      self->message_turn = MESSAGE_TURN_NONE;
      return;
    }
  vibe_window_toggle (window);
}

/* --- the power key held (vibe-main.c "hold") */

void
vibe_window_hold (GtkWidget *window, gboolean held, gboolean locked)
{
  Window *self = g_object_get_data (G_OBJECT (window), "dictate-window");
  DictateState state;

  if (!self || !self->talk)
    return;
  state = dictate_engine_get_state (self->engine);
  if (held)
    {
      g_message ("window: the power key is held: listening%s", locked ? ", the phone locked" : "");
      /* never the keyboard: the user speaks */
      dictate_stage_release_field (DICTATE_STAGE (self->stage));
      /* Agent stops speaking at once: the user wants to speak */
      if (dictate_talk_get_state (self->talk) != DICTATE_TALK_IDLE)
        {
          self->stopping_reply = TRUE;
          dictate_talk_stop (self->talk);
          self->stopping_reply = FALSE;
        }
      self->held = TRUE;
      self->drop_when_idle = FALSE;
      /* the user's own press during the listen Vibe opened after a new text: the turn is theirs, what they say goes
       * on to the model (arch-a11y-b6 P2-d, arch-a11y-b7) */
      if (self->message_turn != MESSAGE_TURN_NONE)
        g_message ("window: the power key during the listen after a new text: the turn is the user's");
      self->message_turn = MESSAGE_TURN_NONE;
      /* listening at once, as after a tap on the microphone (a turn already under way is held on) */
      dictate_engine_set_held (self->engine, TRUE);
      if (state == DICTATE_IDLE)
        listen_when_audio (self);
      self->hold_turn = TRUE;
    }
  else if (self->held)
    {
      /* Let go: Agent listens on until the speaker pauses (at once if they have), then what was said goes to the
       * model, as Android's assistant listens on after its long press. The key is mostly let go before the first
       * word: stopping here ended those turns with nothing heard, the microphone off. */
      self->held = FALSE;
      dictate_engine_set_held (self->engine, FALSE);
    }
  show_state (self);
  maybe_close (self);
}

void
vibe_window_hold_cancel (GtkWidget *window)
{
  Window *self = g_object_get_data (G_OBJECT (window), "dictate-window");
  DictateState state;

  if (!self || !self->talk || !self->held)
    return;
  g_message ("window: the power key's hold is given up: nothing is sent");
  g_clear_handle_id (&self->listen_wait_id, g_source_remove);
  self->held = FALSE;
  dictate_engine_set_held (self->engine, FALSE);
  state = dictate_engine_get_state (self->engine);
  /* what was heard goes, as when the microphone is stopped while listening */
  if (state == DICTATE_STARTING || state == DICTATE_LISTENING)
    {
      self->drop_when_idle = TRUE;
      dictate_engine_stop (self->engine);
    }
  show_state (self);
  maybe_close (self);
}

/* --- calls (dictate-calls.h): the app tells the window of them */

/* a window made only to announce a call, or for the power key held on a locked phone, never shown: it goes once the
 * call has stopped ringing (the key is let go) and all is quiet, and with it the models it loaded */
static gboolean
close_idle (gpointer data)
{
  GtkWidget *window = data;
  Window *self = g_object_get_data (G_OBJECT (window), "dictate-window");

  if (self && !gtk_widget_get_visible (window) && !self->ringing && !self->announcing && !self->held
      && !self->listen_wait_id && !self->missed_id && !self->message_expire_id && !self->pending_id
      && dictate_engine_get_state (self->engine) == DICTATE_IDLE
      && dictate_talk_get_state (self->talk) == DICTATE_TALK_IDLE)
    gtk_window_destroy (GTK_WINDOW (window));
  return G_SOURCE_REMOVE;
}

static void
maybe_close (Window *self)
{
  if (self->talk && !gtk_widget_get_visible (self->window) && !self->ringing)
    g_idle_add_full (G_PRIORITY_LOW, close_idle, g_object_ref (self->window), g_object_unref);
}

/* the call that rings, as get_current_call says it (only its name, or what kind of number; in private mode on the
 * speaker, not even the name). `data`: the areas, the private mode's bit above them */
#define CALLER_PRIVATE (1ull << 32)

static void
caller_thread (GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  guint64 bits = *(guint64 *) data;
  DictateToolContext ctx = { (guint32) bits, NULL, NULL, NULL, FALSE, FALSE };

  ctx.private_speaker = (bits & CALLER_PRIVATE) && !dictate_output_headphones (NULL);

  g_task_return_pointer (task, dictate_tools_run ("get_current_call", "{}", &ctx, 5000), g_free);
}

/* the caller's initials for the orb, from get_current_call: only a contact's name, never a number's digits */
static char *
caller_initials (const char *found)
{
  g_autoptr (JsonNode) root = found ? json_from_string (found, NULL) : NULL;
  JsonObject *o = root && JSON_NODE_HOLDS_OBJECT (root) ? json_node_get_object (root) : NULL;
  JsonArray *calls = o && json_object_has_member (o, "calls") ? json_object_get_array_member (o, "calls") : NULL;
  GString *initials = g_string_new (NULL);

  for (guint i = 0; calls && i < json_array_get_length (calls) && !initials->len; i++)
    {
      JsonObject *c = json_array_get_object_element (calls, i);
      const char *with = c ? json_object_get_string_member_with_default (c, "with", NULL) : NULL;
      g_auto (GStrv) words = NULL;

      if (!c || !json_object_get_boolean_member_with_default (c, "in_contacts", FALSE) || !with
          || !g_str_has_prefix (json_object_get_string_member_with_default (c, "state", ""), "ringing"))
        continue;
      words = g_strsplit_set (with, " -", -1);
      for (guint w = 0; words[w] && g_utf8_strlen (initials->str, -1) < 2; w++)
        if (*words[w] && g_unichar_isalpha (g_utf8_get_char (words[w])))
          g_string_append_unichar (initials, g_unichar_toupper (g_utf8_get_char (words[w])));
    }
  return g_string_free (initials, initials->len == 0);
}

/* Answer and Decline on the call's screen: the Phone's call service told at once, as the spoken ones are */
typedef struct {
  const char *tool;
  guint32 areas;
} CallTool;

static void
call_tool_thread (GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  CallTool *call = data;
  DictateToolContext ctx = { call->areas, NULL, NULL, NULL, FALSE, FALSE };

  g_task_return_pointer (task, dictate_tools_run (call->tool, "{}", &ctx, 5000), g_free);
}

static void
on_call_tool (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autofree char *outcome = g_task_propagate_pointer (G_TASK (result), NULL);

  g_message ("window: %s from the call's screen: %s", (const char *) data, outcome ? "done" : "failed");
}

static void
on_call_button (VibeosPressable *button, Window *self)
{
  CallTool *call = g_new (CallTool, 1);
  g_autoptr (GTask) task = g_task_new (NULL, NULL, on_call_tool, (gpointer) g_object_get_data (G_OBJECT (button),
                                                                                             "dictate-tool"));

  call->tool = g_object_get_data (G_OBJECT (button), "dictate-tool");
  call->areas = dictate_tools_areas (self->settings);
  g_task_set_task_data (task, call, g_free);
  g_task_run_in_thread (task, call_tool_thread);
  /* the announcement and the listening for an answer stop: the tap was the answer */
  self->stopping_reply = TRUE;
  dictate_talk_stop (self->talk);
  self->stopping_reply = FALSE;
  if (dictate_engine_get_state (self->engine) != DICTATE_IDLE)
    {
      self->drop_when_idle = TRUE;
      dictate_engine_stop (self->engine);
    }
  dictate_stage_clear_buttons (DICTATE_STAGE (self->stage));
}

static GtkWidget *
call_button (Window *self, const char *label, DictateStageButtonKind kind, const char *tool)
{
  GtkWidget *button = dictate_stage_add_button (DICTATE_STAGE (self->stage), label, kind);

  g_object_set_data (G_OBJECT (button), "dictate-tool", (gpointer) tool);
  g_signal_connect (button, "clicked", G_CALLBACK (on_call_button), self);
  return button;
}

static void
on_caller (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GtkWidget) window = data;
  Window *self = g_object_get_data (G_OBJECT (window), "dictate-window");
  g_autofree char *found = g_task_propagate_pointer (G_TASK (result), NULL);
  g_autofree char *text = NULL, *initials = NULL;
  DictateStage *stage;
  const char *language;

  if (!self || !found || !self->ringing)
    return;
  choose_language (self);
  language = dictate_engine_get_language (self->engine);
  if (!(text = dictate_calls_announce_text (language, found)))
    return;
  g_set_str (&self->ringing_found, found);
  g_message ("window: a call rings: it is announced");
  /* whatever went on stops: listening, the words so far dropped, and a reply */
  if (dictate_engine_get_state (self->engine) != DICTATE_IDLE)
    {
      self->drop_when_idle = TRUE;
      dictate_engine_stop (self->engine);
    }
  self->stopping_reply = TRUE;
  dictate_talk_stop (self->talk);
  self->stopping_reply = FALSE;
  /* B7: the caller in the orb, what Vibe says of the call, and Decline and Answer (the stage's: a card waiting gives
   * way to them) */
  card_drop (self, "a call came in");
  vibe_archive (self);
  stage = DICTATE_STAGE (self->stage);
  initials = caller_initials (found);
  dictate_stage_set_call_label (stage, _("Incoming call"));
  dictate_orb_set_look (dictate_stage_get_orb (stage), DICTATE_ORB_CALLER, initials);
  dictate_stage_set_who (stage, _("Vibe says"), FALSE);
  dictate_stage_set_reply (stage, text);
  dictate_stage_set_large_buttons (stage, TRUE);
  call_button (self, _("Decline"), DICTATE_STAGE_BUTTON_DANGER, "decline_call");
  call_button (self, _("Answer"), DICTATE_STAGE_BUTTON_PRIMARY, "answer_call");
  dictate_stage_set_hint (stage, NULL);
  self->reply_failed = FALSE;
  self->announcing = TRUE;
  dictate_talk_announce (self->talk, language, text);
}

void
vibe_window_announce_call (GtkWidget *window, guint id, gint64 created)
{
  Window *self = g_object_get_data (G_OBJECT (window), "dictate-window");
  g_autoptr (GTask) task = NULL;

  if (!self || !self->talk)
    return;
  self->ringing = id;
  /* the call log's row for it has this date (arch-a11y-b4 P2-b); a Phone that does not say: since about now */
  self->ringing_created = created;
  self->ringing_since = g_get_real_time () / 1000 - 5000;
  g_clear_pointer (&self->ringing_found, g_free);
  /* a card counting down waits at once, not after the caller is looked up (up to 5 s: normal-r1 P1-1) */
  countdown_wait (self);
  sync_volume_keys (self);
  if (self->caller)
    g_cancellable_cancel (self->caller);
  g_clear_object (&self->caller);
  self->caller = g_cancellable_new ();
  task = g_task_new (NULL, self->caller, on_caller, g_object_ref (window));
  {
    guint64 *bits = g_new (guint64, 1);

    *bits = dictate_tools_areas (self->settings)
            | (g_settings_get_boolean (self->settings, "talk-private") ? CALLER_PRIVATE : 0);
    g_task_set_task_data (task, bits, g_free);
  }
  g_task_run_in_thread (task, caller_thread);
}

/* a moment after a call stopped ringing, gone: the Phone app has logged it by now. Missed (not declined, not
 * answered elsewhere) is said, in Vision help: a blind user hears that the ringing ended unanswered */
static gboolean
missed_check (gpointer data)
{
  Window *self = data;
  g_autofree char *found = g_steal_pointer (&self->ringing_found);
  g_autofree char *text = NULL;

  self->missed_id = 0;
  /* not over a turn the user has started meanwhile ("who was that?"): what_did_i_miss has it (arch-a11y-b4 P2-a) */
  if (found && (dictate_engine_get_state (self->engine) != DICTATE_IDLE
                || dictate_talk_get_state (self->talk) != DICTATE_TALK_IDLE || self->hold_turn))
    g_message ("window: the call that rang is gone; the user is speaking: nothing said");
  else if (found && dictate_vision_help () && dictate_tools_call_missed (self->ringing_created, self->ringing_since)
      && (text = dictate_calls_missed_text (dictate_engine_get_language (self->engine), found)))
    {
      g_message ("window: the call that rang was missed: said");
      dictate_stage_set_who (DICTATE_STAGE (self->stage), _("Vibe says"), FALSE);
      dictate_stage_set_reply (DICTATE_STAGE (self->stage), text);
      if (dictate_talk_announce (self->talk, dictate_engine_get_language (self->engine), text))
        self->announce_subject = DICTATE_SUBJECT_CALLS;
      band_update (self);
    }
  maybe_close (self);
  return G_SOURCE_REMOVE;
}

void
vibe_window_call_stopped (GtkWidget *window, guint id, gboolean gone)
{
  Window *self = g_object_get_data (G_OBJECT (window), "dictate-window");

  if (!self || !self->talk || self->ringing != id)
    return;
  self->ringing = 0;
  /* gone while it rang (not answered: then it is on): perhaps missed */
  if (gone && self->ringing_found && dictate_vision_help ())
    {
      g_clear_handle_id (&self->missed_id, g_source_remove);
      self->missed_id = g_timeout_add_seconds (2, missed_check, self);
    }
  else
    g_clear_pointer (&self->ringing_found, g_free);
  /* answered or declined on the screen, or missed: no more announcing, and no listening for it */
  if (self->announcing)
    {
      self->announcing = FALSE;
      self->stopping_reply = TRUE;
      dictate_talk_stop (self->talk);
      self->stopping_reply = FALSE;
    }
  if (self->answer_listening && dictate_engine_get_state (self->engine) != DICTATE_IDLE)
    {
      self->drop_when_idle = TRUE;
      dictate_engine_stop (self->engine);
    }
  /* The call's screen goes, and its question with it: "Answer or decline?" left with no buttons reads as a question
   * still open (normal-r1 P2-3). The stage shows the conversation as it is again, which the announcement archived;
   * a call taken is the call's own stage (vibe_window_calls_changed) */
  dictate_stage_set_call_label (DICTATE_STAGE (self->stage), NULL);
  dictate_stage_clear_buttons (DICTATE_STAGE (self->stage));
  dictate_stage_set_large_buttons (DICTATE_STAGE (self->stage), FALSE);
  dictate_stage_set_reply (DICTATE_STAGE (self->stage), NULL);
  vibe_show (self);
  maybe_close (self);
}

void
vibe_window_alarm (GtkWidget *window, gboolean ringing)
{
  Window *self = g_object_get_data (G_OBJECT (window), "dictate-window");

  if (!self || !self->talk || self->alarm_on == !!ringing)
    return;
  self->alarm_on = !!ringing;
  g_message ("window: an alarm or a timer %s", ringing ? "rings: quiet" : "stopped");
  if (ringing)
    {
      /* what Vibe says and hears stops: the klaxon is not a turn, nor something to talk over */
      countdown_wait (self);
      talk_quiet (self, FALSE);
    }
  sync_volume_keys (self);
}

void
vibe_window_calls_changed (GtkWidget *window, GPtrArray *calls)
{
  Window *self = g_object_get_data (G_OBJECT (window), "dictate-window");

  DictateCall *on = NULL;

  gboolean any = calls && calls->len;

  if (!self || !self->talk)
    return;
  /* normal-r1 P1-1, P1-3: a call coming or going on stops a countdown, and Vibe's ear, which would hear the ringtone
   * or the call (the ear Vibe opened for "answer" on a call it announced stays). A ringing call Vibe does not
   * announce (quiet hours, Phone calls access off) hushes its voice too: one it announces does that itself */
  if (any)
    {
      gboolean unannounced = FALSE;

      for (guint i = 0; i < calls->len; i++)
        {
          DictateCall *c = calls->pdata[i];

          if ((c->state == DICTATE_CALL_INCOMING || c->state == DICTATE_CALL_WAITING) && c->id != self->ringing)
            unannounced = TRUE;
        }
      countdown_wait (self);
      if (unannounced && !self->announcing)
        {
          g_message ("window: a call Vibe does not announce: quiet");
          talk_quiet (self, FALSE);
        }
      else if (!self->calls_any && !self->answer_listening
               && (dictate_engine_get_state (self->engine) == DICTATE_STARTING
                   || dictate_engine_get_state (self->engine) == DICTATE_LISTENING))
        {
          g_message ("window: a call: Vibe stops listening");
          self->drop_when_idle = TRUE;
          dictate_engine_stop (self->engine);
        }
    }
  /* any call at all, ringing ones Vibe did not announce too (Phone calls access off): a held text waits for its end
   * (arch-a11y-b7 P2-l). Over, the quiet moment may say it */
  if (self->calls_any != any)
    {
      self->calls_any = any;
      if (!any)
        band_update (self);
      sync_volume_keys (self);
    }
  /* for the model: what "answer", "hang up" or "mute" would be about */
  dictate_talk_set_context (self->talk, dictate_calls_context (calls));
  /* F3: the call to show: one going on, else one on hold, else one being placed */
  for (guint i = 0; calls && i < calls->len; i++)
    {
      DictateCall *c = calls->pdata[i];

      if (c->state == DICTATE_CALL_ACTIVE)
        {
          on = c;
          break;
        }
      if (c->state == DICTATE_CALL_ONHOLD || c->state == DICTATE_CALL_DIALING || c->state == DICTATE_CALL_CONNECTING)
        on = on ? on : c;
    }
  if (!on)
    {
      if (!self->call_on)
        return;
      self->call_on = 0;
      g_clear_pointer (&self->call_info, g_free);
      g_clear_handle_id (&self->call_tick_id, g_source_remove);
      dictate_stage_set_title (DICTATE_STAGE (self->stage), _("Vibe"));
      dictate_stage_set_banner (DICTATE_STAGE (self->stage), NULL);
      vibe_show (self);
      return;
    }
  if (on->id != self->call_on)
    g_clear_pointer (&self->call_info, g_free);
  self->call_on = on->id;
  /* TRANSLATORS: in a call, the bar says so (a noun), over the call's stage and over what is asked in it */
  dictate_stage_set_title (DICTATE_STAGE (self->stage), C_("screen title: a call in progress", "Call"));
  self->call_connected = on->connected;
  self->call_state = on->state;
  if (!self->call_tick_id)
    self->call_tick_id = g_timeout_add_seconds (1, call_tick, self);
  call_fetch (self);
}

/* Agent's speaker: the replies spoken, or only written; kept in the settings */
/* Speak the replies, in Vibe's settings */
static void
on_speak_changed (GSettings *settings, const char *key, Window *self)
{
  gboolean speak = dictate_setting_on (self->settings, "talk-speak");

  /* Vision help on or off: its band comes or goes; turned on, the lesson is due (a11y-redesign-r7 §7.1) */
  if (g_str_equal (key, "vision-help"))
    {
      gboolean on = dictate_vision_help ();

      if (on && !self->vision_was)
        self->lesson_pending = TRUE;
      else if (!on)
        {
          self->lesson_pending = FALSE;
          g_clear_pointer (&self->lesson, vibe_lesson_free);
          sync_volume_keys (self);
        }
      self->vision_was = on;
      band_update (self);
      lesson_maybe_start (self);
    }
  self->speak_pending = FALSE;
  if (speak == dictate_talk_get_speak (self->talk))
    return;
  /* Vision help turned off (by voice, most likely) while Vibe says so: its own words are not cut off; the speaker
   * goes off once they are said (on_talk_state) */
  if (!speak && g_str_equal (key, "vision-help") && dictate_talk_get_state (self->talk) != DICTATE_TALK_IDLE)
    {
      self->speak_pending = TRUE;
      return;
    }
  /* stopped by the user: it does not go on to listen on its own */
  self->stopping_reply = TRUE;
  dictate_talk_set_speak (self->talk, speak);
  self->stopping_reply = FALSE;
}

/* Speech rate in Vibe's settings: the next sentence is at the new pace */
static void
on_speed_changed (GSettings *settings, const char *key, Window *self)
{
  dictate_talk_set_speed (self->talk, g_settings_get_double (settings, "talk-speed"));
}

static const VibeosAboutSection agent_legal[] = {
  { "Hearing", "What is said is heard on the phone: English, German and Spanish by "
               "<a href=\"https://github.com/moonshine-ai/moonshine\">Moonshine</a> and its tiny streaming models (MIT "
               "License), French, Italian and Russian by <a href=\"https://alphacephei.com/vosk/\">Vosk</a> and its "
               "small models (Apache License 2.0), on Microsoft's ONNX Runtime (MIT)." },
  { "Replies", "The replies are written by a language model on VibeOS's server, which the phone reaches with its "
               "own device id, or by a GGUF model on the phone itself with "
               "<a href=\"https://github.com/ggml-org/llama.cpp\">llama.cpp</a> (MIT License)." },
  { "Voice", "The replies are spoken on the phone by a <a href=\"https://github.com/rhasspy/piper\">Piper</a> voice "
             "(MIT License; Russian's is tiny-voca-ru, below), its sounds from "
             "<a href=\"https://github.com/espeak-ng/espeak-ng\">eSpeak NG</a> (GNU "
             "General Public License 3.0 or later), and the end of what is said is found by the "
             "<a href=\"https://github.com/snakers4/silero-vad\">Silero VAD</a> (MIT License). The English voice, "
             "Lessac, is trained on the Lessac recordings of the Blizzard Challenge 2013, which are under the "
             "<a href=\"https://www.cstr.ed.ac.uk/projects/blizzard/2013/lessac_blizzard2013/license.html\">"
             "Blizzard 2013 Lessac licence</a>: research use, no commercial use." },
  { "Russian voice", "Russian is spoken by <a href=\"https://huggingface.co/egnch/tiny-voca-ru\">tiny-voca-ru</a> "
                     "(Apache License 2.0, Evgeniy Chetvertkov), based on "
                     "<a href=\"https://github.com/n4ze3m/tiny-voca\">tiny-voca</a> (Apache License 2.0, Muhammed "
                     "Nazeem), in a man's or a woman's voice. Where each word's stress falls comes from "
                     "<a href=\"https://github.com/Den4ikAI/ruaccent\">ruaccent</a>'s dictionary and models (MIT "
                     "License). The voices are trained on the "
                     "<a href=\"https://huggingface.co/datasets/egnch/tiny-voca-ru-dataset\">tiny-voca-ru dataset</a> "
                     "(CC BY 4.0): synthetic speech generated by Qwen3-TTS." },
  { "Chotu voice", "English can instead be spoken by <a href=\"https://huggingface.co/KingNish/Chotu-TTS-v0.3\">"
                   "Chotu-TTS</a> v0.3 (Apache License 2.0, KingNish), when it is chosen in Settings, under Language: "
                   "a small streaming model distilled from "
                   "<a href=\"https://huggingface.co/hexgrad/Kokoro-82M\">Kokoro-82M</a> (Apache License 2.0, "
                   "trained on permissive and synthetic audio, as its card says), speaking with its eight speakers' "
                   "voices, its sounds from eSpeak NG in Kokoro's notation." },
  { "Downloads", "A language that is not installed can be downloaded in the app, each file checked against its "
                 "SHA-256 before it is used: its model from Moonshine's server (download.moonshine.ai) or Vosk's "
                 "(alphacephei.com), and its voice from <a href=\"https://huggingface.co/rhasspy/piper-voices\">"
                 "rhasspy/piper-voices</a> (MIT License), Russian's from egnch/tiny-voca-ru on Hugging Face and its "
                 "stress data from the tiny-voca-ru source on GitHub; the Chotu-TTS voice, once it is chosen, from "
                 "KingNish/Chotu-TTS-v0.3 there. The voices' recordings: Thorsten-Voice "
                 "(German), Davefx (Spanish), Paola (Italian) and Denis (Russian, before tiny-voca-ru), CC0; Lessac "
                 "(English), the Blizzard 2013 Lessac licence (research use, no commercial use); the SIWIS "
                 "French speech synthesis database, CC BY 4.0. The French and Italian voices are trained from the "
                 "Hi-Fi TTS voice of Cori Samuel (NVIDIA, CC BY 4.0)." },
  { NULL }
};

static const VibeosAboutInfo agent_about = { .name = "Vibe", .icon_name = "vibeos.Agent", .legal = agent_legal };

/* --- Agent's Settings, a page over the conversation (dictate-settings.h) */

static const char *
settings_language (gpointer data)
{
  Window *self = data;

  return dictate_engine_get_language (self->engine);
}

/* Settings says what a change means, once, aloud, even where replies are only written (normal-r1 P1-6, P1-7): the
 * speaker on for it, and back to the setting once it is said (speak_pending, on_talk_state) */
static void
settings_say (const char *language, const char *text, gpointer data)
{
  Window *self = data;

  self->speak_pending = FALSE;
  dictate_talk_set_speak (self->talk, TRUE);
  if (dictate_talk_announce (self->talk, language ? language : dictate_engine_get_language (self->engine), text))
    self->speak_pending = TRUE;
  else
    on_speak_changed (self->settings, "talk-speak", self);
}

static gboolean intro_maybe (gpointer data);

/* Settings › About Vibe › Introduction: the first run's introduction again, over the conversation (normal-r1 P2-27);
 * in Vision help, its lesson instead (intro_maybe) */
static void
settings_introduction (gpointer data)
{
  Window *self = data;

  g_message ("window: the introduction again, from Settings");
  g_settings_set_boolean (self->settings, "first-run", TRUE);
  vibeos_page_stack_pop_to_root (VIBEOS_PAGE_STACK (self->pages));
  if (!self->intro_id)
    self->intro_id = g_idle_add (intro_maybe, self);
}

/* Settings' Language page: what the language lacks is downloaded first, if the user wants it */
static void
settings_set_language (const char *language, gpointer data)
{
  Window *self = data;

  dictate_download_ensure (self->window, language, self->talk, on_language_ready, self);
}

static void
settings_back (gpointer data)
{
  Window *self = data;

  vibeos_page_stack_pop (VIBEOS_PAGE_STACK (self->pages));
}

static void
settings_about (gpointer data)
{
  Window *self = data;

  vibeos_about_present (self->window, &agent_about);
}

static void open_settings (gpointer data);
static void open_projects (gpointer data);
static void settings_open_projects (gpointer data);

/* the ⋮ at the top right, as in the other apps: Settings, and About last */
static void
on_stage_menu (DictateStage *stage, GtkWidget *anchor, gpointer data)
{
  Window *self = data;
  VibeosMenu *menu = vibeos_menu_new ();

  if (g_settings_get_boolean (self->settings, "dev-mode"))
    vibeos_menu_append (menu, _("Projects"), open_projects, self);
  vibeos_menu_append (menu, _("Settings"), open_settings, self);
  vibeos_menu_append_about (menu, &agent_about);
  vibeos_menu_present (menu, anchor);
}


/* a card from Settings' Coding agent page: the conversation again, with it */
static void
settings_show_card (DictateAction *action, gpointer data)
{
  Window *self = data;

  vibeos_page_stack_pop_to_root (VIBEOS_PAGE_STACK (self->pages));
  dictate_talk_propose_next (self->talk, action);
}

static void
open_settings (gpointer data)
{
  Window *self = data;
  DictateSettingsHooks hooks = {
    .settings = self->settings, .talk = self->talk, .language = settings_language,
    .set_language = settings_set_language, .back = settings_back,
    .pages = VIBEOS_PAGE_STACK (self->pages), .has_conversation = vibe_has_conversation,
    .clear_conversation = vibe_ask_clear, .about = settings_about, .show_card = settings_show_card,
    .open_projects = settings_open_projects, .say = settings_say, .introduction = settings_introduction, .data = self,
  };

  if (vibeos_page_stack_get_depth (VIBEOS_PAGE_STACK (self->pages)) > 1)
    return;
  /* what is heard while Settings is open does not go to the model: the listening stops, and what it heard is dropped */
  {
    DictateState state = dictate_engine_get_state (self->engine);

    if (state == DICTATE_STARTING || state == DICTATE_LISTENING)
      {
        self->drop_when_idle = TRUE;
        dictate_engine_stop (self->engine);
      }
  }
  vibeos_page_stack_push (VIBEOS_PAGE_STACK (self->pages), dictate_settings_page_new (self->window, &hooks));
}

/* a sentence from the Projects pages, as if typed: back to the conversation with it asked */
static void
projects_say (const char *text, gpointer data)
{
  Window *self = data;

  vibeos_page_stack_pop_to_root (VIBEOS_PAGE_STACK (self->pages));
  vibe_send (self, text, NULL, DICTATE_ASK_TAPPED);
}

/* the card the tool proposes comes to the conversation as the model's own would */
static void
projects_propose (DictateAction *action, gpointer data)
{
  Window *self = data;

  dictate_talk_propose_next (self->talk, action);
}

/* the coding agent's card for a task written on a project's page: the same tool the model would call, without the
 * model, so the card is there whatever it says */
static void
projects_ask (const char *project, const char *task, gpointer data)
{
  Window *self = data;
  g_autoptr (JsonBuilder) b = json_builder_new ();
  g_autoptr (JsonGenerator) g = json_generator_new ();
  g_autoptr (JsonNode) root = NULL;
  g_autofree char *args = NULL, *result = NULL;
  DictateToolContext ctx = { dictate_tools_areas (self->settings), settings_language (self), projects_propose, self,
                             FALSE, FALSE };

  json_builder_begin_object (b);
  json_builder_set_member_name (b, "project");
  json_builder_add_string_value (b, project);
  json_builder_set_member_name (b, "task");
  json_builder_add_string_value (b, task);
  json_builder_end_object (b);
  root = json_builder_get_root (b);
  json_generator_set_root (g, root);
  args = json_generator_to_data (g, NULL);
  vibeos_page_stack_pop_to_root (VIBEOS_PAGE_STACK (self->pages));
  result = dictate_tools_run ("dev_propose_session", args, &ctx, 20000);
  if (result && strstr (result, "\"error\""))
    {
      g_message ("projects: the agent's card: %s", result);
      vibeos_snackbar_show (self->snackbar, _("The coding agent could not be asked: see Settings, Coding agent"), NULL,
                            NULL, NULL, VIBEOS_SNACKBAR_LONG);
    }
}

static void
push_projects (Window *self)
{
  DictateProjectsHooks hooks = { .say = projects_say, .ask = projects_ask, .data = self };

  vibeos_page_stack_push (VIBEOS_PAGE_STACK (self->pages), dictate_projects_page_new (self->window, VIBEOS_PAGE_STACK (self->pages), &hooks));
}

/* from the menu, over the conversation */
static void
open_projects (gpointer data)
{
  Window *self = data;

  if (vibeos_page_stack_get_depth (VIBEOS_PAGE_STACK (self->pages)) > 1)
    return;
  push_projects (self);
}

/* from Settings › Making apps, over it */
static void
settings_open_projects (gpointer data)
{
  push_projects (data);
}

/* --- Vibe's introduction, once (dictate-onboarding.h) */

static void
intro_set_language (const char *language, gpointer data)
{
  on_language_ready (language, data);
}

static void
intro_done (const char *said, GBytes *audio, gpointer data)
{
  Window *self = data;

  vibeos_page_stack_pop (VIBEOS_PAGE_STACK (self->pages));
  if (!said)
    return;
  if (!*said)
    {
      talk_listen (self);
      show_state (self);
      return;
    }
  /* a thing to try, tapped: the user's own question, not their voice */
  vibe_send (self, said, audio, audio ? DICTATE_ASK_NONE : DICTATE_ASK_TAPPED);
}

/* on the window's first showing, unless a call rings (the window shown for it): the introduction, if it is due */
static gboolean
intro_maybe (gpointer data)
{
  Window *self = data;
  DictateOnboardingHooks hooks = {
    .language = settings_language, .set_language = intro_set_language, .done = intro_done, .data = self,
  };
  GtkWidget *intro;

  self->intro_id = 0;
  if (!g_settings_get_boolean (self->settings, "first-run") || self->ringing
      || vibeos_page_stack_get_depth (VIBEOS_PAGE_STACK (self->pages)) > 1)
    return G_SOURCE_REMOVE;
  /* Vision help already on (turned on in System Settings, or by a helper): the sighted intro would run over it, and
   * the lesson, made for the mode, would never start. The lesson instead (normal-r1 P1-8 c) */
  if (dictate_vision_help ())
    {
      g_message ("window: first run in Vision help: the lesson, not the intro");
      g_settings_set_boolean (self->settings, "first-run", FALSE);
      self->lesson_pending = TRUE;
      lesson_maybe_start (self);
      return G_SOURCE_REMOVE;
    }
  intro = dictate_onboarding_new (self->window, self->settings, self->talk, &hooks);
  g_set_weak_pointer (&self->intro, intro);
  vibeos_page_stack_push (VIBEOS_PAGE_STACK (self->pages), intro);
  dictate_onboarding_start (intro);
  return G_SOURCE_REMOVE;
}

static void
on_window_map (GtkWidget *window, Window *self)
{
  g_message ("window: shown");
  if (!self->intro_id)
    self->intro_id = g_idle_add (intro_maybe, self);
  update_seen (self);
}

/* --- out of sight: Vibe's window that nobody can see and that has nothing going on closes, and its models (the
 * voice, the speech model, the language model on the phone) go with it; with no window left Vibe ends, unless
 * Announce calls keeps it (vibe-main.c). The owner, 2026-11-27: whatever runs in the background must not drain
 * the battery. An introduction the session showed under the lock screen kept its window, voice and models all
 * session (an S20, 11-27).
 *
 * Seen is shown, not suspended (the shell suspends a window it hides) and in front: Recents, the shade and the lock
 * screen take the focus (on_window_active says the same). A window never in front is out of sight. The conversation
 * is kept on the phone (dictate-history.h), so a window closed this way opens again as it was, as after Recents
 * closed it. A window never shown (a call announced, the power key held on a locked phone) goes by close_idle ()
 * instead. */

#define UNSEEN_CLOSE_S  60      /* out of sight and idle this long, the window closes */

static guint
unseen_close_s (void)
{
  const char *s = g_getenv ("DICTATE_TEST_UNSEEN_S");

  return s && *s ? (guint) g_ascii_strtoull (s, NULL, 10) : UNSEEN_CLOSE_S;
}

static gboolean
vibe_seen (Window *self)
{
  GtkWindow *window = GTK_WINDOW (self->window);

  return gtk_widget_get_mapped (self->window) && !gtk_window_is_suspended (window) && gtk_window_is_active (window);
}

/* a card's step is running: an install, or a sign-in waiting for the user to finish in the browser. Closing then
 * ends it: the sign-in's local page (Codex's port 1455) goes away with Vibe, and the browser has nowhere to come back */
static gboolean
card_is_running (Window *self)
{
  Card *card = self->card ? g_object_get_data (G_OBJECT (self->card), "dictate-card") : NULL;

  return card && card->action && dictate_action_is_running (card->action);
}

/* something that closing would cut short: a call, listening, a reply, the lock screen asked for the PIN, a card
 * counting down or running, the introduction saying or hearing a step, a language downloading */
static gboolean
vibe_busy (Window *self)
{
  return card_is_running (self) || self->ringing || self->announcing || self->held || self->confirming || self->call_on || self->countdown_id
         || dictate_engine_get_state (self->engine) != DICTATE_IDLE
         || dictate_talk_get_state (self->talk) != DICTATE_TALK_IDLE
         || (self->intro && dictate_onboarding_busy (self->intro))
         || dictate_download_running ();
}

static gboolean
on_unseen (gpointer data)
{
  Window *self = data;

  /* looked at again in as long */
  if (vibe_busy (self) || g_get_monotonic_time () < self->reply_keep_until)
    return G_SOURCE_CONTINUE;
  self->unseen_id = 0;
  g_message ("window: out of sight and idle for %u s: it closes, and Vibe's models with it", unseen_close_s ());
  gtk_window_close (GTK_WINDOW (self->window));
  return G_SOURCE_REMOVE;
}

static void
update_seen (Window *self)
{
  if (!self->talk)
    return;
  if (vibe_seen (self))
    {
      if (self->unseen_id)
        g_message ("window: in sight");
      g_clear_handle_id (&self->unseen_id, g_source_remove);
    }
  /* hidden by the app itself, it is closing or was never shown: not this */
  else if (!self->unseen_id && gtk_widget_get_visible (self->window))
    {
      g_message ("window: out of sight");
      self->unseen_id = g_timeout_add_seconds (unseen_close_s (), on_unseen, self);
    }
}

/* the shell's back gesture asks the accessibility tree: a dialog showing means "send Escape", nothing means "leave
 * the app". So the marker shows while a page is over the conversation, and Escape takes that page off. */
static gboolean face_shown (Window *self);

static void
on_top_changed (VibeosPageStack *pages, Window *self)
{
  guint depth = vibeos_page_stack_get_depth (pages);
  gboolean back_to_face = depth == 1 && self->page_depth > 1;

  self->page_depth = depth;
  gtk_widget_set_visible (self->marker, depth > 1);
  /* the volume keys are the card's only with nothing over it; the back probe only on the face itself */
  sync_volume_keys (self);
  probe_sync (self);
  /* the lesson waits while a page is over the face, and goes on when it goes */
  if (self->lesson)
    band_update (self);
  /* back from Settings to the face: said, as going home is, and the face's text no longer "Settings" (a11y-r9
   * P2-3); a lesson says its own line as it goes on, and a call or a turn is not talked over */
  if (back_to_face && !self->going_home && face_shown (self) && !self->lesson && !self->ringing && !self->call_on
      && !self->announcing && !user_turn (self))
    face_say (self, dictate_offline_status_line (dictate_engine_get_language (self->engine), DICTATE_STATUS_HOME));
}

static gboolean
on_back_key (GtkWidget *widget, GVariant *args, gpointer data)
{
  Window *self = data;

  if (vibeos_page_stack_pop (VIBEOS_PAGE_STACK (self->pages)))
    return TRUE;
  /* the conversation itself: back leaves full screen; not the face's, which is the mode's own */
  if (!gtk_window_is_fullscreen (GTK_WINDOW (self->window)) || self->face_full)
    return FALSE;
  gtk_window_unfullscreen (GTK_WINDOW (self->window));
  return TRUE;
}

/* the button beside the ⋮: full screen, out of which the back gesture (or Back, Escape) takes the window */
static void
on_full_leave (gpointer data)
{
  Window *self = data;

  gtk_window_unfullscreen (GTK_WINDOW (self->window));
}

static void
on_stage_fullscreen (DictateStage *stage, Window *self)
{
  if (gtk_window_is_fullscreen (GTK_WINDOW (self->window)))
    gtk_window_unfullscreen (GTK_WINDOW (self->window));
  else
    {
      gtk_window_fullscreen (GTK_WINDOW (self->window));
      /* the button that brought it is gone with the header: the way out, said and at hand (normal-r1 P2-11) */
      /* TRANSLATORS: a notice when Vibe's conversation goes full screen */
      vibeos_snackbar_show (self->snackbar, _("Full screen. Swipe in from the side to leave."),
                            /* TRANSLATORS: that notice's button: out of full screen */
                            C_("full screen", "Leave"), on_full_leave, self, ACTION_NOTICE_MS);
    }
}

static void
on_fullscreened (GtkWindow *window, GParamSpec *pspec, Window *self)
{
  gboolean full = gtk_window_is_fullscreen (window);

  /* the header slides up out of the way (or back down) while the conversation grows (or shrinks) with it */
  dictate_stage_set_header_shown (DICTATE_STAGE (self->stage), !full);
  /* the shell's top-edge gesture took the face out of full screen: the user's to choose, and the face's own again
   * only with the mode or the helper's view changing (a11y-r9 P2-10) */
  if (!full && self->face_full)
    {
      g_message ("window: the face out of full screen by the user");
      self->face_full = FALSE;
    }
  probe_sync (self);
}

/* the face in front, with no page over it */
static gboolean
face_shown (Window *self)
{
  return self->views && gtk_stack_get_visible_child (GTK_STACK (self->views)) == self->face && !face_covered (self);
}

/* The shell's back gesture leaves an app that shows neither a Back button nor a dialog. In full screen the probe is
 * that button, which leaves full screen. On the face it is there too, and does nothing, or the gesture
 * (30 dp on each long edge, where the hand holding the phone rests) would put Vibe away, silently (a11y-r9 P1-2) */
static void
probe_sync (Window *self)
{
  gboolean face = face_shown (self);

  if (!self->back_probe)
    return;
  if (face)
    gtk_accessible_reset_property (GTK_ACCESSIBLE (self->back_probe), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION);
  else
    gtk_accessible_update_property (GTK_ACCESSIBLE (self->back_probe), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
                                    _("Exit full screen"), -1);
  gtk_widget_set_visible (self->back_probe,
                          face || (gtk_window_is_fullscreen (GTK_WINDOW (self->window)) && !self->face_full));
}

static void
on_back_probe (GtkButton *button, Window *self)
{
  if (face_shown (self))
    {
      g_message ("window: back on the face: it stays");
      return;
    }
  gtk_window_unfullscreen (GTK_WINDOW (self->window));
}

/* --- the window */

static gboolean
on_close_request (GtkWindow *window, Window *self)
{
  DictateState state = dictate_engine_get_state (self->engine);

  /* a card nobody tapped goes with the window (a step that runs goes on to its end) */
  card_drop (self, "the user closed Vibe");
  self->stopping_reply = TRUE;
  dictate_talk_stop (self->talk);
  self->stopping_reply = FALSE;
  if (state == DICTATE_IDLE)
    return FALSE;
  /* the words already said are heard to their end, then it closes */
  self->close_when_idle = TRUE;
  dictate_engine_stop (self->engine);
  gtk_widget_set_visible (GTK_WIDGET (window), FALSE);
  return TRUE;
}

static void
window_free (gpointer data)
{
  Window *self = data;

  g_signal_handlers_disconnect_by_data (self->env, self);
  g_clear_handle_id (&self->intro_id, g_source_remove);
  g_clear_weak_pointer (&self->intro);
  g_clear_handle_id (&self->unseen_id, g_source_remove);
  g_clear_handle_id (&self->countdown_id, g_source_remove);
  g_clear_handle_id (&self->call_tick_id, g_source_remove);
  g_clear_handle_id (&self->missed_id, g_source_remove);
  g_clear_handle_id (&self->listen_wait_id, g_source_remove);
  g_clear_pointer (&self->ringing_found, g_free);
  g_clear_pointer (&self->read_action, dictate_action_unref);
  g_clear_handle_id (&self->read_back_id, g_source_remove);
  g_clear_handle_id (&self->message_expire_id, g_source_remove);
  g_clear_handle_id (&self->colours_id, g_source_remove);
  g_clear_handle_id (&self->message_keys_id, g_source_remove);
  g_free (self->pending_from);
  g_free (self->pending_text);
  g_clear_handle_id (&self->helper_id, g_source_remove);
  g_clear_handle_id (&self->tick_id, g_source_remove);
  g_clear_handle_id (&self->lesson_pause_id, g_source_remove);
  g_clear_pointer (&self->lesson, vibe_lesson_free);
  g_free (self->face_decision);
  g_free (self->face_spoken);
  g_free (self->message_who);
  if (self->status_fetch)
    g_cancellable_cancel (self->status_fetch);
  g_clear_object (&self->status_fetch);
  if (self->call_fetch)
    g_cancellable_cancel (self->call_fetch);
  g_clear_object (&self->call_fetch);
  g_clear_pointer (&self->call_info, g_free);
  g_clear_weak_pointer (&self->call_banner);
  g_clear_weak_pointer (&self->call_banner_text);
  g_clear_pointer (&self->call_banner_key, g_free);
  if (self->caller)
    g_cancellable_cancel (self->caller);
  g_clear_object (&self->caller);
  g_signal_handlers_disconnect_by_data (self->engine, self);
  dictate_engine_stop (self->engine);
  g_clear_object (&self->engine);
  g_clear_pointer (&self->hands_free, dictate_hands_free_free);
  g_signal_handlers_disconnect_by_data (self->talk, self);
  g_clear_object (&self->talk);
  if (self->confirming)
    g_cancellable_cancel (self->confirming);
  g_clear_object (&self->confirming);
  g_string_free (self->heard, TRUE);
  g_free (self->said);
  g_free (self->ex_said);
  g_clear_pointer (&self->ex_audio, g_bytes_unref);
  g_string_free (self->ex_reply, TRUE);
  g_free (self->ex_note);
  g_free (self->ex_access);
  g_clear_pointer (&self->history, g_ptr_array_unref);
  g_signal_handlers_disconnect_by_data (self->settings, self);
  dictate_vision_unwatch (self->vision_watch);
  g_clear_object (&self->settings);
  if (self->locale_sub)
    g_dbus_connection_signal_unsubscribe (self->locale_bus, self->locale_sub);
  g_clear_object (&self->locale_bus);
  g_strfreev (self->session_languages);
  g_free (self->speaking);
  g_free (self->notice_shown);
  g_free (self);
  /* only now: the talk's going above joins its threads, the wait the watchdog is for */
  vibe_watchdog_release ();
}

/* Vibe's: the conversation, its column kept to a phone's width in the middle of a wider window */
static GtkWidget *
vibe_content (Window *self)
{
  GtkWidget *overlay = gtk_overlay_new ();

  self->stage = dictate_stage_new (self->engine);
  dictate_stage_set_typing (DICTATE_STAGE (self->stage), TRUE);
  g_signal_connect (self->stage, "tapped", G_CALLBACK (on_stage_tapped), self);
  /* (no long press on the conversation: a low-vision reader rests a finger to keep the place, and a slow press is not
   * a wish to clear it all; Settings › Clear conversation stays: normal-r1 P2-10) */
  g_signal_connect (self->stage, "typed", G_CALLBACK (on_stage_typed), self);
  g_signal_connect (self->stage, "field-pressed", G_CALLBACK (on_stage_field_pressed), self);
  g_signal_connect (self->stage, "menu", G_CALLBACK (on_stage_menu), self);
  g_signal_connect (self->stage, "fullscreen", G_CALLBACK (on_stage_fullscreen), self);
  dictate_stage_set_column (DICTATE_STAGE (self->stage), COLUMN_MAX);
  gtk_widget_add_css_class (overlay, "dictate-stage");
  self->face = vibe_face_new ();
  g_signal_connect_swapped (self->face, "talk", G_CALLBACK (on_face_talk), self);
  g_signal_connect_swapped (self->face, "status", G_CALLBACK (on_face_status), self);
  g_signal_connect (self->face, "half-tapped", G_CALLBACK (on_face_half_tapped), self);
  g_signal_connect (self->face, "choose", G_CALLBACK (on_face_choose), self);
  g_signal_connect_swapped (self->face, "summary-tapped", G_CALLBACK (on_face_summary), self);
  g_signal_connect_swapped (self->face, "helper", G_CALLBACK (on_face_helper), self);
  g_signal_connect_swapped (self->face, "settings", G_CALLBACK (on_face_settings), self);
  g_signal_connect_swapped (self->face, "repeat", G_CALLBACK (on_face_repeat), self);
  self->views = gtk_stack_new ();
  gtk_stack_set_transition_type (GTK_STACK (self->views), GTK_STACK_TRANSITION_TYPE_NONE);
  gtk_stack_add_named (GTK_STACK (self->views), self->stage, "stage");
  gtk_stack_add_named (GTK_STACK (self->views), self->face, "face");
  gtk_overlay_set_child (GTK_OVERLAY (overlay), self->views);
  self->snackbar = VIBEOS_SNACKBAR (vibeos_snackbar_new ());
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), GTK_WIDGET (self->snackbar));
  return overlay;
}

GtkWidget *
vibe_window_new (GtkApplication *app)
{
  Window *self = g_new0 (Window, 1);
  GtkWidget *content;

  /* the main loop watched while a window is there: every turn has one (vibe-watchdog.h) */
  vibe_watchdog_hold ();
  self->window = vibeos_window_new (app);
  self->env = dictate_env_start ();
  self->engine = dictate_engine_new ();
  /* the assistant's microphone: a car's or a headset's while one is connected (dictate-handsfree.h) */
  dictate_engine_set_role (self->engine, "Assistant");
  self->hands_free = dictate_hands_free_new ();
  self->talk = dictate_talk_new ();
  self->heard = g_string_new (NULL);
  self->ex_reply = g_string_new (NULL);
  self->history = g_ptr_array_new_with_free_func ((GDestroyNotify) dictate_history_entry_free);
  self->settings = g_settings_new ("vibeos.Dictate");
  g_object_set_data_full (G_OBJECT (self->window), "dictate-window", self, window_free);
  gtk_window_set_title (GTK_WINDOW (self->window), _("Vibe"));

  content = vibe_content (self);
  {
    GtkWidget *outer = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
    GtkEventController *shortcuts = gtk_shortcut_controller_new ();
    GtkShortcutAction *back = gtk_callback_action_new (on_back_key, self, NULL);

    self->pages = vibeos_page_stack_new ();
    gtk_widget_set_vexpand (self->pages, TRUE);
    vibeos_page_stack_set_root (VIBEOS_PAGE_STACK (self->pages), content);
    g_signal_connect (self->pages, "top-changed", G_CALLBACK (on_top_changed), self);
    gtk_box_append (GTK_BOX (outer), self->pages);
    self->marker = g_object_new (GTK_TYPE_BOX, "accessible-role", GTK_ACCESSIBLE_ROLE_DIALOG, NULL);
    gtk_accessible_update_property (GTK_ACCESSIBLE (self->marker), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                    _("Vibe"), -1);
    gtk_widget_set_can_target (self->marker, FALSE);
    gtk_widget_set_visible (self->marker, FALSE);
    gtk_box_append (GTK_BOX (outer), self->marker);
    vibeos_window_set_content (GTK_WINDOW (self->window), outer);
    /* Full screen has no header, and back leaves it. The shell's back gesture asks the window over the accessibility
     * bus whether a Back button shows in its top band and clicks one it finds (the Terminal's way, extension/a11y.js):
     * so in full screen there is one that no one sees or touches */
    self->back_probe = gtk_button_new ();
    gtk_widget_set_focusable (self->back_probe, FALSE);
    gtk_widget_set_can_target (self->back_probe, FALSE);
    gtk_widget_set_halign (self->back_probe, GTK_ALIGN_START);
    gtk_widget_set_valign (self->back_probe, GTK_ALIGN_START);
    gtk_widget_set_opacity (self->back_probe, 0);
    gtk_accessible_update_property (GTK_ACCESSIBLE (self->back_probe), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Back"), -1);
    gtk_accessible_update_property (GTK_ACCESSIBLE (self->back_probe), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
                                    _("Exit full screen"), -1);
    gtk_widget_set_visible (self->back_probe, FALSE);
    g_signal_connect (self->back_probe, "clicked", G_CALLBACK (on_back_probe), self);
    gtk_overlay_add_overlay (vibeos_window_get_overlay (self->window), self->back_probe);
    g_signal_connect (self->window, "notify::fullscreened", G_CALLBACK (on_fullscreened), self);
    /* the helper's view: each touch or key keeps it 2 minutes more (normal-r1 P2-12) */
    {
      GtkEventController *legacy = gtk_event_controller_legacy_new ();

      gtk_event_controller_set_propagation_phase (legacy, GTK_PHASE_CAPTURE);
      g_signal_connect (legacy, "event", G_CALLBACK (on_helper_touch), self);
      gtk_widget_add_controller (self->window, legacy);
    }
    /* Back, Escape, Alt+Left: the page over the conversation goes */
    gtk_shortcut_controller_add_shortcut (GTK_SHORTCUT_CONTROLLER (shortcuts),
                                          gtk_shortcut_new (gtk_keyval_trigger_new (GDK_KEY_Escape, 0),
                                                            g_object_ref (back)));
    gtk_shortcut_controller_add_shortcut (GTK_SHORTCUT_CONTROLLER (shortcuts),
                                          gtk_shortcut_new (gtk_keyval_trigger_new (GDK_KEY_Left, GDK_ALT_MASK),
                                                            g_object_ref (back)));
    gtk_shortcut_controller_add_shortcut (GTK_SHORTCUT_CONTROLLER (shortcuts),
                                          gtk_shortcut_new (gtk_keyval_trigger_new (GDK_KEY_Back, 0), back));
    gtk_widget_add_controller (self->window, shortcuts);
  }

  g_signal_connect (self->env, "changed", G_CALLBACK (on_env_changed), self);
  /* the language, picked here or in Settings, followed while the window is open */
  g_signal_connect (self->settings, "changed::language", G_CALLBACK (on_language_key), self);
  if (g_application_get_dbus_connection (G_APPLICATION (app)))
    {
      self->locale_bus = g_object_ref (g_application_get_dbus_connection (G_APPLICATION (app)));
      self->locale_sub = g_dbus_connection_signal_subscribe (self->locale_bus, NULL, "vibeos.Locale", "Changed",
                                                             "/vibeos/Locale", NULL, G_DBUS_SIGNAL_FLAGS_NONE,
                                                             on_session_language, self, NULL);
    }
  g_signal_connect (self->engine, "text", G_CALLBACK (on_text), self);
  g_signal_connect (self->engine, "state-changed", G_CALLBACK (on_state_changed), self);
  g_signal_connect (self->engine, "error", G_CALLBACK (on_error), self);
  g_signal_connect (self->talk, "reply", G_CALLBACK (on_talk_reply), self);
  g_signal_connect (self->talk, "state-changed", G_CALLBACK (on_talk_state), self);
  g_signal_connect (self->talk, "error", G_CALLBACK (on_talk_error), self);
  g_signal_connect (self->talk, "status", G_CALLBACK (on_talk_status), self);
  g_signal_connect (self->talk, "propose", G_CALLBACK (on_talk_propose), self);
  g_signal_connect (self->talk, "busy", G_CALLBACK (on_talk_busy), self);
  g_signal_connect (self->talk, "refused", G_CALLBACK (on_talk_refused), self);
  g_signal_connect (self->talk, "acted", G_CALLBACK (on_talk_acted), self);
  g_signal_connect (self->talk, "reply-info", G_CALLBACK (on_talk_reply_info), self);
  g_signal_connect (self->talk, "written", G_CALLBACK (on_talk_written), self);
  g_signal_connect (self->talk, "no-access", G_CALLBACK (on_talk_no_access), self);
  g_signal_connect (self->talk, "tool", G_CALLBACK (on_talk_tool), self);
  g_signal_connect (self->talk, "suggestions", G_CALLBACK (on_talk_suggestions), self);
  g_signal_connect (self->talk, "choices", G_CALLBACK (on_talk_choices), self);
  g_signal_connect (self->talk, "facts", G_CALLBACK (on_talk_facts), self);
  g_signal_connect (self->talk, "person", G_CALLBACK (on_talk_person), self);
  dictate_talk_set_speed (self->talk, g_settings_get_double (self->settings, "talk-speed"));
  dictate_talk_set_speak (self->talk, dictate_setting_on (self->settings, "talk-speak"));
  g_signal_connect (self->settings, "changed::talk-speak", G_CALLBACK (on_speak_changed), self);
  /* Vision help speaks the replies whatever the switch says */
  self->vision_watch = dictate_vision_watch (G_CALLBACK (on_speak_changed), self);
  self->vision_was = dictate_vision_help ();
  g_signal_connect (self->settings, "changed::talk-speed", G_CALLBACK (on_speed_changed), self);
  dictate_owner_probe ();
  vibe_restore (self);
  g_signal_connect (self->window, "notify::is-active", G_CALLBACK (on_window_active), self);
  g_signal_connect_swapped (self->window, "notify::suspended", G_CALLBACK (update_seen), self);
  g_signal_connect_swapped (self->window, "unmap", G_CALLBACK (update_seen), self);
  g_signal_connect (self->window, "map", G_CALLBACK (on_window_map), self);
  g_signal_connect (self->window, "close-request", G_CALLBACK (on_close_request), self);
  /* and Agent's model and voice load while the window comes up (language_changed): the first answer is sooner */
  choose_language (self);
  show_notices (self);
  show_state (self);
  return self->window;
}
