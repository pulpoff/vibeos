/* One connection with a car's head unit (car-session.h). */
#include "car-session.h"

#include "car-pb.h"
#include "car-proto.h"
#include "car-tls.h"
#include "car-wire.h"

#include <glib/gi18n.h>
#include <string.h>

/* the largest picture Car encodes: what the phones' hardware encoder and the software one can keep up with */
#define MAX_ENCODE_PIXELS (1920 * 1080)
#define PHONE_PING_MS 5000
/* how long to wait for the head unit's audio focus answer before playing anyway */
#define FOCUS_WAIT_MS 1000
/* audio is sent this far ahead of real time at most */
#define AUDIO_AHEAD_US 300000

typedef struct {
    CarService *service;
    uint8_t channel;
    int kind;
    int audio_stream;              /* media sinks: CAR_AUDIO_*, 0 for video */
    bool open;                     /* the head unit accepted the channel */
    bool ready;                    /* media: the head unit's configuration said ready */
    int max_unacked;
    int in_flight;
    int session_id;
    bool started;
    int config_index;
    /* audio */
    GQueue chunks;                 /* GBytes, to send */
    gint64 play_start;             /* monotonic time the sound started */
    gint64 sent_us;                /* how much sound was sent, in us */
    int rate, channels;
} Channel;

struct _CarSession {
    int refs;                      /* the owner's, and one per pending read or write */
    GIOStream *stream;
    char *transport;
    char *identity_dir;
    CarLog *log;
    CarSessionCallbacks cb;
    void *user;

    GCancellable *cancel;
    CarWire *wire;
    CarTls *tls;
    bool encrypted;                /* TLS done: the phone's messages are encrypted */
    bool sent_certificate;         /* the phone's first handshake flight went out */
    CarState state;
    CarEnd end;

    GQueue out;                    /* GBytes waiting to be written */
    bool writing;
    bool closing;
    CarEnd end_after_write;        /* to end with once what is queued is written (an answered bye) */
    GBytes *icons[3];

    CarHeadUnit *hu;
    Channel *channels[256];
    Channel *video;
    Channel *mic;                  /* the car's microphone, a media source */
    bool mic_wanted;               /* car_session_mic: open */
    int next_session_id;
    guint ping_id;
    gint64 last_ping_sent;
    int pings_unanswered;

    /* video */
    bool projected;                /* the head unit's video focus; until it says otherwise, true */
    GBytes *codec_config;          /* the SPS and PPS last sent */
    int64_t frames_sent;

    /* audio focus */
    bool focus_requested;
    int focus_type;                /* what was asked for: CAR_FOCUS_REQ_GAIN or _GAIN_TRANSIENT_MAY_DUCK */
    bool focus_held;
    guint focus_wait_id;
    guint audio_pump_id;
    guint release_id;
    int driving_status, night;
};

static void end_session (CarSession *s, CarEnd end, const char *detail);
static void pump_audio (CarSession *s);
static void session_unref (CarSession *s);

static CarSession *
session_ref (CarSession *s)
{
    s->refs++;
    return s;
}

const char *
car_state_name (CarState state)
{
    switch (state) {
    case CAR_STATE_VERSION: return "version";
    case CAR_STATE_HANDSHAKE: return "handshake";
    case CAR_STATE_AUTH: return "auth";
    case CAR_STATE_DISCOVERY: return "discovery";
    case CAR_STATE_RUNNING: return "running";
    case CAR_STATE_ENDED: return "ended";
    }
    return "?";
}

const char *
car_end_message (CarEnd end)
{
    switch (end) {
    case CAR_END_NONE:
    case CAR_END_BYE:
        return _("Disconnected from the car.");
    case CAR_END_DISCONNECTED:
        return _("The connection to the car was lost.");
    case CAR_END_CERT_REFUSED:
        return _("This car only accepts phones that have Google's certificate. VibeOS phones cannot have it, so "
                 "this car's screen cannot show Car. Some cars accept any phone: the list is in Car's help.");
    case CAR_END_VERSION:
        return _("This car uses a version of the connection that Car does not know yet. Please save the "
                 "connection log and send it with a report.");
    case CAR_END_PROTOCOL:
        return _("Car could not understand the car. Please save the connection log and send it with a report.");
    case CAR_END_NO_SCREEN:
        return _("The car did not offer a screen that Car can use. Please save the connection log and send it "
                 "with a report.");
    case CAR_END_PHONE:
        return _("Something went wrong on the phone. Please save the connection log and send it with a report.");
    }
    return "";
}

static void
set_state (CarSession *s, CarState state)
{
    if (s->state == state)
        return;
    s->state = state;
    car_log_add (s->log, "state: %s", car_state_name (state));
    if (s->cb.state_changed)
        s->cb.state_changed (s->user, state);
}

/* ---- writing ---- */

static void write_next (CarSession *s);

static void
written (GObject *source, GAsyncResult *result, gpointer data)
{
    CarSession *s = data;
    g_autoptr (GError) error = NULL;
    bool ok = g_output_stream_write_all_finish (G_OUTPUT_STREAM (source), result, NULL, &error);
    s->writing = false;
    if (s->state == CAR_STATE_ENDED) {
        g_queue_clear_full (&s->out, (GDestroyNotify) g_bytes_unref);
        session_unref (s);
        return;
    }
    if (!ok) {
        end_session (s, CAR_END_DISCONNECTED, error->message);
    } else {
        g_bytes_unref (g_queue_pop_head (&s->out));
        if (g_queue_is_empty (&s->out) && s->end_after_write != CAR_END_NONE)
            end_session (s, s->end_after_write, "the head unit said bye");
        else
            write_next (s);
    }
    session_unref (s);
}

static void
write_next (CarSession *s)
{
    if (s->writing || g_queue_is_empty (&s->out) || s->state == CAR_STATE_ENDED)
        return;
    GBytes *b = g_queue_peek_head (&s->out);
    gsize n;
    const void *d = g_bytes_get_data (b, &n);
    s->writing = true;
    g_output_stream_write_all_async (g_io_stream_get_output_stream (s->stream), d, n, G_PRIORITY_DEFAULT, s->cancel,
                                     written, session_ref (s));
}

static bool
crypt_out (void *user, const uint8_t *in, size_t len, GByteArray *out, GError **error)
{
    CarSession *s = user;
    return car_tls_encrypt (s->tls, in, len, out, error);
}

