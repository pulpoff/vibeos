/* vr-audio: the sounds (vr-audio.h). The stream's process callback runs in PipeWire's data loop (RT_PROCESS: a
 * real-time thread, which never takes the thread loop's lock), so the main thread shares nothing with it under a lock.
 * What it hands over goes two ways, neither of which waits:
 *  - the state (VrAudioState), through a triple buffer: the main thread writes the slot it holds and swaps it with the
 *    shared one, marked new; the stream's thread swaps the shared one for its own when it is marked, once per cycle;
 *  - the one-shots, through a ring of requests with one writer and one reader (atomic indices); the stream's thread
 *    takes them at the start of a cycle, picks their voices and leaves out any older than SHOT_STALE (a stream that
 *    was not running: a pause, an output that was gone), which would otherwise all sound at once when it runs again.
 * The voices, the music and the rest of the sound are the stream thread's own. */
#include "vr-audio.h"

#include "vr-music.h"

#include <glib.h>
#include <math.h>
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#define RATE 48000
#define CHANNELS 2
#define VOICES 16
#define TAU 6.28318530718f
#define SHOTS 32                        /* a power of two */
#define SHOT_STALE (200 * G_TIME_SPAN_MILLISECOND)
#define FRESH 4                         /* the shared slot holds a state the stream's thread has not taken */

typedef struct {
    VrSound sound;
    float t, strength;
    float phase, phase2, phase3;
    float lp, bp_lo, bp_band, bp2_lo, bp2_band;
    float key;                          /* the music's root when it began, MIDI, for a chime in its key */
    bool minor;
    float next_drop;                    /* a splash's next droplet */
    bool on;
} Voice;

typedef struct {
    VrSound sound;
    float strength;
    gint64 at;                          /* when it was asked for, monotonic */
} Shot;

struct VrAudio {
    struct pw_thread_loop *loop;
    struct pw_stream *stream;
    struct spa_hook listener;

    /* the state: three slots, one the main thread's (back), one shared (middle, | FRESH when new), one the stream
     * thread's (front) */
    VrAudioState slots[3];
    int back;
    _Atomic int middle;
    int front;

    /* the one-shots: written at head by the main thread, read at tail by the stream's */
    Shot shots[SHOTS];
    _Atomic uint32_t shot_head, shot_tail;

