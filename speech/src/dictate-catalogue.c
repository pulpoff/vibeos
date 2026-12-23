/* dictate-catalogue: see dictate-catalogue.h.
 *
 * Nothing is kept: each call looks at the tables and the data directories again, which is a few directory listings,
 * so that a list is never older than the phone's files (a download in another app, a package installed meanwhile). */
#include "dictate-catalogue.h"
#include "dictate-models.h"
#include "dictate-voice.h"
#include "dictate-voice-find.h"

#include <gio/gio.h>
#include <glib/gi18n-lib.h>
#include <string.h>

#define ENGLISH_VOICE_KEY "talk-english-voice"     /* the older choice of English's voice: piper or chotu */

static const char *
choice_key (DictateOptionKind kind)
{
  return kind == DICTATE_OPTION_RECOGNISER ? DICTATE_CHOICE_MODELS : DICTATE_CHOICE_VOICES;
}

void
dictate_option_free (DictateOption *option)
{
  if (!option)
    return;
  g_free (option->id);
  g_free (option->language);
  g_free (option->title);
  g_free (option->licence);
  g_free (option->path);
  g_free (option->name);
  g_free (option);
}

gboolean
dictate_option_present (const DictateOption *option)
{
  return option->state == DICTATE_OPTION_SYSTEM || option->state == DICTATE_OPTION_DOWNLOADED;
}

/* `path` is in vibeos-dictate under the user's data directory: downloaded, not the system's */
static gboolean
downloaded (const char *path)
{
  g_autofree char *root = g_build_filename (g_get_user_data_dir (), "vibeos-dictate", NULL);
  g_autofree char *inside = g_strconcat (root, G_DIR_SEPARATOR_S, NULL);

  return g_str_has_prefix (path, inside);
}

static gboolean
listed (GPtrArray *options, const char *id)
{
  for (guint i = 0; i < options->len; i++)
    if (g_str_equal (((DictateOption *) options->pdata[i])->id, id))
      return TRUE;
  return FALSE;
}

/* the pack of `language` that brings `id`, or whose model a language package installs as `id` */
static const DictatePack *
pack_of (const char *language, DictatePackKind kind, const char *id)
{
  guint n;
  const DictatePack *packs = dictate_packs (&n);

  for (guint i = 0; i < n; i++)
    {
      g_autofree char *own = NULL;

      if (packs[i].kind != kind || !g_str_equal (packs[i].language, language))
        continue;
      own = dictate_pack_id (&packs[i]);
      if (g_str_equal (own, id) || !g_strcmp0 (packs[i].packaged, id))
        return &packs[i];
    }
  return NULL;
}

static const DictateModelPackage *
package_of (const char *language, const char *id)
{
  guint n;
  const DictateModelPackage *packages = dictate_model_packages (&n);

  for (guint i = 0; i < n; i++)
    if (g_str_equal (packages[i].language, language) && g_str_equal (packages[i].dir, id))
      return &packages[i];
  return NULL;
}

char *
dictate_module_name (const char *language, DictateOptionKind kind, guint number)
{
  const DictateLanguage *known;
  const char *name;

  g_return_val_if_fail (language && number > 0, NULL);
  known = dictate_language_lookup (language);
  name = known ? known->name : language;
  if (kind == DICTATE_OPTION_RECOGNISER)
    return number == 1
      /* TRANSLATORS: a speech model's name as a module, the same as in VibeOS's store; %s is the language's name for
       * itself (English, Deutsch). STT (speech to text) stays as it is */
      ? g_strdup_printf (C_("speech module", "%s STT"), name)
      /* TRANSLATORS: the name of a language's second (third, ...) speech model; %s is the language's name for itself,
       * %u the model's number (2). STT stays as it is */
      : g_strdup_printf (C_("speech module", "%s STT %u"), name, number);
  return number == 1
    /* TRANSLATORS: a voice's name as a module, the same as in VibeOS's store; %s is the language's name for itself
     * (English, Deutsch). TTS (text to speech) stays as it is */
    ? g_strdup_printf (C_("speech module", "%s TTS"), name)
    /* TRANSLATORS: the name of a language's second (third, ...) voice; %s is the language's name for itself, %u the
     * voice's number (2). TTS stays as it is */
    : g_strdup_printf (C_("speech module", "%s TTS %u"), name, number);
}

