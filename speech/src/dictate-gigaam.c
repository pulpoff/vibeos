/* GigaAM's models as a DictateRecogniser (dictate-recogniser.h): Conformer encoders of Salute's GigaAM family and
 * the models fine-tuned from them (asfberlin's fast-hebrew-asr and fast-ukrainian-asr), run by ONNX Runtime, which
 * the library links already for the voice activity detector (dictate-vad.c). Nothing is loaded at run time, so the
 * language packages carry only a model: a directory with gigaam.json, the encoder's graph and the head's files.
 * NeMo's CTC models (FastConformer, as Parakeet's CTC branch) run the same way, gigaam.json naming their frontend.
 *
 * One loader, a head of each kind behind it (HeadClass). The encoder graph's two inputs, whatever the export calls
 * them, are log-mel features ([1][F][T], the frontend below: GigaAM's FeatureExtractor by default, n_fft 320, hop
 * 160, no centring, 64 HTK bands; or NeMo's) and their count; what it gives the head depends on the head:
 *   ctc    the log-probabilities of each frame ([1][T/subsampling][V], the CTC head inside the graph), read greedily
 *          against tokens.txt (fast-hebrew-asr, fast-ukrainian-asr: one character a token, the blank last; NeMo's:
 *          SentencePiece pieces, "symbol id" a line as sherpa-onnx writes them, the blank last)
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
 *                "n_fft": 320, "hop": 160, "center": false, "subsampling": 4, "max_seconds": 20 }
 * and, each with GigaAM's value when it is not there (the frontend's are described above frontend_load):
 *   "win_length"   the window's samples, in the middle of n_fft (n_fft)
 *   "window"       "hann-periodic" (torchaudio's) or "hann-symmetric" (torch.hann_window (periodic=False): NeMo's)
 *   "mel"          "htk" (no area normalisation: torchaudio's) or "slaney" (librosa's scale and normalisation: NeMo's)
 *   "preemphasis"  y[i] = x[i] - p x[i - 1] before the frames (0: none; NeMo's 0.97)
 *   "log"          "clamp" (log (clamp (x, log_guard, 1e9)), log_guard 1e-9) or "add" (log (x + log_guard), 2^-24)
 *   "normalize"    "none" or "per_feature" (each band to mean 0 and standard deviation 1 over the segment: NeMo's)
 *   "outputs"      the graph's outputs the head takes, by name (the head's own names: "log_probs" for ctc)
 *   "token_ids"    tokens.txt has "symbol id" lines, sherpa-onnx's (false: one symbol a line, the line its id)
 *   "pieces"       "sentencepiece": "▁" begins a word, and <unk>-like tokens are no text (none: symbols as they are)
 * Parakeet TDT-CTC 110M's CTC branch (sherpa-onnx's export): { "head": "ctc", "model": "model.int8.onnx",
 *   "tokens": "tokens.txt", "token_ids": true, "pieces": "sentencepiece", "outputs": ["logprobs"], "features": 80,
 *   "n_fft": 512, "win_length": 400, "hop": 160, "center": true, "window": "hann-symmetric", "mel": "slaney",
 *   "preemphasis": 0.97, "log": "add", "log_guard": 5.960464477539063e-08, "normalize": "per_feature",
 *   "subsampling": 8, "max_seconds": 20 } */
#include "dictate-recogniser.h"
#include "dictate-vad.h"

#include <json-glib/json-glib.h>
#include <math.h>
#include <onnxruntime/onnxruntime_c_api.h>
#include <stdlib.h>
#include <string.h>

#define NFFT_MAX        1024    /* the frontend's largest frame (gigaam.json's n_fft) */
#define NMEL_MAX        256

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
/* where a segment may be cut: whole frames of the detector's and of the features (160 ms; a model's hop divides it) */
#define GRAIN           (DICTATE_VAD_FRAME * 5)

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

