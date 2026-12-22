/* test-catalogue: every model and voice known for a language (dictate-catalogue.h), and the user's choice among them
 * as everything that hears or speaks takes it: dictate_model_find () for the recognisers, dictate_voice_choose () for
 * the voices. A language's own download stays what it was (dictate_pack_find), and a choice that is not on the phone
 * is the automatic one.
 *
 * The models and voices are stand-ins (the files a model or voice is found by, nearly empty: nothing is loaded) in the
 * test's own data directories, the user's and a system's (G_TEST_OPTION_ISOLATE_DIRS); the settings are the schema
 * the library reads, compiled in the build directory (GSETTINGS_SCHEMA_DIR), on a memory backend. */
#include "dictate-catalogue.h"
#include "dictate-models.h"
#include "dictate-voice.h"

#include <glib/gstdio.h>
#include <string.h>

static GSettings *settings;

static void
reset (void)
{
  const char *keys[] = { DICTATE_CHOICE_MODELS, DICTATE_CHOICE_VOICES, "talk-voice", "talk-english-voice" };

  for (guint i = 0; i < G_N_ELEMENTS (keys); i++)
    g_settings_reset (settings, keys[i]);
}

/* the user's vibeos-dictate, or the (only) system data directory's */
static char *
root (gboolean user)
{
  return g_build_filename (user ? g_get_user_data_dir () : g_get_system_data_dirs ()[0], "vibeos-dictate", NULL);
}

static char *
put (gboolean user, const char *path, gsize size)
{
  g_autofree char *base = root (user);
  char *file = g_build_filename (base, path, NULL);
  g_autofree char *dir = g_path_get_dirname (file);
  g_autofree char *data = g_malloc0 (size);

  g_assert_cmpint (g_mkdir_with_parents (dir, 0700), ==, 0);
  g_assert_true (g_file_set_contents (file, data, size, NULL));
  return file;
}

/* a model's directory under models, with the files dictate-models.c finds it by; its path */
static char *
put_model (gboolean user, const char *name)
{
  static const char *const MOONSHINE[] = { "streaming_config.json", "tokenizer.bin", "encoder.ort", "decoder_kv.ort",
                                           NULL };
  static const char *const VOSK[] = { "am/final.mdl", "conf/model.conf", NULL };
  static const char *const GIGAAM[] = { "gigaam.json", NULL };
  const char *const *files = g_str_has_prefix (name, "vosk-") ? VOSK
                           : g_str_has_prefix (name, "gigaam-") ? GIGAAM : MOONSHINE;
  g_autofree char *base = root (user);

  for (guint i = 0; files[i]; i++)
    {
      g_autofree char *path = g_build_filename ("models", name, files[i], NULL);
      g_free (put (user, path, 10));
    }
  return g_build_filename (base, "models", name, NULL);
}

static DictateOption *
option_at (GPtrArray *options, guint i)
{
  g_assert_cmpuint (i, <, options->len);
  return options->pdata[i];
}

/* Ukrainian's recognisers: GigaAM's package before it is installed; then it, from the system, and a model the user
 * put there that no table knows; the automatic choice, the user's, one that has gone */
