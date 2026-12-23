/* The Dictate window: see dictate-window.h.
 *
 * The document is not typed in: it can be selected and copied, with no keyboard coming up (an on-screen keyboard
 * opens for an editable text that has the focus). What is said goes into the compose line under the microphone, which
 * is typed in and edited like any text, and Send adds it to the document's end. A finger selects as on Android, a
 * long press or a double tap on a word, and selected text gets Android's floating toolbar over it: Copy and Select
 * all.
 *
 * The dictation point is the stretch between two marks: `from` (left gravity) and `to` (right gravity). The sentence
 * being spoken fills it, tagged "partial"; a finished sentence takes its place untagged, and both marks move past
 * it, so the next one follows it.
 *
 * The language listened in is the app bar's button, showing its code: the user's choice (GSettings vibeos.Dictate
 * language) while its model is installed, else the first of the user's languages with one, else English. Vibe,
 * an app of its own (apps/vibe), keeps its conversation in a window of its own. */
#include "dictate-window.h"
#include "dictate-download-dialog.h"
#include "dictate-engine.h"
#include "dictate-env.h"
#include "dictate-mic.h"
#include "dictate-models.h"
#include "dictate-text.h"

#include <errno.h>
#include <glib/gstdio.h>
#include <string.h>
#include <glib/gi18n.h>
#include <vibeos.h>
#include <spongy-gtk.h>

#define FAB_ROW         120     /* the FAB's row at the bottom: the document's last line scrolls up out of it */
#define FAB_ROW_TABLET  168     /* and on a tablet: 16 px under the FAB put it on the screen's bottom edge, where
                                 * the swipe home starts (owner, 11-21); 40 px there */
#define FAB_SIZE        88
#define SAVE_DELAY_MS   1000    /* after the last change, the document is written */
#define TEXT_MARGIN     24      /* the document's margins on a phone */
#define COMPOSE_MARGIN  16      /* the compose line's text from its sides */
#define COMPOSE_MARGIN_V 12     /* and above and under it, which makes the line a touch target tall enough */
#define COMPOSE_MAX_HEIGHT 132  /* the compose line grows to this, then scrolls */
#define COLUMN_MAX      640     /* on a wider window the text keeps to a column this wide, in the middle */
#define FULL_NOTICE_MS  6000    /* the full screen notice, as long as Vibe's */
#define FULLSCREEN_MS   250     /* the bar sliding away into full screen and back, as the Terminal's */

typedef struct {
  GtkWidget *window;
  GtkWidget *pages, *marker;    /* the document and any page over it; Back's marker */
  GtkWidget *page, *scroller, *view, *hint, *mic, *language, *copy;
  GtkWidget *bar, *back_probe;  /* the app bar (in its revealer), and full screen's unseen Back for the gesture */
  GPtrArray *previous;          /* the ⋮ menu's rows for the earlier documents (Previous): which one each opens */
  GtkWidget *selection_bar, *select_all;
  DictateEnv *env;              /* what is there to use: audio, microphone, network */
  char *notice_shown;           /* the notice as last shown, for the log */
  GtkWidget *notice;            /* what is missing, over the document */
  int fab_row;                  /* FAB_ROW or FAB_ROW_TABLET, by the device */
  guint place_id;               /* the selection bar is placed when idle */
  GtkTextMark *anchor_start, *anchor_end;     /* the word a finger's selection began on */
  gboolean selecting;           /* a finger is selecting: the bar waits until it lifts */
  VibeosSnackbar *snackbar;
  guint full_notice_id;         /* while the full screen notice shows (on_fullscreen_button) */
  GSettings *settings;
  /* a new language from Settings while the window is open (vibeos.Locale.Changed): the session's languages as it set
   * them, which this process's environment keeps the old ones of until it starts again; NULL until then */
  GDBusConnection *locale_bus;
  guint locale_sub;
  char **session_languages;
  GtkTextBuffer *buffer;
  GtkTextMark *from, *to;       /* the document's dictation point: now always at its end, empty */
  GtkTextTag *partial;
  /* the compose line under the microphone: what is said goes into it at its cursor, as it is being said, and what
   * is typed or edited there; Send adds it to the document */
  GtkWidget *compose, *compose_view, *compose_hint, *send;
  GtkTextBuffer *compose_buffer;
  GtkTextMark *compose_from, *compose_to;       /* the dictation point in the compose line */
  GtkTextTag *compose_partial;
  gboolean send_when_idle;      /* Send tapped while listening: the last words are waited for, then it is sent */
  DictateEngine *engine;
  char *path;                   /* the document's file */
  guint save_id;
  guint inhibit;                /* the phone kept awake and its screen on while listening */
  char *speaking;               /* the language of the dictation going on, for its casing */
  gboolean close_when_idle;     /* closed while listening: it closes once the last words are in */
  gboolean restart_when_idle;   /* the language changed while listening: listening goes on in the new one */
} Window;

/* --- the document's file */

static char *
document_text (Window *self)
{
  GtkTextIter start, from, to, end;

  /* without the sentence still being spoken: it is not what was said yet */
  gtk_text_buffer_get_bounds (self->buffer, &start, &end);
  gtk_text_buffer_get_iter_at_mark (self->buffer, &from, self->from);
  gtk_text_buffer_get_iter_at_mark (self->buffer, &to, self->to);
  if (gtk_text_iter_equal (&from, &to))
    return gtk_text_buffer_get_text (self->buffer, &start, &end, FALSE);
  {
    g_autofree char *before = gtk_text_buffer_get_text (self->buffer, &start, &from, FALSE);
    g_autofree char *after = gtk_text_buffer_get_text (self->buffer, &to, &end, FALSE);

    return g_strconcat (before, after, NULL);
  }
}

static void
save (Window *self)
{
  g_autofree char *text = NULL;
  g_autofree char *dir = g_path_get_dirname (self->path);
  g_autoptr (GError) error = NULL;

  g_clear_handle_id (&self->save_id, g_source_remove);
  text = document_text (self);
  if (g_mkdir_with_parents (dir, 0700) != 0 || !g_file_set_contents_full (self->path, text, -1,
                                                                           G_FILE_SET_CONTENTS_CONSISTENT, 0600,
                                                                           &error))
    g_warning ("%s: %s", self->path, error ? error->message : g_strerror (errno));
}

static gboolean
on_save_timeout (gpointer data)
{
  Window *self = data;

  self->save_id = 0;
  save (self);
  return G_SOURCE_REMOVE;
}

static void
load (Window *self)
{
  g_autofree char *text = NULL;
  GtkTextIter end;

  if (g_file_get_contents (self->path, &text, NULL, NULL) && g_utf8_validate (text, -1, NULL))
    gtk_text_buffer_set_text (self->buffer, text, -1);
  gtk_text_buffer_get_end_iter (self->buffer, &end);
  gtk_text_buffer_place_cursor (self->buffer, &end);
}

/* --- what the screen shows */

/* what is missing, said at the top: the audio not started or no microphone (the microphone looks off, and a tap on it
 * looks again) */