/* ---------------- the frontend ----------------
 * Log-mel features, a frame every `hop` samples, one of two kinds as gigaam.json says:
 *   GigaAM's FeatureExtractor (the defaults): torchaudio's MelSpectrogram as GigaAM configures it: frames of n_fft
 *     samples every hop, not centred, a periodic Hann window, the power spectrum, 64 HTK mel bands over 0..8 kHz
 *     without normalisation; then the log of the clamp to 1e-9..1e9. (n - n_fft) / hop + 1 frames for n samples.
 *   NeMo's AudioToMelSpectrogramPreprocessor at inference (Parakeet): preemphasis 0.97 (the segment's first sample
 *     kept), frames centred on hop * i (n_fft / 2 zeros before the stream's start and after the pass's end), a
 *     symmetric Hann window of win_length samples in the middle of n_fft, the power spectrum, Slaney mel bands
 *     (librosa's filters, NeMo's mel_norm "slaney") over 0..8 kHz, log (x + 2^-24); then, for each pass, each band
 *     normalised over the pass's frames (NeMo's per_feature: the standard deviation over N - 1, plus 1e-5).
 *     n / hop frames for n samples (NeMo's get_seq_len: the STFT's last frame is its padding). No dither, as NeMo
 *     dithers only in training.
 * A plain DFT over the window's samples (GigaAM's: 0.1 M multiply-adds a frame, 10 M a second of speech; NeMo's twice
 * that: nothing next to the encoder), its tables built when the model is loaded. */

typedef struct {
  guint nmel, n_fft, win, hop, nbin;
  int first;            /* the window's first sample, from frame t's hop * t */
  gboolean center;
  float preemphasis;    /* 0 for none */
  gboolean log_add;     /* log (x + guard), else log (clamp (x, guard, 1e9)) */
  float guard;
  gboolean per_feature;
  float *dft_cos, *dft_sin;     /* [win][nbin], the window folded in */
  float *fbank;                 /* [nbin][nmel] */
} Frontend;

static double hz_mel (double f) { return 2595.0 * log10 (1.0 + f / 700.0); }
static double mel_hz (double m) { return 700.0 * (pow (10.0, m / 2595.0) - 1.0); }

/* librosa's Slaney scale: linear below 1 kHz, logarithmic above */
#define SLANEY_SP       (200.0 / 3)
#define SLANEY_STEP     (log (6.4) / 27)
static double hz_slaney (double f) { return f < 1000 ? f / SLANEY_SP : 1000 / SLANEY_SP + log (f / 1000) / SLANEY_STEP; }
static double slaney_hz (double m)
{
  return m < 1000 / SLANEY_SP ? m * SLANEY_SP : 1000 * exp (SLANEY_STEP * (m - 1000 / SLANEY_SP));
}

static void
frontend_free (Frontend *fe)
{
  g_clear_pointer (&fe->dft_cos, g_free);
  g_clear_pointer (&fe->dft_sin, g_free);
  g_clear_pointer (&fe->fbank, g_free);
}

