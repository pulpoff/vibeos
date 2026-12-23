/* surya-call-mask: the POCO X3 NFC's microphone uplink in a modem call, and Phone's voice masking in it.
 *
 * A modem call never passes through the CPU here: the ADSP's voice services (q6voice) take the microphones from the
 * codec's TX_CODEC_DMA_TX_3 port and hand them to the modem. The uplink stays silent, though, until a mono capture
 * runs on that port as well (VoiceCall.conf), which surya-call-uplink starts for the whole call. This is that capture,
 * on MultiMedia3 (hw:0,2), as root and real time, and it can do one more thing with what it reads.
 *
 * Masking (the Phone app's Settings > Voice masking; surya-call-uplink says when): the microphones go through a pitch
 * shifter here and into the call's uplink through the in-call music port (Play Voice, hw:0,9, VOICE_PLAYBACK_TX), and
 * q6voice's "Voice Playback Mode" set to "Replace Mic" mutes the microphones in the call's vocproc while that plays
 * (q6voice from 7.2.15-25surya; the music is mixed in after the vocproc, in the stream, so it stays). The far end
 * hears the lowered voice alone. Masking off: the mode back to "Mixed" first (the microphones come back at once),
 * then the port closed. Should this process die, the port closes with it and q6voice brings the microphones back as
 * the music stops; surya-call-uplink also puts the mode back.
 *
 * The shifter lowers the pitch the way the S10e's clock trick does (its microphones sampled at 64 kHz for a 48 kHz
 * call: the voice a fourth lower, formants and all), but with nothing simply dropped: a read head runs through the
 * input at RATIO of its speed, and before it falls too far behind it fades over to a new head nearer the input,
 * placed where the waveform matches the old head's (cross-correlation over the last 10 ms), so that the fade joins
 * two pieces in phase. Its own delay is 0.2 to 18 ms, the input's period (10 ms) on top.
 *
 * Both ports run with q6asm's smallest periods (480 frames, 10 ms) and are never stopped by an xrun: one is caught up
 * by moving the pointer (the DSP plays the silence ALSA fills in), never by preparing the stream again, which reopens
 * it in the DSP. How much the music port keeps queued in front of the DSP adapts: three periods at the start, one
 * more at each near-underrun (made of stretched output, a quarter period at a time), one less (a sample per period
 * dropped) after 5 s that never came close.
 *
 * Commands on stdin, one per line: "1" masking on, "0" off; the end of input ends the program (masking off first),
 * as SIGTERM does. On stdout, for surya-call-uplink: "masking", "unmasked", "busy" (the music port is PipeWire's for
 * now: tried again every 0.5 s), "failed REASON" (not in this call, unless asked again). The journal gets the rest
 * (stderr).
 *
 *   surya-call-mask [--semitones S] [--gain G]         the call's capture (hw:0,2), masking on command
 *   surya-call-mask --file IN OUT [--semitones S]      the shifter alone: raw S16 mono 48 kHz in, the same out
 *
 * S: -12 to -1, default -5 (a fourth, as the S10e's /24; its milder /26 and /28 are about -3.6 and -2.3). G: the
 * masked voice's level, default 1. Environment: SURYA_CALL_MASK_CAPTURE, _PLAYBACK, _CTL (ALSA names), _PRIO (the
 * audio thread's SCHED_FIFO priority, default 40: above every ordinary task, below the IRQ threads' 50). */
#define _GNU_SOURCE
#include <alsa/asoundlib.h>
#include <errno.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define RATE            48000
#define PERIOD          480             /* frames: q6asm's period sizes come in steps of 480 */
#define CAP_PERIODS     4
#define PB_PERIODS      8               /* q6asm's most */
#define PB_START        3               /* periods queued at the start */
#define PB_MIN          2
#define PB_MAX          6
#define STRETCH         (PERIOD / 4)    /* the most output added to one period's */
#define TRIM_AFTER      500             /* periods (5 s) without a near-underrun before the queue loses a period */
#define MODE_CTL        "Voice Playback Mode"
#define MODE_MIXED      0
#define MODE_REPLACE    1

