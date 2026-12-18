/* One connection with a car's head unit, from the version exchange to the end: TLS, service discovery, the channels
 * Car uses, media flow control, input, sensors and pings. The transport is a GIOStream (a TCP connection, or the
 * USB accessory's endpoints); everything runs on the thread-default main context the session was made on.
 *
 * What Car draws and encodes is the caller's (car-app.c): the session says when video can start and at what size,
 * when it can take the next frame, and what the car's touches and keys are. */
#pragma once

#include "car-log.h"
#include "car-msg.h"

#include <gio/gio.h>
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    CAR_STATE_VERSION,         /* waiting for the head unit's version */
    CAR_STATE_HANDSHAKE,       /* TLS */
    CAR_STATE_AUTH,            /* TLS done, waiting for the head unit to accept the phone */
    CAR_STATE_DISCOVERY,       /* waiting for the head unit's services */
    CAR_STATE_RUNNING,
    CAR_STATE_ENDED,
} CarState;

typedef enum {
    CAR_END_NONE,
    CAR_END_BYE,               /* the car or the phone ended it */
    CAR_END_DISCONNECTED,      /* the link went: the cable, the Wi-Fi */
    CAR_END_CERT_REFUSED,      /* the car only accepts phones with Google's certificate */
    CAR_END_VERSION,           /* a protocol version Car does not speak */
    CAR_END_PROTOCOL,          /* something Car could not follow */
    CAR_END_NO_SCREEN,         /* the car offers no screen Car can use */
    CAR_END_PHONE,             /* a failure on the phone (TLS setup, the encoder) */
} CarEnd;

/* a plain message for the user, translated */
const char *car_end_message (CarEnd end);
const char *car_state_name (CarState state);

typedef struct {
    int width, height;         /* the encoded picture */
    int margin_width, margin_height;   /* the head unit crops these: the visible picture is the size minus them */
    int density;               /* dpi, 160 if the head unit does not say */
    int max_fps;               /* what Car sends at most */
    int touch_width, touch_height;     /* the touch coordinates' range, the visible size if not given */
} CarVideoSetup;

typedef struct {
    void (*state_changed) (void *user, CarState state);
    void (*head_unit) (void *user, const CarHeadUnit *hu);
    /* video can start: draw at this size; the next frame is asked for with video_ready */
    void (*video_start) (void *user, const CarVideoSetup *setup);
    /* the session can take a frame now (flow control has room) */
    void (*video_ready) (void *user);
    /* projected: the phone's picture is on the car's screen; when it comes back, a key frame is needed */
    void (*video_focus) (void *user, bool projected);
    void (*input) (void *user, const CarInput *input);
    void (*driving) (void *user, int driving_status, int night);
    /* the car's microphone: a piece of its sound (16-bit, at car_session_mic_format's rate); open says whether the
     * car opened it (asked by car_session_mic) or closed it */
    void (*mic_data) (void *user, const uint8_t *pcm, size_t len);
    void (*mic_state) (void *user, bool open);
    /* an audio channel or the microphone is ready: car_session_audio_format and car_session_mic_format answer */
    void (*audio_ready) (void *user);
    /* the end, and why; detail is for the log (English) */
    void (*ended) (void *user, CarEnd end, const char *detail);
} CarSessionCallbacks;

typedef struct _CarSession CarSession;

/* identity_dir: where the phone's certificate is (made there the first time) */
CarSession *car_session_new (GIOStream *stream, const char *transport, const char *identity_dir, CarLog *log,
                             const CarSessionCallbacks *callbacks, void *user);
/* ends the session if it is not over, without calling back */
void car_session_free (CarSession *session);

/* the phone's icon in PNG at 32, 64 and 128 pixels, for the car's screen; before start */
void car_session_set_icons (CarSession *session, GBytes *small, GBytes *medium, GBytes *large);

void car_session_start (CarSession *session);
/* ask the head unit to end, then close; ended is called */
void car_session_stop (CarSession *session);

CarState car_session_get_state (CarSession *session);

/* the car's own screens back on its display (the car screen's Exit); the car can project the phone again when it is
 * asked to (its own icon for the phone) */
void car_session_show_native (CarSession *session);

/* ---- video ---- */

/* the video channel is started, projected and has room for a frame */
bool car_session_video_can_send (CarSession *session);
/* One H.264 access unit, Annex B. Its SPS and PPS go as the codec's configuration when they change; the rest as a
 * frame with its time. */
void car_session_send_video (CarSession *session, const uint8_t *au, size_t len, int64_t time_us);

/* ---- audio ---- */

/* The audio sink of a stream (CAR_AUDIO_*): true if the head unit has one and it is ready, with its format. */
bool car_session_audio_format (CarSession *session, int stream, int *rate, int *channels);
/* Play 16-bit PCM in the stream's format: audio focus is asked for, the stream started, the sound sent at its pace,
 * then stopped and the focus given back. */
void car_session_play_pcm (CarSession *session, int stream, GBytes *pcm);

/* the car's microphone, if it has one ready: its rate and channels */
bool car_session_mic_format (CarSession *session, int *rate, int *channels);
/* the car's microphone opened (its sound comes by mic_data) or closed */
void car_session_mic (CarSession *session, bool open);