static bool
crypt_in (void *user, const uint8_t *in, size_t len, GByteArray *out, GError **error)
{
    CarSession *s = user;
    if (!s->tls) {
        g_set_error (error, CAR_WIRE_ERROR, CAR_WIRE_ERROR_CRYPTO, "an encrypted frame before TLS");
        return false;
    }
    return car_tls_decrypt (s->tls, in, len, out, error);
}

/* A message to the head unit. control: the channel-control flag (channel open). Encrypted once TLS is done, apart
 * from the version and handshake messages. */
static void
send_raw (CarSession *s, uint8_t channel, bool control, bool encrypt, uint16_t id, const uint8_t *body, size_t len)
{
    if (s->state == CAR_STATE_ENDED)
        return;
    GByteArray *out = g_byte_array_new ();
    g_autoptr (GError) error = NULL;
    if (!car_wire_pack (s->wire, channel, control, encrypt, id, body, len, out, &error)) {
        g_byte_array_unref (out);
        end_session (s, CAR_END_PHONE, error->message);
        return;
    }
    g_queue_push_tail (&s->out, g_byte_array_free_to_bytes (out));
    write_next (s);
}

/* send a built body, and free it */
static void
send_msg (CarSession *s, uint8_t channel, uint16_t id, GByteArray *body)
{
    send_raw (s, channel, false, s->encrypted, id, body->data, body->len);
    g_byte_array_unref (body);
}

/* ---- the end ---- */

static void
channel_free (Channel *c)
{
    g_queue_clear_full (&c->chunks, (GDestroyNotify) g_bytes_unref);
    g_free (c);
}

static void
end_session (CarSession *s, CarEnd end, const char *detail)
{
    if (s->state == CAR_STATE_ENDED)
        return;
    s->end = end;
    car_log_add (s->log, "end: %d (%s)%s%s", end,
                 end == CAR_END_BYE ? "bye" : end == CAR_END_DISCONNECTED ? "disconnected" :
                 end == CAR_END_CERT_REFUSED ? "certificate refused" : end == CAR_END_VERSION ? "version" :
                 end == CAR_END_PROTOCOL ? "protocol" : end == CAR_END_NO_SCREEN ? "no screen" :
                 end == CAR_END_PHONE ? "phone" : "none",
                 detail ? ": " : "", detail ? detail : "");
    set_state (s, CAR_STATE_ENDED);
    g_clear_handle_id (&s->ping_id, g_source_remove);
    g_clear_handle_id (&s->focus_wait_id, g_source_remove);
    g_clear_handle_id (&s->audio_pump_id, g_source_remove);
    g_clear_handle_id (&s->release_id, g_source_remove);
    g_cancellable_cancel (s->cancel);
    /* what is queued is dropped, apart from what is being written (written() lets it go); the stream is closed */
    GBytes *head = s->writing ? g_queue_pop_head (&s->out) : NULL;
    g_queue_clear_full (&s->out, (GDestroyNotify) g_bytes_unref);
    if (head)
        g_queue_push_head (&s->out, head);
    g_io_stream_close_async (s->stream, G_PRIORITY_DEFAULT, NULL, NULL, NULL);
    if (s->cb.ended)
        s->cb.ended (s->user, end, detail);
}

/* ---- the control channel ---- */

static void
send_discovery_request (CarSession *s)
{
    /* "VibeOS" on the car's screen: the label of the projection and the phone's name */
    send_msg (s, CAR_CHANNEL_CONTROL, CAR_MSG_DISCOVERY_REQUEST,
              car_msg_discovery_request ("VibeOS", "VibeOS", s->icons[0], s->icons[1], s->icons[2]));
    set_state (s, CAR_STATE_DISCOVERY);
}

static void
on_version (CarSession *s, const uint8_t *body, size_t len)
{
    uint16_t major, minor;
    if (!car_msg_read_version (body, len, &major, &minor)) {
        end_session (s, CAR_END_PROTOCOL, "a version request that is not 4 bytes");
        return;
    }
    car_log_add (s->log, "head unit protocol version %u.%u", major, minor);
    if (major != CAR_VERSION_MAJOR) {
        g_autoptr (GByteArray) b = car_msg_version_response (CAR_VERSION_MAJOR, CAR_VERSION_MINOR,
                                                             CAR_VERSION_MISMATCH);
        send_raw (s, CAR_CHANNEL_CONTROL, false, false, CAR_MSG_VERSION_RESPONSE, b->data, b->len);
        g_autofree char *d = g_strdup_printf ("the head unit speaks %u.%u", major, minor);
        end_session (s, CAR_END_VERSION, d);
        return;
    }
    /* answer with the same minor version, or Car's if the head unit's is newer */
    uint16_t answer = MIN (minor, (uint16_t) CAR_VERSION_MINOR);
    g_autoptr (GByteArray) b = car_msg_version_response (CAR_VERSION_MAJOR, answer, CAR_VERSION_MATCH);
    send_raw (s, CAR_CHANNEL_CONTROL, false, false, CAR_MSG_VERSION_RESPONSE, b->data, b->len);
    car_log_add (s->log, "answered %u.%u", CAR_VERSION_MAJOR, answer);

    g_autoptr (GError) error = NULL;
    s->tls = car_tls_new (s->identity_dir, &error);
    if (!s->tls) {
        end_session (s, CAR_END_PHONE, error->message);
        return;
    }
    set_state (s, CAR_STATE_HANDSHAKE);
}

static void
on_tls (CarSession *s, const uint8_t *body, size_t len)
{
    if (!s->tls || (s->state != CAR_STATE_HANDSHAKE && s->state != CAR_STATE_AUTH)) {
        end_session (s, CAR_END_PROTOCOL, "a handshake record before the version");
        return;
    }
    g_autoptr (GByteArray) out = g_byte_array_new ();
    g_autoptr (GError) error = NULL;
    CarTlsStep step = car_tls_handshake (s->tls, body, len, out, &error);
    if (out->len) {
        send_raw (s, CAR_CHANNEL_CONTROL, false, false, CAR_MSG_TLS, out->data, out->len);
        s->sent_certificate = true;
    }
    if (step == CAR_TLS_FAILED) {
        bool refused = g_error_matches (error, CAR_TLS_ERROR, CAR_TLS_ERROR_REFUSED);
        end_session (s, refused ? CAR_END_CERT_REFUSED : CAR_END_PROTOCOL, error->message);
        return;
    }
    if (step == CAR_TLS_DONE && s->state == CAR_STATE_HANDSHAKE) {
        g_autofree char *how = car_tls_describe (s->tls);
        g_autofree char *issuer = car_tls_peer_issuer (s->tls);
        car_log_add (s->log, "TLS done: %s; the head unit's certificate is issued by %s", how,
                     issuer ? issuer : "(no certificate)");
        set_state (s, CAR_STATE_AUTH);
    }
}

