/* dictate-voice: text to speech on the phone itself, for the conversation (dictate-talk.c).
 *
 * Four kinds of model, all ONNX, run by onnxruntime on the CPU. Three read phonemes that espeak-ng makes from the
 * text:
 *   Kokoro  a directory with model*.onnx, tokenizer.json (its phonemes' ids) and voices/NAME.bin (a voice's styles,
 *           510 rows of 256 floats: the row is picked by the phonemes' count). 24 kHz. Trained on misaki's phoneme
 *           notation, which espeak-ng's IPA is turned into (kokoro_phonemes ()).
 *   Piper   NAME.onnx with NAME.onnx.json beside it (rate, espeak voice, phoneme ids, scales). Usually 22.05 kHz.
 *   Chotu   Chotu-TTS (KingNish/Chotu-TTS-v0.3, distilled from Kokoro): a directory with chotu*.onnx, vocab.json (its
 *           phonemes' ids: Kokoro's, so it reads the same misaki notation) and NAME.bin (a speaker, 224 floats) in
 *           voices/ or beside the model. 24 kHz. A streaming model: it reads a text eight phonemes at a time, with eight more ahead, and
 *           carries its state from one step to the next. It has no speed of its own: its audio is stretched in time
 *           to `speed` (WSOLA, the pitch kept).
 * The third reads its own tokens:
 *   tiny-voca  Russian, a man's voice and a woman's: model.onnx with model.json beside it (its symbols, voices, rate:
 *           24 kHz), and its front end's dictionary and stress models (dictate-ru.h). A text is read a sentence at a
 *           time, a sentence too long for the model in its clauses.
 *
 * Not thread-safe: one voice is used from one thread at a time (espeak-ng is shared, under a lock). */
#pragma once

#include "dictate-voice-find.h"

#include <gio/gio.h>

G_BEGIN_DECLS

typedef struct _DictateVoice DictateVoice;

/* model: a Kokoro model file (its directory holds tokenizer.json and voices/), a Chotu one (vocab.json and voices/), a
 * Piper one (MODEL.json beside it) or tiny-voca's (model.json beside it); voice: Kokoro's or Chotu's speaker (e.g.
 * "af_heart", whose first letter is its language: a American English, b British), ignored for the others; threads:
 * onnxruntime's, 0 for its own choice */
DictateVoice *dictate_voice_load     (const char *model, const char *voice, int threads, GError **error);
void          dictate_voice_free     (DictateVoice *self);
guint         dictate_voice_get_rate (DictateVoice *self);
/* the phonemes `text` is spoken with, as the model reads them (for the log and the tests) */
char         *dictate_voice_phonemes (DictateVoice *self, const char *text, GError **error);
/* `text` spoken, at `speed` (1 normal, 2 twice as fast): *n mono samples, -1..1, at the voice's rate */
float        *dictate_voice_speak    (DictateVoice *self, const char *text, double speed, gsize *n, GError **error);

/* who speaks: "male" or "female", from the next text on; FALSE (and no change) for a voice that has no such speaker
 * (only tiny-voca has both) */
gboolean      dictate_voice_set_gender (DictateVoice *self, const char *gender);
/* dictate_voice_find () and dictate_voice_has_genders (): where a language's voice is (dictate-voice-find.h, in
 * apps/dictate/src with the rest of the speech code the apps share) */

/* Agent's voice for `language`, as its settings (vibeos.Dictate) choose it: talk-voice's file where it is there; else
 * the voice talk-voices has for the language where it is on the phone (dictate_voice_find_id); for English with no
 * entry there, Chotu where the older talk-english-voice chooses it and it is on the phone; else
 * dictate_voice_find (language). *name: Kokoro's speaker (talk-voice-name), *gender: who speaks where the voice has a
 * man and a woman (talk-voice-gender, for dictate_voice_set_gender); NULL for the voice's own, and either pointer may
 * be NULL. settings NULL: Agent's settings as they are by default. NULL when there is no voice: Agent does not speak
 * then. Another app that speaks with Agent's voices (Navi) asks this too, with dictate_voice_settings (), so that it
 * speaks as Agent does */
char         *dictate_voice_choose     (GSettings *settings, const char *language, char **name, char **gender);
/* Agent's settings, for dictate_voice_choose () in another app: NULL where their schema (vibeos-speech-common) is
 * not installed */
GSettings    *dictate_voice_settings   (void);
/* `key` is one of Agent's settings dictate_voice_choose () reads (for a "changed" handler) */
gboolean      dictate_voice_is_choice_key (const char *key);

G_END_DECLS
