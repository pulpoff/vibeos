/* vr-music: the music, made as it plays from the map's seed: no recordings, no tunes of anyone's. The seed picks a
 * key and a mode, a tempo between 84 and 110 beats a minute, a loop of four chords and the patterns the band plays
 * them in: an electric piano comping the chords, a round sine bass, and brushed drums (a soft kick, a brush on two
 * and four, hats).
 *
 *   level 0   the menu: piano and bass, hats only
 *   level 1   the race: the whole band, drums from the start
 *   level 2   the last stretch: the hats in sixteenths, a ghost note on the snare
 *   level 3   paused: quiet, behind a closed filter
 *
 * The music bus is a little muffled; a boost opens it up. Another seed fades the old piece out and starts the new one.
 * It runs on the sound's thread (vr-audio.c), a sample at a time; nothing here allocates or locks. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define VR_MUSIC_VOICES 10

typedef struct {
    float freq, t, amp;
    float d1, d2, d3;                   /* its decays, multiplied down each sample */
    bool on;
} VrMusicNote;

typedef struct {
    float t, amp;
    float d1, d2;                       /* decays */
    float lo, band;                     /* a filter's state */
    float phase;
    bool on;
} VrMusicHit;

typedef struct {
    int rate;
    /* what is wanted (set between samples) */
    uint64_t want_seed;
    int want_level;                     /* -1 silent */
    bool boost;

    /* the piece */
    uint64_t seed;
    bool playing;
    int root;                           /* the key's root, MIDI */
    int scale[7];
    int prog[4];                        /* the loop's chords, as scale degrees */
    float bpm;
    float swing;                        /* 0.5 straight .. 0.62 */
    uint16_t piano_mask, bass_mask, kick_mask;
    int bass_shape;                     /* which notes of the chord the bass walks */
    uint32_t rng;

    /* where it is */
    double pos;                         /* samples since the piece began */
    int step;                           /* the sixteenth last started */
    int voicing[4];                     /* the piano's chord, MIDI */

    /* the band */
    VrMusicNote piano[VR_MUSIC_VOICES];
    VrMusicNote bass;
    float bass_phase, bass_level;
    VrMusicHit kick, snare, hat;

    /* each sample's decay factors: exp (-rate * dt) */
    float k_piano, k_index, k_tine, k_bass_fast, k_bass_slow, k_kick, k_kick_pitch, k_snare, k_hat;
    /* the mix */
    float gain, level_gain, cut, cut_a, lp1, lp2;
    float hat_lp;
    uint32_t noise;
} VrMusic;

void  vr_music_init   (VrMusic *m, int rate);
/* what to play: `seed` the piece, `level` as above (-1: fade to silence) */
void  vr_music_want   (VrMusic *m, uint64_t seed, int level, bool boost);
float vr_music_sample (VrMusic *m);
/* the piece's key, for the chimes to be in it: the root as MIDI, and whether the mode is minor (a minor third) */
int   vr_music_root   (const VrMusic *m);
bool  vr_music_minor  (const VrMusic *m);
/* the piece's tempo, for the tests */
float vr_music_bpm    (const VrMusic *m);