char *
dictate_pack_name (const DictatePack *pack)
{
  return dictate_module_name (pack->language,
                              pack->kind == DICTATE_PACK_MODEL ? DICTATE_OPTION_RECOGNISER : DICTATE_OPTION_VOICE,
                              pack->number);
}

char *
dictate_model_package_name (const DictateModelPackage *package)
{
  return dictate_module_name (package->language, DICTATE_OPTION_RECOGNISER, package->number);
}

/* an option with its table's name and licence, where a table has it */
static DictateOption *
option_new (const char *language, DictateOptionKind kind, const char *id, DictateOptionState state,
            const DictatePack *pack, const DictateModelPackage *package)
{
  DictateOption *option = g_new0 (DictateOption, 1);

  option->id = g_strdup (id);
  option->language = g_strdup (language);
  option->kind = kind;
  option->state = state;
  option->pack = pack;
  option->package = package;
  option->title = g_strdup (pack ? pack->title : package ? package->title : id);
  option->licence = g_strdup (pack ? pack->licence : package ? package->licence : NULL);
  option->name = pack ? dictate_pack_name (pack) : package ? dictate_model_package_name (package) : g_strdup (id);
  return option;
}

/* a pack's own option on the phone, downloaded: what removing it frees is its files (and those of the voice it
 * replaces), which dictate-download.c counts as it removes them */
static gboolean
own_download (const DictateOption *option)
{
  g_autofree char *id = option->pack ? dictate_pack_id (option->pack) : NULL;

  return option->state == DICTATE_OPTION_DOWNLOADED && id && g_str_equal (id, option->id);
}

static void
list_recognisers (GPtrArray *options, const char *language)
{
  g_autoptr (GPtrArray) models = dictate_models_for (language);
  guint n;
  const DictatePack *packs = dictate_packs (&n);
  const DictateModelPackage *packages;

  for (guint i = 0; i < models->len; i++)
    {
      DictateModel *model = models->pdata[i];
      g_autofree char *id = g_path_get_basename (model->dir);
      const DictatePack *pack;
      DictateOption *option;

      /* the user's comes before the system's of the same name, and is the one dictate_model_find () takes */
      if (listed (options, id))
        continue;
      pack = pack_of (language, DICTATE_PACK_MODEL, id);
      option = option_new (language, DICTATE_OPTION_RECOGNISER, id,
                           downloaded (model->dir) ? DICTATE_OPTION_DOWNLOADED : DICTATE_OPTION_SYSTEM, pack,
                           pack ? NULL : package_of (language, id));
      option->path = g_strdup (model->dir);
      option->size = own_download (option) ? dictate_download_pack_size_downloaded (pack)
                                           : dictate_download_tree_size (model->dir);
      g_ptr_array_add (options, option);
    }
  for (guint i = 0; i < n; i++)
    {
      g_autofree char *id = NULL;
      DictateOption *option;

      if (packs[i].kind != DICTATE_PACK_MODEL || !g_str_equal (packs[i].language, language))
        continue;
      id = dictate_pack_id (&packs[i]);
      /* (the same model, as the language's package has it) */
      if (listed (options, id) || (packs[i].packaged && listed (options, packs[i].packaged)))
        continue;
      option = option_new (language, DICTATE_OPTION_RECOGNISER, id, DICTATE_OPTION_DOWNLOAD, &packs[i], NULL);
      option->size = dictate_pack_size (&packs[i]);
      g_ptr_array_add (options, option);
    }
  packages = dictate_model_packages (&n);
  for (guint i = 0; i < n; i++)
    {
      DictateOption *option;

      if (!g_str_equal (packages[i].language, language) || listed (options, packages[i].dir))
        continue;
      option = option_new (language, DICTATE_OPTION_RECOGNISER, packages[i].dir, DICTATE_OPTION_PACKAGE, NULL,
                           &packages[i]);
      option->size = packages[i].size;
      g_ptr_array_add (options, option);
    }
}

