/* dictate-download-dialog: a language switched to that is not on the phone yet, downloaded when the user agrees.
 *
 * A language is ready when its speech model is installed (dictate-models.h) with its recogniser's library and, in
 * Vibe, there is a voice for it (dictate_download_set_talk). What it lacks of the models and voices comes from
 * dictate-download.h: a dialog names the language, what would be downloaded, from where and how much, with Cancel
 * and Download; then a dialog with the progress and Cancel; on a failure one that says why, with Retry. A
 * recogniser's library that is not installed (Vosk's) is code: it comes only as its signed package from the VibeOS
 * archive, installed by the system's package manager (dictate-package.h) in the same run, before the files.
 *
 * An app that only speaks (Navi) asks for a voice alone: the language's voice (dictate_voice_find), the
 * same pack Agent downloads, into the same place, so a voice downloaded in one app is the other's too. Vibe's
 * Settings ask for one model or voice the user chose among a language's (dictate-catalogue.h), the same way.
 *
 * Vibe's conversation (`talk`, a DictateTalk of apps/vibe) is only passed through here: what the dialogs need of it,
 * whether it has a voice for a language and how far a download is said aloud, Vibe hands in once
 * (dictate_download_set_talk). Dictate and Navi pass no conversation. */
#pragma once

#include "dictate-catalogue.h"

#include <gtk/gtk.h>

G_BEGIN_DECLS

typedef void (*DictateLanguageReady) (const char *language, gpointer data);

/* Vibe's conversation (apps/vibe/src/dictate-talk.h), which this code does not look into */
typedef struct _DictateTalk DictateTalk;

/* what a language's download asks of Vibe's conversation, given once, before any dialog (no copy is made) */
typedef struct {
  /* there is a voice that `talk` would speak `language` in: else the voice is downloaded with the language */
  gboolean (*has_voice)   (DictateTalk *talk, const char *language);
  /* `quarters` (1 to 3) of `language`'s download are in: Vibe may say so */
  void     (*downloading) (DictateTalk *talk, const char *language, guint quarters);
} DictateDownloadTalk;

void  dictate_download_set_talk (const DictateDownloadTalk *talk);

/* the language list's line under `language` when it is not ready (with Vibe's `talk`, its voice counts): what it
 * lacks; NULL when it is ready */
char *dictate_download_note   (const char *language, DictateTalk *talk);
/* `ready` at once when `language` is ready. Otherwise the user is asked to download what it lacks, sees it come, and
 * `ready` is called once it is all in place; or is told why it cannot be. A cancel, a failure that is not retried,
 * or the window closing leave everything as it was, and `ready` is not called. The dialogs are over `window`. */
void  dictate_download_ensure (GtkWidget *window, const char *language, DictateTalk *talk,
                               DictateLanguageReady ready, gpointer data);

/* the language list, Android's single-choice list over `window`: a radio row for each language, `current` checked, and
 * under one that is not ready what it lacks (dictate_download_note); a tap chooses it, and it is made ready
 * (dictate_download_ensure) before `ready` is called with it */
void  dictate_download_choose_language (GtkWidget *window, const char *current, DictateTalk *talk,
                                        DictateLanguageReady ready, gpointer data);

/* the same for an app that only speaks: the list's line under `language` ("60.3 MB to download", "Not available on
 * this phone"), NULL when its voice is there */
char *dictate_download_voice_note   (const char *language);
/* `ready` at once when `language`'s voice is there, else the user is asked to download it, as above; `app` is the
 * app's name in the question ("Navi") */
void  dictate_download_ensure_voice (GtkWidget *window, const char *language, const char *app,
                                     DictateLanguageReady ready, gpointer data);
/* the same for one model or voice of `language`, the option `id` of `kind` (dictate-catalogue.h): `ready` at once when
 * it is on the phone, else the user is asked to download it, or to install its package, as above (a recogniser's
 * missing library with it), and `ready` is called once it is there. `destroy` (or NULL) frees `data` once the dialogs
 * are done with it, whether `ready` was called or not */
void  dictate_download_ensure_option (GtkWidget *window, const char *language, DictateOptionKind kind, const char *id,
                                      DictateLanguageReady ready, gpointer data, GDestroyNotify destroy);
/* a download or an installation is going on, its progress on the screen (closing its window would stop it) */
gboolean dictate_download_running   (void);

G_END_DECLS
