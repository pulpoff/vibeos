/* vg-ui: what VibeGram's pages share: a page with its top bar, the window's push and pop, a short message at the
 * bottom (a snackbar), an empty state, icon buttons with their names, and a row of tabs. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* Font Awesome's glyphs in a 48 dp button */
#define VG_UI_FA_SIZE 18

/* a page: Telegram's action bar (vg-tg-action-bar.h: `title`, a back arrow when `back`) over `body`, its shadow over
 * the body's top */
GtkWidget *vg_ui_page_new      (const char *title, gboolean back, GtkWidget *body, GtkWidget **bar);
/* on the window's page stack, over everything (settings, the lock), or popped from it */
void       vg_ui_push          (GtkWidget *from, GtkWidget *page);
void       vg_ui_pop           (GtkWidget *from);
/* a page that asks before it goes (FilterCreateActivity.checkDiscard): `back` is called first by the bar's back arrow
 * and the window's Back; TRUE keeps the page (it has asked, an alert is up). The page leaves by vg_ui_pop. */
typedef gboolean (*VgUiBack) (GtkWidget *page, gpointer data);
void       vg_ui_page_set_back (GtkWidget *page, VgUiBack back, gpointer data);
/* the page's own back, if it has one: TRUE when it keeps the page */
gboolean   vg_ui_page_back     (GtkWidget *page);
void       vg_ui_toast         (GtkWidget *from, const char *text);
GtkWidget *vg_ui_empty_state   (const char *icon, const char *title, const char *text);
/* a button with an icon, its name for screen readers and as its tooltip */
GtkWidget *vg_ui_icon_button   (const char *icon, const char *label);
/* an action bar's item, named: one of Telegram's drawables ("ic_ab_other") or an icon theme name */
GtkWidget *vg_ui_bar_action    (GtkWidget *bar, const char *icon, const char *label);
/* a button's glyph at Font Awesome's size */
GtkWidget *vg_ui_fa_glyph      (GtkWidget *button);
/* "Cancel" and `ok` asked over the window */
typedef void (*VgUiConfirmed) (gpointer data);
void       vg_ui_confirm       (GtkWidget *from, const char *title, const char *text, const char *ok,
                                VgUiConfirmed confirmed, gpointer data);

/* libvibeos's functions newer than VibeOS 0.2.5, the release VibeGram must start on: looked up as it runs, so the
 * binary needs none of them. A search field's clamp (vibeos_search_clamp_new: its width follows the window's), on
 * 0.2.5 a clamp of a phone's width; a header marked for the window mode (vibeos_window_mode_set_header), on 0.2.5
 * nothing, as it has no window mode; the window mode's menu row (vibeos_window_mode_menu_label: "Open as window",
 * "Full screen", or NULL where the window cannot float), on 0.2.5 NULL; and that row's doing
 * (vibeos_window_set_floating, the other way from vibeos_window_is_floating), on 0.2.5 nothing */
GtkWidget  *vg_ui_search_clamp_new   (GtkWidget *child);
void        vg_ui_window_header      (GtkWidget *header);
const char *vg_ui_window_mode_label  (GtkWindow *window);
void        vg_ui_window_mode_toggle (GtkWindow *window);

/* a row of tabs that scrolls sideways; `selected` is called with the tab's index */
typedef void (*VgTabsSelected) (GtkWidget *tabs, int index, gpointer data);
GtkWidget *vg_tabs_new         (VgTabsSelected selected, gpointer data);
int        vg_tabs_append      (GtkWidget *tabs, const char *label);
void       vg_tabs_clear       (GtkWidget *tabs);
void       vg_tabs_set_selected (GtkWidget *tabs, int index);
int        vg_tabs_get_selected (GtkWidget *tabs);
guint      vg_tabs_get_count   (GtkWidget *tabs);
/* the line under the tabs at `position`, fractional in a swipe between pages (1.5: halfway from the second tab to the
 * third), the label nearest it coloured; the tab scrolled into view. vg_tabs_set_selected puts it under the tab */
void       vg_tabs_set_position (GtkWidget *tabs, double position);
/* the line's left side and its width, in the tabs' coordinates (the tests) */
double     vg_tabs_get_line    (GtkWidget *tabs, double *width);

G_END_DECLS
