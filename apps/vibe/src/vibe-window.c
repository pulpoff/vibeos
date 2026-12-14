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
  gboolean reply_failed;        /* the reply going on failed: its end is no "done" */
  DictateTalkState talk_state;  /* the last one seen */
  guint ringing;                /* the call being announced, while it rings */
  gboolean announcing;          /* the announcement is being said: then Agent listens for the answer */
  gboolean answer_listening;    /* and listens for it */
  gboolean held;                /* the power key is held (vibe_window_hold): no pause ends the turn */
  gboolean hold_turn;           /* the last turn was the power key's: no listening again after the reply */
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

static void
on_env_changed (DictateEnv *env, Window *self)
{
  show_notices (self);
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

/* Android's single-choice list (dictate-download-dialog.h), from Vibe's settings: what a language lacks, its voice
 * too, is downloaded first, if the user wants it, and until it is all in, the language stays as it was */
static void
choose_language_dialog (Window *self)
{
  dictate_download_choose_language (self->window, dictate_engine_get_language (self->engine), self->talk,
                                    on_language_ready, self);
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
static void maybe_close (Window *self);
static void vibe_show (Window *self);
static gboolean asks_for_help (const char *said);
static void vibe_help (Window *self, gboolean offline);

/* a proposed action's card (below): the action, and the line that says what became of it */
typedef struct {
  DictateAction *action;
  GtkWidget *state;             /* what became of it */
  GtkWidget *go;                /* its button, while it is on the stage (weak) */
  GtkWidget *entry;             /* its field to type in while it runs (a sign-in code), NULL for none */
  GtkWidget *entry_label;       /* over it */
  GtkWidget *send;              /* what was typed goes with it (weak) */
  GCancellable *stop;           /* a step that waits (dictate_action_can_stop ()): its Cancel stops it */
} Card;

static void card_stop (Card *card);

static void countdown_stop (Window *self);
static void countdown_wait (Window *self);
static gboolean card_said (Window *self, const char *said, GBytes *audio);

/* the exchange on the screen goes up among the earlier ones, and the page is new */
static void
vibe_archive (Window *self)
{
  DictateHistoryEntry *entry;

  if (self->card)
    {
      /* a proposal nobody tapped: it is dropped, nothing runs (and a step that waits stops) */
      Card *card = g_object_get_data (G_OBJECT (self->card), "dictate-card");

      countdown_stop (self);
      dictate_action_cancel (card->action);
      card_stop (card);
      if (!self->ex_note)
        self->ex_note = g_strdup (_("Not carried out"));
      self->card = NULL;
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
    }
  g_clear_pointer (&self->ex_said, g_free);
  g_string_truncate (self->ex_reply, 0);
  g_clear_pointer (&self->ex_note, g_free);
  g_clear_pointer (&self->ex_audio, g_bytes_unref);
  g_clear_pointer (&self->ex_access, g_free);
  self->ex_refused = self->ex_done = self->ex_undo = self->silence = self->help = self->ex_opened = FALSE;
  self->ex_android = FALSE;
  self->ex_typed = FALSE;
  g_clear_pointer (&self->ex_suggestions, g_strfreev);
  g_clear_pointer (&self->ex_person, g_free);
  self->ex_choices = FALSE;
  self->reply_flags = 0;
  dictate_stage_reset (DICTATE_STAGE (self->stage));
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
        g_array_append_val (exchanges, ((DictateExchange) { entry->said, entry->reply }));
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
  /* the cue plays while the microphone opens: it is over before the first words are heard */
  dictate_cue_play (self->settings, DICTATE_CUE_LISTENING);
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

  /* the window gone from the foreground in the countdown: nothing goes by itself unseen; the card waits */
  if (card && (!gtk_widget_get_mapped (self->window) || !gtk_window_is_active (GTK_WINDOW (self->window))))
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
  else if (listening && dictate_action_get_tap_only (card->action))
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
  if (card->go)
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
  if (self->reply_failed || !gtk_widget_get_mapped (self->window)
      || !gtk_window_is_active (GTK_WINDOW (self->window)))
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
  if (self->card != widget)
    return;
  countdown_stop (self);
  self->card = NULL;
  g_free (self->ex_note);
  self->ex_note = g_strdup (state);
  self->ex_done = done;
  dictate_stage_clear_buttons (DICTATE_STAGE (self->stage));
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
  Window *self = root ? g_object_get_data (G_OBJECT (root), "dictate-window") : NULL;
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
      gtk_widget_set_visible (card->entry, FALSE);
      gtk_widget_set_visible (card->entry_label, FALSE);
    }
  if (card->send)
    gtk_widget_set_sensitive (card->send, FALSE);
  if (!self)
    return;
  card_settle (self, widget, done ? done : g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED) ? _("Cancelled")
                                                                                                   : error->message,
               done != NULL);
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
      gtk_widget_set_visible (card->entry, TRUE);
      if (card->go)
        gtk_widget_set_visible (card->go, FALSE);
      if (card->send)
        gtk_widget_set_visible (card->send, TRUE);
    }
  if (running)
    {
      gtk_label_set_text (GTK_LABEL (card->state), running);
      gtk_widget_set_visible (card->state, TRUE);
    }
}

