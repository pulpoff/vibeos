/* A test picture for the car's screen (car-testui.h). */
#include "car-testui.h"

#include "car-proto.h"

#include <cairo.h>
#include <math.h>

struct _CarTestUi {
    CarVideoSetup setup;
    cairo_surface_t *surface;
    /* the visible part: the picture less the margins, centred */
    double vx, vy, vw, vh;
    double scale;              /* the head unit's density against 160 dpi */
    double touch_x, touch_y;   /* in the picture, -1 before a touch */
    bool pressed;
    bool button_down;
    int taps;
    int driving, night;
    char *note;
    int64_t frames;
    gint64 drawn_second;
    bool dirty;
};

CarTestUi *
car_testui_new (const CarVideoSetup *setup)
{
    CarTestUi *ui = g_new0 (CarTestUi, 1);
    ui->setup = *setup;
    ui->surface = cairo_image_surface_create (CAIRO_FORMAT_RGB24, setup->width, setup->height);
    ui->vw = setup->width - setup->margin_width;
    ui->vh = setup->height - setup->margin_height;
    ui->vx = setup->margin_width / 2.0;
    ui->vy = setup->margin_height / 2.0;
    ui->scale = CLAMP (setup->density / 160.0, 0.75, 4.0);
    ui->touch_x = ui->touch_y = -1;
    ui->driving = ui->night = -1;
    ui->dirty = true;
    return ui;
}

void
car_testui_free (CarTestUi *ui)
{
    if (!ui)
        return;
    cairo_surface_destroy (ui->surface);
    g_free (ui->note);
    g_free (ui);
}

static void
button_rect (CarTestUi *ui, double *x, double *y, double *w, double *h)
{
    *w = 200 * ui->scale;
    *h = 72 * ui->scale;
    *x = ui->vx + (ui->vw - *w) / 2;
    *y = ui->vy + ui->vh * 0.55;
}

bool
car_testui_touch (CarTestUi *ui, int action, int x, int y)
{
    /* the touch coordinates span the visible part */
    ui->touch_x = ui->vx + (double) x * ui->vw / MAX (1, ui->setup.touch_width);
    ui->touch_y = ui->vy + (double) y * ui->vh / MAX (1, ui->setup.touch_height);
    ui->pressed = action == CAR_TOUCH_DOWN || action == CAR_TOUCH_MOVE || action == CAR_TOUCH_POINTER_DOWN;
    double bx, by, bw, bh;
    button_rect (ui, &bx, &by, &bw, &bh);
    bool inside = ui->touch_x >= bx && ui->touch_x < bx + bw && ui->touch_y >= by && ui->touch_y < by + bh;
    bool tapped = false;
    if (action == CAR_TOUCH_DOWN)
        ui->button_down = inside;
    else if (action == CAR_TOUCH_UP) {
        tapped = ui->button_down && inside;
        ui->button_down = false;
        if (tapped)
            ui->taps++;
    }
    ui->dirty = true;
    return tapped;
}

void
car_testui_set_driving (CarTestUi *ui, int driving_status, int night)
{
    ui->driving = driving_status;
    ui->night = night;
    ui->dirty = true;
}

void
car_testui_set_note (CarTestUi *ui, const char *note)
{
    g_free (ui->note);
    ui->note = g_strdup (note);
    ui->dirty = true;
}

bool
car_testui_dirty (CarTestUi *ui)
{
    return ui->dirty || g_get_real_time () / G_USEC_PER_SEC != ui->drawn_second;
}

