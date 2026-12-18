/* The notes' colours and backgrounds, as cards and the editor paint them, and their names.
 *
 * The colours are VibeOS's own pastels in the light theme and deep tones of the same hues in the dark one, so the
 * text on them stays the theme's. A background is a band of Font Awesome drawings (CC BY 4.0) at the foot of the
 * note, in a tone of its colour. */
#pragma once

#include <gtk/gtk.h>

#include "nt-note.h"

G_BEGIN_DECLS

/* the note's fill; NT_COLOR_DEFAULT: the window's surface */
GdkRGBA     nt_palette_fill        (NtColor color);
/* the swatch shown for it in the colour row (the fill, and for the default the surface with a line round it) */
const char *nt_palette_color_name  (NtColor color);
const char *nt_palette_background_name (NtBackground background);
/* the background's drawings (icon names), NULL-terminated */
const char *const *nt_palette_background_glyphs (NtBackground background);
/* the band of drawings over the bottom of a `width` x `height` box, in `ink` */
void        nt_palette_draw_background (GtkSnapshot *snapshot, GtkWidget *widget, NtBackground background,
                                        double width, double height, const GdkRGBA *ink);
/* the ink for drawings and outlines on a note of `color` */
GdkRGBA     nt_palette_ink         (NtColor color);

G_END_DECLS
