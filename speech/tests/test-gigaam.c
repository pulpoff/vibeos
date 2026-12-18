/* test-gigaam: dictate-gigaam.c's frontend and CTC head without a model. The source is included, for its static
 * functions. Nothing is downloaded:
 *   GigaAM's frontend (gigaam.json's defaults) gives what the committed one gave (golden values from it, for the same
 *     synthetic signal: parakeet-en-20261217/scripts/golden-gigaam.c);
 *   NeMo's (Parakeet's gigaam.json) gives what NeMo 3.0.0's AudioToMelSpectrogramPreprocessor gives (golden values
 *     from a numpy copy of it checked against NeMo to 2e-5: parakeet-en-20261217/scripts/golden_nemo.py), and its
 *     filters are librosa's;
 *   a frontend it cannot make, and "outputs" that are not the head's, are refused;
 *   the CTC head reads both kinds of tokens.txt and joins SentencePiece's pieces.
 * With GIGAAM_TEST_MODEL (a model directory), GIGAAM_TEST_WAV (16 kHz mono 16-bit) and GIGAAM_TEST_TEXT, also a
 * whole utterance through the stream, as the engine gives it (64 ms pieces, 700 ms of quiet).
 * The golden values were made on a PC, whose compiler joins no a * b + c into one fused multiply-add (x86-64 has none
 * by default); on arm64 GCC joins them, which moves the quietest bands' logs by up to 3e-3 (the 0.2.5 arm64 test run,
 * 2026-12-18: 38 values past 1e-4; with them kept apart every value within it, the largest 8.4e-5). The frontend is
 * compiled here with them kept apart, so the test compares the computation and not one CPU's rounding. */
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize ("fp-contract=off")
#endif
#include "dictate-gigaam.c"

#include <glib/gstdio.h>

#define SIGNAL 4000

static const float GIGAAM_FRAMES[3][64] = {
  /* frame 0 */
  { -10.7902, -9.54636, -9.08837, -9.33163, -7.52238, -6.97405, -6.30994, -4.99728, -3.11893, -0.372649, 4.43877,
    5.58854, 6.09984, 4.17686, -1.31275, -3.81749, -5.59986, -7.09298, -8.59632, -10.6123, -9.89471, -7.54121,
    -5.45333, -3.10601, 3.56571, 5.45144, 4.7343, 0.529534, -4.72299, -7.14801, -8.63692, -9.85734, -10.8938,
    -11.7821, -12.557, -13.244, -13.853, -14.4, -14.9786, -15.3908, -15.9054, -16.3067, -16.7025, -17.0883, -17.4584,
    -17.8117, -18.144, -18.428, -18.7244, -18.8652, -18.5549, -16.5293, -6.80917, -3.33767, -5.3288, -16.2525,
    -19.5738, -20.7233, -20.7233, -20.7233, -20.7233, -20.7233, -20.7233, -20.7233 },
  /* frame 7 */
  { -10.1308, -8.8869, -8.70881, -8.95208, -7.34412, -6.90387, -6.26592, -4.97638, -3.11533, -0.372648, 4.43883,
    5.58854, 6.09976, 4.17721, -1.30481, -3.77871, -5.47056, -6.72681, -7.6197, -8.06948, -7.93739, -6.95493,
    -5.30244, -3.07357, 3.56557, 5.45142, 4.73438, 0.528426, -4.74562, -7.21047, -8.74451, -10.0235, -11.1273,
    -12.0872, -12.9354, -13.6953, -14.3762, -14.9945, -15.6411, -16.1166, -16.6951, -17.1517, -17.6042, -18.0481,
    -18.4738, -18.888, -19.2936, -19.6833, -20.1513, -20.4964, -19.7196, -16.7378, -2.87955, 0.754111, -1.2773,
    -16.1812, -19.3164, -20.7233, -20.7233, -20.7233, -20.7233, -20.7233, -20.7233, -20.7233 },
  /* frame 23 */
  { -10.9276, -9.68371, -9.1702, -9.41346, -7.56961, -7.00089, -6.32982, -5.01114, -3.12473, -0.37411, 4.43888,
    5.58857, 6.09975, 4.17716, -1.30673, -3.79071, -5.51483, -6.85253, -7.90988, -8.55363, -8.39138, -7.16708,
    -5.36529, -3.08763, 3.56563, 5.45143, 4.73435, 0.528917, -4.73548, -7.18201, -8.69462, -9.94461, -11.0134,
    -11.9341, -12.7402, -13.456, -14.0911, -14.6617, -15.2604, -15.6894, -16.2177, -16.6304, -17.0344, -17.4272,
    -17.7998, -18.156, -18.4872, -18.7617, -19.0421, -19.1362, -18.7012, -16.5476, -0.685918, 2.95035, 0.918337,
    -16.2503, -19.6054, -20.7233, -20.7233, -20.7233, -20.7233, -20.7233, -20.7233, -20.7233 },
};
static const int GIGAAM_AT[3] = { 0, 7, 23 };