static void
show_notices (Window *self)
{
  const char *text = dictate_env_audio_notice (self->env);

  if (g_strcmp0 (text, self->notice_shown))
    {
      g_message ("window: notice: %s", text ? text : "none");
      g_free (self->notice_shown);
      self->notice_shown = g_strdup (text);
    }
  gtk_label_set_text (GTK_LABEL (self->notice), text ? text : "");
  gtk_widget_set_visible (self->notice, text != NULL);
  gtk_widget_set_opacity (self->mic, text ? 0.38 : 1.0);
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
  DictateState state = dictate_engine_get_state (self->engine);
  gboolean listening = state == DICTATE_STARTING || state == DICTATE_LISTENING;
  gboolean empty;

  empty = gtk_text_buffer_get_char_count (self->buffer) == 0;
  dictate_mic_set_listening (DICTATE_MIC (self->mic), listening || state == DICTATE_STOPPING);
  gtk_widget_set_sensitive (self->mic, state != DICTATE_STOPPING);
  gtk_label_set_text (GTK_LABEL (self->hint), listening ? _("Listening…") : _("Tap the microphone and start talking"));
  gtk_widget_set_visible (self->hint, empty);
  gtk_widget_set_sensitive (self->copy, !empty);
}

static void
on_changed (GtkTextBuffer *buffer, Window *self)
{
  show_state (self);
  g_clear_handle_id (&self->save_id, g_source_remove);
  self->save_id = g_timeout_add (SAVE_DELAY_MS, on_save_timeout, self);
}

/* --- the dictation point */

/* `text` as it goes in at the dictation point: after a space, unless it starts the line or a line, or follows
 * one */
static char *
spaced (Window *self, const char *text)
{
  GtkTextIter at;

  gtk_text_buffer_get_iter_at_mark (self->compose_buffer, &at, self->compose_from);
  if (!gtk_text_iter_is_start (&at))
    {
      GtkTextIter before = at;

      gtk_text_iter_backward_char (&before);
      if (!g_unichar_isspace (gtk_text_iter_get_char (&before)))
        return g_strconcat (" ", text, NULL);
    }
  return g_strdup (text);
}

/* text at the dictation point starts a sentence (dictate-text.h) */
static gboolean
starts_sentence (Window *self)
{
  GtkTextIter from, back;
  g_autofree char *before = NULL;

  gtk_text_buffer_get_iter_at_mark (self->compose_buffer, &from, self->compose_from);
  back = from;
  gtk_text_iter_backward_chars (&back, 80);
  before = gtk_text_buffer_get_text (self->compose_buffer, &back, &from, FALSE);
  /* nothing before it in the line: it starts after what the document ends with */
  if (!*before)
    {
      GtkTextIter doc_end, doc_back;

      gtk_text_buffer_get_end_iter (self->buffer, &doc_end);
      doc_back = doc_end;
      gtk_text_iter_backward_chars (&doc_back, 80);
      g_free (before);
      before = gtk_text_buffer_get_text (self->buffer, &doc_back, &doc_end, FALSE);
    }
  return dictate_text_ends_sentence (before);
}

/* the dictation point's text: `text` as heard, cased by its sentences, tagged `tag` (NULL for none) */
static void
fill (Window *self, const char *text, GtkTextTag *tag)
{
  GtkTextIter from, to;

  gtk_text_buffer_get_iter_at_mark (self->compose_buffer, &from, self->compose_from);
  gtk_text_buffer_get_iter_at_mark (self->compose_buffer, &to, self->compose_to);
  gtk_text_buffer_delete (self->compose_buffer, &from, &to);
  if (*text)
    {
      g_autofree char *tidy = dictate_text_tidy (text, starts_sentence (self), self->speaking);
      g_autofree char *spaced_text = spaced (self, tidy);

      gtk_text_buffer_get_iter_at_mark (self->compose_buffer, &from, self->compose_from);
      if (tag)
        gtk_text_buffer_insert_with_tags (self->compose_buffer, &from, spaced_text, -1, tag, NULL);
      else
        gtk_text_buffer_insert (self->compose_buffer, &from, spaced_text, -1);
    }
}

/* the dictation point in sight in the compose line */
static void
follow (Window *self)
{
  gtk_text_view_scroll_to_mark (GTK_TEXT_VIEW (self->compose_view), self->compose_to, 0, FALSE, 0, 0);
}

static void
on_text (DictateEngine *engine, char **finished, const char *partial, Window *self)
{
  GtkTextIter to;

  for (guint i = 0; finished[i]; i++)
    {
      fill (self, finished[i], NULL);
      /* past it: the next goes after it */
      gtk_text_buffer_get_iter_at_mark (self->compose_buffer, &to, self->compose_to);
      gtk_text_buffer_move_mark (self->compose_buffer, self->compose_from, &to);
    }
  fill (self, partial, self->compose_partial);
  follow (self);
}

/* --- the language */


static void
show_language (Window *self)
{
  const DictateLanguage *language = dictate_language_lookup (dictate_engine_get_language (self->engine));
  GtkWidget *label;
  g_autofree char *code = language ? g_ascii_strup (language->code, -1) : NULL;
  /* TRANSLATORS: the language button's name for screen readers; %s is the language's name for itself */
  g_autofree char *name = language ? g_strdup_printf (_("Language: %s"), language->name) : NULL;

  /* without a model there is nothing to choose: the microphone says what to install */
  gtk_widget_set_visible (self->language, language != NULL);
  if (!language)
    return;
  label = vibeos_pressable_get_child (VIBEOS_PRESSABLE (self->language));
  gtk_label_set_text (GTK_LABEL (label), code);
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->language), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
}

/* The language is now `code`. Every path that changes it comes here, so that listening follows it at once, in the
 * running window: the engine loads that language's model at its next start, Moonshine or Vosk. */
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
 * switch_language) so that the open window takes the session's at once */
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

/* Settings set a new language (vibeos-locale.h): the window listens in it at once, unless a language is picked in
 * Dictate itself (which Settings resets with the change); Dictate starts in it when it next opens. Vibe's window
 * follows it the same way (apps/vibe/src/vibe-window.c). */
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

static void start (Window *self);

/* the language chosen, with its model on the phone: already there, or downloaded just now */
static void
on_language_ready (const char *language, gpointer data)
{
  Window *self = data;

  g_settings_set_string (self->settings, "language", language);
  language_changed (self, language);
}

/* Android's single-choice list (dictate-download-dialog.h): what a language lacks is downloaded first, if the user
 * wants it, and until it is all in, the language stays as it was */
static void
on_language (VibeosPressable *button, Window *self)
{
  dictate_download_choose_language (self->window, dictate_engine_get_language (self->engine), NULL, on_language_ready,
                                    self);
}

