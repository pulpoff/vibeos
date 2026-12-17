/* dictate-voice-find: where a language's voices are, without loading one (dictate-voice.h runs it, in Vibe and Navi).
 * Speech code of its own: a language's download (dictate-download-dialog.h) asks whether its voice is on the phone,
 * in every app that downloads one, so this needs nothing a voice runs on (onnxruntime, espeak-ng). */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

/* the voice for `language` (two letters) where the voices are kept, the downloaded ones (dictate-download.h) and the
 * packaged ones: vibeos-dictate/voices/LANGUAGE in the user's data directory, then in the system's. A language
 * tiny-voca speaks has only it, in tiny-voca/; another the first in each by name of a Piper voice (NAME.onnx with
 * NAME.onnx.json beside it) and a Kokoro directory. NULL when there is none */
char     *dictate_voice_find        (const char *language);
/* `language`'s voice speaks as a man or a woman (dictate_voice_set_gender), downloaded yet or not */
gboolean  dictate_voice_has_genders (const char *language);

/* English's second voice, which Vibe's settings may choose instead of its own (talk-voices, or the older
 * talk-english-voice): Chotu-TTS, in a directory of its own among English's voices
 * (vibeos-dictate/voices/en/DICTATE_CHOTU_DIR): its model, vocab.json and its speakers (NAME.bin) in voices/, as its
 * makers have them, or beside the model, as they are downloaded. dictate_voice_find () never takes it: it is spoken
 * only when chosen. */
#define DICTATE_CHOTU_LANGUAGE "en"
#define DICTATE_CHOTU_DIR      "chotu-tts"
#define DICTATE_CHOTU_MODEL    "chotu_tts_v0_3_fp32.onnx"
#define DICTATE_CHOTU_SPEAKER  "af_heart"       /* the one it speaks with unless another is named */

/* a voice on the phone, whole */
typedef struct {
  char *id;             /* a Piper voice's file name without .onnx (en_US-lessac-medium); a voice in a directory of
                         * its own, that directory's name (tiny-voca, chotu-tts, a Kokoro voice's) */
  char *model;          /* its model's path, as dictate_voice_load () takes it */
  gboolean user;        /* in the user's data directory (downloaded), not the system's */
} DictateVoiceFound;

/* every voice whole for `language` in its voices' directories (DictateVoiceFound *), the user's first, each by name:
 * Piper's, Kokoro's, tiny-voca and Chotu. What dictate_voice_find () takes is among them. A voice of the same id in
 * the user's directory and the system's is there twice */
GPtrArray *dictate_voices_found     (const char *language);
/* the voice `id` of `language` where it is whole (the user's first): its model's path; NULL where it is not there */
char      *dictate_voice_find_id    (const char *language, const char *id);
void       dictate_voice_found_free (DictateVoiceFound *found);

G_END_DECLS