static const float NEMO_FRAMES[3][80] = {
  /* frame 0 */
  { -8.66278, -8.20954, -7.68346, -7.21888, -6.55667, -6.11556, -5.58465, -5.04711, -4.2281, -2.67811, -1.78138,
    -1.65715, -2.11301, -3.17291, -4.5068, -5.24767, -6.04259, -6.60015, -7.17423, -7.8047, -8.30752, -8.55188,
    -8.08831, -7.4271, -6.84742, -6.0706, -5.54959, -4.97364, -4.20945, -2.93424, -1.51002, -0.420163, -0.722667,
    -1.67253, -3.25682, -3.86624, -4.32011, -4.68577, -4.98837, -5.24978, -5.48323, -5.69484, -5.8887, -6.03282,
    -6.20938, -6.35604, -6.51583, -6.62888, -6.77189, -6.90748, -7.02785, -7.13999, -7.28037, -7.38441, -7.51277,
    -7.60821, -7.73918, -7.85304, -7.95621, -8.08531, -8.19358, -8.31491, -8.42921, -8.5506, -8.67826, -8.79756,
    -8.94804, -8.96242, -8.67326, -9.40126, -9.48289, -9.61707, -9.76542, -9.91691, -10.0706, -10.2236, -10.3735,
    -10.5074, -10.6197, -10.7 },
  /* frame 7 */
  { -15.5527, -15.036, -15.3349, -15.9145, -13.5646, -12.5048, -12.7344, -11.0791, -7.83097, -3.39937, -0.845301,
    -0.382603, -1.49632, -4.67146, -8.96584, -11.7194, -11.8604, -13.0037, -15.0182, -15.1303, -14.4252, -14.6842,
    -15.5325, -15.0235, -13.4252, -12.6673, -13.4303, -11.0988, -8.77347, -7.75073, -1.67358, 0.777076, 0.171592,
    -2.56498, -8.19332, -10.4538, -13.0924, -13.3264, -15.5261, -15.2797, -16.2512, -16.2638, -16.5103, -16.5306,
    -16.602, -16.6024, -16.6248, -16.6251, -16.6302, -16.6328, -16.6331, -16.6342, -16.6348, -16.6349, -16.6351,
    -16.6353, -16.6353, -16.6354, -16.6354, -16.6354, -16.6353, -16.6352, -16.6348, -16.6335, -16.6277, -16.5711,
    -15.4243, -4.33294, -3.23603, -9.91514, -16.4916, -16.6242, -16.634, -16.6352, -16.6354, -16.6355, -16.6355,
    -16.6355, -16.6355, -16.6355 },
  /* frame 24 */
  { -10.3141, -10.3068, -10.1901, -10.0406, -9.91057, -9.49033, -9.27934, -9.09999, -7.15401, -3.35698, -0.843778,
    -0.396727, -1.48025, -4.56003, -7.99317, -8.8115, -8.97073, -9.42963, -9.51681, -9.49707, -9.50899, -9.61388,
    -9.49809, -9.47382, -9.4385, -8.95043, -8.98581, -8.77798, -7.62041, -7.31157, -1.63977, 0.772924, 0.168838,
    -2.53273, -7.4672, -9.05087, -9.78882, -10.4986, -10.9036, -11.4963, -11.8524, -12.3045, -12.7071, -13.0481,
    -13.4508, -13.8225, -14.1814, -14.4818, -14.7703, -14.9715, -15.0599, -15.0394, -14.9603, -14.8013, -14.6344,
    -14.4211, -14.2292, -14.0206, -13.79, -13.5738, -13.3201, -13.0523, -12.7398, -12.3707, -11.9202, -11.2879,
    -10.2366, -1.86994, -0.77382, -7.31041, -11.0615, -11.927, -12.5448, -13.0292, -13.4279, -13.7625, -14.0433,
    -14.2677, -14.4375, -14.5484 },
};
static const int NEMO_AT[3] = { 0, 7, 24 };

