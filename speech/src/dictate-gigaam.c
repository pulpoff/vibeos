/* GigaAM's models as a DictateRecogniser (dictate-recogniser.h): Conformer encoders of Salute's GigaAM family and
 * the models fine-tuned from them (asfberlin's fast-hebrew-asr and fast-ukrainian-asr), run by ONNX Runtime, which
 * the library links already for the voice activity detector (dictate-vad.c). Nothing is loaded at run time, so the
 * language packages carry only a model: a directory with gigaam.json, the encoder's graph and the head's files.
 *
 * One loader, a head of each kind behind it (HeadClass). The encoder graph's two inputs, whatever the export calls
 * them, are log-mel features ([1][64][T], the frontend below: GigaAM's FeatureExtractor, n_fft 320, hop 160, no
 * centring, 64 HTK bands) and their count; what it gives the head depends on the head:
 *   ctc    the log-probabilities of each 40 ms frame ([1][T/4][V], the CTC head inside the graph), read greedily
 *          against tokens.txt (fast-hebrew-asr, fast-ukrainian-asr: one character a token, the blank last)
 *   rnnt   the encoder's frames through the joint's encoder projection, for a greedy RNN-T decoder over the
 *          prediction network's and the joint's graphs (GigaAM-v4: not written yet; its HeadClass goes into HEADS)
 *
 * The encoders see the whole utterance (full attention, trained on up to 20 s), so nothing is decoded as it is said:
 * the stream keeps the speech it is given, a segment at a time, and runs the encoder over all of it when there is
 * text to give. When the speaker pauses (the stream's own voice activity detector, Silero's as the engine's, or the
 * loudness without it) for SPECULATE_MS, it runs at once, so that when the engine ends the turn (TURN_END_MS = 700
 * after the speech) the text is mostly there already; a pause of FINISH_MS finishes the segment as a sentence, as
 * Vosk finishes one (Dictate's continuous mode, where turns do not end). A segment longer than SEGMENT_MAX_MS is cut
 * at its quietest moment near the end. Partial text costs a whole pass over the segment each time: one is made only
 * when at least PARTIAL_MIN_MS of new speech came, and PARTIAL_DUTY times as long as the last pass took, so
 * partials take at most about a third of the time the speech does.
 *
 * gigaam.json: { "head": "ctc", "model": "model.int8.onnx", "tokens": "tokens.txt", "features": 64,
 *                "n_fft": 320, "hop": 160, "center": false, "subsampling": 4, "max_seconds": 20 } */
#include "dictate-recogniser.h"
#include "dictate-vad.h"

#include <json-glib/json-glib.h>
#include <math.h>
#include <onnxruntime/onnxruntime_c_api.h>
#include <stdlib.h>
#include <string.h>

#define NFFT            320
#define HOP             160
#define NMEL            64
#define NBIN            (NFFT / 2 + 1)

#define THREADS         4       /* the encoder's threads: the S10e's four big cores (2 A75, 2 Mongoose M4) */
#define SPECULATE_MS    300     /* quiet this long after speech: the segment is decoded, in case the turn ends */
#define FINISH_MS       800     /* quiet this long: the segment is a finished sentence */
#define PREROLL_MS      300     /* the quiet kept before speech starts (its first sound) */
#define SEGMENT_MAX_MS  18000   /* a segment this long is cut (the models are trained on up to 20 s) */
#define CUT_WINDOW_MS   4000    /* ... at its quietest frame in this much of its end */
#define PARTIAL_MIN_MS  1000    /* new speech before a partial pass */
#define PARTIAL_DUTY    3       /* ... and at least this many times as long as the last pass took */
#define VAD_SPEECH      0.5     /* the engine's TURN_START and TURN_GOING */
#define VAD_GOING       0.35

#define MS(n)           ((guint) ((n) * (gint64) DICTATE_RATE / 1000))
/* where a segment may be cut: whole frames of the detector's and of the features (160 ms) */
#define GRAIN           (DICTATE_VAD_FRAME * HOP / 32)

/* ---------------- ONNX Runtime ---------------- */