/* gigaam.json's frontend (`path` for the errors), its tables built */
static gboolean
frontend_load (Frontend *fe, JsonObject *config, const char *path, char **error)
{
  const char *window = json_object_get_string_member_with_default (config, "window", "hann-periodic");
  const char *scale = json_object_get_string_member_with_default (config, "mel", "htk");
  const char *log_kind = json_object_get_string_member_with_default (config, "log", "clamp");
  const char *normalize = json_object_get_string_member_with_default (config, "normalize", "none");
  gint64 nmel = json_object_get_int_member_with_default (config, "features", 64);
  gint64 n_fft = json_object_get_int_member_with_default (config, "n_fft", 320);
  gint64 win = json_object_get_int_member_with_default (config, "win_length", n_fft);
  gint64 hop = json_object_get_int_member_with_default (config, "hop", 160);
  gboolean periodic = g_str_equal (window, "hann-periodic"), slaney = g_str_equal (scale, "slaney");
  double fpts[NMEL_MAX + 2], mmax;
  double preemphasis = json_object_get_double_member_with_default (config, "preemphasis", 0);
  double guard;

  memset (fe, 0, sizeof *fe);
  fe->log_add = g_str_equal (log_kind, "add");
  guard = json_object_get_double_member_with_default (config, "log_guard", fe->log_add ? 1.0 / (1 << 24) : 1e-9);
  if (nmel < 1 || nmel > NMEL_MAX || n_fft < 2 || n_fft > NFFT_MAX || win < 2 || win > n_fft || hop < 1 ||
      GRAIN % hop != 0 || (!periodic && !g_str_equal (window, "hann-symmetric")) ||
      (!slaney && !g_str_equal (scale, "htk")) || (!fe->log_add && !g_str_equal (log_kind, "clamp")) ||
      (!g_str_equal (normalize, "none") && !g_str_equal (normalize, "per_feature")) || preemphasis < 0 ||
      preemphasis >= 1 || !(guard > 0))
    {
      *error = g_strdup_printf ("%s: features this frontend does not make", path);
      return FALSE;
    }
  fe->nmel = nmel;
  fe->n_fft = n_fft;
  fe->win = win;
  fe->hop = hop;
  fe->nbin = n_fft / 2 + 1;
  fe->center = json_object_get_boolean_member_with_default (config, "center", FALSE);
  /* torch.stft puts a shorter window in the middle of the frame; centred frames start n_fft / 2 before hop * t */
  fe->first = (n_fft - win) / 2 - (fe->center ? n_fft / 2 : 0);
  fe->preemphasis = preemphasis;
  fe->guard = guard;
  fe->per_feature = g_str_equal (normalize, "per_feature");

  /* the DFT of the frame's n_fft samples, of which only the window's are not zero: the window's sample n is the
   * frame's (n_fft - win) / 2 + n */
  fe->dft_cos = g_new (float, fe->win * fe->nbin);
  fe->dft_sin = g_new (float, fe->win * fe->nbin);
  for (guint n = 0; n < fe->win; n++)
    {
      double w = 0.5 - 0.5 * cos (2 * G_PI * n / (periodic ? fe->win : fe->win - 1));
      guint at = (fe->n_fft - fe->win) / 2 + n;

      for (guint k = 0; k < fe->nbin; k++)
        {
          double a = 2 * G_PI * (double) ((k * at) % fe->n_fft) / fe->n_fft;

          fe->dft_cos[n * fe->nbin + k] = cos (a) * w;
          fe->dft_sin[n * fe->nbin + k] = sin (a) * w;
        }
    }
  /* triangles between nmel + 2 points evenly spaced on the scale, 0..8 kHz; Slaney's of equal area */
  mmax = slaney ? hz_slaney (DICTATE_RATE / 2.0) : hz_mel (DICTATE_RATE / 2.0);
  for (guint i = 0; i < fe->nmel + 2; i++)
    fpts[i] = slaney ? slaney_hz (mmax * i / (fe->nmel + 1)) : mel_hz (mmax * i / (fe->nmel + 1));
  fe->fbank = g_new (float, fe->nbin * fe->nmel);
  for (guint k = 0; k < fe->nbin; k++)
    {
      double f = k * (DICTATE_RATE / 2.0) / (fe->nbin - 1);

      for (guint m = 0; m < fe->nmel; m++)
        {
          double down = (f - fpts[m]) / (fpts[m + 1] - fpts[m]), up = (fpts[m + 2] - f) / (fpts[m + 2] - fpts[m + 1]);
          double weight = MAX (0, MIN (down, up));

          if (slaney)
            weight *= 2 / (fpts[m + 2] - fpts[m]);
          fe->fbank[k * fe->nmel + m] = weight;
        }
    }
  return TRUE;
}

/* how many frames `n` samples make */
static gint64
frontend_frames (const Frontend *fe, guint n)
{
  if (fe->center)
    return n / fe->hop;
  return n < fe->n_fft ? 0 : (n - fe->n_fft) / fe->hop + 1;
}

/* frame t's window: from this sample of the segment (perhaps before its start) */
static gint64
frontend_start (const Frontend *fe, gint64 t)
{
  return t * fe->hop + fe->first;
}

