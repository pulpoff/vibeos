/* The messages' bodies (car-proto.h): built for sending and read when they come, without their u16 id. */
#pragma once

#include "car-proto.h"

#include <glib.h>
#include <stdbool.h>
#include <stdint.h>

/* ---- what the head unit offers ---- */

typedef struct {
    int resolution;        /* CAR_RES_* */
    int width, height;     /* from it; 0 if the code is unknown */
    int frame_rate_code;
    int margin_width, margin_height;
    int density;           /* dpi; 0 if not given */
    int codec;             /* CAR_CODEC_H264_BP if not given */
} CarVideoConfig;

typedef struct {
    int rate, bits, channels;
} CarAudioConfig;

typedef struct {
    uint8_t channel;
    int kind;                  /* CAR_SERVICE_*; 0 if none Car knows */
    /* media sink, media source */
    int codec;
    int audio_stream;          /* CAR_AUDIO_*, 0 for video */
    GArray *audio_configs;     /* CarAudioConfig */
    GArray *video_configs;     /* CarVideoConfig */
    int display_type;
    /* input */
    GArray *keycodes;          /* uint32_t */
    int touch_width, touch_height;
    bool has_touchscreen, has_touchpad;
    /* sensors */
    GArray *sensors;           /* int: CAR_SENSOR_* */
} CarService;

typedef struct {
    GPtrArray *services;       /* CarService */
    /* what the head unit says it is; any may be NULL. No serial number: it is not kept. */
    char *car_make, *car_model, *car_year;
    char *hu_make, *hu_model, *hu_sw_build, *hu_sw_version;
    int driver_position;       /* as sent, -1 if not */
    bool hide_clock;
} CarHeadUnit;

CarHeadUnit *car_head_unit_parse (const uint8_t *body, size_t len, GError **error);
void car_head_unit_free (CarHeadUnit *hu);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (CarHeadUnit, car_head_unit_free)

const char *car_service_kind_name (int kind);
/* the first service of a kind (and for media sinks, an audio stream or 0 for video), or NULL */
CarService *car_head_unit_find (CarHeadUnit *hu, int kind, int audio_stream);
/* one line for the log: the service's kind and what it takes */
char *car_service_describe (const CarService *service);

/* the pixel size of a resolution code, false if Car does not know it */
bool car_resolution_size (int code, int *width, int *height);

/* ---- built for sending: each returns the body ---- */

GByteArray *car_msg_version_response (uint16_t major, uint16_t minor, uint16_t status);
GByteArray *car_msg_discovery_request (const char *label, const char *device_name, GBytes *icon_small,
                                       GBytes *icon_medium, GBytes *icon_large);
GByteArray *car_msg_channel_open_request (int channel);
GByteArray *car_msg_ping (int64_t timestamp);
GByteArray *car_msg_byebye (int reason);
GByteArray *car_msg_empty (void);
GByteArray *car_msg_audio_focus_request (int type);
GByteArray *car_msg_nav_focus (int type);
GByteArray *car_msg_media_setup (int codec);
GByteArray *car_msg_media_start (int session, int config_index);
GByteArray *car_msg_video_focus_request (int mode, int reason);
GByteArray *car_msg_key_binding (const uint32_t *keycodes, size_t n);
GByteArray *car_msg_sensor_request (int type, int64_t min_period_ms);
GByteArray *car_msg_mic_request (bool open, int max_unacked);
GByteArray *car_msg_media_ack (int session, int count);

/* ---- read when they come ---- */

/* version request: false if it is not 4 bytes */
bool car_msg_read_version (const uint8_t *body, size_t len, uint16_t *major, uint16_t *minor);
/* any message whose field 1 is a varint (status, type, reason, timestamp): the value, or fallback */
int64_t car_msg_read_field1 (const uint8_t *body, size_t len, int64_t fallback);

typedef struct {
    int status;
    int max_unacked;           /* 1 if not given */
    GArray *indices;           /* uint32_t: the configurations the head unit prefers, best first */
} CarMediaConfig;

bool car_msg_read_media_config (const uint8_t *body, size_t len, CarMediaConfig *config);
void car_media_config_clear (CarMediaConfig *config);

/* media ack: the session and how many frames (1 if not given) */
void car_msg_read_ack (const uint8_t *body, size_t len, int *session, int *count);

typedef struct {
    int x, y, id;
} CarPointer;

typedef struct {
    uint64_t timestamp;
    bool has_touch;
    int action, action_index;
    int n_pointers;
    CarPointer pointers[10];
    int n_keys;
    struct {
        uint32_t keycode;
        bool down, long_press;
    } keys[8];
    int n_rotary;
    struct {
        uint32_t keycode;
        int delta;
    } rotary[4];
} CarInput;

bool car_msg_read_input (const uint8_t *body, size_t len, CarInput *input);

/* a sensor batch: the driving status and night mode if they are in it (-1 if not). Nothing else is read here:
 * location and the car's other values go to their users without being kept. */
void car_msg_read_sensors (const uint8_t *body, size_t len, int *driving_status, int *night);
