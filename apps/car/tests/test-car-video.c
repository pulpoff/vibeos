/* The H.264 encoder (car-video.c): the test picture encoded at 800x480 gives Annex B access units, the first a key
 * frame with its parameter sets. Skipped when the desk has no encoder. */
#include "car-assets.h"
#include "car-testui.h"
#include "car-video.h"

#include <gst/gst.h>

typedef struct {
    GMainLoop *loop;
    int units;
    bool first_key, first_has_sps, later_p;
} Out;

static bool
has_nal (const uint8_t *au, size_t len, int type)
{
    for (size_t i = 0; i + 3 < len; i++)
        if (au[i] == 0 && au[i + 1] == 0 && au[i + 2] == 1 && (au[i + 3] & 0x1f) == type)
            return true;
    return false;
}

static void
output (void *user, const uint8_t *au, size_t len, int64_t time_us, bool key)
{
    Out *o = user;
    g_assert_cmpuint (len, >, 4);
    g_assert_true (au[0] == 0 && au[1] == 0 && (au[2] == 1 || (au[2] == 0 && au[3] == 1)));
    if (o->units == 0) {
        o->first_key = key && has_nal (au, len, 5);
        o->first_has_sps = has_nal (au, len, 7) && has_nal (au, len, 8);
    } else if (has_nal (au, len, 1)) {
        o->later_p = true;
    }
    if (++o->units == 5)
        g_main_loop_quit (o->loop);
}

static gboolean
timeout (gpointer data)
{
    g_error ("no access units");
    return G_SOURCE_REMOVE;
}

int
main (int argc, char **argv)
{
    gst_init (&argc, &argv);
    GstElementFactory *f = gst_element_factory_find ("openh264enc");
    if (!f) {
        g_printerr ("no openh264enc: skipped\n");
        return 77;
    }
    gst_object_unref (f);

    CarVideoSetup setup = { .width = 800, .height = 480, .density = 160, .touch_width = 800, .touch_height = 480 };
    CarTestUi *ui = car_testui_new (&setup);
    Out o = { .loop = g_main_loop_new (NULL, FALSE) };
    g_autoptr (GError) error = NULL;
    CarVideo *v = car_video_new (800, 480, 30, "openh264enc", output, &o, &error);
    g_assert_no_error (error);
    for (int i = 0; i < 5; i++) {
        car_testui_touch (ui, 0, 100 + i * 50, 200);
        const uint8_t *pixels;
        int stride;
        car_testui_render (ui, &pixels, &stride);
        car_video_push (v, pixels, stride, i * 33333, i == 0);
    }
    guint t = g_timeout_add_seconds (30, timeout, NULL);
    g_main_loop_run (o.loop);
    g_source_remove (t);
    g_assert_true (o.first_key);
    g_assert_true (o.first_has_sps);
    g_assert_true (o.later_p);
    g_assert_cmpint (car_video_pending (v), ==, 0);
    car_video_free (v);
    car_testui_free (ui);

    g_autoptr (GBytes) icon = car_icon_png (64);
    gsize n;
    const uint8_t *png = g_bytes_get_data (icon, &n);
    g_assert_cmpuint (n, >, 100);
    g_assert_cmpmem (png, 4, "\x89PNG", 4);
    g_autoptr (GBytes) tone = car_tone (16000, 1, 880, 250);
    g_assert_cmpuint (g_bytes_get_size (tone), ==, 16000 / 4 * 2);
    g_main_loop_unref (o.loop);
    return 0;
}