static void
set_inhibit (Window *self, gboolean on)
{
  GtkApplication *app = gtk_window_get_application (GTK_WINDOW (self->window));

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

static void send_compose (Window *self);

static void
on_state_changed (DictateEngine *engine, Window *self)
{
  DictateState state = dictate_engine_get_state (engine);

  set_inhibit (self, state != DICTATE_IDLE);
  if (state == DICTATE_IDLE)
    {
      GtkTextIter to;

      /* the partial sentence is gone (the last one finished), the point empty after it */
      gtk_text_buffer_get_iter_at_mark (self->compose_buffer, &to, self->compose_to);
      gtk_text_buffer_move_mark (self->compose_buffer, self->compose_from, &to);
      follow (self);
      if (self->send_when_idle)
        {
          self->send_when_idle = FALSE;
          send_compose (self);
        }
      if (self->close_when_idle)
        {
          send_compose (self);
          save (self);
          gtk_window_destroy (GTK_WINDOW (self->window));
          return;
        }
      if (self->restart_when_idle)
        {
          self->restart_when_idle = FALSE;
          start (self);
          return;
        }
    }
  show_state (self);
}

static void
on_error (DictateEngine *engine, const char *message, Window *self)
{
  vibeos_snackbar_show (self->snackbar, message, NULL, NULL, NULL, VIBEOS_SNACKBAR_LONG);
}

/* listening, with what is said going into the compose line, at its cursor */
static void
start (Window *self)
{
  g_autofree char *reason = NULL;
  GtkTextIter at;

  if (audio_blocked (self))
    {
      show_state (self);
      return;
    }
  /* a language installed since the window opened, or one taken away */
  choose_language (self);
  if (!dictate_engine_available (self->engine, &reason))
    {
      vibeos_snackbar_show (self->snackbar, reason, NULL, NULL, NULL, VIBEOS_SNACKBAR_LONG);
      show_state (self);
      return;
    }
  /* what is said goes in at the compose line's cursor (wherever the user put it) */
  gtk_text_buffer_get_iter_at_mark (self->compose_buffer, &at, gtk_text_buffer_get_insert (self->compose_buffer));
  gtk_text_buffer_move_mark (self->compose_buffer, self->compose_from, &at);
  gtk_text_buffer_move_mark (self->compose_buffer, self->compose_to, &at);
  g_free (self->speaking);
  self->speaking = g_strdup (dictate_engine_get_language (self->engine));
  dictate_engine_set_turns (self->engine, FALSE);
  dictate_engine_start (self->engine);
}

static void
on_mic (DictateMic *mic, Window *self)
{
  switch (dictate_engine_get_state (self->engine))
    {
    case DICTATE_IDLE:
      start (self);
      break;
    case DICTATE_STARTING:
    case DICTATE_LISTENING:
      dictate_engine_stop (self->engine);
      break;
    case DICTATE_STOPPING:
      break;
    }
}

void
dictate_window_toggle_dictation (GtkWidget *window)
{
  Window *self = g_object_get_data (G_OBJECT (window), "dictate-window");

  if (self)
    on_mic (DICTATE_MIC (self->mic), self);
}

/* --- the compose line */

static GtkWidget *action (const char *icon, const char *name, GCallback callback, Window *self);

/* what is in the compose line goes to the document's end, as a line of its own, and the line is empty again; a line
 * with nothing in it is left */
static void
send_compose (Window *self)
{
  GtkTextIter start, end, at;
  g_autofree char *text = NULL;

  gtk_text_buffer_get_bounds (self->compose_buffer, &start, &end);
  text = g_strstrip (gtk_text_buffer_get_text (self->compose_buffer, &start, &end, FALSE));
  if (!*text)
    return;
  gtk_text_buffer_get_end_iter (self->buffer, &at);
  if (!gtk_text_iter_is_start (&at))
    {
      GtkTextIter before = at;

      gtk_text_iter_backward_char (&before);
      if (gtk_text_iter_get_char (&before) != '\n')
        gtk_text_buffer_insert (self->buffer, &at, "\n", 1);
    }
  gtk_text_buffer_insert (self->buffer, &at, text, -1);
  gtk_text_buffer_set_text (self->compose_buffer, "", -1);
  gtk_text_buffer_get_end_iter (self->buffer, &at);
  gtk_text_view_scroll_to_iter (GTK_TEXT_VIEW (self->view), &at, 0, FALSE, 0, 0);
}

/* the send button: with words still being recognised, they come first */
static void
on_send (VibeosPressable *button, Window *self)
{
  if (dictate_engine_get_state (self->engine) != DICTATE_IDLE)
    {
      self->send_when_idle = TRUE;
      dictate_engine_stop (self->engine);
      return;
    }
  send_compose (self);
}

/* the line empty or not: the placeholder shows and Send waits for something to send */
static void
on_compose_changed (GtkTextBuffer *buffer, Window *self)
{
  gboolean empty = gtk_text_buffer_get_char_count (buffer) == 0;

  gtk_widget_set_visible (self->compose_hint, empty);
  gtk_widget_set_sensitive (self->send, !empty);
}

/* the line under the microphone: a text that can be typed in, and edited where the finger puts the cursor. Having the
 * focus it brings the keyboard up. It grows to a few lines, then scrolls. */
static GtkWidget *
compose_new (Window *self)
{
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *overlay = gtk_overlay_new ();
  GtkWidget *scroll = gtk_scrolled_window_new ();
  GtkTextIter start;
  GdkRGBA variant = vibeos_color (VIBEOS_ON_SURFACE_VARIANT);

  gtk_widget_add_css_class (row, "dictate-compose");
  self->compose_view = gtk_text_view_new ();
  gtk_widget_add_css_class (self->compose_view, "dictate-compose-view");
  gtk_text_view_set_wrap_mode (GTK_TEXT_VIEW (self->compose_view), GTK_WRAP_WORD_CHAR);
  gtk_text_view_set_left_margin (GTK_TEXT_VIEW (self->compose_view), COMPOSE_MARGIN);
  gtk_text_view_set_right_margin (GTK_TEXT_VIEW (self->compose_view), COMPOSE_MARGIN);
  gtk_text_view_set_top_margin (GTK_TEXT_VIEW (self->compose_view), COMPOSE_MARGIN_V);
  gtk_text_view_set_bottom_margin (GTK_TEXT_VIEW (self->compose_view), COMPOSE_MARGIN_V);
  gtk_text_view_set_input_hints (GTK_TEXT_VIEW (self->compose_view), GTK_INPUT_HINT_SPELLCHECK
                                                                      | GTK_INPUT_HINT_UPPERCASE_SENTENCES);
  self->compose_buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (self->compose_view));
  self->compose_partial = gtk_text_buffer_create_tag (self->compose_buffer, "partial", "foreground-rgba", &variant,
                                                      NULL);
  gtk_text_buffer_get_start_iter (self->compose_buffer, &start);
  self->compose_from = gtk_text_buffer_create_mark (self->compose_buffer, "dictation-from", &start, TRUE);
  self->compose_to = gtk_text_buffer_create_mark (self->compose_buffer, "dictation-to", &start, FALSE);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroll), self->compose_view);
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_propagate_natural_height (GTK_SCROLLED_WINDOW (scroll), TRUE);
  gtk_scrolled_window_set_max_content_height (GTK_SCROLLED_WINDOW (scroll), COMPOSE_MAX_HEIGHT);
  gtk_overlay_set_child (GTK_OVERLAY (overlay), scroll);
  /* what the line is for, while it is empty */
  self->compose_hint = gtk_label_new (_("Type or say something"));
  gtk_widget_add_css_class (self->compose_hint, "dictate-compose-hint");
  gtk_widget_set_halign (self->compose_hint, GTK_ALIGN_START);
  gtk_widget_set_valign (self->compose_hint, GTK_ALIGN_CENTER);
  gtk_widget_set_margin_start (self->compose_hint, COMPOSE_MARGIN);
  gtk_widget_set_can_target (self->compose_hint, FALSE);
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), self->compose_hint);
  gtk_widget_set_hexpand (overlay, TRUE);
  gtk_box_append (GTK_BOX (row), overlay);
  self->send = action ("dictate-send-symbolic", _("Add to the document"), G_CALLBACK (on_send), self);
  gtk_widget_set_valign (self->send, GTK_ALIGN_END);
  gtk_box_append (GTK_BOX (row), self->send);
  g_signal_connect (self->compose_buffer, "changed", G_CALLBACK (on_compose_changed), self);
  on_compose_changed (self->compose_buffer, self);
  return row;
}

