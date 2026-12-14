/* dictate-voice-find: where a language's voice is, without loading it (dictate-voice.h runs it, in Vibe and Navi).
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

G_END_DECLS
