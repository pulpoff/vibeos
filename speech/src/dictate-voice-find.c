/* dictate-voice-find: see dictate-voice-find.h. */
#include "dictate-voice-find.h"

#include <string.h>

/* the languages tiny-voca speaks, in vibeos-dictate/voices/LANGUAGE/TINY_VOCA_DIR: a Piper voice also there is not
 * used for them */
static const char *const TINY_VOCA_LANGUAGES[] = { "ru", NULL };
#define TINY_VOCA_DIR   "tiny-voca"

gboolean
dictate_voice_has_genders (const char *language)
{
  return language && g_strv_contains (TINY_VOCA_LANGUAGES, language);
}

/* a tiny-voca voice whole in `dir`: the model, its symbols and its front end's dictionary and models */
static gboolean
tiny_voca_whole (const char *dir)
{
  static const char *const FILES[] = { "model.onnx", "model.json", "stress.txt.gz", "accent.onnx", "omograph.onnx",
                                       "omograph_vocab.txt.gz", NULL };

  for (guint i = 0; FILES[i]; i++)
    {
      g_autofree char *path = g_build_filename (dir, FILES[i], NULL);
      if (!g_file_test (path, G_FILE_TEST_IS_REGULAR))
        return FALSE;
    }
  return TRUE;
}

static gint
compare_names (gconstpointer a, gconstpointer b)
{
  return g_strcmp0 (*(char *const *) a, *(char *const *) b);
}

/* vibeos-dictate/voices/LANGUAGE where the voices are kept: the user's data directory, then the system's */
static GPtrArray *
voice_dirs (const char *language)
{
  GPtrArray *dirs = g_ptr_array_new_with_free_func (g_free);
  const char *const *system = g_get_system_data_dirs ();

  g_ptr_array_add (dirs, g_build_filename (g_get_user_data_dir (), "vibeos-dictate", "voices", language, NULL));
  for (guint i = 0; system[i]; i++)
    g_ptr_array_add (dirs, g_build_filename (system[i], "vibeos-dictate", "voices", language, NULL));
  return dirs;
}

/* Chotu whole in `dir`: its model, vocab.json and its own speaker, in voices/ as its makers have it or beside the
 * model as it is downloaded; its model's path */
static char *
chotu_whole (const char *dir)
{
  g_autofree char *model = g_build_filename (dir, DICTATE_CHOTU_MODEL, NULL);
  g_autofree char *vocab = g_build_filename (dir, "vocab.json", NULL);
  g_autofree char *speaker = g_build_filename (dir, "voices", DICTATE_CHOTU_SPEAKER ".bin", NULL);
  g_autofree char *beside = g_build_filename (dir, DICTATE_CHOTU_SPEAKER ".bin", NULL);

  if (g_file_test (model, G_FILE_TEST_IS_REGULAR) && g_file_test (vocab, G_FILE_TEST_IS_REGULAR)
      && (g_file_test (speaker, G_FILE_TEST_IS_REGULAR) || g_file_test (beside, G_FILE_TEST_IS_REGULAR)))
    return g_steal_pointer (&model);
  return NULL;
}

/* a Kokoro voice whole in `dir`: its tokenizer and the smallest of its precisions that is there, the 8-bit one, else
 * the full one; its model's path */
static char *
kokoro_whole (const char *dir)
{
  static const char *const files[] = { "model_quantized.onnx", "model.onnx", NULL };
  g_autofree char *tokenizer = g_build_filename (dir, "tokenizer.json", NULL);

  if (!g_file_test (tokenizer, G_FILE_TEST_IS_REGULAR))
    return NULL;
  for (guint k = 0; files[k]; k++)
    {
      g_autofree char *model = g_build_filename (dir, files[k], NULL);
      if (g_file_test (model, G_FILE_TEST_IS_REGULAR))
        return g_steal_pointer (&model);
    }
  return NULL;
}

/* a language's code as a directory's name: nothing that leaves vibeos-dictate/voices */
static gboolean
plain_language (const char *language)
{
  return language && *language && !strchr (language, '/') && !strstr (language, "..");
}

void
dictate_voice_found_free (DictateVoiceFound *found)
{
  if (!found)
    return;
  g_free (found->id);
  g_free (found->model);
  g_free (found);
}

