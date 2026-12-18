/* The car's sinks and microphone in PipeWire (car-audio.h). Streams of Car's own on a PipeWire thread loop, made as
 * devices (media.class Audio/Sink and Audio/Source) as pw-loopback makes its virtual ones. Their process callbacks
 * run on that loop's thread; what the main thread must know goes to it by an idle, which holds a reference.
 *
 * The voices (a stream whose media.role is Navigation or Assistant) go to the guidance sink because it says it is
 * meant for them (device.intended-roles): WirePlumber 0.5 links such a stream there, and back to the default when the
 * sink goes. */
#include "car-audio.h"

#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <spa/pod/builder.h>
#include <stdlib.h>
#include <string.h>

/* above a phone's own speaker and microphone (ALSA's nodes are about 1000-2000): the car's are the defaults */
#define PRIORITY "3000"
/* the guidance sink is never a default: only the voices go there */
#define PRIORITY_GUIDANCE "1"
/* the sound sent to the car in pieces of about this long */
#define PIECE_MS 64
/* the microphone's sound kept for PipeWire at most: older is dropped */
#define MIC_KEEP_MS 500
/* a sample this small or smaller is silence */
#define SILENT 2

static const char *const sink_names[] = { "vibeos-car", "vibeos-car-guidance" };
static const char *const sink_descriptions[] = { "Car", "Car (directions)" };

typedef struct {
    CarAudio *audio;
    CarSink kind;
    struct pw_stream *stream;
    struct spa_hook listener;
    int rate, channels;
    GByteArray *piece;             /* the loop's: the sound gathered for the next piece */
} Sink;

struct _CarAudio {
    gint refs;
    bool dead;                     /* freed by its owner: no more callbacks */
    CarAudioCallbacks cb;
    void *user;
    GMainContext *context;
    struct pw_thread_loop *loop;

    Sink sinks[2];

    struct pw_stream *mic;
    struct spa_hook mic_listener;
    int mic_rate, mic_channels;
    GMutex mic_lock;
    GByteArray *mic_sound;         /* the car's microphone's, under mic_lock */
    bool mic_streaming;            /* the loop's */
};

static CarAudio *
audio_ref (CarAudio *a)
{
    g_atomic_int_inc (&a->refs);
    return a;
}

static void
audio_unref (CarAudio *a)
{
    if (!g_atomic_int_dec_and_test (&a->refs))
        return;
    for (int i = 0; i < 2; i++)
        g_byte_array_unref (a->sinks[i].piece);
    g_byte_array_unref (a->mic_sound);
    g_mutex_clear (&a->mic_lock);
    g_main_context_unref (a->context);
    g_free (a);
}

/* ---- to the main thread ---- */

typedef struct {
    CarAudio *audio;
    CarSink sink;
    GBytes *pcm;                   /* play */
    int wanted;                    /* mic_wanted, or -1 */
} Post;

static gboolean
post_run (gpointer data)
{
    Post *p = data;
    CarAudio *a = p->audio;
    if (!a->dead) {
        if (p->pcm && a->cb.play)
            a->cb.play (a->user, p->sink, p->pcm);
        if (p->wanted >= 0 && a->cb.mic_wanted)
            a->cb.mic_wanted (a->user, p->wanted);
    }
    return G_SOURCE_REMOVE;
}

static void
post_free (gpointer data)
{
    Post *p = data;
    if (p->pcm)
        g_bytes_unref (p->pcm);
    audio_unref (p->audio);
    g_free (p);
}

static void
post (CarAudio *a, CarSink sink, GBytes *pcm, int wanted)
{
    Post *p = g_new0 (Post, 1);
    p->audio = audio_ref (a);
    p->sink = sink;
    p->pcm = pcm;
    p->wanted = wanted;
    GSource *source = g_idle_source_new ();
    g_source_set_priority (source, G_PRIORITY_DEFAULT);
    g_source_set_callback (source, post_run, p, post_free);
    g_source_attach (source, a->context);
    g_source_unref (source);
}

/* ---- the format ---- */

static const struct spa_pod *
format_pod (struct spa_pod_builder *b, int rate, int channels)
{
    struct spa_audio_info_raw info = {
        .format = SPA_AUDIO_FORMAT_S16_LE,
        .rate = (uint32_t) rate,
        .channels = (uint32_t) channels,
    };
    if (channels == 1) {
        info.position[0] = SPA_AUDIO_CHANNEL_MONO;
    } else if (channels == 2) {
        info.position[0] = SPA_AUDIO_CHANNEL_FL;
        info.position[1] = SPA_AUDIO_CHANNEL_FR;
    }
    return spa_format_audio_raw_build (b, SPA_PARAM_EnumFormat, &info);
}

/* ---- the sinks: what the phone plays ---- */

