/* dictate-speech-page: Settings › Voice and sounds. How fast Vibe speaks (talk-speed), its voice (the name of the one
 * it speaks its language with, a man's or a woman's where it has both; a tap opens the language's Models page, where
 * voices are chosen), how much it says (talk-verbosity), whether it listens again after a reply (talk-listen-again),
 * and one switch for its short sounds and vibrations (cue-sounds and cue-haptics together). */
#pragma once

#include "dictate-settings.h"

#include <gtk/gtk.h>
#include <vibeos.h>

G_BEGIN_DECLS

/* the page, for hooks->pages; `hooks` is copied (its settings and talk are referenced) */
GtkWidget  *dictate_speech_page_new    (GtkWidget *window, const DictateSettingsHooks *hooks);
/* the first page's line for it: "Speed: Normal · Sounds on" */
char       *dictate_speech_summary     (GSettings *settings);
/* whether a man or a woman speaks (talk-voice-gender), where the voice has both: "Female" */
const char *dictate_voice_gender_label (GSettings *settings);
/* the choice of it, a dialog over `window` */
void        dictate_voice_gender_choose (GtkWidget *window, GSettings *settings);

G_END_DECLS
