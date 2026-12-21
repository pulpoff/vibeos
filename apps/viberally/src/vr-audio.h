/* vr-audio: the game's sounds, all made as they play: no recordings. A PipeWire stream of its own on its own
 * thread (as the Car app's car-audio.c), media.role Game.
 *
 * What runs all the time follows the player's car: the engine's buzz (its pitch the speed, its brightness the
 * gas), tyres hissing in a drift, gravel off the road, the wind in a jump. The rest are short one-shots: a pin's
 * chime, the countdown's beeps, a boost's whoosh, a drop filling, bumps, landings, splashes.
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
    float volume;                       /* 0 .. 1: the whole */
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
} VrSound;

VrAudio *vr_audio_new  (void);
void     vr_audio_free (VrAudio *audio);
void     vr_audio_set  (VrAudio *audio, const VrAudioState *state);
/* strength: 0 .. 1 */
void     vr_audio_play (VrAudio *audio, VrSound sound, float strength);
