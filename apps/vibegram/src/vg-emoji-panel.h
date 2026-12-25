/* vg-emoji-panel: Telegram's emoji keyboard under a chat's input island (EmojiView's emoji page, A5 §4.4): the
 * category strip, the grid of emoji with the recently used first, and the backspace button. It opens in the place of
 * the on-screen keyboard, at its height. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define VG_TYPE_EMOJI_PANEL (vg_emoji_panel_get_type ())
G_DECLARE_FINAL_TYPE (VgEmojiPanel, vg_emoji_panel, VG, EMOJI_PANEL, GtkWidget)

/* Signals: "picked" (const char *emoji): an emoji tapped, put in the recents already. "backspace": the backspace
 * button, once per character to delete (held, again and again). "closed": closed by back (vg_emoji_panel_back). */
GtkWidget *vg_emoji_panel_new      (void);

/* shown at the keyboard's height: what the window last shrank by for it when `keyboard_up` (the field had the focus,
 * so the keyboard is up), else as last measured (Telegram's kbd_height, 200 dp before any) */
void       vg_emoji_panel_open     (VgEmojiPanel *self, gboolean keyboard_up);
void       vg_emoji_panel_close    (VgEmojiPanel *self);
gboolean   vg_emoji_panel_is_open  (VgEmojiPanel *self);

/* back in `window`: the panel open in it closes ("closed"); FALSE when none was */
gboolean   vg_emoji_panel_back     (GtkWidget *window);

/* the keyboard's height followed in `widget`'s window from now (once its window is there: from a map handler) */
void       vg_emoji_panel_watch    (GtkWidget *widget);

/* for the tests: the emoji at `index` in the grid (the recents first), picked as a tap would; NULL past the end */
const char *vg_emoji_panel_pick    (VgEmojiPanel *self, guint index);
/* the category tab the strip shows selected: 0 the recents, 1..8 Telegram's categories */
int        vg_emoji_panel_get_tab  (VgEmojiPanel *self);
/* a category's tab tapped */
void       vg_emoji_panel_select   (VgEmojiPanel *self, int tab);

G_END_DECLS
