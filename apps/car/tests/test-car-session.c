/* A whole session (car-session.c) against a scripted head unit on a socket pair: the version, TLS, discovery, the
 * channels, video with flow control, a touch, a ping, a beep with audio focus, and the head unit's bye. Also how a
 * refused certificate ends. The head unit runs in a thread with blocking reads; the session on the main loop. */
#include "car-msg.h"
#include "car-pb.h"
#include "car-proto.h"
#include "car-session.h"
#include "car-tls.h"
#include "car-wire.h"

#include <gio/gunixconnection.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

typedef enum {
    HU_NORMAL,
    HU_REFUSE_STATUS,      /* auth complete with -3 */
    HU_CLOSE_AFTER_TLS,    /* hangs up after the handshake, as some head units refuse */
} HuMode;

typedef struct {
    int fd;
    HuMode mode;
    CarWire *wire;
    CarTls *tls;
    bool tls_done;
    GQueue inbox;          /* messages from the phone */
    /* what the head unit saw */
    bool version_ok, discovery_ok, label_ok;
    int opens, setups, video_starts, codec_configs, video_frames, binds, sensor_starts;
    int64_t ping_echo;
    bool focus_asked, focus_released;
    int audio_starts, audio_frames, audio_stops;
    bool bye_answered;
} Hu;

typedef struct {
    uint8_t channel;
    bool encrypted, control;
    uint16_t id;
    GBytes *body;
} Msg;

static void
msg_free (Msg *m)
{
    g_bytes_unref (m->body);
    g_free (m);
}

static void
hu_on_message (void *user, uint8_t channel, bool encrypted, bool control, const uint8_t *payload, size_t len)
{
    Hu *hu = user;
    Msg *m = g_new0 (Msg, 1);
    m->channel = channel;
    m->encrypted = encrypted;
    m->control = control;
    m->id = car_wire_message_id (payload, len);
    m->body = g_bytes_new (payload + 2, len - 2);
    g_queue_push_tail (&hu->inbox, m);
}

static bool
hu_encrypt (void *user, const uint8_t *in, size_t len, GByteArray *out, GError **error)
{
    return car_tls_encrypt (((Hu *) user)->tls, in, len, out, error);
}

static bool
hu_decrypt (void *user, const uint8_t *in, size_t len, GByteArray *out, GError **error)
{
    return car_tls_decrypt (((Hu *) user)->tls, in, len, out, error);
}

static void
hu_send (Hu *hu, uint8_t channel, bool control, uint16_t id, const void *body, size_t len)
{
    g_autoptr (GByteArray) out = g_byte_array_new ();
    g_assert_true (car_wire_pack (hu->wire, channel, control, hu->tls_done, id, body, len, out, NULL));
    for (guint off = 0; off < out->len;) {
        ssize_t n = write (hu->fd, out->data + off, out->len - off);
        g_assert_cmpint (n, >, 0);
        off += (guint) n;
    }
}

static void
hu_send_pb (Hu *hu, uint8_t channel, bool control, uint16_t id, GByteArray *body)
{
    hu_send (hu, channel, control, id, body->data, body->len);
    g_byte_array_unref (body);
}

/* the next message from the phone, or NULL when it closed the link */
static Msg *
hu_next (Hu *hu)
{
    while (g_queue_is_empty (&hu->inbox)) {
        uint8_t buf[65536];
        ssize_t n = read (hu->fd, buf, sizeof buf);
        if (n <= 0)
            return NULL;
        g_assert_true (car_wire_feed (hu->wire, buf, (size_t) n, NULL));
    }
    return g_queue_pop_head (&hu->inbox);
}

static GByteArray *
field1 (int64_t v)
{
    GByteArray *b = g_byte_array_new ();
    car_pb_put_int (b, 1, v);
    return b;
}

