/* vr-music: the music, made from a seed as it plays (vr-music.h). */
#include "vr-music.h"

#include <math.h>
#include <string.h>

#define PI 3.14159265f

/* sin (2π p) for a phase in turns, cheap and within 0.1%: a parabola, bent once more */
static inline float
sin01 (float p)
{
    float x = p - floorf (p);
    x = x < 0.5f ? x : x - 1.0f;
    float y = 8.0f * x - 16.0f * x * fabsf (x);
    return 0.775f * y + 0.225f * y * fabsf (y);
}

static inline float
midi_hz (float n)
{
    return 440.0f * powf (2.0f, (n - 69.0f) / 12.0f);
}

static uint32_t
rnd (VrMusic *m)
{
    uint32_t x = m->rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    m->rng = x;
    return x;
}

static int
pick (VrMusic *m, int n)
{
    return (int) (rnd (m) % (uint32_t) n);
}

static float
noise (VrMusic *m)
{
    uint32_t x = m->noise;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    m->noise = x;
    return (float) (int32_t) x * (1.0f / 2147483648.0f);
}

/* ---- a piece from a seed ---- */

static const int modes[4][7] = {
    { 0, 2, 4, 5, 7, 9, 11 },           /* major */
    { 0, 2, 4, 5, 7, 9, 10 },           /* mixolydian */
    { 0, 2, 3, 5, 7, 9, 10 },           /* dorian */
    { 0, 2, 3, 5, 7, 8, 10 },           /* minor */
};

/* four chords a loop, as degrees of the mode; each list keeps to the chords its mode has whole (no diminished one) */
static const int progs[4][5][4] = {
    { { 0, 5, 3, 4 }, { 0, 4, 5, 3 }, { 1, 4, 0, 5 }, { 3, 0, 4, 5 }, { 0, 3, 1, 4 } },
    { { 0, 6, 3, 0 }, { 0, 3, 6, 3 }, { 0, 4, 3, 0 }, { 0, 6, 4, 3 }, { 3, 6, 0, 0 } },
    { { 0, 3, 0, 6 }, { 0, 6, 3, 0 }, { 0, 2, 3, 6 }, { 0, 3, 4, 3 }, { 1, 0, 3, 6 } },
    { { 0, 5, 2, 6 }, { 0, 3, 6, 2 }, { 0, 5, 6, 0 }, { 0, 6, 5, 6 }, { 3, 6, 0, 5 } },
};

#define B(s) (1u << (s))
static const uint16_t piano_masks[5] = {
    B (0) | B (6) | B (10),
    B (0) | B (3) | B (8) | B (11),
    B (2) | B (6) | B (10) | B (14),
    B (0) | B (7) | B (12),
    B (0) | B (4) | B (8) | B (12) | B (14),
};
static const uint16_t bass_masks[4] = {
    B (0) | B (8),
    B (0) | B (6) | B (8) | B (14),
    B (0) | B (10),
    B (0) | B (3) | B (8) | B (11),
};
static const uint16_t kick_masks[3] = {
    B (0) | B (8),
    B (0) | B (8) | B (10),
    B (0) | B (7) | B (8),
};

static void
compose (VrMusic *m, uint64_t seed)
{
    m->seed = seed;
    m->rng = (uint32_t) (seed ^ (seed >> 32)) * 2654435761u + 0x6d2b79f5u;
    if (!m->rng)
        m->rng = 1;
    for (int i = 0; i < 4; i++)
        rnd (m);
    int r = pick (m, 10);
    int mode = r < 4 ? 0 : r < 6 ? 1 : r < 8 ? 2 : 3;
    memcpy (m->scale, modes[mode], sizeof m->scale);
    memcpy (m->prog, progs[mode][pick (m, 5)], sizeof m->prog);
    m->root = 40 + pick (m, 8);
    m->bpm = 84.0f + (float) pick (m, 27);
    m->swing = 0.5f + 0.03f * (float) pick (m, 5);
    m->piano_mask = piano_masks[pick (m, 5)];
    m->bass_mask = bass_masks[pick (m, 4)];
    m->kick_mask = kick_masks[pick (m, 3)];
    m->bass_shape = pick (m, 3);
    m->pos = 0.0;
    m->step = -1;
    memset (m->voicing, 0, sizeof m->voicing);
    memset (m->piano, 0, sizeof m->piano);
    m->bass.on = false;
    m->kick.on = m->snare.on = m->hat.on = false;
    m->playing = true;
}

