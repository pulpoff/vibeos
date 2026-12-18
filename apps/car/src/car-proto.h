/* The projection protocol a car's head unit (HU) speaks with a phone, as Car implements the phone's side. Written for
 * VibeOS from public protocol facts (the research notes in work/car-research/RESEARCH.md, section 1.1): message ids,
 * field numbers and enum values only, named here in VibeOS's own words. No schema file of another project is used.
 *
 * The session, over USB (Android Open Accessory bulk endpoints) or TCP (wireless, and the desk):
 *
 *   HU -> phone   version request                   (plain)
 *   phone -> HU   version response                  (plain)
 *   HU <-> phone  TLS 1.2 handshake records         (plain frames carrying TLS; the HU is the TLS client)
 *   HU -> phone   auth complete, with a status      (0: the HU accepted the phone's certificate)
 *   phone -> HU   service discovery request         (encrypted from here on)
 *   HU -> phone   service discovery response: the HU's services, each on a channel of its own
 *   phone -> HU   channel open request, per service it uses; HU -> phone: channel open response
 *   then per service: media sinks (video, audio) get setup / config / start and the phone's media, acked by the HU;
 *   the input source sends touches and keys; the sensor source sends what was asked for; pings throughout.
 */
#pragma once

/* ---- framing ---- */

/* Every frame: [channel][flags][u16 BE length]; the first frame of a message cut in several also carries
 * [u32 BE total length of the whole message]. The length is that of the frame's payload as sent (encrypted or
 * not); the total is that of the message before encryption. A message's payload starts with its u16 BE id. */
#define CAR_FRAME_FIRST     0x01
#define CAR_FRAME_LAST      0x02
#define CAR_FRAME_WHOLE     (CAR_FRAME_FIRST | CAR_FRAME_LAST)
#define CAR_FRAME_CONTROL   0x04   /* a channel-control message (channel open) on a service's channel */
#define CAR_FRAME_ENCRYPTED 0x08
/* the most a frame carries before encryption: what the HU-side implementations expect a phone to send */
#define CAR_FRAME_MAX_PLAIN 16128

#define CAR_CHANNEL_CONTROL 0

/* ---- the control channel's messages ---- */

enum {
    CAR_MSG_VERSION_REQUEST = 1,       /* u16 major, u16 minor (not protobuf) */
    CAR_MSG_VERSION_RESPONSE = 2,      /* u16 major, u16 minor, u16 status (not protobuf) */
    CAR_MSG_TLS = 3,                   /* TLS records */
    CAR_MSG_AUTH_COMPLETE = 4,         /* {1: status} */
    CAR_MSG_DISCOVERY_REQUEST = 5,
    CAR_MSG_DISCOVERY_RESPONSE = 6,
    CAR_MSG_CHANNEL_OPEN_REQUEST = 7,  /* {1: priority, 2: service id} */
    CAR_MSG_CHANNEL_OPEN_RESPONSE = 8, /* {1: status} */
    CAR_MSG_CHANNEL_CLOSED = 9,
    CAR_MSG_PING_REQUEST = 11,         /* {1: timestamp} */
    CAR_MSG_PING_RESPONSE = 12,        /* {1: the request's timestamp} */
    CAR_MSG_NAV_FOCUS_REQUEST = 13,    /* {1: type} */
    CAR_MSG_NAV_FOCUS = 14,            /* {1: type} */
    CAR_MSG_BYEBYE_REQUEST = 15,       /* {1: reason} */
    CAR_MSG_BYEBYE_RESPONSE = 16,
    CAR_MSG_VOICE_SESSION = 17,        /* {1: 1 started, 2 ended} */
    CAR_MSG_AUDIO_FOCUS_REQUEST = 18,  /* {1: request type} */
    CAR_MSG_AUDIO_FOCUS = 19,          /* {1: focus state, 2: unsolicited} */
    CAR_MSG_BATTERY_STATUS = 23,
    CAR_MSG_CALL_AVAILABILITY = 24,
    CAR_MSG_DISCOVERY_UPDATE = 26,
    CAR_MSG_UNEXPECTED = 255,
    CAR_MSG_FRAMING_ERROR = 0xffff,
};

/* the version Car answers with: what Google's phone software answers to a HU that asks for 1.7 or less */
#define CAR_VERSION_MAJOR 1
#define CAR_VERSION_MINOR 7
#define CAR_VERSION_MATCH 0
#define CAR_VERSION_MISMATCH 0xffff

