/* dictate-models: see dictate-models.h. */
#include "dictate-models.h"
#include "moonshine-api.h"

#include <string.h>

/* by their names, as Android lists languages */
static const DictateLanguage LANGUAGES[] = {
  { "de", "Deutsch" },
  { "en", "English" },
  { "es", "Español" },
  { "fr", "Français" },
  { "it", "Italiano" },
  { "ru", "Русский" },
  { "uk", "Українська" },
  { "he", "עברית" },
};

/* Moonshine's streaming models, in the order they are preferred: the tiny one keeps up with speech on both reference
 * phones, the small one only on the faster */
static const struct { const char *prefix; guint arch; } MOONSHINE[] = {
  { "tiny-streaming-", MOONSHINE_MODEL_ARCH_TINY_STREAMING },
  { "small-streaming-", MOONSHINE_MODEL_ARCH_SMALL_STREAMING },
  { "base-streaming-", MOONSHINE_MODEL_ARCH_BASE_STREAMING },
  { "medium-streaming-", MOONSHINE_MODEL_ARCH_MEDIUM_STREAMING },
};
#define GIGAAM_RANK G_N_ELEMENTS (MOONSHINE)
#define VOSK_RANK (GIGAAM_RANK + 1)

const DictateLanguage *
dictate_languages (guint *n)
{
  *n = G_N_ELEMENTS (LANGUAGES);
  return LANGUAGES;
}

const DictateLanguage *
dictate_language_lookup (const char *code)
{
  for (guint i = 0; code && i < G_N_ELEMENTS (LANGUAGES); i++)
    if (g_str_equal (LANGUAGES[i].code, code))
      return &LANGUAGES[i];
  return NULL;
}

static gboolean
has_files (const char *dir, const char *const *files)
{
  for (; *files; files++)
    {
      g_autofree char *path = g_build_filename (dir, *files, NULL);

      if (!g_file_test (path, G_FILE_TEST_IS_REGULAR))
        return FALSE;
    }
  return TRUE;
}

/* the language in a model's name: the part of it, between dashes, that is a language's code */
static const DictateLanguage *
name_language (const char *name)
{
  g_auto (GStrv) parts = g_strsplit (name, "-", -1);

  for (guint i = 0; parts[i]; i++)
    {
      const DictateLanguage *language = dictate_language_lookup (parts[i]);

      if (language)
        return language;
    }
  return NULL;
}

/* how preferred the model in `dir` named `name` is (lower first), filling in `model`; -1 for none Dictate can run */
static int
rank (const char *dir, const char *name, DictateModel *model)
{
  static const char *const MOONSHINE_FILES[] = { "streaming_config.json", "tokenizer.bin", "encoder.ort",
                                                 "decoder_kv.ort", NULL };
  static const char *const VOSK_FILES[] = { "am/final.mdl", "conf/model.conf", NULL };
  /* the encoder's graph and the head's files are what gigaam.json names (dictate-gigaam.c) */
  static const char *const GIGAAM_FILES[] = { "gigaam.json", NULL };

  for (guint i = 0; i < G_N_ELEMENTS (MOONSHINE); i++)
    if (g_str_has_prefix (name, MOONSHINE[i].prefix) && has_files (dir, MOONSHINE_FILES))
      {
        model->kind = DICTATE_MOONSHINE;
        model->arch = MOONSHINE[i].arch;
        return i;
      }
  if (g_str_has_prefix (name, "gigaam-") && has_files (dir, GIGAAM_FILES))
    {
      model->kind = DICTATE_GIGAAM;
      model->arch = 0;
      return GIGAAM_RANK;
    }
  if (g_str_has_prefix (name, "vosk-") && has_files (dir, VOSK_FILES))
    {
      model->kind = DICTATE_VOSK;
      model->arch = 0;
      return VOSK_RANK;
    }
  return -1;
}

