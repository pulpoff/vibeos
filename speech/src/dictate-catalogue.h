/* dictate-catalogue: every speech recogniser's model and every voice known for a language, on the phone or not, and the
 * user's choice among them (Vibe's Settings › Language › a language's Models).
 *
 * An option is one model or one voice. They are known from three places, so that another one is a table's entry and
 * no code: the packs that can be downloaded (dictate-download.h, several of each kind a language may have), the models
 * that are Debian packages of their own (DictateModelPackage), and what is on the phone, in vibeos-dictate/models and
 * vibeos-dictate/voices/LANGUAGE under the user's data directory and the system's, which no table has to know (a model
 * a language package installed). An option's id is its directory's name under models (tiny-streaming-en,
 * vosk-model-small-ru-0.22, gigaam-fast-uk), or under voices/LANGUAGE its Piper model's name without .onnx
 * (en_US-lessac-medium) or its directory's (tiny-voca, chotu-tts).
 *
 * The choice is vibeos.Dictate's speech-models and talk-voices (dictate-models.h): an id for a language. No entry, an
 * empty one, or an id that is not on the phone is the automatic choice, which the phone made before there was one:
 * dictate_model_find's order, dictate_voice_find's voice. dictate_model_find () and dictate_voice_choose () follow it,
 * so everything that hears or speaks does: the engine takes it at its next start, a voice from its next sentence
 * (dictate_voice_is_choice_key).
 *
 * Names. A speech model or voice is named for the user as a module of its language, the same in VibeOS's store
 * (vibeos.top) and in Vibe, Dictate and Settings: "LANGUAGE STT" for a speech model (speech to text), "LANGUAGE TTS"
 * for a voice (text to speech), its language's name for itself ("English STT", "Deutsch TTS"). The first of a
 * language's models, or of its voices, has no number; the others have theirs after the name, " 2", " 3", in the
 * order they were published: "English TTS 2". A number is given once and never changes, nor is it given again to
 * another, even once the one it was given to is gone: it is its table entry's own (DictatePack's and
 * DictateModelPackage's number), and a new model or voice takes the next free number of its language's models (packs
 * and packages together) or voices. The model's or voice's own name, its size, licence and maker go under the name:
 * the option's title here ("Parakeet CTC model"), a package's metainfo summary and description in the store
 * ("Parakeet CTC speech recognition model, 93 MB"). A model's package is named the same in both, its metainfo's name
 * the store's (English STT: vibe-stt-parakeet-english's top.vibeos.SpeechEnglishParakeet). STT and TTS are not
 * translated; the format, "%s STT", is, for a language that puts the name elsewhere. */
#pragma once

#include "dictate-download.h"

#include <gio/gio.h>

G_BEGIN_DECLS

typedef enum {
  DICTATE_OPTION_RECOGNISER,
  DICTATE_OPTION_VOICE,
} DictateOptionKind;

typedef enum {
  DICTATE_OPTION_SYSTEM,        /* on the phone, from the system: a package's, which only the system's package manager
                                 * removes */
  DICTATE_OPTION_DOWNLOADED,    /* on the phone, downloaded into the user's data directory: it can be removed */
  DICTATE_OPTION_DOWNLOAD,      /* not on the phone, a pack to download */
  DICTATE_OPTION_PACKAGE,       /* not on the phone, a package to install */
} DictateOptionState;

typedef struct {
  char *id;
  char *language;
  DictateOptionKind kind;
  DictateOptionState state;
  char *title;                  /* for the user, a name (not translated): its table's, else its id */
  char *licence;                /* its table's, NULL where no table has it */
  guint64 size;                 /* bytes: on the phone (downloaded, what removing it frees), else to come (a package's
                                 * about as much) */
  const DictatePack *pack;      /* its download, NULL for none */
  const DictateModelPackage *package;   /* the package it comes in, NULL for none */
  char *path;                   /* on the phone: a model's directory, a voice's model file; NULL when it is not */
  char *name;                   /* for the user, its name as a module, translated: "English STT", "English TTS 2"; its
                                 * title where no table has it (its id) */
} DictateOption;

/* every option of `kind` for `language` (DictateOption *): what is on the phone first, in the order the automatic
 * choice takes it, then what can be downloaded or installed, in the tables' order */
GPtrArray     *dictate_catalogue_list    (const char *language, DictateOptionKind kind);
/* the option `id` of them, NULL where it is not one */
DictateOption *dictate_catalogue_find    (const char *language, DictateOptionKind kind, const char *id);
gboolean       dictate_option_present    (const DictateOption *option);
void           dictate_option_free       (DictateOption *option);

/* the option in use for `language`: the one chosen where it is on the phone, else the automatic one; NULL when there
 * is none on the phone (or a voice is a file talk-voice names, outside the voices). `settings`: vibeos.Dictate, for
 * the voice */
char          *dictate_catalogue_in_use  (GSettings *settings, const char *language, DictateOptionKind kind);
/* the id chosen for `language`, NULL for the automatic choice */
char          *dictate_catalogue_chosen  (GSettings *settings, const char *language, DictateOptionKind kind);
/* `id` chosen for `language` from now on; NULL: the automatic choice again. For English's voice the older
 * talk-english-voice is set to match, so that a reader of it agrees */
void           dictate_catalogue_choose  (GSettings *settings, const char *language, DictateOptionKind kind,
                                          const char *id);
/* a downloaded option taken off the phone (DICTATE_OPTION_DOWNLOADED only) */
gboolean       dictate_catalogue_remove  (const DictateOption *option, GError **error);

/* the name of `language`'s model (DICTATE_OPTION_RECOGNISER) or voice of `number` (1 or more), as the names above say,
 * translated: "English STT", "English TTS 2" */
char          *dictate_module_name           (const char *language, DictateOptionKind kind, guint number);
/* a pack's and a model's package's, by their number */
char          *dictate_pack_name             (const DictatePack *pack);
char          *dictate_model_package_name    (const DictateModelPackage *package);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (DictateOption, dictate_option_free)

G_END_DECLS
