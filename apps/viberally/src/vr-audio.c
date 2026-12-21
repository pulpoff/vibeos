/* vr-audio: the sounds (vr-audio.h). The main thread changes what the stream plays with the thread loop locked; the
 * process callback runs on the loop's thread with it locked too. */
#include "vr-audio.h"

#include <glib.h>
#include <math.h>
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <stdlib.h>
#include <string.h>

#define RATE 48000
#define CHANNELS 2
#define VOICES 16
#define TAU 6.28318530718f

typedef struct {
    VrSound sound;
    float t, strength;
    float phase, phase2;
    float lp, bp_lo, bp_band;
    bool on;
} Voice;

struct VrAudio {
    struct pw_thread_loop *loop;
    struct pw_stream *stream;
    struct spa_hook listener;

    VrAudioState want;                  /* the main thread's, under the loop's lock */
    Voice voices[VOICES];

    /* the loop's own */
    float speed, throttle, drift, rough, boost, air, volume;
    float eng_phase, eng_sub, eng_lp;
    float drift_lo, drift_band, rough_lp, wind_lp, boost_lo, boost_band;
    uint32_t noise;
};

static inline float
noise (VrAudio *a)
{
    uint32_t x = a->noise;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    a->noise = x;
    return (float) (int32_t) x * (1.0f / 2147483648.0f);
}

/* a state-variable band pass: lo and band carried, returns the band */
static inline float
svf (float in, float freq, float q, float *lo, float *band)
{
    float f = 2.0f * sinf (3.14159265f * fminf (freq, RATE * 0.2f) / RATE);
    float hi = in - *lo - q * *band;
    *band += f * hi;
    *lo += f * *band;
    return *band;
}

static inline float
smooth_to (float v, float target, float rate)
{
    return v + (target - v) * rate;
}

static float
voice_sample (VrAudio *a, Voice *v)
{
    float t = v->t, s = 0.0f, dt = 1.0f / RATE;
    float k = v->strength;
    switch (v->sound) {
    case VR_SND_PIN: {
        /* two bell notes, the second a fifth up */
        float e1 = expf (-t * 6.0f), e2 = t > 0.09f ? expf (-(t - 0.09f) * 5.0f) : 0.0f;
        s = 0.22f * e1 * (sinf (TAU * 784.0f * t) + 0.3f * sinf (TAU * 1568.0f * t))
            + 0.22f * e2 * (sinf (TAU * 1175.0f * t) + 0.25f * sinf (TAU * 2350.0f * t));
        if (t > 1.2f)
            v->on = false;
        break;
    }
    case VR_SND_FINISH: {
        static const float notes[4] = { 523.25f, 659.25f, 783.99f, 1046.5f };
        for (int i = 0; i < 4; i++) {
            float ti = t - 0.11f * (float) i;
            if (ti > 0.0f)
                s += 0.15f * expf (-ti * (i == 3 ? 2.0f : 5.0f))
                     * (sinf (TAU * notes[i] * ti) + 0.3f * sinf (TAU * notes[i] * 2.0f * ti));
        }
        if (t > 2.4f)
            v->on = false;
        break;
    }
    case VR_SND_BOOST: {
        float f = 350.0f + 2600.0f * fminf (t / 0.55f, 1.0f);
        float env = fminf (t / 0.04f, 1.0f) * expf (-t * 2.4f);
        s = 0.5f * env * svf (noise (a), f, 0.35f, &v->bp_lo, &v->bp_band);
        if (t > 1.4f)
            v->on = false;
        break;
    }
    case VR_SND_DROP: {
        float f = 520.0f + 500.0f * fminf (t / 0.1f, 1.0f);
        v->phase += TAU * f * dt;
        s = 0.16f * expf (-t * 22.0f) * sinf (v->phase);
        if (t > 0.3f)
            v->on = false;
        break;
    }
    case VR_SND_BUMP:
    case VR_SND_LAND: {
        float f = v->sound == VR_SND_BUMP ? 95.0f : 62.0f;
        v->phase += TAU * f * (1.0f - 0.4f * fminf (t / 0.15f, 1.0f)) * dt;
        s = (0.42f * sinf (v->phase) * expf (-t * 16.0f) + 0.25f * noise (a) * expf (-t * 90.0f)) * (0.35f + 0.65f * k);
        if (t > 0.4f)
            v->on = false;
        break;
    }
    case VR_SND_SPLASH: {
        float env = fminf (t / 0.02f, 1.0f) * expf (-t * 4.0f) * (0.8f + 0.2f * sinf (TAU * 13.0f * t));
        v->lp = smooth_to (v->lp, noise (a), 0.12f);
        s = 0.9f * env * v->lp + 0.15f * env * svf (noise (a), 1800.0f, 0.6f, &v->bp_lo, &v->bp_band);
        if (t > 1.2f)
            v->on = false;
        break;
    }
    case VR_SND_COUNT:
    case VR_SND_GO: {
        float f = v->sound == VR_SND_GO ? 1046.5f : 523.25f, len = v->sound == VR_SND_GO ? 0.45f : 0.16f;
        float env = fminf (t / 0.005f, 1.0f) * (t < len ? 1.0f : expf (-(t - len) * 30.0f));
        s = 0.17f * env * (sinf (TAU * f * t) + 0.2f * sinf (TAU * f * 3.0f * t));
        if (t > len + 0.3f)
            v->on = false;
        break;
    }
    case VR_SND_RESET: {
        float f = 900.0f - 500.0f * fminf (t / 0.3f, 1.0f);
        v->phase += TAU * f * dt;
        s = 0.12f * sinf (v->phase) * fminf (t / 0.01f, 1.0f) * expf (-t * 5.0f);
        if (t > 0.6f)
            v->on = false;
        break;
    }
    case VR_SND_CLICK:
        s = 0.1f * expf (-t * 160.0f) * sinf (TAU * 1400.0f * t);
        if (t > 0.05f)
            v->on = false;
        break;
    }
    v->t += dt;
    return s;
}

