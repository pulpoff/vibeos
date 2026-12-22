/* vg-text-size: Settings > Text size, the size of a chat's messages: their text, and with it the names over them,
 * the messages they reply to, a file's name and size and their times. It multiplies the system's Font size (Display
 * size and text), which every text of the app follows already; the chat list, the bars and the composer keep the
 * system's. Five steps, as Telegram's message text size has them: the vibeos.VibeGram key text-scale. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

#define VG_TEXT_SIZE_STEPS   5
#define VG_TEXT_SIZE_DEFAULT 1        /* the step of 1, the system's size */

/* a step's factor: 0.85, 1, 1.15, 1.3, 1.5 */
double      vg_text_size_scale (guint step);
/* the step nearest to `scale` (a key changed by hand can hold any factor in the range) */
guint       vg_text_size_step  (double scale);
/* a step's name: Small, Default, Large, Larger, Largest (translated) */
const char *vg_text_size_name  (guint step);
/* `px` (a size at the system's Font size) at `scale`, held to the steps' range */
double      vg_text_size_px    (double px, double scale);

G_END_DECLS