static void
on_auth_complete (CarSession *s, const uint8_t *body, size_t len)
{
    int status = (int) car_msg_read_field1 (body, len, 0);
    car_log_add (s->log, "auth complete: status %d", status);
    if (status == CAR_STATUS_OK) {
        s->encrypted = true;
        send_discovery_request (s);
        return;
    }
    /* The statuses that are about the phone's certificate, and older head units' only failure (1). */
    bool certificate = status == CAR_STATUS_FAIL || status == CAR_STATUS_CERTIFICATE_ERROR ||
                       status == CAR_STATUS_AUTHENTICATION_FAILURE || status == CAR_STATUS_CERT_NOT_YET_VALID ||
                       status == CAR_STATUS_CERT_EXPIRED;
    g_autofree char *d = g_strdup_printf ("the head unit did not accept the phone in auth complete, status %d%s", status,
                                          status == CAR_STATUS_AUTHENTICATION_FAILURE ? " (authentication failure)" :
                                          status == CAR_STATUS_CERT_NOT_YET_VALID ? " (certificate not yet valid)" :
                                          status == CAR_STATUS_CERT_EXPIRED ? " (certificate expired)" : "");
    end_session (s, status == CAR_STATUS_NO_COMPATIBLE_VERSION ? CAR_END_VERSION :
                    certificate ? CAR_END_CERT_REFUSED : CAR_END_PROTOCOL, d);
}

static int
choose_video_config (CarSession *s, Channel *c, GArray *indices)
{
    GArray *configs = c->service->video_configs;
    /* the head unit's preference first, then its list in order: the first H.264 one Car can encode */
    for (int pass = 0; pass < 2; pass++) {
        guint n = pass == 0 ? (indices ? indices->len : 0) : configs->len;
        for (guint i = 0; i < n; i++) {
            guint index = pass == 0 ? g_array_index (indices, uint32_t, i) : i;
            if (index >= configs->len)
                continue;
            const CarVideoConfig *v = &g_array_index (configs, CarVideoConfig, index);
            if (v->codec == CAR_CODEC_H264_BP && v->width && (int64_t) v->width * v->height <= MAX_ENCODE_PIXELS)
                return (int) index;
        }
    }
    return -1;
}

static void
open_channel (CarSession *s, CarService *service, int audio_stream)
{
    Channel *c = g_new0 (Channel, 1);
    c->service = service;
    c->channel = service->channel;
    c->kind = service->kind;
    c->audio_stream = audio_stream;
    c->max_unacked = 1;
    g_queue_init (&c->chunks);
    if (s->channels[c->channel]) {
        car_log_add (s->log, "channel %u is offered twice: the second is not used", c->channel);
        channel_free (c);
        return;
    }
    s->channels[c->channel] = c;
    g_autoptr (GByteArray) b = car_msg_channel_open_request (c->channel);
    send_raw (s, c->channel, true, s->encrypted, CAR_MSG_CHANNEL_OPEN_REQUEST, b->data, b->len);
}

static gboolean
send_phone_ping (gpointer data)
{
    CarSession *s = data;
    s->last_ping_sent = g_get_monotonic_time ();
    s->pings_unanswered++;
    send_msg (s, CAR_CHANNEL_CONTROL, CAR_MSG_PING_REQUEST, car_msg_ping (s->last_ping_sent));
    return G_SOURCE_CONTINUE;
}

static void
on_discovery (CarSession *s, const uint8_t *body, size_t len)
{
    g_autoptr (GError) error = NULL;
    s->hu = car_head_unit_parse (body, len, &error);
    if (!s->hu) {
        g_autofree char *shape = car_log_shape (body, len);
        car_log_add (s->log, "service discovery response (%zu bytes) unreadable: %s", len, shape);
        end_session (s, CAR_END_PROTOCOL, error->message);
        return;
    }
    CarHeadUnit *hu = s->hu;
    car_log_add (s->log, "car: %s / %s / %s", hu->car_make ? hu->car_make : "-", hu->car_model ? hu->car_model : "-",
                 hu->car_year ? hu->car_year : "-");
    car_log_add (s->log, "head unit: %s / %s, software %s / %s, driver position %d%s",
                 hu->hu_make ? hu->hu_make : "-", hu->hu_model ? hu->hu_model : "-",
                 hu->hu_sw_version ? hu->hu_sw_version : "-", hu->hu_sw_build ? hu->hu_sw_build : "-",
                 hu->driver_position, hu->hide_clock ? ", hides the phone's clock" : "");
    for (guint i = 0; i < hu->services->len; i++) {
        g_autofree char *d = car_service_describe (hu->services->pdata[i]);
        car_log_add (s->log, "service %s", d);
    }
    if (s->cb.head_unit)
        s->cb.head_unit (s->user, hu);

    CarService *video = car_head_unit_find (hu, CAR_SERVICE_MEDIA_SINK, 0);
    if (!video) {
        end_session (s, CAR_END_NO_SCREEN, "no video sink for the main display");
        return;
    }
    set_state (s, CAR_STATE_RUNNING);
    /* the services Car uses now; the others are told in the log */
    for (guint i = 0; i < hu->services->len; i++) {
        CarService *service = hu->services->pdata[i];
        switch (service->kind) {
        case CAR_SERVICE_MEDIA_SINK:
            if (service == video)
                open_channel (s, service, 0);
            else if (service->audio_configs && service->audio_configs->len && service->codec == CAR_CODEC_PCM &&
                     !(service->video_configs && service->video_configs->len))
                open_channel (s, service, service->audio_stream);
            else
                car_log_add (s->log, "channel %u not used: a media sink Car does not use yet", service->channel);
            break;
        case CAR_SERVICE_INPUT:
        case CAR_SERVICE_SENSORS:
            open_channel (s, service, 0);
            break;
        case CAR_SERVICE_MEDIA_SOURCE:
            /* the first microphone with 16-bit sound */
            if (!s->mic && service->audio_configs && service->audio_configs->len &&
                g_array_index (service->audio_configs, CarAudioConfig, 0).bits == 16) {
                open_channel (s, service, 0);
                s->mic = s->channels[service->channel];
            } else {
                car_log_add (s->log, "channel %u not used: a microphone Car does not use", service->channel);
            }
            break;
        default:
            car_log_add (s->log, "channel %u not used yet: %s", service->channel,
                         car_service_kind_name (service->kind));
            break;
        }
    }
    s->video = s->channels[video->channel];
    s->ping_id = g_timeout_add (PHONE_PING_MS, send_phone_ping, s);
}