/* ---- the shifter ---------------------------------------------------------------------------------------------- */

#define RING            4096            /* input history, a power of two, more than every delay read below */
#define WIN             480             /* correlation window: 10 ms, a low voice's pitch period */
#define SPAN            600             /* the new head's delays to choose from: 12.5 ms, one 80 Hz period */
#define D_LO            8               /* the new head's least delay (the interpolation reads 2 ahead) */
#define GROW            240             /* the least a head's delay grows before it is replaced */
#define D_HI            (D_LO + SPAN + GROW)
#define FADE            480             /* 10 ms crossfade, shorter than the shortest grain (GROW / (1 - ratio)) */
#define D_MIN           3               /* no head reads where the input is not yet */

typedef struct {
  float x[RING];
  int64_t w;                            /* input samples written */
  double ratio;                         /* read speed, below 1: the voice lower */
  double head[2];                       /* read positions, in input samples since the start */
  int cur;                              /* the head read (during a fade: the one faded out) */
  int fade;                             /* fade samples done, -1: no fade */
  float gain;
} Shifter;

static void
shifter_init (Shifter *s, double ratio, float gain)
{
  memset (s, 0, sizeof *s);
  s->ratio = ratio;
  s->gain = gain;
  s->fade = -1;
}

/* the heads anew, in the middle of the new head's range: at the start, and when masking comes on again. Delays are
 * counted from the input's time at each output sample: the input comes a period at a time, and over a period's output
 * the input "now" moves from the period's first sample to its last (wv in shifter_run), as if it came sample by sample.
 * Counted from the end of the period, a head would get up to a period nearer the input within one */
static void
shifter_restart (Shifter *s)
{
  s->head[0] = s->head[1] = (double) (s->w - PERIOD - D_LO - SPAN / 2);
  s->cur = 0;
  s->fade = -1;
}

static inline float
at (const Shifter *s, int64_t i)
{
  return s->x[(uint64_t) i & (RING - 1)];
}

/* the input at fractional position p (Catmull-Rom) */
static inline float
tap (const Shifter *s, double p)
{
  int64_t i = (int64_t) floor (p);
  float t = (float) (p - (double) i);
  float y0 = at (s, i - 1), y1 = at (s, i), y2 = at (s, i + 1), y3 = at (s, i + 2);

  return y1 + 0.5f * t * (y2 - y0 + t * (2.0f * y0 - 5.0f * y1 + 4.0f * y2 - y3 + t * (3.0f * (y1 - y2) + y3 - y0)));
}

static void
shifter_push (Shifter *s, const int16_t *in, int n)
{
  for (int i = 0; i < n; i++)
    s->x[(uint64_t) (s->w + i) & (RING - 1)] = in[i] / 32768.0f;
  s->w += n;
}

/* where the new head goes, at input time wv: of the positions D_LO to D_LO + SPAN behind it, the one whose last WIN
 * samples best match the old head's last WIN (normalised cross-correlation), the nearest one unless one further back
 * matches clearly better (less delay); in silence, the middle. Keeps the old head's fraction */