static const float NEMO_NORMALISED[2][80] = {
  /* frame 0 */
  { 3.58801, 3.71745, 3.71053, 3.64573, 4.07034, 4.14168, 4.09109, 4.45859, 4.68248, 4.78859, -4.79973, -4.7994,
    -4.79749, 4.78094, 4.64644, 4.16529, 4.06542, 3.9121, 3.50145, 3.38973, 3.15376, 3.1588, 3.30296, 3.41694, 3.7931,
    3.8921, 3.81679, 4.33035, 4.55096, 4.74238, 4.60077, -4.79968, -4.7997, 4.79258, 4.67881, 4.50694, 4.09998,
    4.17912, 3.88927, 4.00626, 3.9131, 3.96628, 3.97982, 4.01463, 4.04899, 4.08844, 4.12257, 4.15122, 4.17925,
    4.20105, 4.21552, 4.22334, 4.22994, 4.22769, 4.22514, 4.2141, 4.20489, 4.18997, 4.16866, 4.14682, 4.11492,
    4.07665, 4.02548, 3.95805, 3.86865, 3.74225, 3.14995, -2.64327, -2.90278, -0.148552, 3.60549, 3.81018, 3.94868,
    4.06081, 4.1539, 4.23245, 4.29876, 4.35205, 4.39253, 4.41897 },
  /* frame 12 */
  { -0.146575, -0.14678, -0.254851, -0.300338, -0.277616, -0.305296, -0.327553, -0.289489, -0.259276, -0.219447,
    0.199494, 0.203669, 0.191379, -0.22279, -0.258963, -0.319196, -0.280625, -0.215553, -0.22288, -0.267081,
    0.0174564, -0.039851, -0.301018, -0.189993, -0.213693, -0.291322, -0.336288, -0.289922, -0.278235, -0.242459,
    -0.274281, 0.201912, 0.200369, -0.216093, -0.263782, -0.291346, -0.333161, -0.325866, -0.342621, -0.339651,
    -0.337858, -0.338127, -0.331833, -0.330039, -0.324525, -0.320654, -0.315833, -0.311675, -0.307485, -0.304211,
    -0.302705, -0.302951, -0.304107, -0.306576, -0.309113, -0.312298, -0.315036, -0.317891, -0.320882, -0.32349,
    -0.326331, -0.32905, -0.331932, -0.335152, -0.340149, -0.357925, -0.217003, 0.316394, 0.317888, 0.224859,
    -0.36114, -0.338413, -0.329412, -0.32436, -0.319571, -0.314771, -0.310023, -0.305669, -0.301983, -0.299366 },
};
static const int NEMO_NORMALISED_AT[2] = { 0, 12 };

