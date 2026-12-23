/* vibeos-baked: drawing Business's and Space's rows so that a list of them scrolls smoothly. A list that scrolls draws
 * its rows again each frame, and GTK's renderers draw some nodes at a cost far beyond their looks each time: a path
 * with cairo, a blurred shadow (a text-shadow too) offscreen, a repeat node narrower than its tile from an offscreen
 * copy of the tile. Space's frames were some 1400 paths a screen (6 frames a second on the S10e), Business's rims two
 * blurred shadows and four gradients a row. Here a part that looks the same wherever it is drawn is drawn once and
 * kept as textures (a row's frame: two to four), a label's shade is drawn from copies of its glyphs, and a texture is
 * laid as tiles of its own. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* draws a part in its own coordinates: (0, 0) the origin of its bounds, w x h */
typedef void (*VibeosBakeFunc) (GtkSnapshot *snapshot, double w, double h, gconstpointer data);

/* the part `key` drawn by `draw` over `bounds`, from textures of it kept for its size and the screen's scale; `key`
 * names the part and whatever else it depends on (its edges, its corners). Only its pieces along its edges are kept,
 * `left`, `right`, `top` and `bottom` deep (0: nothing along that edge); what lies between them must be clear, for
 * the caller draws it. With all four 0, or where the pieces would meet or cross, the part is kept whole. */
void _vibeos_baked (GtkSnapshot *snapshot, GtkWidget *widget, const char *key, const graphene_rect_t *bounds,
                    double left, double right, double top, double bottom, VibeosBakeFunc draw, gconstpointer data);

/* `child` (a label of `widget`'s) drawn with the shade under its text that a stylesheet's text-shadow (0 dy blur
 * alpha(black, alpha)) would give it, from copies of its glyphs, drawn as the text is, from the glyph cache. The child
 * must have no text-shadow of its own. */
void _vibeos_snapshot_shaded (GtkWidget *widget, GtkWidget *child, GtkSnapshot *snapshot, double dy, double blur,
                              float alpha);

/* `texture` laid over `rect` as tiles `tile` wide and high on the grid from (ox, oy), clipped to `rect`: each tile a
 * texture of its own, for a row of a card is lower than a tile (50 to 70 dp, under 96 dp tiles). */
void _vibeos_snapshot_tiles (GtkSnapshot *snapshot, GdkTexture *texture, const graphene_rect_t *rect, double ox,
                             double oy, double tile);

G_END_DECLS