/* the window's samples from `start` of the segment's `len` in `x` (zeros outside them) to nmel log-mel values */
static void
frontend_frame (const Frontend *fe, const float *x, gint64 len, gint64 start, float *out)
{
  float y[NFFT_MAX], re[NFFT_MAX / 2 + 1] = { 0 }, im[NFFT_MAX / 2 + 1] = { 0 }, bands[NMEL_MAX] = { 0 };

  for (guint n = 0; n < fe->win; n++)
    {
      gint64 i = start + n;

      y[n] = i >= 0 && i < len ? x[i] - (i > 0 ? fe->preemphasis * x[i - 1] : 0) : 0;
    }
  /* each bin summed over the window in order: an independent sum for each, so the compiler can vectorise the bins */
  for (guint n = 0; n < fe->win; n++)
    {
      const float *c = fe->dft_cos + n * fe->nbin, *s = fe->dft_sin + n * fe->nbin;

      for (guint k = 0; k < fe->nbin; k++)
        {
          re[k] += c[k] * y[n];
          im[k] += s[k] * y[n];
        }
    }
  for (guint k = 0; k < fe->nbin; k++)
    {
      float power = re[k] * re[k] + im[k] * im[k];

      if (power != 0)
        for (guint m = 0; m < fe->nmel; m++)
          bands[m] += power * fe->fbank[k * fe->nmel + m];
    }
  for (guint m = 0; m < fe->nmel; m++)
    out[m] = fe->log_add ? logf (bands[m] + fe->guard) : logf (CLAMP (bands[m], fe->guard, 1e9f));
}

/* a pass's features, [nmel][frames], normalised if the model's are: NeMo's per_feature, each band to mean 0 and
 * standard deviation 1 (over N - 1, plus 1e-5) over the pass's frames */
static void
frontend_normalise (const Frontend *fe, float *features, gint64 frames)
{
  if (!fe->per_feature || frames < 2)
    return;
  for (guint m = 0; m < fe->nmel; m++)
    {
      float *band = features + m * frames;
      double sum = 0, squares = 0, mean, std;

      for (gint64 t = 0; t < frames; t++)
        sum += band[t];
      mean = sum / frames;
      for (gint64 t = 0; t < frames; t++)
        squares += (band[t] - mean) * (band[t] - mean);
      std = sqrt (squares / (frames - 1)) + 1e-5;
      for (gint64 t = 0; t < frames; t++)
        band[t] = (band[t] - mean) / std;
    }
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
  gboolean pieces;      /* SentencePiece's: "▁" begins a word, and "<unk>" and its like are no text */
};

#define WORD_START "\xe2\x96\x81"     /* U+2581, SentencePiece's */

/* sherpa-onnx's tokens.txt: "symbol id" a line, the symbol possibly with spaces of its own; FALSE for a bad one */
static gboolean
ctc_token_id (GPtrArray *tokens, const char *line)
{
  const char *space = strrchr (line, ' ');
  char *end = NULL;
  guint64 id;

  if (!space || space == line || !g_ascii_isdigit (space[1]))
    return FALSE;
  id = g_ascii_strtoull (space + 1, &end, 10);
  if (*end || id >= 1 << 20)
    return FALSE;
  if (id >= tokens->len)
    g_ptr_array_set_size (tokens, id + 1);
  if (tokens->pdata[id])
    return FALSE;
  tokens->pdata[id] = g_strndup (line, space - line);
  return TRUE;
}