static const OrtApi *ort;
static OrtEnv *ort_env;
G_LOCK_DEFINE_STATIC (ort);

static gboolean
ok (OrtStatus *status, char **error)
{
  if (!status)
    return TRUE;
  if (error && !*error)
    *error = g_strdup_printf ("onnxruntime: %s", ort->GetErrorMessage (status));
  ort->ReleaseStatus (status);
  return FALSE;
}

static gboolean
ort_init (char **error)
{
  G_LOCK (ort);
  if (!ort_env)
    {
      const OrtApiBase *base = OrtGetApiBase ();

      ort = base ? base->GetApi (ORT_API_VERSION) : NULL;
      if (!ort)
        {
          *error = g_strdup ("onnxruntime is too old");
          G_UNLOCK (ort);
          return FALSE;
        }
      if (!ok (ort->CreateEnv (ORT_LOGGING_LEVEL_WARNING, "dictate-gigaam", &ort_env), error))
        {
          G_UNLOCK (ort);
          return FALSE;
        }
    }
  G_UNLOCK (ort);
  return TRUE;
}

/* ---------------- the frontend: GigaAM's FeatureExtractor ----------------
 * torchaudio's MelSpectrogram as GigaAM configures it: frames of NFFT samples every HOP, not centred, a periodic
 * Hann window, the power spectrum, 64 HTK mel bands over 0..8 kHz without normalisation; then the log of the clamp
 * to 1e-9..1e9. A plain DFT (0.1 M multiply-adds a frame, 10 M a second of speech, nothing next to the encoder), its
 * tables built once. */

static struct {
  gsize ready;
  float dft_cos[NBIN][NFFT], dft_sin[NBIN][NFFT];      /* the window folded in */
  float fbank[NBIN][NMEL];
} mel;

static double hz_mel (double f) { return 2595.0 * log10 (1.0 + f / 700.0); }
static double mel_hz (double m) { return 700.0 * (pow (10.0, m / 2595.0) - 1.0); }

static void
mel_init (void)
{
  double fpts[NMEL + 2], mmax = hz_mel (DICTATE_RATE / 2.0);

  if (!g_once_init_enter (&mel.ready))
    return;
  for (int k = 0; k < NBIN; k++)
    for (int n = 0; n < NFFT; n++)
      {
        double w = 0.5 - 0.5 * cos (2 * G_PI * n / NFFT), a = 2 * G_PI * (double) ((k * n) % NFFT) / NFFT;

        mel.dft_cos[k][n] = cos (a) * w;
        mel.dft_sin[k][n] = sin (a) * w;
      }
  for (int i = 0; i < NMEL + 2; i++)
    fpts[i] = mel_hz (mmax * i / (NMEL + 1));
  for (int k = 0; k < NBIN; k++)
    {
      double f = k * (DICTATE_RATE / 2.0) / (NBIN - 1);

      for (int m = 0; m < NMEL; m++)
        {
          double down = (f - fpts[m]) / (fpts[m + 1] - fpts[m]), up = (fpts[m + 2] - f) / (fpts[m + 2] - fpts[m + 1]);

          mel.fbank[k][m] = MAX (0, MIN (down, up));
        }
    }
  g_once_init_leave (&mel.ready, 1);
}

/* NFFT samples to NMEL log-mel values */
static void
mel_frame (const float *x, float *out)
{
  float power[NBIN], bands[NMEL] = { 0 };

  for (int k = 0; k < NBIN; k++)
    {
      float re = 0, im = 0;

      for (int n = 0; n < NFFT; n++)
        {
          re += mel.dft_cos[k][n] * x[n];
          im += mel.dft_sin[k][n] * x[n];
        }
      power[k] = re * re + im * im;
    }
  for (int k = 0; k < NBIN; k++)
    if (power[k] != 0)
      for (int m = 0; m < NMEL; m++)
        bands[m] += power[k] * mel.fbank[k][m];
  for (int m = 0; m < NMEL; m++)
    out[m] = logf (CLAMP (bands[m], 1e-9f, 1e9f));
}

