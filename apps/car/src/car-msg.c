/* The messages' bodies (car-msg.h). */
#include "car-msg.h"

#include "car-pb.h"

#include <gio/gio.h>

#include <string.h>

/* ---- the head unit's services ---- */

bool
car_resolution_size (int code, int *width, int *height)
{
    static const int sizes[][2] = {
        [CAR_RES_800x480] = { 800, 480 },    [CAR_RES_1280x720] = { 1280, 720 },
        [CAR_RES_1920x1080] = { 1920, 1080 }, [CAR_RES_2560x1440] = { 2560, 1440 },
        [CAR_RES_3840x2160] = { 3840, 2160 }, [CAR_RES_720x1280] = { 720, 1280 },
        [CAR_RES_1080x1920] = { 1080, 1920 }, [CAR_RES_1440x2560] = { 1440, 2560 },
        [CAR_RES_2160x3840] = { 2160, 3840 },
    };
    if (code <= 0 || code >= (int) G_N_ELEMENTS (sizes))
        return false;
    *width = sizes[code][0];
    *height = sizes[code][1];
    return true;
}

static void
service_free (gpointer data)
{
    CarService *s = data;
    g_clear_pointer (&s->audio_configs, g_array_unref);
    g_clear_pointer (&s->video_configs, g_array_unref);
    g_clear_pointer (&s->keycodes, g_array_unref);
    g_clear_pointer (&s->sensors, g_array_unref);
    g_free (s);
}

void
car_head_unit_free (CarHeadUnit *hu)
{
    if (!hu)
        return;
    g_ptr_array_unref (hu->services);
    g_free (hu->car_make);
    g_free (hu->car_model);
    g_free (hu->car_year);
    g_free (hu->hu_make);
    g_free (hu->hu_model);
    g_free (hu->hu_sw_build);
    g_free (hu->hu_sw_version);
    g_free (hu);
}

/* a repeated varint field, packed or not */
static void
add_varints (GArray *to, const CarPbField *f, bool as_int)
{
    if (f->wire == CAR_PB_VARINT) {
        if (as_int) {
            int v = (int) f->varint;
            g_array_append_val (to, v);
        } else {
            uint32_t v = (uint32_t) f->varint;
            g_array_append_val (to, v);
        }
        return;
    }
    if (f->wire != CAR_PB_BYTES)
        return;
    /* packed: varints one after the other, read with a reader on a fake field 1 each */
    size_t pos = 0;
    while (pos < f->len) {
        uint64_t v = 0;
        int shift = 0;
        while (pos < f->len && shift < 64) {
            uint8_t b = f->bytes[pos++];
            v |= (uint64_t) (b & 0x7f) << shift;
            shift += 7;
            if (!(b & 0x80))
                break;
        }
        if (as_int) {
            int iv = (int) v;
            g_array_append_val (to, iv);
        } else {
            uint32_t uv = (uint32_t) v;
            g_array_append_val (to, uv);
        }
    }
}

static void
read_audio_config (const CarPbField *outer, CarAudioConfig *ac)
{
    CarPbReader r;
    CarPbField f;
    memset (ac, 0, sizeof *ac);
    car_pb_reader_init (&r, outer->bytes, outer->len);
    while (car_pb_next (&r, &f)) {
        if (f.wire != CAR_PB_VARINT)
            continue;
        if (f.number == CAR_AUDIO_RATE)
            ac->rate = (int) f.varint;
        else if (f.number == CAR_AUDIO_BITS)
            ac->bits = (int) f.varint;
        else if (f.number == CAR_AUDIO_CHANNELS)
            ac->channels = (int) f.varint;
    }
}