static const char PARAKEET_JSON[] =
  "{ \"head\": \"ctc\", \"features\": 80, \"n_fft\": 512, \"win_length\": 400, \"hop\": 160, \"center\": true,"
  "  \"window\": \"hann-symmetric\", \"mel\": \"slaney\", \"preemphasis\": 0.97, \"log\": \"add\","
  "  \"log_guard\": 5.960464477539063e-08, \"normalize\": \"per_feature\", \"subsampling\": 8 }";

static void
make_signal (float *x)
{
  for (int i = 0; i < SIGNAL; i++)
    x[i] = 0.3 * sin (2 * G_PI * 440 * i / 16000.0) + 0.2 * sin (2 * G_PI * 1234.5 * i / 16000.0 + 0.5) +
           0.05 * sin (2 * G_PI * 5000 * i / 16000.0) * i / 4000.0;
}

static JsonObject *
parse (JsonParser *parser, const char *json)
{
  g_assert_true (json_parser_load_from_data (parser, json, -1, NULL));
  return json_node_get_object (json_parser_get_root (parser));
}

static void
assert_close (const float *got, const float *want, guint n, double tolerance)
{
  for (guint i = 0; i < n; i++)
    if (fabs (got[i] - want[i]) > tolerance)
      g_error ("value %u: %g, not %g (tolerance %g)", i, got[i], want[i], tolerance);
}

static void
test_frontend_gigaam (void)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  const char *const configs[] = { "{}", "{ \"features\": 64, \"n_fft\": 320, \"hop\": 160, \"center\": false }" };
  float x[SIGNAL], out[NMEL_MAX];

  make_signal (x);
  for (guint c = 0; c < G_N_ELEMENTS (configs); c++)
    {
      Frontend fe;
      char *error = NULL;

      g_assert_true (frontend_load (&fe, parse (parser, configs[c]), "gigaam.json", &error));
      g_assert_null (error);
      g_assert_cmpint (fe.nmel, ==, 64);
      g_assert_cmpint (frontend_frames (&fe, SIGNAL), ==, 24);
      g_assert_cmpint (frontend_frames (&fe, 319), ==, 0);
      for (guint f = 0; f < 3; f++)
        {
          g_assert_cmpint (frontend_start (&fe, GIGAAM_AT[f]), ==, GIGAAM_AT[f] * 160);
          frontend_frame (&fe, x, SIGNAL, frontend_start (&fe, GIGAAM_AT[f]), out);
          assert_close (out, GIGAAM_FRAMES[f], 64, 1e-4);
        }
      /* HTK bands without normalisation: librosa.filters.mel (htk=True, norm=None) */
      g_assert_cmpfloat_with_epsilon (fe.fbank[1 * 64 + 0], 0.223763451, 1e-6);
      g_assert_cmpfloat_with_epsilon (fe.fbank[33 * 64 + 30], 0.765043497, 1e-6);
      g_assert_cmpfloat_with_epsilon (fe.fbank[153 * 64 + 63], 0.939788997, 1e-6);
      /* nothing to normalise */
      memcpy (out, GIGAAM_FRAMES[0], 64 * sizeof (float));
      frontend_normalise (&fe, out, 1);
      assert_close (out, GIGAAM_FRAMES[0], 64, 0);
      frontend_free (&fe);
    }
}