/* --- the app bar's actions */

static void
on_copy (VibeosPressable *button, Window *self)
{
  g_autofree char *text = document_text (self);

  gdk_clipboard_set_text (gtk_widget_get_clipboard (self->window), text);
  vibeos_snackbar_show (self->snackbar, _("Text copied"), NULL, NULL, NULL, VIBEOS_SNACKBAR_SHORT);
}

static void
on_clear_response (VibeosDialog *dialog, int response, Window *self)
{
  if (response == VIBEOS_RESPONSE_OK)
    gtk_text_buffer_set_text (self->buffer, "", -1);
}

/* the bin: asked first, then the text goes */
static void
on_clear (VibeosPressable *button, Window *self)
{
  VibeosDialog *dialog = vibeos_dialog_new (_("Clear the text?"));

  vibeos_dialog_set_message (dialog, _("All of the text is deleted."));
  vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (dialog, _("Clear"), VIBEOS_RESPONSE_OK);
  g_signal_connect (dialog, "response", G_CALLBACK (on_clear_response), self);
  vibeos_dialog_present (dialog, self->window);
}

static GtkWidget *
action (const char *icon, const char *name, GCallback callback, Window *self)
{
  GtkWidget *button = vibeos_icon_button_new (icon);

  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
  g_signal_connect (button, "clicked", callback, self);
  return button;
}

/* ⋮: About, VibeOS's About sheet, as every VibeOS app has it */
static const VibeosAboutSection dictate_legal[] = {
  { "Moonshine", "English, German and Spanish are heard by <a href=\"https://github.com/moonshine-ai/moonshine\">"
                 "Moonshine</a> and its tiny streaming models, under the MIT License, on Microsoft's ONNX Runtime "
                 "(MIT)." },
  { "Vosk", "French, Italian and Russian are heard by <a href=\"https://alphacephei.com/vosk/\">Vosk</a> and its "
            "small models, under the Apache License 2.0." },
  { "Downloads", "A language that is not installed can be downloaded in the app: its model comes from Moonshine's "
                 "server (download.moonshine.ai) or Vosk's (alphacephei.com), the same files as the language "
                 "packages', and each file is checked against its SHA-256 before it is used." },
  { NULL }
};

static const VibeosAboutInfo dictate_about = { .name = "Dictate", .icon_name = "vibeos.Dictate",
                                               .legal = dictate_legal };

static void
on_window_map (GtkWidget *window, Window *self)
{
  g_message ("window: shown");
}

/* the shell's back gesture asks the accessibility tree: a dialog showing means "send Escape", a showing button named
 * "Back" in the window's top band means "click it", nothing means "leave the app". So the marker shows while a page is
 * over the document, and Escape takes that page off; in full screen, with no page over it, the unseen Back is there,
 * and leaves full screen (as the Terminal's) */
static void
update_marker (Window *self)
{
  gtk_widget_set_visible (self->marker, vibeos_page_stack_get_depth (VIBEOS_PAGE_STACK (self->pages)) > 1);
}

static void
on_top_changed (VibeosPageStack *pages, Window *self)
{
  update_marker (self);
}

/* Back: a page over the document goes first, then full screen */
static gboolean
on_back_key (GtkWidget *widget, GVariant *args, gpointer data)
{
  Window *self = data;

  if (vibeos_page_stack_pop (VIBEOS_PAGE_STACK (self->pages)))
    return TRUE;
  if (!gtk_window_is_fullscreen (GTK_WINDOW (self->window)))
    return FALSE;
  gtk_window_unfullscreen (GTK_WINDOW (self->window));
  return TRUE;
}

/* --- full screen, as the Terminal's: no app bar (it slides up out of the way), nothing on top, the document and the
 * line under the microphone over the whole screen; back leaves it, and only that */

static gboolean
on_full_notice_done (gpointer data)
{
  Window *self = data;

  self->full_notice_id = 0;
  return G_SOURCE_REMOVE;
}

static void
on_full_notice_leave (gpointer data)
{
  Window *self = data;

  g_clear_handle_id (&self->full_notice_id, g_source_remove);
  gtk_window_unfullscreen (GTK_WINDOW (self->window));
}

static void
on_fullscreen_button (VibeosPressable *button, Window *self)
{
  gtk_window_fullscreen (GTK_WINDOW (self->window));
  /* the button that brought it is gone with the bar: the way out, said and at hand, as Vibe has it */
  /* TRANSLATORS: a notice when Dictate goes full screen */
  vibeos_snackbar_show (self->snackbar, _("Full screen. Swipe in from the side to leave."),
                        /* TRANSLATORS: that notice's button: out of full screen */
                        C_("full screen", "Leave"), on_full_notice_leave, self, FULL_NOTICE_MS);
  g_clear_handle_id (&self->full_notice_id, g_source_remove);
  self->full_notice_id = g_timeout_add (FULL_NOTICE_MS, on_full_notice_done, self);
}

static void
on_back_probe (GtkButton *button, Window *self)
{
  gtk_window_unfullscreen (GTK_WINDOW (self->window));
}

static void
on_fullscreened (GtkWindow *window, GParamSpec *pspec, Window *self)
{
  gboolean full = gtk_window_is_fullscreen (window);

  gtk_revealer_set_reveal_child (GTK_REVEALER (self->bar), !full);
  gtk_widget_set_visible (self->back_probe, full);
  update_marker (self);
  /* out by back or the shell: the full screen notice goes with it (not another message showing since) */
  if (!full && self->full_notice_id)
    {
      g_clear_handle_id (&self->full_notice_id, g_source_remove);
      vibeos_snackbar_dismiss (self->snackbar);
    }
}

/* --- documents: the one being written, and the earlier ones (New puts it by) */

#define PREVIOUS_SHOWN 10       /* the ⋮ menu lists this many of the earlier documents, the newest first */

typedef struct {
  Window *self;
  char *path;
} Previous;

static void
previous_free (gpointer data)
{
  Previous *p = data;

  g_free (p->path);
  g_free (p);
}

static char *
documents_dir (Window *self)
{
  g_autofree char *base = g_path_get_dirname (self->path);

  return g_build_filename (base, "documents", NULL);
}

/* the document so far goes to the earlier ones, named by when it was last written, and the document is empty; with
 * nothing in it, nothing happens */
static void
shelve_document (Window *self)
{
  g_autofree char *dir = documents_dir (self);
  g_autofree char *path = NULL;
  GStatBuf st;
  gint64 when;

  if (gtk_text_buffer_get_char_count (self->buffer) == 0)
    return;
  save (self);
  when = g_stat (self->path, &st) == 0 ? (gint64) st.st_mtime : g_get_real_time () / G_USEC_PER_SEC;
  g_mkdir_with_parents (dir, 0700);
  do
    {
      g_free (path);
      path = g_strdup_printf ("%s/%" G_GINT64_FORMAT ".txt", dir, when++);
    }
  while (g_file_test (path, G_FILE_TEST_EXISTS));
  if (g_rename (self->path, path) != 0)
    g_warning ("%s: %s", path, g_strerror (errno));
  gtk_text_buffer_set_text (self->buffer, "", -1);
}

/* New: what is in the compose line goes into the document, the document goes to the earlier ones, and a page is empty */
static void
on_menu_new (gpointer data)
{
  Window *self = data;

  send_compose (self);
  shelve_document (self);
}

