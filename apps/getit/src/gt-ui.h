/* gt-ui: what Getit's pages share: a page with its top bar, the window's page stack and snackbar, an empty state,
 * dialogs that ask for a text or a yes, the clipboard, sharing a text and opening a file, and the words for a
 * torrent's state. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* a page: the top bar (`bar`: a VibeosTopBar, with the back arrow when `back`) over `body` (which gets vexpand) */
GtkWidget  *gt_ui_page_new       (const char *title, gboolean back, GtkWidget *body, GtkWidget **bar);
/* the window's: its page stack (a page pushed over the current one; on a tablet a torrent's page goes beside the
 * list), and a short message at the bottom */
void        gt_ui_push           (GtkWidget *from, GtkWidget *page);
void        gt_ui_pop            (GtkWidget *from);
void        gt_ui_toast          (GtkWidget *from, const char *text);
/* the top bar's back arrow closes the page it is on */
void        gt_ui_connect_back   (GtkWidget *bar);

GtkWidget  *gt_ui_empty_state    (const char *icon, const char *title, const char *text);
/* an icon button with a name for screen readers */
GtkWidget  *gt_ui_icon_button    (const char *icon, const char *label);
/* A Font Awesome glyph fills its whole box, a Material one (libvibeos's ⋮, refresh, back arrow) about two thirds of
 * it: at this size a button's Font Awesome glyph is drawn as large as the other apps' Material glyphs at their 24 px
 * (16 dp: refresh 16x16, ⋮ 16 high, add 14x14), in the button's usual size. */
#define GT_UI_FA_SIZE 16
/* `button` (vibeos_icon_button_new, vibeos_top_bar_add_action or _add_selection_action, a VibeosExtendedFab): its
 * Font Awesome glyph at that size; returns `button` */
GtkWidget  *gt_ui_fa_glyph       (GtkWidget *button);
/* a row: a title, and its value under it (selectable text: a hash, a path) */
GtkWidget  *gt_ui_value_row      (const char *title, const char *value);
void        gt_ui_value_row_set  (GtkWidget *row, const char *value);
/* a card's header and its rows, in a box */
GtkWidget  *gt_ui_section        (GtkWidget *column, const char *title);

typedef void (*GtUiText) (const char *text, gpointer data);
typedef void (*GtUiYes)  (gpointer data);
/* a dialog with a text field (`multiline`: a text view, one item a line); `done` gets the text on OK */
void        gt_ui_ask_text       (GtkWidget *parent, const char *title, const char *message, const char *initial,
                                  const char *placeholder, gboolean multiline, GtUiText done, gpointer data);
/* a dialog with a number field; `done` gets the text */
void        gt_ui_ask_number     (GtkWidget *parent, const char *title, const char *message, int value,
                                  GtUiText done, gpointer data);
void        gt_ui_confirm        (GtkWidget *parent, const char *title, const char *message, const char *yes,
                                  GtUiYes done, gpointer data);

void        gt_ui_copy           (GtkWidget *from, const char *text, const char *toast);
/* the share sheet (the Email portal) with `text` as the message */
void        gt_ui_share_text     (GtkWidget *from, const char *subject, const char *text);
/* a file or folder in the app the system opens it with */
void        gt_ui_open_path      (GtkWidget *from, const char *path, gboolean folder);

/* "Downloading", "Seeding", "Paused", … */
const char *gt_ui_state_text     (const char *state);

G_END_DECLS
