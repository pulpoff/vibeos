/* vg-warm: the GPU's programs and the fonts made ready before the screen needs them (vg-warm.c). */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* once `window` is on screen (the first window only), each kind of drawing VibeGram does drawn once, a step a frame
 * in the middle of `overlay` (the window's content; covered again by what is under it, so nothing shows) with GTK 4.22
 * or later, off screen while the main loop is idle before that; then each size, weight and style of the app's text
 * laid out once, an idle each, for its fonts; VIBEGRAM_WARM=0 leaves it all out, =1 makes the programs with Vulkan on
 * the CPU too */
void        vg_warm_up         (GtkWidget *window, GtkWidget *overlay);
/* the time it took in all, ms (0 before it is done, or when it was left out) */
double      vg_warm_up_ms      (void);
/* why it was left out (VIBEGRAM_WARM=0, GTK's CPU renderer, Vulkan on the CPU), or NULL */
const char *vg_warm_up_skipped (void);

G_END_DECLS