static void
test_ukrainian (void)
{
  g_autoptr (GPtrArray) options = NULL;
  g_autoptr (DictateModel) model = NULL;
  g_autofree char *gigaam = NULL, *vosk = NULL, *in_use = NULL, *chosen = NULL;
  g_autoptr (GError) error = NULL;
  DictateOption *option;

  reset ();
  options = dictate_catalogue_list ("uk", DICTATE_OPTION_RECOGNISER);
  g_assert_cmpuint (options->len, ==, 1);
  option = option_at (options, 0);
  g_assert_cmpstr (option->id, ==, "gigaam-fast-uk");
  g_assert_cmpint (option->state, ==, DICTATE_OPTION_PACKAGE);
  g_assert_cmpstr (option->package->package, ==, "vibe-stt-fast-ukrainian");
  g_assert_cmpstr (option->title, ==, "GigaAM fast model");
  g_assert_cmpstr (option->name, ==, "Українська STT");
  g_assert_cmpstr (option->licence, ==, "MIT License");
  g_assert_cmpuint (option->size, >, 100000000);
  g_assert_null (option->path);
  g_assert_false (dictate_option_present (option));
  g_assert_null (dictate_catalogue_in_use (settings, "uk", DICTATE_OPTION_RECOGNISER));
  g_assert_null (dictate_model_find ("uk"));
  g_clear_pointer (&options, g_ptr_array_unref);

  gigaam = put_model (FALSE, "gigaam-fast-uk");
  vosk = put_model (TRUE, "vosk-model-small-uk");
  options = dictate_catalogue_list ("uk", DICTATE_OPTION_RECOGNISER);
  g_assert_cmpuint (options->len, ==, 2);
  /* in the automatic order: GigaAM before Vosk */
  option = option_at (options, 0);
  g_assert_cmpstr (option->id, ==, "gigaam-fast-uk");
  g_assert_cmpint (option->state, ==, DICTATE_OPTION_SYSTEM);
  g_assert_nonnull (option->package);
  g_assert_cmpstr (option->path, ==, gigaam);
  option = option_at (options, 1);
  g_assert_cmpstr (option->id, ==, "vosk-model-small-uk");
  g_assert_cmpint (option->state, ==, DICTATE_OPTION_DOWNLOADED);
  g_assert_cmpstr (option->title, ==, "vosk-model-small-uk");
  /* no table's: no number, its id */
  g_assert_cmpstr (option->name, ==, "vosk-model-small-uk");
  g_assert_null (option->licence);
  g_assert_null (option->pack);
  g_assert_cmpuint (option->size, ==, 20);
  g_clear_pointer (&options, g_ptr_array_unref);

  /* automatic */
  model = dictate_model_find ("uk");
  g_assert_cmpstr (model->dir, ==, gigaam);
  g_clear_pointer (&model, dictate_model_free);
  in_use = dictate_catalogue_in_use (settings, "uk", DICTATE_OPTION_RECOGNISER);
  g_assert_cmpstr (in_use, ==, "gigaam-fast-uk");
  g_clear_pointer (&in_use, g_free);
  g_assert_null (dictate_catalogue_chosen (settings, "uk", DICTATE_OPTION_RECOGNISER));

  /* chosen: what the engine, Dictate and the keyboard ask for */
  dictate_catalogue_choose (settings, "uk", DICTATE_OPTION_RECOGNISER, "vosk-model-small-uk");
  chosen = dictate_catalogue_chosen (settings, "uk", DICTATE_OPTION_RECOGNISER);
  g_assert_cmpstr (chosen, ==, "vosk-model-small-uk");
  model = dictate_model_find ("uk");
  g_assert_cmpstr (model->dir, ==, vosk);
  g_assert_cmpint (model->kind, ==, DICTATE_VOSK);
  g_clear_pointer (&model, dictate_model_free);
  in_use = dictate_catalogue_in_use (settings, "uk", DICTATE_OPTION_RECOGNISER);
  g_assert_cmpstr (in_use, ==, "vosk-model-small-uk");
  g_clear_pointer (&in_use, g_free);
  /* every language's at once, as Dictate's default language is found */
  {
    g_autoptr (GPtrArray) installed = dictate_models_installed ();
    g_assert_cmpuint (installed->len, ==, 1);
    g_assert_cmpstr (((DictateModel *) installed->pdata[0])->dir, ==, vosk);
  }
  /* another language's choice changes nothing here */
  dictate_catalogue_choose (settings, "ru", DICTATE_OPTION_RECOGNISER, "gigaam-fast-uk");
  model = dictate_model_find ("uk");
  g_assert_cmpstr (model->dir, ==, vosk);
  g_clear_pointer (&model, dictate_model_free);
  g_assert_null (dictate_model_find ("ru"));

  /* a choice that is not on the phone: the automatic one */
  dictate_catalogue_choose (settings, "uk", DICTATE_OPTION_RECOGNISER, "vosk-model-small-uk-gone");
  model = dictate_model_find ("uk");
  g_assert_cmpstr (model->dir, ==, gigaam);
  g_clear_pointer (&model, dictate_model_free);

  /* the user's model removed while it is chosen: the automatic one again */
  dictate_catalogue_choose (settings, "uk", DICTATE_OPTION_RECOGNISER, "vosk-model-small-uk");
  option = dictate_catalogue_find ("uk", DICTATE_OPTION_RECOGNISER, "vosk-model-small-uk");
  g_assert_nonnull (option);
  g_assert_true (dictate_catalogue_remove (option, &error));
  g_assert_no_error (error);
  dictate_option_free (option);
  g_assert_false (g_file_test (vosk, G_FILE_TEST_EXISTS));
  model = dictate_model_find ("uk");
  g_assert_cmpstr (model->dir, ==, gigaam);
  g_clear_pointer (&model, dictate_model_free);
  /* the system's is not removed */
  option = dictate_catalogue_find ("uk", DICTATE_OPTION_RECOGNISER, "gigaam-fast-uk");
  g_assert_false (dictate_catalogue_remove (option, &error));
  g_assert_nonnull (error);
  dictate_option_free (option);
  g_assert_true (g_file_test (gigaam, G_FILE_TEST_IS_DIR));

  /* automatic again */
  dictate_catalogue_choose (settings, "uk", DICTATE_OPTION_RECOGNISER, NULL);
  g_assert_null (dictate_catalogue_chosen (settings, "uk", DICTATE_OPTION_RECOGNISER));
  {
    g_autoptr (GVariant) map = g_settings_get_value (settings, DICTATE_CHOICE_MODELS);
    g_assert_false (g_variant_lookup (map, "uk", "&s", NULL));
    g_assert_true (g_variant_lookup (map, "ru", "&s", NULL));
  }
}