/* an earlier document is the one written again, and the one before goes to the earlier ones in its place */
static void
on_menu_previous (gpointer data)
{
  Previous *p = data;
  Window *self = p->self;
  g_autofree char *text = NULL;
  GtkTextIter end;

  if (!g_file_get_contents (p->path, &text, NULL, NULL) || !g_utf8_validate (text, -1, NULL))
    return;
  send_compose (self);
  shelve_document (self);
  g_unlink (p->path);
  gtk_text_buffer_set_text (self->buffer, text, -1);
  gtk_text_buffer_get_end_iter (self->buffer, &end);
  gtk_text_buffer_place_cursor (self->buffer, &end);
}

static void
on_menu_delete (gpointer data)
{
  on_clear (NULL, data);
}

static gint
by_newest (gconstpointer a, gconstpointer b)
{
  return g_strcmp0 (*(char *const *) b, *(char *const *) a);
}

/* the earlier documents' file names, the newest first: a number of seconds, and ".txt" */
static GPtrArray *
previous_names (Window *self)
{
  g_autofree char *dir = documents_dir (self);
  g_autoptr (GDir) d = g_dir_open (dir, 0, NULL);
  GPtrArray *names = g_ptr_array_new_with_free_func (g_free);
  const char *name;

  while (d && (name = g_dir_read_name (d)))
    {
      char *end;

      g_ascii_strtoll (name, &end, 10);
      if (end != name && !g_strcmp0 (end, ".txt"))
        g_ptr_array_add (names, g_strdup (name));
    }
  /* the same number of digits for any date this century, so the names sort as the dates do */
  g_ptr_array_sort_values (names, by_newest);
  return names;
}

/* ⋮: New, Delete, the earlier documents (once New has put one by) named by their date and time, About */
static void
on_more (VibeosPressable *button, Window *self)
{
  VibeosMenu *menu = vibeos_menu_new ();
  g_autofree char *dir = documents_dir (self);
  g_autoptr (GPtrArray) names = previous_names (self);

  g_clear_pointer (&self->previous, g_ptr_array_unref);
  self->previous = g_ptr_array_new_with_free_func (previous_free);
  vibeos_menu_append (menu, _("New"), on_menu_new, self);
  vibeos_menu_append (menu, _("Delete"), on_menu_delete, self);
  for (guint i = 0; i < names->len && i < PREVIOUS_SHOWN; i++)
    {
      const char *name = names->pdata[i];
      g_autoptr (GDateTime) when = g_date_time_new_from_unix_local (g_ascii_strtoll (name, NULL, 10));
      g_autofree char *label = when ? vibeos_format_date (when, "yMMMdjm") : g_strdup (name);
      Previous *p = g_new0 (Previous, 1);

      p->self = self;
      p->path = g_build_filename (dir, name, NULL);
      g_ptr_array_add (self->previous, p);
      vibeos_menu_append (menu, label, on_menu_previous, p);
    }
  vibeos_menu_append_about (menu, &dictate_about);
  vibeos_menu_present (menu, GTK_WIDGET (button));
}

/* --- the selection's bar: Android's floating text toolbar, over the selected text */

#define BAR_GAP 8       /* between the bar and the selected text, and the page's edges */

static gboolean
place_selection_bar (gpointer data)
{
  Window *self = data;
  GtkTextView *view = GTK_TEXT_VIEW (self->view);
  GtkTextIter start, end;
  GdkRectangle first, last;
  graphene_point_t top, bottom;
  int page_width = gtk_widget_get_width (self->page), page_height = gtk_widget_get_height (self->page);
  int width, height, x, y;
  double centre;

  self->place_id = 0;
  if (!gtk_text_buffer_get_selection_bounds (self->buffer, &start, &end) || self->selecting)
    {
      gtk_widget_set_visible (self->selection_bar, FALSE);
      return G_SOURCE_REMOVE;
    }

  /* the selection's first line's top and last line's bottom, in the page */
  gtk_text_view_get_iter_location (view, &start, &first);
  gtk_text_view_get_iter_location (view, &end, &last);
  gtk_text_view_buffer_to_window_coords (view, GTK_TEXT_WINDOW_WIDGET, first.x, first.y, &first.x, &first.y);
  gtk_text_view_buffer_to_window_coords (view, GTK_TEXT_WINDOW_WIDGET, last.x, last.y + last.height, &last.x,
                                         &last.y);
  if (!gtk_widget_compute_point (self->view, self->page, &GRAPHENE_POINT_INIT (first.x, first.y), &top) ||
      !gtk_widget_compute_point (self->view, self->page, &GRAPHENE_POINT_INIT (last.x, last.y), &bottom))
    return G_SOURCE_REMOVE;
  /* scrolled out of sight: the bar comes back with it */
  if (bottom.y < 0 || top.y > page_height - self->fab_row)
    {
      gtk_widget_set_visible (self->selection_bar, FALSE);
      return G_SOURCE_REMOVE;
    }

  gtk_widget_set_visible (self->select_all, !gtk_text_iter_is_start (&start) || !gtk_text_iter_is_end (&end));
  gtk_widget_set_visible (self->selection_bar, TRUE);
  /* its size, without the margins that place it (measuring counts them) */
  gtk_widget_measure (self->selection_bar, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &width, NULL, NULL);
  gtk_widget_measure (self->selection_bar, GTK_ORIENTATION_VERTICAL, width, NULL, &height, NULL, NULL);
  width -= gtk_widget_get_margin_start (self->selection_bar);
  height -= gtk_widget_get_margin_top (self->selection_bar);

  /* above the selection, else below it, else (it fills the page) at the top; never over the FAB's row */
  y = top.y - BAR_GAP - height;
  if (y < BAR_GAP)
    y = bottom.y + BAR_GAP;
  y = CLAMP (y, BAR_GAP, MAX (BAR_GAP, page_height - self->fab_row - height));
  /* over the middle of a selection on one line, else the page's */
  centre = first.y == last.y - last.height ? (top.x + bottom.x) / 2 : page_width / 2.0;
  x = CLAMP ((int) centre - width / 2, BAR_GAP, MAX (BAR_GAP, page_width - BAR_GAP - width));
  gtk_widget_set_margin_start (self->selection_bar, x);
  gtk_widget_set_margin_top (self->selection_bar, y);
  return G_SOURCE_REMOVE;
}

static void
queue_place (Window *self)
{
  if (!self->place_id)
    self->place_id = g_idle_add (place_selection_bar, self);
}

static void
on_mark_set (GtkTextBuffer *buffer, GtkTextIter *at, GtkTextMark *mark, Window *self)
{
  if (mark == gtk_text_buffer_get_insert (buffer) || mark == gtk_text_buffer_get_selection_bound (buffer))
    queue_place (self);
}

static void
on_copy_selection (VibeosPressable *button, Window *self)
{
  GtkTextIter start, end;
  g_autofree char *text = NULL;

  if (!gtk_text_buffer_get_selection_bounds (self->buffer, &start, &end))
    return;
  text = gtk_text_buffer_get_text (self->buffer, &start, &end, FALSE);
  gdk_clipboard_set_text (gtk_widget_get_clipboard (self->window), text);
  /* as Android: the selection goes once copied */
  gtk_text_buffer_select_range (self->buffer, &end, &end);
  vibeos_snackbar_show (self->snackbar, _("Text copied"), NULL, NULL, NULL, VIBEOS_SNACKBAR_SHORT);
}

static void
on_select_all (VibeosPressable *button, Window *self)
{
  GtkTextIter start, end;

  gtk_text_buffer_get_bounds (self->buffer, &start, &end);
  gtk_text_buffer_select_range (self->buffer, &start, &end);
}