/* statuses: auth complete, channel open, sensor start, key binding */
enum {
    CAR_STATUS_OK = 0,
    CAR_STATUS_FAIL = 1,                     /* older head units' generic failure */
    CAR_STATUS_NO_COMPATIBLE_VERSION = -1,
    CAR_STATUS_CERTIFICATE_ERROR = -2,
    CAR_STATUS_AUTHENTICATION_FAILURE = -3,  /* the HU refused the phone's certificate */
    CAR_STATUS_CERT_NOT_YET_VALID = -23,
    CAR_STATUS_CERT_EXPIRED = -24,
};

/* discovery request, phone -> HU */
enum {
    CAR_DISC_REQ_ICON_SMALL = 1,   /* PNG */
    CAR_DISC_REQ_ICON_MEDIUM = 2,
    CAR_DISC_REQ_ICON_LARGE = 3,
    CAR_DISC_REQ_LABEL = 4,        /* the name the HU shows for the projection */
    CAR_DISC_REQ_DEVICE_NAME = 5,
};

/* discovery response, HU -> phone */
enum {
    CAR_DISC_SERVICE = 1,          /* repeated: a service */
    /* the HU's description: older head units send these fields, newer ones a nested message (17) */
    CAR_DISC_HU_NAME = 2,
    CAR_DISC_CAR_MODEL = 3,
    CAR_DISC_CAR_YEAR = 4,
    CAR_DISC_CAR_SERIAL = 5,       /* never logged */
    CAR_DISC_DRIVER_POSITION = 6,  /* older: true = left-hand drive */
    CAR_DISC_HU_MAKE = 7,
    CAR_DISC_HU_MODEL = 8,
    CAR_DISC_SW_BUILD = 9,
    CAR_DISC_SW_VERSION = 10,
    CAR_DISC_HIDE_CLOCK = 12,
    CAR_DISC_DISPLAY_NAME = 14,
    CAR_DISC_HU_INFO = 17,
};

/* the nested HU description (17) */
enum {
    CAR_HU_INFO_MAKE = 1,
    CAR_HU_INFO_MODEL = 2,
    CAR_HU_INFO_YEAR = 3,
    CAR_HU_INFO_VEHICLE_ID = 4,    /* never logged */
    CAR_HU_INFO_HU_MAKE = 5,
    CAR_HU_INFO_HU_MODEL = 6,
    CAR_HU_INFO_SW_BUILD = 7,
    CAR_HU_INFO_SW_VERSION = 8,
};

/* a service: its channel id and one of the kinds */
enum {
    CAR_SERVICE_ID = 1,
    CAR_SERVICE_SENSORS = 2,
    CAR_SERVICE_MEDIA_SINK = 3,    /* video or audio the phone sends */
    CAR_SERVICE_INPUT = 4,         /* touches and keys the HU sends */
    CAR_SERVICE_MEDIA_SOURCE = 5,  /* the car's microphone */
    CAR_SERVICE_BLUETOOTH = 6,
    CAR_SERVICE_RADIO = 7,
    CAR_SERVICE_NAV_STATUS = 8,    /* turn-by-turn to the instrument cluster */
    CAR_SERVICE_MEDIA_STATUS = 9,
    CAR_SERVICE_PHONE_STATUS = 10,
    CAR_SERVICE_MEDIA_BROWSER = 11,
    CAR_SERVICE_VENDOR = 12,
    CAR_SERVICE_NOTIFICATION = 13,
    CAR_SERVICE_WIFI = 14,
    CAR_SERVICE_KINDS = 15,
};

/* media sink */
enum {
    CAR_SINK_CODEC = 1,            /* the codec the sink takes (CAR_CODEC_*) */
    CAR_SINK_AUDIO_STREAM = 2,     /* CAR_AUDIO_* */
    CAR_SINK_AUDIO_CONFIG = 3,     /* repeated */
    CAR_SINK_VIDEO_CONFIG = 4,     /* repeated */
    CAR_SINK_IN_CALL = 5,
    CAR_SINK_DISPLAY_ID = 6,
    CAR_SINK_DISPLAY_TYPE = 7,     /* 0 main, 1 cluster, 2 auxiliary */
};

enum {
    CAR_CODEC_PCM = 1,
    CAR_CODEC_AAC_LC = 2,
    CAR_CODEC_H264_BP = 3,
    CAR_CODEC_AAC_LC_ADTS = 4,
    CAR_CODEC_VP9 = 5,
    CAR_CODEC_AV1 = 6,
    CAR_CODEC_H265 = 7,
};