static GByteArray *
discovery_response (void)
{
    GByteArray *b = g_byte_array_new ();
    /* channel 1: video, 800x480 at 140 dpi */
    {
        g_autoptr (GByteArray) vc = g_byte_array_new ();
        car_pb_put_uint (vc, CAR_VIDEO_RESOLUTION, CAR_RES_800x480);
        car_pb_put_uint (vc, CAR_VIDEO_FRAME_RATE, 2);
        car_pb_put_uint (vc, CAR_VIDEO_MARGIN_WIDTH, 0);
        car_pb_put_uint (vc, CAR_VIDEO_MARGIN_HEIGHT, 0);
        car_pb_put_uint (vc, CAR_VIDEO_DENSITY, 140);
        g_autoptr (GByteArray) sink = g_byte_array_new ();
        car_pb_put_uint (sink, CAR_SINK_CODEC, CAR_CODEC_H264_BP);
        car_pb_put_message (sink, CAR_SINK_VIDEO_CONFIG, vc);
        g_autoptr (GByteArray) svc = g_byte_array_new ();
        car_pb_put_uint (svc, CAR_SERVICE_ID, 1);
        car_pb_put_message (svc, CAR_SERVICE_MEDIA_SINK, sink);
        car_pb_put_message (b, CAR_DISC_SERVICE, svc);
    }
    /* channel 2: guidance audio, 16 kHz mono */
    {
        g_autoptr (GByteArray) ac = g_byte_array_new ();
        car_pb_put_uint (ac, CAR_AUDIO_RATE, 16000);
        car_pb_put_uint (ac, CAR_AUDIO_BITS, 16);
        car_pb_put_uint (ac, CAR_AUDIO_CHANNELS, 1);
        g_autoptr (GByteArray) sink = g_byte_array_new ();
        car_pb_put_uint (sink, CAR_SINK_CODEC, CAR_CODEC_PCM);
        car_pb_put_uint (sink, CAR_SINK_AUDIO_STREAM, CAR_AUDIO_GUIDANCE);
        car_pb_put_message (sink, CAR_SINK_AUDIO_CONFIG, ac);
        g_autoptr (GByteArray) svc = g_byte_array_new ();
        car_pb_put_uint (svc, CAR_SERVICE_ID, 2);
        car_pb_put_message (svc, CAR_SERVICE_MEDIA_SINK, sink);
        car_pb_put_message (b, CAR_DISC_SERVICE, svc);
    }
    /* channel 3: input, a touchscreen and two keys (packed, as some head units send them) */
    {
        g_autoptr (GByteArray) ts = g_byte_array_new ();
        car_pb_put_uint (ts, 1, 800);
        car_pb_put_uint (ts, 2, 480);
        g_autoptr (GByteArray) packed = g_byte_array_new ();
        car_pb_put_varint (packed, CAR_KEY_SEARCH);
        car_pb_put_varint (packed, CAR_KEY_VOICE_ASSIST);
        g_autoptr (GByteArray) input = g_byte_array_new ();
        car_pb_put_message (input, CAR_INPUT_KEYCODES, packed);
        car_pb_put_message (input, CAR_INPUT_TOUCHSCREEN, ts);
        g_autoptr (GByteArray) svc = g_byte_array_new ();
        car_pb_put_uint (svc, CAR_SERVICE_ID, 3);
        car_pb_put_message (svc, CAR_SERVICE_INPUT, input);
        car_pb_put_message (b, CAR_DISC_SERVICE, svc);
    }
    /* channel 4: sensors: driving status and night */
    {
        g_autoptr (GByteArray) sensors = g_byte_array_new ();
        g_autoptr (GByteArray) s1 = field1 (CAR_SENSOR_DRIVING_STATUS);
        g_autoptr (GByteArray) s2 = field1 (CAR_SENSOR_NIGHT_MODE);
        g_autoptr (GByteArray) s3 = field1 (CAR_SENSOR_LOCATION);
        car_pb_put_message (sensors, CAR_SENSORS_SENSOR, s1);
        car_pb_put_message (sensors, CAR_SENSORS_SENSOR, s2);
        car_pb_put_message (sensors, CAR_SENSORS_SENSOR, s3);
        g_autoptr (GByteArray) svc = g_byte_array_new ();
        car_pb_put_uint (svc, CAR_SERVICE_ID, 4);
        car_pb_put_message (svc, CAR_SERVICE_SENSORS, sensors);
        car_pb_put_message (b, CAR_DISC_SERVICE, svc);
    }
    /* channel 5: Bluetooth, which Car does not open yet */
    {
        g_autoptr (GByteArray) bt = g_byte_array_new ();
        car_pb_put_string (bt, 1, "00:11:22:33:44:55");
        g_autoptr (GByteArray) svc = g_byte_array_new ();
        car_pb_put_uint (svc, CAR_SERVICE_ID, 5);
        car_pb_put_message (svc, CAR_SERVICE_BLUETOOTH, bt);
        car_pb_put_message (b, CAR_DISC_SERVICE, svc);
    }
    /* the older description, with a serial number that must not be kept, then the newer one */
    car_pb_put_string (b, CAR_DISC_HU_NAME, "OldMake");
    car_pb_put_string (b, CAR_DISC_CAR_SERIAL, "WVWZZZ1JZXW000001");
    {
        g_autoptr (GByteArray) info = g_byte_array_new ();
        car_pb_put_string (info, CAR_HU_INFO_MAKE, "TestMake");
        car_pb_put_string (info, CAR_HU_INFO_MODEL, "TestModel");
        car_pb_put_string (info, CAR_HU_INFO_YEAR, "2026");
        car_pb_put_string (info, CAR_HU_INFO_VEHICLE_ID, "WVWZZZ1JZXW000002");
        car_pb_put_string (info, CAR_HU_INFO_HU_MAKE, "Desk");
        car_pb_put_string (info, CAR_HU_INFO_HU_MODEL, "Fake head unit");
        car_pb_put_string (info, CAR_HU_INFO_SW_VERSION, "1.0");
        car_pb_put_message (b, CAR_DISC_HU_INFO, info);
    }
    return b;
}