static GtkWidget *
selection_bar (Window *self)
{
  GtkWidget *bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *copy = vibeos_text_button_new (_("Copy"));

  gtk_widget_add_css_class (bar, "dictate-selection-bar");
  g_signal_connect (copy, "clicked", G_CALLBACK (on_copy_selection), self);
  gtk_box_append (GTK_BOX (bar), copy);
  self->select_all = vibeos_text_button_new (_("Select all"));
  g_signal_connect (self->select_all, "clicked", G_CALLBACK (on_select_all), self);
  gtk_box_append (GTK_BOX (bar), self->select_all);
  gtk_widget_set_halign (bar, GTK_ALIGN_START);
  gtk_widget_set_valign (bar, GTK_ALIGN_START);
  gtk_widget_set_visible (bar, FALSE);
  return bar;
}

/* --- selecting with a finger, as on Android
 *
 * GTK's text view does not do it in a scrolling document: a double tap's word is unselected again as the finger
 * lifts, a long press does nothing, and the drag that selects words is the scroller's. So for a touch the document
 * has these instead, and its own gestures never see one: a long press selects the word under it, a double tap too,
 * and a drag on from either selects word by word; a tap lets the selection go. The scroller, the view's parent, still
 * sees every touch first, and scrolls. A mouse selects as in any GTK text view. */

/* the text under a point of the view; FALSE off the text */
static gboolean
iter_at (Window *self, double x, double y, GtkTextIter *iter)
{
  int bx, by;

  gtk_text_view_window_to_buffer_coords (GTK_TEXT_VIEW (self->view), GTK_TEXT_WINDOW_WIDGET, x, y, &bx, &by);
  return gtk_text_view_get_iter_at_location (GTK_TEXT_VIEW (self->view), iter, bx, by);
}

/* the word at `at`; on a space just after one, that word; elsewhere between words, the character */
static void
word_bounds (const GtkTextIter *at, GtkTextIter *start, GtkTextIter *end)
{
  *start = *end = *at;
  if (gtk_text_iter_inside_word (start))
    {
      if (!gtk_text_iter_starts_word (start))
        gtk_text_iter_backward_word_start (start);
      gtk_text_iter_forward_word_end (end);
    }
  else if (gtk_text_iter_ends_word (start))
    gtk_text_iter_backward_word_start (start);
  else
    gtk_text_iter_forward_char (end);
}

static gboolean
begin_selecting (Window *self, double x, double y)
{
  GtkTextIter at, start, end;

  if (!iter_at (self, x, y, &at))
    return FALSE;
  word_bounds (&at, &start, &end);
  gtk_text_buffer_move_mark (self->buffer, self->anchor_start, &start);
  gtk_text_buffer_move_mark (self->buffer, self->anchor_end, &end);
  self->selecting = TRUE;
  /* focused, the selection has its focused colour; read only, no keyboard comes with it */
  gtk_widget_grab_focus (self->view);
  gtk_text_buffer_select_range (self->buffer, &start, &end);
  return TRUE;
}

static void
end_selecting (Window *self)
{
  if (!self->selecting)
    return;
  self->selecting = FALSE;
  queue_place (self);
}

static void
on_long_press (GtkGestureLongPress *gesture, double x, double y, Window *self)
{
  /* claimed, the touch is no longer the scroller's: moving on selects */
  if (begin_selecting (self, x, y))
    gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
}

static void
on_tap_pressed (GtkGestureClick *gesture, int n_press, double x, double y, Window *self)
{
  if (n_press == 2 && begin_selecting (self, x, y))
    gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
}

static void
on_tap_released (GtkGestureClick *gesture, int n_press, double x, double y, Window *self)
{
  GdkEventSequence *sequence = gtk_gesture_single_get_current_sequence (GTK_GESTURE_SINGLE (gesture));
  GtkTextIter at;

  /* a tap, not the end of a selecting touch (those are claimed) */
  if (n_press != 1 || gtk_gesture_get_sequence_state (GTK_GESTURE (gesture), sequence) == GTK_EVENT_SEQUENCE_CLAIMED)
    return;
  iter_at (self, x, y, &at);
  gtk_text_buffer_place_cursor (self->buffer, &at);
}

static void
on_select_drag (GtkGestureDrag *gesture, double dx, double dy, Window *self)
{
  GtkTextIter at, start, end, from, to;
  double x, y;

  if (!self->selecting || !gtk_gesture_drag_get_start_point (gesture, &x, &y))
    return;
  /* from the first word to the one under the finger, whichever way it went */
  iter_at (self, x + dx, y + dy, &at);
  word_bounds (&at, &start, &end);
  gtk_text_buffer_get_iter_at_mark (self->buffer, &from, self->anchor_start);
  gtk_text_buffer_get_iter_at_mark (self->buffer, &to, self->anchor_end);
  if (gtk_text_iter_compare (&start, &from) < 0)
    from = start;
  if (gtk_text_iter_compare (&end, &to) > 0)
    to = end;
  gtk_text_buffer_select_range (self->buffer, &from, &to);
}

static void
on_select_drag_end (GtkGestureDrag *gesture, double dx, double dy, Window *self)
{
  end_selecting (self);
}

static void
on_select_cancel (GtkGesture *gesture, GdkEventSequence *sequence, Window *self)
{
  end_selecting (self);
}

/* the view's own gestures never see a touch: the ones above, ahead of this in the capture phase, do */
static gboolean
on_view_event (GtkEventControllerLegacy *controller, GdkEvent *event, Window *self)
{
  switch (gdk_event_get_event_type (event))
    {
    case GDK_TOUCH_BEGIN:
    case GDK_TOUCH_UPDATE:
    case GDK_TOUCH_END:
    case GDK_TOUCH_CANCEL:
      return GDK_EVENT_STOP;
    default:
      return GDK_EVENT_PROPAGATE;
    }
}

static void
touch_selection (Window *self)
{
  GtkGesture *taps = gtk_gesture_click_new ();
  GtkGesture *long_press = gtk_gesture_long_press_new ();
  GtkGesture *drag = gtk_gesture_drag_new ();
  GtkEventController *stop = gtk_event_controller_legacy_new ();
  GtkGesture *gestures[] = { taps, long_press, drag };

  /* a widget's controllers run newest first, and a controller that is not a gesture stops the run: it goes in first */
  g_signal_connect (stop, "event", G_CALLBACK (on_view_event), self);
  gtk_event_controller_set_propagation_phase (stop, GTK_PHASE_CAPTURE);
  gtk_widget_add_controller (self->view, stop);

  g_signal_connect (taps, "pressed", G_CALLBACK (on_tap_pressed), self);
  g_signal_connect (taps, "released", G_CALLBACK (on_tap_released), self);
  g_signal_connect (long_press, "pressed", G_CALLBACK (on_long_press), self);
  g_signal_connect (drag, "drag-update", G_CALLBACK (on_select_drag), self);
  g_signal_connect (drag, "drag-end", G_CALLBACK (on_select_drag_end), self);
  g_signal_connect (drag, "cancel", G_CALLBACK (on_select_cancel), self);
  /* one group: a claim by one (the long press, the double tap) is all three's, so the drag goes on selecting */
  gtk_gesture_group (long_press, taps);
  gtk_gesture_group (drag, taps);
  for (guint i = 0; i < G_N_ELEMENTS (gestures); i++)
    {
      gtk_gesture_single_set_touch_only (GTK_GESTURE_SINGLE (gestures[i]), TRUE);
      gtk_event_controller_set_propagation_phase (GTK_EVENT_CONTROLLER (gestures[i]), GTK_PHASE_CAPTURE);
      gtk_widget_add_controller (self->view, GTK_EVENT_CONTROLLER (gestures[i]));
    }
}

