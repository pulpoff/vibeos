/* Car's icon for the car's screen, and the test beep (car-assets.h). */
#include "car-assets.h"

#include <cairo.h>
#include <math.h>
#include <stdint.h>

static cairo_status_t
append (void *closure, const unsigned char *data, unsigned int length)
{
    g_byte_array_append (closure, data, length);
    return CAIRO_STATUS_SUCCESS;
}

GBytes *
car_icon_png (int size)
{
    cairo_surface_t *surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, size, size);
    cairo_t *cr = cairo_create (surface);
    double r = size * 0.22, s = size;
    cairo_new_sub_path (cr);
    cairo_arc (cr, s - r, r, r, -G_PI / 2, 0);
    cairo_arc (cr, s - r, s - r, r, 0, G_PI / 2);
    cairo_arc (cr, r, s - r, r, G_PI / 2, G_PI);
    cairo_arc (cr, r, r, r, G_PI, 3 * G_PI / 2);
    cairo_close_path (cr);
    cairo_pattern_t *g = cairo_pattern_create_linear (0, 0, s, s);
    cairo_pattern_add_color_stop_rgb (g, 0, 0.35, 0.55, 1.0);
    cairo_pattern_add_color_stop_rgb (g, 1, 0.55, 0.3, 0.95);
    cairo_set_source (cr, g);
    cairo_fill (cr);
    cairo_pattern_destroy (g);
    /* a V */
    cairo_set_source_rgb (cr, 1, 1, 1);
    cairo_set_line_width (cr, s * 0.12);
    cairo_set_line_cap (cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join (cr, CAIRO_LINE_JOIN_ROUND);
    cairo_move_to (cr, s * 0.28, s * 0.3);
    cairo_line_to (cr, s * 0.5, s * 0.72);
    cairo_line_to (cr, s * 0.72, s * 0.3);
    cairo_stroke (cr);
    cairo_destroy (cr);
    GByteArray *png = g_byte_array_new ();
    cairo_surface_write_to_png_stream (surface, append, png);
    cairo_surface_destroy (surface);
    return g_byte_array_free_to_bytes (png);
}

GBytes *
car_tone (int rate, int channels, double freq, int ms)
{
    int frames = rate * ms / 1000, fade = rate / 100;
    int16_t *pcm = g_new (int16_t, (gsize) frames * channels);
    for (int i = 0; i < frames; i++) {
        double env = 1.0;
        if (i < fade)
            env = (double) i / fade;
        else if (i > frames - fade)
            env = (double) (frames - i) / fade;
        int16_t v = (int16_t) (sin (2 * G_PI * freq * i / rate) * 0.4 * 32767 * env);
        for (int c = 0; c < channels; c++)
            pcm[i * channels + c] = GINT16_TO_LE (v);
    }
    return g_bytes_new_take (pcm, (gsize) frames * channels * sizeof (int16_t));
}
