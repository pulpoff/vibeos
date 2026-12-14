/* DictateInput: a microphone button's speech to text for any app, on the speech engine Dictate, Vibe and Navi run
 * (dictate-engine.h): the models and recognisers its language packages install, the language's download offered at
 * the first tap where it is missing (dictate-download-dialog.h). One turn at a time: it stops by itself once
 * the speaker has finished. The app builds the speech code in from here (as Navi does: dictate-engine.c,
 * dictate-models.c, dictate-moonshine.c, dictate-vosk.c, dictate-vad.c, dictate-gst.c, the download files) and
 * keeps its own button and field; this is the logic between them. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

typedef struct _DictateInput DictateInput;

/* what has been said so far, as one line without its closing punctuation (a name or a place, not a sentence) */
typedef void (*DictateInputText) (const char *text, gpointer data);
/* the microphone opened or closed (@listening), and what to tell the user: "Getting ready…", the error that stopped
 * it, or NULL for nothing (a message stays until the next call) */
typedef void (*DictateInputState) (gboolean listening, const char *message, gpointer data);

/* @window: what the download dialogs open over */
DictateInput *dictate_input_new       (GtkWindow *window, DictateInputText text, DictateInputState state,
                                       gpointer data);
/* a tap on the microphone button: starts listening (first the sound, then the language's model, as far as they
 * are missing), or stops while it listens or waits */
void          dictate_input_toggle    (DictateInput *self);
void          dictate_input_stop      (DictateInput *self);
gboolean      dictate_input_busy      (DictateInput *self);
/* stops, and frees */
void          dictate_input_free      (DictateInput *self);

G_END_DECLS
