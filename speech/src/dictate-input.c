/* A microphone button's speech to text (dictate-input.h). */
#include "dictate-input.h"

#include "dictate-download-dialog.h"
#include "dictate-download.h"
#include "dictate-engine.h"
#include "dictate-gst.h"
#include "dictate-models.h"

#include <glib/gi18n-lib.h>
#include <string.h>
#include <vibeos.h>

#define GST_WAIT_MS 200
#define GST_WAIT_TRIES 50       /* ten seconds, then the audio is called not started */

struct _DictateInput {
  GtkWindow *window;
  DictateEngine *engine;
  GString *said;                /* the sentences finished this turn */
  DictateInputText on_text;
  DictateInputState on_state;
  gpointer data;
  guint wait;                   /* the source waiting for GStreamer */
  guint waits;
  gboolean gone;                /* freed while a download dialog was still open: the dialog's answer frees it */
  gboolean ensuring;            /* a download dialog may still answer */
};

/* the language to listen in: the interface's where it has a model on the phone or one to download, else Dictate's
 * choice of one that is on the phone (the user's first language with one, else English) */
static char *
input_language (void)
{
  g_autofree char *code = vibeos_interface_language ();
  g_autoptr (DictateModel) model = code ? dictate_model_find (code) : NULL;
  g_autofree char *other = NULL;

  if (model || (code && dictate_pack_find (code, DICTATE_PACK_MODEL)))
    return g_steal_pointer (&code);
  other = dictate_language_default ();
  return other ? g_steal_pointer (&other) : g_strdup (code ? code : "en");
}

static void
say (DictateInput *self, gboolean listening, const char *message)
{
  if (self->on_state)
    self->on_state (listening, message, self->data);
}

static void
on_engine_text (DictateEngine *engine, GStrv finished, const char *partial, DictateInput *self)
{
  g_autoptr (GString) text = NULL;

  for (guint i = 0; finished && finished[i]; i++)
    {
      if (self->said->len)
        g_string_append_c (self->said, ' ');
      g_string_append (self->said, finished[i]);
    }
  text = g_string_new (self->said->str);
  if (partial && *partial)
    g_string_append_printf (text, "%s%s", text->len ? " " : "", partial);
  /* a name or a place, not a sentence: the recogniser's full stop goes */
  while (text->len && strchr (".!?,;: ", text->str[text->len - 1]))
    g_string_truncate (text, text->len - 1);
  if (text->len && self->on_text)
    self->on_text (text->str, self->data);
}

static void
on_engine_state (DictateEngine *engine, DictateInput *self)
{
  DictateState state = dictate_engine_get_state (engine);
  gboolean on = state == DICTATE_STARTING || state == DICTATE_LISTENING;

  say (self, on, state == DICTATE_STARTING ? _("Getting ready…") : NULL);
}

static void
on_engine_error (DictateEngine *engine, const char *message, DictateInput *self)
{
  say (self, FALSE, message);
}

/* the language is there (its model and recogniser on the phone, downloaded just now or before): listening */
static void
on_language_ready (const char *language, gpointer data)
{
  DictateInput *self = data;
  g_autofree char *reason = NULL;

  self->ensuring = FALSE;
  if (self->gone)
    {
      g_free (self);
      return;
    }
  dictate_engine_set_language (self->engine, language);
  if (!dictate_engine_available (self->engine, &reason))
    {
      say (self, FALSE, reason);
      return;
    }
  g_string_truncate (self->said, 0);
  dictate_engine_start (self->engine);
}

static void listen (DictateInput *self);

/* GStreamer starts on a thread of its own (gst_init () may hang for good under a driver's plugin scanner, and
 * nothing waits on it): the tap goes on once it is up */
static gboolean
on_gst_waited (gpointer data)
{
  DictateInput *self = data;

  if (!dictate_gst_ready () && ++self->waits < GST_WAIT_TRIES)
    return G_SOURCE_CONTINUE;
  self->wait = 0;
  if (!dictate_gst_ready ())
    {
      g_autofree char *reason = NULL;

      /* the engine's reason, in Dictate's words: the audio has not started */
      dictate_engine_available (self->engine, &reason);
      say (self, FALSE, reason);
      return G_SOURCE_REMOVE;
    }
  listen (self);
  return G_SOURCE_REMOVE;
}

static void
listen (DictateInput *self)
{
  g_autofree char *language = NULL;

  if (!dictate_gst_ready ())
    {
      dictate_gst_start (NULL, NULL, NULL);
      say (self, FALSE, _("Getting ready…"));
      self->waits = 0;
      if (!self->wait)
        self->wait = g_timeout_add (GST_WAIT_MS, on_gst_waited, self);
      return;
    }
  language = input_language ();
  /* where the language's speech model is not on the phone, the user is offered it here */
  self->ensuring = TRUE;
  dictate_download_ensure (GTK_WIDGET (self->window), language, NULL, on_language_ready, self);
}

DictateInput *
dictate_input_new (GtkWindow *window, DictateInputText text, DictateInputState state, gpointer data)
{
  DictateInput *self = g_new0 (DictateInput, 1);

  self->window = window;
  self->on_text = text;
  self->on_state = state;
  self->data = data;
  self->said = g_string_new (NULL);
  /* GStreamer is started now, so that it is up by the first tap */
  if (!dictate_gst_ready ())
    dictate_gst_start (NULL, NULL, NULL);
  self->engine = dictate_engine_new ();
  /* the assistant's microphone, as Vibe's: a car's or a headset's while one is connected */
  dictate_engine_set_role (self->engine, "Assistant");
  /* one turn: it stops by itself once the speaker has finished */
  dictate_engine_set_turns (self->engine, TRUE);
  g_signal_connect (self->engine, "text", G_CALLBACK (on_engine_text), self);
  g_signal_connect (self->engine, "state-changed", G_CALLBACK (on_engine_state), self);
  g_signal_connect (self->engine, "error", G_CALLBACK (on_engine_error), self);
  return self;
}

gboolean
dictate_input_busy (DictateInput *self)
{
  return self->wait || dictate_engine_get_state (self->engine) != DICTATE_IDLE;
}

void
dictate_input_stop (DictateInput *self)
{
  if (self->wait)
    {
      g_clear_handle_id (&self->wait, g_source_remove);
      say (self, FALSE, NULL);
    }
  if (dictate_engine_get_state (self->engine) != DICTATE_IDLE)
    dictate_engine_stop (self->engine);
}

void
dictate_input_toggle (DictateInput *self)
{
  if (dictate_input_busy (self))
    dictate_input_stop (self);
  else
    listen (self);
}

void
dictate_input_free (DictateInput *self)
{
  if (!self)
    return;
  self->gone = TRUE;
  dictate_input_stop (self);
  g_signal_handlers_disconnect_by_data (self->engine, self);
  g_object_unref (self->engine);
  g_string_free (self->said, TRUE);
  self->said = NULL;
  self->engine = NULL;
  /* a download dialog still open answers once, or never (a cancel): the answer frees the struct */
  if (!self->ensuring)
    g_free (self);
}
