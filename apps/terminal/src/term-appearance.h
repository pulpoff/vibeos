/* The looks the Terminal's Settings offer: the background, the 16 ANSI colours, the font's size. Plain data and
 * lookups, no GTK: the tests link them alone. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

typedef struct {
  const char *id;               /* what the setting stores */
  const char *name;             /* what Settings shows (translated there) */
  const char *colour;           /* the background as "#rrggbb"; NULL: the theme's surface */
} TermBackground;

typedef struct {
  const char *id;
  const char *name;
  const char *palette[16];      /* "#rrggbb": black, red, green, yellow, blue, magenta, cyan, white, then bright */
} TermColors;

extern const TermBackground term_backgrounds[];
extern const guint          term_n_backgrounds;
extern const TermColors     term_colour_schemes[];
extern const guint          term_n_colour_schemes;
/* the sizes (in points) Settings offers; the setting's 0 is the system's monospace size */
extern const int            term_font_sizes[];
extern const guint          term_n_font_sizes;

/* the one with this id, or the first (black; GNOME's colours) for an id that is none: an old or wrong setting */
const TermBackground *term_background_find (const char *id);
const TermColors     *term_colors_find     (const char *id);
guint                 term_background_index (const char *id);
guint                 term_colors_index     (const char *id);

G_END_DECLS