    /* the stream thread's own */
    Voice voices[VOICES];
    float speed, throttle, drift, rough, boost, air, volume;
    float eng_phase, eng_phase2, eng_sub, eng_lp;
    float drift_lo, drift_band, drift2_lo, drift2_band, scratch, scratch_to;
    int scratch_n;
    float rough_lp, wind_lp, boost_lo, boost_band;
    uint32_t noise;
    VrMusic music;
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

static inline float
note_hz (float midi)
{
    return 440.0f * powf (2.0f, (midi - 69.0f) / 12.0f);
}

/* a soft bell: a sine with a little of its octave and twelfth, struck */
static inline float
bell (float f, float t, float decay)
{
    if (t < 0.0f)
        return 0.0f;
    return fminf (t / 0.002f, 1.0f) * expf (-t * decay)
           * (sinf (TAU * f * t) + 0.28f * sinf (TAU * f * 2.0f * t) + 0.08f * sinf (TAU * f * 3.0f * t));
}

static float
voice_sample (VrAudio *a, Voice *v)
{
    float t = v->t, s = 0.0f, dt = 1.0f / RATE;
    float k = v->strength;
    switch (v->sound) {
    case VR_SND_PIN: {
        /* the pin pulled out of the paper (a pop falling in pitch), then a bell's two notes in the music's key: its
         * root and its fifth, high */
        float pop = 0.0f;
        if (t < 0.06f) {
            v->phase += (620.0f - 4200.0f * t) * dt;
            pop = 0.32f * sinf (TAU * v->phase) * expf (-t * 60.0f);
        }
        float root = note_hz (v->key + 36.0f), fifth = note_hz (v->key + 43.0f);
        s = pop + 0.17f * bell (root, t - 0.045f, 6.0f) + 0.17f * bell (fifth, t - 0.13f, 4.5f);
        if (t > 1.4f)
            v->on = false;
        break;
    }
    case VR_SND_FINISH: {
        /* the key's chord, rising, the octave held */
        float third = v->minor ? 3.0f : 4.0f;
        const float steps[4] = { 0.0f, third, 7.0f, 12.0f };
        for (int i = 0; i < 4; i++)
            s += 0.13f * bell (note_hz (v->key + 24.0f + steps[i]), t - 0.11f * (float) i, i == 3 ? 1.6f : 4.5f);
        if (t > 2.6f)
            v->on = false;
        break;
    }
    case VR_SND_BOOST: {
        /* a whoosh, and a chime rising through the key's chord */
        float f = 350.0f + 2600.0f * fminf (t / 0.55f, 1.0f);
        float env = fminf (t / 0.04f, 1.0f) * expf (-t * 2.4f);
        s = 0.42f * env * svf (noise (a), f, 0.35f, &v->bp_lo, &v->bp_band);
        float third = v->minor ? 3.0f : 4.0f;
        const float steps[3] = { 0.0f, third, 7.0f };
        for (int i = 0; i < 3; i++)
            s += 0.08f * bell (note_hz (v->key + 31.0f + steps[i]), t - 0.055f * (float) i, 7.0f);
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
    case VR_SND_BUMP: {
        /* a knock on wood: two of a block's modes, rung by a click */
        float click = t < 0.003f ? noise (a) * (1.0f - t / 0.003f) : 0.0f;
        s = (0.3f * sinf (TAU * 185.0f * t) * expf (-t * 38.0f) + 0.16f * sinf (TAU * 540.0f * t) * expf (-t * 70.0f)
             + 0.07f * sinf (TAU * 1270.0f * t) * expf (-t * 120.0f) + 0.35f * click)
            * (0.35f + 0.65f * k);
        if (t > 0.3f)
            v->on = false;
        break;
    }
    case VR_SND_LAND: {
        /* a cardboard thud: a low knock, and the paper's slap */
        v->phase += TAU * 62.0f * (1.0f - 0.4f * fminf (t / 0.15f, 1.0f)) * dt;
        v->lp = smooth_to (v->lp, noise (a), 0.25f);
        s = (0.42f * sinf (v->phase) * expf (-t * 16.0f) + 0.5f * v->lp * expf (-t * 45.0f)) * (0.35f + 0.65f * k);
        if (t > 0.4f)
            v->on = false;
        break;
    }
    case VR_SND_JUMP: {
        /* off the ramp: a paper flap's flup, a soft rising puff */
        float env = fminf (t / 0.015f, 1.0f) * expf (-t * 14.0f);
        float f = 500.0f + 1400.0f * fminf (t / 0.12f, 1.0f);
        s = 0.55f * env * svf (noise (a), f, 0.7f, &v->bp_lo, &v->bp_band);
        v->phase += (170.0f + 160.0f * fminf (t / 0.1f, 1.0f)) * dt;
        s += 0.12f * env * sinf (TAU * v->phase);
        if (t > 0.35f)
            v->on = false;
        break;
    }
    case VR_SND_SPLASH: {
        float env = fminf (t / 0.02f, 1.0f) * expf (-t * 4.0f) * (0.8f + 0.2f * sinf (TAU * 13.0f * t));
        v->lp = smooth_to (v->lp, noise (a), 0.12f);
        s = 0.9f * env * v->lp + 0.15f * env * svf (noise (a), 1800.0f, 0.6f, &v->bp_lo, &v->bp_band);
        /* and the drops coming down: small blips, each a pitch of its own */
        if (t >= v->next_drop && t < 0.7f) {
            v->phase2 = 1200.0f + 1300.0f * fabsf (noise (a));
            v->phase3 = 0.0f;
            v->phase = t;
            v->next_drop = t + 0.04f + 0.09f * fabsf (noise (a));
        }
        float td = t - v->phase;
        if (v->phase2 > 0.0f && td < 0.03f) {
            v->phase3 += (v->phase2 + 1800.0f * td) * dt;
            s += 0.07f * sinf (TAU * v->phase3) * expf (-td * 140.0f) * (1.0f - t / 0.7f);
        }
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

/* a one-shot into a free voice, else the oldest one's, in the music's key as it is now */
static void
start_voice (VrAudio *a, const Shot *shot)
{
    int pick = 0;
    float oldest = -1.0f;
    for (int k = 0; k < VOICES; k++) {
        if (!a->voices[k].on) {
            pick = k;
            break;
        }
        if (a->voices[k].t > oldest) {
            oldest = a->voices[k].t;
            pick = k;
        }
    }
    a->voices[pick] = (Voice) { .sound = shot->sound, .strength = shot->strength, .on = true,
                                .key = (float) vr_music_root (&a->music), .minor = vr_music_minor (&a->music) };
}

/* what the main thread handed over since the last cycle: the newest state, and the one-shots asked for */
static void
take_handover (VrAudio *a)
{
    if (atomic_load_explicit (&a->middle, memory_order_relaxed) & FRESH)
        a->front = atomic_exchange_explicit (&a->middle, a->front, memory_order_acq_rel) & ~FRESH;
    uint32_t tail = atomic_load_explicit (&a->shot_tail, memory_order_relaxed);
    uint32_t head = atomic_load_explicit (&a->shot_head, memory_order_acquire);
    if (tail == head)
        return;
    gint64 now = g_get_monotonic_time ();
    for (; tail != head; tail++) {
        const Shot *shot = &a->shots[tail % SHOTS];
        if (now - shot->at <= SHOT_STALE)
            start_voice (a, shot);
    }
    atomic_store_explicit (&a->shot_tail, tail, memory_order_release);
}

static void
fill (VrAudio *a, float *out, uint32_t frames)
{
    take_handover (a);
    const VrAudioState *w = &a->slots[a->front];
    const float r = 0.0015f;
    vr_music_want (&a->music, w->music_seed, w->music, w->boosting);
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
            /* a second voice a little sharp: the toy's two tones beating */
            a->eng_phase2 += f * 1.013f / RATE;
            a->eng_phase2 -= floorf (a->eng_phase2);
            a->eng_sub += f * 0.5f / RATE;
            a->eng_sub -= floorf (a->eng_sub);
            float saw = (a->eng_phase + a->eng_phase2) - 1.0f;
            float pulse = a->eng_phase < 0.32f ? 1.0f : -0.45f;
            /* slow, it putters */
            float putt = 1.0f - 0.35f * (1.0f - fminf (a->speed * 4.0f, 1.0f)) * (a->eng_sub < 0.5f ? 1.0f : 0.0f);
            float raw = (0.55f * saw + 0.45f * pulse + 0.35f * sinf (TAU * a->eng_sub)) * putt;
            float cut = 0.04f + 0.12f * a->throttle + 0.05f * a->speed;
            a->eng_lp = smooth_to (a->eng_lp, raw, cut);
            s += a->eng_lp * (0.1f + 0.07f * a->throttle + 0.03f * a->speed) * (1.0f - 0.5f * a->air);
        }
        if (a->drift > 0.002f) {
            /* a felt pen scratching across the paper: a bright rasp in grains, over a softer hiss */
            if (--a->scratch_n <= 0) {
                a->scratch_n = 240 + (int) (fabsf (noise (a)) * 400.0f);
                a->scratch_to = 0.3f + 0.7f * fabsf (noise (a));
            }
            a->scratch = smooth_to (a->scratch, a->scratch_to, 0.02f);
            float n = noise (a);
            float rasp = svf (n, 3200.0f + 600.0f * a->speed, 0.25f, &a->drift_lo, &a->drift_band);
            float hiss = svf (n, 1000.0f + 300.0f * a->speed, 0.6f, &a->drift2_lo, &a->drift2_band);
            s += a->drift * (0.24f * rasp * a->scratch + 0.12f * hiss);
        }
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
        s += 0.5f * vr_music_sample (&a->music);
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

/* where the sound goes is the system's: the default output, a television's HDMI while it is the default, the phone's
 * speaker again when that goes (WirePlumber moves the stream). Only said in the log */
static void
on_state (void *data, enum pw_stream_state old, enum pw_stream_state state, const char *error)
{
    if (state == PW_STREAM_STATE_ERROR || state == PW_STREAM_STATE_STREAMING || old == PW_STREAM_STATE_STREAMING)
        g_message ("sound: %s%s%s", pw_stream_state_as_string (state), error ? ": " : "", error ? error : "");
}

static const struct pw_stream_events events = {
    PW_VERSION_STREAM_EVENTS,
    .state_changed = on_state,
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
    for (int k = 0; k < 3; k++)
        a->slots[k] = (VrAudioState) { .volume = 1.0f, .music = -1 };
    a->back = 0;
    atomic_init (&a->middle, 1);
    a->front = 2;
    atomic_init (&a->shot_head, 0);
    atomic_init (&a->shot_tail, 0);
    vr_music_init (&a->music, RATE);
    a->loop = pw_thread_loop_new ("racer-audio", NULL);
    if (!a->loop || pw_thread_loop_start (a->loop) < 0) {
        if (a->loop)
            pw_thread_loop_destroy (a->loop);
        free (a);
        return NULL;
    }
    pw_thread_loop_lock (a->loop);
    a->stream = pw_stream_new_simple (pw_thread_loop_get_loop (a->loop), "Racer",
                                      pw_properties_new (PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, "Playback",
                                                         PW_KEY_MEDIA_ROLE, "Game", PW_KEY_APP_NAME, "Racer",
                                                         PW_KEY_APP_ID, "vibeos.Racer", PW_KEY_NODE_LATENCY,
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

/* the main thread's: neither waits for the stream's thread nor takes a lock */
void
vr_audio_set (VrAudio *a, const VrAudioState *state)
{
    if (!a)
        return;
    a->slots[a->back] = *state;
    a->back = atomic_exchange_explicit (&a->middle, a->back | FRESH, memory_order_acq_rel) & ~FRESH;
}

/* a one-shot, started at the stream's next cycle; left out when SHOTS are already waiting (a stream not running) */
void
vr_audio_play (VrAudio *a, VrSound sound, float strength)
{
    if (!a)
        return;
    uint32_t head = atomic_load_explicit (&a->shot_head, memory_order_relaxed);
    uint32_t tail = atomic_load_explicit (&a->shot_tail, memory_order_acquire);
    if (head - tail >= SHOTS)
        return;
    a->shots[head % SHOTS] = (Shot) { .sound = sound, .strength = strength, .at = g_get_monotonic_time () };
    atomic_store_explicit (&a->shot_head, head + 1, memory_order_release);
}