static void
on_audio_focus (CarSession *s, const uint8_t *body, size_t len)
{
    int state = (int) car_msg_read_field1 (body, len, 0);
    bool gain = state == CAR_FOCUS_STATE_GAIN || state == CAR_FOCUS_STATE_GAIN_TRANSIENT ||
                state == CAR_FOCUS_STATE_GAIN_MEDIA_ONLY || state == CAR_FOCUS_STATE_GAIN_TRANSIENT_GUIDANCE_ONLY;
    car_log_add (s->log, "audio focus: %d", state);
    s->focus_held = gain;
    if (gain && s->focus_requested) {
        g_clear_handle_id (&s->focus_wait_id, g_source_remove);
        pump_audio (s);
    }
}

static void
on_control (CarSession *s, bool encrypted, uint16_t id, const uint8_t *body, size_t len)
{
    switch (id) {
    case CAR_MSG_VERSION_REQUEST:
        if (s->state != CAR_STATE_VERSION) {
            car_log_add (s->log, "a second version request: ignored");
            return;
        }
        on_version (s, body, len);
        return;
    case CAR_MSG_TLS:
        on_tls (s, body, len);
        return;
    case CAR_MSG_AUTH_COMPLETE:
        on_auth_complete (s, body, len);
        return;
    case CAR_MSG_DISCOVERY_RESPONSE:
        if (s->state != CAR_STATE_DISCOVERY) {
            car_log_add (s->log, "a service discovery response in state %s: ignored", car_state_name (s->state));
            return;
        }
        on_discovery (s, body, len);
        return;
    case CAR_MSG_PING_REQUEST: {
        GByteArray *b = car_msg_ping (car_msg_read_field1 (body, len, 0));
        send_msg (s, CAR_CHANNEL_CONTROL, CAR_MSG_PING_RESPONSE, b);
        return;
    }
    case CAR_MSG_PING_RESPONSE:
        if (s->pings_unanswered == 1 || s->frames_sent < 2)
            car_log_add (s->log, "ping answered in %" G_GINT64_FORMAT " ms",
                         (g_get_monotonic_time () - car_msg_read_field1 (body, len, 0)) / 1000);
        s->pings_unanswered = 0;
        return;
    case CAR_MSG_NAV_FOCUS_REQUEST: {
        int type = (int) car_msg_read_field1 (body, len, CAR_NAV_FOCUS_PROJECTED);
        car_log_add (s->log, "navigation focus requested by the head unit: %d", type);
        send_msg (s, CAR_CHANNEL_CONTROL, CAR_MSG_NAV_FOCUS, car_msg_nav_focus (type));
        return;
    }
    case CAR_MSG_NAV_FOCUS:
        car_log_add (s->log, "navigation focus: %d", (int) car_msg_read_field1 (body, len, 0));
        return;
    case CAR_MSG_BYEBYE_REQUEST:
        car_log_add (s->log, "the head unit ends the session, reason %d", (int) car_msg_read_field1 (body, len, 0));
        send_msg (s, CAR_CHANNEL_CONTROL, CAR_MSG_BYEBYE_RESPONSE, car_msg_empty ());
        /* the answer goes out before the stream closes */
        s->closing = true;
        s->end_after_write = CAR_END_BYE;
        return;
    case CAR_MSG_BYEBYE_RESPONSE:
        end_session (s, CAR_END_BYE, "the phone said bye");
        return;
    case CAR_MSG_AUDIO_FOCUS:
        on_audio_focus (s, body, len);
        return;
    case CAR_MSG_CHANNEL_CLOSED:
        car_log_add (s->log, "the head unit closed a channel");
        return;
    case CAR_MSG_VOICE_SESSION:
    case CAR_MSG_BATTERY_STATUS:
    case CAR_MSG_CALL_AVAILABILITY:
    case CAR_MSG_DISCOVERY_UPDATE:
    default: {
        g_autofree char *shape = car_log_shape (body, len);
        car_log_add (s->log, "control message %u (%zu bytes) not handled: %s", id, len, shape);
        return;
    }
    }
}

/* ---- media ---- */

static void
on_channel_open (CarSession *s, Channel *c, const uint8_t *body, size_t len)
{
    int status = (int) car_msg_read_field1 (body, len, 0);
    car_log_add (s->log, "channel %u (%s) open: status %d", c->channel, car_service_kind_name (c->kind), status);
    if (status != CAR_STATUS_OK)
        return;
    c->open = true;
    switch (c->kind) {
    case CAR_SERVICE_MEDIA_SINK:
        send_msg (s, c->channel, CAR_MEDIA_SETUP,
                  car_msg_media_setup (c->audio_stream ? c->service->codec : CAR_CODEC_H264_BP));
        break;
    case CAR_SERVICE_MEDIA_SOURCE:
        send_msg (s, c->channel, CAR_MEDIA_SETUP, car_msg_media_setup (CAR_CODEC_PCM));
        break;
    case CAR_SERVICE_INPUT: {
        /* Always, even for a head unit with no keys: some start sending touches only once a binding came (OpenAuto
         * among them, InputService::onBindingRequest). */
        GArray *keys = c->service->keycodes;
        send_msg (s, c->channel, CAR_INPUT_BIND_REQUEST,
                  car_msg_key_binding (keys ? (const uint32_t *) (void *) keys->data : NULL, keys ? keys->len : 0));
        break;
    }
    case CAR_SERVICE_SENSORS: {
        GArray *types = c->service->sensors;
        for (guint i = 0; types && i < types->len; i++) {
            int type = g_array_index (types, int, i);
            if (type == CAR_SENSOR_DRIVING_STATUS || type == CAR_SENSOR_NIGHT_MODE)
                send_msg (s, c->channel, CAR_SENSOR_START_REQUEST, car_msg_sensor_request (type, 0));
        }
        break;
    }
    default:
        break;
    }
}