static double
shifter_jump (const Shifter *s, int64_t wv)
{
  int64_t a = (int64_t) floor (s->head[s->cur]);
  int64_t lo = wv - D_LO - SPAN, hi = wv - D_LO;
  double frac = s->head[s->cur] - (double) a;
  double ea = 0, eb = 0, best = -2;
  int64_t pick = (lo + hi) / 2;

  if (lo - WIN < 0 || a - WIN < s->w - RING + 4)
    return (double) pick + frac;
  for (int k = 0; k < WIN; k++)
    {
      double v = at (s, a - WIN + k);
      ea += v * v;
    }
  if (ea < WIN * 1e-7)          /* about -70 dBFS: nothing to match */
    return (double) pick + frac;
  for (int k = 0; k < WIN; k++)
    {
      double v = at (s, hi - WIN + k);
      eb += v * v;
    }
  for (int64_t b = hi; b >= lo; b--)
    {
      if (eb > 1e-12)
        {
          double c = 0;

          for (int k = 0; k < WIN; k++)
            c += at (s, a - WIN + k) * at (s, b - WIN + k);
          c /= sqrt (ea * eb);
          if (c > best + (best > -2 ? 0.01 : 0))
            {
              best = c;
              pick = b;
            }
        }
      /* the window one sample back */
      double in = at (s, b - 1 - WIN), out = at (s, b - 1);
      eb += in * in - out * out;
      if (eb < 0)
        eb = 0;
    }
  return (double) pick + frac;
}

/* n output samples from the input pushed last (a period, give or take the queue's few) */
static void
shifter_run (Shifter *s, int16_t *out, int n)
{
  for (int i = 0; i < n; i++)
    {
      int64_t wv = s->w - n + i;
      float y;

      if (s->fade < 0 && (double) wv - s->head[s->cur] >= D_HI)
        {
          s->head[!s->cur] = shifter_jump (s, wv);
          s->fade = 0;
        }
      if (s->fade >= 0)
        {
          float g = 0.5f - 0.5f * cosf ((float) M_PI * (float) s->fade / FADE);

          y = (1.0f - g) * tap (s, s->head[s->cur]) + g * tap (s, s->head[!s->cur]);
          s->head[!s->cur] += s->ratio;
        }
      else
        y = tap (s, s->head[s->cur]);
      s->head[s->cur] += s->ratio;
      if (s->fade >= 0 && ++s->fade >= FADE)
        {
          s->cur = !s->cur;
          s->fade = -1;
        }
      /* never past the input (more output than input, the queue's stretch, at a ratio near 1) */
      for (int h = 0; h < 2; h++)
        if ((double) wv - s->head[h] < D_MIN)
          s->head[h] = (double) (wv - D_MIN);
      y *= s->gain;
      out[i] = (int16_t) lrintf (fmaxf (-32768.0f, fminf (32767.0f, y * 32768.0f)));
    }
}

/* ---- logging -------------------------------------------------------------------------------------------------- */

static void
say (const char *fmt, ...)
{
  va_list ap;

  va_start (ap, fmt);
  fputs ("surya-call-mask: ", stderr);
  vfprintf (stderr, fmt, ap);
  fputc ('\n', stderr);
  va_end (ap);
}

static void
report (const char *line)
{
  printf ("%s\n", line);
  fflush (stdout);
}

/* ---- ALSA ----------------------------------------------------------------------------------------------------- */

static int
pcm_setup (snd_pcm_t *pcm, unsigned periods, snd_pcm_uframes_t start)
{
  snd_pcm_hw_params_t *hw;
  snd_pcm_sw_params_t *sw;
  snd_pcm_uframes_t boundary;
  int r;

  snd_pcm_hw_params_alloca (&hw);
  snd_pcm_sw_params_alloca (&sw);
  if ((r = snd_pcm_hw_params_any (pcm, hw)) < 0
      || (r = snd_pcm_hw_params_set_access (pcm, hw, SND_PCM_ACCESS_RW_INTERLEAVED)) < 0
      || (r = snd_pcm_hw_params_set_format (pcm, hw, SND_PCM_FORMAT_S16_LE)) < 0
      || (r = snd_pcm_hw_params_set_channels (pcm, hw, 1)) < 0
      || (r = snd_pcm_hw_params_set_rate (pcm, hw, RATE, 0)) < 0
      || (r = snd_pcm_hw_params_set_period_size (pcm, hw, PERIOD, 0)) < 0
      || (r = snd_pcm_hw_params_set_buffer_size (pcm, hw, (snd_pcm_uframes_t) PERIOD * periods)) < 0
      || (r = snd_pcm_hw_params (pcm, hw)) < 0)
    return r;
  if ((r = snd_pcm_sw_params_current (pcm, sw)) < 0
      || (r = snd_pcm_sw_params_get_boundary (sw, &boundary)) < 0
      || (r = snd_pcm_sw_params_set_avail_min (pcm, sw, PERIOD)) < 0
      || (r = snd_pcm_sw_params_set_start_threshold (pcm, sw, start)) < 0
      /* never stopped by an xrun: caught up by moving the pointer instead (see the top) */
      || (r = snd_pcm_sw_params_set_stop_threshold (pcm, sw, boundary)) < 0
      || (r = snd_pcm_sw_params_set_silence_threshold (pcm, sw, 0)) < 0
      || (r = snd_pcm_sw_params_set_silence_size (pcm, sw,
                                                  snd_pcm_stream (pcm) == SND_PCM_STREAM_PLAYBACK ? boundary : 0)) < 0
      || (r = snd_pcm_sw_params (pcm, sw)) < 0)
    return r;
  return 0;
}