static void
read_media (CarService *s, const CarPbField *outer, bool sink)
{
    CarPbReader r;
    CarPbField f;
    s->codec = CAR_CODEC_PCM;   /* the field's default */
    s->audio_configs = g_array_new (FALSE, TRUE, sizeof (CarAudioConfig));
    s->video_configs = g_array_new (FALSE, TRUE, sizeof (CarVideoConfig));
    car_pb_reader_init (&r, outer->bytes, outer->len);
    while (car_pb_next (&r, &f)) {
        if (sink && f.number == CAR_SINK_CODEC && f.wire == CAR_PB_VARINT) {
            s->codec = (int) f.varint;
        } else if (sink && f.number == CAR_SINK_AUDIO_STREAM && f.wire == CAR_PB_VARINT) {
            s->audio_stream = (int) f.varint;
        } else if (f.number == (sink ? CAR_SINK_AUDIO_CONFIG : 2) && f.wire == CAR_PB_BYTES) {
            /* a microphone (media source) has one, in field 2 */
            CarAudioConfig ac;
            read_audio_config (&f, &ac);
            g_array_append_val (s->audio_configs, ac);
        } else if (sink && f.number == CAR_SINK_VIDEO_CONFIG && f.wire == CAR_PB_BYTES) {
            CarVideoConfig vc = { .codec = CAR_CODEC_H264_BP };
            CarPbReader vr;
            CarPbField vf;
            car_pb_reader_init (&vr, f.bytes, f.len);
            while (car_pb_next (&vr, &vf)) {
                if (vf.wire != CAR_PB_VARINT)
                    continue;
                int v = (int) vf.varint;
                switch (vf.number) {
                case CAR_VIDEO_RESOLUTION: vc.resolution = v; break;
                case CAR_VIDEO_FRAME_RATE: vc.frame_rate_code = v; break;
                case CAR_VIDEO_MARGIN_WIDTH: vc.margin_width = v; break;
                case CAR_VIDEO_MARGIN_HEIGHT: vc.margin_height = v; break;
                case CAR_VIDEO_DENSITY: vc.density = v; break;
                case CAR_VIDEO_CODEC: vc.codec = v; break;
                default: break;
                }
            }
            car_resolution_size (vc.resolution, &vc.width, &vc.height);
            g_array_append_val (s->video_configs, vc);
        } else if (sink && f.number == CAR_SINK_DISPLAY_TYPE && f.wire == CAR_PB_VARINT) {
            s->display_type = (int) f.varint;
        }
    }
}

static void
read_input (CarService *s, const CarPbField *outer)
{
    CarPbReader r;
    CarPbField f;
    s->keycodes = g_array_new (FALSE, TRUE, sizeof (uint32_t));
    car_pb_reader_init (&r, outer->bytes, outer->len);
    while (car_pb_next (&r, &f)) {
        if (f.number == CAR_INPUT_KEYCODES) {
            add_varints (s->keycodes, &f, false);
        } else if ((f.number == CAR_INPUT_TOUCHSCREEN || f.number == CAR_INPUT_TOUCHPAD) && f.wire == CAR_PB_BYTES) {
            CarPbReader tr;
            CarPbField tf;
            int w = 0, h = 0;
            car_pb_reader_init (&tr, f.bytes, f.len);
            while (car_pb_next (&tr, &tf)) {
                if (tf.number == 1 && tf.wire == CAR_PB_VARINT)
                    w = (int) tf.varint;
                else if (tf.number == 2 && tf.wire == CAR_PB_VARINT)
                    h = (int) tf.varint;
            }
            if (f.number == CAR_INPUT_TOUCHSCREEN) {
                /* the first touchscreen is the main display's */
                if (!s->has_touchscreen) {
                    s->touch_width = w;
                    s->touch_height = h;
                }
                s->has_touchscreen = true;
            } else {
                s->has_touchpad = true;
            }
        }
    }
}

static void
read_sensors (CarService *s, const CarPbField *outer)
{
    CarPbReader r;
    CarPbField f;
    s->sensors = g_array_new (FALSE, TRUE, sizeof (int));
    car_pb_reader_init (&r, outer->bytes, outer->len);
    while (car_pb_next (&r, &f)) {
        if (f.number != CAR_SENSORS_SENSOR || f.wire != CAR_PB_BYTES)
            continue;
        int type = (int) car_msg_read_field1 (f.bytes, f.len, 0);
        if (type)
            g_array_append_val (s->sensors, type);
    }
}

static CarService *
read_service (const CarPbField *outer)
{
    CarService *s = g_new0 (CarService, 1);
    CarPbReader r;
    CarPbField f;
    car_pb_reader_init (&r, outer->bytes, outer->len);
    while (car_pb_next (&r, &f)) {
        if (f.number == CAR_SERVICE_ID && f.wire == CAR_PB_VARINT) {
            s->channel = (uint8_t) f.varint;
            continue;
        }
        if (f.wire != CAR_PB_BYTES || f.number >= CAR_SERVICE_KINDS)
            continue;
        s->kind = (int) f.number;
        switch (f.number) {
        case CAR_SERVICE_MEDIA_SINK: read_media (s, &f, true); break;
        case CAR_SERVICE_MEDIA_SOURCE: read_media (s, &f, false); break;
        case CAR_SERVICE_INPUT: read_input (s, &f); break;
        case CAR_SERVICE_SENSORS: read_sensors (s, &f); break;
        default: break;
        }
    }
    return s;
}

