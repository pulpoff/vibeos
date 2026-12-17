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
 * (dictate_voice_is_choice_key). */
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

G_DEFINE_AUTOPTR_CLEANUP_FUNC (DictateOption, dictate_option_free)

G_END_DECLS
