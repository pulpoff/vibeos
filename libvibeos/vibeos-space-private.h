/* vibeos-space: the Space look's own drawing, for the widgets that draw themselves (vibeos.Theme ui-theme "space",
 * or VIBEOS_UI_THEME=space): plates of gunmetal in chamfered frames with screws in their corners, raised tabs with
 * hatched slots along their tops and bottoms and vents down their sides; notched dividers; machined bezels round the
 * glyphs; switches of lit blue glass with a steel knob. The frames are paths drawn here; the textures (the plates'
 * brushed metal, the bezel, the screw, the switch's tracks and knob) are libvibeos's resources (space/, made by
 * tools/iconpack-space/make-space-pack.py --ui), as is the stylesheet laid over vibeos.css (space.css). The colours
 * match the Space top shade's (extension/skinspace.js). */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* the theme's UI is Space's */
gboolean _vibeos_space (void);

/* gunmetal, steel and the lights, as the stylesheet has them */
#define VIBEOS_SPACE_EDGE       0x0c0f12    /* the dark line round a frame */
#define VIBEOS_SPACE_BEVEL_HI   0xa3abb1    /* a frame's outer bevel, lit along the top */
#define VIBEOS_SPACE_BEVEL      0x737b81    /* down the sides */
#define VIBEOS_SPACE_BEVEL_LO   0x50575d    /* along the bottom */
#define VIBEOS_SPACE_FRAME_HI   0x626a70    /* a frame's body, lit at the top */
#define VIBEOS_SPACE_FRAME      0x4d555b    /* its body */
#define VIBEOS_SPACE_FRAME_LO   0x3b4247    /* along the bottom */
#define VIBEOS_SPACE_GROOVE     0x13171b    /* the groove between a frame and its plate */
#define VIBEOS_SPACE_LIP        0x5c666e    /* the plate's lit edge inside the groove */
#define VIBEOS_SPACE_SLOT       0x13171a    /* a hatched slot's dark */
#define VIBEOS_SPACE_GLYPH      0xdde6ee    /* a bezel's glyph, the search glass */
#define VIBEOS_SPACE_CYAN       0x6ed7ff    /* the lights (skinspace.js cyan) */
#define VIBEOS_SPACE_PALE       0xc8e4f5    /* a lit light's core (skinspace.js pale) */

GdkRGBA _vibeos_space_rgba (guint32 rgb, float alpha);

/* which edges of a plate a list row draws the frame along: a group's first row has the top one, its last the bottom;
 * LIT: the tabs hold cyan lights as well as their slots, as a plate of controls (the data usage period's) */
typedef enum {
  VIBEOS_SPACE_TOP    = 1 << 0,
  VIBEOS_SPACE_BOTTOM = 1 << 1,
  VIBEOS_SPACE_LIT    = 1 << 2,
} VibeosSpaceEdges;

/* the side margin of a list's plates and of the search bar on a phone (narrower than PHONE_MAX dp), as the mock-ups':
 * `side` (the look's usual 16 dp) when Space is not the UI or on a wider list */
#define VIBEOS_SPACE_SIDE       12
#define VIBEOS_SPACE_PHONE_MAX  600
int _vibeos_space_side (int side, double width);

/* dp: the frame's width, from its outside to the plate, and how far a tab stands out of it */
#define VIBEOS_SPACE_RIM        5.0
#define VIBEOS_SPACE_TAB_OUT    1.4

/* A plate of gunmetal in its frame, filling `bounds`: the frame along the sides and, by `edges`, the top and the
 * bottom, cut at 45 degrees at the corners those have, with their screws and tabs; vents down the sides of a top or
 * a bottom piece. The plate's brushing is laid from (ox, oy) of the widget's own space, so the rows of one plate,
 * each drawing its part, show one plate. */
void _vibeos_space_card (GtkSnapshot *snapshot, GtkWidget *widget, const graphene_rect_t *bounds,
                         VibeosSpaceEdges edges, double ox, double oy);

/* the notched divider across a plate between two of its rows, at y, over a plate w wide: an inset groove from x0 to
 * x1 with a slot across its middle, hatched at both ends, a raised rail between */
void _vibeos_space_separator (GtkSnapshot *snapshot, GtkWidget *widget, double x0, double x1, double y, double w);

/* the short upright groove a row draws before its switch, as the mock-ups': h dp tall, centred on y, at x */
void _vibeos_space_upright (GtkSnapshot *snapshot, double x, double y, double h);

/* a row's bezel, filling `circle`, with the icon on its face */
void _vibeos_space_bezel (GtkSnapshot *snapshot, GtkWidget *widget, const graphene_rect_t *circle,
                          const char *icon_name, double icon_size);

/* the switch: its track (w x h dp at x, y), the knob (knob dp across) at `position` (0 off .. 1 on) */
void _vibeos_space_switch (GtkSnapshot *snapshot, GtkWidget *widget, double x, double y, double w, double h,
                           double knob, double inset, double position);

G_END_DECLS
