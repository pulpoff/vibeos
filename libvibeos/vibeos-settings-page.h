/* An app's settings as VibeOS Settings shows its own, so that every app's settings look alike: a page with the small
 * top bar (a back arrow and the one title every app has; the large collapsing title is not shown any more, see
 * vibeos-top-bar.h), over a column of cards (VibeosCardList) with their titles in the accent, rows of a title and a
 * summary (VibeosListRow) with a switch at the end or opening a picker page, and dim notes between the cards.
 *
 * The pages are plain widgets: the app pushes them where its pages go (a VibeosPageStack, a GtkStack) and closes
 * them on the bar's "back" (vibeos_settings_page_get_bar). */
#pragma once

#include <gio/gio.h>
#include <gtk/gtk.h>

#include "vibeos-top-bar.h"

G_BEGIN_DECLS

/* a page titled `title` whose content scrolls: `content` is the column to add cards and notes to */
GtkWidget    *vibeos_settings_page_new       (const char *title, GtkWidget **content);
/* a page that is one long list of the caller's: the list scrolls under the title */
GtkWidget    *vibeos_settings_page_new_list  (const char *title, GtkWidget *list);
/* a page whose content does not scroll (a keypad, a pattern): the small title alone */
GtkWidget    *vibeos_settings_page_new_fixed (const char *title, GtkWidget *child);
/* whether `widget` is such a page; its bar (its "back" signal is the back arrow's) and title */
gboolean      vibeos_settings_is_page        (GtkWidget *widget);
VibeosTopBar *vibeos_settings_page_get_bar   (GtkWidget *page);
const char   *vibeos_settings_page_get_title (GtkWidget *page);
/* how wide the content of a page that scrolls may be, in px: VIBEOS_CLAMP_SETTINGS by default (a column in the
 * middle of a tablet's screen), -1 for the whole width (Settings' own pages, beside its menu on a tablet) */
void          vibeos_settings_page_set_width (GtkWidget *page, int maximum);
/* a page that scrolls back at its top (the app shows its settings anew) */
void          vibeos_settings_page_scroll_to_top (GtkWidget *page);

/* `child` scrolled as the pages scroll (libspongy: a fling, and a stretch at the ends) */
GtkWidget    *vibeos_settings_scroller_new   (GtkWidget *child);

/* a card of rows at the end of `content`, with `title` (or NULL) over it in the accent colour */
GtkWidget    *vibeos_settings_group          (GtkWidget *content, const char *title);
/* a dim line of text at the end of `content`, under the cards so far; the label is returned */
GtkWidget    *vibeos_settings_note           (GtkWidget *content, const char *text);
/* Android's footnote at a page's end: an info mark, the text under it; the label is returned */
GtkWidget    *vibeos_settings_footnote       (GtkWidget *content, const char *text);

/* a row with a switch at its end, a tap anywhere on it flips it: `key` (a boolean) of `settings` when they are given,
 * else the caller's (vibeos_settings_row_get_switch). `icon` and `summary` may be NULL */
GtkWidget    *vibeos_settings_row_switch     (GtkWidget *group, const char *icon, const char *title,
                                              const char *summary, GSettings *settings, const char *key);
GtkWidget    *vibeos_settings_row_get_switch (GtkWidget *row);

/* the check mark at a picker row's end, shown on the row picked */
GtkWidget    *vibeos_settings_mark_new       (gboolean on);
/* shows the mark of `row` (a picker's, or any row with a mark set by vibeos_settings_row_set_mark) and hides the
 * marks of the rows beside it */
void          vibeos_settings_mark_only      (GtkWidget *row);
void          vibeos_settings_row_set_mark   (GtkWidget *row, GtkWidget *mark);

/* a picker page: a card of `labels` (shown as they are), the check mark at `selected`'s. A tap on a row moves the
 * mark there and `picked` gets its position; the page stays open, as Settings' do (Back closes it). */
typedef void (*VibeosSettingsPicked) (GtkWidget *picker, guint index, gpointer data);
GtkWidget    *vibeos_settings_picker_new     (const char *title, const char *const *labels, guint selected,
                                              VibeosSettingsPicked picked, gpointer data);

G_END_DECLS