/* `model` is the file of a voice a newer one's download replaces (Russian's Piper Denis): that voice's until it goes */
static gboolean
replaced (const char *language, const char *model)
{
  guint n;
  const DictatePack *packs = dictate_packs (&n);

  for (guint i = 0; i < n; i++)
    for (const char *const *old = packs[i].replaces; g_str_equal (packs[i].language, language) && old && *old; old++)
      {
        g_autofree char *tail = g_strconcat (G_DIR_SEPARATOR_S "vibeos-dictate" G_DIR_SEPARATOR_S, *old, NULL);

        if (g_str_has_suffix (model, tail))
          return TRUE;
      }
  return FALSE;
}

/* what a voice takes on the phone: a Piper voice's model and its config, else all of its own directory */
static guint64
voice_size (const char *model, const char *id)
{
  g_autofree char *base = g_path_get_basename (model);
  g_autofree char *piper = g_strconcat (id, ".onnx", NULL);

  if (g_str_equal (base, piper))
    {
      g_autofree char *config = g_strconcat (model, ".json", NULL);
      return dictate_download_tree_size (model) + dictate_download_tree_size (config);
    }
  {
    g_autofree char *dir = g_path_get_dirname (model);
    return dictate_download_tree_size (dir);
  }
}

static void
list_voices (GPtrArray *options, const char *language)
{
  g_autoptr (GPtrArray) found = dictate_voices_found (language);
  guint n;
  const DictatePack *packs = dictate_packs (&n);

  for (guint i = 0; i < found->len; i++)
    {
      DictateVoiceFound *f = found->pdata[i];
      DictateOption *option;

      if (listed (options, f->id) || replaced (language, f->model))
        continue;
      option = option_new (language, DICTATE_OPTION_VOICE, f->id,
                           f->user ? DICTATE_OPTION_DOWNLOADED : DICTATE_OPTION_SYSTEM,
                           pack_of (language, DICTATE_PACK_VOICE, f->id), NULL);
      option->path = g_strdup (f->model);
      option->size = own_download (option) ? dictate_download_pack_size_downloaded (option->pack)
                                           : voice_size (f->model, f->id);
      g_ptr_array_add (options, option);
    }
  for (guint i = 0; i < n; i++)
    {
      g_autofree char *id = NULL;
      DictateOption *option;

      if (packs[i].kind != DICTATE_PACK_VOICE || !g_str_equal (packs[i].language, language))
        continue;
      id = dictate_pack_id (&packs[i]);
      if (listed (options, id))
        continue;
      option = option_new (language, DICTATE_OPTION_VOICE, id, DICTATE_OPTION_DOWNLOAD, &packs[i], NULL);
      option->size = dictate_pack_size (&packs[i]);
      g_ptr_array_add (options, option);
    }
}

GPtrArray *
dictate_catalogue_list (const char *language, DictateOptionKind kind)
{
  GPtrArray *options = g_ptr_array_new_with_free_func ((GDestroyNotify) dictate_option_free);

  if (!dictate_language_lookup (language))
    return options;
  if (kind == DICTATE_OPTION_RECOGNISER)
    list_recognisers (options, language);
  else
    list_voices (options, language);
  return options;
}

DictateOption *
dictate_catalogue_find (const char *language, DictateOptionKind kind, const char *id)
{
  g_autoptr (GPtrArray) options = dictate_catalogue_list (language, kind);

  for (guint i = 0; id && i < options->len; i++)
    if (g_str_equal (((DictateOption *) options->pdata[i])->id, id))
      return g_ptr_array_steal_index (options, i);
  return NULL;
}