/* a language's own download stays the table's first: Russian's Vosk, English's Moonshine and Lessac; the same model
 * from a language package (vosk-small-ru) is the download's option, on the phone, and is not offered again */
static void
test_defaults (void)
{
  const DictatePack *ru = dictate_pack_find ("ru", DICTATE_PACK_MODEL);
  const DictatePack *lessac = dictate_pack_find ("en", DICTATE_PACK_VOICE);
  g_autoptr (GPtrArray) options = NULL;
  g_autofree char *id = NULL;
  DictateOption *option;

  reset ();
  id = dictate_pack_id (ru);
  g_assert_cmpstr (id, ==, "vosk-model-small-ru-0.22");
  g_clear_pointer (&id, g_free);
  id = dictate_pack_id (lessac);
  g_assert_cmpstr (id, ==, "en_US-lessac-medium");
  g_assert_cmpstr (dictate_pack_find ("en", DICTATE_PACK_MODEL)->place, ==, "models/tiny-streaming-en");
  g_assert_cmpstr (dictate_model_package ("uk")->package, ==, "vibe-stt-fast-ukrainian");
  /* English's Parakeet is not its own: Moonshine is what English's download brings */
  g_assert_null (dictate_model_package ("en"));

  /* English's recognisers: its own, then Parakeet's package */
  options = dictate_catalogue_list ("en", DICTATE_OPTION_RECOGNISER);
  g_assert_cmpuint (options->len, ==, 2);
  option = option_at (options, 0);
  g_assert_cmpstr (option->id, ==, "tiny-streaming-en");
  g_assert_cmpint (option->state, ==, DICTATE_OPTION_DOWNLOAD);
  g_assert_cmpuint (option->size, ==, dictate_pack_size (option->pack));
  g_assert_cmpstr (option->name, ==, "English STT 2");
  option = option_at (options, 1);
  g_assert_cmpstr (option->id, ==, "gigaam-parakeet-en");
  g_assert_cmpint (option->state, ==, DICTATE_OPTION_PACKAGE);
  g_assert_cmpstr (option->package->package, ==, "vibe-stt-parakeet-english");
  g_assert_cmpstr (option->title, ==, "Parakeet CTC model");
  /* the store's name for vibe-stt-parakeet-english, the same */
  g_assert_cmpstr (option->name, ==, "English STT");
  g_assert_cmpstr (option->licence, ==, "CC BY 4.0");
  g_assert_null (option->pack);
  g_clear_pointer (&options, g_ptr_array_unref);
  /* English's voices: its own, then Chotu */
  options = dictate_catalogue_list ("en", DICTATE_OPTION_VOICE);
  g_assert_cmpuint (options->len, ==, 2);
  g_assert_cmpstr (option_at (options, 0)->id, ==, "en_US-lessac-medium");
  g_assert_true (option_at (options, 0)->pack == lessac);
  g_assert_cmpstr (option_at (options, 0)->name, ==, "English TTS");
  g_assert_cmpstr (option_at (options, 1)->id, ==, DICTATE_CHOTU_DIR);
  g_assert_cmpstr (option_at (options, 1)->title, ==, "Chotu-TTS");
  g_assert_cmpstr (option_at (options, 1)->name, ==, "English TTS 2");
  g_assert_cmpint (option_at (options, 1)->state, ==, DICTATE_OPTION_DOWNLOAD);
  g_clear_pointer (&options, g_ptr_array_unref);

  g_free (put_model (FALSE, "vosk-small-ru"));
  options = dictate_catalogue_list ("ru", DICTATE_OPTION_RECOGNISER);
  g_assert_cmpuint (options->len, ==, 1);
  option = option_at (options, 0);
  g_assert_cmpstr (option->id, ==, "vosk-small-ru");
  g_assert_cmpint (option->state, ==, DICTATE_OPTION_SYSTEM);
  g_assert_cmpstr (option->title, ==, "Vosk small model");
  g_assert_cmpstr (option->name, ==, "Русский STT");
  g_assert_cmpstr (option->licence, ==, "Apache License 2.0");
  g_clear_pointer (&options, g_ptr_array_unref);

  /* a language with no voice (Hebrew) lists none, and its recogniser is its package */
  options = dictate_catalogue_list ("he", DICTATE_OPTION_VOICE);
  g_assert_cmpuint (options->len, ==, 0);
  g_clear_pointer (&options, g_ptr_array_unref);
  options = dictate_catalogue_list ("he", DICTATE_OPTION_RECOGNISER);
  g_assert_cmpuint (options->len, ==, 1);
  g_assert_cmpstr (option_at (options, 0)->id, ==, "gigaam-fast-he");
  g_clear_pointer (&options, g_ptr_array_unref);
  /* nothing for what is no language */
  options = dictate_catalogue_list ("xx", DICTATE_OPTION_RECOGNISER);
  g_assert_cmpuint (options->len, ==, 0);
  g_assert_null (dictate_catalogue_find (NULL, DICTATE_OPTION_VOICE, "tiny-voca"));
}