static Head *
ctc_load (const char *dir, JsonObject *config, char **error)
{
  g_autofree char *path = g_build_filename (dir, json_object_get_string_member_with_default (config, "tokens",
                                                                                            "tokens.txt"), NULL);
  g_autofree char *text = NULL;
  g_auto (GStrv) lines = NULL;
  const char *pieces = json_object_get_string_member_with_default (config, "pieces", "none");
  char *problem = NULL;
  Head *head;

  if (!g_file_get_contents (path, &text, NULL, NULL))
    {
      *error = g_strdup_printf ("%s: not read", path);
      return NULL;
    }
  if (!g_str_equal (pieces, "none") && !g_str_equal (pieces, "sentencepiece"))
    {
      *error = g_strdup_printf ("%s: no pieces \"%s\"", path, pieces);
      return NULL;
    }
  head = g_new0 (Head, 1);
  head->tokens = g_ptr_array_new_with_free_func (g_free);
  head->pieces = g_str_equal (pieces, "sentencepiece");
  lines = g_strsplit (text, "\n", -1);
  if (json_object_get_boolean_member_with_default (config, "token_ids", FALSE))
    {
      for (guint i = 0; !problem && lines[i]; i++)
        if (lines[i][0] && !ctc_token_id (head->tokens, lines[i]))
          problem = g_strdup_printf ("%s: line %u is not \"symbol id\", or its id is taken", path, i + 1);
      for (guint i = 0; !problem && i < head->tokens->len; i++)
        if (!head->tokens->pdata[i])
          problem = g_strdup_printf ("%s: no token %u", path, i);
    }
  else
    for (guint i = 0; lines[i]; i++)
      if (lines[i][0] || lines[i + 1])     /* the last line's end is not a token; a line with one space is */
        g_ptr_array_add (head->tokens, g_strdup (lines[i]));
  /* the blank is the last token, "<blk>" (export_ctc.py, sherpa-onnx's NeMo exports), unless gigaam.json says
   * otherwise */
  head->blank = json_object_get_int_member_with_default (config, "blank", head->tokens->len - 1);
  if (!problem && head->blank >= head->tokens->len)
    problem = g_strdup_printf ("%s: no blank", path);
  if (problem)
    {
      *error = problem;
      g_ptr_array_unref (head->tokens);
      g_free (head);
      return NULL;
    }
  return head;
}

/* a token that is no text: SentencePiece's <unk> and its like */
static gboolean
ctc_silent (Head *head, const char *token)
{
  gsize n = strlen (token);

  return head->pieces && n > 2 && token[0] == '<' && token[n - 1] == '>';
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
        if (best != previous && best != head->blank && !ctc_silent (head, head->tokens->pdata[best]))
          g_string_append (text, head->tokens->pdata[best]);
        previous = best;
      }
  ort->ReleaseTensorTypeAndShapeInfo (info);
  /* SentencePiece's word starts are spaces */
  if (head->pieces)
    {
      g_auto (GStrv) parts = g_strsplit (text->str, WORD_START, -1);
      g_autofree char *spaced = g_strjoinv (" ", parts);

      g_string_assign (text, spaced);
    }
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
                         * "features", "feature_lengths" for the CTC models; "audio_signal", "length" for v4 and
                         * NeMo's) */
  const HeadClass *head_class;
  Head *head;
  char **output_names;  /* the graph's outputs the head takes: head_class->outputs, or gigaam.json's "outputs" */
  guint outputs;        /* how many there are */
  Frontend fe;
  guint min_frames;     /* fewer features than this are no speech the encoder can take (its subsampling) */
  int threads;
};

static gboolean
installed (void)
{
  /* ONNX Runtime is the library's own */
  return TRUE;
}