/* MODE_CTL to @mode: 0, or a negative error (-ENOENT: the kernel has no such control) */
static int
set_mode (const char *card, int mode)
{
  snd_ctl_t *ctl;
  snd_ctl_elem_value_t *v;
  int r;

  snd_ctl_elem_value_alloca (&v);
  if ((r = snd_ctl_open (&ctl, card, 0)) < 0)
    return r;
  snd_ctl_elem_value_set_interface (v, SND_CTL_ELEM_IFACE_MIXER);
  snd_ctl_elem_value_set_name (v, MODE_CTL);
  snd_ctl_elem_value_set_enumerated (v, 0, mode);
  r = snd_ctl_elem_write (ctl, v);
  snd_ctl_close (ctl);
  return r < 0 ? r : 0;
}

/* ---- the call ------------------------------------------------------------------------------------------------- */

static struct {
  const char *cap_dev, *pb_dev, *ctl_dev;
  Shifter sh;
  pthread_mutex_t lock;                 /* pb, restart */
  snd_pcm_t *pb;                        /* the music port while masking */
  int restart;                          /* the shifter's heads anew before the next period */
  atomic_int stop;
  /* the music port's queue: the audio thread's alone */
  int queue;                            /* periods wanted in front of the DSP */
  int calm;                             /* periods since the last near-underrun */
  int trim;                             /* samples still to drop, one per period */
  int extra;                            /* stretched output still to add, STRETCH at most per period */
  unsigned long late, near;
} g;

/* 1: masking; 0: the port is busy (PipeWire's, for now); -1: failed, said on stdout */
static int
masking_on (void)
{
  snd_pcm_t *pb;
  int16_t zero[PERIOD] = { 0 };
  int r;

  if (g.pb)
    return 1;
  if ((r = snd_pcm_open (&pb, g.pb_dev, SND_PCM_STREAM_PLAYBACK, 0)) < 0)
    {
      if (r == -EBUSY)
        return 0;
      say ("%s: %s", g.pb_dev, snd_strerror (r));
      report ("failed the call's music port cannot be opened");
      return -1;
    }
  if ((r = pcm_setup (pb, PB_PERIODS, (snd_pcm_uframes_t) PERIOD * PB_START)) < 0)
    {
      say ("%s: set-up: %s", g.pb_dev, snd_strerror (r));
      snd_pcm_close (pb);
      report ("failed the call's music port cannot be set up");
      return -1;
    }
  /* PB_START periods of silence start it */
  for (int i = 0; i < PB_START; i++)
    if ((r = snd_pcm_writei (pb, zero, PERIOD)) < 0)
      {
        say ("%s: first write: %s", g.pb_dev, snd_strerror (r));
        snd_pcm_close (pb);
        report ("failed the call's music port does not start");
        return -1;
      }
  snd_pcm_nonblock (pb, 1);
  pthread_mutex_lock (&g.lock);
  g.pb = pb;
  g.restart = 1;
  pthread_mutex_unlock (&g.lock);
  if ((r = set_mode (g.ctl_dev, MODE_REPLACE)) < 0)
    {
      say ("%s: %s", MODE_CTL, snd_strerror (r));
      pthread_mutex_lock (&g.lock);
      g.pb = NULL;
      pthread_mutex_unlock (&g.lock);
      snd_pcm_drop (pb);
      snd_pcm_close (pb);
      report (r == -ENOENT ? "failed this kernel cannot mute the microphones for the masked voice"
                           : "failed the microphones cannot be muted for the masked voice");
      return -1;
    }
  say ("masking: the far end hears the voice %.1f semitones lower", -12.0 * log2 (g.sh.ratio));
  report ("masking");
  return 1;
}

