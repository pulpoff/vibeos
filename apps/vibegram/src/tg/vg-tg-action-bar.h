/* vg-tg-action-bar: Telegram's ActionBar (ui/ActionBar/ActionBar.java, ActionBarMenu.java, BackDrawable.java;
 * SPEC A1 §1), the header of VibeGram's pages.
 *
 * 56 dp tall. A back arrow (BackDrawable: 24 dp, 2 dp round strokes) in a 54 dp square at the start, its ripple a
 * 20 dp circle; the title 20 sp Medium (18 with a subtitle, which is 16, or 14 under a title) at 18 dp from the start,
 * 72 after a back arrow, centred on the bar or on its upper half; the menu's items at the end, 48 x 56 each, their
 * 24 dp icons centred, ripples 20 dp circles. Colours: actionBarDefault (the bar), actionBarDefaultTitle,
 * actionBarDefaultSubtitle, actionBarDefaultIcon, actionBarDefaultSelector (the ripples), from CSS (.tg-action-bar in
 * tg.css), so a page can restyle them (the media viewer's).
 *
 * The main list's form (vg_tg_action_bar_set_main): no fill of its own (the list's header draws it, white), the title
 * in telegram_color_dialogsLogo and 4 dp further in, the menu 5 dp in from the end.
 *
 * The title can be swapped for a passing state ("Connecting…", vg_tg_action_bar_set_overlay): the new text comes
 * down 20 dp into place as it shows, the old goes 20 dp down as it fades (scaled to 0.7 with a subtitle), 220 ms.
 * Items show and hide as Telegram's do: alpha, and a scale from 0.4, 350 ms EASE_OUT_QUINT; hidden, they leave
 * the row.
 *
 * Signals: "back" (), the back arrow tapped. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define VG_TG_ACTION_BAR_HEIGHT 56

#define VG_TYPE_TG_ACTION_BAR (vg_tg_action_bar_get_type ())
G_DECLARE_FINAL_TYPE (VgTgActionBar, vg_tg_action_bar, VG, TG_ACTION_BAR, GtkWidget)

GtkWidget  *vg_tg_action_bar_new          (const char *title);
void        vg_tg_action_bar_set_title    (VgTgActionBar *self, const char *title);
const char *vg_tg_action_bar_get_title    (VgTgActionBar *self);
void        vg_tg_action_bar_set_subtitle (VgTgActionBar *self, const char *subtitle);
void        vg_tg_action_bar_set_back     (VgTgActionBar *self, gboolean back);
GtkWidget  *vg_tg_action_bar_get_back     (VgTgActionBar *self);
void        vg_tg_action_bar_set_main     (VgTgActionBar *self, gboolean main);
/* SimpleActionBar's form (ContactsActivity): the title 17 Medium, centred between the back arrow's and the menu's room */
void        vg_tg_action_bar_set_simple   (VgTgActionBar *self, gboolean simple);
/* the title's and the subtitle's alpha (SimpleActionBar.setTitlesAlpha: Settings shows its title once scrolled) */
void        vg_tg_action_bar_set_titles_alpha (VgTgActionBar *self, double alpha);
/* a state shown in place of the title until set to NULL, swapped in and out as Telegram does */
void        vg_tg_action_bar_set_overlay  (VgTgActionBar *self, const char *text);

/* An item at the end of the bar (after those added before), a VibeosPressable that emits "clicked": `icon` is one of
 * Telegram's drawables (vg-tg-icon.h: "ic_ab_other", "outline_header_search") or an icon theme name. `label` is its
 * name for screen readers (Telegram's content description). */
GtkWidget  *vg_tg_action_bar_add_item     (VgTgActionBar *self, const char *icon, const char *label);
void        vg_tg_action_bar_set_item_shown (VgTgActionBar *self, GtkWidget *item, gboolean shown, gboolean animate);

/* SimpleActionBar.createDoneButton as Telegram makes it by default (SimpleActionBarDoneButton GLASS, TEXT): `text`
 * 15 sp Medium in the bar's icon colour on a glass pill (.tg-glass .tg-header-pill .tg-ab-done) 46 dp tall, the text
 * + 32 dp wide (at least 46), 6 dp from the end; there only while active, growing from 0.6 as it comes (380 ms
 * EASE_OUT_QUINT); a centred title keeps clear of it. Its "clicked" is the caller's. Once per bar. */
GtkWidget  *vg_tg_action_bar_add_done     (VgTgActionBar *self, const char *text);
void        vg_tg_action_bar_set_done_active (VgTgActionBar *self, gboolean active, gboolean animate);
gboolean    vg_tg_action_bar_get_done_active (VgTgActionBar *self);

/* Glass (ActionBar.setupGlass, the chat's header): no fill, the back arrow and the menu each on a glass pill (46 dp
 * tall, 6 dp from the edges; the menu's as wide as its items, 38 dp apart), and `custom` in place of the title, on a
 * pill as wide as its natural width, centred between the two (ChatAvatarContainer's). The pills are .tg-glass
 * .tg-header-pill nodes (tg.css). Once, before the bar is shown. */
void        vg_tg_action_bar_set_glass    (VgTgActionBar *self, GtkWidget *custom);

/* Telegram's ChatAvatarContainer, a glass bar's title: `avatar` (42 dp) 3 dp in, the title 17.5 sp Medium at 51.66,
 * 6.66 down, the status 13.5 sp under it at 24.66 (alone, the title is centred). Its natural width is the longer text
 * + 70 dp (getVisualWidth). The texts are .tg-ab-title and .tg-ab-subtitle (.tg-accent: chat_status, online or
 * typing); the page makes it a button (a VibeosPressable around it). */
GtkWidget  *vg_tg_avatar_title_new        (GtkWidget *avatar);
void        vg_tg_avatar_title_set        (GtkWidget *self, const char *title, const char *status, gboolean accent);

/* Telegram's header_shadow (3 dp, 12.5 % black fading out) under a header, `alpha` of it (the pages' bars: 1, the
 * main list's: a half once a row is under it). A strip to put over the content just under the header. */
GtkWidget  *vg_tg_header_shadow_new       (void);
void        vg_tg_header_shadow_set_alpha (GtkWidget *shadow, double alpha);
#define VG_TG_HEADER_SHADOW 3

G_END_DECLS