enum {
    CAR_AUDIO_GUIDANCE = 1,        /* directions, the assistant's voice */
    CAR_AUDIO_SYSTEM = 2,
    CAR_AUDIO_MEDIA = 3,
    CAR_AUDIO_TELEPHONY = 4,
};

/* an audio configuration */
enum {
    CAR_AUDIO_RATE = 1,
    CAR_AUDIO_BITS = 2,
    CAR_AUDIO_CHANNELS = 3,
};

/* a video configuration */
enum {
    CAR_VIDEO_RESOLUTION = 1,      /* CAR_RES_* */
    CAR_VIDEO_FRAME_RATE = 2,      /* see car_msg_video_fps() */
    CAR_VIDEO_MARGIN_WIDTH = 3,
    CAR_VIDEO_MARGIN_HEIGHT = 4,
    CAR_VIDEO_DENSITY = 5,         /* dpi */
    CAR_VIDEO_DECODER_DEPTH = 6,
    CAR_VIDEO_VIEWING_DISTANCE = 7,
    CAR_VIDEO_PIXEL_ASPECT_E4 = 8,
    CAR_VIDEO_REAL_DENSITY = 9,
    CAR_VIDEO_CODEC = 10,          /* CAR_CODEC_*, when the HU takes another codec than H.264 */
};

enum {
    CAR_RES_800x480 = 1,
    CAR_RES_1280x720 = 2,
    CAR_RES_1920x1080 = 3,
    CAR_RES_2560x1440 = 4,
    CAR_RES_3840x2160 = 5,
    CAR_RES_720x1280 = 6,
    CAR_RES_1080x1920 = 7,
    CAR_RES_1440x2560 = 8,
    CAR_RES_2160x3840 = 9,
};

/* input source */
enum {
    CAR_INPUT_KEYCODES = 1,        /* repeated: the keys the HU has */
    CAR_INPUT_TOUCHSCREEN = 2,     /* {1: width, 2: height, 3: type, 4: secondary} */
    CAR_INPUT_TOUCHPAD = 3,
    CAR_INPUT_DISPLAY_ID = 5,
};

/* sensor source */
enum {
    CAR_SENSORS_SENSOR = 1,        /* repeated {1: type} */
};

enum {
    CAR_SENSOR_LOCATION = 1,
    CAR_SENSOR_COMPASS = 2,
    CAR_SENSOR_SPEED = 3,
    CAR_SENSOR_RPM = 4,
    CAR_SENSOR_ODOMETER = 5,
    CAR_SENSOR_FUEL = 6,
    CAR_SENSOR_PARKING_BRAKE = 7,
    CAR_SENSOR_GEAR = 8,
    CAR_SENSOR_NIGHT_MODE = 10,
    CAR_SENSOR_ENVIRONMENT = 11,
    CAR_SENSOR_DRIVING_STATUS = 13,
    CAR_SENSOR_KINDS = 23,
};

/* ---- a media channel's messages (video and audio sinks, the microphone source) ---- */

enum {
    CAR_MEDIA_DATA = 0x0000,           /* u64 BE timestamp (us), then the data */
    CAR_MEDIA_CODEC_CONFIG = 0x0001,   /* the codec's configuration (H.264: SPS and PPS), no timestamp */
    CAR_MEDIA_SETUP = 0x8000,          /* {1: codec} */
    CAR_MEDIA_START = 0x8001,          /* {1: session id, 2: configuration index} */
    CAR_MEDIA_STOP = 0x8002,
    CAR_MEDIA_CONFIG = 0x8003,         /* {1: status, 2: max unacked, 3: repeated usable configuration indices} */
    CAR_MEDIA_ACK = 0x8004,            /* {1: session id, 2: frames acked} */
    CAR_MEDIA_MIC_REQUEST = 0x8005,    /* HU's microphone: {1: open, ...} */
    CAR_MEDIA_MIC_RESPONSE = 0x8006,
    CAR_MEDIA_VIDEO_FOCUS_REQUEST = 0x8007, /* phone -> HU {1: display, 2: mode, 3: reason} */
    CAR_MEDIA_VIDEO_FOCUS = 0x8008,    /* HU -> phone {1: mode, 2: unsolicited} */
};

/* media config status: older head units say 2 for ready, as newer ones do */
#define CAR_MEDIA_READY 2

enum {
    CAR_FOCUS_PROJECTED = 1,           /* the phone's picture is on the screen */
    CAR_FOCUS_NATIVE = 2,              /* the car's own screens are */
    CAR_FOCUS_REASON_LAUNCH_NATIVE = 2,    /* a video focus request's reason: the phone's Exit */
};

