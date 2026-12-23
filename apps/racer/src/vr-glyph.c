/* vr-glyph: a pad's buttons, drawn (vr-glyph.h). */
#include "vr-glyph.h"

#include "vr-palette.h"

#include <math.h>
#include <pango/pangocairo.h>

static bool
pill (VrGlyph g)
{
    return g == VR_GLYPH_GAS || g == VR_GLYPH_BRAKE || g == VR_GLYPH_START || g == VR_GLYPH_SELECT;
}

/* what is written on it: a letter, or a trigger's name; NULL for the PlayStation shapes and the drawn ones */
static const char *
mark (VrGlyph g, VrPadFamily f, bool triggers)
{
    static const char *const xbox[4] = { "A", "B", "X", "Y" }, *const nintendo[4] = { "B", "A", "Y", "X" };
    switch (g) {
    case VR_GLYPH_SOUTH:
    case VR_GLYPH_EAST:
    case VR_GLYPH_WEST:
    case VR_GLYPH_NORTH:
        return f == VR_FAMILY_PLAYSTATION ? NULL : f == VR_FAMILY_NINTENDO ? nintendo[g] : xbox[g];
    case VR_GLYPH_GAS:
        return f == VR_FAMILY_PLAYSTATION ? (triggers ? "R2" : "R1")
               : f == VR_FAMILY_NINTENDO  ? (triggers ? "ZR" : "R")
                                          : (triggers ? "RT" : "RB");
    case VR_GLYPH_BRAKE:
        return f == VR_FAMILY_PLAYSTATION ? (triggers ? "L2" : "L1")
               : f == VR_FAMILY_NINTENDO  ? (triggers ? "ZL" : "L")
                                          : (triggers ? "LT" : "LB");
    case VR_GLYPH_START:
        return f == VR_FAMILY_NINTENDO ? "+" : NULL;
    case VR_GLYPH_SELECT:
        return f == VR_FAMILY_NINTENDO ? "−" : NULL;
    default:
        return NULL;
    }
}

double
vr_glyph_width (VrGlyph glyph, VrPadFamily family, bool triggers, double size)
{
    if (glyph == VR_GLYPH_START || glyph == VR_GLYPH_SELECT)
        return size * 1.5;
    return pill (glyph) ? size * 1.45 : size;
}

static void
set (cairo_t *cr, VrRgb c, double a)
{
    cairo_set_source_rgba (cr, c.r, c.g, c.b, a);
}

static void
text (cairo_t *cr, const char *s, double cx, double cy, double px)
{
    PangoLayout *layout = pango_cairo_create_layout (cr);
    PangoFontDescription *fd = pango_font_description_from_string ("Roboto");
    pango_font_description_set_absolute_size (fd, px * PANGO_SCALE);
    pango_font_description_set_weight (fd, PANGO_WEIGHT_HEAVY);
    pango_layout_set_font_description (layout, fd);
    pango_font_description_free (fd);
    pango_layout_set_text (layout, s, -1);
    PangoRectangle ink;
    pango_layout_get_pixel_extents (layout, &ink, NULL);
    cairo_move_to (cr, cx - ink.x - ink.width * 0.5, cy - ink.y - ink.height * 0.5);
    pango_cairo_show_layout (cr, layout);
    g_object_unref (layout);
}