static void
fill (VrAudio *a, float *out, uint32_t frames)
{
    const VrAudioState *w = &a->want;
    const float r = 0.0015f;
    for (uint32_t i = 0; i < frames; i++) {
        a->speed = smooth_to (a->speed, w->engine ? w->speed : 0.0f, r);
        a->throttle = smooth_to (a->throttle, w->engine ? w->throttle : 0.0f, r * 2.0f);
        a->drift = smooth_to (a->drift, w->drift, r * 2.0f);
        a->rough = smooth_to (a->rough, w->rough, r);
        a->boost = smooth_to (a->boost, w->boosting ? 1.0f : 0.0f, r);
        a->air = smooth_to (a->air, w->airborne ? 1.0f : 0.0f, r);
        a->volume = smooth_to (a->volume, w->volume, r * 0.5f);

        float s = 0.0f;
        /* the engine: a toy two-stroke, buzzing up through three gears */
        if (w->engine || a->speed > 0.001f) {
            float gear = fminf (a->speed * 3.0f, 2.999f);
            float within = gear - floorf (gear);
            float f = 46.0f + 34.0f * floorf (gear) + 62.0f * within + 10.0f * a->throttle;
            a->eng_phase += f / RATE;
            a->eng_phase -= floorf (a->eng_phase);
            a->eng_sub += f * 0.5f / RATE;
            a->eng_sub -= floorf (a->eng_sub);
            float saw = 2.0f * a->eng_phase - 1.0f;
            float pulse = a->eng_phase < 0.32f ? 1.0f : -0.45f;
            float raw = 0.55f * saw + 0.45f * pulse + 0.35f * sinf (TAU * a->eng_sub);
            float cut = 0.04f + 0.12f * a->throttle + 0.05f * a->speed;
            a->eng_lp = smooth_to (a->eng_lp, raw, cut);
            s += a->eng_lp * (0.1f + 0.07f * a->throttle + 0.03f * a->speed) * (1.0f - 0.5f * a->air);
        }
        if (a->drift > 0.002f)
            s += 0.3f * a->drift * svf (noise (a), 1100.0f + 300.0f * a->speed, 0.5f, &a->drift_lo, &a->drift_band);
        if (a->rough > 0.002f) {
            a->rough_lp = smooth_to (a->rough_lp, noise (a), 0.08f);
            s += 0.35f * a->rough * a->rough_lp;
        }
        if (a->air > 0.002f) {
            a->wind_lp = smooth_to (a->wind_lp, noise (a), 0.02f);
            s += 0.6f * a->air * a->wind_lp * (0.3f + a->speed);
        }
        if (a->boost > 0.002f)
            s += 0.12f * a->boost * svf (noise (a), 2400.0f, 0.4f, &a->boost_lo, &a->boost_band);
        for (int k = 0; k < VOICES; k++)
            if (a->voices[k].on)
                s += voice_sample (a, &a->voices[k]);
        s *= a->volume;
        /* a soft limit */
        s = s / (1.0f + fabsf (s));
        for (int c = 0; c < CHANNELS; c++)
            out[i * CHANNELS + c] = s;
    }
}

