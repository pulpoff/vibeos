/* dictate-download: the speech models and voices a language needs, fetched from their makers' servers.
 *
 * A pack is one thing a language may lack: a speech model (dictate-models.h: Moonshine's tiny streaming models from
 * download.moonshine.ai, Vosk's small models from alphacephei.com, the same files and sums as Dictate's language
 * packages, tools/vibeos-dictate-speech/build-debs.sh) or a voice Agent speaks it in (a Piper voice from
 * rhasspy/piper-voices on Hugging Face, at one revision; Russian's tiny-voca from egnch/tiny-voca-ru there, with its
 * front end's stress data from its source on GitHub, at one commit; English's Chotu-TTS, from KingNish/Chotu-TTS-v0.3
 * there, at one revision). A language may have several of each: the first is its own, which its download brings
 * (dictate_pack_find); the others come only when the user chooses one (dictate-catalogue.h). Every file is pinned
 * here, with its size and SHA-256.
 * Only data comes this way: a recogniser's library (dictate-recogniser.h) is code, and comes from its package.
 *
 * A download has a directory of its own in vibeos-dictate/.downloads under the user's data directory. Each file comes
 * into NAME.part, its sum taken as it comes, and is renamed NAME once its size and sum are right; a zip is then
 * unpacked there, only its directories and plain files, each inside its one top directory. Only once every file is
 * in and checked does it all move to its place in vibeos-dictate/models or vibeos-dictate/voices, by renames on the
 * same file system. After a failure or a cancel the directory goes, with everything in it: nothing is left half
 * there. Nothing that comes is ever run. */
#pragma once

#include "dictate-models.h"

#include <gio/gio.h>

G_BEGIN_DECLS

typedef struct {
  const char *name;     /* its name at the pack's source, and in its place */
  guint64 size;
  const char *sha256;
  const char *url;      /* where it comes from when that is not the pack's source (https://…/NAME) */
} DictateFile;

typedef enum {
  DICTATE_PACK_MODEL,   /* a speech model: a directory in vibeos-dictate/models */
  DICTATE_PACK_VOICE,   /* a voice: files in vibeos-dictate/voices/LANGUAGE, or in a directory of its own there */
} DictatePackKind;

typedef struct {
  const char *language;
  DictatePackKind kind;
  DictateKind recogniser;       /* a model's: the library it needs */
  const char *title;            /* for the user, the model's or voice's own name, under its name as a module (number):
                                 * "Moonshine tiny streaming model", "Piper voice Thorsten" */
  const char *licence;          /* its licence, for the user */
  const char *source;           /* https://…: the URL its files' names follow, after a / */
  const char *place;            /* under vibeos-dictate: a model's directory, "models/tiny-streaming-de"; a voice's,
                                 * "voices/de" */
  const char *archive_top;      /* a zip (its one file), unpacked: its one top directory, which is `place`'s last
                                 * part; NULL for plain files */
  const DictateFile *files;     /* up to one with a NULL name */
  const char *made;             /* a voice's: the start of the names of files the app makes from them there (a
                                 * sorted dictionary), which go when they go */
  const char *const *replaces;  /* a voice's: the files of the one it replaces, under vibeos-dictate, as the app
                                 * downloaded them ("voices/ru/ru_RU-denis-medium.onnx"); they go once it is in place,
                                 * and are its own until then (its size, its removal) */
  const char *packaged;         /* a model's: the directory's name the language's package gives the same model, where
                                 * it is not `place`'s (Vosk's vosk-small-ru): the same option on the phone */
  guint number;                 /* its number among its language's speech models or voices, for its name as a module
                                 * (dictate-catalogue.h: 1 is "English TTS", 2 "English TTS 2"): given once, kept */
} DictatePack;

/* `language`'s own speech model or voice to download, the first of its kind in the table; NULL if there is none */
const DictatePack *dictate_pack_find   (const char *language, DictatePackKind kind);
/* the id of the model or voice it brings (dictate-catalogue.h): its directory's name under vibeos-dictate/models or
 * voices/LANGUAGE where it has one ("tiny-streaming-de", "tiny-voca"), else its model file's name without .onnx
 * ("de_DE-thorsten-medium") */
char              *dictate_pack_id     (const DictatePack *pack);

/* a speech model that is a Debian package of its own (GigaAM's Hebrew and Ukrainian, about 200 MB each; English's
 * Parakeet, 132 MB, a second model for English), installed by the system's package manager as a recogniser's library
 * is, not downloaded */
typedef struct {
  const char *language;
  DictateKind recogniser;
  const char *package;
  const char *dir;              /* the directory it installs in vibeos-dictate/models: its id */
  const char *title, *licence;  /* for the user, as a pack's */
  guint64 size;                 /* about what it takes on the phone, for the user before it is looked up */
  guint number;                 /* as a pack's, among the same language's speech models, packs and packages alike: its
                                 * name as a module, the store's for it too ("English STT") */
} DictateModelPackage;