void
vr_music_init (VrMusic *m, int rate)
{
    memset (m, 0, sizeof *m);
    m->rate = rate;
    m->want_level = -1;
    m->noise = 0x2545f491u;
    m->cut = 2600.0f;
    float dt = 1.0f / (float) rate;
    m->k_piano = expf (-2.6f * dt);
    m->k_index = expf (-7.0f * dt);
    m->k_tine = expf (-28.0f * dt);
    m->k_bass_fast = expf (-5.0f * dt);
    m->k_bass_slow = expf (-0.6f * dt);
    m->k_kick = expf (-11.0f * dt);
    m->k_kick_pitch = expf (-30.0f * dt);
    m->k_snare = expf (-9.0f * dt);
    m->k_hat = expf (-55.0f * dt);
}

void
vr_music_want (VrMusic *m, uint64_t seed, int level, bool boost)
{
    m->want_seed = seed;
    m->want_level = level;
    m->boost = boost;
}

int
vr_music_root (const VrMusic *m)
{
    return m->playing ? m->root : 43;
}

bool
vr_music_minor (const VrMusic *m)
{
    return m->playing && m->scale[2] == 3;
}

float
vr_music_bpm (const VrMusic *m)
{
    return m->bpm;
}

/* ---- the band ---- */

/* a degree of the mode as semitones over the root, octaves and all */
static int
degree (const VrMusic *m, int d)
{
    return m->scale[d % 7] + 12 * (d / 7);
}

static void
piano_note (VrMusic *m, float midi, float amp)
{
    int k = 0;
    float oldest = -1.0f;
    for (int i = 0; i < VR_MUSIC_VOICES; i++) {
        if (!m->piano[i].on) {
            k = i;
            break;
        }
        if (m->piano[i].t > oldest) {
            oldest = m->piano[i].t;
            k = i;
        }
    }
    m->piano[k] = (VrMusicNote) { midi_hz (midi), 0.0f, amp, 1.0f, 1.0f, 1.0f, true };
}

/* the chord on the piano, near the last one: each of its four notes (a seventh chord) in the middle of the keyboard */
static void
voice_chord (VrMusic *m, int d)
{
    for (int k = 0; k < 4; k++) {
        int n = m->root + 12 + degree (m, d + 2 * k);
        while (n < 56)
            n += 12;
        while (n > 70)
            n -= 12;
        m->voicing[k] = n;
    }
}

static void
hit (VrMusicHit *h, float amp)
{
    h->t = 0.0f;
    h->amp = amp;
    h->d1 = h->d2 = 1.0f;
    h->phase = 0.0f;
    h->on = true;
}

/* where a sixteenth starts, swung: the second of each pair late */
static double
step_at (const VrMusic *m, int step)
{
    double len = (double) m->rate * 60.0 / m->bpm / 4.0;
    return (double) (step / 2) * 2.0 * len + (step % 2 ? 2.0 * len * m->swing : 0.0);
}

static void
play_step (VrMusic *m, int step, int level)
{
    int s = step % 16, bar = step / 16;
    int chord = m->prog[bar % 4], next = m->prog[(bar + 1) % 4];
    if (s == 0)
        voice_chord (m, chord);
    float vel = 0.85f + 0.3f * (float) pick (m, 100) / 100.0f;
    if (m->piano_mask & B (s)) {
        for (int k = 0; k < 4; k++)
            piano_note (m, (float) m->voicing[k], (k == 3 ? 0.035f : 0.05f) * vel);
    }
    if (m->bass_mask & B (s)) {
        int n = m->root + degree (m, chord);
        if (m->bass_shape >= 1 && s >= 6 && s < 12)
            n = m->root + degree (m, chord + 4);
        /* a walk into the next chord on the bar's last note */
        if (m->bass_shape == 2 && s >= 12)
            n = m->root + degree (m, next) - 1;
        while (n > m->root + 12)
            n -= 12;
        m->bass = (VrMusicNote) { midi_hz ((float) n), 0.0f, 0.24f * vel, 1.0f, 1.0f, 1.0f, true };
    }
    if (level >= 1) {
        if (m->kick_mask & B (s))
            hit (&m->kick, 0.5f);
        if (s == 4 || s == 12)
            hit (&m->snare, 0.2f);
        if (level == 2 && s == 15)
            hit (&m->snare, 0.07f);
    }
    bool sixteenths = level == 2;
    if (sixteenths || s % 2 == 0) {
        float accent = s % 4 == 0 ? 1.0f : 0.7f;
        hit (&m->hat, (level == 0 ? 0.022f : 0.05f) * accent * vel);
    }
}