/* ---------------- the heads ---------------- */

typedef struct _Head Head;

typedef struct {
  const char *name;     /* gigaam.json's "head" */
  /* the encoder graph's output names, in the order decode takes them */
  const char *const *outputs;
  Head *  (*load)       (const char *dir, JsonObject *config, char **error);
  void    (*free)       (Head *head);
  /* the graph's outputs for one segment to its text: a new string, "" for none */
  char *  (*decode)     (Head *head, OrtValue *const *outputs);
} HeadClass;

/* CTC: the greedy path through the log-probabilities, repeats merged, blanks dropped */
struct _Head {
  GPtrArray *tokens;    /* the symbols, the blank's among them */
  guint blank;
};

static Head *
ctc_load (const char *dir, JsonObject *config, char **error)
{
  g_autofree char *path = g_build_filename (dir, json_object_get_string_member_with_default (config, "tokens",
                                                                                            "tokens.txt"), NULL);
  g_autofree char *text = NULL;
  g_auto (GStrv) lines = NULL;
  Head *head;

  if (!g_file_get_contents (path, &text, NULL, NULL))
    {
      *error = g_strdup_printf ("%s: not read", path);
      return NULL;
    }
  head = g_new0 (Head, 1);
  head->tokens = g_ptr_array_new_with_free_func (g_free);
  lines = g_strsplit (text, "\n", -1);
  for (guint i = 0; lines[i]; i++)
    if (lines[i][0] || lines[i + 1])     /* the last line's end is not a token; a line with one space is */
      g_ptr_array_add (head->tokens, g_strdup (lines[i]));
  /* the blank is the last token, "<blk>" (export_ctc.py), unless gigaam.json says otherwise */
  head->blank = json_object_get_int_member_with_default (config, "blank", head->tokens->len - 1);
  if (head->blank >= head->tokens->len)
    {
      *error = g_strdup_printf ("%s: no blank", path);
      g_ptr_array_unref (head->tokens);
      g_free (head);
      return NULL;
    }
  return head;
}

static void
ctc_free (Head *head)
{
  g_ptr_array_unref (head->tokens);
  g_free (head);
}

static char *
ctc_decode (Head *head, OrtValue *const *outputs)
{
  OrtTensorTypeAndShapeInfo *info = NULL;
  int64_t shape[3] = { 0 };
  size_t dims = 0;
  float *p = NULL;
  GString *text = g_string_new (NULL);
  guint previous = head->blank;

  if (!ok (ort->GetTensorTypeAndShape (outputs[0], &info), NULL))
    return g_string_free (text, FALSE);
  if (ok (ort->GetDimensionsCount (info, &dims), NULL) && dims == 3 &&
      ok (ort->GetDimensions (info, shape, 3), NULL) && shape[2] == (int64_t) head->tokens->len &&
      ok (ort->GetTensorMutableData (outputs[0], (void **) &p), NULL))
    for (int64_t t = 0; t < shape[1]; t++, p += shape[2])
      {
        guint best = 0;

        for (int64_t v = 1; v < shape[2]; v++)
          if (p[v] > p[best])
            best = v;
        if (best != previous && best != head->blank)
          g_string_append (text, head->tokens->pdata[best]);
        previous = best;
      }
  ort->ReleaseTensorTypeAndShapeInfo (info);
  /* the model's spaces, one between words */
  {
    g_auto (GStrv) words = g_strsplit_set (text->str, " ", -1);
    g_autoptr (GPtrArray) kept = g_ptr_array_new ();

    for (guint i = 0; words[i]; i++)
      if (*words[i])
        g_ptr_array_add (kept, words[i]);
    g_ptr_array_add (kept, NULL);
    g_string_free (text, TRUE);
    return g_strjoinv (" ", (char **) kept->pdata);
  }
}

static const char *const CTC_OUTPUTS[] = { "log_probs", NULL };

static const HeadClass HEADS[] = {
  { "ctc", CTC_OUTPUTS, ctc_load, ctc_free, ctc_decode },
  /* { "rnnt", ... }: the GigaAM-v4 RNN-T greedy decoder (gabench.c's Head), the same loader in front of it */
};

