/* vg-tg-swap: two widgets in one place, one shown, swapped as ChatActivityEnterView swaps its mic and send buttons:
 * the one going scales to 0.1 and fades, the one coming scales from 0.1 and shows, 220 ms EASE_OUT_QUINT. The hidden
 * one takes no input. As big as the larger of the two. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define VG_TYPE_TG_SWAP (vg_tg_swap_get_type ())
G_DECLARE_FINAL_TYPE (VgTgSwap, vg_tg_swap, VG, TG_SWAP, GtkWidget)

/* `first` shown; either may be NULL (an empty place) */
GtkWidget *vg_tg_swap_new    (GtkWidget *first, GtkWidget *second);
void       vg_tg_swap_set    (VgTgSwap *self, gboolean second, gboolean animate);
gboolean   vg_tg_swap_get    (VgTgSwap *self);

G_END_DECLS
