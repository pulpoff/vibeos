/* vr-glyph: a pad's buttons as the prompts show them, drawn with cairo in Racer's paper and ink: the PlayStation
 * shapes or the Xbox and Nintendo letters on a round cap, the triggers and shoulders and the Options or Menu button on
 * a pill, the left stick as a ring. Our own drawings, after the marks printed on the pads. Used on the HUD (vr-hud.c)
 * and on the cards (vr-screens.c, a GtkDrawingArea each). */
#pragma once

#include "vr-pad.h"

#include <cairo.h>
#include <gtk/gtk.h>

typedef enum {
    VR_GLYPH_SOUTH,                     /* Cross, A (B on a Nintendo pad) */
    VR_GLYPH_EAST,                      /* Circle, B (A) */
    VR_GLYPH_WEST,                      /* Square, X (Y) */
    VR_GLYPH_NORTH,                     /* Triangle, Y (X) */
    VR_GLYPH_GAS,                       /* R2, RT, ZR; R1, RB, R without triggers */
    VR_GLYPH_BRAKE,                     /* L2, LT, ZL; L1, LB, L */
    VR_GLYPH_START,                     /* Options, Menu, + */
    VR_GLYPH_STICK,                     /* the left stick */
    VR_GLYPH_SELECT,                    /* Share, View, - */
} VrGlyph;

/* the glyph's width for a height of `size` (the pills are wider than the caps) */
double vr_glyph_width (VrGlyph glyph, VrPadFamily family, bool triggers, double size);
/* drawn with its top left at x, y */
void   vr_glyph_draw  (cairo_t *cr, double x, double y, double size, VrGlyph glyph, VrPadFamily family, bool triggers);
/* a widget showing it, `size` pixels high */
GtkWidget *vr_glyph_new (VrGlyph glyph, VrPadFamily family, bool triggers, int size);