static void
media_config (Hu *hu, uint8_t channel)
{
    GByteArray *b = g_byte_array_new ();
    car_pb_put_uint (b, 1, CAR_MEDIA_READY);
    car_pb_put_uint (b, 2, 1);
    car_pb_put_uint (b, 3, 0);
    hu_send_pb (hu, channel, false, CAR_MEDIA_CONFIG, b);
}

static void
ack (Hu *hu, uint8_t channel, int session)
{
    GByteArray *b = g_byte_array_new ();
    car_pb_put_int (b, 1, session);
    car_pb_put_uint (b, 2, 1);
    hu_send_pb (hu, channel, false, CAR_MEDIA_ACK, b);
}

static void
touch (Hu *hu, int action, int x, int y)
{
    g_autoptr (GByteArray) p = g_byte_array_new ();
    car_pb_put_uint (p, 1, (uint64_t) x);
    car_pb_put_uint (p, 2, (uint64_t) y);
    car_pb_put_uint (p, 3, 0);
    g_autoptr (GByteArray) t = g_byte_array_new ();
    car_pb_put_message (t, 1, p);
    car_pb_put_uint (t, 2, 0);
    car_pb_put_uint (t, 3, (uint64_t) action);
    GByteArray *b = g_byte_array_new ();
    car_pb_put_uint (b, CAR_REPORT_TIMESTAMP, 123456);
    car_pb_put_message (b, CAR_REPORT_TOUCH, t);
    hu_send_pb (hu, 3, false, CAR_INPUT_REPORT, b);
}