static void
masking_off (const char *why)
{
  snd_pcm_t *pb;
  int r;

  /* the microphones back first: the port's last milliseconds may overlap them, never a silence */
  if ((r = set_mode (g.ctl_dev, MODE_MIXED)) < 0 && r != -ENOENT)
    say ("%s back to Mixed: %s", MODE_CTL, snd_strerror (r));
  pthread_mutex_lock (&g.lock);
  pb = g.pb;
  g.pb = NULL;
  pthread_mutex_unlock (&g.lock);
  if (!pb)
    return;
  snd_pcm_drop (pb);
  snd_pcm_close (pb);
  say ("%s: the far end hears the real voice (late %lu times, close %lu times, queue %d periods)", why, g.late,
       g.near, g.queue);
  report ("unmasked");
}

/* the music port's queue before this period's write. Behind the DSP (it got ALSA's silence): on from where it is,
 * the queue rebuilt with silence and one period longer. Less than a period ahead: one period longer, made of
 * stretched output. Long calm and more than wanted: a period shorter, a sample per period dropped. Returns the
 * output's change for this period. */
static int
queue_adjust (snd_pcm_t *pb)
{
  snd_pcm_sframes_t avail = snd_pcm_avail (pb), fill;
  int16_t zero[PERIOD] = { 0 };

  if (avail < 0)
    return 0;
  fill = (snd_pcm_sframes_t) PERIOD * PB_PERIODS - avail;
  if (fill < 0)
    {
      snd_pcm_forward (pb, (snd_pcm_uframes_t) -fill);
      g.late++;
      if (g.queue < PB_MAX)
        g.queue++;
      for (int i = 0; i < g.queue - 1; i++)
        snd_pcm_writei (pb, zero, PERIOD);
      g.calm = g.trim = g.extra = 0;
      return 0;
    }
  if (fill < PERIOD && g.extra == 0)
    {
      g.near++;
      g.calm = g.trim = 0;
      if (g.queue < PB_MAX)
        {
          g.queue++;
          g.extra = PERIOD;
        }
    }
  else if (++g.calm >= TRIM_AFTER && g.queue > PB_MIN && fill > (snd_pcm_sframes_t) PERIOD * g.queue)
    {
      g.queue--;
      g.trim = PERIOD;
      g.calm = 0;
    }
  if (g.extra > 0)
    {
      int e = g.extra < STRETCH ? g.extra : STRETCH;

      g.extra -= e;
      return e;
    }
  if (g.trim > 0)
    {
      g.trim--;
      return -1;
    }
  return 0;
}