/* its button: Send, or "Send now" in the countdown */
static void
on_card_do (VibeosPressable *button, GtkWidget *widget)
{
  Card *card = g_object_get_data (G_OBJECT (widget), "dictate-card");
  GtkRoot *root = gtk_widget_get_root (widget);

  g_message ("window: the card's button tapped");
  card_running (root ? g_object_get_data (G_OBJECT (root), "dictate-window") : NULL, widget);
  dictate_action_run (card->action, card->stop, on_card_done, g_object_ref (widget));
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

/* a turn said while a card waits: "send" or "cancel" are its, anything else goes to the model (and the card with
 * the exchange) */
static gboolean
card_said (Window *self, const char *said, GBytes *audio)
{
  Card *card = g_object_get_data (G_OBJECT (self->card), "dictate-card");
  GtkWidget *widget = self->card;

  switch (dictate_offline_confirm_word (dictate_engine_get_language (self->engine), said))
    {
    case DICTATE_CONFIRM_WORD_CONFIRM:
      if (dictate_action_get_tap_only (card->action))
        {
          /* a card only its button runs: "yes" does not, and goes to no one; the card says so and waits */
          g_message ("window: \"send\" said to a card only a tap runs: it waits");
          card_hint (self);
          return TRUE;
        }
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

  /* one proposal on the screen at a time: one still there is dropped */
  if (self->card)
    {
      Card *old = g_object_get_data (G_OBJECT (self->card), "dictate-card");

      countdown_stop (self);
      dictate_action_cancel (old->action);
      card_stop (old);
      self->card = NULL;
    }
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
      card->entry = gtk_entry_new ();
      gtk_widget_set_visible (card->entry, FALSE);
      gtk_widget_add_css_class (card->entry, "vibeos-entry");
      gtk_entry_set_placeholder_text (GTK_ENTRY (card->entry), dictate_action_get_input_hint (action));
      gtk_entry_set_input_hints (GTK_ENTRY (card->entry), GTK_INPUT_HINT_NO_SPELLCHECK | GTK_INPUT_HINT_NO_EMOJI
                                                          | GTK_INPUT_HINT_PRIVATE);
      gtk_accessible_update_property (GTK_ACCESSIBLE (card->entry), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                      dictate_action_get_input_label (action), -1);
      gtk_box_append (GTK_BOX (widget), card->entry);
    }
  card->state = card_line (NULL, "dictate-stage-card-state");
  gtk_widget_set_visible (card->state, FALSE);
  gtk_box_append (GTK_BOX (widget), card->state);
  g_object_set_data_full (G_OBJECT (widget), "dictate-card", card, card_free);

  self->card = widget;
  dictate_stage_set_middle (stage, widget);
  dictate_stage_clear_buttons (stage);
  self->countdown_s = dictate_action_get_countdown (action);
  cancel = dictate_stage_add_button (stage, _("Cancel"), DICTATE_STAGE_BUTTON);
  if (self->countdown_s)
    {
      /* K5: it goes by itself; the button does it now, with the action's own verb where it has one */
      button = dictate_stage_add_button (stage, !g_strcmp0 (go, _("Send")) ? _("Send now")
                                                : !g_strcmp0 (go, C_("button: place a call", "Call")) ? _("Call now")
                                                : _("Do it now"),
                                         DICTATE_STAGE_BUTTON_PRIMARY);
    }
  else
    button = dictate_stage_add_button (stage, go, destructive ? DICTATE_STAGE_BUTTON_DANGER
                                                              : DICTATE_STAGE_BUTTON_PRIMARY);
  g_set_weak_pointer (&card->go, button);
  card_hint (self);
  g_signal_connect_object (button, "clicked", G_CALLBACK (on_card_do), widget, 0);
  if (card->entry)
    {
      GtkWidget *send = dictate_stage_add_button (stage, dictate_action_get_input_button (action),
                                                  DICTATE_STAGE_BUTTON_PRIMARY);

      gtk_widget_set_visible (send, FALSE);
      gtk_widget_set_sensitive (send, FALSE);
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
}

/* I5: an app opened for this reply (the tool's result names it): the way back to Vibe is said under the reply */
static void
on_talk_tool (DictateTalk *talk, const char *name, const char *arguments, const char *result, double ms, Window *self)
{
  if (self->answering && !g_strcmp0 (name, "open_app") && result && strstr (result, "\"opened\""))
    self->ex_opened = TRUE;
  if (self->answering && g_str_has_prefix (name, "android_"))
    self->ex_android = TRUE;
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
  GtkWidget *groups = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);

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
      self->answering = TRUE;
      dictate_talk_announce (self->talk, dictate_engine_get_language (self->engine), self->ex_reply->str);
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
on_call_control (VibeosPressable *button, Window *self)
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

/* a small button of the banner, doing what call_control does */
static GtkWidget *
call_banner_button (Window *self, const char *label, VibeosColor fill, const char *css, const char *action)
{
  GtkWidget *text = gtk_label_new (label), *button = vibeos_pressable_new (text);

  gtk_label_set_ellipsize (GTK_LABEL (text), PANGO_ELLIPSIZE_END);
  gtk_widget_add_css_class (button, "dictate-call-banner-button");
  if (css)
    gtk_widget_add_css_class (button, css);
  vibeos_pressable_set_fill_role (VIBEOS_PRESSABLE (button), fill, FALSE);
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (button), VIBEOS_RIPPLE_BOUNDED, 20);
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
      gtk_box_append (GTK_BOX (row), call_banner_button (self, info.muted ? _("Unmute") : _("Mute"),
                                                         VIBEOS_SURFACE_CONTAINER_HIGHEST, NULL,
                                                         info.muted ? "unmute" : "mute"));
      if (info.can_hold && self->call_state != DICTATE_CALL_DIALING && self->call_state != DICTATE_CALL_CONNECTING)
        gtk_box_append (GTK_BOX (row),
                        call_banner_button (self, self->call_state == DICTATE_CALL_ONHOLD ? _("Resume") : _("Hold"),
                                            VIBEOS_SURFACE_CONTAINER_HIGHEST, NULL,
                                            self->call_state == DICTATE_CALL_ONHOLD ? "resume" : "hold"));
    }
  gtk_box_append (GTK_BOX (row), call_banner_button (self, _("Hang up"), VIBEOS_ERROR_CONTAINER,
                                                     "dictate-call-banner-danger", "hang_up"));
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
      gboolean calls = g_settings_get_boolean (self->settings, "announce-calls")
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

/* the stage as things are now: the orb, the buttons, and the line at the bottom */
static void
vibe_show (Window *self)
{
  DictateStage *stage = DICTATE_STAGE (self->stage);
  DictateOrb *orb = dictate_stage_get_orb (stage);
  DictateState state = dictate_engine_get_state (self->engine);
  DictateTalkState talk = dictate_talk_get_state (self->talk);
  gboolean shown = self->ex_said || self->ex_reply->len;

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
        dictate_stage_set_hint (stage, _("Tap to stop"));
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

static void
on_talk_state (DictateTalk *talk, Window *self)
{
  DictateTalkState state = dictate_talk_get_state (talk), was = self->talk_state;

  self->talk_state = state;
  set_inhibit (self, state != DICTATE_TALK_IDLE || dictate_engine_get_state (self->engine) != DICTATE_IDLE);
  /* K5: the card read back; its countdown starts once Vibe has finished saying it */
  if (state == DICTATE_TALK_IDLE)
    countdown_start (self);
  if (state == DICTATE_TALK_IDLE && (self->answering || self->announcing))
    {
      gboolean announced = self->announcing;

      self->answering = FALSE;
      self->announcing = FALSE;
      if (!announced && !self->stopping_reply)
        notify_unseen (self, self->ex_reply->str);
      /* a call announced, still ringing: Vibe listens for what to do with it, on the screen or not */
      if (announced && was == DICTATE_TALK_SPEAKING && !self->stopping_reply && self->ringing
          && dictate_engine_get_state (self->engine) == DICTATE_IDLE)
        {
          talk_listen (self);
          self->answer_listening = TRUE;
        }
      /* spoken to its end: the user's turn (whose cue says it is over) */
      else if (was == DICTATE_TALK_SPEAKING && !self->stopping_reply && !self->hold_turn &&
               !self->ex_refused && !self->ex_typed &&
               g_settings_get_boolean (self->settings, "talk-listen-again") &&
               dictate_engine_get_state (self->engine) == DICTATE_IDLE && gtk_widget_get_mapped (self->window))
        talk_listen (self);
      else if (was != DICTATE_TALK_IDLE && !self->stopping_reply && !self->reply_failed && !self->ex_typed)
        dictate_cue_play (self->settings, self->ex_refused ? DICTATE_CUE_FAILED : DICTATE_CUE_DONE);
    }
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
      Card *card = g_object_get_data (G_OBJECT (self->card), "dictate-card");

      countdown_stop (self);
      dictate_action_cancel (card->action);
      self->card = NULL;
    }
  g_clear_pointer (&self->ex_said, g_free);
  g_string_truncate (self->ex_reply, 0);
  g_clear_pointer (&self->ex_note, g_free);
  g_clear_pointer (&self->ex_audio, g_bytes_unref);
  g_clear_pointer (&self->ex_access, g_free);
  self->ex_refused = self->ex_done = self->ex_undo = self->silence = self->answering = self->help = self->ex_opened = FALSE;
  self->ex_android = FALSE;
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
on_stage_long_pressed (DictateStage *stage, Window *self)
{
  if (vibe_has_conversation (self))
    vibe_ask_clear (self);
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
      dictate_talk_set_locked (self->talk, locked);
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
      /* listening at once, as after a tap on the microphone (a turn already under way is held on) */
      dictate_engine_set_held (self->engine, TRUE);
      if (state == DICTATE_IDLE)
        talk_listen (self);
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

void
vibe_window_unlocked (GtkWidget *window)
{
  Window *self = g_object_get_data (G_OBJECT (window), "dictate-window");

  if (self && self->talk)
    dictate_talk_set_locked (self->talk, FALSE);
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
  /* B7: the caller in the orb, what Vibe says of the call, and Decline and Answer */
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
vibe_window_announce_call (GtkWidget *window, guint id)
{
  Window *self = g_object_get_data (G_OBJECT (window), "dictate-window");
  g_autoptr (GTask) task = NULL;

  if (!self || !self->talk)
    return;
  self->ringing = id;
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

void
vibe_window_call_stopped (GtkWidget *window, guint id)
{
  Window *self = g_object_get_data (G_OBJECT (window), "dictate-window");

  if (!self || !self->talk || self->ringing != id)
    return;
  self->ringing = 0;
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
  /* the call's screen goes; what Vibe said of it stays, as any reply */
  dictate_stage_set_call_label (DICTATE_STAGE (self->stage), NULL);
  dictate_stage_clear_buttons (DICTATE_STAGE (self->stage));
  dictate_stage_set_large_buttons (DICTATE_STAGE (self->stage), FALSE);
  show_state (self);
  maybe_close (self);
}

void
vibe_window_calls_changed (GtkWidget *window, GPtrArray *calls)
{
  Window *self = g_object_get_data (G_OBJECT (window), "dictate-window");

  DictateCall *on = NULL;

  if (!self || !self->talk)
    return;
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
  gboolean speak = g_settings_get_boolean (settings, "talk-speak");

  if (speak == dictate_talk_get_speak (self->talk))
    return;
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
  { "Downloads", "A language that is not installed can be downloaded in the app, each file checked against its "
                 "SHA-256 before it is used: its model from Moonshine's server (download.moonshine.ai) or Vosk's "
                 "(alphacephei.com), and its voice from <a href=\"https://huggingface.co/rhasspy/piper-voices\">"
                 "rhasspy/piper-voices</a> (MIT License), Russian's from egnch/tiny-voca-ru on Hugging Face and its "
                 "stress data from the tiny-voca-ru source on GitHub. The voices' recordings: Thorsten-Voice "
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

static void
settings_choose_language (gpointer data)
{
  choose_language_dialog (data);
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
    .choose_language = settings_choose_language, .back = settings_back,
    .pages = VIBEOS_PAGE_STACK (self->pages), .has_conversation = vibe_has_conversation,
    .clear_conversation = vibe_ask_clear, .about = settings_about, .show_card = settings_show_card, .data = self,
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
open_projects (gpointer data)
{
  Window *self = data;
  DictateProjectsHooks hooks = { .say = projects_say, .ask = projects_ask, .data = self };

  if (vibeos_page_stack_get_depth (VIBEOS_PAGE_STACK (self->pages)) > 1)
    return;
  vibeos_page_stack_push (VIBEOS_PAGE_STACK (self->pages), dictate_projects_page_new (self->window, VIBEOS_PAGE_STACK (self->pages), &hooks));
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
static void
on_top_changed (VibeosPageStack *pages, Window *self)
{
  gtk_widget_set_visible (self->marker, vibeos_page_stack_get_depth (pages) > 1);
}

static gboolean
on_back_key (GtkWidget *widget, GVariant *args, gpointer data)
{
  Window *self = data;

  if (vibeos_page_stack_pop (VIBEOS_PAGE_STACK (self->pages)))
    return TRUE;
  /* the conversation itself: back leaves full screen */
  if (!gtk_window_is_fullscreen (GTK_WINDOW (self->window)))
    return FALSE;
  gtk_window_unfullscreen (GTK_WINDOW (self->window));
  return TRUE;
}

/* the button beside the ⋮: full screen, out of which the back gesture (or Back, Escape) takes the window */
static void
on_stage_fullscreen (DictateStage *stage, Window *self)
{
  if (gtk_window_is_fullscreen (GTK_WINDOW (self->window)))
    gtk_window_unfullscreen (GTK_WINDOW (self->window));
  else
    gtk_window_fullscreen (GTK_WINDOW (self->window));
}

static void
on_fullscreened (GtkWindow *window, GParamSpec *pspec, Window *self)
{
  gboolean full = gtk_window_is_fullscreen (window);

  /* the header slides up out of the way (or back down) while the conversation grows (or shrinks) with it */
  dictate_stage_set_header_shown (DICTATE_STAGE (self->stage), !full);
  gtk_widget_set_visible (self->back_probe, full);
}

static void
on_back_probe (GtkButton *button, Window *self)
{
  gtk_window_unfullscreen (GTK_WINDOW (self->window));
}

/* --- the window */

static gboolean
on_close_request (GtkWindow *window, Window *self)
{
  DictateState state = dictate_engine_get_state (self->engine);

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
  g_clear_object (&self->settings);
  if (self->locale_sub)
    g_dbus_connection_signal_unsubscribe (self->locale_bus, self->locale_sub);
  g_clear_object (&self->locale_bus);
  g_strfreev (self->session_languages);
  g_free (self->speaking);
  g_free (self->notice_shown);
  g_free (self);
}

/* Vibe's: the conversation, its column kept to a phone's width in the middle of a wider window */
static GtkWidget *
vibe_content (Window *self)
{
  GtkWidget *overlay = gtk_overlay_new ();

  self->stage = dictate_stage_new (self->engine);
  dictate_stage_set_typing (DICTATE_STAGE (self->stage), TRUE);
  g_signal_connect (self->stage, "tapped", G_CALLBACK (on_stage_tapped), self);
  g_signal_connect (self->stage, "long-pressed", G_CALLBACK (on_stage_long_pressed), self);
  g_signal_connect (self->stage, "typed", G_CALLBACK (on_stage_typed), self);
  g_signal_connect (self->stage, "field-pressed", G_CALLBACK (on_stage_field_pressed), self);
  g_signal_connect (self->stage, "menu", G_CALLBACK (on_stage_menu), self);
  g_signal_connect (self->stage, "fullscreen", G_CALLBACK (on_stage_fullscreen), self);
  dictate_stage_set_column (DICTATE_STAGE (self->stage), COLUMN_MAX);
  gtk_widget_add_css_class (overlay, "dictate-stage");
  gtk_overlay_set_child (GTK_OVERLAY (overlay), self->stage);
  self->snackbar = VIBEOS_SNACKBAR (vibeos_snackbar_new ());
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), GTK_WIDGET (self->snackbar));
  return overlay;
}

GtkWidget *
vibe_window_new (GtkApplication *app)
{
  Window *self = g_new0 (Window, 1);
  GtkWidget *content;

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
  dictate_talk_set_speak (self->talk, g_settings_get_boolean (self->settings, "talk-speak"));
  g_signal_connect (self->settings, "changed::talk-speak", G_CALLBACK (on_speak_changed), self);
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