static void
start_video (CarSession *s, Channel *c, GArray *indices)
{
    int index = choose_video_config (s, c, indices);
    if (index < 0) {
        end_session (s, CAR_END_NO_SCREEN, "no video configuration with H.264 at a size Car can encode");
        return;
    }
    const CarVideoConfig *v = &g_array_index (c->service->video_configs, CarVideoConfig, index);
    c->config_index = index;
    c->session_id = ++s->next_session_id;
    send_msg (s, c->channel, CAR_MEDIA_START, car_msg_media_start (c->session_id, index));
    c->started = true;

    CarVideoSetup setup = {
        .width = v->width,
        .height = v->height,
        .margin_width = CLAMP (v->margin_width, 0, v->width / 2),
        .margin_height = CLAMP (v->margin_height, 0, v->height / 2),
        .density = v->density > 0 ? v->density : 160,
        .max_fps = 30,
    };
    CarService *input = car_head_unit_find (s->hu, CAR_SERVICE_INPUT, 0);
    setup.touch_width = input && input->touch_width > 0 ? input->touch_width : setup.width - setup.margin_width;
    setup.touch_height = input && input->touch_height > 0 ? input->touch_height : setup.height - setup.margin_height;
    car_log_add (s->log, "video: configuration %d, %dx%d, margins %dx%d, %d dpi, touch %dx%d, %d unacked", index,
                 setup.width, setup.height, setup.margin_width, setup.margin_height, setup.density, setup.touch_width,
                 setup.touch_height, c->max_unacked);
    if (s->cb.video_start)
        s->cb.video_start (s->user, &setup);
    if (s->cb.video_ready && car_session_video_can_send (s))
        s->cb.video_ready (s->user);
}

static void
on_media (CarSession *s, Channel *c, uint16_t id, const uint8_t *body, size_t len)
{
    switch (id) {
    case CAR_MEDIA_CONFIG: {
        CarMediaConfig config;
        car_msg_read_media_config (body, len, &config);
        car_log_add (s->log, "channel %u media config: status %d, %d unacked, %u preferred", c->channel,
                     config.status, config.max_unacked, config.indices->len);
        c->max_unacked = config.max_unacked;
        /* a head unit that is not ready yet sends another configuration when it is */
        if (config.status == CAR_MEDIA_READY && !c->ready) {
            c->ready = true;
            if (!c->audio_stream)
                start_video (s, c, config.indices);
            else if (s->cb.audio_ready)
                s->cb.audio_ready (s->user);
        }
        car_media_config_clear (&config);
        return;
    }
    case CAR_MEDIA_ACK: {
        int session, count;
        car_msg_read_ack (body, len, &session, &count);
        c->in_flight = MAX (0, c->in_flight - count);
        if (c == s->video) {
            if (s->cb.video_ready && car_session_video_can_send (s))
                s->cb.video_ready (s->user);
        } else {
            pump_audio (s);
        }
        return;
    }
    case CAR_MEDIA_VIDEO_FOCUS: {
        int mode = (int) car_msg_read_field1 (body, len, CAR_FOCUS_PROJECTED);
        bool projected = mode == CAR_FOCUS_PROJECTED || mode == 4;
        car_log_add (s->log, "video focus: %d (%s)", mode, projected ? "projected" : "the car's own screens");
        bool was = s->projected;
        s->projected = projected;
        if (was != projected && s->cb.video_focus)
            s->cb.video_focus (s->user, projected);
        if (projected && s->cb.video_ready && car_session_video_can_send (s))
            s->cb.video_ready (s->user);
        return;
    }
    default: {
        g_autofree char *shape = car_log_shape (body, len);
        car_log_add (s->log, "channel %u media message 0x%04x (%zu bytes) not handled: %s", c->channel, id, len,
                     shape);
        return;
    }
    }
}

static void
send_mic_request (CarSession *s)
{
    Channel *c = s->mic;
    if (!c || !c->ready || c->started == s->mic_wanted)
        return;
    car_log_add (s->log, "microphone: %s", s->mic_wanted ? "open" : "close");
    send_msg (s, c->channel, CAR_MEDIA_MIC_REQUEST, car_msg_mic_request (s->mic_wanted, MAX (c->max_unacked, 1)));
    /* what the car answers says if it opened; closing, it may say nothing */
    c->started = s->mic_wanted;
    if (!s->mic_wanted && s->cb.mic_state)
        s->cb.mic_state (s->user, false);
}

/* the car's microphone: its configuration, its answer to an open, and its sound */
static void
on_mic (CarSession *s, Channel *c, uint16_t id, const uint8_t *body, size_t len)
{
    switch (id) {
    case CAR_MEDIA_CONFIG: {
        CarMediaConfig config;
        car_msg_read_media_config (body, len, &config);
        car_log_add (s->log, "channel %u (microphone) config: status %d, %d unacked", c->channel, config.status,
                     config.max_unacked);
        c->max_unacked = config.max_unacked;
        /* OpenAuto says 0 here, which is its "OK"; others 2, the media "ready" */
        bool was = c->ready;
        if (config.status == CAR_MEDIA_READY || config.status == CAR_STATUS_OK)
            c->ready = true;
        car_media_config_clear (&config);
        if (c->ready && !was && s->cb.audio_ready)
            s->cb.audio_ready (s->user);
        send_mic_request (s);
        return;
    }
    case CAR_MEDIA_MIC_RESPONSE: {
        CarPbReader r;
        CarPbField f;
        int session = 0, value = -1;
        car_pb_reader_init (&r, body, len);
        while (car_pb_next (&r, &f))
            if (f.wire == CAR_PB_VARINT && f.number == 1)
                session = (int) f.varint;
            else if (f.wire == CAR_PB_VARINT && f.number == 2)
                value = (int) f.varint;
        c->session_id = session;
        bool open = value == 0 && c->started;
        car_log_add (s->log, "microphone: %s (session %d, %d)", open ? "open" : c->started ? "not opened" : "closed",
                     session, value);
        if (!open)
            c->started = false;
        if (s->cb.mic_state)
            s->cb.mic_state (s->user, open);
        return;
    }
    case CAR_MEDIA_DATA:
    case CAR_MEDIA_CODEC_CONFIG: {
        /* DATA has a timestamp first */
        size_t skip = id == CAR_MEDIA_DATA ? 8 : 0;
        if (len > skip && c->started && s->cb.mic_data)
            s->cb.mic_data (s->user, body + skip, len - skip);
        send_msg (s, c->channel, CAR_MEDIA_ACK, car_msg_media_ack (c->session_id, 1));
        return;
    }
    default: {
        g_autofree char *shape = car_log_shape (body, len);
        car_log_add (s->log, "channel %u microphone message 0x%04x (%zu bytes) not handled: %s", c->channel, id, len,
                     shape);
        return;
    }
    }
}