/* ---------------- the model ---------------- */

struct _DictateRecogniser {
  OrtSession *session;
  OrtMemoryInfo *memory;
  char *inputs[2];      /* the graph's: the features and their count (GigaAM's exports name them differently:
                         * "features", "feature_lengths" for the CTC models; "audio_signal", "length" for v4) */
  const HeadClass *head_class;
  Head *head;
  guint outputs;        /* how many of head_class->outputs there are */
  int threads;
};

static gboolean
installed (void)
{
  /* ONNX Runtime is the library's own */
  return TRUE;
}

static void unload (DictateRecogniser *self);

/* gigaam.json's integer `name` is `want`, or it is not there */
static gboolean
config_is (JsonObject *config, const char *name, gint64 want)
{
  return !json_object_has_member (config, name) || json_object_get_int_member (config, name) == want;
}

static DictateRecogniser *
load (const DictateModel *model, char **error)
{
  g_autofree char *path = g_build_filename (model->dir, "gigaam.json", NULL);
  g_autoptr (JsonParser) parser = json_parser_new ();
  g_autoptr (GError) json_error = NULL;
  g_autofree char *graph = NULL;
  g_autofree char *threads = NULL;
  OrtSessionOptions *options = NULL;
  DictateRecogniser *self;
  JsonObject *config;
  const char *head;
  gboolean loaded;

  if (!ort_init (error))
    return NULL;
  mel_init ();
  if (!json_parser_load_from_file (parser, path, &json_error) ||
      !JSON_NODE_HOLDS_OBJECT (json_parser_get_root (parser)))
    {
      *error = g_strdup_printf ("%s: %s", path, json_error ? json_error->message : "not an object");
      return NULL;
    }
  config = json_node_get_object (json_parser_get_root (parser));
  /* the frontend is this one, or the model is not for it */
  if (!config_is (config, "features", NMEL) || !config_is (config, "n_fft", NFFT) || !config_is (config, "hop", HOP) ||
      json_object_get_boolean_member_with_default (config, "center", FALSE))
    {
      *error = g_strdup_printf ("%s: features other than GigaAM's", path);
      return NULL;
    }
  head = json_object_get_string_member_with_default (config, "head", "ctc");
  self = g_new0 (DictateRecogniser, 1);
  for (guint i = 0; i < G_N_ELEMENTS (HEADS); i++)
    if (g_str_equal (HEADS[i].name, head))
      self->head_class = &HEADS[i];
  if (!self->head_class)
    {
      *error = g_strdup_printf ("%s: no head \"%s\"", path, head);
      g_free (self);
      return NULL;
    }
  while (self->head_class->outputs[self->outputs])
    self->outputs++;
  self->threads = THREADS;
#ifdef GIGAAM_BENCH
  /* the benchmark's choices (ctcbench.c) */
  if (g_getenv ("GIGAAM_THREADS"))
    self->threads = atoi (g_getenv ("GIGAAM_THREADS"));
#endif
  threads = g_strdup_printf ("%d", self->threads);
  graph = g_build_filename (model->dir, json_object_get_string_member_with_default (config, "model", "model.onnx"),
                            NULL);
  /* the encoder's threads spin while it runs (the default): a pass is a burst, and they stop when it is done */
  loaded = ok (ort->CreateSessionOptions (&options), error) &&
           ok (ort->SetIntraOpNumThreads (options, self->threads), error) &&
           ok (ort->SetInterOpNumThreads (options, 1), error) &&
           ok (ort->SetSessionGraphOptimizationLevel (options, ORT_ENABLE_ALL), error) &&
#ifdef GIGAAM_BENCH
           ok (ort->AddSessionConfigEntry (options, "session.intra_op.allow_spinning",
                                           g_getenv ("GIGAAM_NOSPIN") ? "0" : "1"), error) &&
#endif
           ok (ort->CreateSession (ort_env, graph, options, &self->session), error) &&
           ok (ort->CreateCpuMemoryInfo (OrtArenaAllocator, OrtMemTypeDefault, &self->memory), error);
  if (options)
    ort->ReleaseSessionOptions (options);
  if (loaded)
    {
      OrtAllocator *allocator = NULL;
      size_t count = 0;

      loaded = ok (ort->GetAllocatorWithDefaultOptions (&allocator), error) &&
               ok (ort->SessionGetInputCount (self->session, &count), error);
      if (loaded && count != 2)
        {
          *error = g_strdup_printf ("%s: %zu inputs, not the features and their count", graph, count);
          loaded = FALSE;
        }
      for (guint i = 0; loaded && i < 2; i++)
        {
          char *name = NULL;

          loaded = ok (ort->SessionGetInputName (self->session, i, allocator, &name), error);
          if (loaded)
            {
              self->inputs[i] = g_strdup (name);
              ort->ReleaseStatus (ort->AllocatorFree (allocator, name));
            }
        }
    }
  if (loaded)
    self->head = self->head_class->load (model->dir, config, error);
  if (!loaded || !self->head)
    {
      unload (self);
      return NULL;
    }
  return self;
}