static void
flush_piece (Sink *k)
{
    if (!k->piece->len)
        return;
    post (k->audio, k->kind, g_bytes_new (k->piece->data, k->piece->len), -1);
    g_byte_array_set_size (k->piece, 0);
}

static void
on_sink_process (void *data)
{
    Sink *k = data;
    struct pw_buffer *b = pw_stream_dequeue_buffer (k->stream);
    if (!b)
        return;
    struct spa_data *d = &b->buffer->datas[0];
    if (d->data && d->chunk) {
        uint32_t offset = SPA_MIN (d->chunk->offset, d->maxsize);
        uint32_t size = SPA_MIN (d->chunk->size, d->maxsize - offset) & ~1u;
        const int16_t *samples = SPA_PTROFF (d->data, offset, int16_t);
        bool silent = true;
        for (uint32_t i = 0; i < size / 2 && silent; i++)
            silent = abs (samples[i]) <= SILENT;
        if (silent) {
            /* what was gathered goes, and the silence does not */
            flush_piece (k);
        } else {
            g_byte_array_append (k->piece, (const guint8 *) samples, size);
            if (k->piece->len >= (size_t) k->rate * k->channels * 2 * PIECE_MS / 1000)
                flush_piece (k);
        }
    }
    pw_stream_queue_buffer (k->stream, b);
}

static void
on_sink_state (void *data, enum pw_stream_state old, enum pw_stream_state state, const char *error)
{
    Sink *k = data;
    if (state != PW_STREAM_STATE_STREAMING)
        flush_piece (k);
    if (state == PW_STREAM_STATE_ERROR)
        g_warning ("car audio: the sink %s: %s", sink_names[k->kind], error ? error : "an error");
}

static const struct pw_stream_events sink_events = {
    PW_VERSION_STREAM_EVENTS,
    .state_changed = on_sink_state,
    .process = on_sink_process,
};

/* ---- "Car microphone" ---- */

static void
on_mic_process (void *data)
{
    CarAudio *a = data;
    struct pw_buffer *b = pw_stream_dequeue_buffer (a->mic);
    if (!b)
        return;
    struct spa_data *d = &b->buffer->datas[0];
    if (d->data) {
        uint32_t stride = 2 * (uint32_t) a->mic_channels;
        uint32_t frames = d->maxsize / stride;
        if (b->requested)
            frames = SPA_MIN (frames, (uint32_t) b->requested);
        uint32_t size = frames * stride, have;
        g_mutex_lock (&a->mic_lock);
        have = SPA_MIN (size, a->mic_sound->len - a->mic_sound->len % stride);
        memcpy (d->data, a->mic_sound->data, have);
        g_byte_array_remove_range (a->mic_sound, 0, have);
        g_mutex_unlock (&a->mic_lock);
        memset ((uint8_t *) d->data + have, 0, size - have);
        d->chunk->offset = 0;
        d->chunk->stride = (int32_t) stride;
        d->chunk->size = size;
    }
    pw_stream_queue_buffer (a->mic, b);
}

static void
on_mic_state (void *data, enum pw_stream_state old, enum pw_stream_state state, const char *error)
{
    CarAudio *a = data;
    bool streaming = state == PW_STREAM_STATE_STREAMING;
    if (state == PW_STREAM_STATE_ERROR)
        g_warning ("car audio: the microphone: %s", error ? error : "an error");
    if (streaming == a->mic_streaming)
        return;
    a->mic_streaming = streaming;
    post (a, CAR_SINK_MEDIA, NULL, streaming);
}

static const struct pw_stream_events mic_events = {
    PW_VERSION_STREAM_EVENTS,
    .state_changed = on_mic_state,
    .process = on_mic_process,
};

/* ---- the API ---- */

CarAudio *
car_audio_new (const CarAudioCallbacks *callbacks, void *user)
{
    static gsize init = 0;
    if (g_once_init_enter (&init)) {
        pw_init (NULL, NULL);
        g_once_init_leave (&init, 1);
    }
    struct pw_thread_loop *loop = pw_thread_loop_new ("car-audio", NULL);
    if (!loop)
        return NULL;
    CarAudio *a = g_new0 (CarAudio, 1);
    a->refs = 1;
    a->cb = *callbacks;
    a->user = user;
    a->context = g_main_context_ref_thread_default ();
    a->loop = loop;
    for (int i = 0; i < 2; i++) {
        a->sinks[i].audio = a;
        a->sinks[i].kind = (CarSink) i;
        a->sinks[i].piece = g_byte_array_new ();
    }
    a->mic_sound = g_byte_array_new ();
    g_mutex_init (&a->mic_lock);
    if (pw_thread_loop_start (loop) < 0) {
        pw_thread_loop_destroy (loop);
        a->loop = NULL;
        audio_unref (a);
        return NULL;
    }
    return a;
}