/* a model found in one of the data directories */
typedef struct {
  DictateModel model;
  char *name;           /* its directory's name: its id */
  int rank;             /* rank (): lower is preferred */
  guint order;          /* where it was found: the user's directory before the system's, by name in each */
} Found;

static void
found_free (Found *found)
{
  g_free (found->model.language);
  g_free (found->model.dir);
  g_free (found->name);
  g_free (found);
}

static int
compare_found (gconstpointer a, gconstpointer b)
{
  const Found *x = *(Found *const *) a, *y = *(Found *const *) b;

  if (x->rank != y->rank)
    return x->rank < y->rank ? -1 : 1;
  return x->order < y->order ? -1 : x->order > y->order;
}

/* every model Dictate can run, of every language or only `only`'s, in the order it prefers them when none is chosen:
 * by rank, and of the same rank the user's before the system's, then the first by name */
static GPtrArray *
scan (const char *only)
{
  GPtrArray *found = g_ptr_array_new_with_free_func ((GDestroyNotify) found_free);
  g_autoptr (GPtrArray) roots = g_ptr_array_new ();

  g_ptr_array_add (roots, (gpointer) g_get_user_data_dir ());
  for (const char *const *d = g_get_system_data_dirs (); *d; d++)
    g_ptr_array_add (roots, (gpointer) *d);

  for (guint r = 0; r < roots->len; r++)
    {
      g_autofree char *models = g_build_filename (roots->pdata[r], "vibeos-dictate", "models", NULL);
      g_autoptr (GDir) list = g_dir_open (models, 0, NULL);
      g_autoptr (GPtrArray) names = g_ptr_array_new_with_free_func (g_free);
      const char *name;

      if (!list)
        continue;
      while ((name = g_dir_read_name (list)))
        g_ptr_array_add (names, g_strdup (name));
      /* the directory's order is the file system's: the same choice every time all the same */
      g_ptr_array_sort_values (names, (GCompareFunc) g_strcmp0);
      for (guint i = 0; i < names->len; i++)
        {
          const char *entry = names->pdata[i];
          const DictateLanguage *language = name_language (entry);
          g_autofree char *dir = NULL;
          DictateModel model = { 0 };
          Found *f;
          int got;

          if (!language || (only && !g_str_equal (language->code, only)))
            continue;
          dir = g_build_filename (models, entry, NULL);
          got = rank (dir, entry, &model);
          if (got < 0)
            continue;
          f = g_new0 (Found, 1);
          f->model = model;
          f->model.language = g_strdup (language->code);
          f->model.dir = g_steal_pointer (&dir);
          f->name = g_strdup (entry);
          f->rank = got;
          f->order = found->len;
          g_ptr_array_add (found, f);
        }
    }
  g_ptr_array_sort (found, compare_found);
  return found;
}

/* `code`'s model among those found: the one named `chosen` where it is there (the user's first, as it comes first),
 * else the first, the automatic choice */
static DictateModel *
choose (GPtrArray *found, const char *code, const char *chosen)
{
  const Found *first = NULL;

  for (guint i = 0; i < found->len; i++)
    {
      const Found *f = found->pdata[i];

      if (!g_str_equal (f->model.language, code))
        continue;
      if (chosen && g_str_equal (f->name, chosen))
        return dictate_model_copy (&f->model);
      if (!first)
        first = f;
    }
  return first ? dictate_model_copy (&first->model) : NULL;
}

/* vibeos.Dictate where it is installed with the choice's keys; NULL otherwise */
static GSettings *
choice_settings (const char *key)
{
  GSettingsSchemaSource *source = g_settings_schema_source_get_default ();
  g_autoptr (GSettingsSchema) schema = source ? g_settings_schema_source_lookup (source, DICTATE_SETTINGS_SCHEMA, TRUE)
                                              : NULL;

  return schema && g_settings_schema_has_key (schema, key) ? g_settings_new_full (schema, NULL, NULL) : NULL;
}