static void
on_input (CarSession *s, Channel *c, uint16_t id, const uint8_t *body, size_t len)
{
    if (id == CAR_INPUT_REPORT) {
        CarInput input;
        if (!car_msg_read_input (body, len, &input)) {
            car_log_add (s->log, "an input report Car could not read (%zu bytes)", len);
            return;
        }
        if (input.has_touch && (input.action == CAR_TOUCH_DOWN || input.action == CAR_TOUCH_UP))
            car_log_add (s->log, "touch %s, %d pointers", input.action == CAR_TOUCH_DOWN ? "down" : "up",
                         input.n_pointers);
        for (int i = 0; i < input.n_keys; i++)
            car_log_add (s->log, "key %u %s%s", input.keys[i].keycode, input.keys[i].down ? "down" : "up",
                         input.keys[i].long_press ? " (long)" : "");
        if (s->cb.input)
            s->cb.input (s->user, &input);
    } else if (id == CAR_INPUT_BIND_RESPONSE) {
        car_log_add (s->log, "key binding: status %d", (int) car_msg_read_field1 (body, len, 0));
    } else {
        car_log_add (s->log, "input message 0x%04x (%zu bytes) not handled", id, len);
    }
}

static void
on_sensor (CarSession *s, Channel *c, uint16_t id, const uint8_t *body, size_t len)
{
    if (id == CAR_SENSOR_START_RESPONSE) {
        car_log_add (s->log, "sensor start: status %d", (int) car_msg_read_field1 (body, len, 0));
    } else if (id == CAR_SENSOR_BATCH) {
        int driving, night;
        car_msg_read_sensors (body, len, &driving, &night);
        if (driving < 0)
            driving = s->driving_status;
        if (night < 0)
            night = s->night;
        if (driving != s->driving_status || night != s->night) {
            car_log_add (s->log, "driving status %d, night %d", driving, night);
            s->driving_status = driving;
            s->night = night;
            if (s->cb.driving)
                s->cb.driving (s->user, driving, night);
        }
    } else {
        /* the values are not logged: the location is among them */
        car_log_add (s->log, "sensor message 0x%04x (%zu bytes) not handled", id, len);
    }
}

static void
on_message (void *user, uint8_t channel, bool encrypted, bool control, const uint8_t *payload, size_t len)
{
    CarSession *s = user;
    if (s->state == CAR_STATE_ENDED)
        return;
    uint16_t id = car_wire_message_id (payload, len);
    const uint8_t *body = payload + 2;
    size_t body_len = len >= 2 ? len - 2 : 0;
    if (len < 2) {
        car_log_add (s->log, "channel %u: a message without an id", channel);
        return;
    }
    if (channel == CAR_CHANNEL_CONTROL) {
        on_control (s, encrypted, id, body, body_len);
        return;
    }
    Channel *c = s->channels[channel];
    if (!c) {
        car_log_add (s->log, "channel %u: message 0x%04x for a channel Car did not open", channel, id);
        return;
    }
    if (id == CAR_MSG_CHANNEL_OPEN_RESPONSE) {
        on_channel_open (s, c, body, body_len);
        return;
    }
    switch (c->kind) {
    case CAR_SERVICE_MEDIA_SINK: on_media (s, c, id, body, body_len); break;
    case CAR_SERVICE_INPUT: on_input (s, c, id, body, body_len); break;
    case CAR_SERVICE_SENSORS: on_sensor (s, c, id, body, body_len); break;
    case CAR_SERVICE_MEDIA_SOURCE: on_mic (s, c, id, body, body_len); break;
    default: car_log_add (s->log, "channel %u: message 0x%04x not handled", channel, id); break;
    }
}

/* ---- reading ---- */

static void read_next (CarSession *s);

static void read_bytes (CarSession *s, GBytes *bytes, GError *error);

static void
on_read (GObject *source, GAsyncResult *result, gpointer data)
{
    CarSession *s = data;
    g_autoptr (GError) error = NULL;
    g_autoptr (GBytes) bytes = g_input_stream_read_bytes_finish (G_INPUT_STREAM (source), result, &error);
    if (s->state != CAR_STATE_ENDED)
        read_bytes (s, bytes, error);
    session_unref (s);
}

static void
read_bytes (CarSession *s, GBytes *bytes, GError *error)
{
    if (!bytes) {
        end_session (s, CAR_END_DISCONNECTED, error->message);
        return;
    }
    if (g_bytes_get_size (bytes) == 0) {
        /* The head unit closed the link. Right after the phone's certificate went, or after TLS but before it
         * accepted the phone, that is how head units that check the certificate refuse it. */
        if (s->state == CAR_STATE_AUTH || (s->state == CAR_STATE_HANDSHAKE && s->sent_certificate))
            end_session (s, CAR_END_CERT_REFUSED,
                         "the head unit closed the connection after receiving the phone's certificate");
        else
            end_session (s, s->closing ? CAR_END_BYE : CAR_END_DISCONNECTED, "the head unit closed the connection");
        return;
    }
    gsize n;
    const uint8_t *d = g_bytes_get_data (bytes, &n);
    g_autoptr (GError) wire_error = NULL;
    if (!car_wire_feed (s->wire, d, n, &wire_error)) {
        end_session (s, CAR_END_PROTOCOL, wire_error->message);
        return;
    }
    read_next (s);
}

static void
read_next (CarSession *s)
{
    if (s->state == CAR_STATE_ENDED)
        return;
    g_input_stream_read_bytes_async (g_io_stream_get_input_stream (s->stream), 65536, G_PRIORITY_DEFAULT, s->cancel,
                                     on_read, session_ref (s));
}

/* ---- the session ---- */

CarSession *
car_session_new (GIOStream *stream, const char *transport, const char *identity_dir, CarLog *log,
                 const CarSessionCallbacks *callbacks, void *user)
{
    CarSession *s = g_new0 (CarSession, 1);
    s->refs = 1;
    s->stream = g_object_ref (stream);
    s->transport = g_strdup (transport);
    s->identity_dir = g_strdup (identity_dir);
    s->log = log;
    s->cb = *callbacks;
    s->user = user;
    s->cancel = g_cancellable_new ();
    s->wire = car_wire_new (crypt_out, crypt_in, on_message, s);
    s->projected = true;
    s->driving_status = -1;
    s->night = -1;
    g_queue_init (&s->out);
    return s;
}

