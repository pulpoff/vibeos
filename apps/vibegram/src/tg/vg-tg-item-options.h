/* vg-tg-item-options: Telegram Android's popup menu, ItemOptions on ActionBarPopupWindow (SPEC A1 §7), the ⋮ menus.
 *
 * A card (popup_fixed_alert4: radius 12 dp, a faint shadow) in actionBarDefaultSubmenuBackground, as wide as its widest
 * row. Rows are ActionBarMenuSubItem's: 48 dp, the 24 dp icon at 18 dp, the text 16 sp at 61 dp (18 without an icon),
 * 18 dp at the end, the press the text's colour at 12 %. A gap is 8 dp of actionBarDefaultSubmenuSeparator. It lines up
 * with its anchor's right edge, its top at the anchor's foot (or above the anchor when it does not fit), moved by
 * set_translation_y (the main list's ⋮: -64 dp, over its button). It opens as ActionBarPopupWindow.startAnimation does
 * (the card grows down from its top as it fades in, the rows following in a cascade 6 dp from above, 150 + 16 x rows
 * ms) over the screen dimmed by the dim alpha (150 ms), the anchor bright over the dim when it has a scrim, and closes
 * 5 dp up as it fades (150 ms). A tap on a row closes it and runs the row's action; a tap outside, Back, Escape or
 * Alt+Left (the back gesture) just closes it.
 *
 * It goes into the root overlay of the anchor's window (vibeos_window_get_overlay) and destroys itself once closed. */
#pragma once

#include <gtk/gtk.h>
#include "vg-tg-keys.h"

G_BEGIN_DECLS

#define VG_TYPE_TG_ITEM_OPTIONS (vg_tg_item_options_get_type ())
G_DECLARE_FINAL_TYPE (VgTgItemOptions, vg_tg_item_options, VG, TG_ITEM_OPTIONS, GtkWidget)

typedef void (*VgTgItemAction) (gpointer data);

VgTgItemOptions *vg_tg_item_options_new (void);
/* the rows' text and icon colours (ItemOptions.setColors); actionBarDefaultSubmenuItem and ...ItemIcon by default */
void       vg_tg_item_options_set_colors        (VgTgItemOptions *self, VgTgKey text, VgTgKey icon);
/* the dim over the window, 0 to 255 (ItemOptions.setDimAlpha); 0x1A by default */
void       vg_tg_item_options_set_dim           (VgTgItemOptions *self, int alpha);
/* moves the card by `dy` dp from where it goes (ItemOptions.setTranslationY) */
void       vg_tg_item_options_set_translation_y (VgTgItemOptions *self, double dy);
/* its left edge on the anchor's (ItemOptions.setGravity (Gravity.LEFT), a profile row's) rather than its right */
void       vg_tg_item_options_set_gravity_left  (VgTgItemOptions *self, gboolean left);
/* the anchor drawn again over the dim, as it is (ItemOptions' scrim view): on `background` with those corners
 * (setScrimViewBackground; a section's row: RecyclerListView.getClipBackground, vg_tg_cell_get_corners), seen only
 * inside its list, less `clip_top` dp at the list's top (a header over it). Before present. */
void       vg_tg_item_options_set_scrim         (VgTgItemOptions *self, VgTgKey background, double top_radius,
                                                 double bottom_radius, double clip_top);
/* a row: Telegram's icon name (NULL for none) and its text; `action` runs with `data` once the menu has started
 * closing. Returns the row (a VibeosPressable). */
GtkWidget *vg_tg_item_options_add               (VgTgItemOptions *self, const char *icon, const char *label,
                                                 VgTgItemAction action, gpointer data);
void       vg_tg_item_options_add_gap           (VgTgItemOptions *self);
guint      vg_tg_item_options_get_n_items       (VgTgItemOptions *self);   /* the rows, not the gaps */
void       vg_tg_item_options_present           (VgTgItemOptions *self, GtkWidget *anchor);
void       vg_tg_item_options_dismiss           (VgTgItemOptions *self);

G_END_DECLS