/* English with Moonshine downloaded and Parakeet's package installed: Moonshine stays the automatic choice, Parakeet
 * hears once it is chosen (GigaAM's recogniser), is not removed from Vibe (its package is Software's), and Moonshine
 * hears again when the choice is undone */
static void
test_english (void)
{
  g_autoptr (GPtrArray) options = NULL;
  g_autoptr (DictateModel) model = NULL;
  g_autofree char *moonshine = NULL, *parakeet = NULL, *in_use = NULL, *chosen = NULL;
  g_autoptr (GError) error = NULL;
  DictateOption *option;

  reset ();
  moonshine = put_model (TRUE, "tiny-streaming-en");
  parakeet = put_model (FALSE, "gigaam-parakeet-en");
  options = dictate_catalogue_list ("en", DICTATE_OPTION_RECOGNISER);
  g_assert_cmpuint (options->len, ==, 2);
  option = option_at (options, 0);
  g_assert_cmpstr (option->id, ==, "tiny-streaming-en");
  g_assert_cmpint (option->state, ==, DICTATE_OPTION_DOWNLOADED);
  g_assert_cmpstr (option->path, ==, moonshine);
  option = option_at (options, 1);
  g_assert_cmpstr (option->id, ==, "gigaam-parakeet-en");
  g_assert_cmpint (option->state, ==, DICTATE_OPTION_SYSTEM);
  g_assert_cmpstr (option->path, ==, parakeet);
  g_assert_cmpstr (option->title, ==, "Parakeet CTC model");
  g_assert_cmpstr (option->package->package, ==, "vibe-stt-parakeet-english");
  g_clear_pointer (&options, g_ptr_array_unref);

  /* automatic: Moonshine, though Parakeet is there */
  model = dictate_model_find ("en");
  g_assert_cmpstr (model->dir, ==, moonshine);
  g_assert_cmpint (model->kind, ==, DICTATE_MOONSHINE);
  g_clear_pointer (&model, dictate_model_free);
  in_use = dictate_catalogue_in_use (settings, "en", DICTATE_OPTION_RECOGNISER);
  g_assert_cmpstr (in_use, ==, "tiny-streaming-en");
  g_clear_pointer (&in_use, g_free);

  /* chosen: Parakeet hears, through GigaAM's recogniser, for English and every language's list */
  dictate_catalogue_choose (settings, "en", DICTATE_OPTION_RECOGNISER, "gigaam-parakeet-en");
  chosen = dictate_catalogue_chosen (settings, "en", DICTATE_OPTION_RECOGNISER);
  g_assert_cmpstr (chosen, ==, "gigaam-parakeet-en");
  model = dictate_model_find ("en");
  g_assert_cmpstr (model->dir, ==, parakeet);
  g_assert_cmpint (model->kind, ==, DICTATE_GIGAAM);
  g_assert_cmpstr (model->language, ==, "en");
  g_clear_pointer (&model, dictate_model_free);
  in_use = dictate_catalogue_in_use (settings, "en", DICTATE_OPTION_RECOGNISER);
  g_assert_cmpstr (in_use, ==, "gigaam-parakeet-en");
  g_clear_pointer (&in_use, g_free);
  {
    g_autoptr (GPtrArray) installed = dictate_models_installed ();
    g_assert_cmpuint (installed->len, ==, 1);
    g_assert_cmpstr (((DictateModel *) installed->pdata[0])->dir, ==, parakeet);
  }

  /* the package's model is not Vibe's to remove */
  option = dictate_catalogue_find ("en", DICTATE_OPTION_RECOGNISER, "gigaam-parakeet-en");
  g_assert_false (dictate_catalogue_remove (option, &error));
  g_assert_nonnull (error);
  g_clear_error (&error);
  dictate_option_free (option);
  g_assert_true (g_file_test (parakeet, G_FILE_TEST_IS_DIR));

  /* automatic again: Moonshine */
  dictate_catalogue_choose (settings, "en", DICTATE_OPTION_RECOGNISER, NULL);
  model = dictate_model_find ("en");
  g_assert_cmpstr (model->dir, ==, moonshine);
  g_clear_pointer (&model, dictate_model_free);
}

