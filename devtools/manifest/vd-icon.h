/* vd-icon: an app's icon, a Font Awesome glyph in white on a rounded square of a chosen colour, as the SVG an app
 * ships (data/<app id>.svg). Shared by vibeos-devd (a new project's icon) and vibe-sdk (vibe-sdk icon). The glyphs are
 * Font Awesome 4.7's (SIL OFL 1.1), a curated set made into vd-icon-glyphs.c by icons/gen-fa-glyphs.py. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

typedef struct {
  const char *name;     /* "calculator": what fa-calculator is */
  const char *words;    /* the words of an app's name that make it the default for the app: "calculator calc tip" */
  int         width, height;
  const char *path;     /* SVG path data, y down, the glyph's box at 0,0, width x height */
} VdIconGlyph;

extern const VdIconGlyph vd_icon_glyphs[];

/* the glyph called `name` ("calculator", "fa-calculator", "FA calculator"), or NULL */
const VdIconGlyph *vd_icon_find (const char *name);

/* the names, one per line, for vibe-sdk icons */
char *vd_icon_names (void);

/* `color` as "#rrggbb" (from "#rgb", "rrggbb" or a colour's name: red, green, blue, ...), or NULL when it is none */
char *vd_icon_color_parse (const char *color);

/* the icon: a 128 x 128 SVG, or NULL with `error` saying which of `glyph` and `color` is wrong (and what is there) */
char *vd_icon_svg (const char *glyph, const char *color, GError **error);

/* a new app's own icon, from its name and id alone: the glyph a word of the name asks for (a "Tip calculator" gets the
 * calculator), else one by the id's hash, on one of the palette's colours by the same hash. *glyph is a name of the
 * table; *color a "#rrggbb" to g_free */
void vd_icon_default (const char *app_name, const char *app_id, const char **glyph, char **color);

G_END_DECLS