static void
on_process (void *data)
{
    VrAudio *a = data;
    struct pw_buffer *b = pw_stream_dequeue_buffer (a->stream);
    if (!b)
        return;
    struct spa_data *d = &b->buffer->datas[0];
    if (!d->data) {
        pw_stream_queue_buffer (a->stream, b);
        return;
    }
    uint32_t stride = sizeof (float) * CHANNELS;
    uint32_t frames = d->maxsize / stride;
    if (b->requested && b->requested < frames)
        frames = (uint32_t) b->requested;
    fill (a, d->data, frames);
    d->chunk->offset = 0;
    d->chunk->stride = (int32_t) stride;
    d->chunk->size = frames * stride;
    pw_stream_queue_buffer (a->stream, b);
}

static const struct pw_stream_events events = {
    PW_VERSION_STREAM_EVENTS,
    .process = on_process,
};

VrAudio *
vr_audio_new (void)
{
    static bool inited;
    if (!inited) {
        pw_init (NULL, NULL);
        inited = true;
    }
    VrAudio *a = calloc (1, sizeof *a);
    a->noise = 0x9e3779b9u;
    a->want.volume = 1.0f;
    a->loop = pw_thread_loop_new ("viberally-audio", NULL);
    if (!a->loop || pw_thread_loop_start (a->loop) < 0) {
        if (a->loop)
            pw_thread_loop_destroy (a->loop);
        free (a);
        return NULL;
    }
    pw_thread_loop_lock (a->loop);
    a->stream = pw_stream_new_simple (pw_thread_loop_get_loop (a->loop), "VibeRally",
                                      pw_properties_new (PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, "Playback",
                                                         PW_KEY_MEDIA_ROLE, "Game", PW_KEY_APP_NAME, "VibeRally",
                                                         PW_KEY_APP_ID, "vibeos.VibeRally", PW_KEY_NODE_LATENCY,
                                                         "720/48000", NULL),
                                      &events, a);
    uint8_t buffer[1024];
    struct spa_pod_builder builder = SPA_POD_BUILDER_INIT (buffer, sizeof buffer);
    struct spa_audio_info_raw info = { .format = SPA_AUDIO_FORMAT_F32, .rate = RATE, .channels = CHANNELS };
    info.position[0] = SPA_AUDIO_CHANNEL_FL;
    info.position[1] = SPA_AUDIO_CHANNEL_FR;
    const struct spa_pod *params[1] = { spa_format_audio_raw_build (&builder, SPA_PARAM_EnumFormat, &info) };
    bool ok = a->stream
              && pw_stream_connect (a->stream, PW_DIRECTION_OUTPUT, PW_ID_ANY,
                                    PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS
                                        | PW_STREAM_FLAG_RT_PROCESS,
                                    params, 1)
                     >= 0;
    pw_thread_loop_unlock (a->loop);
    if (!ok) {
        g_message ("no sound: PipeWire's stream did not connect");
        vr_audio_free (a);
        return NULL;
    }
    return a;
}

void
vr_audio_free (VrAudio *a)
{
    if (!a)
        return;
    pw_thread_loop_lock (a->loop);
    if (a->stream)
        pw_stream_destroy (a->stream);
    pw_thread_loop_unlock (a->loop);
    pw_thread_loop_stop (a->loop);
    pw_thread_loop_destroy (a->loop);
    free (a);
}

void
vr_audio_set (VrAudio *a, const VrAudioState *state)
{
    if (!a)
        return;
    pw_thread_loop_lock (a->loop);
    a->want = *state;
    pw_thread_loop_unlock (a->loop);
}

void
vr_audio_play (VrAudio *a, VrSound sound, float strength)
{
    if (!a)
        return;
    pw_thread_loop_lock (a->loop);
    int pick = 0;
    float oldest = -1.0f;
    for (int k = 0; k < VOICES; k++) {
        if (!a->voices[k].on) {
            pick = k;
            oldest = 1e9f;
            break;
        }
        if (a->voices[k].t > oldest) {
            oldest = a->voices[k].t;
            pick = k;
        }
    }
    a->voices[pick] = (Voice) { .sound = sound, .strength = strength, .on = true };
    pw_thread_loop_unlock (a->loop);
}
