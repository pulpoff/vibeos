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

char *
dictate_voice_find_other (const char *language)
{
  g_autoptr (GPtrArray) dirs = NULL;

  if (g_strcmp0 (language, DICTATE_CHOTU_LANGUAGE) != 0)
    return NULL;
  dirs = voice_dirs (language);
  for (guint i = 0; i < dirs->len; i++)
    {
      g_autofree char *dir = g_build_filename (dirs->pdata[i], DICTATE_CHOTU_DIR, NULL);
      g_autofree char *model = g_build_filename (dir, DICTATE_CHOTU_MODEL, NULL);
      g_autofree char *vocab = g_build_filename (dir, "vocab.json", NULL);
      /* its speaker in voices/, as its makers have it, or beside the model, as it is downloaded */
      g_autofree char *speaker = g_build_filename (dir, "voices", DICTATE_CHOTU_SPEAKER ".bin", NULL);
      g_autofree char *beside = g_build_filename (dir, DICTATE_CHOTU_SPEAKER ".bin", NULL);

      if (g_file_test (model, G_FILE_TEST_IS_REGULAR) && g_file_test (vocab, G_FILE_TEST_IS_REGULAR)
          && (g_file_test (speaker, G_FILE_TEST_IS_REGULAR) || g_file_test (beside, G_FILE_TEST_IS_REGULAR)))
        return g_steal_pointer (&model);
    }
  return NULL;
}

char *
dictate_voice_find (const char *language)
{
  g_autoptr (GPtrArray) dirs = NULL;

  if (!language || !*language || strchr (language, '/') || strstr (language, ".."))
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
          g_autofree char *tokenizer = g_build_filename (path, "tokenizer.json", NULL);

          if (g_str_has_suffix (path, ".onnx") && g_file_test (path, G_FILE_TEST_IS_REGULAR) &&
              g_file_test (config, G_FILE_TEST_IS_REGULAR))
            return g_steal_pointer (&path);
          if (g_file_test (tokenizer, G_FILE_TEST_IS_REGULAR))
            {
              /* the smallest of its precisions that is there: the 8-bit one, else the full one */
              static const char *const files[] = { "model_quantized.onnx", "model.onnx", NULL };
              for (guint k = 0; files[k]; k++)
                {
                  g_autofree char *model = g_build_filename (path, files[k], NULL);
                  if (g_file_test (model, G_FILE_TEST_IS_REGULAR))
                    return g_steal_pointer (&model);
                }
            }
        }
    }
  return NULL;
}