static void
test_frontend_nemo (void)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  Frontend fe;
  char *error = NULL;
  float x[SIGNAL], out[NMEL_MAX];
  g_autofree float *features = NULL;
  gint64 frames;

  make_signal (x);
  g_assert_true (frontend_load (&fe, parse (parser, PARAKEET_JSON), "gigaam.json", &error));
  g_assert_null (error);
  frames = frontend_frames (&fe, SIGNAL);
  g_assert_cmpint (frames, ==, 25);
  /* centred: frame t's 400 samples start 200 before 160 t */
  g_assert_cmpint (frontend_start (&fe, 0), ==, -200);
  for (guint f = 0; f < 3; f++)
    {
      frontend_frame (&fe, x, SIGNAL, frontend_start (&fe, NEMO_AT[f]), out);
      assert_close (out, NEMO_FRAMES[f], 80, 2e-3);
    }
  /* librosa.filters.mel (sr=16000, n_fft=512, n_mels=80, norm="slaney"): [bin][band] */
  g_assert_cmpfloat_with_epsilon (fe.fbank[1 * 80 + 0], 0.0225345604, 1e-8);
  g_assert_cmpfloat_with_epsilon (fe.fbank[2 * 80 + 0], 0.00863771047, 1e-8);
  g_assert_cmpfloat_with_epsilon (fe.fbank[13 * 80 + 10], 0.0244151317, 1e-8);
  g_assert_cmpfloat_with_epsilon (fe.fbank[55 * 80 + 40], 0.0144441761, 1e-8);
  g_assert_cmpfloat_with_epsilon (fe.fbank[246 * 80 + 79], 0.0032521484, 1e-8);
  g_assert_cmpfloat_with_epsilon (fe.fbank[247 * 80 + 79], 0.00315533695, 1e-8);
  /* a pass's features, [80][25], normalised as NeMo's per_feature */
  features = g_new (float, 80 * frames);
  for (gint64 t = 0; t < frames; t++)
    {
      frontend_frame (&fe, x, SIGNAL, frontend_start (&fe, t), out);
      for (guint m = 0; m < 80; m++)
        features[m * frames + t] = out[m];
    }
  frontend_normalise (&fe, features, frames);
  for (guint f = 0; f < 2; f++)
    {
      for (guint m = 0; m < 80; m++)
        out[m] = features[m * frames + NEMO_NORMALISED_AT[f]];
      assert_close (out, NEMO_NORMALISED[f], 80, 5e-3);
    }
  frontend_free (&fe);
}

static void
test_frontend_refused (void)
{
  const char *const configs[] = {
    "{ \"window\": \"hamming\" }", "{ \"mel\": \"kaldi\" }", "{ \"log\": \"log10\" }",
    "{ \"normalize\": \"all_features\" }", "{ \"features\": 0 }", "{ \"features\": 300 }", "{ \"n_fft\": 2048 }",
    "{ \"win_length\": 400 }", "{ \"hop\": 7 }", "{ \"preemphasis\": 1.5 }", "{ \"log\": \"add\", \"log_guard\": 0 }",
  };

  for (guint c = 0; c < G_N_ELEMENTS (configs); c++)
    {
      g_autoptr (JsonParser) parser = json_parser_new ();
      g_autofree char *error = NULL;
      Frontend fe;

      g_assert_false (frontend_load (&fe, parse (parser, configs[c]), "gigaam.json", &error));
      g_assert_nonnull (strstr (error, "features this frontend does not make"));
      frontend_free (&fe);
    }
}

/* load() refuses a gigaam.json before it looks for the graph */
static void
test_load_refused (void)
{
  const char *const configs[][2] = {
    { "{ \"head\": \"rnnt\" }", "no head" },
    { "{ \"hop\": 7 }", "features this frontend does not make" },
    { "{ \"outputs\": [\"a\", \"b\"] }", "\"outputs\" is not 1 names" },
    { "{ \"outputs\": [1] }", "\"outputs\" is not 1 names" },
    { "{ \"outputs\": \"logprobs\" }", "\"outputs\" is not 1 names" },
  };
  g_autofree char *dir = g_dir_make_tmp ("test-gigaam-XXXXXX", NULL);
  g_autofree char *path = g_build_filename (dir, "gigaam.json", NULL);

  for (guint c = 0; c < G_N_ELEMENTS (configs); c++)
    {
      DictateModel model = { (char *) "en", dir, DICTATE_GIGAAM, 0 };
      g_autofree char *error = NULL;

      g_assert_true (g_file_set_contents (path, configs[c][0], -1, NULL));
      g_assert_null (dictate_gigaam.load (&model, &error));
      g_assert_nonnull (error);
      if (!strstr (error, configs[c][1]))
        g_error ("%s: \"%s\", not \"%s\"", configs[c][0], error, configs[c][1]);
    }
  g_unlink (path);
  g_rmdir (dir);
}

