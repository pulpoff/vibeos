/* The car's sound on the phone's side: while a car is connected, the phone has two more audio devices, in PipeWire.
 *
 *   "Car", a sink: what the phone plays (music, Navi's voice, Vibe's, a call's other side) goes to the car's speakers
 *   through its media channel. Sound only: stretches of silence are not sent, so that the car's own sources (its
 *   radio) have its speakers back between them.
 *   "Car microphone", a source: the car's microphone, opened only while something records from it (Vibe listening).
 *
 * Both are the session's defaults while they are there, by their priority, as a headset's are; they go with the car.
 * Their format is the car's: PipeWire converts. Everything here is called on the main thread; the callbacks come on
 * it too. */
#pragma once

#include <glib.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    /* sound played into "Car", in the sink's format, in pieces of about 64 ms */
    void (*play) (void *user, GBytes *pcm);
    /* something started or stopped recording from "Car microphone" */
    void (*mic_wanted) (void *user, bool wanted);
} CarAudioCallbacks;

typedef struct _CarAudio CarAudio;

/* NULL if PipeWire is not there */
CarAudio *car_audio_new (const CarAudioCallbacks *callbacks, void *user);
void car_audio_free (CarAudio *audio);

/* "Car", 16-bit at the car's media rate and channels; TRUE if it was made now (once only) */
bool car_audio_add_sink (CarAudio *audio, int rate, int channels);
/* "Car microphone", 16-bit at the car's microphone's; TRUE if it was made now (once only) */
bool car_audio_add_mic (CarAudio *audio, int rate, int channels);
/* the car's microphone's sound, for "Car microphone" */
void car_audio_mic_data (CarAudio *audio, const uint8_t *pcm, size_t len);