static void *
audio (void *data)
{
  snd_pcm_t *cap = data;
  int16_t in[PERIOD], out[PERIOD + STRETCH];

  while (!atomic_load (&g.stop))
    {
      snd_pcm_sframes_t avail = snd_pcm_avail (cap);
      snd_pcm_sframes_t n;

      /* more than the buffer less a period behind the capture: on to the newest period */
      if (avail > (snd_pcm_sframes_t) PERIOD * (CAP_PERIODS - 1))
        {
          snd_pcm_forward (cap, (snd_pcm_uframes_t) (avail - PERIOD));
          say ("capture overrun: %ld frames skipped", (long) (avail - PERIOD));
        }
      n = snd_pcm_readi (cap, in, PERIOD);
      if (n < 0)
        {
          if (n == -EAGAIN || n == -EINTR)
            continue;
          say ("capture: %s", snd_strerror ((int) n));
          if (snd_pcm_recover (cap, (int) n, 1) < 0 || snd_pcm_start (cap) < 0)
            {
              struct timespec t = { 0, 10000000 };
              nanosleep (&t, NULL);
            }
          continue;
        }
      shifter_push (&g.sh, in, (int) n);

      pthread_mutex_lock (&g.lock);
      if (g.pb)
        {
          snd_pcm_sframes_t w;
          int m;

          if (g.restart)
            {
              shifter_restart (&g.sh);
              g.restart = 0;
              g.queue = PB_START;
              g.calm = g.trim = g.extra = 0;
            }
          m = (int) n + queue_adjust (g.pb);
          shifter_run (&g.sh, out, m);
          if ((w = snd_pcm_writei (g.pb, out, m)) < 0 && w != -EAGAIN)
            say ("music port: %s", snd_strerror ((int) w));
        }
      pthread_mutex_unlock (&g.lock);
    }
  return NULL;
}

/* stdin's commands. A busy port (PipeWire plays the recording's announcement or keypad tones into the call) is tried
 * again every 0.5 s while masking is wanted */
static void *
control (void *data)
{
  char buf[256];
  size_t len = 0;
  int want = 0, busy = 0;

  while (!atomic_load (&g.stop))
    {
      struct pollfd p = { .fd = 0, .events = POLLIN };
      int r = poll (&p, 1, busy ? 500 : 1000);
      ssize_t got;

      if (r < 0 && errno != EINTR)
        break;
      if (r == 0 || (r < 0 && errno == EINTR))
        {
          if (want && busy && masking_on () != 0)
            busy = 0;
          continue;
        }
      if ((got = read (0, buf + len, sizeof buf - 1 - len)) <= 0)
        break;
      len += (size_t) got;
      for (char *nl; (nl = memchr (buf, '\n', len)); )
        {
          char c = buf[0];

          len -= (size_t) (nl + 1 - buf);
          memmove (buf, nl + 1, len);
          if (c == '1')
            {
              want = 1;
              r = masking_on ();
              busy = r == 0;
              if (busy)
                report ("busy");
            }
          else if (c == '0')
            {
              want = busy = 0;
              masking_off ("off");
            }
        }
      if (len == sizeof buf - 1)
        len = 0;
    }
  /* the end of input: the call is over, or surya-call-uplink went */
  atomic_store (&g.stop, 1);
  return NULL;
}

static double
semitones (const char *s)
{
  double st = strtod (s, NULL);

  if (!(st >= -12 && st <= -1))
    {
      say ("semitones %s: -12 to -1; -5 taken", s);
      st = -5;
    }
  return st;
}

static int
run_file (const char *inpath, const char *outpath)
{
  FILE *fi = fopen (inpath, "rb"), *fo = fopen (outpath, "wb");
  int16_t in[PERIOD], out[PERIOD];
  size_t n;

  if (!fi || !fo)
    {
      perror ("surya-call-mask");
      return 1;
    }
  while ((n = fread (in, sizeof (int16_t), PERIOD, fi)) > 0)
    {
      shifter_push (&g.sh, in, (int) n);
      shifter_run (&g.sh, out, (int) n);
      fwrite (out, sizeof (int16_t), n, fo);
    }
  fclose (fi);
  return fclose (fo) ? 1 : 0;
}

