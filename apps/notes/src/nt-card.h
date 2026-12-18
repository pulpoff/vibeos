/* NtCard: a note on the main screen. Its pictures and drawings at the top, edge to edge; its title; its text, or the
 * first of its checklist's items with "+ 3 checked items" under them; its recording's length; its reminder and
 * labels as chips; on its colour, with its background's drawings at its foot, or outlined on the page's.
 *
 * A tap emits "tapped", a long press "held"; selected, it has a thick outline. */
#pragma once

#include <gtk/gtk.h>

#include "nt-store.h"

G_BEGIN_DECLS

#define NT_TYPE_CARD (nt_card_get_type ())
G_DECLARE_FINAL_TYPE (NtCard, nt_card, NT, CARD, GtkWidget)

GtkWidget *nt_card_new          (NtStore *store, NtNote *note);
NtNote    *nt_card_get_note     (NtCard *self);
/* the note changed: its content made again */
void       nt_card_update       (NtCard *self);
void       nt_card_set_selected (NtCard *self, gboolean selected);
gboolean   nt_card_get_selected (NtCard *self);
/* the list view: more of the text shows */
void       nt_card_set_wide     (NtCard *self, gboolean wide);
/* how many lines of text and items a card shows */
#define NT_CARD_LINES      10
#define NT_CARD_LINES_WIDE 14
#define NT_CARD_ITEMS      8

G_END_DECLS
