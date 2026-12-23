/* vibeos-business: the Business look's own drawing, for the widgets that draw themselves (vibeos.Theme ui-theme
 * "business", or VIBEOS_UI_THEME=business): dark leather in polished rose-gold rims, rose-gold coins, the switch's
 * glowing track and bronze knob. Its textures are libvibeos's resources (business/, made by
 * tools/iconpack-business/make-business-pack.py --ui), as is the stylesheet laid over vibeos.css (business.css). */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* the theme's UI is Business's */
gboolean _vibeos_business (void);

/* rose gold, cream and bronze, as the stylesheet has them */
#define VIBEOS_BUSINESS_RIM_HI      0xfae2c6    /* a polished rim's crown, lit (the mock-ups' card rims) */
#define VIBEOS_BUSINESS_RIM         0xdeb696    /* its body: rosier down the sides */
#define VIBEOS_BUSINESS_SEAM        0x2b2420    /* the dark line between a rim and the leather */
#define VIBEOS_BUSINESS_RIM_LO      0x503d31    /* the line round it */
#define VIBEOS_BUSINESS_GLYPH_DARK  0x3a2216    /* a glyph pressed into a coin */
#define VIBEOS_BUSINESS_BRONZE      0xc9a07e    /* bare glyphs: the back arrow, the search glass */

GdkRGBA _vibeos_business_rgba (guint32 rgb, float alpha);

/* which edges of a card a list row draws the rim along: a group's first row has the top one, its last the bottom */
typedef enum {
  VIBEOS_BUSINESS_TOP    = 1 << 0,
  VIBEOS_BUSINESS_BOTTOM = 1 << 1,
} VibeosBusinessEdges;

#define VIBEOS_BUSINESS_RIM_W   3.0     /* dp: the crown 2 (6 px at 1080 px across) and the dark line inside it */

/* A card of leather in its rim, filling `shape`. The rim runs along the sides and, by `edges`, the top and the
 * bottom; the leather's grain is laid from (ox, oy) of the widget's own space, so the rows of one card, each drawing
 * its part, show one hide. */
void _vibeos_business_card (GtkSnapshot *snapshot, GtkWidget *widget, const GskRoundedRect *shape,
                            VibeosBusinessEdges edges, double ox, double oy);

/* the leather's grain over `rect` (clipped to it), from (ox, oy) */
void _vibeos_business_leather (GtkSnapshot *snapshot, GtkWidget *widget, const graphene_rect_t *rect, double ox,
                               double oy);

/* a rose-gold hairline across a card between two of its rows, at y, from x0 to x1: lit above, its shade under it */
void _vibeos_business_separator (GtkSnapshot *snapshot, GtkWidget *widget, double x0, double x1, double y);

/* a row's coin, filling `circle`, with the icon pressed into it */
void _vibeos_business_coin (GtkSnapshot *snapshot, GtkWidget *widget, const graphene_rect_t *circle,
                            const char *icon_name, double icon_size);

/* the switch: its track (w x h dp at x, y), the knob (knob dp across) at `position` (0 off .. 1 on) */
void _vibeos_business_switch (GtkSnapshot *snapshot, GtkWidget *widget, double x, double y, double w, double h,
                              double knob, double inset, double position);

/* a pressable drawn without its fill while Business is the UI: its glyph bare, as the mock-ups' back arrows */
struct _VibeosPressable;
void _vibeos_pressable_set_business_bare (struct _VibeosPressable *self, gboolean bare);

G_END_DECLS