void
vr_glyph_draw (cairo_t *cr, double x, double y, double size, VrGlyph glyph, VrPadFamily family, bool triggers)
{
    VrRgb ink = VR_INK, paper = VR_PAPER_CARD;
    double w = vr_glyph_width (glyph, family, triggers, size), h = size;
    double l = fmax (1.2, size * 0.075);
    double cx = x + w * 0.5, cy = y + h * 0.5;
    cairo_save (cr);
    cairo_new_path (cr);
    cairo_set_line_width (cr, l);
    cairo_set_line_cap (cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join (cr, CAIRO_LINE_JOIN_ROUND);
    /* the cap */
    if (pill (glyph)) {
        double r = (h - l) * 0.5;
        cairo_new_sub_path (cr);
        cairo_arc (cr, x + w - l * 0.5 - r, cy, r, -G_PI / 2, G_PI / 2);
        cairo_arc (cr, x + l * 0.5 + r, cy, r, G_PI / 2, 3 * G_PI / 2);
        cairo_close_path (cr);
    } else {
        cairo_arc (cr, cx, cy, (h - l) * 0.5, 0, 2 * G_PI);
    }
    set (cr, paper, 1.0);
    cairo_fill_preserve (cr);
    set (cr, ink, 1.0);
    cairo_stroke (cr);

    const char *m = mark (glyph, family, triggers);
    double s = size * 0.25;             /* a shape's half size */
    if (m) {
        text (cr, m, cx, cy, size * (pill (glyph) ? 0.46 : 0.56));
    } else if (glyph == VR_GLYPH_START) {
        /* three short lines, Options' and Menu's */
        for (int k = -1; k <= 1; k++) {
            cairo_move_to (cr, cx - s * 0.9, cy + k * s * 0.62);
            cairo_line_to (cr, cx + s * 0.9, cy + k * s * 0.62);
        }
        cairo_set_line_width (cr, l * 1.1);
        cairo_stroke (cr);
    } else if (glyph == VR_GLYPH_SELECT && family == VR_FAMILY_PLAYSTATION) {
        /* Share's: a bar with three rays over it */
        cairo_move_to (cr, cx - s * 0.6, cy + s * 0.55);
        cairo_line_to (cr, cx + s * 0.6, cy + s * 0.55);
        for (int k = -1; k <= 1; k++) {
            cairo_move_to (cr, cx + k * s * 0.55, cy - s * 0.05);
            cairo_line_to (cr, cx + k * s * 0.85, cy - s * 0.65);
        }
        cairo_set_line_width (cr, l * 1.1);
        cairo_stroke (cr);
    } else if (glyph == VR_GLYPH_SELECT) {
        /* View's: two squares, one over the other's corner */
        cairo_set_line_width (cr, l * 0.95);
        cairo_rectangle (cr, cx - s * 0.75, cy - s * 0.55, s * 0.95, s * 0.8);
        cairo_stroke (cr);
        cairo_rectangle (cr, cx - s * 0.2, cy - s * 0.15, s * 0.95, s * 0.8);
        set (cr, paper, 1.0);
        cairo_fill_preserve (cr);
        set (cr, ink, 1.0);
        cairo_stroke (cr);
    } else if (glyph == VR_GLYPH_STICK) {
        /* the stick's top, seen from above, and its way left and right */
        cairo_arc (cr, cx, cy, s * 0.95, 0, 2 * G_PI);
        cairo_fill (cr);
        cairo_set_line_width (cr, l * 0.9);
        for (int k = -1; k <= 1; k += 2) {
            cairo_move_to (cr, cx + k * s * 1.25, cy - s * 0.45);
            cairo_line_to (cr, cx + k * s * 1.65, cy);
            cairo_line_to (cr, cx + k * s * 1.25, cy + s * 0.45);
        }
        cairo_stroke (cr);
    } else {
        /* the PlayStation shapes, in ink */
        cairo_set_line_width (cr, l * 1.25);
        switch (glyph) {
        case VR_GLYPH_SOUTH:
            cairo_move_to (cr, cx - s, cy - s);
            cairo_line_to (cr, cx + s, cy + s);
            cairo_move_to (cr, cx + s, cy - s);
            cairo_line_to (cr, cx - s, cy + s);
            break;
        case VR_GLYPH_EAST:
            cairo_arc (cr, cx, cy, s * 1.05, 0, 2 * G_PI);
            break;
        case VR_GLYPH_WEST:
            cairo_rectangle (cr, cx - s * 0.95, cy - s * 0.95, s * 1.9, s * 1.9);
            break;
        case VR_GLYPH_NORTH:
            cairo_move_to (cr, cx, cy - s * 1.15);
            cairo_line_to (cr, cx + s * 1.1, cy + s * 0.8);
            cairo_line_to (cr, cx - s * 1.1, cy + s * 0.8);
            cairo_close_path (cr);
            break;
        default:
            break;
        }
        cairo_stroke (cr);
    }
    cairo_restore (cr);
}

typedef struct {
    VrGlyph glyph;
    VrPadFamily family;
    bool triggers;
} Spec;

static void
draw (GtkDrawingArea *area, cairo_t *cr, int w, int h, gpointer data)
{
    const Spec *s = data;
    vr_glyph_draw (cr, 0, 0, h, s->glyph, s->family, s->triggers);
}

GtkWidget *
vr_glyph_new (VrGlyph glyph, VrPadFamily family, bool triggers, int size)
{
    GtkWidget *d = gtk_drawing_area_new ();
    Spec *s = g_new (Spec, 1);
    *s = (Spec) { glyph, family, triggers };
    gtk_drawing_area_set_content_width (GTK_DRAWING_AREA (d), (int) ceil (vr_glyph_width (glyph, family, triggers, size)));
    gtk_drawing_area_set_content_height (GTK_DRAWING_AREA (d), size);
    gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (d), draw, s, g_free);
    gtk_widget_set_valign (d, GTK_ALIGN_CENTER);
    return d;
}
