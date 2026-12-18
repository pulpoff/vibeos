/* The car's sound on the phone's side: while a car is connected, the phone has two more audio devices, in PipeWire.
 *
 *   "Car", a sink: what the phone plays (music, a call's other side) goes to the car's speakers through its media
 *   channel. Sound only: stretches of silence are not sent, so that the car's own sources (its radio) have its
 *   speakers back between them.
 *   "Car (directions)", a sink: Navi's directions and Vibe's voice, moved there by their media.role (Navigation,
 *   Assistant) as they start, go through the car's guidance channel; the car ducks its other sound under it.
 *   "Car microphone", a source: the car's microphone, opened only while something records from it (Vibe listening).
 *
 * Both are the session's defaults while they are there, by their priority, as a headset's are; they go with the car.
 * Their format is the car's: PipeWire converts. Everything here is called on the main thread; the callbacks come on
 * it too. */
#pragma once

#include <glib.h>
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    CAR_SINK_MEDIA,                /* "Car": music, the call, everything else; the car's media channel */
    CAR_SINK_GUIDANCE,             /* "Car (directions)": Navi's directions and Vibe's voice (media.role Navigation,
                                    * Assistant); the car's guidance channel, under which the car ducks the rest */
} CarSink;

typedef struct {
    /* sound played into a sink, in its format, in pieces of about 64 ms */
    void (*play) (void *user, CarSink sink, GBytes *pcm);
    /* something started or stopped recording from "Car microphone" */
    void (*mic_wanted) (void *user, bool wanted);
} CarAudioCallbacks;

typedef struct _CarAudio CarAudio;

/* NULL if PipeWire is not there */
CarAudio *car_audio_new (const CarAudioCallbacks *callbacks, void *user);
void car_audio_free (CarAudio *audio);

/* a sink, 16-bit at the car's channel's rate and channels; TRUE if it was made now (once each). "Car" is the
 * session's default while it is there; the streams of the guidance sink's roles go to it by themselves */
bool car_audio_add_sink (CarAudio *audio, CarSink sink, int rate, int channels);
/* "Car microphone", 16-bit at the car's microphone's; TRUE if it was made now (once only) */
bool car_audio_add_mic (CarAudio *audio, int rate, int channels);
/* the car's microphone's sound, for "Car microphone" */
void car_audio_mic_data (CarAudio *audio, const uint8_t *pcm, size_t len);