/* English's voices chosen through talk-voices: the voice that speaks, the older talk-english-voice kept in step and
 * still read while talk-voices has no English entry, a voice that has gone, and talk-voice before all */
static void
test_voices (void)
{
  g_autoptr (GPtrArray) options = NULL;
  g_autofree char *lessac = NULL, *chotu = NULL, *model = NULL, *in_use = NULL, *chosen = NULL, *english = NULL;
  g_autofree char *mine = NULL;
  const char *const chotu_files[] = { "vocab.json", DICTATE_CHOTU_SPEAKER ".bin", DICTATE_CHOTU_MODEL };
  g_autoptr (GError) error = NULL;
  DictateOption *option;

  reset ();
  g_assert_true (dictate_voice_is_choice_key (DICTATE_CHOICE_VOICES));
  lessac = put (TRUE, "voices/en/en_US-lessac-medium.onnx", 30);
  g_free (put (TRUE, "voices/en/en_US-lessac-medium.onnx.json", 2));
  for (guint i = 0; i < G_N_ELEMENTS (chotu_files); i++)
    {
      g_autofree char *path = g_build_filename ("voices", "en", DICTATE_CHOTU_DIR, chotu_files[i], NULL);
      g_free (chotu);
      chotu = put (FALSE, path, 4);
    }
  options = dictate_catalogue_list ("en", DICTATE_OPTION_VOICE);
  g_assert_cmpuint (options->len, ==, 2);
  option = option_at (options, 0);
  g_assert_cmpstr (option->id, ==, "en_US-lessac-medium");
  g_assert_cmpint (option->state, ==, DICTATE_OPTION_DOWNLOADED);
  g_assert_cmpstr (option->path, ==, lessac);
  g_assert_cmpuint (option->size, ==, 32);
  option = option_at (options, 1);
  g_assert_cmpstr (option->id, ==, DICTATE_CHOTU_DIR);
  g_assert_cmpint (option->state, ==, DICTATE_OPTION_SYSTEM);
  g_assert_cmpstr (option->path, ==, chotu);
  g_assert_nonnull (option->pack);
  g_clear_pointer (&options, g_ptr_array_unref);

  /* automatic: English's own */
  in_use = dictate_catalogue_in_use (settings, "en", DICTATE_OPTION_VOICE);
  g_assert_cmpstr (in_use, ==, "en_US-lessac-medium");
  g_clear_pointer (&in_use, g_free);

  /* Chotu chosen: it speaks, and the older key says so too */
  dictate_catalogue_choose (settings, "en", DICTATE_OPTION_VOICE, DICTATE_CHOTU_DIR);
  model = dictate_voice_choose (settings, "en", NULL, NULL);
  g_assert_cmpstr (model, ==, chotu);
  g_clear_pointer (&model, g_free);
  english = g_settings_get_string (settings, "talk-english-voice");
  g_assert_cmpstr (english, ==, "chotu");
  g_clear_pointer (&english, g_free);
  in_use = dictate_catalogue_in_use (settings, "en", DICTATE_OPTION_VOICE);
  g_assert_cmpstr (in_use, ==, DICTATE_CHOTU_DIR);
  g_clear_pointer (&in_use, g_free);

  /* Lessac chosen again */
  dictate_catalogue_choose (settings, "en", DICTATE_OPTION_VOICE, "en_US-lessac-medium");
  model = dictate_voice_choose (settings, "en", NULL, NULL);
  g_assert_cmpstr (model, ==, lessac);
  g_clear_pointer (&model, g_free);
  english = g_settings_get_string (settings, "talk-english-voice");
  g_assert_cmpstr (english, ==, "piper");
  g_clear_pointer (&english, g_free);

  /* from before talk-voices: talk-english-voice alone still chooses Chotu */
  g_settings_reset (settings, DICTATE_CHOICE_VOICES);
  g_settings_set_string (settings, "talk-english-voice", "chotu");
  model = dictate_voice_choose (settings, "en", NULL, NULL);
  g_assert_cmpstr (model, ==, chotu);
  g_clear_pointer (&model, g_free);
  chosen = dictate_catalogue_chosen (settings, "en", DICTATE_OPTION_VOICE);
  g_assert_cmpstr (chosen, ==, DICTATE_CHOTU_DIR);
  g_clear_pointer (&chosen, g_free);

  /* an English entry for a voice that is not on the phone: English's own, and the older key is not read */
  dictate_catalogue_choose (settings, "en", DICTATE_OPTION_VOICE, "en_US-amy-medium");
  g_settings_set_string (settings, "talk-english-voice", "chotu");
  model = dictate_voice_choose (settings, "en", NULL, NULL);
  g_assert_cmpstr (model, ==, lessac);
  g_clear_pointer (&model, g_free);

  /* talk-voice, a file, before all */
  dictate_catalogue_choose (settings, "en", DICTATE_OPTION_VOICE, DICTATE_CHOTU_DIR);
  mine = put (TRUE, "elsewhere/kokoro/model_quantized.onnx", 1);
  g_settings_set_string (settings, "talk-voice", mine);
  model = dictate_voice_choose (settings, "en", NULL, NULL);
  g_assert_cmpstr (model, ==, mine);
  g_clear_pointer (&model, g_free);
  g_assert_null (dictate_catalogue_in_use (settings, "en", DICTATE_OPTION_VOICE));
  g_settings_reset (settings, "talk-voice");

  /* the downloaded one removed while Chotu is chosen: its files go, it can be downloaded again, and Chotu speaks;
   * English has no voice of its own then (dictate_voice_find () never takes Chotu) */
  option = dictate_catalogue_find ("en", DICTATE_OPTION_VOICE, "en_US-lessac-medium");
  g_assert_true (dictate_catalogue_remove (option, &error));
  g_assert_no_error (error);
  dictate_option_free (option);
  g_assert_false (g_file_test (lessac, G_FILE_TEST_EXISTS));
  option = dictate_catalogue_find ("en", DICTATE_OPTION_VOICE, "en_US-lessac-medium");
  g_assert_cmpint (option->state, ==, DICTATE_OPTION_DOWNLOAD);
  dictate_option_free (option);
  model = dictate_voice_choose (settings, "en", NULL, NULL);
  g_assert_cmpstr (model, ==, chotu);
  g_clear_pointer (&model, g_free);
  g_assert_null (dictate_voice_find ("en"));
}