static void
text (cairo_t *cr, double x, double y, double size, bool bold, const char *s)
{
    cairo_select_font_face (cr, "sans-serif", CAIRO_FONT_SLANT_NORMAL,
                            bold ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size (cr, size);
    cairo_move_to (cr, x, y);
    cairo_show_text (cr, s);
}

static void
rounded (cairo_t *cr, double x, double y, double w, double h, double r)
{
    cairo_new_sub_path (cr);
    cairo_arc (cr, x + w - r, y + r, r, -G_PI / 2, 0);
    cairo_arc (cr, x + w - r, y + h - r, r, 0, G_PI / 2);
    cairo_arc (cr, x + r, y + h - r, r, G_PI / 2, G_PI);
    cairo_arc (cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
    cairo_close_path (cr);
}

void
car_testui_render (CarTestUi *ui, const uint8_t **pixels, int *stride)
{
    cairo_t *cr = cairo_create (ui->surface);
    double s = ui->scale;
    bool night = ui->night == 1;

    /* the margins black, as the head unit crops them */
    cairo_set_source_rgb (cr, 0, 0, 0);
    cairo_paint (cr);
    cairo_rectangle (cr, ui->vx, ui->vy, ui->vw, ui->vh);
    cairo_clip (cr);
    if (night)
        cairo_set_source_rgb (cr, 0.04, 0.05, 0.08);
    else
        cairo_set_source_rgb (cr, 0.10, 0.13, 0.20);
    cairo_paint (cr);

    /* a frame inside the visible part: its edges must all show on the car's screen */
    cairo_set_source_rgb (cr, 0.35, 0.65, 1.0);
    cairo_set_line_width (cr, 4);
    cairo_rectangle (cr, ui->vx + 2, ui->vy + 2, ui->vw - 4, ui->vh - 4);
    cairo_stroke (cr);

    double x = ui->vx + 24 * s, y = ui->vy + 44 * s;
    cairo_set_source_rgb (cr, 1, 1, 1);
    text (cr, x, y, 30 * s, true, "VibeOS");
    cairo_set_source_rgb (cr, 0.75, 0.8, 0.9);
    text (cr, x, y + 28 * s, 16 * s, false, "Car test screen");

    g_autoptr (GDateTime) now = g_date_time_new_now_local ();
    g_autofree char *clock = g_date_time_format (now, "%H:%M:%S");
    cairo_text_extents_t ext;
    cairo_select_font_face (cr, "sans-serif", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size (cr, 30 * s);
    cairo_text_extents (cr, clock, &ext);
    cairo_set_source_rgb (cr, 1, 1, 1);
    text (cr, ui->vx + ui->vw - 24 * s - ext.x_advance, y, 30 * s, true, clock);

    g_autofree char *info = g_strdup_printf (
        "%dx%d  visible %.0fx%.0f  %d dpi  touch %dx%d  frame %" G_GINT64_FORMAT "  taps %d", ui->setup.width,
        ui->setup.height, ui->vw, ui->vh, ui->setup.density, ui->setup.touch_width, ui->setup.touch_height, ui->frames,
        ui->taps);
    cairo_set_source_rgb (cr, 0.75, 0.8, 0.9);
    text (cr, x, y + 58 * s, 13 * s, false, info);
    g_autofree char *state = g_strdup_printf (
        "driving: %s   night: %s%s%s",
        ui->driving < 0 ? "unknown" : ui->driving == 0 ? "unrestricted" : "restricted",
        ui->night < 0 ? "unknown" : ui->night ? "yes" : "no", ui->note ? "   " : "", ui->note ? ui->note : "");
    text (cr, x, y + 78 * s, 13 * s, false, state);

    double bx, by, bw, bh;
    button_rect (ui, &bx, &by, &bw, &bh);
    rounded (cr, bx, by, bw, bh, 14 * s);
    if (ui->button_down)
        cairo_set_source_rgb (cr, 0.95, 0.55, 0.2);
    else if (ui->taps % 2)
        cairo_set_source_rgb (cr, 0.25, 0.7, 0.45);
    else
        cairo_set_source_rgb (cr, 0.2, 0.45, 0.9);
    cairo_fill (cr);
    cairo_set_source_rgb (cr, 1, 1, 1);
    const char *label = "Tap: beep";
    cairo_select_font_face (cr, "sans-serif", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size (cr, 24 * s);
    cairo_text_extents (cr, label, &ext);
    text (cr, bx + (bw - ext.x_advance) / 2, by + bh / 2 + ext.height / 2, 24 * s, true, label);

    if (ui->touch_x >= 0) {
        cairo_set_source_rgb (cr, ui->pressed ? 1.0 : 0.6, ui->pressed ? 0.3 : 0.6, 0.3);
        cairo_set_line_width (cr, 2);
        cairo_move_to (cr, ui->touch_x - 30 * s, ui->touch_y);
        cairo_line_to (cr, ui->touch_x + 30 * s, ui->touch_y);
        cairo_move_to (cr, ui->touch_x, ui->touch_y - 30 * s);
        cairo_line_to (cr, ui->touch_x, ui->touch_y + 30 * s);
        cairo_stroke (cr);
        cairo_arc (cr, ui->touch_x, ui->touch_y, 12 * s, 0, 2 * G_PI);
        cairo_stroke (cr);
    }
    cairo_destroy (cr);
    cairo_surface_flush (ui->surface);
    ui->frames++;
    ui->dirty = false;
    ui->drawn_second = g_get_real_time () / G_USEC_PER_SEC;
    *pixels = cairo_image_surface_get_data (ui->surface);
    *stride = cairo_image_surface_get_stride (ui->surface);
}