char *
dictate_catalogue_in_use (GSettings *settings, const char *language, DictateOptionKind kind)
{
  g_autoptr (GPtrArray) options = NULL;
  g_autofree char *path = NULL;

  /* what the engine and the voice will take, as they take it */
  if (kind == DICTATE_OPTION_RECOGNISER)
    {
      g_autoptr (DictateModel) model = dictate_model_find (language);
      path = model ? g_strdup (model->dir) : NULL;
    }
  else
    path = dictate_voice_choose (settings, language, NULL, NULL);
  if (!path)
    return NULL;
  options = dictate_catalogue_list (language, kind);
  for (guint i = 0; i < options->len; i++)
    {
      DictateOption *option = options->pdata[i];

      if (!g_strcmp0 (option->path, path))
        return g_strdup (option->id);
    }
  return NULL;
}

/* `key` is one of `settings`' (an older schema may lack it) */
static gboolean
has_key (GSettings *settings, const char *key)
{
  g_autoptr (GSettingsSchema) schema = NULL;

  if (!settings)
    return FALSE;
  g_object_get (settings, "settings-schema", &schema, NULL);
  return schema && g_settings_schema_has_key (schema, key);
}

char *
dictate_catalogue_chosen (GSettings *settings, const char *language, DictateOptionKind kind)
{
  char *id = dictate_choice_get (settings, choice_key (kind), language);
  g_autoptr (GVariant) map = NULL;
  g_autofree char *english = NULL;

  if (id || kind != DICTATE_OPTION_VOICE || g_strcmp0 (language, DICTATE_CHOTU_LANGUAGE) != 0
      || !has_key (settings, ENGLISH_VOICE_KEY))
    return id;
  /* English with no entry of its own: the older key's choice, as dictate_voice_choose () reads it */
  map = has_key (settings, DICTATE_CHOICE_VOICES) ? g_settings_get_value (settings, DICTATE_CHOICE_VOICES) : NULL;
  if (map && g_variant_lookup (map, language, "&s", NULL))
    return NULL;
  english = g_settings_get_string (settings, ENGLISH_VOICE_KEY);
  return g_str_equal (english, "chotu") ? g_strdup (DICTATE_CHOTU_DIR) : NULL;
}

void
dictate_catalogue_choose (GSettings *settings, const char *language, DictateOptionKind kind, const char *id)
{
  const char *key = choice_key (kind);
  g_autoptr (GVariant) old = NULL;
  GVariantBuilder map;
  GVariantIter iter;
  const char *code, *value;

  if (!language || !has_key (settings, key))
    return;
  old = g_settings_get_value (settings, key);
  g_variant_builder_init (&map, G_VARIANT_TYPE ("a{ss}"));
  g_variant_iter_init (&iter, old);
  while (g_variant_iter_next (&iter, "{&s&s}", &code, &value))
    if (!g_str_equal (code, language))
      g_variant_builder_add (&map, "{ss}", code, value);
  if (id && *id)
    g_variant_builder_add (&map, "{ss}", language, id);
  g_settings_set_value (settings, key, g_variant_builder_end (&map));
  /* the older key, which an older reader of English's voice has, says the same */
  if (kind == DICTATE_OPTION_VOICE && g_str_equal (language, DICTATE_CHOTU_LANGUAGE)
      && has_key (settings, ENGLISH_VOICE_KEY))
    g_settings_set_string (settings, ENGLISH_VOICE_KEY, !g_strcmp0 (id, DICTATE_CHOTU_DIR) ? "chotu" : "piper");
}

gboolean
dictate_catalogue_remove (const DictateOption *option, GError **error)
{
  g_autofree char *base = NULL, *piper = NULL;

  if (option->state != DICTATE_OPTION_DOWNLOADED || !option->path)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, "%s was not downloaded", option->id);
      return FALSE;
    }
  if (own_download (option))
    return dictate_download_remove_pack (option->pack, error);
  /* one no pack has: a model's directory, a voice's own directory, or a Piper voice's model (with its config) */
  base = g_path_get_basename (option->path);
  piper = g_strconcat (option->id, ".onnx", NULL);
  if (option->kind == DICTATE_OPTION_VOICE && !g_str_equal (base, piper))
    {
      g_autofree char *dir = g_path_get_dirname (option->path);
      return dictate_download_remove_path (dir, error);
    }
  return dictate_download_remove_path (option->path, error);
}