static gpointer
hu_thread (gpointer data)
{
    Hu *hu = data;
    hu->wire = car_wire_new (hu_encrypt, hu_decrypt, hu_on_message, hu);
    hu->tls = car_tls_new_test_client (NULL);
    int video_session = 0, audio_session = 0;

    /* the version: 1.1, as the older head units ask */
    static const uint8_t version[] = { 0, 1, 0, 1 };
    hu_send (hu, 0, false, CAR_MSG_VERSION_REQUEST, version, sizeof version);
    {
        g_autoptr (GByteArray) hello = g_byte_array_new ();
        car_tls_handshake (hu->tls, NULL, 0, hello, NULL);
        Msg *m = hu_next (hu);
        g_assert_nonnull (m);
        g_assert_cmpuint (m->id, ==, CAR_MSG_VERSION_RESPONSE);
        gsize n;
        const uint8_t *d = g_bytes_get_data (m->body, &n);
        static const uint8_t want[] = { 0, 1, 0, 1, 0, 0 };
        g_assert_cmpmem (d, n, want, sizeof want);
        hu->version_ok = true;
        msg_free (m);
        hu_send (hu, 0, false, CAR_MSG_TLS, hello->data, hello->len);
    }

    Msg *m;
    while ((m = hu_next (hu))) {
        gsize n;
        const uint8_t *d = g_bytes_get_data (m->body, &n);
        if (m->channel == 0) {
            switch (m->id) {
            case CAR_MSG_TLS: {
                g_assert_false (m->encrypted);
                g_autoptr (GByteArray) out = g_byte_array_new ();
                CarTlsStep step = car_tls_handshake (hu->tls, d, n, out, NULL);
                g_assert_cmpint (step, !=, CAR_TLS_FAILED);
                if (out->len)
                    hu_send (hu, 0, false, CAR_MSG_TLS, out->data, out->len);
                if (step == CAR_TLS_DONE) {
                    if (hu->mode == HU_CLOSE_AFTER_TLS) {
                        msg_free (m);
                        goto done;
                    }
                    GByteArray *status = field1 (hu->mode == HU_REFUSE_STATUS ? CAR_STATUS_AUTHENTICATION_FAILURE : 0);
                    hu_send_pb (hu, 0, false, CAR_MSG_AUTH_COMPLETE, status);
                    hu->tls_done = true;
                }
                break;
            }
            case CAR_MSG_DISCOVERY_REQUEST: {
                g_assert_true (m->encrypted);
                CarPbReader r;
                CarPbField f;
                car_pb_reader_init (&r, d, n);
                while (car_pb_next (&r, &f))
                    if (f.number == CAR_DISC_REQ_LABEL)
                        hu->label_ok = f.len == 6 && memcmp (f.bytes, "VibeOS", 6) == 0;
                hu->discovery_ok = true;
                hu_send_pb (hu, 0, false, CAR_MSG_DISCOVERY_RESPONSE, discovery_response ());
                break;
            }
            case CAR_MSG_PING_RESPONSE:
                hu->ping_echo = car_msg_read_field1 (d, n, 0);
                break;
            case CAR_MSG_PING_REQUEST:
                hu_send_pb (hu, 0, false, CAR_MSG_PING_RESPONSE, field1 (car_msg_read_field1 (d, n, 0)));
                break;
            case CAR_MSG_AUDIO_FOCUS_REQUEST: {
                int type = (int) car_msg_read_field1 (d, n, 0);
                if (type == CAR_FOCUS_REQ_RELEASE) {
                    hu->focus_released = true;
                    hu_send_pb (hu, 0, false, CAR_MSG_AUDIO_FOCUS, field1 (CAR_FOCUS_STATE_LOSS));
                    /* all done: the head unit ends the session */
                    hu_send_pb (hu, 0, false, CAR_MSG_BYEBYE_REQUEST, field1 (CAR_BYEBYE_USER));
                } else {
                    g_assert_cmpint (type, ==, CAR_FOCUS_REQ_GAIN_TRANSIENT_MAY_DUCK);
                    hu->focus_asked = true;
                    hu_send_pb (hu, 0, false, CAR_MSG_AUDIO_FOCUS, field1 (CAR_FOCUS_STATE_GAIN_TRANSIENT));
                }
                break;
            }
            case CAR_MSG_BYEBYE_RESPONSE:
                hu->bye_answered = true;
                msg_free (m);
                goto done;
            default:
                g_error ("unexpected control message %u", m->id);
            }
            msg_free (m);
            continue;
        }

        g_assert_true (m->encrypted);
        if (m->id == CAR_MSG_CHANNEL_OPEN_REQUEST) {
            g_assert_true (m->control);
            g_assert_cmpint (car_msg_read_field1 (d, n, -1), ==, 0);   /* priority */
            g_assert_cmpuint (m->channel, <=, 4);   /* not Bluetooth's */
            hu->opens++;
            hu_send_pb (hu, m->channel, true, CAR_MSG_CHANNEL_OPEN_RESPONSE, field1 (CAR_STATUS_OK));
        } else if (m->channel == 1) {
            switch (m->id) {
            case CAR_MEDIA_SETUP:
                g_assert_cmpint (car_msg_read_field1 (d, n, 0), ==, CAR_CODEC_H264_BP);
                hu->setups++;
                media_config (hu, 1);
                {
                    GByteArray *focus = field1 (CAR_FOCUS_PROJECTED);
                    hu_send_pb (hu, 1, false, CAR_MEDIA_VIDEO_FOCUS, focus);
                }
                break;
            case CAR_MEDIA_START:
                video_session = (int) car_msg_read_field1 (d, n, 0);
                hu->video_starts++;
                break;
            case CAR_MEDIA_CODEC_CONFIG:
                /* SPS and PPS, with start codes */
                g_assert_cmpuint (n, >=, 10);
                g_assert_cmphex (d[4] & 0x1f, ==, 7);
                hu->codec_configs++;
                break;
            case CAR_MEDIA_DATA:
                g_assert_cmpuint (n, >, 8);
                g_assert_cmphex (d[8 + 4] & 0x1f, !=, 7);   /* no SPS in the frame */
                hu->video_frames++;
                ack (hu, 1, video_session);
                if (hu->video_frames == 2) {
                    /* a tap: the test answers it with a beep */
                    touch (hu, CAR_TOUCH_DOWN, 400, 240);
                    touch (hu, CAR_TOUCH_UP, 400, 240);
                    hu_send_pb (hu, 0, false, CAR_MSG_PING_REQUEST, field1 (987654321));
                    g_autoptr (GByteArray) driving = field1 (CAR_DRIVING_NO_VIDEO);
                    GByteArray *batch = g_byte_array_new ();
                    car_pb_put_message (batch, CAR_SENSOR_DRIVING_STATUS, driving);
                    hu_send_pb (hu, 4, false, CAR_SENSOR_BATCH, batch);
                }
                break;
            default:
                g_error ("unexpected video message 0x%x", m->id);
            }
        } else if (m->channel == 2) {
            switch (m->id) {
            case CAR_MEDIA_SETUP:
                g_assert_cmpint (car_msg_read_field1 (d, n, 0), ==, CAR_CODEC_PCM);
                hu->setups++;
                media_config (hu, 2);
                break;
            case CAR_MEDIA_START:
                g_assert_true (hu->focus_asked);
                audio_session = (int) car_msg_read_field1 (d, n, 0);
                hu->audio_starts++;
                break;
            case CAR_MEDIA_DATA:
                hu->audio_frames++;
                ack (hu, 2, audio_session);
                break;
            case CAR_MEDIA_STOP:
                hu->audio_stops++;
                break;
            default:
                g_error ("unexpected audio message 0x%x", m->id);
            }
        } else if (m->channel == 3) {
            g_assert_cmpuint (m->id, ==, CAR_INPUT_BIND_REQUEST);
            hu->binds++;
            hu_send_pb (hu, 3, false, CAR_INPUT_BIND_RESPONSE, field1 (0));
        } else if (m->channel == 4) {
            g_assert_cmpuint (m->id, ==, CAR_SENSOR_START_REQUEST);
            int type = (int) car_msg_read_field1 (d, n, 0);
            /* the location is not asked for by the prototype */
            g_assert_true (type == CAR_SENSOR_DRIVING_STATUS || type == CAR_SENSOR_NIGHT_MODE);
            hu->sensor_starts++;
            hu_send_pb (hu, 4, false, CAR_SENSOR_START_RESPONSE, field1 (0));
        }
        msg_free (m);
    }
done:
    close (hu->fd);
    g_queue_clear_full (&hu->inbox, (GDestroyNotify) msg_free);
    car_wire_free (hu->wire);
    car_tls_free (hu->tls);
    return NULL;
}