static void
take_string (char **to, const CarPbField *f)
{
    char *s = car_pb_field_string (f);
    if (s && *s) {
        g_free (*to);
        *to = s;
    } else {
        g_free (s);
    }
}

CarHeadUnit *
car_head_unit_parse (const uint8_t *body, size_t len, GError **error)
{
    CarHeadUnit *hu = g_new0 (CarHeadUnit, 1);
    hu->services = g_ptr_array_new_with_free_func (service_free);
    hu->driver_position = -1;
    CarPbReader r;
    CarPbField f;
    car_pb_reader_init (&r, body, len);
    while (car_pb_next (&r, &f)) {
        switch (f.number) {
        case CAR_DISC_SERVICE:
            if (f.wire == CAR_PB_BYTES)
                g_ptr_array_add (hu->services, read_service (&f));
            break;
        case CAR_DISC_HU_NAME: take_string (&hu->car_make, &f); break;
        case CAR_DISC_CAR_MODEL: take_string (&hu->car_model, &f); break;
        case CAR_DISC_CAR_YEAR: take_string (&hu->car_year, &f); break;
        case CAR_DISC_HU_MAKE: take_string (&hu->hu_make, &f); break;
        case CAR_DISC_HU_MODEL: take_string (&hu->hu_model, &f); break;
        case CAR_DISC_SW_BUILD: take_string (&hu->hu_sw_build, &f); break;
        case CAR_DISC_SW_VERSION: take_string (&hu->hu_sw_version, &f); break;
        case CAR_DISC_DRIVER_POSITION:
            if (f.wire == CAR_PB_VARINT)
                hu->driver_position = (int) f.varint;
            break;
        case CAR_DISC_HIDE_CLOCK:
            if (f.wire == CAR_PB_VARINT)
                hu->hide_clock = f.varint != 0;
            break;
        case CAR_DISC_HU_INFO:
            /* the newer head units' description: it wins over the older fields */
            if (f.wire == CAR_PB_BYTES) {
                CarPbReader ir;
                CarPbField inf;
                car_pb_reader_init (&ir, f.bytes, f.len);
                while (car_pb_next (&ir, &inf)) {
                    switch (inf.number) {
                    case CAR_HU_INFO_MAKE: take_string (&hu->car_make, &inf); break;
                    case CAR_HU_INFO_MODEL: take_string (&hu->car_model, &inf); break;
                    case CAR_HU_INFO_YEAR: take_string (&hu->car_year, &inf); break;
                    case CAR_HU_INFO_HU_MAKE: take_string (&hu->hu_make, &inf); break;
                    case CAR_HU_INFO_HU_MODEL: take_string (&hu->hu_model, &inf); break;
                    case CAR_HU_INFO_SW_BUILD: take_string (&hu->hu_sw_build, &inf); break;
                    case CAR_HU_INFO_SW_VERSION: take_string (&hu->hu_sw_version, &inf); break;
                    default: break;   /* the vehicle id is not kept */
                    }
                }
            }
            break;
        default:
            /* the serial number (5), the display name (14) and the rest are not kept */
            break;
        }
    }
    if (r.error) {
        g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "the head unit's services could not be read");
        car_head_unit_free (hu);
        return NULL;
    }
    return hu;
}

const char *
car_service_kind_name (int kind)
{
    switch (kind) {
    case CAR_SERVICE_SENSORS: return "sensors";
    case CAR_SERVICE_MEDIA_SINK: return "media sink";
    case CAR_SERVICE_INPUT: return "input";
    case CAR_SERVICE_MEDIA_SOURCE: return "microphone";
    case CAR_SERVICE_BLUETOOTH: return "bluetooth";
    case CAR_SERVICE_RADIO: return "radio";
    case CAR_SERVICE_NAV_STATUS: return "navigation status";
    case CAR_SERVICE_MEDIA_STATUS: return "media status";
    case CAR_SERVICE_PHONE_STATUS: return "phone status";
    case CAR_SERVICE_MEDIA_BROWSER: return "media browser";
    case CAR_SERVICE_VENDOR: return "vendor extension";
    case CAR_SERVICE_NOTIFICATION: return "notifications";
    case CAR_SERVICE_WIFI: return "wifi projection";
    default: return "unknown";
    }
}