static void
session_unref (CarSession *s)
{
    if (--s->refs > 0)
        return;
    for (int i = 0; i < 256; i++)
        if (s->channels[i])
            channel_free (s->channels[i]);
    g_queue_clear_full (&s->out, (GDestroyNotify) g_bytes_unref);
    car_wire_free (s->wire);
    car_tls_free (s->tls);
    car_head_unit_free (s->hu);
    g_clear_pointer (&s->codec_config, g_bytes_unref);
    g_object_unref (s->cancel);
    g_object_unref (s->stream);
    g_free (s->transport);
    g_free (s->identity_dir);
    for (int i = 0; i < 3; i++)
        g_clear_pointer (&s->icons[i], g_bytes_unref);
    g_free (s);
}

void
car_session_free (CarSession *s)
{
    if (!s)
        return;
    /* no more callbacks; pending reads and writes end with the cancellation and drop their references */
    memset (&s->cb, 0, sizeof s->cb);
    if (s->state != CAR_STATE_ENDED)
        end_session (s, CAR_END_BYE, "the phone closed the session");
    session_unref (s);
}

void
car_session_set_icons (CarSession *s, GBytes *small, GBytes *medium, GBytes *large)
{
    GBytes *icons[3] = { small, medium, large };
    for (int i = 0; i < 3; i++) {
        g_clear_pointer (&s->icons[i], g_bytes_unref);
        s->icons[i] = icons[i] ? g_bytes_ref (icons[i]) : NULL;
    }
}

void
car_session_start (CarSession *s)
{
    car_log_begin (s->log, s->transport);
    s->state = CAR_STATE_VERSION;
    car_log_add (s->log, "state: %s", car_state_name (s->state));
    read_next (s);
}

static gboolean
bye_timeout (gpointer data)
{
    CarSession *s = data;
    s->release_id = 0;
    end_session (s, CAR_END_BYE, "the head unit did not answer the phone's bye");
    return G_SOURCE_REMOVE;
}

void
car_session_stop (CarSession *s)
{
    if (s->state == CAR_STATE_ENDED)
        return;
    if (!s->encrypted) {
        end_session (s, CAR_END_BYE, "the phone stopped before the session began");
        return;
    }
    car_log_add (s->log, "the phone ends the session");
    send_msg (s, CAR_CHANNEL_CONTROL, CAR_MSG_BYEBYE_REQUEST, car_msg_byebye (CAR_BYEBYE_USER));
    s->closing = true;
    g_clear_handle_id (&s->release_id, g_source_remove);
    s->release_id = g_timeout_add (1500, bye_timeout, s);
}

CarState
car_session_get_state (CarSession *s)
{
    return s->state;
}

void
car_session_show_native (CarSession *s)
{
    Channel *c = s->video;
    if (s->state != CAR_STATE_RUNNING || !c)
        return;
    car_log_add (s->log, "the phone gives the screen back to the car");
    send_msg (s, c->channel, CAR_MEDIA_VIDEO_FOCUS_REQUEST,
              car_msg_video_focus_request (CAR_FOCUS_NATIVE, CAR_FOCUS_REASON_LAUNCH_NATIVE));
}

/* ---- video ---- */

bool
car_session_video_can_send (CarSession *s)
{
    Channel *c = s->video;
    return s->state == CAR_STATE_RUNNING && c && c->started && s->projected && c->in_flight < c->max_unacked;
}

/* the NAL units of an Annex B access unit: parameter sets to config, the rest to frame */
static void
split_au (const uint8_t *au, size_t len, GByteArray *config, GByteArray *frame)
{
    static const uint8_t start[4] = { 0, 0, 0, 1 };
    size_t i = 0;
    /* find each start code; a NAL runs to the next one */
    size_t nal = SIZE_MAX;
    while (i + 3 <= len) {
        if (au[i] == 0 && au[i + 1] == 0 && au[i + 2] == 1) {
            size_t end = i;
            /* a 4-byte start code's leading zero belongs to it */
            if (end > 0 && au[end - 1] == 0)
                end--;
            if (nal != SIZE_MAX && end > nal) {
                int type = au[nal] & 0x1f;
                GByteArray *to = (type == 7 || type == 8) ? config : frame;
                if (type != 9) {   /* access unit delimiters are left out */
                    g_byte_array_append (to, start, 4);
                    g_byte_array_append (to, au + nal, (guint) (end - nal));
                }
            }
            i += 3;
            nal = i;
            continue;
        }
        i++;
    }
    if (nal != SIZE_MAX && nal < len) {
        int type = au[nal] & 0x1f;
        GByteArray *to = (type == 7 || type == 8) ? config : frame;
        if (type != 9) {
            g_byte_array_append (to, start, 4);
            g_byte_array_append (to, au + nal, (guint) (len - nal));
        }
    }
}

void
car_session_send_video (CarSession *s, const uint8_t *au, size_t len, int64_t time_us)
{
    Channel *c = s->video;
    if (s->state != CAR_STATE_RUNNING || !c || !c->started)
        return;
    g_autoptr (GByteArray) config = g_byte_array_new ();
    g_autoptr (GByteArray) frame = g_byte_array_new ();
    split_au (au, len, config, frame);
    if (config->len) {
        g_autoptr (GBytes) cfg = g_bytes_new (config->data, config->len);
        if (!s->codec_config || !g_bytes_equal (cfg, s->codec_config)) {
            send_raw (s, c->channel, false, true, CAR_MEDIA_CODEC_CONFIG, config->data, config->len);
            g_clear_pointer (&s->codec_config, g_bytes_unref);
            s->codec_config = g_bytes_ref (cfg);
            car_log_add (s->log, "video codec configuration sent (%u bytes)", config->len);
        }
    }
    if (!frame->len)
        return;
    /* the frame's time, 8 bytes big-endian, then the frame */
    GByteArray *body = g_byte_array_sized_new (frame->len + 8);
    for (int b = 7; b >= 0; b--) {
        uint8_t v = (uint8_t) ((uint64_t) time_us >> (b * 8));
        g_byte_array_append (body, &v, 1);
    }
    g_byte_array_append (body, frame->data, frame->len);
    send_raw (s, c->channel, false, true, CAR_MEDIA_DATA, body->data, body->len);
    g_byte_array_unref (body);
    c->in_flight++;
    if (++s->frames_sent == 1)
        car_log_add (s->log, "first video frame sent (%u bytes)", frame->len);
}

/* ---- audio ---- */

static Channel *
audio_channel (CarSession *s, int stream)
{
    for (int i = 0; i < 256; i++) {
        Channel *c = s->channels[i];
        if (c && c->kind == CAR_SERVICE_MEDIA_SINK && c->audio_stream == stream)
            return c;
    }
    return NULL;
}

