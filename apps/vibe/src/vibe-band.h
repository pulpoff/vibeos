/* vibe-band: Vision help's colour code (a11y-r3 item 13, ui-r3-settings.md §3): a full-width band under Vibe's bar
 * in one of nine colours, each with its shape and its word, never the colour alone; line 2 says what to do now. The
 * fills are the same in both themes and their text is black; a black outline keeps them apart from a light page. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

typedef enum {
  VIBE_BAND_NEUTRAL,            /* idle, quiet hours, offline: no fill */
  VIBE_BAND_LISTENING,          /* cyan */
  VIBE_BAND_WORKING,            /* grey */
  VIBE_BAND_SPEAKING,           /* violet */
  VIBE_BAND_DONE,               /* green */
  VIBE_BAND_NOT_DONE,           /* red */
  VIBE_BAND_WAITING,            /* white: a card with no subject */
  VIBE_BAND_CALLS,              /* yellow */
  VIBE_BAND_MESSAGES,           /* orange */
  VIBE_BAND_TIME,               /* pink */
  VIBE_BAND_N,
} VibeBandColour;

#define VIBE_TYPE_BAND (vibe_band_get_type ())
G_DECLARE_FINAL_TYPE (VibeBand, vibe_band, VIBE, BAND, GtkWidget)

GtkWidget *vibe_band_new (void);
/* the colour, its shape (an icon name), the word ("Listening", "Incoming call · Anna") and line 2 (NULL: none) */
void       vibe_band_set (VibeBand *self, VibeBandColour colour, const char *icon, const char *word,
                          const char *line2);
VibeBandColour vibe_band_get_colour (VibeBand *self);
/* the colour as a fill, for the frame round the conversation; FALSE for the neutral band (no fill) */
gboolean   vibe_band_colour_rgba (VibeBandColour colour, GdkRGBA *rgba);

G_END_DECLS