char *
dictate_choice_get (GSettings *settings, const char *key, const char *language)
{
  g_autoptr (GSettings) own = NULL;
  g_autoptr (GSettingsSchema) schema = NULL;
  g_autoptr (GVariant) map = NULL;
  char *id = NULL;

  if (!language)
    return NULL;
  if (!settings)
    settings = own = choice_settings (key);
  if (!settings)
    return NULL;
  g_object_get (settings, "settings-schema", &schema, NULL);
  if (!schema || !g_settings_schema_has_key (schema, key))
    return NULL;
  map = g_settings_get_value (settings, key);
  if (!g_variant_is_of_type (map, G_VARIANT_TYPE ("a{ss}")) || !g_variant_lookup (map, language, "s", &id))
    return NULL;
  if (!*id)
    g_clear_pointer (&id, g_free);
  return id;
}

GPtrArray *
dictate_models_installed (void)
{
  g_autoptr (GPtrArray) found = scan (NULL);
  g_autoptr (GSettings) settings = choice_settings (DICTATE_CHOICE_MODELS);
  GPtrArray *models = g_ptr_array_new_with_free_func ((GDestroyNotify) dictate_model_free);

  for (guint i = 0; i < G_N_ELEMENTS (LANGUAGES); i++)
    {
      g_autofree char *chosen = settings ? dictate_choice_get (settings, DICTATE_CHOICE_MODELS, LANGUAGES[i].code)
                                         : NULL;
      DictateModel *model = choose (found, LANGUAGES[i].code, chosen);

      if (model)
        g_ptr_array_add (models, model);
    }
  return models;
}

DictateModel *
dictate_model_find (const char *code)
{
  g_autoptr (GPtrArray) found = NULL;
  g_autofree char *chosen = NULL;

  if (!dictate_language_lookup (code))
    return NULL;
  found = scan (code);
  /* the settings are read only where there is a choice to make */
  if (found->len > 1)
    chosen = dictate_choice_get (NULL, DICTATE_CHOICE_MODELS, code);
  return choose (found, code, chosen);
}

GPtrArray *
dictate_models_for (const char *code)
{
  g_autoptr (GPtrArray) found = NULL;
  GPtrArray *models = g_ptr_array_new_with_free_func ((GDestroyNotify) dictate_model_free);

  if (!dictate_language_lookup (code))
    return models;
  found = scan (code);
  for (guint i = 0; i < found->len; i++)
    g_ptr_array_add (models, dictate_model_copy (&((Found *) found->pdata[i])->model));
  return models;
}

DictateModel *
dictate_model_copy (const DictateModel *model)
{
  DictateModel *copy = g_new (DictateModel, 1);

  *copy = *model;
  copy->language = g_strdup (model->language);
  copy->dir = g_strdup (model->dir);
  return copy;
}

void
dictate_model_free (DictateModel *model)
{
  if (!model)
    return;
  g_free (model->language);
  g_free (model->dir);
  g_free (model);
}

char *
dictate_language_default (void)
{
  return dictate_language_default_in (NULL);
}

char *
dictate_language_default_in (const char *const *names)
{
  const char *const *locales = names ? names : g_get_language_names ();
  g_autoptr (GPtrArray) models = dictate_models_installed ();

  if (models->len == 0)
    return NULL;
  /* "de_DE.UTF-8" is de */
  for (guint i = 0; locales[i]; i++)
    {
      g_autofree char *code = g_ascii_strdown (locales[i], strcspn (locales[i], "_.@"));

      for (guint m = 0; m < models->len; m++)
        if (g_str_equal (((DictateModel *) models->pdata[m])->language, code))
          return g_steal_pointer (&code);
    }
  for (guint m = 0; m < models->len; m++)
    if (g_str_equal (((DictateModel *) models->pdata[m])->language, "en"))
      return g_strdup ("en");
  return g_strdup (((DictateModel *) models->pdata[0])->language);
}