static void
unload (DictateRecogniser *self)
{
  if (self->head)
    self->head_class->free (self->head);
  if (self->session)
    ort->ReleaseSession (self->session);
  if (self->memory)
    ort->ReleaseMemoryInfo (self->memory);
  g_free (self->inputs[0]);
  g_free (self->inputs[1]);
  g_free (self);
}

/* ---------------- a stream ---------------- */

struct _DictateStream {
  DictateRecogniser *model;
  GArray *audio;        /* the segment's samples */
  GArray *mel;          /* its features: NMEL a frame, frame i from sample HOP * i */
  GArray *speechiness;  /* the detector's for each DICTATE_VAD_FRAME of it */
  DictateVad *vad;      /* NULL: the loudness instead */
  float level;          /* without the detector: the loudest frame of speech so far, dB */
  gboolean speaking;    /* in speech, by the detector */
  guint speech_end;     /* the segment's samples up to the end of its last speech; 0 for none yet */
  guint partial_at;     /* the segment's samples at the last partial pass */
  gint64 pass_us;       /* the last pass's time */
  char *partial;        /* its text */
  char *ahead;          /* the speculative pass's text, for the speech up to ahead_end; NULL for none */
  guint ahead_end;
};

static DictateStream *
begin (DictateRecogniser *model, char **error)
{
  DictateStream *self = g_new0 (DictateStream, 1);
  g_autofree char *vad = dictate_vad_find ();

  self->model = model;
  self->audio = g_array_new (FALSE, FALSE, sizeof (float));
  self->mel = g_array_new (FALSE, FALSE, sizeof (float));
  self->speechiness = g_array_new (FALSE, FALSE, sizeof (float));
  self->partial = g_strdup ("");
  self->level = -90;
  if (vad)
    {
      g_autoptr (GError) vad_error = NULL;

      self->vad = dictate_vad_load (vad, &vad_error);
      if (!self->vad)
        g_message ("GigaAM: pauses by loudness: %s", vad_error->message);
    }
  return self;
}

