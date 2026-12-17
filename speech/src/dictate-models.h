/* dictate-models: the languages Dictate hears and the speech models installed for them.
 *
 * A model is a directory in vibeos-dictate/models under the user's data directory or one of the system's, named as its
 * recogniser names its downloads: Moonshine's tiny-streaming-en, small-streaming-de, ...; Vosk's
 * vosk-model-small-ru-0.22, or vosk-small-ru; GigaAM's gigaam-fast-he and gigaam-fast-uk, and English's Parakeet
 * gigaam-parakeet-en, which GigaAM's recogniser runs (from the packages vibe-stt-fast-hebrew, vibe-stt-fast-ukrainian
 * and vibe-stt-parakeet-english). Its language is the part of the name that is a language's code, its recogniser
 * what the directory holds. Where a language has several, the one used is the one the user chose
 * (vibeos.Dictate's speech-models, from Vibe's Settings › Language › Models: dictate-catalogue.h) while it is on the
 * phone; else, automatically, the first of: Moonshine's tiny, small, base and medium streaming models, then a GigaAM
 * model, then Vosk's; the user's before the system's. */
#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

typedef enum {
  DICTATE_MOONSHINE,    /* punctuation and capitals of its own */
  DICTATE_VOSK,         /* lower case, no punctuation */
  DICTATE_GIGAAM,       /* GigaAM's CTC heads: lower case, no punctuation (GigaAM-v4's e2e head writes both); NeMo's
                         * Parakeet CTC, which it runs too: punctuation and capitals of its own */
} DictateKind;

typedef struct {
  const char *code;     /* ISO 639-1: "de" */
  const char *name;     /* the language's name for itself: "Deutsch" */
} DictateLanguage;

typedef struct {
  char *language;       /* its code */
  char *dir;
  DictateKind kind;
  guint arch;           /* Moonshine's model architecture (moonshine-api.h); 0 for the others */
} DictateModel;

/* the languages Dictate knows, in the order the language picker lists them (by their names) */
const DictateLanguage *dictate_languages        (guint *n);
const DictateLanguage *dictate_language_lookup  (const char *code);

/* the model for each language that has one, in dictate_languages' order */
GPtrArray             *dictate_models_installed (void);
/* the model for `code`, or NULL: the one chosen for it where it is on the phone, else the automatic one. Everything
 * that hears asks this (the engine at each start, Dictate, the keyboard's microphone, Navi), so all follow the choice */
DictateModel          *dictate_model_find       (const char *code);
/* every model on the phone for `code` (DictateModel *), in the order the automatic choice takes them: the first is
 * what dictate_model_find () gives when nothing is chosen. A directory of the same name in the user's data directory
 * and the system's is there twice, the user's first */
GPtrArray             *dictate_models_for       (const char *code);
DictateModel          *dictate_model_copy       (const DictateModel *model);
void                   dictate_model_free       (DictateModel *model);

/* The user's choice of a recogniser and a voice for each language: keys of vibeos.Dictate, Dictate's and Vibe's
 * shared settings (apps/dictate/data), each an a{ss} from a language's code to an option's id (dictate-catalogue.h) */
#define DICTATE_SETTINGS_SCHEMA "vibeos.Dictate"
#define DICTATE_CHOICE_MODELS   "speech-models"
#define DICTATE_CHOICE_VOICES   "talk-voices"
/* the id chosen for `language` in `key` of `settings` (NULL: vibeos.Dictate's, read now); NULL for none, an empty one,
 * or where the schema or the key is not installed (an older vibeos-speech-common's) */
char                  *dictate_choice_get       (GSettings *settings, const char *key, const char *language);

/* what to listen in when the user has not chosen: the first of the user's languages with a model, else English, else
 * the first language with one; NULL when there is no model at all */
char                  *dictate_language_default (void);
/* the same with the user's languages @names ("ru_RU.UTF-8", "ru", ...; first first): the session's as Settings has
 * just set them, which a running window has not taken into its own environment. NULL: the program's own
 * (g_get_language_names) */
char                  *dictate_language_default_in (const char *const *names);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (DictateModel, dictate_model_free)

G_END_DECLS
