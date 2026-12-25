/* vg-text-size: Settings' "Message text size" and "Message corners", Telegram's two sliders (ThemeActivity's
 * TextSizeCell and BubbleRadiusCell).
 *
 * The message text size is 12 to 30, 16 by default, kept in the vibeos.VibeGram key text-scale as size / 16 (so 1.0
 * is Telegram's 16 and a key from the five steps VibeGram had keeps its meaning). The sizes over a message follow
 * Telegram's (Theme.createChatResources): its text the size; the sender's name, a forward's and a reply's lines
 * (2 size + 10) / 3; a service line max (16, size) - 2; the time, a file's name and size fixed. All of it on top of
 * the system's Font size, which every text of the app follows already. The corners are message-corners, 0 to 17
 * (MessageDrawable's bubbleRadius; the joined corners min (6, it)). */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

#define VG_TEXT_SIZE_MIN     12
#define VG_TEXT_SIZE_MAX     30
#define VG_TEXT_SIZE_DEFAULT 16
#define VG_CORNERS_MAX       17

/* the key's factor for a size, held to 12..30 */
double      vg_text_size_scale      (int size);
/* the size nearest to a factor (a key written by hand, or by the steps of old), held to 12..30 */
int         vg_text_size_from_scale (double scale);
/* `px` (a size at the system's Font size) at `scale`, held to 12/16..30/16 */
double      vg_text_size_px         (double px, double scale);
/* Telegram's sizes derived from a message size (sp): the names and replies' lines, a service line's */
double      vg_text_size_smaller    (double size);
double      vg_text_size_action     (double size);

G_END_DECLS