static float
band (VrMusic *m, float dt)
{
    float out = 0.0f;
    /* the electric piano: a sine bent by another at its own pitch, the bend fading fast; a tine's ping on top */
    for (int i = 0; i < VR_MUSIC_VOICES; i++) {
        VrMusicNote *n = &m->piano[i];
        if (!n->on)
            continue;
        float t = n->t;
        float env = fminf (t / 0.003f, 1.0f) * n->d1;
        float index = 0.26f * n->d2 + 0.05f;
        float ph = n->freq * t;
        float car = sin01 (ph + index * sin01 (ph));
        float tine = 0.22f * sin01 (ph * 4.0f) * n->d3;
        out += n->amp * env * (car + tine);
        n->d1 *= m->k_piano;
        n->d2 *= m->k_index;
        n->d3 *= m->k_tine;
        n->t += dt;
        if (n->t > 1.8f)
            n->on = false;
    }
    /* the bass: round, a little of its octave, held till the next */
    if (m->bass.on) {
        VrMusicNote *b = &m->bass;
        float env = fminf (b->t / 0.012f, 1.0f) * (0.5f + 0.5f * b->d1) * b->d2;
        b->d1 *= m->k_bass_fast;
        b->d2 *= m->k_bass_slow;
        m->bass_level += (b->amp * env - m->bass_level) * 0.004f;
        m->bass_phase += b->freq * dt;
        m->bass_phase -= floorf (m->bass_phase);
        out += m->bass_level * (sin01 (m->bass_phase) + 0.22f * sin01 (2.0f * m->bass_phase));
        b->t += dt;
    }
    /* the kick: a soft thump, falling in pitch */
    if (m->kick.on) {
        VrMusicHit *h = &m->kick;
        h->phase += (48.0f + 70.0f * h->d2) * dt;
        out += h->amp * h->d1 * sin01 (h->phase);
        h->d1 *= m->k_kick;
        h->d2 *= m->k_kick_pitch;
        h->t += dt;
        if (h->t > 0.5f)
            h->on = false;
    }
    /* the brush: a swish of noise, rising and falling */
    if (m->snare.on) {
        VrMusicHit *h = &m->snare;
        float f = 2.0f * sinf (PI * 2600.0f / (float) m->rate);
        float hi = noise (m) - h->lo - 1.1f * h->band;
        h->band += f * hi;
        h->lo += f * h->band;
        float env = fminf (h->t / 0.014f, 1.0f) * h->d1;
        h->d1 *= m->k_snare;
        out += h->amp * env * h->band;
        h->t += dt;
        if (h->t > 0.45f)
            h->on = false;
    }
    /* the hats: a tick of high noise */
    if (m->hat.on) {
        VrMusicHit *h = &m->hat;
        float n = noise (m);
        m->hat_lp += (n - m->hat_lp) * 0.35f;
        out += h->amp * h->d1 * (n - m->hat_lp);
        h->d1 *= m->k_hat;
        h->t += dt;
        if (h->t > 0.15f)
            h->on = false;
    }
    return out;
}

float
vr_music_sample (VrMusic *m)
{
    float dt = 1.0f / (float) m->rate;
    int level = m->want_level;
    bool change = !m->playing || m->want_seed != m->seed;
    float target = level < 0 || change ? 0.0f : level == 0 ? 0.7f : level == 3 ? 0.35f : 1.0f;
    m->gain += (target - m->gain) * 0.00006f;
    if (change && m->gain < 0.002f) {
        if (level < 0)
            return 0.0f;
        compose (m, m->want_seed);
        change = false;
    }
    if (!m->playing || (level < 0 && m->gain < 0.002f))
        return 0.0f;

    /* the sixteenths due */
    while (m->pos >= step_at (m, m->step + 1)) {
        m->step++;
        play_step (m, m->step, level < 0 ? 1 : level);
    }
    m->pos += 1.0;

    float s = band (m, dt);
    /* the bus: a little muffled; a boost opens it, a pause closes it */
    float cut = level == 3 ? 650.0f : m->boost ? 11000.0f : 2600.0f;
    if (fabsf (cut - m->cut) > 1.0f || m->cut_a == 0.0f) {
        m->cut += (cut - m->cut) * 0.0004f;
        m->cut_a = 1.0f - expf (-2.0f * PI * m->cut / (float) m->rate);
    }
    float a = m->cut_a;
    m->lp1 += (s - m->lp1) * a;
    m->lp2 += (m->lp1 - m->lp2) * a;
    return m->lp2 * m->gain;
}
