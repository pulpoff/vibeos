/* The H.264 encoder for the car's screen (car-video.h). */
#include "car-video.h"

#include <gst/app/gstappsink.h>
#include <gst/app/gstappsrc.h>
#include <gst/gst.h>
#include <gst/video/video.h>
#include <string.h>

/* what the car gets: enough for a map and text at 30 frames a second, little enough for any USB 2 cable or a car's
 * Wi-Fi */
#define BITRATE 4000000
/* a key frame every two seconds, so that a lost frame heals soon */
#define KEY_INTERVAL 60

/* shared with the main context's pending deliveries, which may outlive the encoder */
typedef struct {
    gatomicrefcount refs;
    CarVideo *video;   /* NULL once it is freed */
} Link;

struct _CarVideo {
    GstElement *pipeline;
    GstElement *src, *sink;
    char *encoder;
    int width, height;
    CarVideoOutput output;
    void *user;
    GMainContext *context;
    Link *link;
    int pending;
};

typedef struct {
    Link *link;
    GBytes *au;
    int64_t time_us;
    bool key;
} Delivery;

static Link *
link_ref (Link *l)
{
    g_atomic_ref_count_inc (&l->refs);
    return l;
}

static void
link_unref (Link *l)
{
    if (g_atomic_ref_count_dec (&l->refs))
        g_free (l);
}

static void
delivery_free (gpointer data)
{
    Delivery *d = data;
    g_bytes_unref (d->au);
    link_unref (d->link);
    g_free (d);
}

static gboolean
deliver (gpointer data)
{
    Delivery *d = data;
    CarVideo *v = d->link->video;
    if (v) {
        v->pending = MAX (0, v->pending - 1);
        gsize n;
        const uint8_t *p = g_bytes_get_data (d->au, &n);
        v->output (v->user, p, n, d->time_us, d->key);
    }
    return G_SOURCE_REMOVE;
}

static GstFlowReturn
new_sample (GstAppSink *sink, gpointer data)
{
    CarVideo *v = data;   /* alive: the pipeline is stopped before the encoder is freed */
    GstSample *sample = gst_app_sink_pull_sample (sink);
    if (!sample)
        return GST_FLOW_EOS;
    GstBuffer *buf = gst_sample_get_buffer (sample);
    GstMapInfo map;
    if (buf && gst_buffer_map (buf, &map, GST_MAP_READ)) {
        Delivery *d = g_new0 (Delivery, 1);
        d->link = link_ref (v->link);
        d->au = g_bytes_new (map.data, map.size);
        d->time_us = GST_BUFFER_PTS_IS_VALID (buf) ? (int64_t) (GST_BUFFER_PTS (buf) / 1000) : 0;
        d->key = !GST_BUFFER_FLAG_IS_SET (buf, GST_BUFFER_FLAG_DELTA_UNIT);
        gst_buffer_unmap (buf, &map);
        g_main_context_invoke_full (v->context, G_PRIORITY_DEFAULT, deliver, d, delivery_free);
    }
    gst_sample_unref (sample);
    return GST_FLOW_OK;
}

/* the encoder and its settings, as a pipeline fragment; NULL if GStreamer does not have it */
static char *
encoder_fragment (const char *name)
{
    GstElementFactory *f = gst_element_factory_find (name);
    if (!f)
        return NULL;
    gst_object_unref (f);
    if (g_str_equal (name, "openh264enc"))
        /* screen content, low complexity (the phone's CPU), constant bitrate, no skipped frames: a skipped frame
         * would leave the car's screen showing an old picture */
        return g_strdup_printf ("videoconvert ! video/x-raw,format=I420 ! openh264enc usage-type=screen "
                                "complexity=low rate-control=bitrate bitrate=%d gop-size=%d enable-frame-skip=false "
                                "multi-thread=1 enable-denoise=false",
                                BITRATE, KEY_INTERVAL);
    /* a V4L2 memory-to-memory encoder (Samsung's MFC): it takes NV12 */
    return g_strdup_printf ("videoconvert ! video/x-raw,format=NV12 ! %s extra-controls=\"controls,video_bitrate=%d,"
                            "video_gop_size=%d,h264_i_frame_period=%d,h264_profile=0\"",
                            name, BITRATE, KEY_INTERVAL, KEY_INTERVAL);
}

/* the encoders to try: the hardware's first, then OpenH264 */
static GPtrArray *
candidates (void)
{
    GPtrArray *names = g_ptr_array_new_with_free_func (g_free);
    g_ptr_array_add (names, g_strdup ("v4l2h264enc"));
    /* a V4L2 encoder on another device node is named after it, as v4l2video11h264enc */
    GList *list = gst_element_factory_list_get_elements (GST_ELEMENT_FACTORY_TYPE_ENCODER |
                                                             GST_ELEMENT_FACTORY_TYPE_MEDIA_VIDEO,
                                                         GST_RANK_NONE);
    for (GList *l = list; l; l = l->next) {
        const char *n = gst_plugin_feature_get_name (l->data);
        if (g_str_has_prefix (n, "v4l2") && g_str_has_suffix (n, "h264enc") && !g_str_equal (n, "v4l2h264enc"))
            g_ptr_array_add (names, g_strdup (n));
    }
    gst_plugin_feature_list_free (list);
    g_ptr_array_add (names, g_strdup ("openh264enc"));
    return names;
}