/* ---- the phone ---- */

typedef struct {
    GMainLoop *loop;
    CarSession *session;
    CarLog *log;
    CarEnd end;
    bool ended;
    bool video_started;
    CarVideoSetup setup;
    int frames;
    int touches;
    int driving;
    bool head_unit_seen;
} Phone;

/* a stand-in access unit: AUD, SPS, PPS, IDR slice */
static const uint8_t AU[] = { 0, 0, 0, 1, 0x09, 0xf0, 0, 0, 0, 1, 0x67, 0x42, 0xc0, 0x1e, 0xab, 0, 0, 0, 1,
                              0x68, 0xce, 0x3c, 0x80, 0, 0, 1, 0x65, 0x88, 0x84, 0x00, 0x33 };

static void
p_video_ready (void *user)
{
    Phone *p = user;
    if (p->frames < 3 && car_session_video_can_send (p->session)) {
        p->frames++;
        car_session_send_video (p->session, AU, sizeof AU, p->frames * 33333);
        g_assert_false (car_session_video_can_send (p->session));   /* one unacked at most */
    }
}

static void
p_video_start (void *user, const CarVideoSetup *setup)
{
    Phone *p = user;
    p->video_started = true;
    p->setup = *setup;
}

static void
p_input (void *user, const CarInput *in)
{
    Phone *p = user;
    g_assert_true (in->has_touch);
    g_assert_cmpint (in->n_pointers, ==, 1);
    g_assert_cmpint (in->pointers[0].x, ==, 400);
    g_assert_cmpint (in->pointers[0].y, ==, 240);
    if (++p->touches == 2) {
        int rate, channels;
        g_assert_true (car_session_audio_format (p->session, CAR_AUDIO_GUIDANCE, &rate, &channels));
        g_assert_cmpint (rate, ==, 16000);
        g_assert_cmpint (channels, ==, 1);
        /* 0.2 s of quiet */
        g_autoptr (GBytes) pcm = g_bytes_new_take (g_malloc0 (6400), 6400);
        car_session_play_pcm (p->session, CAR_AUDIO_GUIDANCE, pcm);
    }
}