bool
car_session_audio_format (CarSession *s, int stream, int *rate, int *channels)
{
    Channel *c = audio_channel (s, stream);
    if (!c || !c->ready || !c->service->audio_configs->len)
        return false;
    const CarAudioConfig *a = &g_array_index (c->service->audio_configs, CarAudioConfig, 0);
    *rate = a->rate;
    *channels = a->channels;
    return a->bits == 16 && a->rate > 0 && a->channels > 0;
}

bool
car_session_mic_format (CarSession *s, int *rate, int *channels)
{
    Channel *c = s->mic;
    if (!c || !c->service->audio_configs->len)
        return false;
    const CarAudioConfig *a = &g_array_index (c->service->audio_configs, CarAudioConfig, 0);
    *rate = a->rate;
    *channels = a->channels;
    return a->rate > 0 && a->channels > 0;
}

void
car_session_mic (CarSession *s, bool open)
{
    s->mic_wanted = open;
    send_mic_request (s);
}

static gboolean
release_focus (gpointer data)
{
    CarSession *s = data;
    s->release_id = 0;
    for (int i = 0; i < 256; i++) {
        Channel *c = s->channels[i];
        if (c && c->audio_stream && (c->started || !g_queue_is_empty (&c->chunks)))
            return G_SOURCE_REMOVE;   /* still playing */
    }
    if (s->focus_requested) {
        send_msg (s, CAR_CHANNEL_CONTROL, CAR_MSG_AUDIO_FOCUS_REQUEST,
                  car_msg_audio_focus_request (CAR_FOCUS_REQ_RELEASE));
        s->focus_requested = false;
        s->focus_held = false;
    }
    return G_SOURCE_REMOVE;
}

static gboolean
pump_tick (gpointer data)
{
    CarSession *s = data;
    s->audio_pump_id = 0;
    pump_audio (s);
    return G_SOURCE_REMOVE;
}

static void
pump_audio (CarSession *s)
{
    if (s->state != CAR_STATE_RUNNING)
        return;
    gint64 now = g_get_monotonic_time ();
    bool waiting = false;
    for (int i = 0; i < 256; i++) {
        Channel *c = s->channels[i];
        if (!c || !c->audio_stream)
            continue;
        if (!c->started && !g_queue_is_empty (&c->chunks)) {
            if (!s->focus_held && s->focus_wait_id)
                return;   /* the head unit's answer is awaited */
            c->session_id = ++s->next_session_id;
            send_msg (s, c->channel, CAR_MEDIA_START, car_msg_media_start (c->session_id, 0));
            c->started = true;
            c->play_start = now;
            c->sent_us = 0;
        }
        if (!c->started)
            continue;
        /* send ahead of real time a little, and as the head unit's acks allow */
        while (!g_queue_is_empty (&c->chunks) && c->in_flight < c->max_unacked &&
               c->sent_us - (now - c->play_start) < AUDIO_AHEAD_US) {
            GBytes *chunk = g_queue_pop_head (&c->chunks);
            gsize n;
            const uint8_t *d = g_bytes_get_data (chunk, &n);
            GByteArray *body = g_byte_array_sized_new ((guint) n + 8);
            uint64_t t = (uint64_t) (c->play_start + c->sent_us);
            for (int b = 7; b >= 0; b--) {
                uint8_t v = (uint8_t) (t >> (b * 8));
                g_byte_array_append (body, &v, 1);
            }
            g_byte_array_append (body, d, (guint) n);
            send_raw (s, c->channel, false, true, CAR_MEDIA_DATA, body->data, body->len);
            g_byte_array_unref (body);
            c->in_flight++;
            c->sent_us += (gint64) n * 1000000 / (2 * c->channels * c->rate);
            g_bytes_unref (chunk);
        }
        if (g_queue_is_empty (&c->chunks)) {
            /* all sent: stop when it has played */
            if (now - c->play_start >= c->sent_us) {
                send_msg (s, c->channel, CAR_MEDIA_STOP, car_msg_empty ());
                c->started = false;
                c->in_flight = 0;
                g_clear_handle_id (&s->release_id, g_source_remove);
                s->release_id = g_timeout_add (500, release_focus, s);
            } else {
                waiting = true;
            }
        } else {
            waiting = true;
        }
    }
    if (waiting && !s->audio_pump_id)
        s->audio_pump_id = g_timeout_add (20, pump_tick, s);
}

static gboolean
focus_wait_over (gpointer data)
{
    CarSession *s = data;
    s->focus_wait_id = 0;
    car_log_add (s->log, "no audio focus answer: playing anyway");
    pump_audio (s);
    return G_SOURCE_REMOVE;
}

void
car_session_play_pcm (CarSession *s, int stream, GBytes *pcm)
{
    Channel *c = audio_channel (s, stream);
    int rate, channels;
    if (!c || !car_session_audio_format (s, stream, &rate, &channels)) {
        car_log_add (s->log, "audio stream %d: no ready sink, the sound is dropped", stream);
        return;
    }
    c->rate = rate;
    c->channels = channels;
    /* chunks of about 64 ms, whole frames */
    gsize n;
    const uint8_t *d = g_bytes_get_data (pcm, &n);
    gsize chunk = (gsize) (rate * channels * 2 * 64 / 1000) & ~(gsize) (channels * 2 - 1);
    for (gsize off = 0; off < n; off += chunk)
        g_queue_push_tail (&c->chunks, g_bytes_new_from_bytes (pcm, off, MIN (chunk, n - off)));
    (void) d;
    g_clear_handle_id (&s->release_id, g_source_remove);
    /* music asks for the car's speakers for good; directions and voices for a moment, the car's own sound ducked
     * under them; music that starts while a moment's focus is held asks again */
    int type = stream == CAR_AUDIO_MEDIA ? CAR_FOCUS_REQ_GAIN : CAR_FOCUS_REQ_GAIN_TRANSIENT_MAY_DUCK;
    if (!s->focus_requested || (type == CAR_FOCUS_REQ_GAIN && s->focus_type != CAR_FOCUS_REQ_GAIN)) {
        car_log_add (s->log, "audio focus asked: %s",
                     type == CAR_FOCUS_REQ_GAIN ? "for good (music)" : "for a moment, the rest ducked (a voice)");
        send_msg (s, CAR_CHANNEL_CONTROL, CAR_MSG_AUDIO_FOCUS_REQUEST, car_msg_audio_focus_request (type));
        s->focus_type = type;
        if (!s->focus_requested) {
            s->focus_requested = true;
            s->focus_wait_id = g_timeout_add (FOCUS_WAIT_MS, focus_wait_over, s);
            return;
        }
    }
    pump_audio (s);
}
