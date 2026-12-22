/* vr-audio: the game's sounds, all made as they play: no recordings. A PipeWire stream of its own on its own
 * thread (as the Car app's car-audio.c), media.role Game.
 *
 * What runs all the time follows the player's car: a toy engine's two tones (their pitch the speed, their brightness
 * the gas), a felt pen scratching in a drift, gravel off the road, the wind in a jump; and the music (vr-music.h),
 * made from the map's seed. The rest are short one-shots: a pin's pop and bell, the countdown's beeps, a boost's
 * whoosh and rising chime, a drop filling, a knock on wood for a bump, a paper flap off a ramp, a cardboard landing,
 * splashes with their drops. The chimes are in the music's key.
 *
 * Without PipeWire it is silent and nothing else changes. */
#pragma once

#include <stdbool.h>

typedef struct VrAudio VrAudio;

typedef struct {
    bool engine;                        /* a car to hear */
    float speed;                        /* 0 .. 1 of its top speed */
    float throttle;                     /* 0 .. 1 */
    float drift;                        /* 0 .. 1: the slide's loudness */
    float rough;                        /* 0 .. 1: off the road (meadow, sand), at speed */
    bool boosting;
    bool airborne;
    float volume;                       /* 0 .. 1: the car's sounds and the one-shots */
    unsigned long long music_seed;      /* the piece: the map's seed */
    int music;                          /* vr-music.h's level: 0 menu, 1 race, 2 last stretch, 3 paused; -1 none */
} VrAudioState;

typedef enum {
    VR_SND_PIN,
    VR_SND_FINISH,
    VR_SND_BOOST,
    VR_SND_DROP,
    VR_SND_BUMP,
    VR_SND_LAND,
    VR_SND_SPLASH,
    VR_SND_COUNT,
    VR_SND_GO,
    VR_SND_RESET,
    VR_SND_CLICK,
    VR_SND_JUMP,
} VrSound;

VrAudio *vr_audio_new  (void);
void     vr_audio_free (VrAudio *audio);
void     vr_audio_set  (VrAudio *audio, const VrAudioState *state);
/* strength: 0 .. 1 */
void     vr_audio_play (VrAudio *audio, VrSound sound, float strength);