/* the text of the segment's first `n` samples (a new string) */
static char *
pass (DictateStream *self, guint n)
{
  DictateRecogniser *model = self->model;
  int64_t frames = n < NFFT ? 0 : (n - NFFT) / HOP + 1, shape[3] = { 1, NMEL, frames }, one = 1;
  OrtValue *in[2] = { NULL }, *out[4] = { NULL };
  g_autofree float *features = NULL;
  g_autofree char *error = NULL;
  gint64 start = g_get_monotonic_time ();
  char *text = NULL;

  /* a few frames are no speech the encoder can take (its subsampling) */
  if (frames < 8)
    return g_strdup ("");
  /* [1][NMEL][frames], channel first */
  features = g_new (float, NMEL * frames);
  for (int64_t t = 0; t < frames; t++)
    for (int m = 0; m < NMEL; m++)
      features[m * frames + t] = g_array_index (self->mel, float, t * NMEL + m);
  if (ok (ort->CreateTensorWithDataAsOrtValue (model->memory, features, NMEL * frames * sizeof (float), shape, 3,
                                               ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &in[0]), &error) &&
      ok (ort->CreateTensorWithDataAsOrtValue (model->memory, &frames, sizeof frames, &one, 1,
                                               ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64, &in[1]), &error) &&
      ok (ort->Run (model->session, NULL, (const char *const *) model->inputs, (const OrtValue *const *) in, 2,
                    model->head_class->outputs,
                    model->outputs, out), &error))
    text = model->head_class->decode (model->head, out);
  if (error)
    g_warning ("GigaAM: %s", error);
  for (guint i = 0; i < G_N_ELEMENTS (in); i++)
    if (in[i])
      ort->ReleaseValue (in[i]);
  for (guint i = 0; i < G_N_ELEMENTS (out); i++)
    if (out[i])
      ort->ReleaseValue (out[i]);
  self->pass_us = g_get_monotonic_time () - start;
#ifdef GIGAAM_BENCH
  if (g_getenv ("GIGAAM_DEBUG"))
    g_printerr ("pass %.2f s of %.2f s (speech to %.2f s): %.0f ms: %s\n", (double) n / DICTATE_RATE,
                (double) self->audio->len / DICTATE_RATE, (double) self->speech_end / DICTATE_RATE,
                self->pass_us / 1e3, text ? text : "");
#endif
  return text ? text : g_strdup ("");
}

static void
add (GPtrArray *finished, char *sentence)
{
  if (sentence && *sentence)
    g_ptr_array_add (finished, sentence);
  else
    g_free (sentence);
}

/* the segment's first `n` samples are gone (n a multiple of GRAIN): the rest is the start of the next */
static void
drop (DictateStream *self, guint n)
{
  n = MIN (n, self->audio->len) / GRAIN * GRAIN;
  g_array_remove_range (self->audio, 0, n);
  g_array_remove_range (self->speechiness, 0, MIN (n / DICTATE_VAD_FRAME, self->speechiness->len));
  g_array_remove_range (self->mel, 0, MIN (n / HOP * NMEL, self->mel->len));
  self->speech_end = self->speech_end > n ? self->speech_end - n : 0;
  self->partial_at = 0;
  g_clear_pointer (&self->ahead, g_free);
  g_free (self->partial);
  self->partial = g_strdup ("");
}

/* FINISH_MS; the benchmark tries others */
static guint
finish_ms (void)
{
#ifdef GIGAAM_BENCH
  if (g_getenv ("GIGAAM_FINISH_MS"))
    return atoi (g_getenv ("GIGAAM_FINISH_MS"));
#endif
  return FINISH_MS;
}

/* PREROLL_MS; the benchmark tries others */
static guint
preroll_ms (void)
{
#ifdef GIGAAM_BENCH
  if (g_getenv ("GIGAAM_PREROLL_MS"))
    return atoi (g_getenv ("GIGAAM_PREROLL_MS"));
#endif
  return PREROLL_MS;
}

/* how likely the DICTATE_VAD_FRAME samples at `frame` are speech */
static float
speechiness (DictateStream *self, const float *frame)
{
  float p = -1, sum = 0, db;

  if (self->vad)
    p = dictate_vad_frame (self->vad, frame);
  if (p >= 0)
    return p;
  for (guint i = 0; i < DICTATE_VAD_FRAME; i++)
    sum += frame[i] * frame[i];
  db = 10 * log10f (sum / DICTATE_VAD_FRAME + 1e-12f);
  /* speech is within 25 dB of the loudest speech heard, and over -50 dB */
  if (db > self->level)
    self->level = db;
  return db > -50 && db > self->level - 25 ? 1 : 0;
}