/* `language`'s own, the first in the table: NULL where its model is downloaded (dictate_pack_find: English, whose
 * Parakeet is only an option of the catalogue's) or there is none */
const DictateModelPackage *dictate_model_package  (const char *language);
/* every one, for the catalogue and the tests: `n` of them */
const DictateModelPackage *dictate_model_packages (guint *n);
guint64            dictate_pack_size   (const DictatePack *pack);
/* its files' hosts, for the user: "huggingface.co", "huggingface.co, raw.githubusercontent.com" */
char              *dictate_pack_host   (const DictatePack *pack);
/* every pack, for the tests: `n` of them */
const DictatePack *dictate_packs       (guint *n);
/* the pack whose voice `model` is (a voice dictate_voice_choose () gave): found by its place under vibeos-dictate and
 * its file's name, in whichever data directory it is (downloaded, or packaged); NULL for a voice no pack has (a file
 * talk-voice names) */
const DictatePack *dictate_pack_for_voice (const char *model);
/* the voice `model` as Agent names it, for an app that speaks with it (Navi): its pack's title ("Piper voice
 * Lessac"), else its own file's name without ".onnx", or the name of the directory a model.onnx is in */
char              *dictate_voice_title    (const char *model);

typedef enum {
  DICTATE_DOWNLOAD_WAITING,     /* not started */
  DICTATE_DOWNLOAD_FETCHING,
  DICTATE_DOWNLOAD_INSTALLING,  /* all in: unpacked and moved to their places */
  DICTATE_DOWNLOAD_DONE,
  DICTATE_DOWNLOAD_FAILED,      /* dictate_download_get_error says why */
  DICTATE_DOWNLOAD_CANCELLED,
} DictateDownloadState;

#define DICTATE_TYPE_DOWNLOAD (dictate_download_get_type ())
G_DECLARE_FINAL_TYPE (DictateDownload, dictate_download, DICTATE, DOWNLOAD, GObject)

/* the packs (kept: they are this file's table, or the caller's for as long as the download) */
DictateDownload     *dictate_download_new          (const DictatePack *const *packs, guint n);
/* fetches the packs; their files move to their places once all of them are in and checked */
void                 dictate_download_start        (DictateDownload *self);
/* stops, and what was fetched goes; once the files are being moved to their places it is too late, and they are */
void                 dictate_download_cancel       (DictateDownload *self);
DictateDownloadState dictate_download_get_state    (DictateDownload *self);
/* the packs' bytes, and how many of them have come */
guint64              dictate_download_get_size     (DictateDownload *self);
guint64              dictate_download_get_received (DictateDownload *self);
/* the pack coming now */
const DictatePack   *dictate_download_get_pack     (DictateDownload *self);
/* what went wrong, for the user */
const char          *dictate_download_get_error    (DictateDownload *self);

/* Signals, on the main thread:
 *   "progress" (): more has come, at most ten times a second
 *   "finished" (): DONE, FAILED or CANCELLED, with nothing left of the download but what is in its place */

/* the free bytes where the downloads go */
guint64   dictate_download_free_space  (void);

/* for the tests: `archive` (a zip or a tar) unpacked into the directory `dir`, every entry a directory or a plain
 * file inside `top`, `limit` bytes in all at most */
gboolean  dictate_download_unpack      (const char *archive, const char *dir, const char *top, guint64 limit,
                                        GCancellable *cancellable, GError **error);
/* `path` and all in it, without following a link */
gboolean  dictate_download_remove_tree (const char *path, GError **error);

/* what was downloaded of `pack` and is in its place under the user's data directory, in bytes: a model's directory, a
 * voice's files and what was made from them, and those of the voice it replaces while they are there; 0 when nothing
 * (what the system has is not counted) */
guint64   dictate_download_pack_size_downloaded (const DictatePack *pack);
/* takes that off the phone again, without following a link: a model's directory out of its place in one rename first,
 * so that a removal cut short leaves no half model there; a voice's model before the rest, as it is found by it */
gboolean  dictate_download_remove_pack     (const DictatePack *pack, GError **error);
/* the same for every pack of `language`, its models and voices */
guint64   dictate_download_downloaded_size (const char *language);
gboolean  dictate_download_remove          (const char *language, GError **error);
/* a model or voice no pack has, in vibeos-dictate under the user's data directory (put there by hand), taken off the
 * phone: `path` a model's or voice's directory, or a Piper voice's NAME.onnx (and its NAME.onnx.json after it);
 * nothing outside that directory is touched */
gboolean  dictate_download_remove_path     (const char *path, GError **error);
/* the bytes of `path` and all in it, links not followed (nor counted) */
guint64   dictate_download_tree_size       (const char *path);

G_END_DECLS