CarService *
car_head_unit_find (CarHeadUnit *hu, int kind, int audio_stream)
{
    for (guint i = 0; i < hu->services->len; i++) {
        CarService *s = hu->services->pdata[i];
        if (s->kind != kind)
            continue;
        if (kind == CAR_SERVICE_MEDIA_SINK) {
            bool video = s->video_configs && s->video_configs->len > 0;
            if (audio_stream == 0 ? !video : (video || s->audio_stream != audio_stream))
                continue;
            /* the main display's video, not the cluster's */
            if (audio_stream == 0 && s->display_type != 0)
                continue;
        }
        return s;
    }
    return NULL;
}

char *
car_service_describe (const CarService *s)
{
    GString *d = g_string_new (NULL);
    g_string_append_printf (d, "channel %u: %s", s->channel, car_service_kind_name (s->kind));
    if (s->video_configs && s->video_configs->len) {
        g_string_append_printf (d, ", video codec %d, display type %d:", s->codec, s->display_type);
        for (guint i = 0; i < s->video_configs->len; i++) {
            const CarVideoConfig *v = &g_array_index (s->video_configs, CarVideoConfig, i);
            g_string_append_printf (d, " [%u] res %d (%dx%d) fps code %d margins %dx%d dpi %d codec %d", i,
                                    v->resolution, v->width, v->height, v->frame_rate_code, v->margin_width,
                                    v->margin_height, v->density, v->codec);
        }
    } else if (s->audio_configs) {
        g_string_append_printf (d, ", %s stream %d, codec %d:", s->kind == CAR_SERVICE_MEDIA_SOURCE ? "mic" : "audio",
                                s->audio_stream, s->codec);
        for (guint i = 0; i < s->audio_configs->len; i++) {
            const CarAudioConfig *a = &g_array_index (s->audio_configs, CarAudioConfig, i);
            g_string_append_printf (d, " %d Hz %d bit %d ch", a->rate, a->bits, a->channels);
        }
    }
    if (s->keycodes) {
        g_string_append_printf (d, ", touchscreen %s %dx%d, touchpad %s, keys", s->has_touchscreen ? "yes" : "no",
                                s->touch_width, s->touch_height, s->has_touchpad ? "yes" : "no");
        /* lists with commas: numbers joined by spaces would read as a phone number to the log's scrubber */
        for (guint i = 0; i < s->keycodes->len; i++)
            g_string_append_printf (d, "%s%u", i ? ", " : " ", g_array_index (s->keycodes, uint32_t, i));
    }
    if (s->sensors) {
        g_string_append (d, ", types");
        for (guint i = 0; i < s->sensors->len; i++)
            g_string_append_printf (d, "%s%d", i ? ", " : " ", g_array_index (s->sensors, int, i));
    }
    return g_string_free (d, FALSE);
}

/* ---- built ---- */

GByteArray *
car_msg_version_response (uint16_t major, uint16_t minor, uint16_t status)
{
    GByteArray *b = g_byte_array_new ();
    uint8_t v[6] = { (uint8_t) (major >> 8), (uint8_t) major, (uint8_t) (minor >> 8), (uint8_t) minor,
                     (uint8_t) (status >> 8), (uint8_t) status };
    g_byte_array_append (b, v, 6);
    return b;
}

static void
put_icon (GByteArray *b, int field, GBytes *icon)
{
    if (icon) {
        gsize n;
        const void *d = g_bytes_get_data (icon, &n);
        car_pb_put_bytes (b, (uint32_t) field, d, n);
    }
}

GByteArray *
car_msg_discovery_request (const char *label, const char *device_name, GBytes *icon_small, GBytes *icon_medium,
                           GBytes *icon_large)
{
    GByteArray *b = g_byte_array_new ();
    put_icon (b, CAR_DISC_REQ_ICON_SMALL, icon_small);
    put_icon (b, CAR_DISC_REQ_ICON_MEDIUM, icon_medium);
    put_icon (b, CAR_DISC_REQ_ICON_LARGE, icon_large);
    car_pb_put_string (b, CAR_DISC_REQ_LABEL, label);
    car_pb_put_string (b, CAR_DISC_REQ_DEVICE_NAME, device_name);
    return b;
}

GByteArray *
car_msg_channel_open_request (int channel)
{
    GByteArray *b = g_byte_array_new ();
    /* the priority is a zigzag varint (sint32); 0 is 0 either way */
    car_pb_put_uint (b, 1, 0);
    car_pb_put_int (b, 2, channel);
    return b;
}

GByteArray *
car_msg_ping (int64_t timestamp)
{
    GByteArray *b = g_byte_array_new ();
    car_pb_put_int (b, 1, timestamp);
    return b;
}