/* the head's text for the greedy path `best` over `v` tokens */
static char *
decode (Head *head, const int *best, guint n, guint v)
{
  g_autofree float *lp = g_new (float, n * v);
  OrtMemoryInfo *memory = NULL;
  OrtValue *value = NULL;
  int64_t shape[3] = { 1, n, v };
  char *text;

  for (guint t = 0; t < n; t++)
    for (guint k = 0; k < v; k++)
      lp[t * v + k] = k == (guint) best[t] ? -0.1f : -5.0f;
  g_assert_true (ok (ort->CreateCpuMemoryInfo (OrtArenaAllocator, OrtMemTypeDefault, &memory), NULL));
  g_assert_true (ok (ort->CreateTensorWithDataAsOrtValue (memory, lp, n * v * sizeof (float), shape, 3,
                                                          ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &value), NULL));
  text = ctc_decode (head, &value);
  ort->ReleaseValue (value);
  ort->ReleaseMemoryInfo (memory);
  return text;
}

static Head *
head_for (const char *tokens, const char *json, char **error)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  g_autofree char *dir = g_dir_make_tmp ("test-gigaam-XXXXXX", NULL);
  g_autofree char *path = g_build_filename (dir, "tokens.txt", NULL);
  Head *head;

  g_assert_true (g_file_set_contents (path, tokens, -1, NULL));
  head = ctc_load (dir, parse (parser, json), error);
  g_unlink (path);
  g_rmdir (dir);
  return head;
}

static void
test_ctc (void)
{
  /* sherpa-onnx's tokens.txt, SentencePiece's pieces: <unk> is no text, ▁ a space, the blank the last */
  static const int PIECES[] = { 1, 1, 5, 2, 0, 5, 3, 4, 4, 5, 3, 3 };
  /* one character a line (GigaAM's), a line with a space a token, the blank last */
  static const int CHARACTERS[] = { 0, 0, 5, 1, 2, 2, 3, 5, 4, 2 };
  g_autofree char *error = NULL;
  g_autofree char *text = NULL;
  Head *head;

  g_assert_true (ort_init (&error));
  head = head_for ("<unk> 0\n\xe2\x96\x81He 1\nllo 2\n\xe2\x96\x81wor 3\nld. 4\n<blk> 5\n",
                   "{ \"token_ids\": true, \"pieces\": \"sentencepiece\" }", &error);
  g_assert_null (error);
  g_assert_nonnull (head);
  g_assert_cmpint (head->blank, ==, 5);
  text = decode (head, PIECES, G_N_ELEMENTS (PIECES), 6);
  g_assert_cmpstr (text, ==, "Hello world. wor");
  ctc_free (head);
  g_clear_pointer (&text, g_free);

  /* the ids in any order */
  head = head_for ("ld. 4\n<blk> 5\n<unk> 0\n\xe2\x96\x81wor 3\nllo 2\n\xe2\x96\x81He 1\n",
                   "{ \"token_ids\": true, \"pieces\": \"sentencepiece\" }", &error);
  g_assert_nonnull (head);
  text = decode (head, PIECES, G_N_ELEMENTS (PIECES), 6);
  g_assert_cmpstr (text, ==, "Hello world. wor");
  ctc_free (head);
  g_clear_pointer (&text, g_free);

  /* without "pieces", the pieces as they are */
  head = head_for ("<unk> 0\n\xe2\x96\x81He 1\nllo 2\n\xe2\x96\x81wor 3\nld. 4\n<blk> 5\n", "{ \"token_ids\": true }",
                   &error);
  text = decode (head, PIECES, G_N_ELEMENTS (PIECES), 6);
  g_assert_cmpstr (text, ==, "\xe2\x96\x81Hello<unk>\xe2\x96\x81world.\xe2\x96\x81wor");
  ctc_free (head);
  g_clear_pointer (&text, g_free);

  /* GigaAM's */
  head = head_for ("h\ni\n \ny\no\n<blk>\n", "{}", &error);
  g_assert_cmpint (head->tokens->len, ==, 6);
  text = decode (head, CHARACTERS, G_N_ELEMENTS (CHARACTERS), 6);
  g_assert_cmpstr (text, ==, "hi yo");
  ctc_free (head);
  g_clear_pointer (&text, g_free);

  /* bad sherpa-onnx tokens */
  {
    const char *const bad[][2] = {
      { "a 0\nb 0\n<blk> 1\n", "line 2" },
      { "a 0\n<blk> 2\n", "no token 1" },
      { "a\n<blk> 1\n", "line 1" },
      { "a 0\n<blk> x\n", "line 2" },
      { "a 0\n<blk> 99999999\n", "line 2" },
    };

    for (guint i = 0; i < G_N_ELEMENTS (bad); i++)
      {
        g_clear_pointer (&error, g_free);
        g_assert_null (head_for (bad[i][0], "{ \"token_ids\": true }", &error));
        if (!strstr (error, bad[i][1]))
          g_error ("%s: \"%s\"", bad[i][0], error);
      }
    g_clear_pointer (&error, g_free);
    g_assert_null (head_for ("a 0\n<blk> 1\n", "{ \"pieces\": \"bpe\" }", &error));
    g_assert_nonnull (strstr (error, "no pieces"));
  }
}

