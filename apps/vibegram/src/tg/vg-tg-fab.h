/* vg-tg-fab: Telegram's floating button (ui/Components/FragmentFloatingButton.java; SPEC A1 §6).
 *
 * A 48 dp circle in featuredStickers_addButton (featuredStickers_addButtonPressed while pressed), with no shadow but
 * a hairline, and its icon at the icon's own size in chats_actionIcon: a mask icon of tg/icons, or a Lottie of
 * tg/lottie at its last frame (ContactsActivity's write_contacts_fab_icon, 44 dp). It shows and hides as Telegram's
 * does: 380 ms EASE_OUT_QUINT, the alpha, a scale from 0.4 and 40 dp of rise; a tap counts only once it is all there.
 * The page places it (right 20 dp, bottom 14 dp over what is under it).
 *
 * Signals: "clicked" (). */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define VG_TG_FAB_SIZE 48

#define VG_TYPE_TG_FAB (vg_tg_fab_get_type ())
G_DECLARE_FINAL_TYPE (VgTgFab, vg_tg_fab, VG, TG_FAB, GtkWidget)

/* `icon`: a tg/icons name (a bitmap at its own size, a vector `size` dp), or NULL and `lottie`, a tg/lottie name drawn
 * `size` dp */
GtkWidget *vg_tg_fab_new       (const char *icon, const char *lottie, double size, const char *label);
void       vg_tg_fab_set_shown (VgTgFab *self, gboolean shown, gboolean animate);
gboolean   vg_tg_fab_get_shown (VgTgFab *self);

G_END_DECLS
