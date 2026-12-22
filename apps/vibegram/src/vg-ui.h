/* vg-ui: what VibeGram's pages share: a page with its top bar, the window's push and pop, a short message at the
 * bottom (a snackbar), an empty state, icon buttons with their names, and a row of tabs. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* Font Awesome's glyphs in a 48 dp button */
#define VG_UI_FA_SIZE 18

/* a page: the top bar (`title`, a back arrow when `back`) over `body` */
GtkWidget *vg_ui_page_new      (const char *title, gboolean back, GtkWidget *body, GtkWidget **bar);
/* on the window's page stack, over everything (settings, the lock), or popped from it */
void       vg_ui_push          (GtkWidget *from, GtkWidget *page);
void       vg_ui_pop           (GtkWidget *from);
void       vg_ui_toast         (GtkWidget *from, const char *text);
GtkWidget *vg_ui_empty_state   (const char *icon, const char *title, const char *text);
/* a button with an icon, its name for screen readers and as its tooltip */
GtkWidget *vg_ui_icon_button   (const char *icon, const char *label);
/* a top bar's action, named */
GtkWidget *vg_ui_bar_action    (GtkWidget *bar, const char *icon, const char *label);
/* a button's glyph at Font Awesome's size */
GtkWidget *vg_ui_fa_glyph      (GtkWidget *button);
/* "Cancel" and `ok` asked over the window */
typedef void (*VgUiConfirmed) (gpointer data);
void       vg_ui_confirm       (GtkWidget *from, const char *title, const char *text, const char *ok,
                                VgUiConfirmed confirmed, gpointer data);

/* libvibeos's two functions newer than VibeOS 0.2.5, the release VibeGram must start on: looked up as it runs, so the
 * binary needs none of them. A search field's clamp (vibeos_search_clamp_new: its width follows the window's), on
 * 0.2.5 a clamp of a phone's width; and a header marked for the window mode (vibeos_window_mode_set_header), on 0.2.5
 * nothing, as it has no window mode */
GtkWidget *vg_ui_search_clamp_new (GtkWidget *child);
void       vg_ui_window_header    (GtkWidget *header);

/* a row of tabs that scrolls sideways; `selected` is called with the tab's index */
typedef void (*VgTabsSelected) (GtkWidget *tabs, int index, gpointer data);
GtkWidget *vg_tabs_new         (VgTabsSelected selected, gpointer data);
int        vg_tabs_append      (GtkWidget *tabs, const char *label);
void       vg_tabs_clear       (GtkWidget *tabs);
void       vg_tabs_set_selected (GtkWidget *tabs, int index);
int        vg_tabs_get_selected (GtkWidget *tabs);
guint      vg_tabs_get_count   (GtkWidget *tabs);

G_END_DECLS