/* a segment too long: cut at the quietest frame of its last CUT_WINDOW_MS, the part before it a finished sentence */
static void
cut (DictateStream *self, GPtrArray *finished)
{
  guint frames = self->speechiness->len, from = frames - MIN (frames, MS (CUT_WINDOW_MS) / DICTATE_VAD_FRAME);
  guint quietest = frames - 1, at;

  for (guint i = from; i < frames; i++)
    if (g_array_index (self->speechiness, float, i) < g_array_index (self->speechiness, float, quietest))
      quietest = i;
  at = quietest * DICTATE_VAD_FRAME / GRAIN * GRAIN;
  add (finished, pass (self, at));
  drop (self, at);
}

static void
hear (DictateStream *self, const float *samples, guint n, GPtrArray *finished, char **partial)
{
  guint quiet;

  g_array_append_vals (self->audio, samples, n);
  /* the features of the frames now complete */
  while ((self->mel->len / NMEL) * HOP + NFFT <= self->audio->len)
    {
      guint t = self->mel->len / NMEL;

      g_array_set_size (self->mel, (t + 1) * NMEL);
      mel_frame ((const float *) self->audio->data + t * HOP, &g_array_index (self->mel, float, t * NMEL));
    }
  /* each new frame of the detector's: speech, or a pause */
  while ((self->speechiness->len + 1) * DICTATE_VAD_FRAME <= self->audio->len)
    {
      guint at = self->speechiness->len * DICTATE_VAD_FRAME;
      float p = speechiness (self, (const float *) self->audio->data + at);

      g_array_append_val (self->speechiness, p);
      self->speaking = p >= (self->speaking ? VAD_GOING : VAD_SPEECH);
      if (self->speaking)
        self->speech_end = at + DICTATE_VAD_FRAME;
    }

  if (self->speech_end == 0)
    {
      /* no speech yet: only the last PREROLL_MS of quiet (or a little more) are kept */
      if (self->audio->len >= MS (preroll_ms ()) + GRAIN)
        drop (self, self->audio->len - MS (preroll_ms ()));
    }
  else if ((quiet = self->audio->len - self->speech_end) >= MS (finish_ms ()))
    {
      /* a pause: the segment is a sentence, and what comes next another one */
      if (self->ahead && self->ahead_end == self->speech_end)
        add (finished, g_steal_pointer (&self->ahead));
      else
        add (finished, pass (self, self->audio->len));
      drop (self, self->audio->len - MS (preroll_ms ()));
      self->speech_end = 0;
    }
  else if (quiet >= MS (SPECULATE_MS) && !(self->ahead && self->ahead_end == self->speech_end))
    {
      /* perhaps the end of the turn: its text made now, while the engine waits to be sure */
      g_free (self->ahead);
      self->ahead = pass (self, self->audio->len);
      self->ahead_end = self->speech_end;
      g_free (self->partial);
      self->partial = g_strdup (self->ahead);
    }
  else if (self->audio->len >= MS (SEGMENT_MAX_MS))
    cut (self, finished);
  else if (quiet < MS (SPECULATE_MS) &&
           self->audio->len - self->partial_at >= MAX (MS (PARTIAL_MIN_MS),
                                                        PARTIAL_DUTY * self->pass_us * DICTATE_RATE / G_USEC_PER_SEC)
#ifdef GIGAAM_BENCH
           && !g_getenv ("GIGAAM_NOPARTIALS")
#endif
          )
    {
      g_free (self->partial);
      self->partial = pass (self, self->audio->len);
      self->partial_at = self->audio->len;
    }
  *partial = g_strdup (self->partial);
}

static void
end (DictateStream *self, GPtrArray *finished)
{
  if (self->speech_end > 0)
    {
      if (self->ahead && self->ahead_end == self->speech_end)
        add (finished, g_steal_pointer (&self->ahead));
      else
        add (finished, pass (self, self->audio->len));
    }
  dictate_vad_free (self->vad);
  g_array_unref (self->audio);
  g_array_unref (self->mel);
  g_array_unref (self->speechiness);
  g_free (self->partial);
  g_free (self->ahead);
  g_free (self);
}

const DictateRecogniserClass dictate_gigaam = {
  .name = "GigaAM",
  .package = "libvibeos-speech-1-0",
  .installed = installed,
  .load = load,
  .unload = unload,
  .begin = begin,
  .hear = hear,
  .end = end,
};