/* ---- the input channel's messages ---- */

enum {
    CAR_INPUT_REPORT = 0x8001,         /* HU -> phone */
    CAR_INPUT_BIND_REQUEST = 0x8002,   /* phone -> HU {1: repeated keycodes} */
    CAR_INPUT_BIND_RESPONSE = 0x8003,  /* {1: status} */
};

/* an input report */
enum {
    CAR_REPORT_TIMESTAMP = 1,
    CAR_REPORT_DISPLAY = 2,
    CAR_REPORT_TOUCH = 3,              /* {1: repeated pointer {1: x, 2: y, 3: id}, 2: action index, 3: action} */
    CAR_REPORT_KEYS = 4,               /* {1: repeated key {1: keycode, 2: down, 3: meta, 4: long press}} */
    CAR_REPORT_ABSOLUTE = 5,
    CAR_REPORT_RELATIVE = 6,           /* rotary: {1: repeated {1: keycode, 2: delta}} */
};

/* touch actions: Android's MotionEvent numbers */
enum {
    CAR_TOUCH_DOWN = 0,
    CAR_TOUCH_UP = 1,
    CAR_TOUCH_MOVE = 2,
    CAR_TOUCH_POINTER_DOWN = 5,
    CAR_TOUCH_POINTER_UP = 6,
};

/* keys Car binds: Android key codes, and the car's own */
enum {
    CAR_KEY_CALL = 5,
    CAR_KEY_ENDCALL = 6,
    CAR_KEY_DPAD_UP = 19,
    CAR_KEY_DPAD_DOWN = 20,
    CAR_KEY_DPAD_LEFT = 21,
    CAR_KEY_DPAD_RIGHT = 22,
    CAR_KEY_DPAD_CENTER = 23,
    CAR_KEY_ENTER = 66,
    CAR_KEY_BACK = 4,
    CAR_KEY_SEARCH = 84,               /* the steering wheel's voice key on many cars */
    CAR_KEY_MEDIA_PLAY_PAUSE = 85,
    CAR_KEY_MEDIA_NEXT = 87,
    CAR_KEY_MEDIA_PREVIOUS = 88,
    CAR_KEY_MEDIA_PLAY = 126,
    CAR_KEY_MEDIA_PAUSE = 127,
    CAR_KEY_VOICE_ASSIST = 231,
    CAR_KEY_ROTARY = 65536,
    CAR_KEY_MEDIA = 65537,
    CAR_KEY_NAVIGATION = 65538,
    CAR_KEY_TEL = 65540,
};

/* ---- the sensor channel's messages ---- */

enum {
    CAR_SENSOR_START_REQUEST = 0x8001, /* phone -> HU {1: sensor type, 2: min update period ms} */
    CAR_SENSOR_START_RESPONSE = 0x8002,/* {1: status} */
    CAR_SENSOR_BATCH = 0x8003,         /* HU -> phone: one repeated field per sensor type, numbered as the type */
};

/* driving status bits: what the car allows now */
enum {
    CAR_DRIVING_UNRESTRICTED = 0,
    CAR_DRIVING_NO_VIDEO = 1,
    CAR_DRIVING_NO_KEYBOARD = 2,
    CAR_DRIVING_NO_VOICE = 4,
    CAR_DRIVING_NO_CONFIG = 8,
    CAR_DRIVING_LIMIT_MESSAGES = 16,
};

/* ---- audio focus ---- */

enum {
    CAR_FOCUS_REQ_GAIN = 1,
    CAR_FOCUS_REQ_GAIN_TRANSIENT = 2,
    CAR_FOCUS_REQ_GAIN_TRANSIENT_MAY_DUCK = 3,  /* directions over music */
    CAR_FOCUS_REQ_RELEASE = 4,
};

enum {
    CAR_FOCUS_STATE_GAIN = 1,
    CAR_FOCUS_STATE_GAIN_TRANSIENT = 2,
    CAR_FOCUS_STATE_LOSS = 3,
    CAR_FOCUS_STATE_LOSS_TRANSIENT_CAN_DUCK = 4,
    CAR_FOCUS_STATE_LOSS_TRANSIENT = 5,
    CAR_FOCUS_STATE_GAIN_MEDIA_ONLY = 6,
    CAR_FOCUS_STATE_GAIN_TRANSIENT_GUIDANCE_ONLY = 7,
};

enum {
    CAR_NAV_FOCUS_PROJECTED = 2,       /* the phone's directions; 1 is the car's own */
};

enum {
    CAR_BYEBYE_USER = 1,
};