/* --- the window */

static void
on_lift (GObject *snackbar, GParamSpec *pspec, Window *self)
{
  if (!self->mic)
    return;
  /* the FAB rises with the snackbar, which never covers it */
  gtk_widget_set_margin_bottom (self->mic, (self->fab_row - FAB_SIZE) / 2 + (int) vibeos_snackbar_get_lift (self->snackbar));
}

static gboolean
on_close_request (GtkWindow *window, Window *self)
{
  DictateState state = dictate_engine_get_state (self->engine);

  if (state == DICTATE_IDLE)
    {
      /* what is in the compose line is not lost: it goes into the document */
      send_compose (self);
      save (self);
      return FALSE;
    }
  /* the words already said still go in, then it closes */
  self->close_when_idle = TRUE;
  dictate_engine_stop (self->engine);
  gtk_widget_set_visible (GTK_WIDGET (window), FALSE);
  return TRUE;
}

/* the document's margins: the phone's, or wider so that the text keeps to a readable column in the middle; and the
 * FAB's row, higher on a tablet */
static void
update_margins (Window *self)
{
  VibeosLayout *layout = vibeos_layout_get_for_window (GTK_WINDOW (self->window));
  int margin = MAX (TEXT_MARGIN, (vibeos_layout_get_width (layout) - COLUMN_MAX) / 2);

  gtk_text_view_set_left_margin (GTK_TEXT_VIEW (self->view), margin);
  gtk_text_view_set_right_margin (GTK_TEXT_VIEW (self->view), margin);
  /* the margins are the view's least width, which GTK keeps until asked again: unasked, a window of its own on a
   * tablet (vibeos-window-mode.h) made narrower stayed as wide as the margins it had when wide */
  gtk_widget_queue_resize (self->view);

  self->fab_row = vibeos_layout_is_tablet (layout) ? FAB_ROW_TABLET : FAB_ROW;
  gtk_text_view_set_bottom_margin (GTK_TEXT_VIEW (self->view), self->fab_row + 16);
  gtk_widget_set_margin_bottom (self->mic, (self->fab_row - FAB_SIZE) / 2 + (int) vibeos_snackbar_get_lift (self->snackbar));
}

/* the theme changed: the words still being recognised in its colour */
static void
update_partial (Window *self)
{
  GdkRGBA variant = vibeos_color (VIBEOS_ON_SURFACE_VARIANT);

  if (self->partial)
    g_object_set (self->partial, "foreground-rgba", &variant, NULL);
  if (self->compose_partial)
    g_object_set (self->compose_partial, "foreground-rgba", &variant, NULL);
}

static void
window_free (gpointer data)
{
  Window *self = data;

  /* the window's layout goes with the window; the theme stays */
  g_signal_handlers_disconnect_by_data (vibeos_theme_get_default (), self);
  g_signal_handlers_disconnect_by_data (self->env, self);
  g_clear_handle_id (&self->save_id, g_source_remove);
  g_clear_handle_id (&self->place_id, g_source_remove);
  g_clear_handle_id (&self->full_notice_id, g_source_remove);
  g_signal_handlers_disconnect_by_data (self->engine, self);
  dictate_engine_stop (self->engine);
  g_clear_object (&self->engine);
  g_signal_handlers_disconnect_by_data (self->settings, self);
  g_clear_object (&self->settings);
  if (self->locale_sub)
    g_dbus_connection_signal_unsubscribe (self->locale_bus, self->locale_sub);
  g_clear_object (&self->locale_bus);
  g_strfreev (self->session_languages);
  g_free (self->speaking);
  g_free (self->notice_shown);
  g_clear_pointer (&self->previous, g_ptr_array_unref);
  g_free (self->path);
  g_free (self);
}

