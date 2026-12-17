/* dictate-models-page: Settings › Language › a language's Models: every speech recogniser and every voice known for
 * it (dictate-catalogue.h), to choose one of each, to download what is not on the phone and to remove what was
 * downloaded. A model or voice added to the speech library's tables shows here with no change to this page.
 *
 * Its title is the language's own name. Two cards with headers, Speech recognition and Voice: a radio row for each
 * model or voice, the one in use checked (the one chosen where it is on the phone, else the one the phone takes by
 * itself), with how it is on the phone and its size under it ("Downloaded, 63.2 MB"). A tap on one that is on the
 * phone chooses it; on one that is not, it comes as a language's download does (dictate-download-dialog.h: what comes,
 * its licence and from where asked first, the free space checked, its progress with Cancel) and is chosen once it is
 * there. A downloaded one has Remove, an icon at its end (its dialog says its licence and where it came from), but not
 * the one Vibe uses now (the checked one of the language Vibe speaks); one a package of the system's brought says it
 * is removed in Software. A language with no voice yet says so in its Voice card; one whose voice has a man's and a
 * woman's has the choice of them under its voices (Voice and sounds › Voice opens this page for the language Vibe
 * speaks). After a choice, a download or a removal the keyboard's focus is on that row again, and a screen reader is
 * told "Chosen" or "Removed".
 *
 * A recogniser chosen reaches the engine at its next start, which asks dictate_model_find () each time (Settings stop
 * the listening while they are open): the old model is unloaded and its memory given back before the new one loads
 * (dictate-engine.c, dictate-release.h). A voice is taken from Vibe's next sentence on (talk-voices is one of the keys
 * dictate_voice_is_choice_key () names). */
#pragma once

#include "dictate-settings.h"

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* the page for `language` (a code), for hooks->pages; `hooks` is copied (its settings and talk are referenced) */
GtkWidget *dictate_models_page_new     (GtkWidget *window, const DictateSettingsHooks *hooks, const char *language);
/* its rows again: the language in use, a choice, or what is on the phone changed */
void       dictate_models_page_refresh (GtkWidget *page);

G_END_DECLS