static bool
build (CarVideo *v, const char *name, int fps, GError **error)
{
    g_autofree char *enc = encoder_fragment (name);
    if (!enc) {
        g_set_error (error, GST_CORE_ERROR, GST_CORE_ERROR_MISSING_PLUGIN, "no %s", name);
        return false;
    }
    g_autofree char *desc = g_strdup_printf (
        "appsrc name=src is-live=true format=time "
        "caps=video/x-raw,format=BGRx,width=%d,height=%d,framerate=%d/1 ! %s ! "
        "h264parse ! video/x-h264,stream-format=byte-stream,alignment=au ! "
        "appsink name=sink sync=false max-buffers=0",
        v->width, v->height, fps, enc);
    GstElement *p = gst_parse_launch (desc, error);
    if (!p)
        return false;
    v->src = gst_bin_get_by_name (GST_BIN (p), "src");
    v->sink = gst_bin_get_by_name (GST_BIN (p), "sink");
    GstAppSinkCallbacks cb = { .new_sample = new_sample };
    gst_app_sink_set_callbacks (GST_APP_SINK (v->sink), &cb, v, NULL);
    /* a hardware encoder may refuse the size or the format only when it starts */
    if (gst_element_set_state (p, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
        gst_element_set_state (p, GST_STATE_NULL);
        g_clear_object (&v->src);
        g_clear_object (&v->sink);
        gst_object_unref (p);
        g_set_error (error, GST_CORE_ERROR, GST_CORE_ERROR_STATE_CHANGE, "%s did not start", name);
        return false;
    }
    v->pipeline = p;
    v->encoder = g_strdup (name);
    return true;
}

CarVideo *
car_video_new (int width, int height, int fps, const char *encoder, CarVideoOutput output, void *user,
               GError **error)
{
    gst_init (NULL, NULL);
    CarVideo *v = g_new0 (CarVideo, 1);
    v->width = width;
    v->height = height;
    v->output = output;
    v->user = user;
    v->context = g_main_context_ref_thread_default ();
    v->link = g_new0 (Link, 1);
    g_atomic_ref_count_init (&v->link->refs);
    v->link->video = v;

    if (encoder) {
        if (build (v, encoder, fps, error))
            return v;
    } else {
        g_autoptr (GPtrArray) names = candidates ();
        g_autoptr (GString) tried = g_string_new (NULL);
        for (guint i = 0; i < names->len; i++) {
            g_autoptr (GError) e = NULL;
            if (build (v, names->pdata[i], fps, &e))
                return v;
            g_string_append_printf (tried, "%s%s", tried->len ? "; " : "", e->message);
        }
        g_set_error (error, GST_CORE_ERROR, GST_CORE_ERROR_MISSING_PLUGIN, "no H.264 encoder works: %s", tried->str);
    }
    car_video_free (v);
    return NULL;
}

void
car_video_free (CarVideo *v)
{
    if (!v)
        return;
    if (v->pipeline) {
        /* joins the streaming threads: no new_sample after this */
        gst_element_set_state (v->pipeline, GST_STATE_NULL);
        gst_object_unref (v->pipeline);
    }
    g_clear_object (&v->src);
    g_clear_object (&v->sink);
    v->link->video = NULL;
    link_unref (v->link);
    g_main_context_unref (v->context);
    g_free (v->encoder);
    g_free (v);
}

const char *
car_video_encoder_name (CarVideo *v)
{
    return v->encoder;
}

void
car_video_push (CarVideo *v, const uint8_t *pixels, int stride, int64_t time_us, bool key)
{
    gsize row = (gsize) v->width * 4, size = row * (gsize) v->height;
    GstBuffer *buf = gst_buffer_new_allocate (NULL, size, NULL);
    GstMapInfo map;
    gst_buffer_map (buf, &map, GST_MAP_WRITE);
    for (int y = 0; y < v->height; y++)
        memcpy (map.data + (gsize) y * row, pixels + (gsize) y * (gsize) stride, row);
    gst_buffer_unmap (buf, &map);
    GST_BUFFER_PTS (buf) = (GstClockTime) time_us * 1000;
    if (key)
        gst_element_send_event (v->sink, gst_video_event_new_upstream_force_key_unit (GST_CLOCK_TIME_NONE, TRUE, 0));
    v->pending++;
    gst_app_src_push_buffer (GST_APP_SRC (v->src), buf);
}

int
car_video_pending (CarVideo *v)
{
    return v->pending;
}