bool
car_audio_add_sink (CarAudio *a, CarSink kind, int rate, int channels)
{
    Sink *k = &a->sinks[kind];
    if (k->stream || rate <= 0 || channels <= 0)
        return false;
    k->rate = rate;
    k->channels = channels;
    pw_thread_loop_lock (a->loop);
    k->stream = pw_stream_new_simple (pw_thread_loop_get_loop (a->loop), sink_names[kind],
                                      pw_properties_new (PW_KEY_MEDIA_CLASS, "Audio/Sink",
                                                         PW_KEY_NODE_NAME, sink_names[kind],
                                                         PW_KEY_NODE_DESCRIPTION, sink_descriptions[kind],
                                                         PW_KEY_PRIORITY_SESSION,
                                                         kind == CAR_SINK_MEDIA ? PRIORITY : PRIORITY_GUIDANCE,
                                                         PW_KEY_PRIORITY_DRIVER, PRIORITY,
                                                         PW_KEY_MEDIA_TYPE, "Audio",
                                                         NULL),
                                      &sink_events, k);
    if (k->stream && kind == CAR_SINK_GUIDANCE) {
        /* WirePlumber (0.5) sends a stream of these roles to the sink that says it is meant for them */
        struct spa_dict_item item = SPA_DICT_ITEM_INIT ("device.intended-roles", "[ \"Navigation\", \"Assistant\" ]");
        pw_stream_update_properties (k->stream, &SPA_DICT_INIT (&item, 1));
    }
    uint8_t buffer[1024];
    struct spa_pod_builder b = SPA_POD_BUILDER_INIT (buffer, sizeof buffer);
    const struct spa_pod *params[1] = { format_pod (&b, rate, channels) };
    if (!k->stream || pw_stream_connect (k->stream, PW_DIRECTION_INPUT, PW_ID_ANY, PW_STREAM_FLAG_MAP_BUFFERS,
                                         params, 1) < 0)
        g_warning ("car audio: no sink %s", sink_names[kind]);
    pw_thread_loop_unlock (a->loop);
    return k->stream != NULL;
}

bool
car_audio_add_mic (CarAudio *a, int rate, int channels)
{
    if (a->mic || rate <= 0 || channels <= 0)
        return false;
    a->mic_rate = rate;
    a->mic_channels = channels;
    pw_thread_loop_lock (a->loop);
    a->mic = pw_stream_new_simple (pw_thread_loop_get_loop (a->loop), "vibeos-car-mic",
                                   pw_properties_new (PW_KEY_MEDIA_CLASS, "Audio/Source",
                                                      PW_KEY_NODE_NAME, "vibeos-car-mic",
                                                      PW_KEY_NODE_DESCRIPTION, "Car microphone",
                                                      PW_KEY_PRIORITY_SESSION, PRIORITY,
                                                      PW_KEY_PRIORITY_DRIVER, PRIORITY,
                                                      NULL),
                                   &mic_events, a);
    uint8_t buffer[1024];
    struct spa_pod_builder b = SPA_POD_BUILDER_INIT (buffer, sizeof buffer);
    const struct spa_pod *params[1] = { format_pod (&b, rate, channels) };
    if (!a->mic || pw_stream_connect (a->mic, PW_DIRECTION_OUTPUT, PW_ID_ANY, PW_STREAM_FLAG_MAP_BUFFERS,
                                      params, 1) < 0)
        g_warning ("car audio: no microphone");
    pw_thread_loop_unlock (a->loop);
    return a->mic != NULL;
}

void
car_audio_mic_data (CarAudio *a, const uint8_t *pcm, size_t len)
{
    if (!a->mic)
        return;
    size_t keep = (size_t) a->mic_rate * a->mic_channels * 2 * MIC_KEEP_MS / 1000;
    g_mutex_lock (&a->mic_lock);
    g_byte_array_append (a->mic_sound, pcm, (guint) len);
    if (a->mic_sound->len > keep) {
        size_t drop = a->mic_sound->len - keep;
        drop -= drop % (2 * (size_t) a->mic_channels);
        g_byte_array_remove_range (a->mic_sound, 0, (guint) drop);
    }
    g_mutex_unlock (&a->mic_lock);
}

void
car_audio_free (CarAudio *a)
{
    if (!a)
        return;
    a->dead = true;
    pw_thread_loop_lock (a->loop);
    for (int i = 0; i < 2; i++)
        if (a->sinks[i].stream)
            pw_stream_destroy (a->sinks[i].stream);
    if (a->mic)
        pw_stream_destroy (a->mic);
    pw_thread_loop_unlock (a->loop);
    pw_thread_loop_stop (a->loop);
    pw_thread_loop_destroy (a->loop);
    a->loop = NULL;
    audio_unref (a);
}
