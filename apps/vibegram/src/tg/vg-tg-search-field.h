/* vg-tg-search-field: Telegram's search field over the chat list, at rest (ui/Components/FragmentSearchField.java;
 * SPEC A1 §1).
 *
 * 48 dp tall with 4 dp of padding round a flat pill, 40 dp tall with a 20 dp radius, filled with
 * windowBackgroundWhiteBlackText at 5 % (7 % in a dark theme); the search icon (outline_search_1_24) 12 dp into it,
 * in that colour at 60 %, and the hint 48 dp in, 15 sp, at 50 %. A tap emits "activate": the page opens its search.
 * The page puts it 7 dp from the sides, moves it with the list and fades it (Telegram: over the first 48 dp the list
 * scrolls). */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define VG_TG_SEARCH_FIELD_HEIGHT 48

#define VG_TYPE_TG_SEARCH_FIELD (vg_tg_search_field_get_type ())
G_DECLARE_FINAL_TYPE (VgTgSearchField, vg_tg_search_field, VG, TG_SEARCH_FIELD, GtkWidget)

GtkWidget *vg_tg_search_field_new      (const char *hint);
void       vg_tg_search_field_set_hint (VgTgSearchField *self, const char *hint);

G_END_DECLS