int
main (int argc, char **argv)
{
  double st = -5;
  float gain = 1.0f;
  const char *file_in = NULL, *file_out = NULL, *e;
  snd_pcm_t *cap;
  pthread_t at, ct;
  pthread_attr_t attr;
  pthread_mutexattr_t ma;
  struct sched_param sp = { 0 };
  struct timespec tick = { 0, 200000000 };
  sigset_t set;
  int r;

  for (int i = 1; i < argc; i++)
    {
      if (!strcmp (argv[i], "--semitones") && i + 1 < argc)
        st = semitones (argv[++i]);
      else if (!strcmp (argv[i], "--gain") && i + 1 < argc)
        gain = strtof (argv[++i], NULL);
      else if (!strcmp (argv[i], "--file") && i + 2 < argc)
        {
          file_in = argv[++i];
          file_out = argv[++i];
        }
      else
        {
          fprintf (stderr, "usage: surya-call-mask [--semitones S] [--gain G] [--file IN OUT]\n");
          return 2;
        }
    }
  if (!(gain > 0 && gain <= 4))
    gain = 1.0f;
  shifter_init (&g.sh, pow (2.0, st / 12.0), gain);
  shifter_restart (&g.sh);
  if (file_in)
    return run_file (file_in, file_out);

  g.cap_dev = (e = getenv ("SURYA_CALL_MASK_CAPTURE")) && *e ? e : "hw:0,2";
  g.pb_dev = (e = getenv ("SURYA_CALL_MASK_PLAYBACK")) && *e ? e : "hw:0,9";
  g.ctl_dev = (e = getenv ("SURYA_CALL_MASK_CTL")) && *e ? e : "hw:0";
  sp.sched_priority = (e = getenv ("SURYA_CALL_MASK_PRIO")) && *e ? atoi (e) : 40;
  signal (SIGPIPE, SIG_IGN);
  setvbuf (stderr, NULL, _IOLBF, 0);
  /* SIGTERM and SIGINT for the main thread alone (sigtimedwait below): blocked before any thread is made */
  sigemptyset (&set);
  sigaddset (&set, SIGTERM);
  sigaddset (&set, SIGINT);
  pthread_sigmask (SIG_BLOCK, &set, NULL);

  /* the uplink first, as surya-call-uplink's arecord had it: masking or not, this capture runs for the whole call */
  if ((r = snd_pcm_open (&cap, g.cap_dev, SND_PCM_STREAM_CAPTURE, 0)) < 0
      || (r = pcm_setup (cap, CAP_PERIODS, 1)) < 0
      || (r = snd_pcm_start (cap)) < 0)
    {
      say ("%s: %s", g.cap_dev, snd_strerror (r));
      return 1;
    }
  say ("call: mono capture on %s running", g.cap_dev);
  if (mlockall (MCL_CURRENT | MCL_FUTURE) < 0)
    say ("mlockall: %s", strerror (errno));

  pthread_mutexattr_init (&ma);
  pthread_mutexattr_setprotocol (&ma, PTHREAD_PRIO_INHERIT);
  pthread_mutex_init (&g.lock, &ma);
  pthread_attr_init (&attr);
  pthread_attr_setinheritsched (&attr, PTHREAD_EXPLICIT_SCHED);
  pthread_attr_setschedpolicy (&attr, SCHED_FIFO);
  pthread_attr_setschedparam (&attr, &sp);
  if ((r = pthread_create (&at, &attr, audio, cap)) != 0)
    {
      say ("no real-time thread (%s): an ordinary one", strerror (r));
      if ((r = pthread_create (&at, NULL, audio, cap)) != 0)
        return 1;
    }
  if (pthread_create (&ct, NULL, control, NULL) != 0)
    atomic_store (&g.stop, 1);

  while (!atomic_load (&g.stop))
    if (sigtimedwait (&set, NULL, &tick) > 0)
      atomic_store (&g.stop, 1);
  masking_off ("stopped");
  pthread_join (at, NULL);
  snd_pcm_drop (cap);
  snd_pcm_close (cap);
  return 0;
}