static void unload (DictateRecogniser *self);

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
  if (!json_parser_load_from_file (parser, path, &json_error) ||
      !JSON_NODE_HOLDS_OBJECT (json_parser_get_root (parser)))
    {
      *error = g_strdup_printf ("%s: %s", path, json_error ? json_error->message : "not an object");
      return NULL;
    }
  config = json_node_get_object (json_parser_get_root (parser));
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
  /* the frontend is one of this one's, or the model is not for it */
  if (!frontend_load (&self->fe, config, path, error))
    {
      unload (self);
      return NULL;
    }
  self->min_frames = 2 * MAX (1, json_object_get_int_member_with_default (config, "subsampling", 4));
  /* the outputs the head takes: its own names, or the export's */
  if (json_object_has_member (config, "outputs"))
    {
      JsonNode *node = json_object_get_member (config, "outputs");
      JsonArray *names = JSON_NODE_HOLDS_ARRAY (node) ? json_node_get_array (node) : NULL;
      guint n = names ? json_array_get_length (names) : 0, got = 0;

      self->output_names = g_new0 (char *, n + 1);
      for (guint i = 0; i < n; i++)
        {
          JsonNode *name = json_array_get_element (names, i);

          if (JSON_NODE_HOLDS_VALUE (name) && json_node_get_value_type (name) == G_TYPE_STRING)
            self->output_names[got++] = g_strdup (json_node_get_string (name));
        }
      /* one that is not a name makes the count wrong, below */
    }
  else
    self->output_names = g_strdupv ((char **) self->head_class->outputs);
  self->outputs = g_strv_length (self->output_names);
  if (self->outputs != g_strv_length ((char **) self->head_class->outputs))
    {
      *error = g_strdup_printf ("%s: \"outputs\" is not %u names", path,
                                g_strv_length ((char **) self->head_class->outputs));
      unload (self);
      return NULL;
    }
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
      /* the outputs the head takes are the graph's, or every pass would fail */
      loaded = loaded && ok (ort->SessionGetOutputCount (self->session, &count), error);
      for (guint i = 0; loaded && i < self->outputs; i++)
        {
          gboolean found = FALSE;

          for (size_t o = 0; loaded && !found && o < count; o++)
            {
              char *name = NULL;

              loaded = ok (ort->SessionGetOutputName (self->session, o, allocator, &name), error);
              if (loaded)
                {
                  found = g_str_equal (name, self->output_names[i]);
                  ort->ReleaseStatus (ort->AllocatorFree (allocator, name));
                }
            }
          if (loaded && !found)
            {
              *error = g_strdup_printf ("%s: no output \"%s\"", graph, self->output_names[i]);
              loaded = FALSE;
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
  g_strfreev (self->output_names);
  frontend_free (&self->fe);
  g_free (self);
}

/* ---------------- a stream ---------------- */

struct _DictateStream {
  DictateRecogniser *model;
  GArray *audio;        /* the segment's samples */
  GArray *mel;          /* its features: nmel a frame, frame t's window from frontend_start (t), each made once its
                         * samples are all there (before normalisation, which is the pass's) */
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
  const Frontend *fe = &model->fe;
  int64_t frames = frontend_frames (fe, n), shape[3] = { 1, fe->nmel, frames }, one = 1;
  int64_t made = self->mel->len / fe->nmel;
  OrtValue *in[2] = { NULL }, *out[4] = { NULL };
  g_autofree float *features = NULL;
  g_autofree char *error = NULL;
  gint64 start = g_get_monotonic_time ();
  char *text = NULL;

  /* a few frames are no speech the encoder can take (its subsampling) */
  if (frames < model->min_frames)
    return g_strdup ("");
  /* [1][nmel][frames], channel first: the frames made as the samples came, and those whose window goes past the
   * pass's `n` samples (centred frames: NeMo's, whose STFT pads the end with zeros) made now */
  features = g_new (float, fe->nmel * frames);
  for (int64_t t = 0; t < frames; t++)
    {
      float fresh[NMEL_MAX];
      const float *frame = fresh;

      if (t < made && frontend_start (fe, t) + fe->win <= n)
        frame = &g_array_index (self->mel, float, t * fe->nmel);
      else
        frontend_frame (fe, (const float *) self->audio->data, n, frontend_start (fe, t), fresh);
      for (guint m = 0; m < fe->nmel; m++)
        features[m * frames + t] = frame[m];
    }
  frontend_normalise (fe, features, frames);
  if (ok (ort->CreateTensorWithDataAsOrtValue (model->memory, features, fe->nmel * frames * sizeof (float), shape,
                                               3, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &in[0]), &error) &&
      ok (ort->CreateTensorWithDataAsOrtValue (model->memory, &frames, sizeof frames, &one, 1,
                                               ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64, &in[1]), &error) &&
      ok (ort->Run (model->session, NULL, (const char *const *) model->inputs, (const OrtValue *const *) in, 2,
                    (const char *const *) model->output_names, model->outputs, out), &error))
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
  g_array_remove_range (self->mel, 0, MIN (n / self->model->fe.hop * self->model->fe.nmel, self->mel->len));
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
  const Frontend *fe = &self->model->fe;
  guint quiet;

  g_array_append_vals (self->audio, samples, n);
  /* the features of the frames now complete */
  while (frontend_start (fe, self->mel->len / fe->nmel) + fe->win <= self->audio->len)
    {
      guint t = self->mel->len / fe->nmel;

      g_array_set_size (self->mel, (t + 1) * fe->nmel);
      frontend_frame (fe, (const float *) self->audio->data, self->audio->len, frontend_start (fe, t),
                      &g_array_index (self->mel, float, t * fe->nmel));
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