static void
add_found (GPtrArray *found, const char *id, char *model, gboolean user)
{
  DictateVoiceFound *f = g_new0 (DictateVoiceFound, 1);

  f->id = g_strdup (id);
  f->model = model;
  f->user = user;
  g_ptr_array_add (found, f);
}

GPtrArray *
dictate_voices_found (const char *language)
{
  GPtrArray *found = g_ptr_array_new_with_free_func ((GDestroyNotify) dictate_voice_found_free);
  g_autoptr (GPtrArray) dirs = NULL;

  if (!plain_language (language))
    return found;
  dirs = voice_dirs (language);
  for (guint i = 0; i < dirs->len; i++)
    {
      g_autoptr (GDir) dir = g_dir_open (dirs->pdata[i], 0, NULL);
      g_autoptr (GPtrArray) names = g_ptr_array_new_with_free_func (g_free);
      const char *name;

      while (dir && (name = g_dir_read_name (dir)))
        g_ptr_array_add (names, g_strdup (name));
      g_ptr_array_sort (names, compare_names);
      for (guint j = 0; j < names->len; j++)
        {
          const char *entry = names->pdata[j];
          g_autofree char *path = g_build_filename (dirs->pdata[i], entry, NULL);
          g_autofree char *config = g_strconcat (path, ".json", NULL);
          char *model;

          /* NAME.onnx with NAME.onnx.json beside it: Piper's */
          if (g_str_has_suffix (entry, ".onnx") && g_file_test (path, G_FILE_TEST_IS_REGULAR) &&
              g_file_test (config, G_FILE_TEST_IS_REGULAR))
            {
              g_autofree char *id = g_strndup (entry, strlen (entry) - strlen (".onnx"));
              add_found (found, id, g_steal_pointer (&path), i == 0);
            }
          else if (!g_file_test (path, G_FILE_TEST_IS_DIR))
            continue;
          else if (g_str_equal (entry, TINY_VOCA_DIR))
            {
              if (tiny_voca_whole (path))
                add_found (found, entry, g_build_filename (path, "model.onnx", NULL), i == 0);
            }
          else if (g_str_equal (entry, DICTATE_CHOTU_DIR))
            {
              if ((model = chotu_whole (path)))
                add_found (found, entry, model, i == 0);
            }
          else if ((model = kokoro_whole (path)))
            add_found (found, entry, model, i == 0);
        }
    }
  return found;
}

char *
dictate_voice_find_id (const char *language, const char *id)
{
  g_autoptr (GPtrArray) found = NULL;

  if (!id || !*id)
    return NULL;
  found = dictate_voices_found (language);
  for (guint i = 0; i < found->len; i++)
    {
      DictateVoiceFound *f = found->pdata[i];

      if (g_str_equal (f->id, id))
        return g_steal_pointer (&f->model);
    }
  return NULL;
}

char *
dictate_voice_find (const char *language)
{
  g_autoptr (GPtrArray) dirs = NULL;

  if (!plain_language (language))
    return NULL;
  dirs = voice_dirs (language);
  for (guint i = 0; i < dirs->len; i++)
    {
      g_autoptr (GDir) dir = NULL;
      g_autoptr (GPtrArray) names = g_ptr_array_new_with_free_func (g_free);
      const char *name;

      if (dictate_voice_has_genders (language))
        {
          g_autofree char *tiny_voca = g_build_filename (dirs->pdata[i], TINY_VOCA_DIR, NULL);
          if (tiny_voca_whole (tiny_voca))
            return g_build_filename (tiny_voca, "model.onnx", NULL);
          continue;
        }
      dir = g_dir_open (dirs->pdata[i], 0, NULL);
      while (dir && (name = g_dir_read_name (dir)))
        g_ptr_array_add (names, g_strdup (name));
      g_ptr_array_sort (names, compare_names);
      for (guint j = 0; j < names->len; j++)
        {
          g_autofree char *path = g_build_filename (dirs->pdata[i], names->pdata[j], NULL);
          g_autofree char *config = g_strconcat (path, ".json", NULL);
          char *model;

          if (g_str_has_suffix (path, ".onnx") && g_file_test (path, G_FILE_TEST_IS_REGULAR) &&
              g_file_test (config, G_FILE_TEST_IS_REGULAR))
            return g_steal_pointer (&path);
          if ((model = kokoro_whole (path)))
            return model;
        }
    }
  return NULL;
}