/* Dictate's page: the app bar, the document, the microphone */
static GtkWidget *
dictate_content (Window *self)
{
  GtkWidget *content = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *title;
  GtkWidget *page = self->page = gtk_overlay_new ();
  GtkTextIter start;

  /* the app bar */
  title = gtk_label_new (_("Dictate"));
  gtk_widget_add_css_class (bar, "vibeos-app-bar");
  /* the title as every top bar has it (VibeosTopBar's: 22 sp, regular) */
  gtk_widget_add_css_class (title, "vibeos-top-bar-title");
  gtk_label_set_xalign (GTK_LABEL (title), 0);
  gtk_label_set_ellipsize (GTK_LABEL (title), PANGO_ELLIPSIZE_END);
  vibeos_label_set_font_padding_sp (title, 22);
  gtk_widget_set_valign (title, GTK_ALIGN_CENTER);
  gtk_widget_set_hexpand (title, TRUE);
  gtk_box_append (GTK_BOX (bar), title);
  {
    GtkWidget *code = gtk_label_new (NULL);

    /* the outline round the code only, in the middle of the touch target */
    gtk_widget_set_halign (code, GTK_ALIGN_CENTER);
    gtk_widget_set_valign (code, GTK_ALIGN_CENTER);
    self->language = vibeos_pressable_new (code);
  }
  gtk_widget_add_css_class (self->language, "vibeos-icon-button");
  gtk_widget_add_css_class (self->language, "dictate-language");
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (self->language), VIBEOS_RIPPLE_CIRCLE, 20);
  g_signal_connect (self->language, "clicked", G_CALLBACK (on_language), self);
  gtk_box_append (GTK_BOX (bar), self->language);
  self->copy = action ("dictate-copy-symbolic", _("Copy"), G_CALLBACK (on_copy), self);
  gtk_box_append (GTK_BOX (bar), self->copy);
  gtk_box_append (GTK_BOX (bar), action ("dictate-fullscreen-symbolic", _("Full screen"),
                                         G_CALLBACK (on_fullscreen_button), self));
  {
    /* libvibeos's ⋮, as every top bar has it (Adwaita's view-more is a size larger beside the other glyphs) */
    GtkWidget *more = action ("vibeos-more-symbolic", _("More options"), G_CALLBACK (on_more), self);

    gtk_widget_add_css_class (more, "vibeos-top-bar-end");
    gtk_box_append (GTK_BOX (bar), more);
  }
  /* gone in full screen, sliding up out of the way as the Terminal's bar */
  self->bar = gtk_revealer_new ();
  gtk_revealer_set_transition_type (GTK_REVEALER (self->bar), GTK_REVEALER_TRANSITION_TYPE_SLIDE_UP);
  gtk_revealer_set_transition_duration (GTK_REVEALER (self->bar), FULLSCREEN_MS);
  gtk_revealer_set_reveal_child (GTK_REVEALER (self->bar), TRUE);
  gtk_revealer_set_child (GTK_REVEALER (self->bar), bar);
  gtk_box_append (GTK_BOX (content), self->bar);

  /* the document */
  self->view = gtk_text_view_new ();
  self->buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (self->view));
  gtk_widget_add_css_class (self->view, "dictate-document");
  gtk_text_view_set_wrap_mode (GTK_TEXT_VIEW (self->view), GTK_WRAP_WORD_CHAR);
  gtk_text_view_set_left_margin (GTK_TEXT_VIEW (self->view), TEXT_MARGIN);
  gtk_text_view_set_right_margin (GTK_TEXT_VIEW (self->view), TEXT_MARGIN);
  gtk_text_view_set_top_margin (GTK_TEXT_VIEW (self->view), 8);
  gtk_text_view_set_pixels_inside_wrap (GTK_TEXT_VIEW (self->view), 4);
  gtk_text_view_set_pixels_below_lines (GTK_TEXT_VIEW (self->view), 4);
  /* read only: selectable, but nothing to type, so no keyboard */
  gtk_text_view_set_editable (GTK_TEXT_VIEW (self->view), FALSE);
  gtk_text_view_set_cursor_visible (GTK_TEXT_VIEW (self->view), FALSE);
  gtk_text_buffer_set_enable_undo (self->buffer, FALSE);
  {
    GdkRGBA variant = vibeos_color (VIBEOS_ON_SURFACE_VARIANT);

    self->partial = gtk_text_buffer_create_tag (self->buffer, "partial", "foreground-rgba", &variant, NULL);
  }
  gtk_text_buffer_get_start_iter (self->buffer, &start);
  self->from = gtk_text_buffer_create_mark (self->buffer, "dictation-from", &start, TRUE);
  self->to = gtk_text_buffer_create_mark (self->buffer, "dictation-to", &start, FALSE);
  self->anchor_start = gtk_text_buffer_create_mark (self->buffer, NULL, &start, TRUE);
  self->anchor_end = gtk_text_buffer_create_mark (self->buffer, NULL, &start, FALSE);
  touch_selection (self);
  load (self);
  g_signal_connect (self->buffer, "changed", G_CALLBACK (on_changed), self);
  g_signal_connect (self->buffer, "mark-set", G_CALLBACK (on_mark_set), self);

  self->scroller = spongy_scroll_view_new ();
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (self->scroller), self->view);
  gtk_widget_set_vexpand (self->scroller, TRUE);

  gtk_overlay_set_child (GTK_OVERLAY (page), self->scroller);
  g_signal_connect_swapped (spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (self->scroller)), "value-changed",
                            G_CALLBACK (queue_place), self);

  /* what to do, while there is nothing */
  self->hint = gtk_label_new (NULL);
  gtk_widget_add_css_class (self->hint, "dictate-hint");
  gtk_label_set_wrap (GTK_LABEL (self->hint), TRUE);
  gtk_label_set_justify (GTK_LABEL (self->hint), GTK_JUSTIFY_CENTER);
  gtk_widget_set_halign (self->hint, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (self->hint, GTK_ALIGN_CENTER);
  gtk_widget_set_can_target (self->hint, FALSE);
  gtk_overlay_add_overlay (GTK_OVERLAY (page), self->hint);

  /* what is missing, over the top of the document */
  self->notice = gtk_label_new (NULL);
  gtk_widget_add_css_class (self->notice, "dictate-notice");
  gtk_label_set_wrap (GTK_LABEL (self->notice), TRUE);
  gtk_label_set_xalign (GTK_LABEL (self->notice), 0);
  gtk_widget_set_halign (self->notice, GTK_ALIGN_FILL);
  gtk_widget_set_valign (self->notice, GTK_ALIGN_START);
  gtk_widget_set_can_target (self->notice, FALSE);
  gtk_widget_set_visible (self->notice, FALSE);
  gtk_overlay_add_overlay (GTK_OVERLAY (page), self->notice);

  /* the text fades out under the FAB's row, as the stopwatch's laps */
  {
    GtkWidget *fade = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);

    gtk_widget_add_css_class (fade, "dictate-fade");
    gtk_widget_set_valign (fade, GTK_ALIGN_END);
    gtk_widget_set_can_target (fade, FALSE);
    gtk_overlay_add_overlay (GTK_OVERLAY (page), fade);
  }

  self->selection_bar = selection_bar (self);
  gtk_overlay_add_overlay (GTK_OVERLAY (page), self->selection_bar);

  /* the microphone, in the middle of the bottom row */
  self->mic = dictate_mic_new (self->engine);
  gtk_widget_set_halign (self->mic, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (self->mic, GTK_ALIGN_END);
  g_signal_connect (self->mic, "clicked", G_CALLBACK (on_mic), self);
  gtk_overlay_add_overlay (GTK_OVERLAY (page), self->mic);

  self->snackbar = VIBEOS_SNACKBAR (vibeos_snackbar_new ());
  g_signal_connect (self->snackbar, "notify::lift", G_CALLBACK (on_lift), self);
  gtk_overlay_add_overlay (GTK_OVERLAY (page), GTK_WIDGET (self->snackbar));

  /* full screen's Back: there for the shell's back gesture to click, never seen or touched (update_marker) */
  self->back_probe = gtk_button_new ();
  gtk_widget_add_css_class (self->back_probe, "dictate-back-probe");
  gtk_widget_set_focusable (self->back_probe, FALSE);
  gtk_widget_set_can_target (self->back_probe, FALSE);
  gtk_widget_set_halign (self->back_probe, GTK_ALIGN_START);
  gtk_widget_set_valign (self->back_probe, GTK_ALIGN_START);
  /* TRANSLATORS: the shell's back gesture clicks the showing button named "Back" */
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->back_probe), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Back"), -1);
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->back_probe), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
                                  _("Exit full screen"), -1);
  gtk_widget_set_visible (self->back_probe, FALSE);
  g_signal_connect (self->back_probe, "clicked", G_CALLBACK (on_back_probe), self);
  gtk_overlay_add_overlay (GTK_OVERLAY (page), self->back_probe);

  gtk_box_append (GTK_BOX (content), page);
  gtk_box_append (GTK_BOX (content), compose_new (self));
  return content;
}

GtkWidget *
dictate_window_new (GtkApplication *app)
{
  Window *self = g_new0 (Window, 1);
  GtkWidget *content;

  self->window = vibeos_window_new (app);
  self->env = dictate_env_start ();
  self->engine = dictate_engine_new ();
  self->settings = g_settings_new ("vibeos.Dictate");
  self->path = g_build_filename (g_get_user_data_dir (), "vibeos-dictate", "document.txt", NULL);
  g_object_set_data_full (G_OBJECT (self->window), "dictate-window", self, window_free);
  gtk_window_set_title (GTK_WINDOW (self->window), _("Dictate"));

  content = dictate_content (self);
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
                                    _("Dictate"), -1);
    gtk_widget_set_can_target (self->marker, FALSE);
    gtk_widget_set_visible (self->marker, FALSE);
    gtk_box_append (GTK_BOX (outer), self->marker);
    vibeos_window_set_content (GTK_WINDOW (self->window), outer);
    /* Back, Escape, Alt+Left: the page over the document goes */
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
  g_signal_connect (self->window, "map", G_CALLBACK (on_window_map), self);
  g_signal_connect (self->window, "close-request", G_CALLBACK (on_close_request), self);
  g_signal_connect (self->window, "notify::fullscreened", G_CALLBACK (on_fullscreened), self);
  g_signal_connect_swapped (vibeos_layout_get_for_window (GTK_WINDOW (self->window)), "changed",
                            G_CALLBACK (update_margins), self);
  g_signal_connect_swapped (vibeos_theme_get_default (), "changed", G_CALLBACK (update_partial), self);
  update_margins (self);
  choose_language (self);
  show_notices (self);
  show_state (self);
  return self->window;
}