/* a whole utterance, if a model and a recording are named */
static void
test_utterance (void)
{
  const char *dir = g_getenv ("GIGAAM_TEST_MODEL"), *wav = g_getenv ("GIGAAM_TEST_WAV");
  const char *want = g_getenv ("GIGAAM_TEST_TEXT");
  DictateModel model = { (char *) "en", (char *) dir, DICTATE_GIGAAM, 0 };
  g_autoptr (GPtrArray) finished = g_ptr_array_new_with_free_func (g_free);
  g_autofree char *data = NULL, *error = NULL, *text = NULL;
  g_autofree float *samples = NULL;
  DictateRecogniser *recogniser;
  DictateStream *stream;
  gsize size, n;

  if (!dir || !wav || !want)
    {
      g_test_skip ("GIGAAM_TEST_MODEL, GIGAAM_TEST_WAV and GIGAAM_TEST_TEXT not set");
      return;
    }
  g_assert_true (g_file_get_contents (wav, &data, &size, NULL));
  g_assert_cmpuint (size, >, 44);
  /* a plain 44-byte header, then 16-bit samples, and 700 ms of quiet */
  n = (size - 44) / 2;
  samples = g_new0 (float, n + 11200);
  for (gsize i = 0; i < n; i++)
    samples[i] = (gint16) GINT16_FROM_LE (((const gint16 *) (data + 44))[i]) / 32768.0f;
  recogniser = dictate_gigaam.load (&model, &error);
  g_assert_null (error);
  stream = dictate_gigaam.begin (recogniser, &error);
  for (gsize at = 0; at < n + 11200; at += 1024)
    {
      g_autofree char *partial = NULL;

      dictate_gigaam.hear (stream, samples + at, MIN (1024, n + 11200 - at), finished, &partial);
    }
  dictate_gigaam.end (stream, finished);
  g_ptr_array_add (finished, NULL);
  text = g_strjoinv (" ", (char **) finished->pdata);
  dictate_gigaam.unload (recogniser);
  g_assert_cmpstr (text, ==, want);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/gigaam/frontend/gigaam", test_frontend_gigaam);
  g_test_add_func ("/gigaam/frontend/nemo", test_frontend_nemo);
  g_test_add_func ("/gigaam/frontend/refused", test_frontend_refused);
  g_test_add_func ("/gigaam/load/refused", test_load_refused);
  g_test_add_func ("/gigaam/ctc", test_ctc);
  g_test_add_func ("/gigaam/utterance", test_utterance);
  return g_test_run ();
}