static GByteArray *
one_field (int64_t value)
{
    GByteArray *b = g_byte_array_new ();
    car_pb_put_int (b, 1, value);
    return b;
}

GByteArray *
car_msg_byebye (int reason)
{
    return one_field (reason);
}

GByteArray *
car_msg_empty (void)
{
    return g_byte_array_new ();
}

GByteArray *
car_msg_audio_focus_request (int type)
{
    return one_field (type);
}

GByteArray *
car_msg_nav_focus (int type)
{
    return one_field (type);
}

GByteArray *
car_msg_media_setup (int codec)
{
    return one_field (codec);
}

GByteArray *
car_msg_media_start (int session, int config_index)
{
    GByteArray *b = g_byte_array_new ();
    car_pb_put_int (b, 1, session);
    car_pb_put_uint (b, 2, (uint64_t) config_index);
    return b;
}

GByteArray *
car_msg_video_focus_request (int mode, int reason)
{
    GByteArray *b = g_byte_array_new ();
    car_pb_put_int (b, 2, mode);
    car_pb_put_int (b, 3, reason);
    return b;
}

GByteArray *
car_msg_key_binding (const uint32_t *keycodes, size_t n)
{
    GByteArray *b = g_byte_array_new ();
    for (size_t i = 0; i < n; i++)
        car_pb_put_uint (b, 1, keycodes[i]);
    return b;
}

GByteArray *
car_msg_sensor_request (int type, int64_t min_period_ms)
{
    GByteArray *b = g_byte_array_new ();
    car_pb_put_int (b, 1, type);
    car_pb_put_int (b, 2, min_period_ms);
    return b;
}

GByteArray *
car_msg_mic_request (bool open, int max_unacked)
{
    GByteArray *b = g_byte_array_new ();
    car_pb_put_bool (b, 1, open);
    car_pb_put_bool (b, 2, false);
    car_pb_put_bool (b, 3, false);
    car_pb_put_int (b, 4, max_unacked);
    return b;
}

GByteArray *
car_msg_media_ack (int session, int count)
{
    GByteArray *b = g_byte_array_new ();
    car_pb_put_int (b, 1, session);
    car_pb_put_uint (b, 2, (uint64_t) count);
    return b;
}

/* ---- read ---- */

bool
car_msg_read_version (const uint8_t *body, size_t len, uint16_t *major, uint16_t *minor)
{
    if (len < 4)
        return false;
    *major = (uint16_t) (body[0] << 8 | body[1]);
    *minor = (uint16_t) (body[2] << 8 | body[3]);
    return true;
}

int64_t
car_msg_read_field1 (const uint8_t *body, size_t len, int64_t fallback)
{
    CarPbReader r;
    CarPbField f;
    car_pb_reader_init (&r, body, len);
    while (car_pb_next (&r, &f))
        if (f.number == 1 && f.wire == CAR_PB_VARINT)
            return car_pb_field_int (&f);
    return fallback;
}

bool
car_msg_read_media_config (const uint8_t *body, size_t len, CarMediaConfig *config)
{
    CarPbReader r;
    CarPbField f;
    config->status = 0;
    config->max_unacked = 1;
    config->indices = g_array_new (FALSE, FALSE, sizeof (uint32_t));
    car_pb_reader_init (&r, body, len);
    while (car_pb_next (&r, &f)) {
        if (f.number == 1 && f.wire == CAR_PB_VARINT)
            config->status = (int) f.varint;
        else if (f.number == 2 && f.wire == CAR_PB_VARINT)
            config->max_unacked = MAX (1, (int) f.varint);
        else if (f.number == 3)
            add_varints (config->indices, &f, false);
    }
    return !r.error;
}

void
car_media_config_clear (CarMediaConfig *config)
{
    g_clear_pointer (&config->indices, g_array_unref);
}

void
car_msg_read_ack (const uint8_t *body, size_t len, int *session, int *count)
{
    CarPbReader r;
    CarPbField f;
    *session = 0;
    *count = 1;
    car_pb_reader_init (&r, body, len);
    while (car_pb_next (&r, &f)) {
        if (f.number == 1 && f.wire == CAR_PB_VARINT)
            *session = (int) f.varint;
        else if (f.number == 2 && f.wire == CAR_PB_VARINT)
            *count = MAX (1, (int) f.varint);
    }
}