static void
p_driving (void *user, int driving, int night)
{
    ((Phone *) user)->driving = driving;
}

static void
p_head_unit (void *user, const CarHeadUnit *hu)
{
    Phone *p = user;
    p->head_unit_seen = true;
    /* the newer description wins; no serial number is kept */
    g_assert_cmpstr (hu->car_make, ==, "TestMake");
    g_assert_cmpstr (hu->car_model, ==, "TestModel");
    g_assert_cmpstr (hu->hu_model, ==, "Fake head unit");
    g_assert_cmpuint (hu->services->len, ==, 5);
}

static void
p_ended (void *user, CarEnd end, const char *detail)
{
    Phone *p = user;
    p->ended = true;
    p->end = end;
    g_main_loop_quit (p->loop);
}

static gboolean
timeout (gpointer data)
{
    g_error ("the session did not end in time");
    return G_SOURCE_REMOVE;
}

static Hu *
run (HuMode mode, Phone *p, const char *identity)
{
    int fds[2];
    g_assert_cmpint (socketpair (AF_UNIX, SOCK_STREAM, 0, fds), ==, 0);
    Hu *hu = g_new0 (Hu, 1);
    hu->fd = fds[1];
    hu->mode = mode;
    g_queue_init (&hu->inbox);
    GThread *thread = g_thread_new ("head unit", hu_thread, hu);

    GSocket *socket = g_socket_new_from_fd (fds[0], NULL);
    g_autoptr (GSocketConnection) connection = g_socket_connection_factory_create_connection (socket);
    g_object_unref (socket);
    CarSessionCallbacks cb = {
        .head_unit = p_head_unit,
        .video_start = p_video_start,
        .video_ready = p_video_ready,
        .input = p_input,
        .driving = p_driving,
        .ended = p_ended,
    };
    p->loop = g_main_loop_new (NULL, FALSE);
    p->log = car_log_new ();
    p->session = car_session_new (G_IO_STREAM (connection), "socket pair", identity, p->log, &cb, p);
    car_session_start (p->session);
    guint t = g_timeout_add_seconds (20, timeout, NULL);
    g_main_loop_run (p->loop);
    g_source_remove (t);
    g_thread_join (thread);
    car_session_free (p->session);
    g_main_loop_unref (p->loop);
    return hu;
}