/* The names (dictate-catalogue.h): every model and voice of a table has a number, 1 or more, none two of a language's
 * models or two of its voices, packs and packages together; the first is named without it. The store names the
 * packages the same (their metainfo): English STT, Hebrew STT and Ukrainian STT there, in English */
static void
test_names (void)
{
  guint n_packs, n_packages;
  const DictatePack *packs = dictate_packs (&n_packs);
  const DictateModelPackage *packages = dictate_model_packages (&n_packages);
  g_autoptr (GHashTable) given = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  g_autofree char *name = NULL;

  for (guint i = 0; i < n_packs + n_packages; i++)
    {
      const char *language = i < n_packs ? packs[i].language : packages[i - n_packs].language;
      gboolean voice = i < n_packs && packs[i].kind == DICTATE_PACK_VOICE;
      guint number = i < n_packs ? packs[i].number : packages[i - n_packs].number;
      char *key = g_strdup_printf ("%s %s %u", language, voice ? "TTS" : "STT", number);

      g_assert_cmpuint (number, >=, 1);
      if (!g_hash_table_add (given, key))
        g_error ("%s is given twice", key);
    }
  /* (a language's second ones have the first: the numbers follow on) */
  for (guint i = 0; i < n_packs + n_packages; i++)
    {
      const char *language = i < n_packs ? packs[i].language : packages[i - n_packs].language;
      gboolean voice = i < n_packs && packs[i].kind == DICTATE_PACK_VOICE;
      guint number = i < n_packs ? packs[i].number : packages[i - n_packs].number;
      g_autofree char *before = g_strdup_printf ("%s %s %u", language, voice ? "TTS" : "STT", number - 1);

      g_assert_true (number == 1 || g_hash_table_contains (given, before));
    }

  for (guint i = 0; i < n_packages; i++)
    {
      g_autofree char *own = dictate_model_package_name (&packages[i]);

      if (g_str_equal (packages[i].package, "vibe-stt-parakeet-english"))
        g_assert_cmpstr (own, ==, "English STT");
      else if (g_str_equal (packages[i].package, "vibe-stt-fast-hebrew"))
        g_assert_cmpstr (own, ==, "עברית STT");
      else if (g_str_equal (packages[i].package, "vibe-stt-fast-ukrainian"))
        g_assert_cmpstr (own, ==, "Українська STT");
      else
        g_error ("%s: what is its name in the store?", packages[i].package);
    }
  name = dictate_pack_name (dictate_pack_find ("de", DICTATE_PACK_VOICE));
  g_assert_cmpstr (name, ==, "Deutsch TTS");
  g_clear_pointer (&name, g_free);
  name = dictate_module_name ("en", DICTATE_OPTION_VOICE, 3);
  g_assert_cmpstr (name, ==, "English TTS 3");
  g_clear_pointer (&name, g_free);
  /* a language no table knows: its code */
  name = dictate_module_name ("xx", DICTATE_OPTION_RECOGNISER, 1);
  g_assert_cmpstr (name, ==, "xx STT");
}