static void
read_touch (CarInput *in, const CarPbField *outer)
{
    CarPbReader r;
    CarPbField f;
    in->has_touch = true;
    car_pb_reader_init (&r, outer->bytes, outer->len);
    while (car_pb_next (&r, &f)) {
        if (f.number == 1 && f.wire == CAR_PB_BYTES && in->n_pointers < (int) G_N_ELEMENTS (in->pointers)) {
            CarPointer *p = &in->pointers[in->n_pointers++];
            CarPbReader pr;
            CarPbField pf;
            car_pb_reader_init (&pr, f.bytes, f.len);
            while (car_pb_next (&pr, &pf)) {
                if (pf.wire != CAR_PB_VARINT)
                    continue;
                if (pf.number == 1)
                    p->x = (int) pf.varint;
                else if (pf.number == 2)
                    p->y = (int) pf.varint;
                else if (pf.number == 3)
                    p->id = (int) pf.varint;
            }
        } else if (f.number == 2 && f.wire == CAR_PB_VARINT) {
            in->action_index = (int) f.varint;
        } else if (f.number == 3 && f.wire == CAR_PB_VARINT) {
            in->action = (int) f.varint;
        }
    }
}

static void
read_keys (CarInput *in, const CarPbField *outer)
{
    CarPbReader r;
    CarPbField f;
    car_pb_reader_init (&r, outer->bytes, outer->len);
    while (car_pb_next (&r, &f)) {
        if (f.number != 1 || f.wire != CAR_PB_BYTES || in->n_keys >= (int) G_N_ELEMENTS (in->keys))
            continue;
        CarPbReader kr;
        CarPbField kf;
        int i = in->n_keys++;
        car_pb_reader_init (&kr, f.bytes, f.len);
        while (car_pb_next (&kr, &kf)) {
            if (kf.wire != CAR_PB_VARINT)
                continue;
            if (kf.number == 1)
                in->keys[i].keycode = (uint32_t) kf.varint;
            else if (kf.number == 2)
                in->keys[i].down = kf.varint != 0;
            else if (kf.number == 4)
                in->keys[i].long_press = kf.varint != 0;
        }
    }
}

static void
read_rotary (CarInput *in, const CarPbField *outer)
{
    CarPbReader r;
    CarPbField f;
    car_pb_reader_init (&r, outer->bytes, outer->len);
    while (car_pb_next (&r, &f)) {
        if (f.number != 1 || f.wire != CAR_PB_BYTES || in->n_rotary >= (int) G_N_ELEMENTS (in->rotary))
            continue;
        CarPbReader kr;
        CarPbField kf;
        int i = in->n_rotary++;
        car_pb_reader_init (&kr, f.bytes, f.len);
        while (car_pb_next (&kr, &kf)) {
            if (kf.wire != CAR_PB_VARINT)
                continue;
            if (kf.number == 1)
                in->rotary[i].keycode = (uint32_t) kf.varint;
            else if (kf.number == 2)
                in->rotary[i].delta = (int) (int32_t) kf.varint;
        }
    }
}

bool
car_msg_read_input (const uint8_t *body, size_t len, CarInput *in)
{
    CarPbReader r;
    CarPbField f;
    memset (in, 0, sizeof *in);
    car_pb_reader_init (&r, body, len);
    while (car_pb_next (&r, &f)) {
        if (f.number == CAR_REPORT_TIMESTAMP && f.wire == CAR_PB_VARINT)
            in->timestamp = f.varint;
        else if (f.number == CAR_REPORT_TOUCH && f.wire == CAR_PB_BYTES)
            read_touch (in, &f);
        else if (f.number == CAR_REPORT_KEYS && f.wire == CAR_PB_BYTES)
            read_keys (in, &f);
        else if (f.number == CAR_REPORT_RELATIVE && f.wire == CAR_PB_BYTES)
            read_rotary (in, &f);
    }
    return !r.error;
}

void
car_msg_read_sensors (const uint8_t *body, size_t len, int *driving_status, int *night)
{
    CarPbReader r;
    CarPbField f;
    *driving_status = -1;
    *night = -1;
    car_pb_reader_init (&r, body, len);
    while (car_pb_next (&r, &f)) {
        if (f.wire != CAR_PB_BYTES)
            continue;
        if (f.number == CAR_SENSOR_DRIVING_STATUS)
            *driving_status = (int) car_msg_read_field1 (f.bytes, f.len, 0);
        else if (f.number == CAR_SENSOR_NIGHT_MODE)
            *night = car_msg_read_field1 (f.bytes, f.len, 0) != 0;
    }
}