static char *identity;

static void
test_normal (void)
{
    Phone p = { 0 };
    p.driving = -1;
    Hu *hu = run (HU_NORMAL, &p, identity);
    g_assert_true (hu->version_ok);
    g_assert_true (hu->discovery_ok);
    g_assert_true (hu->label_ok);
    g_assert_cmpint (hu->opens, ==, 4);
    g_assert_cmpint (hu->setups, ==, 2);
    g_assert_cmpint (hu->binds, ==, 1);
    g_assert_cmpint (hu->sensor_starts, ==, 2);
    g_assert_cmpint (hu->video_starts, ==, 1);
    g_assert_true (p.video_started);
    g_assert_cmpint (p.setup.width, ==, 800);
    g_assert_cmpint (p.setup.height, ==, 480);
    g_assert_cmpint (p.setup.density, ==, 140);
    g_assert_cmpint (p.setup.touch_width, ==, 800);
    /* the parameter sets went once, the frames as acked */
    g_assert_cmpint (hu->codec_configs, ==, 1);
    g_assert_cmpint (hu->video_frames, ==, 3);
    g_assert_cmpint (p.touches, ==, 2);
    g_assert_cmpint (hu->ping_echo, ==, 987654321);
    g_assert_cmpint (p.driving, ==, CAR_DRIVING_NO_VIDEO);
    g_assert_true (hu->focus_asked);
    g_assert_cmpint (hu->audio_starts, ==, 1);
    /* 6400 bytes in chunks of 64 ms (2048 bytes) */
    g_assert_cmpint (hu->audio_frames, ==, 4);
    g_assert_cmpint (hu->audio_stops, ==, 1);
    g_assert_true (hu->focus_released);
    g_assert_true (hu->bye_answered);
    g_assert_true (p.head_unit_seen);
    g_assert_cmpint (p.end, ==, CAR_END_BYE);

    /* the log has the car and the head unit, not the serial numbers or the Bluetooth address */
    g_autofree char *text = car_log_text (p.log);
    g_assert_nonnull (strstr (text, "TestMake / TestModel / 2026"));
    g_assert_nonnull (strstr (text, "Fake head unit"));
    g_assert_nonnull (strstr (text, "issued by Car test head unit"));
    g_assert_null (strstr (text, "WVWZZZ"));
    g_assert_null (strstr (text, "00:11:22"));
    if (g_test_verbose ())
        g_printerr ("%s", text);
    car_log_free (p.log);
    g_free (hu);
}

static void
test_refused_status (void)
{
    Phone p = { 0 };
    Hu *hu = run (HU_REFUSE_STATUS, &p, identity);
    g_assert_cmpint (p.end, ==, CAR_END_CERT_REFUSED);
    g_assert_false (hu->discovery_ok);
    g_assert_nonnull (strstr (car_end_message (p.end), "Google's certificate"));
    g_autofree char *text = car_log_text (p.log);
    g_assert_nonnull (strstr (text, "status -3"));
    car_log_free (p.log);
    g_free (hu);
}

static void
test_refused_hangup (void)
{
    Phone p = { 0 };
    Hu *hu = run (HU_CLOSE_AFTER_TLS, &p, identity);
    g_assert_cmpint (p.end, ==, CAR_END_CERT_REFUSED);
    car_log_free (p.log);
    g_free (hu);
}

int
main (int argc, char **argv)
{
    g_test_init (&argc, &argv, NULL);
    identity = g_dir_make_tmp ("car-session-XXXXXX", NULL);
    g_test_add_func ("/session/normal", test_normal);
    g_test_add_func ("/session/refused-status", test_refused_status);
    g_test_add_func ("/session/refused-hangup", test_refused_hangup);
    int r = g_test_run ();
    g_autofree char *path = g_build_filename (identity, "identity.pem", NULL);
    g_unlink (path);
    g_rmdir (identity);
    g_free (identity);
    return r;
}