/* Russian: tiny-voca, and not Piper's Denis, whose files are tiny-voca's download's to remove */
static void
test_russian (void)
{
  static const char *const TINY_VOCA[] = { "model.onnx", "model.json", "stress.txt.gz", "accent.onnx",
                                           "omograph.onnx", "omograph_vocab.txt.gz", NULL };
  g_autoptr (GPtrArray) options = NULL;
  g_autofree char *in_use = NULL;

  reset ();
  g_free (put (TRUE, "voices/ru/ru_RU-denis-medium.onnx", 1));
  g_free (put (TRUE, "voices/ru/ru_RU-denis-medium.onnx.json", 1));
  options = dictate_catalogue_list ("ru", DICTATE_OPTION_VOICE);
  g_assert_cmpuint (options->len, ==, 1);
  g_assert_cmpstr (option_at (options, 0)->id, ==, "tiny-voca");
  g_assert_cmpint (option_at (options, 0)->state, ==, DICTATE_OPTION_DOWNLOAD);
  g_clear_pointer (&options, g_ptr_array_unref);
  for (guint i = 0; TINY_VOCA[i]; i++)
    {
      g_autofree char *path = g_build_filename ("voices", "ru", "tiny-voca", TINY_VOCA[i], NULL);
      g_free (put (TRUE, path, 3));
    }
  options = dictate_catalogue_list ("ru", DICTATE_OPTION_VOICE);
  g_assert_cmpuint (options->len, ==, 1);
  g_assert_cmpint (option_at (options, 0)->state, ==, DICTATE_OPTION_DOWNLOADED);
  /* what removing it frees: its files, and Denis's */
  g_assert_cmpuint (option_at (options, 0)->size, ==, 3 * 6 + 2);
  in_use = dictate_catalogue_in_use (settings, "ru", DICTATE_OPTION_VOICE);
  g_assert_cmpstr (in_use, ==, "tiny-voca");
}

int
main (int argc, char **argv)
{
  int status;

  g_test_init (&argc, &argv, G_TEST_OPTION_ISOLATE_DIRS, NULL);
  settings = dictate_voice_settings ();
  g_assert_nonnull (settings);
  g_test_add_func ("/catalogue/ukrainian", test_ukrainian);
  g_test_add_func ("/catalogue/defaults", test_defaults);
  g_test_add_func ("/catalogue/english", test_english);
  g_test_add_func ("/catalogue/voices", test_voices);
  g_test_add_func ("/catalogue/russian", test_russian);
  g_test_add_func ("/catalogue/names", test_names);
  status = g_test_run ();
  g_object_unref (settings);
  return status;
}
